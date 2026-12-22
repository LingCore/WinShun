#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>

#include <windows.h>

namespace ws::captureplugin {

// A native layered window that shows a picture and nothing else: the mouse
// goes through it, it never takes the focus, stays on top, and Windows keeps
// the only copy of its picture, let go of when it hides. 晾衣绳's larger
// picture (LineZoom) and its hanger (LineHanger).
class LayeredPicture {
public:
    LayeredPicture() = default;
    ~LayeredPicture();
    LayeredPicture(const LayeredPicture&) = delete;
    LayeredPicture& operator=(const LayeredPicture&) = delete;

    // On the screen at `at` (physical), at this opacity (0-255). False: not drawn, the log says why.
    bool show(const QImage& picture, QPoint at, int alpha);
    // The same picture, elsewhere or more or less opaque.
    void move(QPoint at, int alpha);
    void hide();
    bool visible() const;
    HWND handle() const { return m_hwnd; }

private:
    bool ensureWindow();

    HWND m_hwnd = nullptr;
};

} // namespace ws::captureplugin
