#pragma once

// The taskbar extension accepts two bounded lines and a pair of style indices.
// No Qt, paths, XAML markup, scripts or reminder data cross this boundary.
#include <windows.h>
#include <cstdint>

namespace ws::calendar::link {
// Explorer can still have the previous version loaded after a plugin update.
// Match the class and receiver to the implementation of the input handlers.
inline constexpr CLSID clockClass {0x01a2c5b4, 0xc925, 0x7d62, {0x98, 0x51, 0xd4, 0x28, 0x66, 0x91, 0x4b, 0x33}};
inline constexpr wchar_t receiver[] = L"WinShun.Clock.Xaml.13";
enum class Gesture : WPARAM { Tap, Context, DoubleTap, NotificationCenter };
inline constexpr wchar_t sender[] = L"WinShun.Calendar.1";
inline constexpr UINT clicked = WM_APP + 67;
inline constexpr UINT status = WM_APP + 68;
// status carries the active count and, only when zero, the failing stage.
// LPARAM preserves the HRESULT. An empty tree or detached root need not throw.
enum class Stage : WORD { Unknown, Subscribe, Find, Detached, Apply };
struct NativeResult {
    Stage stage;
    HRESULT code;
    WORD active = 0;

    NativeResult(HRESULT subscription, HRESULT lookup)
        : stage(FAILED(subscription) ? Stage::Subscribe : Stage::Find)
        , code(FAILED(subscription) ? subscription : lookup)
    {
    }
    void applied(bool ok, HRESULT hr)
    {
        if (ok)
            ++active;
        else if (FAILED(hr)) {
            stage = Stage::Apply;
            code = hr;
        } else if (stage != Stage::Apply && stage != Stage::Subscribe) {
            stage = Stage::Detached;
            code = S_OK;
        }
    }
    WPARAM packed() const { return active ? WPARAM(active) : MAKEWPARAM(0, static_cast<WORD>(stage)); }
};

// Only the taskbar thread advances the retry budget. A pending or successful
// subscription must never be started again as a result of a clock refresh.
struct SubscriptionRetry {
    int retries = 0;
    ULONGLONG next = 0;
    bool due(HRESULT hr, ULONGLONG now)
    {
        if (retries >= 2 || (hr != E_UNEXPECTED && hr != E_FAIL && hr != HRESULT_FROM_WIN32(ERROR_TIMEOUT)
                && hr != HRESULT_FROM_WIN32(ERROR_NOT_READY) && hr != RPC_E_SERVERCALL_RETRYLATER))
            return false;
        if (!next)
            next = now + (retries ? 2000 : 1000);
        if (now < next)
            return false;
        next = 0;
        ++retries;
        return true;
    }
};
inline constexpr UINT tipStatus = WM_APP + 69;
inline constexpr UINT approach = WM_APP + 70;
inline constexpr UINT layoutInfo = WM_APP + 71;
inline constexpr ULONG_PTR format = 0x57434331;
struct Face {
    wchar_t time[96] {};
    wchar_t date[96] {};
    int font = 0;
    int tone = 0;
    int align = 0;
    bool valid() const noexcept
    {
        auto clean = [](const wchar_t (&buf)[96]) noexcept {
            if (buf[95] != 0)
                return false;
            int breaks = 0;
            for (const wchar_t* p = buf; *p; ++p) {
                if (*p == L'\n') {
                    if (++breaks > 2)
                        return false;
                } else if (*p < 0x20) {
                    return false;
                }
            }
            return true;
        };
        return time[0] && clean(time) && clean(date) && font >= 0 && font <= 2 && tone >= 0 && tone <= 2
            && align >= 0 && align <= 1;
    }
    bool operator==(const Face&) const = default;
};
struct ConnectOutcome {
    HRESULT hr = E_FAIL;
    bool touchedShell = false;
    int slot = 0;
};
struct ConnectGuard {
    bool blocked = false;
    bool crashBlocked = false;
    bool touchedLastShell = false;
    int quickRestarts = 0;
    int transientRetries = 0;
    ULONGLONG startedAt = 0;

    static constexpr bool isTransient(HRESULT hr) noexcept
    {
        return hr == HRESULT_FROM_WIN32(ERROR_NOT_READY)
            || hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)
            || hr == E_FAIL
            || hr == E_PENDING
            || hr == RPC_E_DISCONNECTED
            || hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE);
    }

    int onConnectFailed(HRESULT hr, bool touchedShell) noexcept
    {
        if (touchedShell)
            touchedLastShell = true;
        if (isTransient(hr) && transientRetries < 4) {
            static constexpr int kBackoffMs[] = {2000, 4000, 8000, 12000};
            return kBackoffMs[transientRetries++];
        }
        blocked = true;
        return 0;
    }

    void onConnected(bool touchedShell) noexcept
    {
        if (touchedShell)
            touchedLastShell = true;
        blocked = false;
        transientRetries = 0;
    }

    bool onShellChanged(ULONGLONG now) noexcept
    {
        if (touchedLastShell && startedAt && now >= startedAt && (now - startedAt) < 60000) {
            if (++quickRestarts >= 2) {
                crashBlocked = true;
                blocked = true;
                return false;
            }
        } else {
            quickRestarts = 0;
        }
        touchedLastShell = false;
        transientRetries = 0;
        if (!crashBlocked)
            blocked = false;
        return !crashBlocked;
    }

    bool onTaskbarCreated() noexcept
    {
        if (crashBlocked)
            return false;
        blocked = false;
        transientRetries = 0;
        return true;
    }

    void onUserApplied(bool enabled) noexcept
    {
        if (!enabled) {
            blocked = false;
            crashBlocked = false;
            touchedLastShell = false;
            quickRestarts = 0;
            transientRetries = 0;
            startedAt = 0;
            return;
        }
        if (!crashBlocked) {
            blocked = false;
            transientRetries = 0;
        }
    }
};
struct Watchdog {
    ULONGLONG sentAt = 0;
    bool waiting = false;
    void sent(ULONGLONG now) noexcept
    {
        if (!waiting) {
            sentAt = now;
            waiting = true;
        }
    }
    void acked() noexcept
    {
        waiting = false;
        sentAt = 0;
    }
    void reset() noexcept { acked(); }
    bool timedOut(ULONGLONG now, ULONGLONG limitMs = 10000) const noexcept
    {
        return waiting && now >= sentAt && (now - sentAt) > limitMs;
    }
};
struct DismissGuard {
    ULONGLONG hiddenAt = 0;
    void noteFocusHide(ULONGLONG now) noexcept { hiddenAt = now; }
    void clear() noexcept { hiddenAt = 0; }
    bool shouldSuppressOpen(ULONGLONG now, ULONGLONG windowMs = 300) const noexcept
    {
        return hiddenAt != 0 && now >= hiddenAt && (now - hiddenAt) <= windowMs;
    }
};
inline bool named(HWND window, const wchar_t* name)
{
    wchar_t buffer[80] {};
    return window && GetClassNameW(window, buffer, 80) && wcscmp(buffer, name) == 0;
}
} // namespace ws::calendar::link
