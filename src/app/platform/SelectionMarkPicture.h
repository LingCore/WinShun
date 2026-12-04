#pragma once

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QRectF>
#include <QSize>

#include <algorithm>
#include <cmath>

namespace ws::win {

// What SelectionMark shows over the file another program has selected,
// `size` in device pixels on a monitor at `dpi`: a line in the accent colour,
// one pixel wide at 100 % and whole pixels at every scale, rounded as
// Windows 11 rounds Explorer's selection or square (Windows 10).
//
// The line alone, nothing inside it: the file's name and icon under it are
// another program's, in colours of its own, and stay exactly as that program
// drew them. A tint of the accent over them made a light Explorer's row
// darker and its name harder to read (GitHub #556).
inline QImage selectionMarkPicture(QSize size, unsigned dpi, QColor accent, bool rounded)
{
    const qreal scale = dpi / 96.0;
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    // Whole device pixels, on the pixel grid: crisp at every scale.
    const qreal line = std::max<qreal>(1, std::round(scale));
    // The band between two outlines, filled: a pen's stroke left a square
    // frame's corner pixels half there (a thin line's joins are not mitred).
    const QRectF outer(QPointF(0, 0), size);
    const QRectF inner = outer.adjusted(line, line, -line, -line);
    QPainterPath band;
    band.setFillRule(Qt::OddEvenFill);
    if (rounded) {
        const qreal radius = std::round(4 * scale); // of the line's middle
        band.addRoundedRect(outer, radius + line / 2, radius + line / 2);
        band.addRoundedRect(inner, radius - line / 2, radius - line / 2);
    } else {
        band.addRect(outer);
        band.addRect(inner);
    }
    painter.fillPath(band, accent);
    return image;
}

} // namespace ws::win
