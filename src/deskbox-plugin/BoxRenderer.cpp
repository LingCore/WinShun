#include "BoxRenderer.h"

#include <uxtheme.h>
#include <vssym32.h>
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

// The Desktop visual style supplies the actual translucent hot/selection pixels.
bool drawDesktopHighlight(ID2D1RenderTarget* target, UINT dpi, int width, int height, bool selected)
{
    Surface background;
    if (!background.ensure(width, height))
        return false;
    HTHEME theme = ::OpenThemeDataForDpi(nullptr, L"Desktop::ListView", dpi);
    if (!theme)
        return false;
    const RECT rect {0, 0, width, height};
    const HRESULT hr = ::DrawThemeBackground(theme, background.dc, LVP_LISTITEM,
        selected ? LISS_SELECTED : LISS_HOT, &rect, nullptr);
    ::CloseThemeData(theme);
    if (FAILED(hr))
        return false;
    ::GdiFlush();
    const auto* pixels = static_cast<const std::uint32_t*>(background.bits);
    if (!(pixels[width * (height / 2) + width / 2] >> 24))
        return false;
    const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap> image;
    if (FAILED(target->CreateBitmap(D2D1::SizeU(width, height), pixels, width * 4, &props, &image)))
        return false;
    target->DrawBitmap(image.Get());
    return true;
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
    m_tabWidths.clear();
    m_phosphor.reset();
    safeRelease(m_write);
    safeRelease(m_d2d);
}

void BoxRenderer::clearTargetResources()
{
    for (auto& [id, pair] : m_bitmaps)
        safeRelease(pair.first);
    m_bitmaps.clear();
    m_bitmapLru.clear();
    safeRelease(m_backdropBitmap);
    m_backdropId = 0;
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
#ifdef WINSHUN_DESKBOX_PHOSPHOR_FONT
    m_phosphor.init(m_write, winshun::fsPath(WINSHUN_DESKBOX_PHOSPHOR_FONT));
#else
    m_phosphor.init(m_write);
#endif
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

ID2D1Bitmap* BoxRenderer::cachedBackdropBitmap(const BlurredBackdrop& backdrop)
{
    if (!m_target || !backdrop.valid())
        return nullptr;
    if (m_backdropBitmap && m_backdropId == backdrop.id)
        return m_backdropBitmap;
    safeRelease(m_backdropBitmap);
    m_backdropId = 0;
    const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(m_target->CreateBitmap(D2D1::SizeU(backdrop.width, backdrop.height),
            backdrop.pixels.data(), backdrop.width * 4, &bp, &m_backdropBitmap)) || !m_backdropBitmap) {
        return nullptr;
    }
    m_backdropId = backdrop.id;
    return m_backdropBitmap;
}

float BoxRenderer::measureTabWidth(const std::wstring& title, bool active, const Look& look, float scale, IDWriteTextFormat* fmt)
{
    const auto key = std::make_tuple(title, active, static_cast<int>(std::lround(scale * 100.f)), look.fontFamily);
    if (auto it = m_tabWidths.find(key); it != m_tabWidths.end())
        return it->second;
    float w = static_cast<float>(title.size()) * 9.5f * scale;
    if (fmt && m_write) {
        ComPtr<IDWriteTextLayout> lay;
        if (SUCCEEDED(m_write->CreateTextLayout(title.c_str(), static_cast<UINT32>(title.size()), fmt, 400.f * scale, 48.f * scale, &lay))) {
            DWRITE_TEXT_METRICS tm {};
            if (SUCCEEDED(lay->GetMetrics(&tm)))
                w = std::ceil(tm.widthIncludingTrailingWhitespace);
        }
    }
    if (m_tabWidths.size() > 128)
        m_tabWidths.clear();
    m_tabWidths.emplace(key, w);
    return w;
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
    UiFontCollection& uiFonts = sharedUiFonts(m_write);
    const std::wstring resolvedFamily = uiFonts.resolveFamily(family);
    if (FAILED(m_write->CreateTextFormat(resolvedFamily.c_str(), uiFonts.collection(), weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, loc, &fmt)))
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

void BoxRenderer::drawFallbackIcon(ID2D1RenderTarget* rt, const D2D1_RECT_F& iconRect, const FileEntry& entry, const Look& look)
{
    const float w = iconRect.right - iconRect.left;
    const float h = iconRect.bottom - iconRect.top;
    const float cx = (iconRect.left + iconRect.right) * 0.5f;
    const float cy = (iconRect.top + iconRect.bottom) * 0.5f;
    const std::uint32_t col = extensionColor(entry, look);
    const float em = std::min(w, h);
    // Official Phosphor Regular Folder/File glyphs (zero text badges or hand-drawn shapes).
    m_phosphor.draw(rt, m_brush, entry.isFolder ? PhIcon::Folder : PhIcon::File, cx, cy, em, toD2D(col, 0.92f));
}

std::shared_ptr<const IconBitmap> BoxRenderer::drawFileIcon(const RenderState& state, const FileEntry& entry, const Look& look, const D2D1_RECT_F& rect, int size)
{
    const auto bmp = state.iconProvider ? state.iconProvider(entry, size) : nullptr;
    if (bmp && bmp->valid()) {
        if (auto* bitmap = cachedBitmap(*bmp)) {
            m_target->DrawBitmap(bitmap, fitAspectRect(rect, bmp->width, bmp->height), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (bmp->id == 0)
                bitmap->Release();
            return bmp;
        }
    }
    drawFallbackIcon(m_target, rect, entry, look);
    return {};
}

FileDragImage BoxRenderer::dragImage(Surface& surface, const Look& look, const RenderState& state, const HitZone& hit, POINT press)
{
    if (state.globalPrivacy || state.box.privacy || hit.kind != HitKind::Item
        || hit.index < 0 || hit.index >= static_cast<int>(state.visibleItems.size()))
        return {};
    const int side = hit.icon.right - hit.icon.left;
    if (side <= 0 || !m_d2d || (!m_target && !makeTarget()) || !surface.ensure(side, side))
        return {};
    const RECT bounds {0, 0, side, side};
    if (FAILED(m_target->BindDC(surface.dc, &bounds)))
        return {};
    m_target->BeginDraw();
    m_target->SetTransform(D2D1::Matrix3x2F::Identity());
    m_target->Clear(D2D1::ColorF(0, 0.f));
    const float size = static_cast<float>(side);
    drawFileIcon(state, state.visibleItems[hit.index], look, D2D1::RectF(0, 0, size, size), side);
    const HRESULT hr = m_target->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET)
        clearTargetResources();
    if (FAILED(hr))
        return {};

    // A press on the caption has no corresponding pixel in the drag image.
    const POINT hotspot = ::PtInRect(&hit.icon, press)
        ? POINT {press.x - hit.icon.left, press.y - hit.icon.top}
        : POINT {side / 2, side / 2};
    return {side, hotspot, {static_cast<const std::uint32_t*>(surface.bits), static_cast<std::size_t>(side) * side}};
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

    // Keep the previous frame alive while the worker publishes icons for other boxes.
    auto previousIcons = std::move(state.displayedIcons);
    state.displayedIcons.clear();
    state.displayedIcons.reserve(previousIcons.size());
    m_target->BeginDraw();
    m_target->SetTransform(D2D1::Matrix3x2F::Identity());
    m_target->Clear(D2D1::ColorF(0, 0.f));
    m_target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    m_target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Outer card surface: solid in Privacy mode (zero bleed-through), nearly solid
    // in Peek mode for crisp legibility over active windows, and frosted wallpaper
    // blur + user tint opacity (0..100%) on the desktop layer.
    const bool privacyActive = state.globalPrivacy || state.box.privacy;
    const float userAlpha = static_cast<float>(std::clamp(look.boxOpacityPct, 0, 100)) / 100.f;
    const float bgAlpha = privacyActive ? 1.0f : (state.peekActive ? 0.985f : userAlpha);
    const D2D1_RECT_F cardR = D2D1::RectF(0.f, 0.f, W, H);

    auto gridFont = [&] {
        auto* labelFmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 10.8f * scale, look.lang,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_WRAP);
        if (labelFmt) {
            labelFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            // Keep 2-line grid labels compact with Alibaba PuHuiTi 3.0 (whose default winAscent+winDescent is ~1.5x).
            labelFmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 13.5f * scale, 10.8f * scale);
        }
        return labelFmt;
    };
    auto drawIcon = [&](const D2D1_RECT_F& tileR, const FileEntry& entry, int iconPx, int top) {
        const float iconSz = static_cast<float>(iconPx);
        const float ix = std::floor(tileR.left + (tileR.right - tileR.left - iconSz) * 0.5f);
        const float iy = tileR.top + static_cast<float>(top);
        const D2D1_RECT_F iconR = D2D1::RectF(ix, iy, ix + iconSz, iy + iconSz);
        state.displayedIcons.push_back(drawFileIcon(state, entry, look, iconR, iconPx));
        hits.back().icon = makeRect(iconR.left, iconR.top, iconR.right, iconR.bottom);
        return iconR;
    };
    auto drawGridItem = [&](const D2D1_RECT_F& tileR, const FileEntry& entry, IDWriteTextFormat* labelFmt) {
        const auto iconR = drawIcon(tileR, entry, pxOf(34.f, scale), pxOf(6.f, scale));
        const std::wstring label = entry.displayName(state.showExtensions);
        const D2D1_RECT_F labelR = D2D1::RectF(tileR.left + 3.f * scale, iconR.bottom + 4.f * scale, tileR.right - 3.f * scale, tileR.bottom - 3.f * scale);
        if (labelFmt) {
            if (auto* tb = solidBrush(toD2D(look.text)))
                m_target->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), labelFmt, labelR, tb, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    };

    if (state.desktopIcon) {
        if (!privacyActive && !state.visibleItems.empty()) {
            const auto& entry = state.visibleItems.front();
            const auto& m = state.desktopMetrics;
            const auto label = entry.displayName(state.showExtensions && entry.ext != L"lnk");
            const float pad = static_cast<float>(m.padding);
            const float captionTop = static_cast<float>(m.iconPx + 2 * m.padding);
            const float line = static_cast<float>(m.linePx);
            auto* fmt = textFormat(m.font.lfFaceName, static_cast<DWRITE_FONT_WEIGHT>(m.font.lfWeight),
                static_cast<float>(m.fontPx), look.lang, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_CHARACTER);
            ComPtr<IDWriteTextLayout> caption;
            DWRITE_TEXT_METRICS text {};
            if (fmt && SUCCEEDED(m_write->CreateTextLayout(label.c_str(), static_cast<UINT32>(label.size()), fmt,
                    std::max(1.f, W - 2 * pad), 2 * line, &caption))) {
                caption->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                caption->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, line, static_cast<float>(m.fontPx));
                caption->GetMetrics(&text);
            }

            // A short caption occupies one line. Leave the unused grid area transparent to clicks.
            const int bottom = std::min(surface.height, static_cast<int>(std::ceil(captionTop + std::max(line, text.height) + pad)));
            const auto hit = D2D1::RectF(0, 0, W, static_cast<float>(bottom));
            m_target->FillRectangle(hit, solidBrush(D2D1::ColorF(0, 1.f / 255.f)));
            const bool selected = !state.selection.paths.empty();
            if ((selected || state.hoverIndex == 0) && !drawDesktopHighlight(m_target, dpi, surface.width, bottom, selected))
                fillRound(m_target, m_brush, hit, pad, toD2D(look.accent, selected ? 0.30f : 0.16f));
            hits.push_back({HitKind::Item, RECT {0, 0, surface.width, bottom}, 0});
            drawIcon(hit, entry, m.iconPx, m.padding);
            if (caption) {
                const float offset = std::max(1.f, std::floor(scale));
                auto* shadow = solidBrush(D2D1::ColorF(0, 0.62f));
                for (float dx : {-offset, 0.f, offset})
                    m_target->DrawTextLayout({pad + dx, captionTop + offset}, caption.Get(), shadow, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                m_target->DrawTextLayout({pad, captionTop}, caption.Get(), solidBrush(D2D1::ColorF(0xffffff)),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
        const HRESULT hr = m_target->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET)
            clearTargetResources();
        return SUCCEEDED(hr);
    }

    auto drawFrostedBackdrop = [&](const D2D1_RECT_F& targetRect, float targetRadius) {
        if (privacyActive || state.peekActive || look.boxBlurPct <= 0 || !state.backdrop || !state.backdrop->valid())
            return false;
        ID2D1Bitmap* bgBmp = cachedBackdropBitmap(*state.backdrop);
        if (!bgBmp)
            return false;
        float srcL = 0.f, srcT = 0.f, srcR = 1.f, srcB = 1.f;
        mapScreenRectToBackdrop(*state.backdrop, state.windowScreenRect, srcL, srcT, srcR, srcB);
        const float srcW = std::max(1.f, srcR - srcL);
        const float srcH = std::max(1.f, srcB - srcT);
        const float dstW = std::max(1.f, targetRect.right - targetRect.left);
        const float dstH = std::max(1.f, targetRect.bottom - targetRect.top);

        ComPtr<ID2D1BitmapBrush> bmpBrush;
        const D2D1_BITMAP_BRUSH_PROPERTIES bbp = D2D1::BitmapBrushProperties(
            D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (FAILED(m_target->CreateBitmapBrush(bgBmp, &bbp, nullptr, &bmpBrush)) || !bmpBrush)
            return false;
        const D2D1::Matrix3x2F xform = D2D1::Matrix3x2F::Translation(-srcL, -srcT)
            * D2D1::Matrix3x2F::Scale(dstW / srcW, dstH / srcH)
            * D2D1::Matrix3x2F::Translation(targetRect.left, targetRect.top);
        bmpBrush->SetTransform(xform);
        m_target->FillRoundedRectangle(D2D1::RoundedRect(targetRect, targetRadius, targetRadius), bmpBrush.Get());
        return true;
    };

    const bool hasFrostedBlur = !state.capsuleMode && drawFrostedBackdrop(cardR, radius);
    if (bgAlpha > 0.001f || !hasFrostedBlur)
        fillRound(m_target, m_brush, cardR, radius, toD2D(look.background, bgAlpha));
    if (hasFrostedBlur) {
        // Subtle frosted glass top specular sheen matching Fluent/Acrylic depth.
        strokeRound(m_target, m_brush,
            D2D1::RectF(borderW, borderW, W - borderW, H - borderW),
            std::max(0.f, radius - borderW), borderW,
            D2D1::ColorF(1.f, 1.f, 1.f, look.dark ? 0.08f : 0.28f));
    }

    // Optional subtle top accent wash if custom box accent or Peek active.
    const std::uint32_t customAccent = argbOf(state.box.accentHex);
    const std::uint32_t activeAccent = customAccent != 0 ? customAccent : look.accent;

    // Slim screen-edge capsule mode (tucked against top / left / right edge; expands on hover).
    if (state.capsuleMode) {
        const bool horizontal = W >= H;
        const float capRad = look.rounded ? std::min(W, H) * 0.42f : 0.f;
        const D2D1_RECT_F capR = D2D1::RectF(0.f, 0.f, W, H);
        const bool capBlur = drawFrostedBackdrop(capR, capRad);
        fillRound(m_target, m_brush, capR, capRad, toD2D(look.background, capBlur ? std::max(0.45f, userAlpha) : 0.90f));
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
            // Vertical capsule tucked on left/right screen edge: accent bar + Phosphor grip icon.
            const bool onRight = state.box.dockEdge != "left";
            const float barW = 3.5f * scale;
            const float barH = std::min(44.f * scale, H * 0.38f);
            const float barX = onRight ? 4.f * scale : (W - 4.f * scale - barW);
            const float barY = (H - barH) * 0.5f;
            fillRound(m_target, m_brush, D2D1::RectF(barX, barY, barX + barW, barY + barH), barW * 0.5f, toD2D(activeAccent, 0.95f));
            const float cx = onRight ? (W * 0.62f) : (W * 0.38f);
            m_phosphor.draw(m_target, m_brush, PhIcon::DotsSixVertical, cx, H * 0.5f, 16.f * scale, toD2D(look.subtext, 0.88f));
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
        const float hdrAlpha = bgAlpha > 0.001f ? std::min(1.f, bgAlpha + 0.06f) : (hasFrostedBlur ? 0.14f : 0.22f);
        fillRound(m_target, m_brush, cardR, radius, toD2D(hdrColor, hdrAlpha));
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
    const bool showSearchBtn = !isNote && !state.box.collapsed && W >= 290.f * scale;
    const D2D1_RECT_F menuBtn = placeBtn(HitKind::MenuButton);
    const D2D1_RECT_F colBtn = placeBtn(HitKind::CollapseButton);
    const D2D1_RECT_F viewBtn = showViewBtn ? placeBtn(HitKind::ViewButton) : D2D1_RECT_F {};
    const D2D1_RECT_F privBtn = placeBtn(HitKind::PrivacyButton);
    const D2D1_RECT_F searchBtn = showSearchBtn ? placeBtn(HitKind::SearchButton) : D2D1_RECT_F {};

    const float glyphEm = (narrowHeader ? 14.f : 16.f) * scale;
    // Keep the title, tab hit areas and content fixed throughout the drag.
    if (state.dropRestore && state.insertion.slot < 0) {
        const auto tip = winshun::wide(tr(look.lang, "自动归类", "自動分類", "Auto-sort"));
        const auto hint = D2D1::RectF(rightEdge + btnGap, btnY, menuBtn.right, btnY + btnSize);
        fillRound(m_target, m_brush, hint, look.smallRadius * scale, toD2D(activeAccent, 0.18f));
        if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
            if (auto* b = solidBrush(toD2D(look.text)))
                m_target->DrawTextW(tip.c_str(), static_cast<UINT32>(tip.size()), fmt, hint, b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else {
        // Official Phosphor 2.1.2 Regular icons (16dp container, 14dp on narrow boxes).
        m_phosphor.draw(m_target, m_brush, PhIcon::DotsThree,
            (menuBtn.left + menuBtn.right) * 0.5f, (menuBtn.top + menuBtn.bottom) * 0.5f, glyphEm, toD2D(look.subtext));
        m_phosphor.draw(m_target, m_brush, state.box.collapsed ? PhIcon::CaretDown : PhIcon::CaretUp,
            (colBtn.left + colBtn.right) * 0.5f, (colBtn.top + colBtn.bottom) * 0.5f, glyphEm, toD2D(look.subtext));
        if (showViewBtn) {
            m_phosphor.draw(m_target, m_brush, !isListView ? PhIcon::List : PhIcon::SquaresFour,
                (viewBtn.left + viewBtn.right) * 0.5f, (viewBtn.top + viewBtn.bottom) * 0.5f, glyphEm, toD2D(look.subtext));
        }
        m_phosphor.draw(m_target, m_brush, isPrivacyNow ? PhIcon::EyeSlash : PhIcon::Eye,
            (privBtn.left + privBtn.right) * 0.5f, (privBtn.top + privBtn.bottom) * 0.5f, glyphEm,
            toD2D(isPrivacyNow ? activeAccent : look.subtext));
        if (showSearchBtn) {
            const bool searchLit = state.searchActive || !state.filterQuery.empty();
            m_phosphor.draw(m_target, m_brush, PhIcon::MagnifyingGlass,
                (searchBtn.left + searchBtn.right) * 0.5f, (searchBtn.top + searchBtn.bottom) * 0.5f, glyphEm,
                toD2D(searchLit ? activeAccent : look.subtext));
        }
    }

    // Left side of header: optional subfolder back button + tab strip / title.
    float leftEdge = padX;
    if (!state.currentSubfolder.empty() && !state.box.collapsed) {
        const D2D1_RECT_F backR = D2D1::RectF(leftEdge, btnY, leftEdge + btnSize, btnY + btnSize);
        hits.push_back(HitZone {HitKind::BackButton, makeRect(backR.left, backR.top, backR.right, backR.bottom), -1});
        if (state.hoverButton == HitKind::BackButton)
            fillRound(m_target, m_brush, backR, look.smallRadius * scale, toD2D(look.hover));
        m_phosphor.draw(m_target, m_brush, PhIcon::ArrowLeft,
            (backR.left + backR.right) * 0.5f, (backR.top + backR.bottom) * 0.5f, glyphEm, toD2D(look.text));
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
        // Multi-tab strip with DirectWrite-measured exact tab widths, keeping the
        // active tab always visible and showing an overflow selector when crowded.
        const float tabGap = 4.f * scale;
        const float minTabW = 42.f * scale;
        auto* fmtActive = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto* fmtNormal = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 11.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER);

        const int activeIdx = std::clamp(state.box.activeTab, 0, static_cast<int>(tabCount) - 1);
        const auto maxTabsFor = [&](float avail) noexcept -> int {
            return std::max(1, static_cast<int>(std::floor((avail + tabGap) / (minTabW + tabGap))));
        };
        const bool hasOverflow = static_cast<int>(tabCount) > maxTabsFor(tabAvailW);
        const float overflowW = btnSize;
        const float stripW = hasOverflow ? std::max(minTabW, tabAvailW - overflowW - tabGap) : tabAvailW;
        const int visCount = hasOverflow ? std::min(static_cast<int>(tabCount), maxTabsFor(stripW)) : static_cast<int>(tabCount);
        const int startIdx = state.dragFirstTab >= 0
            ? std::min(state.dragFirstTab, static_cast<int>(tabCount) - visCount)
            : std::max(0, activeIdx - visCount + 1);
        const int endIdx = std::min(static_cast<int>(tabCount), startIdx + visCount);

        std::vector<float> wantW(static_cast<std::size_t>(endIdx - startIdx), minTabW);
        float totalWant = 0.f;
        for (int idx = startIdx; idx < endIdx; ++idx) {
            const bool isActive = idx == activeIdx;
            const std::wstring tTitle = winshun::wide(state.box.tabs[static_cast<std::size_t>(idx)].title);
            const float measuredW = measureTabWidth(tTitle, isActive, look, scale, isActive ? fmtActive : fmtNormal);
            const float w = std::max(minTabW, measuredW + 14.f * scale);
            wantW[static_cast<std::size_t>(idx - startIdx)] = w;
            totalWant += w;
        }
        const float totalGap = tabGap * static_cast<float>(std::max(0, endIdx - startIdx - 1));
        std::vector<float> finalW = wantW;
        if (totalWant + totalGap > stripW && endIdx > startIdx) {
            // Allocate full width to short tabs first, then share remaining space fairly.
            const float budget = std::max(minTabW, stripW - totalGap);
            const float evenW = budget / static_cast<float>(endIdx - startIdx);
            float fixedSum = 0.f;
            int wideCount = 0;
            for (float w : wantW) {
                if (w <= evenW)
                    fixedSum += w;
                else
                    ++wideCount;
            }
            const float wideCap = wideCount > 0 ? std::max(minTabW, (budget - fixedSum) / static_cast<float>(wideCount)) : evenW;
            for (float& w : finalW) {
                if (w > evenW)
                    w = wideCap;
            }
        }

        float tx = leftEdge;
        for (int idx = startIdx; idx < endIdx; ++idx) {
            const bool isActive = idx == activeIdx;
            const std::wstring tTitle = winshun::wide(state.box.tabs[static_cast<std::size_t>(idx)].title);
            IDWriteTextFormat* fmt = isActive ? fmtActive : fmtNormal;
            const float clampedW = std::min(finalW[static_cast<std::size_t>(idx - startIdx)], std::max(0.f, leftEdge + stripW - tx));
            if (clampedW < 18.f * scale)
                break;
            const D2D1_RECT_F tabR = D2D1::RectF(tx, btnY, tx + clampedW, btnY + btnSize);
            hits.push_back(HitZone {HitKind::Tab, makeRect(tabR.left, tabR.top, tabR.right, tabR.bottom), idx});
            hits.back().truncated = wantW[static_cast<std::size_t>(idx - startIdx)] > clampedW + 4.f * scale;
            if (state.tabInsert == idx || (idx + 1 == endIdx && state.tabInsert == endIdx)) {
                const float x = state.tabInsert == idx ? tabR.left - tabGap * .5f : tabR.right + tabGap * .5f;
                fillRound(m_target, m_brush, D2D1::RectF(x - scale, tabR.top, x + scale, tabR.bottom),
                    scale, toD2D(activeAccent));
            }
            if (isActive) {
                fillRound(m_target, m_brush, tabR, look.smallRadius * scale, toD2D(look.layer, 0.92f));
                const float indW = std::max(12.f * scale, clampedW * 0.42f);
                const float indX = (tabR.left + tabR.right - indW) * 0.5f;
                fillRound(m_target, m_brush, D2D1::RectF(indX, tabR.bottom - 2.f * scale, indX + indW, tabR.bottom), scale, toD2D(activeAccent));
            } else if (state.hoverTab == idx) {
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
        if (hasOverflow) {
            const float ox = std::min(tx, leftEdge + tabAvailW - overflowW);
            const D2D1_RECT_F ovR = D2D1::RectF(ox, btnY, ox + overflowW, btnY + btnSize);
            hits.push_back(HitZone {HitKind::TabOverflow, makeRect(ovR.left, ovR.top, ovR.right, ovR.bottom), -1});
            const bool ovHot = state.hoverButton == HitKind::TabOverflow;
            fillRound(m_target, m_brush, ovR, look.smallRadius * scale, toD2D(ovHot ? look.hover : look.tagFill));
            m_phosphor.draw(m_target, m_brush, PhIcon::CaretDown,
                (ovR.left + ovR.right) * 0.5f, (ovR.top + ovR.bottom) * 0.5f, 12.f * scale,
                toD2D(ovHot ? look.text : look.subtext));
        }
    }

    // Header drag hit-zone (behind buttons & tabs, checked after them).
    hits.push_back(HitZone {HitKind::HeaderDrag, makeRect(0.f, 0.f, W, headerH), -1});

    // Body area when expanded.
    state.itemViewport = {};
    state.maxScrollY = 0;
    state.itemsPerRow = 1;
    state.scrollRowStepPx = 0;
    state.lastRenderedListView = isListView;
    if (!state.box.collapsed && H > headerH + 6.f * scale) {
        drawLine(m_target, m_brush, borderW, headerH, W - borderW, headerH, borderW, toD2D(look.divider));

        float bodyTop = headerH + 6.f * scale;
        const float bodyPad = 8.f * scale;
        const float bodyLeft = bodyPad;
        const float bodyRight = W - bodyPad;
        const float bodyBottom = H - bodyPad;

        // Inline Pinyin search bar (opened via Search button, Ctrl+F, or direct typing).
        state.searchInputRect = RECT {};
        state.searchCaretX = 0.f;
        if ((state.searchActive || !state.filterQuery.empty()) && !isPrivacyNow && !isNote) {
            const float barH = 26.f * scale;
            const D2D1_RECT_F barR = D2D1::RectF(bodyLeft, bodyTop, bodyRight, bodyTop + barH);
            fillRound(m_target, m_brush, barR, look.controlRadius * scale, toD2D(look.layer, 0.94f));
            strokeRound(m_target, m_brush, barR, look.controlRadius * scale, borderW, toD2D(activeAccent, state.searchActive ? 0.92f : 0.60f));
            const float clearW = 22.f * scale;
            const D2D1_RECT_F clearR = D2D1::RectF(barR.right - clearW - 2.f * scale, barR.top + 2.f * scale, barR.right - 2.f * scale, barR.bottom - 2.f * scale);
            hits.push_back(HitZone {HitKind::FilterClear, makeRect(clearR.left, clearR.top, clearR.right, clearR.bottom), -1});
            if (state.hoverButton == HitKind::FilterClear)
                fillRound(m_target, m_brush, clearR, look.smallRadius * scale, toD2D(look.hover));
            m_phosphor.draw(m_target, m_brush, PhIcon::MagnifyingGlass,
                barR.left + 13.f * scale, (barR.top + barR.bottom) * 0.5f, 14.f * scale, toD2D(state.searchActive ? activeAccent : look.subtext));

            const D2D1_RECT_F txtR = D2D1::RectF(barR.left + 24.f * scale, barR.top, clearR.left - 4.f * scale, barR.bottom);
            state.searchInputRect = makeRect(txtR.left, txtR.top, txtR.right, txtR.bottom);
            float caretX = txtR.left + 1.f * scale;

            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 11.5f * scale, look.lang)) {
                if (state.filterQuery.empty()) {
                    const std::wstring ph = trW(look.lang, L"\u641c\u7d22\u6b64\u76d2\u5b50\uff08\u652f\u6301\u62fc\u97f3\uff09\u2026", L"Search this box\u2026");
                    if (auto* phBrush = solidBrush(toD2D(look.faint)))
                        m_target->DrawTextW(ph.c_str(), static_cast<UINT32>(ph.size()), fmt, txtR, phBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                } else {
                    if (auto* textBrush = solidBrush(toD2D(look.text)))
                        m_target->DrawTextW(state.filterQuery.c_str(), static_cast<UINT32>(state.filterQuery.size()), fmt, txtR, textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    if (m_write) {
                        ComPtr<IDWriteTextLayout> lay;
                        if (SUCCEEDED(m_write->CreateTextLayout(state.filterQuery.c_str(), static_cast<UINT32>(state.filterQuery.size()), fmt, txtR.right - txtR.left, barH, &lay))) {
                            DWRITE_TEXT_METRICS tm {};
                            if (SUCCEEDED(lay->GetMetrics(&tm)))
                                caretX = std::min(txtR.right - 2.f * scale, txtR.left + tm.widthIncludingTrailingWhitespace + 1.5f * scale);
                        }
                    }
                }
            }
            state.searchCaretX = caretX;
            if (state.searchActive && state.searchCaretVisible) {
                const float cx = std::round(caretX) + 0.5f;
                drawLine(m_target, m_brush, cx, barR.top + 5.f * scale, cx, barR.bottom - 5.f * scale, std::max(1.f, std::floor(scale)), toD2D(activeAccent));
            }
            m_phosphor.draw(m_target, m_brush, PhIcon::X,
                (clearR.left + clearR.right) * 0.5f, (clearR.top + clearR.bottom) * 0.5f, 14.f * scale, toD2D(look.subtext));
            bodyTop += barH + 6.f * scale;
        }

        const D2D1_RECT_F contentClip = D2D1::RectF(bodyLeft, bodyTop, bodyRight, std::max(bodyTop + 1.f, bodyBottom));
        state.itemViewport = makeRect(contentClip.left, contentClip.top, contentClip.right, contentClip.bottom);
        m_target->PushAxisAlignedClip(contentClip, D2D1_ANTIALIAS_MODE_ALIASED);

        if (isPrivacyNow) {
            // Privacy Shield overlay: official Phosphor lock-simple icon.
            const float cx = (contentClip.left + contentClip.right) * 0.5f;
            const float cy = (contentClip.top + contentClip.bottom) * 0.5f - 8.f * scale;
            m_phosphor.draw(m_target, m_brush, PhIcon::LockSimple, cx, cy - 10.f * scale, 28.f * scale, toD2D(activeAccent, 0.92f));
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
                : (!state.filterQuery.empty() ? std::wstring(trW(look.lang, L"\u5f53\u524d\u6807\u7b7e\u9875\u6ca1\u6709\u5339\u914d\u7684\u6587\u4ef6", L"No matching files in this tab"))
                                              : std::wstring(trW(look.lang, L"\u6682\u65e0\u6587\u4ef6\uff0c\u53ef\u76f4\u63a5\u62d6\u5165\u6587\u4ef6", L"Empty \u2014 drop files here")));
            const bool hasOtherTabHint = !state.filterQuery.empty() && state.otherTabMatchIndex >= 0 && state.otherTabMatchCount > 0;
            const float centerY = (contentClip.top + contentClip.bottom) * 0.5f - (hasOtherTabHint ? 16.f * scale : 0.f);
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_NORMAL, 12.f * scale, look.lang,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_WRAP)) {
                if (auto* b = solidBrush(toD2D(look.faint))) {
                    const D2D1_RECT_F msgR = hasOtherTabHint
                        ? D2D1::RectF(contentClip.left + 8.f * scale, centerY - 16.f * scale, contentClip.right - 8.f * scale, centerY + 14.f * scale)
                        : contentClip;
                    m_target->DrawTextW(emptyMsg.c_str(), static_cast<UINT32>(emptyMsg.size()), fmt, msgR, b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
            if (hasOtherTabHint) {
                const std::wstring btnText = look.lang != Lang::En
                    ? (L"\u5728\u300c" + state.otherTabMatchTitle + L"\u300d\u627e\u5230 " + std::to_wstring(state.otherTabMatchCount) + L" \u9879 \u00b7 \u5207\u6362")
                    : (std::to_wstring(state.otherTabMatchCount) + L" in \"" + state.otherTabMatchTitle + L"\" \u00b7 Switch");
                const float pillH = 26.f * scale;
                const float pillW = std::min(contentClip.right - contentClip.left - 16.f * scale, 224.f * scale);
                const float pillX = (contentClip.left + contentClip.right - pillW) * 0.5f;
                const float pillY = centerY + 18.f * scale;
                const D2D1_RECT_F pillR = D2D1::RectF(pillX, pillY, pillX + pillW, pillY + pillH);
                hits.push_back(HitZone {HitKind::SwitchMatchTab, makeRect(pillR.left, pillR.top, pillR.right, pillR.bottom), state.otherTabMatchIndex});
                const bool pillHot = state.hoverButton == HitKind::SwitchMatchTab;
                fillRound(m_target, m_brush, pillR, look.controlRadius * scale, toD2D(activeAccent, pillHot ? 0.28f : 0.16f));
                strokeRound(m_target, m_brush, pillR, look.controlRadius * scale, borderW, toD2D(activeAccent, 0.72f));
                if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.2f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
                    if (auto* ab = solidBrush(toD2D(activeAccent)))
                        m_target->DrawTextW(btnText.c_str(), static_cast<UINT32>(btnText.size()), fmt,
                            D2D1::RectF(pillR.left + 8.f * scale, pillR.top, pillR.right - 8.f * scale, pillR.bottom), ab, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        } else if (isListView) {
            // Compact list view: icon + display name + right-aligned date/size.
            const float rowH = static_cast<float>(pxOf(30.f, scale));
            const float rowGap = static_cast<float>(pxOf(2.f, scale));
            state.scrollRowStepPx = static_cast<int>(std::lround(rowH + rowGap));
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

                if (state.selection.paths.contains(entry.fullPath))
                    fillRound(m_target, m_brush, rowR, look.smallRadius * scale, toD2D(activeAccent, 0.22f));
                else if (state.wheelMotion == WheelMotion::Idle && static_cast<int>(i) == state.hoverIndex)
                    fillRound(m_target, m_brush, rowR, look.smallRadius * scale, toD2D(look.hover));

                const float ix = rowR.left + 6.f * scale;
                const float iy = rowR.top + (rowH - iconSz) * 0.5f;
                const D2D1_RECT_F iconR = D2D1::RectF(ix, iy, ix + iconSz, iy + iconSz);
                state.displayedIcons.push_back(drawFileIcon(state, entry, look, iconR, iconPx));
                hits.back().icon = makeRect(iconR.left, iconR.top, iconR.right, iconR.bottom);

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
            state.itemsPerRow = cols;
            const float gapX = static_cast<float>(pxOf(4.f, scale));
            const float gapY = static_cast<float>(pxOf(6.f, scale));
            const float tileW = std::floor((availW - gapX * static_cast<float>(cols - 1)) / static_cast<float>(cols));
            const float tileH = static_cast<float>(pxOf(76.f, scale));
            state.scrollRowStepPx = static_cast<int>(std::lround(tileH + gapY));
            const int rows = static_cast<int>((state.visibleItems.size() + static_cast<std::size_t>(cols) - 1) / static_cast<std::size_t>(cols));
            const float totalH = static_cast<float>(rows) * (tileH + gapY);
            const float viewH = contentClip.bottom - contentClip.top;
            state.maxScrollY = std::max(0, static_cast<int>(std::ceil(totalH - viewH)));
            const int scrollY = std::clamp(state.scrollY, 0, state.maxScrollY);

            auto* labelFmt = gridFont();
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

                if (state.selection.paths.contains(entry.fullPath))
                    fillRound(m_target, m_brush, tileR, look.controlRadius * scale, toD2D(activeAccent, 0.22f));
                else if (state.wheelMotion == WheelMotion::Idle && static_cast<int>(i) == state.hoverIndex)
                    fillRound(m_target, m_brush, tileR, look.controlRadius * scale, toD2D(look.hover));

                drawGridItem(tileR, entry, labelFmt);
            }
        }

        if (state.insertion.slot >= 0 && !isPrivacyNow && !isNote) {
            const int slot = state.insertion.slot;
            const HitZone* prev = nullptr;
            const HitZone* next = nullptr;
            for (const auto& hit : hits) {
                if (hit.kind != HitKind::Item || ::IsRectEmpty(&hit.rect))
                    continue;
                if (hit.index + 1 == slot)
                    prev = &hit;
                if (hit.index == slot)
                    next = &hit;
            }
            const float w = static_cast<float>(pxOf(2.f, scale));
            const bool before = next && !(prev && state.insertion.rowEnd);
            const HitZone* anchor = before ? next : prev;
            if (anchor || state.visibleItems.empty()) {
                const auto r = anchor ? anchor->rect : state.itemViewport;
                if (isListView) {
                    const float y = prev && next ? (prev->rect.bottom + next->rect.top) / 2.f
                        : prev ? r.bottom - w / 2 : r.top + w / 2;
                    drawLine(m_target, m_brush, static_cast<float>(r.left), y, contentClip.right - 4.f * scale, y, w, toD2D(activeAccent));
                } else {
                    const float x = prev && next && prev->rect.top == next->rect.top ? (prev->rect.right + next->rect.left) / 2.f
                        : before || !anchor ? r.left + w / 2 : r.right - w / 2;
                    const float bottom = std::min(static_cast<float>(r.bottom), r.top + 76.f * scale);
                    drawLine(m_target, m_brush, x, static_cast<float>(r.top), x, bottom, w, toD2D(activeAccent));
                }
            }
        }

        // Interactive scrollbar thumb + track when scrollable.
        state.scrollbarTrackTop = 0.f;
        state.scrollbarTrackH = 0.f;
        state.scrollbarThumbH = 0.f;
        if (state.maxScrollY > 0 && !isPrivacyNow) {
            const float viewH = contentClip.bottom - contentClip.top;
            const float trackTop = contentClip.top + 2.f * scale;
            const float trackH = std::max(1.f, viewH - 4.f * scale);
            const float totalH = viewH + static_cast<float>(state.maxScrollY);
            const float thumbH = std::max(24.f * scale, trackH * (viewH / totalH));
            const float ratio = static_cast<float>(std::clamp(state.scrollY, 0, state.maxScrollY)) / static_cast<float>(state.maxScrollY);
            const float thumbY = trackTop + (trackH - thumbH) * ratio;
            const bool thumbHot = state.hoverButton == HitKind::ScrollbarThumb || state.hoverButton == HitKind::ScrollbarTrack;
            const float thumbW = (thumbHot ? 5.f : 3.5f) * scale;
            const float resizeClearance = 7.f * scale;
            const float thumbX = W - resizeClearance - thumbW;
            fillRound(m_target, m_brush, D2D1::RectF(thumbX, thumbY, thumbX + thumbW, thumbY + thumbH),
                thumbW * 0.5f, toD2D(thumbHot ? look.subtext : look.faint, thumbHot ? 0.85f : 0.60f));
            state.scrollbarTrackTop = trackTop;
            state.scrollbarTrackH = trackH;
            state.scrollbarThumbH = thumbH;
            const float hitRight = W - resizeClearance + 1.f * scale;
            const float hitLeft = hitRight - 10.f * scale;
            hits.push_back(HitZone {HitKind::ScrollbarThumb, makeRect(hitLeft, thumbY - 2.f * scale, hitRight, thumbY + thumbH + 2.f * scale), -1});
            hits.push_back(HitZone {HitKind::ScrollbarTrack, makeRect(hitLeft, trackTop, hitRight, trackTop + trackH), -1});
        }

        m_target->PopAxisAlignedClip();
    }

    // Drag-drop highlight overlay when dragging files OR another box's tab onto this box.
    if (state.dropRestore) {
        strokeRound(m_target, m_brush, cardR, radius, 2.f * scale, toD2D(activeAccent));
    } else if (!state.mergeTargetTitle.empty()) {
        const bool compactBar = state.box.collapsed || H < headerH + 42.f * scale;
        const std::wstring tip = look.lang == Lang::En
            ? (L"Merge into \"" + state.mergeTargetTitle + L"\"")
            : look.lang == Lang::ZhTw
                ? (L"\u653e\u958b\u4ee5\u5408\u4f75\u81f3\u300c" + state.mergeTargetTitle + L"\u300d")
                : (L"\u677e\u5f00\u4ee5\u5408\u5e76\u5230\u300c" + state.mergeTargetTitle + L"\u300d");
        if (compactBar) {
            fillRound(m_target, m_brush, cardR, radius, toD2D(look.accentFill, 1.f));
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
                if (auto* ab = solidBrush(toD2D(look.accentText)))
                    m_target->DrawTextW(tip.c_str(), static_cast<UINT32>(tip.size()), fmt,
                        D2D1::RectF(10.f * scale, 0.f, W - 10.f * scale, H), ab, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        } else {
            strokeRound(m_target, m_brush, cardR, radius, 2.f * scale, toD2D(activeAccent));
            const float pillH = 26.f * scale;
            const float pillW = std::min(W - 20.f * scale, 224.f * scale);
            const float pillTop = headerH + 10.f * scale;
            const D2D1_RECT_F pillR = D2D1::RectF((W - pillW) * 0.5f, pillTop, (W + pillW) * 0.5f, pillTop + pillH);
            fillRound(m_target, m_brush, pillR, look.controlRadius * scale, toD2D(look.accentFill, 1.f));
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.2f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
                if (auto* ab = solidBrush(toD2D(look.accentText)))
                    m_target->DrawTextW(tip.c_str(), static_cast<UINT32>(tip.size()), fmt,
                        D2D1::RectF(pillR.left + 8.f * scale, pillR.top, pillR.right - 8.f * scale, pillR.bottom), ab, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
    } else if (state.tabDropTarget) {
        const bool compactBar = state.box.collapsed || H < headerH + 42.f * scale;
        const std::wstring tip = trW(look.lang, L"\u677e\u5f00\u4ee5\u5408\u5e76\u4e3a\u6807\u7b7e\u9875",
            L"\u653e\u958b\u4ee5\u5408\u4f75\u70ba\u5206\u9801", L"Drop to merge as tab");
        if (compactBar) {
            fillRound(m_target, m_brush, cardR, radius, toD2D(look.accentFill, 1.f));
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
                if (auto* ab = solidBrush(toD2D(look.accentText)))
                    m_target->DrawTextW(tip.c_str(), static_cast<UINT32>(tip.size()), fmt,
                        D2D1::RectF(10.f * scale, 0.f, W - 10.f * scale, H), ab, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        } else {
            strokeRound(m_target, m_brush, cardR, radius, 2.f * scale, toD2D(activeAccent));
            const float pillH = 26.f * scale;
            const float pillW = std::min(W - 20.f * scale, 188.f * scale);
            const D2D1_RECT_F pillR = D2D1::RectF((W - pillW) * 0.5f, H - pillH - 12.f * scale, (W + pillW) * 0.5f, H - 12.f * scale);
            fillRound(m_target, m_brush, pillR, look.controlRadius * scale, toD2D(look.accentFill, 1.f));
            if (auto* fmt = textFormat(look.fontFamily, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f * scale, look.lang, DWRITE_TEXT_ALIGNMENT_CENTER)) {
                if (auto* ab = solidBrush(toD2D(look.accentText)))
                    m_target->DrawTextW(tip.c_str(), static_cast<UINT32>(tip.size()), fmt, pillR, ab, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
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

TabDrop BoxRenderer::tabDrop(const std::vector<HitZone>& hits, POINT pt, int count)
{
    const HitZone* first = nullptr;
    const HitZone* last = nullptr;
    int right = 0;
    int slot = -1;
    for (const auto& hit : hits) {
        if (hit.kind == HitKind::TabOverflow)
            right = hit.rect.right;
        if (hit.kind == HitKind::HeaderDrag) {
            if (!::PtInRect(&hit.rect, pt))
                return {};
            break;
        }
        if (hit.kind != HitKind::Tab)
            continue;
        if (!first)
            first = &hit;
        last = &hit;
        if (slot < 0 && pt.x < (hit.rect.left + hit.rect.right) / 2)
            slot = hit.index;
    }
    if (!first)
        return {};
    const int edge = (first->rect.bottom - first->rect.top) / 2;
    if (pt.x < first->rect.left - edge || pt.x > std::max<int>(right, last->rect.right + edge))
        return {};
    const bool back = first->index > 0 && pt.x < first->rect.left + edge;
    const bool forward = last->index + 1 < count && pt.x >= last->rect.right - edge;
    return {slot < 0 ? last->index + 1 : slot, back ? -1 : forward ? 1 : 0};
}

Insertion BoxRenderer::insertionSlot(const std::vector<HitZone>& hits, POINT pt, bool list)
{
    const HitZone* nearest = nullptr;
    const HitZone* last = nullptr;
    int rowLast = -1;
    LONG closestY = LONG_MAX;
    LONG closestX = LONG_MAX;
    for (const auto& hit : hits) {
        if (hit.kind != HitKind::Item || ::IsRectEmpty(&hit.rect))
            continue;
        const RECT& r = hit.rect;
        if (!nearest && pt.y < r.top)
            return {};
        last = &hit;
        const LONG dy = std::max({0L, r.top - pt.y, pt.y - r.bottom});
        const LONG dx = std::max({0L, r.left - pt.x, pt.x - r.right});
        if (dy > closestY)
            continue;
        rowLast = hit.index;
        // A tie between rows belongs to the lower row, including its first gap.
        if (nearest && r.top == nearest->rect.top && dx >= closestX)
            continue;
        closestY = dy;
        closestX = dx;
        nearest = &hit;
    }
    if (!nearest)
        return {};
    if (pt.y >= last->rect.bottom)
        return {last->index + 1, true};
    const RECT& r = nearest->rect;
    const bool after = list ? pt.y >= (r.top + r.bottom) / 2 : pt.x >= (r.left + r.right) / 2;
    const int slot = nearest->index + (after ? 1 : 0);
    return {slot, !list && after && nearest->index == rowLast};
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

double computeWheelScrollTarget(double currentPos, double prevTarget, int prevDir, bool animating,
    int wheelDelta, int rowStepPx, bool listView, int systemWheelLines, int maxScrollY) noexcept
{
    if (maxScrollY <= 0 || wheelDelta == 0)
        return std::clamp(currentPos, 0.0, static_cast<double>(std::max(0, maxScrollY)));

    const int nextDir = wheelDelta > 0 ? -1 : 1; // positive wheel delta scrolls up (smaller scrollY)
    const bool continuing = animating && prevDir == nextDir;
    const double base = continuing ? prevTarget : currentPos;

    const int lines = (systemWheelLines <= 0 || systemWheelLines > 20) ? 3 : systemWheelLines;
    const double unitRow = static_cast<double>(std::max(16, rowStepPx));
    const double notchPx = listView
        ? (unitRow * static_cast<double>(lines))
        : (unitRow * std::max(1.0, std::round(static_cast<double>(lines) / 3.0)));
    const double notches = -static_cast<double>(wheelDelta) / 120.0;
    double raw = base + notches * notchPx;

    // Discrete mouse-wheel notches snap cleanly onto row boundaries so icons and text rows
    // never stop sliced in half; precision touchpads (|delta| < 120) stay free-flowing.
    if (std::abs(wheelDelta) >= 120 && rowStepPx > 0) {
        const double maxD = static_cast<double>(maxScrollY);
        if (raw <= 0.0) {
            raw = 0.0;
        } else if (raw >= maxD) {
            raw = maxD;
        } else {
            double snapped = std::round(raw / unitRow) * unitRow;
            // Ensure a full wheel notch always advances at least one row when not at a boundary.
            if (nextDir > 0 && snapped <= base + 0.5)
                snapped = std::min(maxD, (std::floor(base / unitRow) + 1.0) * unitRow);
            else if (nextDir < 0 && snapped >= base - 0.5)
                snapped = std::max(0.0, (std::ceil(base / unitRow) - 1.0) * unitRow);
            raw = snapped;
        }
    }
    return std::clamp(raw, 0.0, static_cast<double>(maxScrollY));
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
