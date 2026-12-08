// The mouse-gestures plugin's engine (src/gestures-plugin/Engine) with the
// real hook: a right click that drew nothing is held back and sent again
// once the button is let go. Sent again as a hand clicks: the press, and
// its release a moment later. With both at the same instant the desktop and
// the taskbar of Windows 11 26H2 opened no menu (GitHub #588).
//
// The click lands on a window of this test's own, in a process of its own
// (the engine leaves its own process's windows alone); the test's input
// carries a mark the engine reads as a hand's (EngineOptions::handInput).
// Likewise gestures drawn with a hook or a tick in them: done as meant.
// It moves the pointer, so it is skipped while someone is using the PC.

#include "Engine.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QProcess>
#include <QScopeGuard>
#include <QTest>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <mutex>

#include <windows.h>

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
    case WM_TIMER: // never left behind
    case WM_CLOSE:
        ::PostQuitMessage(0);
        return 0;
    default:
        return ::DefWindowProcW(window, message, wParam, lParam);
    }
}

int targetWindow()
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
    const HWND window = ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, c.lpszClassName, L"", WS_POPUP,
        work.left + 40, work.top + 40, 160, 120, nullptr, nullptr, c.hInstance, nullptr);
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

DWORD quietFor()
{
    LASTINPUTINFO last {sizeof last};
    return ::GetLastInputInfo(&last) ? ::GetTickCount() - last.dwTime : 0;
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

        QProcess target;
        target.start(QCoreApplication::applicationFilePath(), {u"--window"_s});
        const auto closeTarget = qScopeGuard([&] {
            target.kill();
            target.waitForFinished(3000);
        });
        QVERIFY(target.waitForStarted(5000));
        QByteArray said;
        const auto line = [&](const char* word, int ms) -> qint64 {
            QElapsedTimer waited;
            waited.start();
            for (;;) {
                for (const QByteArray& l : said.split('\n')) {
                    if (l.startsWith(word))
                        return l.mid(qsizetype(std::strlen(word))).trimmed().toLongLong();
                }
                if (waited.elapsed() >= ms)
                    return -1;
                target.waitForReadyRead(20);
                said += target.readAllStandardOutput();
            }
        };
        const qint64 handle = line("ready ", 5000);
        QVERIFY2(handle > 0, "the test's window did not come up");
        const HWND window = reinterpret_cast<HWND>(static_cast<quintptr>(handle));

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
        QCOMPARE(line("down ", 80), qint64(-1)); // held back: it may yet be a gesture
        rightButton(false);
        held = false;

        const qint64 down = line("down ", 2000);
        const qint64 up = line("up ", 2000);
        QVERIFY2(down >= 0 && up >= 0, qPrintable(u"the click was not sent again (%1)"_s.arg(log.join(u"; "_s))));
        // Windows stamps input with a clock of about 16 ms a step: the two apart at all is a step or more.
        QVERIFY2(up - down >= 10, qPrintable(u"the release came %1 ms after the press"_s.arg(up - down)));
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
};

int main(int argc, char** argv)
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc > 1 && std::strcmp(argv[1], "--window") == 0)
        return targetWindow();
    QCoreApplication app(argc, argv);
    GestureClickTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_gestureclick.moc"
