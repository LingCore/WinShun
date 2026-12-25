// The cloud backup plugin (src/cloudbackup-plugin, GitHub #276): the names of
// the backups, what a WebDAV server and GitHub answer, both places against a
// local server that keeps the files in memory, and WinShunCloudBackup.exe
// itself over its protocol, the test playing Win顺 (backup_export,
// backup_restore) and the cloud.

#include "Cloud.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

#include <deque>
#include <future>
#include <map>

using winshun::Json;
using namespace Qt::StringLiterals;

namespace {

// A WebDAV folder at /dav/WinShun/ (user "user", password "secret") and
// GitHub's REST API for the repository me/backups (token "token"), in memory.
class FakeCloud : public QObject {
public:
    FakeCloud()
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = m_server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, input = QByteArray()]() mutable {
                    input += socket->readAll();
                    for (;;) {
                        const qsizetype head = input.indexOf("\r\n\r\n");
                        if (head < 0)
                            return;
                        const QList<QByteArray> lines = input.first(head).split('\n');
                        QMap<QByteArray, QByteArray> headers;
                        for (qsizetype i = 1; i < lines.size(); ++i) {
                            const qsizetype colon = lines[i].indexOf(':');
                            if (colon > 0)
                                headers[lines[i].first(colon).trimmed().toLower()] = lines[i].mid(colon + 1).trimmed();
                        }
                        const qsizetype length = headers.value("content-length").toLongLong();
                        if (input.size() < head + 4 + length)
                            return;
                        const QList<QByteArray> start = lines[0].trimmed().split(' ');
                        const QByteArray body = input.mid(head + 4, length);
                        input.remove(0, head + 4 + length);
                        handle(socket, start.value(0), start.value(1), headers, body);
                    }
                });
            }
        });
        m_ok = m_server.listen(QHostAddress::LocalHost, 0);
    }

    bool ok() const { return m_ok; }
    std::string base() const { return "http://127.0.0.1:" + std::to_string(m_server.serverPort()); }

    bool davFolder = false;
    QMap<QByteArray, QByteArray> dav; // name -> bytes
    bool hubPrivate = true;
    QMap<QByteArray, QByteArray> hub;
    QList<QByteArray> requests; // "PUT /dav/WinShun/…"

private:
    static void reply(QTcpSocket* socket, int status, const QByteArray& body = {}, const QByteArray& type = "application/json")
    {
        socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: " + type + "\r\nContent-Length: "
            + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    }

    static QByteArray sha(const QByteArray& bytes) { return QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex(); }

    void handle(QTcpSocket* socket, const QByteArray& method, const QByteArray& path, const QMap<QByteArray, QByteArray>& headers,
        const QByteArray& body)
    {
        requests.append(method + ' ' + path);
        if (path.startsWith("/dav/WinShun/")) {
            if (headers.value("authorization") != "Basic " + QByteArray("user:secret").toBase64())
                return reply(socket, 401);
            const QByteArray name = QByteArray::fromPercentEncoding(path.mid(13));
            if (method == "MKCOL") {
                const bool was = davFolder;
                davFolder = true;
                return reply(socket, was ? 405 : 201);
            }
            if (!davFolder)
                return reply(socket, 404);
            if (method == "PROPFIND") {
                QByteArray xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?><d:multistatus xmlns:d=\"DAV:\">"
                                 "<d:response><d:href>/dav/WinShun/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/>"
                                 "</d:resourcetype></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>";
                for (auto it = dav.cbegin(); it != dav.cend(); ++it)
                    xml += "<d:response><d:href>/dav/WinShun/" + it.key().toPercentEncoding() + "</d:href><d:propstat><d:prop>"
                        "<d:getcontentlength>" + QByteArray::number(it.value().size()) + "</d:getcontentlength>"
                        "<d:getetag>&quot;" + sha(it.value()) + "&quot;</d:getetag></d:prop>"
                        "<d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>";
                return reply(socket, 207, xml + "</d:multistatus>", "application/xml");
            }
            if (method == "PUT") {
                dav[name] = body;
                return reply(socket, 201);
            }
            if (method == "GET")
                return dav.contains(name) ? reply(socket, 200, dav.value(name), "application/zip") : reply(socket, 404);
            if (method == "DELETE")
                return reply(socket, dav.remove(name) ? 204 : 404);
            return reply(socket, 405);
        }
        if (path.startsWith("/repos/me/backups")) {
            if (headers.value("authorization") != "Bearer token")
                return reply(socket, 401, R"({"message":"Bad credentials"})");
            const QByteArray rest = path.mid(17);
            if (rest.isEmpty())
                return reply(socket, 200, hubPrivate ? R"({"private":true})" : R"({"private":false})");
            if (rest == "/contents/WinShun" && method == "GET") {
                if (hub.isEmpty())
                    return reply(socket, 404, R"({"message":"Not Found"})");
                QJsonArray listing;
                for (auto it = hub.cbegin(); it != hub.cend(); ++it)
                    listing.append(QJsonObject {{u"type"_s, u"file"_s}, {u"name"_s, QString::fromUtf8(it.key())},
                        {u"size"_s, it.value().size()}, {u"sha"_s, QString::fromLatin1(sha(it.value()))}});
                listing.append(QJsonObject {{u"type"_s, u"file"_s}, {u"name"_s, u"README.md"_s}, {u"size"_s, 3}, {u"sha"_s, u"x"_s}});
                return reply(socket, 200, QJsonDocument(listing).toJson(QJsonDocument::Compact));
            }
            if (!rest.startsWith("/contents/WinShun/"))
                return reply(socket, 404, R"({"message":"Not Found"})");
            const QByteArray name = QByteArray::fromPercentEncoding(rest.mid(18));
            const QJsonObject sent = QJsonDocument::fromJson(body).object();
            if (method == "PUT") {
                // A file there is replaced only when its sha is named.
                if (hub.contains(name) && sent.value(u"sha"_s).toString().toLatin1() != sha(hub.value(name)))
                    return reply(socket, 422, R"({"message":"sha was not supplied"})");
                hub[name] = QByteArray::fromBase64(sent.value(u"content"_s).toString().toLatin1());
                return reply(socket, 201, "{}");
            }
            if (method == "GET") {
                if (!hub.contains(name) || headers.value("accept") != "application/vnd.github.raw+json")
                    return reply(socket, 404, R"({"message":"Not Found"})");
                return reply(socket, 200, hub.value(name), "application/octet-stream");
            }
            if (method == "DELETE") {
                if (!hub.contains(name))
                    return reply(socket, 404, R"({"message":"Not Found"})");
                if (sent.value(u"sha"_s).toString().toLatin1() != sha(hub.value(name)))
                    return reply(socket, 409, R"({"message":"does not match"})");
                hub.remove(name);
                return reply(socket, 200, "{}");
            }
        }
        reply(socket, 404, R"({"message":"Not Found"})");
    }

    QTcpServer m_server;
    bool m_ok = false;
};

// A blocking call of the plugin's while this thread serves the fake cloud.
template <typename F>
auto away(F call)
{
    auto future = std::async(std::launch::async, std::move(call));
    while (future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        QTest::qWait(2);
    return future.get();
}

cb::Settings settingsFor(const FakeCloud& cloud)
{
    cb::Settings s;
    s.webdavUrl = cloud.base() + "/dav/WinShun";
    s.webdavUser = "user";
    s.webdavPassword = "secret";
    s.githubRepo = "me/backups";
    s.githubToken = "token";
    s.githubApi = cloud.base();
    return s;
}

// WinShunCloudBackup.exe with the test at the other end of its protocol.
struct Process {
    QProcess process;
    QByteArray output;
    std::map<long long, Json> replies;
    std::deque<Json> tools; // winshun/tool requests not answered yet
    std::vector<std::string> notices; // winshun/notify texts
    std::vector<Json> statuses; // winshun/status: the card's line, as it changed
    long long nextId = 1;

    bool start(const QString& dataDir, Json settings, Json capabilities = Json::Object {})
    {
        QObject::connect(&process, &QProcess::readyReadStandardOutput, &process, [this] {
            output += process.readAllStandardOutput();
            while (output.contains('\n')) {
                const auto end = output.indexOf('\n');
                const auto message = Json::parse(output.first(end).toStdString());
                output.remove(0, end + 1);
                if (!message)
                    continue;
                const std::string method = (*message)["method"].toString();
                if (method == "winshun/tool")
                    tools.push_back(*message);
                else if (method == "winshun/notify")
                    notices.push_back((*message)["params"]["text"].toString());
                else if (method == "winshun/status")
                    statuses.push_back((*message)["params"]);
                else if (method.empty() && (*message)["id"].isNumber())
                    replies[(*message)["id"].toInt()] = *message;
            }
        });
        process.start(QCoreApplication::applicationDirPath() + u"/WinShunCloudBackup.exe"_s);
        if (!process.waitForStarted())
            return false;
        const long long id = request("initialize", Json::Object {{"locale", "zh"}, {"dataDir", QDir::toNativeSeparators(dataDir).toStdString()},
            {"settings", std::move(settings)}, {"capabilities", std::move(capabilities)}});
        return QTest::qWaitFor([&] { return replies.contains(id); });
    }

    void write(const Json& message) { process.write(QByteArray::fromStdString(message.dump()) + '\n'); }
    long long request(const char* method, Json params)
    {
        const long long id = nextId++;
        write(Json::Object {{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", std::move(params)}});
        return id;
    }
    // The answer's result, null when none came.
    Json call(const char* method, Json params)
    {
        const long long id = request(method, std::move(params));
        if (!QTest::qWaitFor([&] { return replies.contains(id); }))
            return {};
        return replies[id]["result"];
    }
    Json rows() { return call("query", Json::Object {{"queryId", nextId}, {"command", "cloud"}, {"text", ""}})["items"]; }
    // Enter on a row; `action` is one of its other keys' (Ctrl+Enter, Shift+Enter).
    Json act(const Json& item, const char* action = "default")
    {
        return call("action", Json::Object {{"command", "cloud"}, {"action", action}, {"item", item}});
    }
    // The next tool call of the plugin's, answered with `result` by `answer`.
    bool tool(const std::string& name, const std::function<Json(const Json& arguments)>& answer)
    {
        if (!QTest::qWaitFor([&] { return !tools.empty(); }, 15000))
            return false;
        const Json asked = tools.front();
        tools.pop_front();
        if (asked["params"]["name"].toString() != name)
            return false;
        Json reply = answer(asked["params"]["arguments"]);
        Json message(Json::Object {{"jsonrpc", "2.0"}, {"id", asked["id"]}});
        if (reply.has("error"))
            message.set("error", reply["error"]);
        else
            message.set("result", std::move(reply));
        write(message);
        return true;
    }
};

Json rowOf(const Json& rows, const std::string& idStart)
{
    for (const Json& row : rows.toArray()) {
        if (row["id"].toString().rfind(idStart, 0) == 0)
            return row;
    }
    return {};
}

// A place's row once the worker is done with it (while it is at it, the row
// says what it does and Enter does nothing).
Json idleRow(Process& p, const std::string& id)
{
    Json row;
    const bool idle = QTest::qWaitFor([&] {
        row = rowOf(p.rows(), id);
        return row["data"].isObject();
    }, 15000);
    return idle ? row : Json();
}

} // namespace

class TestCloudBackup : public QObject {
    Q_OBJECT

private slots:
    void names()
    {
        const SYSTEMTIME when {2026, 11, 4, 12, 19, 47, 3, 0};
        QCOMPARE(cb::backupName(when, "DESKTOP-ABC"), std::string("WinShun-2026-11-12-194703-DESKTOP-ABC.zip"));
        QCOMPARE(cb::backupName(when, "办公室"), std::string("WinShun-2026-11-12-194703.zip")); // nothing that fits everywhere
        QCOMPARE(cb::backupName(when, "-my pc_"), std::string("WinShun-2026-11-12-194703-mypc.zip"));

        const auto parsed = cb::parseName("WinShun-2026-11-12-194703-DESKTOP-ABC.zip");
        QVERIFY(parsed.has_value());
        QCOMPARE(parsed->when, std::string("2026-11-12 19:47"));
        QCOMPARE(parsed->second, std::string("03"));
        QCOMPARE(parsed->computer, std::string("DESKTOP-ABC"));
        // What Win顺 itself names a backup (a folder synced by something else).
        QVERIFY(cb::parseName("WinShun-2026-10-13-194700.zip").has_value());
        QVERIFY(cb::parseName("WinShun-2026-10-13-194700.zip")->computer.empty());
        for (const char* other : {"README.md", "WinShun-2026-10-13.zip", "WinShun-2026-10-13-194700.zip.part",
                 "WinShun-2026-10-13-1947000.zip", "WinShun-2026-10-13-194700-.zip", "WinShun-2026-10-13-194700-a b.zip", "x.zip"})
            QVERIFY2(!cb::parseName(other).has_value(), other);
    }

    void encodings()
    {
        QCOMPARE(cb::base64(""), std::string(""));
        QCOMPARE(cb::base64("a"), std::string("YQ=="));
        QCOMPARE(cb::base64("ab"), std::string("YWI="));
        QCOMPARE(cb::base64("abc"), std::string("YWJj"));
        const QByteArray bytes = QByteArray::fromHex("00ff10807f").repeated(301);
        QCOMPARE(QByteArray::fromStdString(cb::base64(bytes.toStdString())), bytes.toBase64());
        QCOMPARE(cb::urlEncode("a b/c~.zip"), std::string("a%20b%2Fc~.zip"));
        QCOMPARE(cb::urlDecode("a%20b%2Fc%E5%A4%87%zz"), std::string("a b/c备%zz"));
        QCOMPARE(cb::encodeAddress("https://nas/dav/我的 备份/"), std::string("https://nas/dav/%E6%88%91%E7%9A%84%20%E5%A4%87%E4%BB%BD/"));
    }

    void repositories()
    {
        for (const char* text : {"me/backups", " me/backups ", "https://github.com/me/backups", "https://github.com/me/backups.git",
                 "github.com/me/backups/", "https://github.com/me/backups/tree/main"}) {
            const auto repo = cb::parseRepo(text);
            QVERIFY2(repo.has_value(), text);
            QCOMPARE(repo->owner, std::string("me"));
            QCOMPARE(repo->name, std::string("backups"));
        }
        for (const char* text : {"", "backups", "/backups", "me/", "me/back ups", "https://github.com/"})
            QVERIFY2(!cb::parseRepo(text).has_value(), text);
    }

    void listing()
    {
        // 坚果云 writes "d:", Nextcloud "d:" with more namespaces, IIS "D:" and
        // whole addresses, some none at all.
        std::string xml = R"(<?xml version="1.0"?><D:multistatus xmlns:D="DAV:">
<D:response><D:href>@NAS@/backup/WinShun/</D:href><D:propstat><D:prop><D:getcontentlength/></D:prop></D:propstat></D:response>
<D:response><D:href>@NAS@/backup/WinShun/WinShun-2026-11-10-080000-PC1.zip</D:href><D:propstat><D:prop><D:getcontentlength>2048</D:getcontentlength></D:prop></D:propstat></D:response>
<response xmlns="DAV:"><href>/backup/WinShun/WinShun-2026-11-12-090000.zip</href><propstat><prop><getcontentlength>10</getcontentlength></prop></propstat></response>
<d:response xmlns:d="DAV:"><d:href>/backup/WinShun/%E7%AC%94%E8%AE%B0.txt</d:href></d:response>
<d:response xmlns:d="DAV:"><d:href>/backup/WinShun/WinShun-2026-11-11-070000-A&amp;B.zip</d:href></d:response>
<d:response xmlns:d="DAV:"><d:href>/backup/WinShun/WinShun-2026-11-11-070000-PC2.zip/</d:href></d:response>
</D:multistatus>)";
        // (moc loses the class at two slashes inside a raw string.)
        for (std::size_t at = xml.find("@NAS@"); at != std::string::npos; at = xml.find("@NAS@"))
            xml.replace(at, 5, std::string("http:/") + "/nas:5005");
        const std::vector<cb::Remote> found = cb::webdavListing(xml);
        QCOMPARE(found.size(), std::size_t(3));
        QCOMPARE(found[0].name, std::string("WinShun-2026-11-12-090000.zip")); // newest first
        QCOMPARE(found[0].size, 10ll);
        QCOMPARE(found[1].name, std::string("WinShun-2026-11-11-070000-PC2.zip"));
        QCOMPARE(found[1].size, -1ll);
        QCOMPARE(found[2].name, std::string("WinShun-2026-11-10-080000-PC1.zip"));
        QCOMPARE(found[2].size, 2048ll);
        QVERIFY(cb::webdavListing("not xml <").empty());
    }

    void webdav()
    {
        FakeCloud cloud;
        QVERIFY(cloud.ok());
        const cb::Settings settings = settingsFor(cloud);
        const auto target = cb::webdavTarget(settings, true, nullptr);
        QVERIFY(target);
        std::vector<cb::Remote> found;
        // The folder is made at the first look.
        QVERIFY(!cloud.davFolder);
        QVERIFY(away([&] { return target->list(found); }).ok());
        QVERIFY(cloud.davFolder);
        QVERIFY(found.empty());

        const std::string bytes = QByteArray::fromHex("504b0304ff00").repeated(5000).toStdString();
        QVERIFY(away([&] { return target->upload("WinShun-2026-11-12-194703-PC.zip", bytes); }).ok());
        QVERIFY(away([&] { return target->upload("WinShun-2026-11-11-080000-PC.zip", "old"); }).ok());
        cloud.dav["notes.txt"] = "mine";
        QVERIFY(away([&] { return target->list(found); }).ok());
        QCOMPARE(found.size(), std::size_t(2));
        QCOMPARE(found[0].name, std::string("WinShun-2026-11-12-194703-PC.zip"));
        QCOMPARE(found[0].size, static_cast<long long>(bytes.size()));
        std::string back;
        QVERIFY(away([&] { return target->download(found[0], back); }).ok());
        QCOMPARE(back, bytes);
        QVERIFY(away([&] { return target->remove(found[1]); }).ok());
        QCOMPARE(cloud.dav.keys(), (QList<QByteArray> {"WinShun-2026-11-12-194703-PC.zip", "notes.txt"}));

        cb::Settings wrong = settings;
        wrong.webdavPassword = "guess";
        const cb::Outcome refused = away([&] { return cb::webdavTarget(wrong, true, nullptr)->list(found); });
        QVERIFY(QString::fromStdString(refused.error).contains(u"用户名或密码不对"_s));
        wrong = settings;
        wrong.webdavUrl = "dav.example.com/x";
        QVERIFY(QString::fromStdString(away([&] { return cb::webdavTarget(wrong, true, nullptr)->list(found); }).error).contains(u"https://"_s));
        wrong.webdavUrl.clear();
        QVERIFY(!cb::webdavTarget(wrong, true, nullptr));
    }

    void github()
    {
        FakeCloud cloud;
        QVERIFY(cloud.ok());
        const cb::Settings settings = settingsFor(cloud);
        const auto target = cb::githubTarget(settings, true, nullptr);
        QVERIFY(target);
        std::vector<cb::Remote> found;
        // A public repository gets nothing, whatever else is right.
        cloud.hubPrivate = false;
        const cb::Outcome open = away([&] { return target->list(found); });
        QVERIFY2(QString::fromStdString(open.error).contains(u"公开仓库"_s), open.error.c_str());
        cloud.hubPrivate = true;
        QVERIFY(away([&] { return target->list(found); }).ok()); // empty: the folder is not there yet
        QVERIFY(found.empty());

        const std::string bytes = QByteArray::fromHex("504b030400ff").repeated(5000).toStdString();
        QVERIFY(away([&] { return target->upload("WinShun-2026-11-12-194703-PC.zip", bytes); }).ok());
        QVERIFY(away([&] { return target->upload("WinShun-2026-11-11-080000.zip", "old"); }).ok());
        QCOMPARE(cloud.hub.value("WinShun-2026-11-12-194703-PC.zip"), QByteArray::fromStdString(bytes));
        QVERIFY(away([&] { return target->list(found); }).ok());
        QCOMPARE(found.size(), std::size_t(2)); // not the README beside them
        QCOMPARE(found[0].name, std::string("WinShun-2026-11-12-194703-PC.zip"));
        std::string back;
        QVERIFY(away([&] { return target->download(found[0], back); }).ok());
        QCOMPARE(back, bytes);
        QVERIFY(away([&] { return target->remove(found[1]); }).ok()); // with the sha the listing gave
        QCOMPARE(cloud.hub.size(), 1);

        cb::Settings wrong = settings;
        wrong.githubToken = "expired";
        QVERIFY(QString::fromStdString(away([&] { return cb::githubTarget(wrong, true, nullptr)->list(found); }).error).contains(u"令牌不对"_s));
        wrong = settings;
        wrong.githubRepo = "me/other";
        QVERIFY(QString::fromStdString(away([&] { return cb::githubTarget(wrong, true, nullptr)->list(found); }).error).contains(u"找不到仓库 me/other"_s));
        wrong.githubRepo = "backups";
        QVERIFY(QString::fromStdString(away([&] { return cb::githubTarget(wrong, true, nullptr)->list(found); }).error).contains(u"用户名/仓库名"_s));
        const std::string big(cb::kMaxGithub + 1, 'x');
        QVERIFY(QString::fromStdString(away([&] { return target->upload("WinShun-2026-11-12-200000.zip", big); }).error).contains(u"50 MB"_s));
        QTemporaryDir bigDir;
        QVERIFY(bigDir.isValid());
        const QString bigPath = bigDir.filePath(u"big.zip"_s);
        QFile bigFile(bigPath);
        QVERIFY(bigFile.open(QIODevice::WriteOnly));
        QVERIFY(bigFile.resize(static_cast<qint64>(cb::kMaxGithub) + (2ll << 20)));
        bigFile.close();
        const QString bigFileErr = QString::fromStdString(
            away([&] { return target->uploadFile("WinShun-2026-11-12-200001.zip", QDir::toNativeSeparators(bigPath).toStdString()); }).error);
        QVERIFY2(bigFileErr.contains(u"52.0 MB"_s) && bigFileErr.contains(u"50 MB"_s), qPrintable(bigFileErr));
        wrong.githubToken.clear();
        QVERIFY(!cb::githubTarget(wrong, true, nullptr));
    }

    // The plugin itself: a backup to both places, nothing again while nothing
    // changed, the oldest removed, and a backup taken back to Win顺.
    void plugin()
    {
        FakeCloud cloud;
        QVERIFY(cloud.ok());
        QTemporaryDir data;
        QVERIFY(data.isValid());
        QTemporaryDir downloads; // what 存到本机 writes, instead of the user's Downloads
        QVERIFY(downloads.isValid());
        Process p;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(u"WINSHUN_TEST_DOWNLOADS"_s, QDir::toNativeSeparators(downloads.path()));
        p.process.setProcessEnvironment(environment);
        QVERIFY(p.start(data.path(), Json::Object {{"webdavUrl", cloud.base() + "/dav/WinShun"}, {"webdavUser", "user"},
            {"webdavPassword", "secret"}, {"githubRepo", "me/backups"}, {"githubToken", "token"}, {"githubApi", cloud.base()},
            {"automatic", true}, {"keep", 2}}));

        // The rows: one for each place, then (once read) what is there.
        Json status = rowOf(p.rows(), "status:webdav");
        QVERIFY(status.isObject());
        QVERIFY(rowOf(p.rows(), "status:github").isObject());

        const auto backup = [&](const std::string& hash, const std::string& unless, bool written, const QByteArray& bytes) {
            if (!p.act(idleRow(p, "status:webdav")).has("effects"))
                return false;
            return p.tool("backup_export", [&](const Json& arguments) {
                if (arguments["unless"].toString() != unless)
                    return Json(Json::Object {{"error", Json::Object {{"code", -1}, {"message", "unless was " + arguments["unless"].toString()}}}});
                if (written) {
                    QFile file(QString::fromStdString(arguments["file"].toString()));
                    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
                        return Json(Json::Object {{"error", Json::Object {{"code", -1}, {"message", "not written"}}}});
                }
                return Json(Json::Object {{"hash", hash}, {"when", "2026-11-12T19:47:03"}, {"written", written}});
            });
        };
        const auto told = [&](const QString& text) {
            return QTest::qWaitFor([&] {
                return std::any_of(p.notices.begin(), p.notices.end(), [&](const std::string& n) { return QString::fromStdString(n).contains(text); });
            }, 15000);
        };

        QVERIFY(backup("h1", "", true, "first"));
        QVERIFY(told(u"已备份到云端"_s));
        QCOMPARE(cloud.dav.size(), 1);
        QCOMPARE(cloud.hub.size(), 1);
        QCOMPARE(cloud.dav.first(), QByteArray("first"));
        QCOMPARE(cloud.hub.first(), QByteArray("first"));
        QCOMPARE(cloud.dav.firstKey(), cloud.hub.firstKey()); // one name at both
        QVERIFY(cb::parseName(cloud.dav.firstKey().toStdString()).has_value());
        QVERIFY(!QFile::exists(data.filePath(u"upload.zip"_s)));

        // Nothing changed: Win顺 is told what both have, writes nothing, nothing is sent.
        p.notices.clear();
        QVERIFY(backup("h1", "h1", false, {}));
        QVERIFY(told(u"已经是最新"_s));
        QCOMPARE(cloud.dav.size(), 1);

        // Changed twice (in the same second, too: the names differ): two are kept.
        p.notices.clear();
        QVERIFY(backup("h2", "h1", true, "second"));
        QVERIFY(told(u"已备份到云端"_s));
        p.notices.clear();
        QVERIFY(backup("h3", "h2", true, "third"));
        QVERIFY(told(u"已备份到云端"_s));
        QCOMPARE(cloud.dav.size(), 2);
        QCOMPARE(cloud.hub.size(), 2);
        QCOMPARE(cloud.dav.values(), (QList<QByteArray> {"second", "third"}));
        QCOMPARE(cloud.hub.values(), (QList<QByteArray> {"second", "third"}));

        // Gone from one place (removed there by hand): that one gets it again.
        cloud.dav.clear();
        p.notices.clear();
        QVERIFY(backup("h3", "", true, "third"));
        QVERIFY(told(u"已备份到云端"_s));
        QCOMPARE(cloud.dav.values(), (QList<QByteArray> {"third"}));
        QCOMPARE(cloud.hub.size(), 2);

        // GitHub #502: the rows say how many each place has; a backup's row
        // has three keys. Enter hands it to Win顺 straight away: Win顺 asks
        // what of it to restore (its settings page), the question is not here.
        QVERIFY(idleRow(p, "status:github").isObject());
        const Json rows = p.rows();
        QVERIFY2(QString::fromStdString(rowOf(rows, "status:github")["title"].toString()).contains(u"云端 2 份"_s),
            rowOf(rows, "status:github")["title"].toString().c_str());
        QVERIFY(QString::fromStdString(rowOf(rows, "status:webdav")["title"].toString()).contains(u"云端 1 份"_s));
        const Json newest = rowOf(rows, "backup:github:");
        QVERIFY(newest.isObject());
        QCOMPARE(newest["actions"].toArray().size(), std::size_t(3));
        QVERIFY(p.act(newest).has("effects"));
        QByteArray handed;
        QVERIFY(p.tool("backup_restore", [&](const Json& arguments) {
            QFile file(QString::fromStdString(arguments["file"].toString()));
            if (file.open(QIODevice::ReadOnly))
                handed = file.readAll();
            return Json(Json::Object {{"error", Json::Object {{"code", -32001}, {"message", "这不是 Win顺 的备份"}}}});
        }));
        QCOMPARE(handed, cloud.hub.value(QByteArray::fromStdString(newest["data"]["name"].toString())));
        QVERIFY(told(u"这不是 Win顺 的备份"_s));
        QTRY_VERIFY(!QFile::exists(data.filePath(u"restore.zip"_s)));

        // Ctrl+Enter: into Downloads (the test's folder) under its own name,
        // and beside it the second time; nothing restored.
        const QString newestName = QString::fromStdString(newest["data"]["name"].toString());
        p.notices.clear();
        QVERIFY(p.act(newest, "save").has("effects"));
        QVERIFY(told(u"已存到「下载」"_s));
        QFile saved(QDir(downloads.path()).filePath(newestName));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), cloud.hub.value(newestName.toUtf8()));
        saved.close();
        p.notices.clear();
        QVERIFY(p.act(newest, "save").has("effects"));
        QVERIFY(told(newestName.chopped(4) + u" (2).zip"_s));
        QCOMPARE(QDir(downloads.path()).entryList(QDir::Files).size(), 2);
        // A name that is not a backup's (the item's data comes back through Win顺).
        Json stranger = newest;
        stranger.set("data", Json::Object {{"do", "restore"}, {"place", "github"}, {"name", "..\\..\\evil.zip"}, {"sha", ""}});
        p.notices.clear();
        QVERIFY(p.act(stranger, "save").has("effects"));
        QVERIFY(QTest::qWaitFor([&] { return !p.notices.empty(); }, 15000));
        QCOMPARE(QDir(downloads.path()).entryList(QDir::Files).size(), 2);
        QVERIFY(!QFile::exists(QDir(downloads.path()).filePath(u"../../evil.zip"_s)));
        QVERIFY(p.tools.empty());

        // Shift+Enter asks first. The launcher asking again meanwhile (a rerun)
        // gets the same two rows, not the list back under the keyboard;
        // "不删除" brings the list back, and nothing was removed.
        Json oldest;
        for (const Json& row : p.rows().toArray()) {
            if (row["id"].toString().rfind("backup:github:", 0) == 0)
                oldest = row;
        }
        QVERIFY(oldest.isObject() && oldest["id"].toString() != newest["id"].toString());
        const Json asked = p.act(oldest, "ask");
        const Json confirm = rowOf(asked["effects"].toArray().at(0)["items"], "confirm");
        QCOMPARE(confirm["data"]["do"].toString(), std::string("remove"));
        QCOMPARE(p.rows().toArray().size(), std::size_t(2));
        const Json back = p.act(rowOf(p.rows(), "back"));
        QVERIFY(rowOf(back["effects"].toArray().at(0)["items"], "status:github").isObject());
        QVERIFY(rowOf(p.rows(), "backup:github:").isObject());
        QCOMPARE(cloud.hub.size(), 2);
        // Asked again and confirmed: that one is gone, the newest stays, the count follows.
        QVERIFY(p.act(oldest, "ask").has("effects"));
        p.notices.clear();
        QVERIFY(p.act(rowOf(p.rows(), "confirm")).has("effects"));
        QVERIFY(told(u"已从 GitHub 删除"_s));
        QCOMPARE(cloud.hub.keys(), (QList<QByteArray> {newestName.toUtf8()}));
        QCOMPARE(cloud.dav.size(), 1);
        QVERIFY(QString::fromStdString(idleRow(p, "status:github")["title"].toString()).contains(u"云端 1 份"_s));
        QVERIFY(p.tools.empty());

        // What was uploaded is known after a restart: nothing is sent again.
        QVERIFY(p.call("shutdown", Json::Object {}).isObject());
        QTRY_COMPARE(p.process.state(), QProcess::NotRunning); // gone by itself
        Process again;
        QVERIFY(again.start(data.path(), Json::Object {{"githubRepo", "me/backups"}, {"githubToken", "token"}, {"githubApi", cloud.base()}}));
        QVERIFY(!rowOf(again.rows(), "status:webdav").isObject()); // not set: not shown
        QVERIFY(again.act(idleRow(again, "status:github")).has("effects"));
        QVERIFY(again.tool("backup_export", [&](const Json& arguments) {
            return Json(Json::Object {{"hash", arguments["unless"].toString()}, {"when", ""}, {"written", false}});
        }));
        QVERIFY(QTest::qWaitFor([&] { return !again.notices.empty(); }, 15000));
        QVERIFY2(QString::fromStdString(again.notices.back()).contains(u"已经是最新"_s), again.notices.back().c_str());
        QCOMPARE(cloud.hub.size(), 1);

        // A public repository: told, and nothing uploaded.
        cloud.hubPrivate = false;
        again.notices.clear();
        QVERIFY(again.act(idleRow(again, "status:github")).has("effects"));
        QVERIFY(QTest::qWaitFor([&] { return !again.notices.empty(); }, 15000));
        QVERIFY2(QString::fromStdString(again.notices.back()).contains(u"公开仓库"_s), again.notices.back().c_str());
        QVERIFY(again.tools.empty());

        // Told to stop while the worker waits for Win顺's answer: it ends in time.
        cloud.hubPrivate = true;
        QVERIFY(again.act(idleRow(again, "status:github")).has("effects"));
        QVERIFY(QTest::qWaitFor([&] { return !again.tools.empty(); }, 15000));
        QVERIFY(again.call("shutdown", Json::Object {}).isObject());
        QTRY_COMPARE(again.process.state(), QProcess::NotRunning);
    }

    void notSetUp()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Process p;
        QVERIFY(p.start(data.path(), Json::Object {}));
        const Json rows = p.rows();
        QCOMPARE(rows.toArray().size(), std::size_t(1));
        QCOMPARE(rows.toArray().at(0)["open"]["url"].toString(), std::string("winshun:settings"));
        QVERIFY(p.call("shutdown", Json::Object {}).isObject());
        QTRY_COMPARE(p.process.state(), QProcess::NotRunning); // gone by itself
    }

    // 多台电脑同步 (1.3.0): the test as Win顺 makes this computer's file and
    // takes the others'; the plugin carries them to and from both places.
    void carriesSettingsSync()
    {
        FakeCloud cloud;
        QVERIFY(cloud.ok());
        QTemporaryDir data;
        QVERIFY(data.isValid());
        const QByteArray own = "WinShun-sync-" + QByteArray(32, 'a') + ".json";
        const QByteArray other = "WinShun-sync-" + QByteArray(32, 'b') + ".json";
        QVERIFY(cb::isSyncName(own.toStdString()));
        QVERIFY(!cb::isSyncName("WinShun-sync-conflicted copy.json"));
        cloud.davFolder = true;
        cloud.dav[other] = "the office's, on dav";
        cloud.hub[other] = "the office's, on github";
        Process p;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(u"WINSHUN_TEST_SYNC_CHECK_MS"_s, u"200"_s);
        p.process.setProcessEnvironment(environment);
        QVERIFY(p.start(data.path(), Json::Object {{"webdavUrl", cloud.base() + "/dav/WinShun"}, {"webdavUser", "user"},
                            {"webdavPassword", "secret"}, {"githubRepo", "me/backups"}, {"githubToken", "token"},
                            {"githubApi", cloud.base()}, {"automatic", false}},
            Json::Object {{"settingsSync", true}}));

        std::string unless;
        std::string problem;
        // The next look: Win顺 is on, with `bytes` as this computer's file.
        const auto looked = [&](const std::string& hash, const QByteArray& bytes) {
            return p.tool("sync_export", [&](const Json& arguments) {
                unless = arguments["unless"].toString();
                problem = arguments["problem"].toString();
                const bool write = unless != hash;
                if (write) {
                    QFile file(QString::fromStdString(arguments["file"].toString()));
                    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
                        return Json(Json::Object {{"error", Json::Object {{"code", -1}, {"message", "not written"}}}});
                }
                return Json(Json::Object {{"enabled", true}, {"hash", hash}, {"name", own.toStdString()}, {"written", write}});
            });
        };

        // Just on: the others' are fetched and handed to Win顺, then this
        // computer's goes up.
        QVERIFY(looked("h1", "mine v1"));
        QByteArrayList taken;
        QVERIFY(p.tool("sync_merge", [&](const Json& arguments) {
            for (const Json& path : arguments["files"].toArray()) {
                QFile file(QString::fromStdString(path.toString()));
                if (file.open(QIODevice::ReadOnly))
                    taken.append(file.readAll());
            }
            return Json(Json::Object {{"merged", 2}});
        }));
        std::sort(taken.begin(), taken.end());
        QCOMPARE(taken, (QByteArrayList {"the office's, on dav", "the office's, on github"}));
        QVERIFY(looked("h2", "mine v2")); // with what it took in it
        QTRY_COMPARE_WITH_TIMEOUT(cloud.hub.value(own), QByteArray("mine v2"), 15000);
        QCOMPARE(cloud.dav.value(own), QByteArray("mine v2"));

        // Nothing changed: only Win顺 is asked, the cloud is left alone.
        const qsizetype requests = cloud.requests.size();
        QVERIFY(looked("h2", {}));
        QCOMPARE(unless, std::string("h2"));
        QVERIFY(looked("h2", {}));
        QCOMPARE(cloud.requests.size(), requests);

        // Changed here: up at once, over the one there (GitHub wants its sha).
        // The others' are as they were: not fetched again.
        QVERIFY(looked("h3", "mine v3"));
        QVERIFY(looked("h3", "mine v3"));
        QTRY_COMPARE_WITH_TIMEOUT(cloud.hub.value(own), QByteArray("mine v3"), 15000);
        QCOMPARE(cloud.dav.value(own), QByteArray("mine v3"));
        QCOMPARE(cloud.hub.size(), 2);

        // A place that fails: told to Win顺 the next time it is asked.
        cloud.hubPrivate = false;
        QVERIFY(looked("h4", "mine v4"));
        QVERIFY(looked("h4", "mine v4"));
        QVERIFY(looked("h4", "mine v4"));
        QVERIFY2(QString::fromStdString(problem).contains(u"公开仓库"_s), problem.c_str());
        QCOMPARE(cloud.hub.value(own), QByteArray("mine v3"));
        QCOMPARE(cloud.dav.value(own), QByteArray("mine v4"));

        // Switched off in Win顺: nothing more goes anywhere.
        QVERIFY(p.tool("sync_export", [](const Json&) { return Json(Json::Object {{"enabled", false}}); }));
        const qsizetype after = cloud.requests.size();
        QVERIFY(p.tool("sync_export", [](const Json&) { return Json(Json::Object {{"enabled", false}}); }));
        QCOMPARE(cloud.requests.size(), after);
        // The sync files are not backups.
        QVERIFY(!rowOf(p.rows(), "backup:").isObject());
        QVERIFY(p.call("shutdown", Json::Object {}).isObject());
        QTRY_COMPARE(p.process.state(), QProcess::NotRunning);
    }

    // Two computers backing up to one place: each removes only its own old ones.
    void leavesAnotherComputersBackups()
    {
        FakeCloud cloud;
        QVERIFY(cloud.ok());
        cloud.davFolder = true;
        const QByteArray theirs = "WinShun-2020-01-01-000000-OTHERPC.zip";
        cloud.dav[theirs] = "the office's";
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Process p;
        QVERIFY(p.start(data.path(), Json::Object {{"webdavUrl", cloud.base() + "/dav/WinShun"}, {"webdavUser", "user"},
            {"webdavPassword", "secret"}, {"automatic", false}, {"keep", 1}}));
        for (const std::string hash : {"h1", "h2"}) {
            p.notices.clear();
            QVERIFY(p.act(idleRow(p, "status:webdav")).has("effects"));
            QVERIFY(p.tool("backup_export", [&](const Json& arguments) {
                QFile file(QString::fromStdString(arguments["file"].toString()));
                if (file.open(QIODevice::WriteOnly))
                    file.write(hash.c_str());
                return Json(Json::Object {{"hash", hash}, {"when", ""}, {"written", true}});
            }));
            QVERIFY(QTest::qWaitFor([&] { return !p.notices.empty(); }, 15000));
        }
        QCOMPARE(cloud.dav.size(), 2);
        QCOMPARE(cloud.dav.value(theirs), QByteArray("the office's"));
        QVERIFY(cloud.dav.values().contains(QByteArray("h2")));
        QVERIFY(p.call("shutdown", Json::Object {}).isObject());
        QTRY_COMPARE(p.process.state(), QProcess::NotRunning);
    }

    // GitHub #495: the card's line (winshun/status) says whether each place
    // was reached, and its 测试连接 reads the place without uploading anything.
    void testConnectionOnTheCard()
    {
        FakeCloud cloud;
        QVERIFY(cloud.ok());
        cloud.davFolder = true;
        QTemporaryDir data;
        QVERIFY(data.isValid());
        const auto settings = [&](const char* password) {
            return Json(Json::Object {{"webdavUrl", cloud.base() + "/dav/WinShun"}, {"webdavUser", "user"}, {"webdavPassword", password},
                {"automatic", false}, {"keep", 2}});
        };
        Process p;
        QVERIFY(p.start(data.path(), settings("wrong")));
        const auto toneCame = [&p](const std::string& tone, std::size_t from) {
            return QTest::qWaitFor([&] {
                return std::any_of(p.statuses.begin() + static_cast<std::ptrdiff_t>(std::min(from, p.statuses.size())), p.statuses.end(),
                    [&](const Json& s) { return s["tone"].toString() == tone; });
            }, 15000);
        };
        const auto press = [&p] {
            return p.call("action", Json::Object {{"command", ""}, {"action", "test"}, {"trigger", "status"}}).isObject();
        };
        const auto buttons = [](const Json& status) {
            std::vector<std::string> ids;
            for (const Json& button : status["actions"].toArray())
                ids.push_back(button["id"].toString());
            return ids;
        };
        const std::vector<std::string> backupAndTest {"backup", "test"};
        // Set up, not tried: said so, with the buttons (GitHub #502: 立即备份 too).
        QVERIFY(toneCame("idle", 0));
        QCOMPARE(buttons(p.statuses.back()), backupAndTest);
        QVERIFY(p.statuses.back()["text"].toString().find("WebDAV") != std::string::npos);

        // A wrong password: the line turns to the error, the buttons stay.
        std::size_t seen = p.statuses.size();
        QVERIFY(press());
        QVERIFY(toneCame("error", seen));
        QCOMPARE(p.statuses.back()["tone"].toString(), std::string("error"));
        QCOMPARE(buttons(p.statuses.back()), backupAndTest);

        // The right one typed in: untried again, then reached.
        seen = p.statuses.size();
        p.write(Json::Object {{"jsonrpc", "2.0"}, {"method", "settingsChanged"}, {"params", Json::Object {{"settings", settings("secret")}}}});
        QVERIFY(toneCame("idle", seen));
        seen = p.statuses.size();
        QVERIFY(press());
        QVERIFY(toneCame("busy", seen));
        QVERIFY(toneCame("ok", seen));
        QCOMPARE(p.statuses.back()["tone"].toString(), std::string("ok"));
        QVERIFY(p.statuses.back()["text"].toString().find("WebDAV") != std::string::npos);
        // How many are there (none), and still 测试连接: this Win顺 opens no launcher from the card.
        QVERIFY(QString::fromStdString(p.statuses.back()["text"].toString()).contains(u"还没有备份"_s));
        QCOMPARE(buttons(p.statuses.back()), backupAndTest);
        // Verified write-and-delete probe (tiny .winshun-probe-*.tmp), cleaned up,
        // and Win顺 was never asked to export a backup.
        QVERIFY(cloud.dav.isEmpty());
        QVERIFY(std::any_of(cloud.requests.cbegin(), cloud.requests.cend(),
            [](const QByteArray& r) { return r.startsWith("PUT /dav/WinShun/.winshun-probe-"); }));
        QVERIFY(std::any_of(cloud.requests.cbegin(), cloud.requests.cend(),
            [](const QByteArray& r) { return r.startsWith("DELETE /dav/WinShun/.winshun-probe-"); }));
        QVERIFY(p.tools.empty());
        QVERIFY(p.call("shutdown", Json::Object {}).isObject());
        QTRY_COMPARE(p.process.state(), QProcess::NotRunning);

        // A Win顺 whose card buttons can open the launcher (statusLinks): once
        // reached, 查看备份 instead, which shows the list there.
        cloud.dav.insert("WinShun-2026-11-12-194703-PC.zip", "first");
        Process links;
        QVERIFY(links.start(data.path(), settings("secret"), Json::Object {{"statusLinks", true}}));
        const auto linksTone = [&links](const std::string& tone) {
            return QTest::qWaitFor([&] {
                return std::any_of(links.statuses.begin(), links.statuses.end(), [&](const Json& s) { return s["tone"].toString() == tone; });
            }, 15000);
        };
        QVERIFY(linksTone("idle"));
        QCOMPARE(buttons(links.statuses.back()), backupAndTest);
        const Json shown = links.call("action", Json::Object {{"command", ""}, {"action", "test"}, {"trigger", "status"}});
        QVERIFY(shown.isObject());
        QVERIFY(linksTone("ok"));
        QVERIFY2(QString::fromStdString(links.statuses.back()["text"].toString()).contains(u"1 份备份，最新 2026-11-12 19:47"_s),
            links.statuses.back()["text"].toString().c_str());
        QCOMPARE(buttons(links.statuses.back()), (std::vector<std::string> {"backup", "list"}));
        const Json list = links.call("action", Json::Object {{"command", ""}, {"action", "list"}, {"trigger", "status"}});
        QCOMPARE(list["effects"].toArray().at(0)["type"].toString(), std::string("setQuery"));
        QCOMPARE(list["effects"].toArray().at(0)["text"].toString(), std::string("cloud "));
        QVERIFY(links.call("shutdown", Json::Object {}).isObject());
        QTRY_COMPARE(links.process.state(), QProcess::NotRunning);
    }

    void githubApiRequiresHttpsOutsideLoopbackAndSafeRedirect()
    {
        cb::Settings insecure;
        insecure.githubRepo = "me/backups";
        insecure.githubToken = "secret-token";
        insecure.githubApi = "http://example.invalid";
        auto gh = cb::githubTarget(insecure, true, nullptr);
        QVERIFY(gh != nullptr);
        std::vector<cb::Remote> listed;
        const cb::Outcome out = gh->list(listed);
        QVERIFY(!out.ok());
        QVERIFY(out.error.find("https://") != std::string::npos);

        // 1) Cross-origin GET 302 (e.g. AList -> CDN): follows redirect AND strips Authorization.
        QTcpServer cdn;
        QVERIFY(cdn.listen(QHostAddress::LocalHost));
        QByteArray cdnRequest;
        QObject::connect(&cdn, &QTcpServer::newConnection, &cdn, [&] {
            while (QTcpSocket* s = cdn.nextPendingConnection()) {
                QObject::connect(s, &QTcpSocket::readyRead, s, [s, &cdnRequest] {
                    cdnRequest += s->readAll();
                    if (cdnRequest.contains("\r\n\r\n")) {
                        s->write("HTTP/1.1 200 OK\r\nContent-Length: 7\r\nConnection: close\r\n\r\nPAYLOAD");
                        s->disconnectFromHost();
                    }
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        QTcpServer origin;
        QVERIFY(origin.listen(QHostAddress::LocalHost));
        QByteArray sameOriginFinalReq;
        QObject::connect(&origin, &QTcpServer::newConnection, &origin, [&] {
            while (QTcpSocket* s = origin.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                QObject::connect(s, &QTcpSocket::readyRead, s, [s, buf, &cdn, &sameOriginFinalReq] {
                    *buf += s->readAll();
                    if (!buf->contains("\r\n\r\n"))
                        return;
                    if (buf->startsWith("GET /download")) {
                        const QByteArray loc = "http://127.0.0.1:" + QByteArray::number(cdn.serverPort()) + "/blob";
                        s->write("HTTP/1.1 302 Found\r\nLocation: " + loc + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    } else if (buf->startsWith("PUT /cross")) {
                        const QByteArray loc = "http://127.0.0.1:" + QByteArray::number(cdn.serverPort()) + "/steal";
                        s->write("HTTP/1.1 307 Temporary Redirect\r\nLocation: " + loc + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    } else if (buf->startsWith("PUT /same-old")) {
                        s->write("HTTP/1.1 307 Temporary Redirect\r\nLocation: /same-new\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    } else if (buf->startsWith("PUT /same-new")) {
                        sameOriginFinalReq = *buf;
                        s->write("HTTP/1.1 201 Created\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
                    }
                    s->disconnectFromHost();
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });

        cb::Request getReq;
        getReq.method = "GET";
        getReq.url = "http://127.0.0.1:" + std::to_string(origin.serverPort()) + "/download";
        getReq.headers["Authorization"] = "Bearer secret-token";
        getReq.budgetMs = 5000;
        const cb::Response got = away([&] { return cb::send(getReq); });
        QCOMPARE(got.error, DWORD(0));
        QCOMPARE(got.status, DWORD(200));
        QCOMPARE(got.body, std::string("PAYLOAD"));
        QVERIFY(!cdnRequest.contains("Authorization"));
        QVERIFY(!cdnRequest.contains("secret-token"));

        // 2) Cross-origin PUT 307: must NOT follow to another host.
        cdnRequest.clear();
        cb::Request putCross;
        putCross.method = "PUT";
        putCross.url = "http://127.0.0.1:" + std::to_string(origin.serverPort()) + "/cross";
        putCross.headers["Authorization"] = "Bearer secret-token";
        putCross.body = "data";
        putCross.budgetMs = 5000;
        const cb::Response crossRes = away([&] { return cb::send(putCross); });
        QCOMPARE(crossRes.error, DWORD(0));
        QCOMPARE(crossRes.status, DWORD(307));
        QVERIFY(cdnRequest.isEmpty());

        // 3) Same-origin PUT 307: follows and keeps Authorization.
        cb::Request putSame;
        putSame.method = "PUT";
        putSame.url = "http://127.0.0.1:" + std::to_string(origin.serverPort()) + "/same-old";
        putSame.headers["Authorization"] = "Bearer secret-token";
        putSame.body = "data";
        putSame.budgetMs = 5000;
        const cb::Response sameRes = away([&] { return cb::send(putSame); });
        QCOMPARE(sameRes.error, DWORD(0));
        QCOMPARE(sameRes.status, DWORD(201));
        QVERIFY(sameOriginFinalReq.contains("Authorization: Bearer secret-token"));
    }

    void webdavUrlNormalization()
    {
        QCOMPARE(cb::resolveWebDavUrl("https://dav.jianguoyun.com/dav/"), std::string("https://dav.jianguoyun.com/dav/WinShun/"));
        QCOMPARE(cb::resolveWebDavUrl("https://dav.jianguoyun.com/dav"), std::string("https://dav.jianguoyun.com/dav/WinShun/"));
        QCOMPARE(cb::resolveWebDavUrl("https://dav.jianguoyun.com"), std::string("https://dav.jianguoyun.com/dav/WinShun/"));
        QCOMPARE(cb::resolveWebDavUrl("https://dav.jianguoyun.com/dav/Custom"), std::string("https://dav.jianguoyun.com/dav/Custom/"));
        QCOMPARE(cb::resolveWebDavUrl("https://dav.jianguoyun.com/dav/", "My\\Backups/Win顺"),
            std::string("https://dav.jianguoyun.com/dav/My/Backups/Win%E9%A1%BA/"));
        QCOMPARE(cb::resolveWebDavUrl("davs://nas:5006/dav", "/../Backups/./WinShun/"),
            std::string("https://nas:5006/dav/Backups/WinShun/"));
        QCOMPARE(cb::resolveWebDavUrl("webdav://192.168.1.5:5244/dav/Disk"),
            std::string("http://192.168.1.5:5244/dav/Disk/"));
        QVERIFY(cb::isWebDavMultistatus("<D:multistatus xmlns:D=\"DAV:\"></D:multistatus>"));
        QVERIFY(cb::isWebDavMultistatus("<?xml version=\"1.0\"?><multistatus xmlns=\"DAV:\"/>"));
        QVERIFY(!cb::isWebDavMultistatus("<!DOCTYPE html><html><body>Login</body></html>"));
    }

    void webdavRejectsFalseGreenLights()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* s = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                QObject::connect(s, &QTcpSocket::readyRead, s, [s, buf] {
                    *buf += s->readAll();
                    const qsizetype head = buf->indexOf("\r\n\r\n");
                    if (head < 0)
                        return;
                    const QList<QByteArray> lines = buf->first(head).split('\n');
                    qsizetype len = 0;
                    for (qsizetype i = 1; i < lines.size(); ++i) {
                        if (lines[i].toLower().startsWith("content-length:"))
                            len = lines[i].mid(15).trimmed().toLongLong();
                    }
                    if (buf->size() < head + 4 + len)
                        return;
                    const QList<QByteArray> start = lines[0].trimmed().split(' ');
                    const QByteArray method = start.value(0);
                    const QByteArray path = start.value(1);
                    buf->remove(0, head + 4 + len);
                    const auto reply = [&](int code, const QByteArray& body = {}, const QByteArray& ct = "text/plain") {
                        s->write("HTTP/1.1 " + QByteArray::number(code) + " X\r\nContent-Type: " + ct
                            + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    };
                    if (path.startsWith("/html/")) {
                        // Case 1: regular webpage returns 200 HTML to PROPFIND.
                        return reply(200, "<html><body>Not WebDAV</body></html>", "text/html");
                    }
                    if (path.startsWith("/no-mkcol/")) {
                        // Case 2: PROPFIND 404, MKCOL 405 (endpoint doesn't support MKCOL).
                        return reply(method == "MKCOL" ? 405 : 404);
                    }
                    if (path.startsWith("/readonly-root/")) {
                        // Case 3: virtual root (e.g. AList /dav/) returns 207 to PROPFIND, 404 to PUT.
                        if (method == "PROPFIND")
                            return reply(207, "<?xml version=\"1.0\"?><d:multistatus xmlns:d=\"DAV:\"></d:multistatus>", "application/xml");
                        return reply(404, "storage not found");
                    }
                    reply(404);
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        const std::string base = "http://127.0.0.1:" + std::to_string(server.serverPort());
        std::vector<cb::Remote> out;

        // 1) 200 HTML must NOT pass as WebDAV.
        cb::Settings s1;
        s1.webdavUrl = base + "/html/";
        const cb::Outcome o1 = away([&] { return cb::webdavTarget(s1, true, nullptr)->verify(out); });
        QVERIFY(!o1.ok());
        QVERIFY2(QString::fromStdString(o1.error).contains(u"不是 WebDAV"_s), o1.error.c_str());

        // 2) PROPFIND 404 + MKCOL 405 must NOT pass as "folder exists".
        cb::Settings s2;
        s2.webdavUrl = base + "/no-mkcol/";
        const cb::Outcome o2 = away([&] { return cb::webdavTarget(s2, true, nullptr)->verify(out); });
        QVERIFY(!o2.ok());
        QVERIFY2(QString::fromStdString(o2.error).contains(u"405"_s), o2.error.c_str());

        // 3) PROPFIND 207 + PUT 404 (unwritable root) MUST be caught during verify().
        cb::Settings s3;
        s3.webdavUrl = base + "/readonly-root/";
        const cb::Outcome o3 = away([&] { return cb::webdavTarget(s3, true, nullptr)->verify(out); });
        QVERIFY(!o3.ok());
        QVERIFY2(QString::fromStdString(o3.error).contains(u"不能写入"_s) && QString::fromStdString(o3.error).contains(u"404"_s),
            o3.error.c_str());
    }

    void webdavRecursiveMkcolAndPutRecovery()
    {
        QSet<QByteArray> folders {"/dav/"};
        QMap<QByteArray, QByteArray> files;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* s = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                QObject::connect(s, &QTcpSocket::readyRead, s, [s, buf, &folders, &files] {
                    *buf += s->readAll();
                    for (;;) {
                        const qsizetype head = buf->indexOf("\r\n\r\n");
                        if (head < 0)
                            return;
                        const QList<QByteArray> lines = buf->first(head).split('\n');
                        qsizetype len = 0;
                        for (qsizetype i = 1; i < lines.size(); ++i) {
                            if (lines[i].toLower().startsWith("content-length:"))
                                len = lines[i].mid(15).trimmed().toLongLong();
                        }
                        if (buf->size() < head + 4 + len)
                            return;
                        const QList<QByteArray> start = lines[0].trimmed().split(' ');
                        const QByteArray method = start.value(0);
                        const QByteArray path = start.value(1);
                        const QByteArray body = buf->mid(head + 4, len);
                        buf->remove(0, head + 4 + len);
                        const auto reply = [&](int code, const QByteArray& b = {}, const QByteArray& ct = "application/xml") {
                            s->write("HTTP/1.1 " + QByteArray::number(code) + " X\r\nContent-Type: " + ct
                                + "\r\nContent-Length: " + QByteArray::number(b.size()) + "\r\n\r\n" + b);
                        };
                        const auto parentOf = [](QByteArray p) {
                            while (p.size() > 1 && p.endsWith('/'))
                                p.chop(1);
                            const qsizetype slash = p.lastIndexOf('/');
                            return slash <= 0 ? QByteArray("/") : p.first(slash + 1);
                        };
                        if (method == "PROPFIND") {
                            const QByteArray norm = path.endsWith('/') ? path : path + '/';
                            if (!folders.contains(norm)) {
                                reply(404);
                                continue;
                            }
                            reply(207, "<?xml version=\"1.0\"?><d:multistatus xmlns:d=\"DAV:\"></d:multistatus>");
                            continue;
                        }
                        if (method == "MKCOL") {
                            const QByteArray norm = path.endsWith('/') ? path : path + '/';
                            if (folders.contains(norm)) {
                                reply(405);
                                continue;
                            }
                            if (!folders.contains(parentOf(norm))) {
                                reply(409); // RFC 4918: parent missing
                                continue;
                            }
                            folders.insert(norm);
                            reply(201);
                            continue;
                        }
                        if (method == "PUT") {
                            if (!folders.contains(parentOf(path))) {
                                reply(409);
                                continue;
                            }
                            files[path] = body;
                            reply(201);
                            continue;
                        }
                        if (method == "DELETE") {
                            files.remove(path);
                            reply(204);
                            continue;
                        }
                        reply(405);
                    }
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });

        cb::Settings settings;
        settings.webdavUrl = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/dav/";
        settings.webdavPath = "a/b/WinShun";
        const auto target = cb::webdavTarget(settings, true, nullptr);
        std::vector<cb::Remote> out;
        // Recursive MKCOL creates /dav/a/, /dav/a/b/, /dav/a/b/WinShun/ and verify() succeeds.
        const cb::Outcome ok = away([&] { return target->verify(out); });
        QVERIFY2(ok.ok(), ok.error.c_str());
        QVERIFY(folders.contains("/dav/a/"));
        QVERIFY(folders.contains("/dav/a/b/"));
        QVERIFY(folders.contains("/dav/a/b/WinShun/"));
        QVERIFY(files.isEmpty()); // probe file cleaned up

        // Folder deleted externally before PUT: upload() recreates it recursively and retries PUT.
        folders.remove("/dav/a/b/WinShun/");
        folders.remove("/dav/a/b/");
        const cb::Outcome uploaded = away([&] { return target->upload("WinShun-2026-11-12-194703-PC.zip", "zipdata"); });
        QVERIFY2(uploaded.ok(), uploaded.error.c_str());
        QCOMPARE(files.value("/dav/a/b/WinShun/WinShun-2026-11-12-194703-PC.zip"), QByteArray("zipdata"));
    }

    void streamingUploadProgressAndRetry()
    {
        qputenv("WINSHUN_TEST_RETRY_MS", "10");
        struct Cleanup {
            ~Cleanup() { qunsetenv("WINSHUN_TEST_RETRY_MS"); }
        } cleanup;

        int putAttempts = 0;
        QByteArray stored;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* s = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                QObject::connect(s, &QTcpSocket::readyRead, s, [s, buf, &putAttempts, &stored] {
                    *buf += s->readAll();
                    for (;;) {
                        const qsizetype head = buf->indexOf("\r\n\r\n");
                        if (head < 0)
                            return;
                        const QList<QByteArray> lines = buf->first(head).split('\n');
                        qsizetype len = 0;
                        for (qsizetype i = 1; i < lines.size(); ++i) {
                            if (lines[i].toLower().startsWith("content-length:"))
                                len = lines[i].mid(15).trimmed().toLongLong();
                        }
                        if (buf->size() < head + 4 + len)
                            return;
                        const QList<QByteArray> start = lines[0].trimmed().split(' ');
                        const QByteArray method = start.value(0);
                        const QByteArray body = buf->mid(head + 4, len);
                        buf->remove(0, head + 4 + len);
                        if (method == "PUT") {
                            ++putAttempts;
                            if (putAttempts == 1) {
                                s->write("HTTP/1.1 503 Busy\r\nRetry-After: 1\r\nContent-Length: 0\r\n\r\n");
                                continue;
                            }
                            stored = body;
                            s->write("HTTP/1.1 201 Created\r\nContent-Length: 0\r\n\r\n");
                            continue;
                        }
                        if (method == "GET") {
                            s->write("HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\nContent-Length: "
                                + QByteArray::number(stored.size()) + "\r\n\r\n" + stored);
                            continue;
                        }
                        s->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
                    }
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });

        // Write a >200 KB file (>3 chunks of 64 KB) to exercise streaming WinHttpWriteData.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(u"big.zip"_s);
        const QByteArray payload = QByteArray("0123456789ABCDEF").repeated(15000); // 240 KB
        QFile f(filePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(payload), payload.size());
        f.close();

        cb::Settings settings;
        settings.webdavUrl = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/dav/WinShun/";
        const auto target = cb::webdavTarget(settings, true, nullptr);

        int uploadTicks = 0;
        std::uint64_t uploadLast = 0;
        const cb::Outcome up = away([&] {
            return target->uploadFile("WinShun-2026-11-12-194703-PC.zip", QDir::toNativeSeparators(filePath).toStdString(), {},
                [&](std::uint64_t done, std::uint64_t total) {
                    QCOMPARE(total, static_cast<std::uint64_t>(payload.size()));
                    ++uploadTicks;
                    uploadLast = done;
                });
        });
        QVERIFY2(up.ok(), up.error.c_str());
        QCOMPARE(putAttempts, 2); // retried after 503
        QCOMPARE(stored, payload);
        QVERIFY(uploadTicks >= 3);
        QCOMPARE(uploadLast, static_cast<std::uint64_t>(payload.size()));

        std::string downloaded;
        std::uint64_t downLast = 0;
        const cb::Outcome down = away([&] {
            return target->download({"WinShun-2026-11-12-194703-PC.zip", payload.size(), ""}, downloaded,
                [&](std::uint64_t done, std::uint64_t total) {
                    QCOMPARE(total, static_cast<std::uint64_t>(payload.size()));
                    downLast = done;
                });
        });
        QVERIFY2(down.ok(), down.error.c_str());
        QCOMPARE(QByteArray::fromStdString(downloaded), payload);
        QCOMPARE(downLast, static_cast<std::uint64_t>(payload.size()));
    }

    void githubVerifyDetectsReadOnlyToken()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int putCount = 0;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* s = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                QObject::connect(s, &QTcpSocket::readyRead, s, [s, buf, &putCount] {
                    *buf += s->readAll();
                    if (!buf->contains("\r\n\r\n"))
                        return;
                    if (buf->startsWith("PUT "))
                        ++putCount;
                    if (buf->startsWith("GET /repos/me/backups ")) {
                        const QByteArray body = R"({"private":true,"permissions":{"pull":true,"push":false}})";
                        s->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                            + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    } else {
                        s->write("HTTP/1.1 404 Not Found\r\nContent-Length: 2\r\n\r\n{}");
                    }
                    buf->clear();
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        cb::Settings s;
        s.githubRepo = "me/backups";
        s.githubToken = "ro-token";
        s.githubApi = "http://127.0.0.1:" + std::to_string(server.serverPort());
        std::vector<cb::Remote> out;
        const cb::Outcome res = away([&] { return cb::githubTarget(s, true, nullptr)->verify(out); });
        QVERIFY(!res.ok());
        QVERIFY2(QString::fromStdString(res.error).contains(u"没有写入权限"_s), res.error.c_str());
        QCOMPARE(putCount, 0); // never makes junk commits on GitHub
    }
};

QTEST_GUILESS_MAIN(TestCloudBackup)
#include "tst_cloudbackup.moc"
