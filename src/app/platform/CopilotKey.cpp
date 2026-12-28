#include "CopilotKey.h"

#include "KeyboardHook.h"
#include "KeyListener.h"

#include <latch>
#include <optional>

namespace ws {

namespace {

thread_local CopilotKey* t_copilot = nullptr;
thread_local std::optional<KeyboardRawInputAside> t_aside;

void checkFront()
{
    DWORD process = 0;
    ::GetWindowThreadProcessId(::GetForegroundWindow(), &process);
    // Only our own foreground windows conflict with the low-level hook.
    // Keep the regular Raw Input path everywhere else.
    if (process != ::GetCurrentProcessId())
        t_aside.reset();
    else if (!t_aside)
        t_aside.emplace(&keyboardhook::logRawInput);
}

} // namespace

CopilotKey::CopilotKey(std::function<void(DWORD)> pressed)
    : m_pressed(std::move(pressed))
{
    std::latch ready(1);
    m_thread = std::jthread([this, &ready] {
        t_copilot = this;
        MSG msg;
        ::PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        m_threadId = ::GetCurrentThreadId();
        ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        const HWINEVENTHOOK front = ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
            nullptr, &frontChanged, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (!front) {
            m_error = ::GetLastError();
            ready.count_down();
            return;
        }
        checkFront();
        const HHOOK hook = ::SetWindowsHookExW(WH_KEYBOARD_LL, &keyboardProc, ::GetModuleHandleW(nullptr), 0);
        if (!hook)
            m_error = ::GetLastError();
        ready.count_down();
        if (hook) {
            while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
                ::DispatchMessageW(&msg);
            ::UnhookWindowsHookEx(hook);
        }
        ::UnhookWinEvent(front);
        t_aside.reset();
    });
    ready.wait();
}

CopilotKey::~CopilotKey()
{
    if (!m_error)
        ::PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
    m_thread.join();
}

void CALLBACK CopilotKey::frontChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
{
    checkFront();
}

LRESULT CALLBACK CopilotKey::keyboardProc(int code, WPARAM message, LPARAM data)
{
    if (code != HC_ACTION)
        return ::CallNextHookEx(nullptr, code, message, data);
    const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
    auto& self = *t_copilot;
    // A remapper further along the chain keeps a press it took.
    const LRESULT next = ::CallNextHookEx(nullptr, code, message, data);
    if (event.vkCode == VK_F23 && !isOwnInput(event.dwExtraInfo) && (!next || self.m_key.taken)) {
        const bool down = (event.flags & LLKHF_UP) == 0;
        const Action action = self.m_key.event(event.vkCode, down, keyboardhook::heldModifiers(), keyboardhook::held(VK_F23));
        if (action == Action::Open) {
            keyboardhook::sendMask(); // Win was not tapped alone: keep Start closed
            self.m_pressed(event.time);
        }
        if (action != Action::Pass)
            return 1;
    }
    if (!next && t_aside && !keyboardhook::numberHooks.load())
        KeyListener::hookedKey(event);
    return next;
}

} // namespace ws
