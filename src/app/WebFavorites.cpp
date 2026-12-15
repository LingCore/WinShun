#include "WebFavorites.h"

#include "platform/PageRead.h"

#include <QCoreApplication>
#include <QPointer>

#include <thread>
#include <utility>

namespace ws::webfavorites {

namespace {

PageReader& pageReader()
{
    static PageReader reader;
    return reader;
}

} // namespace

void setPageReader(PageReader reader)
{
    pageReader() = std::move(reader);
}

void readTitle(const QString& url, QObject* context, std::function<void(const QString& title)> done)
{
    PageReader reader = pageReader()
        ? pageReader()
        : PageReader([](const QString& address) { return linkpage::fetch(address, "Favorites"); });
    // A thread of its own, as the clipboard's: a slow site keeps nothing else waiting.
    std::thread([url, reader = std::move(reader), context = QPointer<QObject>(context), done = std::move(done)] {
        const QString title = reader(url).title.trimmed();
        QMetaObject::invokeMethod(qApp, [context, done, title] {
            if (context)
                done(title);
        }, Qt::QueuedConnection);
    }).detach();
}

void nameByPage(Favorites* favorites, const QString& path)
{
    const qsizetype at = favorites ? favorites->indexOf(path) : -1;
    if (at < 0 || !favorites->items()[at].opensAddress())
        return;
    const QString url = favorites->items()[at].command;
    const QString was = favorites->items()[at].name;
    if (was != addressFavorite(url).name) // named by its user, or by its site's row
        return;
    readTitle(url, favorites, [favorites, path, url, was](const QString& title) {
        const qsizetype now = favorites->indexOf(path);
        if (title.isEmpty() || now < 0)
            return;
        Favorite f = favorites->items()[now];
        if (f.name != was || f.command != url)
            return;
        f.name = title;
        favorites->update(now, f);
    });
}

} // namespace ws::webfavorites
