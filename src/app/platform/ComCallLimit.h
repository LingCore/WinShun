#pragma once

#include <windows.h>

#include <objbase.h>

#include <atomic>
#include <chrono>

namespace ws {

// While one lives, the calls its thread makes into COM objects of other
// threads and programs are given up after `limit`: such a call waits on the
// other side for as long as that takes, and a File Explorer window that is
// busy (a network folder, a slow extension) held a worker for good. The call
// waiting then comes back failed (RPC_E_CALL_CANCELED) about a second later:
// Windows gives the other side that long, and with no time given it only
// asks and the call still waits (measured: 20 s, till the other side woke).
// So does each call made after that, another second each: passed() tells the
// caller to stop asking.
//
// By COM's call cancellation (CoEnableCallCancellation, CoCancelCall from a
// timer: The Old New Thing, 2021-01-22). It slows the thread's marshaled
// calls while enabled, so one is made for a few calls and let go. From a
// single-threaded apartment and from the multithreaded one alike
// (tst_shelllaunch comCallLimit). The thread needs COM.
class ComCallLimit {
public:
    explicit ComCallLimit(std::chrono::milliseconds limit)
        : m_thread(::GetCurrentThreadId())
        , m_enabled(SUCCEEDED(::CoEnableCallCancellation(nullptr)))
    {
        if (!m_enabled)
            return;
        m_timer = ::CreateThreadpoolTimer(&ComCallLimit::fire, this, nullptr);
        if (!m_timer)
            return;
        ULARGE_INTEGER due {};
        due.QuadPart = static_cast<ULONGLONG>(-(static_cast<LONGLONG>(limit.count()) * 10'000)); // relative, 100 ns
        FILETIME at {due.LowPart, due.HighPart};
        // Again every so often: only the call waiting at that moment is given
        // up, and the next may wait on the same window.
        ::SetThreadpoolTimer(m_timer, &at, kAgainMs, 0);
    }

    ~ComCallLimit()
    {
        if (m_timer) {
            ::SetThreadpoolTimer(m_timer, nullptr, 0, 0);
            ::WaitForThreadpoolTimerCallbacks(m_timer, TRUE);
            ::CloseThreadpoolTimer(m_timer);
        }
        if (m_enabled)
            ::CoDisableCallCancellation(nullptr);
    }

    ComCallLimit(const ComCallLimit&) = delete;
    ComCallLimit& operator=(const ComCallLimit&) = delete;

    // The limit has passed: what was asked since may have been given up.
    bool passed() const noexcept { return m_passed.load(); }

private:
    static constexpr DWORD kAgainMs = 50;
    static constexpr ULONG kForceAfterSeconds = 1;

    static void CALLBACK fire(PTP_CALLBACK_INSTANCE, PVOID context, PTP_TIMER)
    {
        auto* self = static_cast<ComCallLimit*>(context);
        self->m_passed = true;
        if (self->m_cancelling.exchange(true))
            return; // the one before is still at it
        ::CoCancelCall(self->m_thread, kForceAfterSeconds); // no call waiting just now: an error, and nothing else
        self->m_cancelling = false;
    }

    const DWORD m_thread;
    const bool m_enabled;
    PTP_TIMER m_timer = nullptr;
    std::atomic<bool> m_passed {false};
    std::atomic<bool> m_cancelling {false};
};

} // namespace ws
