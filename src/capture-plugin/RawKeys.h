#pragma once

#include "GameGuard.h"
#include "KeyPresses.h"

#include <functional>
#include <vector>

#include <windows.h>

namespace ws::captureplugin {

// 再按一次 in a game (GameGuard.h's guardedKeysListened): the screenshot keys
// are not held as hotkeys there, or the game would not hear the first press;
// their presses are read from the keyboard's raw input instead, which only
// listens (no hook in front of the game's keys, nothing sent again) and takes
// nothing from anyone. A key held down repeats; only its first press counts.
// A message window of its own, for as long as it lives; one at a time in a
// process (raw input has one window per device kind).
class RawKeys {
public:
    // `pressed` runs on the thread that made this, from inside the window's
    // procedure: it should not do much, nor end this.
    using Pressed = std::function<void(int id, DWORD time)>;

    explicit RawKeys(Pressed pressed);
    ~RawKeys();
    RawKeys(const RawKeys&) = delete;
    RawKeys& operator=(const RawKeys&) = delete;

    bool active() const { return m_active; } // false: Windows said no (logged)
    void setKeys(std::vector<ListenedKey> keys);

private:
    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l);
    void input(const RAWKEYBOARD& key, DWORD time);

    Pressed m_pressed;
    HWND m_window = nullptr;
    bool m_active = false;
    std::vector<ListenedKey> m_keys;
    KeyPresses m_presses;
};

} // namespace ws::captureplugin
