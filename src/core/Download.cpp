#include "Download.h"

#include "DiagnosticLog.h"
#include "GitHubMirrors.h"

#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QUrl>

#include <windows.h>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::download {
namespace {
bool isWeb(const QUrl& url) { return url.scheme() == u"https" || url.scheme() == u"http"; }

bool publicGitHubFile(const QUrl& url)
{
    if (!url.isValid() || url.scheme() != u"https" || !url.userInfo().isEmpty()
        || url.hasQuery() || url.hasFragment() || url.port(-1) != -1)
        return false;
    const QStringList path = url.path().split(u'/', Qt::SkipEmptyParts);
    return (url.host() == u"github.com" && path.size() >= 6 && path[2] == u"releases" && path[3] == u"download")
        || (url.host() == u"raw.githubusercontent.com" && path.size() >= 4);
}

Fetched readFile(const QString& source, qint64 maxBytes, const Progress& progress)
{
    const QUrl url(source);
    QFile file(url.isLocalFile() ? url.toLocalFile() : source);
    if (!file.open(QIODevice::ReadOnly))
        return {0, {}, static_cast<unsigned long>(file.exists() ? ERROR_ACCESS_DENIED : ERROR_FILE_NOT_FOUND)};
    Fetched result;
    constexpr qint64 pieceSize = 64 * 1024;
    while (maxBytes <= 0 || result.body.size() < maxBytes) {
        const qint64 wanted = maxBytes > 0 ? std::min(pieceSize, maxBytes - result.body.size()) : pieceSize;
        const QByteArray piece = file.read(wanted);
        if (piece.isEmpty()) {
            if (file.error() != QFileDevice::NoError)
                return {0, {}, ERROR_READ_FAULT};
            break;
        }
        result.body += piece;
        if (progress && !progress(result.body.size()))
            return {0, {}, ERROR_CANCELLED};
    }
    result.status = 200;
    return result;
}
}

QStringList sources(const QString& source, const QStringList& preferred)
{
    QStringList result = preferred;
    if (preferred.isEmpty() && publicGitHubFile(QUrl(source, QUrl::StrictMode))) {
        for (const auto prefix : kGitHubMirrors)
            result.append(QString::fromLatin1(prefix.data(), static_cast<qsizetype>(prefix.size())) + source);
    }
    result.removeAll(source);
    result.append(source);
    result.removeDuplicates();
    return result;
}

bool tooSlow(qint64 received, qint64 elapsedMs)
{
    return elapsedMs > 30000 && static_cast<double>(received) * 1000 / elapsedMs < 16 * 1024;
}

Fetched fetch(const QString& source, qint64 maxBytes, const Fetcher& web, const Progress& progress, const Validator& accept)
{
    if (progress && !progress(0))
        return {0, {}, ERROR_CANCELLED};
    if (!isWeb(QUrl(source))) {
        Fetched local = readFile(source, maxBytes, progress);
        if (local.status == 200 && accept && !accept(local.body))
            local.error = ERROR_CRC;
        return local;
    }
    return fetchFrom(sources(source), maxBytes, web, progress, accept);
}

Fetched fetchFrom(const QStringList& urls, qint64 maxBytes, const Fetcher& web, const Progress& progress, const Validator& accept)
{
    if (!web || urls.isEmpty())
        return {0, {}, ERROR_NOT_SUPPORTED};
    if (progress && !progress(0))
        return {0, {}, ERROR_CANCELLED};
    // What each download came to goes where a diagnostics package carries
    // it (GitHub #603: "plugin updates fail", then "slow without a proxy",
    // said nothing of which of the relays and GitHub was tried, what each
    // answered and how fast the one that gave the file was; only the last
    // answer reaches the caller). One event for the file, the sources that
    // did not give it in it; not lines in the log, where an info line is
    // not written and the caller has its own warning when all failed. The
    // file's name and the hosts: all public. Not one the user gave up.
    const QString name = QUrl(urls.last()).fileName();
    QJsonArray failures;
    const auto failed = [&](qsizetype i, const QString& why, qint64 received, qint64 elapsedMs) {
        failures.append(QJsonObject {{u"from"_s, QUrl(urls[i]).host()}, {u"why"_s, why}, {u"bytes"_s, received}, {u"ms"_s, elapsedMs}});
    };
    const auto record = [&](qsizetype from, qint64 bytes, qint64 elapsedMs) {
        QJsonObject details {{u"file"_s, name}, {u"ok"_s, from >= 0}, {u"sources"_s, urls.size()}};
        if (from >= 0) {
            details.insert(u"from"_s, QUrl(urls[from]).host());
            details.insert(u"source"_s, from + 1);
            details.insert(u"bytes"_s, bytes);
            details.insert(u"ms"_s, elapsedMs);
        }
        if (!failures.isEmpty())
            details.insert(u"failed"_s, failures);
        diagnostics::record(u"download"_s, std::move(details));
    };
    Fetched result;
    for (qsizetype i = 0; i < urls.size(); ++i) {
        if (progress && !progress(0))
            return {0, {}, ERROR_CANCELLED};
        bool cancelled = false;
        bool slow = false;
        qint64 got = 0;
        QElapsedTimer timer;
        timer.start();
        result = web(urls[i], maxBytes, [&](qint64 received) {
            if (progress && !progress(received)) {
                cancelled = true;
                return false;
            }
            got = received;
            slow = i + 1 < urls.size() && tooSlow(received, timer.elapsed());
            return !slow;
        });
        if (cancelled || (!slow && result.error == ERROR_CANCELLED))
            return {0, {}, ERROR_CANCELLED};
        if (slow) {
            failed(i, u"was too slow"_s, got, timer.elapsed());
            continue;
        }
        if (result.status == 200 && result.error == 0) {
            if (!accept || accept(result.body)) {
                record(i, result.body.size(), timer.elapsed());
                return result;
            }
            result.error = ERROR_CRC;
            failed(i, u"gave something else (wrong size, digest or content)"_s, result.body.size(), timer.elapsed());
            continue;
        }
        failed(i, u"failed: status %1, error %2"_s.arg(result.status).arg(result.error), std::max<qint64>(got, result.body.size()), timer.elapsed());
    }
    record(-1, 0, 0);
    return result;
}

} // namespace ws::download
