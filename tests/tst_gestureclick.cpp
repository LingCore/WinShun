// The mouse-gestures plugin's engine (src/gestures-plugin/Engine) with the
// real hook: a right click that drew nothing is held back and sent again
// once the button is let go. Sent again as a hand clicks: the press, and
// its release a moment later. With both at the same instant the desktop and
// the taskbar of Windows 11 26H2 opened no menu (GitHub #588).
//
// The click lands on a window of this test's own, in a process of its own
// (the engine leaves its own process's windows alone); the test's input
// carries a mark the engine reads as a hand's (EngineOptions::handInput).
// Likewise gestures drawn with a hook or a tick in them: done as meant, and
// a window dragged by Alt + the middle button (GitHub #717).
// It moves the pointer, so it is skipped while someone is using the PC.

#include "Engine.h"
#include "QrCode.h" // the reader (src/capture), for the card 生成二维码 shows

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QLibraryInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QTest>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mutex>

#include <windows.h>

#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>

using namespace gestures;
using namespace Qt::StringLiterals;

namespace {

constexpr ULONG_PTR kHand = 0x57535448; // "WSTH"
constexpr DWORD kQuietMs = 3000; // no key or mouse for this long: nobody is at the PC

// The other process: a small window on top that takes no focus and says
// when the right button went down and up over it (the times Windows gave
// the two), then waits to be closed.
LRESULT CALLBACK targetProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_RBUTTONDOWN:
        std::printf("down %ld\n", ::GetMessageTime());
        std::fflush(stdout);
        return 0;
    case WM_RBUTTONUP:
        std::printf("up %ld\n", ::GetMessageTime());
        std::fflush(stdout);
        return 0;
    case WM_LBUTTONDOWN: // where on the screen, for the mouse actions (GitHub #721)
        std::printf("ldown %ld %ld\n", ::GetMessagePos() & 0xFFFF, ::GetMessagePos() >> 16);
        std::fflush(stdout);
        return 0;
    case WM_MOUSEWHEEL:
        std::printf("wheel %d\n", GET_WHEEL_DELTA_WPARAM(wParam));
        std::fflush(stdout);
        return 0;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
        std::printf("%s %ld\n", message == WM_MBUTTONDOWN ? "mdown" : "mup", ::GetMessageTime());
        std::fflush(stdout);
        return 0;
    case WM_DPICHANGED: { // as a program that knows of screens of other scales takes it
        const RECT& to = *reinterpret_cast<const RECT*>(lParam);
        ::SetWindowPos(window, nullptr, to.left, to.top, to.right - to.left, to.bottom - to.top, SWP_NOZORDER | SWP_NOACTIVATE);
        std::printf("dpi %d\n", static_cast<int>(LOWORD(wParam)));
        std::fflush(stdout);
        return 0;
    }
    case WM_TIMER: // never left behind
    case WM_CLOSE:
        ::PostQuitMessage(0);
        return 0;
    default:
        return ::DefWindowProcW(window, message, wParam, lParam);
    }
}

// `framed`: a window with a title and a sizing border, which can be maximized.
int targetWindow(bool framed)
{
    WNDCLASSW c {};
    c.lpfnWndProc = targetProc;
    c.hInstance = ::GetModuleHandleW(nullptr);
    c.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = static_cast<HBRUSH>(::GetStockObject(GRAY_BRUSH));
    c.lpszClassName = L"WinShun.Test.GestureClick";
    ::RegisterClassW(&c);
    RECT work {};
    ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const HWND window = framed
        ? ::CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, L"WinShun gesture test", WS_OVERLAPPEDWINDOW, work.left + 40,
              work.top + 40, 420, 320, nullptr, nullptr, c.hInstance, nullptr)
        : ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, c.lpszClassName, L"", WS_POPUP, work.left + 40,
              work.top + 40, 160, 120, nullptr, nullptr, c.hInstance, nullptr);
    if (!window)
        return 1;
    ::ShowWindow(window, SW_SHOWNOACTIVATE);
    ::SetTimer(window, 1, 20000, nullptr);
    std::printf("ready %llu\n", static_cast<unsigned long long>(reinterpret_cast<quintptr>(window)));
    std::fflush(stdout);
    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
        ::DispatchMessageW(&msg);
    return 0;
}

void rightButton(bool down)
{
    INPUT in {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
    in.mi.dwExtraInfo = kHand;
    ::SendInput(1, &in, sizeof in);
}

void middleButton(bool down)
{
    INPUT in {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
    in.mi.dwExtraInfo = kHand;
    ::SendInput(1, &in, sizeof in);
}

// The test's window in a process of its own, and what it says.
struct Target {
    QProcess process;
    QByteArray said;
    HWND window = nullptr;

    ~Target()
    {
        process.kill();
        process.waitForFinished(3000);
    }

    bool start(const QStringList& arguments = {u"--window"_s})
    {
        process.start(QCoreApplication::applicationFilePath(), arguments);
        const qint64 handle = process.waitForStarted(5000) ? line("ready ", 5000) : -1;
        window = handle > 0 ? reinterpret_cast<HWND>(static_cast<quintptr>(handle)) : nullptr;
        return window != nullptr;
    }

    // The number after the first line that starts with `word`, -1 when none came in `ms`.
    qint64 line(const char* word, int ms)
    {
        QElapsedTimer waited;
        waited.start();
        for (;;) {
            for (const QByteArray& l : said.split('\n')) {
                if (l.startsWith(word))
                    return l.mid(qsizetype(std::strlen(word))).trimmed().toLongLong();
            }
            if (waited.elapsed() >= ms)
                return -1;
            process.waitForReadyRead(20);
            said += process.readAllStandardOutput();
        }
    }
};

DWORD quietFor()
{
    LASTINPUTINFO last {sizeof last};
    return ::GetLastInputInfo(&last) ? ::GetTickCount() - last.dwTime : 0;
}

// The pointer moved as a mouse moves it, a few pixels every few milliseconds.
struct Pointer {
    POINT at {};

    void moveTo(int x, int y)
    {
        const int left = ::GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int top = ::GetSystemMetrics(SM_YVIRTUALSCREEN);
        INPUT in {};
        in.type = INPUT_MOUSE;
        in.mi.dx = static_cast<LONG>(std::lround((x - left) * 65535.0 / (::GetSystemMetrics(SM_CXVIRTUALSCREEN) - 1)));
        in.mi.dy = static_cast<LONG>(std::lround((y - top) * 65535.0 / (::GetSystemMetrics(SM_CYVIRTUALSCREEN) - 1)));
        in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        in.mi.dwExtraInfo = kHand;
        ::SendInput(1, &in, sizeof in);
        at = {x, y};
    }

    void stroke(int dx, int dy)
    {
        const POINT from = at;
        const int steps = std::max(1, std::max(std::abs(dx), std::abs(dy)) / 8);
        for (int i = 1; i <= steps; ++i) {
            moveTo(from.x + dx * i / steps, from.y + dy * i / steps);
            QTest::qWait(4);
        }
    }
};

// The helper run as administrator: brings a window of its own to the front
// and right clicks at (x, y), as a hand there. Its exit code says whether its
// window was still in front as it clicked (0), or the click was not made (1).
int adminHand(int x, int y)
{
    const HWND window = ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"STATIC", L"WinShun gesture test (administrator)",
        WS_POPUP | WS_VISIBLE | WS_BORDER, x + 200, y, 220, 80, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!window)
        return 1;
    const auto pump = [](DWORD ms) {
        const ULONGLONG until = ::GetTickCount64() + ms;
        MSG msg;
        while (::GetTickCount64() < until) {
            while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                ::DispatchMessageW(&msg);
            ::Sleep(5);
        }
    };
    ::keybd_event(0xE8, 0, 0, 0); // a key of no meaning: this process's input last, so it may take the front
    ::keybd_event(0xE8, 0, KEYEVENTF_KEYUP, 0);
    ::SetForegroundWindow(window);
    pump(300);
    if (::GetForegroundWindow() != window)
        return 2;
    Pointer pointer;
    pointer.moveTo(x, y);
    pump(100);
    rightButton(true);
    pump(80);
    rightButton(false);
    pump(500);
    return ::GetForegroundWindow() == window ? 0 : 3;
}

// What a window of this process shows.
QImage pictureOf(HWND window)
{
    RECT box {};
    ::GetClientRect(window, &box);
    QImage image(box.right, box.bottom, QImage::Format_RGB32);
    BITMAPINFO info {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), image.width(), -image.height(), 1, 32, BI_RGB};
    void* bits = nullptr;
    const HDC screen = ::GetDC(nullptr);
    const HDC memory = ::CreateCompatibleDC(screen);
    const HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    const HGDIOBJ old = ::SelectObject(memory, bitmap);
    if (bitmap && ::PrintWindow(window, memory, PW_CLIENTONLY | 2 /* PW_RENDERFULLCONTENT */))
        std::memcpy(image.bits(), bits, static_cast<std::size_t>(image.sizeInBytes()));
    else
        image.fill(Qt::red);
    ::SelectObject(memory, old);
    ::DeleteObject(bitmap);
    ::DeleteDC(memory);
    ::ReleaseDC(nullptr, screen);
    return image;
}

} // namespace

class GestureClickTest : public QObject {
    Q_OBJECT

    // Asked once, before the tests send input of their own (which counts as someone's too).
    bool m_someoneThere = false;

private slots:
    void initTestCase() { m_someoneThere = quietFor() < kQuietMs; }

    void aClickHeldBackIsSentAgainAsAHandClicks()
    {
        if (m_someoneThere)
            QSKIP("someone is using the mouse or the keyboard");

        Target target;
        QVERIFY2(target.start(), "the test's window did not come up");
        const HWND window = target.window;

        QStringList log;
        EngineOptions options;
        options.log = [&](const std::string& words) { log << QString::fromStdString(words); };
        options.handInput = kHand;
        Engine engine(std::move(options));
        Settings settings;
        settings.rules = defaultRules();
        engine.configure(std::move(settings), Look {});
        engine.start();
        const auto stopEngine = qScopeGuard([&] { engine.stop(); });

        POINT before {};
        ::GetCursorPos(&before);
        const auto pointerBack = qScopeGuard([&] { ::SetCursorPos(before.x, before.y); });
        RECT box {};
        QVERIFY(::GetWindowRect(window, &box));
        const POINT middle {(box.left + box.right) / 2, (box.top + box.bottom) / 2};
        ::SetCursorPos(middle.x, middle.y);
        QTest::qWait(50);
        if (::WindowFromPoint(middle) != window)
            QSKIP("another window covers the test's own");

        bool held = true;
        rightButton(true);
        const auto letGo = qScopeGuard([&] {
            if (held)
                rightButton(false);
        });
        QCOMPARE(target.line("down ", 80), qint64(-1)); // held back: it may yet be a gesture
        rightButton(false);
        held = false;

        const qint64 down = target.line("down ", 2000);
        const qint64 up = target.line("up ", 2000);
        QVERIFY2(down >= 0 && up >= 0, qPrintable(u"the click was not sent again (%1)"_s.arg(log.join(u"; "_s))));
        // Windows stamps input with a clock of about 16 ms a step: the two apart at all is a step or more.
        QVERIFY2(up - down >= 10, qPrintable(u"the release came %1 ms after the press"_s.arg(up - down)));
    }

    // Alt + the middle button (setting "altDrag", GitHub #717): the window
    // under the pointer goes with it, a maximized one restored first; let go
    // without moving, the program gets its middle click.
    void aWindowFollowsAltAndTheMiddleButton()
    {
        if (m_someoneThere)
            QSKIP("someone is using the mouse or the keyboard");

        Target target;
        QVERIFY2(target.start({u"--window"_s, u"framed"_s}), "the test's window did not come up");
        const HWND window = target.window;

        QStringList log;
        std::mutex mutex;
        EngineOptions options;
        options.log = [&](const std::string& words) {
            const std::scoped_lock lock(mutex);
            log << QString::fromStdString(words);
        };
        options.handInput = kHand;
        Engine engine(std::move(options));
        Settings settings;
        settings.rules = defaultRules();
        settings.altDrag = true;
        engine.configure(std::move(settings), Look {});
        engine.start();
        const auto stopEngine = qScopeGuard([&] { engine.stop(); });

        POINT before {};
        ::GetCursorPos(&before);
        const auto pointerBack = qScopeGuard([&] { ::SetCursorPos(before.x, before.y); });
        RECT box {};
        QVERIFY(::GetWindowRect(window, &box));
        const POINT grab {box.left + 120, box.top + 100};
        Pointer pointer;
        pointer.moveTo(grab.x, grab.y);
        QTest::qWait(100);
        if (::WindowFromPoint(grab) != window)
            QSKIP("another window covers the test's own");

        // Alt, with a key of no meaning before it is let go: alone, it would open the menu of the program in front.
        const auto key = [](BYTE vk, DWORD flags) { ::keybd_event(vk, 0, flags, kHand); };
        key(VK_MENU, 0);
        bool held = false;
        const auto letGo = qScopeGuard([&] {
            if (held)
                middleButton(false);
            key(0xE8, 0);
            key(0xE8, KEYEVENTF_KEYUP);
            key(VK_MENU, KEYEVENTF_KEYUP);
        });
        const auto press = [&](bool down) {
            held = down;
            middleButton(down);
        };
        const auto about = [](LONG a, LONG b) { return std::abs(a - b) <= 2; };

        // Dragged: the window goes as far as the pointer, and the program hears nothing of it.
        POINT from {};
        ::GetCursorPos(&from);
        press(true);
        QTest::qWait(60);
        pointer.stroke(120, 80);
        QTest::qWait(100);
        press(false);
        POINT to {};
        ::GetCursorPos(&to);
        RECT now {};
        QTRY_VERIFY2_WITH_TIMEOUT(::GetWindowRect(window, &now) && about(now.left, box.left + to.x - from.x)
                && about(now.top, box.top + to.y - from.y),
            qPrintable(u"at %1,%2 from %3,%4; %5"_s.arg(now.left).arg(now.top).arg(box.left).arg(box.top).arg(log.join(u"; "_s))), 2000);
        QCOMPARE(now.right - now.left, box.right - box.left);
        QCOMPARE(target.line("mdown ", 200), qint64(-1));

        // Let go without moving: the program's middle click.
        pointer.moveTo((now.left + now.right) / 2, now.top + 150);
        QTest::qWait(100);
        press(true);
        QTest::qWait(60);
        press(false);
        QVERIFY2(target.line("mdown ", 2000) >= 0 && target.line("mup ", 2000) >= 0, "the click was not sent on");

        // A maximized window is restored first, held at the same share of its width.
        ::ShowWindow(window, SW_MAXIMIZE);
        QTRY_VERIFY(::IsZoomed(window));
        QTest::qWait(400);
        RECT big {};
        QVERIFY(::GetWindowRect(window, &big));
        const POINT upper {(big.left + big.right) / 2, big.top + 200};
        pointer.moveTo(upper.x, upper.y);
        QTest::qWait(100);
        if (::WindowFromPoint(upper) != window)
            QSKIP("another window covers the test's own");
        press(true);
        QTest::qWait(60);
        pointer.stroke(60, 60);
        QTest::qWait(150);
        press(false);
        ::GetCursorPos(&to);
        QTRY_VERIFY_WITH_TIMEOUT(!::IsZoomed(window), 2000);
        QTRY_VERIFY2_WITH_TIMEOUT(::GetWindowRect(window, &now) && about(now.right - now.left, box.right - box.left)
                && about((now.left + now.right) / 2, to.x),
            qPrintable(u"restored to %1..%2 with the pointer at %3"_s.arg(now.left).arg(now.right).arg(to.x)), 2000);
        QVERIFY(to.y >= now.top && to.y < now.bottom);
    }

    // Dragged onto a screen of another scale the window changes its size on the
    // way; it stays under the pointer where it was taken, and changes once.
    void aWindowDraggedOntoAScreenOfAnotherScale()
    {
        if (m_someoneThere)
            QSKIP("someone is using the mouse or the keyboard");
        std::vector<HMONITOR> monitors;
        ::EnumDisplayMonitors(nullptr, nullptr,
            [](HMONITOR monitor, HDC, LPRECT, LPARAM list) -> BOOL {
                reinterpret_cast<std::vector<HMONITOR>*>(list)->push_back(monitor);
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&monitors));
        const auto dpiOf = [](HMONITOR monitor) {
            UINT x = 96, y = 96;
            ::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y);
            return x;
        };
        const HMONITOR first = ::MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        const auto other = std::ranges::find_if(monitors, [&](HMONITOR m) { return dpiOf(m) != dpiOf(first); });
        if (other == monitors.end())
            QSKIP("needs a second screen of another scale");
        MONITORINFO there {sizeof there};
        QVERIFY(::GetMonitorInfoW(*other, &there));

        Target target;
        QVERIFY2(target.start({u"--window"_s, u"framed"_s}), "the test's window did not come up");
        const HWND window = target.window;
        EngineOptions options;
        options.handInput = kHand;
        Engine engine(std::move(options));
        Settings settings;
        settings.rules = defaultRules();
        settings.altDrag = true;
        engine.configure(std::move(settings), Look {});
        engine.start();
        const auto stopEngine = qScopeGuard([&] { engine.stop(); });
        POINT before {};
        ::GetCursorPos(&before);
        const auto pointerBack = qScopeGuard([&] { ::SetCursorPos(before.x, before.y); });
        RECT box {};
        QVERIFY(::GetWindowRect(window, &box));
        const UINT startDpi = ::GetDpiForWindow(window);
        const POINT grab {box.left + (box.right - box.left) / 4, box.top + (box.bottom - box.top) / 2};
        Pointer pointer;
        pointer.moveTo(grab.x, grab.y);
        QTest::qWait(100);
        if (::WindowFromPoint(grab) != window)
            QSKIP("another window covers the test's own");

        const auto key = [](BYTE vk, DWORD flags) { ::keybd_event(vk, 0, flags, kHand); };
        key(VK_MENU, 0);
        bool held = false;
        const auto letGo = qScopeGuard([&] {
            if (held)
                middleButton(false);
            key(0xE8, 0);
            key(0xE8, KEYEVENTF_KEYUP);
            key(VK_MENU, KEYEVENTF_KEYUP);
        });
        held = true;
        middleButton(true);
        QTest::qWait(60);
        const POINT to {(there.rcWork.left + there.rcWork.right) / 2, (there.rcWork.top + there.rcWork.bottom) / 2};
        // Slowly across the edge between the screens, where the size changes.
        for (int i = 1; i <= 200; ++i) {
            pointer.moveTo(grab.x + (to.x - grab.x) * i / 200, grab.y + (to.y - grab.y) * i / 200);
            QTest::qWait(8);
        }
        QTest::qWait(300);
        held = false;
        middleButton(false);
        QTest::qWait(500);

        POINT at {};
        ::GetCursorPos(&at);
        RECT now {};
        QVERIFY(::GetWindowRect(window, &now));
        const UINT endDpi = ::GetDpiForWindow(window);
        target.line("never", 100); // read what it said
        const qsizetype changes = target.said.count("dpi ");
        const double share = double(at.x - now.left) / (now.right - now.left);
        qInfo("dpi %u -> %u, %lld change(s); window %ld,%ld %ldx%ld -> %ld,%ld %ldx%ld; pointer %ld,%ld at %.2f of its width", startDpi,
            endDpi, static_cast<long long>(changes), box.left, box.top, box.right - box.left, box.bottom - box.top, now.left, now.top,
            now.right - now.left, now.bottom - now.top, at.x, at.y, share);
        QCOMPARE(endDpi, dpiOf(*other));
        QCOMPARE(changes, 1);
        QVERIFY2(std::abs(share - 0.25) < 0.03, "the window slid from under the pointer");
        QVERIFY(at.y >= now.top && at.y < now.bottom);
    }

    // A window run as administrator in front, the engine with normal rights:
    // Windows drops whatever it sends then, wherever the pointer is, saying it
    // was sent. A press held back could not be given back, so the right click
    // was lost over the desktop and the taskbar (GitHub #588). It must reach
    // the window under the pointer.
    void aClickIsNotLostWhileAnAdministratorsWindowIsInFront()
    {
        if (qEnvironmentVariableIntValue("WINSHUN_ELEVATED_TEST") != 1)
            QSKIP("Opt-in: starts a helper as administrator (only where Windows asks nothing for it).");
        if (m_someoneThere)
            QSKIP("someone is using the mouse or the keyboard");
        if (::IsUserAnAdmin())
            QSKIP("run with normal rights");

        QProcess target;
        target.start(QCoreApplication::applicationFilePath(), {u"--window"_s});
        const auto closeTarget = qScopeGuard([&] {
            target.kill();
            target.waitForFinished(3000);
        });
        QVERIFY(target.waitForStarted(5000));
        QVERIFY(target.waitForReadyRead(5000));
        QByteArray said = target.readAllStandardOutput();
        QVERIFY2(said.startsWith("ready "), said.constData());
        const HWND window = reinterpret_cast<HWND>(static_cast<quintptr>(said.mid(6).trimmed().toULongLong()));
        RECT box {};
        QVERIFY(::GetWindowRect(window, &box));
        const POINT middle {(box.left + box.right) / 2, (box.top + box.bottom) / 2};

        std::mutex mutex;
        QStringList log;
        EngineOptions options;
        options.log = [&](const std::string& words) {
            const std::scoped_lock lock(mutex);
            log << QString::fromStdString(words);
        };
        options.handInput = kHand;
        Engine engine(std::move(options));
        Settings settings;
        settings.rules = defaultRules();
        engine.configure(std::move(settings), Look {});
        engine.start();
        const auto stopEngine = qScopeGuard([&] { engine.stop(); });
        POINT before {};
        ::GetCursorPos(&before);
        const auto pointerBack = qScopeGuard([&] { ::SetCursorPos(before.x, before.y); });
        QTest::qWait(200);

        const std::wstring program = QCoreApplication::applicationFilePath().replace(u'/', u'\\').toStdWString();
        const std::wstring arguments = L"--admin-hand " + std::to_wstring(middle.x) + L" " + std::to_wstring(middle.y);
        // Run as administrator it gets the system's environment, not this
        // process's PATH: started in Qt's folder it finds the DLLs there.
        // Without that Windows put up "找不到 Qt6Test.dll" on the screen.
        const std::wstring libraries = QDir::toNativeSeparators(QLibraryInfo::path(QLibraryInfo::BinariesPath)).toStdWString();
        QVERIFY(QFileInfo::exists(QString::fromStdWString(libraries) + u"/Qt6Core.dll"_s));
        SHELLEXECUTEINFOW start {sizeof start};
        start.fMask = SEE_MASK_NOCLOSEPROCESS;
        start.lpVerb = L"runas";
        start.lpFile = program.c_str();
        start.lpParameters = arguments.c_str();
        start.lpDirectory = libraries.c_str();
        start.nShow = SW_SHOWNORMAL;
        QVERIFY(::ShellExecuteExW(&start) && start.hProcess);
        const auto closeHelper = qScopeGuard([&] { ::CloseHandle(start.hProcess); });
        QTRY_VERIFY_WITH_TIMEOUT(::WaitForSingleObject(start.hProcess, 0) == WAIT_OBJECT_0, 15000);
        DWORD code = 1;
        QVERIFY(::GetExitCodeProcess(start.hProcess, &code));
        if (code != 0)
            QSKIP(qPrintable(u"the helper's window was not in front (step %1)"_s.arg(code)));

        QTest::qWait(500);
        target.waitForReadyRead(200);
        said = target.readAllStandardOutput();
        const std::scoped_lock lock(mutex);
        QVERIFY2(said.contains("down ") && said.contains("up "),
            qPrintable(u"the click did not reach the window: \"%1\" (%2)"_s.arg(QString::fromUtf8(said), log.join(u"; "_s))));
    }

    // Gestures drawn as a hand in a hurry draws them, through the hook, the
    // trail and the hint: a flick as the button is let go, a corner
    // overshot and come back from, a small hook after a long stroke. Each
    // is done as the gesture it was meant as (a user: "sometimes ↓← does
    // nothing": read every 24 pixels, the flick made it a gesture that is
    // not set). What each does here is opening a name the test is told of.
    void gesturesDrawnInAHurryAreDone()
    {
        if (m_someoneThere)
            QSKIP("someone is using the mouse or the keyboard");

        QProcess target;
        target.start(QCoreApplication::applicationFilePath(), {u"--window"_s});
        const auto closeTarget = qScopeGuard([&] {
            target.kill();
            target.waitForFinished(3000);
        });
        QVERIFY(target.waitForStarted(5000));
        QVERIFY(target.waitForReadyRead(5000));
        const QByteArray ready = target.readAllStandardOutput();
        QVERIFY2(ready.startsWith("ready "), ready.constData());
        const HWND window = reinterpret_cast<HWND>(static_cast<quintptr>(ready.mid(6).trimmed().toULongLong()));

        std::mutex mutex;
        QStringList opened; // on the engine's thread
        QStringList log;
        EngineOptions options;
        options.log = [&](const std::string& words) {
            const std::scoped_lock lock(mutex);
            log << QString::fromStdString(words);
        };
        options.open = [&](const std::wstring& name) {
            const std::scoped_lock lock(mutex);
            opened << QString::fromStdWString(name);
        };
        options.handInput = kHand;
        Engine engine(std::move(options));
        Settings settings;
        for (const auto& [on, name] : {std::pair {"DR", L"down-right"}, std::pair {"RD", L"right-down"}, std::pair {"D", L"down"}}) {
            Rule rule;
            rule.on = on;
            rule.action = openAction(name);
            settings.rules.push_back(rule);
        }
        engine.configure(std::move(settings), Look {});
        engine.start();
        const auto stopEngine = qScopeGuard([&] { engine.stop(); });

        POINT before {};
        ::GetCursorPos(&before);
        const auto pointerBack = qScopeGuard([&] { ::SetCursorPos(before.x, before.y); });
        RECT box {};
        QVERIFY(::GetWindowRect(window, &box));
        const POINT middle {(box.left + box.right) / 2, (box.top + box.bottom) / 2};

        // The pointer moved as a mouse moves it, a few pixels every few milliseconds.
        const int left = ::GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int top = ::GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int width = ::GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int height = ::GetSystemMetrics(SM_CYVIRTUALSCREEN);
        POINT at = middle;
        const auto moveTo = [&](int x, int y) {
            INPUT in {};
            in.type = INPUT_MOUSE;
            in.mi.dx = static_cast<LONG>(std::lround((x - left) * 65535.0 / (width - 1)));
            in.mi.dy = static_cast<LONG>(std::lround((y - top) * 65535.0 / (height - 1)));
            in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
            in.mi.dwExtraInfo = kHand;
            ::SendInput(1, &in, sizeof in);
            at = {x, y};
        };
        const auto stroke = [&](int dx, int dy) {
            const POINT from = at;
            const int steps = std::max(1, std::max(std::abs(dx), std::abs(dy)) / 8);
            for (int i = 1; i <= steps; ++i) {
                moveTo(from.x + dx * i / steps, from.y + dy * i / steps);
                QTest::qWait(4);
            }
        };
        struct Stroke {
            int dx;
            int dy;
        };
        bool held = false;
        const auto letGo = qScopeGuard([&] {
            if (held)
                rightButton(false);
        });
        // Drawn from the middle of the test's window; what was opened for it, "" for nothing.
        const auto draw = [&](std::initializer_list<Stroke> strokes) -> QString {
            {
                const std::scoped_lock lock(mutex);
                opened.clear();
            }
            moveTo(middle.x, middle.y);
            QTest::qWait(60);
            if (::WindowFromPoint(middle) != window)
                return u"<covered>"_s;
            rightButton(true);
            held = true;
            QTest::qWait(30);
            for (const Stroke& s : strokes)
                stroke(s.dx, s.dy);
            QTest::qWait(30);
            rightButton(false);
            held = false;
            QTest::qWait(400); // done on the engine's thread, a moment after the button
            const std::scoped_lock lock(mutex);
            return opened.join(u'+');
        };
        const auto said = [&] {
            const std::scoped_lock lock(mutex);
            return log.join(u"; "_s).toUtf8();
        };

        const QString plain = draw({{0, 200}, {200, 0}});
        if (plain == u"<covered>")
            QSKIP("another window covers the test's own");
        QVERIFY2(plain == u"down-right", said().constData());
        // A flick up as the button is let go: it read as ↓→↑, which is not set.
        QCOMPARE(draw({{0, 200}, {200, 0}, {6, -34}}), u"down-right"_s);
        // The corner overshot, and come back from.
        QCOMPARE(draw({{0, 220}, {4, -30}, {200, 0}}), u"down-right"_s);
        // The hand still moving as the button went down.
        QCOMPARE(draw({{-30, 3}, {200, 0}, {0, 200}}), u"right-down"_s);
        // A long stroke down and a small hook at its end: ↓, not ↓→.
        QCOMPARE(draw({{0, 260}, {34, 4}}), u"down"_s);
        // A stroke meant, a quarter of the other: still ↓→.
        QCOMPARE(draw({{0, 240}, {64, 0}}), u"down-right"_s);
        // ↓→↓ is not set, and nothing near it is: nothing is done.
        QCOMPARE(draw({{0, 150}, {150, 0}, {0, 150}}), QString());
    }

    // GitHub #721: a mouse action is done where the gesture began, the
    // pointer back where the hand left it.
    void aMouseActionHappensWhereTheGestureBegan()
    {
        if (m_someoneThere)
            QSKIP("someone is using the mouse or the keyboard");
        Target target;
        QVERIFY(target.start());
        const auto read = [&] { // what the window has said by now
            target.process.waitForReadyRead(300);
            target.said += target.process.readAllStandardOutput();
            return target.said;
        };

        EngineOptions options;
        options.handInput = kHand;
        Engine engine(std::move(options));
        Settings settings;
        for (const auto& [on, builtin] : {std::pair {"D", Builtin::LeftClick}, std::pair {"R", Builtin::ScrollUp}}) {
            Rule rule;
            rule.on = on;
            rule.action = builtinAction(builtin);
            settings.rules.push_back(rule);
        }
        settings.trail = false;
        engine.configure(std::move(settings), Look {});
        engine.start();
        const auto stopEngine = qScopeGuard([&] { engine.stop(); });

        POINT before {};
        ::GetCursorPos(&before);
        const auto pointerBack = qScopeGuard([&] { ::SetCursorPos(before.x, before.y); });
        RECT box {};
        QVERIFY(::GetWindowRect(target.window, &box));
        const POINT middle {(box.left + box.right) / 2, (box.top + box.bottom) / 2};
        Pointer pointer;
        const auto draw = [&](int dx, int dy) {
            pointer.moveTo(middle.x, middle.y);
            QTest::qWait(60);
            if (::WindowFromPoint(middle) != target.window)
                return false;
            rightButton(true);
            QTest::qWait(30);
            pointer.stroke(dx, dy);
            QTest::qWait(30);
            rightButton(false);
            QTest::qWait(500);
            return true;
        };

        if (!draw(0, 240)) // ends below the window
            QSKIP("another window covers the test's own");
        const QByteArray clicked = "ldown " + QByteArray::number(middle.x) + ' ' + QByteArray::number(middle.y);
        QVERIFY2(read().contains(clicked), target.said.constData());
        POINT after {};
        ::GetCursorPos(&after);
        QVERIFY2(std::abs(after.x - middle.x) <= 2 && std::abs(after.y - (middle.y + 240)) <= 2,
            qPrintable(u"the pointer is at %1,%2"_s.arg(after.x).arg(after.y)));

        QVERIFY(draw(320, 0)); // ends right of it
        QCOMPARE(read().count("wheel 120"), 5);
    }

    // Through the real hook, slanted: 运行命令; an address with {query} and a
    // gesture only for words selected, both in a window that does not tell
    // them while it is drawn (as a browser: they are copied once the button
    // is up); and 生成二维码, read back from the card on the screen.
    void commandsAndWordsSelected()
    {
        if (m_someoneThere)
            QSKIP("someone is using the mouse or the keyboard");

        QProcess target;
        target.start(QCoreApplication::applicationFilePath(), {u"--window"_s});
        const auto closeTarget = qScopeGuard([&] {
            target.kill();
            target.waitForFinished(3000);
        });
        QVERIFY(target.waitForStarted(5000));
        QVERIFY(target.waitForReadyRead(5000));
        const QByteArray ready = target.readAllStandardOutput();
        QVERIFY2(ready.startsWith("ready "), ready.constData());
        const HWND window = reinterpret_cast<HWND>(static_cast<quintptr>(ready.mid(6).trimmed().toULongLong()));
        // In the middle of the screen: strokes go every way from it.
        RECT work {};
        ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const POINT middle {(work.left + work.right) / 2, (work.top + work.bottom) / 2};
        QVERIFY(::SetWindowPos(window, HWND_TOPMOST, middle.x - 80, middle.y - 60, 160, 120, SWP_NOACTIVATE));

        const QString words = u"手势 QR code https://example.com/a?b=1"_s;
        std::mutex mutex;
        QStringList done; // what was asked of Win顺, on the engine's threads
        const auto note = [&](const QString& what) {
            const std::scoped_lock lock(mutex);
            done << what;
        };
        EngineOptions options;
        options.log = [](const std::string&) {};
        options.run = [&](const std::wstring& line, const std::wstring& with, bool hidden, bool admin) {
            note(u"run %1 [%2] %3%4"_s.arg(QString::fromStdWString(line), QString::fromStdWString(with))
                     .arg(hidden ? 1 : 0).arg(admin ? 1 : 0));
        };
        options.open = [&](const std::wstring& name) { note(u"open "_s + QString::fromStdWString(name)); };
        options.screenshot = [&](const std::string& item) { note(u"screenshot "_s + QString::fromStdString(item)); };
        options.selectedText = [&](HWND, bool copy) -> Selected {
            if (!copy)
                return {{}, false};
            note(u"copy"_s);
            return {words.toStdWString(), true};
        };
        options.handInput = kHand;
        Engine engine(std::move(options));
        Settings settings;
        const auto rule = [&](const char* on, Action action, bool selection = false) {
            Rule r;
            r.on = on;
            r.action = std::move(action);
            r.selection = selection;
            settings.rules.push_back(r);
        };
        rule("9", runAction(L"ipconfig /all", true));
        rule("1", openAction(L"https://example.com/?q={query}"));
        rule("7", openAction(L"https://example.com/only-with-words"), true);
        rule("3", builtinAction(Builtin::QrCode));
        rule("R", builtinAction(Builtin::ReadText));
        engine.configure(std::move(settings), Look {});
        engine.start();
        const auto stopEngine = qScopeGuard([&] { engine.stop(); });

        POINT before {};
        ::GetCursorPos(&before);
        const auto pointerBack = qScopeGuard([&] { ::SetCursorPos(before.x, before.y); });
        const HWND front = ::GetForegroundWindow();
        const auto frontBack = qScopeGuard([&] {
            if (front)
                ::SetForegroundWindow(front);
        });
        Pointer pointer;
        pointer.moveTo(middle.x, middle.y); // this process's input last: it may bring a window to the front
        ::SetForegroundWindow(window);
        QTest::qWait(150);
        if (::GetForegroundWindow() != window || ::WindowFromPoint(middle) != window)
            QSKIP("the test's window could not be brought to the front");

        const auto draw = [&](int dx, int dy) {
            {
                const std::scoped_lock lock(mutex);
                done.clear();
            }
            pointer.moveTo(middle.x, middle.y);
            QTest::qWait(60);
            rightButton(true);
            const auto letGo = qScopeGuard([] { rightButton(false); });
            QTest::qWait(60);
            pointer.stroke(dx, dy);
            QTest::qWait(60);
        };
        const auto asked = [&] {
            QTest::qWait(500);
            const std::scoped_lock lock(mutex);
            return done.join(u" | "_s);
        };

        draw(180, 0); // →: 识别文字, which takes nothing selected
        QCOMPARE(asked(), u"screenshot ocr"_s);

        draw(180, -180); // ↗
        QCOMPARE(asked(), u"run ipconfig /all [] 10"_s);

        draw(-180, 180); // ↙: the words copied after the button is up, then in the address
        QCOMPARE(asked(), u"copy | open https://example.com/?q="_s + QString::fromLatin1(words.toUtf8().toPercentEncoding()));

        draw(-180, -180); // ↖: a rule for words selected holds where they can only be copied
        QCOMPARE(asked(), u"copy | open https://example.com/only-with-words"_s);

        draw(180, 180); // ↘: the code of them on a card
        QCOMPARE(asked(), u"copy"_s);
        const HWND card = ::FindWindowW(L"WinShun.Gestures.Bubble", nullptr);
        QVERIFY2(card && ::IsWindowVisible(card), "no card came up");
        const QImage picture = pictureOf(card);
        if (const QString keep = qEnvironmentVariable("WS_TEST_PICTURE"); !keep.isEmpty())
            picture.save(keep);
        QCOMPARE(ws::capture::readQrCodes(picture), QStringList {words});
    }
};

int main(int argc, char** argv)
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc > 1 && std::strcmp(argv[1], "--window") == 0)
        return targetWindow(argc > 2 && std::strcmp(argv[2], "framed") == 0);
    if (argc > 3 && std::strcmp(argv[1], "--admin-hand") == 0)
        return adminHand(std::atoi(argv[2]), std::atoi(argv[3]));
    QCoreApplication app(argc, argv);
    GestureClickTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_gestureclick.moc"
