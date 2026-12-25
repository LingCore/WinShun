#include "Shell.h"

#include "AppCatalog.h"
#include "AutostartRun.h"
#include "CommandLaunch.h"
#include "DiagnosticLog.h"
#include "RunLine.h"
#include "PackagedApp.h"
#include "PathText.h"
#include "Unc.h"

#include "FileManagers.h"
#include "Favorites.h"
#include "Integrity.h"
#include "ScoopInstall.h"
#include "SystemCatalog.h"
#include "Win32Util.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonObject>
#include <QMimeData>
#include <QSettings>
#include <QUrl>

#include <ole2.h> // before exdisp.h: WIN32_LEAN_AND_MEAN keeps it out of windows.h

#include <exdisp.h>
#include <propkey.h>
#include <sddl.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <taskschd.h>
#include <userenv.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;
using Microsoft::WRL::ComPtr;

namespace ws {

namespace {

// Owner of a BSTR.
class Bstr {
public:
    Bstr() = default;
    explicit Bstr(const wchar_t* s)
        : m_p(s ? ::SysAllocString(s) : nullptr)
    {
    }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    ~Bstr() { ::SysFreeString(m_p); }
    operator BSTR() const noexcept { return m_p; }
    BSTR* out() noexcept { return &m_p; }

private:
    BSTR m_p = nullptr;
};

} // namespace

namespace shell {

namespace {

// Where open() takes folders and reveal() shows items (setFileManager).
std::atomic<filemanager::Kind> g_fileManager {filemanager::Kind::Explorer};

// Runs `fn` on a detached thread with COM initialised (the shell needs an STA).
template <typename Fn> void runOnShellThread(Fn&& fn)
{
    std::thread([fn = std::forward<Fn>(fn)]() mutable {
        const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        fn();
        if (SUCCEEDED(hr))
            ::CoUninitialize();
    }).detach();
}

// The Application object of an Explorer window: its shell view -> the view's
// background -> Application. Null for a window without a folder view.
ComPtr<IShellDispatch2> applicationOf(IDispatch* window)
{
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IDispatch> background;
    ComPtr<IShellFolderViewDual> folderView;
    ComPtr<IDispatch> application;
    ComPtr<IShellDispatch2> shell;
    if (FAILED(window->QueryInterface(IID_PPV_ARGS(&services)))
        || FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser)))
        || FAILED(browser->QueryActiveShellView(&view))
        || FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background)))
        || FAILED(background.As(&folderView)) || FAILED(folderView->get_Application(&application))
        || FAILED(application.As(&shell)))
        return nullptr;
    return shell;
}

// Explorer's own Application object: the desktop's, else any folder
// window's. An Explorer that has run for long can drop its desktop from
// ShellWindows while its folder windows stay (see pitfalls). Null when
// there is no Explorer window at all.
ComPtr<IShellDispatch2> explorerApplication()
{
    ComPtr<IShellWindows> windows;
    if (FAILED(::CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))))
        return nullptr;
    VARIANT desktop {};
    desktop.vt = VT_I4;
    desktop.lVal = CSIDL_DESKTOP;
    VARIANT none {};
    long hwnd = 0;
    ComPtr<IDispatch> found;
    if (windows->FindWindowSW(&desktop, &none, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &found) == S_OK && found)
        if (ComPtr<IShellDispatch2> shell = applicationOf(found.Get()))
            return shell;
    long count = 0;
    if (FAILED(windows->get_Count(&count)))
        return nullptr;
    for (long i = 0; i < count; ++i) {
        VARIANT index {};
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<IDispatch> window;
        if (windows->Item(index, &window) == S_OK && window)
            if (ComPtr<IShellDispatch2> shell = applicationOf(window.Get()))
                return shell;
    }
    return nullptr;
}

// Launch through the desktop shell, as opening an item in Explorer does.
// Besides keeping normal rights when we are elevated, this gives apps the
// shell as their caller (Foxit warns about an unsigned direct caller, #64).
// This preserves the shell's file associations and security checks.
bool executeAsUser(const std::wstring& file, const std::wstring& args, const std::wstring& dir)
{
    const ComPtr<IShellDispatch2> shell = explorerApplication();
    if (!shell)
        return false;

    const Bstr target(file.c_str());
    const Bstr arguments(args.empty() ? nullptr : args.c_str());
    const Bstr directory(dir.empty() ? nullptr : dir.c_str());
    VARIANT parameters {};
    if (arguments) {
        parameters.vt = VT_BSTR;
        parameters.bstrVal = arguments; // still owned by `arguments`
    }
    VARIANT workDir {};
    if (directory) {
        workDir.vt = VT_BSTR;
        workDir.bstrVal = directory; // still owned by `directory`
    }
    VARIANT verb {};
    VARIANT show {};
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    return SUCCEEDED(shell->ShellExecute(target, parameters, workDir, verb, show));
}

// An environment block for a program started with `token`'s user: CreateEnvironmentBlock reads the
// system's and the user's variables from the registry as they are now. `inherit`: over this process's
// own variables (the user's own account: what this process had and the registry does not, such as a
// variable a parent set, stays; what the registry has now wins), else those alone.
class EnvironmentBlock {
public:
    EnvironmentBlock() = default;
    EnvironmentBlock(const EnvironmentBlock&) = delete;
    EnvironmentBlock& operator=(const EnvironmentBlock&) = delete;
    ~EnvironmentBlock()
    {
        if (m_block)
            ::DestroyEnvironmentBlock(m_block);
    }
    bool create(HANDLE token, bool inherit) { return ::CreateEnvironmentBlock(&m_block, token, inherit) && m_block; }
    LPVOID get() const noexcept { return m_block; }

private:
    LPVOID m_block = nullptr;
};

// "以管理员身份运行此程序" ticked in a program's properties (the compatibility
// flag RUNASADMIN, kept by its path) makes every start of it without
// administrator rights fail with error 740. The compatibility layer
// RunAsInvoker in the new process's environment takes that flag's place: it
// starts with the rights it is given. For Win顺's own programs alone (GitHub
// #111: the drop pie's helper never started for such a copy), and the marker
// beside it has the program take both out again (shell::dropInvokerLayer), so
// that nothing it starts in turn is kept from asking for administrator rights.
constexpr wchar_t kCompatLayer[] = L"__COMPAT_LAYER";
constexpr wchar_t kInvokerMarker[] = L"WINSHUN_AS_INVOKER";

// `block` (an environment block; ours when null) with the two variables set.
std::vector<wchar_t> asInvokerEnvironment(const wchar_t* block)
{
    LPWCH own = block ? nullptr : ::GetEnvironmentStringsW();
    std::vector<wchar_t> result;
    const auto named = [](std::wstring_view entry, std::wstring_view name) {
        return entry.size() > name.size() && entry[name.size()] == L'='
            && ::CompareStringOrdinal(entry.data(), int(name.size()), name.data(), int(name.size()), TRUE) == CSTR_EQUAL;
    };
    for (const wchar_t* at = block ? block : own; at && *at;) {
        const std::wstring_view entry(at);
        if (!named(entry, kCompatLayer) && !named(entry, kInvokerMarker))
            result.insert(result.end(), at, at + entry.size() + 1);
        at += entry.size() + 1;
    }
    if (own)
        ::FreeEnvironmentStringsW(own);
    for (const std::wstring_view entry : {std::wstring_view(L"WINSHUN_AS_INVOKER=1"), std::wstring_view(L"__COMPAT_LAYER=RunAsInvoker")}) {
        result.insert(result.end(), entry.begin(), entry.end());
        result.push_back(L'\0');
    }
    result.push_back(L'\0');
    return result;
}

// Whether `program` is in Win顺's own folder.
bool ownProgram(const std::wstring& program)
{
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = ::GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return false;
    const std::wstring_view own(exe, n);
    const size_t folder = own.find_last_of(L'\\');
    return folder != std::wstring_view::npos && program.size() > folder + 1 && program.find_last_of(L"\\/") == folder
        && ::CompareStringOrdinal(program.data(), int(folder), own.data(), int(folder), TRUE) == CSTR_EQUAL;
}

// The standard handles of a console program started for its output
// (runUnelevatedCaptured): what it reads, and where it writes (both streams).
struct StdHandles {
    HANDLE input;
    HANDLE output;
};

// Starts `command` with the desktop shell's own token: the user's normal
// rights and environment. Invalid when there is no shell to take them from.
// `io`: the program's standard handles, and no console window (a console
// program started from a program of ours would open one). `failure`: which
// step failed, for the log (GitHub #172). `asInvoker`: see asInvokerEnvironment.
win32::UniqueHandle startWithShellToken(std::wstring command, const std::wstring& dir, DWORD flags = 0,
    const StdHandles* io = nullptr, StartFailure* failure = nullptr, bool asInvoker = false)
{
    const auto failed = [failure](const char* step, DWORD error) {
        if (failure)
            *failure = {step, error};
        return win32::UniqueHandle();
    };
    DWORD pid = 0;
    const HWND shellWindow = ::GetShellWindow();
    if (!shellWindow || !::GetWindowThreadProcessId(shellWindow, &pid) || pid == 0)
        return failed("no desktop shell", 0);
    const win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.valid())
        return failed("OpenProcess (shell)", ::GetLastError());
    HANDLE shellToken = nullptr;
    if (!::OpenProcessToken(process.get(), TOKEN_DUPLICATE, &shellToken))
        return failed("OpenProcessToken (shell)", ::GetLastError());
    const win32::UniqueHandle source(shellToken);
    HANDLE primaryToken = nullptr;
    if (!::DuplicateTokenEx(source.get(),
            TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
            nullptr, SecurityImpersonation, TokenPrimary, &primaryToken))
        return failed("DuplicateTokenEx", ::GetLastError());
    const win32::UniqueHandle token(primaryToken);
    STARTUPINFOW startup {sizeof(STARTUPINFOW)};
    if (io) {
        // The secondary logon service copies these three into the new process
        // (no other handle of ours gets in, see pitfalls: CreateProcessWithTokenW).
        startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_HIDE;
        startup.hStdInput = io->input;
        startup.hStdOutput = io->output;
        startup.hStdError = io->output;
        flags |= CREATE_NO_WINDOW;
    }
    // What it starts gets the user's own environment, from their token (their
    // variables as the registry has them now), not this process's, which is as
    // old as this process and may be an administrator's (another account's, even).
    EnvironmentBlock users;
    LPVOID environment = users.create(token.get(), false) ? users.get() : nullptr;
    std::vector<wchar_t> invoker;
    if (asInvoker) {
        invoker = asInvokerEnvironment(static_cast<const wchar_t*>(environment));
        environment = invoker.data();
    }
    if (environment)
        flags |= CREATE_UNICODE_ENVIRONMENT;
    PROCESS_INFORMATION started {};
    // WINSHUN_TEST_NO_SECLOGON (live tests): as if Secondary Logon were turned off.
    static const bool noSecondaryLogon = qEnvironmentVariableIsSet("WINSHUN_TEST_NO_SECLOGON");
    if (!noSecondaryLogon && ::CreateProcessWithTokenW(token.get(), 0, nullptr, command.data(), flags,
            environment, dir.empty() ? nullptr : dir.c_str(), &startup, &started)) {
        ::CloseHandle(started.hThread);
        return win32::UniqueHandle(started.hProcess);
    }
    const DWORD error = noSecondaryLogon ? DWORD(ERROR_SERVICE_DISABLED) : ::GetLastError();
    if (io)
        return failed("CreateProcessWithTokenW", error);
    // It needs the Secondary Logon service, which tuning tools turn off (error
    // 1058): the shell as the parent instead, whose token the program then
    // gets (as winv::restartExplorer does).
    if (flags & CREATE_NO_WINDOW) {
        // A console program with explorer.exe as its parent takes it for a
        // double-click in a folder window (startsConsole, GitHub #139), and
        // rundll32 would give it a console to see: Win顺's own helper in
        // between (hiddenHelper), which creates it with no window, as the
        // usual way would. The handle is the helper's.
        wchar_t exe[MAX_PATH] = {};
        const DWORD n = ::GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (n == 0 || n >= MAX_PATH)
            return failed("CreateProcessWithTokenW", error);
        command = L'"' + std::wstring(exe, n) + L"\" "
            + reinterpret_cast<const wchar_t*>(commandlaunch::kHiddenSwitch) + L' ' + command;
    }
    const win32::UniqueHandle parent(::OpenProcess(PROCESS_CREATE_PROCESS, FALSE, pid));
    SIZE_T size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<std::byte> buffer(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (!parent.valid() || !::InitializeProcThreadAttributeList(attributes, 1, 0, &size))
        return failed("CreateProcessWithTokenW", error);
    HANDLE parentHandle = parent.get();
    STARTUPINFOEXW extended {};
    extended.StartupInfo.cb = sizeof extended;
    extended.lpAttributeList = attributes;
    const bool ok = ::UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, &parentHandle,
                        sizeof parentHandle, nullptr, nullptr)
        && ::CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, flags | EXTENDED_STARTUPINFO_PRESENT,
            environment, dir.empty() ? nullptr : dir.c_str(), &extended.StartupInfo, &started);
    ::DeleteProcThreadAttributeList(attributes);
    if (!ok)
        return failed("CreateProcessWithTokenW", error); // the first one's: what keeps it from the usual way
    ::CloseHandle(started.hThread);
    win32::UniqueHandle created(started.hProcess);
    // The helper ends as soon as it created the program, 1 when it could not.
    DWORD code = 0;
    if ((flags & CREATE_NO_WINDOW) && ::WaitForSingleObject(created.get(), 5000) == WAIT_OBJECT_0
        && ::GetExitCodeProcess(created.get(), &code) && code != 0)
        return failed("CreateProcessW (helper)", code);
    return created;
}

// A folder, shell location or URI ("shell:AppsFolder\<id>", "::{CLSID}",
// "ms-settings:display"), not a file or program: what ShellExecute hands to
// the running Explorer instead of starting it itself.
bool isShellTarget(const std::wstring& file)
{
    if (file.starts_with(L"::"))
        return true;
    const std::size_t colon = file.find(L':');
    if (colon != std::wstring::npos && colon >= 2 // "C:\..." has its colon second
        && std::all_of(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(colon), [](wchar_t c) {
               return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'-'
                   || c == L'.' || c == L'+';
           }))
        return true;
    const DWORD attributes = ::GetFileAttributesW(file.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// rundll32 starting `file` with ShellExecute. Empty when `file` cannot be
// quoted on the command line (no path has a quote).
std::wstring rundllCommand(const std::wstring& file, const std::wstring& args)
{
    wchar_t folder[MAX_PATH] = {};
    const UINT n = ::GetSystemDirectoryW(folder, MAX_PATH);
    if (n == 0 || n >= MAX_PATH || file.find(L'"') != std::wstring::npos)
        return {};
    std::wstring command
        = L'"' + std::wstring(folder, n) + L"\\rundll32.exe\" shell32.dll,ShellExec_RunDLL \"" + file + L'"';
    if (!args.empty())
        command += L' ' + args;
    return command;
}

// Without an Explorer window to ask (another shell is in use, or Explorer
// lists none), start the target with the desktop shell's own token: the
// user's normal rights. Folders, shell locations and URIs go to a new
// explorer.exe, which opens them itself when the running Explorer takes
// nothing more. rundll32's ShellExecute hands them to that Explorer all the
// same, opens nothing and still says it did (see pitfalls). Files and
// commands go to rundll32, which starts them itself, in `dir` (explorer.exe
// would start them in System32). False when there is no shell at all.
bool executeWithShellToken(const std::wstring& file, const std::wstring& args, const std::wstring& dir)
{
    if (file.find(L'"') != std::wstring::npos)
        return false; // cannot be quoted on the command line (no path has one)
    if (args.empty() && isShellTarget(file)) {
        wchar_t folder[MAX_PATH] = {};
        const UINT n = ::GetWindowsDirectoryW(folder, MAX_PATH);
        if (n == 0 || n >= MAX_PATH)
            return false;
        // "D:\" stays bare: a backslash before a closing quote would escape it.
        const std::wstring target = file.ends_with(L'\\') ? file : L'"' + file + L'"';
        return startWithShellToken(L'"' + std::wstring(folder, n) + L"\\explorer.exe\" " + target, {}).valid();
    }
    std::wstring command = rundllCommand(file, args);
    return !command.empty() && startWithShellToken(std::move(command), dir).valid();
}

// The program a shortcut starts. Empty for one to no file (a Control Panel
// item, an app of the Store).
std::wstring shortcutTarget(const std::wstring& link)
{
    ComPtr<IShellLinkW> shortcut;
    ComPtr<IPersistFile> file;
    wchar_t target[MAX_PATH] {};
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shortcut)))
        || FAILED(shortcut.As(&file)) || FAILED(file->Load(link.c_str(), STGM_READ))
        || shortcut->GetPath(target, MAX_PATH, nullptr, 0) != S_OK)
        return {};
    return target;
}

// A console program, or a shortcut to one, which must not start through
// Explorer: a console program whose parent is explorer.exe takes it for a
// double-click in a folder window, and command-line tools built with Go's
// cobra then only say "This is a command line tool" and quit (GitHub #139).
// Only .exe, .com and .lnk files and bare names ("cmd") are looked at: a
// folder, a document or a URI never is one.
bool startsConsole(const std::wstring& file, const std::wstring& dir)
{
    const QString name = QString::fromStdWString(file);
    const QString suffix = QFileInfo(name).suffix().toLower();
    QString program;
    if (suffix == u"lnk")
        program = QString::fromStdWString(shortcutTarget(file));
    else if (suffix == u"exe" || suffix == u"com"
        || (suffix.isEmpty() && !name.contains(u'\\') && !name.contains(u'/') && !name.contains(u':')))
        program = commandlaunch::resolveProgram(name, QString::fromStdWString(dir));
    return !program.isEmpty() && commandlaunch::kindOf(program) == commandlaunch::Kind::Console;
}

// A console program (startsConsole): rundll32 starts it as Explorer would
// (ShellExecute: a console of its own, the shell's checks of downloaded
// files, a shortcut's settings) and exits. With the user's normal rights and
// environment as Explorer has them, not Win顺's own: our own token, or the
// desktop shell's when we are elevated.
bool executeConsoleProgram(const std::wstring& file, const std::wstring& args, const std::wstring& dir)
{
    // rundll32 starts nothing for a path with forward slashes, and exits 0 all the same.
    std::wstring path = file;
    std::replace(path.begin(), path.end(), L'/', L'\\');
    std::wstring command = rundllCommand(path, args);
    if (command.empty())
        return false;
    if (integrity::processElevated())
        return startWithShellToken(std::move(command), dir).valid();
    HANDLE ownToken = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE, &ownToken))
        return false;
    const win32::UniqueHandle token(ownToken);
    EnvironmentBlock environment;
    const DWORD flags = environment.create(token.get(), false) ? CREATE_UNICODE_ENVIRONMENT : 0;
    STARTUPINFOW startup {sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION started {};
    if (!::CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, flags, environment.get(),
            dir.empty() ? nullptr : dir.c_str(), &startup, &started))
        return false;
    ::CloseHandle(started.hThread);
    ::CloseHandle(started.hProcess);
    return true;
}

struct ConsoleApp {
    std::wstring program;
    std::wstring arguments;
};

// Applications found through the Start menu have a virtual AppsFolder path,
// not an .exe suffix. Resolve its desktop target on this shell worker too:
// otherwise it bypasses startsConsole and cobra still sees Explorer (#139).
std::optional<ConsoleApp> consoleApp(const std::wstring& file)
{
    if (!QString::fromStdWString(file).startsWith(u"shell:AppsFolder\\", Qt::CaseInsensitive))
        return std::nullopt;
    ComPtr<IShellItem2> item;
    if (FAILED(::SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item))))
        return std::nullopt;
    const auto property = [&](REFPROPERTYKEY key) {
        PWSTR value = nullptr;
        const HRESULT result = item->GetString(key, &value);
        std::wstring text = SUCCEEDED(result) && value ? value : L"";
        ::CoTaskMemFree(value);
        return text;
    };
    std::wstring program = property(PKEY_Link_TargetParsingPath);
    if (program.empty() || commandlaunch::kindOf(QString::fromStdWString(program)) != commandlaunch::Kind::Console)
        return std::nullopt; // packaged and GUI applications keep their shell activation
    return ConsoleApp {std::move(program), property(PKEY_Link_Arguments)};
}

// What to open for `file`: a packaged program's app instead of its file, which
// Windows may refuse to run (packagedAppIds, GitHub #818). The file itself when
// its app is not installed for this user, and for any other file.
std::wstring packagedAppOr(const std::wstring& file)
{
    for (const QString& id : packagedAppIds(QString::fromStdWString(file))) {
        std::wstring app = appLaunchPath(id).toStdWString();
        ComPtr<IShellItem> item;
        if (SUCCEEDED(::SHCreateItemFromParsingName(app.c_str(), nullptr, IID_PPV_ARGS(&item))))
            return app;
    }
    return file;
}

// Starts through Explorer with the user's normal rights. Without Explorer:
// ShellExecute from a normal process, or the shell token from an elevated
// one. Only the latter waits briefly for the desktop shell to restart. A
// console program never goes to Explorer (startsConsole).
bool executeUnelevated(const std::wstring& file, const std::wstring& args, const std::wstring& dir)
{
    if (auto app = consoleApp(file)) {
        if (!args.empty()) {
            if (!app->arguments.empty())
                app->arguments += L' ';
            app->arguments += args;
        }
        const std::wstring cwd = dir.empty()
            ? QDir::toNativeSeparators(QFileInfo(QString::fromStdWString(app->program)).absolutePath()).toStdWString()
            : dir;
        return executeConsoleProgram(app->program, app->arguments, cwd);
    }
    if (startsConsole(file, dir))
        return executeConsoleProgram(file, args, dir);
    if (executeAsUser(file, args, dir))
        return true;
    if (!integrity::processElevated()) {
        SHELLEXECUTEINFOW sei {sizeof(SHELLEXECUTEINFOW)};
        sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_LOG_USAGE;
        sei.lpFile = file.c_str();
        sei.lpParameters = args.empty() ? nullptr : args.c_str();
        sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
        sei.nShow = SW_SHOWNORMAL;
        return ::ShellExecuteExW(&sei);
    }
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (attempt > 0)
            ::Sleep(300);
        if ((attempt > 0 && executeAsUser(file, args, dir)) || executeWithShellToken(file, args, dir))
            return true;
    }
    return false;
}

// Starts `file` as administrator: UAC asks, unless Win顺 is elevated already.
// `process`, when wanted, gets a handle to wait on (null if the shell made
// no process of its own for it). False when it did not start: the prompt
// declined (ERROR_CANCELLED), or the file missing.
bool executeAsAdministrator(const std::wstring& file, const std::wstring& args, const std::wstring& dir,
    win32::UniqueHandle* process = nullptr, int show = SW_SHOWNORMAL)
{
    SHELLEXECUTEINFOW sei {sizeof(SHELLEXECUTEINFOW)};
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_LOG_USAGE | (process ? SEE_MASK_NOCLOSEPROCESS : 0);
    sei.lpVerb = L"runas";
    sei.lpFile = file.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    sei.nShow = show;
    if (!::ShellExecuteExW(&sei))
        return false;
    if (process)
        *process = win32::UniqueHandle(sei.hProcess);
    return true;
}

// A custom command (GitHub #112), on the shell thread. Silent: a console
// program, a .bat or a .ps1 is created with CREATE_NO_WINDOW, so that no
// console exists to be seen (see commandlaunch::Kind); the rest starts as
// it would without the option. Never through cmd.exe or PowerShell unless
// the file is a script of theirs. False when it did not start.
bool startHidden(const commandlaunch::Plan& plan, const std::wstring& dir)
{
    std::wstring line = plan.commandLine.toStdWString();
    if (integrity::processElevated()) // the user's normal rights: the shell's token
        return startWithShellToken(std::move(line), dir, CREATE_NO_WINDOW).valid();
    STARTUPINFOW startup {sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION started {};
    if (!::CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
            dir.empty() ? nullptr : dir.c_str(), &startup, &started))
        return false;
    ::CloseHandle(started.hThread);
    ::CloseHandle(started.hProcess);
    return true;
}

// As administrator and without a window: UAC asks for Win顺's own exe, which
// has no console (it is of the Windows subsystem) and creates the program
// with CREATE_NO_WINDOW (hiddenHelper). ShellExecute's own SW_HIDE would
// leave the console the elevated program gets to flash.
bool startViaHelperAsAdministrator(const commandlaunch::Plan& plan, const std::wstring& dir, bool hidden)
{
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = ::GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return false;
    const char16_t* const mode = hidden ? commandlaunch::kHiddenSwitch : commandlaunch::kShownSwitch;
    const std::wstring parameters = std::wstring(reinterpret_cast<const wchar_t*>(mode)) + L' ' + plan.commandLine.toStdWString();
    return executeAsAdministrator(exe, parameters, dir, nullptr, SW_HIDE);
}

// Starts an elevated console program (cmd.exe, Windows PowerShell) with its
// visible window in `dir`. Direct ShellExecuteExW("runas") drops lpDirectory
// to System32 for those shells, so we spawn directly when Win顺 is already
// elevated or via WinShun.exe --run-shown (which preserves `dir`) otherwise.
// Declining UAC (ERROR_CANCELLED) is not a failure to report.
bool startElevatedConsole(const QString& program, const QString& arguments, const std::wstring& dir)
{
    const commandlaunch::Plan plan = commandlaunch::silentPlan(
        program, arguments, commandlaunch::Kind::Console, commandlaunch::systemTools(), true);
    if (!plan.ok)
        return false;
    if (integrity::processElevated()) {
        std::wstring line = plan.commandLine.toStdWString();
        STARTUPINFOW startup {sizeof(STARTUPINFOW)};
        PROCESS_INFORMATION started {};
        if (!::CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr,
                dir.empty() ? nullptr : dir.c_str(), &startup, &started))
            return false;
        ::CloseHandle(started.hThread);
        ::CloseHandle(started.hProcess);
        return true;
    }
    const bool ok = startViaHelperAsAdministrator(plan, dir, false);
    const DWORD error = ok ? ERROR_SUCCESS : ::GetLastError();
    return ok || error == ERROR_CANCELLED;
}

bool executeAsAdministratorAllowCancel(const std::wstring& file, const std::wstring& args, const std::wstring& dir)
{
    const bool ok = executeAsAdministrator(file, args, dir);
    const DWORD error = ok ? ERROR_SUCCESS : ::GetLastError();
    return ok || error == ERROR_CANCELLED;
}

bool launchCustom(const QString& command, const QString& directory, const QString& query, CommandOptions options)
{
    const auto [file, arguments] = splitCommand(command);
    if (file.isEmpty())
        return false;
    // Left to Windows it would be System32, or for a console program the
    // folder Win顺 was started in (GitHub #792).
    const std::wstring dir = directory.trimmed().isEmpty() ? commandlaunch::ownFolder(file).toStdWString()
                                                           : win32::expandEnvironment(directory.toStdWString());
    commandlaunch::Plan plan;
    bool script = false; // .bat, .cmd, .ps1
    if (options.silent || options.administrator) {
        const QString program = commandlaunch::resolveProgram(file, QString::fromStdWString(dir));
        const commandlaunch::Kind kind = program.isEmpty() ? commandlaunch::Kind::Other : commandlaunch::kindOf(program);
        // The template is expanded before the words are put in: a %NAME%
        // typed after the keyword stays text.
        const QString expandedArguments = QString::fromStdWString(win32::expandEnvironment(arguments.toStdWString()));
        script = kind == commandlaunch::Kind::Batch || kind == commandlaunch::Kind::PowerShell;
        if (kind == commandlaunch::Kind::Batch && !query.isEmpty() && !commandlaunch::safeForCmd(query))
            return false; // cmd.exe would read & | < > ^ % in them as its own
        plan = commandlaunch::silentPlan(program, commandArguments(expandedArguments, query), kind, commandlaunch::systemTools(),
            !options.silent);
    }
    bool ok;
    if (plan.ok && options.silent) {
        ok = options.administrator ? startViaHelperAsAdministrator(plan, dir, true) : startHidden(plan, dir);
    } else if (plan.ok && script) {
        // As administrator with its window: the interpreter asked for, not the file (see kShownSwitch).
        ok = startViaHelperAsAdministrator(plan, dir, false);
    } else if (options.administrator) {
        ok = executeAsAdministrator(file.toStdWString(), commandArguments(arguments, query).toStdWString(), dir);
    } else {
        ok = executeUnelevated(file.toStdWString(), commandArguments(arguments, query).toStdWString(), dir);
    }
    // Declining the UAC prompt is an answer, not a failure to report. Read at once: nothing in between has run.
    const DWORD error = ok ? ERROR_SUCCESS : ::GetLastError();
    return ok || (options.administrator && error == ERROR_CANCELLED);
}

} // namespace

void open(const QString& path, bool asAdministrator, std::function<void(bool)> done)
{
    ::AllowSetForegroundWindow(ASFW_ANY); // the launched app may take focus from us
    const auto manager = g_fileManager.load();
    runOnShellThread(
        [path, asAdministrator, manager, done = std::move(done)] {
            // Network attributes and drive resolution stay off the UI thread.
            // Index/history keys remain UNC; only the actual opening uses
            // an active mapping, preserving the user's NAS drive (#116).
            const auto file = unc::preferredOpenPath(QDir::toNativeSeparators(path).toStdWString());
            const QFileInfo info(QString::fromStdWString(file));
            const bool folder = info.isDir();
            const auto target = folder ? file : packagedAppOr(file);
            const auto dir = folder || target != file ? std::wstring()
                                                      : QDir::toNativeSeparators(info.absolutePath()).toStdWString();
            const bool ok = asAdministrator
                ? executeAsAdministrator(target, {}, dir)
                : (folder && manager != filemanager::Kind::Explorer && filemanager::openFolder(manager, file))
                    || executeUnelevated(target, {}, dir);
            if (done)
                done(ok);
        });
}

void openUrl(const QString& url)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    runOnShellThread([target = url.toStdWString()] { executeUnelevated(target, {}, {}); });
}

void openWith(const QString& program, const QString& path, std::function<void(bool)> done)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    // Both are literal file names. In particular, never expand %VAR% in them.
    runOnShellThread([program, path, done = std::move(done)] {
        const auto argument = pathtext::commandArgument(QDir::toNativeSeparators(path));
        done(executeUnelevated(program.toStdWString(), argument.toStdWString(), {}));
    });
}

void openUrlWith(const QString& program, const QString& url)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    runOnShellThread([program = QDir::toNativeSeparators(program).toStdWString(), target = url.toStdWString()] {
        // Quoted: an address may hold spaces once decoded; it holds no quote (%22).
        if (!executeUnelevated(program, L"\"" + target + L"\"", {}))
            executeUnelevated(target, {}, {}); // gone or refused: the default browser after all
    });
}

std::vector<InstalledBrowser> installedBrowsers()
{
    std::vector<InstalledBrowser> found;
    for (const char16_t* root : {u"HKEY_CURRENT_USER", u"HKEY_LOCAL_MACHINE"}) {
        QSettings clients(QString::fromUtf16(root) + u"\\SOFTWARE\\Clients\\StartMenuInternet"_s, QSettings::NativeFormat);
        for (const QString& key : clients.childGroups()) {
            if (key.compare(u"IEXPLORE.EXE"_s, Qt::CaseInsensitive) == 0)
                continue; // still listed on Windows 11, where it only starts Edge
            const QString name = clients.value(key + u"/."_s).toString().trimmed();
            QString command = clients.value(key + u"/shell/open/command/."_s).toString().trimmed();
            // "C:\...\firefox.exe" or C:\...\chrome.exe --flags: the program alone.
            QString program;
            if (command.startsWith(u'"'))
                program = command.mid(1, command.indexOf(u'"', 1) - 1);
            else
                program = command.left(command.indexOf(u".exe"_s, 0, Qt::CaseInsensitive) + 4);
            program = QDir::toNativeSeparators(program);
            if (!program.endsWith(u".exe"_s, Qt::CaseInsensitive) || !QFileInfo::exists(program))
                continue;
            if (std::any_of(found.cbegin(), found.cend(), [&](const InstalledBrowser& b) { return b.program.compare(program, Qt::CaseInsensitive) == 0; }))
                continue;
            found.push_back({name.isEmpty() || name.startsWith(u'@') ? key : name, program});
        }
    }
    return found;
}

bool isBrowser(const QString& exe)
{
    // Chrome run from a folder of its own (a portable one) is registered nowhere.
    if (exe.compare(u"chrome.exe"_s, Qt::CaseInsensitive) == 0)
        return true;
    return std::ranges::any_of(installedBrowsers(), [&exe](const InstalledBrowser& browser) {
        return QFileInfo(browser.program).fileName().compare(exe, Qt::CaseInsensitive) == 0;
    });
}

QString defaultBrowserProgram()
{
    for (const wchar_t* scheme : {L"https", L"http"}) {
        DWORD length = 0;
        if (::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, scheme, L"open", nullptr, &length) != S_FALSE
            || length <= 1)
            continue;
        std::wstring program(length, L'\0');
        if (::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, scheme, L"open", program.data(), &length) != S_OK)
            continue;
        while (!program.empty() && program.back() == L'\0')
            program.pop_back();
        const QString path = QDir::toNativeSeparators(QString::fromStdWString(program).trimmed());
        if (!path.isEmpty() && QFileInfo::exists(path))
            return path;
    }
    return {};
}

QString browserDisplayName(const QString& program)
{
    if (program.isEmpty())
        return {};
    const QString native = QDir::toNativeSeparators(program);
    for (const InstalledBrowser& browser : installedBrowsers()) {
        if (browser.program.compare(native, Qt::CaseInsensitive) == 0 && !browser.name.isEmpty())
            return browser.name;
    }
    if (const QString def = defaultBrowserProgram(); !def.isEmpty() && def.compare(native, Qt::CaseInsensitive) == 0) {
        for (const wchar_t* scheme : {L"https", L"http"}) {
            DWORD length = 0;
            if (::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_FRIENDLYAPPNAME, scheme, L"open", nullptr, &length) != S_FALSE
                || length <= 1)
                continue;
            std::wstring name(length, L'\0');
            if (::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_FRIENDLYAPPNAME, scheme, L"open", name.data(), &length) == S_OK) {
                while (!name.empty() && name.back() == L'\0')
                    name.pop_back();
                const QString friendly = QString::fromStdWString(name).trimmed();
                if (!friendly.isEmpty())
                    return friendly;
            }
        }
    }
    return QFileInfo(native).completeBaseName();
}

void openTerminal(const QString& folder, std::function<void(bool)> done, bool asAdministrator)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    const QString native = QDir::toNativeSeparators(folder);
    runOnShellThread([dir = native.toStdWString(), asAdministrator, done = std::move(done)] {
        wchar_t system[MAX_PATH] = {};
        const UINT n = ::GetSystemDirectoryW(system, MAX_PATH);
        bool ok = false;
        if (n > 0 && n < MAX_PATH) {
            const std::wstring cmd = std::wstring(system, n) + L"\\cmd.exe";
            if (dir.starts_with(L"\\\\")) {
                // Without a backslash at the end: before the closing quote it would escape it.
                std::wstring target = dir;
                while (target.ends_with(L'\\'))
                    target.pop_back();
                const std::wstring args = L"/k pushd \"" + target + L'"';
                ok = asAdministrator ? executeAsAdministratorAllowCancel(cmd, args, {})
                                     : executeUnelevated(cmd, args, {});
            } else {
                ok = asAdministrator ? startElevatedConsole(QString::fromStdWString(cmd), {}, dir)
                                     : executeUnelevated(cmd, {}, dir);
            }
        }
        if (done)
            done(ok);
    });
}

void openPowerShell(const QString& folder, std::function<void(bool)> done, bool asAdministrator)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    runOnShellThread([folder, asAdministrator, done = std::move(done)] {
        const QString pwsh = commandlaunch::resolveProgram(u"pwsh"_s, {});
        QString program = pwsh;
        const bool isPwsh = !pwsh.isEmpty();
        if (!isPwsh) {
            wchar_t system[MAX_PATH] {};
            const UINT length = ::GetSystemDirectoryW(system, MAX_PATH);
            if (length > 0 && length < MAX_PATH)
                program = QString::fromWCharArray(system, length) + u"\\WindowsPowerShell\\v1.0\\powershell.exe"_s;
        }
        const std::wstring dir = QDir::toNativeSeparators(folder).toStdWString();
        bool ok = false;
        if (!program.isEmpty()) {
            const QString id = isPwsh ? u"pwsh"_s : u"powershell"_s;
            const QString args = commandlaunch::terminalArguments(id, folder, asAdministrator);
            if (!asAdministrator)
                ok = executeUnelevated(program.toStdWString(), args.toStdWString(), dir);
            else if (isPwsh)
                ok = executeAsAdministratorAllowCancel(program.toStdWString(), args.toStdWString(), dir);
            else
                ok = startElevatedConsole(program, args, dir);
        }
        if (done)
            done(ok);
    });
}

namespace {

QString systemFolder()
{
    wchar_t system[MAX_PATH] {};
    const UINT length = ::GetSystemDirectoryW(system, MAX_PATH);
    return length > 0 && length < MAX_PATH ? QString::fromWCharArray(system, length) : QString();
}

// Git for Windows' git-bash.exe: where its installer says, else beside the
// git on PATH (<Git>\cmd\git.exe).
QString gitBash()
{
    for (const QString& key : {u"HKEY_LOCAL_MACHINE\\SOFTWARE\\GitForWindows"_s, u"HKEY_CURRENT_USER\\SOFTWARE\\GitForWindows"_s}) {
        const QString install = QSettings(key, QSettings::Registry64Format).value(u"InstallPath"_s).toString();
        if (const QFileInfo bash(install + u"\\git-bash.exe"_s); !install.isEmpty() && bash.isFile())
            return QDir::toNativeSeparators(bash.absoluteFilePath());
    }
    if (const QString git = commandlaunch::resolveProgram(u"git"_s); !git.isEmpty()) {
        QDir root = QFileInfo(git).dir();
        if (root.cdUp() && QFileInfo(root.filePath(u"git-bash.exe"_s)).isFile())
            return QDir::toNativeSeparators(root.filePath(u"git-bash.exe"_s));
    }
    return {};
}

// wsl.exe, when a Linux distribution is registered for the user (Windows 11
// has wsl.exe even without one: it would only offer to install).
QString wslProgram()
{
    const QString program = systemFolder() + u"\\wsl.exe"_s;
    QSettings distributions(u"HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Lxss"_s, QSettings::NativeFormat);
    return QFileInfo(program).isFile() && !distributions.childGroups().isEmpty() ? program : QString();
}

QString terminalProgram(const QString& id)
{
    if (id == u"cmd")
        return systemFolder() + u"\\cmd.exe"_s;
    if (id == u"powershell")
        return systemFolder() + u"\\WindowsPowerShell\\v1.0\\powershell.exe"_s;
    if (id == u"pwsh")
        return commandlaunch::resolveProgram(u"pwsh"_s);
    if (id == u"wt")
        return commandlaunch::resolveProgram(u"wt"_s);
    if (id == u"gitbash")
        return gitBash();
    if (id == u"wsl")
        return wslProgram();
    return {};
}

// `program`, the terminal `id`, in `folder`: told the folder its own way.
void startTerminal(const QString& id, const QString& program, const QString& folder, std::function<void(bool)> done,
    bool asAdministrator)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    const QString arguments = commandlaunch::terminalArguments(id, folder, asAdministrator);
    runOnShellThread([id, program, arguments, dir = QDir::toNativeSeparators(folder).toStdWString(), asAdministrator,
                         done = std::move(done)] {
        bool ok = false;
        if (!asAdministrator)
            ok = executeUnelevated(program.toStdWString(), arguments.toStdWString(), dir);
        else if (id == u"powershell") // Windows PowerShell 5.1 has no -WorkingDirectory and ignores runas lpDirectory
            ok = startElevatedConsole(program, arguments, dir);
        else
            ok = executeAsAdministratorAllowCancel(program.toStdWString(), arguments.toStdWString(), dir);
        if (done)
            done(ok);
    });
}

} // namespace

std::vector<TerminalChoice> installedTerminals()
{
    std::vector<TerminalChoice> found;
    const std::array<std::pair<QString, QString>, 6> known {{
        {u"cmd"_s, QCoreApplication::translate("Shell", "命令提示符")},
        {u"powershell"_s, u"Windows PowerShell"_s},
        {u"pwsh"_s, u"PowerShell 7"_s},
        {u"wt"_s, QCoreApplication::translate("Shell", "Windows 终端（默认配置）")},
        {u"gitbash"_s, u"Git Bash"_s},
        {u"wsl"_s, u"WSL"_s},
    }};
    for (const auto& [id, name] : known) {
        if (!terminalProgram(id).isEmpty())
            found.push_back({id, name});
    }
    found.push_back({u"custom"_s, QCoreApplication::translate("Shell", "自定义命令")});
    return found;
}

void openTerminalIn(const QString& choice, const QString& command, const QString& folder, std::function<void(bool)> done,
    bool asAdministrator)
{
    if (choice == u"custom" && !command.trimmed().isEmpty()) { // {query} is the folder, which it also runs in
        runCustom(command, folder, QDir::toNativeSeparators(folder), std::move(done), {.administrator = asAdministrator});
        return;
    }
    const QString program = choice == u"cmd" || choice == u"custom" ? QString() : terminalProgram(choice);
    if (program.isEmpty()) { // cmd, and any no longer there: a share needs its pushd
        openTerminal(folder, std::move(done), asAdministrator);
        return;
    }
    startTerminal(choice, program, folder, std::move(done), asAdministrator);
}

bool openTerminalProgram(const QString& id, const QString& program, const QString& folder, std::function<void(bool)> done,
    bool asAdministrator)
{
    if (id == u"cmd") { // a share needs its pushd
        openTerminal(folder, std::move(done), asAdministrator);
        return true;
    }
    const QString own = id != u"wt" && !program.isEmpty() && QFileInfo(program).isFile() ? QDir::toNativeSeparators(program)
                                                                                         : terminalProgram(id);
    if (own.isEmpty())
        return false;
    startTerminal(id, own, folder, std::move(done), asAdministrator);
    return true;
}

void run(const QString& command, std::function<void(bool)> done)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    const auto [file, args] = splitCommand(command);
    runOnShellThread([file = file.toStdWString(), args = args.toStdWString(), done = std::move(done)] {
        const bool ok = executeUnelevated(file, args, {});
        if (done)
            done(ok);
    });
}

void emptyRecycleBin(std::function<void(const QString& problem)> done)
{
    ::AllowSetForegroundWindow(ASFW_ANY); // Windows' question comes to the front
    runOnShellThread([done = std::move(done)] {
        QString problem;
        HRESULT hr = S_OK;
        SHQUERYRBINFO bin {sizeof bin};
        if (SUCCEEDED(::SHQueryRecycleBinW(nullptr, &bin)) && bin.i64NumItems == 0)
            problem = QCoreApplication::translate("ws::shell", "回收站是空的");
        else
            hr = ::SHEmptyRecycleBinW(nullptr, nullptr, 0);
        if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            qWarning().noquote() << u"Recycle bin: not emptied (0x%1)"_s.arg(static_cast<quint32>(hr), 8, 16, QChar(u'0'));
            problem = QCoreApplication::translate("ws::shell", "Windows 没能清空回收站");
        }
        if (done)
            done(problem);
    });
}

QString launchWorkingDirectory(const QString& launchPath)
{
    const QString trimmed = launchPath.trimmed();
    if (trimmed.isEmpty() || isAppLaunchPath(trimmed) || trimmed.startsWith(u"shell:"_s, Qt::CaseInsensitive)
        || trimmed.startsWith(u"::"_s))
        return {};
    if (!trimmed.contains(u'\\') && !trimmed.contains(u'/'))
        return {};
    const QString native = QDir::toNativeSeparators(trimmed);
    const QString dir = QDir::toNativeSeparators(QFileInfo(native).absolutePath());
    return dir;
}

void launchApp(const QString& launchPath, bool asAdministrator, std::function<void(bool)> done)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    const std::wstring dir = launchWorkingDirectory(launchPath).toStdWString();
    runOnShellThread([target = launchPath.toStdWString(), dir, asAdministrator, done = std::move(done)] {
        // Store apps refuse to start from an elevated process; Explorer can
        // start them. "runas" is the app's own verb, as in the Start menu.
        const bool ok = asAdministrator ? executeAsAdministrator(target, {}, dir) : executeUnelevated(target, {}, dir);
        if (done)
            done(ok);
    });
}

void runCustom(const QString& command, const QString& directory, const QString& query, std::function<void(bool)> done,
    CommandOptions options)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    runOnShellThread([command, directory, query, options, done = std::move(done)] {
        const bool ok = launchCustom(command, directory, query, options);
        if (done)
            done(ok);
    });
}

void runLine(const QString& line, bool administrator, std::function<void(bool)> done, const QString& workingDirectory)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    runOnShellThread([line, administrator, workingDirectory, done = std::move(done)] {
        QString dirPath;
        if (!workingDirectory.trimmed().isEmpty()) {
            dirPath = QDir::toNativeSeparators(workingDirectory.trimmed());
            if (!QFileInfo(dirPath).isDir()) {
                if (done)
                    done(false);
                return;
            }
        } else {
            dirPath = QDir::toNativeSeparators(QDir::homePath());
        }
        const commandlaunch::Tools tools = commandlaunch::systemTools();
        const runline::Plan plan = runline::plan(line, tools, dirPath);
        const std::wstring file = plan.file.toStdWString();
        const std::wstring arguments = plan.arguments.toStdWString();
        const bool uncCmd = plan.terminal && dirPath.startsWith(u"\\\\"_s)
            && plan.file.compare(tools.cmd, Qt::CaseInsensitive) == 0;
        const std::wstring dir = uncCmd ? std::wstring() : dirPath.toStdWString();
        bool ok = false;
        if (!file.empty()) {
            if (!administrator)
                ok = executeUnelevated(file, arguments, dir);
            else if (plan.terminal && !dir.empty())
                ok = startElevatedConsole(plan.file, plan.arguments, dir);
            else
                ok = executeAsAdministratorAllowCancel(file, arguments, dir);
        }
        if (done)
            done(ok);
    });
}

void runCommandLine(const QString& line, const QString& words, bool hidden, bool administrator,
    std::function<void(LineResult)> done)
{
    ::AllowSetForegroundWindow(ASFW_ANY);
    runOnShellThread([line, words, hidden, administrator, done = std::move(done)] {
        const QString home = QDir::toNativeSeparators(QDir::homePath());
        const commandlaunch::Tools tools = commandlaunch::systemTools();
        runline::Plan plan = runline::plan(line, tools, home, !hidden);
        if (!runline::putWords(plan, words, tools)) {
            done(LineResult::WordsRefused);
            return;
        }
        const std::wstring file = plan.file.toStdWString();
        const std::wstring arguments = plan.arguments.toStdWString();
        const std::wstring dir = home.toStdWString();
        bool ok = false;
        if (file.empty()) {
            // nothing to run
        } else if (hidden && plan.terminal) {
            commandlaunch::Plan silent;
            silent.application = plan.file;
            silent.arguments = plan.arguments;
            silent.commandLine = u'"' + plan.file + u"\" "_s + plan.arguments;
            silent.ok = true;
            ok = administrator ? startViaHelperAsAdministrator(silent, dir, true) || ::GetLastError() == ERROR_CANCELLED
                               : startHidden(silent, dir);
        } else if (!administrator) {
            ok = executeUnelevated(file, arguments, dir);
        } else if (plan.terminal) {
            ok = startElevatedConsole(plan.file, plan.arguments, dir);
        } else {
            ok = executeAsAdministratorAllowCancel(file, arguments, dir);
        }
        done(ok ? LineResult::Started : LineResult::Failed);
    });
}

int hiddenHelper()
{
    // "WinShun.exe --run-hidden <command line>" (or --run-shown): the rest of the line, as it is.
    const wchar_t* line = ::GetCommandLineW();
    if (line[0] == L'"') {
        ++line;
        while (*line && *line != L'"')
            ++line;
        if (*line)
            ++line;
    } else {
        while (*line && *line != L' ')
            ++line;
    }
    while (*line == L' ')
        ++line;
    std::wstring_view prefix(reinterpret_cast<const wchar_t*>(commandlaunch::kHiddenSwitch));
    DWORD flags = CREATE_NO_WINDOW;
    if (std::wstring_view(line).substr(0, prefix.size()) != prefix || line[prefix.size()] != L' ') {
        prefix = std::wstring_view(reinterpret_cast<const wchar_t*>(commandlaunch::kShownSwitch));
        flags = 0; // its own console window, as it would have without the helper
        if (std::wstring_view(line).substr(0, prefix.size()) != prefix || line[prefix.size()] != L' ')
            return -1;
    }
    std::wstring rest = line + prefix.size() + 1;
    STARTUPINFOW startup {sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION started {};
    if (!::CreateProcessW(nullptr, rest.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &startup, &started))
        return 1;
    ::CloseHandle(started.hThread);
    ::CloseHandle(started.hProcess);
    return 0;
}

bool startElevated(const std::wstring& program, const std::wstring& args, const std::wstring& cwd)
{
    return executeAsAdministrator(program, args, cwd);
}

void runElevated(const std::wstring& program, const std::wstring& args,
    std::function<void(std::optional<unsigned long>)> done, int show)
{
    runOnShellThread([program, args, done = std::move(done), show] {
        win32::UniqueHandle process;
        std::optional<unsigned long> code;
        if (executeAsAdministrator(program, args, {}, &process, show)) {
            DWORD exitCode = 0;
            // Long enough for the user to answer UAC and the service to start.
            if (process.valid() && ::WaitForSingleObject(process.get(), 120'000) == WAIT_OBJECT_0
                && ::GetExitCodeProcess(process.get(), &exitCode))
                code = exitCode;
            else
                code = static_cast<unsigned long>(-1); // still running, or no process to wait on
        }
        done(code);
    });
}

bool cannotStartOpener(long result)
{
    switch (static_cast<HRESULT>(result)) {
    case REGDB_E_CLASSNOTREG:
    case CO_E_SERVER_EXEC_FAILURE:
    case CO_E_APPNOTFOUND:
    case E_ACCESSDENIED:
    case __HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION):
        return true;
    default:
        return false;
    }
}

bool perUserVerbHandler(const std::wstring& shellClass)
{
    wchar_t handler[64] = {};
    DWORD size = static_cast<DWORD>(std::size(handler));
    if (::AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_DELEGATEEXECUTE, shellClass.c_str(), nullptr, handler, &size) != S_OK
        || handler[0] != L'{')
        return false; // a command line, or no verb at all: nothing of COM's
    const auto registered = [&](HKEY root) {
        HKEY key = nullptr;
        if (::RegOpenKeyExW(root, (L"Software\\Classes\\CLSID\\" + std::wstring(handler)).c_str(), 0, KEY_QUERY_VALUE, &key)
            != ERROR_SUCCESS)
            return false;
        ::RegCloseKey(key);
        return true;
    };
    return registered(HKEY_CURRENT_USER) && !registered(HKEY_LOCAL_MACHINE);
}

namespace {

// Whether opening a folder is out of this process's reach: another file
// manager took folders over for the user alone (perUserVerbHandler) and Win顺
// runs elevated (管理员直读). The shell's own calls then fail with "class not
// registered", SHOpenFolderAndSelectItems behind a message box of its own
// (GitHub #568). Asked each time: such a program is switched on and off while
// Win顺 runs.
bool folderVerbOutOfReach()
{
    if (!integrity::processElevated())
        return false;
    const bool outOfReach = perUserVerbHandler(L"Folder") || perUserVerbHandler(L"Directory") || perUserVerbHandler(L"Drive");
    static std::atomic<bool> told {false};
    if (outOfReach && !told.exchange(true))
        qWarning("WinShun: folders are opened by a program registered for this user alone, which an elevated process cannot "
                 "start: file locations go through explorer.exe");
    return outOfReach;
}

// `files` of `folder` shown by a new explorer.exe, started with the user's
// normal rights: Explorer itself opens the folder and selects the first, and
// the others once its window is there. For when the shell cannot be asked
// from here (folderVerbOutOfReach) or cannot start what opens folders
// (cannotStartOpener).
void selectByExplorerProgram(const std::wstring& folder, const std::vector<std::wstring>& files)
{
    wchar_t windows[MAX_PATH] = {};
    const UINT n = ::GetWindowsDirectoryW(windows, MAX_PATH);
    if (n == 0 || n >= MAX_PATH || files.empty() || files.front().find(L'"') != std::wstring::npos)
        return;
    if (!executeUnelevated(std::wstring(windows, n) + L"\\explorer.exe", L"/select,\"" + files.front() + L'"', {})
        || files.size() == 1)
        return;
    for (int attempt = 0; attempt < 20 && !filemanager::revealInExplorerTab(folder, files); ++attempt)
        ::Sleep(150); // its window lists the folder a moment after it opens
}

// SHOpenFolderAndSelectItems for `files` of `folder`, with the window it opens
// looked after: a tab bar such as QTTabBar takes it into a tab of a window
// already there, the shell never selects and in the end reports a failure
// (GitHub #689). After a moment, while the shell is still at it (or has failed
// that way), the files are selected in the window that shows the folder; five
// seconds at most, so that nothing comes forward long after.
HRESULT openAndSelect(const std::wstring& folder, const std::vector<std::wstring>& files)
{
    PIDLIST_ABSOLUTE parent = ::ILCreateFromPathW(folder.c_str());
    std::vector<PIDLIST_ABSOLUTE> items;
    std::vector<PCUITEMID_CHILD> children;
    for (const std::wstring& file : files) {
        if (PIDLIST_ABSOLUTE pidl = ::ILCreateFromPathW(file.c_str())) {
            items.push_back(pidl);
            children.push_back(::ILFindLastID(pidl));
        }
    }
    HRESULT result = E_INVALIDARG;
    if (parent && !children.empty()) {
        std::jthread lookingAfter([&](std::stop_token stop) {
            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            const ULONGLONG started = ::GetTickCount64();
            for (ULONGLONG next = 900; !stop.stop_requested() && next < 5000; ::Sleep(100)) {
                if (::GetTickCount64() - started < next)
                    continue;
                if (filemanager::revealInExplorerTab(folder, files))
                    break;
                next += 400;
            }
            if (SUCCEEDED(com))
                ::CoUninitialize();
        });
        result = ::SHOpenFolderAndSelectItems(parent, static_cast<UINT>(children.size()), children.data(), 0);
        if (SUCCEEDED(result) || cannotStartOpener(result))
            lookingAfter.request_stop(); // selected by the shell, or nothing opened to look after
        lookingAfter.join();
    }
    for (PIDLIST_ABSOLUTE pidl : items)
        ::ILFree(pidl);
    ::ILFree(parent);
    return result;
}

// Explorer windows, one per folder, with all of its items selected. On the
// shell thread.
void selectInExplorer(const std::vector<std::wstring>& paths)
{
    const bool outOfReach = folderVerbOutOfReach();
    // By folder, in the order the folders first come up.
    std::vector<std::pair<std::wstring, std::vector<std::wstring>>> folders;
    for (const std::wstring& path : paths) {
        const QFileInfo info(QString::fromStdWString(path));
        if (info.isRoot()) { // a drive: nothing above it to select it in
            PIDLIST_ABSOLUTE pidl = outOfReach ? nullptr : ::ILCreateFromPathW(path.c_str());
            const HRESULT shown = pidl ? ::SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0) : E_INVALIDARG;
            ::ILFree(pidl);
            if (!pidl || cannotStartOpener(shown))
                executeUnelevated(path, {}, {}); // through Explorer, with the user's rights
            continue;
        }
        const std::wstring key = QDir::toNativeSeparators(info.path()).toStdWString();
        auto it = std::find_if(
            folders.begin(), folders.end(), [&](const auto& f) { return _wcsicmp(f.first.c_str(), key.c_str()) == 0; });
        if (it == folders.end())
            it = folders.insert(folders.end(), {key, {}});
        it->second.push_back(path);
    }
    for (const auto& [folder, files] : folders) {
        if (filemanager::revealInExplorerTab(folder, files))
            continue;
        if (outOfReach) {
            selectByExplorerProgram(folder, files);
            continue;
        }
        const HRESULT shown = openAndSelect(folder, files);
        if (cannotStartOpener(shown))
            selectByExplorerProgram(folder, files); // nothing opened: Explorer's own program
        else if (FAILED(shown))
            qWarning("WinShun: the shell did not select in the window it opened (0x%08lx)", static_cast<unsigned long>(shown));
    }
}

// In `manager`, or in Explorer when that is Explorer or does not start.
void revealIn(const QStringList& paths, filemanager::Kind manager)
{
    std::vector<std::wstring> natives;
    for (const QString& path : paths)
        natives.push_back(QDir::toNativeSeparators(path).toStdWString());
    if (natives.empty())
        return;
    ::AllowSetForegroundWindow(ASFW_ANY);
    runOnShellThread([natives = std::move(natives), manager]() mutable {
        for (std::wstring& path : natives)
            path = unc::preferredOpenPath(path);
        if (manager == filemanager::Kind::Explorer || !filemanager::reveal(manager, natives))
            selectInExplorer(natives);
    });
}

} // namespace

void reveal(const QString& path)
{
    revealIn({path}, g_fileManager.load());
}

void reveal(const QStringList& paths)
{
    revealIn(paths, g_fileManager.load());
}

void revealInExplorer(const QString& path)
{
    revealIn({path}, filemanager::Kind::Explorer);
}

void setFileManager(filemanager::Kind kind)
{
    g_fileManager = kind;
}

filemanager::Kind fileManager()
{
    return g_fileManager.load();
}

win32::UniqueHandle startUnelevated(
    const std::wstring& program, const std::wstring& args, const std::wstring& cwd, StartFailure* failure)
{
    if (program.find(L'"') != std::wstring::npos) {
        if (failure)
            *failure = {"quote in the path", 0};
        return {}; // cannot be quoted on the command line (no path has one)
    }
    std::wstring command = L'"' + program + L'"';
    if (!args.empty())
        command += L' ' + args;
    StartFailure why;
    const auto start = [&](bool asInvoker) {
        if (integrity::processElevated())
            return startWithShellToken(command, cwd, 0, nullptr, &why, asInvoker);
        // Not elevated: our own rights are the user's (CreateProcessWithTokenW
        // needs a privilege only administrators have, error 1314).
        std::vector<wchar_t> environment;
        if (asInvoker)
            environment = asInvokerEnvironment(nullptr);
        std::wstring line = command; // CreateProcessW writes in it
        STARTUPINFOW startup {sizeof(STARTUPINFOW)};
        PROCESS_INFORMATION started {};
        if (!::CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, asInvoker ? CREATE_UNICODE_ENVIRONMENT : 0,
                asInvoker ? environment.data() : nullptr, cwd.empty() ? nullptr : cwd.c_str(), &startup, &started)) {
            why = {"CreateProcessW", ::GetLastError()};
            return win32::UniqueHandle();
        }
        ::CloseHandle(started.hThread);
        return win32::UniqueHandle(started.hProcess);
    };
    win32::UniqueHandle process = start(false);
    // A program of ours set to run as administrator: once more, as the
    // invoker (asInvokerEnvironment).
    if (!process.valid() && why.error == ERROR_ELEVATION_REQUIRED && ownProgram(program))
        process = start(true);
    if (!process.valid() && failure)
        *failure = why;
    return process;
}

void dropInvokerLayer()
{
    if (::GetEnvironmentVariableW(kInvokerMarker, nullptr, 0) == 0)
        return;
    // Out of the C runtime's copy too (what qgetenv reads), which takes them out of Windows' own.
    ::_wputenv_s(kInvokerMarker, L"");
    ::_wputenv_s(kCompatLayer, L"");
}

bool runsAsShellUser()
{
    // The user of this process's token and of the desktop shell's: the same account, else Win顺 was
    // started as another one (an administrator's credentials at a UAC prompt, say).
    const auto userOf = [](HANDLE token) {
        DWORD size = 0;
        ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        std::vector<std::byte> buffer(size);
        if (size == 0 || !::GetTokenInformation(token, TokenUser, buffer.data(), size, &size))
            return std::vector<std::byte>();
        PSID sid = static_cast<const TOKEN_USER*>(static_cast<const void*>(buffer.data()))->User.Sid;
        const auto* bytes = static_cast<const std::byte*>(sid);
        return std::vector<std::byte>(bytes, bytes + ::GetLengthSid(sid));
    };
    HANDLE own = nullptr;
    DWORD pid = 0;
    const HWND shellWindow = ::GetShellWindow();
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &own))
        return true;
    const win32::UniqueHandle ownToken(own);
    if (!shellWindow || !::GetWindowThreadProcessId(shellWindow, &pid) || pid == 0)
        return true; // no shell to compare with
    const win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    HANDLE shell = nullptr;
    if (!process.valid() || !::OpenProcessToken(process.get(), TOKEN_QUERY, &shell))
        return true;
    const win32::UniqueHandle shellToken(shell);
    const std::vector<std::byte> mine = userOf(ownToken.get());
    const std::vector<std::byte> theirs = userOf(shellToken.get());
    if (mine.empty() || theirs.empty())
        return true; // cannot tell: not a reason to refuse
    return mine == theirs;
}

Captured runUnelevatedCaptured(const std::wstring& program, const std::wstring& args, unsigned long timeoutMs,
    const std::wstring& cwd)
{
    Captured result;
    if (program.find(L'"') != std::wstring::npos)
        return result; // cannot be quoted on the command line (no path has one)
    // One pipe for both streams: a program that writes a result to stdout
    // and an error to stderr never does both, and nothing then waits on a
    // full pipe that is not the one being read.
    SECURITY_ATTRIBUTES inheritable {sizeof inheritable, nullptr, TRUE};
    HANDLE readEnd = nullptr;
    HANDLE writeEnd = nullptr;
    if (!::CreatePipe(&readEnd, &writeEnd, &inheritable, 0))
        return result;
    const win32::UniqueHandle reader(readEnd);
    win32::UniqueHandle writer(writeEnd);
    ::SetHandleInformation(reader.get(), HANDLE_FLAG_INHERIT, 0); // ours alone
    const win32::UniqueHandle nothing(::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!nothing.valid())
        return result;
    const StdHandles io {nothing.get(), writer.get()};

    std::wstring command = L'"' + program + L'"';
    if (!args.empty())
        command += L' ' + args;
    win32::UniqueHandle process;
    if (integrity::processElevated()) {
        process = startWithShellToken(std::move(command), cwd, 0, &io);
    } else {
        // Not elevated: our own rights are the user's. Only the two handles
        // are inherited (a handle list), not whatever else is inheritable.
        SIZE_T size = 0;
        ::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<std::byte> storage(size);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!::InitializeProcThreadAttributeList(attributes, 1, 0, &size))
            return result;
        HANDLE inherited[] = {io.input, io.output};
        STARTUPINFOEXW startup {};
        startup.StartupInfo.cb = sizeof startup;
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        startup.StartupInfo.wShowWindow = SW_HIDE;
        startup.StartupInfo.hStdInput = io.input;
        startup.StartupInfo.hStdOutput = io.output;
        startup.StartupInfo.hStdError = io.output;
        startup.lpAttributeList = attributes;
        // Our own account's variables as the registry has them now, over ours (a variable set
        // after this program started, setx for CLAUDE_CONFIG_DIR, is seen).
        EnvironmentBlock environment;
        HANDLE ownToken = nullptr;
        DWORD flags = CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT;
        if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &ownToken)) {
            const win32::UniqueHandle owned(ownToken);
            if (environment.create(ownToken, true))
                flags |= CREATE_UNICODE_ENVIRONMENT;
        }
        PROCESS_INFORMATION started {};
        if (::UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof inherited, nullptr,
                nullptr)
            && ::CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE, flags, environment.get(),
                cwd.empty() ? nullptr : cwd.c_str(), &startup.StartupInfo, &started)) {
            ::CloseHandle(started.hThread);
            process.reset(started.hProcess);
        }
        ::DeleteProcThreadAttributeList(attributes);
    }
    if (!process.valid())
        return result;
    result.started = true;

    // Our copy of the write end goes now: the pipe then ends with the program.
    writer.reset();
    const auto drain = [&] {
        for (;;) {
            DWORD available = 0;
            if (!::PeekNamedPipe(reader.get(), nullptr, 0, nullptr, &available, nullptr) || available == 0)
                return;
            char chunk[4096];
            DWORD got = 0;
            if (!::ReadFile(reader.get(), chunk, std::min<DWORD>(available, sizeof chunk), &got, nullptr) || got == 0)
                return;
            result.output.append(chunk, got);
        }
    };
    const ULONGLONG deadline = ::GetTickCount64() + timeoutMs;
    for (;;) {
        drain();
        if (::WaitForSingleObject(process.get(), 10) == WAIT_OBJECT_0)
            break;
        if (::GetTickCount64() >= deadline) {
            ::TerminateProcess(process.get(), 1);
            result.timedOut = true;
            break;
        }
    }
    drain(); // what it wrote last
    DWORD code = 0;
    if (::GetExitCodeProcess(process.get(), &code))
        result.exitCode = code;
    return result;
}

QStringList prepareRecyclePaths(const QStringList& paths)
{
    struct Item {
        QString native;
        std::wstring wide;
        bool uncPath = false;
    };
    const auto normalizePath = [](const QString& raw) -> QString {
        QString native = QDir::toNativeSeparators(raw);
        while (native.size() > 3 && native.endsWith(u'\\'))
            native.chop(1);
        return native;
    };
    const auto samePath = [](const Item& a, const Item& b) -> bool {
        if (a.uncPath || b.uncPath)
            return a.uncPath && b.uncPath && unc::equal(a.wide, b.wide);
        return a.native.compare(b.native, Qt::CaseInsensitive) == 0;
    };
    const auto strictAncestor = [&](const Item& parent, const Item& child) -> bool {
        if (samePath(parent, child))
            return false;
        if (parent.uncPath || child.uncPath)
            return parent.uncPath && child.uncPath && unc::contains(parent.wide, child.wide);
        if (child.native.size() <= parent.native.size())
            return false;
        if (!child.native.startsWith(parent.native, Qt::CaseInsensitive))
            return false;
        return parent.native.endsWith(u'\\') || child.native.at(parent.native.size()) == u'\\';
    };

    std::vector<Item> unique;
    unique.reserve(static_cast<std::size_t>(paths.size()));
    for (const QString& raw : paths) {
        const QString native = normalizePath(raw);
        if (native.isEmpty())
            continue;
        const std::wstring wide = native.toStdWString();
        Item candidate {native, wide, unc::isUnc(wide)};
        if (std::ranges::any_of(unique, [&](const Item& existing) { return samePath(existing, candidate); }))
            continue;
        unique.push_back(std::move(candidate));
    }

    QStringList prepared;
    prepared.reserve(static_cast<qsizetype>(unique.size()));
    for (std::size_t i = 0; i < unique.size(); ++i) {
        bool covered = false;
        for (std::size_t j = 0; j < unique.size(); ++j) {
            if (i != j && strictAncestor(unique[j], unique[i])) {
                covered = true;
                break;
            }
        }
        if (!covered)
            prepared.append(unique[i].native);
    }
    return prepared;
}

void recycle(const QStringList& paths, HWND owner, std::function<void(bool)> done)
{
    const QStringList prepared = prepareRecyclePaths(paths);
    std::vector<std::wstring> files;
    files.reserve(static_cast<std::size_t>(prepared.size()));
    for (const QString& path : prepared)
        files.push_back(path.toStdWString());
    runOnShellThread([files = std::move(files), owner, done = std::move(done)] {
        bool ok = false;
        {
            ComPtr<IFileOperation> op;
            if (SUCCEEDED(::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op)))) {
                // The user already confirmed in the launcher; still warn if an
                // item is too big for the Recycle Bin and would be destroyed.
                op->SetOperationFlags(
                    FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_SILENT);
                if (owner)
                    op->SetOwnerWindow(owner);
                bool queued = false;
                for (const std::wstring& file : files) {
                    ComPtr<IShellItem> item;
                    if (SUCCEEDED(::SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item)))
                        && SUCCEEDED(op->DeleteItem(item.Get(), nullptr)))
                        queued = true;
                }
                BOOL aborted = FALSE;
                ok = queued && SUCCEEDED(op->PerformOperations()) && SUCCEEDED(op->GetAnyOperationsAborted(&aborted))
                    && !aborted;
            }
        } // released before COM is uninitialised
        done(ok);
    });
}

void rename(const QString& path, const QString& newName, HWND owner, std::function<void(bool)> done)
{
    runOnShellThread([file = QDir::toNativeSeparators(path).toStdWString(), name = newName.toStdWString(), owner, done = std::move(done)] {
        bool ok = false;
        {
            ComPtr<IFileOperation> op;
            ComPtr<IShellItem> item;
            if (SUCCEEDED(::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op)))
                && SUCCEEDED(::SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
                // Asked for already, name and all: no progress, no "are you sure"; what goes wrong is still said.
                op->SetOperationFlags(FOF_ALLOWUNDO | FOF_SILENT | FOF_NOCONFIRMATION);
                if (owner)
                    op->SetOwnerWindow(owner);
                BOOL aborted = FALSE;
                ok = SUCCEEDED(op->RenameItem(item.Get(), name.c_str(), nullptr)) && SUCCEEDED(op->PerformOperations())
                    && SUCCEEDED(op->GetAnyOperationsAborted(&aborted)) && !aborted;
            }
        } // released before COM is uninitialised
        done(ok);
    });
}

bool canRunAsAdministrator(const QString& path)
{
    const QStringView view(path);
    qsizetype nameStart = 0;
    for (qsizetype i = view.size(); i-- > 0;) {
        const char16_t c = view[i].unicode();
        if (c == u'\\' || c == u'/') {
            nameStart = i + 1;
            break;
        }
    }
    const qsizetype dot = view.lastIndexOf(u'.');
    if (dot <= nameStart || dot + 4 != view.size())
        return false;
    const QStringView ext = view.sliced(dot + 1, 3);
    static constexpr QStringView kRunnable[] {u"exe", u"bat", u"cmd", u"msi", u"ps1", u"lnk", u"com"};
    for (const QStringView candidate : kRunnable) {
        if (ext.compare(candidate, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

void prepareMenuHooks()
{
    // Nilesoft Shell's icon overlay handler hooks TrackPopupMenuEx in every
    // process it is loaded into, and reads its settings on the first call: the
    // tray menu's first open took 350-470 ms instead of 20 (see pitfalls).
    static std::once_flag once;
    std::call_once(once, [] {
        runOnShellThread([] {
            const HMENU menu = ::CreatePopupMenu();
            if (!menu)
                return;
            ::AppendMenuW(menu, MF_STRING, 1, L"-");
            // No owner window: Windows refuses (ERROR_INVALID_WINDOW_HANDLE)
            // once the hooks have run, and nothing is shown.
            ::TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_NOANIMATION, 0, 0, nullptr, nullptr);
            ::DestroyMenu(menu);
        });
    });
}

} // namespace shell

namespace autostart {

namespace {

// Autostart is a logon task: it can start Win顺 elevated without a UAC
// prompt (the 管理员直读 mode, GitHub #21; Windows skips Run-key entries of
// programs that need elevation), and the taskbar button and the MCP relay
// start Win顺 by running it. Older versions, still called QuickFind, used a
// Run-key value and later a logon task of that name; migrateFromQuickFind()
// moves either over. Where Task Scheduler will not take the task (another
// account's has the name, a policy forbids tasks: GitHub #52), the Run key
// holds a "WinShun" value instead (AutostartRun.h); both are read, both removed.
constexpr auto kRunKey = "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kTaskName[] = L"WinShun";
constexpr wchar_t kOldTaskName[] = L"QuickFind";
constexpr auto kOldRunValue = u"QuickFind";

struct ActiveTarget {
    std::wstring taskName = kTaskName;
    std::wstring runKey = kRunKeyPath;
    std::wstring approvedKey = kStartupApprovedRunKeyPath;
    std::wstring runValue = kRunValueName;
    bool isTest = false;
};

std::mutex g_testTargetMutex;
std::optional<TestTarget> g_testTarget;

ActiveTarget activeTarget()
{
    const std::lock_guard lock(g_testTargetMutex);
    if (!g_testTarget)
        return {};
    return ActiveTarget {
        g_testTarget->taskName.empty() ? std::wstring(kTaskName) : g_testTarget->taskName,
        g_testTarget->runKey.empty() ? std::wstring(kRunKeyPath) : g_testTarget->runKey,
        g_testTarget->approvedKey.empty() ? std::wstring(kStartupApprovedRunKeyPath) : g_testTarget->approvedKey,
        g_testTarget->runValue.empty() ? std::wstring(kRunValueName) : g_testTarget->runValue,
        true,
    };
}

struct ComScope {
    HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~ComScope()
    {
        if (SUCCEEDED(hr))
            ::CoUninitialize();
    }
};

// What is registered to start this copy; also before QCoreApplication exists
// (migrateFromQuickFind). A Scoop install is registered through its "current"
// junction, which survives `scoop update` and `scoop cleanup`.
std::wstring exePath()
{
    wchar_t path[MAX_PATH * 2] {};
    ::GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    return scoop::stablePath(QString::fromWCharArray(path)).toStdWString();
}

std::wstring exeFolder(const std::wstring& exe)
{
    const std::size_t slash = exe.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : exe.substr(0, slash);
}

QString hexHr(HRESULT hr)
{
    return u"0x%1"_s.arg(static_cast<unsigned long>(hr), 8, 16, u'0');
}

struct CurrentUser {
    std::vector<BYTE> sidBytes;
    std::wstring sidString; // "S-1-5-21-..."
    std::wstring samName;   // "DOMAIN\user"

    PSID sid() const noexcept
    {
        return sidBytes.empty() ? nullptr : const_cast<BYTE*>(sidBytes.data());
    }
};

CurrentUser currentUserInfo()
{
    CurrentUser info;
    HANDLE token = nullptr;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) {
        DWORD needed = 0;
        ::GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
        if (needed > 0) {
            std::vector<BYTE> buf(needed);
            if (::GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
                const auto* user = reinterpret_cast<const TOKEN_USER*>(buf.data());
                if (user->User.Sid && ::IsValidSid(user->User.Sid)) {
                    const DWORD sidLen = ::GetLengthSid(user->User.Sid);
                    info.sidBytes.assign(reinterpret_cast<const BYTE*>(user->User.Sid),
                        reinterpret_cast<const BYTE*>(user->User.Sid) + sidLen);
                    LPWSTR rawSid = nullptr;
                    if (::ConvertSidToStringSidW(user->User.Sid, &rawSid) && rawSid) {
                        info.sidString = rawSid;
                        ::LocalFree(rawSid);
                    }
                    DWORD nameLen = 0;
                    DWORD domainLen = 0;
                    SID_NAME_USE use = SidTypeUnknown;
                    ::LookupAccountSidW(nullptr, user->User.Sid, nullptr, &nameLen, nullptr, &domainLen, &use);
                    if (nameLen > 0) {
                        std::wstring name(nameLen, L'\0');
                        std::wstring domain(domainLen, L'\0');
                        if (::LookupAccountSidW(nullptr, user->User.Sid, name.data(), &nameLen,
                                domainLen > 0 ? domain.data() : nullptr, &domainLen, &use)) {
                            name.resize(nameLen);
                            domain.resize(domainLen);
                            info.samName = domain.empty() ? name : (domain + L"\\" + name);
                        }
                    }
                }
            }
        }
        ::CloseHandle(token);
    }
    if (info.samName.empty()) {
        const QString domain = qEnvironmentVariable("USERDOMAIN");
        const QString user = qEnvironmentVariable("USERNAME");
        if (!user.isEmpty())
            info.samName = (domain.isEmpty() ? user : (domain + u'\\' + user)).toStdWString();
    }
    return info;
}

bool userMatchesCurrent(const CurrentUser& me, std::wstring_view id)
{
    if (triggerUserMatches(id, me.sidString, me.samName))
        return true;
    const std::wstring_view trimmed = trimSpaces(id);
    if (trimmed.empty() || !me.sid())
        return false;
    const std::wstring lookup(trimmed);
    DWORD sidLen = 0;
    DWORD domainLen = 0;
    SID_NAME_USE use = SidTypeUnknown;
    ::LookupAccountNameW(nullptr, lookup.c_str(), nullptr, &sidLen, nullptr, &domainLen, &use);
    if (sidLen == 0)
        return false;
    std::vector<BYTE> sidBuf(sidLen);
    std::wstring domain(domainLen, L'\0');
    if (!::LookupAccountNameW(nullptr, lookup.c_str(), sidBuf.data(), &sidLen,
            domainLen > 0 ? domain.data() : nullptr, &domainLen, &use))
        return false;
    return ::EqualSid(sidBuf.data(), me.sid()) != FALSE;
}

ComPtr<ITaskFolder> taskFolder(ComPtr<ITaskService>& service, HRESULT* errorOut = nullptr)
{
    VARIANT none {};
    ComPtr<ITaskFolder> folder;
    HRESULT hr = ::CoCreateInstance(__uuidof(TaskScheduler), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service));
    if (SUCCEEDED(hr))
        hr = service->Connect(none, none, none, none);
    if (SUCCEEDED(hr))
        hr = service->GetFolder(Bstr(L"\\"), &folder);
    if (errorOut)
        *errorOut = hr;
    return SUCCEEDED(hr) ? folder : nullptr;
}

void removeRunKey()
{
    const ActiveTarget target = activeTarget();
    if (target.isTest)
        return; // never touch the user's legacy QuickFind Run value from tests
    QSettings run(QString::fromLatin1(kRunKey), QSettings::NativeFormat);
    run.remove(QStringView(kOldRunValue).toString());
}

std::optional<std::wstring> readRegString(HKEY root, const wchar_t* subKey, const wchar_t* valueName)
{
    DWORD bytes = 0;
    const LONG probe = ::RegGetValueW(root, subKey, valueName, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, nullptr, &bytes);
    if (probe != ERROR_SUCCESS || bytes < sizeof(wchar_t))
        return std::nullopt;
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (::RegGetValueW(root, subKey, valueName, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, value.data(), &bytes)
        != ERROR_SUCCESS)
        return std::nullopt;
    while (!value.empty() && value.back() == L'\0')
        value.pop_back();
    return value;
}

struct RunApproval {
    bool approved = true;
    bool valueExists = false;
    int firstByte = -1;
};

RunApproval readRunApproval(const ActiveTarget& target)
{
    RunApproval approval;
    BYTE data[64] {};
    DWORD bytes = sizeof data;
    const LONG rc = ::RegGetValueW(HKEY_CURRENT_USER, target.approvedKey.c_str(), target.runValue.c_str(),
        RRF_RT_REG_BINARY, nullptr, data, &bytes);
    if (rc == ERROR_SUCCESS) {
        approval.valueExists = true;
        if (bytes > 0)
            approval.firstByte = static_cast<int>(data[0]);
        approval.approved = startupApprovedEnabled(data, bytes);
    }
    return approval;
}

// The program the Run value "WinShun" points to, ignoring StartupApproved\Run.
std::optional<std::wstring> rawRunValuePath(const ActiveTarget& target)
{
    const std::optional<std::wstring> command = readRegString(HKEY_CURRENT_USER, target.runKey.c_str(), target.runValue.c_str());
    if (!command || command->empty())
        return std::nullopt;
    const std::wstring program = runCommandProgram(*command);
    return program.empty() ? std::nullopt : std::optional(program);
}

// The program the Run value "WinShun" actually starts at logon: nothing when
// Windows Task Manager / Settings disabled it in Explorer\StartupApproved\Run.
std::optional<std::wstring> runValuePath()
{
    const ActiveTarget target = activeTarget();
    const std::optional<std::wstring> program = rawRunValuePath(target);
    if (!program)
        return std::nullopt;
    return readRunApproval(target).approved ? program : std::nullopt;
}

void clearRunApproval(const ActiveTarget& target)
{
    HKEY key = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, target.approvedKey.c_str(), 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        ::RegDeleteValueW(key, target.runValue.c_str());
        ::RegCloseKey(key);
    }
}

bool writeRunValue(bool on, DWORD* errorOut = nullptr)
{
    const ActiveTarget target = activeTarget();
    LONG rc = ERROR_SUCCESS;
    if (on) {
        HKEY key = nullptr;
        rc = ::RegCreateKeyExW(HKEY_CURRENT_USER, target.runKey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
        if (rc == ERROR_SUCCESS) {
            const std::wstring cmd = runCommand(exePath());
            const DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
            rc = ::RegSetValueExW(key, target.runValue.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()), bytes);
            ::RegCloseKey(key);
        }
        // Clear any disabled entry in Explorer\StartupApproved\Run so Windows
        // does not keep skipping the Run value at logon.
        if (rc == ERROR_SUCCESS)
            clearRunApproval(target);
    } else {
        HKEY key = nullptr;
        rc = ::RegOpenKeyExW(HKEY_CURRENT_USER, target.runKey.c_str(), 0, KEY_SET_VALUE, &key);
        if (rc == ERROR_SUCCESS) {
            rc = ::RegDeleteValueW(key, target.runValue.c_str());
            ::RegCloseKey(key);
            if (rc == ERROR_FILE_NOT_FOUND)
                rc = ERROR_SUCCESS;
        } else if (rc == ERROR_FILE_NOT_FOUND) {
            rc = ERROR_SUCCESS;
        }
        clearRunApproval(target);
    }
    if (errorOut)
        *errorOut = static_cast<DWORD>(rc);
    return rc == ERROR_SUCCESS;
}

bool hasRunAsAdminCompat(const std::wstring& exe)
{
    for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        if (const std::optional<std::wstring> flags = readRegString(root, kAppCompatLayersKeyPath, exe.c_str())) {
            if (hasRunAsAdminLayer(*flags))
                return true;
        }
    }
    return false;
}

QString formatTaskDate(DATE date)
{
    SYSTEMTIME st {};
    if (date <= 0 || !::VariantTimeToSystemTime(date, &st) || st.wYear < 2000)
        return {};
    const QDateTime dt(QDate(st.wYear, st.wMonth, st.wDay), QTime(st.wHour, st.wMinute, st.wSecond));
    return dt.isValid() ? dt.toString(Qt::ISODate) : QString();
}

QString taskStateName(TASK_STATE state)
{
    switch (state) {
    case TASK_STATE_DISABLED:
        return u"disabled"_s;
    case TASK_STATE_QUEUED:
        return u"queued"_s;
    case TASK_STATE_READY:
        return u"ready"_s;
    case TASK_STATE_RUNNING:
        return u"running"_s;
    default:
        return u"unknown"_s;
    }
}

struct TaskReport {
    bool connected = false;
    HRESULT connectError = S_OK;
    bool exists = false;
    HRESULT getError = S_OK;
    bool enabled = false;
    TASK_STATE state = TASK_STATE_UNKNOWN;
    std::wstring path;
    bool elevated = false;
    bool principalMatches = false;
    int logonTriggerCount = 0;
    bool hasEnabledLogonTrigger = false;
    bool logonTriggerMatchesUser = false;
    bool logonTriggerAnyUser = false;
    bool disallowOnBatteries = false;
    QString lastRunAt;
    LONG lastResult = 0;
    LONG missedRuns = 0;

    bool isEffective() const noexcept
    {
        return exists && enabled && !path.empty() && hasEnabledLogonTrigger && logonTriggerMatchesUser;
    }
};

TaskReport inspectTask()
{
    TaskReport report;
    const ActiveTarget target = activeTarget();
    const ComScope com;
    ComPtr<ITaskService> service;
    const ComPtr<ITaskFolder> folder = taskFolder(service, &report.connectError);
    if (!folder)
        return report;
    report.connected = true;

    ComPtr<IRegisteredTask> task;
    report.getError = folder->GetTask(Bstr(target.taskName.c_str()), &task);
    if (FAILED(report.getError) || !task)
        return report;
    report.exists = true;

    VARIANT_BOOL enabled = VARIANT_FALSE;
    if (SUCCEEDED(task->get_Enabled(&enabled)))
        report.enabled = enabled != VARIANT_FALSE;
    task->get_State(&report.state);
    DATE lastRun = 0;
    if (SUCCEEDED(task->get_LastRunTime(&lastRun)))
        report.lastRunAt = formatTaskDate(lastRun);
    task->get_LastTaskResult(&report.lastResult);
    task->get_NumberOfMissedRuns(&report.missedRuns);

    ComPtr<ITaskDefinition> definition;
    if (FAILED(task->get_Definition(&definition)) || !definition)
        return report;

    ComPtr<IActionCollection> actions;
    ComPtr<IAction> action;
    ComPtr<IExecAction> exec;
    Bstr path;
    if (SUCCEEDED(definition->get_Actions(&actions)) && actions && SUCCEEDED(actions->get_Item(1, &action)) && action
        && SUCCEEDED(action.As(&exec)) && SUCCEEDED(exec->get_Path(path.out())) && path)
        report.path = stripTaskPathQuotes(std::wstring_view(path));

    const CurrentUser me = currentUserInfo();
    ComPtr<IPrincipal> principal;
    if (SUCCEEDED(definition->get_Principal(&principal)) && principal) {
        TASK_RUNLEVEL_TYPE level = TASK_RUNLEVEL_LUA;
        if (SUCCEEDED(principal->get_RunLevel(&level)))
            report.elevated = level == TASK_RUNLEVEL_HIGHEST;
        Bstr principalUser;
        if (SUCCEEDED(principal->get_UserId(principalUser.out())) && principalUser)
            report.principalMatches = userMatchesCurrent(me, std::wstring_view(principalUser));
    }

    ComPtr<ITaskSettings> settings;
    if (SUCCEEDED(definition->get_Settings(&settings)) && settings) {
        VARIANT_BOOL onBatteries = VARIANT_FALSE;
        if (SUCCEEDED(settings->get_DisallowStartIfOnBatteries(&onBatteries)))
            report.disallowOnBatteries = onBatteries != VARIANT_FALSE;
    }

    ComPtr<ITriggerCollection> triggers;
    long count = 0;
    if (SUCCEEDED(definition->get_Triggers(&triggers)) && triggers && SUCCEEDED(triggers->get_Count(&count))) {
        for (long i = 1; i <= count; ++i) {
            ComPtr<ITrigger> trigger;
            TASK_TRIGGER_TYPE2 type = TASK_TRIGGER_EVENT;
            if (FAILED(triggers->get_Item(i, &trigger)) || !trigger || FAILED(trigger->get_Type(&type))
                || type != TASK_TRIGGER_LOGON)
                continue;
            ++report.logonTriggerCount;
            VARIANT_BOOL trigEnabled = VARIANT_FALSE;
            const bool isOn = SUCCEEDED(trigger->get_Enabled(&trigEnabled)) && trigEnabled != VARIANT_FALSE;
            if (!isOn)
                continue;
            report.hasEnabledLogonTrigger = true;
            ComPtr<ILogonTrigger> logon;
            Bstr trigUser;
            std::wstring_view trigUserView;
            if (SUCCEEDED(trigger.As(&logon)) && logon && SUCCEEDED(logon->get_UserId(trigUser.out())) && trigUser)
                trigUserView = trimSpaces(std::wstring_view(trigUser));
            if (trigUserView.empty()) {
                report.logonTriggerAnyUser = true;
                report.logonTriggerMatchesUser = true;
            } else if (userMatchesCurrent(me, trigUserView)) {
                report.logonTriggerMatchesUser = true;
            }
        }
    }
    return report;
}

// The autostart task as registered: the program it starts, and whether it
// starts it elevated. Nothing without an enabled task whose LogonTrigger is
// enabled and matches the current user (or one that cannot be read: another
// user's, registered by the installer of old).
struct Task {
    std::wstring path;
    bool elevated = false;
};

std::optional<Task> readTask()
{
    const TaskReport report = inspectTask();
    if (!report.isEffective())
        return std::nullopt;
    return Task {report.path, report.elevated};
}

std::optional<std::wstring> taskPath()
{
    const std::optional<Task> task = readTask();
    return task ? std::optional(task->path) : std::nullopt;
}

// What starts at logon: the task's program, else the Run value's.
std::optional<std::wstring> startupPath()
{
    const std::optional<std::wstring> task = taskPath();
    return task ? task : runValuePath();
}

bool startsThisCopy(const std::optional<std::wstring>& path)
{
    // A copy elsewhere (another build) does not count; a Scoop install's
    // version folder and its "current" are one copy.
    return path && scoop::sameCopy(QString::fromStdWString(*path), QString::fromStdWString(exePath()));
}

// What writeTask() puts for the run level (setElevated); the user's normal
// rights until told otherwise, so that whatever runs before the settings
// are read (migrateFromQuickFind) can write it.
std::atomic<bool> g_elevated {false};

// isEnabled() answers from here: asking Task Scheduler takes 30 ms or more
// the first time (its client loads and connects), too long for the tray
// menu to wait. -1 until known. `g_changes` counts setEnabled() calls, so a
// refresh that read the task before one does not overwrite it.
std::atomic<int> g_enabled {-1};
std::atomic<int> g_changes {0};

bool queryEnabled()
{
    const int changes = g_changes;
    const bool enabled = startsThisCopy(startupPath());
    int unknown = -1;
    if (g_changes == changes)
        g_enabled = enabled;
    else
        g_enabled.compare_exchange_strong(unknown, enabled);
    return enabled;
}

struct WriteResult {
    bool ok = false;
    const char* stage = "ok";
    HRESULT hr = S_OK;
};

// False when the task could not be registered (enabled) or removed.
WriteResult writeTask(bool enabled)
{
    const ActiveTarget target = activeTarget();
    const ComScope com;
    removeRunKey();
    ComPtr<ITaskService> service;
    HRESULT hr = S_OK;
    const ComPtr<ITaskFolder> folder = taskFolder(service, &hr);
    if (!folder) {
        qWarning("WinShun: cannot connect to Task Scheduler (0x%08lx)", static_cast<unsigned long>(hr));
        return {false, "connect", hr};
    }
    if (!enabled) {
        // Refused (E_ACCESSDENIED) for a task that starts Win顺 elevated to a
        // process with normal rights (removeAsAdministrator), and for another
        // user's; none at all is fine.
        hr = folder->DeleteTask(Bstr(target.taskName.c_str()), 0);
        if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
            qWarning("WinShun: cannot remove the autostart task (0x%08lx)", static_cast<unsigned long>(hr));
            return {false, "delete", hr};
        }
        return {true, "delete", S_OK};
    }

    const CurrentUser me = currentUserInfo();
    // Prefer the immutable SID from the current token: Task Scheduler resolves
    // it through LSA to the authoritative account even if USERDOMAIN/USERNAME
    // environment variables are stale or on Microsoft/Entra ID accounts.
    const std::wstring user = !me.sidString.empty() ? me.sidString : me.samName;
    // Asked for by a process without administrator rights, the highest level
    // would be refused outright: the task is written with normal rights
    // instead, so that there is one, and the copy that runs elevated raises
    // it when it next starts (App::reconcileAutostart).
    const bool highest = g_elevated && integrity::processElevated();
    const std::wstring exe = exePath();
    const std::wstring dir = exeFolder(exe);
    ComPtr<ITaskDefinition> definition;
    ComPtr<IPrincipal> principal;
    ComPtr<ITriggerCollection> triggers;
    ComPtr<ITrigger> trigger;
    ComPtr<ILogonTrigger> logon;
    ComPtr<IActionCollection> actions;
    ComPtr<IAction> action;
    ComPtr<IExecAction> exec;
    auto fail = [&](const char* stage, HRESULT code) -> WriteResult {
        qWarning("WinShun: cannot prepare the autostart task at %s (0x%08lx)", stage, static_cast<unsigned long>(code));
        return {false, stage, code};
    };
    if (FAILED(hr = service->NewTask(0, &definition)))
        return fail("new_task", hr);
    if (FAILED(hr = definition->get_Principal(&principal))
        || FAILED(hr = principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN))
        || FAILED(hr = principal->put_RunLevel(highest ? TASK_RUNLEVEL_HIGHEST : TASK_RUNLEVEL_LUA)))
        return fail("principal", hr);
    if (FAILED(hr = definition->get_Triggers(&triggers)) || FAILED(hr = triggers->Create(TASK_TRIGGER_LOGON, &trigger))
        || FAILED(hr = trigger.As(&logon)) || FAILED(hr = logon->put_UserId(Bstr(user.c_str()))))
        return fail("trigger", hr);
    if (FAILED(hr = definition->get_Actions(&actions)) || FAILED(hr = actions->Create(TASK_ACTION_EXEC, &action))
        || FAILED(hr = action.As(&exec)) || FAILED(hr = exec->put_Path(Bstr(exe.c_str())))
        || FAILED(hr = exec->put_Arguments(Bstr(L"--background"))))
        return fail("action", hr);
    if (!dir.empty())
        exec->put_WorkingDirectory(Bstr(dir.c_str()));
    ComPtr<IRegistrationInfo> info;
    if (SUCCEEDED(definition->get_RegistrationInfo(&info)))
        info->put_Description(Bstr(L"Win顺：登录后在后台启动"));
    ComPtr<ITaskSettings> settings;
    if (SUCCEEDED(definition->get_Settings(&settings))) {
        settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
        settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
        settings->put_ExecutionTimeLimit(Bstr(L"PT0S")); // no time limit: it stays in the tray
        settings->put_Priority(4); // normal; tasks default to below normal
        settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
    }

    VARIANT userId {};
    userId.vt = VT_BSTR;
    userId.bstrVal = ::SysAllocString(user.c_str());
    VARIANT none {};
    ComPtr<IRegisteredTask> registered;
    hr = folder->RegisterTaskDefinition(Bstr(target.taskName.c_str()), definition.Get(), TASK_CREATE_OR_UPDATE, userId,
        none, TASK_LOGON_INTERACTIVE_TOKEN, none, &registered);
    ::VariantClear(&userId);
    // Refused to a process that is not elevated when it asks for the highest
    // level (E_ACCESSDENIED), and for a task another user registered.
    if (FAILED(hr)) {
        qWarning("WinShun: cannot register the autostart task (%s, 0x%08lx)", highest ? "elevated" : "normal rights",
            static_cast<unsigned long>(hr));
        return {false, "register", hr};
    }
    return {true, "register", S_OK};
}

} // namespace

bool isEnabled()
{
    const int known = g_enabled;
    return known >= 0 ? known != 0 : queryEnabled();
}

std::optional<bool> lastRead()
{
    const int known = g_enabled;
    return known >= 0 ? std::optional(known != 0) : std::nullopt;
}

void refresh(std::function<void()> done)
{
    std::thread([done = std::move(done)] {
        queryEnabled(); // taskPath() initialises COM
        if (done)
            done();
    }).detach();
}

bool isSetUp()
{
    return startupPath().has_value();
}

void adoptIfOrphaned()
{
    const TaskReport report = inspectTask();
    // If this user's own enabled task for this copy has an enabled LogonTrigger
    // whose UserId went stale (e.g. the computer or account was renamed after
    // registration), rewrite it so logon triggers fire again. Never touch a
    // disabled task or disabled trigger, and never downgrade a HIGHEST task
    // from an unelevated process.
    if (report.exists && report.enabled && startsThisCopy(report.path) && report.principalMatches
        && report.hasEnabledLogonTrigger && !report.logonTriggerMatchesUser
        && (!report.elevated || integrity::processElevated())) {
        const WriteResult repaired = writeTask(true);
        qWarning("WinShun: repaired autostart logon trigger after user or computer name change (ok=%d, 0x%08lx)",
            repaired.ok ? 1 : 0, static_cast<unsigned long>(repaired.hr));
        diagnostics::record(u"autostart-repaired"_s,
            {{u"reason"_s, u"stale-trigger-user"_s}, {u"ok"_s, repaired.ok},
                {u"stage"_s, QString::fromLatin1(repaired.stage)}, {u"error"_s, hexHr(repaired.hr)}});
        queryEnabled();
        return;
    }

    const std::optional<std::wstring> path = report.isEffective() ? std::optional(report.path) : runValuePath();
    if (path && !startsThisCopy(path) && ::GetFileAttributesW(path->c_str()) == INVALID_FILE_ATTRIBUTES)
        setEnabled(true);
    else
        g_enabled = startsThisCopy(path); // known from the start
}

void setElevated(bool elevated)
{
    g_elevated = elevated;
}

bool elevated()
{
    return g_elevated;
}

std::optional<bool> taskElevated()
{
    const std::optional<Task> task = readTask();
    if (!task || !startsThisCopy(task->path))
        return std::nullopt;
    return task->elevated;
}

void setEnabled(bool enabled)
{
    ++g_changes;
    // Off: both go. On: the task, and the Run value only when the task cannot be had.
    WriteResult taskRes;
    bool runOk = true;
    DWORD runErr = ERROR_SUCCESS;
    QString mechanism = u"none"_s;
    if (!enabled) {
        taskRes = writeTask(false);
        runOk = writeRunValue(false, &runErr);
    } else {
        taskRes = writeTask(true);
        if (taskRes.ok || startsThisCopy(taskPath())) {
            // Refused over this copy's task that starts it elevated (GitHub #67):
            // that one starts it already, a Run value would start it twice.
            runOk = writeRunValue(false, &runErr);
            mechanism = u"task"_s;
        } else {
            qWarning("WinShun: autostart through the Run key instead");
            runOk = writeRunValue(true, &runErr);
            mechanism = runOk ? u"run"_s : u"none"_s;
            if (!runOk)
                qWarning("WinShun: cannot write Run autostart value (error %lu)", static_cast<unsigned long>(runErr));
        }
    }
    const bool result = queryEnabled(); // what the task says now, written or not
    QJsonObject payload {{u"wanted"_s, enabled}, {u"result"_s, result}, {u"mechanism"_s, mechanism},
        {u"task_ok"_s, taskRes.ok}, {u"task_stage"_s, QString::fromLatin1(taskRes.stage)},
        {u"task_error"_s, hexHr(taskRes.hr)}, {u"run_ok"_s, runOk}};
    if (runErr != ERROR_SUCCESS)
        payload[u"run_error"_s] = static_cast<qint64>(runErr);
    diagnostics::record(u"autostart-change"_s, payload);
}

bool removeIfThisCopy()
{
    ++g_changes;
    bool removed = false;
    const TaskReport report = inspectTask();
    if (report.exists && !report.path.empty() && startsThisCopy(report.path)) {
        removed = writeTask(false).ok;
        if (removed)
            writeRunValue(false);
    }
    const ActiveTarget target = activeTarget();
    if (startsThisCopy(rawRunValuePath(target))) {
        writeRunValue(false);
        removed = true;
    }
    queryEnabled();
    return removed;
}

bool otherCopyStarts()
{
    for (const std::optional<std::wstring>& path : {taskPath(), runValuePath()}) {
        if (path && !startsThisCopy(path) && ::GetFileAttributesW(path->c_str()) != INVALID_FILE_ATTRIBUTES)
            return true;
    }
    return false;
}

void removeAsAdministrator(std::function<void(bool)> done)
{
    const ActiveTarget target = activeTarget();
    wchar_t system[MAX_PATH] {};
    ::GetSystemDirectoryW(system, MAX_PATH);
    ++g_changes;
    shell::runElevated(
        std::wstring(system) + L"\\schtasks.exe", L"/Delete /TN " + target.taskName + L" /F",
        [done = std::move(done)](std::optional<unsigned long> code) {
            queryEnabled(); // what the task says now
            done(code.has_value());
        },
        SW_HIDE);
}

void migrateFromQuickFind()
{
    const QSettings run(QString::fromLatin1(kRunKey), QSettings::NativeFormat);
    bool wasEnabled = run.contains(QStringView(kOldRunValue).toString());
    {
        const ComScope com;
        ComPtr<ITaskService> service;
        const ComPtr<ITaskFolder> folder = taskFolder(service);
        ComPtr<IRegisteredTask> task;
        if (folder && SUCCEEDED(folder->GetTask(Bstr(kOldTaskName), &task))) {
            VARIANT_BOOL enabled = VARIANT_FALSE;
            wasEnabled = wasEnabled || (SUCCEEDED(task->get_Enabled(&enabled)) && enabled);
            folder->DeleteTask(Bstr(kOldTaskName), 0);
        }
    }
    if (wasEnabled)
        setEnabled(true); // also removes the Run-key value
}

QJsonObject diagnosticStatus()
{
    const ActiveTarget target = activeTarget();
    const std::wstring exe = exePath();
    const TaskReport report = inspectTask();
    const bool taskStartsThis = !report.path.empty() && startsThisCopy(report.path);
    const bool taskActive = report.isEffective() && taskStartsThis;

    const std::optional<std::wstring> rawRun = rawRunValuePath(target);
    const RunApproval approval = readRunApproval(target);
    const bool runStartsThis = startsThisCopy(rawRun);
    const bool runActive = runStartsThis && approval.approved;

    QJsonObject taskObj {{u"connected"_s, report.connected}, {u"exists"_s, report.exists}};
    if (!report.connected)
        taskObj[u"connect_error"_s] = hexHr(report.connectError);
    else if (!report.exists && report.getError != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        taskObj[u"get_error"_s] = hexHr(report.getError);
    if (report.exists) {
        taskObj[u"enabled"_s] = report.enabled;
        taskObj[u"state"_s] = taskStateName(report.state);
        taskObj[u"starts_this_copy"_s] = taskStartsThis;
        taskObj[u"target_exists"_s]
            = !report.path.empty() && ::GetFileAttributesW(report.path.c_str()) != INVALID_FILE_ATTRIBUTES;
        taskObj[u"elevated"_s] = report.elevated;
        taskObj[u"principal_matches"_s] = report.principalMatches;
        taskObj[u"logon_trigger_count"_s] = report.logonTriggerCount;
        taskObj[u"logon_trigger_enabled"_s] = report.hasEnabledLogonTrigger;
        taskObj[u"logon_trigger_matches_user"_s] = report.logonTriggerMatchesUser;
        taskObj[u"logon_trigger_any_user"_s] = report.logonTriggerAnyUser;
        taskObj[u"disallow_on_batteries"_s] = report.disallowOnBatteries;
        if (!report.lastRunAt.isEmpty())
            taskObj[u"last_run_at"_s] = report.lastRunAt;
        taskObj[u"last_result"_s] = hexHr(report.lastResult);
        taskObj[u"missed_runs"_s] = static_cast<int>(report.missedRuns);
    }

    QJsonObject runObj {{u"exists"_s, rawRun.has_value()}, {u"starts_this_copy"_s, runStartsThis},
        {u"approved"_s, approval.approved}, {u"approved_value_exists"_s, approval.valueExists}};
    if (approval.firstByte >= 0)
        runObj[u"approved_first_byte"_s] = approval.firstByte;

    const QString mechanism = taskActive ? u"task"_s : runActive ? u"run"_s : u"none"_s;
    return {{u"enabled"_s, taskActive || runActive}, {u"mechanism"_s, mechanism}, {u"want_elevated"_s, g_elevated.load()},
        {u"run_as_admin_compat"_s, hasRunAsAdminCompat(exe)}, {u"task"_s, taskObj}, {u"run"_s, runObj}};
}

void setTestTarget(std::optional<TestTarget> target)
{
    {
        const std::lock_guard lock(g_testTargetMutex);
        g_testTarget = std::move(target);
    }
    ++g_changes;
    g_enabled = -1;
}

} // namespace autostart

} // namespace ws
