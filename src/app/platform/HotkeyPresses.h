#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>

namespace ws {

// Whether a WM_HOTKEY is a press or the key's auto-repeat. MOD_NOREPEAT does
// not settle it: whenever any program registers or unregisters any hotkey,
// Windows forgets that the key is down, and its next repeat comes as a press
// (measured on Windows 11 26200). A hotkey that opens something by which
// another is registered so closed it again, and opened it, for as long as it
// was held: the drop pie holds Tab only while it is up.
//
// A press is a repeat until the key has been seen up since. That is looked at
// from a timer of the thread pool, so a thread busy opening a window does not
// miss the key let go and pressed again meanwhile; the events are compared by
// their own times (GetMessageTime). One key at a time: the last pressed is the
// one that repeats. Used by one thread.
class HotkeyPresses {
public:
    using KeyState = SHORT(WINAPI*)(int vk);

    explicit HotkeyPresses(KeyState keyState = ::GetAsyncKeyState)
        : m_keyState(keyState)
        , m_timer(::CreateThreadpoolTimer(&HotkeyPresses::look, this, nullptr))
    {
    }
    ~HotkeyPresses()
    {
        if (!m_timer)
            return;
        stop();
        ::CloseThreadpoolTimer(m_timer);
    }
    HotkeyPresses(const HotkeyPresses&) = delete;
    HotkeyPresses& operator=(const HotkeyPresses&) = delete;

    // `vk` told of at `time` (GetMessageTime): false for a repeat, to be passed over.
    bool press(UINT vk, std::uint32_t time)
    {
        if (m_timer && vk == m_vk && repeats(time)) {
            m_last = time;
            m_repeated = true;
            return false;
        }
        stop();
        m_vk = vk;
        m_last = time;
        m_repeated = false;
        m_up = false;
        if (m_timer) {
            FILETIME now {}; // at once, then every kLookMs
            ::SetThreadpoolTimer(m_timer, &now, kLookMs, 0);
        }
        return true;
    }

private:
    static constexpr DWORD kLookMs = 10;
    // The keyboard delay is 250 ms at the least in Windows' settings, a good
    // deal less with some tools: sooner than this after a press is the next one.
    static constexpr std::int32_t kSoonestRepeatMs = 120;
    // A key Windows has as down for good (its release was lost) works again
    // after this long without a word of it.
    static constexpr std::int32_t kForgetMs = 1500;

    static std::int32_t since(std::uint32_t then, std::uint32_t now) noexcept
    {
        return static_cast<std::int32_t>(now - then);
    }

    bool repeats(std::uint32_t time) const noexcept
    {
        if (m_up && since(m_upAt, time) >= 0)
            return false;
        const std::int32_t gap = since(m_last, time);
        return gap < kForgetMs && (m_repeated || gap >= kSoonestRepeatMs);
    }

    void stop()
    {
        if (!m_timer)
            return;
        ::SetThreadpoolTimer(m_timer, nullptr, 0, 0);
        ::WaitForThreadpoolTimerCallbacks(m_timer, TRUE);
    }

    static void CALLBACK look(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER timer)
    {
        auto* self = static_cast<HotkeyPresses*>(context);
        const auto now = static_cast<std::uint32_t>(::GetTickCount());
        if (self->m_up || (self->m_keyState(static_cast<int>(self->m_vk)) < 0 && since(self->m_last, now) < kForgetMs))
            return;
        self->m_upAt = now;
        self->m_up = true;
        ::SetThreadpoolTimer(timer, nullptr, 0, 0);
    }

    KeyState m_keyState;
    PTP_TIMER m_timer;
    UINT m_vk = 0; // written only while the timer is stopped
    bool m_repeated = false; // its last word was a repeat: the next may come any moment
    std::atomic<std::uint32_t> m_last {0}; // when it was last told of
    std::atomic<std::uint32_t> m_upAt {0};
    std::atomic<bool> m_up {false};
};

} // namespace ws