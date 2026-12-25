#include "CommandLaunch.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <windows.h>

#include <array>
#include <string>

namespace ws::commandlaunch {

namespace {

using namespace Qt::StringLiterals;

const wchar_t* wide(const QString& s)
{
    return reinterpret_cast<const wchar_t*>(s.utf16());
}

QString expanded(const QString& text)
{
    if (!text.contains(u'%'))
        return text;
    std::wstring out(32768, L'\0');
    const DWORD n = ::ExpandEnvironmentStringsW(wide(text), out.data(), static_cast<DWORD>(out.size()));
    if (n == 0 || n > out.size())
        return text;
    return QString::fromWCharArray(out.c_str());
}

QString quoted(const QString& path)
{
    return u'"' + path + u'"'; // a path cannot hold a quote, so none needs escaping
}

// The default value of App Paths\<name>, as ShellExecute finds "chrome" or "winword".
QString appPath(const QString& name)
{
    const QString key = u"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\"_s + name;
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        wchar_t value[MAX_PATH * 2] = {};
        DWORD size = sizeof value - sizeof(wchar_t);
        DWORD type = 0;
        if (::RegGetValueW(root, wide(key), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, &type, value, &size) != ERROR_SUCCESS)
            continue;
        QString path = expanded(QString::fromWCharArray(value)).trimmed();
        if (path.startsWith(u'"') && path.endsWith(u'"') && path.size() > 1)
            path = path.mid(1, path.size() - 2);
        if (QFileInfo(path).isFile())
            return QDir::toNativeSeparators(path);
    }
    return {};
}

} // namespace

int peSubsystem(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    const QByteArray dos = file.read(64);
    if (dos.size() < 64 || dos[0] != 'M' || dos[1] != 'Z')
        return 0;
    const auto at = [](const QByteArray& b, int offset) {
        return static_cast<quint32>(static_cast<quint8>(b[offset])) | static_cast<quint32>(static_cast<quint8>(b[offset + 1])) << 8
            | static_cast<quint32>(static_cast<quint8>(b[offset + 2])) << 16 | static_cast<quint32>(static_cast<quint8>(b[offset + 3])) << 24;
    };
    const quint32 header = at(dos, 0x3c); // e_lfanew
    if (header < 64 || header > (1u << 20) || !file.seek(header))
        return 0;
    // "PE\0\0", the 20-byte file header, then the optional header, whose
    // Subsystem word is 68 bytes in (the same in PE32 and PE32+).
    const QByteArray pe = file.read(4 + 20 + 70);
    if (pe.size() < 4 + 20 + 70 || pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0)
        return 0;
    return static_cast<quint8>(pe[24 + 68]) | static_cast<quint8>(pe[24 + 69]) << 8;
}

Kind kindOf(const QString& path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == u"bat" || suffix == u"cmd")
        return Kind::Batch;
    if (suffix == u"ps1")
        return Kind::PowerShell;
    if (suffix != u"exe" && suffix != u"com")
        return Kind::Other;
    switch (peSubsystem(path)) {
    case IMAGE_SUBSYSTEM_WINDOWS_CUI:
        return Kind::Console;
    case IMAGE_SUBSYSTEM_WINDOWS_GUI:
        return Kind::Gui;
    default:
        return Kind::Other; // unreadable (a packaged app's alias), DOS or another subsystem
    }
}

namespace {

// "tool" is tool.exe, code.cmd or a shortcut tool.lnk; "my.app" is that
// file, or what the same extensions make of it (the dot may be the name's).
QStringList candidates(const QString& name)
{
    QStringList names;
    if (!QFileInfo(name).suffix().isEmpty())
        names.append(name);
    for (const QLatin1StringView extension : {".exe"_L1, ".com"_L1, ".cmd"_L1, ".bat"_L1, ".ps1"_L1, ".lnk"_L1})
        names.append(name + extension);
    return names;
}

QString firstFileIn(const QString& folder, const QStringList& names)
{
    const QDir dir(folder);
    for (const QString& candidate : names) {
        // Qt reads a .lnk as a link and answers for what it points at: a folder, or nothing it can tell.
        if (const QFileInfo info(dir.filePath(candidate)); info.isFile() || info.isShortcut())
            return QDir::toNativeSeparators(info.absoluteFilePath());
    }
    return {};
}

// One value of the registry, with environment variables expanded even if saved as REG_SZ. PATH may be long.
QString registryText(HKEY root, const wchar_t* key, const wchar_t* value)
{
    DWORD size = 0;
    if (::RegGetValueW(root, key, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || size == 0)
        return {};
    std::wstring text(size / sizeof(wchar_t) + 1, L'\0');
    size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    if (::RegGetValueW(root, key, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, text.data(), &size) != ERROR_SUCCESS)
        return {};
    return expanded(QString::fromWCharArray(text.c_str()));
}

} // namespace

QString searchFolders(const QString& folders, const QString& name)
{
    if (name.isEmpty())
        return {};
    const QStringList names = candidates(name);
    for (QStringView folder : QStringView(folders).split(u';', Qt::SkipEmptyParts)) {
        folder = folder.trimmed();
        if (folder.size() > 1 && folder.startsWith(u'"') && folder.endsWith(u'"'))
            folder = folder.sliced(1, folder.size() - 2);
        // A folder of PATH that is not a whole path means the folder a program happens to run in: not ours to read.
        if (folder.isEmpty() || !QDir::isAbsolutePath(folder.toString()))
            continue;
        if (const QString found = firstFileIn(folder.toString(), names); !found.isEmpty())
            return found;
    }
    return {};
}

QString registryPath()
{
    const QString system = registryText(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", L"Path");
    const QString user = registryText(HKEY_CURRENT_USER, L"Environment", L"Path");
    return system.isEmpty() || user.isEmpty() ? system + user : system + u';' + user;
}

QString resolveProgram(const QString& program, const QString& directory)
{
    const QString name = expanded(program.trimmed());
    if (name.isEmpty())
        return {};
    if (name.contains(u'\\') || name.contains(u'/') || name.contains(u':')) {
        const QString target = !directory.isEmpty() && !QDir::isAbsolutePath(name)
            ? QDir(expanded(directory)).filePath(name) : name;
        const QFileInfo info(target);
        if (info.isFile())
            return QDir::toNativeSeparators(info.absoluteFilePath());
        return firstFileIn(info.path(), candidates(info.fileName()));
    }
    // The folder it runs in comes first, as for CreateProcess's lookup.
    if (!directory.isEmpty()) {
        if (const QString found = firstFileIn(expanded(directory), candidates(name)); !found.isEmpty())
            return found;
    }
    // This process's folder, the system's folders and PATH, in SearchPath's own order.
    wchar_t found[MAX_PATH] = {};
    for (const QString& candidate : candidates(name)) {
        const DWORD n = ::SearchPathW(nullptr, wide(candidate), nullptr, MAX_PATH, found, nullptr);
        if (n > 0 && n < MAX_PATH)
            return QString::fromWCharArray(found, static_cast<qsizetype>(n));
    }
    if (const QString added = searchFolders(registryPath(), name); !added.isEmpty())
        return added;
    if (const QString registered = appPath(name); !registered.isEmpty())
        return registered;
    return appPath(name + u".exe"_s);
}

QString ownFolder(const QString& program)
{
    const QString file = resolveProgram(program);
    return file.isEmpty() ? QString() : QDir::toNativeSeparators(QFileInfo(file).absolutePath());
}

Tools systemTools()
{
    wchar_t folder[MAX_PATH] = {};
    const UINT n = ::GetSystemDirectoryW(folder, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return {};
    const QString system = QString::fromWCharArray(folder, static_cast<qsizetype>(n));
    return {system + u"\\cmd.exe"_s, system + u"\\WindowsPowerShell\\v1.0\\powershell.exe"_s};
}

Plan silentPlan(const QString& program, const QString& arguments, Kind kind, const Tools& tools, bool visible)
{
    const QString rest = arguments.trimmed();
    const auto withRest = [&rest](const QString& head) { return rest.isEmpty() ? head : head + u' ' + rest; };
    const auto plan = [](const QString& application, const QString& args) {
        return Plan {application, args, args.isEmpty() ? quoted(application) : quoted(application) + u' ' + args, true};
    };
    switch (kind) {
    case Kind::Console:
        return plan(program, rest);
    case Kind::Batch:
        if (tools.cmd.isEmpty())
            return {};
        // /s: the first and last quote of what follows /c are removed and
        // nothing else touched, so the script's own quotes stay.
        return plan(tools.cmd, u"/d /s /c \""_s + withRest(quoted(program)) + u'"');
    case Kind::PowerShell:
        if (tools.powershell.isEmpty())
            return {};
        return plan(tools.powershell,
            withRest((visible ? u"-NoProfile -ExecutionPolicy Bypass -File "_s
                              : u"-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "_s)
                + quoted(program)));
    case Kind::Gui:
    case Kind::Other:
        break;
    }
    return {};
}

bool safeForCmd(const QString& words)
{
    return !words.contains(u'"') && !words.contains(u'%') && !words.contains(u'^') && !words.contains(u'&')
        && !words.contains(u'|') && !words.contains(u'<') && !words.contains(u'>') && !words.contains(u'!')
        && !words.contains(u'\n') && !words.contains(u'\r');
}

QString terminalArguments(const QString& id, const QString& folder, bool asAdministrator)
{
    QString dir = QDir::toNativeSeparators(folder);
    const auto quoted = [](QString path) {
        if (path.endsWith(u'\\'))
            path += u'.';
        return u'"' + path + u'"';
    };
    if (id == u"pwsh")
        return asAdministrator ? u"-NoLogo -NoExit -WorkingDirectory "_s + quoted(dir) : u"-NoLogo -NoExit"_s;
    if (id == u"powershell")
        return u"-NoLogo -NoExit"_s;
    if (id == u"wt")
        return u"-d "_s + quoted(dir.replace(u';', u"\\;"_s));
    if (id == u"gitbash")
        return u"--cd="_s + quoted(dir);
    if (id == u"wsl" && !dir.startsWith(u"\\\\"_s))
        return u"--cd "_s + quoted(dir);
    return {};
}

QString terminalOfApp(const QString& launchPath, const QString& target)
{
    static const std::array<std::pair<QLatin1StringView, QLatin1StringView>, 7> programs {{
        {"cmd.exe"_L1, "cmd"_L1},
        {"powershell.exe"_L1, "powershell"_L1},
        {"pwsh.exe"_L1, "pwsh"_L1},
        {"wt.exe"_L1, "wt"_L1},
        {"windowsterminal.exe"_L1, "wt"_L1},
        {"git-bash.exe"_L1, "gitbash"_L1},
        {"wsl.exe"_L1, "wsl"_L1},
    }};
    for (const QString& path : {target, launchPath}) {
        const QString name = path.sliced(std::max(path.lastIndexOf(u'\\'), path.lastIndexOf(u'/')) + 1);
        for (const auto& [file, id] : programs) {
            if (name.compare(file, Qt::CaseInsensitive) == 0)
                return QString(id);
        }
    }
    if (launchPath.contains(u"\\Microsoft.WindowsTerminal"_s, Qt::CaseInsensitive))
        return u"wt"_s;
    if (launchPath.contains(u"\\Microsoft.PowerShell_"_s, Qt::CaseInsensitive))
        return u"pwsh"_s;
    return {};
}

} // namespace ws::commandlaunch
