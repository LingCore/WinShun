#include "ReopenKey.h"

#include "Explorer.h"

#include <atomic>
#include <latch>
#include <thread>
#include <utility>

namespace tabs {

namespace {

constexpr wchar_t kClass[] = L"WinShun.ExplorerTabs.ReopenKey";
constexpr int kHotkey = 1;
constexpr UINT kFollow = WM_APP + 1; // look at the window in front again (the setting changed)
constexpr UINT_PTR kAgainTimer = 1;
// A window is told of as coming to the front a moment before it is there
// (docs/pitfalls: GetForegroundWindow() is often still the one before):
// looked at again this much later.
constexpr UINT kAgainMs = 120;

} // namespace

struct ReopenKey::Impl {
    std::function<void()> pressed;
    std::function<void(const std::string&)> log;
    std::thread thread;
    std::atomic<HWND> window {nullptr};
    std::atomic<bool> enabled {false};
    // The thread's own.
    bool held = false; // the hotkey is registered
    bool refused = false; // said once

    static inline thread_local Impl* t_self = nullptr;

    static bool explorerInFront(HWND front)
    {
        return front && isExplorerTop(::GetAncestor(front, GA_ROOT));
    }

    // The key is ours while `front` is a File Explorer window.
    void follow(HWND front)
    {
        const bool want = enabled && explorerInFront(front);
        if (want == held)
            return;
        const HWND own = window.load();
        if (!want) {
            ::UnregisterHotKey(own, kHotkey);
            held = false;
            return;
        }
        held = ::RegisterHotKey(own, kHotkey, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'T') != FALSE;
        if (!held && !std::exchange(refused, true) && log)
            log("Ctrl+Shift+T in File Explorer is taken by another program (error " + std::to_string(::GetLastError())
                + "): closed tabs are opened again from the keyword only");
    }

    static void CALLBACK onForeground(HWINEVENTHOOK, DWORD, HWND front, LONG, LONG, DWORD, DWORD)
    {
        Impl* self = t_self;
        if (!self)
            return;
        self->follow(front);
        ::SetTimer(self->window.load(), kAgainTimer, kAgainMs, nullptr);
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        Impl* self = t_self;
        switch (msg) {
        case WM_HOTKEY:
            if (self && wParam == kHotkey) {
                // Still File Explorer's: else the key was another program's, let go of for the next press.
                if (explorerInFront(::GetForegroundWindow()))
                    self->pressed();
                else
                    self->follow(::GetForegroundWindow());
            }
            return 0;
        case WM_TIMER:
            if (self && wParam == kAgainTimer) {
                ::KillTimer(hwnd, kAgainTimer);
                self->follow(::GetForegroundWindow());
            }
            return 0;
        case kFollow:
            if (self)
                self->follow(::GetForegroundWindow());
            return 0;
        case WM_DESTROY:
            ::PostQuitMessage(0);
            return 0;
        default:
            return ::DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    void run(std::latch& ready)
    {
        t_self = this;
        const HINSTANCE instance = ::GetModuleHandleW(nullptr);
        WNDCLASSEXW wc {sizeof wc};
        wc.lpfnWndProc = &Impl::proc;
        wc.hInstance = instance;
        wc.lpszClassName = kClass;
        ::RegisterClassExW(&wc);
        const HWND own = ::CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
        window = own;
        ready.count_down();
        if (!own)
            return;
        const HWINEVENTHOOK hook = ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &Impl::onForeground, 0,
            0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        follow(::GetForegroundWindow());
        MSG msg;
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
            ::DispatchMessageW(&msg);
        if (hook)
            ::UnhookWinEvent(hook);
        t_self = nullptr;
    }
};

ReopenKey::ReopenKey(std::function<void()> pressed, std::function<void(const std::string&)> log) : m(std::make_unique<Impl>())
{
    m->pressed = std::move(pressed);
    m->log = std::move(log);
    std::latch ready(1);
    m->thread = std::thread([this, &ready] { m->run(ready); });
    ready.wait();
}

ReopenKey::~ReopenKey()
{
    if (const HWND own = m->window.load())
        ::PostMessageW(own, WM_CLOSE, 0, 0); // DefWindowProc destroys it (and its hotkey), which ends the loop
    if (m->thread.joinable())
        m->thread.join();
}

void ReopenKey::setEnabled(bool enabled)
{
    m->enabled = enabled;
    if (const HWND own = m->window.load())
        ::PostMessageW(own, kFollow, 0, 0);
}

} // namespace tabs
