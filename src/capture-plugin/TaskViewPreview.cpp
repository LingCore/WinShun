// --preview-capture-tools <folder> --task-view (on the screen for a few
// seconds: it opens Task View twice with Win+Tab). The capture's hotkey
// pressed over Task View, with Ctrl held as Ctrl+1 holds it. Task View is
// in a band of the Z order over every desktop program's window, topmost or
// not: the overlays came up under it, out of sight, and the keys stayed
// with it until the user pressed Esc. Now Task View must be in the picture,
// closed, and the overlay in front with the keys; and closed only once Ctrl
// was up (Ctrl+Esc opens the Start menu). Then the same for a window of ours
// brought to the front over Task View (win::bringToFront: the launcher, the
// clipboard, the OCR window). Measured on Windows 11: Esc 10 ms after Ctrl
// is up, Task View draws its closing itself (the windows back into place,
// none of ours among them) and hides some 390 ms later; the overlay, drawn
// under it since 50 ms, is in front some 550 ms after the hotkey.
#include "CapturePreview.h"
#include "Capture.h"
#include "CaptureSession.h"
#include "platform/Foreground.h"
#include "platform/WindowEffects.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScreen>
#include <QTimer>

#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <thread>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::captureplugin::preview {
namespace {

void sendKeys(std::initializer_list<std::pair<WORD, bool>> keys) // virtual key, down
{
    std::vector<INPUT> inputs;
    for (const auto& [vk, down] : keys) {
        INPUT input {};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = vk;
        input.ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (vk == VK_LWIN ? KEYEVENTF_EXTENDEDKEY : 0);
        inputs.push_back(input);
    }
    ::SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

QString classOf(HWND window)
{
    wchar_t name[256] {};
    if (window)
        ::GetClassNameW(window, name, static_cast<int>(std::size(name)));
    return QString::fromWCharArray(name);
}

QString describe(HWND window)
{
    return window ? u"%1 (%2)"_s.arg(classOf(window), foreground::programOf(window)) : u"no window"_s;
}

// Task View in front, told by its class here (Windows 11's; Windows 10's
// two), not by win::isShellView, which is what is checked.
HWND taskViewInFront()
{
    const HWND front = ::GetForegroundWindow();
    const QString name = classOf(front);
    const bool view = name == u"XamlExplorerHostIslandWindow" || name == u"MultitaskingViewFrame"
        || name == u"Windows.UI.Core.CoreWindow";
    return view && foreground::programOf(front).compare(u"explorer.exe", Qt::CaseInsensitive) == 0 ? front : nullptr;
}

bool startMenuInFront()
{
    return foreground::isSearchHost(foreground::programOf(::GetForegroundWindow()));
}

// The screen's pixels there (physical, virtual desktop), as GDI has them.
QImage screenPixels(const QRect& rect)
{
    QImage image(rect.size(), QImage::Format_RGB32);
    const HDC screen = ::GetDC(nullptr);
    const HDC memory = ::CreateCompatibleDC(screen);
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = rect.width();
    info.bmiHeader.biHeight = -rect.height();
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    const HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap && bits) {
        const HGDIOBJ old = ::SelectObject(memory, bitmap);
        ::BitBlt(memory, 0, 0, rect.width(), rect.height(), screen, rect.x(), rect.y(), SRCCOPY);
        ::SelectObject(memory, old);
        for (int y = 0; y < rect.height(); ++y)
            std::memcpy(image.scanLine(y), static_cast<const uchar*>(bits) + std::size_t(y) * rect.width() * 4,
                std::size_t(rect.width()) * 4);
    }
    if (bitmap)
        ::DeleteObject(bitmap);
    ::DeleteDC(memory);
    ::ReleaseDC(nullptr, screen);
    return image;
}

// The share of pixels that differ by more than a little in a channel.
double differing(const QImage& a, const QImage& b)
{
    if (a.size() != b.size() || a.isNull())
        return 1;
    const QImage x = a.convertToFormat(QImage::Format_RGB32);
    const QImage y = b.convertToFormat(QImage::Format_RGB32);
    qint64 off = 0;
    for (int row = 0; row < x.height(); ++row) {
        const auto* p = reinterpret_cast<const QRgb*>(x.constScanLine(row));
        const auto* q = reinterpret_cast<const QRgb*>(y.constScanLine(row));
        for (int col = 0; col < x.width(); ++col) {
            const int d = std::max({std::abs(qRed(p[col]) - qRed(q[col])), std::abs(qGreen(p[col]) - qGreen(q[col])),
                std::abs(qBlue(p[col]) - qBlue(q[col]))});
            off += d > 24;
        }
    }
    return static_cast<double>(off) / (static_cast<double>(x.width()) * x.height());
}

struct OverlayFacts {
    std::vector<HWND> windows;
    capture::CaptureSession* session = nullptr;
    capture::CaptureScreen* under = nullptr; // the one with the region checked
};

OverlayFacts overlays(const QRect& region)
{
    OverlayFacts facts;
    for (QWindow* window : QGuiApplication::topLevelWindows()) {
        auto* quick = qobject_cast<QQuickWindow*>(window);
        auto* model = quick ? quick->property("screenModel").value<capture::CaptureScreen*>() : nullptr;
        if (!model || !quick->isVisible())
            continue;
        facts.windows.push_back(reinterpret_cast<HWND>(quick->winId()));
        facts.session = quick->property("session").value<capture::CaptureSession*>();
        if (model->rect().contains(region))
            facts.under = model;
    }
    return facts;
}

} // namespace

int runTaskView(const QStringList& args)
{
    using namespace capture;
    // --frames: the screen every 60 ms from the hotkey on (frame-<ms>.jpg,
    // a quarter of its size), to see what the user sees as Task View goes.
    // They show the user's windows: never into the repository.
    const bool frames = args.contains(u"--frames"_s);
    const qsizetype at = args.indexOf(u"--preview-capture-tools"_s);
    const QDir out(at >= 0 && at + 1 < args.size() ? args[at + 1] : QString());
    const auto pump = [](int ms) {
        QElapsedTimer clock;
        clock.start();
        do
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        while (clock.elapsed() < ms);
    };
    const auto waitFor = [&](const std::function<bool()>& ready, int ms) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < ms)
            pump(5);
        return ready();
    };
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        note(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    // Whatever happens, nothing of the test's is left: no Ctrl held, no Task View open.
    bool ctrlDown = false;
    const auto ctrlUp = [&ctrlDown] {
        if (std::exchange(ctrlDown, false))
            sendKeys({{VK_CONTROL, false}});
    };
    // A Task View a failed part left open is closed (Esc only into it) before the next.
    const auto closeLeftOver = [&] {
        if (!taskViewInFront())
            return;
        sendKeys({{VK_ESCAPE, true}, {VK_ESCAPE, false}});
        waitFor([] { return !taskViewInFront(); }, 1500);
        pump(300);
    };
    const auto cleanUp = qScopeGuard([&] {
        ctrlUp();
        closeLeftOver();
    });
    const HWND before = ::GetForegroundWindow();
    note(u"in front before: %1"_s.arg(describe(before)));
    const auto openTaskView = [&](const QString& label) -> HWND {
        closeLeftOver();
        sendKeys({{VK_LWIN, true}, {VK_TAB, true}, {VK_TAB, false}, {VK_LWIN, false}});
        HWND view = nullptr;
        waitFor([&] { return (view = taskViewInFront()) != nullptr; }, 3000);
        check(view != nullptr, u"%1: Task View opened (%2)"_s.arg(label, describe(::GetForegroundWindow())));
        pump(700); // its opening animation
        return view;
    };

    QQmlApplicationEngine engine;
    Capture::Callbacks callbacks;
    callbacks.copy = [](const QImage&, const QByteArray&, const QString&, const Capture::Callbacks::Read&) {};
    bool released = false;
    bool shown = false;
    callbacks.graphicsReleased = [&released] { released = true; };
    callbacks.shown = [&shown] { shown = true; };
    Capture capture(&engine, std::move(callbacks));
    capture.prewarm(std::chrono::milliseconds(0));
    check(waitFor([&] { return released; }, 8000), u"prewarmed"_s);

    // 1. The capture's hotkey over Task View, Ctrl held for 150 ms as a finger holds it.
    const HWND view = openTaskView(u"capture"_s);
    if (!view)
        return 4;
    RECT viewRect {};
    ::GetWindowRect(view, &viewRect);
    const QRect viewArea(viewRect.left, viewRect.top, viewRect.right - viewRect.left, viewRect.bottom - viewRect.top);
    const QRect region(viewArea.center() - QPoint(160, 120), QSize(320, 240));
    const QImage atHotkey = screenPixels(region);
    sendKeys({{VK_CONTROL, true}});
    ctrlDown = true;
    QElapsedTimer clock;
    clock.start();
    qint64 ctrlUpMs = -1;
    QTimer::singleShot(150, &engine, [&] {
        ctrlUp();
        ctrlUpMs = clock.elapsed();
    });
    shown = false;
    capture.trigger();
    qint64 viewGoneMs = -1;
    bool startMenu = false;
    qint64 nextFrame = 0;
    const auto frame = [&] {
        if (!frames || clock.elapsed() < nextFrame)
            return;
        nextFrame = clock.elapsed() + 60;
        screenPixels(viewArea)
            .scaled(viewArea.size() / 4, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .save(out.filePath(u"frame-%1.jpg"_s.arg(clock.elapsed(), 4, 10, QChar(u'0'))), "JPG", 80);
    };
    const bool front = waitFor([&] {
        frame();
        if (viewGoneMs < 0 && ::GetForegroundWindow() != view)
            viewGoneMs = clock.elapsed();
        startMenu = startMenu || startMenuInFront();
        const OverlayFacts facts = overlays(region);
        return shown && std::ranges::find(facts.windows, ::GetForegroundWindow()) != facts.windows.end();
    }, 3000);
    if (frames)
        waitFor([&] { frame(); return false; }, 400); // and a little after
    check(front, u"capture: the overlay in front over Task View (%1 ms after the hotkey; in front: %2)"_s.arg(clock.elapsed()).arg(describe(::GetForegroundWindow())));
    check(!startMenu, u"capture: no Start menu on the way (Ctrl+Esc)"_s);
    check(viewGoneMs >= 0 && ctrlUpMs >= 0 && viewGoneMs >= ctrlUpMs,
        u"capture: Task View closed only once Ctrl was up (closed at %1 ms, Ctrl up at %2 ms)"_s.arg(viewGoneMs).arg(ctrlUpMs));
    const OverlayFacts facts = overlays(region);
    if (facts.under) {
        const QImage picture = facts.under->image().copy(region.translated(-facts.under->rect().topLeft()));
        const double off = differing(picture, atHotkey);
        check(off < 0.05, u"capture: Task View is in the picture (%1% of the pixels differ)"_s.arg(off * 100, 0, 'f', 1));
    } else {
        check(false, u"capture: an overlay over the middle of Task View"_s);
    }
    if (!facts.session) {
        check(false, u"capture: its session"_s);
        return 4;
    }
    facts.session->act(static_cast<int>(CaptureSession::Action::Cancel));
    check(waitFor([&] { return !capture.busy(); }, 3000), u"capture: closed with Cancel"_s);
    check(waitFor([&] { return ::GetForegroundWindow() == before; }, 1500),
        u"capture: the window from before Win+Tab in front again (%1)"_s.arg(describe(::GetForegroundWindow())));
    pump(300);

    // 2. A window of ours brought to the front over Task View, Ctrl held for 200 ms.
    if (!openTaskView(u"window"_s))
        return 4;
    QQuickWindow window;
    window.setFlags(Qt::Window | Qt::FramelessWindowHint);
    window.setColor(QColor(0x40, 0x60, 0x80));
    window.setGeometry(viewArea.center().x() / 2, viewArea.center().y() / 2, 320, 200);
    window.setProperty("_q_showWithoutActivating", true);
    window.show();
    pump(150);
    sendKeys({{VK_CONTROL, true}});
    ctrlDown = true;
    std::thread releaser([] {
        ::Sleep(200);
        sendKeys({{VK_CONTROL, false}});
    });
    clock.restart();
    const win::Front result = win::bringToFront(&window);
    const qint64 frontMs = clock.elapsed();
    releaser.join();
    ctrlDown = false;
    const HWND ours = reinterpret_cast<HWND>(window.winId());
    check(result != win::Front::Refused && ::GetForegroundWindow() == ours,
        u"window: in front over Task View (bringToFront, %1 ms; in front: %2)"_s.arg(frontMs).arg(describe(::GetForegroundWindow())));
    check(frontMs >= 180, u"window: Task View closed only once Ctrl was up (%1 ms)"_s.arg(frontMs));
    window.hide();
    check(waitFor([&] { return ::GetForegroundWindow() == before; }, 1500),
        u"window: the window from before Win+Tab in front again (%1)"_s.arg(describe(::GetForegroundWindow())));
    return ok ? 0 : 4;
}

// --preview-capture-tools <folder> --start-search (on the screen for a few
// seconds: it opens the Start menu twice and types three letters into it).
// With words in Start's search box Esc only clears them, and the search
// keeps the foreground: after the one Esc sent before, the capture's
// overlays came up without the keys, and a window of ours stayed behind.
// Now Esc is pressed again (foreground::flyoutStep), and both are in front.
int runStartSearch(const QStringList&)
{
    using namespace capture;
    const auto pump = [](int ms) {
        QElapsedTimer clock;
        clock.start();
        do
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        while (clock.elapsed() < ms);
    };
    const auto waitFor = [&](const std::function<bool()>& ready, int ms) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < ms)
            pump(5);
        return ready();
    };
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        note(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto flyoutInFront = [] { return win::isShellFlyout(::GetForegroundWindow()); };
    // Whatever happens, no Start menu of the test's is left open (Esc only into it).
    const auto closeLeftOver = [&] {
        for (int press = 0; press < 3 && flyoutInFront(); ++press) {
            sendKeys({{VK_ESCAPE, true}, {VK_ESCAPE, false}});
            pump(400);
        }
    };
    const auto cleanUp = qScopeGuard(closeLeftOver);
    const HWND before = ::GetForegroundWindow();
    note(u"in front before: %1"_s.arg(describe(before)));
    // Start with words typed; the letters only once it is in front, never into the user's window.
    const auto openStartWithWords = [&](const QString& label) {
        closeLeftOver();
        ::PostMessageW(::GetShellWindow(), WM_SYSCOMMAND, SC_TASKLIST, 0); // no Windows key synthesized
        if (!waitFor(flyoutInFront, 3000)) {
            check(false, u"%1: the Start menu opened (%2)"_s.arg(label, describe(::GetForegroundWindow())));
            return false;
        }
        pump(700);
        for (const WORD key : {WORD('Z'), WORD('Q'), WORD('X')}) {
            if (!flyoutInFront())
                break;
            sendKeys({{key, true}, {key, false}});
            pump(120);
        }
        pump(1000); // the search takes over
        check(flyoutInFront(), u"%1: Start in front with words typed (%2)"_s.arg(label, describe(::GetForegroundWindow())));
        return flyoutInFront();
    };

    QQmlApplicationEngine engine;
    Capture::Callbacks callbacks;
    callbacks.copy = [](const QImage&, const QByteArray&, const QString&, const Capture::Callbacks::Read&) {};
    bool released = false;
    bool shown = false;
    callbacks.graphicsReleased = [&released] { released = true; };
    callbacks.shown = [&shown] { shown = true; };
    Capture capture(&engine, std::move(callbacks));
    capture.prewarm(std::chrono::milliseconds(0));
    check(waitFor([&] { return released; }, 8000), u"prewarmed"_s);

    // 1. The capture's hotkey.
    if (!openStartWithWords(u"capture"_s))
        return 4;
    const QRect anywhere(QGuiApplication::primaryScreen()->geometry().center(), QSize(1, 1));
    QElapsedTimer clock;
    clock.start();
    shown = false;
    capture.trigger();
    const bool front = waitFor([&] {
        const OverlayFacts facts = overlays(anywhere);
        return shown && std::ranges::find(facts.windows, ::GetForegroundWindow()) != facts.windows.end();
    }, 3000);
    check(front, u"capture: the overlay in front over Start with words typed (%1 ms after the hotkey; in front: %2)"_s
                     .arg(clock.elapsed()).arg(describe(::GetForegroundWindow())));
    const OverlayFacts facts = overlays(anywhere);
    if (!facts.session) {
        check(false, u"capture: its session"_s);
        return 4;
    }
    facts.session->act(static_cast<int>(CaptureSession::Action::Cancel));
    check(waitFor([&] { return !capture.busy(); }, 3000), u"capture: closed with Cancel"_s);
    pump(300);
    check(!flyoutInFront(), u"capture: Start is closed after it (%1)"_s.arg(describe(::GetForegroundWindow())));

    // 2. A window of ours brought to the front (win::bringToFront: the launcher).
    if (!openStartWithWords(u"window"_s))
        return 4;
    QQuickWindow window;
    window.setFlags(Qt::Window | Qt::FramelessWindowHint);
    window.setColor(QColor(0x40, 0x60, 0x80));
    window.setGeometry(200, 200, 320, 200);
    window.setProperty("_q_showWithoutActivating", true);
    window.show();
    pump(150);
    clock.restart();
    const win::Front result = win::bringToFront(&window);
    const qint64 frontMs = clock.elapsed();
    check(result != win::Front::Refused && ::GetForegroundWindow() == reinterpret_cast<HWND>(window.winId()),
        u"window: in front over Start with words typed (bringToFront, %1 ms; in front: %2)"_s
            .arg(frontMs).arg(describe(::GetForegroundWindow())));
    window.hide();
    pump(300);
    check(!flyoutInFront(), u"window: Start is closed after it (%1)"_s.arg(describe(::GetForegroundWindow())));
    return ok ? 0 : 4;
}

} // namespace ws::captureplugin::preview
