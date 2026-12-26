#include "BoxRenderer.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace deskbox {
namespace {

template <class T>
void safeRelease(T*& p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

D2D1_COLOR_F toD2D(std::uint32_t argb, float alphaMul = 1.f) noexcept
{
    const float a = std::clamp(static_cast<float>((argb >> 24) & 0xFFu) / 255.f * alphaMul, 0.f, 1.f);
    const float r = static_cast<float>((argb >> 16) & 0xFFu) / 255.f;
    const float g = static_cast<float>((argb >> 8) & 0xFFu) / 255.f;
    const float b = static_cast<float>(argb & 0xFFu) / 255.f;
    return D2D1::ColorF(r, g, b, a);
}

int pxOf(float dp, float scale) noexcept
{
    return static_cast<int>(std::lround(dp * scale));
}

RECT makeRect(float l, float t, float r, float b) noexcept
{
    return RECT {static_cast<LONG>(std::lround(l)), static_cast<LONG>(std::lround(t)),
        static_cast<LONG>(std::lround(r)), static_cast<LONG>(std::lround(b))};
}

void fillRound(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const D2D1_RECT_F& r, float radius, D2D1_COLOR_F color)
{
    if (!brush) return;
    brush->SetColor(color);
    rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush);
}

void strokeRound(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const D2D1_RECT_F& r, float radius, float width, D2D1_COLOR_F color)
{
    if (!brush) return;
    brush->SetColor(color);
    const float h = width * 0.5f;
    const float inner = std::max(0.f, radius - h);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left + h, r.top + h, r.right - h, r.bottom - h), inner, inner), brush, width);
}

// Letterbox-centered destination rectangle preserving `srcW x srcH` aspect ratio inside `bounds`.
D2D1_RECT_F fitAspectRect(const D2D1_RECT_F& bounds, int srcW, int srcH) noexcept
{
    if (srcW <= 0 || srcH <= 0)
        return bounds;
    const float bw = bounds.right - bounds.left;
    const float bh = bounds.bottom - bounds.top;
    if (bw <= 0.f || bh <= 0.f)
        return bounds;
    const float scale = std::min(bw / static_cast<float>(srcW), bh / static_cast<float>(srcH));
    const float dw = static_cast<float>(srcW) * scale;
    const float dh = static_cast<float>(srcH) * scale;
    const float x = bounds.left + (bw - dw) * 0.5f;
    const float y = bounds.top + (bh - dh) * 0.5f;
    return D2D1::RectF(x, y, x + dw, y + dh);
}

void drawLine(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x1, float y1, float x2, float y2, float width, D2D1_COLOR_F color)
{
    if (!brush) return;
    brush->SetColor(color);
    rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush, width);
}

// Simple crisp vector glyphs drawn with D2D geometry (independent of Windows icon fonts).
void drawChevron(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float size, bool down, float strokeW, D2D1_COLOR_F color)
{
    if (!brush) return;
    brush->SetColor(color);
    const float dx = size * 0.5f;
    const float dy = size * 0.28f;
    if (down) {
        rt->DrawLine(D2D1::Point2F(cx - dx, cy - dy), D2D1::Point2F(cx, cy + dy), brush, strokeW);
        rt->DrawLine(D2D1::Point2F(cx, cy + dy), D2D1::Point2F(cx + dx, cy - dy), brush, strokeW);
    } else {
        rt->DrawLine(D2D1::Point2F(cx - dx, cy + dy), D2D1::Point2F(cx, cy - dy), brush, strokeW);
        rt->DrawLine(D2D1::Point2F(cx, cy - dy), D2D1::Point2F(cx + dx, cy + dy), brush, strokeW);
    }
}

void drawBackArrow(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float size, float strokeW, D2D1_COLOR_F color)
{
    if (!brush) return;
    brush->SetColor(color);
    const float r = size * 0.45f;
    rt->DrawLine(D2D1::Point2F(cx + r, cy), D2D1::Point2F(cx - r, cy), brush, strokeW);
    rt->DrawLine(D2D1::Point2F(cx - r, cy), D2D1::Point2F(cx - r * 0.1f, cy - r * 0.85f), brush, strokeW);
    rt->DrawLine(D2D1::Point2F(cx - r, cy), D2D1::Point2F(cx - r * 0.1f, cy + r * 0.85f), brush, strokeW);
}

void drawEyeGlyph(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float size, bool slashed, float strokeW, D2D1_COLOR_F color)
{
    if (!brush) return;
    brush->SetColor(color);
    const float rx = size * 0.56f;
    const float ry = size * 0.34f;
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), brush, strokeW);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), size * 0.16f, size * 0.16f), brush);
    if (slashed) {
        rt->DrawLine(D2D1::Point2F(cx - rx * 0.9f, cy + ry * 1.15f), D2D1::Point2F(cx + rx * 0.9f, cy - ry * 1.15f), brush, strokeW * 1.1f);
    }
}

void drawViewGlyph(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float size, bool listMode, float strokeW, D2D1_COLOR_F color)
{
    if (!brush) return;
    brush->SetColor(color);
    const float h = size * 0.46f;
    if (listMode) {
        for (int i = -1; i <= 1; ++i) {
            const float y = cy + i * (size * 0.30f);
            rt->DrawLine(D2D1::Point2F(cx - h, y), D2D1::Point2F(cx + h, y), brush, strokeW);
        }
    } else {
        const float cell = size * 0.36f;
        const float gap = size * 0.16f;
        const float left = cx - cell - gap * 0.5f;
        const float top = cy - cell - gap * 0.5f;
        for (int r = 0; r < 2; ++r) {
            for (int c = 0; c < 2; ++c) {
                const float x = left + c * (cell + gap);
                const float y = top + r * (cell + gap);
                rt->DrawRectangle(D2D1::RectF(x, y, x + cell, y + cell), brush, strokeW);
            }
        }
    }
}

void drawDotsGlyph(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float size, D2D1_COLOR_F color)
{
    if (!brush) return;
    brush->SetColor(color);
    const float r = std::max(1.1f, size * 0.11f);
    const float step = size * 0.36f;
    for (int i = -1; i <= 1; ++i)
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + i * step, cy), r, r), brush);
}

void drawLockGlyph(ID2D1Factory* factory, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float size, float strokeW, D2D1_COLOR_F color)
{
    if (!brush) return;
    brush->SetColor(color);
    const float bw = size * 0.76f;
    const float bh = size * 0.54f;
    const float bodyTop = cy;
    const D2D1_RECT_F body = D2D1::RectF(cx - bw * 0.5f, bodyTop, cx + bw * 0.5f, bodyTop + bh);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(body, size * 0.14f, size * 0.14f), brush, strokeW);

    // Clean U-shaped shackle sitting strictly above the lock body.
    const float sr = bw * 0.28f;
    const float archTopY = bodyTop - sr * 1.15f;
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (factory && SUCCEEDED(factory->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
        sink->BeginFigure(D2D1::Point2F(cx - sr, bodyTop), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(D2D1::Point2F(cx - sr, archTopY + sr * 0.55f));
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + sr, archTopY + sr * 0.55f),
            D2D1::SizeF(sr, sr), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->AddLine(D2D1::Point2F(cx + sr, bodyTop));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        rt->DrawGeometry(path.Get(), brush, strokeW);
    }

    // Crisp keyhole dot + stem inside the lock body.
    const float keyY = bodyTop + bh * 0.42f;
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, keyY), size * 0.085f, size * 0.085f), brush);
    rt->DrawLine(D2D1::Point2F(cx, keyY), D2D1::Point2F(cx, keyY + bh * 0.28f), brush, strokeW);
}

std::wstring extensionBadge(const FileEntry& e)
{
    if (e.isFolder)
        return L"DIR";
    if (e.ext.empty())
        return L"FILE";
    std::wstring up = e.ext.substr(0, 4);
    ::CharUpperBuffW(up.data(), static_cast<DWORD>(up.size()));
    return up;
}

std::uint32_t extensionColor(const FileEntry& e, const Look& look) noexcept
{
    if (e.isFolder)
        return 0xFFE6A23C;
    if (e.ext == L"pdf")
        return 0xFFD9483B;
    if (e.ext == L"doc" || e.ext == L"docx" || e.ext == L"wps")
        return 0xFF2B6CB0;
    if (e.ext == L"xls" || e.ext == L"xlsx" || e.ext == L"csv")
        return 0xFF2F855A;
    if (e.ext == L"ppt" || e.ext == L"pptx")
        return 0xFFD96B27;
    if (e.ext == L"png" || e.ext == L"jpg" || e.ext == L"jpeg" || e.ext == L"webp" || e.ext == L"gif")
        return 0xFF805AD5;
    if (e.ext == L"zip" || e.ext == L"7z" || e.ext == L"rar")
        return 0xFFB7791F;
    return look.accentFill;
}

} // namespace

// ---- Surface ------------------------------------------------------------------

void Surface::reset()
{
    if (dc) {
        ::SelectObject(dc, old);
        ::DeleteDC(dc);
        dc = nullptr;
    }
    if (bitmap) {
        ::DeleteObject(bitmap);
        bitmap = nullptr;
    }
    bits = nullptr;
    width = height = 0;
}

bool Surface::ensure(int w, int h)
{
    if (w <= 0 || h <= 0)
        return false;
    if (dc && w == width && h == height)
        return true;
    reset();
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h; // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    dc = ::CreateCompatibleDC(nullptr);
    bitmap = dc ? ::CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bitmap || !bits) {
        reset();
        return false;
    }
    old = ::SelectObject(dc, bitmap);
    width = w;
    height = h;
    return true;
}

// ---- BoxRenderer --------------------------------------------------------------

BoxRenderer::~BoxRenderer()
{
    clearTargetResources();
    for (auto& [k, fmt] : m_formats)
        fmt->Release();
    m_formats.clear();
    safeRelease(m_write);
    safeRelease(m_d2d);
}

void BoxRenderer::clearTargetResources()
{
    for (auto& [id, pair] : m_bitmaps)
        safeRelease(pair.first);
    m_bitmaps.clear();
    m_bitmapLru.clear();
    safeRelease(m_brush);
    safeRelease(m_target);
}

void BoxRenderer::trimIdle()
{
    clearTargetResources();
}

bool BoxRenderer::init()
{
    if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &m_d2d)))
        return false;
    if (FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&m_write))))
        return false;
    return makeTarget();
}

bool BoxRenderer::makeTarget()
{
    clearTargetResources();
    // Software DC render target: zero GPU device overhead, zero idle wake-ups,
    // fast readback for UpdateLayeredWindow (check_repo: small-canvases-hold-no-graphics-device).
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    if (FAILED(m_d2d->CreateDCRenderTarget(&props, &m_target)) || !m_target)
        return false;
    return SUCCEEDED(m_target->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &m_brush));
}

ID2D1SolidColorBrush* BoxRenderer::solidBrush(D2D1_COLOR_F color)
{
    if (!m_brush && m_target)
        m_target->CreateSolidColorBrush(color, &m_brush);
    if (m_brush)
        m_brush->SetColor(color);
    return m_brush;
}

ID2D1Bitmap* BoxRenderer::cachedBitmap(const IconBitmap& bmp)
{
    if (!m_target || !bmp.valid())
        return nullptr;
    if (bmp.id != 0) {
        if (auto it = m_bitmaps.find(bmp.id); it != m_bitmaps.end()) {
            m_bitmapLru.splice(m_bitmapLru.begin(), m_bitmapLru, it->second.second);
            return it->second.first;
        }
    }
    ID2D1Bitmap* d2dBmp = nullptr;
    const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(m_target->CreateBitmap(D2D1::SizeU(bmp.width, bmp.height), bmp.pixels.data(), bmp.width * 4, &bp, &d2dBmp)) || !d2dBmp)
        return nullptr;
    if (bmp.id != 0) {
        while (m_bitmapLru.size() >= kMaxBitmapCache) {
            const std::uint64_t victim = m_bitmapLru.back();
            m_bitmapLru.pop_back();
            if (auto vit = m_bitmaps.find(victim); vit != m_bitmaps.end()) {
                safeRelease(vit->second.first);
                m_bitmaps.erase(vit);
            }
        }
        m_bitmapLru.push_front(bmp.id);
        m_bitmaps.emplace(bmp.id, std::make_pair(d2dBmp, m_bitmapLru.begin()));
    }
    return d2dBmp;
}

IDWriteTextFormat* BoxRenderer::textFormat(const std::wstring& family, DWRITE_FONT_WEIGHT weight, float px, Lang lang,
    DWRITE_TEXT_ALIGNMENT align, DWRITE_WORD_WRAPPING wrap)
{
    const auto key = std::make_tuple(family, static_cast<int>(weight), static_cast<int>(std::lround(px * 4.f)),
        static_cast<int>(lang), static_cast<int>(align), static_cast<int>(wrap));
    if (auto it = m_formats.find(key); it != m_formats.end())
        return it->second;

    IDWriteTextFormat* fmt = nullptr;
    const wchar_t* loc = lang == Lang::En ? L"en-us" : lang == Lang::ZhTw ? L"zh-tw" : L"zh-cn";
    if (FAILED(m_write->CreateTextFormat(family.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, loc, &fmt)))
        return nullptr;
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(wrap);

    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(m_write->CreateEllipsisTrimmingSign(fmt, &ellipsis))) {
        DWRITE_TRIMMING trimming {};
        trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        fmt->SetTrimming(&trimming, ellipsis.Get());
    }
    m_formats.emplace(key, fmt);
    return fmt;
}

void BoxRenderer::drawFallbackIcon(ID2D1RenderTarget* rt, const D2D1_RECT_F& iconRect, const FileEntry& entry, const Look& look, float scale)
{
    const float w = iconRect.right - iconRect.left;
    const float h = iconRect.bottom - iconRect.top;
    const float rad = look.rounded ? std::max(3.f * scale, w * 0.16f) : 0.f;
    const std::uint32_t col = extensionColor(entry, look);

    if (entry.isFolder) {
        // Crisp folder silhouette.
        const D2D1_RECT_F tabR = D2D1::RectF(iconRect.left + w * 0.06f, iconRect.top + h * 0.14f,
            iconRect.left + w * 0.48f, iconRect.top + h * 0.36f);
        fillRound(rt, m_brush, tabR, rad * 0.6f, toD2D(col, 0.85f));
        const D2D1_RECT_F bodyR = D2D1::RectF(iconRect.left + w * 0.06f, iconRect.top + h * 0.24f,
            iconRect.right - w * 0.06f, iconRect.bottom - h * 0.10f);
        fillRound(rt, m_brush, bodyR, rad, toD2D(col, 0.96f));
        return;
    }

    // Document card: clean color accent bar for small list icons, crisp extension badge for grid tiles.
    const D2D1_RECT_F pageR = D2D1::RectF(iconRect.left + w * 0.14f, iconRect.top + h * 0.06f,
        iconRect.right - w * 0.14f, iconRect.bottom - h * 0.06f);
    fillRound(rt, m_brush, pageR, rad * 0.7f, toD2D(look.dark ? 0xFF34343C : 0xFFFFFFFF, 0.96f));
    strokeRound(rt, m_brush, pageR, rad * 0.7f, std::max(1.f, scale), toD2D(look.edge));

    if (h < 28.f * scale) {
        // Small list icon: crisp top color stripe + subtle text lines (no clipped micro-text).
        const D2D1_RECT_F stripeR = D2D1::RectF(pageR.left + 2.f * scale, pageR.top + 2.f * scale,
            pageR.right - 2.f * scale, pageR.top + std::max(4.f * scale, h * 0.26f));
        fillRound(rt, m_brush, stripeR, std::max(1.f, rad * 0.3f), toD2D(col));
        const float lineX1 = pageR.left + 3.f * scale;
        const float lineX2 = pageR.right - 3.f * scale;
        const float lineY1 = stripeR.bottom + 3.f * scale;
        const float lineY2 = lineY1 + 3.f * scale;
        drawLine(rt, m_brush, lineX1, lineY1, lineX2, lineY1, std::max(1.f, scale), toD2D(look.faint, 0.55f));
        if (lineY2 < pageR.bottom - 2.f * scale)
            drawLine(rt, m_brush, lineX1, lineY2, lineX1 + (lineX2 - lineX1) * 0.68f, lineY2, std::max(1.f, scale), toD2D(look.faint, 0.45f));
        return;
    }

    const D2D1_RECT_F badgeR = D2D1::RectF(pageR.left + 2.f * scale, pageR.bottom - h * 0.36f,
        pageR.right - 2.f * scale, pageR.bottom - 3.f * scale);
    fillRound(rt, m_brush, badgeR, rad * 0.45f, toD2D(col));

    const std::wstring badge = extensionBadge(entry);
    if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, std::max(7.5f, h * 0.21f), look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
        if (auto* brush = solidBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f)))
            rt->DrawTextW(badge.c_str(), static_cast<UINT32>(badge.size()), fmt, badgeR, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

bool BoxRenderer::render(Surface& surface, const Look& look, UINT dpi, RenderState& state, std::vector<HitZone>& hits)
{
    hits.clear();
    if (!m_d2d || !m_write)
        return false;
    if (!m_target && !makeTarget())
        return false;

    const float scale = static_cast<float>(dpi) / 96.f;
    const float W = static_cast<float>(surface.width);
    const float H = static_cast<float>(surface.height);
    const float borderW = std::max(1.f, std::floor(scale));
    const float radius = look.rounded ? look.cardRadius * scale : 0.f;

    const RECT bindRect {0, 0, surface.width, surface.height};
    if (FAILED(m_target->BindDC(surface.dc, &bindRect)))
        return false;

    m_target->BeginDraw();
    m_target->SetTransform(D2D1::Matrix3x2F::Identity());
    m_target->Clear(D2D1::ColorF(0, 0.f));
    m_target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    m_target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Outer card surface: solid in Privacy mode (zero bleed-through), nearly solid
    // in Peek mode for crisp legibility over active windows, and user opacity on desktop.
    const bool privacyActive = state.globalPrivacy || state.box.privacy;
    const float userAlpha = static_cast<float>(std::clamp(look.boxOpacityPct, 40, 100)) / 100.f;
    const float bgAlpha = privacyActive ? 1.0f : (state.peekActive ? 0.985f : userAlpha);
    const D2D1_RECT_F cardR = D2D1::RectF(0.f, 0.f, W, H);
    fillRound(m_target, m_brush, cardR, radius, toD2D(look.background, bgAlpha));

    // Optional subtle top accent wash if custom box accent or Peek active.
    const std::uint32_t customAccent = argbOf(state.box.accentHex);
    const std::uint32_t activeAccent = customAccent != 0 ? customAccent : look.accent;

    // Slim screen-edge capsule mode (tucked against top / left / right edge; expands on hover).
    if (state.capsuleMode) {
        const bool horizontal = W >= H;
        const float capRad = look.rounded ? std::min(W, H) * 0.42f : 0.f;
        const D2D1_RECT_F capR = D2D1::RectF(0.f, 0.f, W, H);
        fillRound(m_target, m_brush, capR, capRad, toD2D(look.background, 0.90f));
        strokeRound(m_target, m_brush, capR, capRad, borderW, toD2D(activeAccent, 0.72f));

        // Accent handle bar inside capsule.
        if (horizontal) {
            const float barW = std::min(36.f * scale, W * 0.28f);
            const float barH = 2.5f * scale;
            const D2D1_RECT_F barR = D2D1::RectF((W - barW) * 0.5f, H - barH - 2.5f * scale, (W + barW) * 0.5f, H - 2.5f * scale);
            fillRound(m_target, m_brush, barR, barH * 0.5f, toD2D(activeAccent, 0.92f));
            const Tab* t = state.box.currentTab();
            const std::wstring title = t ? winshun::wide(t->title) : std::wstring(trW(look.lang, L"\u76d2\u5b50", L"Box"));
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.8f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
                if (auto* tb = solidBrush(toD2D(look.text)))
                    m_target->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt,
                        D2D1::RectF(10.f * scale, 2.f * scale, W - 10.f * scale, H - 6.5f * scale), tb, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        } else {
            // Vertical capsule tucked on left/right screen edge: accent bar + crisp vertical dot handle.
            const bool onRight = state.box.dockEdge != "left";
            const float barW = 3.5f * scale;
            const float barH = std::min(44.f * scale, H * 0.38f);
            const float barX = onRight ? 4.f * scale : (W - 4.f * scale - barW);
            const float barY = (H - barH) * 0.5f;
            fillRound(m_target, m_brush, D2D1::RectF(barX, barY, barX + barW, barY + barH), barW * 0.5f, toD2D(activeAccent, 0.95f));
            const float cx = onRight ? (W * 0.62f) : (W * 0.38f);
            const float r = std::max(1.3f, 1.4f * scale);
            if (auto* db = solidBrush(toD2D(look.subtext, 0.85f))) {
                for (int i = -1; i <= 1; ++i)
                    m_target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, H * 0.5f + i * 7.f * scale), r, r), db);
            }
        }

        const HRESULT endHr = m_target->EndDraw();
        if (endHr == D2DERR_RECREATE_TARGET) {
            clearTargetResources();
            return false;
        }
        return SUCCEEDED(endHr);
    }

    // Header bar: zero-allocation axis-aligned clip over rounded card rect (avoids ID2D1Layer mask pass).
    const float headerH = static_cast<float>(pxOf(static_cast<float>(kCollapsedHeight), scale));
    {
        const float clipBottom = std::min(H - borderW, headerH);
        m_target->PushAxisAlignedClip(D2D1::RectF(0.f, 0.f, W, clipBottom), D2D1_ANTIALIAS_MODE_ALIASED);
        const std::uint32_t hdrColor = customAccent != 0 ? blendOver(withAlpha(customAccent, 36), look.headerBg) : look.headerBg;
        fillRound(m_target, m_brush, cardR, radius, toD2D(hdrColor, std::min(1.f, bgAlpha + 0.05f)));
        m_target->PopAxisAlignedClip();
    }

    // Header action buttons (right to left): Menu, Collapse, View (wide boxes), Privacy.
    const bool narrowHeader = W < 255.f * scale;
    const float btnSize = static_cast<float>(pxOf(narrowHeader ? 21.f : 24.f, scale));
    const float btnGap = static_cast<float>(pxOf(narrowHeader ? 2.f : 3.f, scale));
    const float padX = static_cast<float>(pxOf(narrowHeader ? 8.f : 10.f, scale));
    const float btnY = std::floor((headerH - btnSize) * 0.5f);
    float rightEdge = W - padX;

    const Tab* activeTab = state.box.currentTab();
    const bool isNote = activeTab && activeTab->kind == BoxKind::Note;
    const bool isPrivacyNow = state.globalPrivacy || state.box.privacy;
    const bool isListView = activeTab
        ? (activeTab->viewMode == ViewMode::List || (activeTab->viewMode == ViewMode::Inherit && state.defaultListView))
        : state.defaultListView;

    auto placeBtn = [&](HitKind kind) -> D2D1_RECT_F {
        const D2D1_RECT_F r = D2D1::RectF(rightEdge - btnSize, btnY, rightEdge, btnY + btnSize);
        rightEdge -= (btnSize + btnGap);
        hits.push_back(HitZone {kind, makeRect(r.left, r.top, r.right, r.bottom), -1});
        if (state.hoverButton == kind)
            fillRound(m_target, m_brush, r, look.smallRadius * scale, toD2D(look.hover));
        return r;
    };

    const bool showViewBtn = !isNote && !state.box.collapsed && !narrowHeader;
    const D2D1_RECT_F menuBtn = placeBtn(HitKind::MenuButton);
    const D2D1_RECT_F colBtn = placeBtn(HitKind::CollapseButton);
    const D2D1_RECT_F viewBtn = showViewBtn ? placeBtn(HitKind::ViewButton) : D2D1_RECT_F {};
    const D2D1_RECT_F privBtn = placeBtn(HitKind::PrivacyButton);

    const float glyphSize = (narrowHeader ? 10.f : 11.f) * scale;
    const float glyphStroke = std::max(1.25f, 1.35f * scale);
    drawDotsGlyph(m_target, m_brush, (menuBtn.left + menuBtn.right) * 0.5f, (menuBtn.top + menuBtn.bottom) * 0.5f, glyphSize, toD2D(look.subtext));
    drawChevron(m_target, m_brush, (colBtn.left + colBtn.right) * 0.5f, (colBtn.top + colBtn.bottom) * 0.5f, glyphSize, state.box.collapsed, glyphStroke, toD2D(look.subtext));
    if (showViewBtn)
        drawViewGlyph(m_target, m_brush, (viewBtn.left + viewBtn.right) * 0.5f, (viewBtn.top + viewBtn.bottom) * 0.5f, glyphSize, !isListView, glyphStroke, toD2D(look.subtext));
    drawEyeGlyph(m_target, m_brush, (privBtn.left + privBtn.right) * 0.5f, (privBtn.top + privBtn.bottom) * 0.5f, glyphSize, isPrivacyNow, glyphStroke,
        toD2D(isPrivacyNow ? activeAccent : look.subtext));

    // Left side of header: optional subfolder back button + tab strip / title.
    float leftEdge = padX;
    if (!state.currentSubfolder.empty() && !state.box.collapsed) {
        const D2D1_RECT_F backR = D2D1::RectF(leftEdge, btnY, leftEdge + btnSize, btnY + btnSize);
        hits.push_back(HitZone {HitKind::BackButton, makeRect(backR.left, backR.top, backR.right, backR.bottom), -1});
        if (state.hoverButton == HitKind::BackButton)
            fillRound(m_target, m_brush, backR, look.smallRadius * scale, toD2D(look.hover));
        drawBackArrow(m_target, m_brush, (backR.left + backR.right) * 0.5f, (backR.top + backR.bottom) * 0.5f, glyphSize, glyphStroke, toD2D(look.text));
        leftEdge += btnSize + 4.f * scale;
    }

    const float tabAvailW = std::max(24.f * scale, rightEdge - leftEdge - 4.f * scale);
    const std::size_t tabCount = state.box.tabs.size();
    if (tabCount <= 1) {
        // Single-tab clean title + subtle item count badge.
        std::wstring title = activeTab ? winshun::wide(activeTab->title) : std::wstring(trW(look.lang, L"\u76d2\u5b50", L"Box"));
        if (!state.currentSubfolder.empty())
            title += L" / " + state.currentSubfolder;
        const D2D1_RECT_F titleR = D2D1::RectF(leftEdge, 0.f, leftEdge + tabAvailW, headerH);
        if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.5f * scale, look.lang)) {
            if (auto* textBrush = solidBrush(toD2D(look.text)))
                m_target->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt, titleR, textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else {
        // Multi-tab strip with DirectWrite-measured exact tab widths and active indicator pill.
        const float tabGap = 4.f * scale;
        const float maxTabW = std::max(44.f * scale, (tabAvailW - tabGap * static_cast<float>(tabCount - 1)) / static_cast<float>(tabCount));
        auto* fmtActive = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto* fmtNormal = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 11.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER);
        float tx = leftEdge;
        for (std::size_t i = 0; i < tabCount; ++i) {
            const bool isActive = static_cast<int>(i) == state.box.activeTab;
            const std::wstring tTitle = winshun::wide(state.box.tabs[i].title);
            IDWriteTextFormat* fmt = isActive ? fmtActive : fmtNormal;
            float measuredW = static_cast<float>(tTitle.size()) * 9.5f * scale;
            if (fmt && m_write) {
                ComPtr<IDWriteTextLayout> lay;
                if (SUCCEEDED(m_write->CreateTextLayout(tTitle.c_str(), static_cast<UINT32>(tTitle.size()), fmt, 400.f * scale, btnSize, &lay))) {
                    DWRITE_TEXT_METRICS tm {};
                    if (SUCCEEDED(lay->GetMetrics(&tm)))
                        measuredW = std::ceil(tm.widthIncludingTrailingWhitespace);
                }
            }
            const float tabW = std::min(maxTabW, std::max(44.f * scale, measuredW + 16.f * scale));
            if (tx + 30.f * scale > leftEdge + tabAvailW)
                break;
            const float clampedW = std::min(tabW, leftEdge + tabAvailW - tx);
            const D2D1_RECT_F tabR = D2D1::RectF(tx, btnY, tx + clampedW, btnY + btnSize);
            hits.push_back(HitZone {HitKind::Tab, makeRect(tabR.left, tabR.top, tabR.right, tabR.bottom), static_cast<int>(i)});
            if (isActive) {
                fillRound(m_target, m_brush, tabR, look.smallRadius * scale, toD2D(look.layer, 0.92f));
                // Subtle accent bottom indicator.
                const float indW = std::max(12.f * scale, clampedW * 0.42f);
                const float indX = (tabR.left + tabR.right - indW) * 0.5f;
                fillRound(m_target, m_brush, D2D1::RectF(indX, tabR.bottom - 2.f * scale, indX + indW, tabR.bottom), scale, toD2D(activeAccent));
            } else if (state.hoverTab == static_cast<int>(i)) {
                fillRound(m_target, m_brush, tabR, look.smallRadius * scale, toD2D(look.hover));
            }
            if (fmt) {
                if (auto* textBrush = solidBrush(toD2D(isActive ? look.text : look.subtext))) {
                    const D2D1_RECT_F trRect = D2D1::RectF(tabR.left + 5.f * scale, tabR.top, tabR.right - 5.f * scale, tabR.bottom);
                    m_target->DrawTextW(tTitle.c_str(), static_cast<UINT32>(tTitle.size()), fmt, trRect, textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
            tx += clampedW + tabGap;
        }
    }

    // Header drag hit-zone (behind buttons & tabs, checked after them).
    hits.push_back(HitZone {HitKind::HeaderDrag, makeRect(0.f, 0.f, W, headerH), -1});

    // Body area when expanded.
    state.maxScrollY = 0;
    if (!state.box.collapsed && H > headerH + 6.f * scale) {
        drawLine(m_target, m_brush, borderW, headerH, W - borderW, headerH, borderW, toD2D(look.divider));

        float bodyTop = headerH + 6.f * scale;
        const float bodyPad = 8.f * scale;
        const float bodyLeft = bodyPad;
        const float bodyRight = W - bodyPad;
        const float bodyBottom = H - bodyPad;

        // Inline Pinyin filter bar when user typed a filter query.
        if (!state.filterQuery.empty() && !isPrivacyNow) {
            const float barH = 26.f * scale;
            const D2D1_RECT_F barR = D2D1::RectF(bodyLeft, bodyTop, bodyRight, bodyTop + barH);
            fillRound(m_target, m_brush, barR, look.controlRadius * scale, toD2D(look.layer, 0.92f));
            strokeRound(m_target, m_brush, barR, look.controlRadius * scale, borderW, toD2D(activeAccent, 0.85f));
            const std::wstring filterLabel = std::wstring(trW(look.lang, L"\u7b5b\u9009: ", L"Filter: ")) + state.filterQuery;
            const float clearW = 22.f * scale;
            const D2D1_RECT_F clearR = D2D1::RectF(barR.right - clearW - 2.f * scale, barR.top + 2.f * scale, barR.right - 2.f * scale, barR.bottom - 2.f * scale);
            hits.push_back(HitZone {HitKind::FilterClear, makeRect(clearR.left, clearR.top, clearR.right, clearR.bottom), -1});
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 11.5f * scale, look.lang)) {
                if (auto* textBrush = solidBrush(toD2D(look.text))) {
                    const D2D1_RECT_F txtR = D2D1::RectF(barR.left + 8.f * scale, barR.top, clearR.left - 4.f * scale, barR.bottom);
                    m_target->DrawTextW(filterLabel.c_str(), static_cast<UINT32>(filterLabel.size()), fmt, txtR, textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
                if (auto* subBrush = solidBrush(toD2D(look.subtext)))
                    m_target->DrawTextW(L"\u00d7", 1, fmt, clearR, subBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            bodyTop += barH + 6.f * scale;
        }

        const D2D1_RECT_F contentClip = D2D1::RectF(bodyLeft, bodyTop, bodyRight, std::max(bodyTop + 1.f, bodyBottom));
        m_target->PushAxisAlignedClip(contentClip, D2D1_ANTIALIAS_MODE_ALIASED);

        if (isPrivacyNow) {
            // Privacy Shield overlay: masks all filenames & thumbnails cleanly.
            const float cx = (contentClip.left + contentClip.right) * 0.5f;
            const float cy = (contentClip.top + contentClip.bottom) * 0.5f - 8.f * scale;
            drawLockGlyph(m_d2d, m_target, m_brush, cx, cy - 12.f * scale, 24.f * scale, 1.8f * scale, toD2D(activeAccent, 0.9f));
            const std::wstring msg = trW(look.lang, L"\u9690\u79c1\u906e\u853d\u5df2\u5f00\u542f", L"Privacy Shield Active");
            const std::wstring sub = trW(look.lang, L"\u70b9\u51fb\u53f3\u4e0a\u89d2\u56fe\u6807\u6216\u6309\u5feb\u6377\u952e\u6062\u590d", L"Click eye icon or press hotkey to reveal");
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
                if (auto* b = solidBrush(toD2D(look.text)))
                    m_target->DrawTextW(msg.c_str(), static_cast<UINT32>(msg.size()), fmt,
                        D2D1::RectF(contentClip.left + 8.f * scale, cy + 12.f * scale, contentClip.right - 8.f * scale, cy + 32.f * scale), b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 10.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_WRAP)) {
                if (auto* b = solidBrush(toD2D(look.subtext)))
                    m_target->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), fmt,
                        D2D1::RectF(contentClip.left + 8.f * scale, cy + 32.f * scale, contentClip.right - 8.f * scale, cy + 64.f * scale), b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        } else if (isNote) {
            // Note view: clean local text/markdown pad.
            hits.push_back(HitZone {HitKind::NoteBody, makeRect(contentClip.left, contentClip.top, contentClip.right, contentClip.bottom), -1});
            const std::wstring displayNote = state.noteText.empty()
                ? std::wstring(trW(look.lang, L"\u53cc\u51fb\u6b64\u5904\u6216\u70b9\u53f3\u4e0a\u89d2\u83dc\u5355\u7f16\u8f91\u968f\u624b\u8bb0\u2026\n\uff08\u7eaf\u672c\u5730 Markdown \u6587\u4ef6\uff09",
                      L"Double-click here to edit Quick Note\u2026\n(Saved as a plain local Markdown file)"))
                : state.noteText;
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 12.f * scale, look.lang,
                    DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP)) {
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                if (auto* b = solidBrush(toD2D(state.noteText.empty() ? look.faint : look.text))) {
                    const D2D1_RECT_F padR = D2D1::RectF(contentClip.left + 6.f * scale, contentClip.top + 4.f * scale,
                        contentClip.right - 6.f * scale, contentClip.bottom - 4.f * scale);
                    m_target->DrawTextW(displayNote.c_str(), static_cast<UINT32>(displayNote.size()), fmt, padR, b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        } else if (state.visibleItems.empty()) {
            const std::wstring emptyMsg = !state.statusNotice.empty()
                ? state.statusNotice
                : (!state.filterQuery.empty() ? std::wstring(trW(look.lang, L"\u6ca1\u6709\u5339\u914d\u7684\u6587\u4ef6", L"No matching files"))
                                              : std::wstring(trW(look.lang, L"\u6682\u65e0\u6587\u4ef6\uff0c\u53ef\u76f4\u63a5\u62d6\u5165\u6587\u4ef6", L"Empty \u2014 drop files here")));
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 12.f * scale, look.lang,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_WRAP)) {
                if (auto* b = solidBrush(toD2D(look.faint)))
                    m_target->DrawTextW(emptyMsg.c_str(), static_cast<UINT32>(emptyMsg.size()), fmt, contentClip, b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        } else if (isListView) {
            // Compact list view: icon + display name + right-aligned date/size.
            const float rowH = static_cast<float>(pxOf(30.f, scale));
            const float rowGap = 2.f * scale;
            const float totalH = static_cast<float>(state.visibleItems.size()) * (rowH + rowGap);
            const float viewH = contentClip.bottom - contentClip.top;
            state.maxScrollY = std::max(0, static_cast<int>(std::ceil(totalH - viewH)));
            const int scrollY = std::clamp(state.scrollY, 0, state.maxScrollY);

            const float iconSz = static_cast<float>(pxOf(18.f, scale));
            const int iconPx = static_cast<int>(iconSz);
            const float metaW = (contentClip.right - contentClip.left > 240.f * scale) ? 74.f * scale : 0.f;
            auto* nameFmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 12.f * scale, look.lang);
            auto* metaFmt = metaW > 0.f ? textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 10.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_TRAILING) : nullptr;

            const std::size_t firstVis = static_cast<std::size_t>(std::max(0, static_cast<int>(std::floor(static_cast<float>(scrollY) / (rowH + rowGap)))));
            for (std::size_t i = firstVis; i < state.visibleItems.size(); ++i) {
                const float y = contentClip.top + static_cast<float>(i) * (rowH + rowGap) - static_cast<float>(scrollY);
                if (y > contentClip.bottom)
                    break;
                if (y + rowH < contentClip.top)
                    continue;
                const FileEntry& entry = state.visibleItems[i];
                const D2D1_RECT_F rowR = D2D1::RectF(contentClip.left, y, contentClip.right - 4.f * scale, y + rowH);
                hits.push_back(HitZone {HitKind::Item, makeRect(rowR.left, std::max(contentClip.top, rowR.top), rowR.right, std::min(contentClip.bottom, rowR.bottom)), static_cast<int>(i)});

                if (static_cast<int>(i) == state.selectedIndex)
                    fillRound(m_target, m_brush, rowR, look.smallRadius * scale, toD2D(activeAccent, 0.22f));
                else if (static_cast<int>(i) == state.hoverIndex)
                    fillRound(m_target, m_brush, rowR, look.smallRadius * scale, toD2D(look.hover));

                const float ix = rowR.left + 6.f * scale;
                const float iy = rowR.top + (rowH - iconSz) * 0.5f;
                const D2D1_RECT_F iconR = D2D1::RectF(ix, iy, ix + iconSz, iy + iconSz);
                std::shared_ptr<const IconBitmap> bmp = state.iconProvider ? state.iconProvider(entry, iconPx) : nullptr;
                if (bmp && bmp->valid()) {
                    if (ID2D1Bitmap* d2dBmp = cachedBitmap(*bmp)) {
                        m_target->DrawBitmap(d2dBmp, fitAspectRect(iconR, bmp->width, bmp->height), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        if (bmp->id == 0)
                            d2dBmp->Release();
                    }
                } else {
                    drawFallbackIcon(m_target, iconR, entry, look, scale);
                }

                const std::wstring label = entry.displayName(state.showExtensions);
                const D2D1_RECT_F nameR = D2D1::RectF(iconR.right + 7.f * scale, rowR.top, rowR.right - metaW - 6.f * scale, rowR.bottom);
                if (nameFmt) {
                    if (auto* tb = solidBrush(toD2D(look.text)))
                        m_target->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), nameFmt, nameR, tb, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }

                if (metaFmt) {
                    const std::wstring meta = entry.modifiedSec > 0
                        ? formatModifiedTime(entry.modifiedSec, state.nowSec, look.lang != Lang::En)
                        : (entry.isFolder ? std::wstring() : formatFileSize(entry.sizeBytes));
                    if (!meta.empty()) {
                        const D2D1_RECT_F metaR = D2D1::RectF(rowR.right - metaW - 4.f * scale, rowR.top, rowR.right - 6.f * scale, rowR.bottom);
                        if (auto* sb = solidBrush(toD2D(look.faint)))
                            m_target->DrawTextW(meta.c_str(), static_cast<UINT32>(meta.size()), metaFmt, metaR, sb, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                }
            }
        } else {
            // Crisp icon grid view: adaptive columns, 34dp icon + 2-line ellipsized label.
            const float availW = contentClip.right - contentClip.left - 4.f * scale;
            const float minTileW = 72.f * scale;
            const int cols = std::max(2, static_cast<int>(std::floor(availW / minTileW)));
            const float gapX = 4.f * scale;
            const float gapY = 6.f * scale;
            const float tileW = std::floor((availW - gapX * static_cast<float>(cols - 1)) / static_cast<float>(cols));
            const float tileH = static_cast<float>(pxOf(76.f, scale));
            const int rows = static_cast<int>((state.visibleItems.size() + static_cast<std::size_t>(cols) - 1) / static_cast<std::size_t>(cols));
            const float totalH = static_cast<float>(rows) * (tileH + gapY);
            const float viewH = contentClip.bottom - contentClip.top;
            state.maxScrollY = std::max(0, static_cast<int>(std::ceil(totalH - viewH)));
            const int scrollY = std::clamp(state.scrollY, 0, state.maxScrollY);

            const float iconSz = static_cast<float>(pxOf(34.f, scale));
            const int iconPx = static_cast<int>(iconSz);
            auto* labelFmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 10.8f * scale, look.lang,
                DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_WRAP);
            if (labelFmt)
                labelFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

            const int firstRow = std::max(0, static_cast<int>(std::floor(static_cast<float>(scrollY) / (tileH + gapY))));
            const std::size_t firstVis = static_cast<std::size_t>(firstRow) * static_cast<std::size_t>(cols);
            for (std::size_t i = firstVis; i < state.visibleItems.size(); ++i) {
                const int r = static_cast<int>(i) / cols;
                const int c = static_cast<int>(i) % cols;
                const float x = contentClip.left + static_cast<float>(c) * (tileW + gapX);
                const float y = contentClip.top + static_cast<float>(r) * (tileH + gapY) - static_cast<float>(scrollY);
                if (y > contentClip.bottom)
                    break;
                if (y + tileH < contentClip.top)
                    continue;
                const FileEntry& entry = state.visibleItems[i];
                const D2D1_RECT_F tileR = D2D1::RectF(x, y, x + tileW, y + tileH);
                hits.push_back(HitZone {HitKind::Item, makeRect(tileR.left, std::max(contentClip.top, tileR.top), tileR.right, std::min(contentClip.bottom, tileR.bottom)), static_cast<int>(i)});

                if (static_cast<int>(i) == state.selectedIndex)
                    fillRound(m_target, m_brush, tileR, look.controlRadius * scale, toD2D(activeAccent, 0.22f));
                else if (static_cast<int>(i) == state.hoverIndex)
                    fillRound(m_target, m_brush, tileR, look.controlRadius * scale, toD2D(look.hover));

                const float ix = std::floor(tileR.left + (tileW - iconSz) * 0.5f);
                const float iy = std::floor(tileR.top + 6.f * scale);
                const D2D1_RECT_F iconR = D2D1::RectF(ix, iy, ix + iconSz, iy + iconSz);
                std::shared_ptr<const IconBitmap> bmp = state.iconProvider ? state.iconProvider(entry, iconPx) : nullptr;
                if (bmp && bmp->valid()) {
                    if (ID2D1Bitmap* d2dBmp = cachedBitmap(*bmp)) {
                        m_target->DrawBitmap(d2dBmp, fitAspectRect(iconR, bmp->width, bmp->height), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        if (bmp->id == 0)
                            d2dBmp->Release();
                    }
                } else {
                    drawFallbackIcon(m_target, iconR, entry, look, scale);
                }

                const std::wstring label = entry.displayName(state.showExtensions);
                const D2D1_RECT_F labelR = D2D1::RectF(tileR.left + 3.f * scale, iconR.bottom + 4.f * scale, tileR.right - 3.f * scale, tileR.bottom - 3.f * scale);
                if (labelFmt) {
                    if (auto* tb = solidBrush(toD2D(look.text)))
                        m_target->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), labelFmt, labelR, tb, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        }

        // Subtle scrollbar thumb when scrollable.
        if (state.maxScrollY > 0 && !isPrivacyNow) {
            const float viewH = contentClip.bottom - contentClip.top;
            const float trackH = viewH - 4.f * scale;
            const float totalH = viewH + static_cast<float>(state.maxScrollY);
            const float thumbH = std::max(22.f * scale, trackH * (viewH / totalH));
            const float ratio = static_cast<float>(std::clamp(state.scrollY, 0, state.maxScrollY)) / static_cast<float>(state.maxScrollY);
            const float thumbY = contentClip.top + 2.f * scale + (trackH - thumbH) * ratio;
            const float thumbW = 3.f * scale;
            fillRound(m_target, m_brush, D2D1::RectF(W - 5.f * scale, thumbY, W - 5.f * scale + thumbW, thumbY + thumbH),
                thumbW * 0.5f, toD2D(look.faint, 0.55f));
        }

        m_target->PopAxisAlignedClip();
    }

    // Drag-drop highlight overlay when dragging files OR another box's tab onto this box.
    if (state.tabDropTarget) {
        strokeRound(m_target, m_brush, cardR, radius, 2.f * scale, toD2D(activeAccent));
        const float pillH = 26.f * scale;
        const float pillW = std::min(W - 24.f * scale, 180.f * scale);
        const D2D1_RECT_F pillR = D2D1::RectF((W - pillW) * 0.5f, H - pillH - 12.f * scale, (W + pillW) * 0.5f, H - 12.f * scale);
        fillRound(m_target, m_brush, pillR, look.controlRadius * scale, toD2D(look.accentFill, 0.95f));
        const std::wstring tip = trW(look.lang, L"\u677e\u5f00\u4ee5\u5408\u5e76\u6b64\u6807\u7b7e\u9875", L"Drop to merge tab here");
        if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
            if (auto* ab = solidBrush(toD2D(look.accentText)))
                m_target->DrawTextW(tip.c_str(), static_cast<UINT32>(tip.size()), fmt, pillR, ab, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else if (state.dropActive) {
        strokeRound(m_target, m_brush, cardR, radius, 2.f * scale, toD2D(activeAccent));
        const float pillH = 26.f * scale;
        const float pillW = std::min(W - 24.f * scale, 180.f * scale);
        const D2D1_RECT_F pillR = D2D1::RectF((W - pillW) * 0.5f, H - pillH - 12.f * scale, (W + pillW) * 0.5f, H - 12.f * scale);
        fillRound(m_target, m_brush, pillR, look.controlRadius * scale, toD2D(look.accentFill, 0.94f));
        const std::wstring tip = state.dropCopyMode
            ? trW(look.lang, L"\u677e\u5f00\u4ee5\u590d\u5236\u5230\u6b64\u76d2\u5b50", L"Drop to copy here")
            : trW(look.lang, L"\u677e\u5f00\u4ee5\u79fb\u52a8\u5230\u6b64\u76d2\u5b50", L"Drop to move here");
        if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
            if (auto* ab = solidBrush(toD2D(look.accentText)))
                m_target->DrawTextW(tip.c_str(), static_cast<UINT32>(tip.size()), fmt, pillR, ab, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else {
        // Outer card border (accent ring in Peek or live magnetic snap for instant clarity).
        const bool highlightEdge = state.peekActive || state.snapActive;
        strokeRound(m_target, m_brush, cardR, radius, highlightEdge ? std::max(1.5f, 1.5f * scale) : borderW,
            toD2D(highlightEdge ? activeAccent : look.edge, highlightEdge ? 0.92f : 0.85f));
    }

    // Resize hit zones along outer edges (when unlocked & expanded).
    if (!state.box.locked) {
        const float grip = 6.f * scale;
        const float corner = 12.f * scale;
        if (!state.box.collapsed) {
            hits.push_back(HitZone {HitKind::ResizeBottomRight, makeRect(W - corner, H - corner, W, H), -1});
            hits.push_back(HitZone {HitKind::ResizeBottomLeft, makeRect(0.f, H - corner, corner, H), -1});
            hits.push_back(HitZone {HitKind::ResizeBottom, makeRect(corner, H - grip, W - corner, H), -1});
        }
        hits.push_back(HitZone {HitKind::ResizeRight, makeRect(W - grip, headerH, W, H - corner), -1});
        hits.push_back(HitZone {HitKind::ResizeLeft, makeRect(0.f, headerH, grip, H - corner), -1});
    }

    const HRESULT endHr = m_target->EndDraw();
    if (endHr == D2DERR_RECREATE_TARGET) {
        clearTargetResources();
        return false;
    }
    return SUCCEEDED(endHr);
}

HitZone BoxRenderer::hitTest(const std::vector<HitZone>& hits, int px, int py)
{
    const POINT pt {px, py};
    // Resize grips take priority on outer edges, then buttons/tabs/items, then HeaderDrag.
    auto findFirst = [&](auto pred) -> std::optional<HitZone> {
        for (const HitZone& z : hits) {
            if (pred(z.kind) && ::PtInRect(&z.rect, pt))
                return z;
        }
        return std::nullopt;
    };
    if (auto z = findFirst([](HitKind k) {
            return k == HitKind::ResizeBottomRight || k == HitKind::ResizeBottomLeft
                || k == HitKind::ResizeBottom || k == HitKind::ResizeRight || k == HitKind::ResizeLeft;
        }))
        return *z;
    if (auto z = findFirst([](HitKind k) { return k != HitKind::HeaderDrag && k != HitKind::None; }))
        return *z;
    if (auto z = findFirst([](HitKind k) { return k == HitKind::HeaderDrag; }))
        return *z;
    return HitZone {};
}

bool BoxRenderer::saveSurfacePng(const Surface& surface, const std::filesystem::path& pngPath)
{
    if (!surface.bits || surface.width <= 0 || surface.height <= 0)
        return false;
    std::error_code ec;
    if (pngPath.has_parent_path())
        std::filesystem::create_directories(pngPath.parent_path(), ec);

    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> factory;
        if (SUCCEEDED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
            ComPtr<IWICStream> stream;
            ComPtr<IWICBitmapEncoder> encoder;
            ComPtr<IWICBitmapFrameEncode> frame;
            if (SUCCEEDED(factory->CreateStream(&stream))
                && SUCCEEDED(stream->InitializeFromFilename(pngPath.c_str(), GENERIC_WRITE))
                && SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
                && SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))
                && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr))
                && SUCCEEDED(frame->Initialize(nullptr))
                && SUCCEEDED(frame->SetSize(static_cast<UINT>(surface.width), static_cast<UINT>(surface.height)))) {
                WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
                if (SUCCEEDED(frame->SetPixelFormat(&fmt))
                    && SUCCEEDED(frame->WritePixels(static_cast<UINT>(surface.height),
                        static_cast<UINT>(surface.width * 4),
                        static_cast<UINT>(surface.width * surface.height * 4),
                        static_cast<BYTE*>(surface.bits)))
                    && SUCCEEDED(frame->Commit())
                    && SUCCEEDED(encoder->Commit())) {
                    ok = true;
                }
            }
        }
    }
    if (SUCCEEDED(com))
        ::CoUninitialize();
    return ok;
}

} // namespace deskbox
