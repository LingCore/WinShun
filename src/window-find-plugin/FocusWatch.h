#pragma once

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace winfind {

struct WatchConfig {
    bool listTyping = true;
    bool paused = false;
    std::vector<std::wstring> excluded;
};

struct KeyStroke {
    UINT vk = 0;
    UINT scanCode = 0;
    bool shift = false;
    bool altGr = false;
};

struct TypedTrigger {
    HWND root = nullptr;
    HWND control = nullptr;
    std::wstring text; // translated initial character(s)
    KeyStroke key;
    std::uint64_t requestId = 0;
};

struct LastWindow {
    HWND root = nullptr;
    HWND focus = nullptr;
    DWORD pid = 0;
};

// Watches foreground and focus changes asynchronously (`EVENT_SYSTEM_FOREGROUND` +
// `EVENT_OBJECT_FOCUS`). Installs a low-level keyboard hook ONLY while keyboard
// focus rests inside an eligible classic list/tree control (zero idle hook overhead
// in games, browsers, editors, or ordinary windows).
class FocusWatch {
public:
    using OnListTyped = std::function<void(TypedTrigger)>;
    using OnBufferedKey = std::function<void(std::uint64_t requestId, std::wstring text, KeyStroke key)>;

    explicit FocusWatch(OnListTyped onTyped, OnBufferedKey onBuffered = {});
    ~FocusWatch();

    FocusWatch(const FocusWatch&) = delete;
    FocusWatch& operator=(const FocusWatch&) = delete;

    void configure(WatchConfig config);
    // While our popup window is visible, suspend hook and ignore our window in lastExternal().
    void setPopupOpen(bool open);
    // Replay the captured key(s) back to the originating control when the list turned out
    // to be empty or skipped (e.g. a massive virtual list).
    void giveBack(HWND root, HWND control, const std::vector<KeyStroke>& keys);

    // Most recent non-WinShun, non-self foreground window (used when triggered via
    // the WinShun launcher command while WinShun itself holds foreground).
    LastWindow lastExternal() const;

    // Inspect the current foreground window right now (for global hotkey invocation).
    LastWindow currentTarget() const;

    // Whether the current process has Administrator (High IL) token.
    static bool ownProcessElevated();

    // Whether `pid` runs at a higher integrity level than our own process (UIPI blocks access).
    static bool isHigherIntegrity(DWORD pid);

private:
    static void CALLBACK eventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD thread, DWORD time);
    static LRESULT CALLBACK keyboardProc(int code, WPARAM wParam, LPARAM lParam);

    void threadMain();
    void refreshState();
    void setHooked(bool want);
    bool handleKey(WPARAM message, const KBDLLHOOKSTRUCT& ev);
    bool isEligibleList(HWND root, HWND focus, DWORD pid) const;
    void recordExternal(HWND root, HWND focus, DWORD pid);

    OnListTyped m_onTyped;
    OnBufferedKey m_onBuffered;

    mutable std::mutex m_cfgMutex;
    WatchConfig m_config;

    mutable std::mutex m_lastMutex;
    LastWindow m_lastExternal;

    std::atomic<DWORD> m_threadId {0};
    std::atomic<bool> m_popupOpen {false};
    std::atomic<std::uint64_t> m_nextRequest {0};

    // Accessed only on the watcher thread.
    HHOOK m_hook = nullptr;
    HWND m_armedRoot = nullptr;
    HWND m_armedControl = nullptr;
    std::array<bool, 256> m_swallowedVks {};
    bool m_capsDown = false;
    // Brief handoff buffer while the popup is opening so rapid 2nd/3rd keys never leak.
    std::uint64_t m_bufferRequest = 0;
    ULONGLONG m_bufferUntil = 0;

    std::thread m_thread;
};

} // namespace winfind
