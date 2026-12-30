#include "TypeToSearch.h"

#include "ExternalPreview.h"
#include "FolderViewHit.h"
#include "Foreground.h"
#include "Integrity.h"
#include "KeyListener.h" // KeyboardRawInputAside
#include "KeyRouter.h" // kOwnInput
#include "PasteOffer.h"
#include "QtKeys.h"
#include "SearchTyping.h"
#include "ThreadQos.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <imm.h> // IMN_ (WIN32_LEAN_AND_MEAN leaves it out of windows.h)
#include <msctf.h>
#include <wrl/client.h>

#include <QCoreApplication>
#include <QtLogging>

#include <algorithm>
#include <array>
#include <cwchar>
#include <format>
#include <latch>
#include <mutex>
#include <string_view>
#include <utility>

namespace ws {

namespace {

// Low-level hooks and out-of-context events are called on the thread that set them.
thread_local TypeToSearch* t_typing = nullptr;
std::atomic<TypeToSearch::RequestId> g_nextFolderRequest = 0;

constexpr UINT kDeliverMessage = WM_APP + 1; // to the hook's thread (deliver)
constexpr UINT kGiveBackMessage = WM_APP + 2; // to the hook's thread (giveBack)
constexpr UINT kPassedMessage = WM_APP + 3; // to the hook's thread: the keys typed again have gone by
constexpr UINT kLookAgainMessage = WM_APP + 4; // to the hook's thread: the front changed while keys wait for it
constexpr UINT kHandOverMessage = WM_APP + 5; // to the hook's thread (handOver)
constexpr UINT kDialogMessage = WM_APP + 6; // to the hook's thread (setDialog)
constexpr UINT kCheckFrontMessage = WM_APP + 7; // to the hook's thread (checkFront)
constexpr UINT kCheckSpaceMessage = WM_APP + 8;
constexpr UINT kCapsLockMessage = WM_APP + 9; // to the hook's thread: Caps Lock let go (Raw Input)
constexpr UINT kToUnicodeKeepState = 0x4; // ToUnicodeEx: leave the dead key state alone (Windows 10 1607)
// Keys for the launcher wait while Win顺 is not in front (GitHub #66): how often
// to look again, besides at each foreground event.
constexpr UINT kFrontPollMs = 20;
// Re-check GetForegroundWindow() right after our own foreground window hides
// or starts minimizing so a waiting-behind window (#648) is hooked immediately
// even if it comes forward with no EVENT_SYSTEM_FOREGROUND.
constexpr UINT kOwnFrontCheckMs = 50;

bool held(int vk)
{
    return (::GetAsyncKeyState(vk) & 0x8000) != 0;
}

// The Start menu, or Windows' search, which takes it over when typed in.
// Windows 11 has them in SearchHost.exe (the Start menu in front, on 25H2)
// and StartMenuExperienceHost.exe, Windows 10 in SearchApp.exe or SearchUI.exe.
bool isStartMenu(HWND window)
{
    return window && foreground::isSearchHost(foreground::programOf(window));
}

// OneCommander's main window, as filemanager::kindOf tells it: WPF's class,
// no owner (its settings and other dialogs have one), its program.
bool isOneCommander(HWND window)
{
    wchar_t name[16] {}; // "HwndWrapper[" and a little: the rest is cut off
    return window && ::GetClassNameW(window, name, static_cast<int>(std::size(name))) > 0
        && std::wstring_view(name).starts_with(L"HwndWrapper[") && !::GetWindow(window, GW_OWNER)
        && foreground::programOf(window).compare(u"OneCommander.exe", Qt::CaseInsensitive) == 0;
}

// The active window of the thread `window` is of, in front or not; read
// without sending that thread anything.
HWND activeWindowOf(HWND window)
{
    const DWORD thread = window ? ::GetWindowThreadProcessId(window, nullptr) : 0;
    GUITHREADINFO info {sizeof info};
    return thread && ::GetGUIThreadInfo(thread, &info) ? info.hwndActive : nullptr;
}

// Keys typed in OneCommander or Arke outside its file lists go straight to it for
// this long after the last of them, its focus not having moved meanwhile.
constexpr DWORD kElsewhereMs = 2000;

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

// One stroke of searchtyping::retype as input to send.
INPUT inputOf(const searchtyping::Stroke& stroke)
{
    const DWORD up = stroke.release ? KEYEVENTF_KEYUP : 0;
    if (stroke.vk == searchtyping::kVkPacket) // a program's character: as it came, not as a key with that code
        return keyInput(0, static_cast<WORD>(stroke.scanCode), KEYEVENTF_UNICODE | up);
    if (stroke.vk == kMaskKey)
        return keyInput(kMaskKey, 0, up, kOwnMask);
    const WORD scanCode = stroke.scanCode ? static_cast<WORD>(stroke.scanCode)
                                          : static_cast<WORD>(::MapVirtualKeyW(stroke.vk, MAPVK_VK_TO_VSC));
    return keyInput(static_cast<WORD>(stroke.vk), scanCode, (stroke.extended ? KEYEVENTF_EXTENDEDKEY : 0) | up);
}

// KeyRouter's mask, to the window in front (see TypeToSearch::handleKey).
void sendMask()
{
    INPUT keys[] {keyInput(kMaskKey, 0, 0, kOwnMask), keyInput(kMaskKey, 0, KEYEVENTF_KEYUP, kOwnMask)};
    ::SendInput(static_cast<UINT>(std::size(keys)), keys, sizeof(INPUT));
}

// The strokes of a Step, typed as Win顺's own: how many went in. Not all:
// where they were going and what was in front (GitHub #203: 0 of them, every
// time, with Explorer in front on one Windows 10). The error is cleared
// first: SendInput sets none for a UIPI drop, and an older one showed.
std::size_t sendStrokes(const std::vector<searchtyping::Stroke>& strokes, bool intoLauncher)
{
    std::vector<INPUT> inputs;
    inputs.reserve(strokes.size());
    for (const searchtyping::Stroke& stroke : strokes)
        inputs.push_back(inputOf(stroke));
    ::SetLastError(0);
    const UINT inserted = ::SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    if (inserted < inputs.size()) {
        const DWORD error = ::GetLastError();
        const HWND front = ::GetForegroundWindow();
        wchar_t className[128] {};
        if (front)
            ::GetClassNameW(front, className, static_cast<int>(std::size(className)));
        const QString program = front ? foreground::programOf(front) : QString();
        qWarning("TypeToSearch: %u of %zu keys typed again went in (error %lu), %s, %ls (%s) in front", inserted,
            inputs.size(), error, intoLauncher ? "into the launcher" : "not into the launcher", className,
            qUtf8Printable(program));
    }
    return inserted;
}

searchtyping::Hold::KeyEvent keyEvent(WPARAM message, const KBDLLHOOKSTRUCT& event)
{
    return {.vk = event.vkCode,
        .scanCode = event.scanCode,
        .extended = (event.flags & LLKHF_EXTENDED) != 0,
        .press = message == WM_KEYDOWN || message == WM_SYSKEYDOWN,
        .own = isOwnInput(event.dwExtraInfo)};
}

// What a key types with AltGr held (searchtyping::Hold asks only then), on
// the keyboard layout of the window in front: Shift as the user holds it, Caps
// Lock as it will be once the presses of it held before are typed again.
// Empty for none, a dead key (left pending as it is: flag 4, Windows 10 1607
// on) or a control character: the key goes on then.
std::u16string altGrChars(const searchtyping::Hold::KeyEvent& key, searchtyping::Shifts shifts, bool capsLockFlipped)
{
    if (key.vk == searchtyping::kVkPacket)
        return std::u16string(1, static_cast<char16_t>(key.scanCode)); // a program's character, as it came
    BYTE state[256] {};
    state[VK_CONTROL] = state[VK_LCONTROL] = state[VK_MENU] = state[VK_RMENU] = 0x80;
    if (shifts.left)
        state[VK_LSHIFT] = 0x80;
    if (shifts.right)
        state[VK_RSHIFT] = 0x80;
    if (shifts.any())
        state[VK_SHIFT] = 0x80;
    if (((::GetKeyState(VK_CAPITAL) & 1) != 0) != capsLockFlipped)
        state[VK_CAPITAL] = 0x01;
    const HKL layout = ::GetKeyboardLayout(::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr));
    wchar_t chars[8] {};
    const int count = ::ToUnicodeEx(key.vk, key.scanCode & 0xFF, state, chars, static_cast<int>(std::size(chars)), 0x4, layout);
    if (count <= 0)
        return {};
    std::u16string text(chars, chars + count);
    if (std::ranges::any_of(text, [](char16_t c) { return c < 0x20 || c == 0x7F; }))
        return {};
    return text;
}

// The keys held for the launcher as KeyRouter routes keys (handOver, GitHub
// #203): each press with the Shift it was made with, typing what Windows
// would make of it on the keyboard layout of the window in front, with that
// Shift and Caps Lock as it will be (each press of it held flips it for the
// keys after: they go to the window as they came, Hold::stop). A program's
// characters as they came. Caps Lock is no key for the launcher.
std::vector<KeyRouter::Key> routedKeys(const std::vector<searchtyping::HeldKey>& held)
{
    const HKL layout = ::GetKeyboardLayout(::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr));
    bool capsLock = (::GetKeyState(VK_CAPITAL) & 1) != 0;
    const bool numLock = (::GetKeyState(VK_NUMLOCK) & 1) != 0;
    std::vector<KeyRouter::Key> keys;
    keys.reserve(held.size());
    for (const searchtyping::HeldKey& key : held) {
        if (key.vk == searchtyping::kVkCapital) {
            capsLock = !capsLock;
            continue;
        }
        KeyRouter::Key routed;
        routed.vk = key.vk;
        routed.scanCode = key.scanCode;
        if (key.vk == searchtyping::kVkPacket) {
            routed.text = QString(QChar(static_cast<char16_t>(key.scanCode)));
        } else {
            if (key.shift)
                routed.modifiers |= Qt::ShiftModifier;
            if (key.vk >= VK_NUMPAD0 && key.vk <= VK_DIVIDE)
                routed.modifiers |= Qt::KeypadModifier;
            std::array<BYTE, 256> state {};
            if (key.shift)
                state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
            state[VK_CAPITAL] = capsLock ? 1 : 0;
            state[VK_NUMLOCK] = numLock ? 1 : 0;
            std::array<wchar_t, 8> chars {};
            const int count = ::ToUnicodeEx(key.vk, key.scanCode & 0xFF, state.data(), chars.data(),
                static_cast<int>(chars.size()), kToUnicodeKeepState, layout);
            if (count > 0)
                routed.text = QString::fromWCharArray(chars.data(), count);
        }
        routed.key = qtKeyOf(key.vk, key.extended, key.shift);
        if (routed.key == 0) { // named after its character, upper case, as Qt does (KeyRouter::translate)
            const QChar c = !routed.text.isEmpty()
                ? routed.text.at(0)
                : QChar(static_cast<char16_t>(::MapVirtualKeyExW(key.vk, MAPVK_VK_TO_CHAR, layout)));
            routed.key = c.isNull() ? int(Qt::Key_unknown) : int(c.toUpper().unicode());
        }
        keys.push_back(std::move(routed));
    }
    return keys;
}

// This thread's lines, KeyboardRawInputAside's among them: info ones (the
// set-aside itself, every hold) with WINSHUN_LOG_INFO (main.cpp's logToFile
// drops info lines without it), what Windows refused always. Written on the
// GUI thread: they come from inside the hook, which every key press in the
// system waits for, and the log is a file. With no application (a test), here.
void logLine(bool warning, const std::string& line)
{
    static const bool info = qEnvironmentVariableIsSet("WINSHUN_LOG_INFO");
    if (!warning && !info)
        return;
    auto write = [warning, line] {
        if (warning)
            qWarning("TypeToSearch: %s", line.c_str());
        else
            qInfo("TypeToSearch: %s", line.c_str());
    };
    if (QCoreApplication* app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, std::move(write), Qt::QueuedConnection);
    else
        write();
}

} // namespace

TypeToSearch::TypeToSearch(Surfaces surfaces, Callbacks callbacks)
    : m_surfaces(surfaces)
    , m_callbacks(std::move(callbacks))
{
    std::latch ready(1);
    m_thread = std::jthread([this, &ready] {
        t_typing = this;
        MSG msg;
        ::PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // the thread's message queue, for WM_QUIT
        m_threadId = ::GetCurrentThreadId();
        // While the hook is there, every key press in the system waits for
        // it: at once, and not slowed down when the system saves power
        // (Windows drops a hook that keeps it waiting too long).
        ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        qos::keepCurrentThreadResponsive();
        const HWINEVENTHOOK foreground = ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
            &TypeToSearch::foregroundProc, 0, 0, WINEVENT_OUTOFCONTEXT);
        ready.count_down();
        // Open already. One that came to wait behind another before this
        // started (at sign-in, or a restart after an update) did so unseen:
        // kept as one seen is.
        const HWND inFront = ::GetForegroundWindow();
        m_behind = openedBehind(inFront);
        foregroundChanged(inFront, nullptr);
        if (m_behind)
            logLine(false, std::format("window {:#x} waits behind another at the start: kept",
                reinterpret_cast<std::uintptr_t>(m_behind)));
        // The hook and the events are called from inside GetMessage.
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.hwnd == nullptr && msg.message == kDeliverMessage)
                apply(m_hold.deliver(msg.wParam != 0, front(), ::GetTickCount()));
            else if (msg.hwnd == nullptr && msg.message == kGiveBackMessage) {
                if (!msg.wParam || pending(static_cast<RequestId>(msg.wParam))) {
                    // Typed in OneCommander, Arke or a desktop-attached window
                    // elsewhere than its non-editable surface (e.g. a rename
                    // field, search box or sticky note), or in a text box of
                    // the Start menu's own: so are the keys after them, until
                    // its focus moves.
                    if (msg.lParam && m_focusProcess && m_focusMoves == m_focusMovesAtHold
                        && (m_sourceWindow ? m_sourceWindow == m_paneWindow || m_sourceWindow == m_desktop
                                           : m_startInFront)) {
                        m_elsewhereAt = m_focusMoves;
                        m_elsewhereKey = ::GetTickCount();
                    }
                    apply(m_hold.giveBack(front(), ::GetTickCount()));
                }
            } else if (msg.hwnd == nullptr && msg.message == kDialogMessage)
                foregroundChanged(::GetForegroundWindow(), nullptr);
            else if (msg.hwnd == nullptr && msg.message == kCheckFrontMessage)
                lookAtFront();
            else if (msg.hwnd == nullptr && msg.message == kCheckSpaceMessage)
                spacePassed(reinterpret_cast<HWND>(msg.wParam), static_cast<DWORD>(msg.lParam));
            else if (msg.hwnd == nullptr && msg.message == kCapsLockMessage) {
                const DWORD time = static_cast<DWORD>(msg.lParam);
                // A release older than a Caps Lock event the hook saw itself
                // belongs to an earlier press: it must not clear this one.
                if (!m_capsLockEventAt || static_cast<std::int32_t>(time - *m_capsLockEventAt) >= 0) {
                    m_capsLockHeld = false;
                    m_capsLockEventAt.reset();
                }
            }
            else if (msg.hwnd == nullptr && msg.message == WM_TIMER && m_ownFrontCheckTimer && msg.wParam == m_ownFrontCheckTimer) {
                ::KillTimer(nullptr, m_ownFrontCheckTimer);
                m_ownFrontCheckTimer = 0;
                lookAtFront();
                // While clicking back to another window (e.g. Arke), GetForegroundWindow()
                // can briefly be null while the mouse button is held down (#856); recheck
                // a couple more times until another window takes the front.
                if (m_frontOurs && ::GetForegroundWindow() != m_front && m_ownFrontCheckAttempts < 2) {
                    ++m_ownFrontCheckAttempts;
                    m_ownFrontCheckTimer = ::SetTimer(nullptr, 0, m_ownFrontCheckAttempts == 1 ? 150 : 350, nullptr);
                }
            } else if (msg.hwnd == nullptr && msg.message == WM_TIMER && m_dialogCheckTimer && msg.wParam == m_dialogCheckTimer) {
                ::KillTimer(nullptr, m_dialogCheckTimer);
                m_dialogCheckTimer = 0;
                if (m_front && ::GetForegroundWindow() == m_front) {
                    if (folderview::isShellFileDialog(m_front)) {
                        m_dialogCheckAttempts = 0;
                        foregroundChanged(m_front, nullptr);
                    } else if (m_dialogCheckAttempts < 2) {
                        ++m_dialogCheckAttempts;
                        m_dialogCheckTimer = ::SetTimer(nullptr, 0, m_dialogCheckAttempts == 1 ? 800 : 1500, nullptr);
                    }
                }
            } else if (msg.hwnd == nullptr && msg.message == kPassedMessage)
                apply(m_hold.passed(front(), ::GetTickCount()));
            else if (msg.hwnd == nullptr && msg.message == kHandOverMessage)
                handOverHeld();
            else if (msg.hwnd == nullptr
                && ((msg.message == WM_TIMER && m_frontTimer && msg.wParam == m_frontTimer)
                    || (msg.message == kLookAgainMessage && m_frontTimer)))
                apply(m_hold.lookAgain(front(), ::GetTickCount())); // whether Win顺 is in front now
            else if (msg.hwnd == nullptr && msg.message == WM_TIMER && m_timer && msg.wParam == m_timer)
                apply(m_hold.timeout(front(), ::GetTickCount()));
            else
                ::DispatchMessageW(&msg);
        }
        // Ended while holding: Shift as the user holds it, typed once the hook
        // is gone (no one would answer it now, and nothing is waited for),
        // the Raw Input put back after both.
        const searchtyping::Hold::Step last = m_hold.stop();
        setHooked(false);
        watchFocusProcess(0);
        watchOwnFront(false);
        stopDialogCheck();
        if (!last.send.empty())
            sendStrokes(last.send, false);
        m_rawInputAside.reset();
        if (foreground)
            ::UnhookWinEvent(foreground);
    });
    ready.wait();
}

TypeToSearch::~TypeToSearch()
{
    ::PostThreadMessageW(m_threadId.load(), WM_QUIT, 0, 0); // ends the message loop
    if (m_thread.joinable())
        m_thread.join();
}

void TypeToSearch::setDialog(HWND dialog) noexcept
{
    if (m_dialogGiven.exchange(dialog) != dialog)
        ::PostThreadMessageW(m_threadId.load(), kDialogMessage, 0, 0);
}

void TypeToSearch::checkFront() noexcept
{
    if (const DWORD thread = m_threadId.load())
        ::PostThreadMessageW(thread, kCheckFrontMessage, 0, 0);
}

void TypeToSearch::checkSpace(HWND front, DWORD time) noexcept
{
    if (front && m_surfaces.preview)
        ::PostThreadMessageW(m_threadId.load(), kCheckSpaceMessage, reinterpret_cast<WPARAM>(front), time);
}

void TypeToSearch::capsLockReleased(DWORD time) noexcept
{
    if (const DWORD thread = m_threadId.load())
        ::PostThreadMessageW(thread, kCapsLockMessage, 0, time);
}

// Raw Input follows the hook. A Space it saw but we didn't can mean a
// silent foreground switch (#648) or a hook Windows silently dropped.
// Never replay the key: Explorer may already have acted on it (#875).
void TypeToSearch::spacePassed(HWND front, DWORD time)
{
    const DWORD now = ::GetTickCount();
    const DWORD age = now - time;
    // The two timestamps can differ slightly. Also leave a newer press
    // alone if the GUI thread was busy when the older report went through.
    if (m_hold.holding() || age > 500 || (m_lastSpace && now - *m_lastSpace <= age + 100)
        || ::GetForegroundWindow() != front)
        return;
    const bool moved = m_front != front;
    const bool installed = m_hook != nullptr;
    lookAtFront();
    if (m_front != front || m_frontOurs || !(m_explorer || m_opus || m_dialog || (m_desktop && !m_desktopAttached)))
        return;
    const bool ready = (!installed && m_hook) || installHook();
    if (m_callbacks.previewIgnored) {
        Callbacks::PreviewIgnored info;
        info.why = !ready ? "hook-failed" : moved ? "front-refreshed" : "hook-refreshed";
        info.surface = m_explorer ? "explorer" : m_opus ? "opus" : m_dialog ? "dialog" : "desktop";
        m_callbacks.previewIgnored(std::move(info));
    }
}

void TypeToSearch::deliver(bool ready)
{
    ::PostThreadMessageW(m_threadId.load(), kDeliverMessage, ready ? 1 : 0, 0);
}

void TypeToSearch::giveBack(RequestId request, bool notFileList)
{
    ::PostThreadMessageW(m_threadId.load(), kGiveBackMessage, static_cast<WPARAM>(request), notFileList ? 1 : 0);
}

void TypeToSearch::handOver()
{
    ::PostThreadMessageW(m_threadId.load(), kHandOverMessage, 0, 0);
}

// The keys held go to the launcher as they are (handedOver), the hold ends as
// Hold::stop ends it. Keys typed after them come to its KeyRouter: the hook's
// calls are this thread's too, so none slips in ahead of them.
void TypeToSearch::handOverHeld()
{
    searchtyping::Hold::HandOver handed = m_hold.handOver();
    if (!handed.keys.empty()) {
        std::vector<KeyRouter::Key> keys = routedKeys(handed.keys);
        if (m_sentAt.load() == 0) { // the timing of the diagnostics, as if typed again
            m_sentPresses = static_cast<int>(keys.size());
            m_sentAt = std::chrono::steady_clock::now().time_since_epoch().count();
        }
        if (m_callbacks.handedOver)
            m_callbacks.handedOver(std::move(keys));
    }
    apply(std::move(handed.step));
}

TypeToSearch::Timing TypeToSearch::timing() const noexcept
{
    using Clock = std::chrono::steady_clock;
    const auto at = [](Clock::rep ticks) { return ticks ? Clock::time_point(Clock::duration(ticks)) : Clock::time_point {}; };
    return {at(m_firstKeyAt.load()), at(m_sentAt.load()), m_sentPresses.load()};
}

LRESULT CALLBACK TypeToSearch::keyboardProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code != HC_ACTION || !t_typing)
        return ::CallNextHookEx(nullptr, code, wParam, lParam);
    t_typing->m_hookEvents.fetch_add(1, std::memory_order_relaxed);
    const KBDLLHOOKSTRUCT event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    if (t_typing->handleKey(wParam, event))
        return 1; // seen by nobody else
    const LRESULT result = ::CallNextHookEx(nullptr, code, wParam, lParam);
    // What went on is counted after the rest of the chain, not before: a hook
    // later in it (AutoHotkey, PowerToys, PixPin) that sends keys sends them
    // from inside that call, and they come here (this hook called again) and
    // get to the window ahead of this one; a hook that takes the key (returns
    // nonzero) keeps it from the window. Counted before, Shift as the window
    // has it came out wrong, and so did the order the keys typed again went by
    // in. Once through, a key is on its way to the window, ahead of any that
    // comes here after it.
    t_typing->passedOn(wParam, event, result == 0);
    return result;
}

void CALLBACK TypeToSearch::foregroundProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD)
{
    // The window really in front now, not the one the event names: that
    // can be a part of it, or already gone. That one counts too when it is
    // an Explorer window left behind (foregroundChanged).
    if (t_typing)
        t_typing->foregroundChanged(::GetForegroundWindow(), hwnd);
}

// Count focus changes within the foreground process without querying the UI.
void CALLBACK TypeToSearch::focusProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
{
    if (t_typing)
        ++t_typing->m_focusMoves;
}

void TypeToSearch::watchFocusProcess(DWORD process)
{
    if (process == m_focusProcess)
        return;
    if (m_focusHook)
        ::UnhookWinEvent(m_focusHook);
    m_focusHook = nullptr;
    m_focusProcess = process;
    m_elsewhereAt.reset();
    if (process)
        m_focusHook = ::SetWinEventHook(EVENT_OBJECT_FOCUS, EVENT_OBJECT_FOCUS, nullptr, &TypeToSearch::focusProc,
            process, 0, WINEVENT_OUTOFCONTEXT);
}

void CALLBACK TypeToSearch::ownFrontProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD)
{
    if (!t_typing || !t_typing->m_frontOurs || hwnd != t_typing->m_front)
        return;
    if (event == EVENT_OBJECT_HIDE && (idObject != OBJID_WINDOW || idChild != CHILDID_SELF))
        return;
    t_typing->lookAtFront();
    if (t_typing->m_frontOurs && !t_typing->m_ownFrontCheckTimer) {
        t_typing->m_ownFrontCheckAttempts = 0;
        t_typing->m_ownFrontCheckTimer = ::SetTimer(nullptr, 0, kOwnFrontCheckMs, nullptr);
    }
}

void TypeToSearch::watchOwnFront(bool on)
{
    if (on == (m_ownHideHook != nullptr))
        return;
    if (on) {
        const DWORD pid = ::GetCurrentProcessId();
        m_ownHideHook = ::SetWinEventHook(EVENT_OBJECT_HIDE, EVENT_OBJECT_HIDE, nullptr,
            &TypeToSearch::ownFrontProc, pid, 0, WINEVENT_OUTOFCONTEXT);
        m_ownMinHook = ::SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZESTART, nullptr,
            &TypeToSearch::ownFrontProc, pid, 0, WINEVENT_OUTOFCONTEXT);
    } else {
        if (m_ownHideHook)
            ::UnhookWinEvent(std::exchange(m_ownHideHook, nullptr));
        if (m_ownMinHook)
            ::UnhookWinEvent(std::exchange(m_ownMinHook, nullptr));
        if (m_ownFrontCheckTimer) {
            ::KillTimer(nullptr, m_ownFrontCheckTimer);
            m_ownFrontCheckTimer = 0;
        }
        m_ownFrontCheckAttempts = 0;
    }
}

void TypeToSearch::stopDialogCheck()
{
    if (m_dialogCheckTimer) {
        ::KillTimer(nullptr, m_dialogCheckTimer);
        m_dialogCheckTimer = 0;
    }
    m_dialogCheckAttempts = 0;
}

// Told by its classes alone; whether it runs with more rights than Win顺
// (Windows would show the hook none of its keys) is asked here, as the front
// changes, not at every key.
TypeToSearch::Place TypeToSearch::placeOf(HWND window) const
{
    if (!window)
        return Place::None;
    const auto reachable = [window](Place place) { return integrity::higherThanOurs(window) ? Place::None : place; };
    if ((m_surfaces.dialog && window == m_dialogGiven.load())
        || (m_surfaces.preview && folderview::isShellFileDialog(window)))
        return reachable(Place::Dialog);
    if ((m_surfaces.explorer || m_surfaces.pasteFile || m_surfaces.preview)
        && folderview::classifyWindow(window).surface == folderview::Surface::Explorer)
        return reachable(Place::Explorer);
    if ((m_surfaces.opus || m_surfaces.preview) && folderview::isOpusLister(window)) {
        const Place place = reachable(Place::Opus);
        if (place == Place::None) { // in the log once, for whoever finds Space dead there (#642)
            static std::once_flag said;
            std::call_once(said, [] {
                qInfo("TypeToSearch: Directory Opus runs with more rights than WinShun: Space and typing there are not heard");
            });
        }
        return place;
    }
    if (m_surfaces.arke) {
        wchar_t name[32] {};
        if (::GetClassNameW(window, name, static_cast<int>(std::size(name))) && std::wstring_view(name) == L"ArkeWindow")
            return reachable(Place::Arke); // excludes ArkeWindow.Popup
    }
    if (m_surfaces.oneCommander && isOneCommander(window))
        return reachable(Place::OneCommander);
    if (m_surfaces.pasteFile || m_surfaces.desktop || m_surfaces.preview) {
        const folderview::DesktopHost host = folderview::desktopHostOf(window);
        if (host == folderview::DesktopHost::Shell)
            return reachable(Place::Desktop);
        if (host == folderview::DesktopHost::Attached && m_surfaces.desktop) {
            DWORD process = 0;
            ::GetWindowThreadProcessId(window, &process);
            if (process != ::GetCurrentProcessId())
                return reachable(Place::AttachedDesktop);
        }
    }
    return Place::None;
}

// Still the active window of its thread while not in front: brought forward
// now, it comes with no foreground event. No message sent.
bool TypeToSearch::activeBehind(HWND window)
{
    return window && activeWindowOf(window) == window;
}

// The window to keep apart as the hook starts (searchtyping::waitingBehind):
// the top-level windows looked at by their threads' state and their classes
// alone, as at the events, with no message sent to them. EnumWindows lists
// them top down and calls back on this thread, from inside the call.
HWND TypeToSearch::openedBehind(HWND front) const
{
    struct Search {
        const TypeToSearch* typing;
        std::vector<searchtyping::Behind<HWND>> windows;
    } search {this, {}};
    ::EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            auto& search = *reinterpret_cast<Search*>(data);
            if (activeBehind(window) && search.typing->placeOf(window) != Place::None)
                search.windows.push_back({window, true});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return searchtyping::waitingBehind(front, search.windows);
}

void TypeToSearch::foregroundChanged(HWND window, HWND named)
{
    stopDialogCheck();
    const HWND left = std::exchange(m_front, window);
    m_startInFront = m_surfaces.startMenu && isStartMenu(window);
    if (!m_startInFront)
        m_windowsSearch = false; // Left Alt counts for one opening
    // Explorer raises this event when it goes to another folder too
    // (docs/pitfalls.md), so a window that was something else (Home) and now
    // shows a folder is seen as often as needed; which folder is asked only
    // when typed in.
    const Place place = m_startInFront ? Place::None : placeOf(window);
    m_explorer = place == Place::Explorer ? window : nullptr;
    m_opus = place == Place::Opus ? window : nullptr;
    m_paneWindow = place == Place::OneCommander || place == Place::Arke ? window : nullptr;
    m_pane = place == Place::Arke ? Pane::Arke : Pane::OneCommander;
    m_desktopAttached = place == Place::AttachedDesktop;
    m_desktop = place == Place::Desktop || m_desktopAttached ? window : nullptr;
    m_dialog = place == Place::Dialog ? window : nullptr;
    // One that may come to the front later with no event: the one the event
    // names while another stays in front (or before GetForegroundWindow says
    // so), the one just left (given the front back before its thread heard of
    // losing it: FrontKeeper), the one kept from before, and the desktop, each
    // while it can.
    const auto counted = [this, window](HWND other) {
        return other != window && placeOf(other) != Place::None ? other : nullptr;
    };
    const HWND kept = m_behind;
    const HWND desktop = activeWindowOf(::GetShellWindow());
    m_behind = searchtyping::waitingBehind<HWND>(
        window, {{counted(named), true}, {counted(left), activeBehind(left)}, {counted(kept), activeBehind(kept)}, {counted(desktop), true}});
    m_pasteTaken = false; // V's release goes where the front went
    m_previewKeys.frontChanged();
    m_elsewhereAt.reset(); // OneCommander, Arke / attached desktop cooldown: not after the front moved
    DWORD process = 0;
    if (window)
        ::GetWindowThreadProcessId(window, &process);
    m_frontOurs = process != 0 && process == ::GetCurrentProcessId();
    m_diagFrontOurs.store(m_frontOurs, std::memory_order_relaxed);
    m_diagExplorerFront.store(m_explorer != nullptr, std::memory_order_relaxed);
    m_diagOpusFront.store(m_opus != nullptr, std::memory_order_relaxed);
    m_diagPaneFront.store(m_paneWindow != nullptr, std::memory_order_relaxed);
    m_diagDesktopFront.store(m_desktop != nullptr, std::memory_order_relaxed);
    m_diagDialogFront.store(m_dialog != nullptr, std::memory_order_relaxed);
    m_diagBehind.store(m_behind != nullptr, std::memory_order_relaxed);
    // Standard Open/Save dialogs can create DUIViewWndClassName / SHELLDLL_DefView
    // after EVENT_SYSTEM_FOREGROUND (docs/pitfalls/input-dialogs-and-explorer.md).
    // Recheck briefly so Space preview works even when DialogBar/DialogJump are off.
    if (m_surfaces.preview && !m_frontOurs && place == Place::None && window) {
        wchar_t cls[16] {};
        if (::GetClassNameW(window, cls, static_cast<int>(std::size(cls))) > 0
            && std::wstring_view(cls) == L"#32770" && !integrity::higherThanOurs(window)) {
            m_dialogCheckTimer = ::SetTimer(nullptr, 0, 350, nullptr);
        }
    }
    // Focus events while OneCommander, Arke or a desktop-attached organizer is in front
    // (counted from its popups too: rename and search fields).
    if (m_paneWindow || (m_desktop && m_desktopAttached))
        watchFocusProcess(process);
    else if (!process || process != m_focusProcess)
        watchFocusProcess(0);
    // Always watch our own foreground window hide/minimize so the hook re-arms
    // even if Explorer returns to the front without an EVENT_SYSTEM_FOREGROUND
    // and m_behind was null (#831).
    watchOwnFront(m_frontOurs);
    setHooked(wantsHook());
    // Keys waiting for Win顺 to come to the front: maybe now. Looked at from
    // the loop, as the timer's are, not from here: the event can come while
    // the hook waits in CallNextHookEx (as the keys a later hook sends do),
    // in the middle of a key the hold has not counted yet (went()), and a
    // batch typed again then started from Shift as it was before that key.
    if (m_frontTimer)
        ::PostThreadMessageW(m_threadId.load(), kLookAgainMessage, 0, 0);
}

bool TypeToSearch::wantsHook() const
{
    const bool watched = m_startInFront || m_explorer || m_opus || m_paneWindow || m_desktop || m_dialog;
    return searchtyping::wantsHook(m_hold.holding(), m_frontOurs, watched, m_behind != nullptr);
}

// Install first so that a failed replacement leaves the old hook intact.
bool TypeToSearch::installHook()
{
    const HHOOK next = ::SetWindowsHookExW(WH_KEYBOARD_LL, &TypeToSearch::keyboardProc, ::GetModuleHandleW(nullptr), 0);
    if (!next) {
        logLine(true, std::format("could not install keyboard hook: error {}", ::GetLastError()));
        return false;
    }
    if (const HHOOK old = std::exchange(m_hook, next)) {
        ::UnhookWindowsHookEx(old);
        m_capsLockHeld = false;
    }
    m_hooked.store(true, std::memory_order_release);
    return true;
}

void TypeToSearch::setHooked(bool hooked)
{
    if (hooked == (m_hook != nullptr))
        return;
    if (hooked) {
        installHook();
    } else {
        ::UnhookWindowsHookEx(m_hook);
        m_hook = nullptr;
        m_hooked.store(false, std::memory_order_release);
        // Nothing is seen go by now: a Caps Lock let go of while unhooked
        // would never be seen coming up, and would keep every key a chord.
        m_capsLockHeld = false;
    }
}

// Whether m_explorer is in front and the files and folders it shows have the
// keyboard focus (not a name being renamed, the address bar, the search box,
// the navigation pane), with no menu of the window's open over them (GitHub
// #37), and which tab they are. GetGUIThreadInfo reads the other thread's
// state without sending it anything: safe inside the hook, microseconds.
bool TypeToSearch::explorerFocused(HWND& tab) const
{
    GUITHREADINFO info {sizeof info};
    if (!m_explorer || ::GetForegroundWindow() != m_explorer
        || !::GetGUIThreadInfo(::GetWindowThreadProcessId(m_explorer, nullptr), &info) || !info.hwndFocus)
        return false;
    const folderview::Hit hit = folderview::classify(info.hwndFocus, {});
    const bool itemsView = hit.surface == folderview::Surface::Explorer && hit.root == m_explorer;
    if (searchtyping::focusOf(static_cast<unsigned>(info.flags), itemsView) != searchtyping::Focus::ItemsView)
        return false;
    tab = hit.tab;
    return true;
}

// Only Opus's file display itself, not its child editors or an open menu
// (its own menus leave the focus there: folderview::opusTypingView).
bool TypeToSearch::opusFocused(HWND& tab) const
{
    if (!m_opus || ::GetForegroundWindow() != m_opus)
        return false;
    const HWND view = folderview::opusTypingView(m_opus);
    if (!view)
        return false;
    tab = view;
    return true;
}

// A single-HWND file manager has the keyboard and no menu is open.
// What inside it has the focus is asked later (App). Not while keys typed
// there were just found to be for something else (giveBack's notFileList):
// those after them are let through, each one keeping that going.
bool TypeToSearch::paneFocused()
{
    GUITHREADINFO info {sizeof info};
    if (!m_paneWindow || ::GetForegroundWindow() != m_paneWindow
        || !::GetGUIThreadInfo(::GetWindowThreadProcessId(m_paneWindow, nullptr), &info)
        || searchtyping::focusOf(static_cast<unsigned>(info.flags), info.hwndFocus == m_paneWindow)
            != searchtyping::Focus::ItemsView)
        return false;
    const DWORD now = ::GetTickCount();
    if (m_elsewhereAt && *m_elsewhereAt == m_focusMoves && now - m_elsewhereKey < kElsewhereMs) {
        m_elsewhereKey = now;
        return false;
    }
    m_elsewhereAt.reset();
    return true;
}

// A file list is the shell's view in the dialog (SHELLDLL_DefView), Windows'
// list or the classic one; not the name box, the address bar, the navigation
// pane or a name being renamed (an Edit under the view).
bool TypeToSearch::dialogFocused(HWND& view) const
{
    GUITHREADINFO info {sizeof info};
    if (!m_dialog || ::GetForegroundWindow() != m_dialog
        || !::GetGUIThreadInfo(::GetWindowThreadProcessId(m_dialog, nullptr), &info) || !info.hwndFocus)
        return false;
    wchar_t cls[64] {};
    const bool textInput = ::GetClassNameW(info.hwndFocus, cls, static_cast<int>(std::size(cls))) > 0
        && searchtyping::isTextInputClass(cls);
    const bool itemsView = !textInput && folderview::inShellView(info.hwndFocus)
        && ::GetAncestor(info.hwndFocus, GA_ROOT) == m_dialog;
    if (searchtyping::focusOf(static_cast<unsigned>(info.flags), itemsView) != searchtyping::Focus::ItemsView)
        return false;
    view = info.hwndFocus;
    return true;
}

bool TypeToSearch::sourceFocused() const
{
    GUITHREADINFO info {sizeof info};
    return m_sourceWindow && ::GetForegroundWindow() == m_sourceWindow
        && ::GetGUIThreadInfo(::GetWindowThreadProcessId(m_sourceWindow, nullptr), &info)
        && info.hwndFocus == m_sourceFocus
        && searchtyping::focusOf(static_cast<unsigned>(info.flags), true) == searchtyping::Focus::ItemsView;
}

folderview::DesktopFocus TypeToSearch::desktopFocus(HWND& focusWindow)
{
    focusWindow = nullptr;
    if (!m_desktop || ::GetForegroundWindow() != m_desktop)
        return folderview::DesktopFocus::None;
    const folderview::DesktopFocus kind = folderview::desktopTypingFocus(m_desktop, &focusWindow);
    if (kind != folderview::DesktopFocus::Attached)
        return kind;
    DWORD focusPid = 0;
    if (focusWindow)
        ::GetWindowThreadProcessId(focusWindow, &focusPid);
    if (!focusPid || focusPid == ::GetCurrentProcessId() || integrity::higherThanOurs(focusWindow))
        return folderview::DesktopFocus::None;
    return stillElsewhere(focusPid) ? folderview::DesktopFocus::None : kind;
}

// Keys typed there were given back a moment ago and its focus has not moved
// since: these go straight to it too. Else forgotten.
bool TypeToSearch::stillElsewhere(DWORD process)
{
    const DWORD now = ::GetTickCount();
    if (m_elsewhereAt && m_focusProcess == process && *m_elsewhereAt == m_focusMoves
        && now - m_elsewhereKey < kElsewhereMs) {
        m_elsewhereKey = now;
        return true;
    }
    m_elsewhereAt.reset();
    return false;
}

// A window can come to the front with no foreground event to say so
// (m_behind; the desktop after Win+D from a folder window too, whose keys
// were then still taken for that window's): seen as a key comes.
void TypeToSearch::lookAtFront()
{
    const HWND front = ::GetForegroundWindow();
    if (front && front != m_front)
        foregroundChanged(front, nullptr);
}

// Ctrl+V on the files of an Explorer folder or the desktop's icons, with words
// or a picture on the clipboard and no files: made a file there by the stub.
// The clipboard is asked by its formats alone (no program is asked), only once
// the focus is right.
bool TypeToSearch::handlePaste(bool press)
{
    if (!press) {
        const bool taken = std::exchange(m_pasteTaken, false);
        return taken; // V's release, after its press was taken
    }
    if (m_pasteTaken)
        return true; // held down: one file for one press
    HWND view = nullptr;
    HWND tab = nullptr;
    HWND desktopFocusWnd = nullptr;
    if (explorerFocused(tab))
        view = tab;
    else if (desktopFocus(desktopFocusWnd) == folderview::DesktopFocus::Shell)
        view = m_desktop;
    if (!view || !pastefile::takesCtrlV(pastefile::clipboardOffer()))
        return false;
    m_pasteTaken = true;
    if (m_callbacks.pastedInto)
        m_callbacks.pastedInto(view);
    return true;
}

// 空格预览: whether the files have the keyboard is asked only for a press
// that could mean something here (a release goes with its press). Not while a
// window of Win顺's takes its keys over the folder: they are its.
bool TypeToSearch::handlePreviewKey(UINT vk, bool press)
{
    const unsigned state = m_previewState.load();
    spacepreview::Context now;
    now.showing = (state & kPreviewShowing) != 0;
    HWND root = nullptr;
    HWND tab = nullptr;
    if (press && m_routed.load() == 0 && !m_startInFront) {
        HWND focus = nullptr;
        if (explorerFocused(tab))
            root = m_explorer;
        else if (opusFocused(tab))
            root = m_opus;
        else if (dialogFocused(tab))
            root = m_dialog;
        else if (!m_desktopAttached && desktopFocus(focus) == folderview::DesktopFocus::Shell)
            root = m_desktop;
    }
    if (root) {
        now.files = true;
        now.ctrl = held(VK_CONTROL);
        now.shift = held(VK_SHIFT);
        now.altOrWin = held(VK_MENU) || held(VK_LWIN) || held(VK_RWIN) || m_capsLockHeld;
        now.dragging = held(VK_LBUTTON) || held(VK_RBUTTON) || held(VK_MBUTTON);
        now.others = vk == VK_SPACE && !now.showing && extpreview::othersRunning();
        now.textPicked = (state & kPreviewTextPicked) != 0;
        now.hasText = (state & kPreviewHasText) != 0;
        now.holdsFile = (state & kPreviewHoldsFile) != 0;
        now.singleColumn = (state & kPreviewSingleColumn) != 0;
        now.canScroll = (state & kPreviewCanScroll) != 0;
        now.canZoom = (state & kPreviewCanZoom) != 0;
    }
    const spacepreview::Decision decision = m_previewKeys.key(vk, press, now, ::GetTickCount());
    if (decision.act != spacepreview::Act::None) {
        // At once, not once App has caught up: a second Space right after closes.
        if (decision.act == spacepreview::Act::Show)
            m_previewState |= kPreviewShowing;
        else if (decision.act == spacepreview::Act::Close || decision.act == spacepreview::Act::Release)
            m_previewState = 0;
        if (m_callbacks.preview)
            m_callbacks.preview(decision.act, root, tab, vk);
    } else if (vk == VK_SPACE && press && m_callbacks.previewIgnored && !m_startInFront
        && (m_explorer || m_opus || m_dialog || (m_desktop && !m_desktopAttached))) {
        const unsigned routed = m_routed.load();
        const spacepreview::IgnoreReason reason = m_previewKeys.lastIgnore();
        const char* why = "unknown";
        std::uint32_t bit = 1u << 7;
        if (reason == spacepreview::IgnoreReason::NotFiles) {
            if (routed != 0) {
                why = "routed";
                bit = 1u << 0;
            } else {
                why = "focus-not-items";
                bit = 1u << 1;
            }
        } else if (reason == spacepreview::IgnoreReason::Modifiers) {
            why = "modifiers";
            bit = 1u << 2;
        } else if (reason == spacepreview::IgnoreReason::Dragging) {
            why = "dragging";
            bit = 1u << 3;
        } else if (reason == spacepreview::IgnoreReason::OthersRunning) {
            why = "others-running";
            bit = 1u << 4;
        } else if (reason == spacepreview::IgnoreReason::TypingCooldown) {
            why = "typing-cooldown";
            bit = 1u << 5;
        } else if (reason == spacepreview::IgnoreReason::AlreadyTaken) {
            why = "already-taken";
            bit = 1u << 6;
        }
        const DWORD nowMs = ::GetTickCount();
        if (nowMs - m_ignoreSince >= 1000) {
            m_ignoreSince = nowMs;
            m_reportedIgnoreMask = 0;
        }
        if ((m_reportedIgnoreMask & bit) == 0) {
            m_reportedIgnoreMask |= bit;
            Callbacks::PreviewIgnored info;
            info.why = why;
            info.surface = m_explorer ? "explorer" : m_opus ? "opus" : m_dialog ? "dialog" : "desktop";
            info.routed = routed;
            info.showing = now.showing;
            info.modifiers = (held(VK_CONTROL) ? 1u : 0u) | (held(VK_SHIFT) ? 2u : 0u) | (held(VK_MENU) ? 4u : 0u)
                | ((held(VK_LWIN) || held(VK_RWIN)) ? 8u : 0u) | (m_capsLockHeld ? 16u : 0u)
                | (held(VK_LBUTTON) ? 32u : 0u) | (held(VK_RBUTTON) ? 64u : 0u) | (held(VK_MBUTTON) ? 128u : 0u);
            if (reason == spacepreview::IgnoreReason::NotFiles && routed == 0) {
                const HWND watchedRoot = m_explorer ? m_explorer : m_opus ? m_opus : m_dialog ? m_dialog : m_desktop;
                info.sameRoot = ::GetForegroundWindow() == watchedRoot;
                GUITHREADINFO gui {sizeof gui};
                if (watchedRoot && ::GetGUIThreadInfo(::GetWindowThreadProcessId(watchedRoot, nullptr), &gui)) {
                    info.guiFlags = static_cast<unsigned>(gui.flags);
                    wchar_t cls[64] {};
                    if (gui.hwndFocus && ::GetClassNameW(gui.hwndFocus, cls, static_cast<int>(std::size(cls))) > 0)
                        info.focusClass = cls;
                    if (const HWND parent = gui.hwndFocus ? ::GetParent(gui.hwndFocus) : nullptr) {
                        cls[0] = L'\0';
                        if (::GetClassNameW(parent, cls, static_cast<int>(std::size(cls))) > 0)
                            info.parentClass = cls;
                    }
                }
            }
            m_callbacks.previewIgnored(std::move(info));
        }
    }
    return decision.take;
}

bool TypeToSearch::handleKey(WPARAM message, const KBDLLHOOKSTRUCT& event)
{
    const UINT vk = event.vkCode;
    const bool press = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    if (press && vk == VK_SPACE)
        m_lastSpace = ::GetTickCount();
    if (press && !m_hold.holding())
        lookAtFront();
    // Ours too: the clipboard panel's paste, an entry picked with a folder in
    // front, is a paste into it all the same. Not while the launcher's keys
    // are routed to it over the folder: Ctrl+V pastes into its search box;
    // nor the user's Ctrl+V while the clipboard's or the menu's are.
    const unsigned routed = m_routed.load();
    const bool routedAway = (routed & static_cast<unsigned>(Router::Launcher)) != 0
        || (routed != 0 && !isOwnInput(event.dwExtraInfo));
    if (vk == 'V' && m_surfaces.pasteFile && !m_hold.holding() && !m_startInFront && (!routedAway || m_pasteTaken)
        && (m_pasteTaken
            || (press && held(VK_CONTROL) && !held(VK_SHIFT) && !held(VK_MENU) && !held(VK_LWIN) && !held(VK_RWIN)))
        && handlePaste(press))
        return true;
    // Ours: being typed again, given back, the Esc that closes the Start
    // menu for the launcher (win::bringToFront). Other programs' are typing
    // all the same (keys remapped by AutoHotkey or PowerToys, the on-screen
    // keyboard).
    if (isOwnInput(event.dwExtraInfo))
        return false;
    if (vk == VK_CAPITAL) {
        m_capsLockHeld = press;
        m_capsLockEventAt = event.time;
    }
    // Keys that leave a text box of the Start menu's: the next one is asked
    // about again, so that a search typed right after goes to Win顺.
    if (press && m_startInFront && (vk == VK_RETURN || vk == VK_ESCAPE || vk == VK_TAB))
        m_elsewhereAt.reset();
    if (m_surfaces.preview && !m_hold.holding() && spacepreview::concerns(vk) && handlePreviewKey(vk, press))
        return true;
    if (!m_hold.holding() && !startsHold(vk, press))
        return false;
    switch (m_hold.key(keyEvent(message, event), &altGrChars)) {
    case searchtyping::Hold::Take::No:
        return false;
    case searchtyping::Hold::Take::YesMask:
        // The window in front saw Shift go down, and with the key held back
        // it would see it come up alone: a tap, which input methods take for
        // their switch between Chinese and English ("Desktop" with Sogou or
        // Microsoft Pinyin in Chinese: the mode switched for the user, GitHub
        // #103). The mask goes to it now; the key keeps its Shift for when it
        // is typed again (searchtyping::retype).
        sendMask();
        return true;
    case searchtyping::Hold::Take::Yes:
        return true;
    }
    return false;
}

// No hold on: whether the key starts one (begun then; handleKey takes the key).
// None while the keys of a window of Win顺's are routed to it (the launcher,
// the clipboard, the folder menu): typed over that folder, they are its (its
// KeyRouter, called first, asks the hooks after it first).
bool TypeToSearch::startsHold(UINT vk, bool press)
{
    if (m_routed.load() != 0)
        return false;
    if (searchtyping::isModifier(vk)) {
        if (press && vk == VK_LMENU && m_startInFront)
            m_windowsSearch = true;
        return false;
    }
    // Caps Lock held down counts as a chord too: CapsLock+ (AutoHotkey) keeps
    // it pressed for every key of its own (CapsLock+R is Delete, CapsLock+J the
    // down arrow), and those letters would otherwise start a search here and
    // leave the tool's key to Win顺. Held down, not toggled on: Caps Lock on
    // while letters are typed is ordinary typing.
    // Read as the hook saw it go by, not with GetAsyncKeyState: this hook is
    // installed later than AutoHotkey's, so it is called first and does see
    // Caps Lock, while a key another hook takes never reaches the async key
    // state (nothing else in this file is read that way either, and
    // docs/pitfalls.md warns about it).
    const bool combination = held(VK_CONTROL) || held(VK_MENU) || held(VK_LWIN) || held(VK_RWIN)
        || m_capsLockHeld;
    if (!press || combination)
        return false; // AltGr too: its left Ctrl is down
    // A mouse button down: a file pressed or being dragged. A key then is the drag's (the drop
    // pie's key, GitHub #327: the box came up beside the pie, the key in its field), not a search.
    if (held(VK_LBUTTON) || held(VK_RBUTTON) || held(VK_MBUTTON))
        return false;
    HWND tab = nullptr;
    HWND source = nullptr;
    HWND desktopFocusWnd = nullptr;
    bool opus = false;
    bool pane = false;
    bool desktop = false;
    bool desktopAttached = false;
    bool dialog = false;
    if (m_startInFront) {
        if (m_windowsSearch || !searchtyping::startsTyping(vk))
            return false;
        DWORD process = 0;
        ::GetWindowThreadProcessId(::GetForegroundWindow(), &process);
        if (stillElsewhere(process))
            return false; // a text box of the menu's own had the keys back
        watchFocusProcess(process);
        m_focusMovesAtHold = m_focusMoves;
    } else if (m_surfaces.opus && m_opus && ::GetForegroundWindow() == m_opus) {
        if (!searchtyping::opusStarts(vk, press, combination, held(VK_SHIFT), searchtyping::Focus::ItemsView, false)
            || !opusFocused(tab))
            return false;
        source = m_opus;
        opus = true;
    } else if (m_paneWindow && ::GetForegroundWindow() == m_paneWindow) {
        // As in Opus: letters and digits, which its own type-to-filter
        // takes; symbols, Space and the rest stay its.
        if (!searchtyping::opusStarts(vk, press, combination, held(VK_SHIFT), searchtyping::Focus::ItemsView, false)
            || !paneFocused())
            return false;
        source = m_paneWindow;
        pane = true;
        m_focusMovesAtHold = m_focusMoves;
    } else if (m_surfaces.desktop && m_desktop && ::GetForegroundWindow() == m_desktop) {
        // As in an Explorer folder: the keys that would jump to an icon by
        // its name, while the desktop (native shell or desktop-attached layer)
        // has the keyboard and no rename/text input/menu is active.
        if (!searchtyping::explorerStarts(vk, press, combination, searchtyping::Focus::ItemsView, false))
            return false;
        const folderview::DesktopFocus kind = desktopFocus(desktopFocusWnd);
        if (kind == folderview::DesktopFocus::None)
            return false;
        if (kind == folderview::DesktopFocus::Attached) {
            DWORD focusPid = 0;
            if (desktopFocusWnd)
                ::GetWindowThreadProcessId(desktopFocusWnd, &focusPid);
            watchFocusProcess(focusPid);
            m_focusMovesAtHold = m_focusMoves;
            desktopAttached = true;
        }
        source = m_desktop;
        desktop = true;
    } else if (m_surfaces.dialog && m_dialog && m_dialog == m_dialogGiven.load()
        && ::GetForegroundWindow() == m_dialog) {
        // As in an Explorer folder: the keys that would jump to a name in its
        // file list.
        if (!searchtyping::explorerStarts(vk, press, combination, searchtyping::Focus::ItemsView, false))
            return false;
        if (!dialogFocused(tab))
            return false;
        source = m_dialog;
        dialog = true;
    } else if (m_surfaces.explorer && m_explorer) {
        // The key alone first; what has the focus is asked only for one that
        // would start a search.
        if (!searchtyping::explorerStarts(vk, press, combination, searchtyping::Focus::ItemsView, false))
            return false;
        if (!explorerFocused(tab))
            return false;
        source = m_explorer;
    } else {
        return false;
    }
    // Until the hold ends the hook must see every key: also those typed
    // into the launcher once it is in front, and its own keys typed again
    // as they go by. While the process takes the keyboard's Raw Input (the
    // double Ctrl, the drop pie: on by default), Windows does not call the
    // hook while a window of Win顺's is in front, so keys typed then went
    // straight in, ahead of those still held ("baidu" came out "dbaiu":
    // the launcher came to the front between "i" and "d", GitHub #66;
    // docs/pitfalls.md). Set aside now, before the launcher is asked for.
    if (!m_rawInputAside)
        m_rawInputAside.emplace(&logLine);
    // From here on Shift is the one the hook sees go by, not
    // GetAsyncKeyState's: that one also has the Shift typed again with
    // the keys held while it is on its way, and a key typed just then was
    // taken for a capital ("Desktop" came out "DEsktop"). Nothing of
    // Win顺's is on its way now.
    apply(m_hold.begin(source != nullptr, {.left = held(VK_LSHIFT), .right = held(VK_RSHIFT)}, ::GetTickCount()));
    m_firstKeyAt = std::chrono::steady_clock::now().time_since_epoch().count();
    m_sentAt = 0;
    m_sentPresses = 0;
    m_sourceWindow = source;
    GUITHREADINFO focus {sizeof focus};
    m_sourceFocus = source && ::GetGUIThreadInfo(::GetWindowThreadProcessId(source, nullptr), &focus)
        ? focus.hwndFocus
        : nullptr;
    if (source) {
        const RequestId request = ++g_nextFolderRequest;
        m_pendingRequest = request;
        if (desktop) {
            if (m_callbacks.typedOnDesktop)
                m_callbacks.typedOnDesktop(source, desktopFocusWnd, desktopAttached, vk, request);
        } else if (pane) {
            if (m_callbacks.typedInPane)
                m_callbacks.typedInPane(m_pane, source, vk, request);
        } else if (dialog) {
            if (m_callbacks.typedInDialog)
                m_callbacks.typedInDialog(source, vk, request);
        } else if (const auto& callback = opus ? m_callbacks.typedInOpus : m_callbacks.typedInExplorer) {
            callback(source, tab, vk, request);
        }
    } else if (m_callbacks.typedInStart) {
        const RequestId request = ++g_nextFolderRequest;
        m_pendingRequest = request;
        m_callbacks.typedInStart(request);
    }
    return true;
}

// After the rest of the chain (keyboardProc): one of Win顺's own keys typed
// again went by, the last of them letting the keys typed meanwhile follow,
// once out of the hook (a posted message comes after the hooks' calls already
// waiting); and a key that got to the window counts as the window has it.
void TypeToSearch::passedOn(WPARAM message, const KBDLLHOOKSTRUCT& event, bool delivered)
{
    if (!m_hold.holding())
        return;
    const searchtyping::Hold::KeyEvent key = keyEvent(message, event);
    if (key.own && m_hold.ownPassed(key.vk, !key.press))
        ::PostThreadMessageW(m_threadId.load(), kPassedMessage, 0, 0);
    if (delivered)
        m_hold.went(key);
}

// What is in front, for the hold. Qt can call the launcher active while the
// Start menu still is in front (its Esc came while it was still opening),
// and the Start menu can take the front back a few milliseconds after the
// launcher got it (Windows slow to start it): typed then, the keys went into
// Windows' search (GitHub #66). So the keys for the launcher wait for a window
// of Win顺's, looked for at each foreground event and every kFrontPollMs, and
// with the Start menu in front again the launcher is asked for once more
// (searchtyping::delivery), until the hold runs out.
searchtyping::Hold::Front TypeToSearch::front() const
{
    const HWND window = ::GetForegroundWindow();
    DWORD pid = 0;
    if (window)
        ::GetWindowThreadProcessId(window, &pid);
    const bool startMenu = isStartMenu(window);
    // Given back, the keys go to where they were typed and nowhere else: the
    // file display, or the Start menu while it is still in front.
    return {.ours = window && pid == ::GetCurrentProcessId(),
        .startMenu = startMenu,
        .sourceFocused = m_hold.forFolder() ? sourceFocused() : startMenu};
}

// Does what the hold says: the keys typed again (in order, each with Shift as
// it was pressed, as Win顺's own; the hold goes on until the last of them
// has gone down the hook chain, so a key typed or let go meanwhile follows
// them: let through at once, it went in among them, q down, z down, z up,
// q up, and "qz" came out "zq", GitHub #39), the timer, asking for the
// launcher again, looking at the front again shortly; and the end.
void TypeToSearch::apply(searchtyping::Hold::Step step)
{
    if (step.askAgain && m_callbacks.typed)
        m_callbacks.typed(); // over the taskbar again; its Esc closes the Start menu
    if (step.timerMs)
        restartTimer(*step.timerMs);
    if (step.lookAgain) {
        if (!m_frontTimer)
            m_frontTimer = ::SetTimer(nullptr, 0, kFrontPollMs, nullptr);
    } else if (!step.send.empty() || step.ended) {
        ::KillTimer(nullptr, m_frontTimer);
        m_frontTimer = 0;
    }
    if (!step.send.empty()) {
        if (step.intoLauncher && m_sentAt.load() == 0) { // the first into the launcher in this hold (timing)
            m_sentPresses = static_cast<int>(std::ranges::count_if(step.send, [](const searchtyping::Stroke& stroke) {
                return !stroke.release && !searchtyping::isShift(stroke.vk) && stroke.vk != kMaskKey;
            }));
            m_sentAt = std::chrono::steady_clock::now().time_since_epoch().count();
        }
        // Not all went in (blocked: the secure desktop, a window of higher
        // integrity in front): what went down among those is let go, and
        // Shift set right, tried once (searchtyping::Hold::sent).
        if (const std::size_t inserted = sendStrokes(step.send, step.intoLauncher); inserted < step.send.size())
            apply(m_hold.sent(inserted));
    }
    if (step.ended)
        endHolding();
}

void TypeToSearch::restartTimer(UINT ms)
{
    ::KillTimer(nullptr, m_timer);
    m_timer = ::SetTimer(nullptr, 0, ms, nullptr);
}

void TypeToSearch::endHolding()
{
    m_pendingRequest = 0;
    m_sourceWindow = nullptr;
    m_sourceFocus = nullptr;
    ::KillTimer(nullptr, m_timer);
    m_timer = 0;
    ::KillTimer(nullptr, m_frontTimer);
    m_frontTimer = 0;
    lookAtFront(); // pick up Win顺 in front before deciding whether the hook stays (#770)
    setHooked(wantsHook()); // the launcher is in front: gone
    m_rawInputAside.reset(); // after the hook went, if it did: both with the launcher in front blind every hook
}

namespace {

constexpr UINT_PTR kKeysWatchId = 0x5748; // "WH": LauncherKeysWatch (shellcontext's is "WK")

} // namespace

void LauncherKeysWatch::start(HWND window)
{
    stop();
    m_changed = false;
    m_inFrame = false;
    m_drawn = 0;
    if (window && ::SetWindowSubclass(window, &LauncherKeysWatch::proc, kKeysWatchId, reinterpret_cast<DWORD_PTR>(this)))
        m_window = window;
}

LauncherKeysWatch::Seen LauncherKeysWatch::stop()
{
    if (m_window) {
        ::RemoveWindowSubclass(m_window, &LauncherKeysWatch::proc, kKeysWatchId);
        m_window = nullptr;
        m_changed = false;
        m_inFrame = false;
        if (const Clock::rep drawn = m_drawn.exchange(0))
            m_seen.drawn = Clock::time_point(Clock::duration(drawn));
    }
    return std::exchange(m_seen, {});
}

void LauncherKeysWatch::fieldGot(bool text)
{
    if (!m_window)
        return;
    Clock::time_point& at = text ? m_seen.text : m_seen.preedit;
    if (at != Clock::time_point {})
        return;
    at = Clock::now();
    changed();
}

void LauncherKeysWatch::changed()
{
    if (m_drawn.load() == 0)
        m_changed = true;
}

void LauncherKeysWatch::synchronized() noexcept
{
    if (m_changed.exchange(false))
        m_inFrame = true;
}

void LauncherKeysWatch::frameSwapped() noexcept
{
    if (m_inFrame.exchange(false) && m_drawn.load() == 0)
        m_drawn = Clock::now().time_since_epoch().count();
}

LRESULT CALLBACK LauncherKeysWatch::proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data)
{
    auto& watch = *reinterpret_cast<LauncherKeysWatch*>(data);
    Seen& seen = watch.m_seen;
    const auto first = [](Clock::time_point& at) {
        if (at != Clock::time_point {})
            return false;
        at = Clock::now();
        return true;
    };
    switch (msg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (seen.keys++ == 0) {
            seen.key = Clock::now();
            seen.imeTook = wParam == VK_PROCESSKEY; // only that: never which key
        }
        break;
    case WM_IME_STARTCOMPOSITION:
        first(seen.composition);
        break;
    case WM_IME_NOTIFY:
        if (wParam == IMN_OPENCANDIDATE || wParam == IMN_CHANGECANDIDATE)
            first(seen.candidates);
        break;
    case WM_NCDESTROY: // a subclass must go before its window (never while watching, normally)
        ::RemoveWindowSubclass(hwnd, &LauncherKeysWatch::proc, kKeysWatchId);
        watch.m_window = nullptr;
        break;
    default:
        break;
    }
    return ::DefSubclassProc(hwnd, msg, wParam, lParam);
}

InputMethodInfo activeInputMethod()
{
    InputMethodInfo info;
    info.layout = reinterpret_cast<std::uintptr_t>(::GetKeyboardLayout(0));
    Microsoft::WRL::ComPtr<ITfInputProcessorProfileMgr> manager;
    if (FAILED(::CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager))))
        return info;
    TF_INPUTPROCESSORPROFILE profile {};
    if (FAILED(manager->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &profile))
        || profile.dwProfileType != TF_PROFILETYPE_INPUTPROCESSOR)
        return info; // a keyboard layout alone: its HKL says it all
    wchar_t clsid[40] {};
    if (::StringFromGUID2(profile.clsid, clsid, static_cast<int>(std::size(clsid))))
        info.service = clsid;
    Microsoft::WRL::ComPtr<ITfInputProcessorProfiles> profiles;
    BSTR description = nullptr;
    if (SUCCEEDED(manager.As(&profiles))
        && SUCCEEDED(profiles->GetLanguageProfileDescription(profile.clsid, profile.langid, profile.guidProfile, &description))
        && description) {
        info.name.assign(description, ::SysStringLen(description));
        ::SysFreeString(description);
    }
    return info;
}

bool isCloaked(HWND window)
{
    DWORD cloaked = 0;
    return window && SUCCEEDED(::DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked != 0;
}

} // namespace ws
