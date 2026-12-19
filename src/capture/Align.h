#pragma once

#include <QList>
#include <QPoint>
#include <QRect>

// Annotations dragged near one another line up (官网 b2455c72: frames round a
// row of buttons that came out uneven). A box that is moved holds to another's
// edges and middle, one that is drawn or resized to another's edges and to its
// width and height. Only whole image pixels; positions of edges are the lines
// between pixels, a box's right one being right() + 1.
namespace ws::capture::align {

// What to show while a drag holds to something.
struct Guide {
    enum class Kind : quint8 {
        Edge, // a line through the edges (or middles) that are level
        Width, // under a box as wide as the one dragged, and under that one
        Height, // beside one as high
    };
    Kind kind = Kind::Edge;
    QPoint from; // edge positions: level with `to`, or upright over it
    QPoint to;
    bool operator==(const Guide&) const = default;
};

struct Moved {
    QPoint by; // further than the mouse went
    QList<Guide> guides;
};
// `box`, where the mouse has it, held to what is within `reach` pixels of it.
Moved moved(const QRect& box, const QList<QRect>& others, int reach);

// A box spans from the pixel `anchor` to the pixel under the mouse, `to`.
struct Span {
    QPoint anchor;
    QPoint to;
};
struct Spanned {
    Span span;
    QList<Guide> guides;
};
// What a drag changes (both ends of a box being drawn, one of a box resized),
// and the boxes whose size it may take.
struct Spanning {
    bool x = true;
    bool y = true;
    bool anchor = true;
    QRect box; // resized along one axis: the box, for the extent along the other
    QList<QRect> alike;
};
// `span` held to what is within `reach` pixels, inside `room`.
Spanned spanned(Span span, const Spanning& spanning, const QList<QRect>& others, int reach, const QRect& room);

} // namespace ws::capture::align
