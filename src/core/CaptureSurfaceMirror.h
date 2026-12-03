#pragma once

// How the UIAccess capture surface (WinShunService --capture-surface) mirrors
// a capture overlay with a DWM thumbnail: the overlay's monitor-sized
// top-left corner, pixel for pixel. The overlay window can be larger than its
// monitor (its Qt buffer's size: 2561 px for a 2560 px monitor at 150 %,
// GitHub #510), and a thumbnail of all of it would be squeezed into the
// mirror. Shared with the capture preview that checks it on the screen
// (--overlay-pixels).

#include <windows.h>
#include <dwmapi.h>

namespace ws::capsurface {

inline DWM_THUMBNAIL_PROPERTIES mirrorProperties(int width, int height)
{
    DWM_THUMBNAIL_PROPERTIES props {};
    props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | DWM_TNP_VISIBLE | DWM_TNP_OPACITY
        | DWM_TNP_SOURCECLIENTAREAONLY;
    props.rcDestination = {0, 0, width, height};
    props.rcSource = {0, 0, width, height};
    props.fVisible = TRUE;
    props.opacity = 255;
    props.fSourceClientAreaOnly = TRUE;
    return props;
}

} // namespace ws::capsurface
