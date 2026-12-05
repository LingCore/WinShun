#include "EdgeMark.h"

namespace gestures {

namespace {

constexpr wchar_t kClass[] = L"WinShun.Gestures.EdgeMark";
constexpr BYTE kAlpha = 204; // four fifths: seen on any picture, not a solid block

LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_ERASEBKGND) {
        RECT all {};
        ::GetClientRect(window, &all);
        if (const auto brush = reinterpret_cast<HBRUSH>(::GetWindowLongPtrW(window, GWLP_USERDATA)))
            ::FillRect(reinterpret_cast<HDC>(wParam), &all, brush);
        return 1;
    }
    return ::DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

EdgeMark::~EdgeMark()
{
    destroy();
}

void EdgeMark::show(const Rect& where, std::uint32_t argb)
{
    if (!m_window) {
        const HINSTANCE instance = ::GetModuleHandleW(nullptr);
        WNDCLASSEXW wc {sizeof wc};
        wc.hInstance = instance;
        wc.lpszClassName = kClass;
        wc.lpfnWndProc = &proc;
        ::RegisterClassExW(&wc);
        m_window = ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT, kClass, L"",
            WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
        if (!m_window)
            return;
        ::SetLayeredWindowAttributes(m_window, 0, kAlpha, LWA_ALPHA);
    }
    if (!m_brush || argb != m_colour) {
        if (m_brush)
            ::DeleteObject(m_brush);
        m_colour = argb;
        m_brush = ::CreateSolidBrush(RGB((argb >> 16) & 0xff, (argb >> 8) & 0xff, argb & 0xff));
        ::SetWindowLongPtrW(m_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(m_brush));
        ::InvalidateRect(m_window, nullptr, TRUE);
    }
    ::SetWindowPos(m_window, HWND_TOPMOST, where.left, where.top, where.right - where.left, where.bottom - where.top,
        SWP_NOACTIVATE | (m_shown ? 0 : SWP_SHOWWINDOW));
    m_shown = true;
}

void EdgeMark::hide()
{
    if (m_window && m_shown)
        ::ShowWindow(m_window, SW_HIDE);
    m_shown = false;
}

void EdgeMark::destroy()
{
    if (m_window) {
        ::SetWindowLongPtrW(m_window, GWLP_USERDATA, 0);
        ::DestroyWindow(m_window);
        m_window = nullptr;
    }
    if (m_brush) {
        ::DeleteObject(m_brush);
        m_brush = nullptr;
    }
    m_shown = false;
}

} // namespace gestures
