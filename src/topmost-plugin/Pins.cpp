#include "Pins.h"

#include <dwmapi.h>

#include <array>
#include <optional>
#include <sstream>

namespace topmost {

namespace {

constexpr DWORD kWait = 800; // ms for a busy program to take the async change

std::wstring classNameOf(HWND hwnd)
{
    std::array<wchar_t, 128> name {};
    const int n = ::GetClassNameW(hwnd, name.data(), static_cast<int>(name.size()));
    return std::wstring(name.data(), static_cast<std::size_t>(n > 0 ? n : 0));
}

bool processImageOf(DWORD pid, std::wstring* fullPath, std::wstring* program)
{
    if (!pid)
        return false;
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;
    std::array<wchar_t, 1024> path {};
    DWORD size = static_cast<DWORD>(path.size());
    const bool ok = ::QueryFullProcessImageNameW(process, 0, path.data(), &size) != FALSE && size > 0;
    ::CloseHandle(process);
    if (!ok)
        return false;
    const std::wstring_view full(path.data(), size);
    const std::size_t slash = full.find_last_of(L'\\');
    if (fullPath)
        fullPath->assign(full);
    if (program)
        program->assign(slash == std::wstring_view::npos ? full : full.substr(slash + 1));
    return true;
}

std::wstring processNameLower(HWND hwnd)
{
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    std::wstring name;
    if (!processImageOf(pid, nullptr, &name))
        return {};
    return lowered(name);
}

bool isShellHostProcess(HWND hwnd)
{
    const std::wstring proc = processNameLower(hwnd);
    return proc == L"startmenuexperiencehost.exe" || proc == L"searchhost.exe" || proc == L"searchapp.exe"
        || proc == L"shellexperiencehost.exe" || proc == L"lockapp.exe" || proc == L"screenclippinghost.exe"
        || proc == L"textinputhost.exe";
}

bool isShellClass(HWND hwnd, std::wstring_view cls)
{
    if (hwnd == ::GetShellWindow() || cls == L"Progman" || cls == L"WorkerW" || cls == L"Shell_TrayWnd"
        || cls == L"Shell_SecondaryTrayWnd" || cls == L"NotifyIconOverflowWindow"
        || cls == L"TopLevelWindowForOverflowXamlIsland" || cls == L"Shell_InputSwitchTopLevelWindow"
        || cls == L"TaskListThumbnailWnd" || cls == L"MultitaskingViewFrame" || cls == L"ForegroundStaging"
        || cls == L"ApplicationManager_DesktopShellWindow")
        return true;
    return cls == L"Windows.UI.Core.CoreWindow" && isShellHostProcess(hwnd);
}

bool isTransientClass(std::wstring_view cls)
{
    return cls == L"#32768" || cls == L"ComboLBox" || cls == L"tooltips_class32" || cls == L"SysShadow"
        || cls == L"IME" || cls == L"MSCTFIME UI" || cls == L"Microsoft.UI.Content.PopupWindowSiteBridge"
        || cls == L"Xaml_WindowedPopupClass" || cls == L"Windows.UI.Input.InputSite.WindowClass";
}

std::wstring titleOf(HWND hwnd)
{
    // InternalGetWindowText reads the caption kept by the kernel directly and
    // never sends WM_GETTEXT to a window that might not be responding.
    std::array<wchar_t, 512> text {};
    const int length = ::InternalGetWindowText(hwnd, text.data(), static_cast<int>(text.size()));
    return std::wstring(text.data(), static_cast<std::size_t>(length > 0 ? length : 0));
}

struct TokenPriv {
    DWORD integrity = SECURITY_MANDATORY_MEDIUM_RID;
    bool uiAccess = false;
};

std::optional<TokenPriv> tokenPrivOf(HANDLE token)
{
    alignas(TOKEN_MANDATORY_LABEL) BYTE buffer[128] {};
    DWORD size = 0;
    if (!::GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof buffer, &size))
        return std::nullopt;
    const PSID sid = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer)->Label.Sid;
    const UCHAR count = sid ? *::GetSidSubAuthorityCount(sid) : 0;
    if (count == 0)
        return std::nullopt;
    TokenPriv priv;
    priv.integrity = *::GetSidSubAuthority(sid, count - 1);
    DWORD uiAccess = 0;
    DWORD uiSize = sizeof uiAccess;
    if (::GetTokenInformation(token, TokenUIAccess, &uiAccess, uiSize, &uiSize))
        priv.uiAccess = uiAccess != 0;
    return priv;
}

TokenPriv ownTokenPriv()
{
    static const TokenPriv own = [] {
        HANDLE token = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
            return TokenPriv {};
        const TokenPriv priv = tokenPrivOf(token).value_or(TokenPriv {});
        ::CloseHandle(token);
        return priv;
    }();
    return own;
}

std::string asciiClass(std::wstring_view cls)
{
    std::string out;
    out.reserve(cls.size());
    for (const wchar_t c : cls)
        out += (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?';
    return out;
}

void syncOwnedTopmost(HWND owner, bool on)
{
    struct Ctx {
        HWND owner;
        bool on;
    } ctx {owner, on};
    ::EnumWindows(
        [](HWND w, LPARAM lp) -> BOOL {
            const auto* c = reinterpret_cast<const Ctx*>(lp);
            if (w != c->owner && ::IsWindowVisible(w) && ::GetWindow(w, GW_OWNER) == c->owner && pinned(w) != c->on) {
                ::SetWindowPos(w, c->on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS | SWP_NOOWNERZORDER);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
}

} // namespace

bool listed(const Facts& f) noexcept
{
    if (!f.visible || f.cloaked || f.shell || f.transient || f.ours || !f.titled || f.noActivate)
        return false;
    if (f.appWindow)
        return true;
    if (f.toolWindow)
        return false;
    // An owned window whose owner is hidden (Delphi TApplication, WeChat/QQ
    // tray-minimized or dummy-owner apps, Qt/Electron) is a standalone window.
    return !f.owned || !f.ownerVisible;
}

bool pinnable(const Facts& f) noexcept
{
    return f.visible && !f.cloaked && !f.iconic && !f.shell && !f.transient && !f.ours && !f.noActivate && f.sized;
}

bool isTaskbar(HWND hwnd)
{
    if (!hwnd || !::IsWindow(hwnd))
        return false;
    const std::wstring cls = classNameOf(hwnd);
    return cls == L"Shell_TrayWnd" || cls == L"Shell_SecondaryTrayWnd" || cls == L"NotifyIconOverflowWindow"
        || cls == L"TopLevelWindowForOverflowXamlIsland";
}

bool isDesktop(HWND hwnd)
{
    if (!hwnd || !::IsWindow(hwnd))
        return false;
    if (hwnd == ::GetShellWindow())
        return true;
    const std::wstring cls = classNameOf(hwnd);
    return cls == L"Progman" || cls == L"WorkerW";
}

bool isWinShunTransient(HWND hwnd)
{
    if (!hwnd || !::IsWindow(hwnd))
        return false;
    const LONG_PTR ex = ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) == 0 || (ex & WS_EX_APPWINDOW) != 0)
        return false;
    return processNameLower(hwnd) == L"winshun.exe";
}

bool isElevatedWindow(HWND hwnd)
{
    if (!hwnd || !::IsWindow(hwnd))
        return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == ::GetCurrentProcessId())
        return false;
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return ::GetLastError() == ERROR_ACCESS_DENIED;
    HANDLE token = nullptr;
    const BOOL ok = ::OpenProcessToken(process, TOKEN_QUERY, &token);
    const DWORD err = ok ? 0 : ::GetLastError();
    ::CloseHandle(process);
    if (!ok)
        return err == ERROR_ACCESS_DENIED;
    const std::optional<TokenPriv> target = tokenPrivOf(token);
    ::CloseHandle(token);
    if (!target)
        return false;
    const TokenPriv own = ownTokenPriv();
    return target->integrity > own.integrity || (!own.uiAccess && target->uiAccess);
}

bool ownProcessElevated()
{
    static const bool elevated = [] {
        HANDLE token = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
            return false;
        TOKEN_ELEVATION info {};
        DWORD size = 0;
        const bool ok = ::GetTokenInformation(token, TokenElevation, &info, sizeof info, &size) != FALSE
            && info.TokenIsElevated != 0;
        ::CloseHandle(token);
        return ok;
    }();
    return elevated;
}

unsigned long contentPidOf(HWND hwnd, unsigned long windowPid)
{
    if (!hwnd || !windowPid || !::IsWindow(hwnd) || classNameOf(hwnd) != L"ApplicationFrameWindow")
        return windowPid;
    struct Ctx {
        DWORD hostPid;
        DWORD contentPid;
    } ctx {windowPid, windowPid};
    ::EnumChildWindows(
        hwnd,
        [](HWND child, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD pid = 0;
            ::GetWindowThreadProcessId(child, &pid);
            if (pid && pid != c->hostPid) {
                c->contentPid = pid;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.contentPid;
}

Facts factsOf(HWND hwnd)
{
    Facts f;
    if (!hwnd || !::IsWindow(hwnd))
        return f;
    const LONG_PTR ex = ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const std::wstring cls = classNameOf(hwnd);
    f.visible = ::IsWindowVisible(hwnd) != FALSE;
    f.iconic = ::IsIconic(hwnd) != FALSE;
    DWORD cloaked = 0;
    f.cloaked = SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked != 0;
    const HWND owner = ::GetWindow(hwnd, GW_OWNER);
    f.owned = owner != nullptr;
    f.ownerVisible = owner != nullptr && ::IsWindowVisible(owner) != FALSE;
    f.ownerDisabled = f.ownerVisible && ::IsWindowEnabled(owner) == FALSE;
    f.toolWindow = (ex & WS_EX_TOOLWINDOW) != 0;
    f.appWindow = (ex & WS_EX_APPWINDOW) != 0;
    f.noActivate = (ex & WS_EX_NOACTIVATE) != 0;
    f.titled = !titleOf(hwnd).empty();
    RECT rect {};
    f.sized = ::GetWindowRect(hwnd, &rect) != FALSE && !::IsRectEmpty(&rect);
    f.shell = isShellClass(hwnd, cls);
    f.transient = isTransientClass(cls) || (f.toolWindow && !f.appWindow && processNameLower(hwnd) == L"winshun.exe");
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    f.ours = pid == ::GetCurrentProcessId();
    return f;
}

bool pinned(HWND hwnd)
{
    return hwnd && (::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

Window describe(HWND hwnd)
{
    Window w;
    w.hwnd = hwnd;
    w.title = titleOf(hwnd);
    w.pinned = pinned(hwnd);
    ::GetWindowThreadProcessId(hwnd, &w.pid);
    // Keep w.pid as the top-level window's own PID for stale-handle validation,
    // while resolving UWP ApplicationFrameWindow's inner app process for icon
    // and program-name display/filtering.
    const DWORD imagePid = contentPidOf(hwnd, w.pid);
    if (!processImageOf(imagePid, &w.path, &w.program) && imagePid != w.pid)
        processImageOf(w.pid, &w.path, &w.program);
    return w;
}

std::string describeFacts(HWND hwnd)
{
    if (!hwnd)
        return "hwnd=null";
    if (!::IsWindow(hwnd))
        return "hwnd=gone";
    const Facts f = factsOf(hwnd);
    std::ostringstream os;
    os << "class=" << asciiClass(classNameOf(hwnd))
       << " vis=" << f.visible << " clk=" << f.cloaked << " ico=" << f.iconic
       << " own=" << f.owned << "(vis=" << f.ownerVisible << ",dis=" << f.ownerDisabled << ")"
       << " tool=" << f.toolWindow << " app=" << f.appWindow << " noAct=" << f.noActivate
       << " titled=" << f.titled << " sized=" << f.sized
       << " shell=" << f.shell << " trans=" << f.transient << " ours=" << f.ours;
    return os.str();
}

std::vector<Window> windows()
{
    std::vector<Window> found;
    ::EnumWindows(
        [](HWND hwnd, LPARAM out) -> BOOL {
            // Most top-level windows are hidden helpers. Avoid DWM, title
            // and owner queries for them. Minimized windows are still visible.
            if (::IsWindowVisible(hwnd) && listed(factsOf(hwnd)))
                reinterpret_cast<std::vector<Window>*>(out)->push_back(describe(hwnd));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
}

HWND resolveForeground(HWND front, HWND fallback)
{
    const auto usable = [](HWND h) { return h && ::IsWindow(h) && pinnable(factsOf(h)); };
    if (front && ::IsWindow(front)) {
        const HWND root = ::GetAncestor(front, GA_ROOT);
        if (root && ::IsWindow(root)) {
            const Facts f = factsOf(root);
            if (pinnable(f)) {
                // A modal dialog disables its visible owner: pin the outermost
                // usable owner so the main window (and its dialog above it)
                // stays on top even after the dialog closes. Walk GW_OWNER
                // rather than GA_ROOTOWNER, which skips owners of WS_OVERLAPPED windows.
                if (f.owned && f.ownerVisible && f.ownerDisabled) {
                    HWND topOwner = nullptr;
                    HWND walk = root;
                    for (int depth = 0; depth < 8; ++depth) {
                        const HWND next = ::GetWindow(walk, GW_OWNER);
                        if (!next || next == walk)
                            break;
                        if (usable(next))
                            topOwner = next;
                        walk = next;
                    }
                    if (topOwner)
                        return topOwner;
                }
                return root;
            }
            // A transient popup (menu, dropdown, XAML flyout) or non-pinnable
            // owned window: walk up the owner chain to its pinnable window.
            if (!f.shell && !isWinShunTransient(root)) {
                HWND walk = root;
                for (int depth = 0; depth < 8; ++depth) {
                    const HWND owner = ::GetWindow(walk, GW_OWNER);
                    if (!owner || owner == walk)
                        break;
                    if (usable(owner))
                        return owner;
                    walk = owner;
                }
            }
            // Fall back to the last active window only when focus moved to the
            // taskbar/tray (e.g. clicking WinShun's tray icon) or WinShun's own
            // transient popup — never when the user clicked the desktop or Start.
            if ((isTaskbar(root) || isWinShunTransient(root)) && usable(fallback))
                return fallback;
            return nullptr;
        }
    }
    return usable(fallback) ? fallback : nullptr;
}

HWND current(HWND fallback)
{
    return resolveForeground(::GetForegroundWindow(), fallback);
}

Result setPinned(HWND hwnd, bool on)
{
    if (!hwnd || !::IsWindow(hwnd))
        return Result::Gone;
    if (pinned(hwnd) == on)
        return Result::Done;
    const HWND insertAfter = on ? HWND_TOPMOST : HWND_NOTOPMOST;
    constexpr UINT kBaseFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;
    constexpr DWORD kOwnerRetryAfterMs = 100;
    // First try without SWP_NOOWNERZORDER so visible owned dialogs travel with
    // their owner. SWP_ASYNCWINDOWPOS avoids waiting on a hung program.
    if (!::SetWindowPos(hwnd, insertAfter, 0, 0, 0, 0, kBaseFlags)) {
        const DWORD err = ::GetLastError();
        if (!::IsWindow(hwnd))
            return Result::Gone;
        return (err == ERROR_ACCESS_DENIED || isElevatedWindow(hwnd)) ? Result::Elevated : Result::Refused;
    }

    const ULONGLONG start = ::GetTickCount64();
    const ULONGLONG until = start + kWait;
    bool retriedNoOwner = false;
    while (pinned(hwnd) != on) {
        if (!::IsWindow(hwnd))
            return Result::Gone;
        const ULONGLONG now = ::GetTickCount64();
        // On non-foreground windows with a hidden sibling/root above them in
        // Z-order (seen on withdrawn-root Tk Toplevels, hidden-owner apps, and
        // headless tests), win32k can return TRUE while silently ignoring the
        // topmost change unless SWP_NOOWNERZORDER is set. Retry with it and
        // then bring visible owned dialogs into the same band.
        if (!retriedNoOwner && (!::IsWindowVisible(hwnd) || now - start >= kOwnerRetryAfterMs)) {
            retriedNoOwner = true;
            if (!::IsHungAppWindow(hwnd) && !isElevatedWindow(hwnd)) {
                ::SetWindowPos(hwnd, insertAfter, 0, 0, 0, 0, kBaseFlags | SWP_NOOWNERZORDER);
                if (pinned(hwnd) == on)
                    break;
            }
        }
        if (now >= until) {
            if (::IsHungAppWindow(hwnd))
                return Result::Hung;
            return isElevatedWindow(hwnd) ? Result::Elevated : Result::Refused;
        }
        ::Sleep(5);
    }
    if (retriedNoOwner && ::IsWindowVisible(hwnd))
        syncOwnedTopmost(hwnd, on);
    return Result::Done;
}

std::wstring lowered(std::wstring_view text)
{
    std::wstring out(text);
    if (!out.empty())
        ::CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return out;
}

bool matches(const Window& window, std::wstring_view needle)
{
    return needle.empty() || lowered(window.title).find(needle) != std::wstring::npos
        || lowered(window.program).find(needle) != std::wstring::npos;
}

} // namespace topmost
