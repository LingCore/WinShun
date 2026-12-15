#include "DropData.h"

#include "Favorites.h"

#include <QDir>

#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>

namespace ws::dropdata {

namespace {

// The bytes of one format kept in global memory; empty when it is not there.
QByteArray bytesOf(IDataObject* data, CLIPFORMAT format)
{
    FORMATETC asked {format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium {};
    if (!data || FAILED(data->GetData(&asked, &medium)))
        return {};
    QByteArray bytes;
    if (medium.tymed == TYMED_HGLOBAL) {
        if (const void* at = ::GlobalLock(medium.hGlobal)) {
            bytes = QByteArray(static_cast<const char*>(at), static_cast<qsizetype>(::GlobalSize(medium.hGlobal)));
            ::GlobalUnlock(medium.hGlobal);
        }
    }
    ::ReleaseStgMedium(&medium);
    return bytes;
}

CLIPFORMAT formatNamed(const wchar_t* name)
{
    return static_cast<CLIPFORMAT>(::RegisterClipboardFormatW(name));
}

// UTF-16 text up to its terminator, or all of it.
QString wideText(const QByteArray& bytes)
{
    const QStringView all(reinterpret_cast<const char16_t*>(bytes.constData()), bytes.size() / 2);
    const qsizetype end = all.indexOf(u'\0');
    return (end < 0 ? all : all.first(end)).toString();
}

// The name of the shortcut file the browser offers with a link, without
// ".url": what it calls the page.
QString offeredName(IDataObject* data)
{
    const QByteArray bytes = bytesOf(data, formatNamed(CFSTR_FILEDESCRIPTORW));
    if (bytes.size() < static_cast<qsizetype>(sizeof(FILEGROUPDESCRIPTORW)))
        return {};
    const auto* group = reinterpret_cast<const FILEGROUPDESCRIPTORW*>(bytes.constData());
    if (group->cItems < 1)
        return {};
    QString name = QString::fromWCharArray(group->fgd[0].cFileName, static_cast<qsizetype>(::wcsnlen(group->fgd[0].cFileName, MAX_PATH)));
    if (!name.endsWith(u".url", Qt::CaseInsensitive))
        return {};
    name.chop(4);
    return name.trimmed();
}

} // namespace

QStringList files(IDataObject* data)
{
    FORMATETC asked {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium {};
    if (!data || FAILED(data->GetData(&asked, &medium)))
        return {};
    QStringList paths;
    const auto drop = static_cast<HDROP>(medium.hGlobal);
    const UINT count = ::DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        std::wstring path(::DragQueryFileW(drop, i, nullptr, 0), L'\0');
        if (!path.empty() && ::DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size() + 1)) == path.size())
            paths.append(QString::fromStdWString(path));
    }
    ::ReleaseStgMedium(&medium);
    return paths;
}

std::optional<Link> link(IDataObject* data)
{
    Link found;
    found.url = wideText(bytesOf(data, formatNamed(CFSTR_INETURLW))).trimmed();
    // Firefox's: the address, a line feed, the title.
    const QString moz = wideText(bytesOf(data, formatNamed(L"text/x-moz-url")));
    if (found.url.isEmpty())
        found.url = moz.section(u'\n', 0, 0).trimmed();
    if (!isWebAddress(found.url)) // javascript:, a file, nothing at all
        return std::nullopt;
    if (moz.section(u'\n', 0, 0).trimmed() == found.url)
        found.title = moz.section(u'\n', 1, 1).trimmed();
    if (found.title.isEmpty())
        found.title = offeredName(data);
    return found;
}

} // namespace ws::dropdata
