#include "BrowserBridge.h"

#include "Http.h"
#include "Transfer.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QTcpSocket>
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

using namespace Qt::StringLiterals;

namespace downloads {
namespace {

constexpr int port = 41687;
constexpr int maxBody = 16384;
constexpr int maxHeaders = 8192;
constexpr int nonceBytes = 12;
constexpr int tagBytes = 16;

PUCHAR ptr(QByteArray& a) { return reinterpret_cast<PUCHAR>(a.data()); }

// Wire format shared with browser/bridge.js: AES-256-GCM, IV || data || tag.
// Authenticate the direction so even a reflected request cannot be an ACK.
QByteArray crypt(bool encrypt, QByteArray key, QByteArray packet)
{
    if (key.size() != 32 || packet.size() <= (encrypt ? 0 : nonceBytes + tagBytes))
        return {};
    QByteArray nonce = encrypt ? QByteArray(nonceBytes, Qt::Uninitialized) : packet.left(nonceBytes);
    if (encrypt && BCryptGenRandom(nullptr, ptr(nonce), nonceBytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        return {};
    QByteArray tag = encrypt ? QByteArray(tagBytes, Qt::Uninitialized) : packet.right(tagBytes);
    QByteArray aad = encrypt ? "winshun/1/reply" : "winshun/1/request";
    QByteArray data = encrypt ? packet : packet.mid(nonceBytes, packet.size() - nonceBytes - tagBytes);

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE handle = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0)
        return {};
    wchar_t mode[] = BCRYPT_CHAIN_MODE_GCM;
    bool ok = BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(mode), sizeof mode, 0) >= 0
        && BCryptGenerateSymmetricKey(alg, &handle, nullptr, 0, ptr(key), 32, 0) >= 0;
    if (ok) {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = ptr(nonce);
        info.cbNonce = nonceBytes;
        info.pbTag = ptr(tag);
        info.cbTag = tagBytes;
        info.pbAuthData = ptr(aad);
        info.cbAuthData = ULONG(aad.size());
        ULONG written = 0;
        const auto size = ULONG(data.size());
        ok = (encrypt ? BCryptEncrypt : BCryptDecrypt)(handle, ptr(data), size, &info, nullptr, 0,
            ptr(data), size, &written, 0) >= 0 && written == size;
    }
    if (handle)
        BCryptDestroyKey(handle);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok)
        return {};
    return encrypt ? nonce + data + tag : data;
}

void respond(QTcpSocket* socket, const QByteArray& data = {})
{
    const QByteArray status = data.isEmpty() ? "403 Forbidden" : "200 OK";
    socket->write("HTTP/1.1 " + status + "\r\nConnection: close\r\nCache-Control: no-store\r\n"
        "Content-Type: text/plain\r\nContent-Length: " + QByteArray::number(data.size()) + "\r\n\r\n" + data);
    socket->disconnectFromHost();
}

} // namespace

BrowserBridge::BrowserBridge(Submit callback) : submit(std::move(callback))
{
    server.setProxy(QNetworkProxy::NoProxy);
    connect(&server, &QTcpServer::newConnection, this, &BrowserBridge::accept);
}

QString BrowserBridge::configure(const QString& code, bool zh)
{
    const auto encoded = code.trimmed().toLatin1();
    const auto decoded = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
    if (active() && key == decoded)
        return {};
    server.close();
    for (auto* socket : server.findChildren<QTcpSocket*>())
        socket->abort();
    key.clear();
    recent.clear();
    if (encoded.isEmpty())
        return {};
    if (decoded.size() != 32 || decoded.toBase64() != encoded)
        return zh ? u"浏览器配对码不完整，请重新复制"_s : u"Invalid browser pairing code"_s;
    if (!server.listen(QHostAddress::LocalHost, port))
        return zh ? u"浏览器连接失败，请检查本机端口 41687"_s : u"Cannot listen on local port 41687"_s;
    key = decoded;
    return {};
}

void BrowserBridge::accept()
{
    while (auto* client = server.nextPendingConnection()) {
        connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
        if (server.findChildren<QTcpSocket*>().size() > 16 || client->peerAddress() != QHostAddress::LocalHost) {
            client->abort();
            continue;
        }
        client->setReadBufferSize(maxHeaders + maxBody + 1);
        QTimer::singleShot(6500, client, &QTcpSocket::abort);
        connect(client, &QTcpSocket::readyRead, client, [this, client] { read(client); });
        read(client);
    }
}

// One bounded, non-pipelined HTTP/1.1 POST per connection. No CORS grants,
// compression, redirects, chunked bodies, proxies or LAN listeners.
void BrowserBridge::read(QTcpSocket* client)
{
    const auto packet = client->peek(maxHeaders + maxBody + 1);
    const auto end = packet.indexOf("\r\n\r\n");
    if (end < 0) {
        if (packet.size() > maxHeaders)
            client->abort();
        return;
    }
    auto lines = packet.left(end).split('\n');
    if (end > maxHeaders || lines.takeFirst().trimmed() != "POST /v1 HTTP/1.1")
        return respond(client);
    bool host = false;
    int length = -1;
    for (const auto& line : std::as_const(lines)) {
        const auto colon = line.indexOf(':');
        if (colon < 1)
            return respond(client);
        const auto name = line.left(colon).trimmed().toLower();
        const auto value = line.mid(colon + 1).trimmed();
        if (name == "host") {
            if (host || value != "127.0.0.1:41687")
                return respond(client);
            host = true;
        } else if (name == "content-length") {
            if (length != -1)
                return respond(client);
            length = value.toInt();
            if (length < 1 || length > maxBody)
                return respond(client);
        } else if (name == "transfer-encoding" || (name == "origin" && !value.startsWith("chrome-extension://"))) {
            return respond(client);
        }
    }
    const auto expected = end + 4 + length;
    if (!host || length < 0 || packet.size() > expected)
        return respond(client);
    if (packet.size() < expected)
        return;
    disconnect(client, &QTcpSocket::readyRead, nullptr, nullptr);
    client->readAll();
    handle(client, packet.right(length));
}

void BrowserBridge::handle(QTcpSocket* client, const QByteArray& body)
{
    const auto raw = QByteArray::fromBase64(body, QByteArray::AbortOnBase64DecodingErrors);
    const auto message = QJsonDocument::fromJson(crypt(false, key, raw)).object();
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto at = message.value(u"at"_s).toInteger();
    const auto nonce = raw.left(nonceBytes);
    recent.removeIf([now](const auto& it) { return it.value() < now; });
    if (at < now - 15000 || at > now + 15000 || recent.size() >= 512 || recent.contains(nonce))
        return respond(client);
    recent.insert(nonce, at + 15000);
    const auto reply = [this, client, nonce](const QString& error) {
        if (client->state() != QAbstractSocket::ConnectedState)
            return;
        const QJsonObject ack {{u"id"_s, QString::fromLatin1(nonce.toBase64())}, {u"ok"_s, error.isEmpty()}, {u"error"_s, error}};
        respond(client, crypt(true, key, QJsonDocument(ack).toJson(QJsonDocument::Compact)).toBase64());
    };
    const auto op = message.value(u"op"_s).toString();
    if (op == u"ping") {
        reply({});
        if (onPing)
            onPing();
        return;
    }
    const auto url = parseLink(message.value(u"url"_s).toString());
    const bool video = op == u"video";
    if ((!video && op != u"take") || url.isEmpty() || (url.host() == u"127.0.0.1" && url.port() == port))
        return reply(u"invalid"_s);

    // A browser session may have cookies, one-shot URLs or a different
    // representation. Check independently before taking the browser's job.
    auto* probe = new Http(client);
    const auto expected = message.value(u"size"_s).toInteger(-1);
    connect(probe, &Http::finished, client, [reply](DWORD) { reply(u"unavailable"_s); });
    connect(probe, &Http::headers, client, [=, this](int status) {
        const auto size = responseSize(probe, status);
        const bool valid = browserResponse(probe, video) && size >= -1 && (expected <= 0 || expected == size);
        probe->cancel();
        if (client->state() != QAbstractSocket::ConnectedState)
            return;
        if (!valid)
            return reply(u"unavailable"_s);
        reply(submit(url.toString(QUrl::FullyEncoded), size, video));
    });
    probe->get(url, u"0-0"_s);
}

} // namespace downloads
