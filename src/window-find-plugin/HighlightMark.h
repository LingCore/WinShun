#pragma once

#include <windows.h>

#include <cstdint>

namespace winfind {

// Hollow accent-color highlight ring drawn directly above the target window
// (and below our popup) to pinpoint the currently highlighted list item, tab,
// button, or checkbox in real time. Uses UpdateLayeredWindow + Direct2D software
// rendering so idle memory stays minimal and the target text remains fully legible.
class HighlightMark {
public:
    HighlightMark() = default;
    ~HighlightMark();

    HighlightMark(const HighlightMark&) = delete;
    HighlightMark& operator=(const HighlightMark&) = delete;

    // Show or move the ring around `bounds` (screen pixels), stacked just above `over`.
    // `accentArgb` is 0xAARRGGBB (defaults to Windows accent blue when 0).
    void show(const RECT& bounds, HWND over, std::uint32_t accentArgb, bool rounded);
    void hide();

    bool visible() const noexcept { return m_visible; }
    HWND hwnd() const noexcept { return m_hwnd; }

private:
    bool ensureWindow();
    void render(POINT at, SIZE size, UINT dpi, std::uint32_t accentArgb, bool rounded);

    HWND m_hwnd = nullptr;
    bool m_visible = false;
    SIZE m_size {};
    UINT m_dpi = 0;
    std::uint32_t m_accent = 0;
    bool m_rounded = true;
};

} // namespace winfind
