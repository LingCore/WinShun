// --preview-capture-tools <folder> --line --renderer d3d11: 晾衣绳
// on the real screen, with made-up pictures in a folder of its own
// (<folder>\line-data) and nothing of the user's read or written. The real
// LineHost and LineWindow: pictures are hung, the line is brought down
// as the tray menu does, and the screen is read back: the window is a whole
// number of logical px, never takes the front, lets the mouse through, and
// every card's picture is on the screen pixel for pixel (line-down.png). A
// new picture brings it down for a moment (line-arrive.png).
// Measured every time (performance.txt): the CPU while the line is up and
// only the pointer is watched, the frames while it slides down and while a
// new picture swings (their number, mean and longest interval), the frames
// and CPU while it hangs still, and the memory before, with the line down,
// and after its graphics are let go of.
#include "CapturePreview.h"
#include "Capture.h"
#include "Clothesline.h"
#include "LayeredPicture.h"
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

// --line --edge: how the edge brings it down, over a made-up browser along the
// top of the screen (some 15 s, the mouse goes through all of it). The mouse
// is played; --real-mouse moves the real one instead, and puts it back.
static int runLineEdge(const QStringList& args)
{
    const QDir out(args.value(args.indexOf(u"--preview-capture-tools"_s) + 1));
    const QString data = out.filePath(u"line-edge-data"_s);
    const bool real = args.contains(u"--real-mouse"_s);
    const bool dark = args.contains(u"--dark"_s);
    const auto pump = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
        loop.exec();
    };
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        note(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    MONITORINFO info {};
    info.cbSize = sizeof info;
    const HMONITOR monitor = ::MonitorFromPoint(POINT {0, 0}, MONITOR_DEFAULTTOPRIMARY);
    ::GetMonitorInfoW(monitor, &info);
    UINT dpi = 96;
    UINT dpiY = 96;
    ::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &dpiY);
    const double scale = dpi / 96.0;
    const QRect screen(info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
        info.rcMonitor.bottom - info.rcMonitor.top);

    // The browser: a row of tabs, the window's buttons in the corner, the address below.
    QImage browser(screen.width(), int(std::lround(330 * scale)), QImage::Format_ARGB32_Premultiplied);
    {
        browser.fill(dark ? QColor(32, 32, 32) : Qt::white);
        QPainter painter(&browser);
        painter.scale(scale, scale);
        painter.setRenderHint(QPainter::Antialiasing);
        const double width = screen.width() / scale;
        const QColor words = dark ? QColor(230, 230, 230) : QColor(40, 40, 40);
        painter.fillRect(QRectF(0, 0, width, 41), dark ? QColor(20, 20, 20) : QColor(222, 226, 232));
        painter.fillRect(QRectF(0, 41, width, 40), dark ? QColor(45, 45, 45) : QColor(247, 247, 247));
        QFont font = QGuiApplication::font();
        font.setPixelSize(13);
        painter.setFont(font);
        const QStringList tabs {u"天气预报"_s, u"今日新闻"_s, u"地图"_s, u"食谱大全"_s, u"在线文档"_s};
        for (int i = 0; i < tabs.size(); ++i) {
            const QRectF tab(8 + i * 190, 6, 184, 35);
            painter.setPen(Qt::NoPen);
            painter.setBrush(i == 0 ? (dark ? QColor(45, 45, 45) : QColor(247, 247, 247)) : QColor(128, 128, 128, 40));
            painter.drawRoundedRect(tab, 8, 8);
            painter.setPen(words);
            painter.drawText(tab.adjusted(14, 0, -8, 0), Qt::AlignVCenter, tabs[i]);
        }
        painter.drawText(QRectF(80, 41, 600, 40), Qt::AlignVCenter, u"https://example.com/weather"_s);
        painter.setPen(QPen(words, 1));
        const double x = width - 23;
        painter.drawLine(QPointF(x - 5, 15), QPointF(x + 5, 25));
        painter.drawLine(QPointF(x + 5, 15), QPointF(x - 5, 25));
        painter.drawRect(QRectF(x - 51, 15, 10, 10));
        painter.drawLine(QPointF(x - 97, 20), QPointF(x - 87, 20));
    }
    LayeredPicture backdrop;
    check(backdrop.show(browser, screen.topLeft(), 255), u"the made-up browser"_s);
    const auto shoot = [&](const QString& name, int fromX, int width) {
        const QRect part(std::clamp(fromX, screen.left(), screen.right() + 1 - width), screen.top(), width, browser.height());
        check(screenPixels(part).save(out.filePath(name)), name);
    };

    POINT start {};
    ::GetCursorPos(&start);
    LineHost::Mouse mouse {screen.center(), false};
    {
        LineHost::Callbacks callbacks;
        callbacks.look = [dark] {
            LineWindow::Look look;
            look.card = dark ? QColor(0x2C, 0x2C, 0x2C) : QColor(0xF9, 0xF9, 0xF9);
            look.edge = dark ? QColor(0x6A, 0x6A, 0x6A) : QColor(0xB4, 0xB4, 0xB4);
            look.text = dark ? QColor(Qt::white) : QColor(0x1A, 0x1A, 0x1A);
            look.subtext = QColor(0x8A, 0x8A, 0x8A);
            look.accent = QColor(0x0F, 0x6C, 0xBD);
            look.danger = QColor(0xC4, 0x2B, 0x1C);
            look.success = QColor(0x0F, 0x7B, 0x0F);
            look.font = QGuiApplication::font().family();
            return look;
        };
        LineHost host(data, std::move(callbacks));
        if (!real)
            host.playMouse([&mouse] { return mouse; });
        host.setStyle(line::Style::Glass);
        host.setOptions(true, true, false, 12);
        const auto go = [&](QPoint to, int ms) {
            const QPoint from = mouse.at;
            const int steps = std::max(1, ms / 15);
            for (int i = 1; i <= steps; ++i) {
                mouse.at = from + (to - from) * i / steps;
                if (real) { // input, as a hand's: SetCursorPos leaves Windows thinking nobody is there
                    const int width = ::GetSystemMetrics(SM_CXVIRTUALSCREEN);
                    const int height = ::GetSystemMetrics(SM_CYVIRTUALSCREEN);
                    INPUT input {.type = INPUT_MOUSE};
                    input.mi.dx = LONG(std::ceil((mouse.at.x() - ::GetSystemMetrics(SM_XVIRTUALSCREEN)) * 65536.0 / width));
                    input.mi.dy = LONG(std::ceil((mouse.at.y() - ::GetSystemMetrics(SM_YVIRTUALSCREEN)) * 65536.0 / height));
                    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
                    ::SendInput(1, &input, sizeof input);
                }                pump(15);
            }
        };
        const QPoint away = screen.center();
        go(away, 30);
        for (int i = 0; i < 3; ++i) {
            host.hang(sample(QSize(1200, 800), i + 1), {});
            for (int wait = 0; host.count() <= i && wait < 200; ++wait)
                pump(10);
        }
        const int down = screen.top() + int(std::lround((line::kHangerTop + line::kHangerSize / 2.0) * scale));
        const auto span = [&] {
            QRect all;
            for (const QRect& card : host.window().cardRects())
                all = all.united(card);
            return all;
        };

        // To the corner, as to close a window: clicked soon after.
        go(screen.topRight(), 120);
        pump(180);
        if (!real) { // a real click would go to what is under it
            mouse.button = true;
            pump(100);
            mouse.button = false;
            pump(900);
            check(!host.hangerShown() && !host.revealed(), u"the close button clicked: nothing comes"_s);
        }
        go(away, 120);
        pump(300);

        // From each side: the hanger, then the line where the pointer is.
        const struct {
            const char* name;
            QPoint at;
        } sides[] {{"right", screen.topRight()}, {"left", screen.topLeft()}, {"tab", QPoint(screen.left() + screen.width() / 5, screen.top())}};
        for (const auto& side : sides) {
            const QString name = QString::fromLatin1(side.name);
            go(side.at, 120);
            pump(700);
            check(host.hangerShown() && !host.revealed(), name + u": the hanger, not the line"_s);
            const int width = int(std::lround(640 * scale));
            shoot(u"edge-%1-hanger.png"_s.arg(name), side.at.x() - width / 2, width);
            QElapsedTimer clock;
            clock.start();
            go(QPoint(side.at.x(), down), 120);
            while (!host.revealed() && clock.elapsed() < 1000)
                pump(5);
            check(host.revealed(), name + u": down to it, and the line comes (%1 ms from the edge)"_s.arg(clock.elapsed()));
            pump(1200);
            const QRect row = span();
            check(host.revealed(), name + u": it stays down with the pointer there"_s);
            check(std::abs(row.center().x() - side.at.x()) < screen.width() / 4, name + u": the row hangs by the pointer"_s);
            shoot(u"edge-%1-line.png"_s.arg(name), side.at.x() - width / 2, width);
            go(away, 150);
            pump(500);
            check(!host.revealed() && !host.hangerShown(), name + u": gone with the pointer"_s);
        }

        // On a tab for its tip: the hanger gives up, and does not come again there.
        go(sides[2].at, 120);
        pump(3600);
        check(!host.hangerShown() && !host.revealed(), u"left alone, the hanger goes"_s);
        go(sides[2].at + QPoint(60, 0), 60);
        pump(700);
        check(!host.hangerShown(), u"and does not come back before the pointer has left the edge"_s);
        go(away, 100);
        // From the tab down to the page, over the hanger.
        go(sides[2].at, 120);
        pump(600);
        const bool shown = host.hangerShown();
        go(QPoint(sides[2].at.x(), screen.top() + int(400 * scale)), 150);
        pump(500);
        check(shown && !host.revealed() && !host.hangerShown(), u"passed over on the way down: no line"_s);

        go(QPoint(away.x() + 40, screen.top()), 120);
        pump(700);
        check(host.revealed() && !host.hangerShown() && std::abs(span().center().x() - away.x()) <= 2 * scale,
            u"at the middle the line comes at once, about the middle"_s);
        go(away, 120);
        pump(500);
        host.setKey(line::Key::Ctrl);
        go(screen.topRight(), 120);
        pump(700);
        check(!host.hangerShown() && !host.revealed(), u"a key to hold and not held: neither"_s);
        host.hideNow();
    }
    if (real)
        ::SetCursorPos(start.x, start.y);
    {
        line::Store store(data);
        store.load();
        store.clear(true);
        QFile::remove(QDir(data).filePath(u"index.json"_s));
        QDir().rmdir(data);
    }
    note(u"edge checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return ok ? 0 : 4;
}

int runLine(const QStringList& args)
{
    if (args.contains(u"--edge"_s))
        return runLineEdge(args);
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
        host.setStyle(line::Style::Glass); // 玻璃丝, as in the plugin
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

        host.setOptions(true, false, false, 12);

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
            host.setOptions(true, false, false, 12);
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

        host.toggle();
        check(!host.revealed(), u"sent back up"_s);
        check(waitFor([&] { return !::IsWindowVisible(handle); }, 1500), u"its window is gone once it has slid up"_s);

        // ---- a new picture: down for a moment ----
        host.setOptions(true, false, true, 12);
        const QImage extra = sample(QSize(1200, 800), 6);
        const int before = host.count();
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
