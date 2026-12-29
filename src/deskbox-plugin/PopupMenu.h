// Win顺-themed Direct2D software popup menu for winshun.deskbox.
// Uses appearance.nativeLook menu tokens (menuBackground, menuHover, menuEdge,
// menuRadius, menuItemRadius, menuPadding) so menus match all 4 Win顺 themes
// in light & dark mode instead of flashing a bright classic Win32 menu.
#pragma once

#include "BoxRenderer.h"
#include "Look.h"

#include <windows.h>

#include <string>
#include <vector>

namespace deskbox {

struct MenuEntry {
    int id = 0; // 0 with separator == true -> divider line
    std::wstring text;
    std::wstring shortcut; // optional right-aligned hint
    bool separator = false;
    bool heading = false; // non-clickable muted section header
    bool checked = false;
    bool enabled = true;
    bool danger = false;
    PhIcon icon = PhIcon::None; // official Phosphor 2.1.2 Regular leading icon
    std::uint32_t swatchArgb = 0; // optional color dot (0xAARRGGBB) shown before text
    std::vector<MenuEntry> children; // optional 1-level cascading submenu

    static MenuEntry sep() { return MenuEntry {.separator = true}; }
    static MenuEntry section(std::wstring title) { return MenuEntry {.text = std::move(title), .heading = true, .enabled = false}; }
};

const wchar_t* openInFileManagerText(Lang lang);

struct ItemMenu {
    enum Command { kOpen = 1, kReveal, kCopyFile, kCopyPath, kRename, kTrash, kProperties, kSystemMenu };
    static std::vector<MenuEntry> entries(Lang lang, const RenderState& state, const FileEntry& entry);
};

// Computes the physical screen rect for a popup menu. When `anchorRect` is
// provided (e.g. a header button), the menu drops cleanly below `anchorRect`,
// right-aligned to `anchorRect->right` (flipping above `anchorRect->top` if
// near the bottom edge) so it never covers the entry button.
RECT placePopupMenuRect(POINT screenPt, const RECT* anchorRect, int menuW, int menuH, const RECT& work, UINT dpi) noexcept;

// Pure mouse-up dismissal policy for popup menus:
// Releasing the button that OPENED the menu (e.g. clicking the header '...' button,
// where the menu opens below the button while LBUTTON is still held) must keep the
// menu open; only a release outside AFTER pressing inside the menu dismisses it.
constexpr bool shouldDismissOnMouseUpOutside(bool sawMouseDownInsideMenu) noexcept
{
    return sawMouseDownInsideMenu;
}

// Shows a themed modal popup menu anchored at `screenPt` (or below `anchorRect`),
// clamped within the monitor work area. Returns the chosen `MenuEntry::id` or 0 if dismissed.
int showThemedMenu(HWND owner, POINT screenPt, const Look& look, const std::vector<MenuEntry>& entries,
    const RECT* anchorRect = nullptr);

// Renders the themed menu offscreen into `surface` (used by --preview and tests).
bool renderThemedMenuPreview(Surface& surface, const Look& look, UINT dpi, const std::vector<MenuEntry>& entries, int hoverIndex = -1);

// Renders a compact Win顺-themed hover tooltip (full filename + metadata) into `surface`.
bool renderThemedTooltip(Surface& surface, const Look& look, UINT dpi, const std::wstring& title, const std::wstring& detail);

// Non-activating click-through themed tooltip popup. Holds zero handles/RAM when hidden.
class HoverTooltip {
public:
    HoverTooltip() = default;
    HoverTooltip(const HoverTooltip&) = delete;
    HoverTooltip& operator=(const HoverTooltip&) = delete;
    ~HoverTooltip() { hide(); }

    void show(POINT anchorScreen, const Look& look, const std::wstring& title, const std::wstring& detail);
    void hide();

private:
    HWND m_hwnd = nullptr;
};

} // namespace deskbox
