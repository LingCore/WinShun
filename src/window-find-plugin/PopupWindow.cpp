#include "PopupWindow.h"

#include "HighlightMark.h"
#include "IdleTrim.h"

#include <commctrl.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellscalingapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <future>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace winfind {

namespace {

constexpr wchar_t kPopupClass[] = L"WinShunWindowFindPopup";
constexpr UINT kMsgInvoke = WM_APP + 10;
constexpr UINT_PTR kEditSubclassId = 0x5746; // "WF"
constexpr UINT_PTR kPreviewTimerId = 1;
constexpr UINT kPreviewDebounceMs = 60;
constexpr int kMaxVisibleRows = 8;

constexpr DWORD kDwmCloak = 13;
constexpr DWORD kDwmDarkMode = 20;
constexpr DWORD kDwmCornerPref = 33;
constexpr DWORD kDwmBorderColor = 34;

constexpr ULONG_PTR kOwnMask = 0x57535747; // harmless 0xE8 key-up for foreground activation

struct ResolvedColors {
    std::uint32_t bg;
    std::uint32_t layer;
    std::uint32_t edge;
    std::uint32_t divider;
    std::uint32_t text;
    std::uint32_t subtext;
    std::uint32_t faint;
    std::uint32_t hover;
    std::uint32_t tagFill;
    std::uint32_t accent;
    std::uint32_t accentFill;
    std::uint32_t accentText;
};

constexpr const wchar_t* tr(Lang lang, const wchar_t* zh, const wchar_t* en, const wchar_t* ru) noexcept
{
    switch (lang) {
    case Lang::Zh:
        return zh;
    case Lang::Ru:
        return ru;
    case Lang::En:
    default:
        return en;
    }
}

const wchar_t* defaultFontFamily(Lang lang) noexcept
{
    return lang == Lang::Zh ? L"Microsoft YaHei UI" : L"Segoe UI";
}

const wchar_t* dwriteLocale(Lang lang) noexcept
{
    switch (lang) {
    case Lang::Zh:
        return L"zh-cn";
    case Lang::Ru:
        return L"ru-ru";
    case Lang::En:
    default:
        return L"en-us";
    }
}

const wchar_t* modePillLabel(Mode mode, Lang lang) noexcept
{
    if (mode == Mode::Control)
        return tr(lang, L"\u5217\u8868", L"List", L"\u0421\u043f\u0438\u0441\u043e\u043a");
    return tr(lang, L"\u7a97\u5185", L"Window", L"\u041e\u043a\u043d\u043e");
}

const wchar_t* filterChipLabel(Filter f, Lang lang) noexcept
{
    switch (f) {
    case Filter::All:
        return tr(lang, L"\u5168\u90e8", L"All", L"\u0412\u0441\u0435");
    case Filter::List:
        return tr(lang, L"\u5217\u8868", L"List", L"\u0421\u043f\u0438\u0441\u043e\u043a");
    case Filter::Tab:
        return tr(lang, L"\u6807\u7b7e", L"Tabs", L"\u0412\u043a\u043b\u0430\u0434\u043a\u0438");
    case Filter::Button:
        return tr(lang, L"\u6309\u94ae", L"Buttons", L"\u041a\u043d\u043e\u043f\u043a\u0438");
    case Filter::Toggle:
        return tr(lang, L"\u5f00\u5173", L"Toggles", L"\u041f\u0435\u0440\u0435\u043a\u043b.");
    case Filter::Input:
        return tr(lang, L"\u8f93\u5165", L"Inputs", L"\u041f\u043e\u043b\u044f");
    }
    return L"";
}

const wchar_t* searchBannerHint(Mode mode, Lang lang) noexcept
{
    if (mode == Mode::Control) {
        return tr(lang,
            L"\u8f93\u5165\u62fc\u97f3\u6216\u540d\u79f0\u5b9a\u4f4d\u5217\u8868\u9879\u2026",
            L"Type to jump to a list item\u2026",
            L"\u0412\u0432\u0435\u0434\u0438\u0442\u0435 \u043d\u0430\u0437\u0432\u0430\u043d\u0438\u0435 \u0434\u043b\u044f \u043f\u0435\u0440\u0435\u0445\u043e\u0434\u0430\u2026");
    }
    return tr(lang,
        L"\u641c\u7d22\u6309\u94ae\u3001\u6807\u7b7e\u3001\u5f00\u5173\u3001\u8f93\u5165\u6846\u2026",
        L"Search buttons, tabs, toggles, inputs\u2026",
        L"\u041f\u043e\u0438\u0441\u043a \u043a\u043d\u043e\u043f\u043e\u043a, \u0432\u043a\u043b\u0430\u0434\u043e\u043a, \u043f\u043e\u043b\u0435\u0439\u2026");
}

std::uint32_t pick(std::uint32_t custom, std::uint32_t fallback) noexcept
{
    return (custom >> 24) != 0 ? custom : fallback;
}

ResolvedColors resolveColors(const Look& l) noexcept
{
    if (l.dark) {
        return {
            .bg = pick(l.background, 0xFF202020),
            .layer = pick(l.layer, 0xFF2B2B2B),
            .edge = pick(l.windowEdge, 0xFF3A3A3A),
            .divider = pick(l.divider, 0xFF333333),
            .text = pick(l.text, 0xFFF3F3F3),
            .subtext = pick(l.subtext, 0xFFA6A6A6),
            .faint = pick(l.faint, 0xFF848484),
            .hover = pick(l.hover, 0xFF2E2E2E),
            .tagFill = pick(l.tagFill, 0xFF323232),
            .accent = pick(l.accent, 0xFF60CDFF),
            .accentFill = pick(l.accentFill, 0xFF0067C0),
            .accentText = pick(l.accentText, 0xFFFFFFFF),
        };
    }
    return {
        .bg = pick(l.background, 0xFFF9F9F9),
        .layer = pick(l.layer, 0xFFFFFFFF),
        .edge = pick(l.windowEdge, 0xFFD6D6D6),
        .divider = pick(l.divider, 0xFFE5E5E5),
        .text = pick(l.text, 0xFF1A1A1A),
        .subtext = pick(l.subtext, 0xFF5F5F5F),
        .faint = pick(l.faint, 0xFF767676),
        .hover = pick(l.hover, 0xFFECECEC),
        .tagFill = pick(l.tagFill, 0xFFEDEDED),
        .accent = pick(l.accent, 0xFF0067C0),
        .accentFill = pick(l.accentFill, 0xFF0067C0),
        .accentText = pick(l.accentText, 0xFFFFFFFF),
    };
}

D2D1_COLOR_F d2dColor(std::uint32_t argb, float alphaMul = 1.f) noexcept
{
    const float a = static_cast<float>((argb >> 24) & 0xFF) / 255.f * alphaMul;
    return D2D1::ColorF(
        static_cast<float>((argb >> 16) & 0xFF) / 255.f,
        static_cast<float>((argb >> 8) & 0xFF) / 255.f,
        static_cast<float>(argb & 0xFF) / 255.f,
        std::clamp(a, 0.f, 1.f));
}

COLORREF rgbOf(std::uint32_t argb) noexcept
{
    return RGB((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF);
}

UINT dpiForMonitor(HMONITOR mon)
{
    UINT x = 96;
    UINT y = 96;
    if (mon && SUCCEEDED(::GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &x, &y)) && x > 0)
        return x;
    return 96;
}

void bringToFrontSafe(HWND hwnd)
{
    if (!hwnd || !::IsWindow(hwnd))
        return;
    if (::GetForegroundWindow() == hwnd)
        return;
    if (!::AllowSetForegroundWindow(::GetCurrentProcessId())) {
        INPUT in {};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = 0xE8; // unassigned mask key-up unlocks foreground transition without AttachThreadInput
        in.ki.dwFlags = KEYEVENTF_KEYUP;
        in.ki.dwExtraInfo = kOwnMask;
        ::SendInput(1, &in, sizeof in);
    }
    if (!::SetForegroundWindow(hwnd)) {
        INPUT in {};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = 0xE8;
        in.ki.dwFlags = KEYEVENTF_KEYUP;
        in.ki.dwExtraInfo = kOwnMask;
        ::SendInput(1, &in, sizeof in);
        ::SetForegroundWindow(hwnd);
    }
}

struct TextFormats {
    ComPtr<IDWriteTextFormat> edit;
    ComPtr<IDWriteTextFormat> name;
    ComPtr<IDWriteTextFormat> detail;
    ComPtr<IDWriteTextFormat> notice;
    ComPtr<IDWriteTextFormat> badge;
    ComPtr<IDWriteTextFormat> footer;
    ComPtr<IDWriteTextFormat> index;
};

void buildTextFormats(IDWriteFactory* dwrite, const Look& look, float scale, TextFormats& out)
{
    out = {};
    if (!dwrite)
        return;
    const wchar_t* fam = look.fontFamily.empty() ? defaultFontFamily(look.lang) : look.fontFamily.c_str();
    const wchar_t* loc = dwriteLocale(look.lang);

    const auto makeFmt = [&](float pt, DWRITE_FONT_WEIGHT w, ComPtr<IDWriteTextFormat>& dst, bool wrap = false) {
        dwrite->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            pt * scale, loc, dst.GetAddressOf());
        if (dst) {
            dst->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
            dst->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (wrap) {
                dst->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                DWRITE_TRIMMING trim {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                ComPtr<IDWriteInlineObject> ellipsis;
                dwrite->CreateEllipsisTrimmingSign(dst.Get(), &ellipsis);
                dst->SetTrimming(&trim, ellipsis.Get());
            }
        }
    };
    makeFmt(14.0f, DWRITE_FONT_WEIGHT_NORMAL, out.edit);
    makeFmt(13.5f, DWRITE_FONT_WEIGHT_NORMAL, out.name);
    makeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL, out.detail);
    makeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL, out.notice, true);
    makeFmt(11.0f, DWRITE_FONT_WEIGHT_MEDIUM, out.badge);
    makeFmt(11.0f, DWRITE_FONT_WEIGHT_NORMAL, out.footer);
    makeFmt(10.5f, DWRITE_FONT_WEIGHT_NORMAL, out.index);
}

float measureTextWidth(IDWriteFactory* dwrite, IDWriteTextFormat* fmt, std::wstring_view text)
{
    if (!dwrite || !fmt || text.empty())
        return 0.f;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, 2000.f, 100.f, &layout))
        || !layout)
        return 0.f;
    DWRITE_TEXT_METRICS m {};
    if (FAILED(layout->GetMetrics(&m)))
        return 0.f;
    return std::ceil(m.widthIncludingTrailingWhitespace);
}

void measureWrappedText(IDWriteFactory* dwrite, IDWriteTextFormat* fmt, std::wstring_view text,
    float maxW, float& outW, float& outH)
{
    outW = 0.f;
    outH = 0.f;
    if (!dwrite || !fmt || text.empty() || maxW <= 1.f)
        return;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, maxW, 240.f, &layout))
        || !layout)
        return;
    DWRITE_TEXT_METRICS m {};
    if (FAILED(layout->GetMetrics(&m)))
        return;
    outW = std::ceil(m.widthIncludingTrailingWhitespace);
    outH = std::ceil(m.height);
}

const wchar_t* emptyMessageFor(Lang lang, Mode mode, bool scanning, bool elevatedBlocked) noexcept
{
    if (scanning) {
        return tr(lang,
            L"\u6b63\u5728\u626b\u63cf\u7a97\u53e3\u63a7\u4ef6\u2026",
            L"Scanning window controls\u2026",
            L"\u0421\u043a\u0430\u043d\u0438\u0440\u043e\u0432\u0430\u043d\u0438\u0435 \u044d\u043b\u0435\u043c\u0435\u043d\u0442\u043e\u0432 \u043e\u043a\u043d\u0430\u2026");
    }
    if (elevatedBlocked) {
        return tr(lang,
            L"\u76ee\u6807\u7a97\u53e3\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c\uff0c\u8bf7\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c Win\u987a",
            L"This window runs as administrator \u2014 run WinShun as administrator",
            L"\u041e\u043a\u043d\u043e \u0437\u0430\u043f\u0443\u0449\u0435\u043d\u043e \u043e\u0442 \u0438\u043c\u0435\u043d\u0438 \u0430\u0434\u043c\u0438\u043d\u0438\u0441\u0442\u0440\u0430\u0442\u043e\u0440\u0430 \u2014 \u0437\u0430\u043f\u0443\u0441\u0442\u0438\u0442\u0435 WinShun \u043e\u0442 \u0438\u043c\u0435\u043d\u0438 \u0430\u0434\u043c\u0438\u043d\u0438\u0441\u0442\u0440\u0430\u0442\u043e\u0440\u0430");
    }
    if (mode == Mode::Control) {
        return tr(lang,
            L"\u5f53\u524d\u5217\u8868\u6ca1\u6709\u5339\u914d\u9879\uff0c\u6309 Tab \u641c\u6574\u4e2a\u7a97\u53e3",
            L"No match in list \u2014 press Tab to search whole window",
            L"\u0412 \u0441\u043f\u0438\u0441\u043a\u0435 \u043d\u0435\u0442 \u0441\u043e\u0432\u043f\u0430\u0434\u0435\u043d\u0438\u0439 \u2014 Tab \u0434\u043b\u044f \u043f\u043e\u0438\u0441\u043a\u0430 \u043f\u043e \u043e\u043a\u043d\u0443");
    }
    return tr(lang,
        L"\u6ca1\u6709\u5339\u914d\u7684\u63a7\u4ef6",
        L"No matching controls",
        L"\u0421\u043e\u0432\u043f\u0430\u0434\u0435\u043d\u0438\u0439 \u043d\u0435 \u043d\u0430\u0439\u0434\u0435\u043d\u043e");
}

struct ChipHit {
    Filter filter = Filter::All;
    RECT rect {};
    int count = 0;
    std::wstring text;
};

struct PopupLayout {
    int width = 0;
    int height = 0;
    int headerH = 0;
    int chipBarH = 0;
    int rowH = 0;
    int footerH = 0;
    int listPadV = 0;
    RECT modePillRect {};
    RECT editRect {};
    RECT countRect {};
    RECT clearBtnRect {};
    std::vector<ChipHit> chips;
    RECT listAreaRect {};
    RECT footerRect {};
    std::wstring countText;
    bool emptyTextClipped = false;
};

int countForFilter(const std::vector<Target>& targets, Filter f) noexcept
{
    int n = 0;
    for (const Target& t : targets) {
        if (matchesFilter(t.kind, f))
            ++n;
    }
    return n;
}

bool shouldShowFilterBar(Mode mode, const std::vector<Target>& targets) noexcept
{
    if (mode != Mode::Window || targets.empty())
        return false;
    int distinct = 0;
    for (const Filter f : {Filter::List, Filter::Tab, Filter::Button, Filter::Toggle, Filter::Input}) {
        if (std::ranges::any_of(targets, [f](const Target& t) { return matchesFilter(t.kind, f); }))
            ++distinct;
    }
    return distinct >= 2;
}

PopupLayout computePopupLayout(const Look& look, UINT dpi, Mode mode, bool scanning, bool elevatedBlocked,
    const std::wstring& query, const std::vector<Target>& targets, const std::vector<Match>& matches,
    int selectedRow, IDWriteFactory* dwrite, const TextFormats& fmts)
{
    const float s = (static_cast<float>(dpi) / 96.f) * look.uiScale;
    const auto dp = [s](float v) -> int { return static_cast<int>(std::lround(v * s)); };

    PopupLayout L;
    L.width = dp(mode == Mode::Control ? 436.f : 512.f);
    L.headerH = dp(44.f);
    const bool hasChips = shouldShowFilterBar(mode, targets);
    L.chipBarH = hasChips ? dp(34.f) : 0;
    L.rowH = dp(36.f);
    L.footerH = dp(28.f);
    L.listPadV = dp(4.f);

    const int visibleRows = matches.empty() ? 0 : std::min<int>(static_cast<int>(matches.size()), kMaxVisibleRows);
    int bodyH = visibleRows > 0 ? (visibleRows * L.rowH + L.listPadV * 2) : dp(56.f);
    if (matches.empty()) {
        const float availW = static_cast<float>(std::max(1, L.width - dp(32.f)));
        const wchar_t* msg = emptyMessageFor(look.lang, mode, scanning, elevatedBlocked);
        float textW = 0.f;
        float textH = 0.f;
        measureWrappedText(dwrite, fmts.notice ? fmts.notice.Get() : fmts.detail.Get(), msg, availW, textW, textH);
        bodyH = std::max(bodyH, static_cast<int>(std::ceil(textH)) + dp(20.f));
        L.emptyTextClipped = (textW > availW + 1.f) || (textH > static_cast<float>(bodyH - dp(8.f)) + 1.f);
    }
    L.height = L.headerH + 1 + L.chipBarH + (L.chipBarH > 0 ? 1 : 0) + bodyH + 1 + L.footerH;

    const int padX = dp(10.f);
    const int pillH = dp(24.f);
    const int pillY = (L.headerH - pillH) / 2;

    // Dynamically measure mode pill so "Список" / "Window" / "窗内" never clips.
    const wchar_t* pillTxt = modePillLabel(mode, look.lang);
    const float pillTextW = measureTextWidth(dwrite, fmts.badge.Get(), pillTxt);
    const int pillW = std::max(dp(44.f), static_cast<int>(std::ceil(pillTextW)) + dp(16.f));
    L.modePillRect = {padX, pillY, padX + pillW, pillY + pillH};

    // Dynamically measure header count / scanning label.
    if (scanning)
        L.countText = tr(look.lang, L"\u626b\u63cf\u4e2d", L"Scanning\u2026", L"\u041f\u043e\u0438\u0441\u043a\u2026");
    else if (!matches.empty())
        L.countText = std::to_wstring(std::clamp(selectedRow, 0, static_cast<int>(matches.size()) - 1) + 1)
            + L"/" + std::to_wstring(matches.size());
    else
        L.countText = L"0";

    const bool hasText = !query.empty();
    const int clearW = dp(24.f);
    L.clearBtnRect = hasText
        ? RECT {L.width - padX - clearW, pillY, L.width - padX, pillY + pillH}
        : RECT {};

    const int countRight = hasText ? (L.clearBtnRect.left - dp(4.f)) : (L.width - padX);
    const float countTextW = measureTextWidth(dwrite, fmts.detail.Get(), L.countText);
    const int countW = std::max(dp(24.f), static_cast<int>(std::ceil(countTextW)) + dp(6.f));
    L.countRect = {countRight - countW, 0, countRight, L.headerH};

    const int editLeft = static_cast<int>(L.modePillRect.right) + dp(8.f);
    const int editRight = std::max<int>(editLeft + dp(80.f), static_cast<int>(L.countRect.left) - dp(6.f));
    const int editH = dp(22.f);
    const int editY = (L.headerH - editH) / 2 + dp(1.f);
    L.editRect = {editLeft, editY, editRight, editY + editH};

    // Dynamically measure filter chips so ZH / EN / RU chips fit cleanly without truncation.
    int y = L.headerH + 1;
    if (L.chipBarH > 0) {
        const int ch = dp(22.f);
        const int cy = y + (L.chipBarH - ch) / 2;
        const int maxRight = L.width - padX;
        const std::array<Filter, 6> order {
            Filter::All, Filter::List, Filter::Tab, Filter::Button, Filter::Toggle, Filter::Input,
        };

        struct PendingChip {
            Filter f;
            int cnt;
            std::wstring txt;
            int textW;
        };
        std::vector<PendingChip> pending;
        int totalTextW = 0;
        for (const Filter f : order) {
            const int cnt = countForFilter(targets, f);
            if (f != Filter::All && cnt == 0)
                continue;
            std::wstring txt = std::wstring(filterChipLabel(f, look.lang)) + L" " + std::to_wstring(cnt);
            const int tw = static_cast<int>(std::ceil(measureTextWidth(dwrite, fmts.badge.Get(), txt)));
            totalTextW += tw;
            pending.push_back(PendingChip {f, cnt, std::move(txt), tw});
        }

        // Adapt chip horizontal padding slightly if all 6 categories appear at once in Russian.
        int chipPad = dp(14.f);
        int chipGap = dp(5.f);
        const int availChipW = maxRight - padX;
        const int needed = totalTextW + static_cast<int>(pending.size()) * chipPad
            + std::max(0, static_cast<int>(pending.size()) - 1) * chipGap;
        if (needed > availChipW && !pending.empty()) {
            chipGap = dp(4.f);
            chipPad = std::max(dp(8.f),
                (availChipW - totalTextW - std::max(0, static_cast<int>(pending.size()) - 1) * chipGap)
                    / static_cast<int>(pending.size()));
        }

        int cx = padX;
        for (auto& p : pending) {
            const int cw = std::max(dp(38.f), p.textW + chipPad);
            if (cx + cw > maxRight + dp(1.f))
                break;
            L.chips.push_back(ChipHit {p.f, RECT {cx, cy, cx + cw, cy + ch}, p.cnt, std::move(p.txt)});
            cx += cw + chipGap;
        }
        y += L.chipBarH + 1;
    }

    L.listAreaRect = {0, y, L.width, y + bodyH};
    L.footerRect = {0, y + bodyH + 1, L.width, L.height};
    return L;
}

void drawKindIcon(ID2D1RenderTarget* rt, Kind kind, bool checked, const D2D1_RECT_F& r,
    ID2D1SolidColorBrush* brush, float s)
{
    if (!rt || !brush)
        return;
    const float stroke = std::max(1.f, std::round(1.35f * s));
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float w = r.right - r.left;
    const float h = r.bottom - r.top;

    switch (kind) {
    case Kind::ListItem: {
        for (int i = -1; i <= 1; ++i) {
            const float y = std::round(cy + static_cast<float>(i) * (h * 0.28f)) + 0.5f;
            rt->DrawLine(D2D1::Point2F(r.left + w * 0.14f, y), D2D1::Point2F(r.right - w * 0.14f, y), brush, stroke);
        }
        break;
    }
    case Kind::TreeItem: {
        const float x0 = r.left + w * 0.25f;
        const float x1 = r.right - w * 0.15f;
        rt->DrawLine(D2D1::Point2F(x0, r.top + h * 0.18f), D2D1::Point2F(x0, r.bottom - h * 0.22f), brush, stroke);
        rt->DrawLine(D2D1::Point2F(x0, cy - h * 0.12f), D2D1::Point2F(x1, cy - h * 0.12f), brush, stroke);
        rt->DrawLine(D2D1::Point2F(x0, r.bottom - h * 0.22f), D2D1::Point2F(x1, r.bottom - h * 0.22f), brush, stroke);
        break;
    }
    case Kind::Tab: {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(r.left + w * 0.12f, r.top + h * 0.22f, r.right - w * 0.12f, r.bottom - h * 0.18f),
            2.5f * s, 2.5f * s);
        rt->DrawRoundedRectangle(rr, brush, stroke);
        rt->DrawLine(D2D1::Point2F(r.left + w * 0.12f, r.top + h * 0.48f),
            D2D1::Point2F(r.right - w * 0.12f, r.top + h * 0.48f), brush, stroke);
        break;
    }
    case Kind::Button: {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(r.left + w * 0.10f, r.top + h * 0.22f, r.right - w * 0.10f, r.bottom - h * 0.22f),
            3.f * s, 3.f * s);
        rt->DrawRoundedRectangle(rr, brush, stroke);
        break;
    }
    case Kind::CheckBox: {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(r.left + w * 0.16f, r.top + h * 0.16f, r.right - w * 0.16f, r.bottom - h * 0.16f),
            2.5f * s, 2.5f * s);
        rt->DrawRoundedRectangle(rr, brush, stroke);
        if (checked) {
            rt->DrawLine(D2D1::Point2F(r.left + w * 0.30f, cy), D2D1::Point2F(cx - w * 0.04f, r.bottom - h * 0.30f),
                brush, stroke);
            rt->DrawLine(D2D1::Point2F(cx - w * 0.04f, r.bottom - h * 0.30f), D2D1::Point2F(r.right - w * 0.28f, r.top + h * 0.30f),
                brush, stroke);
        }
        break;
    }
    case Kind::Link: {
        const float pad = w * 0.22f;
        rt->DrawLine(D2D1::Point2F(r.left + pad, r.bottom - pad), D2D1::Point2F(r.right - pad, r.top + pad), brush, stroke);
        rt->DrawLine(D2D1::Point2F(cx, r.top + pad), D2D1::Point2F(r.right - pad, r.top + pad), brush, stroke);
        rt->DrawLine(D2D1::Point2F(r.right - pad, r.top + pad), D2D1::Point2F(r.right - pad, cy), brush, stroke);
        break;
    }
    case Kind::ComboBox: {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(r.left + w * 0.12f, r.top + h * 0.22f, r.right - w * 0.12f, r.bottom - h * 0.22f),
            2.5f * s, 2.5f * s);
        rt->DrawRoundedRectangle(rr, brush, stroke);
        rt->DrawLine(D2D1::Point2F(cx - w * 0.14f, cy - h * 0.06f), D2D1::Point2F(cx, cy + h * 0.10f), brush, stroke);
        rt->DrawLine(D2D1::Point2F(cx, cy + h * 0.10f), D2D1::Point2F(cx + w * 0.14f, cy - h * 0.06f), brush, stroke);
        break;
    }
    case Kind::Input: {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(r.left + w * 0.10f, r.top + h * 0.22f, r.right - w * 0.10f, r.bottom - h * 0.22f),
            2.5f * s, 2.5f * s);
        rt->DrawRoundedRectangle(rr, brush, stroke);
        const float caretX = std::round(r.left + w * 0.34f) + 0.5f;
        rt->DrawLine(D2D1::Point2F(caretX, r.top + h * 0.35f), D2D1::Point2F(caretX, r.bottom - h * 0.35f), brush, stroke);
        break;
    }
    case Kind::MenuItem:
    case Kind::Other: {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), w * 0.24f, h * 0.24f), brush, stroke);
        break;
    }
    }
}

const wchar_t* footerHintFor(Lang lang, Mode mode, bool elevatedBlocked, const std::vector<Target>& targets,
    const std::vector<Match>& matches, int selectedRow) noexcept
{
    if (elevatedBlocked && matches.empty()) {
        return tr(lang,
            L"Esc \u5173\u95ed",
            L"Esc close",
            L"Esc \u0432\u044b\u0445\u043e\u0434");
    }
    if (!matches.empty() && selectedRow >= 0 && selectedRow < static_cast<int>(matches.size())) {
        const Kind k = targets[matches[static_cast<std::size_t>(selectedRow)].targetIndex].kind;
        switch (k) {
        case Kind::ListItem:
        case Kind::TreeItem:
            if (mode == Mode::Control) {
                return tr(lang,
                    L"Enter \u5b9a\u4f4d \u00b7 Ctrl+Enter \u6253\u5f00 \u00b7 Tab \u641c\u6574\u7a97 \u00b7 Alt+1-8 \u00b7 Esc",
                    L"Enter select \u00b7 Ctrl+Enter open \u00b7 Tab window \u00b7 Alt+1-8 \u00b7 Esc",
                    L"Enter \u0432\u044b\u0431\u0440\u0430\u0442\u044c \u00b7 Ctrl+Enter \u043e\u0442\u043a\u0440. \u00b7 Tab \u043e\u043a\u043d\u043e \u00b7 Alt+1-8 \u00b7 Esc");
            }
            return tr(lang,
                L"Enter \u5b9a\u4f4d \u00b7 Ctrl+Enter \u6253\u5f00 \u00b7 Tab \u7b5b\u9009 \u00b7 Alt+1-8 \u00b7 Esc",
                L"Enter select \u00b7 Ctrl+Enter open \u00b7 Tab filter \u00b7 Alt+1-8 \u00b7 Esc",
                L"Enter \u0432\u044b\u0431\u0440\u0430\u0442\u044c \u00b7 Ctrl+Enter \u043e\u0442\u043a\u0440. \u00b7 Tab \u0444\u0438\u043b\u044c\u0442\u0440 \u00b7 Alt+1-8 \u00b7 Esc");
        case Kind::Tab:
            return tr(lang,
                L"Enter \u5207\u6362\u6807\u7b7e \u00b7 Tab \u7b5b\u9009 \u00b7 Alt+1-8 \u76f4\u8fbe \u00b7 Esc \u5173\u95ed",
                L"Enter switch tab \u00b7 Tab filter \u00b7 Alt+1-8 jump \u00b7 Esc close",
                L"Enter \u0432\u043a\u043b\u0430\u0434\u043a\u0430 \u00b7 Tab \u0444\u0438\u043b\u044c\u0442\u0440 \u00b7 Alt+1-8 \u0432\u044b\u0431\u043e\u0440 \u00b7 Esc \u0432\u044b\u0445\u043e\u0434");
        case Kind::CheckBox:
            return tr(lang,
                L"Enter \u5207\u6362\u5f00\u5173 \u00b7 Tab \u7b5b\u9009 \u00b7 Alt+1-8 \u76f4\u8fbe \u00b7 Esc \u5173\u95ed",
                L"Enter toggle \u00b7 Tab filter \u00b7 Alt+1-8 jump \u00b7 Esc close",
                L"Enter \u043f\u0435\u0440\u0435\u043a\u043b. \u00b7 Tab \u0444\u0438\u043b\u044c\u0442\u0440 \u00b7 Alt+1-8 \u0432\u044b\u0431\u043e\u0440 \u00b7 Esc \u0432\u044b\u0445\u043e\u0434");
        case Kind::Button:
        case Kind::Link:
        case Kind::MenuItem:
            return tr(lang,
                L"Enter \u70b9\u51fb \u00b7 Tab \u7b5b\u9009 \u00b7 Alt+1-8 \u76f4\u8fbe \u00b7 Esc \u5173\u95ed",
                L"Enter click \u00b7 Tab filter \u00b7 Alt+1-8 jump \u00b7 Esc close",
                L"Enter \u043d\u0430\u0436\u0430\u0442\u044c \u00b7 Tab \u0444\u0438\u043b\u044c\u0442\u0440 \u00b7 Alt+1-8 \u0432\u044b\u0431\u043e\u0440 \u00b7 Esc \u0432\u044b\u0445\u043e\u0434");
        case Kind::Input:
            return tr(lang,
                L"Enter \u805a\u7126\u8f93\u5165 \u00b7 Tab \u7b5b\u9009 \u00b7 Alt+1-8 \u76f4\u8fbe \u00b7 Esc \u5173\u95ed",
                L"Enter focus input \u00b7 Tab filter \u00b7 Alt+1-8 jump \u00b7 Esc close",
                L"Enter \u043a \u043f\u043e\u043b\u044e \u00b7 Tab \u0444\u0438\u043b\u044c\u0442\u0440 \u00b7 Alt+1-8 \u0432\u044b\u0431\u043e\u0440 \u00b7 Esc \u0432\u044b\u0445\u043e\u0434");
        case Kind::ComboBox:
        case Kind::Other:
            return tr(lang,
                L"Enter \u805a\u7126 \u00b7 Tab \u7b5b\u9009 \u00b7 Alt+1-8 \u76f4\u8fbe \u00b7 Esc \u5173\u95ed",
                L"Enter focus \u00b7 Tab filter \u00b7 Alt+1-8 jump \u00b7 Esc close",
                L"Enter \u0444\u043e\u043a\u0443\u0441 \u00b7 Tab \u0444\u0438\u043b\u044c\u0442\u0440 \u00b7 Alt+1-8 \u0432\u044b\u0431\u043e\u0440 \u00b7 Esc \u0432\u044b\u0445\u043e\u0434");
        }
    }
    return tr(lang,
        L"Enter \u5b9a\u4f4d \u00b7 Tab \u5207\u6362\u8303\u56f4 \u00b7 Esc \u5173\u95ed",
        L"Enter locate \u00b7 Tab switch scope \u00b7 Esc close",
        L"Enter \u043f\u0435\u0440\u0435\u0445\u043e\u0434 \u00b7 Tab \u043e\u0431\u043b\u0430\u0441\u0442\u044c \u00b7 Esc \u0432\u044b\u0445\u043e\u0434");
}

void paintPopup(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextFormats& fmts,
    const Look& look, UINT dpi, Mode mode, Filter activeFilter, bool scanning, bool elevatedBlocked, bool dwmRounded,
    const std::wstring& query, bool paintEditContent,
    const std::vector<Target>& targets, const std::vector<Match>& matches,
    int selectedRow, int hoverRow, int scrollTop, const PopupLayout& L)
{
    if (!rt || !dwrite)
        return;
    const ResolvedColors c = resolveColors(look);
    const float s = (static_cast<float>(dpi) / 96.f) * look.uiScale;
    const auto dp = [s](float v) -> int { return static_cast<int>(std::lround(v * s)); };
    const int w = L.width;
    const int h = L.height;

    ComPtr<ID2D1SolidColorBrush> brBg, brLayer, brEdge, brDiv, brText, brSub, brFaint, brHover, brTag, brAccent,
        brAccentFill, brAccentText;
    const auto mk = [&](std::uint32_t col, ComPtr<ID2D1SolidColorBrush>& b, float a = 1.f) {
        rt->CreateSolidColorBrush(d2dColor(col, a), b.GetAddressOf());
    };
    mk(c.bg, brBg);
    mk(c.layer, brLayer);
    mk(c.edge, brEdge);
    mk(c.divider, brDiv);
    mk(c.text, brText);
    mk(c.subtext, brSub);
    mk(c.faint, brFaint);
    mk(c.hover, brHover);
    mk(c.tagFill, brTag);
    mk(c.accent, brAccent);
    mk(c.accentFill, brAccentFill);
    mk(c.accentText, brAccentText);

    rt->BeginDraw();
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    rt->Clear(d2dColor(c.bg));

    const float rSmall = look.rounded ? 4.f * s : 0.f;
    const float rRow = look.rounded ? 6.f * s : 0.f;

    // 1. Header: mode pill + optional offscreen edit text + match count + clear button.
    {
        const D2D1_RECT_F pill = D2D1::RectF(static_cast<float>(L.modePillRect.left), static_cast<float>(L.modePillRect.top),
            static_cast<float>(L.modePillRect.right), static_cast<float>(L.modePillRect.bottom));
        rt->FillRoundedRectangle(D2D1::RoundedRect(pill, rSmall, rSmall), brAccentFill.Get());
        const wchar_t* modeText = modePillLabel(mode, look.lang);
        if (fmts.badge) {
            fmts.badge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(modeText, static_cast<UINT32>(wcslen(modeText)), fmts.badge.Get(), pill, brAccentText.Get());
        }

        if (paintEditContent && fmts.edit) {
            const D2D1_RECT_F editRc = D2D1::RectF(static_cast<float>(L.editRect.left), 0.f,
                static_cast<float>(L.editRect.right), static_cast<float>(L.headerH));
            fmts.edit->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            if (!query.empty()) {
                rt->DrawTextW(query.c_str(), static_cast<UINT32>(query.size()), fmts.edit.Get(), editRc, brText.Get());
                // Subtle caret line at end of query text in preview renders.
                const float qW = measureTextWidth(dwrite, fmts.edit.Get(), query);
                const float caretX = std::min(editRc.right - 2.f, editRc.left + qW + 1.f);
                rt->DrawLine(D2D1::Point2F(caretX, static_cast<float>(L.editRect.top) + 2.f * s),
                    D2D1::Point2F(caretX, static_cast<float>(L.editRect.bottom) - 2.f * s),
                    brAccent.Get(), std::max(1.f, std::round(1.5f * s)));
            } else {
                const wchar_t* hint = searchBannerHint(mode, look.lang);
                rt->DrawTextW(hint, static_cast<UINT32>(wcslen(hint)), fmts.edit.Get(), editRc, brFaint.Get());
            }
        }

        const D2D1_RECT_F countRc = D2D1::RectF(static_cast<float>(L.countRect.left), 0.f,
            static_cast<float>(L.countRect.right), static_cast<float>(L.headerH));
        if (fmts.detail) {
            fmts.detail->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            rt->DrawTextW(L.countText.c_str(), static_cast<UINT32>(L.countText.size()), fmts.detail.Get(), countRc, brSub.Get());
        }

        if (L.clearBtnRect.right > L.clearBtnRect.left) {
            const float cx = static_cast<float>(L.clearBtnRect.left + L.clearBtnRect.right) * 0.5f;
            const float cy = static_cast<float>(L.clearBtnRect.top + L.clearBtnRect.bottom) * 0.5f;
            const float d = 4.f * s;
            rt->DrawLine(D2D1::Point2F(cx - d, cy - d), D2D1::Point2F(cx + d, cy + d), brSub.Get(), std::max(1.f, 1.25f * s));
            rt->DrawLine(D2D1::Point2F(cx + d, cy - d), D2D1::Point2F(cx - d, cy + d), brSub.Get(), std::max(1.f, 1.25f * s));
        }
    }

    // Header bottom 1-physical-px divider.
    const float headerLineY = static_cast<float>(L.headerH) + 0.5f;
    rt->DrawLine(D2D1::Point2F(0.f, headerLineY), D2D1::Point2F(static_cast<float>(w), headerLineY), brDiv.Get(), 1.f);

    // 2. Filter chips (Window mode).
    if (!L.chips.empty()) {
        for (const ChipHit& ch : L.chips) {
            const bool active = ch.filter == activeFilter;
            const D2D1_RECT_F cr = D2D1::RectF(static_cast<float>(ch.rect.left), static_cast<float>(ch.rect.top),
                static_cast<float>(ch.rect.right), static_cast<float>(ch.rect.bottom));
            rt->FillRoundedRectangle(D2D1::RoundedRect(cr, rSmall, rSmall),
                active ? brAccentFill.Get() : brTag.Get());
            if (fmts.badge) {
                fmts.badge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawTextW(ch.text.c_str(), static_cast<UINT32>(ch.text.size()), fmts.badge.Get(), cr,
                    active ? brAccentText.Get() : brSub.Get());
            }
        }
        const float chipLineY = static_cast<float>(L.listAreaRect.top) - 0.5f;
        rt->DrawLine(D2D1::Point2F(0.f, chipLineY), D2D1::Point2F(static_cast<float>(w), chipLineY), brDiv.Get(), 1.f);
    }

    // 3. Result list or empty/scanning message.
    if (matches.empty()) {
        const wchar_t* msg = emptyMessageFor(look.lang, mode, scanning, elevatedBlocked);
        const D2D1_RECT_F emptyRc = D2D1::RectF(static_cast<float>(dp(16.f)), static_cast<float>(L.listAreaRect.top),
            static_cast<float>(w - dp(16.f)), static_cast<float>(L.listAreaRect.bottom));
        if (IDWriteTextFormat* noticeFmt = fmts.notice ? fmts.notice.Get() : fmts.detail.Get()) {
            noticeFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(msg, static_cast<UINT32>(wcslen(msg)), noticeFmt, emptyRc, brSub.Get());
        }
    } else {
        const int padX = dp(6.f);
        const int total = static_cast<int>(matches.size());
        const bool hasScroll = total > kMaxVisibleRows;
        const int rightLimit = w - padX - (hasScroll ? dp(8.f) : 0);

        for (int vis = 0; vis < kMaxVisibleRows; ++vis) {
            const int i = scrollTop + vis;
            if (i >= total)
                break;
            const Match& m = matches[static_cast<std::size_t>(i)];
            const Target& t = targets[m.targetIndex];
            const bool isSel = (i == selectedRow);
            const bool isHov = (i == hoverRow && !isSel);

            const float top = static_cast<float>(L.listAreaRect.top + L.listPadV + vis * L.rowH);
            const float bot = top + static_cast<float>(L.rowH - dp(2.f));
            const D2D1_RECT_F rowRc = D2D1::RectF(static_cast<float>(padX), top, static_cast<float>(rightLimit), bot);

            if (isSel || isHov)
                rt->FillRoundedRectangle(D2D1::RoundedRect(rowRc, rRow, rRow), brHover.Get());
            if (isSel) {
                const float barW = std::max(2.f, std::round(3.f * s));
                const D2D1_RECT_F bar = D2D1::RectF(rowRc.left + 2.f * s, top + 7.f * s,
                    rowRc.left + 2.f * s + barW, bot - 7.f * s);
                rt->FillRoundedRectangle(D2D1::RoundedRect(bar, barW * 0.5f, barW * 0.5f), brAccent.Get());
            }

            // Kind icon.
            const float iconSize = 15.f * s;
            const float iconX = rowRc.left + 12.f * s;
            const float iconY = (top + bot - iconSize) * 0.5f;
            drawKindIcon(rt, t.kind, t.checked,
                D2D1::RectF(iconX, iconY, iconX + iconSize, iconY + iconSize),
                isSel ? brAccent.Get() : brSub.Get(), s);

            // Far-right Alt+1..8 quick-pick index column (aligned cleanly across all visible rows).
            float textRight = rowRc.right - 8.f * s;
            if (fmts.index) {
                const float idxW = 12.f * s;
                const wchar_t digit = static_cast<wchar_t>(L'1' + vis);
                const D2D1_RECT_F idxRc = D2D1::RectF(textRight - idxW, top, textRight, bot);
                fmts.index->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                rt->DrawTextW(&digit, 1, fmts.index.Get(), idxRc, brFaint.Get());
                textRight = idxRc.left - 6.f * s;
            }

            // Right badge (toggle state, access key, kind tag in Window mode, or current indicator).
            std::wstring rightTag;
            if (t.hasToggle) {
                rightTag = t.checked
                    ? tr(look.lang, L"\u5df2\u52fe\u9009", L"On", L"\u0412\u043a\u043b")
                    : tr(look.lang, L"\u672a\u52fe\u9009", L"Off", L"\u0412\u044b\u043a\u043b");
            } else if (!t.shortcut.empty() && t.shortcut.size() <= 12) {
                rightTag = t.shortcut;
            } else if (mode == Mode::Window) {
                rightTag = kindLabel(t.kind, look.lang);
            } else if (t.selected) {
                rightTag = tr(look.lang, L"\u5f53\u524d", L"Current", L"\u0422\u0435\u043a.");
            }

            if (!rightTag.empty() && fmts.badge) {
                const float measuredTagW = measureTextWidth(dwrite, fmts.badge.Get(), rightTag);
                const float tagW = std::clamp(measuredTagW + 14.f * s, 30.f * s, 96.f * s);
                const float tagH = 20.f * s;
                const D2D1_RECT_F tagRc = D2D1::RectF(textRight - tagW, (top + bot - tagH) * 0.5f,
                    textRight, (top + bot + tagH) * 0.5f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(tagRc, rSmall, rSmall), brTag.Get());
                fmts.badge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawTextW(rightTag.c_str(), static_cast<UINT32>(rightTag.size()), fmts.badge.Get(), tagRc,
                    (t.hasToggle && t.checked) ? brAccent.Get() : brSub.Get());
                textRight = tagRc.left - 8.f * s;
            }

            // Primary name + optional dynamic-width detail with exact UTF-16 match highlighting.
            const float textLeft = iconX + iconSize + 10.f * s;
            const float availW = std::max(40.f * s, textRight - textLeft);
            const bool hasDetail = !t.detail.empty();
            float detW = 0.f;
            float nameW = availW;
            if (hasDetail) {
                const float gap = 8.f * s;
                const float rawDetW = measureTextWidth(dwrite, fmts.detail.Get(), t.detail);
                detW = std::min(rawDetW + 2.f * s, availW * 0.36f);
                nameW = std::max(40.f * s, availW - detW - gap);
            }

            if (fmts.name) {
                fmts.name->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                ComPtr<IDWriteTextLayout> layout;
                if (SUCCEEDED(dwrite->CreateTextLayout(t.name.c_str(), static_cast<UINT32>(t.name.size()),
                        fmts.name.Get(), nameW, bot - top, &layout)) && layout) {
                    for (const Span& sp : m.nameSpans) {
                        const DWRITE_TEXT_RANGE trSpan {static_cast<UINT32>(sp.start), static_cast<UINT32>(sp.length)};
                        layout->SetDrawingEffect(brAccent.Get(), trSpan);
                        layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, trSpan);
                    }
                    rt->DrawTextLayout(D2D1::Point2F(textLeft, top), layout.Get(), brText.Get());
                }
            }

            if (hasDetail && detW > 10.f && fmts.detail) {
                fmts.detail->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                const float detLeft = textRight - detW;
                ComPtr<IDWriteTextLayout> layout;
                if (SUCCEEDED(dwrite->CreateTextLayout(t.detail.c_str(), static_cast<UINT32>(t.detail.size()),
                        fmts.detail.Get(), detW, bot - top, &layout)) && layout) {
                    for (const Span& sp : m.detailSpans) {
                        const DWRITE_TEXT_RANGE trSpan {static_cast<UINT32>(sp.start), static_cast<UINT32>(sp.length)};
                        layout->SetDrawingEffect(brAccent.Get(), trSpan);
                        layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, trSpan);
                    }
                    rt->DrawTextLayout(D2D1::Point2F(detLeft, top), layout.Get(), brSub.Get());
                }
            }
        }

        // Thin pixel-aligned scrollbar thumb.
        if (hasScroll) {
            const float trackTop = static_cast<float>(L.listAreaRect.top + L.listPadV);
            const float trackH = static_cast<float>(L.listAreaRect.bottom - L.listAreaRect.top - L.listPadV * 2);
            const float thumbH = std::max(18.f * s, trackH * static_cast<float>(kMaxVisibleRows) / static_cast<float>(total));
            const float maxScroll = static_cast<float>(total - kMaxVisibleRows);
            const float thumbY = trackTop + (trackH - thumbH) * (static_cast<float>(scrollTop) / maxScroll);
            const float sbW = std::max(3.f, std::round(3.5f * s));
            const float sbX = static_cast<float>(w) - sbW - 3.f * s;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sbX, thumbY, sbX + sbW, thumbY + thumbH),
                                         sbW * 0.5f, sbW * 0.5f),
                brFaint.Get());
        }
    }

    // 4. Footer bar with context-sensitive action hint.
    const float footerLineY = static_cast<float>(L.footerRect.top) - 0.5f;
    rt->DrawLine(D2D1::Point2F(0.f, footerLineY), D2D1::Point2F(static_cast<float>(w), footerLineY), brDiv.Get(), 1.f);

    const wchar_t* footerHint = footerHintFor(look.lang, mode, elevatedBlocked, targets, matches, selectedRow);
    if (fmts.footer) {
        fmts.footer->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        const D2D1_RECT_F fRc = D2D1::RectF(static_cast<float>(dp(10.f)), static_cast<float>(L.footerRect.top),
            static_cast<float>(w - dp(10.f)), static_cast<float>(L.footerRect.bottom));
        rt->DrawTextW(footerHint, static_cast<UINT32>(wcslen(footerHint)), fmts.footer.Get(), fRc, brFaint.Get());
    }

    // On Windows 10 (no DWM border) or offscreen preview renders, draw a crisp 1-physical-px outer border.
    if (!dwmRounded) {
        rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, static_cast<float>(w) - 0.5f, static_cast<float>(h) - 0.5f),
            brEdge.Get(), 1.f);
    }

    rt->EndDraw();
}

} // namespace

std::uint32_t parseArgb(std::string_view hex) noexcept
{
    if (!hex.empty() && hex.front() == '#')
        hex.remove_prefix(1);
    if (hex.size() != 6 && hex.size() != 8)
        return 0;
    std::uint32_t val = 0;
    for (const char c : hex) {
        std::uint32_t d = 0;
        if (c >= '0' && c <= '9')
            d = static_cast<std::uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = static_cast<std::uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            d = static_cast<std::uint32_t>(c - 'A' + 10);
        else
            return 0;
        val = (val << 4) | d;
    }
    return hex.size() == 6 ? (0xFF000000u | val) : val;
}

RenderedImage renderPopupSnapshot(const PopupSnapshot& snap)
{
    RenderedImage out;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) || !d2d)
        return out;
    if (FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))) || !dwrite)
        return out;

    const float s = (static_cast<float>(snap.dpi) / 96.f) * snap.look.uiScale;
    TextFormats fmts;
    buildTextFormats(dwrite.Get(), snap.look, s, fmts);

    const PopupLayout L = computePopupLayout(snap.look, snap.dpi, snap.mode, snap.scanning, snap.elevatedBlocked,
        snap.query, snap.targets, snap.matches, snap.selectedRow, dwrite.Get(), fmts);
    if (L.width <= 0 || L.height <= 0)
        return out;

    out.width = L.width;
    out.height = L.height;
    out.modePillRect = L.modePillRect;
    out.editRect = L.editRect;
    out.emptyTextClipped = L.emptyTextClipped;
    for (const ChipHit& ch : L.chips)
        out.chipRects.push_back(ch.rect);

    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = L.width;
    bmi.bmiHeader.biHeight = -L.height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    const HDC screenDc = ::GetDC(nullptr);
    const HDC memDc = ::CreateCompatibleDC(screenDc);
    const HBITMAP dib = ::CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (screenDc)
        ::ReleaseDC(nullptr, screenDc);
    if (!memDc || !dib || !bits) {
        if (dib)
            ::DeleteObject(dib);
        if (memDc)
            ::DeleteDC(memDc);
        return {};
    }
    const HGDIOBJ old = ::SelectObject(memDc, dib);

    const RECT rc {0, 0, L.width, L.height};
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.f, 96.f);
    ComPtr<ID2D1DCRenderTarget> rt;
    if (SUCCEEDED(d2d->CreateDCRenderTarget(&props, &rt)) && rt && SUCCEEDED(rt->BindDC(memDc, &rc))) {
        paintPopup(rt.Get(), dwrite.Get(), fmts, snap.look, snap.dpi, snap.mode, snap.filter, snap.scanning,
            snap.elevatedBlocked, false /*draw border in offscreen preview*/, snap.query, true /*paint edit text*/,
            snap.targets, snap.matches, snap.selectedRow, snap.hoverRow, snap.scrollTop, L);
        const std::size_t bytes = static_cast<std::size_t>(L.width) * static_cast<std::size_t>(L.height) * 4u;
        out.bgra.resize(bytes);
        std::memcpy(out.bgra.data(), bits, bytes);
        for (std::size_t i = 3; i < bytes; i += 4)
            out.bgra[i] = 0xFF;
    }

    ::SelectObject(memDc, old);
    ::DeleteObject(dib);
    ::DeleteDC(memDc);
    return out;
}

struct PopupController::Impl {
    Callbacks callbacks;
    UiaWorker worker;
    HighlightMark mark;

    std::mutex queueMutex;
    std::vector<std::function<void()>> queue;
    std::atomic<bool> quitting {false};
    std::thread thread;

    // UI-thread state:
    HWND hwnd = nullptr;
    HWND edit = nullptr;
    HFONT editFont = nullptr;
    HBRUSH editBgBrush = nullptr;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    TextFormats fmts;
    UINT dpi = 96;
    bool dwmRoundedSupported = false;

    Look look;
    bool visible = false;
    bool scanning = false;
    bool elevatedBlocked = false;
    bool settingEditText = false;
    std::unique_ptr<wsplugin::Working> workingGuard;

    // Session state:
    std::uint64_t generation = 0;
    Mode mode = Mode::Window;
    Filter filter = Filter::All;
    HWND targetRoot = nullptr;
    HWND targetControl = nullptr;
    RECT anchorBounds {};
    RECT windowBounds {};
    std::wstring windowTitle;
    std::optional<TypedTrigger> initialTrigger;
    std::vector<KeyStroke> bufferedKeys;

    std::vector<Target> targets;
    std::vector<Match> matches;
    int selectedRow = 0;
    int hoverRow = -1;
    int scrollTop = 0;

    PopupLayout layout;

    explicit Impl(Callbacks cb)
        : callbacks(std::move(cb))
    {
        std::promise<void> ready;
        auto fut = ready.get_future();
        thread = std::thread([this, &ready] {
            try {
                uiMain(ready);
            } catch (...) {
                try {
                    ready.set_value();
                } catch (...) {
                }
            }
        });
        fut.wait();
    }

    ~Impl()
    {
        quitting.store(true);
        if (hwnd)
            ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
        if (thread.joinable())
            thread.join();
    }

    void post(std::function<void()> fn)
    {
        if (quitting.load())
            return;
        {
            const std::lock_guard lock(queueMutex);
            queue.push_back(std::move(fn));
        }
        if (hwnd)
            ::PostMessageW(hwnd, kMsgInvoke, 0, 0);
    }

    void drainQueue()
    {
        std::vector<std::function<void()>> batch;
        {
            const std::lock_guard lock(queueMutex);
            batch.swap(queue);
        }
        for (auto& fn : batch) {
            if (fn)
                fn();
        }
    }

    float scale() const noexcept
    {
        return (static_cast<float>(dpi) / 96.f) * look.uiScale;
    }

    void uiMain(std::promise<void>& ready)
    {
        const HINSTANCE inst = ::GetModuleHandleW(nullptr);
        WNDCLASSEXW wc {sizeof wc};
        wc.lpfnWndProc = &Impl::wndProc;
        wc.hInstance = inst;
        wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kPopupClass;
        ::RegisterClassExW(&wc);

        ::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
        ::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));

        hwnd = ::CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            kPopupClass, L"",
            WS_POPUP | WS_CLIPCHILDREN,
            0, 0, 436, 120,
            nullptr, nullptr, inst, this);

        if (hwnd) {
            edit = ::CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_LEFT,
                0, 0, 100, 24,
                hwnd, reinterpret_cast<HMENU>(101), inst, nullptr);
            if (edit) {
                ::SetWindowSubclass(edit, &Impl::editProc, kEditSubclassId, reinterpret_cast<DWORD_PTR>(this));
                updateEditBanner();
            }
            applyDwmStyle();
            rebuildFonts();
            rebuildEditBrush();
        }

        ready.set_value();

        MSG msg;
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }

        mark.hide();
        workingGuard.reset();
        if (edit)
            ::RemoveWindowSubclass(edit, &Impl::editProc, kEditSubclassId);
        if (editFont)
            ::DeleteObject(editFont);
        if (editBgBrush)
            ::DeleteObject(editBgBrush);
        fmts = {};
        dwrite.Reset();
        d2d.Reset();
        hwnd = nullptr;
        edit = nullptr;
    }

    void applyDwmStyle()
    {
        if (!hwnd)
            return;
        const ResolvedColors c = resolveColors(look);
        const BOOL dark = look.dark ? TRUE : FALSE;
        ::DwmSetWindowAttribute(hwnd, kDwmDarkMode, &dark, sizeof dark);

        const int corner = look.rounded ? 2 /*DWMWCP_ROUND*/ : 1 /*DWMWCP_DONOTROUND*/;
        dwmRoundedSupported = SUCCEEDED(::DwmSetWindowAttribute(hwnd, kDwmCornerPref, &corner, sizeof corner));
        const COLORREF border = rgbOf(c.edge);
        ::DwmSetWindowAttribute(hwnd, kDwmBorderColor, &border, sizeof border);
    }

    void rebuildEditBrush()
    {
        if (editBgBrush) {
            ::DeleteObject(editBgBrush);
            editBgBrush = nullptr;
        }
        const ResolvedColors c = resolveColors(look);
        editBgBrush = ::CreateSolidBrush(rgbOf(c.bg));
    }

    void rebuildFonts()
    {
        const float s = scale();
        const wchar_t* fam = look.fontFamily.empty() ? defaultFontFamily(look.lang) : look.fontFamily.c_str();
        if (editFont) {
            ::DeleteObject(editFont);
            editFont = nullptr;
        }
        editFont = ::CreateFontW(
            -std::max(11, static_cast<int>(std::lround(14.f * s))),
            0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, fam);
        if (edit && editFont)
            ::SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(editFont), TRUE);

        buildTextFormats(dwrite.Get(), look, s, fmts);
    }

    void updateEditBanner()
    {
        if (!edit)
            return;
        ::SendMessageW(edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(searchBannerHint(mode, look.lang)));
    }

    std::wstring currentQuery() const
    {
        if (!edit)
            return {};
        const int len = ::GetWindowTextLengthW(edit);
        if (len <= 0)
            return {};
        std::wstring s(static_cast<std::size_t>(len) + 1, L'\0');
        const int got = ::GetWindowTextW(edit, s.data(), len + 1);
        s.resize(static_cast<std::size_t>(std::max(0, got)));
        return s;
    }

    void setEditText(const std::wstring& text)
    {
        if (!edit)
            return;
        settingEditText = true;
        ::SetWindowTextW(edit, text.c_str());
        const int end = static_cast<int>(text.size());
        ::SendMessageW(edit, EM_SETSEL, static_cast<WPARAM>(end), static_cast<LPARAM>(end));
        settingEditText = false;
    }

    void layoutWindow(bool reposition)
    {
        if (!hwnd)
            return;
        const HMONITOR mon = targetRoot && ::IsWindow(targetRoot)
            ? ::MonitorFromWindow(targetRoot, MONITOR_DEFAULTTONEAREST)
            : ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        const UINT newDpi = dpiForMonitor(mon);
        if (newDpi != dpi) {
            dpi = newDpi;
            rebuildFonts();
        }

        layout = computePopupLayout(look, dpi, mode, scanning, elevatedBlocked, currentQuery(), targets, matches, selectedRow,
            dwrite.Get(), fmts);

        MONITORINFO mi {sizeof mi};
        RECT work {0, 0, 1920, 1080};
        if (::GetMonitorInfoW(mon, &mi))
            work = mi.rcWork;

        RECT rect {};
        if (reposition || !visible) {
            rect = computePopupRect(mode, anchorBounds, windowBounds, work, layout.width, layout.height);
        } else {
            ::GetWindowRect(hwnd, &rect);
            const int bottomAnchor = rect.bottom;
            rect.right = rect.left + layout.width;
            // When anchored above the list bottom, keep bottom edge stable as rows shrink/grow.
            if (mode == Mode::Control && anchorBounds.bottom > anchorBounds.top && rect.top < anchorBounds.bottom) {
                rect.top = std::max<int>(work.top, bottomAnchor - layout.height);
                rect.bottom = rect.top + layout.height;
            } else {
                rect.bottom = rect.top + layout.height;
                if (rect.bottom > work.bottom) {
                    rect.bottom = work.bottom;
                    rect.top = std::max<int>(work.top, rect.bottom - layout.height);
                }
            }
            if (rect.right > work.right) {
                rect.right = work.right;
                rect.left = std::max<int>(work.left, rect.right - layout.width);
            }
        }

        ::SetWindowPos(hwnd, HWND_TOPMOST, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
            SWP_NOACTIVATE | SWP_NOOWNERZORDER);

        if (edit) {
            ::MoveWindow(edit, layout.editRect.left, layout.editRect.top,
                layout.editRect.right - layout.editRect.left, layout.editRect.bottom - layout.editRect.top, TRUE);
        }
        ::InvalidateRect(hwnd, nullptr, FALSE);
    }

    void refilter(bool preserveSelection)
    {
        const std::size_t prevTarget = (preserveSelection && selectedRow >= 0 && selectedRow < static_cast<int>(matches.size()))
            ? matches[static_cast<std::size_t>(selectedRow)].targetIndex
            : static_cast<std::size_t>(-1);

        const std::wstring q = currentQuery();
        matches = filterTargets(targets, q, filter, 400);
        hoverRow = -1;

        selectedRow = 0;
        if (prevTarget != static_cast<std::size_t>(-1)) {
            for (int i = 0; i < static_cast<int>(matches.size()); ++i) {
                if (matches[static_cast<std::size_t>(i)].targetIndex == prevTarget) {
                    selectedRow = i;
                    break;
                }
            }
        } else if (q.empty()) {
            // Empty query: default highlight to the control's currently selected item.
            for (int i = 0; i < static_cast<int>(matches.size()); ++i) {
                if (targets[matches[static_cast<std::size_t>(i)].targetIndex].selected) {
                    selectedRow = i;
                    break;
                }
            }
        }
        ensureSelectedVisible();
        layoutWindow(false);
        schedulePreview();
    }

    void ensureSelectedVisible()
    {
        const int total = static_cast<int>(matches.size());
        if (total <= 0) {
            selectedRow = 0;
            scrollTop = 0;
            return;
        }
        selectedRow = std::clamp(selectedRow, 0, total - 1);
        if (selectedRow < scrollTop)
            scrollTop = selectedRow;
        else if (selectedRow >= scrollTop + kMaxVisibleRows)
            scrollTop = selectedRow - kMaxVisibleRows + 1;
        scrollTop = std::clamp(scrollTop, 0, std::max(0, total - kMaxVisibleRows));
    }

    void moveSelection(int delta, bool wrap)
    {
        const int total = static_cast<int>(matches.size());
        if (total <= 0)
            return;
        int next = selectedRow + delta;
        if (wrap) {
            next %= total;
            if (next < 0)
                next += total;
        } else {
            next = std::clamp(next, 0, total - 1);
        }
        if (next != selectedRow) {
            selectedRow = next;
            ensureSelectedVisible();
            layout = computePopupLayout(look, dpi, mode, scanning, elevatedBlocked, currentQuery(), targets, matches, selectedRow,
                dwrite.Get(), fmts);
            ::InvalidateRect(hwnd, nullptr, FALSE);
            schedulePreview();
        }
    }

    void schedulePreview()
    {
        if (!hwnd || !visible)
            return;
        ::KillTimer(hwnd, kPreviewTimerId);
        if (matches.empty() || selectedRow < 0 || selectedRow >= static_cast<int>(matches.size())) {
            mark.hide();
            return;
        }
        ::SetTimer(hwnd, kPreviewTimerId, kPreviewDebounceMs, nullptr);
    }

    void runPreviewNow()
    {
        if (!visible || matches.empty()) {
            mark.hide();
            return;
        }
        const int idx = (hoverRow >= 0 && hoverRow < static_cast<int>(matches.size())) ? hoverRow : selectedRow;
        if (idx < 0 || idx >= static_cast<int>(matches.size())) {
            mark.hide();
            return;
        }
        const std::size_t targetIdx = matches[static_cast<std::size_t>(idx)].targetIndex;
        const Kind kind = targets[targetIdx].kind;
        const bool applySel = (mode == Mode::Control) || (kind == Kind::ListItem || kind == Kind::TreeItem);
        const std::uint64_t gen = generation;
        worker.previewItem(gen, targetIdx, applySel, [this](std::uint64_t doneGen, std::optional<RECT> bounds) {
            post([this, doneGen, bounds] {
                if (!visible || doneGen != generation)
                    return;
                if (look.highlight && bounds && targetRoot && ::IsWindow(targetRoot)) {
                    const ResolvedColors c = resolveColors(look);
                    mark.show(*bounds, targetRoot, c.accent, look.rounded);
                } else {
                    mark.hide();
                }
            });
        });
    }

    void beginOpen(Mode openMode, HWND root, HWND control, std::optional<TypedTrigger> trigger)
    {
        if (!hwnd || !root || !::IsWindow(root))
            return;
        workingGuard = std::make_unique<wsplugin::Working>();
        mark.hide();
        ::KillTimer(hwnd, kPreviewTimerId);

        generation = worker.nextGeneration();
        mode = openMode;
        filter = Filter::All;
        targetRoot = root;
        targetControl = control;
        initialTrigger = std::move(trigger);
        bufferedKeys.clear();
        targets.clear();
        matches.clear();
        selectedRow = 0;
        hoverRow = -1;
        scrollTop = 0;
        scanning = true;
        elevatedBlocked = false;

        ::GetWindowRect(root, &windowBounds);
        if (control && ::IsWindow(control))
            ::GetWindowRect(control, &anchorBounds);
        else
            anchorBounds = windowBounds;

        updateEditBanner();
        setEditText(initialTrigger ? initialTrigger->text : std::wstring {});

        // For hotkey Window mode, show immediately with "Scanning..." state so it feels instant;
        // for blind List typing, gracefully give back all captured keys if the list is empty/huge.
        if (openMode == Mode::Window)
            revealPopup(true);

        const std::uint64_t gen = generation;
        auto onScanDone = [this](ScanResult result) {
            post([this, result = std::move(result)]() mutable {
                if (result.generation != generation)
                    return;
                scanning = false;
                elevatedBlocked = result.elevatedBlocked;
                anchorBounds = result.anchorBounds;
                windowBounds = result.windowBounds;
                windowTitle = std::move(result.windowTitle);
                if (elevatedBlocked && callbacks.log)
                    callbacks.log("info", "scan: target window runs as administrator (UIPI blocked)");

                // Blind list typing on an empty, hung, or massive virtual list -> replay ALL captured keys.
                if (result.mode == Mode::Control && initialTrigger && (result.failed || result.skippedHuge || result.targets.empty())) {
                    const HWND giveRoot = initialTrigger->root;
                    const HWND giveCtrl = initialTrigger->control;
                    std::vector<KeyStroke> replay;
                    replay.reserve(1 + bufferedKeys.size());
                    replay.push_back(initialTrigger->key);
                    replay.insert(replay.end(), bufferedKeys.begin(), bufferedKeys.end());
                    hidePopup(true);
                    if (callbacks.giveBackKeys)
                        callbacks.giveBackKeys(giveRoot, giveCtrl, replay);
                    return;
                }

                targets = std::move(result.targets);
                refilter(false);
                if (!visible)
                    revealPopup(true);
                else
                    layoutWindow(true);
                runPreviewNow();
            });
        };

        if (openMode == Mode::Control && control)
            worker.scanControl(root, control, gen, std::move(onScanDone));
        else
            worker.scanWindow(root, control, gen, std::move(onScanDone));
    }

    void revealPopup(bool reposition)
    {
        if (!hwnd)
            return;
        applyDwmStyle();
        layoutWindow(reposition);

        // Cloak before show -> paint -> uncloak so no white/black frame flashes.
        const BOOL cloak = TRUE;
        ::DwmSetWindowAttribute(hwnd, kDwmCloak, &cloak, sizeof cloak);
        ::ShowWindow(hwnd, SW_SHOW);
        ::UpdateWindow(hwnd);
        const BOOL uncloak = FALSE;
        ::DwmSetWindowAttribute(hwnd, kDwmCloak, &uncloak, sizeof uncloak);

        visible = true;
        bringToFrontSafe(hwnd);
        if (edit) {
            ::SetFocus(edit);
            const int end = ::GetWindowTextLengthW(edit);
            ::SendMessageW(edit, EM_SETSEL, static_cast<WPARAM>(end), static_cast<LPARAM>(end));
        }
        if (callbacks.popupStateChanged)
            callbacks.popupStateChanged(true);
    }

    void hidePopup(bool restoreForeground)
    {
        if (!hwnd)
            return;
        ::KillTimer(hwnd, kPreviewTimerId);
        mark.hide();
        const HWND back = targetRoot;
        const bool wasVisible = visible;
        visible = false;
        scanning = false;
        elevatedBlocked = false;
        initialTrigger.reset();
        bufferedKeys.clear();
        generation = worker.nextGeneration();
        worker.clearSession();

        if (wasVisible)
            ::ShowWindow(hwnd, SW_HIDE);
        if (restoreForeground && back && ::IsWindow(back))
            ::SetForegroundWindow(back);
        if (callbacks.popupStateChanged)
            callbacks.popupStateChanged(false);
        workingGuard.reset();
    }

    void switchModeOrFilter()
    {
        if (!visible || elevatedBlocked || !targetRoot || !::IsWindow(targetRoot))
            return;
        if (mode == Mode::Control) {
            // Upgrade Control mode -> Window mode while preserving the typed query!
            const std::wstring keepQuery = currentQuery();
            initialTrigger.reset();
            bufferedKeys.clear();
            generation = worker.nextGeneration();
            mode = Mode::Window;
            filter = Filter::All;
            scanning = true;
            updateEditBanner();
            layoutWindow(true);
            const std::uint64_t gen = generation;
            worker.scanWindow(targetRoot, targetControl, gen, [this, keepQuery](ScanResult result) {
                post([this, result = std::move(result), keepQuery]() mutable {
                    if (result.generation != generation || !visible)
                        return;
                    scanning = false;
                    windowBounds = result.windowBounds;
                    windowTitle = std::move(result.windowTitle);
                    targets = std::move(result.targets);
                    if (currentQuery() != keepQuery)
                        setEditText(keepQuery);
                    refilter(false);
                    layoutWindow(true);
                    runPreviewNow();
                });
            });
            return;
        }
        // In Window mode: cycle available filter chips (or back to Control mode if one chip).
        if (layout.chips.size() >= 2) {
            for (std::size_t i = 0; i < layout.chips.size(); ++i) {
                if (layout.chips[i].filter == filter) {
                    filter = layout.chips[(i + 1) % layout.chips.size()].filter;
                    refilter(false);
                    return;
                }
            }
            filter = layout.chips.front().filter;
            refilter(false);
        } else if (targetControl && ::IsWindow(targetControl)) {
            const std::wstring keepQuery = currentQuery();
            generation = worker.nextGeneration();
            mode = Mode::Control;
            filter = Filter::All;
            scanning = true;
            updateEditBanner();
            const std::uint64_t gen = generation;
            worker.scanControl(targetRoot, targetControl, gen, [this, keepQuery](ScanResult result) {
                post([this, result = std::move(result), keepQuery]() mutable {
                    if (result.generation != generation || !visible)
                        return;
                    scanning = false;
                    targets = std::move(result.targets);
                    if (currentQuery() != keepQuery)
                        setEditText(keepQuery);
                    refilter(false);
                    layoutWindow(true);
                    runPreviewNow();
                });
            });
        }
    }

    void confirmRow(int row, bool secondary)
    {
        if (!visible || row < 0 || row >= static_cast<int>(matches.size())) {
            hidePopup(true);
            return;
        }
        const std::size_t targetIdx = matches[static_cast<std::size_t>(row)].targetIndex;
        const std::uint64_t gen = generation;
        const HWND back = targetRoot;

        ::KillTimer(hwnd, kPreviewTimerId);
        mark.hide();
        visible = false;
        scanning = false;
        elevatedBlocked = false;
        initialTrigger.reset();
        bufferedKeys.clear();
        ::ShowWindow(hwnd, SW_HIDE);
        if (back && ::IsWindow(back))
            ::SetForegroundWindow(back);

        // Execute the action BEFORE clearing session!
        worker.executeItem(gen, targetIdx, secondary, [this](std::uint64_t, ActionOutcome) {
            post([this] {
                if (!visible) {
                    worker.clearSession();
                    if (callbacks.popupStateChanged)
                        callbacks.popupStateChanged(false);
                    workingGuard.reset();
                }
            });
        });
    }

    int rowAtPoint(POINT pt) const noexcept
    {
        if (!::PtInRect(&layout.listAreaRect, pt) || matches.empty())
            return -1;
        const int rel = pt.y - (layout.listAreaRect.top + layout.listPadV);
        if (rel < 0 || layout.rowH <= 0)
            return -1;
        const int idx = scrollTop + rel / layout.rowH;
        return idx >= 0 && idx < static_cast<int>(matches.size()) ? idx : -1;
    }

    void paint(HDC hdc)
    {
        if (!hwnd || !d2d || !dwrite)
            return;
        RECT rc {};
        ::GetClientRect(hwnd, &rc);
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0)
            return;

        BITMAPINFO bmi {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        const HDC memDc = ::CreateCompatibleDC(hdc);
        const HBITMAP dib = ::CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!memDc || !dib) {
            if (dib)
                ::DeleteObject(dib);
            if (memDc)
                ::DeleteDC(memDc);
            return;
        }
        const HGDIOBJ old = ::SelectObject(memDc, dib);

        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.f, 96.f);
        ComPtr<ID2D1DCRenderTarget> rt;
        if (SUCCEEDED(d2d->CreateDCRenderTarget(&props, &rt)) && rt && SUCCEEDED(rt->BindDC(memDc, &rc))) {
            PopupLayout cur = layout;
            cur.width = w;
            cur.height = h;
            paintPopup(rt.Get(), dwrite.Get(), fmts, look, dpi, mode, filter, scanning, elevatedBlocked, dwmRoundedSupported,
                currentQuery(), false /*live Win32 EDIT paints itself*/,
                targets, matches, selectedRow, hoverRow, scrollTop, cur);
        }

        ::BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
        ::SelectObject(memDc, old);
        ::DeleteObject(dib);
        ::DeleteDC(memDc);
    }

    static LRESULT CALLBACK editProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data)
    {
        auto* self = reinterpret_cast<Impl*>(data);
        if (!self)
            return ::DefSubclassProc(hw, msg, wp, lp);

        if (msg == WM_KEYDOWN) {
            const bool ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            switch (wp) {
            case VK_UP:
                self->moveSelection(-1, true);
                return 0;
            case VK_DOWN:
                self->moveSelection(1, true);
                return 0;
            case VK_PRIOR:
                self->moveSelection(-kMaxVisibleRows, false);
                return 0;
            case VK_NEXT:
                self->moveSelection(kMaxVisibleRows, false);
                return 0;
            case VK_F3:
                self->moveSelection(shift ? -1 : 1, true);
                return 0;
            case 'P':
                if (ctrl) {
                    self->moveSelection(-1, true);
                    return 0;
                }
                break;
            case 'N':
                if (ctrl) {
                    self->moveSelection(1, true);
                    return 0;
                }
                break;
            case VK_TAB:
                self->switchModeOrFilter();
                return 0;
            case VK_RETURN:
                self->confirmRow(self->selectedRow, ctrl);
                return 0;
            case VK_ESCAPE:
                self->hidePopup(true);
                return 0;
            default:
                break;
            }
        } else if (msg == WM_SYSKEYDOWN) {
            if (wp >= '1' && wp <= '8') {
                const int vis = static_cast<int>(wp - '1');
                const int row = self->scrollTop + vis;
                if (row >= 0 && row < static_cast<int>(self->matches.size())) {
                    const bool ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
                    self->confirmRow(row, ctrl);
                    return 0;
                }
            }
        } else if (msg == WM_SYSCHAR) {
            if (wp >= L'1' && wp <= L'8')
                return 0; // silence menu beep on Alt+1..8
        } else if (msg == WM_CHAR) {
            if (wp == L'\r' || wp == L'\n' || wp == L'\t' || wp == 0x1B)
                return 0; // silence Edit beep
        }
        return ::DefSubclassProc(hw, msg, wp, lp);
    }

    static LRESULT CALLBACK wndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp)
    {
        Impl* self = reinterpret_cast<Impl*>(::GetWindowLongPtrW(hw, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
            self = reinterpret_cast<Impl*>(cs->lpCreateParams);
            ::SetWindowLongPtrW(hw, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return TRUE;
        }
        if (!self)
            return ::DefWindowProcW(hw, msg, wp, lp);

        switch (msg) {
        case kMsgInvoke:
            self->drainQueue();
            return 0;
        case WM_CLOSE:
            self->hidePopup(false);
            ::DestroyWindow(hw);
            return 0;
        case WM_DESTROY:
            ::PostQuitMessage(0);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps {};
            const HDC dc = ::BeginPaint(hw, &ps);
            self->paint(dc);
            ::EndPaint(hw, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            const HDC dc = reinterpret_cast<HDC>(wp);
            const ResolvedColors c = resolveColors(self->look);
            ::SetTextColor(dc, rgbOf(c.text));
            ::SetBkColor(dc, rgbOf(c.bg));
            return reinterpret_cast<LRESULT>(self->editBgBrush);
        }
        case WM_COMMAND:
            if (HIWORD(wp) == EN_CHANGE && reinterpret_cast<HWND>(lp) == self->edit && !self->settingEditText)
                self->refilter(false);
            return 0;
        case WM_TIMER:
            if (wp == kPreviewTimerId) {
                ::KillTimer(hw, kPreviewTimerId);
                self->runPreviewNow();
                return 0;
            }
            break;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && self->visible)
                self->hidePopup(false);
            return 0;
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            const int total = static_cast<int>(self->matches.size());
            if (total > kMaxVisibleRows) {
                const int step = delta > 0 ? -3 : 3;
                self->scrollTop = std::clamp(self->scrollTop + step, 0, total - kMaxVisibleRows);
                ::InvalidateRect(hw, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            const POINT pt {static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            const int row = self->rowAtPoint(pt);
            if (row != self->hoverRow) {
                self->hoverRow = row;
                ::InvalidateRect(hw, nullptr, FALSE);
                self->schedulePreview();
            }
            TRACKMOUSEEVENT tme {sizeof tme, TME_LEAVE, hw, 0};
            ::TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->hoverRow != -1) {
                self->hoverRow = -1;
                ::InvalidateRect(hw, nullptr, FALSE);
                self->schedulePreview();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            const POINT pt {static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            if (::PtInRect(&self->layout.modePillRect, pt)) {
                self->switchModeOrFilter();
                return 0;
            }
            if (self->layout.clearBtnRect.right > self->layout.clearBtnRect.left
                && ::PtInRect(&self->layout.clearBtnRect, pt)) {
                self->setEditText({});
                self->refilter(false);
                if (self->edit)
                    ::SetFocus(self->edit);
                return 0;
            }
            for (const ChipHit& ch : self->layout.chips) {
                if (::PtInRect(&ch.rect, pt)) {
                    self->filter = ch.filter;
                    self->refilter(false);
                    if (self->edit)
                        ::SetFocus(self->edit);
                    return 0;
                }
            }
            if (const int row = self->rowAtPoint(pt); row >= 0) {
                const bool ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
                self->confirmRow(row, ctrl);
                return 0;
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            const POINT pt {static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            if (const int row = self->rowAtPoint(pt); row >= 0) {
                self->confirmRow(row, true);
                return 0;
            }
            return 0;
        }
        default:
            break;
        }
        return ::DefWindowProcW(hw, msg, wp, lp);
    }
};

PopupController::PopupController(Callbacks callbacks)
    : m_impl(std::make_unique<Impl>(std::move(callbacks)))
{
}

PopupController::~PopupController() = default;

void PopupController::setLook(Look look)
{
    m_impl->post([impl = m_impl.get(), look = std::move(look)]() mutable {
        const bool fontChanged = impl->look.fontFamily != look.fontFamily || impl->look.uiScale != look.uiScale
            || impl->look.lang != look.lang;
        impl->look = std::move(look);
        impl->applyDwmStyle();
        impl->rebuildEditBrush();
        if (fontChanged)
            impl->rebuildFonts();
        impl->updateEditBanner();
        if (impl->visible) {
            impl->layoutWindow(false);
            ::InvalidateRect(impl->hwnd, nullptr, FALSE);
        }
    });
}

void PopupController::openForList(TypedTrigger trigger)
{
    m_impl->post([impl = m_impl.get(), trigger = std::move(trigger)]() mutable {
        impl->beginOpen(Mode::Control, trigger.root, trigger.control, std::move(trigger));
    });
}

void PopupController::appendBufferedKey(std::uint64_t requestId, std::wstring text, KeyStroke key)
{
    m_impl->post([impl = m_impl.get(), requestId, text = std::move(text), key] {
        if (!impl->initialTrigger || impl->initialTrigger->requestId != requestId)
            return;
        if (key.vk == VK_ESCAPE) {
            impl->hidePopup(true);
            return;
        }
        if (impl->bufferedKeys.size() < 16)
            impl->bufferedKeys.push_back(key);
        std::wstring q = impl->currentQuery();
        if (key.vk == VK_BACK) {
            if (!q.empty())
                q.pop_back();
        } else if (!text.empty()) {
            q.append(text);
        }
        impl->setEditText(q);
        if (!impl->scanning)
            impl->refilter(false);
    });
}

void PopupController::openForWindow(HWND root, HWND focusedControl)
{
    m_impl->post([impl = m_impl.get(), root, focusedControl] {
        impl->beginOpen(Mode::Window, root, focusedControl, std::nullopt);
    });
}

void PopupController::dismiss()
{
    m_impl->post([impl = m_impl.get()] { impl->hidePopup(false); });
}

} // namespace winfind
