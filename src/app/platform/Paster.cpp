#include "Paster.h"

#include "Foreground.h"
#include "KeyRouter.h"
#include "OwnInput.h"
#include "PasteInput.h"

#include <ole2.h> // before uiautomation.h: WIN32_LEAN_AND_MEAN keeps it out of windows.h

#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cwchar>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

namespace ws::paste {

namespace {

using Microsoft::WRL::ComPtr;

constexpr DWORD kUiaTimeoutMs = 80;
// A remote client can discard a burst even when Windows queued every key
// (#917). Leave a gap between characters on the typing worker, never catch up.
constexpr auto kTypeInterval = std::chrono::milliseconds(15);

bool held(int vk)
{
    return (::GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool equalsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept
{
    return a.size() == b.size()
        && ::CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE)
        == CSTR_EQUAL;
}

bool isEditClass(std::wstring_view className) noexcept
{
    static constexpr std::array<std::wstring_view, 6> kEditClasses {
        L"Edit", L"RichEdit", L"RichEdit20W", L"RichEdit20A", L"RICHEDIT50W", L"RichEditD2DPT"};
    return std::ranges::any_of(kEditClasses, [className](std::wstring_view known) {
        return equalsIgnoreCase(className, known);
    });
}

bool uiaFocusedIsPassword(HWND target, DWORD targetPid)
{
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninit = SUCCEEDED(com);
    struct ComGuard {
        bool release;
        ~ComGuard()
        {
            if (release)
                ::CoUninitialize();
        }
    } guard {uninit};
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
        return false;
    ComPtr<IUIAutomation2> automation;
    if (FAILED(::CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))
        || !automation)
        return false;
    automation->put_ConnectionTimeout(kUiaTimeoutMs);
    automation->put_TransactionTimeout(kUiaTimeoutMs);
    ComPtr<IUIAutomationElement> focused;
    if (FAILED(automation->GetFocusedElement(&focused)) || !focused)
        return false;
    BOOL isPassword = FALSE;
    if (FAILED(focused->get_CurrentIsPassword(&isPassword)) || !isPassword)
        return false;
    int elemPid = 0;
    if (SUCCEEDED(focused->get_CurrentProcessId(&elemPid)) && static_cast<DWORD>(elemPid) == targetPid)
        return true;
    UIA_HWND native = nullptr;
    if (SUCCEEDED(focused->get_CurrentNativeWindowHandle(&native)) && native)
        return ::GetAncestor(reinterpret_cast<HWND>(native), GA_ROOT) == target;
    return false;
}

INPUT makeVkInput(WORD vk, WORD scan, bool up) noexcept
{
    INPUT input {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.wScan = scan;
    input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    input.ki.dwExtraInfo = kOwnInput;
    return input;
}

INPUT makeUnicodeInput(WORD ch, bool up) noexcept
{
    INPUT input {};
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = ch;
    input.ki.dwFlags = KEYEVENTF_UNICODE | (up ? KEYEVENTF_KEYUP : 0);
    input.ki.dwExtraInfo = kOwnInput;
    return input;
}

HKL layoutFor(HWND target) noexcept
{
    DWORD tid = target ? ::GetWindowThreadProcessId(target, nullptr) : 0;
    GUITHREADINFO info {sizeof info};
    if (tid && ::GetGUIThreadInfo(tid, &info) && info.hwndFocus)
        tid = ::GetWindowThreadProcessId(info.hwndFocus, nullptr);
    return ::GetKeyboardLayout(tid);
}

// The window reactivate() gives the front to for a moment: 1×1, off every
// screen, a tool window (no taskbar button). Made on first use, on the
// thread that pastes (the GUI thread), and kept.
HWND standIn()
{
    static const HWND window = [] {
        const HINSTANCE instance = ::GetModuleHandleW(nullptr);
        WNDCLASSEXW type {.cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = ::DefWindowProcW, .hInstance = instance,
            .lpszClassName = L"WinShun.PasteStandIn"};
        ::RegisterClassExW(&type);
        return ::CreateWindowExW(WS_EX_TOOLWINDOW, type.lpszClassName, L"", WS_POPUP, -32000, -32000, 1, 1,
            nullptr, nullptr, instance, nullptr);
    }();
    return window && ::IsWindow(window) ? window : nullptr;
}


} // namespace

bool modifiersDown()
{
    return held(VK_SHIFT) || held(VK_CONTROL) || held(VK_MENU) || held(VK_LWIN) || held(VK_RWIN);
}

HWND usableTarget(HWND window)
{
    if (!window || !::IsWindow(window))
        return nullptr;
    const HWND root = ::GetAncestor(window, GA_ROOT);
    if (!root || !::IsWindowVisible(root))
        return nullptr;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(root, &pid);
    if (pid == ::GetCurrentProcessId())
        return nullptr;
    // The taskbar (Win顺 opened from the tray icon) takes no paste.
    wchar_t className[64] {};
    ::GetClassNameW(root, className, static_cast<int>(std::size(className)));
    if (std::wcscmp(className, L"Shell_TrayWnd") == 0 || std::wcscmp(className, L"Shell_SecondaryTrayWnd") == 0)
        return nullptr;
    return root;
}

void activate(HWND target)
{
    if (::IsIconic(target))
        ::ShowWindow(target, SW_RESTORE);
    ::SetForegroundWindow(target);
}

bool isForeground(HWND target)
{
    const HWND foreground = ::GetForegroundWindow();
    return foreground && ::GetAncestor(foreground, GA_ROOT) == target;
}

bool readsClipboardOnActivation(std::wstring_view program) noexcept
{
    static constexpr std::array<std::wstring_view, 2> kPrograms {L"Photoshop.exe", L"Illustrator.exe"};
    return std::ranges::any_of(kPrograms, [program](std::wstring_view known) {
        return known.size() == program.size()
            && ::CompareStringOrdinal(known.data(), static_cast<int>(known.size()), program.data(),
                   static_cast<int>(program.size()), TRUE)
            == CSTR_EQUAL;
    });
}

std::wstring programNameOf(HWND target)
{
    DWORD pid = 0;
    if (!target || !::GetWindowThreadProcessId(target, &pid) || !pid)
        return {};
    const std::unique_ptr<void, decltype(&::CloseHandle)> process(
        ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), &::CloseHandle);
    if (!process)
        return {};
    std::array<wchar_t, 1024> path {};
    auto size = static_cast<DWORD>(path.size());
    if (!::QueryFullProcessImageNameW(process.get(), 0, path.data(), &size))
        return {};
    const std::wstring_view full(path.data(), size);
    const std::size_t slash = full.find_last_of(L"\\/");
    return std::wstring(slash == std::wstring_view::npos ? full : full.substr(slash + 1));
}

bool readsClipboardOnActivation(HWND target)
{
    const std::wstring program = programNameOf(target);
    return !program.empty() && readsClipboardOnActivation(program);
}

bool isStandIn(HWND window)
{
    return window && window == standIn();
}

bool reactivate(HWND target)
{
    const HWND window = standIn();
    if (!window || !target || !isForeground(target))
        return false;
    ::ShowWindow(window, SW_SHOWNOACTIVATE);
    const bool taken = foreground::give(window);
    if (taken)
        activate(target); // in front now, Win顺 may give it away
    ::ShowWindow(window, SW_HIDE);
    return taken;
}

Result sendPasteKeys(HWND target, Guard* guard, InputSender send, std::optional<DWORD> expectedClipboard,
    std::span<const std::wstring> shiftInsertApps)
{
    const auto clipboardChanged = [&] {
        return expectedClipboard && ::GetClipboardSequenceNumber() != *expectedClipboard;
    };
    if (clipboardChanged())
        return {.error = ERROR_REVISION_MISMATCH};
    if (!target || !isForeground(target))
        return {.error = ERROR_INVALID_WINDOW_HANDLE};
    wchar_t className[64] {};
    ::GetClassNameW(target, className, static_cast<int>(std::size(className)));
    const pastekeys::Keys keys = pastekeys::forTarget(className, programNameOf(target), shiftInsertApps);
    // The modifiers right before the keys go: pressed again meanwhile, the
    // user keeps them (pastekeys::sequence). A press still on its way through
    // the low-level hooks is not in the key state yet: only the guard's hook
    // sees it come, in order with the keys.
    const unsigned sides = pastekeys::heldSides();
    std::vector<pastekeys::Key> sequence = pastekeys::sequence(keys, sides, guard != nullptr);
    const bool watched = guard && guard->watch(sequence);
    if (guard && !watched)
        sequence = pastekeys::sequence(keys, sides, false); // its hook gone already
    std::vector<INPUT> inputs = pastekeys::inputs(sequence);
    const auto count = static_cast<UINT>(inputs.size());
    const bool overwritten = clipboardChanged();
    if (overwritten || !isForeground(target)) {
        if (watched)
            guard->went(0);
        return {.error = overwritten ? DWORD{ERROR_REVISION_MISMATCH} : DWORD{ERROR_INVALID_WINDOW_HANDLE}};
    }
    ::SetLastError(ERROR_SUCCESS);
    const UINT sent = send(count, inputs.data(), sizeof(INPUT));
    const DWORD error = sent == count ? ERROR_SUCCESS : ::GetLastError();
    if (watched && sent < count)
        guard->went(sent);
    Result result {.method = sent == count ? Result::Method::Keys : Result::Method::None,
        .sent = sent, .requested = count, .error = error};
    // A partial send may already have pasted: never replay it. If Windows
    // refused every key, standard Edit/RichEdit controls support a targeted
    // paste without changing the clipboard formats, caret or selection.
    // Other applications keep their own Ctrl+V semantics (no fake key messages).
    if (sent != 0 || !isForeground(target))
        return result;
    GUITHREADINFO info {sizeof info};
    if (!::GetGUIThreadInfo(::GetWindowThreadProcessId(target, nullptr), &info)
        || !info.hwndFocus || ::GetAncestor(info.hwndFocus, GA_ROOT) != target
        || !::IsWindowEnabled(info.hwndFocus))
        return result;
    ::GetClassNameW(info.hwndFocus, className, static_cast<int>(std::size(className)));
    const std::wstring_view control(className);
    if (control != L"Edit" && control != L"RichEdit20W" && control != L"RichEdit20A" && control != L"RICHEDIT50W")
        return result;
    if (::GetWindowLongPtrW(info.hwndFocus, GWL_STYLE) & ES_READONLY)
        return result;
    DWORD_PTR ignored = 0;
    if (clipboardChanged())
        return {.error = ERROR_REVISION_MISMATCH};
    if (isForeground(target) && ::SendMessageTimeoutW(info.hwndFocus, WM_PASTE, 0, 0,
            SMTO_ABORTIFHUNG | SMTO_BLOCK, 200, &ignored))
        result.method = Result::Method::EditMessage;
    return result;
}

bool focusedControlIsPassword(HWND target)
{
    if (!target || !::IsWindow(target))
        return false;
    DWORD targetPid = 0;
    const DWORD tid = ::GetWindowThreadProcessId(target, &targetPid);
    if (!tid || !targetPid)
        return false;
    GUITHREADINFO info {sizeof info};
    bool haveFocus = ::GetGUIThreadInfo(tid, &info) && info.hwndFocus;
    if (!haveFocus && isForeground(target))
        haveFocus = ::GetGUIThreadInfo(0, &info) && info.hwndFocus;
    if (haveFocus && ::GetAncestor(info.hwndFocus, GA_ROOT) == target) {
        wchar_t className[64] {};
        const int len = ::GetClassNameW(info.hwndFocus, className, static_cast<int>(std::size(className)));
        if (len > 0 && isEditClass(std::wstring_view(className, static_cast<std::size_t>(len)))) {
            if ((::GetWindowLongPtrW(info.hwndFocus, GWL_STYLE) & ES_PASSWORD) != 0)
                return true;
            DWORD_PTR pwdChar = 0;
            if (::SendMessageTimeoutW(info.hwndFocus, EM_GETPASSWORDCHAR, 0, 0,
                    SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &pwdChar)
                && pwdChar != 0)
                return true;
            return false; // ordinary Win32 Edit/RichEdit: keep IME-safe KEYEVENTF_UNICODE
        }
    }
    return uiaFocusedIsPassword(target, targetPid);
}

std::vector<INPUT> buildTypeInputs(std::wstring_view text)
{
    std::vector<INPUT> out;
    out.reserve(text.size() * 2);
    const auto pushVk = [&](WORD vk) {
        const WORD scan = static_cast<WORD>(::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
        out.push_back(makeVkInput(vk, scan, false));
        out.push_back(makeVkInput(vk, scan, true));
    };
    const auto pushUnicode = [&](WORD ch) {
        out.push_back(makeUnicodeInput(ch, false));
        out.push_back(makeUnicodeInput(ch, true));
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const wchar_t ch = text[i];
        if (ch == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n')
                ++i;
            pushVk(VK_RETURN);
        } else if (ch == L'\n') {
            pushVk(VK_RETURN);
        } else if (ch == L'\t') {
            pushVk(VK_TAB);
        } else if (ch < 0x20 || ch == 0x7F) {
            continue;
        } else {
            pushUnicode(static_cast<WORD>(ch));
        }
    }
    return out;
}

std::vector<TypeKeyStroke> buildVirtualKeyStrokes(std::wstring_view text, HKL layout, bool capsLockOn)
{
    std::vector<TypeKeyStroke> out;
    out.reserve(text.size());
    const auto scanOf = [layout](WORD vk) {
        return static_cast<WORD>(::MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, layout));
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const wchar_t ch = text[i];
        if (ch == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n')
                ++i;
            out.push_back({VK_RETURN, scanOf(VK_RETURN), false});
        } else if (ch == L'\n') {
            out.push_back({VK_RETURN, scanOf(VK_RETURN), false});
        } else if (ch == L'\t') {
            out.push_back({VK_TAB, scanOf(VK_TAB), false});
        } else if (ch < 0x20 || ch == 0x7F) {
            continue;
        } else if (ch >= 0x20 && ch <= 0x7E) {
            const SHORT mapped = ::VkKeyScanExW(ch, layout);
            const WORD vk = static_cast<WORD>(mapped & 0xFF);
            const BYTE shiftState = static_cast<BYTE>((mapped >> 8) & 0xFF);
            const bool isDeadKey = vk != 0 && (::MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, layout) & 0x80000000u) != 0;
            if (mapped != -1 && vk != 0 && (shiftState & ~0x01) == 0 && !isDeadKey) {
                bool needShift = (shiftState & 0x01) != 0;
                if ((ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z')) {
                    if (capsLockOn)
                        needShift = !needShift;
                }
                out.push_back({vk, scanOf(vk), needShift});
                continue;
            }
            out.push_back({0, static_cast<WORD>(ch), false});
        } else {
            out.push_back({0, static_cast<WORD>(ch), false});
        }
    }
    return out;
}

TypeResult sendTypedText(HWND target, std::wstring_view text, const std::atomic<bool>& cancelled,
    InputSender send, TypeMode mode)
{
    const bool checkFocus = target != nullptr;
    const bool useVirtualKeys = mode == TypeMode::VirtualKeys
        || (mode == TypeMode::Auto && checkFocus && focusedControlIsPassword(target));

    TypeResult result {.usedVirtualKeys = useVirtualKeys};
    const auto stopped = [&] {
        if (cancelled.load(std::memory_order_relaxed) || (checkFocus && held(VK_ESCAPE)))
            result.outcome = TypeResult::Outcome::Cancelled;
        else if (checkFocus && !isForeground(target))
            result.outcome = TypeResult::Outcome::FocusLost;
        return result.outcome != TypeResult::Outcome::Done;
    };
    const auto surrogatePair = [](WORD high, WORD low) {
        return high >= 0xD800 && high <= 0xDBFF && low >= 0xDC00 && low <= 0xDFFF;
    };
    if (useVirtualKeys) {
        const HKL layout = layoutFor(target);
        const bool capsLockOn = (::GetKeyState(VK_CAPITAL) & 1) != 0;
        const std::vector<TypeKeyStroke> strokes = buildVirtualKeyStrokes(text, layout, capsLockOn);
        result.charsTotal = strokes.size();
        if (strokes.empty())
            return result;
        const WORD shiftScan = static_cast<WORD>(::MapVirtualKeyExW(VK_SHIFT, MAPVK_VK_TO_VSC, layout));
        bool shiftDown = false;
        struct ShiftGuard {
            bool& held;
            WORD scan;
            InputSender sendFn;
            ~ShiftGuard()
            {
                if (held) {
                    INPUT up = makeVkInput(VK_SHIFT, scan, true);
                    sendFn(1, &up, sizeof(INPUT));
                    held = false;
                }
            }
        } shiftGuard {shiftDown, shiftScan, send};

        const auto setShift = [&](bool wantDown) -> bool {
            if (wantDown == shiftDown)
                return true;
            INPUT ev = makeVkInput(VK_SHIFT, shiftScan, !wantDown);
            ::SetLastError(ERROR_SUCCESS);
            if (send(1, &ev, sizeof(INPUT)) != 1) {
                result.error = ::GetLastError();
                result.outcome = TypeResult::Outcome::Failed;
                return false;
            }
            shiftDown = wantDown;
            std::this_thread::sleep_for(kTypeInterval);
            return !stopped(); // the front may have changed while Shift settled
        };

        for (std::size_t i = 0; i < strokes.size();) {
            if (stopped())
                return result;
            const TypeKeyStroke& stroke = strokes[i];
            if (stroke.vk != 0) {
                if (!setShift(stroke.shift))
                    return result;
                std::array<INPUT, 2> pair {
                    makeVkInput(stroke.vk, stroke.scan, false),
                    makeVkInput(stroke.vk, stroke.scan, true)};
                ::SetLastError(ERROR_SUCCESS);
                const UINT sent = send(static_cast<UINT>(pair.size()), pair.data(), sizeof(INPUT));
                if (sent != pair.size()) {
                    result.charsTyped += sent / 2;
                    result.error = ::GetLastError();
                    result.outcome = TypeResult::Outcome::Failed;
                    return result;
                }
                ++i;
                ++result.charsTyped;
            } else {
                if (!setShift(false))
                    return result;
                const bool paired = i + 1 < strokes.size() && strokes[i + 1].vk == 0
                    && surrogatePair(stroke.scan, strokes[i + 1].scan);
                std::array<INPUT, 4> buf {};
                UINT count = 2;
                buf[0] = makeUnicodeInput(stroke.scan, false);
                buf[1] = makeUnicodeInput(stroke.scan, true);
                if (paired) {
                    buf[2] = makeUnicodeInput(strokes[i + 1].scan, false);
                    buf[3] = makeUnicodeInput(strokes[i + 1].scan, true);
                    count = 4;
                }
                ::SetLastError(ERROR_SUCCESS);
                const UINT sent = send(count, buf.data(), sizeof(INPUT));
                if (sent != count) {
                    result.charsTyped += sent / 2;
                    result.error = ::GetLastError();
                    result.outcome = TypeResult::Outcome::Failed;
                    return result;
                }
                const std::size_t units = paired ? 2 : 1;
                i += units;
                result.charsTyped += units;
            }
            if (i < strokes.size() || shiftDown)
                std::this_thread::sleep_for(kTypeInterval);
        }
        if (shiftDown) {
            INPUT up = makeVkInput(VK_SHIFT, shiftScan, true);
            ::SetLastError(ERROR_SUCCESS);
            if (send(1, &up, sizeof(INPUT)) == 1)
                shiftDown = false;
            else {
                result.error = ::GetLastError();
                result.outcome = TypeResult::Outcome::Failed;
                shiftDown = false; // already attempted release
                return result;
            }
        }
        return result;
    }

    auto all = buildTypeInputs(text);
    result.charsTotal = all.size() / 2;
    for (std::size_t offset = 0; offset < all.size();) {
        if (stopped())
            return result;
        const bool paired = offset + 2 < all.size() && surrogatePair(all[offset].ki.wScan, all[offset + 2].ki.wScan);
        const UINT count = paired ? 4 : 2;
        ::SetLastError(ERROR_SUCCESS);
        const UINT sent = send(count, all.data() + offset, sizeof(INPUT));
        if (sent != count) {
            result.charsTyped += sent / 2;
            result.error = ::GetLastError();
            result.outcome = TypeResult::Outcome::Failed;
            return result;
        }
        offset += count;
        result.charsTyped += count / 2;
        if (offset < all.size())
            std::this_thread::sleep_for(kTypeInterval);
    }
    return result;
}

} // namespace ws::paste
