#include "TrayBadge.h"

#include <QPainter>
#include <QPointF>

#include <algorithm>

namespace ws::traybadge {

QImage apply(const QImage& base)
{
    if (base.isNull() || base.width() <= 0 || base.height() <= 0)
        return base;

    QImage out = base.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const double side = static_cast<double>(std::min(out.width(), out.height()));
    // Diameter ~38% of the icon with a ~7.5% transparent ring: keeps Win顺's
    // center cross intact at 16-32 px while staying unmistakable at a glance.
    const double radius = std::max(2.5, side * 0.19);
    const double gap = std::max(1.0, side * 0.075);
    const QPointF center(static_cast<double>(out.width()) - radius, static_cast<double>(out.height()) - radius);

    QPainter painter(&out);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);

    // Carve a transparent moat around the dot (DestinationOut with an opaque
    // brush keeps Qt's antialiased edge mask intact).
    painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
    painter.setBrush(Qt::black);
    painter.drawEllipse(center, radius + gap, radius + gap);

    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setBrush(kDotColor);
    painter.drawEllipse(center, radius, radius);
    return out;
}

} // namespace ws::traybadge
