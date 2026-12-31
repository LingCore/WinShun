#pragma once

// The taskbar extension accepts two bounded lines and a pair of style indices.
// No Qt, paths, XAML markup, scripts or reminder data cross this boundary.
#include <windows.h>
#include <cstdint>

namespace ws::calendar::link {
// Explorer can still have the previous version loaded after a plugin update.
// Match the class and receiver to the implementation of the input handlers.
inline constexpr CLSID clockClass {0x01a2c5b4, 0xc925, 0x7d62, {0x98, 0x51, 0xd4, 0x28, 0x66, 0x91, 0x4b, 0x31}};
inline constexpr wchar_t receiver[] = L"WinShun.Clock.Xaml.11";
enum class Gesture : WPARAM { Tap, Context, DoubleTap, NotificationCenter };
inline constexpr wchar_t sender[] = L"WinShun.Calendar.1";
inline constexpr UINT clicked = WM_APP + 67;
inline constexpr UINT status = WM_APP + 68;
inline constexpr UINT tipStatus = WM_APP + 69;
inline constexpr UINT approach = WM_APP + 70;
inline constexpr UINT layoutInfo = WM_APP + 71;
inline constexpr ULONG_PTR format = 0x57434331;
struct Face {
    wchar_t time[96] {};
    wchar_t date[96] {};
    int font = 0;
    int tone = 0;
    bool valid() const noexcept
    {
        auto clean = [](const wchar_t (&buf)[96]) noexcept {
            if (buf[95] != 0)
                return false;
            int breaks = 0;
            for (const wchar_t* p = buf; *p; ++p) {
                if (*p == L'\n') {
                    if (++breaks > 2)
                        return false;
                } else if (*p < 0x20) {
                    return false;
                }
            }
            return true;
        };
        return time[0] && clean(time) && clean(date) && font >= 0 && font <= 2 && tone >= 0 && tone <= 2;
    }
    bool operator==(const Face&) const = default;
};
struct Watchdog {
    ULONGLONG sentAt = 0;
    bool waiting = false;
    void sent(ULONGLONG now) noexcept
    {
        if (!waiting) {
            sentAt = now;
            waiting = true;
        }
    }
    void acked() noexcept
    {
        waiting = false;
        sentAt = 0;
    }
    void reset() noexcept { acked(); }
    bool timedOut(ULONGLONG now, ULONGLONG limitMs = 10000) const noexcept
    {
        return waiting && now >= sentAt && (now - sentAt) > limitMs;
    }
};
struct DismissGuard {
    ULONGLONG hiddenAt = 0;
    void noteFocusHide(ULONGLONG now) noexcept { hiddenAt = now; }
    void clear() noexcept { hiddenAt = 0; }
    bool shouldSuppressOpen(ULONGLONG now, ULONGLONG windowMs = 300) const noexcept
    {
        return hiddenAt != 0 && now >= hiddenAt && (now - hiddenAt) <= windowMs;
    }
};
inline bool named(HWND window, const wchar_t* name)
{
    wchar_t buffer[80] {};
    return window && GetClassNameW(window, buffer, 80) && wcscmp(buffer, name) == 0;
}
} // namespace ws::calendar::link
