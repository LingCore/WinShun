#include "PointerAim.h"

#include "PieGeometry.h"

#include <QCursor>

#include <cmath>
#include <ranges>

namespace ws {

namespace {

constexpr qsizetype kPlaces = 6; // kept of where it has been
constexpr double kStep = 5; // that far back is where it came from: nearer, the hand's shake

} // namespace

bool pointeraim::towards(QPointF from, QPointF at, const QRectF& target) noexcept
{
    if (target.isEmpty())
        return false;
    const auto upright = [&](double x) {
        return pie::inTriangle(at, from, {x, target.top() - kSlop}, {x, target.bottom() + kSlop});
    };
    const auto level = [&](double y) {
        return pie::inTriangle(at, from, {target.left() - kSlop, y}, {target.right() + kSlop, y});
    };
    // The side facing where it came from: beside it, else above or below.
    if (from.x() <= target.left())
        return upright(target.left());
    if (from.x() >= target.right())
        return upright(target.right());
    if (from.y() <= target.top())
        return level(target.top());
    if (from.y() >= target.bottom())
        return level(target.bottom());
    return false;
}

bool PointerAim::heading(QPointF at, const QRectF& target, const QRectF& within)
{
    if (m_trace.isEmpty() || m_trace.constLast() != at) {
        m_trace.append(at);
        if (m_trace.size() > kPlaces)
            m_trace.removeFirst();
    }
    for (const QPointF& from : std::views::reverse(m_trace)) {
        if (std::abs(from.x() - at.x()) + std::abs(from.y() - at.y()) < kStep)
            continue;
        return (within.isEmpty() || within.contains(from)) && pointeraim::towards(from, at, target);
    }
    return false;
}

void PointerAim::forget()
{
    m_trace.clear();
}

bool PointerAim::over(const QRectF& area) const
{
    return area.contains(QPointF(QCursor::pos()));
}

} // namespace ws

#include "moc_PointerAim.cpp"
