#pragma once

#include <QQuickPaintedItem>
#include <QString>
#include <QtQml/qqmlregistration.h>

namespace ws {

// A short greeting paired with a tapered brand silk hairline, painted in warm
// luminous gradient ink with a crisp angled sheen gliding strictly inside the
// strokes (no background haze, so the Mica backdrop stays pure and immersive).
// Rendered into a device-pixel QImage so D3D11 and the software renderer draw
// identical, sharp text at 100%-175% scaling.
class WarmMotto : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString text MEMBER m_text NOTIFY changed FINAL)
    Q_PROPERTY(bool dark MEMBER m_dark NOTIFY changed FINAL)
    Q_PROPERTY(int pixelSize MEMBER m_pixelSize NOTIFY changed FINAL)
    Q_PROPERTY(qreal dpr MEMBER m_dpr NOTIFY changed FINAL)
    // Shimmer sweep progress in [0, 1]; outside that range draws the resting state.
    Q_PROPERTY(qreal phase MEMBER m_phase NOTIFY changed FINAL)
    // Gentle left-to-right entrance reveal in [0, 1].
    Q_PROPERTY(qreal reveal MEMBER m_reveal NOTIFY changed FINAL)
    Q_PROPERTY(bool hovered MEMBER m_hovered NOTIFY changed FINAL)

public:
    explicit WarmMotto(QQuickItem* parent = nullptr);

    void paint(QPainter* painter) override;

signals:
    void changed();

private:
    QString m_text;
    bool m_dark = true;
    int m_pixelSize = 14;
    qreal m_dpr = 1.0;
    qreal m_phase = -1.0;
    qreal m_reveal = 1.0;
    bool m_hovered = false;
};

} // namespace ws
