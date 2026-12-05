// The mark of an edge touched (GitHub #570): while the pointer is pushed
// against a side of the screen where the wheel does something, a short bar
// in the accent colour lies on that side under the pointer, so it is plain
// that turning the wheel here is the plugin's. A window of its own that the
// pointer goes through, never active; made, shown and hidden on one thread
// (the engine's window thread).
#pragma once

#include "Gesture.h"

#include <windows.h>

#include <cstdint>

namespace gestures {

class EdgeMark {
public:
    EdgeMark() = default;
    ~EdgeMark();
    EdgeMark(const EdgeMark&) = delete;
    EdgeMark& operator=(const EdgeMark&) = delete;

    // At `where` (screen pixels, edgeMarkRect), in `argb`'s colour.
    void show(const Rect& where, std::uint32_t argb);
    void hide();
    void destroy();

private:
    HWND m_window = nullptr;
    HBRUSH m_brush = nullptr;
    std::uint32_t m_colour = 0;
    bool m_shown = false;
};

} // namespace gestures
