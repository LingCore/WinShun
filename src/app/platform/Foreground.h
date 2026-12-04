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

// About the window in front right now (see GameGuard). Nothing for Win顺's
// own windows and the desktop.
ForegroundFacts facts();

// What kind of window `front` is for a panel opened over `target` (see
// GameGuard's FrontTaker): none, Win顺's, the target's program, the desktop
// or the taskbar, another.
FrontTaker takerOf(HWND front, HWND target);

} // namespace ws::foreground
