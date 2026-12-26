// Wallpaper-sampled frosted-glass blur cache for winshun.deskbox.
// Reads each monitor's real Windows wallpaper via IDesktopWallpaper + WIC,
// caches a downscaled (1/2x) 3-pass separable box-blurred BGRA32 backdrop per
// monitor, and lets BoxRenderer slice the exact box screen rect at 60+ FPS
// with zero GPU device overhead and full Windows 10/11 compatibility.
// Released automatically on idle (BoxHost::trimIdleResources) so idle RAM stays <1 MB.
#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace deskbox {

struct BlurredBackdrop {
    std::uint64_t id = 0; // monotonic cache ID for BoxRenderer's D2D bitmap cache
    RECT monitorRect {}; // monitor full rect in virtual screen physical pixels
    int width = 0; // half-res blurred buffer width
    int height = 0; // half-res blurred buffer height
    int blurStrength = 0; // 1..100
    std::vector<std::uint8_t> pixels; // BGRA32 opaque (premultiplied alpha = 255)

    bool valid() const noexcept
    {
        return width > 0 && height > 0 && pixels.size() >= static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    }
};

// Fast O(1)-per-pixel 3-pass separable box blur (converges to Gaussian) in-place on BGRA32.
void blurBgra32(std::uint8_t* pixels, int w, int h, int radius);

// Computes normalized source rect in `backdrop` pixel space for a window at `windowScreenRect`.
void mapScreenRectToBackdrop(const BlurredBackdrop& backdrop, const RECT& windowScreenRect,
    float& srcL, float& srcT, float& srcR, float& srcB) noexcept;

class WallpaperBlurCache {
public:
    WallpaperBlurCache() = default;

    // Returns the cached blurred backdrop for the monitor containing `windowRect`,
    // building it lazily if needed. Returns nullptr when blurStrength <= 0.
    std::shared_ptr<const BlurredBackdrop> getForRect(const RECT& windowRect, int blurStrength);

    // Invalidates cached wallpapers (e.g. WM_SETTINGCHANGE SPI_SETDESKWALLPAPER, WM_DISPLAYCHANGE, or idle trim).
    void clear();

private:
    struct BaseWallpaper {
        RECT monitorRect {};
        int width = 0;
        int height = 0;
        std::vector<std::uint8_t> pixels;
    };

    const BaseWallpaper* ensureBaseForMonitor(HMONITOR hMon, const RECT& monRect);
    std::shared_ptr<const BlurredBackdrop> buildForMonitor(HMONITOR hMon, const RECT& monRect, int blurStrength);

    std::unordered_map<HMONITOR, BaseWallpaper> m_baseWallpapers;
    std::unordered_map<HMONITOR, std::shared_ptr<BlurredBackdrop>> m_monitors;
    std::uint64_t m_nextId = 1;
};

} // namespace deskbox
