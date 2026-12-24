#include "Overlay.h"

#include <d2d1.h>
#include <dwrite_2.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <mutex>
#include <string_view>
#include <thread>

namespace micfeedback {

std::uint32_t argbOf(const std::string& name) noexcept
{
    if ((name.size() != 7 && name.size() != 9) || name[0] != '#')
        return 0;
    std::uint32_t value = 0;
    for (std::size_t i = 1; i < name.size(); ++i) {
        const char c = name[i];
        const int digit = c >= '0' && c <= '9' ? c - '0'
            : c >= 'a' && c <= 'f'             ? c - 'a' + 10
            : c >= 'A' && c <= 'F'             ? c - 'A' + 10
                                               : -1;
        if (digit < 0)
            return 0;
        value = (value << 4) | static_cast<std::uint32_t>(digit);
    }
    return name.size() == 7 ? (0xFF000000u | value) : value;
}

POINT overlayPosition(const RECT& work, SIZE pill, int bottomMarginLogical, float scale) noexcept
{
    const float s = scale > 0.f ? scale : 1.f;
    const int margin = static_cast<int>(std::lround(static_cast<float>(std::clamp(bottomMarginLogical, 4, 120)) * s));
    const int left = static_cast<int>(work.left);
    const int top = static_cast<int>(work.top);
    const int maxX = std::max(left, static_cast<int>(work.right) - static_cast<int>(pill.cx));
    const int maxY = std::max(top, static_cast<int>(work.bottom) - static_cast<int>(pill.cy));
    const int x = std::clamp(left + ((static_cast<int>(work.right) - left) - static_cast<int>(pill.cx)) / 2, left, maxX);
    const int y = std::clamp(static_cast<int>(work.bottom) - static_cast<int>(pill.cy) - margin, top, maxY);
    return {x, y};
}

namespace {

constexpr wchar_t kClass[] = L"WinShunMicFeedbackOverlay";
constexpr UINT kWake = WM_APP + 1;
constexpr UINT_PTR kTimer = 1;
constexpr UINT kFrameMs = 16; // ~60 fps while visible; killed completely while hidden
constexpr float kFadeInRate = 0.24f;
constexpr float kFadeOutRate = 0.09f;

// Logical pixel geometry (modern Dynamic Pill).
constexpr float kDetectHeight = 32.f;
constexpr float kVoiceHeight = 36.f;
constexpr float kPadX = 12.f;
constexpr float kDotRadius = 4.f;
constexpr float kIconSize = 18.f;
constexpr float kBadgeSize = 18.f;
constexpr float kDotGap = 8.f;
constexpr float kLabelGap = 8.f;
constexpr float kBarWidth = 2.6f;
constexpr float kBarGap = 2.5f;
constexpr float kBarMinHeight = 3.f;
constexpr float kBarMaxHeight = 18.f;
constexpr float kFontSize = 12.f; // integer px at 100% (12), 125% (15), 150% (18), 175% (21)
constexpr DWRITE_FONT_WEIGHT kFontWeight = DWRITE_FONT_WEIGHT_NORMAL;

template <class T>
void releaseCom(T*& p) noexcept
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

D2D1_COLOR_F colorOf(std::uint32_t argb, float alphaMul = 1.f) noexcept
{
    const float a = (static_cast<float>((argb >> 24) & 0xFF) / 255.f) * std::clamp(alphaMul, 0.f, 1.f);
    return D2D1::ColorF(static_cast<float>((argb >> 16) & 0xFF) / 255.f, static_cast<float>((argb >> 8) & 0xFF) / 255.f,
        static_cast<float>(argb & 0xFF) / 255.f, a);
}

std::uint32_t solidSurface(std::uint32_t bg, bool dark) noexcept
{
    if (bg == 0)
        return dark ? 0xFF1D1E22u : 0xFFFCFCFEu;
    return bg | 0xFF000000u;
}

struct MonitorInfo {
    RECT work {};
    float scale = 1.f;
};

MonitorInfo pickMonitor(MonitorMode mode) noexcept
{
    HMONITOR monitor = nullptr;
    if (mode == MonitorMode::Active) {
        const HWND fg = ::GetForegroundWindow();
        if (fg && ::IsWindow(fg))
            monitor = ::MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    }
    if (!monitor) {
        const POINT origin {0, 0};
        monitor = ::MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    }
    MonitorInfo out;
    MONITORINFO info {sizeof info};
    if (monitor && ::GetMonitorInfoW(monitor, &info)) {
        out.work = info.rcWork;
    } else {
        out.work = {0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN)};
    }
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (monitor && SUCCEEDED(::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX > 0)
        out.scale = static_cast<float>(dpiX) / 96.f;
    return out;
}

std::wstring formatElapsed(std::uint64_t ms)
{
    const std::uint64_t secs = ms / 1000u;
    const std::uint64_t mins = secs / 60u;
    const std::uint64_t rem = secs % 60u;
    wchar_t buf[32] {};
    std::swprintf(buf, std::size(buf), L"%llu:%02llu",
        static_cast<unsigned long long>(mins), static_cast<unsigned long long>(rem));
    return buf;
}

std::wstring labelFor(const MeterSnapshot& snap, const Look& look)
{
    if (snap.voiceState == VoiceOverlayState::Recording) {
        const std::wstring timer = formatElapsed(snap.voiceElapsedMs);
        if (snap.voiceCommand)
            return (look.chinese ? L"语音指令 " : L"Cmd ") + timer + L" · Esc";
        return snap.voiceLocked
            ? (timer + (look.chinese ? L" · 已锁定" : L" · Locked"))
            : (timer + L" · Esc");
    }
    if (snap.voiceState == VoiceOverlayState::Transcribing) {
        if (!snap.voiceText.empty())
            return snap.voiceText;
        return look.chinese ? L"正在识别语音…" : L"Transcribing…";
    }
    if (snap.voiceState == VoiceOverlayState::Polishing) {
        if (!snap.voiceText.empty())
            return snap.voiceText;
        return look.chinese ? L"AI 润色中…" : L"Polishing…";
    }
    if (snap.voiceState == VoiceOverlayState::Done) {
        if (!snap.voiceText.empty())
            return snap.voiceText;
        return look.chinese ? L"已输入" : L"Inserted";
    }
    if (snap.voiceState == VoiceOverlayState::Notice) {
        if (!snap.voiceText.empty())
            return snap.voiceText;
        return look.chinese ? L"语音提示" : L"Voice notice";
    }
    if (snap.preview)
        return look.chinese ? L"预览波形" : L"Preview";
    switch (snap.status) {
    case AudioStatus::Muted:
        return look.chinese ? L"麦克风已静音" : L"Mic muted";
    case AudioStatus::NoDevice:
        return look.chinese ? L"未检测到麦克风" : L"No mic";
    case AudioStatus::SelectedMissing:
        return look.chinese ? L"所选麦克风已断开" : L"Mic disconnected";
    case AudioStatus::AccessDenied:
        return look.chinese ? L"无麦克风权限" : L"Mic blocked";
    case AudioStatus::InUse:
        return look.chinese ? L"麦克风被占用" : L"Mic in use";
    case AudioStatus::Error:
        return look.chinese ? L"麦克风不可用" : L"Mic error";
    case AudioStatus::Starting:
    case AudioStatus::Active:
    case AudioStatus::Paused:
    case AudioStatus::Standby:
        return look.chinese ? L"本机麦克风" : L"Local mic";
    }
    return look.chinese ? L"本机麦克风" : L"Local mic";
}

const wchar_t* dwriteLocale(bool chinese) noexcept
{
    return chinese ? L"zh-cn" : L"en-us";
}

bool familyCoversSample(IDWriteFontCollection* sys, const wchar_t* family, std::wstring_view sample) noexcept
{
    if (!sys || !family || !*family)
        return false;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(sys->FindFamilyName(family, &index, &exists)) || !exists)
        return false;
    IDWriteFontFamily* ff = nullptr;
    if (FAILED(sys->GetFontFamily(index, &ff)) || !ff)
        return false;
    IDWriteFont* font = nullptr;
    const HRESULT hr = ff->GetFirstMatchingFont(kFontWeight, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font);
    ff->Release();
    if (FAILED(hr) || !font)
        return false;

    bool allCovered = true;
    for (std::size_t i = 0; i < sample.size(); ++i) {
        UINT32 cp = sample[i];
        if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < sample.size() && sample[i + 1] >= 0xDC00u && sample[i + 1] <= 0xDFFFu) {
            cp = 0x10000u + (((cp - 0xD800u) << 10) | (sample[i + 1] - 0xDC00u));
            ++i;
        }
        if (cp <= 0x20u)
            continue;
        BOOL has = FALSE;
        if (FAILED(font->HasCharacter(cp, &has)) || !has) {
            allCovered = false;
            break;
        }
    }
    font->Release();
    return allCovered;
}

std::wstring resolveUiFontFamily(IDWriteFactory* write, const Look& look, std::wstring_view sample)
{
    IDWriteFontCollection* sys = nullptr;
    if (!write || FAILED(write->GetSystemFontCollection(&sys)) || !sys)
        return look.chinese ? L"Microsoft YaHei UI" : L"Segoe UI";

    std::wstring chosen;
    if (!look.fontFamily.empty() && familyCoversSample(sys, look.fontFamily.c_str(), sample)) {
        chosen = look.fontFamily;
    } else if (look.chinese) {
        static constexpr const wchar_t* kZhCandidates[] = {
            L"Microsoft YaHei UI",
            L"Microsoft YaHei",
            L"SimHei",
            L"Segoe UI",
        };
        for (const wchar_t* c : kZhCandidates) {
            if (familyCoversSample(sys, c, sample)) {
                chosen = c;
                break;
            }
        }
        if (chosen.empty())
            chosen = L"Microsoft YaHei UI";
    } else {
        static constexpr const wchar_t* kEnCandidates[] = {
            L"Segoe UI Variable Text",
            L"Segoe UI",
            L"Microsoft YaHei UI",
        };
        for (const wchar_t* c : kEnCandidates) {
            if (familyCoversSample(sys, c, sample)) {
                chosen = c;
                break;
            }
        }
        if (chosen.empty())
            chosen = L"Segoe UI";
    }
    sys->Release();
    return chosen;
}

class TextAnalysisSource final : public IDWriteTextAnalysisSource {
public:
    TextAnalysisSource(std::wstring text, std::wstring locale) noexcept
        : m_text(std::move(text))
        , m_locale(std::move(locale))
    {
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return 1; }
    ULONG STDMETHODCALLTYPE Release() noexcept override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) noexcept override
    {
        if (ppv)
            *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 pos, const WCHAR** text, UINT32* len) noexcept override
    {
        if (pos >= m_text.size()) {
            *text = nullptr;
            *len = 0;
            return S_OK;
        }
        *text = m_text.c_str() + pos;
        *len = static_cast<UINT32>(m_text.size() - pos);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 pos, const WCHAR** text, UINT32* len) noexcept override
    {
        if (pos == 0 || pos > m_text.size()) {
            *text = nullptr;
            *len = 0;
            return S_OK;
        }
        *text = m_text.c_str();
        *len = pos;
        return S_OK;
    }
    DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() noexcept override
    {
        return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
    }
    HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32, UINT32* len, const WCHAR** locale) noexcept override
    {
        *locale = m_locale.c_str();
        *len = static_cast<UINT32>(m_text.size());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32, UINT32* len, IDWriteNumberSubstitution** sub) noexcept override
    {
        *sub = nullptr;
        *len = static_cast<UINT32>(m_text.size());
        return S_OK;
    }

private:
    std::wstring m_text;
    std::wstring m_locale;
};

std::wstring fontFamilyNameOf(IDWriteFont* font)
{
    if (!font)
        return {};
    IDWriteFontFamily* ff = nullptr;
    if (FAILED(font->GetFontFamily(&ff)) || !ff)
        return {};
    std::wstring result;
    IDWriteLocalizedStrings* names = nullptr;
    if (SUCCEEDED(ff->GetFamilyNames(&names)) && names) {
        UINT32 idx = 0;
        BOOL exists = FALSE;
        if (FAILED(names->FindLocaleName(L"en-us", &idx, &exists)) || !exists)
            idx = 0;
        UINT32 len = 0;
        if (SUCCEEDED(names->GetStringLength(idx, &len))) {
            result.resize(len + 1);
            if (SUCCEEDED(names->GetString(idx, result.data(), len + 1)))
                result.resize(len);
            else
                result.clear();
        }
        names->Release();
    }
    ff->Release();
    return result;
}

std::vector<FontRunInfo> inspectFontRuns(IDWriteFactory* write, const std::wstring& family, const std::wstring& locale, const std::wstring& text)
{
    std::vector<FontRunInfo> runs;
    if (!write || text.empty())
        return runs;
    IDWriteFactory2* f2 = nullptr;
    if (FAILED(write->QueryInterface(__uuidof(IDWriteFactory2), reinterpret_cast<void**>(&f2))) || !f2)
        return runs;
    IDWriteFontFallback* fb = nullptr;
    IDWriteFontCollection* sys = nullptr;
    if (SUCCEEDED(f2->GetSystemFontFallback(&fb)) && fb && SUCCEEDED(f2->GetSystemFontCollection(&sys)) && sys) {
        TextAnalysisSource src(text, locale);
        UINT32 pos = 0;
        while (pos < text.size()) {
            UINT32 mappedLen = 0;
            IDWriteFont* mapped = nullptr;
            FLOAT scale = 1.f;
            if (FAILED(fb->MapCharacters(&src, pos, static_cast<UINT32>(text.size() - pos), sys, family.c_str(), kFontWeight,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, &mappedLen, &mapped, &scale))
                || mappedLen == 0) {
                break;
            }
            FontRunInfo info;
            info.text = text.substr(pos, mappedLen);
            if (mapped) {
                info.family = fontFamilyNameOf(mapped);
                info.weight = static_cast<int>(mapped->GetWeight());
                mapped->Release();
            }
            runs.push_back(std::move(info));
            pos += mappedLen;
        }
    }
    releaseCom(sys);
    releaseCom(fb);
    releaseCom(f2);
    return runs;
}

struct PreparedLayout {
    bool problem = false;
    bool drawLabel = false;
    bool drawWave = true;
    bool labelAfterWave = false;
    bool showConsumerSlot = false;
    bool showSelfLogo = false;
    VoiceOverlayState voiceState = VoiceOverlayState::Idle;
    std::wstring labelText;
    std::wstring fontFamily;
    std::wstring locale;
    IDWriteTextFormat* format = nullptr;
    IDWriteTextLayout* layout = nullptr;
    float fontSizePx = 0.f;
    float padX = 0.f;
    float indicatorW = 0.f;
    float dotDiam = 0.f;
    float iconSize = 0.f;
    float dotGap = 0.f;
    float labelWidth = 0.f;
    float labelLeftOffset = 0.f;
    float labelGap = 0.f;
    float textHeight = 0.f;
    float barW = 0.f;
    float barGap = 0.f;
    float waveWidth = 0.f;
    int width = 0;
    int height = 0;
    bool clipped = false;

    void release() noexcept
    {
        releaseCom(layout);
        releaseCom(format);
    }
};

PreparedLayout prepareLayout(IDWriteFactory* write, const Look& look, const Config& cfg, const MeterSnapshot& snap,
    const ConsumerSummary& consumers, const IconBitmap& selfLogo, float scale)
{
    PreparedLayout p;
    const float s = scale > 0.f ? scale : 1.f;
    const auto px = [s](float logical) { return std::round(logical * s); };

    p.voiceState = snap.voiceState;
    p.problem = (snap.voiceState == VoiceOverlayState::Idle) && !snap.preview
        && (snap.status == AudioStatus::Muted || snap.status == AudioStatus::NoDevice
            || snap.status == AudioStatus::SelectedMissing || snap.status == AudioStatus::AccessDenied
            || snap.status == AudioStatus::InUse || snap.status == AudioStatus::Error);

    const bool isVoice = snap.voiceState != VoiceOverlayState::Idle;
    const float heightF = px(isVoice ? kVoiceHeight : kDetectHeight);
    p.height = std::max(1, static_cast<int>(heightF));

    p.drawWave = !isVoice || snap.voiceState == VoiceOverlayState::Recording;
    p.drawLabel = isVoice || cfg.showLabel || p.problem;
    p.labelAfterWave = (snap.voiceState == VoiceOverlayState::Recording);
    p.showConsumerSlot = !isVoice && !p.problem && !snap.preview && cfg.showAppIcon && consumers.kind != ConsumerKind::None;
    p.showSelfLogo = !isVoice && !p.problem && !p.showConsumerSlot && !selfLogo.empty();

    if (p.drawLabel && write) {
        p.labelText = labelFor(snap, look);
        p.fontFamily = resolveUiFontFamily(write, look, p.labelText);
        p.locale = dwriteLocale(look.chinese);
        p.fontSizePx = px(kFontSize);
        if (SUCCEEDED(write->CreateTextFormat(p.fontFamily.c_str(), nullptr, kFontWeight, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, p.fontSizePx, p.locale.c_str(), &p.format))
            && p.format) {
            p.format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            const float measureBoxW = px(640.f);
            if (SUCCEEDED(write->CreateTextLayout(p.labelText.c_str(), static_cast<UINT32>(p.labelText.size()), p.format, measureBoxW,
                    heightF, &p.layout))
                && p.layout) {
                p.layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                DWRITE_TEXT_METRICS metrics {};
                if (SUCCEEDED(p.layout->GetMetrics(&metrics))) {
                    const float leftHang = metrics.left < 0.f ? std::ceil(-metrics.left) : 0.f;
                    const float measuredW = std::max(metrics.width, metrics.widthIncludingTrailingWhitespace);
                    p.labelLeftOffset = leftHang;
                    p.labelWidth = std::ceil(measuredW + leftHang) + 2.f;
                    p.textHeight = metrics.height;
                    p.clipped = (measuredW > measureBoxW) || (metrics.height > heightF);
                    p.layout->SetMaxWidth(p.labelWidth + 2.f);
                }
            }
        }
    }

    p.padX = px(kPadX);
    p.dotDiam = px(kDotRadius * 2.f);
    p.iconSize = px(kIconSize);
    p.dotGap = px(kDotGap);
    p.labelGap = px(kLabelGap);
    p.barW = std::max(2.f, px(kBarWidth));
    p.barGap = std::max(2.f, px(kBarGap));
    p.waveWidth = static_cast<float>(kBarCount) * p.barW + static_cast<float>(kBarCount - 1) * p.barGap;

    if (snap.voiceState == VoiceOverlayState::Recording) {
        p.indicatorW = px(kBadgeSize);
    } else if (snap.voiceState == VoiceOverlayState::Transcribing || snap.voiceState == VoiceOverlayState::Polishing) {
        p.indicatorW = px(22.f); // three animated shimmer dots
    } else if (snap.voiceState == VoiceOverlayState::Done || snap.voiceState == VoiceOverlayState::Notice) {
        p.indicatorW = px(kBadgeSize);
    } else {
        p.indicatorW = (p.showConsumerSlot || p.showSelfLogo) ? p.iconSize : p.dotDiam;
    }

    float totalWidthF = p.padX + p.indicatorW + p.padX;
    if (p.drawWave && p.drawLabel && p.layout && p.labelWidth > 0.f) {
        totalWidthF += p.dotGap + p.waveWidth + p.labelGap + p.labelWidth;
    } else if (p.drawWave) {
        totalWidthF += p.dotGap + p.waveWidth;
    } else if (p.drawLabel && p.layout && p.labelWidth > 0.f) {
        totalWidthF += p.dotGap + p.labelWidth;
    }
    p.width = std::max(1, static_cast<int>(std::ceil(totalWidthF)));
    return p;
}

void drawBadgeGlyph(IDWriteFactory* write, ID2D1DCRenderTarget* target, ID2D1SolidColorBrush* brush, const std::wstring& text,
    D2D1_RECT_F rect, float fontPx, std::uint32_t textColor, bool bold)
{
    if (!write || !target || !brush || text.empty())
        return;
    IDWriteTextFormat* fmt = nullptr;
    if (SUCCEEDED(write->CreateTextFormat(L"Segoe UI", nullptr, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontPx, L"en-us", &fmt))
        && fmt) {
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        brush->SetColor(colorOf(textColor));
        target->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), fmt, rect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        fmt->Release();
    }
}

void drawLockIcon(ID2D1DCRenderTarget* target, ID2D1SolidColorBrush* brush, float cx, float cy, float size, std::uint32_t color)
{
    const float bodyW = size * 0.50f;
    const float bodyH = size * 0.36f;
    const float bx = cx - bodyW * 0.5f;
    const float by = cy - bodyH * 0.15f;
    brush->SetColor(colorOf(color));
    target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + bodyW, by + bodyH), 1.5f, 1.5f), brush);
    // Shackle arch above lock body.
    const float shW = bodyW * 0.62f;
    const float shH = bodyH * 0.85f;
    const float sx = cx - shW * 0.5f;
    const float sy = by - shH * 0.65f;
    target->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + shW, by + 1.f), shW * 0.45f, shW * 0.45f),
        brush, std::max(1.2f, size * 0.09f));
}

void drawCheckIcon(ID2D1DCRenderTarget* target, ID2D1SolidColorBrush* brush, float cx, float cy, float size, std::uint32_t color)
{
    const float r = size * 0.28f;
    const float stroke = std::max(1.5f, size * 0.11f);
    brush->SetColor(colorOf(color));
    const D2D1_POINT_2F p0 = D2D1::Point2F(cx - r * 0.95f, cy + r * 0.05f);
    const D2D1_POINT_2F p1 = D2D1::Point2F(cx - r * 0.22f, cy + r * 0.78f);
    const D2D1_POINT_2F p2 = D2D1::Point2F(cx + r * 1.05f, cy - r * 0.68f);
    target->DrawLine(p0, p1, brush, stroke);
    target->DrawLine(p1, p2, brush, stroke);
}

void drawSparkleIcon(ID2D1Factory* d2d, ID2D1DCRenderTarget* target, ID2D1SolidColorBrush* brush, float cx, float cy, float size, std::uint32_t color)
{
    if (!d2d || !target || !brush)
        return;
    const float outer = size * 0.36f;
    const float inner = outer * 0.34f;
    ID2D1PathGeometry* geo = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(d2d->CreatePathGeometry(&geo)) && geo && SUCCEEDED(geo->Open(&sink)) && sink) {
        sink->BeginFigure(D2D1::Point2F(cx, cy - outer), D2D1_FIGURE_BEGIN_FILLED);
        const D2D1_POINT_2F pts[7] = {
            D2D1::Point2F(cx + inner, cy - inner),
            D2D1::Point2F(cx + outer, cy),
            D2D1::Point2F(cx + inner, cy + inner),
            D2D1::Point2F(cx, cy + outer),
            D2D1::Point2F(cx - inner, cy + inner),
            D2D1::Point2F(cx - outer, cy),
            D2D1::Point2F(cx - inner, cy - inner),
        };
        sink->AddLines(pts, 7);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(sink->Close())) {
            brush->SetColor(colorOf(color));
            target->FillGeometry(geo, brush);
        }
        releaseCom(sink);
    }
    releaseCom(geo);
}

void drawWaveRibbonOrBars(ID2D1Factory* d2d, ID2D1DCRenderTarget* target, ID2D1SolidColorBrush* brush,
    const PreparedLayout& p, const Look& look, const Config& cfg, const MeterSnapshot& snap,
    float cursorX, float centerY, float scale, std::uint32_t activeColor, std::uint32_t idleColor, std::uint32_t danger)
{
    const float s = scale > 0.f ? scale : 1.f;
    const auto px = [s](float logical) { return std::round(logical * s); };
    const float minH = std::max(2.f, px(kBarMinHeight));
    const float maxH = std::max(minH + 2.f, px(kBarMaxHeight));

    if (cfg.visualStyle == VisualStyle::Wave && d2d) {
        const float halfMax = maxH * 0.5f;
        const float halfMin = std::max(1.f, minH * 0.5f);
        const float stepX = kBarCount > 1 ? (p.waveWidth / static_cast<float>(kBarCount - 1)) : p.waveWidth;

        const auto ampAt = [&](std::size_t idx) {
            const float v = p.problem ? 0.f : std::clamp(snap.bars[idx], 0.f, 1.f);
            // Taper outer ends gently for an organic modern ribbon feel.
            const float u = static_cast<float>(idx) / static_cast<float>(kBarCount - 1);
            const float taper = 0.55f + 0.45f * std::sin(u * 3.14159265f);
            return halfMin + (halfMax - halfMin) * v * taper;
        };

        ID2D1PathGeometry* fillGeo = nullptr;
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(d2d->CreatePathGeometry(&fillGeo)) && fillGeo && SUCCEEDED(fillGeo->Open(&sink)) && sink) {
            sink->BeginFigure(D2D1::Point2F(cursorX, centerY - ampAt(0)), D2D1_FIGURE_BEGIN_FILLED);
            for (std::size_t i = 0; i + 1 < kBarCount; ++i) {
                const float x0 = cursorX + static_cast<float>(i) * stepX;
                const float x1 = cursorX + static_cast<float>(i + 1) * stepX;
                const float y0 = centerY - ampAt(i);
                const float y1 = centerY - ampAt(i + 1);
                const float midX = (x0 + x1) * 0.5f;
                sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(midX, y0), D2D1::Point2F(midX, y1), D2D1::Point2F(x1, y1)));
            }
            for (std::size_t i = kBarCount - 1; i > 0; --i) {
                const float x0 = cursorX + static_cast<float>(i) * stepX;
                const float x1 = cursorX + static_cast<float>(i - 1) * stepX;
                const float y0 = centerY + ampAt(i);
                const float y1 = centerY + ampAt(i - 1);
                const float midX = (x0 + x1) * 0.5f;
                sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(midX, y0), D2D1::Point2F(midX, y1), D2D1::Point2F(x1, y1)));
            }
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sink->Close())) {
                brush->SetColor(p.problem ? colorOf(danger, 0.25f) : (snap.speaking ? colorOf(activeColor, 0.26f) : colorOf(idleColor, 0.20f)));
                target->FillGeometry(fillGeo, brush);
            }
            releaseCom(sink);
        }
        releaseCom(fillGeo);

        // Smooth cubic Bezier top & bottom ridges.
        ID2D1PathGeometry* strokeGeo = nullptr;
        ID2D1GeometrySink* sSink = nullptr;
        if (SUCCEEDED(d2d->CreatePathGeometry(&strokeGeo)) && strokeGeo && SUCCEEDED(strokeGeo->Open(&sSink)) && sSink) {
            sSink->BeginFigure(D2D1::Point2F(cursorX, centerY - ampAt(0)), D2D1_FIGURE_BEGIN_HOLLOW);
            for (std::size_t i = 0; i + 1 < kBarCount; ++i) {
                const float x0 = cursorX + static_cast<float>(i) * stepX;
                const float x1 = cursorX + static_cast<float>(i + 1) * stepX;
                const float y0 = centerY - ampAt(i);
                const float y1 = centerY - ampAt(i + 1);
                const float midX = (x0 + x1) * 0.5f;
                sSink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(midX, y0), D2D1::Point2F(midX, y1), D2D1::Point2F(x1, y1)));
            }
            sSink->EndFigure(D2D1_FIGURE_END_OPEN);

            sSink->BeginFigure(D2D1::Point2F(cursorX, centerY + ampAt(0)), D2D1_FIGURE_BEGIN_HOLLOW);
            for (std::size_t i = 0; i + 1 < kBarCount; ++i) {
                const float x0 = cursorX + static_cast<float>(i) * stepX;
                const float x1 = cursorX + static_cast<float>(i + 1) * stepX;
                const float y0 = centerY + ampAt(i);
                const float y1 = centerY + ampAt(i + 1);
                const float midX = (x0 + x1) * 0.5f;
                sSink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(midX, y0), D2D1::Point2F(midX, y1), D2D1::Point2F(x1, y1)));
            }
            sSink->EndFigure(D2D1_FIGURE_END_OPEN);

            if (SUCCEEDED(sSink->Close())) {
                brush->SetColor(p.problem ? colorOf(danger, 0.55f) : (snap.speaking ? colorOf(activeColor, 0.94f) : colorOf(idleColor, 0.55f)));
                target->DrawGeometry(strokeGeo, brush, std::max(1.3f, px(1.45f)));
            }
            releaseCom(sSink);
        }
        releaseCom(strokeGeo);
    } else {
        const float barRadius = look.rounded ? (p.barW * 0.5f) : 0.f;
        for (std::size_t i = 0; i < kBarCount; ++i) {
            const float v = p.problem ? 0.f : std::clamp(snap.bars[i], 0.f, 1.f);
            const float h = std::round(minH + (maxH - minH) * v);
            const float x0 = std::round(cursorX + static_cast<float>(i) * (p.barW + p.barGap));
            const float y0 = std::round(centerY - h * 0.5f);
            if (p.problem) {
                brush->SetColor(colorOf(danger, 0.35f));
            } else if (v > 0.03f) {
                const float barAlpha = 0.48f + 0.52f * v;
                brush->SetColor(colorOf(activeColor, barAlpha));
            } else {
                brush->SetColor(colorOf(idleColor, 0.42f));
            }
            target->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(x0, y0, x0 + p.barW, y0 + h), barRadius, barRadius), brush);
        }
    }
}

bool paintPrepared(ID2D1Factory* d2d, IDWriteFactory* write, ID2D1DCRenderTarget* target, const PreparedLayout& p, const Look& look,
    const Config& cfg, const MeterSnapshot& snap, const ConsumerSummary& consumers, const IconBitmap& selfLogo, float scale, float animPhaseSec)
{
    if (!target)
        return false;
    const float s = scale > 0.f ? scale : 1.f;
    const auto px = [s](float logical) { return std::round(logical * s); };

    const std::uint32_t bg = solidSurface(look.background, look.dark);
    const std::uint32_t edge = look.edge ? look.edge : (look.dark ? 0x3EFFFFFFu : 0x24000000u);
    const std::uint32_t accent = look.accent ? (look.accent | 0xFF000000u) : (look.dark ? 0xFF4CC2FFu : 0xFF0F6CBDu);
    const std::uint32_t accentFill = look.accentFill ? (look.accentFill | 0xFF000000u) : 0xFF0F6CBDu;
    const std::uint32_t danger = look.dangerFill ? (look.dangerFill | 0xFF000000u) : (look.dark ? 0xFFE5484Du : 0xFFD13438u);
    const std::uint32_t success = look.dark ? 0xFF34C77Bu : 0xFF189852u;
    const std::uint32_t warn = look.dark ? 0xFFF5A623u : 0xFFC87D0Au;
    const std::uint32_t ink = look.text ? look.text : (look.dark ? 0xFFF4F4F6u : 0xFF1A1A1Fu);
    const std::uint32_t sub = look.subtext ? look.subtext : (look.dark ? 0xB8E2E2E8u : 0xB84A4A52u);

    target->BeginDraw();
    target->Clear(D2D1::ColorF(0, 0, 0, 0));
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    ID2D1SolidColorBrush* brush = nullptr;
    if (SUCCEEDED(target->CreateSolidColorBrush(colorOf(bg), &brush)) && brush) {
        const float radius = look.rounded ? (static_cast<float>(p.height) * 0.5f) : 0.f;
        const D2D1_RECT_F pillRect = D2D1::RectF(0.f, 0.f, static_cast<float>(p.width), static_cast<float>(p.height));
        target->FillRoundedRectangle(D2D1::RoundedRect(pillRect, radius, radius), brush);

        // Subtle tinted rim during active voice input / processing states.
        std::uint32_t rimColor = edge;
        float rimAlpha = 1.f;
        if (p.voiceState == VoiceOverlayState::Recording) {
            rimColor = (snap.voiceCommand || snap.voiceLocked) ? accent : danger;
            rimAlpha = 0.60f;
        } else if (p.voiceState == VoiceOverlayState::Transcribing || p.voiceState == VoiceOverlayState::Polishing) {
            rimColor = accent;
            rimAlpha = 0.45f;
        } else if (p.voiceState == VoiceOverlayState::Done) {
            rimColor = success;
            rimAlpha = 0.45f;
        } else if (p.voiceState == VoiceOverlayState::Notice && snap.voiceError) {
            rimColor = danger;
            rimAlpha = 0.55f;
        }
        brush->SetColor(colorOf(rimColor, rimAlpha));
        target->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, static_cast<float>(p.width) - 0.5f, static_cast<float>(p.height) - 0.5f),
                std::max(radius - 0.5f, 0.f), std::max(radius - 0.5f, 0.f)),
            brush, 1.f);

        const float centerY = static_cast<float>(p.height) * 0.5f;
        float cursorX = p.padX;

        // 1. Leading indicator slot.
        if (p.voiceState == VoiceOverlayState::Recording) {
            const float r = p.indicatorW * 0.5f;
            const float cx = std::round(cursorX + r);
            const float pulse = 0.5f + 0.5f * std::sin(animPhaseSec * 5.0f);
            const std::uint32_t badgeTint = (snap.voiceCommand || snap.voiceLocked) ? accentFill : danger;
            brush->SetColor(colorOf(badgeTint, 0.18f + 0.14f * pulse));
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, centerY), r + px(1.5f) * pulse, r + px(1.5f) * pulse), brush);
            if (snap.voiceCommand) {
                brush->SetColor(colorOf(badgeTint));
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, centerY), r * 0.88f, r * 0.88f), brush);
                drawSparkleIcon(d2d, target, brush, cx, centerY, p.indicatorW * 0.96f, 0xFFFFFFFFu);
            } else if (snap.voiceLocked) {
                brush->SetColor(colorOf(badgeTint));
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, centerY), r * 0.86f, r * 0.86f), brush);
                drawLockIcon(target, brush, cx, centerY, p.indicatorW * 0.85f, 0xFFFFFFFFu);
            } else {
                brush->SetColor(colorOf(badgeTint));
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, centerY), r * 0.48f, r * 0.48f), brush);
            }
            cursorX = std::round(cursorX + p.indicatorW + p.dotGap);
        } else if (p.voiceState == VoiceOverlayState::Transcribing || p.voiceState == VoiceOverlayState::Polishing) {
            const float spacing = p.indicatorW / 3.f;
            const float baseR = std::max(2.f, px(2.3f));
            for (int i = 0; i < 3; ++i) {
                const float wave = 0.5f + 0.5f * std::sin(animPhaseSec * 6.5f - static_cast<float>(i) * 1.15f);
                const float dx = std::round(cursorX + spacing * (static_cast<float>(i) + 0.5f));
                const float rr = baseR * (0.72f + 0.42f * wave);
                brush->SetColor(colorOf(accent, 0.35f + 0.65f * wave));
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, centerY), rr, rr), brush);
            }
            cursorX = std::round(cursorX + p.indicatorW + p.dotGap);
        } else if (p.voiceState == VoiceOverlayState::Done) {
            const float r = p.indicatorW * 0.5f;
            const float cx = std::round(cursorX + r);
            brush->SetColor(colorOf(success, 0.20f));
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, centerY), r, r), brush);
            drawCheckIcon(target, brush, cx, centerY, p.indicatorW, success);
            cursorX = std::round(cursorX + p.indicatorW + p.dotGap);
        } else if (p.voiceState == VoiceOverlayState::Notice) {
            const float r = p.indicatorW * 0.5f;
            const float cx = std::round(cursorX + r);
            const std::uint32_t tint = snap.voiceError ? danger : warn;
            brush->SetColor(colorOf(tint, 0.20f));
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, centerY), r, r), brush);
            const D2D1_RECT_F badgeRect = D2D1::RectF(cursorX, centerY - r, cursorX + p.indicatorW, centerY + r);
            drawBadgeGlyph(write, target, brush, L"!", badgeRect, std::max(10.f, px(11.f)), tint, true);
            cursorX = std::round(cursorX + p.indicatorW + p.dotGap);
        } else if (p.showConsumerSlot) {
            const float iconX = std::round(cursorX);
            const float iconY = std::round(centerY - p.iconSize * 0.5f);
            const D2D1_RECT_F iconRect = D2D1::RectF(iconX, iconY, iconX + p.iconSize, iconY + p.iconSize);
            const bool haveBitmap = (consumers.kind == ConsumerKind::Single || consumers.kind == ConsumerKind::Multiple)
                && !consumers.primaryIcon.empty();

            if (haveBitmap) {
                ID2D1Bitmap* bmp = nullptr;
                const D2D1_BITMAP_PROPERTIES bprops
                    = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
                const UINT32 pitch = static_cast<UINT32>(consumers.primaryIcon.width) * 4u;
                if (SUCCEEDED(target->CreateBitmap(
                        D2D1::SizeU(static_cast<UINT32>(consumers.primaryIcon.width), static_cast<UINT32>(consumers.primaryIcon.height)),
                        consumers.primaryIcon.bgra.data(), pitch, &bprops, &bmp))
                    && bmp) {
                    target->DrawBitmap(bmp, iconRect, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    bmp->Release();
                }

                if (consumers.kind == ConsumerKind::Multiple) {
                    const std::wstring countText = consumers.totalCount > 9 ? L"9+" : std::to_wstring(consumers.totalCount);
                    const float badgeH = std::max(10.f, px(11.f));
                    const float badgeW = countText.size() > 1 ? std::max(14.f, px(15.f)) : badgeH;
                    const float bx1 = iconX + p.iconSize + px(2.f);
                    const float by1 = iconY + p.iconSize + px(1.5f);
                    const D2D1_RECT_F brect = D2D1::RectF(bx1 - badgeW, by1 - badgeH, bx1, by1);
                    const float br = badgeH * 0.5f;
                    brush->SetColor(colorOf(bg));
                    target->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(brect.left - 1.f, brect.top - 1.f, brect.right + 1.f, brect.bottom + 1.f), br + 1.f,
                            br + 1.f),
                        brush);
                    brush->SetColor(colorOf(snap.speaking ? accentFill : (look.dark ? 0xFF3A3A44u : 0xFF5A5A66u)));
                    target->FillRoundedRectangle(D2D1::RoundedRect(brect, br, br), brush);
                    drawBadgeGlyph(write, target, brush, countText, brect, std::max(8.f, px(8.5f)), 0xFFFFFFFFu, true);
                } else if (snap.speaking) {
                    const float sr = std::max(2.5f, px(3.f));
                    const float scx = iconX + p.iconSize - sr * 0.35f;
                    const float scy = iconY + p.iconSize - sr * 0.35f;
                    brush->SetColor(colorOf(bg));
                    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), sr + 1.2f, sr + 1.2f), brush);
                    brush->SetColor(colorOf(accent));
                    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), sr, sr), brush);
                }
            } else {
                const float r = p.iconSize * 0.5f;
                const float cx = iconX + r;
                const float cy = iconY + r;
                brush->SetColor(colorOf(look.dark ? 0xFF2D2D35u : 0xFFEAEAF0u));
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush);
                brush->SetColor(colorOf(snap.speaking ? accent : edge));
                target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - 0.5f, r - 0.5f), brush, 1.f);
                const std::wstring glyph = consumers.kind == ConsumerKind::Multiple
                    ? (consumers.totalCount > 9 ? L"9+" : std::to_wstring(consumers.totalCount))
                    : L"?";
                drawBadgeGlyph(write, target, brush, glyph, iconRect, std::max(10.f, px(10.5f)), snap.speaking ? ink : sub, true);
            }
            cursorX = std::round(cursorX + p.indicatorW + p.dotGap);
        } else if (p.showSelfLogo && !selfLogo.empty()) {
            // No other app holds this microphone: render WinShun's own program logo
            // instead of a plain dot, with a crisp live-voice accent dot when speaking.
            const float iconX = std::round(cursorX);
            const float iconY = std::round(centerY - p.iconSize * 0.5f);
            const D2D1_RECT_F iconRect = D2D1::RectF(iconX, iconY, iconX + p.iconSize, iconY + p.iconSize);
            ID2D1Bitmap* bmp = nullptr;
            const D2D1_BITMAP_PROPERTIES bprops
                = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
            const UINT32 pitch = static_cast<UINT32>(selfLogo.width) * 4u;
            if (SUCCEEDED(target->CreateBitmap(
                    D2D1::SizeU(static_cast<UINT32>(selfLogo.width), static_cast<UINT32>(selfLogo.height)),
                    selfLogo.bgra.data(), pitch, &bprops, &bmp))
                && bmp) {
                target->DrawBitmap(bmp, iconRect, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                bmp->Release();
            }
            if (snap.speaking) {
                const float sr = std::max(2.5f, px(3.f));
                const float scx = iconX + p.iconSize - sr * 0.35f;
                const float scy = iconY + p.iconSize - sr * 0.35f;
                brush->SetColor(colorOf(bg));
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), sr + 1.2f, sr + 1.2f), brush);
                brush->SetColor(colorOf(accent));
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), sr, sr), brush);
            }
            cursorX = std::round(cursorX + p.indicatorW + p.dotGap);
        } else {
            const float dotR = p.dotDiam * 0.5f;
            const float dotCx = std::round(cursorX + dotR);
            const std::uint32_t dotColor = p.problem ? danger : (snap.speaking ? accent : sub);
            if (snap.speaking && !p.problem) {
                const float haloR = dotR + std::max(2.f, px(3.2f) * (0.45f + 0.55f * snap.level));
                brush->SetColor(colorOf(accent, 0.24f));
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, centerY), haloR, haloR), brush);
            }
            brush->SetColor(colorOf(dotColor));
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, centerY), dotR, dotR), brush);
            cursorX = std::round(cursorX + p.indicatorW + p.dotGap);
        }

        const auto drawLabelHere = [&] {
            if (!(p.drawLabel && p.layout && p.labelWidth > 0.f))
                return;
            std::uint32_t textColor = snap.speaking ? ink : sub;
            if (p.problem || (p.voiceState == VoiceOverlayState::Notice && snap.voiceError))
                textColor = danger;
            else if (p.voiceState == VoiceOverlayState::Recording)
                textColor = sub;
            else if (p.voiceState != VoiceOverlayState::Idle)
                textColor = ink;
            brush->SetColor(colorOf(textColor));
            const float drawX = std::round(cursorX + p.labelLeftOffset);
            target->DrawTextLayout(D2D1::Point2F(drawX, 0.f), p.layout, brush, D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            cursorX = std::round(cursorX + p.labelWidth + p.labelGap);
        };

        const std::uint32_t waveTint = (p.voiceState == VoiceOverlayState::Recording && !snap.voiceLocked) ? danger : accent;
        if (p.labelAfterWave) {
            if (p.drawWave) {
                drawWaveRibbonOrBars(d2d, target, brush, p, look, cfg, snap, cursorX, centerY, scale, waveTint, sub, danger);
                cursorX = std::round(cursorX + p.waveWidth + p.labelGap);
            }
            drawLabelHere();
        } else {
            drawLabelHere();
            if (p.drawWave)
                drawWaveRibbonOrBars(d2d, target, brush, p, look, cfg, snap, cursorX, centerY, scale, waveTint, sub, danger);
        }

        brush->Release();
    }
    return SUCCEEDED(target->EndDraw());
}

} // namespace

bool inspectOverlayRender(const Look& look, const Config& config, const MeterSnapshot& snap, float scale,
    LabelMetrics& outMetrics, std::vector<std::uint8_t>* outBgra, const ConsumerSummary* consumers, const IconBitmap* selfLogo)
{
    outMetrics = {};
    const ConsumerSummary emptyConsumers {};
    const ConsumerSummary& activeConsumers = consumers ? *consumers : emptyConsumers;
    const IconBitmap emptyLogo {};
    const IconBitmap& activeLogo = selfLogo ? *selfLogo : emptyLogo;
    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* write = nullptr;
    if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d)) || !d2d)
        return false;
    if (FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&write))) || !write) {
        releaseCom(d2d);
        return false;
    }

    PreparedLayout p = prepareLayout(write, look, config, snap, activeConsumers, activeLogo, scale);
    outMetrics.resolvedFamily = p.fontFamily;
    outMetrics.locale = p.locale;
    outMetrics.fontSizePx = p.fontSizePx;
    outMetrics.textWidth = p.labelWidth;
    outMetrics.textHeight = p.textHeight;
    outMetrics.pillWidth = p.width;
    outMetrics.pillHeight = p.height;
    outMetrics.clipped = p.clipped;
    if (p.drawLabel && !p.labelText.empty())
        outMetrics.runs = inspectFontRuns(write, p.fontFamily, p.locale, p.labelText);

    bool ok = p.width > 0 && p.height > 0;
    if (ok && outBgra) {
        BITMAPINFO info {};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = p.width;
        info.bmiHeader.biHeight = -p.height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC dc = ::CreateCompatibleDC(nullptr);
        HBITMAP bmp = dc ? ::CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        ID2D1DCRenderTarget* target = nullptr;
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        if (dc && bmp && bits) {
            HGDIOBJ old = ::SelectObject(dc, bmp);
            const RECT all {0, 0, p.width, p.height};
            if (SUCCEEDED(d2d->CreateDCRenderTarget(&props, &target)) && target && SUCCEEDED(target->BindDC(dc, &all))) {
                ok = paintPrepared(d2d, write, target, p, look, config, snap, activeConsumers, activeLogo, scale, 0.5f);
                if (ok) {
                    const std::size_t bytes = static_cast<std::size_t>(p.width) * static_cast<std::size_t>(p.height) * 4u;
                    outBgra->resize(bytes);
                    std::memcpy(outBgra->data(), bits, bytes);
                }
            } else {
                ok = false;
            }
            releaseCom(target);
            ::SelectObject(dc, old);
        } else {
            ok = false;
        }
        if (bmp)
            ::DeleteObject(bmp);
        if (dc)
            ::DeleteDC(dc);
    }

    p.release();
    releaseCom(write);
    releaseCom(d2d);
    return ok;
}

class Overlay::Impl {
public:
    Impl()
    {
        std::promise<void> ready;
        m_thread = std::thread([this, &ready] { run(ready); });
        ready.get_future().wait();
    }

    ~Impl()
    {
        if (m_window)
            ::PostMessageW(m_window, WM_CLOSE, 0, 0);
        if (m_thread.joinable())
            m_thread.join();
    }

    void setLook(const Look& look)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_look = look;
            m_dirty = true;
        }
        wake();
    }

    void setConfig(const Config& config)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_meter.setConfig(config);
            m_dirty = true;
        }
        wake();
    }

    void setAudioStatus(AudioStatus status)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_meter.setAudioStatus(status);
            m_dirty = true;
        }
        wake();
    }

    void setConsumers(const ConsumerSummary& consumers)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_consumers = consumers;
            m_dirty = true;
        }
        wake();
    }

    void setSelfLogo(const IconBitmap& logo)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_selfLogo = logo;
            m_dirty = true;
        }
        wake();
    }

    void setVoiceBanner(const VoiceBanner& banner)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_meter.setVoiceBanner(banner);
            m_dirty = true;
        }
        wake();
    }

    void clearVoiceBanner()
    {
        {
            const std::lock_guard lock(m_mutex);
            m_meter.clearVoiceBanner();
            m_dirty = true;
        }
        wake();
    }

    void pushSample(SampleStats stats, std::uint64_t nowMs)
    {
        bool needWake = false;
        {
            const std::lock_guard lock(m_mutex);
            m_meter.pushSample(stats, nowMs);
            const MeterSnapshot snap = m_meter.snapshot(nowMs);
            if (snap.visible || m_shownAlpha > 0.001f) {
                m_dirty = true;
                needWake = !m_timerRunning;
            }
        }
        if (needWake)
            wake();
    }

    void startPreview(std::uint64_t durationMs)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_meter.startPreview(::GetTickCount64(), durationMs);
            m_dirty = true;
        }
        wake();
    }

    void reset()
    {
        {
            const std::lock_guard lock(m_mutex);
            m_meter.reset();
            m_dirty = true;
        }
        wake();
    }

    MeterSnapshot snapshot() const
    {
        const std::lock_guard lock(m_mutex);
        return m_meter.snapshot(::GetTickCount64());
    }

private:
    void wake() noexcept
    {
        if (m_window)
            ::PostMessageW(m_window, kWake, 0, 0);
    }

    void run(std::promise<void>& ready)
    {
        try {
            WNDCLASSEXW wc {sizeof wc};
            wc.lpfnWndProc = &Impl::proc;
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.lpszClassName = kClass;
            ::RegisterClassExW(&wc);
            m_window = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                kClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, this);
            if (m_window
                && (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &m_d2d))
                    || FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(&m_write))))) {
                ::DestroyWindow(m_window);
                m_window = nullptr;
            }
        } catch (...) {
            m_window = nullptr;
        }
        ready.set_value();
        if (!m_window)
            return;

        MSG msg;
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            try {
                ::DispatchMessageW(&msg);
            } catch (...) {
            }
        }
        freeSurface();
        releaseCom(m_write);
        releaseCom(m_d2d);
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
    {
        if (message == WM_NCCREATE) {
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        }
        auto* self = reinterpret_cast<Impl*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) {
            switch (message) {
            case kWake:
                self->step(hwnd);
                return 0;
            case WM_TIMER:
                if (wp == kTimer)
                    self->step(hwnd);
                return 0;
            case WM_DISPLAYCHANGE:
                self->step(hwnd);
                return 0;
            case WM_DESTROY:
                ::KillTimer(hwnd, kTimer);
                self->m_timerRunning = false;
                ::PostQuitMessage(0);
                return 0;
            default:
                break;
            }
        }
        return ::DefWindowProcW(hwnd, message, wp, lp);
    }

    void freeSurface() noexcept
    {
        releaseCom(m_target);
        if (m_dc) {
            ::SelectObject(m_dc, m_oldBitmap);
            ::DeleteDC(m_dc);
            m_dc = nullptr;
        }
        if (m_bitmap) {
            ::DeleteObject(m_bitmap);
            m_bitmap = nullptr;
        }
        m_surfaceSize = {0, 0};
    }

    bool ensureSurface(int width, int height)
    {
        if (width <= 0 || height <= 0)
            return false;
        if (m_target && m_dc && m_bitmap && m_surfaceSize.cx == width && m_surfaceSize.cy == height)
            return true;
        freeSurface();
        BITMAPINFO info {};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        m_dc = ::CreateCompatibleDC(nullptr);
        m_bitmap = m_dc ? ::CreateDIBSection(m_dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        if (!m_dc || !m_bitmap) {
            freeSurface();
            return false;
        }
        m_oldBitmap = ::SelectObject(m_dc, m_bitmap);
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        if (FAILED(m_d2d->CreateDCRenderTarget(&props, &m_target)) || !m_target) {
            freeSurface();
            return false;
        }
        const RECT all {0, 0, width, height};
        if (FAILED(m_target->BindDC(m_dc, &all))) {
            freeSurface();
            return false;
        }
        m_surfaceSize = {width, height};
        return true;
    }

    void step(HWND hwnd)
    {
        const ULONGLONG now = ::GetTickCount64();
        Look look;
        Config cfg;
        MeterSnapshot snap;
        ConsumerSummary consumers;
        IconBitmap selfLogo;
        {
            const std::lock_guard lock(m_mutex);
            m_meter.tick(now);
            look = m_look;
            cfg = m_meter.config();
            snap = m_meter.snapshot(now);
            consumers = m_consumers;
            selfLogo = m_selfLogo;
            m_dirty = false;
        }

        const float targetAlpha = snap.visible ? 1.0f : 0.0f;
        if (targetAlpha > m_alpha)
            m_alpha = std::min(1.0f, m_alpha + kFadeInRate);
        else if (targetAlpha < m_alpha)
            m_alpha = std::max(0.0f, m_alpha - kFadeOutRate);

        {
            const std::lock_guard lock(m_mutex);
            m_shownAlpha = m_alpha;
        }

        if (m_alpha <= 0.001f && !snap.visible) {
            if (m_visibleWindow) {
                ::ShowWindow(hwnd, SW_HIDE);
                m_visibleWindow = false;
                m_animWidth = 0.f;
                m_animHeight = 0.f;
                freeSurface();
                if (now >= m_lastTrimMs + 10000u) {
                    m_lastTrimMs = now;
                    ::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
                }
            }
            if (m_timerRunning) {
                ::KillTimer(hwnd, kTimer);
                m_timerRunning = false;
            }
            return;
        }

        if (!m_timerRunning) {
            ::SetTimer(hwnd, kTimer, kFrameMs, nullptr);
            m_timerRunning = true;
        }

        drawFrame(hwnd, look, cfg, snap, consumers, selfLogo, m_alpha, static_cast<float>(now % 600000u) * 0.001f);
    }

    void drawFrame(HWND hwnd, const Look& look, const Config& cfg, const MeterSnapshot& snap,
        const ConsumerSummary& consumers, const IconBitmap& selfLogo, float alpha, float animPhaseSec)
    {
        const MonitorInfo mon = pickMonitor(cfg.monitor);
        PreparedLayout p = prepareLayout(m_write, look, cfg, snap, consumers, selfLogo, mon.scale);

        // Dynamic Island smooth width/height morphing across state transitions.
        if (m_animWidth <= 1.f || m_animHeight <= 1.f) {
            m_animWidth = static_cast<float>(p.width);
            m_animHeight = static_cast<float>(p.height);
        } else {
            constexpr float kEase = 0.28f;
            m_animWidth += (static_cast<float>(p.width) - m_animWidth) * kEase;
            m_animHeight += (static_cast<float>(p.height) - m_animHeight) * kEase;
            if (std::fabs(m_animWidth - static_cast<float>(p.width)) < 1.f)
                m_animWidth = static_cast<float>(p.width);
            if (std::fabs(m_animHeight - static_cast<float>(p.height)) < 1.f)
                m_animHeight = static_cast<float>(p.height);
        }

        p.width = std::max(1, static_cast<int>(std::lround(m_animWidth)));
        p.height = std::max(1, static_cast<int>(std::lround(m_animHeight)));

        if (!ensureSurface(p.width, p.height)) {
            p.release();
            return;
        }
        const bool ok = paintPrepared(m_d2d, m_write, m_target, p, look, cfg, snap, consumers, selfLogo, mon.scale, animPhaseSec);
        const int width = p.width;
        const int height = p.height;
        p.release();
        if (!ok)
            return;

        SIZE size {width, height};
        POINT pos = overlayPosition(mon.work, size, cfg.bottomMargin, mon.scale);
        POINT src {0, 0};
        const BYTE byteAlpha = static_cast<BYTE>(std::lround(std::clamp(alpha, 0.f, 1.f) * 255.f));
        BLENDFUNCTION blend {AC_SRC_OVER, 0, byteAlpha, AC_SRC_ALPHA};
        ::UpdateLayeredWindow(hwnd, nullptr, &pos, &size, m_dc, &src, 0, &blend, ULW_ALPHA);
        if (!m_visibleWindow) {
            ::SetWindowPos(hwnd, HWND_TOPMOST, pos.x, pos.y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            m_visibleWindow = true;
        }
    }

    std::thread m_thread;
    HWND m_window = nullptr;

    mutable std::mutex m_mutex;
    Look m_look {};
    WaveformMeter m_meter;
    ConsumerSummary m_consumers {};
    IconBitmap m_selfLogo {};
    bool m_dirty = false;
    float m_shownAlpha = 0.f;

    // Owned by the GUI thread.
    ID2D1Factory* m_d2d = nullptr;
    IDWriteFactory* m_write = nullptr;
    ID2D1DCRenderTarget* m_target = nullptr;
    HDC m_dc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HGDIOBJ m_oldBitmap = nullptr;
    SIZE m_surfaceSize {0, 0};
    float m_alpha = 0.f;
    float m_animWidth = 0.f;
    float m_animHeight = 0.f;
    ULONGLONG m_lastTrimMs = 0;
    bool m_visibleWindow = false;
    bool m_timerRunning = false;
};

Overlay::Overlay()
    : m_impl(std::make_unique<Impl>())
{
}

Overlay::~Overlay() = default;

void Overlay::setLook(const Look& look) { m_impl->setLook(look); }
void Overlay::setConfig(const Config& config) { m_impl->setConfig(config); }
void Overlay::setAudioStatus(AudioStatus status) { m_impl->setAudioStatus(status); }
void Overlay::setConsumers(const ConsumerSummary& consumers) { m_impl->setConsumers(consumers); }
void Overlay::setSelfLogo(const IconBitmap& logo) { m_impl->setSelfLogo(logo); }
void Overlay::setVoiceBanner(const VoiceBanner& banner) { m_impl->setVoiceBanner(banner); }
void Overlay::clearVoiceBanner() { m_impl->clearVoiceBanner(); }
void Overlay::pushSample(SampleStats stats, std::uint64_t nowMs) { m_impl->pushSample(stats, nowMs); }
void Overlay::startPreview(std::uint64_t durationMs) { m_impl->startPreview(durationMs); }
void Overlay::reset() { m_impl->reset(); }
MeterSnapshot Overlay::snapshot() const { return m_impl->snapshot(); }

} // namespace micfeedback
