#include "Engine.h"

#include "ChineseAmount.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <optional>
#include <utility>
using std::max;
using std::min;
#include <gdiplus.h>

namespace gestures {

namespace {

constexpr ULONG_PTR kOwnInput = 0x57534753; // "WSGS": input this plugin sends
constexpr ULONG_PTR kWinShunOwnInput = 0x57534B52; // "WSKR": matches src/core/OwnInput.h (ignored by Win顺's double-tap listeners)
constexpr WORD kMaskKey = 0xE8; // unassigned VK: breaks bare Alt/Win/Shift release without side effects (#175)
constexpr ULONG_PTR kTouchMask = 0xFFFFFF00; // mouse messages made from touch or a pen
constexpr ULONG_PTR kTouchSignature = 0xFF515700;
constexpr UINT kHoldMs = 350; // held still this long: the press goes through
constexpr UINT kWheelHoldMs = 850; // ... this much longer where the wheel is set for it (SessionResult::longHold, #769)
constexpr UINT kKeyDrainMs = 2000; // max wait to drain swallowed chord key-ups after trigger button release
constexpr int kStartDistance = 6; // logical pixels moved: a gesture
constexpr int kStroke = 24; // logical pixels along a direction: it counts
constexpr UINT kSelectionWaitMs = 250; // let go before the selection is known: waited for this long at most
constexpr int kAskSeconds = 5; // 关机 and the like: this long to change one's mind
constexpr int kEscapeHotkey = 0x4753;
constexpr int kEscapeWithKeysHotkey = 0x4754; // Esc with the keys a gesture is drawn with (a hotkey takes those exactly)
constexpr std::size_t kMostShortcuts = 32; // the rules' shortcuts: hotkey ids 1 to this

enum : UINT {
    // From the hook thread to the window thread.
    kStart = WM_APP + 1, // l: new StartPayload
    kMove, // w: point, l: new Drawn (the gesture so far)
    kEnd, // w: point, l: new Drawn (the final gesture)
    kCancel,
    kClick, // w: MouseButton: the press held back and its release, sent again
    kPressThrough, // w: MouseButton: the press held back, sent again (the rest goes through)
    kWheeledUp, // l: new WheelPayload
    kWheeledDown, // l: new WheelPayload
    kTrigger, // w: point, l: 0-3 a corner (kCorners), 4-7 an edge (kEdges), 8-15 the wheel at an edge (kEdgeWheels)
    kEdgeMark, // w: point, l: 1-4 the edge the pointer is pushed against (kEdges, one more), 0 none
    kPressed, // w: point: a button pressed anywhere while the bubble or the bar is up
    kBarOffer, // l: new SelectWatch::Span: the left button looks to have just selected words
    kBarGone, // the wheel turned while the bar is up
    // Within the window thread, or from other threads.
    kSelected, // w: which gesture, l: new std::wstring, the words selected
    kRun, // l: new std::function<void()>
    kLook,
    kShortcuts, // the rules, paused or recording changed: the shortcuts registered again
    kMask, // a press taken with Ctrl, Alt or Shift held: their lone release is masked (maskHeldKeys)
    kDragBegin, // l: new DragBeginPayload (window, start point, mode, modifiers)
    kDragMove, // the dragged window goes to m_dragAt
    kDragEnd, // the drag button went up or was dropped: release Esc and clear state
    // To the hook thread.
    kAbort, // Esc while drawing or dragging
};
constexpr UINT_PTR kFrameTimer = 1;
constexpr UINT_PTR kPendingTimer = 2;
constexpr UINT_PTR kScreenOffTimer = 3;
constexpr UINT_PTR kShortcutTimer = 4;
constexpr UINT_PTR kHeldKeysTimer = 5;
constexpr UINT_PTR kBarOfferTimer = 6; // the program is given a moment to take the release in
constexpr UINT_PTR kBarWatchTimer = 7; // while the bar is up: still the same window in front
constexpr UINT kBarOfferMs = 40;
constexpr UINT kBarWatchMs = 200;
constexpr int kSelectDrag = 6; // logical pixels dragged for words to have been selected
constexpr ULONGLONG kShortcutLetGoMs = 1000; // a shortcut's modifiers held longer: it acts all the same
constexpr ULONGLONG kHeldKeysLetGoMs = 5000; // a gesture's keys held longer: it is dropped (it would press the wrong keys)
constexpr DWORD kKeysHoldMs = 40; // a shortcut's keys held down this long before they are let go (sendKeys, #472)
constexpr DWORD kClickHoldMs = 30; // a click this plugin sends: the button down this long before it is let go (sendButton, #588)
constexpr DWORD kPointerThereMs = 20; // ... and the pointer this long where it is put before (whereBegun): WPF takes the wheel only where it has seen the pointer come

Engine* g_engine = nullptr;

struct StartPayload {
    POINT down {};
    HWND under = nullptr;
    MouseButton button = MouseButton::Right;
    Modifiers modifiers = 0;
};

struct WheelPayload {
    POINT at {};
    HWND root = nullptr;
    MouseButton button = MouseButton::Right;
    Modifiers modifiers = 0;
};

struct DragBeginPayload {
    HWND root = nullptr;
    POINT down {};
    bool resize = false;
    Modifiers modifiers = 0;
};

WPARAM packPoint(POINT p)
{
    return static_cast<WPARAM>(static_cast<std::uint32_t>(p.x)) | (static_cast<WPARAM>(static_cast<std::uint32_t>(p.y)) << 32);
}

POINT unpackPoint(WPARAM w)
{
    return {static_cast<LONG>(static_cast<std::int32_t>(w & 0xffffffff)), static_cast<LONG>(static_cast<std::int32_t>(w >> 32))};
}

// What the hook thread read of a drawing: SessionResult's gesture, loose and shape.
struct Drawn {
    std::string gesture;
    std::string loose;
    std::string shape;
};

bool tooLongGesture(std::string_view gesture)
{
    return !gesture.empty() && !parseGestureTrigger(gesture).has_value();
}

std::optional<MouseButton> mouseButtonOf(WPARAM message, const MSLLHOOKSTRUCT& info, bool* isDown)
{
    switch (message) {
    case WM_LBUTTONDOWN: *isDown = true; return MouseButton::Left;
    case WM_LBUTTONUP: *isDown = false; return MouseButton::Left;
    case WM_RBUTTONDOWN: *isDown = true; return MouseButton::Right;
    case WM_RBUTTONUP: *isDown = false; return MouseButton::Right;
    case WM_MBUTTONDOWN: *isDown = true; return MouseButton::Middle;
    case WM_MBUTTONUP: *isDown = false; return MouseButton::Middle;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP: {
        *isDown = message == WM_XBUTTONDOWN;
        const WORD xb = HIWORD(info.mouseData);
        if (xb == XBUTTON1)
            return MouseButton::X1;
        if (xb == XBUTTON2)
            return MouseButton::X2;
        return std::nullopt;
    }
    default:
        return std::nullopt;
    }
}

bool buttonPhysicallyDown(MouseButton button)
{
    switch (button) {
    case MouseButton::Right: return (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    case MouseButton::Middle: return (::GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    case MouseButton::X1: return (::GetAsyncKeyState(VK_XBUTTON1) & 0x8000) != 0;
    case MouseButton::X2: return (::GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0;
    case MouseButton::Left: return (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    case MouseButton::Any: return false;
    }
    return false;
}

Zone zoneOfPoint(POINT pt)
{
    MONITORINFO mi {sizeof mi};
    if (::GetMonitorInfoW(::MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi))
        return zoneAt(pt.x, pt.y, {mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom});
    return Zone::Anywhere;
}

bool isPureArrows(std::wstring_view text)
{
    return !text.empty() && std::ranges::all_of(text, [](wchar_t c) {
        return (c >= 0x2190 && c <= 0x2193) || c == 0x21BA || c == 0x21BB;
    });
}

double scaleOf(HMONITOR monitor)
{
    UINT x = 96;
    UINT y = 96;
    if (FAILED(::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)))
        x = 96;
    return x / 96.0;
}

double scaleAt(POINT p)
{
    return scaleOf(::MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST));
}

std::wstring className(HWND window)
{
    wchar_t name[64] {};
    ::GetClassNameW(window, name, 64);
    return name;
}

bool shellWindow(HWND root)
{
    const std::wstring c = className(root);
    return c == L"Progman" || c == L"WorkerW" || c == L"Shell_TrayWnd" || c == L"Shell_SecondaryTrayWnd";
}

// The middle of `root`, for the wheel, when `at` has only the desktop, the
// taskbar or nothing under it: turned at a side of the screen it is meant for
// the window in front, which need not reach that side (GitHub #745). None:
// `at` is on a window, or `root` cannot be reached there.
std::optional<POINT> middleForWheel(HWND root, POINT at)
{
    const HWND there = ::GetAncestor(::WindowFromPoint(at), GA_ROOT);
    RECT r {};
    if (!root || shellWindow(root) || (there && !shellWindow(there)) || !::GetWindowRect(root, &r))
        return std::nullopt;
    const POINT middle {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    return ::GetAncestor(::WindowFromPoint(middle), GA_ROOT) == root ? std::optional(middle) : std::nullopt;
}

// Windows' own panels (Start, search, the notification centre, task view):
// not windows a user moves.
bool shellFlyout(HWND root)
{
    const std::wstring c = className(root);
    return c == L"Windows.UI.Core.CoreWindow" || c == L"XamlExplorerHostIslandWindow";
}

// Whether the pointer is the one for text, the I-beam: over words in nearly
// every program, browsers among them.
bool textPointer()
{
    CURSORINFO info {sizeof info};
    return ::GetCursorInfo(&info) && info.hCursor == ::LoadCursorW(nullptr, MAKEINTRESOURCEW(32513)); // IDC_IBEAM
}

// Whether `window` is an edit box that says nothing is selected in it (a drag
// in the empty space of a text file in Notepad). Others are not asked.
bool nothingSelected(HWND window)
{
    const std::wstring name = className(window);
    if (name != L"Edit" && !name.starts_with(L"RichEdit") && !name.starts_with(L"RICHEDIT"))
        return false;
    DWORD_PTR result = 0;
    if (!::SendMessageTimeoutW(window, EM_GETSEL, 0, 0, SMTO_ABORTIFHUNG, 100, &result))
        return false;
    // -1: past 65535 characters, not told. Both 0: its very start, or a program that would not say.
    const auto both = static_cast<DWORD>(result);
    return both != 0xFFFFFFFF && LOWORD(both) == HIWORD(both) && HIWORD(both) != 0;
}

// The icon of a button of the bar, and its name there: short, as there is a row of them.
BarButton barButton(const Rule& rule, bool chinese)
{
    BarButton button;
    button.title = ruleTitle(rule, chinese);
    switch (rule.action.kind) {
    case Action::Kind::Keys: button.icon = BarIcon::Keys; break;
    case Action::Kind::Open: button.icon = BarIcon::Open; break;
    case Action::Kind::Type: button.icon = BarIcon::Type; break;
    case Action::Kind::Run: button.icon = BarIcon::Run; break;
    case Action::Kind::Nothing:
    case Action::Kind::Invalid: break;
    case Action::Kind::Builtin: {
        const auto set = [&](BarIcon icon, const wchar_t* zh = nullptr, const wchar_t* en = nullptr) {
            button.icon = icon;
            if (zh && rule.name.empty())
                button.title = chinese ? zh : en;
        };
        switch (rule.action.builtin) {
        case Builtin::Copy: set(BarIcon::Copy); break;
        case Builtin::Cut: set(BarIcon::Cut); break;
        case Builtin::Paste: set(BarIcon::Paste); break;
        case Builtin::Undo: set(BarIcon::Undo); break;
        case Builtin::Redo: set(BarIcon::Redo); break;
        case Builtin::SelectAll: set(BarIcon::SelectAll); break;
        case Builtin::WebSearch: set(BarIcon::Search, L"搜索或打开", L"Search or open"); break;
        case Builtin::FindInWinShun: set(BarIcon::Find, L"找文件", L"Find"); break;
        case Builtin::Translate: set(BarIcon::Translate); break;
        case Builtin::QrCode: set(BarIcon::QrCode, L"二维码", L"QR code"); break;
        case Builtin::ChineseAmount: set(BarIcon::ChineseAmount, L"大写金额", L"RMB"); break;
        default: break;
        }
        break;
    }
    }
    return button;
}

std::optional<DWORD> levelOf(HANDLE token)
{
    alignas(TOKEN_MANDATORY_LABEL) BYTE buffer[64];
    DWORD size = 0;
    if (!::GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof buffer, &size))
        return std::nullopt;
    const PSID sid = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer)->Label.Sid;
    const UCHAR count = *::GetSidSubAuthorityCount(sid);
    if (count == 0)
        return std::nullopt;
    return *::GetSidSubAuthority(sid, count - 1);
}

DWORD ownLevel()
{
    static const DWORD level = [] {
        HANDLE token = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
            return DWORD(SECURITY_MANDATORY_MEDIUM_RID);
        const DWORD l = levelOf(token).value_or(DWORD(SECURITY_MANDATORY_MEDIUM_RID));
        ::CloseHandle(token);
        return l;
    }();
    return level;
}

// Whether the process runs above this one (one that cannot be asked counts
// as above).
bool aboveUs(HANDLE process)
{
    if (ownLevel() >= SECURITY_MANDATORY_HIGH_RID)
        return false;
    HANDLE token = nullptr;
    if (!process || !::OpenProcessToken(process, TOKEN_QUERY, &token))
        return true;
    const std::optional<DWORD> level = levelOf(token);
    ::CloseHandle(token);
    return !level || *level > ownLevel();
}

// The process of the window in front when it runs above this one, else 0.
DWORD aboveInFront()
{
    DWORD pid = 0;
    const HWND front = ::GetForegroundWindow();
    if (!front || !::GetWindowThreadProcessId(front, &pid) || pid == 0)
        return 0;
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    const bool above = aboveUs(process);
    if (process)
        ::CloseHandle(process);
    return above ? pid : 0;
}

// The program's full image path on disk.
std::wstring processPathOf(HANDLE process)
{
    if (!process)
        return {};
    std::wstring path(MAX_PATH * 2, L'\0');
    for (;;) {
        DWORD size = static_cast<DWORD>(path.size());
        if (::QueryFullProcessImageNameW(process, 0, path.data(), &size)) {
            path.resize(size);
            return path;
        }
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || path.size() >= 32768)
            return {};
        path.resize(path.size() * 2);
    }
}

// The program's file name in lower case, as the rules name programs.
std::wstring programOf(HANDLE process)
{
    std::wstring name = processPathOf(process);
    if (name.empty())
        return {};
    if (const std::size_t slash = name.find_last_of(L"\\/"); slash != std::wstring::npos)
        name.erase(0, slash + 1);
    for (wchar_t& c : name) {
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return name;
}

// GitHub #588 (Windows 11 26H2 preview, Win顺 as administrator): the right
// click sent again after a press that drew no gesture opened no menu on the
// desktop or the tray, and nothing told why. The first few of a run are
// written to plugins.log (the host keeps this plugin's stderr; no title, no
// path, nothing typed): what was under the pointer, whether Windows took
// the input, and how the click came back through the hook.
constexpr int kReplayNotes = 6;
std::atomic_int g_replaysNoted {0};
std::atomic_int g_ownClicksNoted {0};

std::string utf8(const std::wstring& text)
{
    std::string out(static_cast<std::size_t>(::WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr)), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()), nullptr, nullptr);
    return out;
}

std::wstring programOfWindow(HWND root);

void noteReplay(UINT sentDown, UINT sentUp, DWORD downError)
{
    if (g_replaysNoted.fetch_add(1) >= kReplayNotes)
        return;
    POINT at {};
    ::GetCursorPos(&at);
    const HWND under = ::WindowFromPoint(at);
    const HWND top = under ? ::GetAncestor(under, GA_ROOT) : nullptr;
    DWORD pid = 0;
    bool above = false;
    if (top && ::GetWindowThreadProcessId(top, &pid) && pid) {
        const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        above = aboveUs(process);
        if (process)
            ::CloseHandle(process);
    }
    std::fprintf(stderr, "gestures: right click sent again: down %u up %u (error %lu), over %s / %s of %s%s, front %s, own integrity %lu\n",
        sentDown, sentUp, downError, utf8(className(under)).c_str(), utf8(className(top)).c_str(),
        utf8(programOfWindow(top)).c_str(), above ? " (above this plugin)" : "",
        utf8(className(::GetForegroundWindow())).c_str(), ownLevel());
    std::fflush(stderr);
}

// For UWP ApplicationFrameWindow hosts, resolve the hosted child app's PID.
DWORD contentPidOfWindow(HWND root)
{
    DWORD pid = 0;
    if (!root || !::GetWindowThreadProcessId(root, &pid) || pid == 0)
        return 0;
    if (className(root) != L"ApplicationFrameWindow")
        return pid;
    struct Ctx {
        DWORD hostPid;
        DWORD contentPid;
    } ctx {pid, pid};
    ::EnumChildWindows(
        root,
        [](HWND child, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD childPid = 0;
            ::GetWindowThreadProcessId(child, &childPid);
            if (childPid && childPid != c->hostPid) {
                c->contentPid = childPid;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.contentPid;
}

std::wstring processPathOfWindow(HWND root)
{
    const DWORD pid = contentPidOfWindow(root);
    if (pid == 0)
        return {};
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    std::wstring path = processPathOf(process);
    if (process)
        ::CloseHandle(process);
    return path;
}

std::wstring programOfWindow(HWND root)
{
    DWORD pid = 0;
    if (!root || !::GetWindowThreadProcessId(root, &pid) || pid == 0)
        return {};
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    std::wstring name = programOf(process);
    if (process)
        ::CloseHandle(process);
    return name;
}

// A window covering its whole monitor, taskbar and all: a game, a slide
// show, a video in full screen.
bool fullScreen(HWND root)
{
    if (!root || shellWindow(root))
        return false;
    RECT window {};
    if (!::GetWindowRect(root, &window))
        return false;
    MONITORINFO monitor {sizeof monitor};
    if (!::GetMonitorInfoW(::MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST), &monitor))
        return false;
    const LONG_PTR style = ::GetWindowLongPtrW(root, GWL_STYLE);
    const bool framed = (style & WS_CAPTION) == WS_CAPTION || (style & WS_THICKFRAME) != 0;
    const RECT& screen = monitor.rcMonitor;
    return coversAsFullScreen({window.left, window.top, window.right, window.bottom},
        {screen.left, screen.top, screen.right, screen.bottom}, (style & WS_MAXIMIZE) != 0 && framed);
}

bool anyButtonDown()
{
    return (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) || (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) || (::GetAsyncKeyState(VK_MBUTTON) & 0x8000)
        || (::GetAsyncKeyState(VK_XBUTTON1) & 0x8000) || (::GetAsyncKeyState(VK_XBUTTON2) & 0x8000);
}

bool keyDown(int vk)
{
    return (::GetAsyncKeyState(vk) & 0x8000) != 0;
}

// Ctrl, Alt and Shift held now, as a gesture's keys.
Modifiers heldModifiers()
{
    return static_cast<Modifiers>((keyDown(VK_CONTROL) ? kModCtrl : 0) | (keyDown(VK_MENU) ? kModAlt : 0)
        | (keyDown(VK_SHIFT) ? kModShift : 0));
}

bool winDown()
{
    return keyDown(VK_LWIN) || keyDown(VK_RWIN);
}

UINT hotkeyModifiers(Modifiers modifiers)
{
    return ((modifiers & kModCtrl) ? MOD_CONTROL : 0) | ((modifiers & kModAlt) ? MOD_ALT : 0) | ((modifiers & kModShift) ? MOD_SHIFT : 0);
}

// An unassigned key pressed and let go while a modifier is held, so letting
// go of that modifier alone does nothing: Alt opens no menu bar (nor focuses
// a browser's menu button), Win no Start menu, Shift switches no input
// method. (#175)
void maskHeldKeys()
{
    INPUT mask[2] {};
    mask[0].type = INPUT_KEYBOARD;
    mask[0].ki.wVk = kMaskKey;
    mask[0].ki.dwExtraInfo = kWinShunOwnInput;
    mask[1] = mask[0];
    mask[1].ki.dwFlags = KEYEVENTF_KEYUP;
    ::SendInput(2, mask, sizeof(INPUT));
}

bool extendedKey(std::uint16_t vk)
{
    switch (vk) {
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
    case VK_INSERT: case VK_DELETE: case VK_LWIN: case VK_RWIN: case VK_APPS: case VK_DIVIDE: case VK_NUMLOCK:
    case VK_SNAPSHOT: case VK_RCONTROL: case VK_RMENU:
        return true;
    default:
        return false;
    }
}

Gdiplus::Color color(std::uint32_t argb)
{
    return Gdiplus::Color(static_cast<BYTE>(argb >> 24), static_cast<BYTE>(argb >> 16), static_cast<BYTE>(argb >> 8), static_cast<BYTE>(argb));
}

std::wstring fromUtf8(const std::string& s)
{
    if (s.empty())
        return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// A code's picture on the clipboard, about 512 pixels a side.
bool copyPicture(HWND owner, const QrCode& code)
{
    const QrPicture picture = qrPicture(code, std::max(4, 512 / (code.size + 2 * kQrQuiet)));
    const HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + picture.pixels.size() * 4);
    if (!memory)
        return false;
    auto* header = static_cast<BITMAPINFOHEADER*>(::GlobalLock(memory));
    if (!header) {
        ::GlobalFree(memory);
        return false;
    }
    *header = {sizeof(BITMAPINFOHEADER), picture.side, picture.side, 1, 32, BI_RGB};
    auto* out = reinterpret_cast<std::uint32_t*>(header + 1);
    for (int y = picture.side - 1; y >= 0; --y) // a bitmap's rows go from the bottom
        out = std::copy_n(picture.pixels.data() + static_cast<std::size_t>(y) * picture.side, picture.side, out);
    ::GlobalUnlock(memory);
    for (int attempt = 0; attempt < 30; ++attempt) {
        if (::OpenClipboard(owner)) {
            const bool done = ::EmptyClipboard() && ::SetClipboardData(CF_DIB, memory) != nullptr;
            ::CloseClipboard();
            if (!done)
                ::GlobalFree(memory); // still ours
            return done;
        }
        ::Sleep(attempt < 5 ? 10 : 30);
    }
    ::GlobalFree(memory);
    return false;
}

// The first words of a selection, on one line, for the hint.
std::wstring snippet(const std::wstring& words, std::size_t length = 10)
{
    // Spaces and line breaks become one space between words, none at the ends.
    std::wstring out;
    bool gap = false;
    for (const wchar_t c : words) {
        if (c == L' ' || c == L'\r' || c == L'\n' || c == L'\t' || c == 0x3000 || c == 0xA0) {
            gap = !out.empty();
            continue;
        }
        if (out.size() >= length) {
            out += L"…";
            break;
        }
        if (std::exchange(gap, false))
            out += L' ';
        out += c;
    }
    return out;
}

std::wstring titleOf(Builtin builtin, bool chinese)
{
    return chinese ? info(builtin).zh : info(builtin).en;
}

} // namespace

Engine::Engine(EngineOptions options)
    : m_options(std::move(options))
    , m_shared(std::make_shared<Shared>())
    , m_reader(m_options.selectedText)
    , m_brightness([this](POINT at, std::optional<int> percent) {
        // On the brightness thread: said by the window thread, where the notes are.
        post([this, at, percent] {
            const bool zh = shared()->look.chinese;
            if (percent)
                note(at, NoteIcon::Check, (zh ? L"亮度 " : L"Brightness ") + std::to_wstring(*percent) + L"%");
            else
                note(at, NoteIcon::Info, zh ? L"这块屏幕的亮度调不了（显示器要支持并打开 DDC/CI）"
                                            : L"This screen's brightness cannot be set (the monitor needs DDC/CI, turned on)");
        });
    })
{
}

Engine::~Engine()
{
    stop();
}

std::shared_ptr<const Engine::Shared> Engine::shared() const
{
    std::lock_guard lock(m_mutex);
    return m_shared;
}

void Engine::configure(Settings configured, Look look)
{
    Settings settings = activeSettings(std::move(configured));
    auto next = std::make_shared<Shared>();
    next->corners = anyFor(settings.rules, TriggerKind::Corner);
    next->edges = anyFor(settings.rules, TriggerKind::Edge);
    next->wheel = anyFor(settings.rules, TriggerKind::Wheel);
    next->bar = settings.bar && !barButtons(settings.rules).empty();
    for (std::size_t i = 0; i < next->edgeWheelOn.size(); ++i) {
        const Rule* rule = match(settings.rules, kEdgeWheels[i], Context {});
        next->edgeWheelOn[i] = rule && rule->action.kind != Action::Kind::Nothing;
        next->edgeWheel = next->edgeWheel || next->edgeWheelOn[i];
    }
    next->settings = std::move(settings);
    next->look = look;
    {
        std::lock_guard lock(m_mutex);
        m_shared = std::move(next);
    }
    if (m_window) {
        ::PostMessageW(m_window, kLook, 0, 0);
        ::PostMessageW(m_window, kShortcuts, 0, 0);
    }
}

void Engine::setPaused(bool paused)
{
    m_paused = paused;
    if (m_window) {
        ::PostMessageW(m_window, kShortcuts, 0, 0);
        if (paused)
            ::PostMessageW(m_window, kBarGone, 0, 0);
    }
}

void Engine::setRecording(bool recording)
{
    m_recording = recording;
    if (m_window)
        ::PostMessageW(m_window, kShortcuts, 0, 0);
}

void Engine::start()
{
    if (g_engine)
        return;
    g_engine = this;
    std::promise<bool> windowReady;
    auto windowStarted = windowReady.get_future();
    m_windowThread = std::thread([this, &windowReady] { windowThread(&windowReady); });
    if (!windowStarted.get()) {
        m_options.log("cannot make the trail window");
        return;
    }
    std::promise<bool> hookReady;
    auto hookStarted = hookReady.get_future();
    m_hookThread = std::thread([this, &hookReady] { hookThread(&hookReady); });
    if (!hookStarted.get())
        m_options.log("cannot hook the mouse: error " + std::to_string(::GetLastError()));
}

void Engine::stop()
{
    if (m_hookThread.joinable()) {
        ::PostThreadMessageW(m_hookThreadId, WM_QUIT, 0, 0);
        m_hookThread.join();
    }
    if (m_windowThread.joinable()) {
        ::PostMessageW(m_window, WM_CLOSE, 0, 0);
        m_windowThread.join();
    }
    if (g_engine == this)
        g_engine = nullptr;
}

// ---- the hook thread ----

void Engine::hookThread(std::promise<bool>* ready)
{
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    m_hookThreadId = ::GetCurrentThreadId();
    MSG msg;
    ::PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // the queue, before anyone posts
    const HHOOK hook = ::SetWindowsHookExW(WH_MOUSE_LL, &Engine::mouseProc, ::GetModuleHandleW(nullptr), 0);
    ready->set_value(hook != nullptr);
    if (!hook)
        return;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.hwnd == nullptr && msg.message == WM_TIMER && msg.wParam == m_holdTimer) {
            onHoldTimer();
            continue;
        }
        if (msg.hwnd == nullptr && msg.message == WM_TIMER && msg.wParam == m_dwellTimer) {
            onDwellTimer();
            continue;
        }
        if (msg.hwnd == nullptr && msg.message == WM_TIMER && msg.wParam == m_keyDrainTimer) {
            onKeyDrainTimer();
            continue;
        }
        if (msg.hwnd == nullptr && msg.message == kAbort) {
            // Esc while dragging a window, or while drawing a gesture: nothing on release.
            if (m_drag.state() != WindowDrag::State::Idle)
                m_drag.cancel();
            else {
                applySessionResult(m_session.onAbort(), {});
                syncKeyHook();
            }
            continue;
        }
        ::DispatchMessageW(&msg);
    }
    for (UINT_PTR* timer : {&m_holdTimer, &m_dwellTimer, &m_keyDrainTimer}) {
        if (*timer)
            ::KillTimer(nullptr, std::exchange(*timer, 0));
    }
    if (m_keyHook)
        ::UnhookWindowsHookEx(std::exchange(m_keyHook, nullptr));
    ::UnhookWindowsHookEx(hook);
}

LRESULT CALLBACK Engine::mouseProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && g_engine && g_engine->onMouse(wParam, *reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam)))
        return 1;
    return ::CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK Engine::keyProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && g_engine && g_engine->onKey(wParam, *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam)))
        return 1;
    return ::CallNextHookEx(nullptr, code, wParam, lParam);
}

// Whether `button` pressed at `pt` may make a gesture; the window under it,
// its program and the keys held with it. With Ctrl, Alt or Shift held only
// when a gesture is set for those keys there (else Shift + right click,
// Ctrl + right drag and the like stay the program's); never with Win.
bool Engine::eligible(POINT pt, MouseButton button, HWND& under, std::wstring& program, Modifiers& modifiers)
{
    if (m_paused || winDown())
        return false;
    modifiers = heldModifiers();
    const HWND root = takeableAt(pt, under, program);
    if (!root)
        return false;
    const std::shared_ptr<const Shared> s = shared();
    if (!s->settings.fullScreen && root == ::GetForegroundWindow() && fullScreen(root))
        return false;
    return modifiers == 0 || modifiersMatter(s->settings.rules, modifiers, button, program, s->settings.groups);
}

HWND Engine::takeableAt(POINT pt, HWND& under, std::wstring& program)
{
    under = ::WindowFromPoint(pt);
    const HWND root = under ? ::GetAncestor(under, GA_ROOT) : nullptr;
    if (!root)
        return nullptr;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(root, &pid);
    if (pid == 0 || pid == ::GetCurrentProcessId() || pid == m_ownProcess)
        return nullptr;
    const std::shared_ptr<const Shared> s = shared();
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    const bool above = aboveUs(process);
    program = above ? std::wstring() : programOf(process);
    if (process)
        ::CloseHandle(process);
    // Said once a program, off the hook thread: "no gesture starts" is then
    // told apart in the log from a press that never came (GitHub #584).
    if (above && std::exchange(m_aboveSaid, pid) != pid)
        post([this, pid] { m_options.log("press left alone: pid " + std::to_string(pid) + " runs with higher rights than this plugin"); });
    if (above || (!s->settings.excluded.empty() && listed(s->settings.excluded, program)))
        return nullptr;
    // The window in front counts too, wherever the pointer is: while one run
    // with higher rights is there (an administrator's, Task Manager), Windows
    // drops what this plugin sends and says it was sent. A press held back
    // could not be given back: right clicks on the desktop and the taskbar
    // were lost (GitHub #588).
    if (const DWORD front = aboveInFront()) {
        if (std::exchange(m_aboveSaid, front) != front)
            post([this, front] { m_options.log("press left alone: pid " + std::to_string(front) + ", in front, runs with higher rights than this plugin"); });
        return nullptr;
    }
    return root;
}

// ---- modifier + mouse button moves or resizes the window under the pointer ----

// Null: not a press this moves or resizes a window with, or a window it leaves
// alone (those gestures leave alone, shell/full-screen/hung windows, and for
// resize also maximized, minimized or fixed-size windows without WS_THICKFRAME).
HWND Engine::dragTargetAt(POINT pt, DragMode mode, MouseButton button, Modifiers expectedMods)
{
    if (m_paused || winDown() || heldModifiers() != expectedMods)
        return nullptr;
    for (const MouseButton other : {MouseButton::Left, MouseButton::Right, MouseButton::Middle, MouseButton::X1, MouseButton::X2}) {
        if (other != button && buttonPhysicallyDown(other))
            return nullptr;
    }
    HWND under = nullptr;
    std::wstring program;
    const HWND root = takeableAt(pt, under, program);
    if (!root || shellWindow(root) || shellFlyout(root) || (!shared()->settings.fullScreen && fullScreen(root)) || ::IsHungAppWindow(root))
        return nullptr;
    if (mode == DragMode::Resize) {
        if (::IsZoomed(root) || ::IsIconic(root))
            return nullptr;
        if ((::GetWindowLongPtrW(root, GWL_STYLE) & WS_THICKFRAME) == 0)
            return nullptr;
    }
    return root;
}

void Engine::dragPointerTo(POINT pt)
{
    m_dragAt = static_cast<std::uint64_t>(packPoint(pt));
    if (!m_dragPosted.exchange(true) && !::PostMessageW(m_window, kDragMove, 0, 0))
        m_dragPosted = false;
}

std::optional<bool> Engine::dragWindow(WPARAM message, const MSLLHOOKSTRUCT& info)
{
    if (message == WM_MOUSEMOVE) {
        if (m_drag.state() == WindowDrag::State::Idle)
            return std::nullopt;
        const WindowDrag::Step step = m_drag.move(info.pt.x, info.pt.y);
        if (step == WindowDrag::Step::Begin) {
            auto* payload = new DragBeginPayload {m_dragRoot, m_dragDown, m_dragMode == DragMode::Resize, m_dragModifiers};
            if (!::PostMessageW(m_window, kDragBegin, 0, reinterpret_cast<LPARAM>(payload)))
                delete payload;
        }
        if (step == WindowDrag::Step::Begin || step == WindowDrag::Step::Move)
            dragPointerTo(info.pt);
        return false; // the pointer goes on; no gesture, corner or edge meanwhile
    }
    bool isDown = false;
    const auto button = mouseButtonOf(message, info, &isDown);
    if (!button)
        return std::nullopt;
    if (m_drag.state() != WindowDrag::State::Idle) {
        if (*button == m_dragButton && !isDown) {
            const MouseButton released = std::exchange(m_dragButton, MouseButton::Any);
            m_dragMode = DragMode::None;
            m_dragModifiers = 0;
            const WindowDrag::Step step = m_drag.release();
            if (step == WindowDrag::Step::Click) {
                ::PostMessageW(m_window, kClick, static_cast<WPARAM>(released), 0);
            } else if (step == WindowDrag::Step::End) {
                dragPointerTo(info.pt);
                ::PostMessageW(m_window, kDragEnd, 0, 0);
            }
            // Let go in a corner: not the pointer coming into it.
            if (const std::optional<Screen> screen = screenAt(info.pt))
                m_cornerWatch.move(info.pt.x, info.pt.y, *screen, static_cast<std::int64_t>(::GetTickCount64()));
            return true;
        }
        if (!isDown)
            return std::nullopt;
        m_drag.drop(); // the release was missed, or another button: the window stays put
        m_dragButton = MouseButton::Any;
        m_dragMode = DragMode::None;
        m_dragModifiers = 0;
        ::PostMessageW(m_window, kDragEnd, 0, 0);
    }
    if (!isDown || m_session.state() != GestureSession::State::Idle)
        return std::nullopt;
    const std::shared_ptr<const Shared> s = shared();
    const Modifiers held = heldModifiers();
    DragMode wanted = DragMode::None;
    if (s->settings.altDrag && *button == s->settings.dragCombo.button && held == s->settings.dragCombo.modifiers)
        wanted = DragMode::Move;
    else if (s->settings.altResize && *button == s->settings.resizeCombo.button && held == s->settings.resizeCombo.modifiers)
        wanted = DragMode::Resize;
    if (wanted == DragMode::None)
        return std::nullopt;
    const HWND root = dragTargetAt(info.pt, wanted, *button, held);
    if (!root)
        return std::nullopt;
    m_dragRoot = root;
    m_dragDown = info.pt;
    m_dragMode = wanted;
    m_dragButton = *button;
    m_dragModifiers = held;
    m_drag.press(info.pt.x, info.pt.y, static_cast<int>(std::lround(kStartDistance * scaleAt(info.pt))));
    m_cornerWatch.reset();
    m_rubWatch.reset();
    touchEdge(-1, info.pt);
    ::PostMessageW(m_window, kMask, 0, 0); // Alt/Shift let go afterwards must not trigger menu or IME
    return true;
}

// Whether a corner or an edge may do its rule over the window in front.
bool Engine::frontEligible(std::wstring* program)
{
    if (m_paused || anyButtonDown())
        return false;
    const HWND root = ::GetAncestor(::GetForegroundWindow(), GA_ROOT);
    const std::shared_ptr<const Shared> s = shared();
    if (!s->settings.fullScreen && fullScreen(root))
        return false;
    const std::wstring name = programOfWindow(root);
    // A program left alone has its corners and edges too when the setting says so (GitHub #651).
    if (!s->settings.cornersInExcluded && !s->settings.excluded.empty() && listed(s->settings.excluded, name))
        return false;
    if (program)
        *program = name;
    return true;
}

void Engine::endPress()
{
    if (m_holdTimer)
        ::KillTimer(nullptr, std::exchange(m_holdTimer, 0));
}

void Engine::applySessionResult(const SessionResult& res, POINT at, Modifiers wheelModifiers)
{
    if (res.stopHoldTimer)
        endPress();
    if (res.resetScreenWatches) {
        m_cornerWatch.reset();
        m_rubWatch.reset();
        touchEdge(-1, at);
    }
    if (res.cancelBefore)
        ::PostMessageW(m_window, kCancel, 0, 0);
    if (res.startHoldTimer)
        m_holdTimer = ::SetTimer(nullptr, 0, res.longHold ? kWheelHoldMs : kHoldMs, nullptr);
    if (res.startBeforeMove) {
        auto* payload = new StartPayload {m_down, m_under, res.button, m_modifiers};
        if (!::PostMessageW(m_window, kStart, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }
    switch (res.event) {
    case SessionResult::Event::None:
        break;
    case SessionResult::Event::Move: {
        auto* drawn = new Drawn {res.gesture, res.loose, res.shape};
        if (!::PostMessageW(m_window, kMove, packPoint(at), reinterpret_cast<LPARAM>(drawn)))
            delete drawn;
        break;
    }
    case SessionResult::Event::End: {
        auto* drawn = new Drawn {res.gesture, res.loose, res.shape};
        if (!::PostMessageW(m_window, kEnd, packPoint(at), reinterpret_cast<LPARAM>(drawn)))
            delete drawn;
        break;
    }
    case SessionResult::Event::Cancel:
        ::PostMessageW(m_window, kCancel, 0, 0);
        break;
    case SessionResult::Event::Click:
        ::PostMessageW(m_window, kClick, static_cast<WPARAM>(res.button), 0);
        break;
    case SessionResult::Event::PressThrough:
        ::PostMessageW(m_window, kPressThrough, static_cast<WPARAM>(res.button), 0);
        break;
    case SessionResult::Event::Wheel:
        for (int i = 0; i < res.wheelNotches; ++i) {
            auto* payload = new WheelPayload {at, m_pressedRoot, res.button, wheelModifiers};
            if (!::PostMessageW(m_window, res.wheelUp ? kWheeledUp : kWheeledDown, 0, reinterpret_cast<LPARAM>(payload)))
                delete payload;
        }
        break;
    }
    if (res.watchScreen)
        watchScreen(at);
}

bool Engine::onMouse(WPARAM message, const MSLLHOOKSTRUCT& info)
{
    // Sent by a program (this one's own clicks again among them), or made
    // from touch or a pen: never ours. A test's own stand for a hand's.
    const bool sent = (info.flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) != 0;
    // Its own right click on the way back (noteReplay): that it came, and how Windows marked it.
    if (info.dwExtraInfo == kOwnInput && (message == WM_RBUTTONDOWN || message == WM_RBUTTONUP)
        && g_ownClicksNoted.fetch_add(1) < 2 * kReplayNotes) {
        std::fprintf(stderr, "gestures: own right %s seen by the hook, flags 0x%lx\n", message == WM_RBUTTONDOWN ? "down" : "up", info.flags);
        std::fflush(stderr);
    }
    const bool asHand = m_options.handInput != 0 && info.dwExtraInfo == m_options.handInput;
    // The words scroll away from under the bar whoever turned the wheel: a
    // remote desktop's or a smooth scrolling program's counts too.
    if (m_barShown && (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL))
        ::PostMessageW(m_window, kBarGone, 0, 0);
    if ((sent && !asHand) || (info.dwExtraInfo & kTouchMask) == kTouchSignature)
        return false;
    if ((m_bubbleShown || m_barShown)
        && (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN))
        ::PostMessageW(m_window, kPressed, packPoint(info.pt), 0);
    if (const std::optional<bool> held = dragWindow(message, info))
        return *held;
    // The left button on its own (with a trigger button held it is that gesture's).
    if ((message == WM_LBUTTONDOWN || message == WM_LBUTTONUP) && m_session.state() == GestureSession::State::Idle)
        watchSelect(message == WM_LBUTTONDOWN, info);

    bool isDown = false;
    if (const auto btn = mouseButtonOf(message, info, &isDown)) {
        m_lastMouse = info.pt;
        if (isDown) {
            const std::shared_ptr<const Shared> s = shared();
            const bool stillDown = buttonPhysicallyDown(m_session.activeButton());
            const bool wantTrigger = m_session.wantsTriggerCheck(*btn, s->settings.buttons, stillDown);
            bool ok = false;
            int startDist = kStartDistance;
            int stroke = kStroke;
            if (wantTrigger) {
                HWND under = nullptr;
                std::wstring program;
                Modifiers modifiers = 0;
                ok = eligible(info.pt, *btn, under, program, modifiers);
                if (ok) {
                    const double scale = scaleAt(info.pt);
                    m_down = info.pt;
                    m_under = under;
                    m_pressedRoot = ::GetAncestor(under, GA_ROOT);
                    m_program = std::move(program);
                    m_modifiers = modifiers;
                    m_downZone = zoneOfPoint(info.pt);
                    startDist = static_cast<int>(std::lround(kStartDistance * scale));
                    stroke = static_cast<int>(std::lround(kStroke * scale));
                }
            }
            const Context ctx {.zone = m_downZone, .selection = false, .program = m_program, .button = m_session.activeButton(),
                .modifiers = m_modifiers};
            const SessionResult res = m_session.onButtonDown(*btn, info.pt.x, info.pt.y, startDist, stroke, ok, s->settings, ctx, stillDown);
            applySessionResult(res, info.pt);
            syncKeyHook();
            // Taken with keys held: whatever it turns into, their release must not act alone.
            if (ok && res.startHoldTimer && m_modifiers != 0)
                ::PostMessageW(m_window, kMask, 0, 0);
            return res.swallow;
        }
        const SessionResult res = m_session.onButtonUp(*btn, info.pt.x, info.pt.y);
        applySessionResult(res, info.pt);
        syncKeyHook();
        return res.swallow;
    }

    if (message == WM_MOUSEMOVE) {
        m_lastMouse = info.pt;
        const SessionResult res = m_session.onMove(info.pt.x, info.pt.y);
        applySessionResult(res, info.pt);
        syncKeyHook();
        return res.swallow;
    }

    if (message == WM_MOUSEWHEEL) {
        const std::shared_ptr<const Shared> s = shared();
        const int delta = static_cast<short>(HIWORD(info.mouseData));
        if (s->edgeWheel && m_session.state() == GestureSession::State::Idle && edgeWheeled(*s, info.pt, delta))
            return true;
        // Read live held modifiers so both "Ctrl + trigger + wheel" and
        // "trigger + then press Ctrl + wheel" match modifier wheel rules (#769).
        const Modifiers mods = heldModifiers();
        const Context ctx {.zone = m_downZone, .selection = false, .program = m_program, .button = m_session.activeButton(),
            .modifiers = mods};
        const SessionResult res = m_session.onWheel(delta, s->wheel, s->settings, ctx);
        if (res.swallow && (mods & ~m_modifiers) != 0) {
            m_modifiers |= mods;
            ::PostMessageW(m_window, kMask, 0, 0);
        }
        applySessionResult(res, info.pt, mods);
        syncKeyHook();
        return res.swallow;
    }

    return false;
}

bool Engine::onKey(WPARAM message, const KBDLLHOOKSTRUCT& info)
{
    if (info.dwExtraInfo == kOwnInput || info.dwExtraInfo == kWinShunOwnInput)
        return false;
    const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;
    if (!down && !up)
        return false;
    const auto vk = static_cast<std::uint16_t>(info.vkCode);
    if (up) {
        const SessionResult res = m_session.onKeyUp(vk);
        applySessionResult(res, m_lastMouse);
        syncKeyHook();
        return res.swallow;
    }
    if (m_session.isKeySwallowed(vk))
        return true;
    if (!m_session.wantsKeyHook() || winDown() || heldModifiers() != m_modifiers)
        return false;
    const bool wasDown = (::GetAsyncKeyState(vk) & 0x8000) != 0;
    const std::shared_ptr<const Shared> s = shared();
    const Context ctx {.zone = m_downZone, .selection = false, .program = m_program, .button = m_session.activeButton(),
        .modifiers = m_modifiers};
    const SessionResult res = m_session.onKeyDown(vk, wasDown, s->settings, ctx);
    applySessionResult(res, m_lastMouse);
    syncKeyHook();
    return res.swallow;
}

void Engine::syncKeyHook()
{
    const bool want = m_session.wantsKeyHook();
    const bool drain = m_session.hasSwallowedKeys();
    if (want || drain) {
        if (!m_keyHook)
            m_keyHook = ::SetWindowsHookExW(WH_KEYBOARD_LL, &Engine::keyProc, ::GetModuleHandleW(nullptr), 0);
        if (!want && drain) {
            if (!m_keyDrainTimer)
                m_keyDrainTimer = ::SetTimer(nullptr, 0, kKeyDrainMs, nullptr);
        } else if (m_keyDrainTimer) {
            ::KillTimer(nullptr, std::exchange(m_keyDrainTimer, 0));
        }
        return;
    }
    if (m_keyDrainTimer)
        ::KillTimer(nullptr, std::exchange(m_keyDrainTimer, 0));
    if (m_keyHook)
        ::UnhookWindowsHookEx(std::exchange(m_keyHook, nullptr));
}

void Engine::onKeyDrainTimer()
{
    if (m_keyDrainTimer)
        ::KillTimer(nullptr, std::exchange(m_keyDrainTimer, 0));
    m_session.clearSwallowedKeys();
    syncKeyHook();
}

void Engine::onHoldTimer()
{
    applySessionResult(m_session.onHoldTimer(), {});
    syncKeyHook();
}

// The hook thread: whether this press and release selected words (the bar's
// turn then). Cheap, and only while the bar is turned on.
void Engine::watchSelect(bool down, const MSLLHOOKSTRUCT& info)
{
    if (!shared()->bar || m_paused) {
        m_select.reset();
        return;
    }
    SelectWatch::Limits limits;
    limits.drag = static_cast<int>(std::lround(kSelectDrag * scaleAt(info.pt)));
    limits.doubleX = ::GetSystemMetrics(SM_CXDOUBLECLK);
    limits.doubleY = ::GetSystemMetrics(SM_CYDOUBLECLK);
    limits.doubleMs = ::GetDoubleClickTime();
    if (down) {
        m_select.down(info.pt.x, info.pt.y, info.time, textPointer(), keyDown(VK_SHIFT), limits);
        return;
    }
    if (const auto span = m_select.up(info.pt.x, info.pt.y, textPointer(), limits)) {
        auto* payload = new SelectWatch::Span(*span);
        if (!::PostMessageW(m_window, kBarOffer, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }
}

// The window thread, a moment after the release: the bar by the words, unless
// this is a window that gets none.
void Engine::offerBar()
{
    const std::shared_ptr<const Shared> s = shared();
    if (!s->bar || m_paused || m_recording || m_drawing || m_cards.confirming())
        return;
    const POINT from {m_span.fromX, m_span.fromY};
    const POINT to {m_span.toX, m_span.toY};
    const HWND under = ::WindowFromPoint(from);
    const HWND root = under ? ::GetAncestor(under, GA_ROOT) : nullptr;
    // The words are in the window in front, where the press brought it.
    if (!root || root != ::GetAncestor(::GetForegroundWindow(), GA_ROOT))
        return;
    // Run with higher rights than this plugin: nothing it sends arrives there
    // (#588), so no button could do anything with the words.
    if (aboveInFront())
        return;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(root, &pid);
    if (pid == 0 || pid == ::GetCurrentProcessId() || pid == m_ownProcess)
        return;
    const std::wstring program = programOfWindow(root);
    if ((!s->settings.excluded.empty() && listed(s->settings.excluded, program)) || (!s->settings.fullScreen && fullScreen(root))
        || nothingSelected(under))
        return;
    std::vector<Rule> rules = barButtons(s->settings.rules);
    std::vector<BarButton> buttons;
    buttons.reserve(rules.size());
    for (const Rule& rule : rules)
        buttons.push_back(barButton(rule, s->look.chinese));
    Target target;
    target.under = under;
    target.root = root;
    target.at = to;
    target.context.program = program;
    target.context.selection = true;
    m_cards.bar(from, to, std::move(buttons), [this, rules = std::move(rules), target](int chosen) {
        if (chosen >= 0 && chosen < static_cast<int>(rules.size()))
            perform(rules[static_cast<std::size_t>(chosen)], target); // its words are read now, not before
    });
    m_barRoot = root;
    m_barShown = m_cards.barShown();
    if (m_barShown)
        ::SetTimer(m_window, kBarWatchTimer, kBarWatchMs, nullptr);
}

// The pointer moved with no button held for a gesture: into a corner, along
// an edge? Only the sides that end the desktop count (no screen beyond).
void Engine::watchScreen(POINT pt)
{
    const std::shared_ptr<const Shared> s = shared();
    if (!s->corners && !s->edges && !s->edgeWheel)
        return;
    if (m_paused || anyButtonDown()) {
        m_cornerWatch.reset();
        m_rubWatch.reset();
        touchEdge(-1, pt);
        return;
    }
    const std::optional<Screen> found = screenAt(pt);
    if (!found)
        return;
    const Screen& screen = *found;
    if (s->edgeWheel) {
        // Pushed against a side where the wheel does something: marked while it is.
        int edge = edgeTouched(pt.x, pt.y, screen);
        if (edge >= 0 && !s->edgeWheelOn[static_cast<std::size_t>(edge) * 2] && !s->edgeWheelOn[static_cast<std::size_t>(edge) * 2 + 1])
            edge = -1;
        // Whether it may act there (a game in full screen, a program left alone) is asked as it comes to the side, not at every move along it.
        if (edge >= 0 && edge != m_touched && !frontEligible(nullptr))
            edge = -1;
        touchEdge(edge, pt);
    } else {
        touchEdge(-1, pt);
    }
    const auto now = static_cast<std::int64_t>(::GetTickCount64());
    if (s->corners && m_cornerWatch.move(pt.x, pt.y, screen, now)) {
        if (m_dwellTimer)
            ::KillTimer(nullptr, m_dwellTimer);
        m_dwellTimer = ::SetTimer(nullptr, 0, static_cast<UINT>(clampCornerDwell(s->settings.cornerDwellMs) + 20), nullptr);
    }
    if (s->edges) {
        const std::string_view edge = m_rubWatch.move(pt.x, pt.y, screen, now);
        if (!edge.empty() && frontEligible(nullptr)) {
            const auto index = std::ranges::find(kEdges, edge) - std::begin(kEdges);
            ::PostMessageW(m_window, kTrigger, packPoint(pt), static_cast<LPARAM>(4 + index));
        }
    }
}

// The screen `pt` is on, and which of its sides near `pt` end the desktop
// (no screen beyond them there); none when Windows does not tell.
std::optional<Screen> Engine::screenAt(POINT pt)
{
    if (const HMONITOR monitor = ::MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST); monitor != m_monitor) {
        MONITORINFO mi {sizeof mi};
        if (!::GetMonitorInfoW(monitor, &mi))
            return std::nullopt;
        m_monitor = monitor;
        m_monitorRect = {mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};
        m_monitorScale = scaleOf(monitor);
    }
    Screen screen;
    screen.bounds = m_monitorRect;
    screen.scale = m_monitorScale;
    const Rect& r = m_monitorRect;
    const int reach = static_cast<int>(std::lround(8 * m_monitorScale));
    const auto nothingAt = [](LONG x, LONG y) { return ::MonitorFromPoint({x, y}, MONITOR_DEFAULTTONULL) == nullptr; };
    if (pt.x - r.left < reach)
        screen.hardLeft = nothingAt(r.left - 1, pt.y);
    if (r.right - 1 - pt.x < reach)
        screen.hardRight = nothingAt(r.right, pt.y);
    if (pt.y - r.top < reach)
        screen.hardTop = nothingAt(pt.x, r.top - 1);
    if (r.bottom - 1 - pt.y < reach)
        screen.hardBottom = nothingAt(pt.x, r.bottom);
    return screen;
}

// The side the pointer is pushed against changed, or the pointer went along
// it: the window thread moves the mark (or takes it away).
void Engine::touchEdge(int edge, POINT pt)
{
    if (edge == m_touched) {
        const int moved = edge < 2 ? std::abs(pt.x - m_touchedAt.x) : std::abs(pt.y - m_touchedAt.y);
        if (edge < 0 || moved < static_cast<int>(std::lround(4 * m_monitorScale)))
            return;
    }
    m_touched = edge;
    m_touchedAt = pt;
    ::PostMessageW(m_window, kEdgeMark, packPoint(pt), static_cast<LPARAM>(edge + 1));
}

// The wheel turned with no button held: at a side of the screen where it
// does something (GitHub #570), each notch does that and the wheel is kept
// from the window under the pointer. With Ctrl, Alt, Shift or Win held it is
// the program's (zooming, scrolling sideways).
bool Engine::edgeWheeled(const Shared& s, POINT pt, int delta)
{
    if (delta == 0 || m_paused || anyButtonDown() || heldModifiers() != 0 || winDown())
        return false;
    if (m_pointerAway)
        pt = unpackPoint(m_handAt); // whereBegun has it elsewhere for a moment: the hand is still there
    const std::optional<Screen> screen = screenAt(pt);
    const int edge = screen ? edgeTouched(pt.x, pt.y, *screen) : -1;
    const bool up = delta > 0;
    if (edge < 0 || !s.edgeWheelOn[static_cast<std::size_t>(edge) * 2 + (up ? 0 : 1)] || !frontEligible(nullptr)) {
        m_edgeNotches.reset();
        return false;
    }
    const int notches = std::abs(m_edgeNotches.add(delta, edge));
    for (int i = 0; i < notches; ++i)
        ::PostMessageW(m_window, kTrigger, packPoint(pt), static_cast<LPARAM>(8 + edge * 2 + (up ? 0 : 1)));
    return true;
}

void Engine::onDwellTimer()
{
    if (m_dwellTimer)
        ::KillTimer(nullptr, std::exchange(m_dwellTimer, 0));
    const std::string_view corner = m_cornerWatch.due(static_cast<std::int64_t>(::GetTickCount64()),
        clampCornerDwell(shared()->settings.cornerDwellMs));
    if (corner.empty() || m_session.state() != GestureSession::State::Idle || !frontEligible(nullptr))
        return;
    POINT at {};
    ::GetCursorPos(&at);
    const auto index = std::ranges::find(kCorners, corner) - std::begin(kCorners);
    ::PostMessageW(m_window, kTrigger, packPoint(at), static_cast<LPARAM>(index));
}

// ---- the window thread ----

void Engine::windowThread(std::promise<bool>* ready)
{
    ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&m_gdiplus, &input, nullptr);
    WNDCLASSEXW wc {sizeof wc};
    wc.lpfnWndProc = &Engine::windowProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"WinShun.Gestures.Trail";
    ::RegisterClassExW(&wc);
    m_window = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, this);
    if (m_window && m_cards.create()) {
        m_cards.setLook(shared()->look);
        m_cards.onBarClosed([this] {
            m_barShown = false;
            ::KillTimer(m_window, kBarWatchTimer);
        });
    }
    ready->set_value(m_window != nullptr);
    if (m_window) {
        registerShortcuts(); // the rules configured before the start
        MSG msg;
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
            ::DispatchMessageW(&msg);
    }
    m_cards.destroy();
    m_edgeMark.destroy();
    m_black.close();
    if (m_memory)
        ::DeleteDC(m_memory);
    if (m_bitmap)
        ::DeleteObject(m_bitmap);
    m_memory = nullptr;
    m_bitmap = nullptr;
    Gdiplus::GdiplusShutdown(m_gdiplus);
}

LRESULT CALLBACK Engine::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
        ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
    auto* self = reinterpret_cast<Engine*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->onWindowMessage(window, message, wParam, lParam) : ::DefWindowProcW(window, message, wParam, lParam);
}

LRESULT Engine::onWindowMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case kStart: {
        std::unique_ptr<StartPayload> payload(reinterpret_cast<StartPayload*>(lParam));
        if (payload)
            began(payload->down, payload->under, payload->button, payload->modifiers);
        return 0;
    }
    case kMove: {
        std::unique_ptr<Drawn> drawn(reinterpret_cast<Drawn*>(lParam));
        const POINT pt = unpackPoint(wParam);
        if (m_points.empty() || m_points.back().x != pt.x || m_points.back().y != pt.y)
            m_points.push_back(pt);
        m_gesture = drawn ? std::move(drawn->gesture) : std::string();
        m_loose = drawn ? std::move(drawn->loose) : std::string();
        m_shape = drawn ? std::move(drawn->shape) : std::string();
        if (!shared()->settings.trail && !shared()->settings.hints)
            return 0;
        m_dirty = true;
        if (!m_timer) {
            render(); // the first frame at once, then at most one a frame
            m_timer = ::SetTimer(window, kFrameTimer, 15, nullptr) != 0;
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == kFrameTimer) {
            if (m_dirty) {
                render();
            } else {
                ::KillTimer(window, kFrameTimer);
                m_timer = false;
            }
        } else if (wParam == kPendingTimer) {
            // The selection did not come in time: as if there were none.
            ::KillTimer(window, kPendingTimer);
            if (m_pending) {
                m_selectionKnown = true;
                finish(taken(m_pendingGesture, m_pendingLoose, m_pendingShape), m_pendingEnd);
            }
        } else if (wParam == kScreenOffTimer) {
            ::KillTimer(window, kScreenOffTimer);
            screenOff();
        } else if (wParam == kShortcutTimer) {
            shortcutLetGo();
        } else if (wParam == kHeldKeysTimer) {
            heldKeysLetGo();
        } else if (wParam == kBarOfferTimer) {
            ::KillTimer(window, kBarOfferTimer);
            offerBar();
        } else if (wParam == kBarWatchTimer) {
            // Alt+Tab by the taskbar, a window that came up by itself: the words are gone from sight.
            if (::GetAncestor(::GetForegroundWindow(), GA_ROOT) != m_barRoot)
                m_cards.closeBar();
        }
        return 0;
    case kBarOffer: {
        const std::unique_ptr<SelectWatch::Span> span(reinterpret_cast<SelectWatch::Span*>(lParam));
        if (span) {
            m_span = *span;
            ::SetTimer(window, kBarOfferTimer, kBarOfferMs, nullptr);
        }
        return 0;
    }
    case kBarGone:
        m_cards.closeBar();
        return 0;
    case kEnd: {
        hideTrail();
        const std::unique_ptr<Drawn> drawn(reinterpret_cast<Drawn*>(lParam));
        const Drawn none;
        const Drawn& read = drawn ? *drawn : none;
        const POINT end = unpackPoint(wParam);
        if (m_selectionAsked && !m_selectionKnown) {
            m_pending = true;
            m_pendingGesture = read.gesture;
            m_pendingLoose = read.loose;
            m_pendingShape = read.shape;
            m_pendingEnd = end;
            ::SetTimer(window, kPendingTimer, kSelectionWaitMs, nullptr);
        } else {
            finish(taken(read.gesture, read.loose, read.shape), end);
        }
        return 0;
    }
    case kCancel:
        hideTrail();
        m_pending = false;
        return 0;
    case kSelected: {
        std::unique_ptr<Selected> selected(reinterpret_cast<Selected*>(lParam));
        if (static_cast<int>(wParam) != m_ask || m_selectionKnown)
            return 0; // an earlier gesture's
        m_selectionKnown = true;
        m_selectionUnread = !selected->readable && selected->text.empty();
        m_selection = std::move(selected->text);
        m_target.context.selection = !m_selection.empty();
        if (m_pending) {
            ::KillTimer(window, kPendingTimer);
            finish(taken(m_pendingGesture, m_pendingLoose, m_pendingShape), m_pendingEnd);
        } else if (m_drawing && shared()->settings.hints) {
            render(); // the hint may say something else now
        }
        return 0;
    }
    case kDragBegin: {
        std::unique_ptr<DragBeginPayload> payload(reinterpret_cast<DragBeginPayload*>(lParam));
        if (payload)
            dragBegan(payload->root, payload->down, payload->resize ? DragMode::Resize : DragMode::Move, payload->modifiers);
        return 0;
    }
    case kDragMove:
        m_dragPosted = false; // before reading: a later move posts again
        dragTo(unpackPoint(static_cast<WPARAM>(m_dragAt.load())));
        return 0;
    case kDragEnd:
        dragEnded(false);
        return 0;
    case kClick:
        replayButton(static_cast<MouseButton>(wParam), true);
        return 0;
    case kPressThrough:
        replayButton(static_cast<MouseButton>(wParam), false);
        return 0;
    case kWheeledUp:
    case kWheeledDown: {
        std::unique_ptr<WheelPayload> payload(reinterpret_cast<WheelPayload*>(lParam));
        if (payload)
            wheel(message == kWheeledUp, payload->at, payload->root, payload->button, payload->modifiers);
        return 0;
    }
    case kTrigger: {
        const auto index = static_cast<std::size_t>(lParam);
        if (index < 4)
            triggered(kCorners[index], unpackPoint(wParam));
        else if (index < 8)
            triggered(kEdges[index - 4], unpackPoint(wParam));
        else if (index < 16)
            triggered(kEdgeWheels[index - 8], unpackPoint(wParam));
        return 0;
    }
    case kEdgeMark:
        markEdge(static_cast<int>(lParam) - 1, unpackPoint(wParam));
        return 0;
    case kPressed:
        m_cards.pressedAt(unpackPoint(wParam));
        m_bubbleShown = m_cards.bubbleShown();
        return 0;
    case kRun: {
        std::unique_ptr<std::function<void()>> work(reinterpret_cast<std::function<void()>*>(lParam));
        (*work)();
        return 0;
    }
    case kLook:
        m_cards.setLook(shared()->look); // takes the bar away: its buttons may have changed too
        return 0;
    case kShortcuts:
        registerShortcuts();
        return 0;
    case kMask:
        if (heldModifiers() != 0)
            maskHeldKeys();
        return 0;
    case WM_HOTKEY:
        if (wParam == kEscapeHotkey || wParam == kEscapeWithKeysHotkey) {
            if (m_moving)
                dragEnded(true);
            else
                unregisterEscape();
            ::PostThreadMessageW(m_hookThreadId, kAbort, 0, 0);
        } else if (wParam >= 1 && wParam <= m_shortcuts.size()) {
            const std::string& on = m_shortcuts[wParam - 1];
            unsigned mods = 0;
            unsigned vk = 0;
            if (hotkeyOf(on, &mods, &vk) && shortcutNeedsMask(mods)) {
                // RegisterHotKey swallowed the main key, leaving the foreground window
                // with only the modifier press/release: masked while still held.
                const bool held = ((mods & MOD_ALT) && keyDown(VK_MENU)) || ((mods & MOD_WIN) && winDown())
                    || ((mods & MOD_SHIFT) && keyDown(VK_SHIFT));
                if (held)
                    maskHeldKeys();
            }
            m_shortcutHeld = on;
            m_shortcutAt = ::GetTickCount64();
            shortcutLetGo();
        }
        return 0;
    case WM_CLOSE:
        ::DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        unregisterEscape();
        for (std::size_t i = 0; i < m_shortcuts.size(); ++i)
            ::UnregisterHotKey(window, static_cast<int>(i + 1));
        m_shortcuts.clear();
        ::PostQuitMessage(0);
        return 0;
    default:
        return ::DefWindowProcW(window, message, wParam, lParam);
    }
}

// A gesture began at `down` over `under`: where it is, which program's, and
// (when a rule could care) the words selected there, asked for at once so
// the hint can say what will happen before the button is let go.
void Engine::began(POINT down, HWND under, MouseButton button, Modifiers modifiers)
{
    m_cards.closeBar(); // a gesture now
    const std::shared_ptr<const Shared> s = shared();
    m_target = {};
    m_target.under = under;
    m_target.root = under ? ::GetAncestor(under, GA_ROOT) : nullptr;
    m_target.at = down;
    m_target.from = down;
    m_target.context.program = programOfWindow(m_target.root);
    m_target.context.button = button;
    m_target.context.modifiers = modifiers;
    m_target.context.zone = zoneOfPoint(down);
    m_points.assign(1, down);
    m_gesture.clear();
    m_loose.clear();
    m_shape.clear();
    m_scale = scaleAt(down);
    m_drawing = true;
    m_pending = false;
    m_selection.clear();
    m_selectionUnread = false;
    ++m_ask;
    const auto wantsWords = [&] {
        if (selectionMatters(s->settings.rules, "", m_target.context.program, m_target.context.button, modifiers, s->settings.groups))
            return true;
        return std::ranges::any_of(s->settings.rules, [&](const Rule& r) {
            return needsWords(r.action) && (r.triggerButton() == MouseButton::Any || r.triggerButton() == m_target.context.button)
                && r.modifiers() == modifiers && ruleAppliesToProgram(r, m_target.context.program, s->settings.groups);
        });
    };
    m_selectionAsked = m_target.root && m_target.root == ::GetAncestor(::GetForegroundWindow(), GA_ROOT) && wantsWords();
    m_selectionKnown = !m_selectionAsked;
    if (m_selectionAsked) {
        const HWND window = m_window;
        const int ask = m_ask;
        m_reader.ask(m_target.root, [window, ask](Selected selected) {
            auto* carried = new Selected(std::move(selected));
            if (!::PostMessageW(window, kSelected, static_cast<WPARAM>(ask), reinterpret_cast<LPARAM>(carried)))
                delete carried;
        });
    }
    // Esc while drawing: nothing on release; with the keys it is drawn with still held, too.
    m_escape = ::RegisterHotKey(m_window, kEscapeHotkey, MOD_NOREPEAT, VK_ESCAPE) != 0;
    m_escapeWithKeys = modifiers != 0
        && ::RegisterHotKey(m_window, kEscapeWithKeysHotkey, MOD_NOREPEAT | hotkeyModifiers(modifiers), VK_ESCAPE) != 0;
}

void Engine::unregisterEscape()
{
    if (m_escape)
        ::UnregisterHotKey(m_window, kEscapeHotkey);
    if (m_escapeWithKeys)
        ::UnregisterHotKey(m_window, kEscapeWithKeysHotkey);
    m_escape = m_escapeWithKeys = false;
}

void Engine::hideTrail()
{
    unregisterEscape();
    m_drawing = false;
    if (m_timer) {
        ::KillTimer(m_window, kFrameTimer);
        m_timer = false;
    }
    m_dirty = false;
    m_points.clear();
    if (m_shown) {
        ::ShowWindow(m_window, SW_HIDE);
        m_shown = false;
    }
}

// What the hint says for the gesture so far: its arrows (or button combo),
// the corner it counts for, and what letting go now will do (with the words
// it will do it on).
std::string Engine::taken(const std::string& gesture, const std::string& loose, const std::string& shape) const
{
    const std::shared_ptr<const Shared> s = shared();
    std::string read = settled(s->settings.rules, gesture, loose, m_target.context, shape, s->settings.groups);
    if (m_selectionUnread && !match(s->settings.rules, read, m_target.context, s->settings.groups)) {
        // Only a rule for words selected may mean it (ruleFor).
        Context withWords = m_target.context;
        withWords.selection = true;
        std::string other = settled(s->settings.rules, gesture, loose, withWords, shape, s->settings.groups);
        if (match(s->settings.rules, other, withWords, s->settings.groups))
            return other;
    }
    return read;
}

const Rule* Engine::ruleFor(const Shared& s, const std::string& gesture, bool* forWords) const
{
    if (forWords)
        *forWords = false;
    const Rule* rule = match(s.settings.rules, gesture, m_target.context, s.settings.groups);
    if (!m_selectionUnread || (rule && rule->action.kind != Action::Kind::Nothing))
        return rule;
    Context withWords = m_target.context;
    withWords.selection = true;
    const Rule* other = match(s.settings.rules, gesture, withWords, s.settings.groups);
    if (!other || !other->selection || other->action.kind == Action::Kind::Nothing)
        return rule;
    if (forWords)
        *forWords = true;
    return other;
}

Engine::Hint Engine::hintFor(const std::string& gesture) const
{
    const std::shared_ptr<const Shared> s = shared();
    const bool zh = s->look.chinese;
    Hint hint;
    const Modifiers held = m_target.context.modifiers; // drawn with these keys: said first ("Shift ↓→")
    if (tooLongGesture(gesture)) {
        hint.arrows = fromUtf8(arrows(gesture.substr(0, kMaxDirections)));
        if (held != 0)
            hint.arrows = modifiersTitle(held) + L' ' + hint.arrows;
        hint.action = zh ? L"太长了，松开不做什么" : L"Too long: nothing on release";
        return hint;
    }
    const Rule* rule = ruleFor(*s, gesture);
    const auto parsed = parseGestureTrigger(gesture);
    if (parsed && parsed->stroke.empty() && (parsed->chord != MouseButton::Any || !parsed->chordKey.empty())) {
        const MouseButton active = m_target.context.button != MouseButton::Any ? m_target.context.button : parsed->trigger;
        hint.arrows = gestureBadge(formatGestureTrigger(active, "", parsed->chord, held, parsed->chordKey), zh);
    } else if (rule && rule->triggerButton() != MouseButton::Any) {
        hint.arrows = gestureBadge(rule->on, zh);
    } else if (parsed) {
        hint.arrows = gestureBadge(formatGestureTrigger(parsed->trigger, parsed->stroke, parsed->chord, parsed->modifiers | held, parsed->chordKey), zh);
    } else {
        hint.arrows = gestureBadge(gesture, zh);
    }
    if (!rule) {
        hint.action = zh ? L"没有设置" : L"Not set";
        return hint;
    }
    if (rule->where != Zone::Anywhere)
        hint.zone = zoneTitle(rule->where, zh);
    const Action& a = rule->action;
    if (a.kind == Action::Kind::Nothing) {
        hint.action = zh ? L"不做什么" : L"Does nothing";
        return hint;
    }
    hint.action = ruleTitle(*rule, zh); // its name, when it was given one (GitHub #472)
    const bool copies = a.kind == Action::Kind::Builtin && (a.builtin == Builtin::Copy || a.builtin == Builtin::Cut);
    if (!m_selection.empty() && (needsWords(a) || copies))
        hint.words = L"「" + snippet(m_selection) + L"」";
    hint.known = a.kind != Action::Kind::Invalid;
    return hint;
}

namespace {

void roundedRect(Gdiplus::GraphicsPath& path, Gdiplus::RectF r, Gdiplus::REAL radius)
{
    radius = std::min({radius, r.Width / 2, r.Height / 2});
    if (radius <= 0.5f) {
        path.AddRectangle(r);
        return;
    }
    const Gdiplus::REAL d = 2 * radius;
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    path.CloseFigure();
}

Gdiplus::REAL widthOf(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font)
{
    if (text.empty())
        return 0;
    Gdiplus::StringFormat format(Gdiplus::StringFormat::GenericTypographic());
    format.SetFormatFlags(format.GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
    Gdiplus::RectF box;
    g.MeasureString(text.c_str(), static_cast<INT>(text.size()), &font, Gdiplus::PointF(0, 0), &format, &box);
    return box.Width;
}

} // namespace

// The trail and, once it has a direction (or a button chord), the hint: the
// arrows/buttons and what they do. Each has its switch (the trail, the words: #747);
// the window covers only what is drawn, not the screen.
void Engine::render()
{
    m_dirty = false;
    if (m_points.empty() || (m_points.size() < 2 && m_gesture.empty()))
        return;
    const std::shared_ptr<const Shared> s = shared();
    const Look& look = s->look;
    const float pen = static_cast<float>(4 * m_scale);
    const bool trailed = s->settings.trail && m_points.size() >= 2;

    // The trail's room; with it off the hint's alone, by the last point.
    RECT box {m_points.back().x, m_points.back().y, m_points.back().x, m_points.back().y};
    for (std::size_t i = s->settings.trail ? 0 : m_points.size() - 1; i < m_points.size(); ++i) {
        const POINT& p = m_points[i];
        box.left = std::min(box.left, p.x);
        box.top = std::min(box.top, p.y);
        box.right = std::max(box.right, p.x);
        box.bottom = std::max(box.bottom, p.y);
    }
    const int margin = static_cast<int>(std::ceil(pen)) + 2;
    ::InflateRect(&box, margin, margin);

    // The hint: a card by the pointer (the background colour, a 1 px edge, a
    // soft shadow) holding the arrows on a chip (the accent when letting go
    // does something, grey when not), then the corner in the caption colour,
    // what it does in the text colour and the words in the caption colour.
    // A slant alone, or a V of two, reads as no direction (it favours neither axis): what it is taken as says whether
    // there is a hint.
    std::string read = s->settings.hints ? taken(m_gesture, m_loose, m_shape) : std::string();
    if (read.empty() && s->settings.hints)
        read = m_shape; // one not set is said too ("↗ 没有设置"): with no word of it, slants looked unsupported
    const bool hinted = !read.empty();
    if (!trailed && !hinted) { // nothing to draw now (the words off and no line yet, or no hint yet): what was drawn goes
        if (m_shown) {
            ::ShowWindow(m_window, SW_HIDE);
            m_shown = false;
        }
        return;
    }
    const Hint hint = hinted ? hintFor(read) : Hint {};
    const auto px = [this](double logical) { return static_cast<Gdiplus::REAL>(std::round(logical * m_scale)); };
    Gdiplus::FontFamily textFamily(look.chinese ? L"Microsoft YaHei UI" : L"Segoe UI");
    Gdiplus::FontFamily arrowFamily(L"Segoe UI Symbol");
    Gdiplus::Font textFont(&textFamily, px(13), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font strongFont(&textFamily, px(13), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font arrowFont(arrowFamily.IsAvailable() ? &arrowFamily : &textFamily, px(14), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    const Gdiplus::Font& chipFont = isPureArrows(hint.arrows) ? arrowFont : strongFont;
    const Gdiplus::REAL height = px(32);
    const Gdiplus::REAL inset = px(4);
    const Gdiplus::REAL gap = px(8);
    const Gdiplus::REAL shadow = px(8); // room for the shadow all round
    Gdiplus::REAL arrowsWidth = 0;
    Gdiplus::REAL zoneWidth = 0;
    Gdiplus::REAL actionWidth = 0;
    Gdiplus::REAL wordsWidth = 0;
    RECT label {};
    if (hinted) {
        Gdiplus::Bitmap probe(1, 1, PixelFormat32bppPARGB);
        Gdiplus::Graphics measure(&probe);
        measure.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        arrowsWidth = widthOf(measure, hint.arrows, chipFont);
        zoneWidth = widthOf(measure, hint.zone, textFont);
        actionWidth = widthOf(measure, hint.action, hint.known ? strongFont : textFont);
        wordsWidth = widthOf(measure, hint.words, textFont);
        const Gdiplus::REAL chip = std::max(arrowsWidth + 2 * px(8), height - 2 * inset);
        Gdiplus::REAL width = inset + chip + gap + actionWidth + px(12);
        if (zoneWidth > 0)
            width += zoneWidth + px(6);
        if (wordsWidth > 0)
            width += wordsWidth + px(2);
        const POINT last = m_points.back();
        const int offset = static_cast<int>(px(18));
        label.left = last.x + offset;
        label.top = last.y + offset;
        label.right = label.left + static_cast<int>(std::ceil(width));
        label.bottom = label.top + static_cast<int>(height);
        // On the screen the pointer is on: to the other side near an edge.
        MONITORINFO mi {sizeof mi};
        if (::GetMonitorInfoW(::MonitorFromPoint(last, MONITOR_DEFAULTTONEAREST), &mi)) {
            if (label.right > mi.rcWork.right)
                ::OffsetRect(&label, -(label.right - label.left) - 2 * offset, 0);
            if (label.bottom > mi.rcWork.bottom)
                ::OffsetRect(&label, 0, -(label.bottom - label.top) - 2 * offset);
        }
        RECT withShadow = label;
        ::InflateRect(&withShadow, static_cast<int>(shadow), static_cast<int>(shadow));
        ::UnionRect(&box, &box, &withShadow);
    }

    const SIZE size {box.right - box.left, box.bottom - box.top};
    if (size.cx <= 0 || size.cy <= 0 || size.cx > 16384 || size.cy > 16384)
        return;
    const HDC screen = ::GetDC(nullptr);
    if (!m_memory)
        m_memory = ::CreateCompatibleDC(screen);
    if (size.cx > m_capacity.cx || size.cy > m_capacity.cy) {
        const SIZE grown {std::max(size.cx, m_capacity.cx), std::max(size.cy, m_capacity.cy)};
        BITMAPINFO bi {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = grown.cx;
        bi.bmiHeader.biHeight = -grown.cy;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        const HBITMAP bitmap = ::CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap) {
            ::ReleaseDC(nullptr, screen);
            return;
        }
        ::SelectObject(m_memory, bitmap);
        if (m_bitmap)
            ::DeleteObject(m_bitmap);
        m_bitmap = bitmap;
        m_bits = bits;
        m_capacity = grown;
    }
    {
        const INT stride = m_capacity.cx * 4;
        Gdiplus::Bitmap canvas(size.cx, size.cy, stride, PixelFormat32bppPARGB, static_cast<BYTE*>(m_bits));
        Gdiplus::Graphics g(&canvas);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        if (trailed) {
            std::vector<Gdiplus::PointF> points;
            points.reserve(m_points.size());
            for (const POINT& p : m_points)
                points.emplace_back(static_cast<Gdiplus::REAL>(p.x - box.left), static_cast<Gdiplus::REAL>(p.y - box.top));
            Gdiplus::Pen line(color((look.accent & 0x00ffffff) | 0xe0000000), pen);
            line.SetLineJoin(Gdiplus::LineJoinRound);
            line.SetStartCap(Gdiplus::LineCapRound);
            line.SetEndCap(Gdiplus::LineCapRound);
            g.DrawLines(&line, points.data(), static_cast<INT>(points.size()));
        }
        if (hinted) {
            const Gdiplus::RectF card(static_cast<Gdiplus::REAL>(label.left - box.left), static_cast<Gdiplus::REAL>(label.top - box.top),
                static_cast<Gdiplus::REAL>(label.right - label.left), static_cast<Gdiplus::REAL>(label.bottom - label.top));
            // A pill when the corners are round, the controls' corner when not.
            const Gdiplus::REAL radius = look.rounded ? card.Height / 2 : px(look.controlRadius);
            const Gdiplus::REAL chipRadius = look.rounded ? (card.Height - 2 * inset) / 2 : std::max<Gdiplus::REAL>(0, px(look.controlRadius) - inset / 2);
            // The shadow: rings of a little black, wider and fainter, a
            // touch below the card (cheap enough for every frame).
            const int rings = 6;
            const int darkness = look.dark ? 26 : 9;
            for (int i = rings; i >= 1; --i) {
                const Gdiplus::REAL grow = shadow * i / rings;
                Gdiplus::RectF ring = card;
                ring.Inflate(grow * 0.75f, grow * 0.75f);
                ring.Offset(0, px(2));
                Gdiplus::GraphicsPath p;
                roundedRect(p, ring, radius + grow * 0.75f);
                Gdiplus::SolidBrush b(Gdiplus::Color(static_cast<BYTE>(darkness * (rings - i + 1) / rings), 0, 0, 0));
                g.FillPath(&b, &p);
            }
            Gdiplus::GraphicsPath outline;
            roundedRect(outline, card, radius);
            Gdiplus::SolidBrush surface(color(look.background));
            g.FillPath(&surface, &outline);
            Gdiplus::Pen edge(color(look.edge), 1.0f);
            Gdiplus::RectF edgeRect = card;
            edgeRect.Inflate(-0.5f, -0.5f);
            Gdiplus::GraphicsPath edgePath;
            roundedRect(edgePath, edgeRect, radius - 0.5f);
            g.DrawPath(&edge, &edgePath);

            const Gdiplus::REAL chipWidth = std::max(arrowsWidth + 2 * px(8), card.Height - 2 * inset);
            const Gdiplus::RectF chip(card.X + inset, card.Y + inset, chipWidth, card.Height - 2 * inset);
            Gdiplus::GraphicsPath chipPath;
            roundedRect(chipPath, chip, chipRadius);
            Gdiplus::SolidBrush chipFill(color(hint.known ? look.accentFill : look.muted));
            g.FillPath(&chipFill, &chipPath);

            g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
            Gdiplus::StringFormat centered(Gdiplus::StringFormat::GenericTypographic());
            centered.SetAlignment(Gdiplus::StringAlignmentCenter);
            centered.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::StringFormat oneLine(Gdiplus::StringFormat::GenericTypographic());
            oneLine.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            oneLine.SetFormatFlags(oneLine.GetFormatFlags() | Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
            Gdiplus::SolidBrush onChip(color(look.onAccent));
            g.DrawString(hint.arrows.c_str(), static_cast<INT>(hint.arrows.size()), &chipFont, chip, &centered, &onChip);
            Gdiplus::SolidBrush ink(color(look.text));
            Gdiplus::SolidBrush caption(color(look.subtext));
            Gdiplus::REAL x = chip.X + chip.Width + gap;
            const auto draw = [&](const std::wstring& text, const Gdiplus::Font& font, const Gdiplus::Brush& brush, Gdiplus::REAL width, Gdiplus::REAL after) {
                if (text.empty())
                    return;
                g.DrawString(text.c_str(), static_cast<INT>(text.size()), &font, Gdiplus::RectF(x, card.Y, width + px(4), card.Height), &oneLine, &brush);
                x += width + after;
            };
            draw(hint.zone, textFont, caption, zoneWidth, px(6));
            draw(hint.action, hint.known ? strongFont : textFont, hint.known ? static_cast<const Gdiplus::Brush&>(ink) : caption, actionWidth, px(2));
            draw(hint.words, textFont, caption, wordsWidth, 0);
        }
    }
    POINT origin {box.left, box.top};
    POINT source {0, 0};
    BLENDFUNCTION blend {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    SIZE shown = size;
    ::UpdateLayeredWindow(m_window, screen, &origin, &shown, m_memory, &source, 0, &blend, ULW_ALPHA);
    ::ReleaseDC(nullptr, screen);
    if (!m_shown) {
        ::SetWindowPos(m_window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        m_shown = true;
    }
}

// The window the pointer moves or resizes from here on. A maximized window is
// restored first for Move; Esc cancels either mode and puts the window back.
void Engine::dragBegan(HWND root, POINT down, DragMode mode, Modifiers modifiers)
{
    dragEnded(false);
    RECT box {};
    if (!::IsWindow(root) || !::GetWindowRect(root, &box))
        return;
    const bool maximized = ::IsZoomed(root);
    if (mode == DragMode::Resize && (maximized || ::IsIconic(root)))
        return;
    m_moveOrigin = {box.left, box.top, box.right, box.bottom};
    m_moveWasMaximized = maximized;
    if (mode == DragMode::Move) {
        SIZE size {box.right - box.left, box.bottom - box.top};
        if (maximized) {
            WINDOWPLACEMENT placement {sizeof placement};
            if (!::GetWindowPlacement(root, &placement))
                return;
            const RECT& normal = placement.rcNormalPosition;
            size = {normal.right - normal.left, normal.bottom - normal.top};
        }
        m_grab = grabAt(down.x, down.y, m_moveOrigin, size.cx, size.cy);
    } else {
        m_resizeGrab = ResizeGrab {m_moveOrigin, down.x, down.y, resizeEdgesAt(down.x, down.y, m_moveOrigin)};
        MINMAXINFO mmi {};
        mmi.ptMinTrackSize.x = ::GetSystemMetrics(SM_CXMINTRACK);
        mmi.ptMinTrackSize.y = ::GetSystemMetrics(SM_CYMINTRACK);
        mmi.ptMaxTrackSize.x = ::GetSystemMetrics(SM_CXMAXTRACK);
        mmi.ptMaxTrackSize.y = ::GetSystemMetrics(SM_CYMAXTRACK);
        DWORD_PTR unused = 0;
        ::SendMessageTimeoutW(root, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&mmi), SMTO_ABORTIFHUNG | SMTO_NORMAL, 50, &unused);
        m_resizeLimits.minWidth = mmi.ptMinTrackSize.x > 0 ? mmi.ptMinTrackSize.x : 120;
        m_resizeLimits.minHeight = mmi.ptMinTrackSize.y > 0 ? mmi.ptMinTrackSize.y : 80;
        m_resizeLimits.maxWidth = mmi.ptMaxTrackSize.x > 0 ? mmi.ptMaxTrackSize.x : 0;
        m_resizeLimits.maxHeight = mmi.ptMaxTrackSize.y > 0 ? mmi.ptMaxTrackSize.y : 0;
    }
    m_moving = root;
    m_movingMode = mode;
    m_escape = ::RegisterHotKey(m_window, kEscapeHotkey, MOD_NOREPEAT, VK_ESCAPE) != 0;
    m_escapeWithKeys = modifiers != 0
        && ::RegisterHotKey(m_window, kEscapeWithKeysHotkey, MOD_NOREPEAT | hotkeyModifiers(modifiers), VK_ESCAPE) != 0;
    // Brought up as a drag by the title or border brings it, where it takes focus at all.
    if (!(::GetWindowLongPtrW(root, GWL_EXSTYLE) & WS_EX_NOACTIVATE))
        bringToFront(root);
    if (mode == DragMode::Move && maximized)
        ::ShowWindowAsync(root, SW_RESTORE);
}

void Engine::dragTo(POINT at)
{
    RECT box {};
    if (!m_moving || !::GetWindowRect(m_moving, &box))
        return;
    if (m_movingMode == DragMode::Resize) {
        const Rect to = resizedTo(m_resizeGrab, at.x, at.y, m_resizeLimits);
        ::SetWindowPos(m_moving, nullptr, to.left, to.top, to.right - to.left, to.bottom - to.top,
            SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        return;
    }
    // Still maximized: its restore is on the way, and its size is the one to come.
    const bool restoring = ::IsZoomed(m_moving);
    const Rect to = draggedTo(m_grab, at.x, at.y, restoring ? m_grab.width : box.right - box.left,
        restoring ? m_grab.height : box.bottom - box.top);
    ::SetWindowPos(m_moving, nullptr, to.left, to.top, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

void Engine::dragEnded(bool restore)
{
    const HWND window = std::exchange(m_moving, nullptr);
    const DragMode mode = std::exchange(m_movingMode, DragMode::None);
    if (window)
        unregisterEscape();
    if (!restore || !window || !::IsWindow(window))
        return;
    if (mode == DragMode::Move && m_moveWasMaximized) {
        ::ShowWindowAsync(window, SW_MAXIMIZE);
        return;
    }
    ::SetWindowPos(window, nullptr, m_moveOrigin.left, m_moveOrigin.top,
        m_moveOrigin.right - m_moveOrigin.left, m_moveOrigin.bottom - m_moveOrigin.top,
        SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

// A button pressed and let go as a hand does it, the release a moment after
// the press (kClickHoldMs); `up` 0 for the press alone. Both at the same
// instant, the desktop and the taskbar of Windows 11 26H2 opened no menu for
// a right click, while programs' own menus came (GitHub #588). Waited for on
// the window thread; the mouse hook has its own.
void Engine::sendButton(DWORD down, DWORD up, DWORD data, bool replayed)
{
    const auto send = [&](DWORD flag) -> UINT {
        if (!flag)
            return 0;
        INPUT in {};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = flag;
        in.mi.mouseData = data;
        in.mi.dwExtraInfo = kOwnInput;
        return ::SendInput(1, &in, sizeof in);
    };
    ::SetLastError(0);
    const UINT sentDown = send(down);
    const DWORD downError = ::GetLastError();
    if (down && up)
        ::Sleep(kClickHoldMs);
    const UINT sentUp = send(up);
    if (replayed && down == MOUSEEVENTF_RIGHTDOWN && up)
        noteReplay(sentDown, sentUp, sentDown ? 0 : downError);
}

void Engine::sendWheel(int notches)
{
    for (int i = 0; i < std::abs(notches); ++i) {
        INPUT in {};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        in.mi.mouseData = static_cast<DWORD>(notches > 0 ? WHEEL_DELTA : -WHEEL_DELTA);
        in.mi.dwExtraInfo = kOwnInput;
        ::SendInput(1, &in, sizeof in);
    }
}

// A mouse action is for what the gesture was drawn from (GitHub #721): the
// pointer goes back there, the buttons or the wheel are sent as a hand's, and
// it returns to where the hand left it once the click has been taken.
void Engine::whereBegun(const Target& target, const std::function<void()>& act)
{
    const POINT to = target.from.value_or(target.at);
    POINT was {};
    const bool away = ::GetCursorPos(&was) && (was.x != to.x || was.y != to.y);
    if (away)
        m_handAt = static_cast<std::uint64_t>(packPoint(was));
    m_pointerAway = away;
    const bool moved = away && ::SetCursorPos(to.x, to.y);
    if (moved)
        ::Sleep(kPointerThereMs);
    act();
    if (moved) {
        ::Sleep(kClickHoldMs);
        ::SetCursorPos(was.x, was.y);
    }
    m_pointerAway = false;
}

// The press held back, sent again: with its release (a click), or alone
// (the hand still holds the button and lets it go itself).
void Engine::replayButton(MouseButton button, bool click)
{
    switch (button) {
    case MouseButton::Left:
        sendButton(MOUSEEVENTF_LEFTDOWN, click ? MOUSEEVENTF_LEFTUP : 0, 0);
        break;
    case MouseButton::Right:
        sendButton(MOUSEEVENTF_RIGHTDOWN, click ? MOUSEEVENTF_RIGHTUP : 0, 0, true);
        break;
    case MouseButton::Middle:
        sendButton(MOUSEEVENTF_MIDDLEDOWN, click ? MOUSEEVENTF_MIDDLEUP : 0, 0);
        break;
    case MouseButton::X1:
        sendButton(MOUSEEVENTF_XDOWN, click ? MOUSEEVENTF_XUP : 0, XBUTTON1);
        break;
    case MouseButton::X2:
        sendButton(MOUSEEVENTF_XDOWN, click ? MOUSEEVENTF_XUP : 0, XBUTTON2);
        break;
    default:
        break;
    }
}

// A shortcut pressed as a hand would (pressesOf): with Ctrl, Alt, Shift or
// Win, all down, let go a moment later (kKeysHoldMs). Sent in one go, they
// were all up again before the program read the key, and one that asks
// GetAsyncKeyState whether Ctrl is held (WPS's spreadsheet) saw the key alone:
// Ctrl+Up moved one cell (GitHub #472). Waited for on the engine's window
// thread; the mouse hook has its own.
void Engine::sendKeys(const std::vector<std::uint16_t>& keys)
{
    const auto send = [](const std::vector<KeyStroke>& strokes) {
        std::vector<INPUT> in;
        in.reserve(strokes.size());
        for (const KeyStroke& k : strokes) {
            INPUT i {};
            i.type = INPUT_KEYBOARD;
            i.ki.wVk = k.vk;
            i.ki.wScan = static_cast<WORD>(::MapVirtualKeyW(k.vk, MAPVK_VK_TO_VSC));
            i.ki.dwFlags = (k.up ? KEYEVENTF_KEYUP : 0) | (extendedKey(k.vk) ? KEYEVENTF_EXTENDEDKEY : 0);
            i.ki.dwExtraInfo = kOwnInput;
            in.push_back(i);
        }
        if (!in.empty())
            ::SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
    };
    const KeyPresses presses = pressesOf(keys);
    send(presses.first);
    if (presses.held) {
        ::Sleep(kKeysHoldMs);
        send(presses.then);
    }
}

// Words typed where the caret is, character by character as an input
// method would (a line break as Enter).
void Engine::typeText(const std::wstring& words)
{
    std::vector<INPUT> in;
    const auto add = [&](WORD vk, WORD scan, DWORD flags) {
        INPUT i {};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = vk;
        i.ki.wScan = scan;
        i.ki.dwFlags = flags;
        i.ki.dwExtraInfo = kOwnInput;
        in.push_back(i);
    };
    for (const wchar_t c : words) {
        if (c == L'\r')
            continue;
        if (c == L'\n' || c == L'\t') {
            const WORD vk = c == L'\n' ? VK_RETURN : VK_TAB;
            const WORD scan = static_cast<WORD>(::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
            add(vk, scan, 0);
            add(vk, scan, KEYEVENTF_KEYUP);
            continue;
        }
        add(0, c, KEYEVENTF_UNICODE);
        add(0, c, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP);
    }
    if (!in.empty())
        ::SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
}

// A mouse hook may have consumed the gesture without making us the
// recipient of the last input. As in win::bringToFront, try an empty input
// only when refused. For an Open action it is the host that calls the shell.
bool allowForeground(DWORD process)
{
    if (::AllowSetForegroundWindow(process))
        return true;
    INPUT nothing {};
    nothing.type = INPUT_MOUSE;
    nothing.mi.dwExtraInfo = kOwnInput;
    return ::SendInput(1, &nothing, sizeof nothing) == 1 && ::AllowSetForegroundWindow(process);
}

bool Engine::bringToFront(HWND root)
{
    if (::GetForegroundWindow() == root)
        return true;
    allowForeground(::GetCurrentProcessId());
    if (::IsIconic(root))
        ::ShowWindow(root, SW_RESTORE);
    ::SetForegroundWindow(root);
    for (int i = 0; i < 10 && ::GetForegroundWindow() != root; ++i)
        ::Sleep(5);
    return ::GetForegroundWindow() == root;
}

void Engine::keysTo(HWND root, const std::vector<std::uint16_t>& keys)
{
    if (!root || !bringToFront(root)) {
        const auto describe = [](HWND w) {
            std::string c;
            for (const wchar_t ch : w ? className(w) : std::wstring(L"none"))
                c += ch < 0x80 ? static_cast<char>(ch) : '?';
            return c;
        };
        m_options.log("keys: " + describe(root) + " would not come to the front over " + describe(::GetForegroundWindow()));
        return;
    }
    sendKeys(keys);
}

void Engine::post(std::function<void()> work)
{
    auto* carried = new std::function<void()>(std::move(work));
    if (!m_window || !::PostMessageW(m_window, kRun, 0, reinterpret_cast<LPARAM>(carried)))
        delete carried;
}

namespace {

// Where a trigger is, for the note about it: a corner's diagonal, an edge's
// side (the wheel: up or down), else the pointer.
NoteIcon triggerIcon(std::string_view on)
{
    if (on == "corner:tl")
        return NoteIcon::UpLeft;
    if (on == "corner:tr")
        return NoteIcon::UpRight;
    if (on == "corner:bl")
        return NoteIcon::DownLeft;
    if (on == "corner:br")
        return NoteIcon::DownRight;
    if (const auto w = parseWheelTrigger(on))
        return w->up ? NoteIcon::Up : NoteIcon::Down;
    if (on == "edge:top")
        return NoteIcon::Up;
    if (on == "edge:bottom")
        return NoteIcon::Down;
    if (on == "edge:left")
        return NoteIcon::Left;
    if (on == "edge:right")
        return NoteIcon::Right;
    return NoteIcon::Cursor;
}

} // namespace

// `lead` (a trigger and " · ") is said quietly before `text`.
void Engine::note(POINT at, NoteIcon icon, const std::wstring& text, const std::wstring& lead)
{
    if (shared()->settings.hints && !text.empty())
        m_cards.flash(at, icon, lead, text);
}

void Engine::finish(const std::string& gesture, POINT end)
{
    m_pending = false;
    if (gesture.empty() || tooLongGesture(gesture))
        return;
    m_target.at = end;
    m_target.words = m_selection;
    m_target.wordsRead = false;
    const std::shared_ptr<const Shared> s = shared();
    const Rule* rule = ruleFor(*s, gesture, &m_target.onlyWithWords);
    if (!rule || rule->action.kind == Action::Kind::Nothing || rule->action.kind == Action::Kind::Invalid)
        return;
    const Modifiers held = heldModifiers();
    if (held == 0 && !winDown() && m_heldKeysWaiting.empty()) {
        perform(*rule, m_target);
        return;
    }
    // A shortcut that has the keys held itself (Ctrl + a stroke for Ctrl+Up):
    // the hand holds them for it, the rest is pressed at once.
    if (rule->action.kind == Action::Kind::Keys && !m_target.onlyWithWords && !winDown() && m_heldKeysWaiting.empty()) {
        if (std::optional<std::vector<std::uint16_t>> rest = keysUnderHeld(rule->action.keys, held)) {
            Rule under = *rule;
            under.action.keys = std::move(*rest);
            perform(under, m_target);
            return;
        }
    }
    // Keys still held (those it was drawn with, most likely): it acts once
    // they are let go, after any gesture already waiting for them.
    if (m_heldKeysWaiting.empty())
        m_heldKeysSince = ::GetTickCount64();
    m_heldKeysWaiting.push_back({*rule, m_target});
    heldKeysLetGo();
}

// What a gesture does may press keys, which Ctrl, Alt, Shift or Win still
// held would change (关闭标签页's Ctrl+W under a held Shift is Ctrl+Shift+W,
// which closes the whole window): those waiting act once they are all let
// go, checked every 15 ms. Held five seconds, they are dropped instead, with
// a note: by then the gesture is not what the user has in mind.
void Engine::heldKeysLetGo()
{
    if (m_heldKeysWaiting.empty())
        return;
    if (heldModifiers() != 0 || winDown()) {
        if (::GetTickCount64() - m_heldKeysSince < kHeldKeysLetGoMs) {
            ::SetTimer(m_window, kHeldKeysTimer, 15, nullptr);
            return;
        }
        ::KillTimer(m_window, kHeldKeysTimer);
        const POINT at = m_heldKeysWaiting.back().second.at;
        m_heldKeysWaiting.clear();
        const bool zh = shared()->look.chinese;
        note(at, NoteIcon::Info, zh ? L"按着的键一直没松开，手势没有执行" : L"The keys were held too long: the gesture was not done");
        return;
    }
    ::KillTimer(m_window, kHeldKeysTimer);
    for (const auto& [rule, target] : std::exchange(m_heldKeysWaiting, {}))
        perform(rule, target);
}

// The words selected in the window in front, read now that something is about
// to be done with them (the button is up: Win顺 may copy them where it cannot
// see them, a browser's), then the rule acts on them. None: a note says so.
void Engine::readWords(const Rule& rule, const Target& target)
{
    const HWND root = ::GetAncestor(::GetForegroundWindow(), GA_ROOT);
    if (!root || root != target.root) {
        noWords(target.at, true); // the selection is the front window's: none here
        return;
    }
    const HWND window = m_window;
    ++m_ask; // a gesture's answer still on its way is dropped
    m_reader.ask(root, [this, window, rule, target](Selected selected) {
        auto* work = new std::function<void()>([this, rule, target, selected = std::move(selected)] {
            if (selected.text.empty()) {
                noWords(target.at, selected.readable);
                return;
            }
            Target t = target;
            t.words = selected.text;
            t.wordsRead = true;
            perform(rule, t);
        });
        if (!::PostMessageW(window, kRun, 0, reinterpret_cast<LPARAM>(work)))
            delete work;
    }, true);
}

void Engine::noWords(POINT at, bool readable)
{
    const bool zh = shared()->look.chinese;
    note(at, NoteIcon::Info, readable ? (zh ? L"没有选中的文字" : L"Nothing selected")
                                      : (zh ? L"读不到这个窗口里选中的文字" : L"The words selected here cannot be read"));
}

// A notch with a trigger button held: its rule over the window pressed on
// (the top-level window it had then, m_pressedRoot), whatever the earlier
// notches changed in it. The window under the pointer when it is still in
// that one, else that one itself.
void Engine::wheel(bool up, POINT at, HWND root, MouseButton button, Modifiers modifiers)
{
    Target t;
    t.root = root && ::IsWindow(root) ? root : nullptr;
    const HWND now = ::WindowFromPoint(at);
    t.under = now && t.root && ::GetAncestor(now, GA_ROOT) == t.root ? now : t.root;
    t.at = at;
    t.context.program = programOfWindow(t.root);
    t.context.button = button;
    t.context.modifiers = modifiers;
    const std::shared_ptr<const Shared> s = shared();
    if (const Rule* rule = match(s->settings.rules, up ? gestures::kWheelUp : gestures::kWheelDown, t.context, s->settings.groups))
        perform(*rule, t);
}

// A corner pushed into or an edge rubbed: its rule over the window in front,
// with a note of what was done where (the card that asks says it itself).
void Engine::triggered(std::string_view on, POINT at)
{
    Target t;
    t.root = ::GetAncestor(::GetForegroundWindow(), GA_ROOT);
    t.under = t.root;
    t.at = at;
    t.context.program = programOfWindow(t.root);
    const std::shared_ptr<const Shared> s = shared();
    const Rule* rule = match(s->settings.rules, on, t.context, s->settings.groups);
    if (!rule || rule->action.kind == Action::Kind::Nothing)
        return;
    const bool builtin = rule->action.kind == Action::Kind::Builtin;
    const bool asks = builtin && asksFirst(rule->action.builtin);
    const bool pictures = builtin && screenshotItem(rule->action.builtin); // the note would be in the picture
    // The wheel at an edge says nothing each notch: the mark on the edge
    // shows it is taken there, and what it does is seen (the volume, the tab).
    if (!asks && !pictures && triggerKind(on) != TriggerKind::EdgeWheel)
        note(at, triggerIcon(on), ruleTitle(*rule, s->look.chinese), triggerTitle(on, s->look.chinese) + L" · ");
    perform(*rule, t);
}

// The mark on the side the pointer is pushed against (-1: none), where the
// wheel does something; a drawing, so with the trail's switch (the words' is the note's).
void Engine::markEdge(int edge, POINT at)
{
    const std::shared_ptr<const Shared> s = shared();
    MONITORINFO mi {sizeof mi};
    const HMONITOR monitor = ::MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    if (edge < 0 || edge > 3 || !s->settings.trail || !::GetMonitorInfoW(monitor, &mi)) {
        m_edgeMark.hide();
        return;
    }
    Screen screen;
    screen.bounds = {mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};
    screen.scale = scaleOf(monitor);
    m_edgeMark.show(edgeMarkRect(edge, at.x, at.y, screen), s->look.accent);
}

// The shortcuts of the rules that do something, as hotkeys of this window
// (ids 1 …): all let go, then those wanted now taken again. None while
// paused or while the settings window records a key. Those another program
// (or Win顺) holds are told, for the settings window to say so.
void Engine::registerShortcuts()
{
    for (std::size_t i = 0; i < m_shortcuts.size(); ++i)
        ::UnregisterHotKey(m_window, static_cast<int>(i + 1));
    m_shortcuts.clear();
    std::vector<std::string> taken;
    if (!m_paused && !m_recording) {
        const std::shared_ptr<const Shared> s = shared();
        for (const Rule& r : s->settings.rules) {
            if (r.action.kind == Action::Kind::Nothing || triggerKind(r.on) != TriggerKind::Key)
                continue;
            if (std::ranges::find(m_shortcuts, r.on) != m_shortcuts.end() || std::ranges::find(taken, r.on) != taken.end())
                continue;
            unsigned modifiers = 0;
            unsigned vk = 0;
            if (m_shortcuts.size() >= kMostShortcuts || !hotkeyOf(r.on, &modifiers, &vk))
                continue;
            if (::RegisterHotKey(m_window, static_cast<int>(m_shortcuts.size() + 1), modifiers | MOD_NOREPEAT, vk))
                m_shortcuts.push_back(r.on);
            else
                taken.push_back(r.on);
        }
    }
    if (taken == m_shortcutsTaken)
        return;
    m_shortcutsTaken = taken;
    std::string list;
    for (const std::string& on : taken)
        list += (list.empty() ? "" : ", ") + on;
    if (!taken.empty())
        m_options.log("shortcuts held by another program: " + list);
    if (m_options.shortcutsRegistered)
        m_options.shortcutsRegistered(taken);
}

// A shortcut pressed acts once its Ctrl, Alt, Shift and Win are let go (a
// second at most): what it does may press keys, which those held would
// change (复制's Ctrl+C under a held Alt), and a browser's words are copied
// only then. Checked every 15 ms meanwhile.
void Engine::shortcutLetGo()
{
    if (m_shortcutHeld.empty())
        return;
    unsigned mods = 0;
    unsigned vk = 0;
    const bool hasKey = hotkeyOf(m_shortcutHeld, &mods, &vk) && vk != 0;
    const bool held = std::ranges::any_of(std::initializer_list<int> {VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN},
        [](int key) { return (::GetAsyncKeyState(key) & 0x8000) != 0; })
        || (hasKey && (::GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0);
    if (held && ::GetTickCount64() - m_shortcutAt < kShortcutLetGoMs) {
        ::SetTimer(m_window, kShortcutTimer, 15, nullptr);
        return;
    }
    ::KillTimer(m_window, kShortcutTimer);
    shortcutPressed(std::exchange(m_shortcutHeld, std::string()));
}

// A rule's shortcut pressed: over the window in front, at the pointer (where
// the words were just selected, most likely). When a rule for it acts on
// words, they are read first, Win顺 allowed to borrow the clipboard (a key
// press is the user's own ask: a browser's selection is read too), and
// they decide which rule holds: one for words selected, else a plain one.
void Engine::shortcutPressed(const std::string& on)
{
    if (m_drawing)
        return; // the right button held: the gesture's
    Target t;
    t.root = ::GetAncestor(::GetForegroundWindow(), GA_ROOT);
    t.under = t.root;
    ::GetCursorPos(&t.at);
    t.context.program = programOfWindow(t.root);
    const std::shared_ptr<const Shared> s = shared();
    const bool wantsWords = std::ranges::any_of(s->settings.rules, [&](const Rule& r) {
        return r.on == on && r.action.kind != Action::Kind::Nothing && ruleAppliesToProgram(r, t.context.program, s->settings.groups)
            && (r.selection || needsWords(r.action));
    });
    if (!wantsWords || !t.root) {
        if (const Rule* rule = match(s->settings.rules, on, t.context, s->settings.groups); rule && rule->action.kind != Action::Kind::Nothing)
            perform(*rule, t);
        else if (wantsWords)
            noWords(t.at, true);
        return;
    }
    const HWND window = m_window;
    ++m_ask; // a gesture's answer still on its way is dropped
    m_reader.ask(t.root, [this, window, on, t](Selected selected) {
        auto* work = new std::function<void()>([this, on, t, selected = std::move(selected)] {
            Target target = t;
            target.words = selected.text;
            target.wordsRead = true;
            target.context.selection = !selected.text.empty();
            const std::shared_ptr<const Shared> s = shared();
            if (const Rule* rule = match(s->settings.rules, on, target.context, s->settings.groups); rule && rule->action.kind != Action::Kind::Nothing
                && (!needsWords(rule->action) || !target.words.empty())) {
                perform(*rule, target);
                return;
            }
            noWords(target.at, selected.readable);
        });
        if (!::PostMessageW(window, kRun, 0, reinterpret_cast<LPARAM>(work)))
            delete work;
    }, true);
}

void Engine::perform(const Rule& rule, const Target& target)
{
    const Action& a = rule.action;
    if (target.words.empty() && (needsWords(a) || target.onlyWithWords)) {
        if (target.wordsRead)
            noWords(target.at, true);
        else
            readWords(rule, target);
        return;
    }
    std::wstring processPath;
    if (needsProcessPath(a)) {
        processPath = processPathOfWindow(target.root);
        if (processPath.empty()) {
            const bool zh = shared()->look.chinese;
            note(target.at, NoteIcon::Info, zh ? L"拿不到这个窗口的程序路径" : L"Cannot read this window's program path");
            return;
        }
    }
    switch (a.kind) {
    case Action::Kind::Nothing:
    case Action::Kind::Invalid:
        return;
    case Action::Kind::Keys:
        keysTo(target.root, a.keys);
        break;
    case Action::Kind::Open: {
        // An address as it is; a path with its %VARIABLES% (those of the
        // rule, not any the words selected or program path may spell).
        if (isWebAddress(a.target)) {
            m_options.open(addressWithVars(a.target, target.words, processPath));
            break;
        }
        wchar_t expanded[2048] {};
        const DWORD n = ::ExpandEnvironmentStringsW(a.target.c_str(), expanded, 2048);
        m_options.open(pathWithVars(n > 0 && n <= 2048 ? std::wstring_view(expanded) : std::wstring_view(a.target),
            target.words, processPath));
        break;
    }
    case Action::Kind::Run:
        m_options.run(processPath.empty() ? a.target : commandWithProcess(a.target, processPath), target.words, a.hidden, a.admin);
        break;
    case Action::Kind::Type:
        if (target.root && bringToFront(target.root))
            typeText(a.target);
        break;
    case Action::Kind::Builtin:
        performBuiltin(a.builtin, target);
        break;
    }
    ++m_performed;
}

void Engine::performBuiltin(Builtin builtin, const Target& target)
{
    const bool zh = shared()->look.chinese;
    const HWND root = target.root;
    const auto window = [&] { return root && !shellWindow(root); }; // never the desktop's or the taskbar's
    switch (builtin) {
    case Builtin::Back:
    case Builtin::Forward: {
        // As the mouse's own back and forward buttons do: those buttons at
        // the pointer when it is still on that window, else the command they
        // make (WM_APPCOMMAND) to the window drawn on.
        const bool back = builtin == Builtin::Back;
        const HWND now = ::WindowFromPoint(target.at);
        if (root && now && ::GetAncestor(now, GA_ROOT) == root)
            sendButton(MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, back ? XBUTTON1 : XBUTTON2);
        else if (root && target.under)
            ::PostMessageW(target.under, WM_APPCOMMAND, reinterpret_cast<WPARAM>(target.under),
                MAKELPARAM(0, (back ? APPCOMMAND_BROWSER_BACKWARD : APPCOMMAND_BROWSER_FORWARD) | FAPPCOMMAND_MOUSE));
        break;
    }
    case Builtin::Refresh: keysTo(root, {VK_F5}); break;
    case Builtin::LeftClick: whereBegun(target, [&] { sendButton(MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, 0); }); break;
    case Builtin::RightClick: whereBegun(target, [&] { sendButton(MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, 0); }); break;
    case Builtin::MiddleClick: whereBegun(target, [&] { sendButton(MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, 0); }); break;
    case Builtin::MouseBack: whereBegun(target, [&] { sendButton(MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON1); }); break;
    case Builtin::MouseForward: whereBegun(target, [&] { sendButton(MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON2); }); break;
    case Builtin::WheelUp:
    case Builtin::WheelDown:
    case Builtin::ScrollUp:
    case Builtin::ScrollDown: {
        Target to = target;
        if (const auto middle = middleForWheel(root, target.from.value_or(target.at)))
            to.from = middle;
        whereBegun(to, [&] { sendWheel(wheelNotches(builtin)); });
        break;
    }
    case Builtin::Top: keysTo(root, {VK_CONTROL, VK_HOME}); break;
    case Builtin::Bottom: keysTo(root, {VK_CONTROL, VK_END}); break;
    case Builtin::NewTab: keysTo(root, {VK_CONTROL, 'T'}); break;
    case Builtin::CloseTab: keysTo(root, {VK_CONTROL, 'W'}); break;
    case Builtin::ReopenTab: keysTo(root, {VK_CONTROL, VK_SHIFT, 'T'}); break;
    case Builtin::PrevTab: keysTo(root, {VK_CONTROL, VK_SHIFT, VK_TAB}); break;
    case Builtin::NextTab: keysTo(root, {VK_CONTROL, VK_TAB}); break;
    case Builtin::Close:
        if (window())
            ::PostMessageW(root, WM_SYSCOMMAND, SC_CLOSE, 0);
        break;
    case Builtin::Minimize:
        if (window())
            ::PostMessageW(root, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        break;
    case Builtin::Maximize:
        if (window())
            ::PostMessageW(root, WM_SYSCOMMAND, ::IsZoomed(root) ? SC_RESTORE : SC_MAXIMIZE, 0);
        break;
    case Builtin::Topmost: {
        if (!window())
            break;
        const bool on = (::GetWindowLongPtrW(root, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        if (::SetWindowPos(root, on ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE))
            note(target.at, NoteIcon::Check, on ? (zh ? L"取消置顶" : L"No longer on top") : (zh ? L"已置顶" : L"Kept on top"));
        break;
    }
    case Builtin::Desktop: sendKeys({VK_LWIN, 'D'}); break;
    case Builtin::TaskView: sendKeys({VK_LWIN, VK_TAB}); break;
    case Builtin::LastWindow: sendKeys({VK_MENU, VK_TAB}); break;
    case Builtin::ExcludeProgram: excludeProgram(target); break;
    case Builtin::Copy:
        keysTo(root, {VK_CONTROL, 'C'});
        note(target.at, NoteIcon::Check, zh ? L"已复制" : L"Copied");
        break;
    case Builtin::Cut:
        keysTo(root, {VK_CONTROL, 'X'});
        note(target.at, NoteIcon::Check, zh ? L"已剪切" : L"Cut");
        break;
    case Builtin::Paste: keysTo(root, {VK_CONTROL, 'V'}); break;
    case Builtin::Undo: keysTo(root, {VK_CONTROL, 'Z'}); break;
    case Builtin::Redo: keysTo(root, {VK_CONTROL, 'Y'}); break;
    case Builtin::SelectAll: keysTo(root, {VK_CONTROL, 'A'}); break;
    case Builtin::WebSearch:
    case Builtin::FindInWinShun:
    case Builtin::Translate:
        textAction(builtin, target);
        break;
    case Builtin::QrCode: showQrCode(target); break;
    case Builtin::ChineseAmount: copyChineseAmount(target); break;
    case Builtin::Search: m_options.showSearch(); break;
    case Builtin::Screenshot:
    case Builtin::PinPicture:
    case Builtin::ReadText:
        m_cards.hideNote(); // nothing of this plugin's in the picture
        m_edgeMark.hide();
        m_options.screenshot(screenshotItem(builtin));
        break;
    case Builtin::Mute: sendKeys({VK_VOLUME_MUTE}); break;
    case Builtin::VolumeUp: sendKeys({VK_VOLUME_UP}); break;
    case Builtin::VolumeDown: sendKeys({VK_VOLUME_DOWN}); break;
    case Builtin::BrightnessUp: m_brightness.step(target.at, clampBrightnessStep(shared()->settings.brightnessStep)); break;
    case Builtin::BrightnessDown: m_brightness.step(target.at, -clampBrightnessStep(shared()->settings.brightnessStep)); break;
    case Builtin::PlayPause: sendKeys({VK_MEDIA_PLAY_PAUSE}); break;
    case Builtin::NextTrack: sendKeys({VK_MEDIA_NEXT_TRACK}); break;
    case Builtin::PrevTrack: sendKeys({VK_MEDIA_PREV_TRACK}); break;
    case Builtin::Lock: ::LockWorkStation(); break;
    case Builtin::ScreenOff:
        // A moment later: the hand is still on the mouse, which would wake it.
        ::SetTimer(m_window, kScreenOffTimer, 500, nullptr);
        break;
    case Builtin::Sleep:
    case Builtin::Shutdown:
    case Builtin::Restart:
    case Builtin::SignOut:
        askFirst(builtin, target);
        break;
    }
}

// 这个程序里不用手势 (GitHub #651): the program of the window the rule was
// done over joins those left alone, without a trip to the settings. Said where
// it was done, with where to take it back.
void Engine::excludeProgram(const Target& target)
{
    const std::shared_ptr<const Shared> s = shared();
    const bool zh = s->look.chinese;
    const std::wstring& program = target.context.program;
    if (!program.empty() && listed(s->settings.excluded, program)) {
        note(target.at, NoteIcon::Info, program + (zh ? L" 已经在排除名单里" : L" is already left alone"));
        return;
    }
    const std::wstring text = programTextWith(s->settings.excluded, program);
    if (text.empty() || !m_options.saveExcluded) {
        note(target.at, NoteIcon::Info, zh ? L"认不出这个窗口属于哪个程序" : L"Cannot tell which program this window belongs to");
        return;
    }
    m_options.saveExcluded(text);
    note(target.at, NoteIcon::Check,
        (zh ? L"已排除 " : L"Left alone: ") + program + (zh ? L"（在手势设置的“常规”里可以改回来）" : L" (take it back in the settings, General)"));
}

// The display off. On a computer with Modern Standby that is the computer
// going to sleep, what it plays with it (GitHub #636): the screens go black
// there instead.
void Engine::screenOff()
{
    if (!BlackScreen::displayOffSleeps()) {
        ::DefWindowProcW(m_window, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
        return;
    }
    const int left = ::GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int top = ::GetSystemMetrics(SM_YVIRTUALSCREEN);
    const RECT all {left, top, left + ::GetSystemMetrics(SM_CXVIRTUALSCREEN), top + ::GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    POINT at {};
    ::GetCursorPos(&at);
    const HMONITOR monitor = ::MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info {sizeof info};
    UINT dpi = USER_DEFAULT_SCREEN_DPI;
    UINT unused = 0;
    ::GetMonitorInfoW(monitor, &info);
    ::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &unused);
    const bool zh = shared()->look.chinese;
    if (m_black.show(all, info.rcMonitor,
            zh ? L"这台电脑一关屏幕就会睡眠，所以改为黑屏，播放不会停" : L"This PC sleeps when its screen is turned off, so it goes black instead",
            zh ? L"动一下鼠标或按任意键恢复" : L"Move the mouse or press a key to come back", dpi / static_cast<double>(USER_DEFAULT_SCREEN_DPI)))
        bringToFront(m_black.window()); // the key that brings it back stays here
}

// The words selected as a QR code by the pointer, to scan with a phone; a
// click copies the picture of it.
void Engine::showQrCode(const Target& target)
{
    const bool zh = shared()->look.chinese;
    std::optional<QrCode> code = qrCode(utf8(target.words));
    if (!code) {
        note(target.at, NoteIcon::Info, zh ? L"选中的文字太长，放不进一个二维码" : L"Too many words for one QR code");
        return;
    }
    const auto shown = std::make_shared<const QrCode>(std::move(*code));
    m_cards.qr(target.at, *shown, target.words, [this, shown] {
        POINT at {};
        ::GetCursorPos(&at);
        const bool zh = shared()->look.chinese;
        if (copyPicture(m_window, *shown))
            note(at, NoteIcon::Check, zh ? L"已复制二维码图片" : L"QR code copied");
        else
            note(at, NoteIcon::Info, zh ? L"没能复制：剪贴板正被别的程序占用" : L"Not copied: another program holds the clipboard");
    });
    m_bubbleShown = m_cards.bubbleShown();
}

// Converts the selected numeric amount to Chinese financial uppercase RMB,
// copies it straight to the clipboard, and flashes the full result by the
// pointer so the user can verify every character before pasting.
void Engine::copyChineseAmount(const Target& target)
{
    const bool zh = shared()->look.chinese;
    const winshun::ChineseAmountResult res = winshun::toChineseAmount(utf8(target.words));
    if (!res.ok()) {
        std::wstring msg;
        switch (res.error) {
        case winshun::ChineseAmountError::TooManyDecimals:
            msg = zh ? L"最多支持两位小数（分）" : L"Amounts support at most two decimal places";
            break;
        case winshun::ChineseAmountError::TooLarge:
            msg = zh ? L"金额超出支持范围" : L"Amount is too large to convert";
            break;
        case winshun::ChineseAmountError::Invalid:
        case winshun::ChineseAmountError::None:
            msg = zh ? L"选中的文字不是有效金额" : L"Selected text is not a valid amount";
            break;
        }
        m_cards.flash(target.at, NoteIcon::Info, {}, msg, 2000);
        return;
    }
    const std::wstring upper = fromUtf8(res.text);
    if (m_options.copy)
        m_options.copy(upper);
    m_cards.flash(target.at, NoteIcon::Check, zh ? L"已复制 · " : L"Copied · ", upper, 2400);
}

// Searched, found or translated: the words selected where the gesture was
// drawn (perform() has made sure there are some).
void Engine::textAction(Builtin builtin, const Target& target)
{
    const bool zh = shared()->look.chinese;
    const std::wstring& words = target.words;
    if (builtin == Builtin::WebSearch) {
        m_options.webSearch(words);
        return;
    }
    if (builtin == Builtin::FindInWinShun) {
        m_options.findInWinShun(words);
        return;
    }
    // The bubble comes at once; the translation when it is back. A click
    // copies it, or (none to copy) opens what is missing.
    auto result = std::make_shared<Translation>();
    result->state = Translation::State::Failed;
    m_cards.bubble(target.at, [this, result] {
        if (result->state == Translation::State::Ok)
            m_options.copy(result->text);
        else if (result->state == Translation::State::NoService || result->state == Translation::State::NoPlugin)
            m_options.translateSetup();
    });
    m_bubbleShown = true;
    const HWND window = m_window;
    m_options.translate(words, [this, window, result, zh](Translation t) {
        auto* work = new std::function<void()>([this, result, zh, t] {
            *result = t;
            switch (t.state) {
            // The click that fixes it is in the bubble's header: what is said is only what is wrong.
            case Translation::State::Ok:
                m_cards.update(BubbleState::Result, t.text, t.dictionary);
                break;
            case Translation::State::NoService: // the plugin's own words when it said what (a key refused)
                m_cards.update(BubbleState::NoService,
                    !t.text.empty() ? t.text : zh ? L"翻译插件还没设好翻译服务" : L"The translate plugin has no service yet");
                break;
            case Translation::State::NoPlugin:
                m_cards.update(BubbleState::NoPlugin, zh ? L"还没有翻译插件，可以在插件库里装上" : L"No translate plugin yet, but the plugin library has one");
                break;
            case Translation::State::Failed:
                m_cards.update(BubbleState::Failed, (zh ? L"没翻译成：" : L"Not translated: ") + t.text);
                break;
            }
            m_bubbleShown = m_cards.bubbleShown();
        });
        if (!::PostMessageW(window, kRun, 0, reinterpret_cast<LPARAM>(work)))
            delete work;
    });
}

// 关机 重启 注销 睡眠: a card counts down first; Esc or 取消 and nothing
// happens. Programs with work not saved can still hold Windows up.
void Engine::askFirst(Builtin builtin, const Target& target)
{
    const bool zh = shared()->look.chinese;
    const std::wstring title = titleOf(builtin, zh);
    const std::wstring now = zh ? L"现在" + title : title + L" now";
    const HWND window = m_window;
    const auto power = m_options.power;
    const ConfirmIcon icon = builtin == Builtin::Restart   ? ConfirmIcon::Restart
        : builtin == Builtin::SignOut                       ? ConfirmIcon::SignOut
        : builtin == Builtin::Sleep                         ? ConfirmIcon::Sleep
                                                            : ConfirmIcon::Power;
    m_cards.confirm(target.at, icon, title, now, kAskSeconds, [this, builtin, window, power, zh](bool go) {
        if (!go)
            return;
        if (builtin == Builtin::SignOut) {
            if (!::ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED))
                m_options.log("sign out: error " + std::to_string(::GetLastError()));
            return;
        }
        const std::string what = info(builtin).id;
        // Win顺 does it; asking waits for its answer, so not on this thread.
        std::thread([this, window, power, what, zh] {
            const std::wstring error = power ? power(what) : std::wstring(L"-");
            if (error.empty())
                return;
            auto* work = new std::function<void()>([this, error, zh] {
                POINT at {};
                ::GetCursorPos(&at);
                note(at, NoteIcon::Info, (zh ? L"没能做到：" : L"Could not: ") + error);
            });
            if (!::PostMessageW(window, kRun, 0, reinterpret_cast<LPARAM>(work)))
                delete work;
        }).detach();
    });
}

} // namespace gestures
