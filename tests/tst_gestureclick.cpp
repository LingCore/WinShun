// The mouse-gestures plugin's engine (src/gestures-plugin/Engine) with the
// real hook: a right click that drew nothing is held back and sent again
// once the button is let go. Sent again as a hand clicks: the press, and
// its release a moment later. With both at the same instant the desktop and
// the taskbar of Windows 11 26H2 opened no menu (GitHub #588).
//
// The click lands on a window of this test's own, in a process of its own
// (the engine leaves its own process's windows alone); the test's input
// carries a mark the engine reads as a hand's (EngineOptions::handInput).
// It moves the pointer, so it is skipped while someone is using the PC.

#include "Engine.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QProcess>
#include <QScopeGuard>
#include <QTest>

#include <cstdio>
#include <cstring>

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

private slots:
    void aClickHeldBackIsSentAgainAsAHandClicks()
    {
        if (quietFor() < kQuietMs)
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
