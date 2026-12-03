// --preview-capture-tools <folder> --overlay-pixels [--scale 1.5] (GitHub
// #510): the real overlays over monitors of random pixels, read back off the
// screen. The picture each shows must be its frozen one pixel for pixel:
// inside the selection exactly, outside it and on the other monitors dimmed,
// up to every monitor's first and last column and row. A window whose buffer
// is not its size (Qt's 2561 px for a 2560 px monitor at 150 %) is stretched
// onto it when presented by copy: three quarters of the pixels one off, the
// screen gone soft the moment the capture starts. One made a pixel larger
// must not show on, or take the clicks of, the monitor next to it; the DWM
// mirror the service shows over a full-screen Store app (CaptureSurface, the
// same properties) must be the overlay as it is. Without --scale each
// monitor's own scale is used.
#include "CapturePreview.h"
#include "Annotation.h"
#include "AnnotationModel.h"
#include "AnnotationStyles.h"
#include "Capture.h"
#include "CaptureSurfaceMirror.h"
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
#include <cstring>
#include <cwchar>
#include <functional>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::captureplugin::preview {
namespace {

constexpr wchar_t kNoiseClass[] = L"WinShunPreviewNoise";

// Random pixels: unlike a desktop, every pixel differs from its neighbours,
// so a picture shifted or resampled by one pixel differs nearly everywhere.
QImage noisePicture(QSize size, std::uint32_t seed)
{
    QImage image(size, QImage::Format_RGB32);
    std::uint32_t state = 0x9e3779b9u ^ (seed * 0x85ebca6bu);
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

// Windows' text cursor indicator (CursorVisualClass: topmost, layered, over
// a caret in another program) on `monitor`, relative to it: on the screen
// above the noise, so in the frozen picture too.
QRect cursorIndicator(const QRect& monitor)
{
    struct Search {
        QRect monitor;
        QRect found;
    } search {monitor, {}};
    ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto* s = reinterpret_cast<Search*>(data);
        wchar_t name[64] {};
        RECT r {};
        if (::IsWindowVisible(window) && ::GetClassNameW(window, name, 64) && ::wcscmp(name, L"CursorVisualClass") == 0
            && ::GetWindowRect(window, &r))
            s->found |= QRect(r.left, r.top, r.right - r.left, r.bottom - r.top).intersected(s->monitor);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found.translated(-monitor.topLeft());
}

struct Difference {
    qint64 count = 0;
    QRect box;
};

// Pixels of `area` where the screen is not the picture (dimmed by `keep`, the
// part of each channel the shade lets through), within `tolerance`; those
// in `skip` (the toolbar, when it has no room outside the selection) aside.
Difference compare(const QImage& screen, const QImage& picture, const QRect& area, double keep, int tolerance,
    const QList<QRect>& skip = {})
{
    Difference d;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const auto* seen = reinterpret_cast<const QRgb*>(screen.constScanLine(y));
        const auto* frozen = reinterpret_cast<const QRgb*>(picture.constScanLine(y));
        for (int x = area.left(); x <= area.right(); ++x) {
            if (std::ranges::any_of(skip, [x, y](const QRect& r) { return r.contains(x, y); }))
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
    const bool redact = args.contains(u"--redact"_s);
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

    // Every monitor under noise of its own, each its overlay; a selection
    // made on each in turn, the others dimmed all over.
    struct Monitor {
        QRect rect; // physical, the virtual desktop's
        QImage noise;
        HWND fixture = nullptr;
        QQuickWindow* overlay = nullptr;
        CaptureScreen* model = nullptr;
    };
    std::vector<Monitor> monitors;
    for (QScreen* screen : QGuiApplication::screens()) {
        const auto* native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
        MONITORINFO info {sizeof info};
        if (!native || !::GetMonitorInfoW(native->handle(), &info))
            continue;
        const RECT& r = info.rcMonitor;
        Monitor monitor;
        monitor.rect = QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
        monitor.noise = noisePicture(monitor.rect.size(), static_cast<std::uint32_t>(monitors.size()));
        note(u"monitor %1: %2x%3 at %4,%5, DPR %6"_s.arg(monitors.size()).arg(monitor.rect.width()).arg(monitor.rect.height())
                .arg(monitor.rect.x()).arg(monitor.rect.y()).arg(screen->devicePixelRatio()));
        monitors.push_back(std::move(monitor));
    }
    if (monitors.empty()) {
        check(false, u"the monitors' rectangles"_s);
        return 4;
    }

    WNDCLASSEXW windowClass {sizeof windowClass};
    windowClass.lpfnWndProc = noiseProc;
    windowClass.hInstance = ::GetModuleHandleW(nullptr);
    windowClass.lpszClassName = kNoiseClass;
    ::RegisterClassExW(&windowClass);
    for (Monitor& monitor : monitors) {
        const QRect& r = monitor.rect;
        monitor.fixture = ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kNoiseClass, L"", WS_POPUP,
            r.x(), r.y(), r.width(), r.height(), nullptr, nullptr, windowClass.hInstance, nullptr);
        if (!monitor.fixture)
            continue;
        ::SetWindowLongPtrW(monitor.fixture, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&monitor.noise));
        ::ShowWindow(monitor.fixture, SW_SHOWNOACTIVATE);
        ::UpdateWindow(monitor.fixture);
    }
    const auto closeFixtures = [&] {
        for (const Monitor& monitor : monitors)
            if (monitor.fixture)
                ::DestroyWindow(monitor.fixture);
        ::UnregisterClassW(kNoiseClass, windowClass.hInstance);
    };
    if (std::ranges::any_of(monitors, [](const Monitor& m) { return !m.fixture; })) {
        check(false, u"a noise window on every monitor"_s);
        closeFixtures();
        return 4;
    }
    pump(300);
    ::DwmFlush();

    QQmlApplicationEngine engine;
    Capture::Callbacks callbacks;
    callbacks.copy = [](const QImage&, const QByteArray&, const QString&, const Capture::Callbacks::Read&) {};
    bool released = false;
    callbacks.graphicsReleased = [&released] { released = true; };
    Capture capture(&engine, std::move(callbacks));
    // --prewarmed: as the plugin does a moment after its start, the overlays
    // made and drawn out of sight and their graphics let go of, so the first
    // round shows overlays whose swap chains are made again at the hotkey.
    if (args.contains(u"--prewarmed"_s)) {
        capture.prewarm(std::chrono::milliseconds(0));
        check(waitFor([&] { return released; }), u"the overlays prewarmed, their graphics let go of"_s);
    }
    CaptureSession* session = nullptr;
    const auto begin = [&] {
        capture.trigger();
        const bool up = waitFor([&] {
            for (Monitor& monitor : monitors) {
                monitor.overlay = nullptr;
                monitor.model = nullptr;
            }
            for (QWindow* window : QGuiApplication::topLevelWindows()) {
                auto* model = window->property("screenModel").value<CaptureScreen*>();
                auto* state = window->property("session").value<CaptureSession*>();
                if (!model || !state || !model->hasImage() || !state->active() || !window->isVisible())
                    continue;
                session = state;
                if (const auto at = std::ranges::find(monitors, model->rect(), &Monitor::rect); at != monitors.end()) {
                    at->overlay = qobject_cast<QQuickWindow*>(window);
                    at->model = model;
                }
            }
            return std::ranges::all_of(monitors, [](const Monitor& m) { return m.overlay != nullptr; });
        });
        pump(400); // each uncloaked once drawn
        return up;
    };
    const auto mouse = [&](const Monitor& on, QEvent::Type type, QPoint at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        const QPointF logical(at.x() / on.model->dpr(), at.y() / on.model->dpr());
        QMouseEvent event(type, logical, on.overlay->mapToGlobal(logical.toPoint()), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(on.overlay, &event);
        pump(20);
    };

    const double keep = 1.0 - 115.0 / 255; // CaptureOverlay's shade: black at 0.45
    // Each monitor once, the first twice: its first show after the warm-up and one after it.
    const int rounds = static_cast<int>(monitors.size()) + 1;
    for (int round = 1; round <= rounds; ++round) {
        // Back on top of the taskbars, which an overlay going may leave over them.
        for (const Monitor& monitor : monitors)
            ::SetWindowPos(monitor.fixture, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
        pump(100);
        ::DwmFlush();
        if (!begin()) {
            check(false, u"round %1: the real overlays came up over the noise"_s.arg(round));
            break;
        }
        const Monitor& home = monitors[(round - 1) % monitors.size()];
        const int w = home.rect.width();
        const int h = home.rect.height();
        // A selection in the middle, the toolbar and size label beside it,
        // the pointer outside it (no magnifier): the middle shows the picture
        // as it is, the monitor's edges dimmed. The middle crosses the
        // half-way lines, where a buffer one pixel larger is squeezed.
        const QRect selection = spanRect({w / 8, h / 8}, {w * 7 / 8 - 1, h * 7 / 8 - 1});
        mouse(home, QEvent::MouseButtonPress, selection.topLeft(), Qt::LeftButton, Qt::LeftButton);
        mouse(home, QEvent::MouseMove, selection.bottomRight(), Qt::NoButton, Qt::LeftButton);
        mouse(home, QEvent::MouseButtonRelease, selection.bottomRight(), Qt::LeftButton, Qt::NoButton);
        mouse(home, QEvent::MouseMove, QPoint(w / 16, h / 16), Qt::NoButton, Qt::NoButton);
        check(session->selectionScreen() == home.model->index() && session->selectionRect() == selection,
            u"round %1: the selection made on monitor %2"_s.arg(round).arg(home.model->index()));
        pump(300);
        ::DwmFlush();
        ::DwmFlush();
        for (std::size_t i = 0; i < monitors.size(); ++i) {
            const Monitor& m = monitors[i];
            const QString where = u"round %1, monitor %2"_s.arg(round).arg(i);
            const QImage frozen = m.model->image().convertToFormat(QImage::Format_RGB32);
            const QRect all(QPoint(), m.rect.size());
            if (frozen.size() != m.rect.size()) {
                check(false, u"%1: a frozen picture of the monitor's size"_s.arg(where));
                continue;
            }
            const Difference covered = compare(frozen, m.noise, all, 1.0, 0, {cursorIndicator(m.rect)});
            check(covered.count == 0, u"%1: the frozen picture is the noise as shown%2"_s.arg(where,
                covered.count ? u" (%1 px not, at %2,%3 %4x%5)"_s.arg(covered.count).arg(covered.box.x()).arg(covered.box.y())
                                    .arg(covered.box.width()).arg(covered.box.height())
                              : QString()));
            const HWND handle = reinterpret_cast<HWND>(m.overlay->winId());
            RECT client {};
            ::GetClientRect(handle, &client);
            const QSize buffer = m.overlay->size() * m.overlay->devicePixelRatio();
            note(u"%1: overlay %2x%3 logical, DPR %4, buffer %5x%6, window %7x%8"_s.arg(where)
                    .arg(m.overlay->width()).arg(m.overlay->height()).arg(m.overlay->devicePixelRatio())
                    .arg(buffer.width()).arg(buffer.height()).arg(client.right).arg(client.bottom));
            check(buffer == QSize(client.right, client.bottom), u"%1: the window is its buffer's size (nothing stretched)"_s.arg(where));
            // Larger than the monitor, it is cut back to it: nothing of it on
            // the next monitor, none of that monitor's clicks.
            RECT cut {};
            const int region = ::GetWindowRgnBox(handle, &cut);
            check(buffer == m.rect.size() ? region == ERROR
                                          : region == SIMPLEREGION
                        && QRect(cut.left, cut.top, cut.right - cut.left, cut.bottom - cut.top) == all,
                u"%1: the window's region is the monitor (%2)"_s.arg(where).arg(region == ERROR ? u"none"_s
                        : u"%1,%2 %3x%4"_s.arg(cut.left).arg(cut.top).arg(cut.right - cut.left).arg(cut.bottom - cut.top)));
            for (const POINT past : {POINT {m.rect.x() + m.rect.width(), m.rect.y() + m.rect.height() / 2},
                     POINT {m.rect.x() + m.rect.width() / 2, m.rect.y() + m.rect.height()}}) {
                if (buffer == m.rect.size() || !::MonitorFromPoint(past, MONITOR_DEFAULTTONULL))
                    continue; // nothing past this edge, or no monitor there
                check(::GetAncestor(::WindowFromPoint(past), GA_ROOT) != handle,
                    u"%1: %2,%3, on the next monitor, is not this overlay's"_s.arg(where).arg(past.x).arg(past.y));
            }
            const QImage seen = grabScreen(m.rect);
            // The toolbar and its shadow, physical: inside the selection when
            // the monitor has no room for it below (large scales).
            QRect toolbar;
            if (const auto* bar = m.overlay->findChild<QQuickItem*>(u"captureToolbar"_s); bar && bar->isVisible()) {
                const QRectF r = bar->mapRectToScene(QRectF(0, 0, bar->width(), bar->height()));
                toolbar = QRectF(r.x() / m.model->scaleX(), r.y() / m.model->scaleY(), r.width() / m.model->scaleX(),
                    r.height() / m.model->scaleY()).toAlignedRect().adjusted(-32, -32, 32, 32);
            }
            const auto report = [&](const QRect& area, double dim, int tolerance, const QString& what) {
                const Difference d = compare(seen, frozen, area, dim, tolerance, {toolbar});
                check(d.count == 0, u"%1: %2: %3 of %4 px differ%5"_s.arg(where, what).arg(d.count)
                        .arg(qint64(area.width()) * area.height())
                        .arg(d.count ? u", at %1,%2 %3x%4"_s.arg(d.box.x()).arg(d.box.y()).arg(d.box.width()).arg(d.box.height()) : QString()));
                return d.count == 0;
            };
            const int mw = m.rect.width();
            const int mh = m.rect.height();
            bool sharp = true;
            if (&m == &home) {
                sharp = report(spanRect({mw / 4, mh / 4}, {mw * 3 / 4 - 1, mh * 3 / 4 - 1}), 1.0, 0,
                    u"the middle of the selection is the frozen picture exactly"_s);
                sharp = report(QRect(mw - 1, mh / 8 + 8, 1, mh * 3 / 8), keep, 2, u"the monitor's last column, dimmed"_s) && sharp;
                sharp = report(QRect(mw / 4, mh - 1, mw / 2, 1), keep, 2, u"its last row, dimmed"_s) && sharp;
                sharp = report(QRect(0, mh / 8 + 8, 1, mh * 3 / 8), keep, 2, u"its first column, dimmed"_s) && sharp;
                sharp = report(QRect(mw / 4, 0, mw / 2, 1), keep, 2, u"its first row, dimmed"_s) && sharp;
            } else {
                sharp = report(all, keep, 2, u"all of it dimmed, edges included"_s);
            }
            if (!sharp) {
                seen.save(out.filePath(u"overlay-pixels-%1-%2-screen.png"_s.arg(round).arg(i)));
                frozen.save(out.filePath(u"overlay-pixels-%1-%2-frozen.png"_s.arg(round).arg(i)));
            }
        }
        // Redactions over the selection (#520, #521): each kind as a box and
        // as a brush stroke, through the overlay's own mouse handling, each
        // undone before the next. The selection must show what the capture
        // copies, the rest of the monitor the dimmed frozen picture: a tile
        // of the annotations shown away from its place, or a kind not drawn
        // on the screen, differs.
        if (redact && round == 1) {
            AnnotationModel* model = session->annotation();
            const auto toolIndex = [](annot::Kind kind) {
                for (qsizetype i = 0; i < annot::tools().size(); ++i) {
                    if (annot::tools()[i].kind == kind)
                        return int(i);
                }
                return -1;
            };
            const QImage frozen = home.model->image().convertToFormat(QImage::Format_RGB32);
            const QRect area = home.model->annotationArea(); // the annotations' picture, in this monitor's pixels
            const QRect inner = selection.adjusted(12, 12, -12, -12); // not its border and handles
            const QRect frame = selection.adjusted(-12, -12, 12, 12);
            const QRect box = spanRect({w * 3 / 8, h * 3 / 8}, {w * 5 / 8 - 1, h * 5 / 8 - 1});
            for (const QString& shape : {u"box"_s, u"brush"_s}) {
                for (const QString& mode : {u"mosaic"_s, u"blur"_s, u"solid"_s, u"smooth"_s}) {
                    const QString what = u"round %1: a %2 redaction as a %3"_s.arg(round).arg(mode, shape);
                    model->setTool(toolIndex(annot::Kind::Redact));
                    model->setPanel({{u"mode"_s, mode}, {u"shape"_s, shape}});
                    const qsizetype before = model->document().items.size();
                    mouse(home, QEvent::MouseButtonPress, box.topLeft(), Qt::LeftButton, Qt::LeftButton);
                    // Pressed, not moved (#520: a large block over the picture at once):
                    // the selection as it was, but for a few pixels round the press
                    // and the magnifier beside it.
                    {
                        pump(300);
                        ::DwmFlush();
                        ::DwmFlush();
                        QList<QRect> words {QRect(box.topLeft(), QSize(1, 1)).adjusted(-24, -24, 24, 24)};
                        QList<QQuickItem*> beside;
                        for (const QString& name : {u"captureToolbar"_s, u"annotateToolHint"_s, u"captureSizeBox"_s})
                            beside.append(home.overlay->findChild<QQuickItem*>(name));
                        if (auto* loupe = home.overlay->findChild<QQuickItem*>(u"captureLoupe"_s))
                            beside.append(loupe->parentItem()); // the magnifier, its lines under the picture
                        for (QQuickItem* item : std::as_const(beside)) {
                            if (!item || !item->isVisible())
                                continue;
                            const QRectF r = item->mapRectToScene(item->childrenRect().united(QRectF(0, 0, item->width(), item->height())));
                            words.append(QRectF(r.x() / home.model->scaleX(), r.y() / home.model->scaleY(), r.width() / home.model->scaleX(),
                                r.height() / home.model->scaleY()).toAlignedRect().adjusted(-32, -32, 32, 32));
                        }
                        const QImage pressed = grabScreen(home.rect);
                        const Difference d = compare(pressed, frozen, inner, 1.0, 0, words);
                        check(d.count == 0, u"%1: pressed, the selection unchanged: %2 px differ%3"_s.arg(what).arg(d.count)
                                .arg(d.count ? u", at %1,%2 %3x%4"_s.arg(d.box.x()).arg(d.box.y()).arg(d.box.width()).arg(d.box.height())
                                             : QString()));
                        if (d.count)
                            pressed.save(out.filePath(u"redact-%1-%2-pressed.png"_s.arg(mode, shape)));
                    }
                    for (int step = 1; step <= 8; ++step) {
                        const QPoint at = shape == u"box" ? box.bottomRight()
                                                          : box.topLeft() + (box.bottomRight() - box.topLeft()) * step / 8;
                        mouse(home, QEvent::MouseMove, at, Qt::NoButton, Qt::LeftButton);
                    }
                    mouse(home, QEvent::MouseButtonRelease, box.bottomRight(), Qt::LeftButton, Qt::NoButton);
                    // Let go of (no outline, no handles), the pointer away from it.
                    model->setTool(toolIndex(annot::Kind::Rect));
                    mouse(home, QEvent::MouseMove, QPoint(w / 16, h / 16), Qt::NoButton, Qt::NoButton);
                    pump(400);
                    ::DwmFlush();
                    ::DwmFlush();
                    const bool drawn = model->document().items.size() == before + 1
                        && model->document().items.last().kind == annot::Kind::Redact
                        && annot::redactModeName(model->document().items.last().style.redact) == mode;
                    check(drawn, u"%1: drawn as asked"_s.arg(what));
                    const QImage composed = model->composed().convertToFormat(QImage::Format_RGB32);
                    const QRect crop = model->cropRect().translated(area.topLeft());
                    if (!drawn || crop != selection || composed.size() != selection.size()) {
                        check(false, u"%1: the copy is the selection (%2x%3 at %4,%5)"_s.arg(what).arg(composed.width())
                                .arg(composed.height()).arg(crop.x()).arg(crop.y()));
                        model->undo();
                        continue;
                    }
                    // The whole monitor as it must look: the copy in the selection, the frozen picture (dimmed by compare) around it.
                    QImage expected = frozen.copy();
                    for (int y = 0; y < composed.height(); ++y)
                        std::memcpy(expected.scanLine(selection.y() + y) + selection.x() * 4, composed.constScanLine(y),
                            std::size_t(composed.width()) * 4);
                    // The toolbar's two rows, the hint beside them and the size label: words, not the picture.
                    QList<QRect> toolbar;
                    for (const QString& name : {u"captureToolbar"_s, u"annotateToolHint"_s, u"captureSizeBox"_s}) {
                        auto* item = home.overlay->findChild<QQuickItem*>(name);
                        if (!item || !item->isVisible())
                            continue;
                        const QRectF r = item->mapRectToScene(item->childrenRect().united(QRectF(0, 0, item->width(), item->height())));
                        toolbar.append(QRectF(r.x() / home.model->scaleX(), r.y() / home.model->scaleY(), r.width() / home.model->scaleX(),
                            r.height() / home.model->scaleY()).toAlignedRect().adjusted(-32, -32, 32, 32));
                    }
                    const QImage seen = grabScreen(home.rect);
                    const Difference inside = compare(seen, expected, inner, 1.0, 0, toolbar);
                    Difference outside;
                    const QRect all(QPoint(), home.rect.size());
                    for (const QRect& band : {QRect(QPoint(0, 0), QPoint(all.right(), frame.top() - 1)),
                             QRect(QPoint(0, frame.bottom() + 1), all.bottomRight()),
                             QRect(QPoint(0, frame.top()), QPoint(frame.left() - 1, frame.bottom())),
                             QRect(QPoint(frame.right() + 1, frame.top()), QPoint(all.right(), frame.bottom()))}) {
                        const Difference d = compare(seen, expected, band & all, keep, 2, toolbar);
                        outside.count += d.count;
                        outside.box |= d.box;
                    }
                    const auto said = [](const Difference& d) {
                        return d.count ? u"%1 px differ, at %2,%3 %4x%5"_s.arg(d.count).arg(d.box.x()).arg(d.box.y())
                                             .arg(d.box.width()).arg(d.box.height())
                                       : u"0 px differ"_s;
                    };
                    check(inside.count == 0, u"%1: the selection shows what is copied: %2"_s.arg(what, said(inside)));
                    check(outside.count == 0, u"%1: around it the frozen picture, dimmed: %2"_s.arg(what, said(outside)));
                    if (inside.count || outside.count) {
                        const QString name = u"redact-%1-%2"_s.arg(mode, shape);
                        seen.save(out.filePath(name + u"-screen.png"_s));
                        expected.save(out.filePath(name + u"-expected.png"_s));
                    }
                    model->undo();
                }
            }
            model->setTool(-1);
            mouse(home, QEvent::MouseMove, QPoint(w / 16, h / 16), Qt::NoButton, Qt::NoButton);
            pump(200);
        }
        // Over a full-screen Store app the service shows each overlay through
        // a DWM thumbnail in a window of its own (CaptureSurface): with the
        // very same properties, over the overlay, the screen must not change.
        for (std::size_t i = 0; round == 1 && i < monitors.size(); ++i) {
            const Monitor& m = monitors[i];
            const QString where = u"round %1, monitor %2"_s.arg(round).arg(i);
            const auto mirror = [&](const DWM_THUMBNAIL_PROPERTIES& props) {
                const QRect& r = m.rect;
                const HWND window = ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kNoiseClass, L"",
                    WS_POPUP, r.x(), r.y(), r.width(), r.height(), nullptr, nullptr, windowClass.hInstance, nullptr);
                HTHUMBNAIL thumb = nullptr;
                QImage shot;
                if (window && SUCCEEDED(::DwmRegisterThumbnail(window, reinterpret_cast<HWND>(m.overlay->winId()), &thumb))
                    && SUCCEEDED(::DwmUpdateThumbnailProperties(thumb, &props))) {
                    ::ShowWindow(window, SW_SHOWNOACTIVATE);
                    pump(100);
                    ::DwmFlush();
                    ::DwmFlush();
                    shot = grabScreen(r);
                }
                if (thumb)
                    ::DwmUnregisterThumbnail(thumb);
                if (window)
                    ::DestroyWindow(window);
                pump(50);
                return shot;
            };
            // A move of the pointer: the key hints wait for a pause, not to
            // come up between the two pictures.
            mouse(home, QEvent::MouseMove, QPoint(w / 16 + int(i % 2), h / 16), Qt::NoButton, Qt::NoButton);
            pump(100);
            ::DwmFlush();
            const QImage overlaid = grabScreen(m.rect);
            const QRect all(QPoint(), m.rect.size());
            const QImage mirrored = mirror(capsurface::mirrorProperties(m.rect.width(), m.rect.height()));
            const Difference d = mirrored.isNull() ? Difference {qint64(all.width()) * all.height(), all}
                                                   : compare(mirrored, overlaid, all, 1.0, 0);
            check(d.count == 0, u"%1: the service's mirror of the overlay is the overlay: %2 px differ"_s.arg(where).arg(d.count));
            if (m.overlay->size() * m.overlay->devicePixelRatio() != m.rect.size()) {
                DWM_THUMBNAIL_PROPERTIES whole = capsurface::mirrorProperties(m.rect.width(), m.rect.height());
                whole.dwFlags &= ~DWM_TNP_RECTSOURCE;
                if (const QImage squeezed = mirror(whole); !squeezed.isNull())
                    note(u"%1: a mirror of the whole window (no rcSource) would differ in %2 px"_s.arg(where)
                            .arg(compare(squeezed, overlaid, all, 1.0, 0).count));
            }
        }
        session->act(static_cast<int>(CaptureSession::Action::Cancel));
        waitFor([&] { return !capture.busy(); });
        pump(200);
    }
    closeFixtures();
    note(u"overlay pixel checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return ok ? 0 : 4;
}

} // namespace ws::captureplugin::preview
