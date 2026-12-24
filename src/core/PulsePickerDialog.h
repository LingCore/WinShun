#pragma once

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

// Pulse's replacement Open / Save / folder-picker window
// (PulseFolderPickerWindow, GitHub #528). It can live in pulse.exe (including
// an elevated remote host for admin apps) or in the calling process, and always
// exposes three direct child Edit controls: address (101), file name (102) and
// search (103).
//
// Navigation opens the address editor with F4, verifies the window is in front
// and enabled without an active overwrite prompt, types the folder with a
// trailing backslash into 101, reads it back, and sends Enter only to the
// verified address HWND (never to 102, which accepts the dialog). Retries once
// if Pulse's initial focus setup steals focus from 101 before Enter, and waits
// briefly for 101 to hide after Enter.
//
// Window messages only, no Qt: shared by the UI (platform/FileDialog) and the
// service's helper for elevated windows (DialogNav).
namespace ws::pulsepicker {

inline constexpr const wchar_t* kWindowClass = L"PulseFolderPickerWindow";
inline constexpr int kAddressEditId = 101;
inline constexpr int kFileNameEditId = 102;
inline constexpr int kSearchEditId = 103;
inline constexpr const wchar_t* kOverwriteProp = L"Pulse.PickerOverwriteGeneration";

namespace detail {

inline bool hasClass(HWND hwnd, const wchar_t* expected)
{
    wchar_t name[64] {};
    return hwnd && ::GetClassNameW(hwnd, name, static_cast<int>(std::size(name))) > 0 && ::wcscmp(name, expected) == 0;
}

inline bool isFolder(const std::wstring& path)
{
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

inline bool send(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    DWORD_PTR result = 0;
    return ::SendMessageTimeoutW(hwnd, msg, wParam, lParam, SMTO_ABORTIFHUNG, 2000, &result) != 0;
}

inline std::wstring controlText(HWND hwnd, std::size_t maxChars, UINT timeoutMs = 500)
{
    DWORD_PTR length = 0;
    if (!::SendMessageTimeoutW(hwnd, WM_GETTEXTLENGTH, 0, 0, SMTO_ABORTIFHUNG, timeoutMs, &length))
        return {};
    const std::size_t wanted = std::min<std::size_t>(length, maxChars);
    std::wstring text(wanted + 1, L'\0');
    DWORD_PTR copied = 0;
    if (!::SendMessageTimeoutW(hwnd, WM_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()),
            SMTO_ABORTIFHUNG, timeoutMs, &copied))
        return {};
    text.resize(std::min<std::size_t>(copied, wanted));
    return text;
}

inline HWND focusedControl(HWND dialog)
{
    GUITHREADINFO info {sizeof(GUITHREADINFO)};
    const DWORD thread = ::GetWindowThreadProcessId(dialog, nullptr);
    return thread && ::GetGUIThreadInfo(thread, &info) ? info.hwndFocus : nullptr;
}

template <typename Predicate>
inline bool waitFor(Predicate done, std::chrono::milliseconds limit)
{
    const auto end = std::chrono::steady_clock::now() + limit;
    while (!done()) {
        if (std::chrono::steady_clock::now() >= end)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

} // namespace detail

inline HWND edit(HWND dialog, int id)
{
    const HWND box = dialog ? ::GetDlgItem(dialog, id) : nullptr;
    return box && ::GetParent(box) == dialog && detail::hasClass(box, L"Edit") ? box : nullptr;
}

inline bool isOne(HWND hwnd)
{
    return hwnd && detail::hasClass(hwnd, kWindowClass) && ::GetAncestor(hwnd, GA_ROOT) == hwnd
        && edit(hwnd, kAddressEditId) && edit(hwnd, kFileNameEditId) && edit(hwnd, kSearchEditId);
}

inline bool goTo(HWND dialog, const std::wstring& folder)
{
    using namespace std::chrono_literals;
    if (!isOne(dialog))
        return false;
    const std::wstring typed = folder.ends_with(L'\\') ? folder : folder + L'\\';
    if (!detail::isFolder(typed))
        return false;
    const HWND address = edit(dialog, kAddressEditId);
    const auto safe = [&] {
        return ::IsWindow(dialog) && ::IsWindowVisible(dialog) && ::IsWindowEnabled(dialog)
            && !::GetPropW(dialog, kOverwriteProp);
    };
    const auto inFront = [&] { return safe() && ::GetForegroundWindow() == dialog; };
    const auto addressReady = [&] {
        return inFront() && edit(dialog, kAddressEditId) == address
            && ::IsWindowVisible(address) && ::IsWindowEnabled(address) && detail::focusedControl(dialog) == address;
    };
    if (!address || !safe())
        return false;
    // The helper or DialogBar may have just handed the front back to `dialog`.
    if (!inFront() && !detail::waitFor([&] { return !safe() || inFront(); }, 500ms))
        return false;
    if (!inFront())
        return false;

    // F4 opens Pulse's address editor. Right after opening, Pulse's initial
    // focus setup can pull focus away once before Enter; retry once while the
    // dialog is still safely in front. Never send Enter to any other control.
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!addressReady()
            && (!detail::send(dialog, WM_KEYDOWN, VK_F4, 0x003E0001) || !detail::waitFor(addressReady, 500ms)))
            return false;
        if (!detail::isFolder(typed) || !addressReady())
            return false;
        if (!detail::send(address, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(typed.c_str())))
            return false;
        if (!addressReady()) {
            if (attempt == 0 && inFront())
                continue;
            return false;
        }
        if (detail::controlText(address, typed.size() + 1, 500) != typed)
            return false;
        if (!detail::isFolder(typed) || !addressReady()) {
            if (attempt == 0 && inFront() && detail::isFolder(typed))
                continue;
            return false;
        }
        if (!detail::send(address, WM_KEYDOWN, VK_RETURN, 0x001C0001))
            return false;
        detail::waitFor([&] { return !::IsWindowVisible(dialog) || !::IsWindowVisible(address); }, 500ms);
        return ::IsWindowVisible(dialog) && !::IsWindowVisible(address);
    }
    return false;
}

} // namespace ws::pulsepicker
