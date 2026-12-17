#include "HighlightMark.h"

#include <d2d1.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace winfind {

namespace {

constexpr wchar_t kMarkClass[] = L"WinShunWindowFindMark";
constexpr std::uint32_t kDefaultAccent = 0xFF0078D4;

bool ensureMarkClass()
{
    static const bool ok = [] {
        WNDCLASSEXW wc {sizeof wc};
        wc.lpfnWndProc = ::DefWindowProcW;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = kMarkClass;
        return ::RegisterClassExW(&wc) != 0 || ::GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    return ok;
}

UINT dpiForRect(const RECT& r)
{
    UINT x = 96;
    UINT y = 96;
    if (FAILED(::GetDpiForMonitor(::MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &x, &y)) || x == 0)
        return 96;
    return x;
}

D2D1_COLOR_F colorOf(std::uint32_t argb, float alphaScale = 1.f)
{
    const float a = static_cast<float>((argb >> 24) & 0xFF) / 255.f * alphaScale;
    return D2D1::ColorF(
        static_cast<float>((argb >> 16) & 0xFF) / 255.f,
        static_cast<float>((argb >> 8) & 0xFF) / 255.f,
        static_cast<float>(argb & 0xFF) / 255.f,
        std::clamp(a, 0.f, 1.f));
}

ID2D1Factory* sharedD2d()
{
    static ComPtr<ID2D1Factory> factory = [] {
        ComPtr<ID2D1Factory> f;
        ::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, f.GetAddressOf());
        return f;
    }();
    return factory.Get();
}

} // namespace

HighlightMark::~HighlightMark()
{
    if (m_hwnd)
        ::DestroyWindow(m_hwnd);
}

bool HighlightMark::ensureWindow()
{
    if (m_hwnd)
        return true;
    if (!ensureMarkClass())
        return false;
    m_hwnd = ::CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kMarkClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!m_hwnd)
        return false;
    const BOOL off = TRUE;
    ::DwmSetWindowAttribute(m_hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof off);
    return true;
}

void HighlightMark::show(const RECT& bounds, HWND over, std::uint32_t accentArgb, bool rounded)
{
    if (bounds.right <= bounds.left || bounds.bottom <= bounds.top || !over || !::IsWindow(over)) {
        hide();
        return;
    }
    if (!ensureWindow())
        return;

    const UINT dpi = dpiForRect(bounds);
    const float scale = static_cast<float>(dpi) / 96.f;
    // Expand outward by 2 logical px so the ring frames the item without eating its label.
    const int pad = std::max(1, static_cast<int>(std::lround(2.f * scale)));
    RECT outer {bounds.left - pad, bounds.top - pad, bounds.right + pad, bounds.bottom + pad};
    const SIZE size {outer.right - outer.left, outer.bottom - outer.top};
    if (size.cx <= 0 || size.cy <= 0 || size.cx > 8192 || size.cy > 8192) {
        hide();
        return;
    }

    const std::uint32_t accent = (accentArgb & 0x00FFFFFF) ? (accentArgb | 0xFF000000u) : kDefaultAccent;
    const POINT at {outer.left, outer.top};

    if (!m_visible || size.cx != m_size.cx || size.cy != m_size.cy || dpi != m_dpi || accent != m_accent || rounded != m_rounded)
        render(at, size, dpi, accent, rounded);
    else {
        // Same size and look: just move cleanly.
        const HWND above = ::GetWindow(over, GW_HWNDPREV);
        UINT flags = SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW;
        if (above == m_hwnd)
            flags |= SWP_NOZORDER;
        ::SetWindowPos(m_hwnd, above ? above : HWND_TOP, at.x, at.y, 0, 0, flags);
        return;
    }

    const HWND above = ::GetWindow(over, GW_HWNDPREV);
    UINT flags = SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW;
    if (above == m_hwnd)
        flags |= SWP_NOZORDER;
    ::SetWindowPos(m_hwnd, above ? above : HWND_TOP, at.x, at.y, 0, 0, flags);
    m_visible = true;
}

void HighlightMark::hide()
{
    if (m_hwnd && m_visible)
        ::ShowWindow(m_hwnd, SW_HIDE);
    m_visible = false;
}

void HighlightMark::render(POINT at, SIZE size, UINT dpi, std::uint32_t accentArgb, bool rounded)
{
    ID2D1Factory* factory = sharedD2d();
    if (!factory)
        return;

    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size.cx;
    bmi.bmiHeader.biHeight = -size.cy;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    const HDC screen = ::GetDC(nullptr);
    const HDC memDc = ::CreateCompatibleDC(screen);
    const HBITMAP dib = ::CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (screen)
        ::ReleaseDC(nullptr, screen);
    if (!memDc || !dib) {
        if (dib)
            ::DeleteObject(dib);
        if (memDc)
            ::DeleteDC(memDc);
        return;
    }
    const HGDIOBJ old = ::SelectObject(memDc, dib);

    // Software Direct2D target keeps GPU drivers out of this resident plugin (~3 MB idle).
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f, 96.f);
    ComPtr<ID2D1DCRenderTarget> target;
    const RECT rc {0, 0, size.cx, size.cy};
    if (SUCCEEDED(factory->CreateDCRenderTarget(&props, &target)) && target && SUCCEEDED(target->BindDC(memDc, &rc))) {
        const float scale = static_cast<float>(dpi) / 96.f;
        const float stroke = std::max(2.f, std::round(2.f * scale));
        const float inset = stroke * 0.5f;
        const float radius = rounded ? std::min(std::round(4.f * scale), std::min(size.cx, size.cy) * 0.35f) : 0.f;

        ComPtr<ID2D1SolidColorBrush> brush;
        target->CreateSolidColorBrush(colorOf(accentArgb), &brush);
        ComPtr<ID2D1SolidColorBrush> halo;
        target->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 0.32f), &halo);

        target->BeginDraw();
        target->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
        target->SetAntialiasMode(rounded ? D2D1_ANTIALIAS_MODE_PER_PRIMITIVE : D2D1_ANTIALIAS_MODE_ALIASED);

        const D2D1_RECT_F box = D2D1::RectF(inset, inset, static_cast<float>(size.cx) - inset, static_cast<float>(size.cy) - inset);
        if (rounded && radius > 0.5f) {
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(box, radius, radius);
            if (halo && size.cx > 8 && size.cy > 8) {
                const float inner = stroke + 0.5f;
                const D2D1_RECT_F innerBox = D2D1::RectF(inner, inner, static_cast<float>(size.cx) - inner, static_cast<float>(size.cy) - inner);
                target->DrawRoundedRectangle(D2D1::RoundedRect(innerBox, std::max(0.f, radius - 1.f), std::max(0.f, radius - 1.f)),
                    halo.Get(), 1.f);
            }
            if (brush)
                target->DrawRoundedRectangle(rr, brush.Get(), stroke);
        } else {
            if (brush)
                target->DrawRectangle(box, brush.Get(), stroke);
        }
        target->EndDraw();
    }

    POINT src {0, 0};
    BLENDFUNCTION blend {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    ::UpdateLayeredWindow(m_hwnd, nullptr, &at, &size, memDc, &src, 0, &blend, ULW_ALPHA);

    ::SelectObject(memDc, old);
    ::DeleteObject(dib);
    ::DeleteDC(memDc);

    m_size = size;
    m_dpi = dpi;
    m_accent = accentArgb;
    m_rounded = rounded;
}

} // namespace winfind
