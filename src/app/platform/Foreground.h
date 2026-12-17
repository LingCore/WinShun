#pragma once

#include "GameGuard.h"

#include <QString>
#include <QStringView>

#include <windows.h>

namespace ws::foreground {

// The program file of the window, "notepad.exe"; empty when it cannot be told.
QString programOf(HWND hwnd);
// ... of the process, also of one that cannot be opened (GitHub #121).
QString programOfProcess(DWORD pid);

// Windows search and Start hosts across Windows 10 and 11. Both typing
// interception and foreground activation must recognize the same hosts.
bool isSearchHost(QStringView program);
bool isShellFlyout(QStringView program);

// Closing a shell flyout with Esc, for the launcher (win::closeShellFlyout)
// and the capture alike. One Esc is not always enough: with words in Start's
// search box the first only clears them and the search keeps the foreground
// (measured on 24H2 and 25H2), the next closes it within some 200 ms. So it
// is pressed again while the flyout stays in front, a few times at most:
// one that Esc does not close is left open, and what waited comes anyway.
inline constexpr int kFlyoutEscPresses = 3;
inline constexpr int kFlyoutEscWaitMs = 300; // closing gives up the foreground in 150 to 200 ms
enum class FlyoutStep {
    Wait, // still in front, the last Esc not given its time yet
    PressAgain,
    Done, // gone, or pressed often enough
};
constexpr FlyoutStep flyoutStep(bool inFront, qint64 sincePressMs, int presses)
{
    if (!inFront)
        return FlyoutStep::Done;
    if (sincePressMs < kFlyoutEscWaitMs)
        return FlyoutStep::Wait;
    return presses < kFlyoutEscPresses ? FlyoutStep::PressAgain : FlyoutStep::Done;
}

// One of Explorer's own views over the desktop (win::isShellView): Task View
// (Win+Tab), the Alt+Tab switcher, Snap Assist. Told by the band of the Z
// order they are in, above the desktop's, where no desktop program's window
// comes. Not the taskbar: the Start menu takes it into its own band while it
// is open (Task View too: 6 over its 5), and Esc closing the Start menu can
// leave the taskbar in front, still up there for a moment. Taken for a view,
// it got an Esc of its own and was waited on for a second it never needed:
// the launcher came 1.6 s after a key typed in the Start menu (Windows 11
// 23H2, 2026-12-05). Nor a window that is cloaked: Explorer keeps several in
// those bands that never show (the frames of Store apps, its thumbnail
// helpers), and one of those in front covers nothing.
inline constexpr unsigned kDesktopBand = 1; // ZBID_DESKTOP: every desktop program's windows, topmost or not
struct ShellWindowFacts {
    bool explorer = false; // explorer.exe's
    bool visible = false; // IsWindowVisible
    bool cloaked = false; // DWMWA_CLOAKED
    bool taskbar = false; // Shell_TrayWnd, or another monitor's
    unsigned band = 0; // GetWindowBand; 0: not known
};
constexpr bool isShellView(const ShellWindowFacts& window)
{
    return window.explorer && window.visible && !window.cloaked && !window.taskbar && window.band != 0
        && window.band != kDesktopBand;
}

// About the window in front right now (see GameGuard). Nothing for Win顺's
// own windows and the desktop.
ForegroundFacts facts();

// Gives the front to `window`, any program's: directly when Windows lets this
// process (it got the latest input), else after an input that does nothing (a
// mouse event without a move), which makes this process the one that sent the
// latest input. Whether it has it now.
bool give(HWND window);

// What kind of window `front` is for a panel opened over `target` (see
// GameGuard's FrontTaker): none, Win顺's, the target's program, the desktop
// or the taskbar, another.
FrontTaker takerOf(HWND front, HWND target);

} // namespace ws::foreground
