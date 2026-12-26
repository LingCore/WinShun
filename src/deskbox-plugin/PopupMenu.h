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
    bool checked = false;
    bool enabled = true;
    bool danger = false;

    static MenuEntry sep() { return MenuEntry {.separator = true}; }
};

// Shows a themed modal popup menu anchored at `screenPt`, clamped within the
// monitor work area. Returns the chosen `MenuEntry::id` or 0 if dismissed.
int showThemedMenu(HWND owner, POINT screenPt, const Look& look, const std::vector<MenuEntry>& entries);

// Renders the themed menu offscreen into `surface` (used by --preview and tests).
bool renderThemedMenuPreview(Surface& surface, const Look& look, UINT dpi, const std::vector<MenuEntry>& entries, int hoverIndex = -1);

} // namespace deskbox
