// Pure layout geometry for WinShunBreak's notice bar and break screens.
// Keeps both windows strictly inside a single monitor's bounds across
// multi-monitor arrangements (including negative coordinates, mixed DPI,
// portrait displays and high scaling) so buttons never straddle a bezel.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace brk {

struct Rect {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;

    constexpr std::int32_t width() const { return right - left; }
    constexpr std::int32_t height() const { return bottom - top; }
    constexpr bool empty() const { return right <= left || bottom <= top; }
};

struct Point {
    std::int32_t x = 0;
    std::int32_t y = 0;
};

struct RectF {
    float left = 0;
    float top = 0;
    float right = 0;
    float bottom = 0;

    constexpr float width() const { return right - left; }
    constexpr float height() const { return bottom - top; }
};

struct PillLayout {
    Point pos {};
    int surfaceWidth = 0;
    int surfaceHeight = 0;
    float margin = 0;
    RectF body {};
    float bodyRadius = 0;
    float buttonRadius = 0;
    float textX = 0;
    float textY = 0;
    float textWidth = 0;
    bool stacked = false;
    std::vector<RectF> buttons;
};

struct BreakScreenFrame {
    float scale = 1.f;
    int width = 0;
    int height = 0;
    int ex = 0;
    int ey = 0;
    int surfaceWidth = 0;
    int surfaceHeight = 0;
    Point pos {};
};

struct BreakButtonsLayout {
    std::vector<RectF> buttons;
    float hintTop = 0;
    float bottomNeeded = 0;
};

inline float dpiScaleOf(std::uint32_t dpi)
{
    return static_cast<float>(std::max<std::uint32_t>(dpi, 96u)) / 96.f;
}

inline float pillShadowMargin(const Rect& work, float scale)
{
    const float base = std::round(16.f * scale);
    if (work.empty())
        return base;
    const float limit = std::floor(static_cast<float>(work.width()) * 0.08f);
    return std::max(0.f, std::min(base, limit));
}

inline float pillMaxBodyWidth(const Rect& work, std::uint32_t dpi)
{
    const float s = dpiScaleOf(dpi);
    const float margin = pillShadowMargin(work, s);
    return std::max(1.f, static_cast<float>(work.width()) - 2.f * margin);
}

inline float pillMaxTextWidth(const Rect& work, std::uint32_t dpi)
{
    const float s = dpiScaleOf(dpi);
    const float padX = std::round(16.f * s);
    return std::max(1.f, pillMaxBodyWidth(work, dpi) - 2.f * padX);
}

inline bool pillFitsSingleRow(const Rect& work, std::uint32_t dpi, float textWidth, const std::vector<float>& buttonWidths)
{
    if (work.empty())
        return true;
    const float s = dpiScaleOf(dpi);
    const auto px = [s](float logical) { return std::round(logical * s); };
    const float padLeft = px(20.f);
    const float padRight = buttonWidths.empty() ? padLeft : px(8.f);
    const float gap = px(8.f);
    float buttonsWidth = 0;
    for (float bw : buttonWidths)
        buttonsWidth += bw;
    if (!buttonWidths.empty())
        buttonsWidth += gap * static_cast<float>(buttonWidths.size() - 1) + px(16.f);
    const float width = padLeft + std::ceil(textWidth) + buttonsWidth + padRight;
    return width <= pillMaxBodyWidth(work, dpi);
}

inline PillLayout layoutPill(const Rect& work, std::uint32_t dpi, float textWidth, float textHeight,
    const std::vector<float>& buttonWidths, bool rounded, bool forceStacked = false)
{
    PillLayout out;
    if (work.empty())
        return out;

    const float s = dpiScaleOf(dpi);
    const auto px = [s](float logical) { return std::round(logical * s); };
    const float margin = pillShadowMargin(work, s);
    const float maxBodyWidth = std::max(1.f, static_cast<float>(work.width()) - 2.f * margin);
    const float gap = px(8.f);
    const float bh = px(32.f);

    const float padLeft = px(20.f);
    const float padRight = buttonWidths.empty() ? padLeft : px(8.f);
    float singleButtonsWidth = 0;
    for (float bw : buttonWidths)
        singleButtonsWidth += bw;
    if (!buttonWidths.empty())
        singleButtonsWidth += gap * static_cast<float>(buttonWidths.size() - 1) + px(16.f);
    const float singleWidth = padLeft + std::ceil(textWidth) + singleButtonsWidth + padRight;
    const bool stacked = forceStacked || singleWidth > maxBodyWidth;

    out.margin = margin;
    out.stacked = stacked;
    out.buttonRadius = rounded ? bh / 2.f : 0.f;

    float bodyWidth = 0;
    float bodyHeight = 0;
    if (!stacked) {
        bodyWidth = singleWidth;
        bodyHeight = std::max(px(48.f), std::ceil(textHeight) + px(16.f));
        out.body = {margin, margin, margin + bodyWidth, margin + bodyHeight};
        out.bodyRadius = rounded ? bodyHeight / 2.f : 0.f;
        out.textX = out.body.left + padLeft;
        out.textY = std::round(out.body.top + (bodyHeight - textHeight) / 2.f);
        out.textWidth = std::ceil(textWidth);
        float x = out.body.left + padLeft + std::ceil(textWidth) + px(16.f);
        const float by = out.body.top + std::round((bodyHeight - bh) / 2.f);
        out.buttons.reserve(buttonWidths.size());
        for (float bw : buttonWidths) {
            out.buttons.push_back({x, by, x + bw, by + bh});
            x += bw + gap;
        }
    } else {
        const float cardPadX = px(16.f);
        const float cardPadY = px(12.f);
        const float rowGap = px(10.f);
        const float maxInner = std::max(1.f, maxBodyWidth - 2.f * cardPadX);

        struct Row {
            std::size_t start = 0;
            std::size_t count = 0;
            float width = 0;
        };
        std::vector<Row> rows;
        float widestRow = 0;
        for (std::size_t i = 0; i < buttonWidths.size(); ++i) {
            const float bw = std::min(buttonWidths[i], maxInner);
            if (rows.empty() || rows.back().width + gap + bw > maxInner) {
                rows.push_back({i, 1, bw});
            } else {
                rows.back().count += 1;
                rows.back().width += gap + bw;
            }
            widestRow = std::max(widestRow, rows.back().width);
        }

        const float clampedTextW = std::min(std::ceil(textWidth), maxInner);
        bodyWidth = std::min(maxBodyWidth, std::max(clampedTextW, widestRow) + 2.f * cardPadX);
        bodyHeight = cardPadY + std::ceil(textHeight);
        if (!rows.empty())
            bodyHeight += rowGap + static_cast<float>(rows.size()) * bh + static_cast<float>(rows.size() - 1) * gap;
        bodyHeight += cardPadY;

        out.body = {margin, margin, margin + bodyWidth, margin + bodyHeight};
        out.bodyRadius = rounded ? std::min(px(16.f), bodyHeight / 2.f) : 0.f;
        out.textWidth = std::max(1.f, bodyWidth - 2.f * cardPadX);
        out.textX = out.body.left + cardPadX;
        out.textY = out.body.top + cardPadY;

        out.buttons.resize(buttonWidths.size());
        float by = out.textY + std::ceil(textHeight) + rowGap;
        for (const Row& row : rows) {
            float x = out.body.left + std::round((bodyWidth - row.width) / 2.f);
            for (std::size_t k = 0; k < row.count; ++k) {
                const std::size_t idx = row.start + k;
                const float bw = std::min(buttonWidths[idx], maxInner);
                out.buttons[idx] = {x, by, x + bw, by + bh};
                x += bw + gap;
            }
            by += bh + gap;
        }
    }

    out.surfaceWidth = std::min(work.width(), std::max(1, static_cast<int>(std::ceil(bodyWidth + 2.f * margin))));
    out.surfaceHeight = std::min(work.height(), std::max(1, static_cast<int>(std::ceil(bodyHeight + 2.f * margin))));

    const std::int32_t centeredX = work.left + (work.width() - out.surfaceWidth) / 2;
    const std::int32_t topY = work.top + static_cast<std::int32_t>(px(16.f) - margin);
    out.pos.x = std::clamp(centeredX, work.left, std::max(work.left, work.right - out.surfaceWidth));
    out.pos.y = std::clamp(topY, work.top, std::max(work.top, work.bottom - out.surfaceHeight));
    return out;
}

inline BreakButtonsLayout layoutBreakButtons(float contentWidth, float scale, const std::vector<float>& buttonWidths)
{
    BreakButtonsLayout out;
    const auto px = [scale](float logical) { return std::round(logical * scale); };
    if (buttonWidths.empty()) {
        out.hintTop = px(288.f);
        out.bottomNeeded = out.hintTop + px(48.f);
        return out;
    }

    const float bh = px(36.f);
    const float gap = px(12.f);
    const float rowGap = px(10.f);
    const float padX = px(20.f);
    const float maxInner = std::max(1.f, contentWidth - 2.f * padX);

    struct Row {
        std::size_t start = 0;
        std::size_t count = 0;
        float width = 0;
    };
    std::vector<Row> rows;
    for (std::size_t i = 0; i < buttonWidths.size(); ++i) {
        const float bw = std::min(buttonWidths[i], maxInner);
        if (rows.empty() || rows.back().width + gap + bw > maxInner) {
            rows.push_back({i, 1, bw});
        } else {
            rows.back().count += 1;
            rows.back().width += gap + bw;
        }
    }

    out.buttons.resize(buttonWidths.size());
    float top = px(282.f);
    for (const Row& row : rows) {
        float x = std::round((contentWidth - row.width) / 2.f);
        for (std::size_t k = 0; k < row.count; ++k) {
            const std::size_t idx = row.start + k;
            const float bw = std::min(buttonWidths[idx], maxInner);
            out.buttons[idx] = {x, top, x + bw, top + bh};
            x += bw + gap;
        }
        top += bh + rowGap;
    }
    const float lastBottom = top - rowGap;
    out.hintTop = lastBottom + px(16.f);
    out.bottomNeeded = out.hintTop + px(46.f);
    return out;
}

inline BreakScreenFrame layoutBreakScreen(const Rect& monitor, std::uint32_t dpi, float minContentHeight = 0.f)
{
    BreakScreenFrame out;
    if (monitor.empty())
        return out;

    const std::int32_t mw = monitor.width();
    const std::int32_t mh = monitor.height();
    const float dpiScale = dpiScaleOf(dpi);
    const float fitX = static_cast<float>(mw) / 640.f;
    const float fitY = static_cast<float>(mh) / 400.f;
    out.scale = std::max(0.35f, std::min({dpiScale, fitX, fitY}));

    const float baseW = std::round(640.f * out.scale);
    const float baseH = std::max(std::round(380.f * out.scale), std::ceil(minContentHeight));
    out.width = std::min(mw, std::max(1, static_cast<int>(baseW)));
    out.height = std::min(mh, std::max(1, static_cast<int>(baseH)));

    const int desiredEx = static_cast<int>(std::lround(out.width * 0.3));
    const int desiredEy = static_cast<int>(std::lround(out.height * 0.3));
    out.ex = std::min(desiredEx, std::max(0, (mw - out.width) / 2));
    out.ey = std::min(desiredEy, std::max(0, (mh - out.height) / 2));

    out.surfaceWidth = out.width + 2 * out.ex;
    out.surfaceHeight = out.height + 2 * out.ey;

    const std::int32_t lift = static_cast<std::int32_t>(std::round(40.f * out.scale));
    const std::int32_t centeredX = monitor.left + (mw - out.surfaceWidth) / 2;
    const std::int32_t centeredY = monitor.top + (mh - out.surfaceHeight) / 2 - lift;
    out.pos.x = std::clamp(centeredX, monitor.left, std::max(monitor.left, monitor.right - out.surfaceWidth));
    out.pos.y = std::clamp(centeredY, monitor.top, std::max(monitor.top, monitor.bottom - out.surfaceHeight));
    return out;
}

inline bool shouldPreferCursorMonitor(bool hasForeground, bool visible, bool iconic, bool isDesktopShell)
{
    return !hasForeground || !visible || iconic || isDesktopShell;
}

} // namespace brk
