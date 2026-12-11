#include "FileTypeName.h"

#include <QCoreApplication>

#include <windows.h>
#include <shellapi.h>

#include <algorithm>

namespace ws {

namespace {

// Whether `name` is only the ProgID the extension (".pptx") is registered to,
// with nothing registered under it. A program removed can leave a type so
// (WPS leaves .pptx naming "wpp.pptx.6"), and Windows, Explorer too, then
// gives that code for the type's name.
bool isLeftBehindId(const QString& name, const QString& extension)
{
    wchar_t id[256] {};
    DWORD size = sizeof id;
    if (::RegGetValueW(HKEY_CLASSES_ROOT, reinterpret_cast<const wchar_t*>(extension.utf16()), nullptr, RRF_RT_REG_SZ,
            nullptr, id, &size)
            != ERROR_SUCCESS
        || name.compare(QString::fromWCharArray(id), Qt::CaseInsensitive) != 0)
        return false;
    HKEY key = nullptr;
    const LSTATUS found = ::RegOpenKeyExW(HKEY_CLASSES_ROOT, id, 0, KEY_QUERY_VALUE, &key);
    if (found == ERROR_SUCCESS)
        ::RegCloseKey(key);
    return found == ERROR_FILE_NOT_FOUND;
}

} // namespace

QString fileTypeName(const QString& path, bool isDir)
{
    SHFILEINFOW info {};
    const DWORD attributes = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    // By the name alone (SHGFI_USEFILEATTRIBUTES): never touches the file.
    if (!::SHGetFileInfoW(reinterpret_cast<const wchar_t*>(path.utf16()), attributes, &info, sizeof info,
            SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES))
        return {};
    const QString name = QString::fromWCharArray(info.szTypeName);
    const qsizetype dot = path.lastIndexOf(u'.');
    if (isDir || dot <= std::max(path.lastIndexOf(u'\\'), path.lastIndexOf(u'/')) || !isLeftBehindId(name, path.mid(dot)))
        return name;
    // As Windows names a kind nothing is registered for.
    return QCoreApplication::translate("ws::FilePreview", "%1 文件").arg(path.mid(dot + 1).toUpper());
}

} // namespace ws
