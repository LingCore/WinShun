#pragma once

#include <QRect>
#include <QStringView>

#include <algorithm>

namespace ws {

enum class QuickGridSide {
    None,
    Right,
    Left,
};

struct QuickGridPlacement {
    QRect rect;
    QuickGridSide side = QuickGridSide::None;
    bool compact = false;

    bool valid() const noexcept { return side != QuickGridSide::None && rect.isValid(); }
};

namespace quickgridplacement {

inline constexpr int kGap = 6;
inline constexpr int kEdgeMargin = 8;
inline constexpr int kSideHysteresis = 16;
inline constexpr int kPad = 10;
inline constexpr int kCellGap = 6;
inline constexpr int kMinTile = 44;

inline int tileSizeForDensity(QStringView density) noexcept
{
    if (density == u"compact")
        return 56;
    if (density == u"spacious")
        return 80;
    return 68;
}

inline int panelSideForTile(int gridSize, int tileSize) noexcept
{
    if (gridSize <= 0 || tileSize <= 0)
        return 0;
    return 2 * kPad + gridSize * tileSize + (gridSize - 1) * kCellGap;
}

inline int maxTileForSpan(int gridSize, int maxSpan) noexcept
{
    if (gridSize <= 0)
        return 0;
    const int chrome = 2 * kPad + (gridSize - 1) * kCellGap;
    if (maxSpan <= chrome)
        return 0;
    return (maxSpan - chrome) / gridSize;
}

inline int preferredWidth(int columns, QStringView density) noexcept
{
    return panelSideForTile(columns, tileSizeForDensity(density));
}

inline int preferredHeight(int rows, QStringView density) noexcept
{
    return panelSideForTile(rows, tileSizeForDensity(density));
}

// Compute the detached columns×rows Quick Grid panel rect beside `launcher` inside `area`
// (all in logical pixels on the launcher's screen). Every individual tile is strictly square
// (tileSize × tileSize), while the panel adapts to columns × rows.
// Priority:
//   1. Right side at full target tile size (respecting Left hysteresis).
//   2. Left side at full target tile size.
//   3. Whichever side fits a larger tile >= minTile (floored to exact per-tile pixels).
//   4. Hidden if neither side fits minTile. Never covers `launcher`.
inline QuickGridPlacement placeQuickGrid(
    const QRect& area,
    const QRect& launcher,
    int columns,
    int rows,
    int preferredTile,
    int minTile = kMinTile,
    QuickGridSide previousSide = QuickGridSide::None) noexcept
{
    if (!area.isValid() || !launcher.isValid() || columns < 1 || rows < 1 || preferredTile <= 0 || minTile <= 0)
        return {};

    const int effMinTile = std::min(minTile, preferredTile);
    const int maxAvailHeight = area.height() - 2 * kEdgeMargin;
    const int maxTileByHeight = std::min(preferredTile, maxTileForSpan(rows, maxAvailHeight));
    if (maxTileByHeight < effMinTile)
        return {};

    const int rightStart = launcher.right() + 1 + kGap;
    const int rightLimit = area.right() - kEdgeMargin;
    const int rightRoom = rightLimit - rightStart + 1;

    const int leftLimit = area.left() + kEdgeMargin;
    const int leftEnd = launcher.left() - kGap; // exclusive
    const int leftRoom = leftEnd - leftLimit;

    const auto fitTile = [&](int room) noexcept -> int {
        if (room <= 0)
            return 0;
        const int t = std::min(maxTileByHeight, maxTileForSpan(columns, room));
        return t >= effMinTile ? t : 0;
    };

    const int rightTile = fitTile(rightRoom);
    const int leftTile = fitTile(leftRoom);
    if (rightTile == 0 && leftTile == 0)
        return {};

    const int targetWidth = panelSideForTile(columns, maxTileByHeight);
    QuickGridSide side = QuickGridSide::None;
    int chosenTile = 0;

    if (previousSide == QuickGridSide::Left
        && leftTile == maxTileByHeight
        && rightRoom < targetWidth + kSideHysteresis) {
        side = QuickGridSide::Left;
        chosenTile = leftTile;
    } else if (rightTile == maxTileByHeight) {
        side = QuickGridSide::Right;
        chosenTile = rightTile;
    } else if (leftTile == maxTileByHeight) {
        side = QuickGridSide::Left;
        chosenTile = leftTile;
    } else {
        const int rightW = panelSideForTile(columns, rightTile);
        const int leftW = panelSideForTile(columns, leftTile);
        if (previousSide == QuickGridSide::Left
            && leftTile > 0
            && rightW - leftW < kSideHysteresis) {
            side = QuickGridSide::Left;
            chosenTile = leftTile;
        } else if (previousSide == QuickGridSide::Right
                   && rightTile > 0
                   && leftW - rightW < kSideHysteresis) {
            side = QuickGridSide::Right;
            chosenTile = rightTile;
        } else if (rightTile >= leftTile) {
            side = QuickGridSide::Right;
            chosenTile = rightTile;
        } else {
            side = QuickGridSide::Left;
            chosenTile = leftTile;
        }
    }

    const int boxWidth = panelSideForTile(columns, chosenTile);
    const int boxHeight = panelSideForTile(rows, chosenTile);
    const bool compact = chosenTile < preferredTile;

    const int x = side == QuickGridSide::Right ? rightStart : (leftEnd - boxWidth);
    const int minTop = area.top() + kEdgeMargin;
    const int maxTop = std::max(minTop, area.bottom() + 1 - kEdgeMargin - boxHeight);
    const int y = std::clamp(launcher.top(), minTop, maxTop);

    const QRect rect(x, y, boxWidth, boxHeight);
    if (!rect.isValid() || rect.intersects(launcher) || !area.contains(rect))
        return {};

    return {rect, side, compact};
}

} // namespace quickgridplacement

} // namespace ws
