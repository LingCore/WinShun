#pragma once

#include <QColor>

#include <windows.h>

namespace ws::win {

// A frame in the accent colour over a file another program has selected:
// the one File Explorer selects as the launcher's rows are gone through
// (GitHub #548). Explorer, behind the launcher, shows its selection in the
// pale grey of a window not in front; this says which file it is.
//
// A window of its own, layered and transparent to the mouse, never active,
// not in Alt+Tab: just above the window the file is in, so the launcher
// and any window in front of that one stay over it. Drawn in device pixels
// for the monitor it is on: a line of one pixel at 100 %, rounded as
// Windows 11 rounds Explorer's selection, square on Windows 10, and nothing
// inside it (selectionMarkPicture: GitHub #556).
// GUI thread only.
class SelectionMark {
public:
    SelectionMark() = default;
    ~SelectionMark();
    SelectionMark(const SelectionMark&) = delete;
    SelectionMark& operator=(const SelectionMark&) = delete;

    // Over `bounds` (screen pixels), just above the top-level window `over`:
    // shown, or moved there.
    void show(const RECT& bounds, HWND over);
    void hide();
    bool shown() const { return m_shown; }
    HWND window() const { return m_window; } // probes only

private:
    void draw(POINT at, SIZE size, UINT dpi, QColor accent);

    HWND m_window = nullptr;
    bool m_shown = false;
    // What is drawn now: drawn again only when one of them changes.
    SIZE m_size {};
    UINT m_dpi = 0;
    QRgb m_accent = 0;
};

} // namespace ws::win
