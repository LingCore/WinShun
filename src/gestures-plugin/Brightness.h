// A screen's brightness, a step up or down (the actions 亮度加 and 亮度减,
// GitHub #570): the screen the pointer is on. A laptop's own panel through
// WMI (WmiMonitorBrightnessMethods, what the brightness keys and the slider
// in Windows set), any other monitor over DDC/CI (the Monitor Configuration
// API), which takes tens of milliseconds a call: on a thread of its own, the
// steps asked meanwhile added up.
#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <optional>

namespace gestures {

// The brightness after `delta` more of the 0 to 100 it goes over.
constexpr int brightnessAfter(int percent, int delta)
{
    const int next = percent + delta;
    return next < 0 ? 0 : next > 100 ? 100 : next;
}

class Brightness {
public:
    // What it is now, 0 to 100; none: this screen's cannot be set by a
    // program (a monitor without DDC/CI, or with it turned off in its menu;
    // a remote session). Told on the brightness thread.
    using Told = std::function<void(POINT at, std::optional<int> percent)>;

    explicit Brightness(Told told);
    ~Brightness();
    Brightness(const Brightness&) = delete;
    Brightness& operator=(const Brightness&) = delete;

    // `delta` more (less, when negative) on the screen `at` is on.
    void step(POINT at, int delta);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace gestures
