#include "PageRead.h"

#include "platform/Http.h"

#include <QElapsedTimer>
#include <QLocale>
#include <QLoggingCategory>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::linkpage {

namespace {

// A page's title is in its head, which is all that is read of it (the rest
// can take many seconds to come), and no more than this much of a page that
// never ends its head; a site that does not answer in this time is not
// waited for.
constexpr qsizetype kPageBytes = 512 * 1024;
constexpr int kPageTimeoutMs = 8000;

} // namespace

// As a browser would be given it: sites answer a program that names itself
// otherwise with a page that says nothing (微信's articles: a check for robots).
Page fetch(const QString& address, const char* who)
{
    QElapsedTimer clock;
    clock.start();
    QByteArray body;
    // Enough of it has come: the head has ended, or both of what is looked
    // for first are there whole (微信's articles: 18 KB into a head of 470 KB).
    const auto enough = [&body] {
        const QByteArray came = body.toLower();
        if (came.contains("</head") || came.contains("<body"))
            return true;
        const qsizetype title = came.indexOf("og:title");
        const qsizetype summary = came.indexOf("og:description");
        return title >= 0 && summary >= 0 && came.indexOf('>', std::max(title, summary)) >= 0;
    };
    const http::Response r = http::stream(address,
        {{u"User-Agent"_s, u"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                           u"Chrome/131.0.0.0 Safari/537.36"_s},
            {u"Accept"_s, u"text/html,application/xhtml+xml;q=0.9,*/*;q=0.5"_s},
            {u"Accept-Language"_s, QLocale().uiLanguages().value(0, u"zh-CN"_s) + u",zh;q=0.8,en;q=0.6"_s}},
        kPageTimeoutMs, [&](const char* data, qsizetype size) {
            body.append(data, size);
            return body.size() < kPageBytes && !enough(); // false: the read ends here
        });
    const bool html = r.contentType.isEmpty() || r.contentType.contains(u"html", Qt::CaseInsensitive);
    const Page page = r.status == 200 && html ? read(body, r.contentType) : Page();
    qInfo().noquote() << u"%1: a page read in %2 ms (%3, %4 bytes, title %5, summary %6)"_s.arg(QLatin1StringView(who))
            .arg(clock.elapsed())
            .arg(r.status != 0 ? u"HTTP %1"_s.arg(r.status) : u"error %1"_s.arg(r.error))
            .arg(body.size())
            .arg(page.title.isEmpty() ? u"no"_s : u"yes"_s, page.summary.isEmpty() ? u"no"_s : u"yes"_s);
    return page;
}

} // namespace ws::linkpage
