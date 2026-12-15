#include "TrayPrograms.h"
#include "Win32Util.h"

#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <mutex>
#include <set>

#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>

using namespace Qt::StringLiterals;

namespace ws::tray {
namespace {

constexpr int kStreamHeaderSize = 20;
constexpr int kStreamPathBytes = 264 * 2; // MAX_PATH wide characters, at the start of a record
constexpr int kStreamCountAt = 12;
constexpr int kFolderLevels = 3; // how far above the tray program's folder an app's may be
constexpr qint64 kReadEveryMs = 20'000;

bool isUnder(const QString& path, const QString& folder)
{
    return path.size() > folder.size() && path.startsWith(folder) && path.at(folder.size()) == u'\\';
}

QString folderOf(const QString& path) // of a normal path
{
    const qsizetype at = path.lastIndexOf(u'\\');
    return at <= 0 ? QString() : path.left(at);
}

// How many folders `inner` is below `outer`; -1 when it is not under or in it.
int levelsBelow(const QString& inner, const QString& outer)
{
    if (inner == outer)
        return 0;
    if (!isUnder(inner, outer))
        return -1;
    return static_cast<int>(inner.mid(outer.size()).count(u'\\'));
}

bool isPackaged(const AppInfo& app) noexcept
{
    return app.kind == AppKind::Store || app.kind == AppKind::System || app.kind == AppKind::Package;
}

// The apps' paths and the folders in normal form, made once for a scan: with
// two hundred apps and a few programs to place, doing it per program was most
// of the time (61 ms a scan).
struct Prepared {
    struct Entry {
        QString target; // empty: this app cannot stand for a program (auxiliary, hosted, no .exe)
        QString folder; // the packaged app's own, else the folder of its program
        bool packaged = false;
        bool passesArguments = false;
    };
    std::vector<Entry> apps;
    QStringList broad;
    QStringList system;
};

Prepared prepare(const AppList& apps, const Folders& folders)
{
    Prepared prepared;
    prepared.apps.resize(apps.size());
    for (std::size_t i = 0; i < apps.size(); ++i) {
        const AppInfo& app = apps[i];
        if (app.auxiliary || app.hosted || app.target.isEmpty())
            continue;
        Prepared::Entry& entry = prepared.apps[i];
        const QString target = normalPath(app.target);
        entry.packaged = isPackaged(app);
        if (!entry.packaged && !target.endsWith(u".exe"_s))
            continue; // a document, an address, a console file
        entry.target = target;
        entry.folder = entry.packaged ? target : folderOf(target);
        entry.passesArguments = !app.arguments.trimmed().isEmpty();
    }
    for (const QString& broad : folders.broad)
        prepared.broad.append(normalPath(broad));
    for (const QString& system : folders.system)
        prepared.system.append(normalPath(system));
    return prepared;
}

bool tooBroad(const QString& folder, const Prepared& prepared)
{
    for (const QString& broad : prepared.broad) {
        if (folder == broad || isUnder(broad, folder))
            return true;
    }
    for (const QString& system : prepared.system) {
        if (folder == system || isUnder(folder, system))
            return true;
    }
    return false;
}

std::optional<std::size_t> appForPrepared(const Prepared& prepared, const QString& exe)
{
    if (exe.isEmpty())
        return std::nullopt;
    const QString exeFolder = folderOf(exe);

    struct Beside {
        std::size_t index;
        QString target;
        int levels;
        bool passesArguments;
    };
    std::vector<Beside> beside;
    std::optional<std::size_t> exact;
    bool exactPassesArguments = true;
    for (std::size_t i = 0; i < prepared.apps.size(); ++i) {
        const Prepared::Entry& app = prepared.apps[i];
        if (app.target.isEmpty())
            continue;
        if (!app.packaged && app.target == exe) {
            if (!exact || (exactPassesArguments && !app.passesArguments)) {
                exact = i;
                exactPassesArguments = app.passesArguments;
            }
            continue;
        }
        const int levels = app.folder.isEmpty() ? -1 : levelsBelow(exeFolder, app.folder);
        if (levels < 0 || levels > kFolderLevels || tooBroad(app.folder, prepared))
            continue;
        beside.push_back({i, app.target, levels, app.passesArguments});
    }
    if (exact)
        return exact;
    if (beside.empty())
        return std::nullopt;

    const int closest = std::ranges::min(beside, {}, &Beside::levels).levels;
    std::erase_if(beside, [&](const Beside& n) { return n.levels != closest; });
    if (std::ranges::any_of(beside, [](const Beside& n) { return !n.passesArguments; }))
        std::erase_if(beside, [](const Beside& n) { return n.passesArguments; });
    for (const Beside& n : beside) {
        if (n.target != beside.front().target)
            return std::nullopt; // two programs there: which is it?
    }
    return beside.front().index;
}

QString rotated(QString text)
{
    for (QChar& c : text) {
        const char16_t u = c.unicode();
        if (u >= u'a' && u <= u'z')
            c = QChar(static_cast<char16_t>(u'a' + (u - u'a' + 13) % 26));
        else if (u >= u'A' && u <= u'Z')
            c = QChar(static_cast<char16_t>(u'A' + (u - u'A' + 13) % 26));
    }
    return text;
}

QString registryString(HKEY key, const wchar_t* name)
{
    std::array<wchar_t, 1024> text {};
    DWORD size = static_cast<DWORD>(text.size() * sizeof(wchar_t) - sizeof(wchar_t));
    DWORD type = 0;
    if (::RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(text.data()), &size) != ERROR_SUCCESS || type != REG_SZ)
        return {};
    return QString::fromWCharArray(text.data());
}

// Windows 11 22H2: one key per program under NotifyIconSettings.
bool readNotifyIconSettings(QStringList& programs)
{
    HKEY root = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root) != ERROR_SUCCESS)
        return false;
    for (DWORD i = 0;; ++i) {
        std::array<wchar_t, 256> name {};
        DWORD length = static_cast<DWORD>(name.size());
        const LONG found = ::RegEnumKeyExW(root, i, name.data(), &length, nullptr, nullptr, nullptr, nullptr);
        if (found == ERROR_NO_MORE_ITEMS)
            break;
        if (found != ERROR_SUCCESS)
            continue;
        HKEY item = nullptr;
        if (::RegOpenKeyExW(root, name.data(), 0, KEY_QUERY_VALUE, &item) != ERROR_SUCCESS)
            continue;
        if (const QString path = expandKnownFolder(registryString(item, L"ExecutablePath")); !path.isEmpty())
            programs.append(normalPath(path));
        ::RegCloseKey(item);
    }
    ::RegCloseKey(root);
    return true;
}

// Windows 10: one binary value, the records of kStreamRecordSize bytes.
bool readIconStreams(QStringList& programs)
{
    HKEY key = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\TrayNotify",
            0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return false;
    DWORD size = 0;
    QByteArray blob;
    bool read = false;
    if (::RegQueryValueExW(key, L"IconStreams", nullptr, nullptr, nullptr, &size) == ERROR_SUCCESS && size >= kStreamHeaderSize
        && size <= 16 * 1024 * 1024) {
        blob.resize(static_cast<qsizetype>(size));
        DWORD got = size;
        read = ::RegQueryValueExW(key, L"IconStreams", nullptr, nullptr, reinterpret_cast<BYTE*>(blob.data()), &got) == ERROR_SUCCESS;
        blob.truncate(static_cast<qsizetype>(got));
    }
    ::RegCloseKey(key);
    if (!read)
        return false;
    // Its paths lead with a known folder's id too ("{6D809377-…}\WinShun\WinShun.exe", seen on 22H2).
    for (const QString& path : decodeIconStreams(blob)) {
        if (const QString full = expandKnownFolder(path); !full.isEmpty())
            programs.append(normalPath(full));
    }
    return true;
}

QString programOf(DWORD pid)
{
    const win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.valid())
        return {};
    std::array<wchar_t, 32768> path; // not cleared: read up to `length`
    DWORD length = static_cast<DWORD>(path.size());
    if (!::QueryFullProcessImageNameW(process.get(), 0, path.data(), &length))
        return {};
    return normalPath(QString::fromWCharArray(path.data(), static_cast<int>(length)));
}

// The programs of this session whose file name is one of `names` (lower
// case), by full path, each once. A scan is a snapshot and an open for each
// program, not for each process: a process whose parent has the same file name
// (a browser's or an editor's helpers, dozens of them, where opening one cost
// 0.2 ms) is taken to be of the parent's program.
QStringList livePrograms(const QSet<QString>& names)
{
    DWORD session = 0;
    if (!::ProcessIdToSessionId(::GetCurrentProcessId(), &session))
        return {};
    const win32::UniqueHandle snapshot(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)); // some 7 ms with 300 processes
    if (!snapshot.valid())
        return {};
    struct Process {
        DWORD pid;
        DWORD parent;
        QString name;
        QString path;
        bool resolved = false;
    };
    std::vector<Process> found;
    QHash<DWORD, qsizetype> byPid;
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = ::Process32FirstW(snapshot.get(), &entry); more; more = ::Process32NextW(snapshot.get(), &entry)) {
        QString name = QString::fromWCharArray(entry.szExeFile).toLower();
        if (!names.contains(name))
            continue;
        DWORD theirs = 0;
        if (!::ProcessIdToSessionId(entry.th32ProcessID, &theirs) || theirs != session)
            continue;
        byPid.insert(entry.th32ProcessID, static_cast<qsizetype>(found.size()));
        found.push_back({entry.th32ProcessID, entry.th32ParentProcessID, std::move(name), {}, false});
    }
    const auto pathOf = [&](auto&& self, qsizetype i, int depth) -> QString {
        Process& process = found[static_cast<std::size_t>(i)];
        if (!process.resolved) {
            process.resolved = true; // also against a parent that is its own child, a reused id
            const auto parent = byPid.constFind(process.parent);
            if (parent != byPid.constEnd() && *parent != i && depth < 8
                && found[static_cast<std::size_t>(*parent)].name == process.name)
                process.path = self(self, *parent, depth + 1);
            if (process.path.isEmpty())
                process.path = programOf(process.pid);
        }
        return process.path;
    };
    QStringList programs;
    for (qsizetype i = 0; i < static_cast<qsizetype>(found.size()); ++i) {
        if (const QString path = pathOf(pathOf, i, 0); !path.isEmpty() && !programs.contains(path))
            programs.append(path);
    }
    return programs;
}

QString ownProgram()
{
    std::array<wchar_t, 32768> path {};
    const DWORD length = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    return normalPath(QString::fromWCharArray(path.data(), static_cast<int>(length)));
}

} // namespace

QString normalPath(QStringView path)
{
    QString text = path.toString().trimmed();
    if (text.isEmpty())
        return {};
    text.replace(u'/', u'\\');
    if (text.startsWith(u"\\\\?\\") && text.size() > 6 && text.at(5) == u':')
        text.remove(0, 4);
    // One backslash between names; two stay at the start (a share's).
    const bool share = text.startsWith(u"\\\\");
    while (text.contains(u"\\\\"_s, Qt::CaseSensitive)) {
        const qsizetype from = share ? 1 : 0;
        const qsizetype at = text.indexOf(u"\\\\"_s, from);
        if (at < 0)
            break;
        text.remove(at, 1);
    }
    const bool root = text.size() == 3 && text.at(1) == u':' && text.at(2) == u'\\';
    if (text.size() > 1 && text.endsWith(u'\\') && !root)
        text.chop(1);
    return text.toLower();
}

Folders Folders::current()
{
    Folders folders;
    const DWORD drives = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (drives & (1u << i))
            folders.broad.append(QString(QChar(u'a' + i)) + u":\\"_s);
    }
    for (const char* name : {"ProgramFiles", "ProgramFiles(x86)", "ProgramW6432", "ProgramData", "USERPROFILE", "LOCALAPPDATA",
             "APPDATA", "PUBLIC", "ALLUSERSPROFILE", "SystemDrive"}) {
        if (const QString value = qEnvironmentVariable(name); !value.isEmpty())
            folders.broad.append(value);
    }
    if (const QString local = qEnvironmentVariable("LOCALAPPDATA"); !local.isEmpty())
        folders.broad.append(local + u"\\Programs"_s);
    if (const QString profile = qEnvironmentVariable("USERPROFILE"); !profile.isEmpty())
        folders.broad.append(QFileInfo(profile).absolutePath()); // C:\Users
    if (const QString windows = qEnvironmentVariable("WINDIR"); !windows.isEmpty()) {
        folders.broad.append(windows);
        folders.system.append(windows);
    }
    return folders;
}

QString expandKnownFolder(const QString& registered, const std::function<QString(const QString& guid)>& folderOf)
{
    if (registered.isEmpty())
        return {};
    static const QRegularExpression withId(u"^(\\{[0-9A-Fa-f]{8}(?:-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}\\})(\\\\.*)?$"_s);
    const QRegularExpressionMatch match = withId.match(registered);
    if (!match.hasMatch())
        return registered;
    const QString folder = folderOf(match.captured(1).toUpper());
    return folder.isEmpty() ? QString() : folder + match.captured(2);
}

QString expandKnownFolder(const QString& registered)
{
    return expandKnownFolder(registered, [](const QString& guid) {
        GUID id {};
        if (FAILED(::CLSIDFromString(reinterpret_cast<LPCOLESTR>(guid.utf16()), &id)))
            return QString();
        PWSTR path = nullptr;
        QString folder;
        if (SUCCEEDED(::SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)) && path)
            folder = QString::fromWCharArray(path);
        ::CoTaskMemFree(path);
        return folder;
    });
}

QStringList decodeIconStreams(const QByteArray& blob)
{
    QStringList programs;
    if (blob.size() < kStreamHeaderSize)
        return programs;
    quint32 count = 0;
    memcpy(&count, blob.constData() + kStreamCountAt, sizeof(count));
    for (quint32 i = 0; i < count; ++i) {
        const qint64 at = kStreamHeaderSize + static_cast<qint64>(i) * kStreamRecordSize;
        if (at + kStreamPathBytes > blob.size())
            break;
        const auto* text = reinterpret_cast<const char16_t*>(blob.constData() + at);
        qsizetype length = 0;
        while (length < kStreamPathBytes / 2 && text[length])
            ++length;
        if (length > 0)
            programs.append(rotated(QString(reinterpret_cast<const QChar*>(text), length)));
    }
    return programs;
}

std::optional<std::size_t> appFor(const AppList& apps, const QString& program, const Folders& folders)
{
    return appForPrepared(prepare(apps, folders), normalPath(program));
}

namespace {

// What Windows remembers, read at most once in kReadEveryMs, with the sets a
// scan asks of it made along.
struct Remembered {
    Registered registered;
    QSet<QString> programs; // the same, to look up
    QSet<QString> names; // their file names
};

std::shared_ptr<const Remembered> remembered()
{
    static std::mutex lock;
    static std::shared_ptr<const Remembered> cached;
    static ULONGLONG readAt = 0;
    const std::scoped_lock hold(lock);
    const ULONGLONG now = ::GetTickCount64();
    if (cached && static_cast<qint64>(now - readAt) < kReadEveryMs)
        return cached;
    auto fresh = std::make_shared<Remembered>();
    QStringList programs;
    const bool settings = readNotifyIconSettings(programs);
    const bool streams = readIconStreams(programs);
    programs.removeDuplicates();
    fresh->registered = {programs, settings || streams};
    fresh->programs = QSet<QString>(programs.cbegin(), programs.cend());
    for (const QString& program : programs)
        fresh->names.insert(program.mid(program.lastIndexOf(u'\\') + 1));
    cached = fresh;
    readAt = now;
    return cached;
}

} // namespace

Registered registered()
{
    return remembered()->registered;
}

std::vector<TrayApp> running(const AppList& apps, const SearchResults& windows)
{
    const std::shared_ptr<const Remembered> known = remembered();
    if (!known->registered.known || known->programs.isEmpty() || apps.empty())
        return {};
    const QStringList live = livePrograms(known->names);
    if (live.isEmpty())
        return {};
    static const Folders folders = Folders::current();
    const Prepared prepared = prepare(apps, folders);
    const QString own = ownProgram();

    std::set<std::size_t> withWindow;
    QSet<QString> seen; // many windows are of few programs
    for (const SearchResult& window : windows) {
        if (window.target.isEmpty() || seen.contains(window.target))
            continue;
        seen.insert(window.target);
        if (const auto app = appForPrepared(prepared, normalPath(window.target)))
            withWindow.insert(*app);
    }
    std::map<std::size_t, QStringList> found; // by app, in the list's order
    for (const QString& program : live) {
        if (program == own || !known->programs.contains(program))
            continue;
        if (const auto app = appForPrepared(prepared, program); app && !withWindow.contains(*app))
            found[*app].append(program);
    }
    std::vector<TrayApp> result;
    result.reserve(found.size());
    for (const auto& [app, programs] : found)
        result.push_back({app, programs});
    return result;
}

std::optional<std::size_t> hiddenMainWindow(const std::vector<WindowFacts>& windows)
{
    constexpr quint32 kCaption = WS_CAPTION; // border and dialog frame, both
    constexpr quint32 kResizable = WS_THICKFRAME | WS_MAXIMIZEBOX;
    constexpr quint32 kNotAMainWindow = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    constexpr int kLeastWidth = 300;
    constexpr int kLeastHeight = 200;
    std::optional<std::size_t> best;
    qint64 bestArea = 0;
    for (std::size_t i = 0; i < windows.size(); ++i) {
        const WindowFacts& w = windows[i];
        if (w.visible || w.owned || (w.style & kCaption) != kCaption || !(w.style & kResizable) || (w.exStyle & kNotAMainWindow)
            || w.title.trimmed().isEmpty() || w.width < kLeastWidth || w.height < kLeastHeight)
            continue;
        if (const qint64 area = static_cast<qint64>(w.width) * w.height; area > bestArea) {
            best = i;
            bestArea = area;
        }
    }
    return best;
}

bool showHiddenWindow(const QStringList& programs)
{
    if (programs.isEmpty())
        return false;
    struct Context {
        QSet<QString> wanted;
        QHash<DWORD, QString> paths;
        std::vector<WindowFacts> facts;
    } context;
    context.wanted = QSet<QString>(programs.cbegin(), programs.cend());
    ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& c = *reinterpret_cast<Context*>(data);
        DWORD pid = 0;
        ::GetWindowThreadProcessId(window, &pid);
        if (!pid)
            return TRUE;
        auto path = c.paths.find(pid);
        if (path == c.paths.end())
            path = c.paths.insert(pid, programOf(pid));
        if (!c.wanted.contains(*path))
            return TRUE;
        RECT rect {};
        ::GetWindowRect(window, &rect);
        std::array<wchar_t, 256> title; // another process's caption, read without a message to it
        const int length = ::GetWindowTextW(window, title.data(), static_cast<int>(title.size()));
        WindowFacts facts;
        facts.handle = reinterpret_cast<quintptr>(window);
        facts.style = static_cast<quint32>(::GetWindowLongPtrW(window, GWL_STYLE));
        facts.exStyle = static_cast<quint32>(::GetWindowLongPtrW(window, GWL_EXSTYLE));
        facts.width = rect.right - rect.left;
        facts.height = rect.bottom - rect.top;
        facts.visible = ::IsWindowVisible(window);
        facts.owned = ::GetWindow(window, GW_OWNER) != nullptr;
        facts.title = QString::fromWCharArray(title.data(), length);
        c.facts.push_back(std::move(facts));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&context));

    const std::optional<std::size_t> at = hiddenMainWindow(context.facts);
    if (!at)
        return false;
    const HWND window = reinterpret_cast<HWND>(context.facts[*at].handle);
    // Asked, not sent: a program whose thread hangs must not hold Win顺 up.
    ::ShowWindowAsync(window, ::IsIconic(window) ? SW_RESTORE : SW_SHOW);
    for (int waited = 0; waited < 400 && !::IsWindowVisible(window); waited += 10)
        ::Sleep(10);
    if (!::IsWindowVisible(window))
        return false;
    ::SetForegroundWindow(window);
    return true;
}

} // namespace ws::tray
