#include "VoiceTrigger.h"

#include <windows.h>

#include <atomic>
#include <future>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace micfeedback {

namespace {

constexpr wchar_t kTriggerWindowClass[] = L"WinShunVoiceTriggerSink";
constexpr UINT kMsgUpdate = WM_APP + 10;
constexpr UINT kMsgActive = WM_APP + 11;
constexpr UINT kMsgCustom = WM_APP + 12;
constexpr UINT kMsgReset = WM_APP + 13;
constexpr UINT kMsgFgChanged = WM_APP + 14;
constexpr UINT kMsgCustomCmd = WM_APP + 15;
constexpr UINT_PTR kHoldTimerId = 1;
constexpr UINT_PTR kWrongAltTimerId = 2;
constexpr int kEscHotkeyId = 0x5756; // transient Esc cancel hotkey during active session
constexpr ULONG_PTR kOwnInputTag = 0x57535643; // "WSVC"
constexpr ULONGLONG kWrongAltHoldMs = 360;
constexpr ULONGLONG kWrongAltCooldownMs = 20000;
constexpr ULONGLONG kElevatedHintCooldownMs = 20000; // 20 s per elevated process so users never miss it

std::optional<DWORD> tokenIntegrityRid(HANDLE token) noexcept
{
    alignas(TOKEN_MANDATORY_LABEL) BYTE buf[96] {};
    DWORD len = 0;
    if (!::GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof buf, &len))
        return std::nullopt;
    const PSID sid = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf)->Label.Sid;
    const UCHAR count = *::GetSidSubAuthorityCount(sid);
    if (count == 0)
        return std::nullopt;
    return *::GetSidSubAuthority(sid, count - 1);
}

DWORD selfIntegrityRid() noexcept
{
    static const DWORD rid = [] {
        HANDLE token = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
            return DWORD(SECURITY_MANDATORY_MEDIUM_RID);
        const DWORD val = tokenIntegrityRid(token).value_or(DWORD(SECURITY_MANDATORY_MEDIUM_RID));
        ::CloseHandle(token);
        return val;
    }();
    return rid;
}

// Returns the PID of an elevated foreground window when this plugin is NOT
// elevated (so Windows UIPI blocks Raw Input there); returns 0 otherwise.
DWORD elevatedForegroundPid() noexcept
{
    if (selfIntegrityRid() >= SECURITY_MANDATORY_HIGH_RID)
        return 0;
    const HWND fg = ::GetForegroundWindow();
    if (!fg || !::IsWindowVisible(fg))
        return 0;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(fg, &pid);
    if (pid == 0 || pid == ::GetCurrentProcessId())
        return 0;
    HANDLE proc = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc)
        return ::GetLastError() == ERROR_ACCESS_DENIED ? pid : 0;
    HANDLE tok = nullptr;
    bool higher = false;
    if (::OpenProcessToken(proc, TOKEN_QUERY, &tok)) {
        const auto targetRid = tokenIntegrityRid(tok);
        higher = !targetRid || *targetRid > selfIntegrityRid();
        ::CloseHandle(tok);
    } else {
        higher = true;
    }
    ::CloseHandle(proc);
    return higher ? pid : 0;
}

// Matches a RAWKEYBOARD event against the configured single-key trigger.
bool matchesTriggerKey(TriggerKey key, const RAWKEYBOARD& kb) noexcept
{
    const bool e0 = (kb.Flags & RI_KEY_E0) != 0;
    switch (key) {
    case TriggerKey::RightAlt:
        return kb.VKey == VK_MENU && e0;
    case TriggerKey::LeftAlt:
        return kb.VKey == VK_MENU && !e0;
    case TriggerKey::RightCtrl:
        return kb.VKey == VK_CONTROL && e0;
    case TriggerKey::CapsLock:
        return kb.VKey == VK_CAPITAL;
    case TriggerKey::F2:
        return kb.VKey == VK_F2;
    case TriggerKey::F9:
        return kb.VKey == VK_F9;
    case TriggerKey::Pause:
        return kb.VKey == VK_PAUSE;
    case TriggerKey::None:
    case TriggerKey::CustomHotkey:
        return false;
    }
    return false;
}

bool isRawSingleKey(TriggerKey key) noexcept
{
    return key != TriggerKey::None && key != TriggerKey::CustomHotkey;
}

bool isOppositeAlt(TriggerKey key, const RAWKEYBOARD& kb) noexcept
{
    if (kb.VKey != VK_MENU)
        return false;
    const bool e0 = (kb.Flags & RI_KEY_E0) != 0;
    return (key == TriggerKey::RightAlt && !e0) || (key == TriggerKey::LeftAlt && e0);
}

// Masks a lone Alt press in Chromium/Win32 apps so releasing Right Alt after
// push-to-talk never activates the foreground window's menu bar.
void sendLoneAltMask() noexcept
{
    INPUT in[2] {};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = 0xE8;
    in[0].ki.dwExtraInfo = kOwnInputTag;
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wVk = 0xE8;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    in[1].ki.dwExtraInfo = kOwnInputTag;
    ::SendInput(2, in, sizeof(INPUT));
}

// Reverts the CapsLock toggle caused by holding CapsLock for voice dictation.
void restoreCapsLockState() noexcept
{
    INPUT in[2] {};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_CAPITAL;
    in[0].ki.wScan = static_cast<WORD>(::MapVirtualKeyW(VK_CAPITAL, MAPVK_VK_TO_VSC));
    in[0].ki.dwExtraInfo = kOwnInputTag;
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wVk = VK_CAPITAL;
    in[1].ki.wScan = in[0].ki.wScan;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    in[1].ki.dwExtraInfo = kOwnInputTag;
    ::SendInput(2, in, sizeof(INPUT));
}

} // namespace

void TriggerStateMachine::configure(TriggerKey key, bool doubleTapLock) noexcept
{
    m_key = key;
    m_doubleTapLock = doubleTapLock;
    reset();
}

void TriggerStateMachine::reset() noexcept
{
    m_state = State::Idle;
    m_keyDown = false;
    m_tainted = false;
    m_downMs = 0;
    m_lastCleanTapUpMs = 0;
}

TriggerAction TriggerStateMachine::onTriggerDown(std::uint64_t nowMs) noexcept
{
    if (m_keyDown)
        return TriggerAction::None; // ignore OS key auto-repeat
    m_keyDown = true;

    if (m_state == State::RecordingLocked) {
        // Pressing trigger key while hands-free locked finishes recording.
        m_state = State::Idle;
        m_lastCleanTapUpMs = 0;
        return TriggerAction::StopAndSubmit;
    }

    if (m_busy || m_state == State::RecordingHold)
        return TriggerAction::None;

    m_downMs = nowMs;
    m_tainted = false;

    // Fast second press after a clean short tap -> hands-free locked recording.
    if (m_doubleTapLock && m_lastCleanTapUpMs != 0
        && nowMs >= m_lastCleanTapUpMs && (nowMs - m_lastCleanTapUpMs) <= kDoubleTapWindowMs) {
        m_lastCleanTapUpMs = 0;
        m_state = State::RecordingLocked;
        return TriggerAction::StartLocked;
    }

    m_state = State::PendingHold;
    return TriggerAction::None;
}

TriggerAction TriggerStateMachine::onTriggerUp(std::uint64_t nowMs) noexcept
{
    if (!m_keyDown)
        return TriggerAction::None;
    m_keyDown = false;

    if (m_state == State::RecordingHold) {
        m_state = State::Idle;
        m_lastCleanTapUpMs = 0;
        return TriggerAction::StopAndSubmit;
    }

    if (m_state == State::PendingHold) {
        m_state = State::Idle;
        const std::uint64_t heldMs = (nowMs >= m_downMs) ? (nowMs - m_downMs) : 0;
        if (!m_tainted && heldMs <= kMaxShortTapMs)
            m_lastCleanTapUpMs = nowMs;
        else
            m_lastCleanTapUpMs = 0;
        return TriggerAction::None;
    }

    return TriggerAction::None;
}

TriggerAction TriggerStateMachine::onOtherKeyDown(std::uint64_t) noexcept
{
    // Any other key pressed during pending hold marks this as a normal shortcut
    // combination (e.g. Alt+Tab, Alt+C, Ctrl+V) and cancels double-tap history.
    m_lastCleanTapUpMs = 0;
    if (m_state == State::PendingHold) {
        m_tainted = true;
        m_state = State::Idle;
    }
    return TriggerAction::None;
}

TriggerAction TriggerStateMachine::onTick(std::uint64_t nowMs) noexcept
{
    if (m_state == State::PendingHold && m_keyDown && !m_tainted
        && nowMs >= m_downMs && (nowMs - m_downMs) >= holdThreshold()) {
        m_state = State::RecordingHold;
        m_lastCleanTapUpMs = 0;
        return TriggerAction::StartHold;
    }
    return TriggerAction::None;
}

TriggerAction TriggerStateMachine::onEscape() noexcept
{
    m_lastCleanTapUpMs = 0;
    if (m_state == State::RecordingHold || m_state == State::RecordingLocked || m_busy) {
        m_state = State::Idle;
        return TriggerAction::Cancel;
    }
    if (m_state == State::PendingHold) {
        m_state = State::Idle;
        m_tainted = true;
    }
    return TriggerAction::None;
}

TriggerAction TriggerStateMachine::onCustomHotkey(std::uint64_t) noexcept
{
    if (m_state == State::RecordingLocked || m_state == State::RecordingHold) {
        m_state = State::Idle;
        return TriggerAction::StopAndSubmit;
    }
    if (m_busy)
        return TriggerAction::None;
    m_state = State::RecordingLocked;
    return TriggerAction::StartLocked;
}

class VoiceTrigger::Impl {
public:
    explicit Impl(Callback onAction)
        : m_onAction(std::move(onAction))
    {
        std::promise<void> ready;
        m_thread = std::thread([this, &ready] { run(ready); });
        ready.get_future().wait();
    }

    ~Impl()
    {
        if (m_hwnd)
            ::PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        if (m_thread.joinable())
            m_thread.join();
    }

    void setEnabled(bool enabled, TriggerKey key, bool doubleTapLock, TriggerKey commandKey)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_enabled = enabled;
            m_key = key;
            m_cmdKey = (commandKey == key) ? TriggerKey::None : commandKey;
            m_doubleTapLock = doubleTapLock;
        }
        if (m_hwnd)
            ::PostMessageW(m_hwnd, kMsgUpdate, 0, 0);
    }

    void setActiveSession(bool active)
    {
        m_activeSession.store(active, std::memory_order_release);
        if (m_hwnd)
            ::PostMessageW(m_hwnd, kMsgActive, active ? 1 : 0, 0);
    }

    void triggerCustomHotkey()
    {
        if (m_hwnd)
            ::PostMessageW(m_hwnd, kMsgCustom, 0, 0);
    }

    void triggerCustomCommandHotkey()
    {
        if (m_hwnd)
            ::PostMessageW(m_hwnd, kMsgCustomCmd, 0, 0);
    }

    void resetState()
    {
        if (m_hwnd)
            ::PostMessageW(m_hwnd, kMsgReset, 0, 0);
    }

private:
    void run(std::promise<void>& ready)
    {
        try {
            WNDCLASSEXW wc {sizeof wc};
            wc.lpfnWndProc = &Impl::wndProc;
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.lpszClassName = kTriggerWindowClass;
            ::RegisterClassExW(&wc);
            m_hwnd = ::CreateWindowExW(0, kTriggerWindowClass, L"", 0, 0, 0, 0, 0,
                HWND_MESSAGE, nullptr, wc.hInstance, this);
        } catch (...) {
            m_hwnd = nullptr;
        }
        ready.set_value();
        if (!m_hwnd)
            return;

        MSG msg;
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            try {
                ::DispatchMessageW(&msg);
            } catch (...) {
            }
        }
    }

    void updateRegistration(HWND hwnd)
    {
        bool enabled = false;
        TriggerKey key = TriggerKey::RightAlt;
        TriggerKey cmdKey = TriggerKey::None;
        bool dbl = true;
        {
            const std::lock_guard lock(m_mutex);
            enabled = m_enabled;
            key = m_key;
            cmdKey = m_cmdKey;
            dbl = m_doubleTapLock;
        }

        const bool wantRaw = enabled && (isRawSingleKey(key) || isRawSingleKey(cmdKey));
        if (wantRaw != m_rawRegistered) {
            RAWINPUTDEVICE rid {};
            rid.usUsagePage = 0x01; // Generic Desktop Controls
            rid.usUsage = 0x06;     // Keyboard
            rid.dwFlags = wantRaw ? RIDEV_INPUTSINK : RIDEV_REMOVE;
            rid.hwndTarget = wantRaw ? hwnd : nullptr;
            if (::RegisterRawInputDevices(&rid, 1, sizeof rid))
                m_rawRegistered = wantRaw;
        }

        // Watch foreground switches ONLY when single-key Raw Input is active and
        // this plugin is not elevated, so we can proactively explain UIPI blocks
        // when the user enters an elevated app (e.g. Argus, Task Manager).
        const bool wantFgWatch = wantRaw && !isSelfElevated();
        if (wantFgWatch && !m_fgHook) {
            g_fgNotifyHwnd.store(hwnd, std::memory_order_release);
            m_fgHook = ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                &Impl::onForegroundEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        } else if (!wantFgWatch && m_fgHook) {
            ::UnhookWinEvent(m_fgHook);
            m_fgHook = nullptr;
            g_fgNotifyHwnd.store(nullptr, std::memory_order_release);
        }

        m_currentKey = key;
        m_currentCmdKey = cmdKey;
        m_sm.configure(key, dbl);
        m_cmdSm.configure(cmdKey, false); // commands are short phrases: hold-to-speak (no accidental double-tap lock)
        cancelWrongAlt(hwnd);
        if (!enabled) {
            stopHoldTimer(hwnd);
            setEscHotkey(hwnd, false);
        }
    }

    static void CALLBACK onForegroundEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
    {
        if (HWND target = g_fgNotifyHwnd.load(std::memory_order_acquire))
            ::PostMessageW(target, kMsgFgChanged, 0, 0);
    }

    void checkForegroundElevated()
    {
        if (!m_rawRegistered || isSelfElevated())
            return;
        const DWORD pid = elevatedForegroundPid();
        if (pid == 0)
            return;
        const ULONGLONG now = ::GetTickCount64();
        const auto it = m_elevatedHintAt.find(pid);
        if (it != m_elevatedHintAt.end() && now >= it->second && (now - it->second) < kElevatedHintCooldownMs)
            return;
        if (m_elevatedHintAt.size() >= 64)
            m_elevatedHintAt.clear();
        m_elevatedHintAt[pid] = now;
        if (m_onAction)
            m_onAction(TriggerAction::ElevatedWindowBlocked);
    }

    void cancelWrongAlt(HWND hwnd)
    {
        if (m_wrongAltTimerOn) {
            ::KillTimer(hwnd, kWrongAltTimerId);
            m_wrongAltTimerOn = false;
        }
        m_wrongAltDown = false;
        m_wrongAltTainted = false;
    }

    void setEscHotkey(HWND hwnd, bool on)
    {
        if (on == m_escRegistered)
            return;
        if (on) {
            if (::RegisterHotKey(hwnd, kEscHotkeyId, MOD_NOREPEAT, VK_ESCAPE))
                m_escRegistered = true;
        } else {
            ::UnregisterHotKey(hwnd, kEscHotkeyId);
            m_escRegistered = false;
        }
    }

    void startHoldTimer(HWND hwnd)
    {
        if (!m_holdTimerOn) {
            ::SetTimer(hwnd, kHoldTimerId, 20, nullptr);
            m_holdTimerOn = true;
        }
    }

    void stopHoldTimer(HWND hwnd)
    {
        if (m_holdTimerOn) {
            ::KillTimer(hwnd, kHoldTimerId);
            m_holdTimerOn = false;
        }
    }

    static TriggerAction toCommandAction(TriggerAction act) noexcept
    {
        if (act == TriggerAction::StartHold)
            return TriggerAction::StartCommandHold;
        if (act == TriggerAction::StartLocked)
            return TriggerAction::StartCommandLocked;
        return act;
    }

    void dispatchAction(HWND hwnd, TriggerAction action, TriggerKey sourceKey)
    {
        if (action == TriggerAction::None)
            return;
        if (action == TriggerAction::StartHold || action == TriggerAction::StartLocked
            || action == TriggerAction::StartCommandHold || action == TriggerAction::StartCommandLocked) {
            stopHoldTimer(hwnd);
            cancelWrongAlt(hwnd);
            setEscHotkey(hwnd, true);
            if (sourceKey == TriggerKey::RightAlt || sourceKey == TriggerKey::LeftAlt)
                sendLoneAltMask();
            else if (sourceKey == TriggerKey::CapsLock
                && (action == TriggerAction::StartHold || action == TriggerAction::StartCommandHold))
                restoreCapsLockState();
        } else if (action == TriggerAction::Cancel) {
            stopHoldTimer(hwnd);
            setEscHotkey(hwnd, false);
        }
        if (m_onAction)
            m_onAction(action);
    }

    void onRawInput(HWND hwnd, HRAWINPUT lparam)
    {
        RAWINPUT raw {};
        UINT size = sizeof raw;
        if (::GetRawInputData(lparam, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1))
            return;
        if (raw.header.dwType != RIM_TYPEKEYBOARD)
            return;
        const RAWKEYBOARD& kb = raw.data.keyboard;
        if (kb.ExtraInformation == kOwnInputTag || kb.VKey == 0xFF || kb.VKey == 0xE8)
            return;

        const bool isUp = (kb.Flags & RI_KEY_BREAK) != 0;
        const ULONGLONG now = ::GetTickCount64();

        // Fallback Escape detection in case RegisterHotKey was held by another app.
        if (!isUp && kb.VKey == VK_ESCAPE
            && (m_sm.isRecording() || m_cmdSm.isRecording() || m_activeSession.load(std::memory_order_acquire))) {
            TriggerAction act = m_sm.onEscape();
            if (act == TriggerAction::None)
                act = m_cmdSm.onEscape();
            else
                m_cmdSm.reset();
            dispatchAction(hwnd, act, TriggerKey::None);
            return;
        }

        if (isRawSingleKey(m_currentKey) && matchesTriggerKey(m_currentKey, kb) && !m_cmdSm.isRecording()) {
            cancelWrongAlt(hwnd);
            if (!isUp) {
                m_cmdSm.onOtherKeyDown(now);
                const TriggerAction act = m_sm.onTriggerDown(now);
                if (act == TriggerAction::None && !m_sm.isRecording())
                    startHoldTimer(hwnd);
                dispatchAction(hwnd, act, m_currentKey);
            } else {
                stopHoldTimer(hwnd);
                dispatchAction(hwnd, m_sm.onTriggerUp(now), m_currentKey);
            }
        } else if (isRawSingleKey(m_currentCmdKey) && matchesTriggerKey(m_currentCmdKey, kb) && !m_sm.isRecording()) {
            cancelWrongAlt(hwnd);
            if (!isUp) {
                m_sm.onOtherKeyDown(now);
                const TriggerAction act = toCommandAction(m_cmdSm.onTriggerDown(now));
                if (act == TriggerAction::None && !m_cmdSm.isRecording())
                    startHoldTimer(hwnd);
                dispatchAction(hwnd, act, m_currentCmdKey);
            } else {
                stopHoldTimer(hwnd);
                dispatchAction(hwnd, toCommandAction(m_cmdSm.onTriggerUp(now)), m_currentCmdKey);
            }
        } else if (isOppositeAlt(m_currentKey, kb)
            && !(isRawSingleKey(m_currentCmdKey) && matchesTriggerKey(m_currentCmdKey, kb))) {
            if (!isUp) {
                if (!m_wrongAltDown && !m_sm.isRecording() && !m_cmdSm.isRecording()
                    && !m_activeSession.load(std::memory_order_acquire)) {
                    m_wrongAltDown = true;
                    m_wrongAltTainted = false;
                    m_wrongAltDownMs = now;
                    ::SetTimer(hwnd, kWrongAltTimerId, 50, nullptr);
                    m_wrongAltTimerOn = true;
                }
            } else {
                cancelWrongAlt(hwnd);
            }
            stopHoldTimer(hwnd);
            dispatchAction(hwnd, m_sm.onOtherKeyDown(now), m_currentKey);
            dispatchAction(hwnd, toCommandAction(m_cmdSm.onOtherKeyDown(now)), m_currentCmdKey);
        } else if (!isUp) {
            if (m_wrongAltDown)
                m_wrongAltTainted = true;
            stopHoldTimer(hwnd);
            dispatchAction(hwnd, m_sm.onOtherKeyDown(now), m_currentKey);
            dispatchAction(hwnd, toCommandAction(m_cmdSm.onOtherKeyDown(now)), m_currentCmdKey);
        }
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_NCCREATE) {
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        }
        auto* self = reinterpret_cast<Impl*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) {
            switch (msg) {
            case kMsgUpdate:
                self->updateRegistration(hwnd);
                return 0;
            case kMsgActive: {
                const bool active = wp != 0;
                self->m_sm.setBusy(active);
                self->m_cmdSm.setBusy(active);
                self->setEscHotkey(hwnd, active || self->m_sm.isRecording() || self->m_cmdSm.isRecording());
                return 0;
            }
            case kMsgCustom:
                if (!self->m_cmdSm.isRecording())
                    self->dispatchAction(hwnd, self->m_sm.onCustomHotkey(::GetTickCount64()), TriggerKey::CustomHotkey);
                return 0;
            case kMsgCustomCmd:
                if (!self->m_sm.isRecording())
                    self->dispatchAction(hwnd, toCommandAction(self->m_cmdSm.onCustomHotkey(::GetTickCount64())), TriggerKey::CustomHotkey);
                return 0;
            case kMsgReset:
                self->stopHoldTimer(hwnd);
                self->cancelWrongAlt(hwnd);
                self->m_sm.reset();
                self->m_cmdSm.reset();
                return 0;
            case kMsgFgChanged:
                self->checkForegroundElevated();
                return 0;
            case WM_INPUT:
                self->onRawInput(hwnd, reinterpret_cast<HRAWINPUT>(lp));
                return 0;
            case WM_TIMER:
                if (wp == kHoldTimerId) {
                    const ULONGLONG now = ::GetTickCount64();
                    self->dispatchAction(hwnd, self->m_sm.onTick(now), self->m_currentKey);
                    self->dispatchAction(hwnd, toCommandAction(self->m_cmdSm.onTick(now)), self->m_currentCmdKey);
                } else if (wp == kWrongAltTimerId && self->m_wrongAltDown && !self->m_wrongAltTainted) {
                    const ULONGLONG now = ::GetTickCount64();
                    if (now >= self->m_wrongAltDownMs && (now - self->m_wrongAltDownMs) >= kWrongAltHoldMs) {
                        self->cancelWrongAlt(hwnd);
                        if (self->m_lastWrongAltHintMs == 0 || (now - self->m_lastWrongAltHintMs) >= kWrongAltCooldownMs) {
                            self->m_lastWrongAltHintMs = now;
                            if (self->m_onAction)
                                self->m_onAction(TriggerAction::WrongAltHint);
                        }
                    }
                }
                return 0;
            case WM_HOTKEY:
                if (static_cast<int>(wp) == kEscHotkeyId) {
                    TriggerAction act = self->m_sm.onEscape();
                    if (act == TriggerAction::None)
                        act = self->m_cmdSm.onEscape();
                    else
                        self->m_cmdSm.reset();
                    self->dispatchAction(hwnd, act, TriggerKey::None);
                }
                return 0;
            case WM_DESTROY:
                self->stopHoldTimer(hwnd);
                self->cancelWrongAlt(hwnd);
                self->setEscHotkey(hwnd, false);
                if (self->m_fgHook) {
                    ::UnhookWinEvent(self->m_fgHook);
                    self->m_fgHook = nullptr;
                    g_fgNotifyHwnd.store(nullptr, std::memory_order_release);
                }
                if (self->m_rawRegistered) {
                    RAWINPUTDEVICE rid {0x01, 0x06, RIDEV_REMOVE, nullptr};
                    ::RegisterRawInputDevices(&rid, 1, sizeof rid);
                    self->m_rawRegistered = false;
                }
                ::PostQuitMessage(0);
                return 0;
            default:
                break;
            }
        }
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    }

    Callback m_onAction;
    std::thread m_thread;
    HWND m_hwnd = nullptr;
    std::mutex m_mutex;
    bool m_enabled = false;
    TriggerKey m_key = TriggerKey::RightAlt;
    TriggerKey m_cmdKey = TriggerKey::None;
    bool m_doubleTapLock = true;
    std::atomic<bool> m_activeSession {false};

    // Thread-owned state.
    TriggerStateMachine m_sm;
    TriggerStateMachine m_cmdSm;
    TriggerKey m_currentKey = TriggerKey::RightAlt;
    TriggerKey m_currentCmdKey = TriggerKey::None;
    bool m_rawRegistered = false;
    bool m_escRegistered = false;
    bool m_holdTimerOn = false;
    bool m_wrongAltDown = false;
    bool m_wrongAltTainted = false;
    bool m_wrongAltTimerOn = false;
    ULONGLONG m_wrongAltDownMs = 0;
    ULONGLONG m_lastWrongAltHintMs = 0;
    HWINEVENTHOOK m_fgHook = nullptr;
    std::unordered_map<DWORD, ULONGLONG> m_elevatedHintAt;

    static inline std::atomic<HWND> g_fgNotifyHwnd {nullptr};
};

bool isSelfElevated() noexcept
{
    return selfIntegrityRid() >= SECURITY_MANDATORY_HIGH_RID;
}

VoiceTrigger::VoiceTrigger(Callback onAction)
    : m_impl(std::make_unique<Impl>(std::move(onAction)))
{
}

VoiceTrigger::~VoiceTrigger() = default;

void VoiceTrigger::setEnabled(bool enabled, TriggerKey key, bool doubleTapLock, TriggerKey commandKey)
{
    m_impl->setEnabled(enabled, key, doubleTapLock, commandKey);
}

void VoiceTrigger::setActiveSession(bool active)
{
    m_impl->setActiveSession(active);
}

void VoiceTrigger::triggerCustomHotkey()
{
    m_impl->triggerCustomHotkey();
}

void VoiceTrigger::triggerCustomCommandHotkey()
{
    m_impl->triggerCustomCommandHotkey();
}

void VoiceTrigger::resetState()
{
    m_impl->resetState();
}

} // namespace micfeedback
