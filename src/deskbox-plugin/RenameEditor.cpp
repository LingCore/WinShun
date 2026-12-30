#include "RenameEditor.h"

#include <imm.h>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace deskbox {
namespace {

COLORREF rgb(std::uint32_t argb)
{
    return RGB((argb >> 16) & 255, (argb >> 8) & 255, argb & 255);
}

bool composing(HWND edit)
{
    HIMC im = ::ImmGetContext(edit);
    if (!im)
        return false;
    const bool active = ::ImmGetCompositionStringW(im, GCS_COMPSTR, nullptr, 0) > 0;
    ::ImmReleaseContext(edit, im);
    return active;
}

} // namespace

bool RenameEditor::open(HWND owner, RECT label, bool list, UINT dpi, const Look& look, const std::wstring& path,
    const std::wstring& name, bool folder, Rename rename)
{
    if (m_pending.valid())
        return true;
    close();
    m_owner = owner;
    m_look = look;
    m_path = path;
    m_rename = std::move(rename);
    m_error.clear();
    m_dismissed = false;
    const auto px = [dpi](int n) { return ::MulDiv(n, dpi, 96); };
    MONITORINFO mi {sizeof(mi)};
    if (!::GetMonitorInfoW(::MonitorFromRect(&label, MONITOR_DEFAULTTONEAREST), &mi))
        return false;
    m_work = mi.rcWork;
    WNDCLASSW wc {};
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"WinShunDeskBoxRename";
    wc.lpfnWndProc = windowProc;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_IBEAM);
    if (!::RegisterClassW(&wc) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    m_padding = px(7);
    m_height = px(30);
    m_font = ::CreateFontW(-px(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, look.fontFamily.c_str());
    HDC dc = ::GetDC(nullptr);
    const auto previous = ::SelectObject(dc, m_font);
    SIZE size {};
    ::GetTextExtentPoint32W(dc, name.data(), static_cast<int>(name.size()), &size);
    ::SelectObject(dc, previous);
    ::ReleaseDC(nullptr, dc);

    const LONG width = std::min(m_work.right - m_work.left, std::clamp<LONG>(size.cx + px(26), px(124), px(380)));
    const LONG left = list ? label.left : (label.left + label.right - width) / 2;
    const int x = std::clamp(left, m_work.left, m_work.right - width);
    m_top = std::clamp((label.top + label.bottom - m_height) / 2, m_work.top, m_work.bottom - m_height);
    m_editing.emplace();
    m_background = ::CreateSolidBrush(rgb(look.layer));
    // The source window can be destroyed by a folder notification while the
    // rename is still pending. Keep the completion timer independent of it.
    const DWORD topmost = ::GetWindowLongW(owner, GWL_EXSTYLE) & WS_EX_TOPMOST;
    m_frame = ::CreateWindowExW(WS_EX_TOOLWINDOW | topmost, wc.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN,
        x, m_top, width, m_height, nullptr, nullptr, wc.hInstance, this);
    if (m_frame) {
        const int h = std::min<int>(m_height - px(4), size.cy + px(2));
        m_input = ::CreateWindowExW(0, L"Edit", name.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            m_padding, (m_height - h) / 2, width - 2 * m_padding, h, m_frame, nullptr, wc.hInstance, nullptr);
    }
    if (!m_input) {
        close();
        return false;
    }
    ::SendMessageW(m_input, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), FALSE);
    ::SendMessageW(m_input, EM_SETLIMITTEXT, 255, 0);
    const auto stem = folder ? name : std::filesystem::path(name).stem().wstring();
    if (::IsWindowVisible(owner)) {
        ::ShowWindow(m_frame, SW_SHOW);
        if (::GetForegroundWindow() != m_frame)
            ::SetForegroundWindow(m_frame);
        ::SetFocus(m_input);
    }
    ::SendMessageW(m_input, EM_SETSEL, 0, static_cast<LPARAM>(stem.size()));
    return true;
}

bool RenameEditor::handleKey(const MSG& msg)
{
    if (!m_input || msg.hwnd != m_input || msg.message != WM_KEYDOWN)
        return false;
    if (msg.wParam == 'A' && (::GetKeyState(VK_CONTROL) & 0x8000)) {
        ::SendMessageW(m_input, EM_SETSEL, 0, -1);
        return true;
    }
    if ((msg.wParam != VK_RETURN && msg.wParam != VK_ESCAPE) || composing(m_input))
        return false;
    if (!m_pending.valid()) {
        if (msg.wParam == VK_ESCAPE)
            close();
        else
            submit();
    }
    return true;
}

void RenameEditor::submit()
{
    wchar_t value[256] {};
    ::GetWindowTextW(m_input, value, static_cast<int>(std::size(value)));
    const auto name = winshun::wide(winshun::trim(winshun::utf8(value)));
    if (name.empty() || name.back() == L'.' || name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) {
        showError(winshun::wide(tr(m_look.lang, "请检查文件名和特殊字符", "請檢查檔名和特殊字元", "Check the name and special characters.")));
        return;
    }
    if (name == std::filesystem::path(m_path).filename().wstring()) {
        close();
        return;
    }

    // A mapped folder may be on a slow drive. No file I/O runs on the input thread.
    ::SendMessageW(m_input, EM_SETREADONLY, TRUE, 0);
    try {
        if (::SetTimer(m_frame, 1, 16, nullptr)) {
            m_pending = std::async(std::launch::async, m_rename, m_path, name, m_look.lang);
            return;
        }
    } catch (const std::system_error&) {
        ::KillTimer(m_frame, 1);
    }
    ::SendMessageW(m_input, EM_SETREADONLY, FALSE, 0);
    showError(winshun::wide(tr(m_look.lang, "无法启动重命名，请重试", "無法啟動重新命名，請重試", "Could not start rename. Try again.")));
}

void RenameEditor::showError(std::wstring error)
{
    m_error = std::move(error);
    RECT rect {};
    ::GetWindowRect(m_frame, &rect);
    int height = m_height;
    if (!m_error.empty()) {
        HDC dc = ::GetDC(m_frame);
        const auto prev = ::SelectObject(dc, m_font);
        RECT bounds {0, 0, rect.right - rect.left - 2 * m_padding, 0};
        ::DrawTextW(dc, m_error.c_str(), -1, &bounds, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        ::SelectObject(dc, prev);
        ::ReleaseDC(m_frame, dc);
        height += bounds.bottom + m_padding;
    }
    ::SetWindowPos(m_frame, nullptr, rect.left, std::min<int>(m_top, m_work.bottom - height),
        rect.right - rect.left, height, SWP_NOACTIVATE | SWP_NOZORDER);
    ::InvalidateRect(m_frame, nullptr, FALSE);
}

void RenameEditor::paint(HDC dc) const
{
    RECT r {};
    ::GetClientRect(m_frame, &r);
    ::FillRect(dc, &r, m_background);
    const COLORREF border = rgb(m_error.empty() ? m_look.accent : m_look.danger);
    ::SetDCBrushColor(dc, border);
    ::FrameRect(dc, &r, reinterpret_cast<HBRUSH>(::GetStockObject(DC_BRUSH)));
    if (!m_error.empty()) {
        const auto prev = ::SelectObject(dc, m_font);
        ::SetTextColor(dc, border);
        ::SetBkMode(dc, TRANSPARENT);
        r.top += m_height;
        r.left += m_padding;
        r.right -= m_padding;
        ::DrawTextW(dc, m_error.c_str(), -1, &r, DT_WORDBREAK | DT_NOPREFIX);
        ::SelectObject(dc, prev);
    }
}

LRESULT CALLBACK RenameEditor::windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* self = reinterpret_cast<RenameEditor*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<RenameEditor*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_SETFOCUS:
        if (self->m_input)
            ::SetFocus(self->m_input);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE)
            ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
        break;
    case WM_CLOSE:
        self->close();
        return 0;
    case WM_NCDESTROY:
        self->m_frame = self->m_input = nullptr;
        break;
    case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE && !self->m_error.empty())
            self->showError({});
        break;
    case WM_TIMER:
        if (self->m_pending.valid() && self->m_pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            ::KillTimer(hwnd, 1);
            std::wstring error;
            try {
                error = self->m_pending.get();
            } catch (const std::exception&) {
                error = winshun::wide(tr(self->m_look.lang, "请检查文件状态后重试", "請檢查檔案狀態後重試", "Check the file and try again."));
            }
            if (error.empty() || self->m_dismissed)
                self->close();
            else {
                ::SendMessageW(self->m_input, EM_SETREADONLY, FALSE, 0);
                self->showError(std::move(error));
            }
        }
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wp);
        ::SetTextColor(dc, rgb(self->m_look.text));
        ::SetBkColor(dc, rgb(self->m_look.layer));
        return reinterpret_cast<LRESULT>(self->m_background);
    }
    case WM_PAINT: {
        PAINTSTRUCT ps {};
        self->paint(::BeginPaint(hwnd, &ps));
        ::EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        self->paint(reinterpret_cast<HDC>(wp));
        return 0;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

void RenameEditor::close()
{
    if (m_pending.valid()) {
        const bool notify = m_frame && !m_dismissed;
        m_dismissed = true;
        if (m_frame)
            ::ShowWindow(m_frame, SW_HIDE);
        if (notify && m_onClosed)
            m_onClosed(m_owner);
        return;
    }
    const HWND prevOwner = m_frame ? m_owner : nullptr;
    const bool notify = prevOwner && !m_dismissed;
    if (m_frame)
        ::DestroyWindow(m_frame);
    m_editing.reset();
    if (m_background)
        ::DeleteObject(std::exchange(m_background, nullptr));
    if (m_font)
        ::DeleteObject(std::exchange(m_font, nullptr));
    if (notify && m_onClosed)
        m_onClosed(prevOwner);
}

void RenameEditor::stop()
{
    m_onClosed = {};
    if (m_pending.valid())
        m_pending.wait();
    m_pending = {};
    close();
}

} // namespace deskbox
