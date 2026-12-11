#include "Association.h"

#include <QDir>
#include <QFileInfo>

#include <windows.h>
#include <shlobj.h>

#include <utility>

using namespace Qt::StringLiterals;

namespace ws::modelview {

namespace {

const QString kProgId = u"WinShun.FbxModel"_s;
const QString kApplication = u"Applications\\WinShunModels.exe"_s;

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

} // namespace

Association::Association(QString exe, QString classes)
    : m_exe(QDir::toNativeSeparators(std::move(exe)))
    , m_classes(std::move(classes))
{
}

QString Association::command() const
{
    wchar_t value[4096] = {};
    DWORD bytes = sizeof(value);
    const QString key = m_classes + u'\\' + kProgId + u"\\shell\\open\\command"_s;
    if (::RegGetValueW(HKEY_CURRENT_USER, wide(key), nullptr, RRF_RT_REG_SZ, nullptr, value, &bytes) != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(value);
}

QString Association::commandFor(const QString& arguments) const
{
    return u"\"%1\" %2 \"%3\""_s.arg(m_exe, arguments, u"%1"_s);
}

bool Association::isSet() const
{
    const QString offered = m_classes + u"\\.fbx\\OpenWithProgids"_s;
    return ::RegGetValueW(HKEY_CURRENT_USER, wide(offered), wide(kProgId), RRF_RT_ANY, nullptr, nullptr, nullptr)
        == ERROR_SUCCESS
        && command().startsWith(u'"' + m_exe + u'"', Qt::CaseInsensitive);
}

bool Association::set(const QString& arguments) const
{
    const QString type = m_classes + u'\\' + kProgId;
    const QString program = m_classes + u'\\' + kApplication;
    const QString icon = u"\"%1\",0"_s.arg(m_exe);
    const QString run = commandFor(arguments);
    const bool ok = write(type, {}, u"FBX 模型"_s) && write(type + u"\\DefaultIcon"_s, {}, icon)
        && write(type + u"\\shell\\open\\command"_s, {}, run) && write(program, u"FriendlyAppName"_s, u"Win顺 模型预览"_s)
        && write(program + u"\\DefaultIcon"_s, {}, icon) && write(program + u"\\shell\\open\\command"_s, {}, run)
        && mark(program + u"\\SupportedTypes"_s, u".fbx"_s)
        && mark(m_classes + u"\\.fbx\\OpenWithProgids"_s, kProgId);
    ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

void Association::clear() const
{
    const QString offered = m_classes + u"\\.fbx\\OpenWithProgids"_s;
    ::RegDeleteKeyValueW(HKEY_CURRENT_USER, wide(offered), wide(kProgId));
    // The two keys this class writes, and what is under them: nothing else.
    for (const QString& own : {m_classes + u'\\' + kProgId, m_classes + u'\\' + kApplication})
        ::RegDeleteTreeW(HKEY_CURRENT_USER, wide(own));
    ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void Association::refresh(const QString& arguments) const
{
    const QString now = command();
    if (now.isEmpty() || now == commandFor(arguments))
        return;
    const QString program = now.startsWith(u'"') ? now.section(u'"', 1, 1) : QString();
    if (program.compare(m_exe, Qt::CaseInsensitive) == 0 || !QFileInfo::exists(program))
        set(arguments);
}

} // namespace ws::modelview
