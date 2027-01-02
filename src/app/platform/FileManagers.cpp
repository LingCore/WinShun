#include "FileManagers.h"
#include "SearchTyping.h"

#include "ComCallLimit.h"
#include "DiagnosticLog.h"
#include "FolderViewHit.h"
#include "IniStore.h"
#include "Integrity.h"
#include "JumpTargets.h"
#include "OneCommanderTabs.h"
#include "RustyfilesQuery.h"
#include "TessoaQuery.h"
#include "PathText.h"
#include "Shell.h"
#include "Unc.h"
#include "Win32Util.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

#include <ole2.h> // before exdisp.h: WIN32_LEAN_AND_MEAN keeps it out of windows.h

#include <exdisp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <uiautomation.h>
#include <winver.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

using Microsoft::WRL::ComPtr;
using namespace Qt::StringLiterals;

namespace ws::filemanager {

namespace {

constexpr UINT kTotalCommanderAsk = WM_USER + 50; // its interface for other programs
// XYplorer's WM_COPYDATA: dwData says what lpData is. A script to run (as
// its /script= switch takes it, "::" first); what its `copydata` command
// sends in mode 0, its answer to a window of ours.
constexpr ULONG_PTR kXYplorerScript = 0x00400001;
constexpr ULONG_PTR kXYplorerAnswer = 0x00400000;
constexpr DWORD kXYplorerWait = 3000; // ms for a script to finish: it answers while the message is being sent

// A window's own text, as Windows keeps it: no message to the program.
std::wstring caption(HWND hwnd)
{
    std::wstring text(static_cast<std::size_t>(::GetWindowTextLengthW(hwnd)) + 1, L'\0');
    text.resize(static_cast<std::size_t>(::GetWindowTextW(hwnd, text.data(), static_cast<int>(text.size()))));
    return text;
}

bool isFolder(const std::wstring& path)
{
    DWORD attributes = ::GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const auto resolved = jumptargets::destination(path, false);
        if (resolved != path)
            attributes = ::GetFileAttributesW(resolved.c_str());
    }
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool isFile(const std::wstring& path)
{
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring quoted(const std::wstring& path)
{
    return L'"' + path + L'"';
}

std::wstring folderOf(const std::wstring& file)
{
    const std::size_t slash = file.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : file.substr(0, slash);
}

// The program file of the process a window belongs to.
std::wstring programOf(HWND window)
{
    DWORD pid = 0;
    if (!window || !::GetWindowThreadProcessId(window, &pid) || pid == 0)
        return {};
    const win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    if (!process.valid() || !::QueryFullProcessImageNameW(process.get(), 0, path.data(), &size))
        return {};
    path.resize(size);
    return path;
}

// A text value, %VARIABLES% expanded; empty when there is none. `flags`:
// which registry view (RRF_SUBKEY_WOW6432KEY for a 32-bit program's).
std::wstring registryText(HKEY root, const wchar_t* key, const wchar_t* value, DWORD flags = 0)
{
    flags |= RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ;
    DWORD size = 0;
    if (::RegGetValueW(root, key, value, flags, nullptr, nullptr, &size) != ERROR_SUCCESS || size < sizeof(wchar_t))
        return {};
    std::wstring text(size / sizeof(wchar_t), L'\0');
    if (::RegGetValueW(root, key, value, flags, nullptr, text.data(), &size) != ERROR_SUCCESS)
        return {};
    text.resize(::wcsnlen(text.c_str(), text.size()));
    return text;
}

// A portable copy (on a USB stick, in a folder of the user's) leaves nothing
// in the registry: it was known only while it ran, so folders could not be
// opened in a Total Commander that was closed (a chat report, 2026-11-27).
// The program a running one was seen as is kept in the state file
// ([FileManagers]) and used while that file is still there.
struct ProgramMemory {
    QMutex mutex;
    QString file; // none: nothing kept (tests, the previews)
    QHash<QString, QString> seen; // as read and as written
};
ProgramMemory& programMemory()
{
    static ProgramMemory memory;
    return memory;
}

std::wstring remembering(const char* name, std::wstring running)
{
    ProgramMemory& memory = programMemory();
    const QMutexLocker lock(&memory.mutex);
    const QString key = QString::fromLatin1(name);
    const QString path = QString::fromStdWString(running);
    if (!memory.file.isEmpty() && memory.seen.value(key).compare(path, Qt::CaseInsensitive) != 0) {
        memory.seen.insert(key, path);
        ini::Store::of(memory.file).setValue(u"FileManagers/"_s + key, path); // off the GUI thread: QSettings may wait for its lock
    }
    return running;
}

std::wstring remembered(const char* name)
{
    ProgramMemory& memory = programMemory();
    const QMutexLocker lock(&memory.mutex);
    const std::wstring path = memory.seen.value(QString::fromLatin1(name)).toStdWString();
    return !path.empty() && isFile(path) ? path : std::wstring();
}

std::wstring totalCommanderProgram()
{
    if (const HWND running = ::FindWindowW(L"TTOTAL_CMD", nullptr)) {
        if (std::wstring program = programOf(running); !program.empty())
            return remembering("TotalCommander", std::move(program));
    }
    constexpr const wchar_t* kKey = L"Software\\Ghisler\\Total Commander";
    for (const std::wstring& dir : {registryText(HKEY_CURRENT_USER, kKey, L"InstallDir"),
             registryText(HKEY_LOCAL_MACHINE, kKey, L"InstallDir", RRF_SUBKEY_WOW6464KEY),
             registryText(HKEY_LOCAL_MACHINE, kKey, L"InstallDir", RRF_SUBKEY_WOW6432KEY)}) {
        if (dir.empty())
            continue;
        for (const wchar_t* name : {L"\\TOTALCMD64.EXE", L"\\TOTALCMD.EXE"}) {
            if (isFile(dir + name))
                return dir + name;
        }
    }
    return remembered("TotalCommander");
}

std::wstring opusProgram()
{
    std::wstring dopus = programOf(::FindWindowW(L"dopus.lister", nullptr));
    constexpr const wchar_t* kKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\dopus.exe";
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        if (dopus.empty())
            dopus = registryText(root, kKey, nullptr);
    }
    if (dopus.size() >= 2 && dopus.front() == L'"' && dopus.back() == L'"')
        dopus = dopus.substr(1, dopus.size() - 2);
    const std::wstring rt = folderOf(dopus) + L"\\dopusrt.exe";
    return !dopus.empty() && isFile(rt) ? rt : std::wstring();
}

// Starts `program` with the user's normal rights. `wait`: until it has
// handed its command over, so that the next one comes after it (a program
// that keeps running, a Total Commander started this way, is waited for a
// few seconds).
bool run(const std::wstring& program, const std::wstring& args, bool wait, const std::wstring& cwd = {})
{
    const win32::UniqueHandle process = shell::startUnelevated(program, args, cwd);
    if (!process.valid()) {
        qWarning() << "Could not start" << QString::fromStdWString(program);
        return false;
    }
    if (wait)
        ::WaitForSingleObject(process.get(), 3000);
    return true;
}

// The file name of a program's path, "XYplorer.exe".
std::wstring_view baseName(std::wstring_view path)
{
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring_view::npos ? path : path.substr(slash + 1);
}

// XYplorer's own executable: standard/portable ("XYplorer.exe"), Free
// ("XYplorerFree.exe"), 64-bit/repacked names ("XYplorer64.exe",
// "XYplorerPortable.exe"); excludes helper binaries (XYcopy.exe, XY64*.exe).
bool isXYplorerExecutable(std::wstring_view name)
{
    constexpr std::wstring_view kPrefix = L"XYplorer";
    constexpr std::wstring_view kSuffix = L".exe";
    if (name.size() < kPrefix.size() + kSuffix.size())
        return false;
    return win32::equalsIgnoreCase(name.substr(0, kPrefix.size()), kPrefix)
        && win32::equalsIgnoreCase(name.substr(name.size() - kSuffix.size()), kSuffix);
}

// XYplorer Free ("XYplorerFree.exe"), which has no scripting.
bool isXYplorerFree(const std::wstring& exe)
{
    return QString::fromStdWString(std::wstring(baseName(exe))).contains(u"Free"_s, Qt::CaseInsensitive);
}

// Whether `window` is the main window of an XYplorer (both 32-bit VB6 and
// 64-bit twinBASIC use ThunderRT6FormDC, owned by the runtime's ThunderRT6Main
// window or unowned, while XYplorer's own dialogs are owned by the form and
// floating helpers carry WS_EX_TOOLWINDOW).
bool isXYplorerMain(HWND window)
{
    if (::GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
        return false;
    const HWND owner = ::GetWindow(window, GW_OWNER);
    wchar_t name[32] {};
    if (owner && (::GetClassNameW(owner, name, static_cast<int>(std::size(name))) == 0 || ::wcscmp(name, L"ThunderRT6Main") != 0))
        return false;
    return isXYplorerExecutable(baseName(programOf(window)));
}

// An XYplorer that runs, by the runtime's hidden window of its process (there
// whether its main window is shown or in the tray); null if none.
HWND xyplorerRuntimeWindow()
{
    for (HWND hwnd = nullptr; (hwnd = ::FindWindowExW(nullptr, hwnd, L"ThunderRT6Main", nullptr));) {
        if (isXYplorerExecutable(baseName(programOf(hwnd))))
            return hwnd;
    }
    return nullptr;
}

// XYplorer main windows front-to-back (`visibleOnly`: skip tray-hidden windows).
std::vector<HWND> xyplorerWindows(bool visibleOnly = true)
{
    struct Search {
        bool visibleOnly;
        std::vector<HWND> found;
    } search {visibleOnly, {}};
    ::EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            auto& search = *reinterpret_cast<Search*>(param);
            if ((!search.visibleOnly || ::IsWindowVisible(hwnd)) && kindOf(hwnd) == Kind::XYplorer)
                search.found.push_back(hwnd);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// Allows a running XYplorer instance to take foreground during CLI hand-over.
void letXYplorerToFront(const std::vector<HWND>& windows)
{
    for (const HWND window : windows) {
        DWORD pid = 0;
        if (::GetWindowThreadProcessId(window, &pid) && pid) {
            ::AllowSetForegroundWindow(pid);
            return;
        }
    }
}

std::wstring xyplorerProgram()
{
    if (std::wstring program = programOf(xyplorerRuntimeWindow()); !program.empty())
        return remembering("XYplorer", std::move(program));
    // Covers 64-bit twinBASIC (28.x) even when hidden in the tray (no ThunderRT6Main).
    for (const HWND window : xyplorerWindows(false)) {
        if (std::wstring program = programOf(window); !program.empty())
            return remembering("XYplorer", std::move(program));
    }
    for (const wchar_t* key : {L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\XYplorer.exe",
             L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\XYplorerFree.exe"}) {
        for (std::wstring exe : {registryText(HKEY_CURRENT_USER, key, nullptr),
                 registryText(HKEY_LOCAL_MACHINE, key, nullptr, RRF_SUBKEY_WOW6464KEY),
                 registryText(HKEY_LOCAL_MACHINE, key, nullptr, RRF_SUBKEY_WOW6432KEY)}) {
            if (exe.size() >= 2 && exe.front() == L'"' && exe.back() == L'"')
                exe = exe.substr(1, exe.size() - 2);
            if (!exe.empty() && isFile(exe))
                return exe;
        }
    }
    return remembered("XYplorer"); // the portable one
}

// The window XYplorer answers to (askXYplorer): what it sends is kept in
// the std::wstring the window's user data points to.
LRESULT CALLBACK xyplorerAnswerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg != WM_COPYDATA)
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
    auto* answer = reinterpret_cast<std::wstring*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (answer && data && data->dwData == kXYplorerAnswer && data->lpData) {
        // UTF-16, cbData the bytes without a terminator (27.20); should one come, it goes.
        std::wstring_view text(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
        while (!text.empty() && text.back() == L'\0')
            text.remove_suffix(1);
        answer->append(text);
    }
    return TRUE;
}

struct XYplorerAsked {
    bool delivered = false; // the script reached it (it may still be at it: a slow folder)
    DWORD error = ERROR_SUCCESS;
    std::wstring answer; // what it sent to our window (copydata <ours>, …, 0), in order
};

// Runs a script in the XYplorer window `window`: `script` makes it from
// our window's handle (decimal), for its answers. XYplorer runs it while
// the message is being sent, and its answers arrive meanwhile. Serialized
// across worker threads (DialogBar + DialogJump auto-jump both query on dialog
// open) so XYplorer's single-threaded script engine is never re-entered mid-
// SendMessage. Not delivered: it is gone, hung, or runs elevated while Win顺
// does not (UIPI refuses the message).
XYplorerAsked askXYplorer(HWND window, const std::function<std::wstring(const std::wstring& ours)>& script,
    bool warnOnError = true)
{
    static std::mutex g_xyplorerMutex;
    const std::lock_guard lock(g_xyplorerMutex);
    constexpr const wchar_t* kClass = L"WinShun.XYplorerAnswer";
    static std::once_flag registered;
    std::call_once(registered, [] {
        WNDCLASSEXW wc {sizeof(WNDCLASSEXW)};
        wc.lpfnWndProc = xyplorerAnswerProc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = kClass;
        ::RegisterClassExW(&wc);
    });
    XYplorerAsked asked;
    const HWND ours = ::CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!ours)
        return asked;
    ::SetWindowLongPtrW(ours, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&asked.answer));
    // XYplorer runs with the user's rights; Win顺 may be elevated (管理员直读).
    ::ChangeWindowMessageFilterEx(ours, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    // USER handles are 32-bit sign-extended on x64; truncate to uint32 so bit-31
    // handles never become 64-bit decimal strings that overflow XYplorer's copydata.
    std::wstring text = script(std::to_wstring(HandleToULong(ours)));
    COPYDATASTRUCT data {};
    data.dwData = kXYplorerScript;
    data.cbData = static_cast<DWORD>(text.size() * sizeof(wchar_t)); // no terminator: it would be read as a line
    data.lpData = text.data();
    DWORD_PTR result = 0;
    const bool sent = ::SendMessageTimeoutW(window, WM_COPYDATA, reinterpret_cast<WPARAM>(ours),
                          reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, kXYplorerWait, &result)
        != 0;
    asked.error = sent ? ERROR_SUCCESS : ::GetLastError();
    ::DestroyWindow(ours);
    asked.delivered = sent || asked.error == ERROR_TIMEOUT;
    if (warnOnError && !asked.delivered) {
        static std::atomic<bool> warned {false};
        if (!warned.exchange(true))
            qWarning() << "XYplorer did not take a script (error" << asked.error
                       << (asked.error == ERROR_ACCESS_DENIED ? "): it runs as administrator while Win顺 does not" : ")");
    } else if (!sent && asked.delivered) {
        qWarning() << "XYplorer took more than" << kXYplorerWait << "ms over a script";
    }
    return asked;
}

// Executes a navigation script (which must end with `copydata <ours>, 'ok', 0;`)
// against the frontmost responsive XYplorer main window (#941). Because XYplorer
// returns TRUE from WM_COPYDATA even when it ignores a script (Free edition,
// scripting off, modal dialog, or a non-main window), only an explicit "ok"
// reply — or ERROR_TIMEOUT while a slow folder loads — counts as handled.
bool runXYplorerScript(QLatin1StringView action, const std::vector<HWND>& windows, const std::wstring& exe,
    const std::function<std::wstring(const std::wstring& ours)>& makeScript, HWND* usedWindow = nullptr,
    bool fallbackToCli = true)
{
    if (windows.empty())
        return false;
    if (isXYplorerFree(exe)) {
        if (diagnostics::enabled()) {
            diagnostics::record(u"xyplorer-navigate"_s,
                {{u"action"_s, action}, {u"windows"_s, static_cast<qint64>(windows.size())},
                    {u"reason"_s, u"free-edition"_s}, {u"fallback"_s, fallbackToCli}});
        }
        return false;
    }
    DWORD lastError = ERROR_SUCCESS;
    bool lastElevated = false;
    bool lastDelivered = false;
    for (const HWND window : windows) {
        lastElevated = integrity::higherThanOurs(window);
        const XYplorerAsked asked = askXYplorer(window, makeScript, false);
        lastError = asked.error;
        lastDelivered = asked.delivered;
        if ((asked.delivered && asked.answer == L"ok") || asked.error == ERROR_TIMEOUT) {
            if (usedWindow)
                *usedWindow = window;
            return true;
        }
    }
    const QString reason = lastError == ERROR_ACCESS_DENIED ? u"access-denied"_s
        : lastDelivered                                     ? u"no-ack"_s
                                                            : u"send-failed"_s;
    qWarning().noquote() << u"XYplorer did not execute %1 script (%2, error=%3, elevated=%4, windows=%5)%6"_s
                                .arg(action, reason)
                                .arg(lastError)
                                .arg(lastElevated)
                                .arg(windows.size())
                                .arg(fallbackToCli ? u"; falling back to command line"_s : QString());
    if (diagnostics::enabled()) {
        diagnostics::record(u"xyplorer-navigate"_s,
            {{u"action"_s, action}, {u"windows"_s, static_cast<qint64>(windows.size())},
                {u"reason"_s, reason}, {u"win32_error"_s, static_cast<qint64>(lastError)},
                {u"elevated"_s, lastElevated}, {u"fallback"_s, fallbackToCli}});
    }
    return false;
}

QString xyplorerJoinPath(const QString& folder, const QString& name)
{
    return folder.endsWith(u'\\') ? folder + name : folder + u'\\' + name;
}

// Arke (GitHub #542): its main windows' class, and what marks the
// WM_COPYDATA of its JSON interface, requests and answers alike ("ARKE").
constexpr const wchar_t* kArkeClass = L"ArkeWindow";
constexpr ULONG_PTR kArkeData = 0x454B5241;
constexpr DWORD kArkeWait = 1500; // ms: it answers while the message is being sent

// An Arke main window in front of its others, shown or not (`visibleOnly`:
// one that only sits in the notification area has none shown); null if none.
HWND arkeWindow(bool visibleOnly = true)
{
    for (HWND hwnd = nullptr; (hwnd = ::FindWindowExW(nullptr, hwnd, kArkeClass, nullptr));) { // front to back
        if (!visibleOnly || ::IsWindowVisible(hwnd))
            return hwnd;
    }
    return nullptr;
}

std::wstring arkeProgram()
{
    if (std::wstring program = programOf(arkeWindow(false)); !program.empty())
        return remembering("Arke", std::move(program)); // the portable one has any name and place
    // Its installer's (Inno Setup, for the user or for everyone).
    constexpr const wchar_t* kKey
        = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{3593FF9D-559F-4CAF-98F5-21A310C846D4}_is1";
    for (const std::wstring& dir : {registryText(HKEY_CURRENT_USER, kKey, L"InstallLocation"),
             registryText(HKEY_LOCAL_MACHINE, kKey, L"InstallLocation", RRF_SUBKEY_WOW6464KEY),
             registryText(HKEY_LOCAL_MACHINE, kKey, L"InstallLocation", RRF_SUBKEY_WOW6432KEY)}) {
        if (dir.empty())
            continue;
        const std::wstring exe = dir + (dir.ends_with(L'\\') ? L"" : L"\\") + L"arke.exe";
        if (isFile(exe))
            return exe;
    }
    return remembered("Arke");
}

// The window Arke answers to (askArke): its answer, UTF-8 JSON, is kept in
// the QByteArray the window's user data points to.
LRESULT CALLBACK arkeAnswerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg != WM_COPYDATA)
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
    auto* answer = reinterpret_cast<QByteArray*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!answer || !data || data->dwData != kArkeData || !data->lpData)
        return FALSE;
    *answer = QByteArray(static_cast<const char*>(data->lpData), static_cast<qsizetype>(data->cbData));
    return TRUE;
}

// Asks the Arke window `window` (`request`: pathtext::arkeStateRequest and
// the like); it answers our window while the message is being sent. Nothing
// when it did not: it is gone or busy, older than its interface (0.11), or
// runs as administrator while Win顺 does not (Windows refuses the message).
std::optional<QByteArray> askArke(HWND window, const QByteArray& request)
{
    static std::mutex mutex; // the bar and the jump may ask at once, on two threads
    const std::lock_guard lock(mutex);
    constexpr const wchar_t* kClass = L"WinShun.ArkeAnswer";
    static std::once_flag registered;
    std::call_once(registered, [] {
        WNDCLASSEXW wc {sizeof(WNDCLASSEXW)};
        wc.lpfnWndProc = arkeAnswerProc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = kClass;
        ::RegisterClassExW(&wc);
    });
    const HWND ours = ::CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!window || !ours)
        return std::nullopt;
    QByteArray answer;
    ::SetWindowLongPtrW(ours, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&answer));
    // Arke runs with the user's rights; Win顺 may be elevated (管理员直读).
    ::ChangeWindowMessageFilterEx(ours, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    QByteArray text = request;
    COPYDATASTRUCT data {};
    data.dwData = kArkeData;
    data.cbData = static_cast<DWORD>(text.size());
    data.lpData = text.data();
    DWORD_PTR taken = 0;
    const bool sent = ::SendMessageTimeoutW(window, WM_COPYDATA, reinterpret_cast<WPARAM>(ours),
                          reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, kArkeWait, &taken)
        != 0;
    const DWORD error = sent ? ERROR_SUCCESS : ::GetLastError();
    ::DestroyWindow(ours);
    if (sent && taken && !answer.isEmpty())
        return answer;
    static std::atomic<bool> warned {false};
    if (!warned.exchange(true)) {
        qWarning().noquote() << (error == ERROR_ACCESS_DENIED
                ? u"Arke did not take a request: it runs as administrator while Win顺 does not"_s
                : sent ? u"Arke did not answer a request (taken=%1, reply=%2 B): busy or older than 0.11?"_s
                             .arg(static_cast<qulonglong>(taken))
                             .arg(answer.size())
                       : u"Arke did not take a request (error %1)"_s.arg(error));
    }
    return std::nullopt;
}

// What Arke's windows show, front to back (pathtext::arkeWindows): asked of
// any one of them, the answer has them all. Retries once on a transient empty
// reply (a busy Arke occasionally drops a single WM_COPYDATA reply).
QList<pathtext::ArkeWindow> arkeWindows(HWND window)
{
    std::optional<QByteArray> answer = askArke(window, pathtext::arkeStateRequest());
    if (!answer && ::IsWindow(window)) {
        ::Sleep(20);
        answer = askArke(window, pathtext::arkeStateRequest());
    }
    return answer ? pathtext::arkeWindows(*answer) : QList<pathtext::ArkeWindow>();
}

HWND firstWindow(Kind kind, bool visibleOnly = true)
{
    struct Search {
        Kind kind;
        bool visibleOnly;
        HWND found = nullptr;
    } search {kind, visibleOnly};
    ::EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            auto& search = *reinterpret_cast<Search*>(param);
            if ((!search.visibleOnly || ::IsWindowVisible(hwnd)) && kindOf(hwnd) == search.kind) {
                search.found = hwnd;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// Older Tessoa builds accept unknown switches and still open a window. Ask
// the executable's version resource before ever passing --open-window or
// --reveal-window. API 2 and 3 keep this same marker for application-level use.
bool tessoaCanOpen(const std::wstring& exe)
{
    if (!win32::equalsIgnoreCase(baseName(exe), L"tessoa.exe") || !isFile(exe))
        return false;
    DWORD ignored = 0;
    const DWORD size = ::GetFileVersionInfoSizeExW(FILE_VER_GET_NEUTRAL, exe.c_str(), &ignored);
    if (!size || size > 1024 * 1024)
        return false;
    QByteArray info(static_cast<qsizetype>(size), '\0');
    if (!::GetFileVersionInfoExW(FILE_VER_GET_NEUTRAL, exe.c_str(), 0, size, info.data()))
        return false;
    struct Translation {
        WORD language;
        WORD codePage;
    };
    Translation* translations = nullptr;
    UINT length = 0;
    if (!::VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &length))
        return false;
    for (UINT i = 0; i < length / sizeof(Translation); ++i) {
        wchar_t key[64];
        ::swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\Comments", translations[i].language, translations[i].codePage);
        wchar_t* value = nullptr;
        UINT chars = 0;
        if (::VerQueryValueW(info.data(), key, reinterpret_cast<void**>(&value), &chars) && value && chars > 1
            && std::wstring_view(value, chars - 1) == L"tessoa-file-app-api=1")
            return true;
    }
    return false;
}

std::wstring tessoaProgram()
{
    // Never ask a second copy to open something while an old version runs:
    // its single-instance hand-over could send the request right back there.
    if (std::wstring running = programOf(firstWindow(Kind::Tessoa, false)); !running.empty())
        return tessoaCanOpen(running) ? remembering("Tessoa", std::move(running)) : std::wstring();
    constexpr const wchar_t* kUninstall = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\tessoa";
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        for (const DWORD view : {RRF_SUBKEY_WOW6464KEY, RRF_SUBKEY_WOW6432KEY}) {
            std::wstring exe = registryText(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\tessoa.exe", nullptr, view);
            if (exe.size() >= 2 && exe.front() == L'"' && exe.back() == L'"')
                exe = exe.substr(1, exe.size() - 2);
            if (!exe.empty() && tessoaCanOpen(exe))
                return exe;
            std::wstring folder = registryText(root, kUninstall, L"InstallLocation", view);
            while (folder.ends_with(L'\\'))
                folder.pop_back();
            if (!folder.empty() && tessoaCanOpen(folder + L"\\tessoa.exe"))
                return folder + L"\\tessoa.exe";
        }
    }
    for (const KNOWNFOLDERID& id : {FOLDERID_LocalAppData, FOLDERID_ProgramFiles}) {
        PWSTR folder = nullptr;
        const HRESULT result = ::SHGetKnownFolderPath(id, 0, nullptr, &folder);
        const std::wstring base = SUCCEEDED(result) ? folder : L"";
        ::CoTaskMemFree(folder);
        if (base.empty())
            continue;
        for (const wchar_t* suffix :
            {L"\\Programs\\Tessoa\\tessoa.exe", L"\\Programs\\tessoa\\tessoa.exe", L"\\tessoa\\tessoa.exe", L"\\Tessoa\\tessoa.exe"}) {
            if (tessoaCanOpen(base + suffix))
                return base + suffix;
        }
    }
    const std::wstring portable = remembered("Tessoa");
    return tessoaCanOpen(portable) ? portable : std::wstring();
}

void letTessoaToFront()
{
    DWORD pid = 0;
    if (const HWND window = firstWindow(Kind::Tessoa, false); window && ::GetWindowThreadProcessId(window, &pid) && pid)
        ::AllowSetForegroundWindow(pid);
}

std::mutex g_rustyfilesMutex;
std::function<void()> g_rustyfilesOff; // setRustyfilesOff

std::wstring rustyfilesProgram()
{
    if (std::wstring running = programOf(firstWindow(Kind::Rustyfiles, false)); !running.empty())
        return remembering("Rustyfiles", std::move(running));
    // Velopack user install and App Paths registry entries.
    constexpr const wchar_t* kUninstall = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\rustyfiles";
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        for (const DWORD view : {RRF_SUBKEY_WOW6464KEY, RRF_SUBKEY_WOW6432KEY}) {
            std::wstring dir = registryText(root, kUninstall, L"InstallLocation", view);
            while (dir.ends_with(L'\\'))
                dir.pop_back();
            if (!dir.empty()) {
                for (const wchar_t* suffix : {L"\\current\\rustyfiles.exe", L"\\rustyfiles.exe"}) {
                    if (isFile(dir + suffix))
                        return dir + suffix;
                }
            }
            std::wstring exe = registryText(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\rustyfiles.exe", nullptr, view);
            if (exe.size() >= 2 && exe.front() == L'"' && exe.back() == L'"')
                exe = exe.substr(1, exe.size() - 2);
            if (!exe.empty() && isFile(exe))
                return exe;
        }
    }
    for (const KNOWNFOLDERID& id : {FOLDERID_LocalAppData, FOLDERID_ProgramFiles}) {
        PWSTR folder = nullptr;
        const HRESULT result = ::SHGetKnownFolderPath(id, 0, nullptr, &folder);
        const std::wstring base = SUCCEEDED(result) ? folder : L"";
        ::CoTaskMemFree(folder);
        if (base.empty())
            continue;
        for (const wchar_t* suffix :
            {L"\\rustyfiles\\current\\rustyfiles.exe", L"\\Programs\\Rustyfiles\\rustyfiles.exe", L"\\Rustyfiles\\rustyfiles.exe"}) {
            if (isFile(base + suffix))
                return base + suffix;
        }
    }
    return remembered("Rustyfiles");
}

void letRustyfilesToFront()
{
    DWORD pid = 0;
    if (const HWND window = firstWindow(Kind::Rustyfiles, false); window && ::GetWindowThreadProcessId(window, &pid) && pid)
        ::AllowSetForegroundWindow(pid);
}

// What Rustyfiles' windows show (pathtext::rustyfilesWindows), asked of the
// program of `window`, one of them; its switch found off is told.
QList<pathtext::RustyfilesWindow> rustyfilesWindows(HWND window)
{
    DWORD pid = 0;
    if (!::GetWindowThreadProcessId(window, &pid))
        return {};
    const rustyfiles::State state = rustyfiles::state(pid);
    if (state.off || pathtext::rustyfilesOff(state.reply)) {
        std::function<void()> told;
        {
            const std::lock_guard lock(g_rustyfilesMutex);
            told = g_rustyfilesOff;
        }
        if (told)
            told();
    }
    return pathtext::rustyfilesWindows(state.reply);
}

// `window` shows `folder`, in a new tab or in its active pane, with the
// items named `select` selected, and comes to the front (Arke brings it).
bool openInArke(HWND window, const std::wstring& folder, bool newTab, const QStringList& select = {})
{
    DWORD pid = 0;
    if (::GetWindowThreadProcessId(window, &pid))
        ::AllowSetForegroundWindow(pid);
    const QByteArray request = pathtext::arkeOpenRequest(QString::fromStdWString(folder), newTab, select);
    std::optional<QByteArray> answer = askArke(window, request);
    // A busy Arke (0.12.3) now and then does what it was asked and answers
    // nothing: taken for a failure, a second tab was opened beside it. Asked
    // once more; showing a folder in the same pane twice is the same as once.
    if (!answer && !newTab)
        answer = askArke(window, request);
    return answer && pathtext::arkeAccepted(*answer);
}

// Bounded cross-process WM_GETTEXT for a child control (empty on hang/UIPI).
std::wstring controlText(HWND hwnd, UINT timeout = 300)
{
    DWORD_PTR length = 0;
    if (!::SendMessageTimeoutW(hwnd, WM_GETTEXTLENGTH, 0, 0, SMTO_ABORTIFHUNG, timeout, &length) || length == 0
        || length > 32767)
        return {};
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    DWORD_PTR copied = 0;
    if (!::SendMessageTimeoutW(hwnd, WM_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()), SMTO_ABORTIFHUNG,
            timeout, &copied))
        return {};
    text.resize(std::min<std::size_t>(static_cast<std::size_t>(copied), static_cast<std::size_t>(length)));
    return text;
}

// Resolves XYplorer's bare special-folder labels ("Desktop", "Documents",
// "桌面", "文档", ..., the user's name for the profile), alone or with folders
// below them, to their real disk folder. Used only on the primary address bar
// (never the live-filter box or window title) and the tabs of old versions.
QString xyplorerKnownFolder(QString text)
{
    if (const qsizetype search = text.indexOf(u'?'); search >= 0)
        text.truncate(search);
    text = text.trimmed();
    if (text.isEmpty())
        return {};
    if (const qsizetype slash = text.indexOf(u'\\'); slash > 0) {
        const QString root = xyplorerKnownFolder(text.left(slash));
        const QString folder = root + text.mid(slash);
        return !root.isEmpty() && isFolder(folder.toStdWString()) ? folder : QString();
    }
    const auto known = [](const KNOWNFOLDERID& id) -> QString {
        PWSTR path = nullptr;
        const HRESULT hr = ::SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path);
        const std::wstring folder = SUCCEEDED(hr) && path ? path : L"";
        ::CoTaskMemFree(path);
        return !folder.empty() && isFolder(folder) ? QString::fromStdWString(folder) : QString();
    };
    const auto isAny = [&](std::initializer_list<QStringView> names) {
        return std::ranges::any_of(names, [&](QStringView name) { return text.compare(name, Qt::CaseInsensitive) == 0; });
    };
    if (isAny({u"Desktop", u"桌面"}))
        return known(FOLDERID_Desktop);
    if (isAny({u"Documents", u"Personal", u"My Documents", u"文档", u"我的文档"}))
        return known(FOLDERID_Documents);
    if (isAny({u"Downloads", u"下载"}))
        return known(FOLDERID_Downloads);
    if (isAny({u"Pictures", u"My Pictures", u"图片"}))
        return known(FOLDERID_Pictures);
    if (isAny({u"Music", u"My Music", u"音乐"}))
        return known(FOLDERID_Music);
    if (isAny({u"Videos", u"My Videos", u"视频"}))
        return known(FOLDERID_Videos);
    if (const QString profile = known(FOLDERID_Profile); isAny({QStringView(profile).mid(profile.lastIndexOf(u'\\') + 1)}))
        return profile;
    return {};
}

// xyplorerAskScript's answer from a version without pathreal(): its tabs on
// "Documents" and the like as folders on disk.
QString xyplorerRealTabs(const QString& answer)
{
    QStringList lines = answer.split(u'\n');
    for (qsizetype i = 1; i < lines.size(); ++i) {
        QStringList tabs = lines[i].split(u'|');
        for (QString& tab : tabs) {
            if (const QString folder = xyplorerKnownFolder(tab); !folder.isEmpty())
                tab = folder;
        }
        lines[i] = tabs.join(u'|');
    }
    return lines.join(u'\n');
}

// Fallback 1 for XYplorer: read its visible address bar (ThunderRT6FormDC >
// ThunderRT6PictureBoxDC > Edit), which tracks the active pane in both single-
// and dual-pane modes across 32-bit VB6 (27.x) and 64-bit twinBASIC (28.x).
// Used when WM_COPYDATA scripting does not answer (XYplorerFree, modal popup).
QString xyplorerAddressFolder(HWND window)
{
    QString bestPath;
    LONG bestPathWidth = -1;
    LONG bestPathLeft = 0;
    QString widestRaw;
    LONG widestWidth = -1;
    LONG widestLeft = 0;
    for (HWND box = ::FindWindowExW(window, nullptr, L"ThunderRT6PictureBoxDC", nullptr); box;
        box = ::FindWindowExW(window, box, L"ThunderRT6PictureBoxDC", nullptr)) {
        if (!::IsWindowVisible(box))
            continue;
        for (HWND edit = ::FindWindowExW(box, nullptr, L"Edit", nullptr); edit;
            edit = ::FindWindowExW(box, edit, L"Edit", nullptr)) {
            if (!::IsWindowVisible(edit))
                continue;
            RECT rect {};
            const LONG width = ::GetWindowRect(edit, &rect) ? std::max<LONG>(0, rect.right - rect.left) : 0;
            const QString raw = QString::fromStdWString(controlText(edit));
            // The address bar sits left of and wider than the live-filter Edit.
            if (widestWidth < 0 || width > widestWidth || (width == widestWidth && rect.left < widestLeft)) {
                widestRaw = raw;
                widestWidth = width;
                widestLeft = rect.left;
            }
            const QString folder = pathtext::xyplorerFolderFromAddress(raw);
            if (folder.isEmpty() || !isFolder(folder.toStdWString()))
                continue;
            if (bestPath.isEmpty() || width > bestPathWidth || (width == bestPathWidth && rect.left < bestPathLeft)) {
                bestPath = folder;
                bestPathWidth = width;
                bestPathLeft = rect.left;
            }
        }
    }
    if (!bestPath.isEmpty())
        return bestPath;
    return widestWidth > 0 ? xyplorerKnownFolder(widestRaw) : QString();
}

// Fallback 2 for XYplorer: top-level window caption via GetWindowTextW.
// Reads the kernel caption without cross-process messages, so it works even
// when XYplorer runs elevated (UIPI blocks WM_COPYDATA and WM_GETTEXT) or the
// address bar is hidden.
QString xyplorerTitleFolder(HWND window)
{
    const QString folder = pathtext::folderFromXYplorerTitle(QString::fromStdWString(caption(window)));
    return !folder.isEmpty() && isFolder(folder.toStdWString()) ? folder : QString();
}

// The folders an XYplorer window shows, as pathtext::xyplorerTabs reads
// its answer: each pane's tabs (the active pane first, the tab on top
// first), the other pane's only while it is shown. Falls back to the visible
// address bar and window title when scripting is unavailable or blocked.
QList<pathtext::XYplorerTab> xyplorerTabs(HWND window)
{
    const bool elevated = integrity::higherThanOurs(window);
    if (!elevated) {
        const XYplorerAsked asked = askXYplorer(
            window,
            [](const std::wstring& ours) { return pathtext::xyplorerAskScript(QString::fromStdWString(ours)).toStdWString(); },
            false);
        if (asked.delivered && !asked.answer.empty()) {
            QList<pathtext::XYplorerTab> tabs = pathtext::xyplorerTabs(xyplorerRealTabs(QString::fromStdWString(asked.answer)));
            tabs.removeIf([](const pathtext::XYplorerTab& tab) { return !isFolder(tab.path.toStdWString()); }); // archives, gone
            if (!tabs.isEmpty())
                return tabs;
        }
        if (asked.error != ERROR_ACCESS_DENIED) {
            if (QString folder = xyplorerAddressFolder(window); !folder.isEmpty()) {
                qInfo() << "XYplorer: read active folder from address bar fallback";
                return {{std::move(folder), 1}};
            }
        }
        if (QString folder = xyplorerTitleFolder(window); !folder.isEmpty()) {
            qInfo() << "XYplorer: read active folder from window title fallback";
            return {{std::move(folder), 1}};
        }
        if (!asked.delivered) {
            static std::atomic<bool> warned {false};
            if (!warned.exchange(true))
                qWarning() << "XYplorer did not take a script (error" << asked.error
                           << (asked.error == ERROR_ACCESS_DENIED ? "): it runs as administrator while Win顺 does not" : ")");
        } else if (asked.answer.empty()) {
            qWarning() << "XYplorer did not say which folders it shows";
        }
        return {};
    }
    if (QString folder = xyplorerTitleFolder(window); !folder.isEmpty()) {
        qInfo() << "XYplorer (elevated): read active folder from window title";
        return {{std::move(folder), 1}};
    }
    static std::atomic<bool> warnedElevated {false};
    if (!warnedElevated.exchange(true))
        qWarning() << "XYplorer runs as administrator while Win顺 does not, and its title bar shows no folder path";
    return {};
}

// XYplorer's window to the front, as Total Commander and Opus come by
// themselves: the user just pressed Enter in Win顺, which may hand the front on.
void bringToFront(HWND window)
{
    if (::IsIconic(window))
        ::ShowWindowAsync(window, SW_RESTORE);
    if (::GetForegroundWindow() != window)
        ::SetForegroundWindow(window);
}

// Run on the COM worker. A slow or unavailable accessibility provider must
// not block the keyboard hook or the UI thread.
ComPtr<IUIAutomation> paneAutomation()
{
    ComPtr<IUIAutomation> uia;
    ComPtr<IUIAutomation2> timed;
    if (FAILED(::CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia)))
        || FAILED(uia.As(&timed)) || FAILED(timed->put_ConnectionTimeout(1000))
        || FAILED(timed->put_TransactionTimeout(1000)))
        return {};
    return uia;
}

// OneCommander's public integration points, supplied by its author:
// github.com/m1l/AutomationTest/blob/main/OCInteractionTest/OCInteractionTest/MainWindow.xaml.cs
// Read the active pane live, including after focus has moved to a dialog.
// Never focus a control, simulate typing or use the clipboard to ask it.
class OneCommanderAutomation {
public:
    explicit OneCommanderAutomation(HWND window)
    {
        if (kindOf(window) == Kind::OneCommander && (m_uia = paneAutomation()))
            m_uia->ElementFromHandle(window, &m_root);
    }

    std::wstring folder() const
    {
        const auto pattern = value(L"CurrentPathGet");
        BSTR text = nullptr;
        const HRESULT result = pattern ? pattern->get_CurrentValue(&text) : E_FAIL;
        const Text owned(text, ::SysFreeString);
        if (FAILED(result) || !owned)
            return {};
        std::wstring path(owned.get(), ::SysStringLen(owned.get()));
        return isFolder(path) ? path : std::wstring();
    }

    // A file path selects that item in its folder; a folder navigates there.
    bool goTo(const std::wstring& path) const
    {
        const auto pattern = value(L"CurrentPathSet");
        const Text text(::SysAllocStringLen(path.data(), static_cast<UINT>(path.size())), ::SysFreeString);
        return pattern && text && SUCCEEDED(pattern->SetValue(text.get()));
    }

    // What has the keyboard (onecommander::typingFocus), its file list's
    // place on the screen with it. Other: not in this window, or no answer.
    std::pair<onecommander::TypingFocus, RECT> typingFocus(HWND window) const
    {
        constexpr std::pair<onecommander::TypingFocus, RECT> other {onecommander::TypingFocus::Other, RECT {}};
        ComPtr<IUIAutomationElement> element;
        ComPtr<IUIAutomationTreeWalker> walker;
        DWORD process = 0;
        int focusProcess = 0;
        if (!m_root || !::GetWindowThreadProcessId(window, &process) || FAILED(m_uia->GetFocusedElement(&element))
            || !element || FAILED(element->get_CurrentProcessId(&focusProcess))
            || static_cast<DWORD>(focusProcess) != process || FAILED(m_uia->get_ControlViewWalker(&walker)))
            return other;
        struct Step {
            ComPtr<IUIAutomationElement> element;
            CONTROLTYPEID type = 0;
            std::wstring id;
            std::wstring className;
        };
        std::vector<Step> steps;
        for (int i = 0; element && i < 16; ++i) {
            Step step;
            step.element = element;
            BSTR text = nullptr;
            element->get_CurrentControlType(&step.type);
            if (SUCCEEDED(element->get_CurrentAutomationId(&text)) && text)
                step.id.assign(text, ::SysStringLen(text));
            ::SysFreeString(text);
            text = nullptr;
            if (SUCCEEDED(element->get_CurrentClassName(&text)) && text)
                step.className.assign(text, ::SysStringLen(text));
            ::SysFreeString(text);
            UIA_HWND handle = nullptr;
            const bool top = SUCCEEDED(element->get_CurrentNativeWindowHandle(&handle))
                && static_cast<HWND>(handle) == window;
            steps.push_back(std::move(step));
            if (top) {
                std::vector<onecommander::FocusStep> chain;
                for (const Step& s : steps)
                    chain.push_back({static_cast<long>(s.type), s.id, s.className});
                const onecommander::TypingFocus focus = onecommander::typingFocus(chain);
                RECT list {};
                if (focus == onecommander::TypingFocus::FileList) {
                    const Step& box = steps[0].type == onecommander::kListControl ? steps[0] : steps[1];
                    box.element->get_CurrentBoundingRectangle(&list);
                }
                return {focus, list};
            }
            ComPtr<IUIAutomationElement> parent;
            if (FAILED(walker->GetParentElement(element.Get(), &parent)))
                break;
            element = parent;
        }
        return other;
    }

    QList<pathtext::XYplorerTab> tabs(HWND window, const std::wstring& active) const
    {
        const auto state = tabState();
        if (state.size() != 2)
            return {};
        const QString folder = QString::fromStdWString(active);
        QDir settings(QFileInfo(QString::fromStdWString(programOf(window))).dir().filePath(u"Settings"_s));
        if (!settings.exists())
            settings = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/OneCommander/Settings"_s);
        const QStringList sessions = settings.entryList({u"Tabs*1.json"_s}, QDir::Files, QDir::Name);
        if (sessions.size() > 64)
            return {};
        const auto read = [&](const QString& name) {
            QFile file(settings.filePath(name));
            return file.size() <= 1024 * 1024 && file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        std::optional<QList<pathtext::XYplorerTab>> found;
        for (const QString& name : sessions) {
            const auto candidate = onecommander::sessionTabs({read(name), read(name.chopped(6) + u"2.json"_s)}, state, folder);
            if (!candidate)
                continue;
            if (found)
                return {}; // several saved windows fit: never show a closed window's tabs
            found = candidate;
        }
        return found.value_or(QList<pathtext::XYplorerTab>());
    }

private:
    using Text = std::unique_ptr<OLECHAR, decltype(&::SysFreeString)>;

    std::vector<onecommander::TabState> tabState() const
    {
        if (!m_root)
            return {};
        const Text name(::SysAllocString(L"tabs"), ::SysFreeString);
        VARIANT id {};
        id.vt = VT_BSTR;
        id.bstrVal = name.get();
        ComPtr<IUIAutomationCondition> condition;
        ComPtr<IUIAutomationElementArray> panes;
        int paneCount = 0;
        if (!name || FAILED(m_uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, id, &condition))
            || FAILED(m_root->FindAll(TreeScope_Descendants, condition.Get(), &panes)) || !panes
            || FAILED(panes->get_Length(&paneCount)) || paneCount != 2)
            return {};
        VARIANT type {};
        type.vt = VT_I4;
        type.lVal = UIA_ListItemControlTypeId;
        if (FAILED(m_uia->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &condition)))
            return {};
        std::vector<onecommander::TabState> state;
        for (int p = 0; p < paneCount; ++p) {
            ComPtr<IUIAutomationElement> pane;
            ComPtr<IUIAutomationElementArray> tabs;
            onecommander::TabState live;
            if (FAILED(panes->GetElement(p, &pane)) || !pane
                || FAILED(pane->FindAll(TreeScope_Children, condition.Get(), &tabs)) || !tabs
                || FAILED(tabs->get_Length(&live.count)) || live.count > 256)
                return {};
            BOOL offscreen = FALSE;
            if (SUCCEEDED(pane->get_CurrentIsOffscreen(&offscreen)))
                live.visible = !offscreen;
            for (int i = 0; i < live.count; ++i) {
                ComPtr<IUIAutomationElement> tab;
                ComPtr<IUIAutomationSelectionItemPattern> selected;
                BOOL onTop = FALSE;
                if (SUCCEEDED(tabs->GetElement(i, &tab)) && tab
                    && SUCCEEDED(tab->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&selected)))
                    && SUCCEEDED(selected->get_CurrentIsSelected(&onTop)) && onTop)
                    live.selected = i;
            }
            state.push_back(live);
        }
        return state;
    }

    ComPtr<IUIAutomationValuePattern> value(const wchar_t* id) const
    {
        if (!m_root)
            return nullptr;
        const Text text(::SysAllocString(id), ::SysFreeString);
        if (!text)
            return nullptr;
        VARIANT property {};
        property.vt = VT_BSTR;
        property.bstrVal = text.get();
        ComPtr<IUIAutomationCondition> condition;
        ComPtr<IUIAutomationElement> element;
        ComPtr<IUIAutomationValuePattern> pattern;
        if (SUCCEEDED(m_uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, property, &condition))
            && SUCCEEDED(m_root->FindFirst(TreeScope_Descendants, condition.Get(), &element)) && element)
            element->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&pattern));
        return pattern;
    }

    ComPtr<IUIAutomation> m_uia;
    ComPtr<IUIAutomationElement> m_root;
};

// Main windows only, in Z order. Settings and other owned WPF dialogs are
// excluded by kindOf; a portable copy need not leave registry entries.
HWND oneCommanderWindow(bool visibleOnly = true)
{
    struct Search {
        bool visibleOnly;
        HWND found = nullptr;
    } search {visibleOnly};
    ::EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            auto& search = *reinterpret_cast<Search*>(param);
            if ((!search.visibleOnly || ::IsWindowVisible(hwnd)) && kindOf(hwnd) == Kind::OneCommander) {
                search.found = hwnd;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

} // namespace

// Arke (#666, #856) exposes the pane via WM_COPYDATA even during a rename.
// Its GPUI accessibility tree puts the List directly under the window, with
// optional ListItem focus. Never walk up past an Edit, accept bare window
// focus, or infer focus from the selected file.
//
// Two Arke/AccessKit behaviors require care:
// 1. Fresh Arke windows activate AccessKit lazily on the first WM_GETOBJECT
//    and schedule a redraw; the first query returns bare Window focus (or an
//    empty lazy label) until the next frame paints (same as FolderViewHit's
//    arkeBlank). Poll briefly instead of immediately failing into cooldown.
// 2. Since Arke 0.14 (`path_label`), the List's accessible name uses localized
//    known-folder / desktop.ini names ("桌面", "下载", "用户") or custom
//    place names rather than always matching QFileInfo::fileName().
std::optional<PaneTyping> arkeTyping(HWND window, ArkeTypingOutcome* outcome)
{
    const auto fail = [&](const char* why, bool elsewhere, long controlType = 0, int attempts = 0,
                          bool folderKnown = false, bool labelEmpty = false) -> std::optional<PaneTyping> {
        if (outcome) {
            outcome->elsewhere = elsewhere;
            outcome->why = why;
            outcome->controlType = controlType;
            outcome->attempts = attempts;
            outcome->folderKnown = folderKnown;
            outcome->labelEmpty = labelEmpty;
        }
        return std::nullopt;
    };
    if (kindOf(window) != Kind::Arke || ::GetForegroundWindow() != window)
        return fail("not-front", false);
    const auto uia = paneAutomation();
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationTreeWalker> walker;
    if (!uia || FAILED(uia->ElementFromHandle(window, &root)) || !root
        || FAILED(uia->get_ControlViewWalker(&walker)) || !walker)
        return fail("no-uia", false);

    constexpr int kMaxAttempts = 7; // up to ~150 ms for cold AccessKit tree / frame settle
    constexpr DWORD kRetryMs = 25;
    std::wstring folder;
    bool queriedFolder = false;
    QString shellDisplay;
    bool queriedShell = false;
    QString customPlace;
    bool queriedCustom = false;
    int labelMismatches = 0;

    for (int attempt = 1; attempt <= kMaxAttempts; ++attempt) {
        if (::GetForegroundWindow() != window)
            return fail("not-front", false, 0, attempt);
        ComPtr<IUIAutomationElement> list;
        CONTROLTYPEID type = 0;
        if (FAILED(uia->GetFocusedElement(&list)) || !list || FAILED(list->get_CurrentControlType(&type))) {
            if (attempt < kMaxAttempts) {
                ::Sleep(kRetryMs);
                continue;
            }
            return fail("no-focus", false, 0, attempt);
        }
        if (type == UIA_WindowControlTypeId) {
            // Cold AccessKit activation: initial tree has only the bare root window
            // until GPUI paints its next frame.
            if (attempt < kMaxAttempts) {
                ::Sleep(kRetryMs);
                continue;
            }
            return fail("focus-window", false, type, attempt);
        }
        if (type == UIA_ListItemControlTypeId) {
            ComPtr<IUIAutomationElement> row = std::move(list);
            if (FAILED(walker->GetParentElement(row.Get(), &list)) || !list || FAILED(list->get_CurrentControlType(&type)))
                return fail("item-no-parent", false, UIA_ListItemControlTypeId, attempt);
        }
        if (type != UIA_ListControlTypeId)
            return fail("focus-other", true, type, attempt);
        ComPtr<IUIAutomationElement> parent;
        BOOL same = FALSE;
        if (FAILED(walker->GetParentElement(list.Get(), &parent)) || !parent
            || FAILED(uia->CompareElements(parent.Get(), root.Get(), &same)) || !same)
            return fail("parent-not-root", true, type, attempt);
        RECT bounds {};
        if (FAILED(list->get_CurrentBoundingRectangle(&bounds)) || ::IsRectEmpty(&bounds)) {
            if (attempt < kMaxAttempts) {
                ::Sleep(kRetryMs);
                continue;
            }
            return fail("empty-bounds", false, type, attempt);
        }

        // Other lists (including search results) have different accessible
        // names. Require the live pane and its label to agree before taking keys.
        BSTR name = nullptr;
        const HRESULT result = list->get_CurrentName(&name);
        const QString label = QString::fromWCharArray(name, ::SysStringLen(name));
        ::SysFreeString(name);
        if (FAILED(result) || label.isEmpty()) {
            // Lazy a11y labels are populated only on the first frame rendered after activation.
            if (attempt < kMaxAttempts) {
                ::Sleep(kRetryMs);
                continue;
            }
            return fail("empty-label", false, type, attempt, false, true);
        }

        if (!queriedFolder) {
            queriedFolder = true;
            folder = frontFolder(window);
        }
        if (folder.empty())
            return fail("no-folder", false, type, attempt, false, false);

        const QString path = QString::fromStdWString(folder);
        if (pathtext::arkeListLabelMatches(label, path))
            return PaneTyping {folder, bounds};

        if (!queriedShell) {
            queriedShell = true;
            SHFILEINFOW sfi {};
            if (::SHGetFileInfoW(folder.c_str(), 0, &sfi, sizeof(sfi), SHGFI_DISPLAYNAME) && sfi.szDisplayName[0])
                shellDisplay = QString::fromWCharArray(sfi.szDisplayName);
        }
        if (!shellDisplay.isEmpty() && pathtext::arkeListLabelMatches(label, path, shellDisplay))
            return PaneTyping {folder, bounds};

        if (!queriedCustom) {
            queriedCustom = true;
            customPlace = pathtext::arkeCustomPlaceName(arkeSettings(), path);
        }
        if (!customPlace.isEmpty() && pathtext::arkeListLabelMatches(label, path, shellDisplay, customPlace))
            return PaneTyping {folder, bounds};

        // Right after switching folders, Arke's state API already reports the
        // pending destination while the AccessKit list still holds the previous
        // folder's label for one frame; retry briefly before giving up.
        if (++labelMismatches <= 2 && attempt < kMaxAttempts) {
            ::Sleep(kRetryMs);
            continue;
        }
        return fail("label-mismatch", false, type, attempt, true, false);
    }
    return fail("exhausted", false, 0, kMaxAttempts);
}

bool goToInArkeWindow(HWND window, const std::wstring& folder, const std::wstring& select)
{
    QStringList names;
    if (!select.empty())
        names.append(QFileInfo(QString::fromStdWString(select)).fileName());
    return kindOf(window) == Kind::Arke && openInArke(window, folder, false, names);
}

std::optional<QStringList> arkeSelection(HWND window)
{
    if (kindOf(window) != Kind::Arke)
        return std::nullopt;
    const std::optional<QByteArray> answer = askArke(window, pathtext::arkeStateRequest(true));
    if (!answer)
        return std::nullopt;
    return pathtext::arkeSelection(*answer, reinterpret_cast<quintptr>(window));
}

QJsonObject arkeSettings()
{
    QFile file(qEnvironmentVariable("APPDATA") + u"/Arke/settings.json"_s);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

bool runInArke(const char* id)
{
    const QByteArray request = R"({"v":1,"cmd":"run","id":")" + QByteArray(id) + R"("})";
    if (const HWND window = arkeWindow()) {
        DWORD pid = 0;
        if (::GetWindowThreadProcessId(window, &pid))
            ::AllowSetForegroundWindow(pid);
        if (const std::optional<QByteArray> answer = askArke(window, request); answer && pathtext::arkeAccepted(*answer))
            return true;
    }
    // Not running, or only in the notification area: its command line starts
    // it and hands the request over.
    const std::wstring exe = program(Kind::Arke);
    if (exe.empty())
        return false;
    ::AllowSetForegroundWindow(ASFW_ANY);
    QString argument = QString::fromLatin1(request);
    argument.replace(u'"', uR"(\")"_s);
    return run(exe, LR"(--api ")" + argument.toStdWString() + LR"(")", false);
}

std::optional<PaneTyping> oneCommanderTyping(HWND window)
{
    const OneCommanderAutomation automation(window);
    const auto [focus, list] = automation.typingFocus(window);
    if (focus == onecommander::TypingFocus::Other)
        return std::nullopt;
    return PaneTyping {automation.folder(), list};
}

bool goToInOneCommanderWindow(HWND window, const std::wstring& path)
{
    return OneCommanderAutomation(window).goTo(path);
}

namespace {

std::wstring oneCommanderProgram()
{
    if (const std::wstring running = programOf(oneCommanderWindow(false)); !running.empty())
        return running;
    constexpr const wchar_t* kKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\OneCommander.exe";
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        for (const DWORD view : {RRF_SUBKEY_WOW6464KEY, RRF_SUBKEY_WOW6432KEY}) {
            std::wstring exe = registryText(root, kKey, nullptr, view);
            if (exe.size() >= 2 && exe.front() == L'"' && exe.back() == L'"')
                exe = exe.substr(1, exe.size() - 2);
            if (!exe.empty() && isFile(exe))
                return exe;
        }
    }
    // MSI's default install and the Store's execution alias. No process is
    // started merely to detect it or to collect folders for Ctrl+G.
    for (const KNOWNFOLDERID& id : {FOLDERID_ProgramFiles, FOLDERID_LocalAppData}) {
        PWSTR folder = nullptr;
        const HRESULT result = ::SHGetKnownFolderPath(id, 0, nullptr, &folder);
        const std::wstring base = SUCCEEDED(result) ? folder : L"";
        ::CoTaskMemFree(folder);
        if (base.empty())
            continue;
        for (const wchar_t* suffix :
            {L"\\OneCommander\\OneCommander.exe", L"\\Microsoft\\WindowsApps\\OneCommander.exe"}) {
            if (isFile(base + suffix))
                return base + suffix;
        }
    }
    return {};
}

// Pulse (GitHub #41), an open-source file manager that draws its windows
// itself: nothing to ask, nothing for UI Automation but their titles. What
// they show is in its session file, which it saves at most every 3 s once
// something changed, from a timer of 100 ms (200 ms with its windows
// hidden): kPulseSaveWait is a little more.
constexpr const wchar_t* kPulseClass = L"PulseMainWindow";
constexpr auto kPulseSaveWait = std::chrono::milliseconds(3500);
// Its setup's entry under Programs and Features (an Inno Setup AppId, which
// its own setup kept): where it was installed, C:\Program Files\Pulse.
constexpr const wchar_t* kPulseUninstallKey
    = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{A3F47C2E-9D1B-4E58-8C6A-2B5D0F9E1734}_is1";

bool isPulseProgram(std::wstring_view path)
{
    return win32::equalsIgnoreCase(baseName(path), L"pulse.exe");
}

// Pulse's main windows, front to back; shown or not (one closed to the tray is hidden).
std::vector<HWND> pulseMainWindows()
{
    std::vector<HWND> windows;
    for (HWND hwnd = nullptr; (hwnd = ::FindWindowExW(nullptr, hwnd, kPulseClass, nullptr));) {
        if (isPulseProgram(programOf(hwnd)))
            windows.push_back(hwnd);
    }
    return windows;
}

std::wstring pulseProgram()
{
    for (HWND hwnd = nullptr; (hwnd = ::FindWindowExW(nullptr, hwnd, kPulseClass, nullptr));) {
        if (std::wstring program = programOf(hwnd); isPulseProgram(program))
            return remembering("Pulse", std::move(program)); // maybe the portable one, which leaves no trace in the registry
    }
    const std::pair<HKEY, DWORD> places[] {
        {HKEY_LOCAL_MACHINE, RRF_SUBKEY_WOW6464KEY}, {HKEY_LOCAL_MACHINE, RRF_SUBKEY_WOW6432KEY}, {HKEY_CURRENT_USER, 0}};
    for (const auto& [root, flags] : places) {
        for (const wchar_t* value : {L"InstallLocation", L"Inno Setup: App Path"}) {
            std::wstring dir = registryText(root, kPulseUninstallKey, value, flags);
            while (dir.ends_with(L'\\'))
                dir.pop_back();
            if (!dir.empty() && isFile(dir + L"\\pulse.exe"))
                return dir + L"\\pulse.exe";
        }
    }
    return remembered("Pulse");
}

// The Pulse that runs may take the front for what it is handed: that comes
// through a second pulse.exe (its single-instance hand-over), which can pass
// on only what foreground rights it was started with.
void letPulseToFront()
{
    DWORD pid = 0;
    if (const HWND window = ::FindWindowW(kPulseClass, nullptr); window && ::GetWindowThreadProcessId(window, &pid) && pid)
        ::AllowSetForegroundWindow(pid);
}

// The command lines of Kind::Custom (setCustomCommands).
std::mutex g_customMutex;
QString g_customOpen;
QString g_customReveal;

// Runs a custom command line for `path`; false when there is none, its
// program is not there, or it did not start.
bool runCustom(const QString& commandLine, const std::wstring& path, bool wait)
{
    const pathtext::CustomCommand command = pathtext::customCommand(commandLine, QString::fromStdWString(path));
    const QString program = customProgram(commandLine);
    if (command.program.isEmpty() || program.isEmpty()) {
        qWarning() << "The file manager command has no program to run:" << commandLine;
        return false;
    }
    const std::wstring exe = QDir::toNativeSeparators(program).toStdWString();
    return run(exe, command.arguments.toStdWString(), wait, folderOf(exe));
}

// The folder on disk that an Explorer tab shows; empty for Home, This PC, a
// search and the like.
std::wstring folderPath(IShellBrowser* browser)
{
    ComPtr<IShellView> view;
    ComPtr<IFolderView> folderView;
    ComPtr<IPersistFolder2> folder;
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(browser->QueryActiveShellView(&view)) || FAILED(view.As(&folderView))
        || FAILED(folderView->GetFolder(IID_PPV_ARGS(&folder))) || FAILED(folder->GetCurFolder(&pidl)) || !pidl)
        return {};
    std::wstring path;
    PWSTR name = nullptr;
    if (SUCCEEDED(::SHGetNameFromIDList(pidl, SIGDN_FILESYSPATH, &name))) {
        path = name;
        ::CoTaskMemFree(name);
    }
    ::ILFree(pidl);
    return path;
}

struct ExplorerTab {
    HWND window;
    HWND tab;
    std::wstring path;
};

// What the shell's list of windows answered: for the diagnostics.
struct ShellListing {
    HRESULT result = S_OK;
    long items = 0;
    bool gaveUp = false; // a window took longer than kShellListLimit to answer
};

// How long the shell's list and the windows in it may take to answer, all
// together (they answer in a few milliseconds). A window that is busy never
// does; the rest is then left unasked (ComCallLimit: each further call would
// cost a second), and openFolders() reads the address bars instead.
constexpr auto kShellListLimit = std::chrono::milliseconds(500);

// Each tab of each Explorer window that shows a folder on disk.
std::vector<ExplorerTab> explorerTabs(ShellListing* listing = nullptr)
{
    const ComCallLimit limit(kShellListLimit);
    ComPtr<IShellWindows> windows;
    long count = 0;
    HRESULT result = ::CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows));
    if (SUCCEEDED(result))
        result = windows->get_Count(&count);
    if (listing)
        *listing = {result, count, limit.passed()};
    if (FAILED(result))
        return {};
    std::vector<ExplorerTab> tabs;
    for (long i = 0; i < count; ++i) {
        if (limit.passed()) {
            if (listing)
                listing->gaveUp = true;
            break;
        }
        VARIANT index {};
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<IDispatch> item;
        ComPtr<IServiceProvider> services;
        ComPtr<IShellBrowser> browser;
        HWND tab = nullptr;
        if (windows->Item(index, &item) != S_OK || !item || FAILED(item.As(&services))
            || FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser)))
            || FAILED(browser->GetWindow(&tab)) || !tab)
            continue;
        // Other file managers put their windows in the shell's list too (Arke
        // does, for a cloud folder any of its tabs shows: GitHub #679). No
        // Explorer windows: each is asked what it shows by its own interface.
        const HWND frame = folderview::frameOf(tab);
        if (const std::optional<Kind> kind = kindOf(frame); kind && *kind != Kind::Explorer)
            continue;
        std::wstring path = folderPath(browser.Get());
        if (!path.empty())
            tabs.push_back({frame, tab, std::move(path)});
    }
    if (listing && limit.passed())
        listing->gaveUp = true; // at the last window
    return tabs;
}

// The shell's window (an IWebBrowser2) of an Explorer tab, and its browser.
bool findTab(HWND tab, ComPtr<IWebBrowser2>& web, ComPtr<IShellBrowser>& browser)
{
    ComPtr<IShellWindows> windows;
    long count = 0;
    if (FAILED(::CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows)))
        || FAILED(windows->get_Count(&count)))
        return false;
    for (long i = 0; i < count; ++i) {
        VARIANT index {};
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<IDispatch> item;
        ComPtr<IServiceProvider> services;
        HWND window = nullptr;
        if (windows->Item(index, &item) != S_OK || !item || FAILED(item.As(&services))
            || FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser)))
            || FAILED(browser->GetWindow(&window)) || window != tab)
            continue;
        return SUCCEEDED(item.As(&web));
    }
    return false;
}

// The tab goes to `folder`, as going there in it would (its Back button
// comes back).
bool navigate(IWebBrowser2* web, const std::wstring& folder)
{
    VARIANT target {};
    target.vt = VT_BSTR;
    target.bstrVal = ::SysAllocString(folder.c_str());
    VARIANT empty {};
    const HRESULT hr = web->Navigate2(&target, &empty, &empty, &empty, &empty);
    ::VariantClear(&target);
    return SUCCEEDED(hr);
}

// Whether the thread of the Explorer window `root` has the keyboard on its
// files and folders (a DirectUIHWND under SHELLDLL_DefView in that window).
bool filesFocused(HWND root)
{
    GUITHREADINFO info {sizeof(GUITHREADINFO)};
    if (!::GetGUIThreadInfo(::GetWindowThreadProcessId(root, nullptr), &info) || !info.hwndFocus)
        return false;
    const folderview::Hit hit = folderview::classify(info.hwndFocus, {});
    return hit.surface == folderview::Surface::Explorer && hit.root == root;
}

bool waitFor(std::predicate auto done, std::chrono::milliseconds limit)
{
    const auto end = std::chrono::steady_clock::now() + limit;
    while (!done()) {
        if (std::chrono::steady_clock::now() >= end)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

// The folders a Total Commander window shows: the panel with the focus first.
std::vector<std::wstring> totalCommanderFolders(HWND window)
{
    DWORD_PTR active = 0; // 1: the left panel, 2: the right one
    if (!::SendMessageTimeoutW(window, kTotalCommanderAsk, 1000, 0, SMTO_ABORTIFHUNG, 1000, &active))
        return {};
    std::vector<std::wstring> folders;
    // The text over the left file list (9), the right one (10): "c:\Windows\*.*".
    for (const WPARAM side : active == 2 ? std::initializer_list<WPARAM> {10, 9} : std::initializer_list<WPARAM> {9, 10}) {
        DWORD_PTR label = 0;
        if (!::SendMessageTimeoutW(window, kTotalCommanderAsk, side, 0, SMTO_ABORTIFHUNG, 1000, &label) || !label)
            continue;
        const std::wstring folder = pathtext::folderFromTotalCommander(
            QString::fromStdWString(caption(reinterpret_cast<HWND>(label)))).toStdWString();
        if (!folder.empty() && isFolder(folder)) // not inside an archive
            folders.push_back(folder);
    }
    return folders;
}

// What Directory Opus answers to `dopusrt /info <file>,<what>` (XML);
// nothing when it did not, or has no window open: asking would start it.
// Why it did not goes to the log: all the user sees is that Space, or a
// jump, did nothing (GitHub #642).
std::optional<QByteArray> opusAnswer(const std::wstring& what)
{
    if (!::FindWindowW(L"dopus.lister", nullptr))
        return std::nullopt;
    const auto failed = [&what](const char* why) {
        qWarning().noquote() << "Directory Opus not asked" << QString::fromStdWString(what) << "-" << why;
        return std::nullopt;
    };
    const std::wstring rt = opusProgram();
    if (rt.empty())
        return failed("its dopusrt.exe was not found");
    wchar_t temp[MAX_PATH + 1] {};
    const DWORD n = ::GetTempPathW(MAX_PATH + 1, temp);
    if (n == 0 || n > MAX_PATH)
        return failed("no temporary folder");
    static std::atomic<unsigned> asked {0};
    const std::wstring file = std::wstring(temp, n) + L"WinShun-opus-" + std::to_wstring(::GetCurrentProcessId()) + L'-'
        + std::to_wstring(++asked) + L".xml";
    // It answers in a file, written by the time dopusrt.exe ends (some 50 ms).
    const win32::UniqueHandle process = shell::startUnelevated(rt, L"/info " + quoted(file) + L',' + what);
    if (!process.valid())
        return failed("dopusrt.exe did not start");
    if (::WaitForSingleObject(process.get(), 3000) != WAIT_OBJECT_0) {
        ::TerminateProcess(process.get(), 1);
        ::DeleteFileW(file.c_str());
        return failed("no answer in 3 s");
    }
    QFile answer(QString::fromStdWString(file));
    if (!answer.open(QIODevice::ReadOnly)) {
        answer.remove();
        return failed("it left no answer");
    }
    const QByteArray xml = answer.readAll();
    answer.close();
    answer.remove();
    return xml;
}

// Which folders its windows show (the XML of pathtext::opusTabs).
std::optional<QByteArray> opusPathsAnswer()
{
    return opusAnswer(L"paths");
}

// The tabs of Directory Opus's windows; none while it has no window open.
QList<pathtext::OpusTab> opusTabs(bool existingOnly = true)
{
    QList<pathtext::OpusTab> tabs = pathtext::opusTabs(opusPathsAnswer().value_or(QByteArray()));
    if (existingOnly)
        tabs.removeIf([](const pathtext::OpusTab& tab) { return !isFolder(tab.path.toStdWString()); }); // archives
    return tabs;
}

// Directory Opus selects what Go OPENCONTAINER shows, and leaves selected
// what the tab it lands in had selected already (the folder shown there
// before), out of sight maybe: `name` is then selected alone in `folder`,
// once the tab dopusrt's commands go to (in front on the side with the
// focus, in the lister used last) shows that folder. A new tab comes up a
// moment after the Go's dopusrt.exe has ended, later while Opus starts or is
// busy: a Select sent before it would empty the tab that was in front (Opus
// 13.25). Nothing is selected when it does not show it within 3 s. `rt` is
// dopusrt.exe; the Go before it was waited for.
void selectAloneInOpus(const std::wstring& rt, const std::wstring& folder, const QString& name, bool wait)
{
    const QString wanted = QString::fromStdWString(folder);
    const bool there = waitFor(
        [&] {
            return std::ranges::any_of(opusTabs(false), [&](const pathtext::OpusTab& tab) {
                return tab.active && tab.state == 1 && pathtext::sameFolder(tab.path, wanted);
            });
        },
        std::chrono::milliseconds(3000));
    if (there)
        run(rt, L"/acmd Select " + quoted(name.toStdWString()) + L" EXACT DESELECTNOMATCH", wait);
}

// Where Pulse keeps its session, the portable copy too: every window's place,
// tabs and panes.
std::wstring pulseSessionFile()
{
    PWSTR folder = nullptr;
    std::wstring file;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder)))
        file = std::wstring(folder) + L"\\Pulse\\session.json";
    ::CoTaskMemFree(folder);
    return file;
}

// When a file was written last; zero when it is not there.
FILETIME writtenAt(const std::wstring& file)
{
    WIN32_FILE_ATTRIBUTE_DATA data {};
    return ::GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data) ? data.ftLastWriteTime : FILETIME {};
}

struct SharedRead {
    QByteArray bytes;
    FILETIME written {};
};

// A file's bytes and when they were written, read with every sharing allowed:
// Pulse replaces its session file whole (MoveFileEx over it), which a reader
// without FILE_SHARE_DELETE would make fail, its last save as it exits too.
SharedRead readShared(const std::wstring& file)
{
    SharedRead read;
    const win32::UniqueHandle handle(::CreateFileW(file.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    LARGE_INTEGER size {};
    if (!handle.valid() || !::GetFileSizeEx(handle.get(), &size) || size.QuadPart <= 0
        || size.QuadPart > 64 * 1024 * 1024) // Pulse's own limit
        return read;
    QByteArray bytes(static_cast<qsizetype>(size.QuadPart), Qt::Uninitialized);
    DWORD got = 0;
    if (!::ReadFile(handle.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr)
        || !::GetFileTime(handle.get(), nullptr, nullptr, &read.written))
        return read;
    bytes.truncate(got);
    read.bytes = std::move(bytes);
    return read;
}

// The version of Pulse's session a wait was spent on in vain, and the title
// its window had then (pulseSession).
std::mutex g_pulseMutex;
FILETIME g_pulseWaited {};
std::wstring g_pulseWaitedTitle;

// What Pulse's windows show, as its session says (`windows`: its main
// windows, pulseMainWindows). Saved a few seconds late (kPulseSaveWait),
// while a window's title changes at once: with one window open, whose title
// names the folder in its front pane ("乙 — Pulse"), a session that names
// another is waited for, so that Ctrl+G right after going somewhere in Pulse
// goes there and not to the folder before. Once per version of the file and
// title: one the session never names costs one wait, not one each time,
// while going on to another folder is waited for again. More windows are
// called by names of their own ("t — Pulse", for the folder their panes
// have in common): the session goes as it is then, a few seconds old at
// worst.
QList<pathtext::PulseWindow> pulseSession(const std::vector<HWND>& windows)
{
    const std::wstring file = windows.empty() ? std::wstring() : pulseSessionFile();
    if (file.empty())
        return {};
    SharedRead read = readShared(file);
    QList<pathtext::PulseWindow> session = pathtext::pulseWindows(read.bytes);
    std::wstring title;
    const auto current = [&] {
        if (windows.size() != 1 || session.isEmpty() || session.front().frontName.isEmpty())
            return true;
        title = caption(windows.front());
        return title == pathtext::pulseTitle(session.front().frontName).toStdWString();
    };
    if (current())
        return session;
    {
        const std::lock_guard lock(g_pulseMutex);
        if (::CompareFileTime(&g_pulseWaited, &read.written) == 0 && g_pulseWaitedTitle == title)
            return session;
    }
    const FILETIME stale = read.written;
    if (waitFor([&] {
            const FILETIME now = writtenAt(file);
            return ::CompareFileTime(&now, &stale) != 0;
        }, kPulseSaveWait)) {
        read = readShared(file);
        session = pathtext::pulseWindows(read.bytes);
    }
    if (!current()) {
        const std::lock_guard lock(g_pulseMutex);
        g_pulseWaited = read.written;
        g_pulseWaitedTitle = title;
    }
    return session;
}

// Whether Pulse's `window` is where the session says `w` is when restored,
// as Pulse sees it: GetWindowPlacement scales it for a thread of another DPI
// awareness.
bool samePlace(HWND window, const pathtext::PulseWindow& w)
{
    const DPI_AWARENESS_CONTEXT ours = ::SetThreadDpiAwarenessContext(::GetWindowDpiAwarenessContext(window));
    WINDOWPLACEMENT placement {sizeof(WINDOWPLACEMENT)};
    const bool got = ::GetWindowPlacement(window, &placement);
    if (ours)
        ::SetThreadDpiAwarenessContext(ours);
    const RECT& r = placement.rcNormalPosition;
    return got && r.left == w.left && r.top == w.top && r.right == w.right && r.bottom == w.bottom;
}

struct PulseShown {
    HWND window;
    QList<pathtext::XYplorerTab> folders; // as pathtext::PulseWindow's, on disk
};

// Each main window of Pulse, front to back, with the folders on disk it
// shows: the only one is the session's first (the one used last); more are
// told apart by their places, each taken once. One moved or opened since the
// session was saved is not in it: it shows nothing until the next save.
std::vector<PulseShown> pulseShown()
{
    const std::vector<HWND> windows = pulseMainWindows();
    const QList<pathtext::PulseWindow> session = pulseSession(windows);
    std::vector<bool> taken(static_cast<std::size_t>(session.size()), false);
    std::vector<PulseShown> shown;
    for (const HWND window : windows) {
        qsizetype found = -1;
        for (qsizetype i = 0; i < session.size() && found < 0; ++i) {
            if (!taken[static_cast<std::size_t>(i)] && (windows.size() == 1 || samePlace(window, session[i])))
                found = i;
        }
        if (found < 0)
            continue;
        taken[static_cast<std::size_t>(found)] = true;
        PulseShown entry {window, session[found].folders};
        entry.folders.removeIf([](const pathtext::XYplorerTab& f) { return !isFolder(f.path.toStdWString()); }); // archives, gone
        shown.push_back(std::move(entry));
    }
    return shown;
}

} // namespace

std::optional<Kind> kindOf(HWND window)
{
    wchar_t name[512] {}; // WPF includes the assembly name and a GUID
    if (!window || ::GetClassNameW(window, name, static_cast<int>(std::size(name))) == 0)
        return std::nullopt;
    if (::wcscmp(name, L"CabinetWClass") == 0)
        return Kind::Explorer;
    if (::wcscmp(name, L"TTOTAL_CMD") == 0)
        return Kind::TotalCommander;
    if (::wcscmp(name, L"dopus.lister") == 0)
        return Kind::DirectoryOpus;
    if (::wcscmp(name, L"ThunderRT6FormDC") == 0 && isXYplorerMain(window))
        return Kind::XYplorer;
    if (::wcscmp(name, kPulseClass) == 0 && isPulseProgram(programOf(window)))
        return Kind::Pulse;
    if (std::wstring_view(name).starts_with(L"HwndWrapper[") && !::GetWindow(window, GW_OWNER)
        && win32::equalsIgnoreCase(baseName(programOf(window)), L"OneCommander.exe"))
        return Kind::OneCommander;
    if (::wcscmp(name, kArkeClass) == 0) // its menus and other popups are ArkeWindow.Popup
        return Kind::Arke;
    // GPUI's windows (Zed::Window up to Rustyfiles 1.3.1, GPUI::Window from
    // 1.3.2): a main one is a normal window of its own (its menus and popups
    // are tool windows; its Open and Save window belongs to the program that
    // asked). Checked before Tessoa so Rustyfiles avoids a duplicate programOf.
    if ((::wcscmp(name, L"GPUI::Window") == 0 || ::wcscmp(name, L"Zed::Window") == 0)
        && !::GetWindow(window, GW_OWNER)
        && (::GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_APPWINDOW | WS_EX_TOOLWINDOW)) == WS_EX_APPWINDOW
        && win32::equalsIgnoreCase(baseName(programOf(window)), L"rustyfiles.exe"))
        return Kind::Rustyfiles;
    // Tessoa creates a visible WS_EX_TOOLWINDOW "Winit Thread Event Target"
    // window alongside its main window, plus hidden WorkerW/IME helper windows.
    // Skip pickers, helper classes and tool windows so firstWindow()/openFolders()
    // only target real Tessoa main windows.
    if (::wcscmp(name, L"tessoa.picker") != 0
        && ::wcscmp(name, L"Winit Thread Event Target") != 0
        && ::wcscmp(name, L"WorkerW") != 0
        && ::wcscmp(name, L"IME") != 0
        && ::wcscmp(name, L"MSCTFIME UI") != 0
        && !(::GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
        && ::GetAncestor(window, GA_ROOT) == window && !::GetWindow(window, GW_OWNER)
        && win32::equalsIgnoreCase(baseName(programOf(window)), L"tessoa.exe"))
        return Kind::Tessoa;
    return std::nullopt;
}

namespace {

// The Explorer windows on the screen, and whether one of them is not
// answering: the questions to the shell's list go to each window's own
// thread and have no time limit, so with a hung one they are not asked.
struct ExplorerFrames {
    int shown = 0;
    bool hung = false;
};

ExplorerFrames explorerFrames()
{
    ExplorerFrames frames;
    ::EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            wchar_t name[32] {};
            if (::IsWindowVisible(hwnd) && ::GetClassNameW(hwnd, name, static_cast<int>(std::size(name))) > 0
                && ::wcscmp(name, L"CabinetWClass") == 0) {
                auto& frames = *reinterpret_cast<ExplorerFrames*>(param);
                ++frames.shown;
                frames.hung = frames.hung || ::IsHungAppWindow(hwnd);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&frames));
    return frames;
}

// Explorer windows are open and the shell's list did not tell of them all
// (a Windows 10 user's Ctrl+G did nothing, and the package could not say
// why): how many windows, what the list answered, how many folders came from
// it and how many from the address bars. Once for each such state, not at
// each look; numbers only.
void recordExplorerListing(const ExplorerFrames& frames, const ShellListing& listing, qsizetype told, int byAddress)
{
    if (!diagnostics::enabled())
        return;
    const QString result = u"0x%1"_s.arg(static_cast<quint32>(listing.result), 8, 16, QLatin1Char('0'));
    const QString state = u"%1 %2 %3 %4 %5 %6 %7"_s.arg(frames.shown).arg(frames.hung).arg(result).arg(listing.items).arg(told).arg(byAddress)
        .arg(listing.gaveUp);
    static QMutex mutex;
    static QString last;
    {
        const QMutexLocker lock(&mutex);
        if (state == last)
            return;
        last = state;
    }
    diagnostics::record(u"explorer-folders"_s,
        {{u"windows"_s, frames.shown}, {u"hung"_s, frames.hung}, {u"shell_result"_s, result},
            {u"shell_items"_s, static_cast<qint64>(listing.items)}, {u"gave_up"_s, listing.gaveUp}, {u"told"_s, told},
            {u"by_address"_s, byAddress}});
}

} // namespace

std::wstring explorerAddressFolder(HWND frame)
{
    for (HWND band = ::FindWindowExW(frame, nullptr, L"WorkerW", nullptr); band;
        band = ::FindWindowExW(frame, band, L"WorkerW", nullptr)) {
        HWND crumbs = band;
        for (const wchar_t* name : {L"ReBarWindow32", L"Address Band Root", L"msctls_progress32", L"Breadcrumb Parent", L"ToolbarWindow32"}) {
            if (!(crumbs = ::FindWindowExW(crumbs, nullptr, name, nullptr)))
                break;
        }
        if (!crumbs)
            continue;
        // "Address: <folder>" in the language of Windows; a search's or a library's names no folder on disk.
        std::wstring folder = pathtext::folderFromAddress(QString::fromStdWString(caption(crumbs))).toStdWString();
        return isFolder(folder) ? folder : std::wstring();
    }
    return {};
}

// Clover 3.5.6, as measured: each tab is a holder (Clover_WidgetWin_1) with a
// File Explorer window in it that has no WS_CHILD, so no top-level window,
// and the shell's list tells them in the order the tabs were opened. The
// shown tab's holder is a child of Clover's window (Clover_WidgetWin_0); the
// others are taken out to the desktop, hidden. Minimized, Clover hides the
// shown one too, so visibility tells nothing: its place does.
HWND cloverShownTab(HWND frame)
{
    if (!frame) // FindWindowEx would search the desktop's own, where the holders taken out are
        return nullptr;
    for (HWND holder = ::FindWindowExW(frame, nullptr, L"Clover_WidgetWin_1", nullptr); holder;
        holder = ::FindWindowExW(frame, holder, L"Clover_WidgetWin_1", nullptr)) {
        if (const HWND tab = ::FindWindowExW(holder, nullptr, L"CabinetWClass", nullptr))
            return tab;
    }
    return nullptr;
}

namespace {
std::atomic<HWND> g_usedLast {nullptr};
}

void noteUsed(HWND window)
{
    g_usedLast.store(window, std::memory_order_relaxed);
}

HWND usedLast()
{
    return g_usedLast.load(std::memory_order_relaxed);
}

std::vector<Folder> openFolders()
{
    const ExplorerFrames frames = explorerFrames();
    ShellListing listing;
    struct Search {
        std::vector<ExplorerTab> explorer;
        QList<pathtext::OpusTab> opus;
        std::vector<PulseShown> pulse;
        std::vector<Folder> onTop; // each window's folder in front
        HWND first = nullptr; // the window the first of them is from
        std::vector<Folder> behind; // the others
        std::vector<std::pair<std::size_t, HWND>> oneCommander;
        std::optional<QList<pathtext::ArkeWindow>> arke; // asked at its first window
        std::optional<QList<pathtext::RustyfilesWindow>> rustyfiles; // asked at its first window
        bool rustyfilesAll = false; // older Rustyfiles without hwnd in its answer
        int byAddress = 0; // Explorer windows the shell's list did not tell of
    } search {frames.hung ? std::vector<ExplorerTab>() : explorerTabs(&listing), opusTabs(), pulseShown(), {}, {}, {}, {}};
    // Top-level windows come front to back, and so do a window's children.
    ::EnumWindows(
        [](HWND top, LPARAM param) -> BOOL {
            auto& search = *reinterpret_cast<Search*>(param);
            const auto noteFirst = qScopeGuard([&search, top, had = search.onTop.size()] {
                if (had == 0 && !search.onTop.empty())
                    search.first = top;
            });
            // Clover: the Explorer window it shows stands for it, in its place.
            const HWND held = cloverShownTab(top);
            const HWND hwnd = held ? held : top;
            // Explorer: Windows 11 has a child per tab (all of them visible), the tab on top first.
            bool first = true;
            bool told = false;
            for (HWND child = ::FindWindowExW(hwnd, nullptr, L"ShellTabWindowClass", nullptr); child;
                child = ::FindWindowExW(hwnd, child, L"ShellTabWindowClass", nullptr)) {
                for (const ExplorerTab& tab : search.explorer) {
                    if (tab.tab == child) {
                        (first ? search.onTop : search.behind).push_back({tab.path, Kind::Explorer});
                        told = true;
                    }
                }
                first = false;
            }
            for (const ExplorerTab& tab : search.explorer) { // a window without such children
                if (tab.window == hwnd && tab.tab == hwnd) {
                    search.onTop.push_back({tab.path, Kind::Explorer});
                    told = true;
                }
            }
            const std::optional<Kind> kind = kindOf(hwnd);
            if (kind == Kind::Explorer && !told && ::IsWindowVisible(hwnd)) {
                // Not in the shell's list, or that was not asked (a hung
                // window): what its address bar names (Windows 10).
                if (std::wstring folder = explorerAddressFolder(hwnd); !folder.empty()) {
                    search.onTop.push_back({std::move(folder), *kind});
                    ++search.byAddress;
                }
            }
            if (kind == Kind::TotalCommander && ::IsWindowVisible(hwnd)) {
                first = true;
                for (std::wstring& folder : totalCommanderFolders(hwnd))
                    (std::exchange(first, false) ? search.onTop : search.behind).push_back({std::move(folder), *kind});
            } else if (kind == Kind::DirectoryOpus) {
                // The tab in front on the side with the focus, the other side's, the tabs behind.
                for (const int state : {1, 2, 0}) {
                    for (const pathtext::OpusTab& tab : std::as_const(search.opus)) {
                        if (tab.lister == reinterpret_cast<quintptr>(hwnd) && tab.state == state)
                            (state == 1 ? search.onTop : search.behind).push_back({tab.path.toStdWString(), *kind});
                    }
                }
            } else if (kind == Kind::XYplorer && ::IsWindowVisible(hwnd)) {
                // Likewise; asked window by window (a window in the tray is not shown: not asked).
                const QList<pathtext::XYplorerTab> tabs = xyplorerTabs(hwnd);
                for (const int state : {1, 2, 0}) {
                    for (const pathtext::XYplorerTab& tab : tabs) {
                        if (tab.state == state)
                            (state == 1 ? search.onTop : search.behind).push_back({tab.path.toStdWString(), *kind});
                    }
                }
            } else if (kind == Kind::Pulse && ::IsWindowVisible(hwnd)) {
                // Likewise, as its session says (in that order already); one in the tray left out.
                for (const PulseShown& shown : search.pulse) {
                    if (shown.window != hwnd)
                        continue;
                    for (const pathtext::XYplorerTab& folder : shown.folders)
                        (folder.state == 1 ? search.onTop : search.behind).push_back({folder.path.toStdWString(), *kind});
                }
            } else if (kind == Kind::OneCommander && ::IsWindowVisible(hwnd)) {
                search.oneCommander.emplace_back(search.onTop.size(), hwnd);
                search.onTop.push_back({{}, *kind}); // reserve its place in Z order
            } else if (kind == Kind::Tessoa && ::IsWindowVisible(hwnd)) {
                const auto listing = tessoa::tabs(hwnd);
                if (listing.api == 1) {
                    if (const QString path = tessoa::currentFolder(hwnd); !path.isEmpty())
                        search.onTop.push_back({path.toStdWString(), *kind});
                }
                // All windows' current folders come before other panes and
                // background tabs. A virtual current page has no 'c' row.
                for (const auto state : {u'c', u'v', u'b'}) {
                    for (const auto& tab : listing.tabs) {
                        if (tab.state == state)
                            (state == u'c' ? search.onTop : search.behind).push_back({tab.path.toStdWString(), *kind, state != u'c'});
                    }
                }
            } else if (kind == Kind::Arke && ::IsWindowVisible(hwnd)) {
                if (!search.arke)
                    search.arke = arkeWindows(hwnd);
                for (const pathtext::ArkeWindow& window : std::as_const(*search.arke)) {
                    if (window.window != reinterpret_cast<quintptr>(hwnd))
                        continue;
                    for (const pathtext::XYplorerTab& folder : window.folders)
                        (folder.state == 1 ? search.onTop : search.behind).push_back({folder.path.toStdWString(), *kind});
                }
            } else if (kind == Kind::Rustyfiles && ::IsWindowVisible(hwnd)) {
                if (!search.rustyfiles)
                    search.rustyfiles = rustyfilesWindows(hwnd);
                const bool byHandle = std::ranges::any_of(
                    *search.rustyfiles, [](const pathtext::RustyfilesWindow& w) { return w.window != 0; });
                if (byHandle) {
                    for (const pathtext::RustyfilesWindow& window : std::as_const(*search.rustyfiles)) {
                        if (window.window != reinterpret_cast<quintptr>(hwnd))
                            continue;
                        for (const pathtext::XYplorerTab& folder : window.folders)
                            (folder.state == 1 ? search.onTop : search.behind).push_back({folder.path.toStdWString(), *kind});
                    }
                } else if (!std::exchange(search.rustyfilesAll, true)) {
                    // Older Rustyfiles (before hwnd in the state answer): all
                    // windows where the first one is, active first.
                    for (const pathtext::RustyfilesWindow& window : std::as_const(*search.rustyfiles)) {
                        for (const pathtext::XYplorerTab& folder : window.folders)
                            (folder.state == 1 ? search.onTop : search.behind).push_back({folder.path.toStdWString(), *kind});
                    }
                }
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    // Explorer windows held in another window's tabs and not the one shown
    // there (Clover's tabs behind) are no top-level windows: theirs after all
    // the others (the list drops the ones already in it).
    for (const ExplorerTab& tab : search.explorer)
        search.behind.push_back({tab.path, Kind::Explorer});
    if (frames.shown > 0
        && (frames.hung || listing.gaveUp || FAILED(listing.result) || listing.items == 0 || search.byAddress > 0))
        recordExplorerListing(frames, listing, static_cast<qsizetype>(search.explorer.size()), search.byAddress);
    // UI Automation can pump window messages. Ask after the User32
    // enumeration returns, retaining the captured windows' front-to-back order.
    for (const auto& [at, window] : search.oneCommander) {
        const OneCommanderAutomation automation(window);
        std::wstring folder = automation.folder();
        search.onTop[at].path = folder;
        if (folder.empty())
            continue;
        const auto tabs = automation.tabs(window, folder);
        for (const int state : {2, 0}) {
            for (const auto& tab : tabs) {
                if (tab.state == state && isFolder(tab.path.toStdWString()))
                    search.behind.push_back({tab.path.toStdWString(), Kind::OneCommander});
            }
        }
    }
    std::vector<Folder> folders;
    for (const auto* list : {&search.onTop, &search.behind}) {
        for (const Folder& folder : *list) {
            if (folder.path.empty())
                continue;
            if (std::ranges::none_of(folders, [&](const Folder& f) { return ::_wcsicmp(f.path.c_str(), folder.path.c_str()) == 0; }))
                folders.push_back(folder);
        }
    }
    // The window used last, put away since: minimized it is behind every
    // other window, hidden (in the notification area) it is not among them,
    // and the order above tells another window's folder first. Still on the
    // screen, the order of the windows is the better word: a window that
    // only opened in front is not always told as come to the front.
    const HWND used = g_usedLast.load(std::memory_order_relaxed);
    if (!used || !::IsWindow(used)) {
        HWND gone = used;
        g_usedLast.compare_exchange_strong(gone, nullptr, std::memory_order_relaxed); // closed: a handle may be given out again
    } else if (used != search.first && (::IsIconic(used) || !::IsWindowVisible(used))) {
        const HWND held = cloverShownTab(used); // Clover's: the tab it shows by now
        const HWND window = held ? held : used;
        if (const std::optional<Kind> kind = kindOf(window)) {
            if (std::wstring front = frontFolder(window); isFolder(front))
                return jumptargets::ordered(Folder {std::move(front), *kind}, folders, &Folder::path);
        }
    }
    return folders;
}

std::wstring explorerFolder(HWND tab)
{
    ComPtr<IWebBrowser2> web;
    ComPtr<IShellBrowser> browser;
    return findTab(tab, web, browser) ? folderPath(browser.Get()) : std::wstring();
}

std::optional<std::wstring> explorerPlace(HWND tab)
{
    ComPtr<IWebBrowser2> web;
    ComPtr<IShellBrowser> browser;
    if (!findTab(tab, web, browser))
        return std::nullopt;
    std::wstring folder = folderPath(browser.Get());
    if (!folder.empty())
        return folder;
    ComPtr<IShellView> view;
    ComPtr<IFolderView> folderView;
    ComPtr<IPersistFolder2> shown;
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(browser->QueryActiveShellView(&view)) || FAILED(view.As(&folderView))
        || FAILED(folderView->GetFolder(IID_PPV_ARGS(&shown))) || FAILED(shown->GetCurFolder(&pidl)) || !pidl)
        return std::nullopt;
    PWSTR name = nullptr;
    const bool everywhere = SUCCEEDED(::SHGetNameFromIDList(pidl, SIGDN_DESKTOPABSOLUTEPARSING, &name)) && searchtyping::wholePcPlace(name);
    ::CoTaskMemFree(name);
    ::ILFree(pidl);
    return everywhere ? std::optional(std::wstring()) : std::nullopt;
}

bool goTo(HWND tab, const std::wstring& folder)
{
    ComPtr<IWebBrowser2> web;
    ComPtr<IShellBrowser> browser;
    return findTab(tab, web, browser) && navigate(web.Get(), folder);
}

bool selectInExplorer(HWND tab, const std::wstring& folder, const std::wstring& path,
    const std::function<bool()>& current)
{
    const auto active = [&] {
        if (!current() || !::IsWindow(tab))
            return false;
        const HWND root = folderview::frameOf(tab);
        const HWND first = ::FindWindowExW(root, nullptr, L"ShellTabWindowClass", nullptr);
        return !first || first == tab;
    };
    if (!active())
        return false;
    const auto identity = [](const std::wstring& value) {
        const auto mapped = unc::fromMappedDrive(value);
        return QString::fromStdWString(mapped.empty() ? value : mapped);
    };
    const QString expected = identity(folder);
    const QFileInfo chosen(identity(path));
    if (!pathtext::sameFolder(chosen.absolutePath(), expected) || chosen.fileName().isEmpty())
        return false;
    ComPtr<IWebBrowser2> web;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IFolderView> folderView;
    ComPtr<IShellFolder> shellFolder;
    if (!findTab(tab, web, browser) || !active()
        || !pathtext::sameFolder(identity(folderPath(browser.Get())), expected)
        || FAILED(browser->QueryActiveShellView(&view)) || FAILED(view.As(&folderView))
        || FAILED(folderView->GetFolder(IID_PPV_ARGS(&shellFolder))))
        return false;
    std::wstring name = chosen.fileName().toStdWString();
    PIDLIST_RELATIVE child = nullptr;
    if (FAILED(shellFolder->ParseDisplayName(nullptr, nullptr, name.data(), nullptr, &child, nullptr)) || !child)
        return false;
    // The item gets the view's cursor, but the search field keeps the keyboard.
    constexpr UINT flags = SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE | SVSI_FOCUSED | SVSI_NOTAKEFOCUS;
    const bool selected = active() && pathtext::sameFolder(identity(folderPath(browser.Get())), expected)
        && active() && SUCCEEDED(view->SelectItem(child, flags));
    ::CoTaskMemFree(child);
    return selected;
}

namespace {

// Explorer's own command for the tab at a place in the strip (what Ctrl+<n>
// sends; the Explorer tabs plugin uses the same): lParam is the 1-based place.
constexpr WPARAM kSelectExplorerTab = 0xA221;

HWND activeExplorerTab(HWND frame)
{
    return ::FindWindowExW(frame, nullptr, L"ShellTabWindowClass", nullptr); // the one on top first
}

// The tab windows are in z-order, not in the strip's: each place is tried
// until the wanted tab is the one on top. One second in all.
bool showExplorerTab(HWND frame, HWND tab)
{
    const HWND active = activeExplorerTab(frame);
    if (!active || active == tab)
        return true;
    std::size_t count = 0;
    for (HWND t = active; t; t = ::FindWindowExW(frame, t, L"ShellTabWindowClass", nullptr))
        ++count;
    const ULONGLONG until = ::GetTickCount64() + 1000;
    for (std::size_t place = 1; place <= count; ++place) {
        const ULONGLONG now = ::GetTickCount64();
        if (now >= until)
            break;
        DWORD_PTR result = 0;
        ::SendMessageTimeoutW(frame, WM_COMMAND, kSelectExplorerTab, static_cast<LPARAM>(place), SMTO_ABORTIFHUNG,
            static_cast<UINT>(until - now), &result);
        if (activeExplorerTab(frame) == tab)
            return true;
    }
    return false;
}

} // namespace

bool revealInExplorerTab(const std::wstring& folder, const std::vector<std::wstring>& items)
{
    const QString wanted = QString::fromStdWString(folder);
    std::vector<ExplorerTab> shown = explorerTabs();
    std::erase_if(shown, [&](const ExplorerTab& tab) {
        return !tab.window || !pathtext::sameFolder(QString::fromStdWString(tab.path), wanted);
    });
    if (shown.empty())
        return false;
    // The tab its window has on top, else any; among those, the window nearest the front.
    const auto onTop = [](const ExplorerTab& tab) {
        const HWND active = activeExplorerTab(tab.window);
        return !active || active == tab.tab;
    };
    const ExplorerTab* chosen = nullptr;
    for (HWND frame = ::GetTopWindow(nullptr); frame; frame = ::GetWindow(frame, GW_HWNDNEXT)) {
        for (const ExplorerTab& tab : shown) {
            if (tab.window != frame)
                continue;
            if (onTop(tab)) {
                chosen = &tab;
                break;
            }
            if (!chosen)
                chosen = &tab;
        }
        if (chosen && onTop(*chosen))
            break;
    }
    if (!chosen || !showExplorerTab(chosen->window, chosen->tab))
        return false;
    ComPtr<IWebBrowser2> web;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    if (!findTab(chosen->tab, web, browser) || FAILED(browser->QueryActiveShellView(&view)) || !view)
        return false;
    bool first = true;
    for (const std::wstring& item : items) {
        PIDLIST_ABSOLUTE pidl = ::ILCreateFromPathW(item.c_str());
        if (!pidl)
            continue;
        const UINT flags = first ? SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE | SVSI_FOCUSED : SVSI_SELECT;
        if (SUCCEEDED(view->SelectItem(::ILFindLastID(pidl), flags)))
            first = false;
        ::ILFree(pidl);
    }
    if (first)
        return false; // the view has none of them (yet): Explorer's own way finds them
    bringToFront(chosen->window);
    view->UIActivate(SVUIA_ACTIVATE_FOCUS);
    return true;
}

bool goToKeepingFocus(HWND tab, const std::wstring& folder, const std::wstring& select)
{
    const HWND root = folderview::frameOf(tab);
    const auto inFront = [root] { return ::GetForegroundWindow() == root && filesFocused(root); };
    // Just handed the front, the window has not given its files the keyboard
    // back yet (docs/pitfalls.md: the file dialogs' "刚交还前台就操作"); gone
    // on from there, Explorer gives the new folder's files the focus too.
    waitFor(inFront, std::chrono::milliseconds(500));
    ComPtr<IWebBrowser2> web;
    ComPtr<IShellBrowser> browser;
    if (!findTab(tab, web, browser))
        return false;
    const QString wanted = QString::fromStdWString(folder);
    const auto showsWanted = [&] { return pathtext::sameFolder(QString::fromStdWString(folderPath(browser.Get())), wanted); };
    // Already there (an item to select in the folder shown): no navigation,
    // which would make a new view that loses the selection.
    if (select.empty() || !showsWanted()) {
        if (!navigate(web.Get(), folder))
            return false;
        waitFor(showsWanted, std::chrono::milliseconds(2000));
    }
    if (!select.empty()) {
        // The view lists the folder after it is shown: asked again until it
        // has the item (two seconds at most). Not found: the folder is open
        // all the same, true.
        PIDLIST_ABSOLUTE pidl = ::ILCreateFromPathW(select.c_str());
        if (pidl) {
            constexpr UINT flags = SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE | SVSI_FOCUSED;
            waitFor([&] {
                ComPtr<IShellView> view;
                return showsWanted() && SUCCEEDED(browser->QueryActiveShellView(&view)) && view
                    && SUCCEEDED(view->SelectItem(::ILFindLastID(pidl), flags));
            }, std::chrono::milliseconds(2000));
            ::ILFree(pidl);
        }
    }
    // The new view takes the focus as it comes; should it not have it (the
    // window was not in front with its files focused), it is given to it.
    if (::GetForegroundWindow() == root && !waitFor(inFront, std::chrono::milliseconds(300))) {
        ComPtr<IShellView> view;
        if (SUCCEEDED(browser->QueryActiveShellView(&view)) && view)
            view->UIActivate(SVUIA_ACTIVATE_FOCUS);
    }
    return true;
}

std::wstring program(Kind kind)
{
    switch (kind) {
    case Kind::TotalCommander:
        return totalCommanderProgram();
    case Kind::DirectoryOpus:
        return opusProgram();
    case Kind::XYplorer:
        return xyplorerProgram();
    case Kind::Pulse:
        return pulseProgram();
    case Kind::OneCommander:
        return oneCommanderProgram();
    case Kind::Arke:
        return arkeProgram();
    case Kind::Rustyfiles:
        return rustyfilesProgram();
    case Kind::Tessoa:
        return tessoaProgram();
    case Kind::Custom: {
        const std::lock_guard lock(g_customMutex);
        return QDir::toNativeSeparators(customProgram(g_customOpen)).toStdWString();
    }
    case Kind::Explorer:
        break;
    }
    return {};
}

bool installed(Kind kind)
{
    return kind == Kind::Explorer || kind == Kind::Custom || !program(kind).empty();
}

bool openFolder(Kind kind, const std::wstring& folder)
{
    if (kind == Kind::Custom) {
        QString command;
        {
            const std::lock_guard lock(g_customMutex);
            command = g_customOpen;
        }
        return runCustom(command, folder, false);
    }
    const std::wstring exe = program(kind);
    if (exe.empty())
        return false;
    switch (kind) {
    case Kind::TotalCommander: // in the copy that runs (/O), the panel with the focus (/S: /L is that one)
        return run(exe, L"/O /T /S /L=" + quoted(folder), false);
    case Kind::DirectoryOpus:
        return run(exe, L"/acmd Go " + quoted(folder) + L" NEWTAB=findexisting,tofront", false);
    case Kind::XYplorer: {
        const std::vector<HWND> windows = xyplorerWindows(true);
        HWND used = nullptr;
        if (runXYplorerScript("open"_L1, windows, exe,
                [&](const std::wstring& ours) {
                    return pathtext::xyplorerGoScript(
                        QString::fromStdWString(folder), {}, QString::fromStdWString(ours))
                        .toStdWString();
                },
                &used, true)) {
            bringToFront(used);
            return true;
        }
        // Not running, hidden in tray, or WM_COPYDATA script did not run (#941):
        // hand over via XYplorer's command line. "D:\" bare: a trailing backslash
        // before a closing quote would escape it.
        letXYplorerToFront(windows);
        return run(exe, folder.ends_with(L'\\') ? folder : quoted(folder), false);
    }
    case Kind::Pulse:
        // Its single-instance hand-over (pulse.exe <folder>) to the Pulse that
        // runs, or started on it. Its window that shows it already comes to
        // it; else it goes where Pulse puts any folder from outside: by its
        // setting, by default a new tab in the window used last, or a new
        // window when that one is busy or was used in the last 8 s.
        letPulseToFront();
        return run(exe, pathtext::commandArgument(QString::fromStdWString(folder)).toStdWString(), false);
    case Kind::OneCommander: {
        DWORD pid = 0;
        if (const HWND window = oneCommanderWindow(false); window && ::GetWindowThreadProcessId(window, &pid))
            ::AllowSetForegroundWindow(pid);
        return run(exe, L"-o " + pathtext::commandArgument(QString::fromStdWString(folder)).toStdWString() + L" -newtab",
            true, folderOf(exe)); // hand-over finishes before another pane command is sent
    }
    case Kind::Arke:
        // A new tab in its window used last. None open (not running, or only
        // in the notification area): its own hand-over opens a window on it.
        if (const HWND window = arkeWindow(); window && openInArke(window, folder, true))
            return true;
        return run(exe, pathtext::commandArgument(QString::fromStdWString(folder)).toStdWString(), false);
    case Kind::Rustyfiles:
        letRustyfilesToFront();
        return run(exe, pathtext::commandArgument(QString::fromStdWString(folder)).toStdWString(), false);
    case Kind::Tessoa:
        return tessoa::launch(exe, folder, false);
    case Kind::Custom:
    case Kind::Explorer:
        break;
    }
    return false;
}

bool goToInOpus(const std::wstring& folder)
{
    const std::wstring exe = opusProgram();
    return !exe.empty() && run(exe, L"/acmd Go " + quoted(folder), false);
}

std::optional<std::wstring> opusPlace(HWND view)
{
    const HWND root = ::GetAncestor(view, GA_ROOT);
    if (!folderview::isOpusFileDisplay(root, view))
        return std::nullopt;
    // DOpusRT's `tab` is the file-display container, while keyboard focus
    // belongs to its file-display child (measured with Opus 13.25).
    const quintptr container = reinterpret_cast<quintptr>(::GetParent(view));
    const std::optional<QByteArray> answer = opusPathsAnswer();
    if (!answer || !pathtext::opusAnswered(*answer))
        return std::nullopt;
    const QList<pathtext::OpusTab> tabs = pathtext::opusTabs(*answer);
    const auto shown = std::ranges::find_if(tabs, [&](const pathtext::OpusTab& tab) {
        return tab.lister == reinterpret_cast<quintptr>(root) && tab.tab == container;
    });
    // Not among them: This PC, which Opus 13.25 leaves out of its answer (and
    // what pathtext::opusTabs drops: FTP and the like). A library or the
    // inside of an archive is named there, and is no folder.
    if (shown == tabs.end())
        return std::wstring();
    std::wstring path = shown->path.toStdWString();
    return isFolder(path) ? std::move(path) : std::wstring();
}

std::wstring opusFolder(HWND view)
{
    return opusPlace(view).value_or(std::wstring());
}

std::optional<QList<pathtext::OpusItem>> opusSelection(HWND view)
{
    if (!folderview::isOpusFileDisplay(::GetAncestor(view, GA_ROOT), view))
        return std::nullopt;
    // listsel is asked by the tab, which is the display's container (see opusPlace).
    const auto tab = reinterpret_cast<quintptr>(::GetParent(view));
    const std::optional<QByteArray> answer = opusAnswer(L"listsel,0x" + QString::number(tab, 16).toStdWString());
    if (!answer)
        return std::nullopt;
    if (!pathtext::opusAnswered(*answer)) { // a version that does not know the question, say
        qWarning().noquote() << "Directory Opus did not say what is selected:" << QString::fromUtf8(answer->left(200));
        return std::nullopt;
    }
    return pathtext::opusSelection(*answer);
}

bool goToInOpusView(HWND root, HWND tab, const std::wstring& folder, const std::wstring& select)
{
    // /acmd targets the last active lister. Only send it while this same
    // lister and file display still have the keyboard; never another pane.
    const auto inFront = [&] {
        GUITHREADINFO info {sizeof info};
        return ::GetForegroundWindow() == root && ::GetAncestor(tab, GA_ROOT) == root
            && kindOf(root) == Kind::DirectoryOpus
            && ::GetGUIThreadInfo(::GetWindowThreadProcessId(root, nullptr), &info) && info.hwndFocus == tab
            && !(info.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
    };
    if (!waitFor(inFront, std::chrono::milliseconds(500)))
        return false;
    const std::wstring exe = opusProgram();
    if (exe.empty()
        || !run(exe,
            L"/acmd Go " + quoted(select.empty() ? folder : select) + (select.empty() ? L"" : L" OPENCONTAINER"), true))
        return false;
    if (!select.empty())
        selectAloneInOpus(exe, folder, QFileInfo(QString::fromStdWString(select)).fileName(), true);
    // Queries queued on the typing worker after this must see the new
    // folder. Opus can finish its Go after dopusrt has returned.
    const QString wanted = QString::fromStdWString(folder);
    return waitFor([&] { return pathtext::sameFolder(QString::fromStdWString(opusFolder(tab)), wanted); },
        std::chrono::milliseconds(2000));
}

std::wstring frontFolder(HWND window)
{
    const std::optional<Kind> kind = kindOf(window);
    if (!kind)
        return {};
    switch (*kind) {
    case Kind::Explorer: {
        const HWND tab = ::FindWindowExW(window, nullptr, L"ShellTabWindowClass", nullptr); // the one on top first
        return explorerFolder(tab ? tab : window);
    }
    case Kind::TotalCommander: {
        const std::vector<std::wstring> folders = totalCommanderFolders(window);
        return folders.empty() ? std::wstring() : folders.front();
    }
    case Kind::DirectoryOpus:
        for (const pathtext::OpusTab& tab : opusTabs()) {
            if (tab.lister == reinterpret_cast<quintptr>(window) && tab.state == 1)
                return tab.path.toStdWString();
        }
        return {};
    case Kind::XYplorer:
        for (const pathtext::XYplorerTab& tab : xyplorerTabs(window)) {
            if (tab.state == 1)
                return tab.path.toStdWString();
        }
        return {};
    case Kind::Pulse:
        for (const PulseShown& shown : pulseShown()) {
            if (shown.window != window)
                continue;
            for (const pathtext::XYplorerTab& folder : shown.folders) {
                if (folder.state == 1)
                    return folder.path.toStdWString();
            }
        }
        return {};
    case Kind::OneCommander:
        return OneCommanderAutomation(window).folder();
    case Kind::Tessoa:
        return tessoa::currentFolder(window).toStdWString();
    case Kind::Arke:
        for (const pathtext::ArkeWindow& shown : arkeWindows(window)) {
            if (shown.window != reinterpret_cast<quintptr>(window))
                continue;
            for (const pathtext::XYplorerTab& folder : shown.folders) {
                if (folder.state == 1)
                    return folder.path.toStdWString();
            }
        }
        return {};
    case Kind::Rustyfiles: {
        const QList<pathtext::RustyfilesWindow> windows = rustyfilesWindows(window);
        if (windows.isEmpty())
            return {};
        const auto activeFolder = [](const pathtext::RustyfilesWindow& shown) -> std::wstring {
            for (const pathtext::XYplorerTab& folder : shown.folders) {
                if (folder.state == 1)
                    return folder.path.toStdWString();
            }
            return {};
        };
        const bool byHandle = std::ranges::any_of(
            windows, [](const pathtext::RustyfilesWindow& w) { return w.window != 0; });
        if (byHandle) {
            for (const pathtext::RustyfilesWindow& shown : windows) {
                if (shown.window == reinterpret_cast<quintptr>(window))
                    return activeFolder(shown);
            }
            return {};
        }
        // Older Rustyfiles without hwnd: the one with the keyboard, or its only one.
        if (windows.front().active || windows.size() == 1)
            return activeFolder(windows.front());
        return {};
    }
    case Kind::Custom:
        break;
    }
    return {};
}

bool goToInFront(Kind kind, const std::wstring& folder)
{
    switch (kind) {
    case Kind::DirectoryOpus:
        return goToInOpus(folder);
    case Kind::TotalCommander: {
        // The copy that runs (/O), the panel with the focus (/S), its
        // current tab: without /T, which would open a new one.
        const std::wstring exe = totalCommanderProgram();
        return !exe.empty() && run(exe, L"/O /S /L=" + quoted(folder), false);
    }
    case Kind::XYplorer:
    case Kind::Pulse:
    case Kind::Rustyfiles:
        return openFolder(kind, folder);
    case Kind::OneCommander:
        if (const HWND window = oneCommanderWindow(); window && OneCommanderAutomation(window).goTo(folder)) {
            bringToFront(window);
            return true;
        }
        return false;
    case Kind::Arke: {
        const HWND window = arkeWindow();
        return (window && openInArke(window, folder, false)) || openFolder(kind, folder);
    }
    case Kind::Tessoa: {
        const HWND window = firstWindow(kind);
        return (window && tessoa::navigate(window, folder, false)) || openFolder(kind, folder);
    }
    case Kind::Explorer:
    case Kind::Custom:
        break;
    }
    return false;
}

bool goToInWindow(Kind kind, HWND root, HWND tab, const std::wstring& folder, const std::wstring& select)
{
    if (!root || !::IsWindow(root) || folder.empty())
        return false;
    switch (kind) {
    case Kind::Explorer:
        return goToKeepingFocus(tab ? tab : root, folder, select);
    case Kind::DirectoryOpus: {
        const std::wstring exe = opusProgram();
        if (exe.empty())
            return false;
        bringToFront(root);
        const auto inFront = [root] {
            return ::GetForegroundWindow() == root && kindOf(root) == Kind::DirectoryOpus;
        };
        if (!waitFor(inFront, std::chrono::milliseconds(500)))
            return false;
        if (!run(exe,
                L"/acmd Go " + quoted(select.empty() ? folder : select) + (select.empty() ? L"" : L" OPENCONTAINER"),
                !select.empty()))
            return false;
        if (!select.empty())
            selectAloneInOpus(exe, folder, QFileInfo(QString::fromStdWString(select)).fileName(), true);
        return true;
    }
    case Kind::TotalCommander: {
        const std::wstring exe = totalCommanderProgram();
        if (exe.empty())
            return false;
        DWORD pid = 0;
        if (::GetWindowThreadProcessId(root, &pid) && pid)
            ::AllowSetForegroundWindow(pid);
        if (select.empty())
            return run(exe, L"/O /S /L=" + quoted(folder), false);
        const QFileInfo info(QString::fromStdWString(select));
        const std::wstring args = std::wstring(L"/O /S ") + (info.isDir() && !info.isRoot() ? L"/P " : L"")
            + L"/L=" + quoted(select);
        return run(exe, args, false);
    }
    case Kind::XYplorer: {
        const QStringList names = select.empty() ? QStringList() : QStringList {QFileInfo(QString::fromStdWString(select)).fileName()};
        const std::wstring exe = programOf(root);
        if (!runXYplorerScript("in-window"_L1, {root}, exe,
                [&](const std::wstring& ours) {
                    return pathtext::xyplorerCurrentTabScript(
                        QString::fromStdWString(folder), names, QString::fromStdWString(ours))
                        .toStdWString();
                },
                nullptr, false))
            return false;
        bringToFront(root);
        return true;
    }
    case Kind::OneCommander: {
        const std::wstring target = select.empty() || isFolder(select) ? folder : select;
        if (!goToInOneCommanderWindow(root, target))
            return false;
        bringToFront(root);
        return true;
    }
    case Kind::Arke:
        return goToInArkeWindow(root, folder, select);
    case Kind::Tessoa:
        return tessoa::navigate(root, select.empty() ? folder : select, !select.empty(), tessoa::Target::Manager);
    case Kind::Pulse: {
        const std::wstring exe = pulseProgram();
        if (exe.empty())
            return false;
        if (select.empty())
            return openFolder(Kind::Pulse, folder);
        letPulseToFront();
        const QFileInfo info(QString::fromStdWString(select));
        const QString handed = info.isFile() ? QDir::toNativeSeparators(info.filePath()) : QString::fromStdWString(folder);
        return run(exe, pathtext::commandArgument(handed).toStdWString(), false);
    }
    case Kind::Rustyfiles: {
        const std::wstring exe = rustyfilesProgram();
        if (exe.empty())
            return false;
        if (select.empty())
            return openFolder(Kind::Rustyfiles, folder);
        letRustyfilesToFront();
        const QFileInfo info(QString::fromStdWString(select));
        const std::wstring arg = pathtext::commandArgument(QDir::toNativeSeparators(info.filePath())).toStdWString();
        return run(exe, info.isRoot() ? arg : L"--select " + arg, false);
    }
    case Kind::Custom:
        break;
    }
    return false;
}

bool openOpusPreferences()
{
    const std::wstring exe = opusProgram();
    return !exe.empty() && run(exe, L"/acmd Prefs", false);
}

std::wstring opusPrefsFile()
{
    const std::wstring file = qEnvironmentVariable("APPDATA").toStdWString()
        + L"\\GPSoftware\\Directory Opus\\ConfigFiles\\prefs.oxc";
    return isFile(file) ? file : std::wstring();
}

namespace {

// Directory Opus's process in this session, 0 if none.
DWORD opusProcess()
{
    DWORD session = 0;
    ::ProcessIdToSessionId(::GetCurrentProcessId(), &session);
    const win32::UniqueHandle snapshot(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot.valid())
        return 0;
    PROCESSENTRY32W entry {sizeof entry};
    for (BOOL more = ::Process32FirstW(snapshot.get(), &entry); more; more = ::Process32NextW(snapshot.get(), &entry)) {
        DWORD processSession = 0;
        if (::_wcsicmp(entry.szExeFile, L"dopus.exe") == 0 && ::ProcessIdToSessionId(entry.th32ProcessID, &processSession)
            && processSession == session)
            return entry.th32ProcessID;
    }
    return 0;
}

} // namespace

bool opusRunning()
{
    return opusProcess() != 0;
}

PrefsEdit editOpusPrefs(const std::function<std::optional<QByteArray>(const QByteArray&)>& edit)
{
    const std::wstring rt = opusProgram();
    const std::wstring file = opusPrefsFile();
    if (rt.empty() || file.empty())
        return PrefsEdit::Failed;
    // Closed as its own Exit would close it (it may ask about a copy still going).
    const DWORD pid = opusProcess();
    const bool hadWindow = ::FindWindowW(L"dopus.lister", nullptr) != nullptr;
    if (pid) {
        const win32::UniqueHandle process(::OpenProcess(SYNCHRONIZE, FALSE, pid));
        if (!process.valid() || !run(rt, L"/cmd Close PROGRAM", true)
            || ::WaitForSingleObject(process.get(), 15000) != WAIT_OBJECT_0) {
            qWarning() << "Directory Opus did not close";
            return PrefsEdit::OpusStayed;
        }
    }
    bool done = false;
    QFile in(QString::fromStdWString(file));
    if (in.open(QIODevice::ReadOnly)) {
        const QByteArray before = in.readAll();
        in.close();
        if (const std::optional<QByteArray> after = edit(before); !after) {
            done = true;
        } else {
            QSaveFile out(in.fileName());
            done = out.open(QIODevice::WriteOnly) && out.write(*after) == after->size() && out.commit();
        }
    }
    if (!done)
        qWarning() << "Could not change" << in.fileName();
    if (pid && run(folderOf(rt) + L"\\dopus.exe", {}, false)) {
        // Its windows come back and to the front: done once one is there.
        // One that ran with no window (in the tray) opens its default lister
        // as it starts, and no switch keeps that shut: closed again.
        for (int waited = 0; waited < 3000; waited += 100) {
            if (!hadWindow) {
                if (::FindWindowW(L"dopus.lister", nullptr)) {
                    for (HWND lister = nullptr; (lister = ::FindWindowExW(nullptr, lister, L"dopus.lister", nullptr));)
                        ::PostMessageW(lister, WM_CLOSE, 0, 0);
                    break;
                }
            } else {
                wchar_t name[32] {};
                const HWND front = ::GetAncestor(::GetForegroundWindow(), GA_ROOT);
                if (front && ::GetClassNameW(front, name, static_cast<int>(std::size(name)))
                    && ::wcscmp(name, L"dopus.lister") == 0)
                    break;
            }
            ::Sleep(100);
        }
    }
    return done ? PrefsEdit::Done : PrefsEdit::Failed;
}

namespace {

// Each item's folder in XYplorer with the items selected: a drive, nothing
// above it, is opened. Items grouped by folder, in the order the folders
// first come up (one script each).
bool revealInXYplorer(const std::wstring& exe, const std::vector<std::wstring>& paths)
{
    struct Group {
        QString folder;
        QStringList names;
    };
    std::vector<Group> groups;
    for (const std::wstring& path : paths) {
        const QFileInfo info(QString::fromStdWString(path));
        const QString folder = info.isRoot() ? QDir::toNativeSeparators(info.filePath()) : QDir::toNativeSeparators(info.path());
        auto it = std::ranges::find_if(groups, [&](const Group& g) { return g.folder.compare(folder, Qt::CaseInsensitive) == 0; });
        if (it == groups.end())
            it = groups.insert(groups.end(), {folder, {}});
        if (!info.isRoot())
            it->names.append(info.fileName());
    }
    const std::vector<HWND> windows = xyplorerWindows(true);
    if (!windows.empty()) {
        HWND used = nullptr;
        bool shown = false;
        for (const Group& group : groups) {
            const std::vector<HWND> targets = used ? std::vector<HWND> {used} : windows;
            if (!runXYplorerScript("reveal"_L1, targets, exe,
                    [&](const std::wstring& ours) {
                        return pathtext::xyplorerGoScript(
                            group.folder, group.names, QString::fromStdWString(ours))
                            .toStdWString();
                    },
                    &used, !shown)) {
                if (shown) {
                    bringToFront(used);
                    return true;
                }
                break; // first group did not run via script -> fall back to CLI below (#941)
            }
            shown = true;
        }
        if (shown) {
            bringToFront(used);
            return true;
        }
    }
    // Cold start, tray-hidden, Free edition, or WM_COPYDATA script did not run:
    // use XYplorer's command line. Append /script= only on a genuine cold start
    // of a non-Free build (when scripting failed above, skip /script=).
    const bool appendScrollScript = windows.empty() && !isXYplorerFree(exe);
    letXYplorerToFront(windows);
    bool shown = false;
    for (const Group& group : groups) {
        std::wstring args;
        if (group.names.isEmpty()) {
            const std::wstring native = group.folder.toStdWString();
            args = native.ends_with(L'\\') ? native : quoted(native);
        } else {
            args = L"/select=" + quoted(xyplorerJoinPath(group.folder, group.names.first()).toStdWString());
            if (appendScrollScript)
                args += L" /script=|::" + pathtext::xyplorerSelectScript({group.names.first()}).toStdWString() + L'|';
        }
        if (!run(exe, args, groups.size() > 1))
            return shown;
        shown = true;
    }
    return shown;
}

// Each item's folder in Pulse, by its single-instance hand-over (openFolder):
// a file is handed over itself, and Pulse opens its folder with it selected
// (one each time: the first of each folder). Pulse selects files only: a
// folder's folder opens as it is; a drive, nothing above it, is opened.
bool revealInPulse(const std::wstring& exe, const std::vector<std::wstring>& paths)
{
    std::vector<std::wstring> folders; // shown already
    bool shown = false;
    for (const std::wstring& path : paths) {
        const QFileInfo info(QString::fromStdWString(path));
        const QString folder = QDir::toNativeSeparators(info.isRoot() ? info.filePath() : info.path());
        std::wstring native = folder.toStdWString();
        if (std::ranges::any_of(folders, [&](const std::wstring& f) { return ::_wcsicmp(f.c_str(), native.c_str()) == 0; }))
            continue;
        folders.push_back(std::move(native));
        const QString handed = info.isFile() ? QDir::toNativeSeparators(info.filePath()) : folder;
        letPulseToFront();
        if (!run(exe, pathtext::commandArgument(handed).toStdWString(), paths.size() > 1))
            return shown;
        shown = true;
    }
    return shown;
}

// The public setter selects a file, but treats a directory as navigation.
// Show a directory's parent instead; for multiple parents keep a tab for
// each, selecting the first file per parent as the single-item API allows.
bool revealInOneCommander(const std::vector<std::wstring>& paths)
{
    struct Group {
        QString folder;
        std::wstring file;
    };
    std::vector<Group> groups;
    for (const std::wstring& path : paths) {
        const QFileInfo info(QString::fromStdWString(path));
        const QString folder = QDir::toNativeSeparators(info.isRoot() ? info.filePath() : info.path());
        auto group
            = std::ranges::find_if(groups, [&](const Group& g) { return pathtext::sameFolder(g.folder, folder); });
        if (group == groups.end())
            group = groups.insert(groups.end(), {folder, {}});
        if (group->file.empty() && info.isFile())
            group->file = path;
    }
    bool shown = false;
    for (const Group& group : groups) {
        HWND window = oneCommanderWindow();
        if (!window || groups.size() > 1) {
            if (!openFolder(Kind::OneCommander, group.folder.toStdWString())
                || !waitFor(
                    [&] {
                        window = oneCommanderWindow();
                        return window
                            && pathtext::sameFolder(
                                QString::fromStdWString(OneCommanderAutomation(window).folder()), group.folder);
                    },
                    std::chrono::milliseconds(3000)))
                return shown;
        }
        if (!OneCommanderAutomation(window).goTo(group.file.empty() ? group.folder.toStdWString() : group.file))
            return shown;
        bringToFront(window);
        shown = true;
    }
    return shown;
}

// Each item's folder in Arke, a tab each, with its items selected; a drive,
// nothing above it, is opened. An Arke with no window open is started on
// the first folder and waited for: only a window takes the names to select.
bool revealInArke(const std::vector<std::wstring>& paths)
{
    struct Group {
        QString folder;
        QStringList names;
    };
    std::vector<Group> groups;
    for (const std::wstring& path : paths) {
        const QFileInfo info(QString::fromStdWString(path));
        const QString folder = QDir::toNativeSeparators(info.isRoot() ? info.filePath() : info.path());
        auto group = std::ranges::find_if(groups, [&](const Group& g) { return pathtext::sameFolder(g.folder, folder); });
        if (group == groups.end())
            group = groups.insert(groups.end(), {folder, {}});
        if (!info.isRoot())
            group->names.append(info.fileName());
    }
    HWND window = arkeWindow();
    const bool started = !window;
    if (started
        && (!openFolder(Kind::Arke, groups.front().folder.toStdWString())
            || !waitFor([&] { return (window = arkeWindow()) != nullptr; }, std::chrono::milliseconds(5000))))
        return false;
    bool shown = false;
    for (const Group& group : groups) {
        // The window just started shows the first folder already: selected there.
        if (!openInArke(window, group.folder.toStdWString(), !(started && !shown), group.names))
            return shown;
        shown = true;
    }
    return shown;
}

// Each item's folder opened by the custom open command (no reveal command).
bool openFoldersOf(const QString& openCommand, const std::vector<std::wstring>& paths)
{
    std::vector<std::wstring> folders;
    for (const std::wstring& path : paths) {
        const QFileInfo info(QString::fromStdWString(path));
        std::wstring folder = QDir::toNativeSeparators(info.isRoot() ? info.filePath() : info.path()).toStdWString();
        if (std::ranges::none_of(folders, [&](const std::wstring& f) { return ::_wcsicmp(f.c_str(), folder.c_str()) == 0; }))
            folders.push_back(std::move(folder));
    }
    bool shown = false;
    for (const std::wstring& folder : folders) {
        if (!runCustom(openCommand, folder, folders.size() > 1))
            return shown;
        shown = true;
    }
    return shown;
}

// Rustyfiles supports `--select <path>` to open the parent folder and select
// the item; a drive root has no parent and is opened directly.
bool revealInRustyfiles(const std::wstring& exe, const std::vector<std::wstring>& paths)
{
    bool shown = false;
    for (const std::wstring& path : paths) {
        const QFileInfo info(QString::fromStdWString(path));
        const std::wstring arg = pathtext::commandArgument(QDir::toNativeSeparators(info.filePath())).toStdWString();
        const std::wstring args = info.isRoot() ? arg : L"--select " + arg;
        letRustyfilesToFront();
        if (!run(exe, args, paths.size() > 1))
            return shown;
        shown = true;
    }
    return shown;
}

} // namespace

bool reveal(Kind kind, const std::vector<std::wstring>& paths)
{
    if (paths.empty())
        return false;
    if (kind == Kind::Custom) {
        QString open;
        QString reveal;
        {
            const std::lock_guard lock(g_customMutex);
            open = g_customOpen;
            reveal = g_customReveal;
        }
        if (reveal.trimmed().isEmpty())
            return openFoldersOf(open, paths);
        bool shown = false;
        for (const std::wstring& path : paths) {
            if (!runCustom(reveal, path, paths.size() > 1))
                return shown;
            shown = true;
        }
        return shown;
    }
    if (kind == Kind::OneCommander)
        return revealInOneCommander(paths);
    if (kind == Kind::Arke)
        return installed(kind) && revealInArke(paths);
    const std::wstring exe = program(kind);
    if (exe.empty() || kind == Kind::Explorer)
        return false;
    if (kind == Kind::XYplorer)
        return revealInXYplorer(exe, paths);
    if (kind == Kind::Pulse)
        return revealInPulse(exe, paths);
    if (kind == Kind::Rustyfiles)
        return revealInRustyfiles(exe, paths);
    std::vector<std::wstring> folders; // shown already
    const bool more = paths.size() > 1;
    bool shown = false;
    for (const std::wstring& path : paths) {
        const QFileInfo info(QString::fromStdWString(path));
        const bool root = info.isRoot(); // a drive: nothing above it
        const std::wstring folder = QDir::toNativeSeparators(info.path()).toStdWString();
        const bool first = std::ranges::none_of(
            folders, [&](const std::wstring& f) { return ::_wcsicmp(f.c_str(), folder.c_str()) == 0; });
        if (first)
            folders.push_back(folder);
        if (kind == Kind::Tessoa) {
            // One selection per folder: opening it a second time would
            // overwrite the first selection. A drive has no parent.
            if (!first)
                continue;
            if (!tessoa::launch(exe, path, !root, more))
                return shown;
        } else if (kind == Kind::TotalCommander) {
            if (!first)
                continue; // one cursor a folder
            // A file: its folder with the cursor on it. A folder: /P, the one
            // above with the cursor on it. In a new tab (/T), but where the
            // panel with the focus shows that folder already: there the cursor
            // moves (and the list scrolls to it), without a second tab of it.
            const HWND running = ::FindWindowW(L"TTOTAL_CMD", nullptr);
            const std::vector<std::wstring> showing = running ? totalCommanderFolders(running) : std::vector<std::wstring>();
            const bool here = !showing.empty()
                && pathtext::sameFolder(QString::fromStdWString(showing.front()), QString::fromStdWString(folder));
            const std::wstring args = std::wstring(L"/O ") + (here ? L"" : L"/T ") + L"/S "
                + (info.isDir() && !root ? L"/P " : L"") + L"/L=" + quoted(path);
            if (!run(exe, args, more))
                return shown;
        } else {
            // The first item of each folder selected alone, the others with it.
            const bool alone = first && !root;
            if (!run(exe, L"/acmd Go " + quoted(path) + (root ? L"" : L" OPENCONTAINER") + L" NEWTAB=findexisting,tofront",
                    more || alone))
                return shown;
            if (alone)
                selectAloneInOpus(exe, folder, info.fileName(), more);
        }
        shown = true;
    }
    return shown;
}

void setProgramMemory(const QString& stateFile)
{
    ProgramMemory& memory = programMemory();
    const QMutexLocker lock(&memory.mutex);
    memory.file = stateFile;
    memory.seen.clear();
    if (stateFile.isEmpty())
        return;
    const ini::Store& state = ini::Store::of(stateFile);
    for (const QString& key : state.childKeys(u"FileManagers"_s))
        memory.seen.insert(key, state.value(u"FileManagers/"_s + key).toString());
}

void setCustomCommands(const QString& open, const QString& reveal)
{
    const std::lock_guard lock(g_customMutex);
    g_customOpen = open;
    g_customReveal = reveal;
}

void setRustyfilesOff(std::function<void()> told)
{
    const std::lock_guard lock(g_rustyfilesMutex);
    g_rustyfilesOff = std::move(told);
}

QString customProgram(const QString& commandLine)
{
    const QString program = pathtext::customCommand(commandLine, u"x"_s).program;
    if (program.isEmpty())
        return {};
    if (program.contains(u'\\') || program.contains(u'/')) {
        const QFileInfo info(program);
        return info.isFile() ? QDir::toNativeSeparators(info.absoluteFilePath()) : QString();
    }
    std::wstring found(32768, L'\0');
    const DWORD n = ::SearchPathW(nullptr, program.toStdWString().c_str(), L".exe", static_cast<DWORD>(found.size()),
        found.data(), nullptr);
    if (n == 0 || n >= found.size())
        return {};
    found.resize(n);
    return QString::fromStdWString(found);
}

} // namespace ws::filemanager

namespace ws::tessoa {

static bool start(const std::wstring& exe, const std::wstring& path, bool reveal, HWND window, bool wait)
{
    if (exe.empty() || path.empty()) return false;
    const QString action = reveal ? u"--reveal-window="_s : u"--open-window="_s;
    QString args = pathtext::commandArgument(action + QString::fromStdWString(path));
    if (window)
        args += u" --in-tab=%1"_s.arg(reinterpret_cast<quintptr>(window));
    shell::StartFailure failure;
    auto process = shell::startUnelevated(exe, args.toStdWString(), filemanager::folderOf(exe), &failure);
    if (!process.valid()) {
        qWarning() << "Tessoa launch failed at" << failure.step << failure.error;
        return false;
    }
    if (!window && !wait)
        return true;
    const DWORD waited = ::WaitForSingleObject(process.get(), 3500);
    DWORD code = 0;
    if (waited == WAIT_OBJECT_0)
        return ::GetExitCodeProcess(process.get(), &code) && code == 0;
    // Unscoped launches may become the running Tessoa instance itself and
    // stay alive. Scoped (--in-tab) calls target an already-running peer,
    // so a 3.5 s timeout means the hand-over stalled rather than succeeded.
    return !window && waited == WAIT_TIMEOUT;
}

bool launch(const std::wstring& exe, const std::wstring& path, bool reveal, bool wait)
{
    filemanager::letTessoaToFront();
    return start(exe, path, reveal, nullptr, wait);
}

bool navigate(HWND window, const std::wstring& path, bool reveal, Target target)
{
    DWORD pid = 0;
    if (!window || !::GetWindowThreadProcessId(window, &pid) || integrity::higherThanOurs(window))
        return false;
    const auto exe = filemanager::programOf(window);
    if (!win32::equalsIgnoreCase(filemanager::baseName(exe), L"tessoa.exe"))
        return false;
    // Before API 3 targeting a picker silently opened a main-window tab.
    // Verify both roles after the pipe exchange; never retry a picker as a
    // plain open. The foreground check belongs only to dialogs: for ordinary
    // windows it may be WinShun's own UI that has the foreground.
    const bool picker = target == Target::Picker;
    if (tabs(window).api < (picker ? 3 : 2)) return false;
    wchar_t name[64] {};
    DWORD current = 0;
    if (!::GetWindowThreadProcessId(window, &current) || current != pid || !::GetClassNameW(window, name, 64))
        return false;
    if ((::wcscmp(name, L"tessoa.picker") == 0) != picker) return false;
    if (picker ? ::GetForegroundWindow() != window : ::GetWindow(window, GW_OWNER) != nullptr) return false;
    if (!picker)
        ::AllowSetForegroundWindow(pid);
    return start(exe, path, reveal, window, true);
}

} // namespace ws::tessoa
