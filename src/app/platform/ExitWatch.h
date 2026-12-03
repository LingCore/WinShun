#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>

namespace ws {

// The last say over a way out that does not end (main). The teardown may
// wait for something that never comes back: on 2026-12-03 an icon lookup
// stuck in Windows' thumbnail cache, behind a hung Explorer window, kept
// Qt's image thread busy, and the App's destructor waited for that thread
// for ever. That copy went on holding the instance mutex, so starting Win顺
// again only handed it a command, and a restart asked for never came.
//
// arm() once the event loop has ended, done() when the teardown is over.
// When done() has not come within the bound, `cutShort` runs on the watch's
// own thread (in main: write the settings, let the mutex go, start the copy
// asked for, end the process). Only one of the two goes on: a done() after
// that waits for `cutShort` and returns false.
class ExitWatch {
public:
    ExitWatch() = default;
    ExitWatch(const ExitWatch&) = delete;
    ExitWatch& operator=(const ExitWatch&) = delete;
    ~ExitWatch() { done(); }

    void arm(std::chrono::milliseconds bound, std::function<void()> cutShort)
    {
        m_state.store(State::Armed);
        m_thread = std::jthread([this, bound, cutShort = std::move(cutShort)](std::stop_token stop) {
            std::mutex mutex;
            std::condition_variable_any wake;
            std::unique_lock lock(mutex);
            wake.wait_for(lock, stop, bound, [] { return false; }); // until done() or the bound
            State armed = State::Armed;
            if (stop.stop_requested() || !m_state.compare_exchange_strong(armed, State::CutShort))
                return; // done() came in time
            cutShort();
        });
    }

    // False when the bound had passed and `cutShort` has run instead (in
    // Win顺 it ends the process, so this does not return there).
    bool done()
    {
        const bool inTime = m_state.exchange(State::Done) != State::CutShort;
        m_thread.request_stop();
        if (m_thread.joinable())
            m_thread.join();
        return inTime;
    }

private:
    enum class State : unsigned char { Idle, Armed, CutShort, Done };
    std::atomic<State> m_state {State::Idle};
    std::jthread m_thread;
};

} // namespace ws
