#include "FocusWatch.h"

#include "Matcher.h"

#include <algorithm>
#include <array>
#include <future>
#include <optional>
#include <utility>

namespace winfind {

namespace {

constexpr ULONG_PTR kOwnInput = 0x57535746; // "WSWF": replayed keys belonging to this plugin
constexpr UINT kRefreshMessage = WM_APP + 1;
constexpr UINT kToUnicodeKeepState = 0x4;
constexpr unsigned kGuiMenuFlags = 0x04 | 0x08 | 0x10; // INMENUMODE | SYSTEMMENUMODE | POPUPMENUMODE

thread_local FocusWatch* t_watch = nullptr;

bool keyHeld(int vk)
{
    return (::GetAsyncKeyState(vk) & 0x8000) != 0;
}

std::wstring classOf(HWND hwnd)
{
    if (!hwnd)
        return {};
    wchar_t buf[128] {};
    const int n = ::GetClassNameW(hwnd, buf, static_cast<int>(std::size(buf)));
    return n > 0 ? std::wstring(buf, static_cast<std::size_t>(n)) : std::wstring {};
}

std::wstring programPathOf(DWORD pid)
{
    if (!pid)
        return {};
    const HANDLE proc = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc)
        return {};
    wchar_t buf[MAX_PATH * 4] {};
    DWORD len = static_cast<DWORD>(std::size(buf));
    std::wstring path;
    if (::QueryFullProcessImageNameW(proc, 0, buf, &len) && len > 0)
        path.assign(buf, len);
    ::CloseHandle(proc);
    return path;
}

std::optional<DWORD> integrityOfToken(HANDLE token)
{
    alignas(TOKEN_MANDATORY_LABEL) BYTE buf[64] {};
    DWORD size = 0;
    if (!::GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof buf, &size))
        return std::nullopt;
    const PSID sid = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf)->Label.Sid;
    const UCHAR count = *::GetSidSubAuthorityCount(sid);
    if (count == 0)
        return std::nullopt;
    return *::GetSidSubAuthority(sid, count - 1);
}

DWORD ownIntegrityLevel()
{
    static const DWORD level = [] {
        HANDLE tok = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &tok))
            return DWORD(SECURITY_MANDATORY_MEDIUM_RID);
        const DWORD l = integrityOfToken(tok).value_or(DWORD(SECURITY_MANDATORY_MEDIUM_RID));
        ::CloseHandle(tok);
        return l;
    }();
    return level;
}

bool higherIntegrityThanOurs(DWORD pid)
{
    if (ownIntegrityLevel() >= SECURITY_MANDATORY_HIGH_RID)
        return false;
    const HANDLE proc = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc)
        return true; // cannot open -> assume higher integrity / protected
    HANDLE tok = nullptr;
    std::optional<DWORD> level;
    if (::OpenProcessToken(proc, TOKEN_QUERY, &tok)) {
        level = integrityOfToken(tok);
        ::CloseHandle(tok);
    }
    ::CloseHandle(proc);
    return !level || *level > ownIntegrityLevel();
}

bool isWinShunProgram(std::wstring_view path)
{
    static const std::vector<std::wstring> kOwnNames = {
        L"winshun", L"winshunsearch", L"winshunclipboarddisplay", L"winshunwindowfind",
    };
    return isExcludedProgram(path, kOwnNames);
}

std::wstring translateKey(UINT vk, UINT scanCode, bool shift, bool altGr, HWND target)
{
    std::array<BYTE, 256> state {};
    if (shift)
        state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
    if (altGr)
        state[VK_CONTROL] = state[VK_LCONTROL] = state[VK_MENU] = state[VK_RMENU] = 0x80;
    if ((::GetKeyState(VK_CAPITAL) & 1) != 0)
        state[VK_CAPITAL] = 0x01;
    if ((::GetKeyState(VK_NUMLOCK) & 1) != 0)
        state[VK_NUMLOCK] = 0x01;
    const DWORD thread = target ? ::GetWindowThreadProcessId(target, nullptr) : 0;
    HKL layout = thread ? ::GetKeyboardLayout(thread) : nullptr;
    if (!layout)
        layout = ::GetKeyboardLayout(0);
    std::array<wchar_t, 8> out {};
    const int n = ::ToUnicodeEx(vk, scanCode & 0xFF, state.data(), out.data(), static_cast<int>(out.size()),
        kToUnicodeKeepState, layout);
    if (n > 0) {
        std::wstring text(out.data(), static_cast<std::size_t>(n));
        if (std::ranges::all_of(text, [](wchar_t c) { return c >= 0x20 && c != 0x7F; }))
            return text;
        return {};
    }
    if (n < 0 || altGr)
        return {}; // dead key or unmapped AltGr chord
    if (vk >= '0' && vk <= '9')
        return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        return std::wstring(1, static_cast<wchar_t>(L'0' + (vk - VK_NUMPAD0)));
    return {};
}

void pushKeyInput(std::vector<INPUT>& inputs, WORD vk, WORD scanCode, bool keyUp, bool extended = false)
{
    INPUT in {};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = scanCode ? scanCode : static_cast<WORD>(::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (keyUp ? KEYEVENTF_KEYUP : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    in.ki.dwExtraInfo = kOwnInput;
    inputs.push_back(in);
}

} // namespace

bool FocusWatch::ownProcessElevated()
{
    return ownIntegrityLevel() >= SECURITY_MANDATORY_HIGH_RID;
}

bool FocusWatch::isHigherIntegrity(DWORD pid)
{
    if (!pid || pid == ::GetCurrentProcessId())
        return false;
    return higherIntegrityThanOurs(pid);
}

FocusWatch::FocusWatch(OnListTyped onTyped, OnBufferedKey onBuffered)
    : m_onTyped(std::move(onTyped))
    , m_onBuffered(std::move(onBuffered))
{
    std::promise<void> ready;
    auto fut = ready.get_future();
    m_thread = std::thread([this, &ready] {
        try {
            t_watch = this;
            MSG msg;
            ::PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
            m_threadId = ::GetCurrentThreadId();
            ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            ready.set_value();
            threadMain();
        } catch (...) {
            try {
                ready.set_value();
            } catch (...) {
            }
        }
        t_watch = nullptr;
    });
    fut.wait();
}

FocusWatch::~FocusWatch()
{
    if (const DWORD tid = m_threadId.load())
        ::PostThreadMessageW(tid, WM_QUIT, 0, 0);
    if (m_thread.joinable())
        m_thread.join();
}

void FocusWatch::configure(WatchConfig config)
{
    {
        const std::lock_guard lock(m_cfgMutex);
        m_config = std::move(config);
    }
    if (const DWORD tid = m_threadId.load())
        ::PostThreadMessageW(tid, kRefreshMessage, 0, 0);
}

void FocusWatch::setPopupOpen(bool open)
{
    m_popupOpen.store(open);
    if (const DWORD tid = m_threadId.load())
        ::PostThreadMessageW(tid, kRefreshMessage, 0, 0);
}

void FocusWatch::giveBack(HWND root, HWND control, const std::vector<KeyStroke>& keys)
{
    if (!root || !::IsWindow(root) || ::GetForegroundWindow() != root || keys.empty())
        return;
    GUITHREADINFO info {sizeof info};
    if (!::GetGUIThreadInfo(::GetWindowThreadProcessId(root, nullptr), &info) || info.hwndFocus != control)
        return;

    std::vector<INPUT> inputs;
    inputs.reserve(keys.size() * 6);
    for (const KeyStroke& k : keys) {
        if (!k.vk)
            continue;
        const bool needShift = k.shift && !keyHeld(VK_SHIFT);
        const bool needAltGr = k.altGr && !(keyHeld(VK_RMENU) && keyHeld(VK_LCONTROL));
        if (needShift)
            pushKeyInput(inputs, VK_SHIFT, 0, false);
        if (needAltGr) {
            pushKeyInput(inputs, VK_LCONTROL, 0, false);
            pushKeyInput(inputs, VK_RMENU, 0, false, true);
        }
        pushKeyInput(inputs, static_cast<WORD>(k.vk), static_cast<WORD>(k.scanCode), false);
        pushKeyInput(inputs, static_cast<WORD>(k.vk), static_cast<WORD>(k.scanCode), true);
        if (needAltGr) {
            pushKeyInput(inputs, VK_RMENU, 0, true, true);
            pushKeyInput(inputs, VK_LCONTROL, 0, true);
        }
        if (needShift)
            pushKeyInput(inputs, VK_SHIFT, 0, true);
    }
    if (!inputs.empty())
        ::SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

LastWindow FocusWatch::lastExternal() const
{
    LastWindow lw;
    {
        const std::lock_guard lock(m_lastMutex);
        lw = m_lastExternal;
    }
    if (!lw.root || !::IsWindow(lw.root) || !::IsWindowVisible(lw.root))
        return {};
    DWORD pid = 0;
    ::GetWindowThreadProcessId(lw.root, &pid);
    if (pid != lw.pid)
        return {};
    if (lw.focus && !::IsWindow(lw.focus))
        lw.focus = nullptr;
    return lw;
}

LastWindow FocusWatch::currentTarget() const
{
    const HWND front = ::GetForegroundWindow();
    if (!front || !::IsWindow(front))
        return lastExternal();
    DWORD pid = 0;
    const DWORD tid = ::GetWindowThreadProcessId(front, &pid);
    if (!pid || pid == ::GetCurrentProcessId())
        return lastExternal();
    const std::wstring prog = programPathOf(pid);
    if (isWinShunProgram(prog))
        return lastExternal();
    GUITHREADINFO info {sizeof info};
    HWND focus = nullptr;
    if (tid && ::GetGUIThreadInfo(tid, &info))
        focus = info.hwndFocus;
    return LastWindow {front, focus, pid};
}

void FocusWatch::recordExternal(HWND root, HWND focus, DWORD pid)
{
    if (!root || !pid || pid == ::GetCurrentProcessId())
        return;
    const std::wstring prog = programPathOf(pid);
    if (isWinShunProgram(prog))
        return;
    const std::wstring topCls = classOf(root);
    if (topCls == L"Shell_TrayWnd" || topCls == L"Shell_SecondaryTrayWnd" || topCls == L"NotifyIconOverflowWindow")
        return;
    const std::lock_guard lock(m_lastMutex);
    m_lastExternal = LastWindow {root, focus, pid};
}

void FocusWatch::threadMain()
{
    const HWINEVENTHOOK fgHook = ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
        &FocusWatch::eventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    const HWINEVENTHOOK focusHook = ::SetWinEventHook(EVENT_OBJECT_FOCUS, EVENT_OBJECT_FOCUS, nullptr,
        &FocusWatch::eventProc, 0, 0, WINEVENT_OUTOFCONTEXT);

    refreshState();

    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.hwnd == nullptr && msg.message == kRefreshMessage)
            refreshState();
        else
            ::DispatchMessageW(&msg);
    }

    setHooked(false);
    if (focusHook)
        ::UnhookWinEvent(focusHook);
    if (fgHook)
        ::UnhookWinEvent(fgHook);
}

void CALLBACK FocusWatch::eventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
{
    if (t_watch)
        t_watch->refreshState();
}

bool FocusWatch::isEligibleList(HWND root, HWND focus, DWORD pid) const
{
    if (!root || !focus || !pid || pid == ::GetCurrentProcessId())
        return false;
    if (higherIntegrityThanOurs(pid))
        return false;

    const std::wstring focusCls = classOf(focus);
    if (isTextInputClass(focusCls) || !isClassicListClass(focusCls))
        return false;

    const std::wstring topCls = classOf(root);
    if (isCoreManagedTopClass(topCls))
        return false;

    // Walk parent chain: never touch SHELLDLL_DefView (Open/Save dialogs and Explorer views).
    for (HWND p = ::GetParent(focus); p && p != root; p = ::GetParent(p)) {
        const std::wstring cls = classOf(p);
        if (isCoreManagedAncestorClass(cls) || isCoreManagedTopClass(cls))
            return false;
    }

    const std::wstring prog = programPathOf(pid);
    if (isWinShunProgram(prog))
        return false;

    WatchConfig cfg;
    {
        const std::lock_guard lock(m_cfgMutex);
        cfg = m_config;
    }
    if (!cfg.listTyping || cfg.paused)
        return false;
    if (isExcludedProgram(prog, cfg.excluded))
        return false;
    return true;
}

void FocusWatch::refreshState()
{
    const HWND front = ::GetForegroundWindow();
    DWORD pid = 0;
    const DWORD tid = front ? ::GetWindowThreadProcessId(front, &pid) : 0;
    GUITHREADINFO info {sizeof info};
    const bool hasGui = tid && ::GetGUIThreadInfo(tid, &info);
    const HWND focus = hasGui ? info.hwndFocus : nullptr;

    if (front && pid && pid != ::GetCurrentProcessId())
        recordExternal(front, focus, pid);

    const bool canArm = !m_popupOpen.load() && front && hasGui && focus
        && (info.flags & kGuiMenuFlags) == 0 && !info.hwndCapture
        && isEligibleList(front, focus, pid);

    if (canArm) {
        m_armedRoot = front;
        m_armedControl = focus;
        setHooked(true);
    } else {
        m_bufferRequest = 0;
        m_bufferUntil = 0;
        m_armedRoot = nullptr;
        m_armedControl = nullptr;
        setHooked(false);
    }
}

void FocusWatch::setHooked(bool want)
{
    if (want == (m_hook != nullptr))
        return;
    if (want) {
        m_hook = ::SetWindowsHookExW(WH_KEYBOARD_LL, &FocusWatch::keyboardProc, ::GetModuleHandleW(nullptr), 0);
    } else {
        ::UnhookWindowsHookEx(m_hook);
        m_hook = nullptr;
        m_swallowedVks.fill(false);
        m_capsDown = false;
        m_bufferRequest = 0;
        m_bufferUntil = 0;
    }
}

LRESULT CALLBACK FocusWatch::keyboardProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && t_watch && t_watch->handleKey(wParam, *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam)))
        return 1;
    return ::CallNextHookEx(nullptr, code, wParam, lParam);
}

bool FocusWatch::handleKey(WPARAM message, const KBDLLHOOKSTRUCT& ev)
{
    if (ev.dwExtraInfo == kOwnInput)
        return false;

    const bool press = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    const UINT vk = ev.vkCode;
    if (vk == VK_CAPITAL) {
        m_capsDown = press;
        return false;
    }

    if (!press) {
        if (vk < m_swallowedVks.size() && m_swallowedVks[vk]) {
            m_swallowedVks[vk] = false;
            return true;
        }
        return false;
    }

    // AltGr on European keyboards registers as VK_LCONTROL + VK_RMENU together.
    const bool altGr = keyHeld(VK_RMENU) && keyHeld(VK_LCONTROL) && !keyHeld(VK_LMENU) && !keyHeld(VK_RCONTROL);
    const bool ctrlHeld = !altGr && (keyHeld(VK_LCONTROL) || keyHeld(VK_RCONTROL));
    const bool altHeld = !altGr && (keyHeld(VK_LMENU) || keyHeld(VK_RMENU));
    const bool combination = ctrlHeld || altHeld || keyHeld(VK_LWIN) || keyHeld(VK_RWIN) || m_capsDown;
    const bool shift = keyHeld(VK_SHIFT);

    if (m_popupOpen.load()) {
        // While our popup is still taking foreground (<400 ms handoff), buffer rapid
        // follow-up keys so typing "sj" or "бе" quickly never leaks the 2nd key to the list.
        if (m_bufferRequest && ::GetTickCount64() <= m_bufferUntil && ::GetForegroundWindow() == m_armedRoot) {
            if (!combination && (vk == VK_BACK || vk == VK_SPACE || vk == VK_ESCAPE || mayStartListTyping(vk, true, false, false))) {
                std::wstring extra;
                bool accept = (vk == VK_BACK || vk == VK_SPACE || vk == VK_ESCAPE);
                if (vk == VK_SPACE) {
                    extra = L" ";
                } else if (!accept) {
                    extra = translateKey(vk, ev.scanCode, shift, altGr, m_armedControl);
                    accept = !extra.empty();
                }
                if (accept) {
                    if (vk < m_swallowedVks.size())
                        m_swallowedVks[vk] = true;
                    if (m_onBuffered)
                        m_onBuffered(m_bufferRequest, std::move(extra), KeyStroke {vk, ev.scanCode, shift, altGr});
                    return true;
                }
            }
        }
        m_bufferRequest = 0;
        setHooked(false);
        return false;
    }
    if (!m_armedRoot || !m_armedControl)
        return false;

    const bool mouseDown = keyHeld(VK_LBUTTON) || keyHeld(VK_RBUTTON) || keyHeld(VK_MBUTTON);
    if (!mayStartListTyping(vk, true, combination, mouseDown))
        return false;

    // Re-verify live foreground & focus right at key press (zero cross-process messages).
    const HWND front = ::GetForegroundWindow();
    if (front != m_armedRoot) {
        refreshState();
        return false;
    }
    GUITHREADINFO info {sizeof info};
    if (!::GetGUIThreadInfo(::GetWindowThreadProcessId(front, nullptr), &info)
        || info.hwndFocus != m_armedControl
        || (info.flags & kGuiMenuFlags) != 0
        || info.hwndCapture != nullptr) {
        refreshState();
        return false;
    }

    std::wstring text = translateKey(vk, ev.scanCode, shift, altGr, m_armedControl);
    if (!isTypingText(text))
        return false;

    TypedTrigger trig;
    trig.root = m_armedRoot;
    trig.control = m_armedControl;
    trig.text = std::move(text);
    trig.key = KeyStroke {vk, ev.scanCode, shift, altGr};
    trig.requestId = ++m_nextRequest;

    if (vk < m_swallowedVks.size())
        m_swallowedVks[vk] = true;
    m_bufferRequest = trig.requestId;
    m_bufferUntil = ::GetTickCount64() + 400;
    m_popupOpen.store(true);

    if (m_onTyped)
        m_onTyped(std::move(trig));
    return true;
}

} // namespace winfind
