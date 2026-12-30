#pragma once

// The taskbar extension accepts two bounded lines and a pair of style indices.
// No Qt, paths, XAML markup, scripts or reminder data cross this boundary.
#include <windows.h>
#include <cstdint>

namespace ws::calendar::link {
// Explorer can still have the previous version loaded after a plugin update.
// Match the class and receiver to the implementation of the input handlers.
inline constexpr CLSID clockClass {0x01a2c593, 0xa7ff, 0x7b85, {0x91, 0x24, 0xbe, 0x40, 0x34, 0x01, 0x69, 0x0e}};
inline constexpr wchar_t receiver[] = L"WinShun.Clock.Xaml.6";
enum class Gesture : WPARAM { Tap, Context, DoubleTap };
inline constexpr wchar_t sender[] = L"WinShun.Calendar.1";
inline constexpr UINT clicked = WM_APP + 67;
inline constexpr UINT status = WM_APP + 68;
inline constexpr UINT tipStatus = WM_APP + 69;
inline constexpr UINT approach = WM_APP + 70;
inline constexpr ULONG_PTR format = 0x57434331;
struct Face {
    wchar_t time[96] {};
    wchar_t date[96] {};
    int font = 0;
    int tone = 0;
    bool valid() const noexcept
    {
        return time[0] && time[95] == 0 && date[95] == 0 && font >= 0 && font <= 2 && tone >= 0 && tone <= 2;
    }
    bool operator==(const Face&) const = default;
};
inline bool named(HWND window, const wchar_t* name)
{
    wchar_t buffer[80] {};
    return window && GetClassNameW(window, buffer, 80) && wcscmp(buffer, name) == 0;
}
} // namespace ws::calendar::link
