#pragma once

// A synthetic Pulse picker window (PulseFolderPickerWindow) as far as
// ws::pulsepicker / filedialog / dialognav look at it: top-level popup with
// direct child Edit controls 101 (address, initially hidden), 102 (file name,
// visible with a draft) and 103 (search, hidden). F4 shows and focuses 101;
// Enter in 101 records the submitted folder and hides 101 (synchronously or
// after a short timer) without closing the dialog or altering 102. Enter in
// 102 counts as an unwanted accept.
//
// `stealFocusOnFirstSetText`: reproduces the startup focus race where Pulse
// sets initial focus back to the dialog/filename right after the first F4,
// hiding 101 before Enter is sent.

#include <windows.h>

#include <string>
#include <vector>

namespace fakepulse {

constexpr int kAddressId = 101;
constexpr int kFileNameId = 102;
constexpr int kSearchId = 103;
constexpr UINT_PTR kHideTimer = 1;

struct Options {
    const wchar_t* className = L"PulseFolderPickerWindow";
    std::wstring draft = L"1224-01.pdf";
    bool hasAddress = true;
    bool hasFileName = true;
    bool hasSearch = true;
    bool stealFocusOnFirstSetText = false;
    UINT asyncHideMs = 0;
};

class PickerDialog {
public:
    explicit PickerDialog(Options options = {})
        : m_options(std::move(options))
    {
        WNDCLASSW wc {};
        wc.lpfnWndProc = ::DefWindowProcW;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = m_options.className;
        ::RegisterClassW(&wc);

        m_dialog = ::CreateWindowExW(0, m_options.className, L"Pulse", WS_POPUP | WS_VISIBLE, -20000, -20000, 480, 320,
            nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        if (!m_dialog)
            return;
        ::SetPropW(m_dialog, kSelf, this);
        m_dialogProc = reinterpret_cast<WNDPROC>(
            ::SetWindowLongPtrW(m_dialog, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&dialogProc)));

        if (m_options.hasAddress) {
            m_address = makeEdit(kAddressId, L"", false);
            if (m_address) {
                ::SetPropW(m_address, kSelf, this);
                m_addressProc = reinterpret_cast<WNDPROC>(
                    ::SetWindowLongPtrW(m_address, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&addressProc)));
            }
        }
        if (m_options.hasFileName) {
            m_name = makeEdit(kFileNameId, m_options.draft.c_str(), true);
            if (m_name) {
                ::SetPropW(m_name, kSelf, this);
                m_nameProc = reinterpret_cast<WNDPROC>(
                    ::SetWindowLongPtrW(m_name, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&nameProc)));
            }
        }
        if (m_options.hasSearch)
            m_search = makeEdit(kSearchId, L"", false);
    }

    ~PickerDialog()
    {
        if (m_dialog)
            ::KillTimer(m_dialog, kHideTimer);
        if (m_address) {
            ::SetWindowLongPtrW(m_address, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_addressProc));
            ::RemovePropW(m_address, kSelf);
        }
        if (m_name) {
            ::SetWindowLongPtrW(m_name, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_nameProc));
            ::RemovePropW(m_name, kSelf);
        }
        if (m_dialog) {
            ::SetWindowLongPtrW(m_dialog, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_dialogProc));
            ::RemovePropW(m_dialog, kSelf);
            ::DestroyWindow(m_dialog);
        }
    }

    PickerDialog(const PickerDialog&) = delete;
    PickerDialog& operator=(const PickerDialog&) = delete;

    bool valid() const
    {
        return m_dialog && (!m_options.hasAddress || m_address) && (!m_options.hasFileName || m_name)
            && (!m_options.hasSearch || m_search);
    }
    HWND handle() const { return m_dialog; }
    HWND addressEdit() const { return m_address; }
    HWND fileNameEdit() const { return m_name; }
    std::wstring fileName() const { return m_name ? textOf(m_name) : std::wstring(); }
    const std::vector<std::wstring>& entered() const { return m_entered; }
    int f4Count() const { return m_f4Count; }
    int nameAccepted() const { return m_nameAccepted; }

    void setOverwritePrompt(bool on)
    {
        if (!m_dialog)
            return;
        if (on)
            ::SetPropW(m_dialog, L"Pulse.PickerOverwriteGeneration", reinterpret_cast<HANDLE>(1));
        else
            ::RemovePropW(m_dialog, L"Pulse.PickerOverwriteGeneration");
    }

private:
    static constexpr const wchar_t* kSelf = L"WinShun.FakePulsePicker";

    HWND makeEdit(int id, const wchar_t* initial, bool visible)
    {
        return ::CreateWindowExW(0, L"Edit", initial, WS_CHILD | (visible ? WS_VISIBLE : 0), 10, 10, 200, 24,
            m_dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), ::GetModuleHandleW(nullptr), nullptr);
    }

    static std::wstring textOf(HWND hwnd)
    {
        const int n = ::GetWindowTextLengthW(hwnd);
        std::wstring value(static_cast<std::size_t>(n) + 1, L'\0');
        value.resize(static_cast<std::size_t>(::GetWindowTextW(hwnd, value.data(), n + 1)));
        return value;
    }

    static LRESULT CALLBACK dialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<PickerDialog*>(::GetPropW(hwnd, kSelf));
        if (!self)
            return ::DefWindowProcW(hwnd, msg, wParam, lParam);
        if (msg == WM_KEYDOWN && wParam == VK_F4 && self->m_address) {
            ++self->m_f4Count;
            ::ShowWindow(self->m_address, SW_SHOW);
            ::SetFocus(self->m_address);
            return 0;
        }
        if (msg == WM_TIMER && wParam == kHideTimer) {
            ::KillTimer(hwnd, kHideTimer);
            if (self->m_address)
                ::ShowWindow(self->m_address, SW_HIDE);
            ::SetFocus(hwnd);
            return 0;
        }
        return ::CallWindowProcW(self->m_dialogProc, hwnd, msg, wParam, lParam);
    }

    static LRESULT CALLBACK addressProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<PickerDialog*>(::GetPropW(hwnd, kSelf));
        if (!self)
            return ::DefWindowProcW(hwnd, msg, wParam, lParam);
        if (msg == WM_SETTEXT) {
            const LRESULT result = ::CallWindowProcW(self->m_addressProc, hwnd, msg, wParam, lParam);
            if (self->m_options.stealFocusOnFirstSetText) {
                self->m_options.stealFocusOnFirstSetText = false;
                ::ShowWindow(hwnd, SW_HIDE);
                ::SetFocus(self->m_dialog);
            }
            return result;
        }
        if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
            self->m_entered.push_back(textOf(hwnd));
            if (self->m_options.asyncHideMs > 0) {
                ::SetTimer(self->m_dialog, kHideTimer, self->m_options.asyncHideMs, nullptr);
            } else {
                ::ShowWindow(hwnd, SW_HIDE);
                ::SetFocus(self->m_dialog);
            }
            return 0;
        }
        return ::CallWindowProcW(self->m_addressProc, hwnd, msg, wParam, lParam);
    }

    static LRESULT CALLBACK nameProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<PickerDialog*>(::GetPropW(hwnd, kSelf));
        if (!self)
            return ::DefWindowProcW(hwnd, msg, wParam, lParam);
        if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
            ++self->m_nameAccepted;
            return 0;
        }
        return ::CallWindowProcW(self->m_nameProc, hwnd, msg, wParam, lParam);
    }

    Options m_options;
    HWND m_dialog = nullptr;
    HWND m_address = nullptr;
    HWND m_name = nullptr;
    HWND m_search = nullptr;
    WNDPROC m_dialogProc = nullptr;
    WNDPROC m_addressProc = nullptr;
    WNDPROC m_nameProc = nullptr;
    std::vector<std::wstring> m_entered;
    int m_f4Count = 0;
    int m_nameAccepted = 0;
};

} // namespace fakepulse
