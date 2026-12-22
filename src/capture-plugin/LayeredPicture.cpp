#include "LayeredPicture.h"

#include <QDebug>

#include <algorithm>
#include <cstring>

namespace ws::captureplugin {

namespace {

constexpr wchar_t kClassName[] = L"WinShun.ClotheslinePicture";

LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    return message == WM_MOUSEACTIVATE ? MA_NOACTIVATE : ::DefWindowProcW(hwnd, message, w, l);
}

BLENDFUNCTION opacity(int alpha)
{
    return {AC_SRC_OVER, 0, static_cast<BYTE>(std::clamp(alpha, 0, 255)), AC_SRC_ALPHA};
}

} // namespace

LayeredPicture::~LayeredPicture()
{
    if (m_hwnd)
        ::DestroyWindow(m_hwnd);
}

bool LayeredPicture::visible() const
{
    return m_hwnd && ::IsWindowVisible(m_hwnd);
}

bool LayeredPicture::ensureWindow()
{
    if (m_hwnd)
        return true;
    static const bool registered = [] {
        WNDCLASSEXW wc {};
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = &proc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = kClassName;
        return ::RegisterClassExW(&wc) != 0;
    }();
    Q_UNUSED(registered);
    // Physical pixels whatever the thread's awareness is at the moment.
    const DPI_AWARENESS_CONTEXT previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    m_hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, kClassName,
        L"Win顺 截图晾衣绳", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (previous)
        ::SetThreadDpiAwarenessContext(previous);
    if (!m_hwnd)
        qWarning() << "Screen capture: no window for the clothesline's picture, error" << ::GetLastError();
    return m_hwnd != nullptr;
}

// Into a bitmap of the window's, which Windows keeps a copy of: ours is let go of at once.
bool LayeredPicture::show(const QImage& picture, QPoint at, int alpha)
{
    if (picture.isNull() || !ensureWindow())
        return false;
    const QImage pixels = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int width = pixels.width();
    const int height = pixels.height();
    BITMAPINFO info {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    void* bits = nullptr;
    const HDC screen = ::GetDC(nullptr);
    const HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    const HDC dc = ::CreateCompatibleDC(screen);
    ::ReleaseDC(nullptr, screen);
    bool drawn = false;
    if (bitmap && dc && bits) {
        for (int y = 0; y < height; ++y)
            std::memcpy(static_cast<uchar*>(bits) + static_cast<std::size_t>(y) * width * 4, pixels.constScanLine(y),
                static_cast<std::size_t>(width) * 4);
        const HGDIOBJ old = ::SelectObject(dc, bitmap);
        POINT to {at.x(), at.y()};
        SIZE size {width, height};
        POINT from {0, 0};
        BLENDFUNCTION blend = opacity(alpha);
        ::SetWindowPos(m_hwnd, HWND_TOPMOST, at.x(), at.y(), width, height, SWP_NOACTIVATE);
        drawn = ::UpdateLayeredWindow(m_hwnd, nullptr, &to, &size, dc, &from, 0, &blend, ULW_ALPHA);
        ::SelectObject(dc, old);
    }
    if (dc)
        ::DeleteDC(dc);
    if (bitmap)
        ::DeleteObject(bitmap);
    if (!drawn) {
        qWarning() << "Screen capture: the clothesline's picture could not be drawn, error" << ::GetLastError();
        hide();
        return false;
    }
    ::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    return true;
}

void LayeredPicture::move(QPoint at, int alpha)
{
    if (!m_hwnd)
        return;
    POINT to {at.x(), at.y()};
    BLENDFUNCTION blend = opacity(alpha);
    ::UpdateLayeredWindow(m_hwnd, nullptr, &to, nullptr, nullptr, nullptr, 0, &blend, ULW_ALPHA);
}

void LayeredPicture::hide()
{
    if (!visible())
        return;
    ::ShowWindow(m_hwnd, SW_HIDE);
    // 1 x 1 of nothing: Windows lets go of the picture it kept.
    const HDC screen = ::GetDC(nullptr);
    const HDC dc = ::CreateCompatibleDC(screen);
    const HBITMAP bitmap = ::CreateCompatibleBitmap(screen, 1, 1);
    ::ReleaseDC(nullptr, screen);
    if (dc && bitmap) {
        const HGDIOBJ old = ::SelectObject(dc, bitmap);
        SIZE size {1, 1};
        POINT from {0, 0};
        BLENDFUNCTION blend = opacity(0);
        ::UpdateLayeredWindow(m_hwnd, nullptr, nullptr, &size, dc, &from, 0, &blend, ULW_ALPHA);
        ::SelectObject(dc, old);
    }
    if (dc)
        ::DeleteDC(dc);
    if (bitmap)
        ::DeleteObject(bitmap);
}

} // namespace ws::captureplugin
