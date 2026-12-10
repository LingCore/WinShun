#pragma once

// Qt's record of a screen's scale put right when it has gone stale.
//
// Qt reads each monitor's DPI when Windows says the displays changed
// (WM_DISPLAYCHANGE), through a device context of the monitor. As a PC goes
// to sleep or hibernates, that message comes with the displays already off:
// the device context cannot be had, and Qt writes the monitor down at 96 DPI
// ("monitorData: Unable to obtain handle for monitor ..., defaulting to 96
// DPI"). Nothing tells it to look again at wake when the displays come back
// as they were, so on a 125% screen every window of ours was drawn at 100%,
// four fifths its size, until the displays next changed or Win顺 was started
// again (website feedback 8e23f33c and 534ead82: the search box "as small as
// the compact clipboard" after a night's hibernation, for hours).
namespace ws::screenscale {

// Whether the DPI Qt has for a screen is not the monitor's own. A monitor
// Windows cannot be asked about (0) is not said to differ.
constexpr bool differs(int qtDpi, unsigned monitorDpi) noexcept
{
    return monitorDpi != 0 && qtDpi > 0 && static_cast<unsigned>(qtDpi) != monitorDpi;
}

// How many of Qt's screens have a DPI that is not their monitor's. None
// where the scale is set by hand (QT_SCALE_FACTOR, previews and tests). The
// GUI thread.
int staleScreens();

// Qt told to read the monitors again, as on a change of the displays: its
// own observer of those (a hidden window of the GUI thread) is sent the
// message Windows sends. False when there is no such window. The changes
// reach the windows from the event loop. The GUI thread.
bool reread();

// reread() if a screen is stale. How many were: 0 for nothing to do, -1 for
// stale screens and no observer to tell.
int reconcile();

} // namespace ws::screenscale
