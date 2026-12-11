#pragma once

#include <windows.h>

#include <optional>
#include <string>

// Win顺 in the place of Windows' search on the taskbar.
//
// The button on the taskbar is WinShunSearch.exe (src/stub), which the user
// pins there: Win顺 runs elevated, and a pinned program that needs elevation
// asks UAC on every click. A click starts it; it lets Win顺 take the
// foreground and sets the event Win顺 waits on, then exits (about 10 ms from
// the click: no process has to stay behind for it). Win顺 then opens over the
// taskbar at the button, as Windows' own search does; Win+S does too, once
// Explorer has given it up (winv::).
//
// Windows' own search button cannot be hidden for the user: on Windows 11
// (25H2) the User Choice Protection Driver keeps every program but Windows'
// own from writing SearchboxTaskbarMode, elevated or not. So the settings
// only say whether it is there, and open the taskbar settings, where it is
// turned off in one click.
namespace ws::taskbar {

// The event WinShunSearch.exe sets to show or hide the launcher (its source
// names it too). Made so that the user's own processes may set it with their
// normal rights; made by Win顺 the usual way, only elevated ones could.
inline constexpr wchar_t kEventName[] = L"Local\\WinShun.TaskbarSearch";
HANDLE createEvent(); // null if it could not be made

enum class Edge { Bottom, Top, Left, Right };

// Where a window opens over the taskbar, in physical pixels.
struct Spot {
    RECT taskbar {}; // the part of it on its monitor (auto-hidden: a sliver at the edge)
    Edge edge = Edge::Bottom; // of the monitor, the taskbar is at
    POINT anchor {}; // the button: along the taskbar, the window is centred on it
};

// `atPointer`: the button was just clicked, so the taskbar under the pointer,
// at the pointer. Otherwise (Win+S), or when the pointer is on no taskbar
// (started from the Start menu, say): the taskbar of the monitor under the
// pointer, where its icons are (centred, as Windows 11 has them by default:
// its middle). Nothing when that monitor has no taskbar.
std::optional<Spot> locate(bool atPointer);
// Something of Win顺's on the taskbar, centred at `button`, was clicked:
// centred on it, over the taskbar it is on.
std::optional<Spot> locateAt(POINT button);

// Current Windows build number (CurrentBuildNumber); cached per process.
DWORD windowsBuild();
bool isWindows11(); // build >= 22000

// Windows' own search box or button is on the taskbar. Read only, see above.
bool windowsSearchShown();
// Windows Settings (ms-settings:taskbar) has the toggle to hide Windows' own
// search (native Windows 11; on Windows 10 and classic taskbars it is in the
// taskbar's right-click menu instead).
bool windowsSearchInSettings();

// `window` is a taskbar (Shell_TrayWnd, or another monitor's).
bool isTaskbar(HWND window);

// The task buttons' window (MSTaskListWClass) of `bar`, on Windows 10 or when
// StartAllBack / ExplorerPatcher bring Windows 10's taskbar back on Windows
// 11: Start, ReBarWindow32 › MSTaskSwWClass › MSTaskListWClass and
// TrayNotifyWnd, windows of their own, no XAML taskbar. Windows 11's own
// taskbar keeps these windows too, the task buttons' hidden, and has its XAML
// in a visible DesktopWindowContentBridge: null there.
HWND classicTaskList(HWND bar);
// The icons of such a taskbar are centred (StartAllBack / StartIsBack++'s
// "Centered task icons"; native Windows 10 and ExplorerPatcher have them at
// the start).
bool classicIconsCentred();

// The button's AppUserModelID: the program sets it for itself, and its Start
// menu shortcut has it too. That is how Windows knows the program asking to
// be pinned (TaskbarManager) is that entry: without it, pinning is not allowed.
inline constexpr wchar_t kButtonAppId[] = L"LingCore.WinShun.Search";

// The Start menu shortcut to `button` (WinShunSearch.exe), which Windows
// wants before it lets the program ask to be pinned, and which the user can
// pin by hand: the installer's, else one made in the user's own Start menu,
// named `name`; given kButtonAppId where it lacks it. Empty when there is none
// and none could be made. COM must be initialised.
std::wstring buttonShortcut(const std::wstring& button, const std::wstring& name);
// A shortcut to `button` is pinned to the taskbar. COM must be initialised.
bool buttonPinned(const std::wstring& button);
// Deletes the shortcut to `button` in the user's own Start menu (the one
// buttonShortcut made; an installer for all users has its own, elsewhere).
// Whether there was one and it went. COM must be initialised.
bool removeButtonShortcut(const std::wstring& button);

} // namespace ws::taskbar
