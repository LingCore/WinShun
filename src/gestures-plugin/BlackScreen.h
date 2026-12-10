// 关闭屏幕 on a computer where turning the display off puts it all to sleep
// (Modern Standby, S0): what was playing stops (GitHub #636). There the
// screens go black instead and the computer runs on. A few words say so,
// then nothing; a key, a click, the wheel or the mouse moved brings the
// screen back. A window of its own, made, shown and closed on one thread
// (the engine's window thread).
#pragma once

#include <windows.h>

#include <optional>
#include <string>

namespace gestures {

class BlackScreen {
public:
    // Presses and moves this soon after it shows are the end of the gesture that asked for it.
    static constexpr ULONGLONG kSettleMs = 700;
    static constexpr int kWakeDistance = 12; // logical pixels the mouse moves to bring the screen back
    static constexpr UINT kWordsMs = 4000; // the words are there this long

    BlackScreen() = default;
    ~BlackScreen();
    BlackScreen(const BlackScreen&) = delete;
    BlackScreen& operator=(const BlackScreen&) = delete;

    // Whether turning the display off puts this computer to sleep.
    static bool displayOffSleeps();

    // `area` black (screen pixels), `lead` and `how` for a few seconds in the
    // middle of `words`, `scale` times 96 DPI. It does not take the keyboard:
    // the caller brings window() to the front. False: no window.
    bool show(const RECT& area, const RECT& words, std::wstring lead, std::wstring how, double scale);
    void close();
    [[nodiscard]] HWND window() const { return m_window; } // null: not shown

private:
    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam);
    void paint(HDC dc) const;

    HWND m_window = nullptr;
    RECT m_words {}; // in the window's own pixels
    std::wstring m_lead;
    std::wstring m_how;
    double m_scale = 1.0;
    ULONGLONG m_since = 0; // GetTickCount64 when it was shown
    std::optional<POINT> m_rest; // where the mouse rests
    bool m_wordsShown = false;
};

} // namespace gestures
