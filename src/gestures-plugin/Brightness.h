// A screen's brightness, a step up or down (the actions 亮度加 and 亮度减,
// GitHub #570): the screen the pointer is on. A laptop's own panel through
// WMI (WmiMonitorBrightnessMethods, what the brightness keys and the slider
// in Windows set), any other monitor over DDC/CI (the Monitor Configuration
// API), which takes tens of milliseconds a call: on a thread of its own, the
// steps asked meanwhile added up.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace gestures {

inline constexpr int kMinBrightnessStep = 1;
inline constexpr int kMaxBrightnessStep = 25;
inline constexpr int kDefaultBrightnessStep = 5;

constexpr int clampBrightnessStep(int step)
{
    return step < kMinBrightnessStep ? kMinBrightnessStep : step > kMaxBrightnessStep ? kMaxBrightnessStep : step;
}

// The brightness after `delta` more of the 0 to 100 it goes over.
constexpr int brightnessAfter(int percent, int delta)
{
    const int next = percent + delta;
    return next < 0 ? 0 : next > 100 ? 100 : next;
}

// Picks the hardware brightness level closest to `brightnessAfter(current, delta)`
// from a panel's discrete WMI `Level` table. When a small custom step (e.g. 5%)
// would otherwise round back to `current` on a 10%-step panel, advances to the
// next distinct level in the requested direction so the wheel never stalls.
inline int nextDiscreteBrightness(int current, int delta, std::span<const int> levels)
{
    const int target = brightnessAfter(current, delta);
    if (levels.empty() || delta == 0)
        return target;
    int closest = levels.front();
    int bestDiff = std::abs(closest - target);
    for (const int lvl : levels) {
        const int diff = std::abs(lvl - target);
        if (diff < bestDiff) {
            bestDiff = diff;
            closest = lvl;
        }
    }
    if (closest != current)
        return closest;
    if (delta > 0) {
        int higher = -1;
        for (const int lvl : levels) {
            if (lvl > current && (higher < 0 || lvl < higher))
                higher = lvl;
        }
        return higher >= 0 ? higher : current;
    }
    int lower = -1;
    for (const int lvl : levels) {
        if (lvl < current && (lower < 0 || lvl > lower))
            lower = lvl;
    }
    return lower >= 0 ? lower : current;
}

// Maps a percent step to a DDC/CI monitor's [least, most] range without
// stalling on narrow ranges (e.g. 0..50 with a 1% step).
inline DWORD nextMonitorValue(DWORD current, DWORD least, DWORD most, int delta)
{
    if (most <= least || delta == 0)
        return current;
    const double range = static_cast<double>(most - least);
    const int curPct = static_cast<int>(std::lround((current - least) * 100.0 / range));
    const int nextPct = brightnessAfter(curPct, delta);
    DWORD value = least + static_cast<DWORD>(std::lround(nextPct * range / 100.0));
    if (value == current) {
        if (delta > 0 && current < most)
            value = current + 1;
        else if (delta < 0 && current > least)
            value = current - 1;
    }
    return std::clamp(value, least, most);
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
