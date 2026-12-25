#pragma once

#include "FocusWatch.h"
#include "Matcher.h"
#include "UiaScanner.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace winfind {

// Visual tokens synced from WinShun's appearance() / nativeLook.
struct Look {
    bool dark = false;
    bool rounded = true;
    Lang lang = Lang::Zh;
    bool highlight = true;
    float uiScale = 1.f; // compact 0.92, standard 1.0, comfortable 1.1
    std::wstring fontFamily; // empty -> Segoe UI (en/ru) or Microsoft YaHei UI (zh)

    // 0xAARRGGBB; 0 falls back to built-in light/dark palette.
    std::uint32_t background = 0;
    std::uint32_t layer = 0;
    std::uint32_t windowEdge = 0;
    std::uint32_t divider = 0;
    std::uint32_t text = 0;
    std::uint32_t subtext = 0;
    std::uint32_t faint = 0;
    std::uint32_t hover = 0;
    std::uint32_t tagFill = 0;
    std::uint32_t accent = 0;
    std::uint32_t accentFill = 0;
    std::uint32_t accentText = 0;
};

// Parse "#RRGGBB" or "#AARRGGBB" into 0xAARRGGBB (0 if invalid).
std::uint32_t parseArgb(std::string_view hex) noexcept;

// Snapshot and offscreen software renderer using the exact same Direct2D + DirectWrite
// layout and paint code as the live popup (used by tests and DPI visual inspection).
struct PopupSnapshot {
    Look look;
    UINT dpi = 96;
    Mode mode = Mode::Window;
    Filter filter = Filter::All;
    bool scanning = false;
    bool elevatedBlocked = false;
    bool dwmRounded = true;
    std::wstring query;
    std::vector<Target> targets;
    std::vector<Match> matches;
    int selectedRow = 0;
    int hoverRow = -1;
    int scrollTop = 0;
};

struct RenderedImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> bgra; // width * height * 4 (B, G, R, A)
    // Exposed layout metrics for automated non-overlap / non-clipping checks.
    RECT modePillRect {};
    RECT editRect {};
    std::vector<RECT> chipRects;
    bool emptyTextClipped = false;
};

RenderedImage renderPopupSnapshot(const PopupSnapshot& snap);

// Dedicated UI-thread popup controller (Direct2D software rendering + DirectWrite +
// native Win32 Edit for full IME/TSF support + HighlightMark real-time overlay).
class PopupController {
public:
    struct Callbacks {
        std::function<void(bool open)> popupStateChanged;
        std::function<void(HWND root, HWND control, const std::vector<KeyStroke>&)> giveBackKeys;
        std::function<void(std::string level, std::string msg)> log;
    };

    explicit PopupController(Callbacks callbacks);
    ~PopupController();

    PopupController(const PopupController&) = delete;
    PopupController& operator=(const PopupController&) = delete;

    // Thread-safe calls from any thread (posted to UI thread):
    void setLook(Look look);
    void openForList(TypedTrigger trigger);
    void appendBufferedKey(std::uint64_t requestId, std::wstring text, KeyStroke key);
    void openForWindow(HWND root, HWND focusedControl);
    void dismiss();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace winfind
