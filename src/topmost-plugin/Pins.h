// The windows winshun.topmost keeps on top (main.cpp): which windows count,
// the list of them, and the one switch there is, Windows' own "topmost" bit
// (WS_EX_TOPMOST). Nothing is kept beside the windows themselves: a window is
// on top when its bit says so, whoever set it.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace topmost {

// What decides whether a top-level window belongs in the search list or can be
// pinned by shortcut: plain facts, so tests/tst_topmost.cpp can go through them.
struct Facts {
    bool visible = false;
    bool cloaked = false;       // on another virtual desktop, or a suspended app's
    bool iconic = false;        // minimized
    bool owned = false;         // has an owner (a dialog or secondary window)
    bool ownerVisible = false;  // its owner is visible (not a hidden dummy / tray owner)
    bool ownerDisabled = false; // modal dialog: visible owner is disabled by this window
    bool toolWindow = false;    // WS_EX_TOOLWINDOW
    bool appWindow = false;     // WS_EX_APPWINDOW: on the taskbar whatever else it is
    bool noActivate = false;    // WS_EX_NOACTIVATE: never in front (an overlay)
    bool titled = false;        // non-empty window title
    bool sized = false;         // non-empty window rectangle
    bool shell = false;         // desktop, taskbar, Start menu, Windows Search, shell flyouts
    bool transient = false;     // popup menu, tooltip, dropdown, IME, XAML popup, WinShun tool popup
    bool ours = false;          // a window of this plugin's
};

// Whether a window belongs in the "置顶" / "top" window list.
bool listed(const Facts& facts) noexcept;
// Whether a foreground window can be kept on top when the user presses the shortcut.
bool pinnable(const Facts& facts) noexcept;

struct Window {
    HWND hwnd = nullptr;
    unsigned long pid = 0;
    std::wstring title;
    std::wstring program; // "notepad.exe"; empty when Windows will not say
    std::wstring path; // its file, for the icon
    bool pinned = false;
};

Facts factsOf(HWND hwnd);
bool pinned(HWND hwnd);
bool isTaskbar(HWND hwnd);
bool isDesktop(HWND hwnd);
bool isWinShunTransient(HWND hwnd);
bool isElevatedWindow(HWND hwnd);
bool ownProcessElevated();
// For UWP ApplicationFrameWindow hosts, returns the inner app window's PID
// (for real program name and icon display); otherwise returns `windowPid`.
unsigned long contentPidOf(HWND hwnd, unsigned long windowPid);

// The user's windows, front to back.
std::vector<Window> windows();
// Pick the window to pin from `front` (falling back to `fallback` only when
// focus moved to the taskbar/tray, WinShun's transient popup, or briefly
// became null — never when the user explicitly focused the desktop or Start).
HWND resolveForeground(HWND front, HWND fallback = nullptr);
// The window the keyboard is in, or `fallback` for tray/popup triggers.
HWND current(HWND fallback = nullptr);
Window describe(HWND hwnd);
// Non-private diagnostic summary (class name and flags, never the window title).
std::string describeFacts(HWND hwnd);

enum class Result {
    Done,
    Gone,     // no such window any more
    Elevated, // higher integrity / UIAccess: Windows will not let this program change it
    Hung,     // its program does not answer
    Refused,  // Windows or the window itself did not accept the topmost change
};
// On top, or no longer. Never waits for a program that does not answer.
Result setPinned(HWND hwnd, bool on);

// Whether `text` (in lower case) is in the title or the program's name.
bool matches(const Window& window, std::wstring_view lowered);
std::wstring lowered(std::wstring_view text);

} // namespace topmost
