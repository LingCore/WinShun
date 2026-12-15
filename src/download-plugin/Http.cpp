#include "Http.h"
#include "Transfer.h"

#include <QAuthenticator>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>

#include <QMutex>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <utility>

using namespace Qt::StringLiterals;

namespace downloads {
namespace {

HINTERNET openSession(DWORD proxy)
{
    const auto session = WinHttpOpen(L"WinShun-Downloads/1.1", proxy, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    if (session) {
        DWORD limit = 4 * 32; // four jobs, up to 32 requests each
        WinHttpSetOption(session, WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &limit, sizeof limit);
        WinHttpSetTimeouts(session, 15000, 15000, 30000, 30000);
    }
    return session;
}

HINTERNET session(const QString& host, bool forceDirect)
{
    static const auto proxy = openSession(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY);
    static const auto direct = openSession(WINHTTP_ACCESS_TYPE_NO_PROXY);
    return forceDirect || host == u"localhost" || host == u"127.0.0.1" || host == u"::1" ? direct : proxy;
}

} // namespace

// WinHTTP can still own the buffer after cancellation. Only its final
// HANDLE_CLOSING callback frees the context. Queued calls are tied to Http.
struct Http::Context {
    QMutex mutex;
    Http* target = nullptr;
    unsigned generation = 0;
    std::array<char, 128 * 1024> buffer;

    static void CALLBACK callback(HINTERNET, DWORD_PTR value, DWORD event, void* info, DWORD size) noexcept
    {
        auto* self = reinterpret_cast<Context*>(value);
        if (!self)
            return;
        if (event == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
            delete self;
            return;
        }
        try {
            if (event == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
                size = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
            else if (event == WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE)
                size = *static_cast<DWORD*>(info);
            QMutexLocker lock(&self->mutex);
            if (auto* request = self->target)
                QMetaObject::invokeMethod(request, [request, event, size, generation = self->generation] {
                    if (request->m_generation == generation)
                        request->complete(event, size);
                }, Qt::QueuedConnection);
        } catch (...) {
            // The inactivity timer will end the request.
        }
    }
};

Http::Http(QObject* parent, const Proxy& proxy) : QObject(parent), m_proxy(proxy)
{
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(30000);
    connect(&m_timeout, &QTimer::timeout, this, [this] { finish(ERROR_WINHTTP_TIMEOUT); });
}

Http::~Http()
{
    cancel();
}

void Http::cancel()
{
    ++m_generation;
    m_timeout.stop();
    if (auto* reply = std::exchange(m_reply, nullptr)) {
        reply->disconnect(this);
        reply->manager()->deleteLater();
        if (!reply->isFinished())
            reply->abort();
    }
    if (auto* context = std::exchange(m_context, nullptr)) {
        QMutexLocker lock(&context->mutex);
        context->target = nullptr;
    }
    if (m_request)
        WinHttpCloseHandle(std::exchange(m_request, nullptr));
    if (m_connection)
        WinHttpCloseHandle(std::exchange(m_connection, nullptr));
}

void Http::finish(DWORD error)
{
    cancel();
    emit finished(error);
}

void Http::started(bool ok)
{
    if (!ok) {
        const DWORD error = GetLastError();
        if (error != ERROR_IO_PENDING)
            return finish(error);
    }
    m_timeout.start();
}

void Http::get(const QUrl& url, const QString& range, const QString& validator)
{
    m_url = url;
    m_range = range;
    m_validator = validator;
    send();
}

bool Http::redirect(int status)
{
    if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)
        return false;
    const auto location = header(WINHTTP_QUERY_LOCATION);
    const auto next = parseLink(m_url.resolved(QUrl::fromEncoded(location.toUtf8())).toString(QUrl::FullyEncoded));
    if (location.isEmpty() || !next.isValid() || ++m_redirects > 10 || (m_url.scheme() == u"https" && next.scheme() != u"https")) {
        finish(ERROR_WINHTTP_REDIRECT_FAILED);
        return true;
    }
    cancel();
    m_url = next;
    send();
    return true;
}

// A separate manager per active stream avoids Qt's shared per-host connection
// cap. Never share credentials, cookies or sockets across proxy boundaries.
void Http::viaProxy()
{
    auto* manager = new QNetworkAccessManager(this);
    const QNetworkProxy proxy(m_proxy.socks ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy,
        m_proxy.host, m_proxy.port, m_proxy.user, m_proxy.password);
    manager->setProxy(proxy);
    connect(manager, &QNetworkAccessManager::proxyAuthenticationRequired, manager,
        [proxy, tried = false](const QNetworkProxy& challenge, QAuthenticator* auth) mutable {
            if (!tried && !proxy.user().isEmpty() && challenge.hostName() == proxy.hostName() && challenge.port() == proxy.port()) {
                tried = true;
                auth->setUser(proxy.user());
                auth->setPassword(proxy.password());
            }
        });
    QNetworkRequest req(m_url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    req.setRawHeader("User-Agent", "WinShun-Downloads/1.1");
    req.setRawHeader("Accept-Encoding", "identity");
    if (!m_range.isEmpty())
        req.setRawHeader("Range", "bytes=" + m_range.toLatin1());
    if (!m_validator.isEmpty())
        req.setRawHeader("If-Range", m_validator.toLatin1());
    m_timeout.start();
    auto* reply = m_reply = manager->get(req);
    reply->setReadBufferSize(128 * 1024);
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply, sent = false]() mutable {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (m_reply != reply || sent || !status)
            return;
        sent = true;
        if (!redirect(status))
            emit headers(status);
    });
    const auto drain = [this, reply] {
        while (m_reply == reply && reply->bytesAvailable()) {
            const auto chunk = reply->read(128 * 1024);
            if (chunk.isEmpty())
                break;
            m_timeout.start();
            emit data(chunk);
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, drain);
    connect(reply, &QNetworkReply::finished, this, [this, reply, drain] {
        drain();
        if (m_reply != reply)
            return;
        const auto error = reply->error();
        finish(error == QNetworkReply::NoError ? 0 : error == QNetworkReply::SslHandshakeFailedError
            ? ERROR_WINHTTP_SECURE_FAILURE : ERROR_WINHTTP_CANNOT_CONNECT);
    });
}

QString Http::routeName(bool zh) const
{
    switch (m_proxy.route(m_url.host())) {
    case Proxy::Custom: return m_proxy.socks ? u"SOCKS5"_s : u"HTTP"_s;
    case Proxy::Direct: return zh ? u"直连"_s : u"Direct"_s;
    default: return zh ? u"跟随系统"_s : u"System"_s;
    }
}

void Http::send()
{
    const auto& url = m_url;
    const auto& range = m_range;
    const auto& validator = m_validator;
    const auto route = m_proxy.route(url.host());
    if (route == Proxy::Blocked)
        return finish(ERROR_WINHTTP_INVALID_URL);
    if (route == Proxy::Custom)
        return viaProxy();
    const bool secure = url.scheme() == u"https";
    const auto host = url.host(QUrl::FullyEncoded);
    m_connection = WinHttpConnect(session(host, route == Proxy::Direct), qUtf16Printable(host), static_cast<INTERNET_PORT>(url.port(secure ? 443 : 80)), 0);
    if (!m_connection)
        return finish(GetLastError());
    QString path = url.path(QUrl::FullyEncoded);
    if (path.isEmpty())
        path = u"/"_s;
    if (url.hasQuery())
        path += u'?' + url.query(QUrl::FullyEncoded);
    m_request = WinHttpOpenRequest(m_connection, L"GET", qUtf16Printable(path), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_ESCAPE_DISABLE | (secure ? WINHTTP_FLAG_SECURE : 0));
    if (!m_request)
        return finish(GetLastError());

    DWORD disable = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(m_request, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof disable))
        return finish(GetLastError());
    auto* context = new Context;
    context->target = this;
    context->generation = m_generation;
    DWORD_PTR value = reinterpret_cast<DWORD_PTR>(context);
    if (!WinHttpSetOption(m_request, WINHTTP_OPTION_CONTEXT_VALUE, &value, sizeof value)
        || WinHttpSetStatusCallback(m_request, Context::callback, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0)
            == WINHTTP_INVALID_STATUS_CALLBACK) {
        const DWORD error = GetLastError();
        delete context;
        return finish(error);
    }
    m_context = context;
    QString fields = u"Accept-Encoding: identity\r\n"_s;
    if (!range.isEmpty())
        fields += u"Range: bytes="_s + range + u"\r\n"_s;
    if (!validator.isEmpty())
        fields += u"If-Range: "_s + validator + u"\r\n"_s;
    started(WinHttpSendRequest(m_request, qUtf16Printable(fields), static_cast<DWORD>(fields.size()), nullptr, 0, 0, value));
}

QString Http::header(DWORD field) const
{
    if (m_reply) {
        const char* name = nullptr;
        switch (field) {
        case WINHTTP_QUERY_LOCATION: name = "Location"; break;
        case WINHTTP_QUERY_CONTENT_LENGTH: name = "Content-Length"; break;
        case WINHTTP_QUERY_CONTENT_TYPE: name = "Content-Type"; break;
        case WINHTTP_QUERY_CONTENT_DISPOSITION: name = "Content-Disposition"; break;
        case WINHTTP_QUERY_CONTENT_RANGE: name = "Content-Range"; break;
        case WINHTTP_QUERY_CONTENT_ENCODING: name = "Content-Encoding"; break;
        case WINHTTP_QUERY_ETAG: name = "ETag"; break;
        case WINHTTP_QUERY_LAST_MODIFIED: name = "Last-Modified"; break;
        default: return {};
        }
        return QString::fromLatin1(m_reply->rawHeader(name)).trimmed();
    }
    wchar_t text[4096];
    DWORD length = sizeof text;
    if (!WinHttpQueryHeaders(m_request, field, WINHTTP_HEADER_NAME_BY_INDEX, text, &length, WINHTTP_NO_HEADER_INDEX))
        return {};
    return QString::fromWCharArray(text, length / sizeof(wchar_t)).trimmed();
}

void Http::complete(DWORD event, DWORD size)
{
    if (!m_request)
        return;
    if (event == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
        return finish(size);
    if (event == WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE)
        return started(WinHttpReceiveResponse(m_request, nullptr));
    if (event == WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE) {
        const int status = header(WINHTTP_QUERY_STATUS_CODE).toInt();
        if (redirect(status))
            return;
        emit headers(status);
    } else if (event == WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE) {
        if (!size)
            return finish(0);
        const auto count = std::min(size, DWORD(m_context->buffer.size()));
        return started(WinHttpReadData(m_request, m_context->buffer.data(), count, nullptr));
    } else if (event == WINHTTP_CALLBACK_STATUS_READ_COMPLETE) {
        if (!size)
            return finish(0);
        emit data(QByteArrayView(m_context->buffer.data(), size));
    } else {
        return;
    }
    // A fixed-size read can wait for the whole buffer on a slow connection.
    // Commit what is already available so a pause keeps those bytes too.
    if (m_request)
        started(WinHttpQueryDataAvailable(m_request, nullptr));
}

} // namespace downloads
