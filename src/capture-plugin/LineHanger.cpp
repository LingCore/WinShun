#include "LineHanger.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace ws::captureplugin {

namespace {

constexpr int kShadow = 14; // the shadow's room on every side, logical px
constexpr int kShadowDown = 3;
constexpr int kDrop = 6; // it comes from this far above, logical px
constexpr int kIcon = 22;
constexpr double kInMs = 130;
constexpr double kOutMs = 90;

} // namespace

LineHanger::LineHanger(QObject* parent)
    : QObject(parent)
{
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(8);
    connect(&m_timer, &QTimer::timeout, this, &LineHanger::step);
}

QImage LineHanger::compose(int tile, int around, double scale, const LineWindow::Look& look)
{
    QImage canvas(tile + 2 * around, tile + 2 * around, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF face(around, around, tile, tile);
    // The shadow: rings round the tile, each fainter than the one inside it (as LineZoom's).
    const int down = int(std::lround(kShadowDown * scale));
    painter.setBrush(Qt::NoBrush);
    for (int ring = around - down - 1; ring >= 0; --ring) {
        const double closeness = 1.0 - double(ring) / (around - down);
        painter.setPen(QPen(QColor(0, 0, 0, int(std::lround(48 * closeness * closeness))), 1.5));
        painter.drawEllipse(face.adjusted(-ring, -ring + down, ring, ring + down));
    }
    painter.setPen(Qt::NoPen); // and what shows of it under the tile
    painter.setBrush(QColor(0, 0, 0, 48));
    painter.drawEllipse(face.translated(0, down));
    const double edge = std::max(1.0, std::round(scale));
    painter.setPen(QPen(look.edge, edge));
    painter.setBrush(look.card);
    painter.drawEllipse(face.adjusted(edge / 2, edge / 2, -edge / 2, -edge / 2));
    // Its box on whole pixels, about the tile's middle.
    int icon = int(std::lround(kIcon * scale));
    icon += (tile - icon) & 1;
    LineWindow::drawIcon(painter, u"coat-hanger"_s, QRectF(around + (tile - icon) / 2, around + (tile - icon) / 2, icon, icon), look.text);
    return canvas;
}

void LineHanger::show(const QRect& tile, double scale, const LineWindow::Look& look)
{
    const int around = int(std::lround(kShadow * scale));
    m_scale = scale;
    m_at = tile.topLeft() - QPoint(around, around);
    m_alpha = 0;
    m_from = 0;
    m_shown = m_picture.show(compose(tile.width(), around, scale, look), m_at, 0);
    if (!m_shown)
        return;
    m_since.start();
    m_timer.start();
}

void LineHanger::hide()
{
    if (!std::exchange(m_shown, false))
        return;
    m_from = m_alpha;
    m_since.start();
    m_timer.start();
}

void LineHanger::hideNow()
{
    m_timer.stop();
    m_shown = false;
    m_picture.hide();
}

void LineHanger::step()
{
    const double t = std::min(1.0, double(m_since.elapsed()) / (m_shown ? kInMs : kOutMs));
    const double eased = 1 - std::pow(1 - t, 3);
    m_alpha = m_shown ? eased : m_from * (1 - eased);
    const int above = m_shown ? int(std::lround((1 - eased) * kDrop * m_scale)) : 0;
    m_picture.move(m_at - QPoint(0, above), int(std::lround(255 * m_alpha)));
    if (t < 1)
        return;
    m_timer.stop();
    if (!m_shown)
        m_picture.hide();
}

} // namespace ws::captureplugin

#include "moc_LineHanger.cpp"
