#pragma once

#include <windows.h>

namespace ws::hotkeycheck {

// What became of a RegisterHotKey registration after a long break (sleep,
// hibernation). The registration is Windows', not ours: a program only learns
// that one is gone when its keys stop coming (GitHub #736: Alt+Space did
// nothing after the computer woke, the tray icon still worked).
enum class State {
    Held, // registered all along; registered again as it was
    Restored, // had gone, and the keys were free: registered again
    Taken, // had gone, and another program holds the keys now
};

// UnregisterHotKey succeeds only for a hotkey `window` still has under `id`:
// that is how a registration that is still there is told from one that is
// gone, and registering again puts it back either way. Same thread as the
// window's other hotkey calls, `modifiers` as it was registered.
inline State recheck(HWND window, int id, UINT modifiers, UINT vk, DWORD* error = nullptr)
{
    const bool had = ::UnregisterHotKey(window, id) != FALSE;
    if (::RegisterHotKey(window, id, modifiers, vk))
        return had ? State::Held : State::Restored;
    if (error)
        *error = ::GetLastError();
    return State::Taken;
}

} // namespace ws::hotkeycheck
