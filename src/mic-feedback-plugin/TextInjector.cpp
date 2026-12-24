#include "TextInjector.h"

#include "winshun.h"

#include <windows.h>

#include <optional>
#include <vector>

namespace micfeedback {

namespace {

constexpr ULONG_PTR kOwnInjectTag = 0x57535643; // "WSVC"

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

bool foregroundIsHigherIntegrity() noexcept
{
    if (selfIntegrityRid() >= SECURITY_MANDATORY_HIGH_RID)
        return false;
    const HWND fg = ::GetForegroundWindow();
    if (!fg)
        return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(fg, &pid);
    if (pid == 0 || pid == ::GetCurrentProcessId())
        return false;
    HANDLE proc = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc)
        return ::GetLastError() == ERROR_ACCESS_DENIED;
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
    return higher;
}

bool openClipboardRetry(int attempts = 12) noexcept
{
    for (int i = 0; i < attempts; ++i) {
        if (::OpenClipboard(nullptr))
            return true;
        ::Sleep(15);
    }
    return false;
}

bool setClipboardUnicode(const std::wstring& text, bool excludeHistory)
{
    if (!openClipboardRetry())
        return false;
    ::EmptyClipboard();

    const std::size_t bytes = (text.size() + 1u) * sizeof(wchar_t);
    HGLOBAL hMem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) {
        ::CloseClipboard();
        return false;
    }
    void* ptr = ::GlobalLock(hMem);
    if (ptr) {
        std::memcpy(ptr, text.c_str(), bytes);
        ::GlobalUnlock(hMem);
    }
    if (!::SetClipboardData(CF_UNICODETEXT, hMem)) {
        ::GlobalFree(hMem);
        ::CloseClipboard();
        return false;
    }

    if (excludeHistory) {
        // Mark clipboard entry transient so WinShun's own clipboard history and
        // Windows Win+V ignore voice dictation paste operations.
        const auto setDwordFormat = [](const wchar_t* name, DWORD value) {
            const UINT fmt = ::RegisterClipboardFormatW(name);
            if (!fmt)
                return;
            HGLOBAL g = ::GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
            if (!g)
                return;
            if (void* p = ::GlobalLock(g)) {
                std::memcpy(p, &value, sizeof(DWORD));
                ::GlobalUnlock(g);
            }
            if (!::SetClipboardData(fmt, g))
                ::GlobalFree(g);
        };
        setDwordFormat(L"ExcludeClipboardContentFromMonitorProcessing", 1u);
        setDwordFormat(L"CanIncludeInClipboardHistory", 0u);
    }

    ::CloseClipboard();
    return true;
}

std::optional<std::wstring> readClipboardUnicode()
{
    if (!::IsClipboardFormatAvailable(CF_UNICODETEXT))
        return std::nullopt;
    if (!openClipboardRetry(6))
        return std::nullopt;
    std::optional<std::wstring> result;
    if (HANDLE h = ::GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* p = static_cast<const wchar_t*>(::GlobalLock(h))) {
            result = std::wstring(p);
            ::GlobalUnlock(h);
        }
    }
    ::CloseClipboard();
    return result;
}

INPUT makeVk(WORD vk, bool up, bool extended = false) noexcept
{
    INPUT in {};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    in.ki.dwExtraInfo = kOwnInjectTag;
    return in;
}

void releaseLingeringModifiers() noexcept
{
    std::vector<INPUT> up;
    const auto addIfDown = [&](WORD vk, bool ext) {
        if ((::GetAsyncKeyState(vk) & 0x8000) != 0)
            up.push_back(makeVk(vk, true, ext));
    };
    addIfDown(VK_LMENU, false);
    addIfDown(VK_RMENU, true);
    addIfDown(VK_LSHIFT, false);
    addIfDown(VK_RSHIFT, false);
    addIfDown(VK_LWIN, true);
    addIfDown(VK_RWIN, true);
    addIfDown(VK_RCONTROL, true);
    if (!up.empty())
        ::SendInput(static_cast<UINT>(up.size()), up.data(), sizeof(INPUT));
}

bool sendUnicodeString(const std::wstring& text)
{
    releaseLingeringModifiers();
    std::vector<INPUT> inputs;
    inputs.reserve(text.size() * 2u + 8u);
    for (wchar_t c : text) {
        if (c == L'\r')
            continue;
        if (c == L'\n') {
            inputs.push_back(makeVk(VK_SHIFT, false));
            inputs.push_back(makeVk(VK_RETURN, false));
            inputs.push_back(makeVk(VK_RETURN, true));
            inputs.push_back(makeVk(VK_SHIFT, true));
            continue;
        }
        INPUT down {};
        down.type = INPUT_KEYBOARD;
        down.ki.wScan = c;
        down.ki.dwFlags = KEYEVENTF_UNICODE;
        down.ki.dwExtraInfo = kOwnInjectTag;
        INPUT up = down;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        inputs.push_back(down);
        inputs.push_back(up);
    }
    if (inputs.empty())
        return true;
    return ::SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)) == inputs.size();
}

} // namespace

std::string foregroundProcessName()
{
    const HWND fg = ::GetForegroundWindow();
    if (!fg)
        return {};
    DWORD pid = 0;
    ::GetWindowThreadProcessId(fg, &pid);
    if (pid == 0)
        return {};
    HANDLE proc = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc)
        return {};
    wchar_t buf[MAX_PATH * 4] {};
    DWORD len = static_cast<DWORD>(std::size(buf));
    std::wstring full;
    if (::QueryFullProcessImageNameW(proc, 0, buf, &len) && len > 0)
        full.assign(buf, len);
    ::CloseHandle(proc);
    if (full.empty())
        return {};
    const std::size_t slash = full.find_last_of(L"\\/");
    return winshun::utf8(slash == std::wstring::npos ? full : full.substr(slash + 1));
}

bool copyTextToClipboard(const std::string& utf8Text)
{
    if (utf8Text.empty())
        return false;
    return setClipboardUnicode(winshun::wide(utf8Text), false);
}

InjectOutcome injectDictatedText(const std::string& utf8Text, InjectMethod method)
{
    if (utf8Text.empty())
        return InjectOutcome::Failed;

    const std::wstring wide = winshun::wide(utf8Text);
    if (wide.empty())
        return InjectOutcome::Failed;

    // UIPI blocks normal-privilege SendInput into elevated windows: copy cleanly
    // to clipboard and let the caller inform the user clearly.
    if (foregroundIsHigherIntegrity()) {
        return setClipboardUnicode(wide, false) ? InjectOutcome::CopiedElevated : InjectOutcome::Failed;
    }

    if (method == InjectMethod::UnicodeType) {
        return sendUnicodeString(wide) ? InjectOutcome::Injected : InjectOutcome::Failed;
    }

    // SmartPaste: preserve previous text clipboard, mark transient, paste, restore.
    const std::optional<std::wstring> prevText = readClipboardUnicode();
    if (!setClipboardUnicode(wide, true))
        return InjectOutcome::Failed;
    const DWORD seqAfterWrite = ::GetClipboardSequenceNumber();

    releaseLingeringModifiers();
    ::Sleep(20);

    const bool ctrlHeld = (::GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
    std::vector<INPUT> chord;
    if (!ctrlHeld)
        chord.push_back(makeVk(VK_LCONTROL, false));
    chord.push_back(makeVk('V', false));
    chord.push_back(makeVk('V', true));
    if (!ctrlHeld)
        chord.push_back(makeVk(VK_LCONTROL, true));
    ::SendInput(static_cast<UINT>(chord.size()), chord.data(), sizeof(INPUT));

    // Give the target app time to read CF_UNICODETEXT before restoring.
    ::Sleep(140);
    if (prevText.has_value() && ::GetClipboardSequenceNumber() == seqAfterWrite)
        setClipboardUnicode(*prevText, true);

    return InjectOutcome::Injected;
}

} // namespace micfeedback
