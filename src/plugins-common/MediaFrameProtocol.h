#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace ws::media {

// Shared memory layout between VideoView (host) and WinShunMediaDecode.exe
// (winshun.media plugin worker). Two BGRA32 slots allow tear-free double
// buffering; on Windows, pagefile-backed mappings only commit pages that are
// actually written, so a small preview window touches only a few megabytes.
inline constexpr std::uint32_t kFrameShmMagic = 0x57534D46u; // "WSMF"
inline constexpr std::uint32_t kFrameShmVersion = 1;
inline constexpr int kFrameMaxWidth = 3840;
inline constexpr int kFrameMaxHeight = 2160;
inline constexpr std::size_t kFrameHeaderBytes = 64;
inline constexpr std::size_t kFrameSlotBytes = static_cast<std::size_t>(kFrameMaxWidth) * kFrameMaxHeight * 4;
inline constexpr std::size_t kFrameShmBytes = kFrameHeaderBytes + kFrameSlotBytes * 2;

struct SharedFrameHeader {
    std::uint32_t magic;
    std::uint32_t version;
    std::atomic<std::uint32_t> slotState[2]; // 0 = free for decoder, 1 = ready for host
    std::uint32_t width[2];
    std::uint32_t height[2];
    std::uint32_t stride[2];
    double pts[2];
};

static_assert(sizeof(SharedFrameHeader) <= kFrameHeaderBytes);

inline std::uint8_t* frameSlotData(void* base, int slot) noexcept
{
    return static_cast<std::uint8_t*>(base) + kFrameHeaderBytes + static_cast<std::size_t>(slot) * kFrameSlotBytes;
}

inline const std::uint8_t* frameSlotData(const void* base, int slot) noexcept
{
    return static_cast<const std::uint8_t*>(base) + kFrameHeaderBytes + static_cast<std::size_t>(slot) * kFrameSlotBytes;
}

} // namespace ws::media
