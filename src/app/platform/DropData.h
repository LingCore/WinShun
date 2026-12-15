#pragma once

#include <QString>
#include <QStringList>

#include <optional>

#include <windows.h>
#include <objidl.h>

// What is dragged onto a window (an OLE IDataObject), for FileDropTarget.
namespace ws::dropdata {

// The files and folders (CF_HDROP); empty when it has none.
QStringList files(IDataObject* data);

struct Link {
    QString url; // http or https
    QString title; // as the browser gave it (a bookmark's name, the page's title); may be empty
};

// A web link dragged from a browser (from its address bar, its bookmarks, a
// page); nullopt for anything else.
std::optional<Link> link(IDataObject* data);

} // namespace ws::dropdata
