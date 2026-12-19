#include "Align.h"

#include <algorithm>
#include <cstdlib>
#include <optional>

namespace ws::capture::align {

namespace {

// A box along one axis: its first edge and its last one.
struct Extent {
    int lo = 0;
    int hi = 0;
    int size() const { return hi - lo; }
};

Extent across(const QRect& box)
{
    return {box.x(), box.x() + box.width()};
}

Extent down(const QRect& box)
{
    return {box.y(), box.y() + box.height()};
}

Extent along(const QRect& box, bool x)
{
    return x ? across(box) : down(box);
}

// How far two boxes are apart along an axis, 0 when they overlap there.
int gap(Extent a, Extent b)
{
    return std::max({0, b.lo - a.hi, a.lo - b.hi});
}

// The middle of `to` less the middle of `from`, a half pixel dropped.
int middleStep(Extent from, Extent to)
{
    return ((to.lo + to.hi) - (from.lo + from.hi)) / 2;
}

// The smallest step of those offered, the first of equal ones.
class Nearest {
public:
    explicit Nearest(int reach)
        : m_reach(reach)
    {
    }
    void offer(int step)
    {
        if (std::abs(step) <= m_reach && (!m_best || std::abs(step) < std::abs(*m_best)))
            m_best = step;
    }
    int step() const { return m_best.value_or(0); }

private:
    int m_reach;
    std::optional<int> m_best;
};

int moveStep(Extent box, const QList<QRect>& others, bool x, int reach)
{
    Nearest nearest(reach);
    for (const QRect& other : others) { // the same edges first, where several are as near
        nearest.offer(along(other, x).lo - box.lo);
        nearest.offer(along(other, x).hi - box.hi);
    }
    for (const QRect& other : others)
        nearest.offer(middleStep(box, along(other, x)));
    for (const QRect& other : others) {
        nearest.offer(along(other, x).lo - box.hi);
        nearest.offer(along(other, x).hi - box.lo);
    }
    return nearest.step();
}

// A line at `at` from the one box to the other.
Guide line(int at, const QRect& a, const QRect& b, bool x)
{
    const Extent one = along(a, !x);
    const Extent two = along(b, !x);
    const int lo = std::min(one.lo, two.lo);
    const int hi = std::max(one.hi, two.hi);
    return x ? Guide {Guide::Kind::Edge, QPoint(at, lo), QPoint(at, hi)} : Guide {Guide::Kind::Edge, QPoint(lo, at), QPoint(hi, at)};
}

// The one of `others` nearest to `box` across the axis that `fits`.
template <typename Fits>
std::optional<QRect> nearestOf(const QRect& box, const QList<QRect>& others, bool x, Fits fits)
{
    std::optional<QRect> found;
    for (const QRect& other : others) {
        if (fits(along(other, x))
            && (!found || gap(along(box, !x), along(other, !x)) < gap(along(box, !x), along(*found, !x))))
            found = other;
    }
    return found;
}

// The line at one of `box`'s edges, if another box has an edge there.
bool edgeGuide(const QRect& box, int at, const QList<QRect>& others, bool x, QList<Guide>& guides)
{
    const std::optional<QRect> other = nearestOf(box, others, x, [&](Extent e) { return e.lo == at || e.hi == at; });
    if (other)
        guides.append(line(at, box, *other, x));
    return other.has_value();
}

void moveGuides(const QRect& box, const QList<QRect>& others, bool x, QList<Guide>& guides)
{
    const Extent mine = along(box, x);
    const bool first = edgeGuide(box, mine.lo, others, x, guides);
    const bool last = edgeGuide(box, mine.hi, others, x, guides);
    if (first || last)
        return;
    if (const std::optional<QRect> other = nearestOf(box, others, x, [&](Extent e) { return middleStep(mine, e) == 0; }))
        guides.append(line((along(*other, x).lo + along(*other, x).hi) / 2, box, *other, x));
}

Guide sizeGuide(const QRect& box, bool x)
{
    const QPoint corner(box.x() + box.width(), box.y() + box.height());
    return x ? Guide {Guide::Kind::Width, QPoint(box.x(), corner.y()), corner}
             : Guide {Guide::Kind::Height, QPoint(corner.x(), box.y()), corner};
}

// One axis of a span; what `anchor` and `to` stand for is which way it goes.
struct Ends {
    int anchor = 0;
    int to = 0;
    bool forward = to >= anchor;
    int fixedEdge() const { return forward ? anchor : anchor + 1; }
    int movingEdge() const { return forward ? to + 1 : to; }
};

Ends spanEnds(Ends ends, const Spanning& spanning, const QList<QRect>& others, bool x, int reach, Extent room)
{
    const bool forward = ends.forward;
    const auto inside = [&](int edge) { return edge >= room.lo && edge <= room.hi; };
    if (spanning.anchor) {
        Nearest nearest(reach);
        for (const QRect& other : others) {
            for (const int edge : {along(other, x).lo, along(other, x).hi}) {
                if (inside(edge) && (forward ? edge < ends.movingEdge() : edge > ends.movingEdge()))
                    nearest.offer(edge - ends.fixedEdge());
            }
        }
        ends.anchor += nearest.step();
    }
    const int fixed = ends.fixedEdge();
    Nearest nearest(reach);
    const auto offer = [&](int edge) {
        if (inside(edge) && (forward ? edge > fixed : edge < fixed))
            nearest.offer(edge - ends.movingEdge());
    };
    for (const QRect& other : others) {
        offer(along(other, x).lo);
        offer(along(other, x).hi);
    }
    for (const QRect& other : spanning.alike)
        offer(forward ? fixed + along(other, x).size() : fixed - along(other, x).size());
    ends.to += nearest.step();
    return ends;
}

} // namespace

Moved moved(const QRect& box, const QList<QRect>& others, int reach)
{
    Moved result;
    result.by = QPoint(moveStep(across(box), others, true, reach), moveStep(down(box), others, false, reach));
    const QRect at = box.translated(result.by);
    moveGuides(at, others, true, result.guides);
    moveGuides(at, others, false, result.guides);
    return result;
}

Spanned spanned(Span span, const Spanning& spanning, const QList<QRect>& others, int reach, const QRect& room)
{
    Ends x {span.anchor.x(), span.to.x()};
    Ends y {span.anchor.y(), span.to.y()};
    if (spanning.x)
        x = spanEnds(x, spanning, others, true, reach, across(room));
    if (spanning.y)
        y = spanEnds(y, spanning, others, false, reach, down(room));
    Spanned result;
    result.span = {QPoint(x.anchor, y.anchor), QPoint(x.to, y.to)};

    QRect box = QRect(QPoint(std::min(x.anchor, x.to), std::min(y.anchor, y.to)),
        QPoint(std::max(x.anchor, x.to), std::max(y.anchor, y.to)));
    if (!spanning.x)
        box = QRect(QPoint(spanning.box.left(), box.top()), QPoint(spanning.box.right(), box.bottom()));
    if (!spanning.y)
        box = QRect(QPoint(box.left(), spanning.box.top()), QPoint(box.right(), spanning.box.bottom()));
    const auto show = [&](const Ends& ends, bool horizontal) {
        if (spanning.anchor)
            edgeGuide(box, ends.fixedEdge(), others, horizontal, result.guides);
        if (edgeGuide(box, ends.movingEdge(), others, horizontal, result.guides))
            return;
        const int size = along(box, horizontal).size();
        if (const std::optional<QRect> other = nearestOf(box, spanning.alike, horizontal, [&](Extent e) { return e.size() == size; }))
            result.guides << sizeGuide(*other, horizontal) << sizeGuide(box, horizontal);
    };
    if (spanning.x)
        show(x, true);
    if (spanning.y)
        show(y, false);
    return result;
}

} // namespace ws::capture::align
