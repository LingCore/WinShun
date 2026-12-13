#include "Association.h"

#include <QDir>
#include <QFileInfo>

#include <windows.h>
#include <shlobj.h>

#include <utility>

using namespace Qt::StringLiterals;

namespace ws::modelview {

namespace {

// A program of its own per type, so Explorer names each in its Type column.
struct Type {
    QString extension;
    QString progId;
    QString description;
};

const Type kTypes[] = {
    {u".fbx"_s, u"WinShun.FbxModel"_s, u"FBX 模型"_s},
    {u".obj"_s, u"WinShun.ObjModel"_s, u"OBJ 模型"_s},
};
const QString kApplication = u"Applications\\WinShunModels.exe"_s;
const QString kPreviewVerb = u"WinShun.PreviewModel"_s;

LPCWSTR wide(const QString& text)
{
    return reinterpret_cast<LPCWSTR>(text.utf16());
}

bool write(const QString& key, const QString& name, const QString& value)
{
    return ::RegSetKeyValueW(HKEY_CURRENT_USER, wide(key), name.isEmpty() ? nullptr : wide(name), REG_SZ, value.utf16(),
               DWORD((value.size() + 1) * sizeof(wchar_t)))
        == ERROR_SUCCESS;
}

// A value that only says its name is there.
bool mark(const QString& key, const QString& name)
{
    return ::RegSetKeyValueW(HKEY_CURRENT_USER, wide(key), wide(name), REG_NONE, nullptr, 0) == ERROR_SUCCESS;
}

QString read(const QString& key, const QString& name = QString())
{
    wchar_t text[4096] = {};
    DWORD bytes = sizeof(text);
    if (::RegGetValueW(HKEY_CURRENT_USER, wide(key), name.isEmpty() ? nullptr : wide(name), RRF_RT_REG_SZ, nullptr, text,
            &bytes)
        != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(text);
}

bool exists(const QString& key)
{
    HKEY handle = nullptr;
    const bool there = ::RegOpenKeyExW(HKEY_CURRENT_USER, wide(key), 0, KEY_QUERY_VALUE, &handle) == ERROR_SUCCESS;
    if (there)
        ::RegCloseKey(handle);
    return there;
}

// Takes away `key` and the keys above it while they are left with nothing in
// them, up to `stop` (exclusive): a verb removed leaves no empty "shell" or
// ".fbx" behind. A key with anything else in it stays.
void pruneEmpty(QString key, const QString& stop)
{
    while (key.size() > stop.size()) {
        HKEY handle = nullptr;
        if (::RegOpenKeyExW(HKEY_CURRENT_USER, wide(key), 0, KEY_QUERY_VALUE, &handle) != ERROR_SUCCESS)
            return;
        DWORD keys = 0, values = 0;
        const bool read = ::RegQueryInfoKeyW(handle, nullptr, nullptr, nullptr, &keys, nullptr, nullptr, &values, nullptr,
                              nullptr, nullptr, nullptr)
            == ERROR_SUCCESS;
        ::RegCloseKey(handle);
        if (!read || keys > 0 || values > 0 || ::RegDeleteKeyW(HKEY_CURRENT_USER, wide(key)) != ERROR_SUCCESS)
            return;
        const qsizetype slash = key.lastIndexOf(u'\\');
        if (slash <= 0)
            return;
        key.truncate(slash);
    }
}

// Explorer's own language, not Win顺's: 预览模型 is Explorer's menu item.
QString previewTitle()
{
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? u"预览模型"_s : u"Preview model"_s;
}

} // namespace

Association::Association(QString exe, QString classes, QString fileExts)
    : m_exe(QDir::toNativeSeparators(std::move(exe)))
    , m_classes(std::move(classes))
    , m_fileExts(std::move(fileExts))
{
}

QString Association::command(const QString& progId) const
{
    return read(m_classes + u'\\' + progId + u"\\shell\\open\\command"_s);
}

QString Association::commandFor(const QString& arguments) const
{
    return u"\"%1\" %2 \"%3\""_s.arg(m_exe, arguments, u"%1"_s);
}

bool Association::isSet() const
{
    for (const Type& type : kTypes) {
        const QString offered = m_classes + u'\\' + type.extension + u"\\OpenWithProgids"_s;
        if (::RegGetValueW(HKEY_CURRENT_USER, wide(offered), wide(type.progId), RRF_RT_ANY, nullptr, nullptr, nullptr)
                != ERROR_SUCCESS
            || !command(type.progId).startsWith(u'"' + m_exe + u'"', Qt::CaseInsensitive))
            return false;
    }
    return true;
}

bool Association::set(const QString& arguments) const
{
    const QString program = m_classes + u'\\' + kApplication;
    const QString icon = u"\"%1\",0"_s.arg(m_exe);
    const QString run = commandFor(arguments);
    bool ok = write(program, u"FriendlyAppName"_s, u"Win顺 模型预览"_s) && write(program + u"\\DefaultIcon"_s, {}, icon)
        && write(program + u"\\shell\\open\\command"_s, {}, run);
    for (const Type& type : kTypes) {
        ok = mark(program + u"\\SupportedTypes"_s, type.extension) && ok;
        const QString typeKey = m_classes + u'\\' + type.progId;
        ok = write(typeKey, {}, type.description) && write(typeKey + u"\\DefaultIcon"_s, {}, icon)
            && write(typeKey + u"\\shell\\open\\command"_s, {}, run) && ok;
        const QString extension = m_classes + u'\\' + type.extension;
        ok = mark(extension + u"\\OpenWithProgids"_s, type.progId) && ok;
        // The extension opens here while the user has picked no program
        // themselves: an explicit choice is Windows' to keep, in UserChoice,
        // and is left alone.
        if (!exists(m_fileExts + u'\\' + type.extension + u"\\UserChoice"_s))
            ok = write(extension, {}, type.progId) && ok;
        // 预览模型 in the file's own menu, whichever program it opens with.
        const QString verb = m_classes + u"\\SystemFileAssociations\\"_s + type.extension + u"\\shell\\"_s + kPreviewVerb;
        ok = write(verb, u"MUIVerb"_s, previewTitle()) && write(verb, u"Icon"_s, icon)
            && write(verb, u"MultiSelectModel"_s, u"Document"_s) && write(verb + u"\\command"_s, {}, run) && ok;
    }
    ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

void Association::clear() const
{
    for (const Type& type : kTypes) {
        const QString extension = m_classes + u'\\' + type.extension;
        ::RegDeleteKeyValueW(HKEY_CURRENT_USER, wide(extension + u"\\OpenWithProgids"_s), wide(type.progId));
        // The extension's own default: only while it is this program's.
        if (read(extension) == type.progId)
            ::RegDeleteKeyValueW(HKEY_CURRENT_USER, wide(extension), nullptr);
        const QString verb = m_classes + u"\\SystemFileAssociations\\"_s + type.extension + u"\\shell\\"_s + kPreviewVerb;
        // The keys this class writes, and what is under them: nothing else.
        for (const QString& own : {m_classes + u'\\' + type.progId, verb})
            ::RegDeleteTreeW(HKEY_CURRENT_USER, wide(own));
        pruneEmpty(verb.section(u'\\', 0, -2), m_classes); // "shell", then ".fbx", "SystemFileAssociations"
        pruneEmpty(extension + u"\\OpenWithProgids"_s, m_classes);
    }
    ::RegDeleteTreeW(HKEY_CURRENT_USER, wide(m_classes + u'\\' + kApplication));
    pruneEmpty(m_classes + u"\\Applications"_s, m_classes);
    ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void Association::refresh(const QString& arguments) const
{
    const QString now = command(kTypes[0].progId); // there since 1.0.0
    if (now.isEmpty())
        return; // never switched on, or switched off
    const QString program = now.startsWith(u'"') ? now.section(u'"', 1, 1) : QString();
    if (program.compare(m_exe, Qt::CaseInsensitive) != 0 && QFileInfo::exists(program))
        return; // another copy's, and still there
    if (now != commandFor(arguments) || !isSet())
        set(arguments);
}

} // namespace ws::modelview
