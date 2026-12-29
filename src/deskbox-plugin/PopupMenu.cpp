#include "PopupMenu.h"

#include "DesktopLayer.h"
#include "PhosphorIcons.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace deskbox {

const wchar_t* openInFileManagerText(Lang lang)
{
    return trW(lang, L"在文件管理器中打开", L"在檔案管理員中開啟", L"Open in File Manager");
}

std::vector<MenuEntry> ItemMenu::entries(Lang lang, const RenderState& state, const FileEntry& entry)
{
    const bool inside = state.opensInsideBox(entry);
    return {
        {.id = kOpen, .text = state.isSubfolder(entry) ? openInFileManagerText(lang) : trW(lang, L"打开", L"開啟", L"Open"),
            .shortcut = inside ? L"" : L"Enter", .icon = PhIcon::ArrowSquareOut},
        {.id = kReveal, .text = trW(lang, L"打开所在文件夹", L"開啟所在資料夾", L"Show in Folder"), .icon = PhIcon::FolderOpen},
        MenuEntry::sep(),
        {.id = kCopyFile, .text = trW(lang, L"复制", L"複製", L"Copy"), .shortcut = L"Ctrl+C", .icon = PhIcon::Copy},
        {.id = kCopyPath, .text = trW(lang, L"复制完整路径", L"複製完整路徑", L"Copy Full Path"), .shortcut = L"Ctrl+Shift+C", .icon = PhIcon::LinkSimple},
        {.id = kRename, .text = trW(lang, L"重命名…", L"重新命名…", L"Rename…"), .shortcut = L"F2", .icon = PhIcon::PencilSimple},
        {.id = kTrash, .text = trW(lang, L"删除到回收站", L"移到資源回收筒", L"Move to Recycle Bin"), .shortcut = L"Del", .danger = true, .icon = PhIcon::Trash},
        MenuEntry::sep(),
        {.id = kProperties, .text = trW(lang, L"属性", L"內容", L"Properties"), .shortcut = L"Alt+Enter", .icon = PhIcon::Info},
        {.id = kSystemMenu, .text = trW(lang, L"Windows 系统右键菜单…", L"Windows 系統右鍵選單…", L"Windows System Menu…"), .icon = PhIcon::DotsThree},
    };
}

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
    int width = 0; // full surface width (card + drop shadow)
    int height = 0; // full surface height (card + drop shadow)
    int cardW = 0;
    int cardH = 0;
    int shadowL = 0;
    int shadowT = 0;
    int shadowR = 0;
    int shadowB = 0;
    RECT cardRect {}; // visible card bounds inside surface
    float pad = 0.f;
    float rowH = 0.f;
    float headingH = 0.f;
    float sepH = 0.f;
    std::vector<RECT> itemRects; // physical pixels per entry (relative to surface origin)
};

MenuMetrics measureMenu(IDWriteFactory* write, const Look& look, UINT dpi, const std::vector<MenuEntry>& entries)
{
    MenuMetrics m;
    const float scale = static_cast<float>(dpi) / 96.f;
    m.pad = std::round(std::max(5.f, look.menuPadding) * scale);
    m.rowH = std::round(32.f * scale);
    m.headingH = std::round(22.f * scale);
    m.sepH = std::round(11.f * scale);
    m.shadowL = static_cast<int>(std::lround(10.f * scale));
    m.shadowT = static_cast<int>(std::lround(6.f * scale));
    m.shadowR = static_cast<int>(std::lround(10.f * scale));
    m.shadowB = static_cast<int>(std::lround(14.f * scale));

    const wchar_t* loc = look.lang == Lang::En ? L"en-us" : look.lang == Lang::ZhTw ? L"zh-tw" : L"zh-cn";
    UiFontCollection& uiFonts = sharedUiFonts(write);
    const std::wstring fontFamily = uiFonts.resolveFamily(look.fontFamily);
    ComPtr<IDWriteTextFormat> fmt;
    write->CreateTextFormat(fontFamily.c_str(), uiFonts.collection(), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 12.5f * scale, loc, &fmt);

    float maxTextW = 148.f * scale;
    float maxShortW = 0.f;
    bool anySwatch = false;
    bool anySubmenu = false;
    for (const MenuEntry& e : entries) {
        if (e.separator || !fmt)
            continue;
        if (e.swatchArgb != 0)
            anySwatch = true;
        if (!e.children.empty())
            anySubmenu = true;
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

    const float leadCol = 32.f * scale; // 10dp left pad + 16dp Phosphor icon + 6dp gap
    const float swatchExtra = anySwatch ? 16.f * scale : 0.f;
    const float rightPad = (anySubmenu ? 26.f : 14.f) * scale;
    const float shortGap = maxShortW > 0.f ? 22.f * scale : 0.f;
    const float totalCardW = std::clamp(m.pad * 2.f + leadCol + swatchExtra + maxTextW + shortGap + maxShortW + rightPad, 208.f * scale, 368.f * scale);
    m.cardW = static_cast<int>(std::ceil(totalCardW));

    float y = static_cast<float>(m.shadowT) + m.pad;
    m.itemRects.reserve(entries.size());
    for (const MenuEntry& e : entries) {
        const float h = e.separator ? m.sepH : (e.heading ? m.headingH : m.rowH);
        m.itemRects.push_back(RECT {
            static_cast<LONG>(std::lround(static_cast<float>(m.shadowL) + m.pad)),
            static_cast<LONG>(std::lround(y)),
            static_cast<LONG>(std::lround(static_cast<float>(m.shadowL) + totalCardW - m.pad)),
            static_cast<LONG>(std::lround(y + h)),
        });
        y += h;
    }
    m.cardH = static_cast<int>(std::ceil(y - static_cast<float>(m.shadowT) + m.pad));
    m.cardRect = RECT {m.shadowL, m.shadowT, m.shadowL + m.cardW, m.shadowT + m.cardH};
    m.width = m.cardW + m.shadowL + m.shadowR;
    m.height = m.cardH + m.shadowT + m.shadowB;
    return m;
}

bool paintMenu(ID2D1Factory* d2d, IDWriteFactory* write, Surface& surface, const Look& look, UINT dpi,
    const std::vector<MenuEntry>& entries, const MenuMetrics& m, int hoverIndex, int openSubmenuIndex = -1)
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

    // Lift menu surface gently in dark mode so it clearly floats one elevation tier above desktop boxes.
    const std::uint32_t elevatedBg = look.dark
        ? blendOver(0x0DFFFFFFu, look.menuBackground | 0xFF000000u)
        : (look.menuBackground | 0xFF000000u);
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(d2dColor(elevatedBg), &brush)))
        return false;

    PhosphorFont phosphor;
#ifdef WINSHUN_DESKBOX_PHOSPHOR_FONT
    phosphor.init(write, winshun::fsPath(WINSHUN_DESKBOX_PHOSPHOR_FONT));
#else
    phosphor.init(write);
#endif

    const D2D1_RECT_F card = D2D1::RectF(static_cast<float>(m.cardRect.left), static_cast<float>(m.cardRect.top),
        static_cast<float>(m.cardRect.right), static_cast<float>(m.cardRect.bottom));

    // Soft feathered drop shadow giving clear floating elevation above dark/light wallpapers and boxes.
    struct ShadowLayer { float spread; float offsetY; float alphaDark; float alphaLight; };
    constexpr ShadowLayer kShadowLayers[] = {
        {8.0f, 5.5f, 0.045f, 0.020f},
        {5.5f, 4.0f, 0.075f, 0.032f},
        {3.5f, 2.5f, 0.110f, 0.048f},
        {1.8f, 1.4f, 0.155f, 0.068f},
        {0.6f, 0.6f, 0.210f, 0.085f},
    };
    for (const ShadowLayer& sl : kShadowLayers) {
        const float sp = sl.spread * scale;
        const float oy = sl.offsetY * scale;
        brush->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, look.dark ? sl.alphaDark : sl.alphaLight));
        const D2D1_RECT_F sr = D2D1::RectF(card.left - sp, card.top - sp * 0.45f + oy, card.right + sp, card.bottom + sp + oy);
        const float sRad = look.rounded ? (radius + sp * 0.65f) : 0.f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(sr, sRad, sRad), brush.Get());
    }

    // Elevated opaque menu card surface.
    brush->SetColor(d2dColor(elevatedBg));
    rt->FillRoundedRectangle(D2D1::RoundedRect(card, radius, radius), brush.Get());

    const wchar_t* loc = look.lang == Lang::En ? L"en-us" : look.lang == Lang::ZhTw ? L"zh-tw" : L"zh-cn";
    UiFontCollection& uiFonts = sharedUiFonts(write);
    const std::wstring fontFamily = uiFonts.resolveFamily(look.fontFamily);
    ComPtr<IDWriteTextFormat> fmtText;
    write->CreateTextFormat(fontFamily.c_str(), uiFonts.collection(), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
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

    ComPtr<IDWriteTextFormat> fmtHeading;
    write->CreateTextFormat(fontFamily.c_str(), uiFonts.collection(), DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 10.5f * scale, loc, &fmtHeading);
    if (fmtHeading) {
        fmtHeading->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtHeading->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    ComPtr<IDWriteTextFormat> fmtShort;
    write->CreateTextFormat(fontFamily.c_str(), uiFonts.collection(), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 11.f * scale, loc, &fmtShort);
    if (fmtShort) {
        fmtShort->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtShort->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtShort->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    const float leadCol = 32.f * scale;
    const float iconCenterOffset = 16.f * scale;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const MenuEntry& e = entries[i];
        const RECT& ir = m.itemRects[i];
        if (e.separator) {
            const float y = std::floor((static_cast<float>(ir.top) + static_cast<float>(ir.bottom)) * 0.5f) + 0.5f;
            const D2D1_COLOR_F divCol = look.dark
                ? D2D1::ColorF(1.f, 1.f, 1.f, 0.11f)
                : D2D1::ColorF(0.f, 0.f, 0.f, 0.08f);
            brush->SetColor(divCol);
            rt->DrawLine(D2D1::Point2F(card.left + borderW, y),
                D2D1::Point2F(card.right - borderW, y), brush.Get(), borderW);
            continue;
        }

        const D2D1_RECT_F rowR = D2D1::RectF(static_cast<float>(ir.left), static_cast<float>(ir.top),
            static_cast<float>(ir.right), static_cast<float>(ir.bottom));
        if (e.heading) {
            if (fmtHeading) {
                brush->SetColor(d2dColor(look.faint));
                const D2D1_RECT_F hr = D2D1::RectF(rowR.left + 10.f * scale, rowR.top + 2.f * scale, rowR.right - 10.f * scale, rowR.bottom);
                rt->DrawTextW(e.text.c_str(), static_cast<UINT32>(e.text.size()), fmtHeading.Get(), hr, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            continue;
        }

        const bool isHover = (static_cast<int>(i) == hoverIndex) && e.enabled;
        const bool isSubOpen = (static_cast<int>(i) == openSubmenuIndex) && e.enabled;
        if (isHover || isSubOpen) {
            if (e.danger)
                brush->SetColor(d2dColor(look.danger, look.dark ? 0.18f : 0.11f));
            else
                brush->SetColor(d2dColor(look.menuHover, isHover ? 1.0f : 0.72f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rowR, itemRadius, itemRadius), brush.Get());
        }

        // Leading slot: Phosphor Check (when checked), else official Phosphor 2.1.2 Regular item icon.
        const float iconCx = rowR.left + iconCenterOffset;
        const float iconCy = (rowR.top + rowR.bottom) * 0.5f;
        if (e.checked) {
            phosphor.draw(rt.Get(), brush.Get(), PhIcon::Check, iconCx, iconCy, 15.f * scale,
                d2dColor(e.enabled ? look.accent : look.faint));
        } else if (e.icon != PhIcon::None) {
            const std::uint32_t iconCol = !e.enabled ? look.faint
                : e.danger                           ? look.danger
                : isHover                            ? look.text
                                                     : look.subtext;
            phosphor.draw(rt.Get(), brush.Get(), e.icon, iconCx, iconCy, 15.5f * scale, d2dColor(iconCol));
        }

        // Optional color swatch dot (e.g. per-box accent color picker).
        float textLeft = rowR.left + leadCol;
        if (e.swatchArgb != 0) {
            const float dotR = 4.5f * scale;
            const float dotCx = textLeft + dotR;
            const float dotCy = (rowR.top + rowR.bottom) * 0.5f;
            brush->SetColor(d2dColor(e.swatchArgb));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR, dotR), brush.Get());
            brush->SetColor(look.dark ? D2D1::ColorF(1.f, 1.f, 1.f, 0.28f) : D2D1::ColorF(0.f, 0.f, 0.f, 0.18f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR, dotR), brush.Get(), borderW);
            textLeft += 16.f * scale;
        }

        const std::uint32_t textCol = !e.enabled ? look.faint : (e.danger ? look.danger : look.text);
        if (fmtText) {
            brush->SetColor(d2dColor(textCol));
            const float rightInset = !e.children.empty() ? 24.f * scale : (e.shortcut.empty() ? 10.f * scale : 74.f * scale);
            const D2D1_RECT_F tr = D2D1::RectF(textLeft, rowR.top, rowR.right - rightInset, rowR.bottom);
            rt->DrawTextW(e.text.c_str(), static_cast<UINT32>(e.text.size()), fmtText.Get(), tr, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (!e.children.empty()) {
            // Official Phosphor Regular caret-right chevron for cascading submenus.
            const float ax = rowR.right - 12.f * scale;
            const float ay = (rowR.top + rowR.bottom) * 0.5f;
            phosphor.draw(rt.Get(), brush.Get(), PhIcon::CaretRight, ax, ay, 13.f * scale,
                d2dColor(isHover || isSubOpen ? look.text : (e.enabled ? look.subtext : look.faint)));
        } else if (!e.shortcut.empty() && fmtShort) {
            brush->SetColor(d2dColor(look.faint));
            const D2D1_RECT_F sr = D2D1::RectF(rowR.right - 78.f * scale, rowR.top, rowR.right - 10.f * scale, rowR.bottom);
            rt->DrawTextW(e.shortcut.c_str(), static_cast<UINT32>(e.shortcut.size()), fmtShort.Get(), sr, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // Subtle inner specular highlight + crisp elevated outer border.
    {
        const float h = borderW * 0.5f;
        const float inner = std::max(0.f, radius - h);
        const D2D1_RECT_F innerR = D2D1::RectF(card.left + borderW + h, card.top + borderW + h,
            card.right - borderW - h, card.bottom - borderW - h);
        brush->SetColor(look.dark ? D2D1::ColorF(1.f, 1.f, 1.f, 0.06f) : D2D1::ColorF(1.f, 1.f, 1.f, 0.55f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(innerR, std::max(0.f, inner - borderW), std::max(0.f, inner - borderW)), brush.Get(), borderW);

        const std::uint32_t edgeCol = look.dark
            ? blendOver(0x20FFFFFFu, look.menuEdge | 0xFF000000u)
            : (look.menuEdge | 0xFF000000u);
        brush->SetColor(d2dColor(edgeCol));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(card.left + h, card.top + h, card.right - h, card.bottom - h), inner, inner), brush.Get(), borderW);
    }

    return SUCCEEDED(rt->EndDraw());
}

struct MenuSession {
    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* write = nullptr;
    Look look;
    UINT dpi = 96;
    RECT workArea {0, 0, 1920, 1040};
    const std::vector<MenuEntry>* entries = nullptr;
    MenuMetrics metrics;
    Surface surface;
    HWND hwnd = nullptr;
    int hover = -1;
    int chosenId = 0;
    bool done = false;
    bool sawMouseDownInside = false;

    struct Child {
        const std::vector<MenuEntry>* entries = nullptr;
        MenuMetrics metrics;
        Surface surface;
        HWND hwnd = nullptr;
        RECT screenRect {};
        int parentIndex = -1;
        int hover = -1;
    } child;

    static int hitInList(const std::vector<MenuEntry>& list, const MenuMetrics& m, int x, int y)
    {
        const POINT pt {x, y};
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (!list[i].separator && !list[i].heading && list[i].enabled && ::PtInRect(&m.itemRects[i], pt))
                return static_cast<int>(i);
        }
        return -1;
    }

    void redraw()
    {
        if (!hwnd || !paintMenu(d2d, write, surface, look, dpi, *entries, metrics, hover, child.parentIndex))
            return;
        RECT rc {};
        ::GetWindowRect(hwnd, &rc);
        POINT src {0, 0};
        POINT dst {rc.left, rc.top};
        SIZE sz {metrics.width, metrics.height};
        BLENDFUNCTION bf {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        ::UpdateLayeredWindow(hwnd, nullptr, &dst, &sz, surface.dc, &src, 0, &bf, ULW_ALPHA);
    }

    void redrawChild()
    {
        if (!child.hwnd || !child.entries || !paintMenu(d2d, write, child.surface, look, dpi, *child.entries, child.metrics, child.hover))
            return;
        POINT src {0, 0};
        POINT dst {child.screenRect.left, child.screenRect.top};
        SIZE sz {child.metrics.width, child.metrics.height};
        BLENDFUNCTION bf {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        ::UpdateLayeredWindow(child.hwnd, nullptr, &dst, &sz, child.surface.dc, &src, 0, &bf, ULW_ALPHA);
    }

    void closeChild()
    {
        if (child.hwnd && ::IsWindow(child.hwnd))
            ::DestroyWindow(child.hwnd);
        child.hwnd = nullptr;
        child.entries = nullptr;
        child.parentIndex = -1;
        child.hover = -1;
        child.surface.reset();
    }

    void openChild(int parentIdx, bool selectFirst = false)
    {
        if (parentIdx < 0 || parentIdx >= static_cast<int>(entries->size()))
            return;
        const MenuEntry& parent = (*entries)[static_cast<std::size_t>(parentIdx)];
        if (parent.children.empty() || !parent.enabled)
            return;
        if (child.hwnd && child.parentIndex == parentIdx) {
            if (selectFirst && child.hover < 0)
                moveChildSelection(1);
            return;
        }
        closeChild();

        child.entries = &parent.children;
        child.metrics = measureMenu(write, look, dpi, *child.entries);
        child.parentIndex = parentIdx;
        child.hover = -1;

        RECT rootRc {};
        ::GetWindowRect(hwnd, &rootRc);
        const RECT rootCard {
            rootRc.left + metrics.cardRect.left,
            rootRc.top + metrics.cardRect.top,
            rootRc.left + metrics.cardRect.right,
            rootRc.top + metrics.cardRect.bottom,
        };
        const RECT& rowRc = metrics.itemRects[static_cast<std::size_t>(parentIdx)];
        const int overlap = static_cast<int>(std::lround(4.0 * dpi / 96.0));
        int cardX = rootCard.right - overlap;
        if (cardX + child.metrics.cardW > workArea.right - 6)
            cardX = std::max<int>(workArea.left + 6, rootCard.left - child.metrics.cardW + overlap);
        int cardY = rootRc.top + rowRc.top - static_cast<int>(std::lround(child.metrics.pad));
        if (cardY + child.metrics.cardH > workArea.bottom - 6)
            cardY = std::max<int>(workArea.top + 6, workArea.bottom - 6 - child.metrics.cardH);
        const int winX = cardX - child.metrics.shadowL;
        const int winY = cardY - child.metrics.shadowT;
        child.screenRect = RECT {winX, winY, winX + child.metrics.width, winY + child.metrics.height};

        child.hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            kMenuClass, L"", WS_POPUP, winX, winY, child.metrics.width, child.metrics.height,
            hwnd, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        if (!child.hwnd) {
            closeChild();
            return;
        }
        redraw();
        if (selectFirst)
            moveChildSelection(1);
        else
            redrawChild();
        ::ShowWindow(child.hwnd, SW_SHOWNA);
    }

    int hitAt(int x, int y) const
    {
        return hitInList(*entries, metrics, x, y);
    }

    void moveSelection(int delta)
    {
        const int n = static_cast<int>(entries->size());
        if (n <= 0) return;
        int cur = hover;
        for (int step = 0; step < n; ++step) {
            cur = (cur + delta + n) % n;
            if (!(*entries)[static_cast<std::size_t>(cur)].separator && !(*entries)[static_cast<std::size_t>(cur)].heading && (*entries)[static_cast<std::size_t>(cur)].enabled) {
                hover = cur;
                closeChild();
                redraw();
                return;
            }
        }
    }

    void moveChildSelection(int delta)
    {
        if (!child.entries) return;
        const int n = static_cast<int>(child.entries->size());
        if (n <= 0) return;
        int cur = child.hover;
        for (int step = 0; step < n; ++step) {
            cur = (cur + delta + n) % n;
            if (!(*child.entries)[static_cast<std::size_t>(cur)].separator && !(*child.entries)[static_cast<std::size_t>(cur)].heading && (*child.entries)[static_cast<std::size_t>(cur)].enabled) {
                child.hover = cur;
                redrawChild();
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
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        POINT screenPt {x, y};
        ::ClientToScreen(hwnd, &screenPt);

        if (s->child.hwnd && ::PtInRect(&s->child.screenRect, screenPt)) {
            const int cx = screenPt.x - s->child.screenRect.left;
            const int cy = screenPt.y - s->child.screenRect.top;
            if (::PtInRect(&s->child.metrics.cardRect, POINT {cx, cy})) {
                const int cIdx = MenuSession::hitInList(*s->child.entries, s->child.metrics, cx, cy);
                if (cIdx != s->child.hover) {
                    s->child.hover = cIdx;
                    s->redrawChild();
                }
                if (s->hover != s->child.parentIndex) {
                    s->hover = s->child.parentIndex;
                    s->redraw();
                }
                return 0;
            }
        }

        const int idx = s->hitAt(x, y);
        if (idx >= 0) {
            if (s->child.hwnd && s->child.hover != -1) {
                s->child.hover = -1;
                s->redrawChild();
            }
            if (idx != s->hover) {
                s->hover = idx;
                s->redraw();
            }
            const MenuEntry& e = (*s->entries)[static_cast<std::size_t>(idx)];
            if (!e.children.empty())
                s->openChild(idx, false);
            else if (s->child.hwnd)
                s->closeChild();
        } else {
            if (s->child.hwnd) {
                if (s->child.hover != -1) {
                    s->child.hover = -1;
                    s->redrawChild();
                }
            } else if (s->hover != -1) {
                s->hover = -1;
                s->redraw();
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        POINT screenPt {x, y};
        ::ClientToScreen(hwnd, &screenPt);

        if (s->child.hwnd && ::PtInRect(&s->child.screenRect, screenPt)) {
            const int cx = screenPt.x - s->child.screenRect.left;
            const int cy = screenPt.y - s->child.screenRect.top;
            if (::PtInRect(&s->child.metrics.cardRect, POINT {cx, cy})) {
                const int cIdx = MenuSession::hitInList(*s->child.entries, s->child.metrics, cx, cy);
                if (cIdx >= 0) {
                    s->chosenId = (*s->child.entries)[static_cast<std::size_t>(cIdx)].id;
                    s->done = true;
                }
                s->sawMouseDownInside = false;
                return 0;
            }
        }

        const int idx = s->hitAt(x, y);
        if (idx >= 0) {
            const MenuEntry& e = (*s->entries)[static_cast<std::size_t>(idx)];
            if (!e.children.empty()) {
                s->openChild(idx, false);
            } else {
                s->chosenId = e.id;
                s->done = true;
            }
        } else if (!::PtInRect(&s->metrics.cardRect, POINT {x, y})) {
            if (shouldDismissOnMouseUpOutside(s->sawMouseDownInside))
                s->done = true;
        }
        s->sawMouseDownInside = false;
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        POINT screenPt {x, y};
        ::ClientToScreen(hwnd, &screenPt);
        const bool inChild = s->child.hwnd && ::PtInRect(&s->child.screenRect, screenPt)
            && ::PtInRect(&s->child.metrics.cardRect, POINT {screenPt.x - s->child.screenRect.left, screenPt.y - s->child.screenRect.top});
        const bool inRoot = ::PtInRect(&s->metrics.cardRect, POINT {x, y}) != FALSE;
        if (!inChild && !inRoot)
            s->done = true;
        else
            s->sawMouseDownInside = true;
        return 0;
    }
    case WM_KEYDOWN: {
        if (wp == VK_ESCAPE) {
            if (s->child.hwnd)
                s->closeChild();
            else
                s->done = true;
            return 0;
        }
        if (wp == VK_LEFT && s->child.hwnd) {
            s->closeChild();
            return 0;
        }
        if (wp == VK_RIGHT && !s->child.hwnd && s->hover >= 0 && s->hover < static_cast<int>(s->entries->size())) {
            if (!(*s->entries)[static_cast<std::size_t>(s->hover)].children.empty())
                s->openChild(s->hover, true);
            return 0;
        }
        if (wp == VK_DOWN) {
            if (s->child.hwnd) s->moveChildSelection(1);
            else s->moveSelection(1);
            return 0;
        }
        if (wp == VK_UP) {
            if (s->child.hwnd) s->moveChildSelection(-1);
            else s->moveSelection(-1);
            return 0;
        }
        if (wp == VK_RETURN) {
            if (s->child.hwnd && s->child.hover >= 0 && s->child.hover < static_cast<int>(s->child.entries->size())) {
                s->chosenId = (*s->child.entries)[static_cast<std::size_t>(s->child.hover)].id;
                s->done = true;
            } else if (s->hover >= 0 && s->hover < static_cast<int>(s->entries->size())) {
                const MenuEntry& e = (*s->entries)[static_cast<std::size_t>(s->hover)];
                if (!e.children.empty())
                    s->openChild(s->hover, true);
                else {
                    s->chosenId = e.id;
                    s->done = true;
                }
            }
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

RECT placePopupMenuRect(POINT screenPt, const RECT* anchorRect, int menuW, int menuH, const RECT& work, UINT dpi) noexcept
{
    const int margin = 6;
    const int gap = static_cast<int>(std::lround(4.0 * static_cast<double>(dpi) / 96.0));
    int x = screenPt.x;
    int y = screenPt.y;

    if (anchorRect) {
        // Button-anchored dropdown: right-align to the button's right edge and open
        // cleanly below the button (flipping above if near the bottom edge) so the
        // entry button stays 100% uncovered.
        x = anchorRect->right - menuW;
        if (x < work.left + margin)
            x = anchorRect->left;
        if (x + menuW > work.right - margin)
            x = std::max<int>(work.left + margin, work.right - margin - menuW);

        y = anchorRect->bottom + gap;
        if (y + menuH > work.bottom - margin) {
            const int aboveY = anchorRect->top - gap - menuH;
            if (aboveY >= work.top + margin)
                y = aboveY;
            else
                y = std::max<int>(work.top + margin, work.bottom - margin - menuH);
        }
    } else {
        if (x + menuW > work.right - margin)
            x = std::max<int>(work.left + margin, screenPt.x - menuW);
        if (x < work.left + margin)
            x = work.left + margin;
        if (y + menuH > work.bottom - margin)
            y = std::max<int>(work.top + margin, screenPt.y - menuH);
        if (y < work.top + margin)
            y = work.top + margin;
    }

    return RECT {x, y, x + menuW, y + menuH};
}

int showThemedMenu(HWND owner, POINT screenPt, const Look& look, const std::vector<MenuEntry>& entries,
    const RECT* anchorRect)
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

    const RECT probe = anchorRect ? *anchorRect : RECT {screenPt.x, screenPt.y, screenPt.x + 1, screenPt.y + 1};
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
    HMONITOR hMon = ::MonitorFromRect(&probe, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi {};
    mi.cbSize = sizeof(mi);
    RECT work {0, 0, 1920, 1040};
    if (hMon && ::GetMonitorInfoW(hMon, &mi))
        work = mi.rcWork;
    session.workArea = work;

    const RECT placedCard = placePopupMenuRect(screenPt, anchorRect, session.metrics.cardW, session.metrics.cardH, work, dpi);
    const int winX = placedCard.left - session.metrics.shadowL;
    const int winY = placedCard.top - session.metrics.shadowT;
    owner = detachedPopupOwner(owner);
    session.hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kMenuClass, L"",
        WS_POPUP, winX, winY, session.metrics.width, session.metrics.height, owner, nullptr, ::GetModuleHandleW(nullptr), &session);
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
    session.closeChild();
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

    UiFontCollection& uiFonts = sharedUiFonts(write.Get());
    const std::wstring fontFamily = uiFonts.resolveFamily(look.fontFamily);
    ComPtr<IDWriteTextFormat> fmtTitle;
    ComPtr<IDWriteTextFormat> fmtDetail;
    write->CreateTextFormat(fontFamily.c_str(), uiFonts.collection(), DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 12.f * scale, loc, &fmtTitle);
    write->CreateTextFormat(fontFamily.c_str(), uiFonts.collection(), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 10.5f * scale, loc, &fmtDetail);
    if (!fmtTitle)
        return false;
    fmtTitle->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    if (fmtDetail)
        fmtDetail->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    ComPtr<IDWriteTextLayout> titleLay;
    const float titleLimit = (detail.empty() ? 360.f : 96.f) * scale;
    if (FAILED(write->CreateTextLayout(title.c_str(), static_cast<UINT32>(title.size()), fmtTitle.Get(), maxContentW, titleLimit, &titleLay)))
        return false;
    DWRITE_TEXT_METRICS tm {};
    titleLay->GetMetrics(&tm);
    const float titleW = std::min(maxContentW, std::ceil(tm.widthIncludingTrailingWhitespace));
    const float titleH = std::min(detail.empty() ? titleLimit : 56.f * scale, std::ceil(tm.height));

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
