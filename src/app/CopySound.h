#pragma once

#include <chrono>
#include <optional>

namespace ws {

// 复制提示音 (website feedback 4a4934e4): a soft pop as something is copied,
// for whoever wants to hear that the copy was taken. Off unless turned on
// ([Clipboard] CopySound); Windows' 系统声音 volume sets how loud it is.
class CopySound {
public:
    using Clock = std::chrono::steady_clock;

    // Nobody has typed or clicked for this long: a program wrote the clipboard
    // on its own. A copy a program takes a moment to hand over (a large
    // picture) is still within it.
    static constexpr std::chrono::seconds kUnattended {5};
    // A program that writes the clipboard twice for one copy is heard once.
    static constexpr std::chrono::milliseconds kAgain {300};

    // A copy was just taken, the user's last key or click `idle` ago: whether
    // it is to be heard.
    bool due(std::chrono::milliseconds idle, Clock::time_point now = Clock::now())
    {
        if (idle > kUnattended || (m_last && now - *m_last < kAgain))
            return false;
        m_last = now;
        return true;
    }

    static std::chrono::milliseconds userIdle(); // since the last key or click
    static void play(); // does not wait for the sound to end

private:
    std::optional<Clock::time_point> m_last;
};

} // namespace ws
