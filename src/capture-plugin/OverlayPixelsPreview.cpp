// --preview-capture-tools <folder> --overlay-pixels [--scale 1.5] (GitHub
// #510): the real overlay over a monitor of random pixels, read back off the
// screen. The picture it shows must be the frozen one pixel for pixel, inside
// the selection exactly and outside it dimmed, up to the monitor's last
// column and row. A window whose buffer is not its size (Qt's 2561 px for a
// 2560 px monitor at 150 %) is stretched onto it when presented by copy:
// three quarters of the pixels one off, the screen gone soft the moment the
// capture starts. Without --scale the monitor's own scale is used.
#include "CapturePreview.h"
#include "Capture.h"
#include "Geometry.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>

#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>

using namespace Qt::StringLiterals;

namespace ws::captureplugin::preview {
namespace {

constexpr wchar_t kNoiseClass[] = L"WinShunPreviewNoise";

// Random pixels: unlike a desktop, every pixel differs from its neighbours,
// so a picture shifted or resampled by one pixel differs nearly everywhere.
QImage noisePicture(QSize size)
{
    QImage image(size, QImage::Format_RGB32);
    std::uint32_t state = 0x9e3779b9u;
    for (int y = 0; y < size.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < size.width(); ++x) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            row[x] = 0xff000000u | (state & 0xffffffu);
        }
    }
    return image;
}

// A plain GDI window: its picture reaches the screen 1:1, whatever Qt does.
LRESULT CALLBACK noiseProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_ERASEBKGND)
        return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint;
        const HDC dc = ::BeginPaint(window, &paint);
        if (const auto* picture = reinterpret_cast<const QImage*>(::GetWindowLongPtrW(window, GWLP_USERDATA))) {
            BITMAPINFO info {};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER), picture->width(), -picture->height(), 1, 32, BI_RGB};
            ::SetDIBitsToDevice(dc, 0, 0, picture->width(), picture->height(), 0, 0, 0, picture->height(),
                picture->constBits(), &info, DIB_RGB_COLORS);
        }
        ::EndPaint(window, &paint);
        return 0;
    }
    return ::DefWindowProcW(window, message, wParam, lParam);
}

// The screen as composed, physical pixels (GDI into a DIB section: GDI+
// would lose its sentinel colour).
QImage grabScreen(const QRect& rect)
{
    const HDC screen = ::GetDC(nullptr);
    const HDC memory = ::CreateCompatibleDC(screen);
    BITMAPINFO info {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), rect.width(), -rect.height(), 1, 32, BI_RGB};
    void* bits = nullptr;
    const HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    QImage result;
    if (bitmap && bits) {
        const HGDIOBJ old = ::SelectObject(memory, bitmap);
        ::BitBlt(memory, 0, 0, rect.width(), rect.height(), screen, rect.x(), rect.y(), SRCCOPY | CAPTUREBLT);
        ::GdiFlush();
        result = QImage(static_cast<const uchar*>(bits), rect.width(), rect.height(), rect.width() * 4, QImage::Format_RGB32)
                     .copy();
        ::SelectObject(memory, old);
        ::DeleteObject(bitmap);
    }
    ::DeleteDC(memory);
    ::ReleaseDC(nullptr, screen);
    return result;
}

struct Difference {
    qint64 count = 0;
    QRect box;
};

// Pixels of `area` where the screen is not the picture (dimmed by `keep`, the
// part of each channel the shade lets through), within `tolerance`; those
// in `skip` (the toolbar, when it has no room outside the selection) aside.
Difference compare(const QImage& screen, const QImage& picture, const QRect& area, double keep, int tolerance,
    const QRect& skip = {})
{
    Difference d;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const auto* seen = reinterpret_cast<const QRgb*>(screen.constScanLine(y));
        const auto* frozen = reinterpret_cast<const QRgb*>(picture.constScanLine(y));
        for (int x = area.left(); x <= area.right(); ++x) {
            if (skip.contains(x, y))
                continue;
            const QRgb a = seen[x];
            const QRgb b = frozen[x];
            const auto off = [&](int (*channel)(QRgb)) { return std::abs(channel(a) - int(channel(b) * keep + 0.5)) > tolerance; };
            if (off(qRed) || off(qGreen) || off(qBlue)) {
                ++d.count;
                d.box = d.box.united(QRect(x, y, 1, 1));
            }
        }
    }
    return d;
}

} // namespace

int runOverlayPixels(const QStringList& args)
{
    using namespace capture;
    const QDir out(args.value(args.indexOf(u"--preview-capture-tools"_s) + 1));
    QDir().mkpath(out.path());
    const auto pump = [](int ms) {
        QElapsedTimer clock;
        clock.start();
        do
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        while (clock.elapsed() < ms);
    };
    const auto waitFor = [&](const std::function<bool()>& ready) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < 8000)
            pump(20);
        return ready();
    };
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        note(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };

    QScreen* target = QGuiApplication::primaryScreen();
    const auto* native = target->nativeInterface<QNativeInterface::QWindowsScreen>();
    MONITORINFO monitor {sizeof monitor};
    if (!native || !::GetMonitorInfoW(native->handle(), &monitor)) {
        check(false, u"the primary monitor's rectangle"_s);
        return 4;
    }
    const QRect rect(monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right - monitor.rcMonitor.left,
        monitor.rcMonitor.bottom - monitor.rcMonitor.top);
    const QImage noise = noisePicture(rect.size());
    note(u"monitor %1x%2 at %3,%4, DPR %5"_s.arg(rect.width()).arg(rect.height()).arg(rect.x()).arg(rect.y()).arg(target->devicePixelRatio()));

    WNDCLASSEXW windowClass {sizeof windowClass};
    windowClass.lpfnWndProc = noiseProc;
    windowClass.hInstance = ::GetModuleHandleW(nullptr);
    windowClass.lpszClassName = kNoiseClass;
    ::RegisterClassExW(&windowClass);
    const HWND fixture = ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kNoiseClass, L"", WS_POPUP,
        rect.x(), rect.y(), rect.width(), rect.height(), nullptr, nullptr, windowClass.hInstance, nullptr);
    if (!fixture) {
        check(false, u"the noise window"_s);
        return 4;
    }
    ::SetWindowLongPtrW(fixture, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&noise));
    ::ShowWindow(fixture, SW_SHOWNOACTIVATE);
    ::UpdateWindow(fixture);
    pump(300);
    ::DwmFlush();

    QQmlApplicationEngine engine;
    Capture::Callbacks callbacks;
    callbacks.copy = [](const QImage&, const QByteArray&, const QString&, const Capture::Callbacks::Read&) {};
    Capture capture(&engine, std::move(callbacks));
    QQuickWindow* overlay = nullptr;
    CaptureSession* session = nullptr;
    CaptureScreen* screen = nullptr;
    const auto begin = [&] {
        capture.trigger();
        return waitFor([&] {
            for (QWindow* window : QGuiApplication::topLevelWindows()) {
                auto* model = window->property("screenModel").value<CaptureScreen*>();
                auto* state = window->property("session").value<CaptureSession*>();
                if (model && state && model->hasImage() && state->active() && window->isVisible() && window->isActive()
                    && model->rect() == rect) {
                    overlay = qobject_cast<QQuickWindow*>(window);
                    session = state;
                    screen = model;
                    return overlay != nullptr;
                }
            }
            return false;
        });
    };
    const auto mouse = [&](QEvent::Type type, QPoint at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        const QPointF logical(at.x() / screen->dpr(), at.y() / screen->dpr());
        QMouseEvent event(type, logical, overlay->mapToGlobal(logical.toPoint()), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(overlay, &event);
        pump(20);
    };

    const int w = rect.width();
    const int h = rect.height();
    // A selection in the middle, the toolbar and size label beside it, the
    // pointer outside it (no magnifier): the middle shows the picture as it
    // is, the monitor's edges dimmed. The middle crosses the half-way lines,
    // where a buffer one pixel larger is squeezed onto the window.
    const QRect selection = spanRect({w / 8, h / 8}, {w * 7 / 8 - 1, h * 7 / 8 - 1});
    const QRect middle = spanRect({w / 4, h / 4}, {w * 3 / 4 - 1, h * 3 / 4 - 1});
    const QRect lastColumn(w - 1, h / 8 + 8, 1, h * 3 / 8);
    const QRect lastRow(w / 4, h - 1, w / 2, 1);
    const QRect firstColumn(0, h / 8 + 8, 1, h * 3 / 8);
    const QRect firstRow(w / 4, 0, w / 2, 1);
    const double keep = 1.0 - 115.0 / 255; // CaptureOverlay's shade: black at 0.45
    for (int round = 1; round <= 2; ++round) { // the first show after the warm-up, and one after it
        if (!begin()) {
            check(false, u"round %1: the real overlay came up over the noise"_s.arg(round));
            break;
        }
        const QImage frozen = screen->image().convertToFormat(QImage::Format_RGB32);
        check(frozen.size() == rect.size() && compare(frozen, noise, QRect(QPoint(), rect.size()), 1.0, 0).count == 0,
            u"round %1: the frozen picture is the noise as shown"_s.arg(round));
        if (frozen.size() != rect.size())
            break;
        mouse(QEvent::MouseButtonPress, selection.topLeft(), Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, selection.bottomRight(), Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, selection.bottomRight(), Qt::LeftButton, Qt::NoButton);
        mouse(QEvent::MouseMove, QPoint(w / 16, h / 16), Qt::NoButton, Qt::NoButton);
        check(session->selectionRect() == selection, u"round %1: the selection made"_s.arg(round));
        pump(300);
        ::DwmFlush();
        ::DwmFlush();
        const QImage seen = grabScreen(rect);
        RECT client {};
        ::GetClientRect(reinterpret_cast<HWND>(overlay->winId()), &client);
        const QSize buffer(qRound(overlay->width() * overlay->devicePixelRatio()), qRound(overlay->height() * overlay->devicePixelRatio()));
        note(u"round %1: overlay %2x%3 logical, buffer %4x%5, window %6x%7"_s.arg(round)
                .arg(overlay->width()).arg(overlay->height()).arg(buffer.width()).arg(buffer.height())
                .arg(client.right).arg(client.bottom));
        check(buffer == QSize(client.right, client.bottom), u"round %1: the window is its buffer's size (nothing stretched)"_s.arg(round));
        // Larger than the monitor, it is cut back to it: nothing of it on the
        // next monitor, none of that monitor's clicks.
        RECT cut {};
        const int region = ::GetWindowRgnBox(reinterpret_cast<HWND>(overlay->winId()), &cut);
        check(buffer == rect.size() ? region == ERROR
                                    : region == SIMPLEREGION && QRect(cut.left, cut.top, cut.right - cut.left, cut.bottom - cut.top)
                                            == QRect(QPoint(), rect.size()),
            u"round %1: the window's region is the monitor (%2)"_s.arg(round).arg(region == ERROR ? u"none"_s
                    : u"%1,%2 %3x%4"_s.arg(cut.left).arg(cut.top).arg(cut.right - cut.left).arg(cut.bottom - cut.top)));
        // The toolbar and its shadow, physical: inside the selection when the
        // monitor has no room for it below (large scales).
        QRect toolbar;
        if (const auto* bar = overlay->findChild<QQuickItem*>(u"captureToolbar"_s); bar && bar->isVisible()) {
            const QRectF r = bar->mapRectToScene(QRectF(0, 0, bar->width(), bar->height()));
            toolbar = QRectF(r.x() / screen->scaleX(), r.y() / screen->scaleY(), r.width() / screen->scaleX(),
                r.height() / screen->scaleY()).toAlignedRect().adjusted(-32, -32, 32, 32);
            note(u"round %1: toolbar at %2,%3 %4x%5"_s.arg(round).arg(toolbar.x()).arg(toolbar.y()).arg(toolbar.width()).arg(toolbar.height()));
        }
        const auto report = [&](const QRect& area, double dim, int tolerance, const QString& what) {
            const Difference d = compare(seen, frozen, area, dim, tolerance, toolbar);
            check(d.count == 0, u"round %1: %2: %3 of %4 px differ%5"_s.arg(round).arg(what).arg(d.count)
                    .arg(qint64(area.width()) * area.height())
                    .arg(d.count ? u", at %1,%2 %3x%4"_s.arg(d.box.x()).arg(d.box.y()).arg(d.box.width()).arg(d.box.height()) : QString()));
            return d.count == 0;
        };
        bool sharp = report(middle, 1.0, 0, u"the middle of the selection is the frozen picture exactly"_s);
        sharp = report(lastColumn, keep, 2, u"the monitor's last column, dimmed"_s) && sharp;
        sharp = report(lastRow, keep, 2, u"its last row, dimmed"_s) && sharp;
        sharp = report(firstColumn, keep, 2, u"its first column, dimmed"_s) && sharp;
        sharp = report(firstRow, keep, 2, u"its first row, dimmed"_s) && sharp;
        if (!sharp && round == 1) {
            seen.save(out.filePath(u"overlay-pixels-screen.png"_s));
            frozen.save(out.filePath(u"overlay-pixels-frozen.png"_s));
        }
        session->act(static_cast<int>(CaptureSession::Action::Cancel));
        waitFor([&] { return !capture.busy(); });
        pump(200);
    }
    ::DestroyWindow(fixture);
    ::UnregisterClassW(kNoiseClass, windowClass.hInstance);
    note(u"overlay pixel checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return ok ? 0 : 4;
}

} // namespace ws::captureplugin::preview
