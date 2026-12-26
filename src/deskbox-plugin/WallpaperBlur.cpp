#include "WallpaperBlur.h"

#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

using Microsoft::WRL::ComPtr;

namespace deskbox {
namespace {

void boxBlurH(const std::uint8_t* src, std::uint8_t* dst, int w, int h, int r)
{
    const int diam = r * 2 + 1;
    const std::uint32_t inv = (1u << 20) / static_cast<std::uint32_t>(diam);
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* row = src + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4u;
        std::uint8_t* out = dst + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4u;
        std::uint32_t sb = static_cast<std::uint32_t>(row[0]) * static_cast<std::uint32_t>(r + 1);
        std::uint32_t sg = static_cast<std::uint32_t>(row[1]) * static_cast<std::uint32_t>(r + 1);
        std::uint32_t sr = static_cast<std::uint32_t>(row[2]) * static_cast<std::uint32_t>(r + 1);
        for (int i = 1; i <= r; ++i) {
            const int x = std::min(i, w - 1);
            sb += row[x * 4 + 0];
            sg += row[x * 4 + 1];
            sr += row[x * 4 + 2];
        }
        for (int x = 0; x < w; ++x) {
            out[x * 4 + 0] = static_cast<std::uint8_t>((sb * inv + (1u << 19)) >> 20);
            out[x * 4 + 1] = static_cast<std::uint8_t>((sg * inv + (1u << 19)) >> 20);
            out[x * 4 + 2] = static_cast<std::uint8_t>((sr * inv + (1u << 19)) >> 20);
            out[x * 4 + 3] = 255;

            const int addX = std::min(x + r + 1, w - 1);
            const int subX = std::max(x - r, 0);
            sb += row[addX * 4 + 0] - row[subX * 4 + 0];
            sg += row[addX * 4 + 1] - row[subX * 4 + 1];
            sr += row[addX * 4 + 2] - row[subX * 4 + 2];
        }
    }
}

void boxBlurV(const std::uint8_t* src, std::uint8_t* dst, int w, int h, int r)
{
    const int diam = r * 2 + 1;
    const std::uint32_t inv = (1u << 20) / static_cast<std::uint32_t>(diam);
    const std::size_t stride = static_cast<std::size_t>(w) * 4u;
    for (int x = 0; x < w; ++x) {
        const std::size_t col = static_cast<std::size_t>(x) * 4u;
        std::uint32_t sb = static_cast<std::uint32_t>(src[col + 0]) * static_cast<std::uint32_t>(r + 1);
        std::uint32_t sg = static_cast<std::uint32_t>(src[col + 1]) * static_cast<std::uint32_t>(r + 1);
        std::uint32_t sr = static_cast<std::uint32_t>(src[col + 2]) * static_cast<std::uint32_t>(r + 1);
        for (int i = 1; i <= r; ++i) {
            const int y = std::min(i, h - 1);
            const std::uint8_t* p = src + static_cast<std::size_t>(y) * stride + col;
            sb += p[0];
            sg += p[1];
            sr += p[2];
        }
        for (int y = 0; y < h; ++y) {
            std::uint8_t* o = dst + static_cast<std::size_t>(y) * stride + col;
            o[0] = static_cast<std::uint8_t>((sb * inv + (1u << 19)) >> 20);
            o[1] = static_cast<std::uint8_t>((sg * inv + (1u << 19)) >> 20);
            o[2] = static_cast<std::uint8_t>((sr * inv + (1u << 19)) >> 20);
            o[3] = 255;

            const int addY = std::min(y + r + 1, h - 1);
            const int subY = std::max(y - r, 0);
            const std::uint8_t* pAdd = src + static_cast<std::size_t>(addY) * stride + col;
            const std::uint8_t* pSub = src + static_cast<std::size_t>(subY) * stride + col;
            sb += pAdd[0] - pSub[0];
            sg += pAdd[1] - pSub[1];
            sr += pAdd[2] - pSub[2];
        }
    }
}

void fillSolidColor(std::vector<std::uint8_t>& buf, int w, int h, COLORREF cr)
{
    buf.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
    const std::uint8_t r = GetRValue(cr);
    const std::uint8_t g = GetGValue(cr);
    const std::uint8_t b = GetBValue(cr);
    for (std::size_t i = 0; i < buf.size(); i += 4) {
        buf[i + 0] = b;
        buf[i + 1] = g;
        buf[i + 2] = r;
        buf[i + 3] = 255;
    }
}

bool decodeImageToCanvas(const std::wstring& path, DESKTOP_WALLPAPER_POSITION pos,
    COLORREF bgColor, int dstW, int dstH, std::vector<std::uint8_t>& outPixels)
{
    fillSolidColor(outPixels, dstW, dstH, bgColor);
    if (path.empty())
        return true;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic)
        return false;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder)
        return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame)
        return false;

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0)
        return false;

    // Compute scaled size and placement on the monitor canvas per DESKTOP_WALLPAPER_POSITION.
    int drawW = dstW;
    int drawH = dstH;
    int offX = 0;
    int offY = 0;
    if (pos == DWPOS_FILL || pos == DWPOS_SPAN) {
        const double sx = static_cast<double>(dstW) / static_cast<double>(srcW);
        const double sy = static_cast<double>(dstH) / static_cast<double>(srcH);
        const double s = std::max(sx, sy);
        drawW = std::max(1, static_cast<int>(std::lround(srcW * s)));
        drawH = std::max(1, static_cast<int>(std::lround(srcH * s)));
        offX = (dstW - drawW) / 2;
        offY = (dstH - drawH) / 2;
    } else if (pos == DWPOS_FIT) {
        const double sx = static_cast<double>(dstW) / static_cast<double>(srcW);
        const double sy = static_cast<double>(dstH) / static_cast<double>(srcH);
        const double s = std::min(sx, sy);
        drawW = std::max(1, static_cast<int>(std::lround(srcW * s)));
        drawH = std::max(1, static_cast<int>(std::lround(srcH * s)));
        offX = (dstW - drawW) / 2;
        offY = (dstH - drawH) / 2;
    } else if (pos == DWPOS_CENTER) {
        drawW = std::max(1, static_cast<int>(srcW / 2));
        drawH = std::max(1, static_cast<int>(srcH / 2));
        offX = (dstW - drawW) / 2;
        offY = (dstH - drawH) / 2;
    } else if (pos == DWPOS_TILE) {
        drawW = std::max(1, static_cast<int>(srcW / 2));
        drawH = std::max(1, static_cast<int>(srcH / 2));
    }

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(&scaler)) || !scaler)
        return false;
    if (FAILED(scaler->Initialize(frame.Get(), static_cast<UINT>(drawW), static_cast<UINT>(drawH), WICBitmapInterpolationModeFant)))
        return false;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv)
        return false;
    if (FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;

    std::vector<std::uint8_t> scaled(static_cast<std::size_t>(drawW) * static_cast<std::size_t>(drawH) * 4u);
    if (FAILED(conv->CopyPixels(nullptr, static_cast<UINT>(drawW * 4), static_cast<UINT>(scaled.size()), scaled.data())))
        return false;

    if (pos == DWPOS_TILE) {
        for (int y = 0; y < dstH; ++y) {
            const int sy = y % drawH;
            std::uint8_t* dstRow = outPixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(dstW) * 4u;
            const std::uint8_t* srcRow = scaled.data() + static_cast<std::size_t>(sy) * static_cast<std::size_t>(drawW) * 4u;
            for (int x = 0; x < dstW; ++x) {
                const int sx = x % drawW;
                std::memcpy(dstRow + static_cast<std::size_t>(x) * 4u, srcRow + static_cast<std::size_t>(sx) * 4u, 4);
                dstRow[static_cast<std::size_t>(x) * 4u + 3] = 255;
            }
        }
    } else {
        const int x0 = std::max(0, offX);
        const int y0 = std::max(0, offY);
        const int x1 = std::min(dstW, offX + drawW);
        const int y1 = std::min(dstH, offY + drawH);
        for (int y = y0; y < y1; ++y) {
            const int sy = y - offY;
            std::uint8_t* dstRow = outPixels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(dstW) + static_cast<std::size_t>(x0)) * 4u;
            const std::uint8_t* srcRow = scaled.data() + (static_cast<std::size_t>(sy) * static_cast<std::size_t>(drawW) + static_cast<std::size_t>(x0 - offX)) * 4u;
            const int count = x1 - x0;
            std::memcpy(dstRow, srcRow, static_cast<std::size_t>(count) * 4u);
            for (int i = 0; i < count; ++i)
                dstRow[static_cast<std::size_t>(i) * 4u + 3] = 255;
        }
    }
    return true;
}

} // namespace

void blurBgra32(std::uint8_t* pixels, int w, int h, int radius)
{
    if (!pixels || w <= 1 || h <= 1 || radius <= 0)
        return;
    const int r = std::clamp(radius, 1, std::min(w, h) / 2);
    std::vector<std::uint8_t> tmp(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
    for (int pass = 0; pass < 3; ++pass) {
        boxBlurH(pixels, tmp.data(), w, h, r);
        boxBlurV(tmp.data(), pixels, w, h, r);
    }
}

void mapScreenRectToBackdrop(const BlurredBackdrop& backdrop, const RECT& windowScreenRect,
    float& srcL, float& srcT, float& srcR, float& srcB) noexcept
{
    const float monW = static_cast<float>(std::max<LONG>(1, backdrop.monitorRect.right - backdrop.monitorRect.left));
    const float monH = static_cast<float>(std::max<LONG>(1, backdrop.monitorRect.bottom - backdrop.monitorRect.top));
    const float sx = static_cast<float>(backdrop.width) / monW;
    const float sy = static_cast<float>(backdrop.height) / monH;
    srcL = std::clamp((static_cast<float>(windowScreenRect.left - backdrop.monitorRect.left)) * sx, 0.f, static_cast<float>(backdrop.width));
    srcT = std::clamp((static_cast<float>(windowScreenRect.top - backdrop.monitorRect.top)) * sy, 0.f, static_cast<float>(backdrop.height));
    srcR = std::clamp((static_cast<float>(windowScreenRect.right - backdrop.monitorRect.left)) * sx, srcL + 1.f, static_cast<float>(backdrop.width));
    srcB = std::clamp((static_cast<float>(windowScreenRect.bottom - backdrop.monitorRect.top)) * sy, srcT + 1.f, static_cast<float>(backdrop.height));
}

void WallpaperBlurCache::clear()
{
    m_baseWallpapers.clear();
    m_monitors.clear();
}

std::shared_ptr<const BlurredBackdrop> WallpaperBlurCache::getForRect(const RECT& windowRect, int blurStrength)
{
    const int strength = std::clamp(blurStrength, 0, 100);
    if (strength <= 0)
        return nullptr;

    HMONITOR hMon = ::MonitorFromRect(&windowRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi {};
    mi.cbSize = sizeof(mi);
    if (!hMon || !::GetMonitorInfoW(hMon, &mi))
        return nullptr;

    if (auto it = m_monitors.find(hMon); it != m_monitors.end() && it->second
        && it->second->blurStrength == strength
        && ::EqualRect(&it->second->monitorRect, &mi.rcMonitor)) {
        return it->second;
    }

    auto built = buildForMonitor(hMon, mi.rcMonitor, strength);
    if (built)
        m_monitors[hMon] = std::const_pointer_cast<BlurredBackdrop>(built);
    return built;
}

const WallpaperBlurCache::BaseWallpaper* WallpaperBlurCache::ensureBaseForMonitor(HMONITOR hMon, const RECT& monRect)
{
    if (auto it = m_baseWallpapers.find(hMon); it != m_baseWallpapers.end()
        && ::EqualRect(&it->second.monitorRect, &monRect) && !it->second.pixels.empty()) {
        return &it->second;
    }

    const int monW = std::max<int>(1, monRect.right - monRect.left);
    const int monH = std::max<int>(1, monRect.bottom - monRect.top);
    // Downscale to half resolution (capped at 1600px wide) for ~4x faster blur & 4x less RAM.
    const double scale = std::min(0.5, 1600.0 / static_cast<double>(monW));
    const int dstW = std::max(64, static_cast<int>(std::lround(monW * scale)));
    const int dstH = std::max(64, static_cast<int>(std::lround(monH * scale)));

    std::wstring wallpaperPath;
    DESKTOP_WALLPAPER_POSITION pos = DWPOS_FILL;
    COLORREF bgColor = ::GetSysColor(COLOR_DESKTOP);

    ComPtr<IDesktopWallpaper> dw;
    if (SUCCEEDED(::CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&dw))) && dw) {
        dw->GetPosition(&pos);
        dw->GetBackgroundColor(&bgColor);
        UINT count = 0;
        if (SUCCEEDED(dw->GetMonitorDevicePathCount(&count))) {
            for (UINT i = 0; i < count; ++i) {
                LPWSTR devId = nullptr;
                if (SUCCEEDED(dw->GetMonitorDevicePathAt(i, &devId)) && devId) {
                    RECT rc {};
                    const bool matched = SUCCEEDED(dw->GetMonitorRECT(devId, &rc)) && ::EqualRect(&rc, &monRect);
                    if (matched || count == 1) {
                        LPWSTR wp = nullptr;
                        if (SUCCEEDED(dw->GetWallpaper(devId, &wp)) && wp) {
                            wallpaperPath = wp;
                            ::CoTaskMemFree(wp);
                        }
                    }
                    ::CoTaskMemFree(devId);
                    if (matched)
                        break;
                }
            }
        }
    }

    // Fallback to SystemParametersInfoW if IDesktopWallpaper returned empty.
    if (wallpaperPath.empty()) {
        wchar_t buf[MAX_PATH * 2] {};
        if (::SystemParametersInfoW(SPI_GETDESKWALLPAPER, static_cast<UINT>(std::size(buf)), buf, 0) && buf[0])
            wallpaperPath = buf;
    }

    BaseWallpaper base;
    base.monitorRect = monRect;
    base.width = dstW;
    base.height = dstH;
    if (!decodeImageToCanvas(wallpaperPath, pos, bgColor, dstW, dstH, base.pixels))
        fillSolidColor(base.pixels, dstW, dstH, bgColor);

    auto [ins, _] = m_baseWallpapers.insert_or_assign(hMon, std::move(base));
    return &ins->second;
}

std::shared_ptr<const BlurredBackdrop> WallpaperBlurCache::buildForMonitor(HMONITOR hMon, const RECT& monRect, int blurStrength)
{
    const BaseWallpaper* base = ensureBaseForMonitor(hMon, monRect);
    if (!base || base->pixels.empty())
        return nullptr;

    auto result = std::make_shared<BlurredBackdrop>();
    result->id = m_nextId++;
    result->monitorRect = base->monitorRect;
    result->width = base->width;
    result->height = base->height;
    result->blurStrength = blurStrength;
    result->pixels = base->pixels;

    // Map blurStrength 1..100 -> box radius 1..20 px at half-res (3 passes ~= 2..42 px Gaussian at full-res).
    const int radius = std::max(1, static_cast<int>(std::lround(static_cast<double>(blurStrength) * 0.20)));
    blurBgra32(result->pixels.data(), result->width, result->height, radius);
    return result;
}

} // namespace deskbox
