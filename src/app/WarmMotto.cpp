#include "WarmMotto.h"

#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ws {
namespace {

qreal snapToDevice(qreal value, qreal dpr)
{
    return std::round(value * dpr) / dpr;
}

qreal smoothStep(qreal t)
{
    const qreal x = std::clamp(t, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

QColor withAlpha(QColor color, qreal alpha)
{
    color.setAlphaF(static_cast<float>(std::clamp(alpha, 0.0, 1.0)));
    return color;
}

} // namespace

WarmMotto::WarmMotto(QQuickItem* parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    // Painted at exact device-pixel resolution; never scaled.
    setSmooth(false);
    connect(this, &WarmMotto::changed, this, [this] { update(); });
}

void WarmMotto::paint(QPainter* painter)
{
    if (m_text.isEmpty() || width() <= 0 || height() <= 0)
        return;

    const qreal reveal = smoothStep(m_reveal);
    if (reveal <= 0.001)
        return;

    const qreal dpr = std::max(1.0, m_dpr);
    const qreal availWidth = std::max(1.0, width() - 12.0);

    // Inherit the application's UI font (including NoSubpixelAntialias on Mica).
    // Regular weight keeps strokes refined and airy like the sidebar silk curves.
    QFont font = QGuiApplication::font();
    font.setPixelSize(std::max(10, m_pixelSize));
    font.setWeight(QFont::Normal);
    font.setLetterSpacing(QFont::AbsoluteSpacing, m_text.size() <= 12 ? 2.2 : 0.4);

    QFontMetricsF metrics(font);
    qreal textWidth = metrics.horizontalAdvance(m_text);
    if (textWidth > availWidth) {
        font.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
        metrics = QFontMetricsF(font);
        textWidth = metrics.horizontalAdvance(m_text);
    }
    if (textWidth > availWidth && textWidth > 0) {
        const qreal ratio = availWidth / textWidth;
        font.setPointSizeF(std::max(8.0, (m_pixelSize * 72.0 / 96.0) * ratio));
        metrics = QFontMetricsF(font);
        textWidth = metrics.horizontalAdvance(m_text);
    }

    const qreal cx = width() / 2.0;
    const qreal lineY = snapToDevice(5.0, dpr);
    const qreal textCenterY = lineY + 15.0 + metrics.height() / 2.0;
    const qreal textX = snapToDevice(cx - textWidth / 2.0, dpr);
    const qreal baselineY = snapToDevice(textCenterY + (metrics.ascent() - metrics.descent()) / 2.0, dpr);

    const bool sweeping = m_phase >= 0.0 && m_phase <= 1.0;
    const qreal sweepPos = sweeping ? (-0.28 + 1.56 * smoothStep(m_phase)) : -1.0;
    const qreal env = sweeping ? std::sin(std::numbers::pi * m_phase) : 0.0;
    const qreal spotX = textX + sweepPos * textWidth;

    painter->setRenderHint(QPainter::Antialiasing, true);

    // 1. A 1-device-pixel tapered silk hairline echoing onboarding-rail-dark/light.svg,
    // bridging the key hint above and the warm motto below with zero background haze.
    {
        const qreal halfLen = std::min(textWidth * 0.46, 68.0) * (0.45 + 0.55 * reveal);
        const qreal x0 = cx - halfLen;
        const qreal x1 = cx + halfLen;
        const qreal thickness = 1.0 / dpr;
        const qreal baseAlpha = (m_dark ? 0.34 : 0.40) * reveal + (m_hovered ? 0.14 : 0.0);

        QLinearGradient thread(x0, lineY, x1, lineY);
        if (m_dark) {
            thread.setColorAt(0.00, withAlpha(QColor(255, 114, 100), 0.0));
            thread.setColorAt(0.24, withAlpha(QColor(255, 154, 102), baseAlpha * 0.85));
            thread.setColorAt(0.50, withAlpha(QColor(255, 206, 104), baseAlpha));
            thread.setColorAt(0.76, withAlpha(QColor(69, 217, 124), baseAlpha * 0.72));
            thread.setColorAt(1.00, withAlpha(QColor(56, 189, 248), 0.0));
        } else {
            thread.setColorAt(0.00, withAlpha(QColor(255, 90, 74), 0.0));
            thread.setColorAt(0.24, withAlpha(QColor(245, 134, 56), baseAlpha * 0.85));
            thread.setColorAt(0.50, withAlpha(QColor(245, 166, 35), baseAlpha));
            thread.setColorAt(0.76, withAlpha(QColor(38, 186, 92), baseAlpha * 0.72));
            thread.setColorAt(1.00, withAlpha(QColor(14, 165, 233), 0.0));
        }
        painter->fillRect(QRectF(x0, lineY, x1 - x0, thickness), thread);

        // Synced warm light glint gliding quietly along the hairline during the sweep.
        if (sweeping && env > 0.01 && halfLen > 1.0) {
            const qreal glintHalf = std::max(18.0, halfLen * 0.42);
            QLinearGradient glint(spotX - glintHalf, lineY, spotX + glintHalf, lineY);
            const QColor peak = m_dark ? QColor(255, 248, 224) : QColor(255, 186, 56);
            glint.setColorAt(0.0, withAlpha(peak, 0.0));
            glint.setColorAt(0.5, withAlpha(peak, (m_dark ? 0.85 : 0.75) * env * reveal));
            glint.setColorAt(1.0, withAlpha(peak, 0.0));
            painter->save();
            painter->setClipRect(QRectF(x0 + 4.0, lineY - 0.5, std::max(0.0, (x1 - x0) - 8.0), thickness + 1.0));
            painter->fillRect(QRectF(x0, lineY, x1 - x0, thickness), glint);
            painter->restore();
        }
    }

    // 2. Render crisp text into an exact device-pixel buffer, then paint the
    // warm silk gradient and angled specular gleam strictly inside the strokes.
    const int pixW = std::max(1, static_cast<int>(std::ceil(width() * dpr)));
    const int pixH = std::max(1, static_cast<int>(std::ceil(height() * dpr)));
    QImage mask(pixW, pixH, QImage::Format_ARGB32_Premultiplied);
    mask.setDevicePixelRatio(dpr);
    mask.fill(Qt::transparent);

    {
        QPainter mp(&mask);
        mp.setRenderHint(QPainter::TextAntialiasing, true);
        mp.setFont(font);
        mp.setPen(Qt::white);
        mp.drawText(QPointF(textX, baselineY), m_text);

        // Luminous warm champagne-coral-gold ink: vibrant and warm, yet refined
        // enough to sit directly on Mica with zero halo.
        const qreal drift = sweeping ? (env * 0.07) : 0.0;
        const qreal lift = m_hovered ? 0.06 : 0.0;
        QLinearGradient ink(textX, 0.0, textX + std::max(1.0, textWidth), 0.0);
        if (m_dark) {
            ink.setColorAt(0.00, QColor(255, 162, 138)); // warm pearl-coral
            ink.setColorAt(std::clamp(0.35 + drift, 0.15, 0.55), QColor(255, 212, 134)); // sunlit warm gold
            ink.setColorAt(std::clamp(0.68 + drift, 0.50, 0.86), QColor(255, 236, 184)); // luminous champagne
            ink.setColorAt(1.00, QColor(255, 174, 138)); // warm coral-peach
        } else {
            ink.setColorAt(0.00, QColor(204, 72, 62)); // refined coral-crimson
            ink.setColorAt(std::clamp(0.36 + drift, 0.15, 0.56), QColor(214, 108, 34)); // warm sunset amber
            ink.setColorAt(std::clamp(0.70 + drift, 0.50, 0.86), QColor(190, 126, 20)); // rich golden ochre
            ink.setColorAt(1.00, QColor(204, 78, 70)); // warm rose-coral
        }
        mp.setCompositionMode(QPainter::CompositionMode_SourceIn);
        mp.fillRect(QRectF(0.0, 0.0, width(), height()), ink);

        // Gentle hover warmth lift strictly inside the letterforms.
        if (lift > 0.001) {
            mp.setCompositionMode(QPainter::CompositionMode_SourceAtop);
            mp.fillRect(QRectF(0.0, 0.0, width(), height()),
                        withAlpha(m_dark ? QColor(255, 246, 224) : QColor(255, 196, 76), lift * 2.5));
        }

        // Crisp angled silk sheen sweeping strictly inside the letterforms.
        if (sweeping && env > 0.005) {
            const qreal bandHalf = std::max(28.0, textWidth * 0.24);
            const qreal tiltY = bandHalf * 0.34;
            QLinearGradient gleam(spotX - bandHalf, textCenterY - tiltY, spotX + bandHalf, textCenterY + tiltY);
            const QColor gold = m_dark ? QColor(255, 234, 176) : QColor(255, 182, 52);
            const QColor peak = m_dark ? QColor(255, 253, 246) : QColor(255, 218, 92);
            gleam.setColorAt(0.00, withAlpha(gold, 0.0));
            gleam.setColorAt(0.34, withAlpha(gold, (m_dark ? 0.34 : 0.28) * env));
            gleam.setColorAt(0.50, withAlpha(peak, (m_dark ? 0.94 : 0.66) * env));
            gleam.setColorAt(0.66, withAlpha(gold, (m_dark ? 0.34 : 0.28) * env));
            gleam.setColorAt(1.00, withAlpha(gold, 0.0));
            mp.setCompositionMode(QPainter::CompositionMode_SourceAtop);
            mp.fillRect(QRectF(0.0, 0.0, width(), height()), gleam);
        }

        // Smooth left-to-right feather reveal on first appearance.
        if (reveal < 0.999) {
            const qreal edge = textX + (textWidth + 32.0) * reveal;
            QLinearGradient wiper(edge - 36.0, 0.0, edge, 0.0);
            wiper.setColorAt(0.0, Qt::white);
            wiper.setColorAt(1.0, Qt::transparent);
            mp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            mp.fillRect(QRectF(0.0, 0.0, width(), height()), wiper);
        }
    }

    painter->drawImage(QPointF(0.0, 0.0), mask);
}

} // namespace ws

#include "moc_WarmMotto.cpp"
