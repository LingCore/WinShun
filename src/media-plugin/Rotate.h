#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace ws::mediadec {

inline void rotateBgra(const std::uint8_t* src, int srcW, int srcH, int srcStride,
    std::uint8_t* dst, int dstW, int dstH, int dstStride, int degrees)
{
    const auto* s32 = reinterpret_cast<const std::uint32_t*>(src);
    const int sPitch = srcStride / 4;
    auto* d32 = reinterpret_cast<std::uint32_t*>(dst);
    const int dPitch = dstStride / 4;

    if (degrees == 90 || degrees == 270) {
        // Work on a strip of source rows at a time. Adjacent columns
        // reuse their cache lines and each destination write is contiguous.
        constexpr int strip = 32;
        for (int top = 0; top < srcH; top += strip) {
            const int bottom = std::min(srcH, top + strip);
            for (int x = 0; x < srcW; ++x) {
                if (degrees == 90) {
                    auto* out = d32 + x * dPitch + (srcH - bottom);
                    for (int y = bottom - 1; y >= top; --y)
                        *out++ = s32[y * sPitch + x];
                } else {
                    auto* out = d32 + (srcW - 1 - x) * dPitch + top;
                    for (int y = top; y < bottom; ++y)
                        *out++ = s32[y * sPitch + x];
                }
            }
        }
    } else if (degrees == 180) {
        for (int y = 0; y < srcH; ++y)
            for (int x = 0; x < srcW; ++x)
                d32[(srcH - 1 - y) * dPitch + (srcW - 1 - x)] = s32[y * sPitch + x];
    } else {
        for (int y = 0; y < std::min(srcH, dstH); ++y)
            std::memcpy(dst + static_cast<std::size_t>(y) * dstStride,
                src + static_cast<std::size_t>(y) * srcStride, static_cast<std::size_t>(std::min(srcW, dstW)) * 4);
    }
}

} // namespace ws::mediadec
