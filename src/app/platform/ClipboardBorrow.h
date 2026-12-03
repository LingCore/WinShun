#pragma once

// Win顺 borrows the clipboard for a moment (selected_text with `copy`, 0.42.0:
// Ctrl+C pressed in the program in front, the words read, what was there put
// back): the watcher defers reads until end(), then ignores only the sequence
// produced by the borrow, or zero if it left another copy alone. Any
// thread; for the whole process (there is one clipboard).

#include <windows.h>

#include <atomic>

namespace ws::clipboard_borrow {

inline std::atomic<int> g_borrowing {0};
inline std::atomic<DWORD> g_borrowedThrough {0}; // the sequence number the last borrow ended at

inline void begin()
{
    ++g_borrowing;
}

inline void end(DWORD sequence)
{
    g_borrowedThrough = sequence;
    --g_borrowing;
}

inline bool active()
{
    return g_borrowing.load() > 0;
}

// Whether a completed borrow produced this sequence.
inline bool borrowed(DWORD sequence)
{
    const DWORD through = g_borrowedThrough.load();
    return through != 0 && sequence == through;
}

} // namespace ws::clipboard_borrow
