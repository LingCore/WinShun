// Visual appearance of winshun.deskbox, derived from Win顺's appearance /
// nativeLook (docs/plugins.md, "外观"). Supports all four Win顺 styles
// (fluent, brand, tactile, liquid), light and dark, rounded and square.
#pragma once

#include "winshun.h"

#include <algorithm>
#include <cstdint>
#include <string>

namespace deskbox {

enum class Lang { Zh, ZhTw, En };

inline Lang langOf(const std::string& locale) noexcept
{
    if (locale == "zh_TW" || locale == "zh-TW" || locale == "zh_HK")
        return Lang::ZhTw;
    if (locale.rfind("zh", 0) == 0)
        return Lang::Zh;
    return Lang::En;
}

inline const char* tr(Lang lang, const char* zh, const char* zhTw, const char* en) noexcept
{
    switch (lang) {
    case Lang::Zh:
        return zh;
    case Lang::ZhTw:
        return zhTw;
    case Lang::En:
    default:
        return en;
    }
}

inline const char* tr(Lang lang, const char* zh, const char* en) noexcept
{
    return lang == Lang::En ? en : zh;
}

inline const wchar_t* storageDropHint(Lang lang) noexcept
{
    return lang == Lang::En ? L"Drop to move · Ctrl to copy"
        : lang == Lang::ZhTw ? L"拖入移動 · Ctrl 複製" : L"拖入移动 · Ctrl 复制";
}

inline const wchar_t* trW(Lang lang, const wchar_t* zh, const wchar_t* zhTw, const wchar_t* en) noexcept
{
    switch (lang) {
    case Lang::Zh:
        return zh;
    case Lang::ZhTw:
        return zhTw;
    case Lang::En:
    default:
        return en;
    }
}

inline const wchar_t* trW(Lang lang, const wchar_t* zh, const wchar_t* en) noexcept
{
    return lang == Lang::En ? en : zh;
}

// "#RRGGBB" or "#AARRGGBB" -> 0xAARRGGBB; 0 on invalid input.
inline std::uint32_t argbOf(const std::string& hex) noexcept
{
    if ((hex.size() != 7 && hex.size() != 9) || hex[0] != '#')
        return 0;
    std::uint32_t v = 0;
    for (std::size_t i = 1; i < hex.size(); ++i) {
        const char c = hex[i];
        const int d = c >= '0' && c <= '9' ? c - '0'
            : c >= 'a' && c <= 'f'         ? c - 'a' + 10
            : c >= 'A' && c <= 'F'         ? c - 'A' + 10
                                           : -1;
        if (d < 0)
            return 0;
        v = (v << 4) | static_cast<std::uint32_t>(d);
    }
    return hex.size() == 7 ? (0xFF000000u | v) : v;
}

// Composite translucent `over` (0xAARRGGBB) onto opaque `under` (0xFFRRGGBB).
inline std::uint32_t blendOver(std::uint32_t over, std::uint32_t under) noexcept
{
    const std::uint32_t a = (over >> 24) & 0xFFu;
    if (a == 255)
        return over;
    if (a == 0)
        return under | 0xFF000000u;
    const std::uint32_t inv = 255u - a;
    const auto mix = [a, inv](std::uint32_t c1, std::uint32_t c2) -> std::uint32_t {
        return (c1 * a + c2 * inv + 127u) / 255u;
    };
    const std::uint32_t r = mix((over >> 16) & 0xFFu, (under >> 16) & 0xFFu);
    const std::uint32_t g = mix((over >> 8) & 0xFFu, (under >> 8) & 0xFFu);
    const std::uint32_t b = mix(over & 0xFFu, under & 0xFFu);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

inline std::uint32_t withAlpha(std::uint32_t argb, std::uint8_t alpha) noexcept
{
    return (static_cast<std::uint32_t>(alpha) << 24) | (argb & 0x00FFFFFFu);
}

struct Look {
    Lang lang = Lang::Zh;
    bool dark = false;
    bool rounded = true;
    std::string style = "fluent"; // fluent | brand | tactile | liquid
    std::wstring fontFamily = L"Microsoft YaHei UI";
    int boxOpacityPct = 72; // 0..100 from user setting
    int boxBlurPct = 60; // 0..100 frosted wallpaper blur strength (0 = off)

    float cardRadius = 10.f;
    float controlRadius = 6.f;
    float smallRadius = 4.f;
    float menuRadius = 10.f;
    float menuItemRadius = 6.f;
    float menuPadding = 5.f;

    std::uint32_t background = 0xFFF3F3F3;
    std::uint32_t layer = 0xFFFFFFFF;
    std::uint32_t headerBg = 0xFFEAEAEA;
    std::uint32_t edge = 0xFFD4D4D8;
    std::uint32_t divider = 0xFFE4E4E7;
    std::uint32_t menuBackground = 0xFFFCFCFD;
    std::uint32_t menuHover = 0x16000000;
    std::uint32_t menuEdge = 0xFFD2D4DA;
    std::uint32_t text = 0xFF18181B;
    std::uint32_t subtext = 0xFF52525B;
    std::uint32_t faint = 0xFF71717A;
    std::uint32_t hover = 0x1A000000;
    std::uint32_t pressed = 0x26000000;
    std::uint32_t tagFill = 0x16000000;
    std::uint32_t accent = 0xFF0067C0;
    std::uint32_t accentFill = 0xFF0067C0;
    std::uint32_t accentText = 0xFFFFFFFF;
    std::uint32_t danger = 0xFFC42B1C;

    bool operator==(const Look&) const = default;
};

inline Look lookOf(const winshun::Json& appearance, const std::string& theme, const std::string& locale,
    int opacityPct = 72, int blurPct = 60)
{
    Look l;
    l.lang = langOf(locale);
    l.dark = theme == "dark";
    l.rounded = appearance["corners"].toString() != "square";
    l.boxOpacityPct = std::clamp(opacityPct, 0, 100);
    l.boxBlurPct = std::clamp(blurPct, 0, 100);
    if (const std::string s = appearance["uiStyle"].toString(); !s.empty())
        l.style = s;
    const std::string resolvedFont = appearance["resolvedUiFont"].toString();
    if (!resolvedFont.empty())
        l.fontFamily = winshun::wide(resolvedFont);
    else
        l.fontFamily = l.lang == Lang::En ? L"Segoe UI" : L"Microsoft YaHei UI";

    // Style-aware fallback defaults before nativeLook overrides.
    if (l.dark) {
        l.background = l.style == "brand" ? 0xFF1D1D20 : l.style == "liquid" ? 0xFF161A22 : 0xFF1F1F23;
        l.layer = l.style == "brand" ? 0xFF26262A : 0xFF2A2A2F;
        l.headerBg = l.style == "brand" ? 0xFF242428 : 0xFF28282D;
        l.edge = 0xFF3C3C42;
        l.divider = 0xFF323238;
        l.menuBackground = l.style == "brand" ? 0xFF242428 : l.style == "liquid" ? 0xFF1D222C : 0xFF28282D;
        l.menuHover = 0x22FFFFFF;
        l.menuEdge = 0xFF43434A;
        l.text = 0xFFF4F4F6;
        l.subtext = 0xFFA5A5B0;
        l.faint = 0xFF7B7B86;
        l.hover = 0x24FFFFFF;
        l.pressed = 0x33FFFFFF;
        l.tagFill = 0x1FFFFFFF;
        l.accent = l.style == "brand" ? 0xFFE86F51 : l.style == "tactile" ? 0xFF56B881 : 0xFF60CDFF;
        l.accentFill = l.style == "brand" ? 0xFFA8402C : l.style == "tactile" ? 0xFF2F855A : 0xFF0067C0;
        l.accentText = 0xFFFFFFFF;
        l.danger = 0xFFFF6B6B;
    } else {
        l.background = l.style == "brand" ? 0xFFFBF9F7 : l.style == "liquid" ? 0xFFF4F7FB : 0xFFF6F6F8;
        l.layer = 0xFFFFFFFF;
        l.headerBg = l.style == "brand" ? 0xFFF3EEEA : 0xFFECEEF2;
        l.edge = 0xFFD2D4DA;
        l.divider = 0xFFE2E4E9;
        l.menuBackground = l.style == "brand" ? 0xFFFCFBF9 : 0xFFFCFCFD;
        l.menuHover = 0x14000000;
        l.menuEdge = 0xFFD2D4DA;
        l.text = 0xFF18181B;
        l.subtext = 0xFF52525B;
        l.faint = 0xFF71717A;
        l.hover = 0x16000000;
        l.pressed = 0x22000000;
        l.tagFill = 0x12000000;
        l.accent = l.style == "brand" ? 0xFFB8452E : l.style == "tactile" ? 0xFF2B7A4B : 0xFF0067C0;
        l.accentFill = l.accent;
        l.accentText = 0xFFFFFFFF;
        l.danger = 0xFFC42B1C;
    }

    const winshun::Json& native = appearance["nativeLook"];
    if (native.isObject()) {
        if (native["rounded"].isBool())
            l.rounded = native["rounded"].toBool();
        if (!native["dark"].isBool() || native["dark"].toBool() == l.dark) {
            auto take = [](const winshun::Json& obj, const char* key, std::uint32_t& dst) {
                if (const std::uint32_t c = argbOf(obj[key].toString()); c != 0)
                    dst = c;
            };
            take(native, "background", l.background);
            take(native, "layer", l.layer);
            take(native, "windowEdge", l.edge);
            take(native, "divider", l.divider);
            take(native, "menuBackground", l.menuBackground);
            take(native, "menuHover", l.menuHover);
            take(native, "menuEdge", l.menuEdge);
            take(native, "text", l.text);
            take(native, "subtext", l.subtext);
            take(native, "faint", l.faint);
            take(native, "hover", l.hover);
            take(native, "pressed", l.pressed);
            take(native, "tagFill", l.tagFill);
            take(native, "accent", l.accent);
            take(native, "accentFill", l.accentFill);
            take(native, "accentText", l.accentText);
            take(native, "danger", l.danger);
            if (native["cardRadius"].isNumber())
                l.cardRadius = static_cast<float>(std::clamp(native["cardRadius"].toNumber(), 0.0, 20.0));
            if (native["controlRadius"].isNumber())
                l.controlRadius = static_cast<float>(std::clamp(native["controlRadius"].toNumber(), 0.0, 14.0));
            if (native["smallControlRadius"].isNumber())
                l.smallRadius = static_cast<float>(std::clamp(native["smallControlRadius"].toNumber(), 0.0, 10.0));
            if (native["menuRadius"].isNumber())
                l.menuRadius = static_cast<float>(std::clamp(native["menuRadius"].toNumber(), 0.0, 18.0));
            if (native["menuItemRadius"].isNumber())
                l.menuItemRadius = static_cast<float>(std::clamp(native["menuItemRadius"].toNumber(), 0.0, 12.0));
            if (native["menuPadding"].isNumber())
                l.menuPadding = static_cast<float>(std::clamp(native["menuPadding"].toNumber(), 2.0, 12.0));
            l.headerBg = blendOver(l.tagFill, l.background);
        }
    }

    if (!l.rounded) {
        l.cardRadius = 0.f;
        l.controlRadius = 0.f;
        l.smallRadius = 0.f;
        l.menuRadius = 0.f;
        l.menuItemRadius = 0.f;
    }
    return l;
}

} // namespace deskbox
