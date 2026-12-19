#include "KeyRouter.h"

#include "FolderViewHit.h"
#include "KeyListener.h" // KeyboardRawInputAside
#include "QtKeys.h"
#include "ThreadQos.h"

#include <QtLogging>

#include <algorithm>
#include <array>
#include <latch>
#include <utility>

namespace ws {

namespace {

// Low-level hooks and out-of-context events are called on the thread that set them.
thread_local KeyRouter* t_router = nullptr;

constexpr UINT kDrainMessage = WM_APP; // to the router's thread (drain); wParam: cap in ms
constexpr UINT kRefreshMessage = WM_APP + 1; // the search field was clicked
constexpr UINT kLoseHooksMessage = WM_APP + 2; // loseHooksForTest
constexpr UINT kStopMessage = WM_APP + 3; // leave GetMessageW ahead of WM_QUIT / timers
// A low-level hook that is no longer called says nothing: what is typed then
// goes to the program in front, and no key of the window works (GitHub #86).
// Windows is known to take out one that answers late (past
// LowLevelHooksTimeout: the thread starved, its pages on disk after an idle
// trim); Windows 10 22H2 and 11 did not after a dozen late answers
// (docs/pitfalls.md), but nothing would tell if they did. The hooks are
// looked at this often; input this long past their last call says they are
// out.
constexpr UINT kWatchMs = 250;
constexpr DWORD kDroppedMs = 500;
constexpr UINT kToUnicodeKeepState = 0x4; // ToUnicodeEx: leave the dead key state alone (Windows 10 1607)

bool held(int vk)
{
    return (::GetAsyncKeyState(vk) & 0x8000) != 0;
}

// Input `lastInput` (GetLastInputInfo) came well after the hooks' last call
// (GetTickCount, both; the clock's wrap included).
bool inputWentPast(DWORD lastInput, DWORD lastCall)
{
    const DWORD gap = lastInput - lastCall;
    return gap > kDroppedMs && gap < 0x80000000u;
}

Qt::KeyboardModifiers heldModifiers()
{
    Qt::KeyboardModifiers modifiers;
    if (held(VK_SHIFT))
        modifiers |= Qt::ShiftModifier;
    if (held(VK_CONTROL))
        modifiers |= Qt::ControlModifier;
    if (held(VK_MENU))
        modifiers |= Qt::AltModifier;
    return modifiers;
}

// Shift, Ctrl or Alt (a hook is told which one of the two), else none.
Qt::KeyboardModifier modifierOf(UINT vk)
{
    switch (vk) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
        return Qt::ShiftModifier;
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
        return Qt::ControlModifier;
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
        return Qt::AltModifier;
    default:
        return Qt::NoModifier;
    }
}

// Keys that type a character in some layout: letters, digits, punctuation,
// the number pad, space. A dead key (^ on a French keyboard) as well.
bool typesCharacter(UINT vk)
{
    return (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') || (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE)
        || (vk >= VK_OEM_1 && vk <= VK_OEM_3) || (vk >= VK_OEM_4 && vk <= VK_OEM_8) || vk == VK_OEM_102
        || vk == VK_SPACE || vk == VK_PACKET;
}

// Whether the clipboard window acts on the key (ClipboardPage.qml, its
// search field's TextInput); the rest goes on to the program in front.
// `numberKeys`: the modifier that pastes a row with a digit.
// A menu's keys: to move, choose, close and jump by a first letter.
bool wantedByMenu(const KeyRouter::Key& key)
{
    // Run as administrator, as in the launcher and in Windows' Start menu (GitHub #170).
    if (key.vk == VK_RETURN && key.modifiers == (Qt::ControlModifier | Qt::ShiftModifier))
        return true;
    if (key.modifiers.testFlag(Qt::ControlModifier) || key.modifiers.testFlag(Qt::AltModifier))
        return false;
    switch (key.vk) {
    case VK_RETURN:
    case VK_ESCAPE:
    case VK_UP:
    case VK_DOWN:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_BACK:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_APPS:
        return true;
    default:
        return typesCharacter(key.vk);
    }
}

// The digit 1…9 of a number key: `numberKeys` with it, Shift or not, and
// nothing else; else 0.
int numberDigit(const KeyRouter::Key& key, Qt::KeyboardModifier numberKeys)
{
    if (numberKeys == Qt::NoModifier || key.vk < '1' || key.vk > '9'
        || (key.modifiers & ~Qt::ShiftModifier) != Qt::KeyboardModifiers(numberKeys))
        return 0;
    return static_cast<int>(key.vk - '0');
}

bool wanted(const KeyRouter::Key& key, Qt::KeyboardModifier numberKeys, const std::vector<KeyRouter::Chord>* customChords,
    Qt::KeyboardModifiers holdModifiers)
{
    const UINT vk = key.vk;
    const bool shift = key.modifiers.testFlag(Qt::ShiftModifier);
    const bool ctrl = key.modifiers.testFlag(Qt::ControlModifier);
    const bool alt = key.modifiers.testFlag(Qt::AltModifier);
    // The hotkey held, a digit with its modifiers: a row's number (heldNumberChord).
    if (holdModifiers != Qt::NoModifier && !holdModifiers.testFlag(Qt::MetaModifier) && vk >= '1' && vk <= '9') {
        const Qt::KeyboardModifiers mods = key.modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
        if (mods == holdModifiers || mods == (holdModifiers | Qt::ShiftModifier))
            return true;
    }
    if (customChords) {
        const Qt::KeyboardModifiers mods = key.modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
        for (const KeyRouter::Chord& chord : *customChords) {
            if (chord.vk == vk && chord.modifiers == mods)
                return true;
        }
    }
    if (ctrl && alt) // AltGr: a character of the layout (€ on a German keyboard); else another program's hotkey
        return !key.text.isEmpty() && key.text.at(0).isPrint();
    const bool digit = vk >= '1' && vk <= '9';
    if (alt) // pastes the nth row (Shift: as plain text), the preview (default), closes
        return (digit && numberKeys == Qt::AltModifier) || (!customChords && vk == 'P') || vk == VK_F4;
    if (ctrl) {
        if (digit)
            return numberKeys == Qt::ControlModifier; // likewise
        switch (vk) {
        case 'A': // select all, copy, paste, cut, redo
        case 'C':
        case 'V':
        case 'X':
        case 'Y':
        case '0': // Ctrl+0 / Ctrl+Numpad 0: reset UI or picture zoom
        case VK_NUMPAD0:
        case VK_OEM_MINUS: // Ctrl+- / Ctrl+Numpad -: smaller UI or picture zoom out
        case VK_SUBTRACT:
        case VK_ADD: // Ctrl+Numpad +: larger UI or picture zoom in
            return !shift; // Ctrl+Shift+V and the like stay free for other programs' hotkeys
        case 'P': // default clipboard/launcher shortcuts when customChords is not supplied
        case 'G':
        case 'E':
        case 'S':
        case 'T':
            return !customChords && !shift;
        case VK_OEM_PLUS: // Ctrl+= and Ctrl+Shift+= (Ctrl++): larger UI or picture zoom in
            return true;
        case 'Z':
            return true; // undo, redo
        case VK_BACK:
        case VK_DELETE:
        case VK_INSERT:
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_RETURN:
            return true;
        default:
            return false; // Ctrl+W, Ctrl+Tab…: the program's
        }
    }
    switch (vk) {
    case VK_RETURN:
    case VK_ESCAPE:
    case VK_TAB:
    case VK_BACK:
    case VK_DELETE:
    case VK_INSERT:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_APPS:
        return true;
    case VK_F10:
        return shift; // the context menu
    case VK_F3: // default 贴到屏幕 when customChords is not supplied
        return !customChords && !shift;
    default:
        return typesCharacter(vk);
    }
}

INPUT keyInput(WORD vk, WORD scanCode, DWORD flags, ULONG_PTR mark = kOwnInput)
{
    INPUT input {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.wScan = scanCode;
    input.ki.dwFlags = flags;
    input.ki.dwExtraInfo = mark;
    return input;
}

// A key the program in front sees between a modifier's press and release,
// so that it does not count the modifier as pressed alone.
void sendMask(ULONG_PTR mark = kOwnInput)
{
    std::array keys {keyInput(kMaskKey, 0, 0, mark), keyInput(kMaskKey, 0, KEYEVENTF_KEYUP, mark)};
    ::SendInput(static_cast<UINT>(keys.size()), keys.data(), sizeof(INPUT));
}

} // namespace

bool KeyRouter::wantsKey(const Key& key, Qt::KeyboardModifier numberKeys, Policy policy, const std::vector<Chord>* customChords,
    Qt::KeyboardModifiers holdModifiers)
{
    return policy == Policy::Menu ? wantedByMenu(key) : wanted(key, numberKeys, customChords, holdModifiers);
}

KeyRouter::KeyRouter(HWND target, HWND window, Callbacks callbacks, Qt::KeyboardModifier numberKeys, unsigned ownDigits,
    Policy policy, std::optional<std::vector<Chord>> customChords)
    : m_target(target)
    , m_window(window)
    , m_numberKeys(numberKeys)
    , m_ownDigits(ownDigits)
    , m_policy(policy)
    , m_customChords(std::move(customChords))
    , m_process(::GetCurrentProcessId())
    , m_callbacks(std::move(callbacks))
{
    ::GetWindowThreadProcessId(window, &m_windowProcess);
    std::latch ready(1);
    m_thread = std::jthread([this, &ready] {
        t_router = this;
        MSG msg;
        ::PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // the thread's message queue, for WM_QUIT
        m_threadId = ::GetCurrentThreadId();
        // Every key press and mouse move in the system waits for the hooks' answer.
        ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        qos::keepCurrentThreadResponsive();
        const HINSTANCE instance = ::GetModuleHandleW(nullptr);
        m_keyboard = ::SetWindowsHookExW(WH_KEYBOARD_LL, &KeyRouter::keyboardProc, instance, 0);
        if (!m_keyboard) {
            m_setupStep = "keyboard";
            m_setupError = ::GetLastError();
        }
        m_mouse = m_keyboard ? ::SetWindowsHookExW(WH_MOUSE_LL, &KeyRouter::mouseProc, instance, 0) : nullptr;
        if (m_keyboard && !m_mouse) {
            m_setupStep = "mouse";
            m_setupError = ::GetLastError();
        }
        m_foreground = m_mouse
            ? ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &KeyRouter::foregroundProc,
                                0, 0, WINEVENT_OUTOFCONTEXT)
            : nullptr;
        if (m_mouse && !m_foreground) {
            m_setupStep = "foreground";
            m_setupError = ::GetLastError();
        }
        m_active = m_foreground != nullptr;
        m_calledAt = ::GetTickCount();
        m_watch = m_active ? ::SetTimer(nullptr, 0, kWatchMs, nullptr) : 0;
        // New hooks in, then the old ones out: no key goes by in between
        // (this thread is handed none meanwhile), and the old ones stay if
        // new ones cannot be had. Windows may have taken the old ones out
        // already; letting them go then fails, which is all it does.
        const auto putInAgain = [&] {
            if (m_draining.load(std::memory_order_acquire) || m_quit.load(std::memory_order_acquire))
                return false;
            const HHOOK newKeyboard = ::SetWindowsHookExW(WH_KEYBOARD_LL, &KeyRouter::keyboardProc, instance, 0);
            const HHOOK newMouse = newKeyboard ? ::SetWindowsHookExW(WH_MOUSE_LL, &KeyRouter::mouseProc, instance, 0) : nullptr;
            if (!newMouse) {
                m_refreshError = ::GetLastError();
                if (newKeyboard)
                    ::UnhookWindowsHookEx(newKeyboard);
                count(RefreshFailed);
                qWarning("KeyRouter: hooks not put in again (error %lu)", m_refreshError.load());
                return false;
            }
            m_refreshError = 0;
            m_refreshUnhookError = m_keyboard && ::UnhookWindowsHookEx(m_keyboard) ? 0 : ::GetLastError();
            if (m_mouse)
                ::UnhookWindowsHookEx(m_mouse);
            m_keyboard = newKeyboard;
            m_mouse = newMouse;
            m_calledAt = ::GetTickCount();
            return true;
        };
        ready.count_down();
        std::optional<KeyboardRawInputAside> drainRawInputAside;
        if (m_active) {
            // Another window may have come to the front between the caller's
            // look at it and the event hook above: no event will say so. (The
            // window itself may not be up yet: the caller shows it next.)
            tellOtherForeground(true);
            // The hooks are called from inside GetMessage; the events too.
            while (!m_stopping && !m_quit.load(std::memory_order_acquire) && ::GetMessageW(&msg, nullptr, 0, 0) > 0) {
                if (m_stopping || m_quit.load(std::memory_order_acquire))
                    break;
                if (msg.hwnd == nullptr && msg.message == kStopMessage)
                    break;
                if (msg.hwnd == nullptr && msg.message == kDrainMessage) {
                    // Mouse, foreground and hook-recovery timers are unused while
                    // draining; shed them now so slow downstream mouse hooks
                    // cannot stall teardown. With no taken keys held, leave the
                    // loop and drop the keyboard hook at once.
                    unhookPassive();
                    if (m_taken.none())
                        break;
                    // While draining, Win顺's own window may now be in front
                    // (e.g. clicking Clipboard's search box): set keyboard Raw
                    // Input aside until m_keyboard is unhooked so downstream
                    // WH_KEYBOARD_LL hooks like AutoHotkey stay unblinded (#770).
                    if (!drainRawInputAside)
                        drainRawInputAside.emplace();
                    if (!m_drainCap) {
                        const UINT capMs = msg.wParam ? static_cast<UINT>(msg.wParam) : 2000u;
                        m_drainCap = ::SetTimer(nullptr, 0, capMs, nullptr);
                    }
                    continue;
                }
                if (msg.hwnd == nullptr && msg.message == kRefreshMessage) {
                    if (!m_draining.load(std::memory_order_acquire)) {
                        count(Refreshes);
                        putInAgain();
                    }
                    continue;
                }
                if (msg.hwnd == nullptr && msg.message == kLoseHooksMessage) {
                    if (m_keyboard)
                        ::UnhookWindowsHookEx(m_keyboard); // as Windows does: the handles stay, nothing is called
                    if (m_mouse)
                        ::UnhookWindowsHookEx(m_mouse);
                    continue;
                }
                if (msg.hwnd == nullptr && msg.message == WM_TIMER && m_drainCap && msg.wParam == m_drainCap) {
                    break; // a taken key held that long is the program's again
                }
                if (msg.hwnd == nullptr && msg.message == WM_TIMER && m_watch && msg.wParam == m_watch) {
                    if (!m_draining.load(std::memory_order_acquire) && hooksDropped() && putInAgain())
                        count(Recovered);
                    continue;
                }
                ::DispatchMessageW(&msg);
            }
        }
        if (const UINT_PTR cap = std::exchange(m_drainCap, 0))
            ::KillTimer(nullptr, cap);
        unhookAll();
        drainRawInputAside.reset();
        t_router = nullptr;
        // All hooks are off and the loop is done: joining this thread from now
        // on only waits for the thread epilogue, never for another hook chain.
        m_finished.store(true, std::memory_order_release);
        if (m_draining.load(std::memory_order_acquire) && !m_quit.load(std::memory_order_acquire)
            && !m_drainedTold.exchange(true, std::memory_order_acq_rel) && m_callbacks.drained) {
            m_callbacks.drained();
        }
    });
    ready.wait();
}

KeyRouter::~KeyRouter()
{
    m_quit.store(true, std::memory_order_release);
    if (!m_finished.load(std::memory_order_acquire)) {
        if (const DWORD thread = m_threadId.load()) {
            ::PostThreadMessageW(thread, kStopMessage, 0, 0);
            ::PostThreadMessageW(thread, WM_QUIT, 0, 0); // ends the message loop
        }
    }
    if (m_thread.joinable())
        m_thread.join();
}

void KeyRouter::refresh()
{
    if (!m_draining && m_active && !::PostThreadMessageW(m_threadId.load(), kRefreshMessage, 0, 0)) {
        m_refreshError = ::GetLastError();
        count(RefreshFailed);
    }
}

QJsonObject KeyRouter::diagnosticStatus() const
{
    QJsonObject status {{QStringLiteral("initialized"), isActive()},
        {QStringLiteral("setup_step"), QString::fromLatin1(m_setupStep)},
        {QStringLiteral("setup_error"), static_cast<qint64>(m_setupError)},
        {QStringLiteral("refresh_error"), static_cast<qint64>(m_refreshError.load())},
        {QStringLiteral("refresh_unhook_error"), static_cast<qint64>(m_refreshUnhookError.load())}};
    static constexpr std::array<const char*, CounterCount> names {
        "non_modifier_presses", "routed_presses", "other_foreground", "window_hidden", "window_hung",
        "win_held", "already_held", "not_wanted", "global_hotkey", "other_hook", "refreshes", "refresh_failed",
        "hooks_recovered", "foreground_missed", "late_answers"};
    for (std::size_t i = 0; i < names.size(); ++i)
        status.insert(QString::fromLatin1(names[i]), static_cast<qint64>(m_counts[i].load(std::memory_order_relaxed)));
    return status;
}

void KeyRouter::loseHooksForTest()
{
    ::PostThreadMessageW(m_threadId.load(), kLoseHooksMessage, 0, 0);
}

void KeyRouter::drain(std::chrono::milliseconds cap)
{
    if (m_draining.exchange(true, std::memory_order_acq_rel))
        return;
    if (!m_active.load(std::memory_order_acquire)) {
        if (!m_drainedTold.exchange(true, std::memory_order_acq_rel) && m_callbacks.drained)
            m_callbacks.drained();
        return;
    }
    const auto clamped = std::clamp<long long>(cap.count(), 1, 60'000);
    if (!::PostThreadMessageW(m_threadId.load(), kDrainMessage, static_cast<WPARAM>(clamped), 0)) {
        if (!m_drainedTold.exchange(true, std::memory_order_acq_rel) && m_callbacks.drained)
            m_callbacks.drained();
    }
}

void KeyRouter::unhookPassive()
{
    if (const UINT_PTR watch = std::exchange(m_watch, 0))
        ::KillTimer(nullptr, watch);
    if (const HWINEVENTHOOK foreground = std::exchange(m_foreground, nullptr))
        ::UnhookWinEvent(foreground);
    if (const HHOOK mouse = std::exchange(m_mouse, nullptr))
        ::UnhookWindowsHookEx(mouse);
}

void KeyRouter::unhookAll()
{
    unhookPassive();
    if (const HHOOK keyboard = std::exchange(m_keyboard, nullptr))
        ::UnhookWindowsHookEx(keyboard);
}

void KeyRouter::stopNow()
{
    unhookAll();
    if (!std::exchange(m_stopping, true)) {
        if (const DWORD thread = m_threadId.load())
            ::PostThreadMessageW(thread, kStopMessage, 0, 0);
    }
}

void KeyRouter::onDrainingInHook()
{
    unhookPassive();
    if (m_taken.none())
        stopNow();
}

void KeyRouter::checkDrained()
{
    if (m_draining.load(std::memory_order_acquire) && m_taken.none())
        stopNow();
}

// Both stamp the time as they are called and as they answer (hooksDropped):
// input that came while one was at work is not input that went by it.
LRESULT CALLBACK KeyRouter::keyboardProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code != HC_ACTION || !t_router)
        return ::CallNextHookEx(nullptr, code, wParam, lParam);
    t_router->m_calledAt = ::GetTickCount();
    if (t_router->m_quit.load(std::memory_order_acquire)) {
        const LRESULT answer = ::CallNextHookEx(nullptr, code, wParam, lParam);
        if (t_router)
            t_router->stopNow();
        return answer;
    }
    const LRESULT taken = t_router->handleKey(code, wParam, lParam);
    if (t_router) {
        t_router->m_calledAt = ::GetTickCount();
        if (t_router->m_quit.load(std::memory_order_acquire))
            t_router->stopNow();
        else if (t_router->m_draining.load(std::memory_order_acquire))
            t_router->onDrainingInHook();
    }
    return taken;
}

LRESULT CALLBACK KeyRouter::mouseProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && t_router) {
        t_router->m_calledAt = ::GetTickCount();
        if (!t_router->m_quit.load(std::memory_order_acquire))
            t_router->handleMouse(wParam, *reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam));
    }
    const LRESULT answer = ::CallNextHookEx(nullptr, code, wParam, lParam);
    if (t_router) {
        t_router->m_calledAt = ::GetTickCount();
        if (t_router->m_quit.load(std::memory_order_acquire))
            t_router->stopNow();
        else if (t_router->m_draining.load(std::memory_order_acquire))
            t_router->onDrainingInHook();
    }
    return answer;
}

// Whether Windows took the hooks out: input went on well past their last
// call. Not while another window is in front (a program run as administrator,
// whose input no hook of Win顺's is called for; the secure desktop, with
// none): no key is taken then anyway, and the window goes. Looked at, the
// input counts as seen: asked again only for input after it.
bool KeyRouter::hooksDropped()
{
    LASTINPUTINFO last {sizeof last, 0};
    if (!::GetLastInputInfo(&last) || !inputWentPast(last.dwTime, m_calledAt))
        return false;
    if (!isTargets(::GetForegroundWindow())) {
        m_calledAt = last.dwTime;
        return false;
    }
    return true;
}

bool KeyRouter::isTargets(HWND front) const
{
    return front && m_target && (folderview::frameOf(front) == m_target || ::GetAncestor(front, GA_ROOT) == m_target);
}

void CALLBACK KeyRouter::foregroundProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD)
{
    if (!t_router)
        return;
    if (t_router->m_quit.load(std::memory_order_acquire)) {
        t_router->stopNow();
        return;
    }
    if (t_router->m_draining.load(std::memory_order_acquire)) {
        t_router->onDrainingInHook();
        return;
    }
    if (hwnd && t_router->m_callbacks.foregroundChanged)
        t_router->m_callbacks.foregroundChanged(t_router->isTargets(hwnd) ? t_router->m_target : folderview::frameOf(hwnd));
}

// A window other than the target is in front, and the window still shows:
// the event that should have said so was missed (it came before the hooks,
// or not at all), and the window would stay up taking no key, what is typed
// going to that program (GitHub #86). Said as the change it is, once per
// window: the owner does what it does when another program comes forward.
void KeyRouter::tellOtherForeground(bool starting)
{
    if (!m_target || m_draining || !m_callbacks.foregroundChanged)
        return;
    const HWND front = ::GetForegroundWindow();
    const HWND root = front ? folderview::frameOf(front) : nullptr;
    if (!root || isTargets(front) || root == m_toldFront || (!starting && !::IsWindowVisible(m_window)))
        return;
    m_toldFront = root;
    count(ForegroundMissed);
    m_callbacks.foregroundChanged(root);
}

KeyRouter::Availability KeyRouter::availability() const
{
    // Not while the window is gone or hung (its thread has not answered for
    // five seconds): the keys would be lost.
    if (!isTargets(::GetForegroundWindow()))
        return Availability::OtherForeground;
    if (!::IsWindowVisible(m_window))
        return Availability::Hidden;
    return ::IsHungAppWindow(m_window) ? Availability::Hung : Availability::Ready;
}

LRESULT KeyRouter::handleKey(int code, WPARAM message, LPARAM lParam)
{
    const KBDLLHOOKSTRUCT& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    // The rest of the chain: the hooks installed before this one (the newest
    // is called first), then the program. One that takes the key answers
    // nonzero. A key it sends in its place (a remapper's) comes here at once,
    // inside this call, ahead of the one it replaces.
    const auto next = [&] { return ::CallNextHookEx(nullptr, code, message, lParam); };
    if (isOwnInput(event.dwExtraInfo))
        return next();
    const UINT vk = event.vkCode;
    // Any other key while a Shift is down: not a Shift pressed alone (see
    // handleModifier). Ours, the masking keys among them, went on above.
    if (modifierOf(vk) != Qt::ShiftModifier)
        m_lonelyShift = 0;
    if (vk >= m_taken.size())
        return next();
    const bool press = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    if (!m_draining && press && modifierOf(vk) == Qt::NoModifier)
        count(Presses);
    if (m_taken.test(vk) && !(press && m_draining)) {
        // The release and auto-repeat of a taken key are taken too, wherever
        // the focus went. The hooks after this one saw its press: they see
        // these as well (AutoHotkey keeps a key's state from them).
        const LRESULT passed = next();
        if (!press) {
            m_taken.reset(vk);
            // Down for Windows although its press was taken: the answer came
            // too late (past LowLevelHooksTimeout the key goes to the program
            // whatever the hook says then). Its release goes there too, or
            // the key stays down for Windows and its next press is left to
            // the program as one held since before (GitHub #86).
            const bool wentOn = held(static_cast<int>(vk));
            if (wentOn)
                count(LateAnswers);
            if (m_draining)
                checkDrained();
            else
                m_callbacks.key(translate(event, false, false));
            return wentOn ? passed : 1;
        }
        const Key key = translate(event, true, true);
        count(Routed);
        if (key.modifiers & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier))
            sendMask();
        m_callbacks.key(key);
        return 1;
    }
    if (m_draining)
        return next();
    if (modifierOf(vk) != Qt::NoModifier) {
        handleModifier(press, event);
        return next(); // physical transitions must also reach remappers' hooks
    }
    if (!press)
        return next(); // its press went to the program: so does its release
    // Win combinations are Windows' (Win+V again closes the window). A key
    // down since before the window came (this is its auto-repeat) goes on to
    // the program up to its release.
    switch (availability()) {
    case Availability::OtherForeground:
        count(OtherForeground);
        tellOtherForeground(false);
        return next();
    case Availability::Hidden:
        count(Hidden);
        return next();
    case Availability::Hung:
        count(Hung);
        return next();
    case Availability::Ready:
        break;
    }
    if (held(VK_LWIN) || held(VK_RWIN)) {
        count(WinHeld);
        return next();
    }
    if (held(static_cast<int>(vk))) {
        count(AlreadyHeld);
        return next();
    }
    const Key key = translate(event, true, false);
    if (!wantsKey(key, m_numberKeys, m_policy, m_customChords ? &*m_customChords : nullptr,
            Qt::KeyboardModifiers::fromInt(m_holdModifiers.load()))) {
        count(NotWanted);
        return next();
    }
    if (heldAsHotkey(key)) {
        count(GlobalHotkey);
        return next();
    }
    // A key the window wants goes to the hooks after this one first, as if
    // the window were an ordinary one in front: a remapper there (AutoHotkey,
    // PowerToys' Keyboard Manager) turns CapsLock+J into Down. It takes the
    // J (it answers nonzero), and its Down comes here as a key of its own.
    // A key it leaves alone is the window's.
    if (const LRESULT taken = next(); taken != 0) {
        count(OtherHook);
        return taken;
    }
    m_taken.set(vk);
    count(Routed);
    if (key.modifiers & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier))
        sendMask(); // in place of the key: the modifier was not pressed alone (a double Ctrl neither)
    m_callbacks.key(key);
    return 1; // the program does not see it
}

// A chord with Ctrl or Alt that another program holds as a global hotkey
// (RegisterHotKey refuses it; or one of Win顺's own) is that program's,
// except the number keys (GitHub #175): those are the window's, unless one
// of Win顺's own shortcuts. Asked once per chord while the window is up: a
// few microseconds.
bool KeyRouter::heldAsHotkey(const Key& key)
{
    if (const int digit = numberDigit(key, m_numberKeys))
        return (m_ownDigits & (1u << digit)) != 0;
    UINT modifiers = 0;
    if (key.modifiers.testFlag(Qt::ControlModifier))
        modifiers |= MOD_CONTROL;
    if (key.modifiers.testFlag(Qt::AltModifier))
        modifiers |= MOD_ALT;
    if (modifiers == 0)
        return false; // typing, moving: a hotkey on those would leave nothing to type with anyway
    if (key.modifiers.testFlag(Qt::ShiftModifier))
        modifiers |= MOD_SHIFT;
    const UINT chord = modifiers << 16 | key.vk;
    if (const auto it = m_hotkeys.find(chord); it != m_hotkeys.end())
        return it->second;
    constexpr int kProbeId = 0xBF01; // a thread's own hotkey ids go up to 0xBFFF
    bool held = false;
    if (::RegisterHotKey(nullptr, kProbeId, modifiers | MOD_NOREPEAT, key.vk))
        ::UnregisterHotKey(nullptr, kProbeId); // free: let go at once
    else
        held = ::GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
    m_hotkeys.emplace(chord, held);
    return held;
}

void KeyRouter::handleModifier(bool press, const KBDLLHOOKSTRUCT& event)
{
    const Qt::KeyboardModifier modifier = modifierOf(event.vkCode);
    // Alt held shows the rows' numbers. Windows counts the key as held only
    // once this hook is through: the modifiers are those before it.
    const Key key = translate(event, press, press && held(static_cast<int>(event.vkCode)));
    m_callbacks.key(key);
    // A Shift pressed alone: nothing else held as it goes down (the other
    // Shift neither, nor Win), no other key or click before it is let go.
    // Its own key repeats change nothing.
    bool tapped = false;
    if (modifier == Qt::ShiftModifier && !key.autoRepeat) {
        const bool alone = key.modifiers == Qt::NoModifier && !held(VK_LWIN) && !held(VK_RWIN);
        tapped = !press && m_lonelyShift == event.vkCode;
        m_lonelyShift = press && alone ? event.vkCode : 0;
    }
    // Mask after the press, while it is held. Replacing the original release
    // with SendInput left older hooks' physical Shift state pressed (#91).
    // Ctrl alone must stay a tap for the double-Ctrl shortcut.
    if (!taking())
        return;
    if (press && !key.autoRepeat && modifier != Qt::ControlModifier)
        sendMask(kOwnMask);
    // Alt let go: masked once more. What a hook sends is seen ahead of the
    // key it was called for, so the mask at the press comes before the
    // press itself and an Alt held for the numbers, or tapped for the
    // letters (GitHub #175), still opened the program's menu bar: Notepad's
    // then took the paste's Ctrl+V for its 查看(V). This one lies between the
    // press and the release.
    if (!press && modifier == Qt::AltModifier)
        sendMask(kOwnMask);
    if (tapped && m_policy == Policy::Clipboard && m_callbacks.shiftTapped)
        m_callbacks.shiftTapped();
}

void KeyRouter::handleMouse(WPARAM message, const MSLLHOOKSTRUCT& event)
{
    if (message != WM_MOUSEMOVE)
        m_lonelyShift = 0; // Shift+click, Shift+wheel, on Win顺's windows too: not a Shift alone
    if (m_draining)
        return;
    switch (message) {
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        break;
    default:
        return; // moves, above all: nothing to do
    }
    // Hit-testing windows of other threads sends them nothing (only this
    // thread's own would be asked, and it has none).
    const HWND hit = ::WindowFromPoint(event.pt);
    DWORD process = 0;
    if (hit)
        ::GetWindowThreadProcessId(hit, &process);
    if (process != m_process && process != m_windowProcess && m_callbacks.clickedAway)
        m_callbacks.clickedAway(hit); // the click goes on where it was meant to
}

KeyRouter::Key KeyRouter::translate(const KBDLLHOOKSTRUCT& event, bool press, bool autoRepeat) const
{
    const UINT vk = event.vkCode;
    Key key;
    key.vk = vk;
    key.scanCode = event.scanCode;
    key.press = press;
    key.autoRepeat = autoRepeat;
    key.modifiers = heldModifiers();
    const bool shift = key.modifiers.testFlag(Qt::ShiftModifier);
    const bool ctrl = key.modifiers.testFlag(Qt::ControlModifier);
    const bool alt = key.modifiers.testFlag(Qt::AltModifier);
    key.key = qtKeyOf(vk, (event.flags & LLKHF_EXTENDED) != 0, shift);
    if (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE)
        key.modifiers |= Qt::KeypadModifier;
    // What it types, in the keyboard layout of the program in front (the
    // one the user is typing in), as Windows would make it: with Shift,
    // Caps Lock, AltGr. Not with Ctrl or Alt alone, which make shortcuts.
    const HKL layout = ::GetKeyboardLayout(::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr));
    if (vk == VK_PACKET) { // typed as a character (SendInput with KEYEVENTF_UNICODE: the on-screen keyboard, voice typing)
        key.text = QString(QChar(static_cast<char16_t>(event.scanCode)));
    } else if (press && ctrl == alt) {
        std::array<BYTE, 256> state {};
        for (const int down : {VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_CONTROL, VK_LCONTROL, VK_RCONTROL, VK_MENU, VK_LMENU,
                 VK_RMENU}) {
            if (held(down))
                state[static_cast<std::size_t>(down)] = 0x80;
        }
        state[VK_CAPITAL] = static_cast<BYTE>(::GetKeyState(VK_CAPITAL) & 1);
        state[VK_NUMLOCK] = static_cast<BYTE>(::GetKeyState(VK_NUMLOCK) & 1);
        std::array<wchar_t, 8> chars {};
        const int n = ::ToUnicodeEx(vk, event.scanCode, state.data(), chars.data(), static_cast<int>(chars.size()),
                                    kToUnicodeKeepState, layout);
        if (n > 0)
            key.text = QString::fromWCharArray(chars.data(), n);
    }
    if (key.key == 0) {
        // Named after its character, upper case, as Qt does: the typed one,
        // or the one the key has without modifiers (a dead key's too).
        const QChar c = !key.text.isEmpty() ? key.text.at(0)
                                            : QChar(static_cast<char16_t>(::MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, layout)));
        key.key = c.isNull() ? int(Qt::Key_unknown) : int(c.toUpper().unicode());
    }
    return key;
}

} // namespace ws
