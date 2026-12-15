#pragma once

#include "Favorites.h"
#include "LinkPage.h"

#include <QObject>
#include <QString>

#include <functional>

// A web address kept in the favorites is named by its page: read once, when
// it is added, as the site's icon is (FileIconProvider::webIconUrl).
namespace ws::webfavorites {

// Reads a page (linkpage::fetch). Replaced by tests and previews, which
// reach no network; an empty one puts the real one back.
using PageReader = std::function<linkpage::Page(const QString& address)>;
void setPageReader(PageReader reader);

// The title of the page at `url`, read off the GUI thread; `done` on it,
// with an empty title when the page gave none. Dropped if `context` is gone.
void readTitle(const QString& url, QObject* context, std::function<void(const QString& title)> done);

// The favorite at `path`, a web address still named after its site: named
// by its page's title once that is read, unless renamed meanwhile.
void nameByPage(Favorites* favorites, const QString& path);

} // namespace ws::webfavorites
