#pragma once

#include <QOperatingSystemVersion>
#include <QRect>

#include <windows.h>

namespace ws::capture {

// Our own window is left out of screen pictures (WDA_EXCLUDEFROMCAPTURE) only
// when it would be in the frames being taken: `capturing` and its rectangle
// (physical px), grown by its DWM shadow, meets `region` (physical px, virtual
// desktop). The shadow lies outside GetWindowRect: a panel 15 px beside the
// selection darkened the long screenshot's edge (2026-11-02). Otherwise it is
// shown like any window, so a screenshot tool, theirs or ours, sees it.
// Shown or not: QWindow tells visibleChanged before the native window is up,
// and a preview opened over the region then (IsWindowVisible still false)
// went into the long screenshot (GitHub #378). A hidden window is in no
// picture either way.
// `shadow`: logical px, more than the DWM shadow reaches; 0 for a window
// without one (a layered popup such as the long screenshot's border).
inline constexpr int kShadowReach = 64; // a window with no shadow: 0 (PanelShadow.h)

inline void excludeFromCapture(HWND window, const QRect& region, bool capturing, int shadow = kShadowReach)
{
    if (!window)
        return;
    RECT bounds {};
    const bool inFrames = capturing && ::GetWindowRect(window, &bounds)
        && [&] {
               const int grow = ::MulDiv(shadow, int(::GetDpiForWindow(window)), 96);
               return QRect(bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top)
                   .adjusted(-grow, -grow, grow, grow).intersects(region);
           }();
    // Before Windows 10 2004 (19041) WDA_EXCLUDEFROMCAPTURE acts as
    // WDA_MONITOR: the window comes out black in the frames, not left out.
    // Seen there, as it is, is the lesser harm.
    static const bool supported = QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows10_2004;
    // The long screenshot's probe (--black-in-frames): a window over the
    // region black in the frames, as a reporter's Windows drew the panel
    // (GitHub #519; its shadow was left out there, as beside the region here).
    static const bool black = qEnvironmentVariableIsSet("WINSHUN_TEST_LEFT_OUT_BLACK");
    const bool over = black && QRect(bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top).intersects(region);
    const DWORD wanted = !inFrames ? WDA_NONE : over ? WDA_MONITOR : supported ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE;
    DWORD current = WDA_NONE;
    if (!::GetWindowDisplayAffinity(window, &current) || current != wanted)
        ::SetWindowDisplayAffinity(window, wanted);
}

} // namespace ws::capture
