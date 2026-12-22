#pragma once

#include "LayeredPicture.h"
#include "LineWindow.h"

#include <QElapsedTimer>
#include <QObject>
#include <QRect>
#include <QTimer>

namespace ws::captureplugin {

// 晾衣绳's hanger: what shows under the pointer resting at the screen's top
// edge off the middle (line::HangerWatch), a round tile with the toolbar's
// own coat hanger on it. It drops in a few pixels and fades; the mouse goes
// through it, as it is only a place to move to.
class LineHanger : public QObject {
    Q_OBJECT

public:
    explicit LineHanger(QObject* parent = nullptr);

    // The tile at `tile` (physical, line::hangerRect).
    void show(const QRect& tile, double scale, const LineWindow::Look& look);
    void hide(); // fading
    void hideNow();
    bool visible() const { return m_picture.visible(); }

    // The tile over its shadow, `around` pixels of it on every side.
    static QImage compose(int tile, int around, double scale, const LineWindow::Look& look);

private:
    void step();

    LayeredPicture m_picture;
    QPoint m_at; // the picture's, at rest
    double m_scale = 1.0;
    bool m_shown = false;
    double m_alpha = 0; // now, 0-1
    double m_from = 0; // at the start of the fade under way
    QElapsedTimer m_since;
    QTimer m_timer;
};

} // namespace ws::captureplugin
