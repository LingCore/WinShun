#include "PopupMenu.h"

#include "DesktopLayer.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace deskbox {
namespace {

constexpr wchar_t kMenuClass[] = L"WinShunDeskBoxMenu";
constexpr wchar_t kTooltipClass[] = L"WinShunDeskBoxTooltip";

D2D1_COLOR_F d2dColor(std::uint32_t argb, float alphaMul = 1.f) noexcept
{
    const float a = std::clamp(static_cast<float>((argb >> 24) & 0xFFu) / 255.f * alphaMul, 0.f, 1.f);
    const float r = static_cast<float>((argb >> 16) & 0xFFu) / 255.f;
    const float g = static_cast<float>((argb >> 8) & 0xFFu) / 255.f;
    const float b = static_cast<float>(argb & 0xFFu) / 255.f;
    return D2D1::ColorF(r, g, b, a);
}

struct MenuMetrics {
    int width = 0;
    int height = 0;
    float pad = 0.f;
    float rowH = 0.f;
    float sepH = 0.f;
    std::vector<RECT> itemRects; // physical pixels per entry
};

MenuMetrics measureMenu(IDWriteFactory* write, const Look& look, UINT dpi, const std::vector<MenuEntry>& entries)
{
    MenuMetrics m;
    const float scale = static_cast<float>(dpi) / 96.f;
    m.pad = std::round(look.menuPadding * scale);
    m.rowH = std::round(30.f * scale);
    m.sepH = std::round(9.f * scale);

    const wchar_t* loc = look.lang == Lang::En ? L"en-us" : look.lang == Lang::ZhTw ? L"zh-tw" : L"zh-cn";
    ComPtr<IDWriteTextFormat> fmt;
    write->CreateTextFormat(look.fontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 12.5f * scale, loc, &fmt);

    float maxTextW = 140.f * scale;
    float maxShortW = 0.f;
    for (const MenuEntry& e : entries) {
        if (e.separator || !fmt)
            continue;
        ComPtr<IDWriteTextLayout> lay;
        if (SUCCEEDED(write->CreateTextLayout(e.text.c_str(), static_cast<UINT32>(e.text.size()), fmt.Get(), 600.f * scale, m.rowH, &lay))) {
            DWRITE_TEXT_METRICS tm {};
            if (SUCCEEDED(lay->GetMetrics(&tm)))
                maxTextW = std::max(maxTextW, tm.widthIncludingTrailingWhitespace);
        }
        if (!e.shortcut.empty()) {
            ComPtr<IDWriteTextLayout> slay;
            if (SUCCEEDED(write->CreateTextLayout(e.shortcut.c_str(), static_cast<UINT32>(e.shortcut.size()), fmt.Get(), 200.f * scale, m.rowH, &slay))) {
                DWRITE_TEXT_METRICS stm {};
                if (SUCCEEDED(slay->GetMetrics(&stm)))
                    maxShortW = std::max(maxShortW, stm.widthIncludingTrailingWhitespace);
            }
        }
    }

    const float checkCol = 24.f * scale;
    const float rightPad = 14.f * scale;
    const float shortGap = maxShortW > 0.f ? 18.f * scale : 0.f;
    const float totalW = std::clamp(m.pad * 2.f + checkCol + maxTextW + shortGap + maxShortW + rightPad, 180.f * scale, 340.f * scale);
    m.width = static_cast<int>(std::ceil(totalW));

    float y = m.pad;
    m.itemRects.reserve(entries.size());
    for (const MenuEntry& e : entries) {
        const float h = e.separator ? m.sepH : m.rowH;
        m.itemRects.push_back(RECT {
            static_cast<LONG>(std::lround(m.pad)),
            static_cast<LONG>(std::lround(y)),
            static_cast<LONG>(std::lround(totalW - m.pad)),
            static_cast<LONG>(std::lround(y + h)),
        });
        y += h;
    }
    m.height = static_cast<int>(std::ceil(y + m.pad));
    return m;
}

bool paintMenu(ID2D1Factory* d2d, IDWriteFactory* write, Surface& surface, const Look& look, UINT dpi,
    const std::vector<MenuEntry>& entries, const MenuMetrics& m, int hoverIndex)
{
    if (!surface.ensure(m.width, m.height))
        return false;

    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    ComPtr<ID2D1DCRenderTarget> rt;
    if (FAILED(d2d->CreateDCRenderTarget(&props, &rt)))
        return false;

    const RECT bindR {0, 0, m.width, m.height};
    if (FAILED(rt->BindDC(surface.dc, &bindR)))
        return false;

    const float scale = static_cast<float>(dpi) / 96.f;
    const float borderW = std::max(1.f, std::floor(scale));
    const float radius = look.rounded ? look.menuRadius * scale : 0.f;
    const float itemRadius = look.rounded ? look.menuItemRadius * scale : 0.f;

    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->Clear(D2D1::ColorF(0, 0.f));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(d2dColor(look.menuBackground | 0xFF000000u), &brush)))
        return false;

    // Menu background surface (opaque solid matching Win顺 nativeLook).
    const D2D1_RECT_F card = D2D1::RectF(0.f, 0.f, static_cast<float>(m.width), static_cast<float>(m.height));
    rt->FillRoundedRectangle(D2D1::RoundedRect(card, radius, radius), brush.Get());

    const wchar_t* loc = look.lang == Lang::En ? L"en-us" : look.lang == Lang::ZhTw ? L"zh-tw" : L"zh-cn";
    ComPtr<IDWriteTextFormat> fmtText;
    write->CreateTextFormat(look.fontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 12.5f * scale, loc, &fmtText);
    if (fmtText) {
        fmtText->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtText->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        ComPtr<IDWriteInlineObject> ellip;
        if (SUCCEEDED(write->CreateEllipsisTrimmingSign(fmtText.Get(), &ellip))) {
            DWRITE_TRIMMING tr {};
            tr.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            fmtText->SetTrimming(&tr, ellip.Get());
        }
    }

    ComPtr<IDWriteTextFormat> fmtShort;
    write->CreateTextFormat(look.fontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 11.f * scale, loc, &fmtShort);
    if (fmtShort) {
        fmtShort->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtShort->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtShort->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    const float checkCol = 24.f * scale;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const MenuEntry& e = entries[i];
        const RECT& ir = m.itemRects[i];
        if (e.separator) {
            const float y = std::floor((static_cast<float>(ir.top) + static_cast<float>(ir.bottom)) * 0.5f) + 0.5f;
            brush->SetColor(d2dColor(look.divider));
            rt->DrawLine(D2D1::Point2F(static_cast<float>(ir.left) + 6.f * scale, y),
                D2D1::Point2F(static_cast<float>(ir.right) - 6.f * scale, y), brush.Get(), borderW);
            continue;
        }

        const D2D1_RECT_F rowR = D2D1::RectF(static_cast<float>(ir.left), static_cast<float>(ir.top),
            static_cast<float>(ir.right), static_cast<float>(ir.bottom));
        if (static_cast<int>(i) == hoverIndex && e.enabled) {
            brush->SetColor(d2dColor(look.menuHover));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rowR, itemRadius, itemRadius), brush.Get());
        }

        // Crisp D2D checkmark for checked entries.
        if (e.checked) {
            brush->SetColor(d2dColor(e.enabled ? look.accent : look.faint));
            const float cx = rowR.left + checkCol * 0.52f;
            const float cy = (rowR.top + rowR.bottom) * 0.5f;
            const float sw = std::max(1.5f, 1.6f * scale);
            rt->DrawLine(D2D1::Point2F(cx - 4.2f * scale, cy + 0.2f * scale),
                D2D1::Point2F(cx - 1.2f * scale, cy + 3.2f * scale), brush.Get(), sw);
            rt->DrawLine(D2D1::Point2F(cx - 1.2f * scale, cy + 3.2f * scale),
                D2D1::Point2F(cx + 4.4f * scale, cy - 3.2f * scale), brush.Get(), sw);
        }

        const std::uint32_t textCol = !e.enabled ? look.faint : (e.danger ? look.danger : look.text);
        if (fmtText) {
            brush->SetColor(d2dColor(textCol));
            const float rightInset = e.shortcut.empty() ? 10.f * scale : 72.f * scale;
            const D2D1_RECT_F tr = D2D1::RectF(rowR.left + checkCol, rowR.top, rowR.right - rightInset, rowR.bottom);
            rt->DrawTextW(e.text.c_str(), static_cast<UINT32>(e.text.size()), fmtText.Get(), tr, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (!e.shortcut.empty() && fmtShort) {
            brush->SetColor(d2dColor(look.faint));
            const D2D1_RECT_F sr = D2D1::RectF(rowR.right - 74.f * scale, rowR.top, rowR.right - 10.f * scale, rowR.bottom);
            rt->DrawTextW(e.shortcut.c_str(), static_cast<UINT32>(e.shortcut.size()), fmtShort.Get(), sr, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // Crisp outer border.
    {
        brush->SetColor(d2dColor(look.menuEdge));
        const float h = borderW * 0.5f;
        const float inner = std::max(0.f, radius - h);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(h, h, card.right - h, card.bottom - h), inner, inner), brush.Get(), borderW);
    }

    return SUCCEEDED(rt->EndDraw());
}

struct MenuSession {
    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* write = nullptr;
    Look look;
    UINT dpi = 96;
    const std::vector<MenuEntry>* entries = nullptr;
    MenuMetrics metrics;
    Surface surface;
    HWND hwnd = nullptr;
    int hover = -1;
    int chosenId = 0;
    bool done = false;

    void redraw()
    {
        if (!hwnd || !paintMenu(d2d, write, surface, look, dpi, *entries, metrics, hover))
            return;
        RECT rc {};
        ::GetWindowRect(hwnd, &rc);
        POINT src {0, 0};
        POINT dst {rc.left, rc.top};
        SIZE sz {metrics.width, metrics.height};
        BLENDFUNCTION bf {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        ::UpdateLayeredWindow(hwnd, nullptr, &dst, &sz, surface.dc, &src, 0, &bf, ULW_ALPHA);
    }

    int hitAt(int x, int y) const
    {
        const POINT pt {x, y};
        for (std::size_t i = 0; i < entries->size(); ++i) {
            if (!(*entries)[i].separator && (*entries)[i].enabled && ::PtInRect(&metrics.itemRects[i], pt))
                return static_cast<int>(i);
        }
        return -1;
    }

    void moveSelection(int delta)
    {
        const int n = static_cast<int>(entries->size());
        if (n <= 0) return;
        int cur = hover;
        for (int step = 0; step < n; ++step) {
            cur = (cur + delta + n) % n;
            if (!(*entries)[static_cast<std::size_t>(cur)].separator && (*entries)[static_cast<std::size_t>(cur)].enabled) {
                hover = cur;
                redraw();
                return;
            }
        }
    }
};

LRESULT CALLBACK menuWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* s = reinterpret_cast<MenuSession*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (!s)
        return ::DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_MOUSEMOVE: {
        const int idx = s->hitAt(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (idx != s->hover) {
            s->hover = idx;
            s->redraw();
        }
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        const int idx = s->hitAt(x, y);
        if (idx >= 0) {
            s->chosenId = (*s->entries)[static_cast<std::size_t>(idx)].id;
            s->done = true;
        } else if (x < 0 || y < 0 || x >= s->metrics.width || y >= s->metrics.height) {
            s->done = true;
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        if (x < 0 || y < 0 || x >= s->metrics.width || y >= s->metrics.height)
            s->done = true;
        return 0;
    }
    case WM_KEYDOWN: {
        if (wp == VK_ESCAPE) {
            s->done = true;
            return 0;
        }
        if (wp == VK_DOWN) {
            s->moveSelection(1);
            return 0;
        }
        if (wp == VK_UP) {
            s->moveSelection(-1);
            return 0;
        }
        if (wp == VK_RETURN && s->hover >= 0 && s->hover < static_cast<int>(s->entries->size())) {
            s->chosenId = (*s->entries)[static_cast<std::size_t>(s->hover)].id;
            s->done = true;
            return 0;
        }
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE)
            s->done = true;
        return 0;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lp) != hwnd)
            s->done = true;
        return 0;
    default:
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

int showThemedMenu(HWND owner, POINT screenPt, const Look& look, const std::vector<MenuEntry>& entries)
{
    if (entries.empty())
        return 0;

    static const bool registered = [] {
        WNDCLASSEXW wc {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = menuWndProc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kMenuClass;
        return ::RegisterClassExW(&wc) != 0;
    }();
    (void)registered;

    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> write;
    if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()))
        || FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(write.GetAddressOf())))) {
        return 0;
    }

    const RECT probe {screenPt.x, screenPt.y, screenPt.x + 1, screenPt.y + 1};
    UINT dpi = 96;
    workAreaLogicalForRect(probe, &dpi);

    MenuSession session;
    session.d2d = d2d.Get();
    session.write = write.Get();
    session.look = look;
    session.dpi = dpi;
    session.entries = &entries;
    session.metrics = measureMenu(write.Get(), look, dpi, entries);

    // Clamp menu cleanly inside the monitor's physical work area (never clips off screen edge!).
    HMONITOR hMon = ::MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi {};
    mi.cbSize = sizeof(mi);
    RECT work {0, 0, 1920, 1040};
    if (hMon && ::GetMonitorInfoW(hMon, &mi))
        work = mi.rcWork;

    int x = screenPt.x;
    int y = screenPt.y;
    if (x + session.metrics.width > work.right - 6)
        x = std::max<int>(work.left + 6, screenPt.x - session.metrics.width);
    if (y + session.metrics.height > work.bottom - 6)
        y = std::max<int>(work.top + 6, work.bottom - 6 - session.metrics.height);

    session.hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kMenuClass, L"",
        WS_POPUP, x, y, session.metrics.width, session.metrics.height, owner, nullptr, ::GetModuleHandleW(nullptr), &session);
    if (!session.hwnd)
        return 0;

    session.redraw();
    ::ShowWindow(session.hwnd, SW_SHOW);
    ::SetForegroundWindow(session.hwnd);
    ::SetFocus(session.hwnd);
    ::SetCapture(session.hwnd);

    MSG msg {};
    while (!session.done && ::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_QUIT) {
            ::PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }

    if (::GetCapture() == session.hwnd)
        ::ReleaseCapture();
    ::DestroyWindow(session.hwnd);
    return session.chosenId;
}

bool renderThemedMenuPreview(Surface& surface, const Look& look, UINT dpi, const std::vector<MenuEntry>& entries, int hoverIndex)
{
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> write;
    if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()))
        || FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(write.GetAddressOf())))) {
        return false;
    }
    const MenuMetrics m = measureMenu(write.Get(), look, dpi, entries);
    return paintMenu(d2d.Get(), write.Get(), surface, look, dpi, entries, m, hoverIndex);
}

bool renderThemedTooltip(Surface& surface, const Look& look, UINT dpi, const std::wstring& title, const std::wstring& detail)
{
    if (title.empty())
        return false;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> write;
    if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()))
        || FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(write.GetAddressOf())))) {
        return false;
    }

    const float scale = static_cast<float>(dpi) / 96.f;
    const float padX = std::round(10.f * scale);
    const float padY = std::round(7.f * scale);
    const float gapY = detail.empty() ? 0.f : std::round(2.f * scale);
    const float maxContentW = 340.f * scale;
    const wchar_t* loc = look.lang == Lang::En ? L"en-us" : look.lang == Lang::ZhTw ? L"zh-tw" : L"zh-cn";

    ComPtr<IDWriteTextFormat> fmtTitle;
    ComPtr<IDWriteTextFormat> fmtDetail;
    write->CreateTextFormat(look.fontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 12.f * scale, loc, &fmtTitle);
    write->CreateTextFormat(look.fontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 10.5f * scale, loc, &fmtDetail);
    if (!fmtTitle)
        return false;
    fmtTitle->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    if (fmtDetail)
        fmtDetail->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    ComPtr<IDWriteTextLayout> titleLay;
    if (FAILED(write->CreateTextLayout(title.c_str(), static_cast<UINT32>(title.size()), fmtTitle.Get(), maxContentW, 96.f * scale, &titleLay)))
        return false;
    DWRITE_TEXT_METRICS tm {};
    titleLay->GetMetrics(&tm);
    const float titleW = std::min(maxContentW, std::ceil(tm.widthIncludingTrailingWhitespace));
    const float titleH = std::min(56.f * scale, std::ceil(tm.height));

    float detailW = 0.f;
    float detailH = 0.f;
    ComPtr<IDWriteTextLayout> detailLay;
    if (!detail.empty() && fmtDetail
        && SUCCEEDED(write->CreateTextLayout(detail.c_str(), static_cast<UINT32>(detail.size()), fmtDetail.Get(), maxContentW, 30.f * scale, &detailLay))) {
        DWRITE_TEXT_METRICS dm {};
        detailLay->GetMetrics(&dm);
        detailW = std::min(maxContentW, std::ceil(dm.widthIncludingTrailingWhitespace));
        detailH = std::ceil(dm.height);
    }

    const int w = static_cast<int>(std::ceil(std::max(titleW, detailW) + padX * 2.f));
    const int h = static_cast<int>(std::ceil(titleH + gapY + detailH + padY * 2.f));
    if (w <= 0 || h <= 0 || !surface.ensure(w, h))
        return false;

    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    ComPtr<ID2D1DCRenderTarget> rt;
    if (FAILED(d2d->CreateDCRenderTarget(&props, &rt)))
        return false;
    const RECT bindR {0, 0, w, h};
    if (FAILED(rt->BindDC(surface.dc, &bindR)))
        return false;

    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(d2dColor(look.menuBackground | 0xFF000000u), &brush)))
        return false;

    const float borderW = std::max(1.f, std::floor(scale));
    const float radius = look.rounded ? std::min(8.f, look.menuRadius) * scale : 0.f;
    const D2D1_RECT_F card = D2D1::RectF(0.f, 0.f, static_cast<float>(w), static_cast<float>(h));

    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->Clear(D2D1::ColorF(0, 0.f));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    rt->FillRoundedRectangle(D2D1::RoundedRect(card, radius, radius), brush.Get());

    brush->SetColor(d2dColor(look.text));
    rt->DrawTextLayout(D2D1::Point2F(padX, padY), titleLay.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

    if (detailLay) {
        brush->SetColor(d2dColor(look.subtext));
        rt->DrawTextLayout(D2D1::Point2F(padX, padY + titleH + gapY), detailLay.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    brush->SetColor(d2dColor(look.menuEdge));
    const float half = borderW * 0.5f;
    const float inner = std::max(0.f, radius - half);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(half, half, card.right - half, card.bottom - half), inner, inner), brush.Get(), borderW);

    return SUCCEEDED(rt->EndDraw());
}

void HoverTooltip::show(POINT anchorScreen, const Look& look, const std::wstring& title, const std::wstring& detail)
{
    hide();
    if (title.empty())
        return;

    static const bool registered = [] {
        WNDCLASSEXW wc {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ::DefWindowProcW;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = kTooltipClass;
        return ::RegisterClassExW(&wc) != 0;
    }();
    (void)registered;

    const RECT probe {anchorScreen.x, anchorScreen.y, anchorScreen.x + 1, anchorScreen.y + 1};
    UINT dpi = 96;
    workAreaLogicalForRect(probe, &dpi);

    Surface surf;
    if (!renderThemedTooltip(surf, look, dpi, title, detail))
        return;

    HMONITOR hMon = ::MonitorFromPoint(anchorScreen, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi {};
    mi.cbSize = sizeof(mi);
    RECT work {0, 0, 1920, 1040};
    if (hMon && ::GetMonitorInfoW(hMon, &mi))
        work = mi.rcWork;

    const int gap = static_cast<int>(std::lround(10.0 * dpi / 96.0));
    int x = anchorScreen.x;
    int y = anchorScreen.y + gap;
    if (x + surf.width > work.right - 8)
        x = std::max<int>(work.left + 8, work.right - 8 - surf.width);
    if (y + surf.height > work.bottom - 8)
        y = std::max<int>(work.top + 8, anchorScreen.y - surf.height - gap);

    m_hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        kTooltipClass, L"", WS_POPUP, x, y, surf.width, surf.height, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!m_hwnd)
        return;

    POINT src {0, 0};
    POINT dst {x, y};
    SIZE sz {surf.width, surf.height};
    BLENDFUNCTION bf {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    ::UpdateLayeredWindow(m_hwnd, nullptr, &dst, &sz, surf.dc, &src, 0, &bf, ULW_ALPHA);
    ::ShowWindow(m_hwnd, SW_SHOWNA);
}

void HoverTooltip::hide()
{
    if (m_hwnd && ::IsWindow(m_hwnd))
        ::DestroyWindow(m_hwnd);
    m_hwnd = nullptr;
}

} // namespace deskbox
