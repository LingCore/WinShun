#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <functional>
#include <utility>

namespace ws::http {

struct Response {
    int status = 0; // HTTP status; 0 when no answer came
    QByteArray body;
    unsigned long error = 0; // Win32 / WinHTTP error code when status is 0
    QString finalUrl; // where the redirects led
    QString contentType; // as sent ("text/javascript; charset=gbk"); empty when none
    qint64 contentLength = -1; // as sent; -1 when none
    QString etag; // as sent, quotes included; for an If-None-Match next time
};

// Own: a WinHTTP session per call, which pays for its connection and TLS
// handshake each time (an icon, an update check: now and then). Shared: one
// session kept for the life of Win顺, whose connections stay open between
// calls: search suggestions ask the same host at every pause in typing, and
// a reused connection answers in tens of milliseconds instead of hundreds.
enum class Session { Own, Shared };

// Which proxy the requests go through (设置 › 常规 › 网络代理, GitHub #84).
// System: what Windows has (the proxy of its settings, a PAC script, the
// automatic detection: WinHTTP's automatic proxy). None: none, whatever the
// system has. Named: `server` ("127.0.0.1:7890", see proxy::parse), an HTTP
// proxy; WinHTTP has no SOCKS. Meant for every request the app makes, by
// WinHTTP: the plugin library, the update check, site icons, search
// suggestions. Applies from the next request on, without a restart.
enum class Proxy { System, None, Named };
void setProxy(Proxy mode, const QString& server = {});
QString proxyServer(); // the named proxy now in use ("127.0.0.1:7890"); empty for the others
// For a diagnostics package ("it downloads without the proxy, not with it",
// GitHub #594): which of the three is in use, and what Windows itself has
// set (a proxy, a script, automatic detection; whether the proxy is a
// program on this computer). No address and no name of any of them.
QJsonObject proxyFacts();

// Hears how much of the body has come, after each piece read; false stops
// the call, which then ends with no answer (error ERROR_CANCELLED).
using Progress = std::function<bool(qint64 received)>;
// Takes each piece of the body as it comes; false stops the call likewise.
using Sink = std::function<bool(const char* data, qsizetype size)>;

// A blocking GET through WinHTTP: the system's TLS and proxy settings (a
// proxy many users need to reach GitHub), and no TLS plugin for Qt Network
// to ship. Redirects are followed. Run it off the GUI thread. The body stops
// at `maxBytes` (0: no limit). `timeoutMs` is each step's (resolving,
// connecting, sending, waiting for the answer), not the whole call's.
Response get(const QString& url, const QList<std::pair<QString, QString>>& headers, int timeoutMs = 20000,
    qsizetype maxBytes = 0, Session session = Session::Own, const Progress& progress = {});

// The same GET for a download: the body goes to `sink` as it comes instead
// of into Response::body (an update package, written to its file), and only
// with an answer of 2xx. More than `maxBytes` (also a Content-Length above
// it) stops the call with ERROR_FILE_TOO_LARGE. A session of its own.
// `onlyStatus`: the one answer whose body is taken (206 for the rest of a
// file asked with a Range header: a server that sends the whole file again
// with 200 is not written after what is already there); 0: any 2xx.
Response download(const QString& url, const QList<std::pair<QString, QString>>& headers, int timeoutMs,
    qint64 maxBytes, const Sink& sink, int onlyStatus = 0);

// The same GET for a caller that wants only the start of the body (a page's
// head): `sink` takes each piece as soon as it has arrived, not gathered
// into large blocks as a download's are, and ends the call by answering
// false once it has enough (the answer then has its status and
// Content-Type, with error ERROR_CANCELLED). No limit but the sink's own.
Response stream(const QString& url, const QList<std::pair<QString, QString>>& headers, int timeoutMs, const Sink& sink);

// A blocking POST of `body` (give its Content-Type in `headers`), in a session
// of its own. Redirects are not followed: a 3xx is the answer.
Response post(const QString& url, const QList<std::pair<QString, QString>>& headers, const QByteArray& body,
    int timeoutMs = 20000, qsizetype maxBytes = 1 << 16);

} // namespace ws::http
