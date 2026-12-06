// --preview-capture-tools <folder> --line [--pointer] --renderer d3d11: 晾衣绳
// on the real screen, with made-up pictures in a folder of its own
// (<folder>\line-data) and nothing of the user's read or written. The real
// LineHost and Clothesline.qml: pictures are hung, the line is brought down
// as the tray menu does, and the screen is read back: the window is a whole
// number of logical px, never takes the front, lets the mouse through, and
// every card's picture is on the screen pixel for pixel (line-down.png). A
// new picture brings it down for a moment (line-arrive.png).
// --pointer also moves the real pointer (put back after): resting at the
// middle of the top edge brings the line down, passing along the edge does
// not; on a card the window takes the mouse, beside it the mouse goes
// through; a click copies (to a counter here, not the clipboard) and takes
// no focus; the pointer's leaving takes the line back up.
#include "CapturePreview.h"
#include "Clothesline.h"
#include "LineHost.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickWindow>

#include <windows.h>
#include <shellscalingapi.h>

#include <cmath>
#include <functional>

using namespace Qt::StringLiterals;

namespace ws::captureplugin::preview {
namespace {

namespace line = capture::line;

QImage screenPixels(const QRect& rect)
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
        result = QImage(static_cast<const uchar*>(bits), rect.width(), rect.height(), rect.width() * 4, QImage::Format_RGB32).copy();
        ::SelectObject(memory, old);
        ::DeleteObject(bitmap);
    }
    ::DeleteDC(memory);
    ::ReleaseDC(nullptr, screen);
    return result;
}

// A picture with something to tell sharpness by: a ramp, fine lines one
// pixel apart, a number.
QImage sample(QSize size, int number)
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    QLinearGradient ramp(0, 0, size.width(), size.height());
    ramp.setColorAt(0, QColor::fromHsv((number * 67) % 360, 90, 235));
    ramp.setColorAt(1, QColor::fromHsv((number * 67 + 40) % 360, 140, 150));
    painter.fillRect(image.rect(), ramp);
    painter.setPen(QColor(20, 20, 20));
    for (int x = 8; x < size.width() / 3; x += 2)
        painter.drawLine(x, 8, x, std::min(size.height() - 8, 8 + size.height() / 4));
    QFont font = painter.font();
    font.setPixelSize(std::max(12, std::min(size.width(), size.height()) / 4));
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(image.rect(), Qt::AlignCenter, QString::number(number));
    return image;
}

} // namespace

int runLine(const QStringList& args)
{
    const QDir out(args.value(args.indexOf(u"--preview-capture-tools"_s) + 1));
    const QString data = out.filePath(u"line-data"_s);
    const auto pump = [](int ms) {
        QElapsedTimer clock;
        clock.start();
        do
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        while (clock.elapsed() < ms);
    };
    const auto waitFor = [&](const std::function<bool()>& ready, int most = 4000) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < most)
            pump(5);
        return ready();
    };
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        note(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto emptyData = [&] { // only what a line's own index names, then the index
        line::Store store(data);
        store.load();
        store.clear(true);
        QFile::remove(QDir(data).filePath(u"index.json"_s));
        QDir().rmdir(data);
    };
    emptyData();

    POINT start {};
    ::GetCursorPos(&start);
    const HMONITOR monitor = ::MonitorFromPoint(start, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info {};
    info.cbSize = sizeof info;
    ::GetMonitorInfoW(monitor, &info);
    UINT dpi = 96;
    UINT dpiY = 96;
    ::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &dpiY);
    const double scale = dpi / 96.0;
    const QRect screen(info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
        info.rcMonitor.bottom - info.rcMonitor.top);
    note(u"monitor %1x%2 at %3,%4, scale %5"_s.arg(screen.width()).arg(screen.height()).arg(screen.x()).arg(screen.y()).arg(scale));

    int copies = 0;
    {
        QQmlApplicationEngine engine;
        LineHost::Callbacks callbacks;
        callbacks.copy = [&](const QImage&, const QByteArray&) { ++copies; };
        callbacks.blocked = [] { return false; };
        LineHost host(engine, data, std::move(callbacks));
        host.setOptions(true, true, false, 12);

        const QList<QSize> sizes {QSize(2560, 1440), QSize(800, 600), QSize(300, 900), QSize(1600, 300), QSize(40, 30)};
        QList<QImage> pictures;
        for (int i = 0; i < sizes.size(); ++i) {
            pictures.append(sample(sizes[i], i + 1));
            host.hang(pictures.last(), {});
            waitFor([&] { return host.count() == i + 1; });
        }
        check(host.count() == sizes.size(), u"%1 pictures hang"_s.arg(sizes.size()));
        check(!host.revealed(), u"hung without a look (LinePeek off): the line stays up"_s);

        // ---- down, as the tray menu brings it ----
        const HWND front = ::GetForegroundWindow();
        host.toggle();
        check(host.revealed() && host.window(), u"brought down"_s);
        if (!host.window())
            return 4;
        const auto handle = reinterpret_cast<HWND>(host.window()->winId());
        pump(900); // slid down, the pictures loaded
        RECT frame {};
        ::GetWindowRect(handle, &frame);
        const QRect window(frame.left, frame.top, frame.right - frame.left, frame.bottom - frame.top);
        const QSize expected = line::windowPixels(screen.size(), scale);
        check(window.size() == expected && window.top() == screen.top(),
            u"the window is %1x%2 at the monitor's top (%3x%4 at %5,%6)"_s.arg(expected.width()).arg(expected.height())
                .arg(window.width()).arg(window.height()).arg(window.x()).arg(window.y()));
        const QSize buffer = host.window()->size() * host.window()->devicePixelRatio();
        check(buffer == window.size(), u"drawn at its own size, not stretched (buffer %1x%2)"_s.arg(buffer.width()).arg(buffer.height()));
        const LONG_PTR style = ::GetWindowLongPtrW(handle, GWL_EXSTYLE);
        check((style & WS_EX_NOACTIVATE) && (style & WS_EX_TOPMOST), u"topmost, never activated"_s);
        check(::GetForegroundWindow() == front, u"the program in front stays in front"_s);

        const double width = window.width() / scale;
        const QList<double> xs = line::centres(int(sizes.size()), width);
        const auto cardOnScreen = [&](int i) {
            const QRectF card = line::cardRect(xs[i], width, line::cardSize(sizes[i], scale));
            return QRect(window.x() + int(std::lround(card.x() * scale)), window.y() + int(std::lround(card.y() * scale)),
                int(std::lround(card.width() * scale)), int(std::lround(card.height() * scale)));
        };
        POINT now {};
        ::GetCursorPos(&now);
        const QImage grabbed = screenPixels(window);
        check(grabbed.save(out.filePath(u"line-down.png"_s)), u"line-down.png"_s);
        for (int i = 0; i < sizes.size(); ++i) {
            const QRect card = cardOnScreen(i);
            if (card.adjusted(-40, -40, 40, 60).contains(QPoint(now.x, now.y))) {
                note(u"card %1: the pointer is on it, not compared"_s.arg(i + 1));
                continue;
            }
            const QSize pixels = line::thumbPixels(sizes[i], scale);
            // As the card gets it: the thumbnail from its PNG (another pixel format
            // than the picture's, and the scaling rounds by it), then to the card's pixels.
            QImage want;
            {
                QByteArray png;
                QBuffer buffer(&png);
                buffer.open(QIODevice::WriteOnly);
                line::thumbnail(pictures[i]).save(&buffer, "PNG");
                want.loadFromData(png, "PNG");
            }
            if (want.size() != pixels)
                want = want.scaled(pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            want = want.convertToFormat(QImage::Format_RGB32);
            // As Clothesline.qml centres it: on a whole pixel, an odd one left over below and to the right.
            const QPoint at(card.x() - window.x() + (card.width() - pixels.width()) / 2,
                card.y() - window.y() + (card.height() - pixels.height()) / 2);
            // Sharp is what is asked: the picture's own pixels, at the whole pixel
            // the card's place rounds to (one either way of where this works it out).
            const auto differing = [&](QPoint from) {
                qint64 count = 0;
                for (int y = 0; y < pixels.height(); ++y) {
                    for (int x = 0; x < pixels.width(); ++x) {
                        const QRgb a = want.pixel(x, y);
                        const QRgb b = grabbed.pixel(from.x() + x, from.y() + y);
                        if (std::abs(qRed(a) - qRed(b)) > 2 || std::abs(qGreen(a) - qGreen(b)) > 2 || std::abs(qBlue(a) - qBlue(b)) > 2)
                            ++count;
                    }
                }
                return count;
            };
            qint64 off = differing(at);
            for (const QPoint shift : {QPoint(0, 1), QPoint(0, -1), QPoint(1, 0), QPoint(-1, 0)})
                off = std::min(off, differing(at + shift));
            const qint64 all = qint64(pixels.width()) * pixels.height();
            check(off * 1000 <= all, u"card %1 (%2x%3 shown %4x%5): its picture pixel for pixel on the screen (%6 of %7 differ)"_s
                    .arg(i + 1).arg(sizes[i].width()).arg(sizes[i].height()).arg(pixels.width()).arg(pixels.height()).arg(off).arg(all));
        }
        check(::GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TRANSPARENT || host.window()->flags() & Qt::WindowTransparentForInput
                || cardOnScreen(0).united(cardOnScreen(int(sizes.size()) - 1)).adjusted(-8, -40, 8, 8).contains(QPoint(now.x, now.y)),
            u"the mouse goes through it while the pointer is elsewhere"_s);

        host.toggle();
        check(!host.revealed(), u"sent back up"_s);
        check(waitFor([&] { return !::IsWindowVisible(handle); }, 1500), u"its window is gone once it has slid up"_s);

        if (args.contains(u"--pointer"_s)) {
            const auto move = [](QPoint to) { ::SetCursorPos(to.x(), to.y()); };
            const QPoint edge(screen.x() + screen.width() / 2, screen.y());
            // Along the edge without stopping: nothing.
            for (int i = 0; i < 30; ++i) {
                move(QPoint(screen.x() + screen.width() / 3 + 20 + i * int(12 * scale), screen.y()));
                pump(30);
            }
            check(!host.revealed(), u"passing along the edge does not bring it down"_s);
            move(QPoint(screen.x() + screen.width() / 2, screen.y() + screen.height() / 2));
            pump(300);
            move(edge);
            QElapsedTimer rest;
            rest.start();
            const bool came = waitFor([&] { return host.revealed(); }, 1500);
            check(came, u"resting at the middle of the top edge brings it down (%1 ms)"_s.arg(rest.elapsed()));
            pump(500);
            const QRect third = cardOnScreen(2);
            move(third.center());
            pump(250);
            const POINT onCard {third.center().x(), third.center().y()};
            check(::GetAncestor(::WindowFromPoint(onCard), GA_ROOT) == handle, u"on a card the window takes the mouse"_s);
            const QPoint beside(cardOnScreen(1).right() + (cardOnScreen(2).left() - cardOnScreen(1).right()) / 2, third.center().y());
            if (beside.x() > cardOnScreen(1).right() + 6 && beside.x() < cardOnScreen(2).left() - 6) {
                move(beside);
                pump(250);
                check(::GetAncestor(::WindowFromPoint(POINT {beside.x(), beside.y()}), GA_ROOT) != handle,
                    u"between two cards the mouse goes through"_s);
            }
            // A real click, on our own card only: copied (counted here), no focus taken.
            move(third.center());
            pump(250);
            if (::GetAncestor(::WindowFromPoint(onCard), GA_ROOT) == handle) {
                const HWND before = ::GetForegroundWindow();
                INPUT click[2] {};
                click[0].type = INPUT_MOUSE;
                click[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
                click[1].type = INPUT_MOUSE;
                click[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
                ::SendInput(2, click, sizeof(INPUT));
                check(waitFor([&] { return copies == 1; }, 2000), u"a click copies the picture"_s);
                check(::GetForegroundWindow() == before, u"and the click takes no focus"_s);
                pump(200);
                QImage copied = screenPixels(window);
                copied.save(out.filePath(u"line-copied.png"_s));
            }
            move(QPoint(screen.x() + screen.width() / 2, screen.y() + screen.height() * 2 / 3));
            QElapsedTimer away;
            away.start();
            const bool left = waitFor([&] { return !host.revealed(); }, 2000);
            check(left, u"the pointer gone, it goes back up (%1 ms)"_s.arg(away.elapsed()));
            pump(400);
            ::SetCursorPos(start.x, start.y);
        }

        // ---- a new picture: down for a moment ----
        host.setOptions(true, true, true, 12);
        const QImage extra = sample(QSize(1200, 800), 6);
        host.hang(extra, {});
        QElapsedTimer hung;
        hung.start();
        const bool shown = waitFor([&] { return host.revealed(); }, 3000);
        check(shown, u"a new picture brings it down (%1 ms after)"_s.arg(hung.elapsed()));
        pump(260); // mid-swing
        screenPixels(window).save(out.filePath(u"line-arrive.png"_s));
        POINT where {};
        ::GetCursorPos(&where);
        if (!QRect(window.x(), window.y(), window.width(), window.height() + 40).contains(QPoint(where.x, where.y))) {
            const bool back = waitFor([&] { return !host.revealed(); }, 4500);
            check(back && hung.elapsed() > 2000, u"and it goes back by itself (%1 ms)"_s.arg(hung.elapsed()));
        } else
            note(u"the pointer is at the line: it stays, not waited for"_s);
        pump(400);
    }
    emptyData();
    check(!QFileInfo::exists(data), u"its folder is empty and gone"_s);
    note(u"line checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return ok ? 0 : 4;
}

} // namespace ws::captureplugin::preview
