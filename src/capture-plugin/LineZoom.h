#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QRect>
#include <QString>
#include <QTimer>

#include <windows.h>

namespace ws::captureplugin {

// 晾衣绳: a picture at its own size while the pointer rests on its card
// (GitHub #596), under the card. A native layered window as the line's is
// (LineWindow says why), there only while a picture is shown: the mouse goes
// through it, it never takes the focus, and its picture is let go of when it
// hides. The file is read and scaled off the GUI thread; the picture comes
// on the screen when it is ready, unless another was asked for meanwhile.
class LineZoom : public QObject {
    Q_OBJECT

public:
    explicit LineZoom(QObject* parent = nullptr);
    ~LineZoom() override;

    // `picture`: where the picture itself goes on the screen (physical;
    // line::zoomRect). Round that is its shadow and nothing else.
    void show(quint64 id, const QString& file, const QRect& picture, double scale);
    void hide();
    // The picture asked for or on the screen; 0: none.
    quint64 shown() const { return m_id; }
    bool visible() const;
    HWND handle() const { return m_hwnd; }
    QRect rect() const { return m_rect; } // the window, physical; null while hidden

    // The window round a picture at `picture`: its shadow's room.
    static QRect windowRect(const QRect& picture, double scale);
    // What the window shows: the picture over its shadow, the window's size.
    // The picture alone, no frame of ours round it: every pixel of it is its
    // own, and the shadow is what sets a white one apart from a white page.
    // Plain painting on an image: any thread.
    static QImage compose(const QImage& picture, QSize pictureSize, double scale);

private:
    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM w, LPARAM l);
    bool ensureWindow();
    void put(const QImage& composed);
    void fade();

    HWND m_hwnd = nullptr;
    QRect m_rect;
    quint64 m_id = 0;
    quint64 m_asked = 0; // counts the pictures asked for: one read late is not shown
    QElapsedTimer m_since;
    QTimer m_fade;
};

} // namespace ws::captureplugin
