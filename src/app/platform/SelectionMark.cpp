#include "SelectionMark.h"

#include "SystemTheme.h"
#include "TaskbarSearch.h"

#include <QImage>
#include <QPainter>

#include <dwmapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ws::win {

namespace {

constexpr wchar_t kClass[] = L"WinShun.SelectionMark";

bool registered()
{
    static const bool done = [] {
        WNDCLASSEXW c {sizeof(WNDCLASSEXW)};
        c.lpfnWndProc = ::DefWindowProcW;
        c.hInstance = ::GetModuleHandleW(nullptr);
        c.lpszClassName = kClass;
        return ::RegisterClassExW(&c) != 0 || ::GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    return done;
}

UINT dpiAt(const RECT& bounds)
{
    UINT x = 96, y = 96;
    if (FAILED(::GetDpiForMonitor(::MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &x, &y)))
        return 96;
    return x;
}

} // namespace

SelectionMark::~SelectionMark()
{
    if (m_window)
        ::DestroyWindow(m_window);
}

void SelectionMark::show(const RECT& bounds, HWND over)
{
    const SIZE size {bounds.right - bounds.left, bounds.bottom - bounds.top};
    if (size.cx <= 0 || size.cy <= 0 || !over || !::IsWindow(over)) {
        hide();
        return;
    }
    if (!m_window) {
        if (!registered())
            return;
        m_window = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass,
            L"", WS_POPUP, bounds.left, bounds.top, size.cx, size.cy, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        if (!m_window)
            return;
        const BOOL off = TRUE; // shown and moved at once, as the selection is
        ::DwmSetWindowAttribute(m_window, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof off);
    }
    const UINT dpi = dpiAt(bounds);
    const QColor accent = SystemTheme::accentColor();
    if (size.cx != m_size.cx || size.cy != m_size.cy || dpi != m_dpi || accent.rgba() != m_accent)
        draw({bounds.left, bounds.top}, size, dpi, accent);
    // Just above `over`: behind whatever is just above it now (the launcher,
    // mostly), so nothing in front of that window is covered.
    const HWND above = ::GetWindow(over, GW_HWNDPREV);
    UINT flags = SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW;
    if (above == m_window)
        flags |= SWP_NOZORDER;
    ::SetWindowPos(m_window, above ? above : HWND_TOP, bounds.left, bounds.top, 0, 0, flags);
    m_shown = true;
}

void SelectionMark::hide()
{
    if (m_window && m_shown)
        ::ShowWindow(m_window, SW_HIDE);
    m_shown = false;
}

void SelectionMark::draw(POINT at, SIZE size, UINT dpi, QColor accent)
{
    const qreal scale = dpi / 96.0;
    QImage image(size.cx, size.cy, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        // Whole device pixels, on the pixel grid: crisp at every scale.
        const qreal line = std::max<qreal>(1, std::round(scale));
        const QRectF frame = QRectF(0, 0, size.cx, size.cy).adjusted(line / 2, line / 2, -line / 2, -line / 2);
        QColor fill = accent;
        fill.setAlphaF(0.2f);
        painter.setPen(QPen(accent, line));
        painter.setBrush(fill);
        if (taskbar::isWindows11()) {
            const qreal radius = std::round(4 * scale);
            painter.drawRoundedRect(frame, radius, radius);
        } else {
            painter.drawRect(frame);
        }
    }
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = size.cx;
    info.bmiHeader.biHeight = -size.cy; // top-down, as QImage
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    const HDC screen = ::GetDC(nullptr);
    const HDC memory = ::CreateCompatibleDC(screen);
    void* bits = nullptr;
    const HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap && bits) {
        const std::size_t row = std::size_t(size.cx) * 4;
        for (int y = 0; y < size.cy; ++y)
            std::memcpy(static_cast<uchar*>(bits) + std::size_t(y) * row, image.constScanLine(y), row);
        const HGDIOBJ old = ::SelectObject(memory, bitmap);
        POINT origin {};
        BLENDFUNCTION blend {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        if (::UpdateLayeredWindow(m_window, screen, &at, &size, memory, &origin, 0, &blend, ULW_ALPHA)) {
            m_size = size;
            m_dpi = dpi;
            m_accent = accent.rgba();
        }
        ::SelectObject(memory, old);
    }
    if (bitmap)
        ::DeleteObject(bitmap);
    ::DeleteDC(memory);
    ::ReleaseDC(nullptr, screen);
}

} // namespace ws::win
