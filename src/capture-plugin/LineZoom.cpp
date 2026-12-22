#include "LineZoom.h"

#include <QCoreApplication>
#include <QImageReader>
#include <QPainter>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <thread>

namespace ws::captureplugin {

namespace {

constexpr int kShadow = 18; // the shadow's room on every side, logical px
constexpr int kShadowDown = 4; // and how far it falls
constexpr qint64 kFadeMs = 110;

} // namespace

LineZoom::LineZoom(QObject* parent)
    : QObject(parent)
{
    m_fade.setTimerType(Qt::PreciseTimer);
    m_fade.setInterval(8);
    connect(&m_fade, &QTimer::timeout, this, &LineZoom::fade);
}

QRect LineZoom::windowRect(const QRect& picture, double scale)
{
    const int around = static_cast<int>(std::lround(kShadow * scale)); // as compose()
    return picture.adjusted(-around, -around, around, around);
}

QImage LineZoom::compose(const QImage& picture, QSize pictureSize, double scale)
{
    const int room = static_cast<int>(std::lround(kShadow * scale));
    const int down = static_cast<int>(std::lround(kShadowDown * scale));
    QImage canvas(pictureSize + 2 * QSize(room, room), QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF frame(room, room, pictureSize.width(), pictureSize.height());
    // The shadow: rings round the picture, each fainter than the one inside it.
    painter.setBrush(Qt::NoBrush);
    for (int ring = room - 1; ring >= 0; --ring) {
        const double closeness = 1.0 - static_cast<double>(ring) / room;
        painter.setPen(QPen(QColor(0, 0, 0, static_cast<int>(std::lround(56 * closeness * closeness))), 1.5));
        painter.drawRoundedRect(frame.adjusted(-ring, -ring + down, ring, ring + down), ring, ring);
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
    // Its own pixels, one for one, over whatever of the shadow was under it:
    // a picture with clear parts shows the screen through them, not a shadow.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawImage(QPoint(room, room), picture);
    return canvas;
}

void LineZoom::show(quint64 id, const QString& file, const QRect& picture, double scale)
{
    if (id == 0 || picture.isEmpty()) {
        hide();
        return;
    }
    if (id == m_id && windowRect(picture, scale) == m_rect)
        return;
    hide();
    m_id = id;
    m_rect = windowRect(picture, scale);
    QPointer<LineZoom> self(this);
    std::thread([self, asked = m_asked, file, size = picture.size(), scale] {
        QImage composed;
        try {
            QImageReader reader(file);
            reader.setAllocationLimit(1024); // MB: a screenshot of every monitor
            QImage image = reader.read();
            if (!image.isNull()) {
                if (image.size() != size)
                    image = image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                composed = compose(image.convertToFormat(QImage::Format_ARGB32_Premultiplied), size, scale);
            }
        } catch (...) {
            composed = {};
        }
        QMetaObject::invokeMethod(qApp, [self, asked, composed = std::move(composed)] {
            if (self && self->m_asked == asked && self->m_id != 0)
                self->put(composed);
        }, Qt::QueuedConnection);
    }).detach();
}

void LineZoom::put(const QImage& composed)
{
    // From nothing: fade() brings it in.
    if (composed.size() != m_rect.size() || !m_picture.show(composed, m_rect.topLeft(), 0)) {
        hide();
        return;
    }
    m_since.start();
    m_fade.start();
}

void LineZoom::fade()
{
    const double t = std::min(1.0, static_cast<double>(m_since.elapsed()) / kFadeMs);
    m_picture.move(m_rect.topLeft(), static_cast<int>(std::lround(255 * (1 - std::pow(1 - t, 3)))));
    if (t >= 1)
        m_fade.stop();
}

void LineZoom::hide()
{
    ++m_asked; // one being read is not shown
    m_fade.stop();
    m_id = 0;
    m_rect = {};
    m_picture.hide();
}

} // namespace ws::captureplugin

#include "moc_LineZoom.cpp"
