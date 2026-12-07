#include "LineZoom.h"

#include <QCoreApplication>
#include <QDebug>
#include <QImageReader>
#include <QPainter>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace ws::captureplugin {

namespace {

constexpr wchar_t kClassName[] = L"WinShun.ClotheslineZoom";
constexpr int kInset = 4; // the frame round the picture, logical px (the cards': line::kInset)
constexpr int kShadow = 18; // the shadow's room on every side
constexpr int kShadowDown = 4; // and how far it falls
constexpr qint64 kFadeMs = 110;

void setAlpha(HWND hwnd, int alpha)
{
    // The picture is the same: its opacity alone.
    BLENDFUNCTION blend {AC_SRC_OVER, 0, static_cast<BYTE>(std::clamp(alpha, 0, 255)), AC_SRC_ALPHA};
    ::UpdateLayeredWindow(hwnd, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &blend, ULW_ALPHA);
}

} // namespace

LineZoom::LineZoom(QObject* parent)
    : QObject(parent)
{
    m_fade.setTimerType(Qt::PreciseTimer);
    m_fade.setInterval(8);
    connect(&m_fade, &QTimer::timeout, this, &LineZoom::fade);
}

LineZoom::~LineZoom()
{
    if (m_hwnd)
        ::DestroyWindow(m_hwnd);
}

LRESULT CALLBACK LineZoom::proc(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    return message == WM_MOUSEACTIVATE ? MA_NOACTIVATE : ::DefWindowProcW(hwnd, message, w, l);
}

bool LineZoom::visible() const
{
    return m_hwnd && ::IsWindowVisible(m_hwnd);
}

bool LineZoom::ensureWindow()
{
    if (m_hwnd)
        return true;
    static const bool registered = [] {
        WNDCLASSEXW wc {};
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = &LineZoom::proc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = kClassName;
        return ::RegisterClassExW(&wc) != 0;
    }();
    Q_UNUSED(registered);
    // Physical pixels whatever the thread's awareness is at the moment.
    const DPI_AWARENESS_CONTEXT previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    m_hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, kClassName,
        L"Win顺 截图晾衣绳", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (previous)
        ::SetThreadDpiAwarenessContext(previous);
    if (!m_hwnd)
        qWarning() << "Screen capture: no window for the clothesline's larger picture, error" << ::GetLastError();
    return m_hwnd != nullptr;
}

QRect LineZoom::windowRect(const QRect& picture, double scale)
{
    const int around = static_cast<int>(std::lround(kInset * scale)) + static_cast<int>(std::lround(kShadow * scale)); // as compose()
    return picture.adjusted(-around, -around, around, around);
}

QImage LineZoom::compose(const QImage& picture, QSize pictureSize, double scale, const Look& look)
{
    const int inset = static_cast<int>(std::lround(kInset * scale));
    const int room = static_cast<int>(std::lround(kShadow * scale));
    const int down = static_cast<int>(std::lround(kShadowDown * scale));
    const int edge = std::max(1, static_cast<int>(std::lround(scale)));
    const double radius = 8 * scale;
    QImage canvas(pictureSize + 2 * QSize(inset + room, inset + room), QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF frame(room, room, pictureSize.width() + 2 * inset, pictureSize.height() + 2 * inset);
    // The shadow: rings round the frame, each fainter than the one inside it.
    painter.setBrush(Qt::NoBrush);
    for (int ring = room - 1; ring >= 0; --ring) {
        const double closeness = 1.0 - static_cast<double>(ring) / room;
        painter.setPen(QPen(QColor(0, 0, 0, static_cast<int>(std::lround(56 * closeness * closeness))), 1.5));
        painter.drawRoundedRect(frame.adjusted(-ring, -ring + down, ring, ring + down), radius + ring, radius + ring);
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(look.card);
    painter.drawRoundedRect(frame, radius, radius);
    const double half = edge / 2.0;
    painter.setPen(QPen(look.edge, edge));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(frame.adjusted(half, half, -half, -half), radius - half, radius - half);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.drawImage(QPoint(room + inset, room + inset), picture); // its own pixels, one for one
    return canvas;
}

void LineZoom::show(quint64 id, const QString& file, const QRect& picture, double scale, const Look& look)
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
    std::thread([self, asked = m_asked, file, size = picture.size(), scale, look] {
        QImage composed;
        try {
            QImageReader reader(file);
            reader.setAllocationLimit(1024); // MB: a screenshot of every monitor
            QImage image = reader.read();
            if (!image.isNull()) {
                if (image.size() != size)
                    image = image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                composed = compose(image.convertToFormat(QImage::Format_ARGB32_Premultiplied), size, scale, look);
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

// The picture into a bitmap of the window's, which Windows keeps a copy of: ours is let go of at once.
void LineZoom::put(const QImage& composed)
{
    if (composed.isNull() || composed.size() != m_rect.size() || !ensureWindow()) {
        hide();
        return;
    }
    BITMAPINFO info {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), m_rect.width(), -m_rect.height(), 1, 32, BI_RGB};
    void* bits = nullptr;
    const HDC screen = ::GetDC(nullptr);
    const HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    const HDC dc = ::CreateCompatibleDC(screen);
    ::ReleaseDC(nullptr, screen);
    bool drawn = false;
    if (bitmap && dc && bits) {
        for (int y = 0; y < composed.height(); ++y)
            std::memcpy(static_cast<uchar*>(bits) + static_cast<std::size_t>(y) * m_rect.width() * 4, composed.constScanLine(y),
                static_cast<std::size_t>(m_rect.width()) * 4);
        const HGDIOBJ old = ::SelectObject(dc, bitmap);
        POINT to {m_rect.x(), m_rect.y()};
        SIZE size {m_rect.width(), m_rect.height()};
        POINT from {0, 0};
        BLENDFUNCTION blend {AC_SRC_OVER, 0, 0, AC_SRC_ALPHA}; // from nothing: fade() brings it in
        ::SetWindowPos(m_hwnd, HWND_TOPMOST, m_rect.x(), m_rect.y(), m_rect.width(), m_rect.height(), SWP_NOACTIVATE);
        drawn = ::UpdateLayeredWindow(m_hwnd, nullptr, &to, &size, dc, &from, 0, &blend, ULW_ALPHA);
        ::SelectObject(dc, old);
    }
    if (dc)
        ::DeleteDC(dc);
    if (bitmap)
        ::DeleteObject(bitmap);
    if (!drawn) {
        qWarning() << "Screen capture: the clothesline's larger picture could not be drawn, error" << ::GetLastError();
        hide();
        return;
    }
    ::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    m_since.start();
    m_fade.start();
}

void LineZoom::fade()
{
    const double t = std::min(1.0, static_cast<double>(m_since.elapsed()) / kFadeMs);
    setAlpha(m_hwnd, static_cast<int>(std::lround(255 * (1 - std::pow(1 - t, 3)))));
    if (t >= 1)
        m_fade.stop();
}

void LineZoom::hide()
{
    ++m_asked; // one being read is not shown
    m_fade.stop();
    m_id = 0;
    m_rect = {};
    if (m_hwnd && ::IsWindowVisible(m_hwnd)) {
        ::ShowWindow(m_hwnd, SW_HIDE);
        // 1 x 1 of nothing: Windows lets go of the picture it kept.
        const HDC screen = ::GetDC(nullptr);
        const HDC dc = ::CreateCompatibleDC(screen);
        const HBITMAP bitmap = ::CreateCompatibleBitmap(screen, 1, 1);
        ::ReleaseDC(nullptr, screen);
        if (dc && bitmap) {
            const HGDIOBJ old = ::SelectObject(dc, bitmap);
            SIZE size {1, 1};
            POINT from {0, 0};
            BLENDFUNCTION blend {AC_SRC_OVER, 0, 0, AC_SRC_ALPHA};
            ::UpdateLayeredWindow(m_hwnd, nullptr, nullptr, &size, dc, &from, 0, &blend, ULW_ALPHA);
            ::SelectObject(dc, old);
        }
        if (dc)
            ::DeleteDC(dc);
        if (bitmap)
            ::DeleteObject(bitmap);
    }
}

} // namespace ws::captureplugin
