#pragma once

#include <QRect>

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace ws::windowavoidance {

// Keep the user's width and result capacity. Among positions inside the
// work area, prefer the least overlap, then the least movement from home.
inline QPoint place(const QRect& area, const QRect& obstacle, QSize size, QPoint preferred, int gap = 12)
{
    size = size.boundedTo(area.size());
    const int right = area.x() + area.width() - size.width();
    const int bottom = area.y() + area.height() - size.height();
    const std::array xs {preferred.x(), obstacle.x() - size.width() - gap,
        obstacle.x() + obstacle.width() + gap, area.x(), right};
    const std::array ys {preferred.y(), obstacle.y() - size.height() - gap,
        obstacle.y() + obstacle.height() + gap, area.y(), bottom};
    std::pair<qint64, qint64> best {std::numeric_limits<qint64>::max(), std::numeric_limits<qint64>::max()};
    QPoint chosen = preferred;
    for (int x : xs) {
        for (int y : ys) {
            const QPoint at {std::clamp(x, area.x(), right), std::clamp(y, area.y(), bottom)};
            const QRect overlap = QRect(at, size).intersected(obstacle);
            const qint64 dx = qint64(at.x()) - preferred.x();
            const qint64 dy = qint64(at.y()) - preferred.y();
            const std::pair score {qint64(overlap.width()) * overlap.height(), dx * dx + dy * dy};
            if (score < best) {
                best = score;
                chosen = at;
            }
        }
    }
    return chosen;
}

// Whether `place` finds the window a spot clear of `obstacle`, not over any
// of it. Typed in File Explorer, the box goes there only then (GitHub #141);
// else into its file list (inList). Least overlap alone took a window too
// large to keep clear of, centred, to a corner of the work area: the first
// of four alike, its top left (GitHub #203, "at the top left of the screen").
inline bool clearOf(const QRect& area, const QRect& obstacle, QSize size, QPoint preferred, int gap = 12)
{
    size = size.boundedTo(area.size());
    return !QRect(place(area, obstacle, size, preferred, gap), size).intersects(obstacle);
}

// How far in from a file list's edges the box sits in its corner (inList).
// Opus's file display is one window with its scroll bars: 12 px keeps the
// box off them. File Explorer's list is given without its scroll bars
// and down to the window's bottom (folderview::explorerTypingCorner), and
// there the box sits right in the corner, as Listary's does (GitHub #234).
inline constexpr int kListGap = 12;
inline constexpr int kExplorerListGap = 0;

// Over the file list typed in (Directory Opus, GitHub #82), as Listary opens
// its box: in the list's bottom right corner, `gap` in from its edges; as wide
// and as tall (the room for rows) as the list leaves, between `least` and
// `wanted`. The rectangle's size is the window's width and that room. Larger
// than the list still, it reaches over the lister's other file lists (`lists`,
// all of them together) before the rest of the lister (`frame`: its folder
// tree, viewer, toolbars), from the same corner, and stays on the work area.
// Empty `lists` or `frame`: not known.
inline QRect inList(const QRect& area, const QRect& list, const QRect& lists, const QRect& frame, QSize wanted, QSize least,
    int gap = kListGap)
{
    const auto span = [&](int want, int fewest, int room, int most) {
        return std::min(most, std::max(fewest, std::min(want, room - 2 * gap)));
    };
    const int width = span(wanted.width(), least.width(), list.width(), area.width());
    const int height = span(wanted.height(), least.height(), list.height(), area.height());
    int x = list.x() + list.width() - gap - width;
    int y = list.y() + list.height() - gap - height;
    // Into each of these it fits in, the list first; where it does not, it
    // stays at that corner.
    const auto into = [](int pos, int size, int from, int extent) {
        return size <= extent ? std::clamp(pos, from, from + extent - size) : pos;
    };
    for (const QRect& within : {list, lists.isEmpty() ? list : lists.united(list), frame, area}) {
        if (within.isEmpty())
            continue;
        x = into(x, width, within.x(), within.width());
        y = into(y, height, within.y(), within.height());
    }
    return {x, y, width, height};
}

// Single-edge horizontal resize inside [workLeft, workRight] (physical or logical
// pixels, all in the same coordinate space): keeps the opposite edge fixed
// (`anchorRight`: right edge at `anchorEdge`; otherwise left edge at `anchorEdge`)
// and clamps the width between `minWidth` and the available room up to `maxWidth`.
// Returns `{x, width}`.
inline std::pair<int, int> sideResize(
    int workLeft, int workRight, int minWidth, int maxWidth, int wantedWidth, bool anchorRight, int anchorEdge)
{
    const int room = anchorRight ? std::min(maxWidth, anchorEdge - workLeft)
                                 : std::min(maxWidth, workRight - anchorEdge);
    const int least = std::min(minWidth, std::max(1, room));
    const int width = std::clamp(wantedWidth, least, std::max(least, room));
    const int x = std::clamp(anchorRight ? anchorEdge - width : anchorEdge, workLeft, std::max(workLeft, workRight - width));
    return {x, width};
}

} // namespace ws::windowavoidance
