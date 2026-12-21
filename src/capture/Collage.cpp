#include "Collage.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace ws::capture::collage {

Placement place(std::span<const QSize> sizes, const Layout& layout)
{
    if (sizes.empty())
        return {};
    const bool down = layout.direction == Direction::Down;
    const qint64 gap = std::clamp(layout.gap, 0, kMaxSpace);
    const qint64 margin = std::clamp(layout.margin, 0, kMaxSpace);
    // Along: the direction they follow each other in; across: the other.
    qint64 along = 0;
    qint64 across = 0;
    for (const QSize& size : sizes) {
        along += std::max(0, down ? size.height() : size.width());
        across = std::max<qint64>(across, std::max(0, down ? size.width() : size.height()));
    }
    along += gap * qint64(sizes.size() - 1) + 2 * margin;
    across += 2 * margin;
    if (along > kMaxSide || across > kMaxSide)
        return {};
    Placement placement;
    placement.size = down ? QSize(int(across), int(along)) : QSize(int(along), int(across));
    placement.rects.reserve(sizes.size());
    qint64 at = margin;
    for (const QSize& size : sizes) {
        const int length = std::max(0, down ? size.height() : size.width());
        const int breadth = std::max(0, down ? size.width() : size.height());
        const qint64 room = across - 2 * margin - breadth;
        const qint64 side = margin
            + (layout.align == Align::Start ? 0 : layout.align == Align::Middle ? room / 2 : room);
        placement.rects.push_back(down ? QRect(int(side), int(at), breadth, length) : QRect(int(at), int(side), length, breadth));
        at += length + gap;
    }
    return placement;
}

QColor color(Background background)
{
    switch (background) {
    case Background::White: return Qt::white;
    case Background::Grey: return QColor(0xED, 0xED, 0xED);
    case Background::Black: return Qt::black;
    case Background::Clear: return Qt::transparent;
    }
    return Qt::white;
}

QImage compose(std::span<const QImage> pictures, const Layout& layout, double scale)
{
    if (pictures.empty() || !(scale > 0))
        return {};
    std::vector<QSize> sizes;
    sizes.reserve(pictures.size());
    for (const QImage& picture : pictures)
        sizes.push_back(picture.size());
    const Placement placement = place(sizes, layout);
    if (placement.size.isEmpty())
        return {};
    const QSize size(std::max(1, int(std::ceil(placement.size.width() * scale))),
        std::max(1, int(std::ceil(placement.size.height() * scale))));
    const bool clear = layout.background == Background::Clear;
    QImage whole(size, clear ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    if (whole.isNull())
        return {};
    whole.fill(color(layout.background));
    QPainter painter(&whole);
    if (scale != 1.0) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.scale(scale, scale);
    }
    for (std::size_t i = 0; i < pictures.size(); ++i) {
        if (!pictures[i].isNull())
            painter.drawImage(placement.rects[i], pictures[i], pictures[i].rect());
    }
    painter.end();
    whole.setDevicePixelRatio(pictures.front().devicePixelRatio());
    return whole;
}

} // namespace ws::capture::collage
