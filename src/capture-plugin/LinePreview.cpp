// --preview-capture-tools <folder> --line [--pointer] --renderer d3d11: 晾衣绳
// on the real screen, with made-up pictures in a folder of its own
// (<folder>\line-data) and nothing of the user's read or written. The real
// LineHost and LineWindow: pictures are hung, the line is brought down
// as the tray menu does, and the screen is read back: the window is a whole
// number of logical px, never takes the front, lets the mouse through, and
// every card's picture is on the screen pixel for pixel (line-down.png). A
// new picture brings it down for a moment (line-arrive.png).
// --pointer also moves the real pointer (put back after): resting at the
// middle of the top edge brings the line down, passing along the edge does
// not; on a card the window takes the mouse, beside it the mouse goes
// through; a click copies (to a counter here, not the clipboard) and takes
// no focus; a double click does what is chosen for it; the pointer's leaving
// takes the line back up. --drop-target x,y --drop-log <file>: a card is
// dragged, with the real mouse, onto another program's window there, which
// writes the files it was given into the log.
// Measured every time (performance.txt): the CPU while the line is up and
// only the pointer is watched, the frames while it slides down and while a
// new picture swings (their number, mean and longest interval), the frames
// and CPU while it hangs still, and the memory before, with the line down,
// and after its graphics are let go of.
#include "CapturePreview.h"
#include "Capture.h"
#include "Clothesline.h"
#include "LineHost.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QMutex>
#include <QScreen>
#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPainter>
#include <QQmlApplicationEngine>

#include <windows.h>
#include <psapi.h>
#include <shellscalingapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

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

double commitMb()
{
    PROCESS_MEMORY_COUNTERS_EX counters {};
    counters.cb = sizeof counters;
    ::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters);
    return double(counters.PrivateUsage) / 1048576.0;
}

// The process's CPU time so far, ms.
double cpuMs()
{
    FILETIME created {}, exited {}, kernel {}, user {};
    ::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME& t) { return (quint64(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) / 10000.0;
}

// When each frame of the window reached the screen.
class Frames {
public:
    Frames() { m_clock.start(); }
    void mark()
    {
        const QMutexLocker lock(&m_mutex);
        m_at.push_back(m_clock.nsecsElapsed() / 1e6);
    }
    void clear()
    {
        const QMutexLocker lock(&m_mutex);
        m_at.clear();
    }
    struct Run {
        int frames = 0;
        double mean = 0; // ms between frames
        double longest = 0;
    };
    Run run()
    {
        const QMutexLocker lock(&m_mutex);
        Run result;
        result.frames = int(m_at.size());
        for (std::size_t i = 1; i < m_at.size(); ++i)
            result.longest = std::max(result.longest, m_at[i] - m_at[i - 1]);
        if (m_at.size() > 1)
            result.mean = (m_at.back() - m_at.front()) / double(m_at.size() - 1);
        return result;
    }

private:
    QMutex m_mutex;
    QElapsedTimer m_clock;
    std::vector<double> m_at;
};

void press(DWORD flags)
{
    INPUT input {};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = flags;
    ::SendInput(1, &input, sizeof(INPUT));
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
    // Waiting in the event loop, asleep between events: the CPU measured is the line's own.
    const auto pump = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitFor = [&](const std::function<bool()>& ready, int most = 4000) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < most)
            pump(10);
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
    int edits = 0;
    int pins = 0;
    QStringList performance;
    const auto measured = [&](const QString& line) {
        note(line);
        performance.append(line);
    };
    {
        QQmlApplicationEngine engine;
        LineHost::Callbacks callbacks;
        callbacks.copy = [&](const QImage&, const QByteArray&) { ++copies; };
        callbacks.edit = [&](quint64, const QString&, const QByteArray&) { ++edits; };
        callbacks.pin = [&](const QImage&, const QByteArray&, QPoint) { ++pins; };
        bool keptUp = false; // while the pointer's watching is measured: watched, never brought down
        callbacks.blocked = [&keptUp] { return keptUp; };
        std::unique_ptr<capture::Capture> overlays; // gone after the line, before the engine
        callbacks.look = [dark = args.contains(u"--dark"_s)] {
            LineWindow::Look look;
            look.card = dark ? QColor(0x2C, 0x2C, 0x2C) : QColor(0xF9, 0xF9, 0xF9);
            look.edge = dark ? QColor(0x6A, 0x6A, 0x6A) : QColor(0xB4, 0xB4, 0xB4);
            look.text = dark ? QColor(Qt::white) : QColor(0x1A, 0x1A, 0x1A);
            look.subtext = QColor(0x8A, 0x8A, 0x8A);
            look.accent = QColor(0x0F, 0x6C, 0xBD);
            look.danger = QColor(0xC4, 0x2B, 0x1C);
            look.success = dark ? QColor(0x6C, 0xCB, 0x5F) : QColor(0x0F, 0x7B, 0x0F);
            look.font = QGuiApplication::font().family();
            return look;
        };
        LineHost host(data, std::move(callbacks));
        host.setStyle(args.contains(u"--twine"_s) ? line::Style::Twine : line::Style::Glass); // 玻璃丝 as in the plugin, unless asked
        // As in the plugin, where the capture's overlays are made and drawn out of sight
        // three seconds after it starts (Capture::prewarm): Qt Quick, the Theme, the fonts
        // and the graphics driver are in the process before the line is ever asked for.
        // What the line itself takes is counted from there.
        {
            const double bare = commitMb();
            bool warmed = false;
            capture::Capture::Callbacks plain;
            plain.copy = [](const QImage&, const QByteArray&, const QString&, const capture::Capture::Callbacks::Read&) {};
            plain.graphicsReleased = [&warmed] { warmed = true; };
            overlays = std::make_unique<capture::Capture>(&engine, std::move(plain));
            overlays->prewarm(std::chrono::milliseconds(0));
            check(waitFor([&] { return warmed; }, 15000), u"the capture's overlays prewarmed, as in the plugin"_s);
            pump(500);
            measured(u"before the line: commit %1 MB bare, %2 MB with the capture's overlays prewarmed"_s.arg(bare, 0, 'f', 1).arg(commitMb(), 0, 'f', 1));
        }

        // The top edge listened to only where this moves the pointer itself: the
        // user's own, resting there, would bring the line down in the middle of a measurement.
        const bool byPointer = args.contains(u"--pointer"_s);
        if (byPointer)
            ::SetCursorPos(screen.x() + screen.width() / 2, screen.y() + screen.height() / 2);
        host.setOptions(true, byPointer, false, 12);

        const QList<QSize> sizes {QSize(2560, 1440), QSize(800, 600), QSize(300, 900), QSize(1600, 300), QSize(40, 30)};
        QList<QImage> pictures;
        for (int i = 0; i < sizes.size(); ++i) {
            pictures.append(sample(sizes[i], i + 1));
            host.hang(pictures.last(), {});
            waitFor([&] { return host.count() == i + 1; });
        }
        check(host.count() == sizes.size(), u"%1 pictures hang"_s.arg(sizes.size()));
        check(!host.revealed(), u"hung without a look (LinePeek off): the line stays up"_s);

        // ---- up: only the pointer is watched ----
        pump(2500); // the overlays' own settling is not the line's
        const double commitBefore = commitMb();
        {
            // The process without the line's watching (the overlays kept ready have a little
            // to do of their own), then with it: the difference is the line's.
            const auto shareOver = [&](int ms) {
                const double cpu = cpuMs();
                QElapsedTimer wall;
                wall.start();
                pump(ms);
                return (cpuMs() - cpu) * 100.0 / double(wall.elapsed());
            };
            host.setOptions(true, false, false, 12);
            const double without = shareOver(6000);
            keptUp = true;
            host.setOptions(true, true, false, 12);
            const LineHost::Watched before = host.watched();
            const double with = shareOver(6000);
            const LineHost::Watched after = host.watched();
            measured(u"the pointer looked at %1 times in 6 s, %2 ms in all"_s.arg(after.looks - before.looks)
                    .arg(double(after.ns - before.ns) / 1e6, 0, 'f', 2));
            measured(u"up: %1% of one core over 6 s with the pointer watched, %2% without the line watching; commit %3 MB"_s
                    .arg(with, 0, 'f', 2).arg(without, 0, 'f', 2).arg(commitBefore, 0, 'f', 1));
            // The process's own count comes in steps of 15.6 ms (0.26% here) and holds the
            // overlays' work too; what the looks themselves took is timed exactly.
            check(double(after.ns - before.ns) / 1e6 < 30 && with < 3.0, u"up, it costs next to nothing (the looks under 0.5% of one core)"_s);
            host.setOptions(true, byPointer, false, 12);
            keptUp = false;
        }

        // ---- down, as the tray menu brings it ----
        const HWND front = ::GetForegroundWindow();
        Frames frames;
        QElapsedTimer first;
        first.start();
        host.toggle();
        check(host.revealed() && host.handle(), u"brought down"_s);
        if (!host.handle())
            return 4;
        const HWND handle = host.handle();
        host.onFrame([&frames] { frames.mark(); });
        const double refresh = QGuiApplication::primaryScreen() ? QGuiApplication::primaryScreen()->refreshRate() : 60.0;
        const double beat = LineWindow::frameMs(refresh); // ms a frame: the window's own beat
        waitFor([&] { return frames.run().frames > 0; }, 2000);
        measured(u"the first time down (the window made): first frame %1 ms after asked"_s.arg(first.elapsed()));
        pump(900); // slid down, the pictures loaded
        // Again, now that the window is there: this is every later time.
        host.toggle();
        waitFor([&] { return !::IsWindowVisible(handle); }, 1500);
        frames.clear();
        first.restart();
        host.toggle();
        waitFor([&] { return frames.run().frames > 0; }, 2000);
        const qint64 firstFrame = first.elapsed();
        pump(450);
        {
            const Frames::Run slide = frames.run();
            measured(u"sliding down at %1 Hz: first frame %2 ms after asked, %3 frames, %4 ms between on average, longest %5 ms"_s
                    .arg(refresh, 0, 'f', 0).arg(firstFrame).arg(slide.frames).arg(slide.mean, 0, 'f', 1).arg(slide.longest, 0, 'f', 1));
            check(firstFrame <= 120, u"it starts down at once"_s);
            check(slide.frames >= int(200 / beat * 0.8) && slide.longest <= beat * 2.6, u"it slides down without a missed beat"_s);
        }
        pump(450);
        RECT frame {};
        ::GetWindowRect(handle, &frame);
        const QRect window(frame.left, frame.top, frame.right - frame.left, frame.bottom - frame.top);
        const QSize expected = line::windowPixels(screen.size(), scale);
        check(window.size() == expected && window.top() == screen.top(),
            u"the window is %1x%2 at the monitor's top (%3x%4 at %5,%6)"_s.arg(expected.width()).arg(expected.height())
                .arg(window.width()).arg(window.height()).arg(window.x()).arg(window.y()));
        const LONG_PTR style = ::GetWindowLongPtrW(handle, GWL_EXSTYLE);
        check((style & WS_EX_NOACTIVATE) && (style & WS_EX_TOPMOST), u"topmost, never activated"_s);
        check(::GetForegroundWindow() == front, u"the program in front stays in front"_s);

        const double width = window.width() / scale;
        const QList<double> xs = line::centres(int(sizes.size()), width);
        const auto cardOnScreen = [&](int i) {
            const line::Style look = host.window().style();
            const QRectF card = line::cardRect(xs[i], width, line::cardSize(sizes[i], scale, look), look);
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
            // As LineWindow centres it: on a whole pixel, an odd one left over below and to the right.
            const QPoint at(card.x() - window.x() + (card.width() - pixels.width()) / 2,
                card.y() - window.y() + (card.height() - pixels.height()) / 2);
            // Sharp is what is asked: the picture's own pixels, at the whole pixel
            // the card's place rounds to (one either way of where this works it out).
            // 玻璃丝 has no frame: the card's rounded corners and its clip are over the picture itself.
            const bool bare = host.window().style() == line::Style::Glass;
            const int corner = int(std::ceil(7 * scale)) + 1;
            const int clipHalf = int(std::ceil(4 * scale));
            const int clipDown = int(std::ceil(7 * scale));
            const QPoint inCard((card.width() - pixels.width()) / 2, (card.height() - pixels.height()) / 2);
            const auto covered = [&](int x, int y) {
                x += inCard.x();
                y += inCard.y();
                const bool atSide = x < corner || x >= card.width() - corner;
                const bool atEnd = y < corner || y >= card.height() - corner;
                return (atSide && atEnd) || (y < clipDown && std::abs(x - card.width() / 2) <= clipHalf);
            };
            const auto differing = [&](QPoint from) {
                qint64 count = 0;
                for (int y = 0; y < pixels.height(); ++y) {
                    for (int x = 0; x < pixels.width(); ++x) {
                        if (bare && covered(x, y))
                            continue;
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
        check(::GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TRANSPARENT
                || cardOnScreen(0).united(cardOnScreen(int(sizes.size()) - 1)).adjusted(-8, -40, 8, 8).contains(QPoint(now.x, now.y)),
            u"the mouse goes through it while the pointer is elsewhere"_s);

        // ---- hanging still: nothing drawn, nothing computed ----
        {
            frames.clear();
            const double cpu = cpuMs();
            QElapsedTimer wall;
            wall.start();
            pump(3000);
            const double share = (cpuMs() - cpu) * 100.0 / double(wall.elapsed());
            const Frames::Run still = frames.run();
            measured(u"down and still: %1 frames and %2% of one core over 3 s, commit %3 MB (%4 more than up)"_s.arg(still.frames)
                    .arg(share, 0, 'f', 2).arg(commitMb(), 0, 'f', 1).arg(commitMb() - commitBefore, 0, 'f', 1));
            check(still.frames <= 2 && share < 3.0, u"down and still, it draws nothing and costs little"_s);
        }

        // GitHub #596, with the real pointer: resting on a card shows its picture
        // at its own size under the card. Here, with the line down as the tray
        // menu brings it and the top edge never touched: a Win顺 running beside
        // this one has a line of its own, which that edge brings down over ours.
        if (byPointer) {
            const auto move = [](QPoint to) { ::SetCursorPos(to.x(), to.y()); };
            POINT before {};
            ::GetCursorPos(&before);
            const QRect third = cardOnScreen(2);
            move(third.center());
            pump(250);
            const POINT onCard {third.center().x(), third.center().y()};
            check(::GetAncestor(::WindowFromPoint(onCard), GA_ROOT) == handle, u"on a card the window takes the mouse (brought down from the tray)"_s);
            const LineZoom& zoom = host.window().zoom();
            check(!zoom.visible(), u"its larger picture not at once: the pointer has only just come"_s);
            QElapsedTimer rested;
            rested.start();
            const bool larger = waitFor([&] { return zoom.visible(); }, 2000);
            check(larger, u"resting on a card shows its picture larger (%1 ms after the 250 already waited)"_s.arg(rested.elapsed()));
            if (larger) {
                pump(250); // faded in
                const QRect around = zoom.rect();
                const QRect picture = line::zoomRect(sizes[2], third, screen, scale);
                check(around == LineZoom::windowRect(picture, scale) && picture.top() > third.bottom() && screen.contains(picture),
                    u"it is under its card, on the monitor: %1x%2 at %3,%4"_s.arg(picture.width()).arg(picture.height()).arg(picture.x()).arg(picture.y()));
                check(picture.size() == sizes[2] || picture.height() == screen.bottom() + 1 - picture.top() - int(std::lround(line::kZoomMargin * scale)),
                    u"at its own size, or as much of it as the room under the card takes"_s);
                const POINT inIt {picture.center().x(), picture.center().y()};
                check(::GetAncestor(::WindowFromPoint(inIt), GA_ROOT) != zoom.handle(), u"the mouse goes through it"_s);
                check(::GetForegroundWindow() == front, u"and it takes no focus"_s);
                const QImage seen = screenPixels(picture);
                seen.save(out.filePath(u"line-zoom.png"_s));
                screenPixels(around.united(third)).save(out.filePath(u"line-zoom-around.png"_s));
                // Pixel for pixel when it is shown at its own size.
                if (picture.size() == sizes[2]) {
                    const QImage own = pictures[2].convertToFormat(QImage::Format_RGB32);
                    const QImage got = seen.convertToFormat(QImage::Format_RGB32);
                    qint64 off = 0;
                    for (int y = 0; y < own.height(); ++y) {
                        const QRgb* a = reinterpret_cast<const QRgb*>(own.constScanLine(y));
                        const QRgb* b = reinterpret_cast<const QRgb*>(got.constScanLine(y));
                        for (int x = 0; x < own.width(); ++x)
                            off += (a[x] & 0xFFFFFF) != (b[x] & 0xFFFFFF);
                    }
                    check(off * 1000 <= qint64(own.width()) * own.height(), u"its pixels one for one on the screen (%1 differ)"_s.arg(off));
                }
                // The smallest picture hangs at its own size already: nothing larger to show.
                move(cardOnScreen(4).center());
                check(waitFor([&] { return !zoom.visible(); }, 500), u"it goes as the pointer leaves its card"_s);
                pump(LineWindow::kZoomRestMs + 400);
                check(!zoom.visible(), u"a picture the card shows whole already is not shown again"_s);
            }
            ::SetCursorPos(before.x, before.y);
            pump(900); // the pointer was on it and has left: it goes up by itself
            if (!host.revealed()) { // down again for what follows
                host.toggle();
                pump(450);
            }
        }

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
            // With a key to hold ([Capture] LineKey): the pointer alone at the edge
            // brings nothing down; the real Ctrl, held, does, and may be let go of.
            {
                const auto ctrl = [](bool down) {
                    INPUT key {};
                    key.type = INPUT_KEYBOARD;
                    key.ki.wVk = VK_CONTROL;
                    key.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
                    ::SendInput(1, &key, sizeof(INPUT));
                };
                host.setKey(line::Key::Ctrl);
                move(edge);
                pump(900);
                check(!host.revealed(), u"with Ctrl to hold, resting at the edge alone does not bring it down"_s);
                QElapsedTimer held;
                held.start();
                ctrl(true);
                const bool byKey = waitFor([&] { return host.revealed(); }, 1500);
                ctrl(false);
                check(byKey, u"Ctrl held with the pointer resting there brings it down (%1 ms)"_s.arg(held.elapsed()));
                pump(500);
                check(host.revealed(), u"and it stays down with the key let go of, the pointer still there"_s);
                move(QPoint(screen.x() + screen.width() / 2, screen.y() + screen.height() / 2));
                check(waitFor([&] { return !host.revealed(); }, 1500), u"the pointer's leaving takes it back up as ever"_s);
                host.setKey(line::Key::None);
                pump(600);
            }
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
                check(!host.window().zoom().visible(), u"and the click takes its larger picture away"_s);
                check(::GetForegroundWindow() == before, u"and the click takes no focus"_s);
                pump(200);
                QImage copied = screenPixels(window);
                copied.save(out.filePath(u"line-copied.png"_s));
            }
            // A double click does what is chosen: 贴到屏幕 here (counted), the line staying.
            const auto doubleClick = [&] {
                for (int i = 0; i < 2; ++i) {
                    press(MOUSEEVENTF_LEFTDOWN);
                    press(MOUSEEVENTF_LEFTUP);
                    pump(70);
                }
            };
            if (::GetAncestor(::WindowFromPoint(onCard), GA_ROOT) == handle) {
                host.setDoubleClick(LineHost::DoubleClick::Pin);
                doubleClick();
                check(waitFor([&] { return pins == 1; }, 2000) && edits == 0, u"a double click pins when that is chosen"_s);
                check(host.revealed(), u"and the line stays for the next one"_s);
                host.setDoubleClick(LineHost::DoubleClick::Edit);
            }

            // A card held and moved along the rope, with the real mouse: it takes
            // another place and the others make room. There, then back again.
            {
                const auto widths = [&] {
                    QList<int> result;
                    for (const QRect& card : host.window().cardRects())
                        result.append(card.width());
                    return result;
                };
                const auto along = [&](int from, int to) {
                    const std::vector<QRect> cards = host.window().cardRects();
                    const QPoint start = cards[std::size_t(from)].center();
                    const int end = cards[std::size_t(to)].center().x();
                    move(start);
                    pump(250);
                    press(MOUSEEVENTF_LEFTDOWN);
                    pump(120);
                    for (int i = 1; i <= 20; ++i) {
                        ::SetCursorPos(start.x() + (end - start.x()) * i / 20, start.y());
                        press(MOUSEEVENTF_MOVE);
                        pump(25);
                    }
                    const bool held = host.busy() && host.revealed();
                    pump(200);
                    if (from < to)
                        screenPixels(window).save(out.filePath(u"line-sort.png"_s)); // held, the others having made room
                    press(MOUSEEVENTF_LEFTUP);
                    pump(400);
                    return held;
                };
                const QList<int> before = widths();
                const int copied = copies;
                const bool held = along(0, 2);
                QList<int> moved = before;
                moved.move(0, 2);
                check(held, u"a card moved along the rope holds the line down"_s);
                check(widths() == moved, u"let go of two places along, it hangs there and the two between have made room"_s);
                check(copies == copied && !host.busy() && host.revealed(), u"no click of it, and the line still down"_s);
                along(2, 0);
                check(widths() == before, u"and moved back, the row is as it was"_s);
            }

            // A card dragged, with the real mouse, into another program's window.
            const QString dropLog = args.value(args.indexOf(u"--drop-log"_s) + 1);
            const QStringList dropAt = args.value(args.indexOf(u"--drop-target"_s) + 1).split(u',');
            if (args.contains(u"--drop-target"_s) && dropAt.size() == 2 && !dropLog.isEmpty()) {
                const QPoint from = cardOnScreen(1).center();
                const QPoint to(dropAt[0].toInt(), dropAt[1].toInt());
                move(from);
                pump(250);
                if (::GetAncestor(::WindowFromPoint(POINT {from.x(), from.y()}), GA_ROOT) == handle) {
                    // From a thread of its own: the drag is a loop of Windows' inside ours until the button is let go.
                    std::atomic<bool> done {false};
                    std::atomic<bool> heldAtLine {false};
                    std::thread([&, from, to] {
                        press(MOUSEEVENTF_LEFTDOWN);
                        ::Sleep(120);
                        for (int i = 1; i <= 20; ++i) {
                            ::SetCursorPos(from.x() + (to.x() - from.x()) * i / 20, from.y() + (to.y() - from.y()) * i / 20);
                            press(MOUSEEVENTF_MOVE); // a move of nothing: the drag hears the place change
                            ::Sleep(30);
                            if (i == 10)
                                heldAtLine = host.revealed();
                        }
                        ::Sleep(400);
                        press(MOUSEEVENTF_LEFTUP);
                        done = true;
                    }).detach();
                    waitFor([&] { return done.load(); }, 6000);
                    if (!done)
                        press(MOUSEEVENTF_LEFTUP);
                    const bool dropped = waitFor([&] {
                        QFile log(dropLog);
                        return log.open(QIODevice::ReadOnly) && log.readAll().contains(".png");
                    }, 3000);
                    QFile log(dropLog);
                    const QString got = log.open(QIODevice::ReadOnly) ? QString::fromUtf8(log.readAll()).trimmed() : QString();
                    check(dropped && QFileInfo(got).fileName().startsWith(u"WinShun_"_s) && QFileInfo(got).isFile(),
                        u"dragged into another program, it is given the picture's file (%1)"_s.arg(QFileInfo(got).fileName()));
                    check(heldAtLine.load(), u"the line stays down while a card is dragged"_s);
                    check(host.count() == sizes.size(), u"and the picture is still on the line"_s);
                    check(!(::GetAsyncKeyState(VK_LBUTTON) & 0x8000), u"the mouse button is up again"_s);
                } else {
                    check(false, u"the card to drag is under the pointer"_s);
                }
            }

            move(QPoint(screen.x() + screen.width() / 2, screen.y() + screen.height() * 2 / 3));
            QElapsedTimer away;
            away.start();
            const bool left = waitFor([&] { return !host.revealed(); }, 2000);
            check(left, u"the pointer gone, it goes back up (%1 ms)"_s.arg(away.elapsed()));
            pump(400);
            // Down again by the edge, and a double click as it comes: into the editing window (counted), the line put away.
            move(edge);
            if (waitFor([&] { return host.revealed(); }, 1500)) {
                pump(500);
                move(third.center());
                pump(250);
                if (::GetAncestor(::WindowFromPoint(onCard), GA_ROOT) == handle) {
                    doubleClick();
                    check(waitFor([&] { return edits == 1; }, 2000) && pins == 1, u"a double click edits unless chosen otherwise"_s);
                    check(waitFor([&] { return !host.revealed(); }, 1000), u"and the line gets out of the editing window's way"_s);
                }
            }
            pump(400);
            // The last card taken down by its 取下, and the next where the pointer
            // still is: the line stays, with a card under the pointer or without
            // (the one that came is narrower), for one after another.
            move(QPoint(screen.x() + screen.width() / 2, screen.y() + screen.height() / 2));
            pump(300);
            move(edge);
            if (waitFor([&] { return host.revealed(); }, 1500)) {
                pump(500);
                const int hanging = host.count();
                const line::Fit fit = line::fit(host.window().style());
                const int above = int(std::lround((fit.below + fit.clipAbove) * scale)); // cardRects() has the clip too
                QPoint onClose;
                for (int taken = 1; taken <= 2; ++taken) {
                    // The 取下 of the card at the right end, then of the one that came to its place.
                    const std::vector<QRect> cards = host.window().cardRects();
                    const auto under = taken == 1 ? cards.end() - 1
                                                  : std::ranges::find_if(cards, [&](const QRect& card) { return card.contains(onClose); });
                    check(under != cards.end(), u"a card is under the pointer for 取下 %1"_s.arg(taken));
                    if (under == cards.end())
                        break;
                    onClose = QPoint(under->right() - int(std::lround(14 * scale)), under->top() + above + int(std::lround(14 * scale)));
                    move(onClose);
                    pump(250);
                    press(MOUSEEVENTF_LEFTDOWN);
                    press(MOUSEEVENTF_LEFTUP);
                    check(waitFor([&] { return host.count() == hanging - taken; }, 2000), u"取下 takes card %1 from the right down"_s.arg(taken));
                    pump(700); // well past the moment a pointer that is away is given
                    check(host.revealed(), u"and the line stays down, the pointer where it was"_s);
                    if (taken == 1) {
                        const std::vector<QRect> others = host.window().cardRects();
                        check(std::ranges::any_of(others, [&](const QRect& card) { return card.contains(onClose); }),
                            u"the next card has come under the pointer"_s);
                    }
                }
                move(QPoint(screen.x() + screen.width() / 2, screen.y() + screen.height() * 2 / 3));
                check(waitFor([&] { return !host.revealed(); }, 2000), u"and goes up once the pointer has left"_s);
            } else {
                check(false, u"down by the edge, for taking cards down"_s);
            }
            pump(400);
            // Resting at the end of the band, aside of the one that hangs now: down,
            // and down it stays. It went up after a moment and came down again
            // for as long as the pointer rested there (GitHub #620).
            {
                host.setOptions(true, true, false, 1); // one picture: a tenth of the band
                pump(300);
                const POINT over {screen.x() + screen.width() / 2, screen.y() - 1};
                const QRect band = line::restBand(screen, scale, ::MonitorFromPoint(over, MONITOR_DEFAULTTONULL) != nullptr);
                const QPoint aside(band.left() + int(std::lround(4 * scale)), screen.y());
                move(aside);
                if (waitFor([&] { return host.revealed(); }, 1500)) {
                    const bool reached = line::reachZone(host.window().cardRects(), screen, scale).contains(aside);
                    int wentUp = 0;
                    QElapsedTimer resting;
                    resting.start();
                    for (bool down = true; resting.elapsed() < 1600;) {
                        pump(20);
                        if (std::exchange(down, host.revealed()) && !down)
                            ++wentUp;
                    }
                    check(!reached, u"the end of the band is aside of the one picture that hangs"_s);
                    check(wentUp == 0 && host.revealed(), u"resting there it stays down: went up %1 times"_s.arg(wentUp));
                    move(QPoint(aside.x(), screen.y() + screen.height() * 2 / 3));
                    check(waitFor([&] { return !host.revealed(); }, 2000), u"and goes up once the pointer has left from there"_s);
                } else {
                    check(false, u"resting at the end of the band brings it down"_s);
                }
                host.setOptions(true, true, false, 12);
            }
            pump(400);
            ::SetCursorPos(start.x, start.y);
        }

        // ---- a new picture: down for a moment ----
        host.setOptions(true, byPointer, true, 12);
        const QImage extra = sample(QSize(1200, 800), 6);
        const int before = host.count(); // --pointer has taken two down by now
        host.hang(extra, {});
        QElapsedTimer hung;
        hung.start();
        frames.clear();
        const bool shown = waitFor([&] { return host.revealed(); }, 3000);
        check(shown, u"a new picture brings it down (%1 ms after)"_s.arg(hung.elapsed()));
        pump(960); // it has swung out; nothing else done meanwhile, the frames are its own
        {
            const Frames::Run swing = frames.run();
            measured(u"a new picture dropping and swinging: %1 frames, %2 ms between on average, longest %3 ms"_s.arg(swing.frames)
                    .arg(swing.mean, 0, 'f', 1).arg(swing.longest, 0, 'f', 1));
            check(swing.frames >= int(700 / beat * 0.8) && swing.longest <= beat * 2.6, u"it swings without a missed beat"_s);
        }
        // One more, for its picture in mid-swing: the slanted edges.
        host.hang(sample(QSize(900, 700), 7), {});
        waitFor([&] { return host.count() == before + 2; }, 3000);
        pump(230);
        const QImage swinging = screenPixels(window);
        swinging.save(out.filePath(u"line-arrive.png"_s));
        hung.restart();
        POINT where {};
        ::GetCursorPos(&where);
        if (!QRect(window.x(), window.y(), window.width(), window.height() + 40).contains(QPoint(where.x, where.y))) {
            const bool back = waitFor([&] { return !host.revealed(); }, 4500);
            // About two seconds from when it was hung, a quarter of one of them gone already
            // before the clock here was started, then the moment a pointer that is away is given.
            check(back && hung.elapsed() > 1500, u"and it goes back by itself (%1 ms)"_s.arg(hung.elapsed()));
        } else
            note(u"the pointer is at the line: it stays, not waited for"_s);
        pump(400);
        // ---- its graphics let go of, 20 s after it went up ----
        if (waitFor([&] { return !::IsWindowVisible(handle); }, 4000)) {
            const double hidden = commitMb();
            pump(21500);
            measured(u"up again: commit %1 MB; 20 s later: %2 MB (%3 more than before it first came down)"_s
                    .arg(hidden, 0, 'f', 1).arg(commitMb(), 0, 'f', 1).arg(commitMb() - commitBefore, 0, 'f', 1));
            const double rested = commitMb();
            check(rested - commitBefore < 24, u"little of it stays in memory once it is up (the pictures written and read here, not the window)"_s);
            // Once more: what each later use takes, and whether all of that comes back.
            host.toggle();
            pump(1500);
            const double again = commitMb();
            host.toggle();
            waitFor([&] { return !::IsWindowVisible(handle); }, 4000);
            pump(21500);
            measured(u"down a second time: commit %1 MB (%2 more than at rest); 20 s after going up: %3 MB (%4 from the rest before)"_s
                    .arg(again, 0, 'f', 1).arg(again - rested, 0, 'f', 1).arg(commitMb(), 0, 'f', 1).arg(commitMb() - rested, 0, 'f', 1));
            check(commitMb() - rested < 8, u"what a use takes is given back"_s);
        }
        // ---- hung on request (Explorer's 挂到晾衣绳): shown even with LinePeek off ----
        host.hideNow();
        host.setOptions(true, false, false, 12);
        const int hangingBefore = host.count();
        host.hang(sample(QSize(640, 480), 8), {}, true);
        check(waitFor([&] { return host.revealed() && host.count() == hangingBefore + 1; }, 3000),
            u"a picture hung on request brings the line down with LinePeek off"_s);
        host.hideNow();
    }
    QFile report(out.filePath(u"performance.txt"_s));
    if (report.open(QIODevice::WriteOnly))
        report.write(performance.join(u'\n').toUtf8() + '\n');
    emptyData();
    check(!QFileInfo::exists(data), u"its folder is empty and gone"_s);
    note(u"line checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return ok ? 0 : 4;
}

} // namespace ws::captureplugin::preview
