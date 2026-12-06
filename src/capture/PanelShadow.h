#pragma once

#include "CaptureExclusion.h"
#include "platform/WindowEffects.h"

#include <QWindow>

namespace ws::capture {

// A panel of ours that stands by the region while its pictures are taken (the
// long screenshot's two, the recording's): its shadow's reach, for
// excludeFromCapture. Beside the region the shadow alone had it left out of
// the frames, and a window left out is a black box to a program that takes
// the screen its own way, remote control for one: the buttons could not be
// seen from the other end (GitHub #581, UU 远程). Where Windows shadows no
// popup (Windows 10, the 直角 setting) the panel is made one here, so nothing
// of it reaches the region and only a panel standing on the region is left
// out. Where DWM rounds a window it shadows it whatever its kind (measured
// 2026-12-06 at 150%: 41 logical px at the sides, 77 below), and the panel
// stays as it was. At every start: the corners are a setting.
inline int panelShadowReach(QWindow* panel)
{
    const bool shadowed = win::nativeBorder(win::WindowShadow::Light);
    win::setWindowShadow(panel, shadowed ? win::WindowShadow::Standard : win::WindowShadow::Light);
    return shadowed ? kShadowReach : 0;
}

} // namespace ws::capture
