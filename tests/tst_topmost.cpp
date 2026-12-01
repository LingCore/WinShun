// The always-on-top plugin (src/topmost-plugin): which windows count for the
// list and for the shortcut (Pins: listed, pinnable, resolveForeground), the
// switch itself (setPinned), the line round a window on top (Border), pill
// placement (Note), and end-to-end JSON-RPC behavior of WinShunTopmost.exe on
// off-screen test windows of this test's own.

#include "Border.h"
#include "Note.h"
#include "Pins.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTest>

#include <deque>
#include <mutex>
#include <string>
#include <thread>

using namespace Qt::StringLiterals;

using namespace topmost;

namespace {

// A top-level window of the test's. Positioned off-screen when shown so tests
// never flash over the user's desktop.
struct TestWindow {
    HWND hwnd = nullptr;
    explicit TestWindow(const wchar_t* title, DWORD exStyle = 0, HWND owner = nullptr, bool showOffscreen = false)
        : hwnd(::CreateWindowExW(exStyle, L"STATIC", title, WS_OVERLAPPEDWINDOW,
              showOffscreen ? -12000 : 0, showOffscreen ? -12000 : 0, 200, 120, owner, nullptr,
              ::GetModuleHandleW(nullptr), nullptr))
    {
        if (hwnd && showOffscreen)
            ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }
    ~TestWindow()
    {
        if (hwnd)
            ::DestroyWindow(hwnd);
    }
};

// The pieces of the lines there are in this process (shown or not).
int stripWindows()
{
    int count = 0;
    ::EnumWindows(
        [](HWND hwnd, LPARAM out) -> BOOL {
            DWORD pid = 0;
            ::GetWindowThreadProcessId(hwnd, &pid);
            wchar_t name[64] {};
            ::GetClassNameW(hwnd, name, 64);
            if (pid == ::GetCurrentProcessId() && std::wstring_view(name) == L"WinShunTopmostBorder")
                ++*reinterpret_cast<int*>(out);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&count));
    return count;
}

// A window 800 x 600 at (100, 50) on a 1920 x 1080 monitor.
Shape plain()
{
    Shape s;
    s.frame = {100, 50, 900, 650};
    s.monitor = {0, 0, 1920, 1080};
    s.work = {0, 0, 1920, 1040};
    s.shown = true;
    s.framed = true;
    s.roundsCorners = true;
    return s;
}

bool same(const RECT& a, const RECT& b)
{
    return ::EqualRect(&a, &b) != FALSE;
}

Facts ordinary()
{
    Facts f;
    f.visible = true;
    f.titled = true;
    f.sized = true;
    return f;
}

// Drives WinShunTopmost.exe over stdio pipes with a reader thread so waiting
// for answers never blocks on a stuck pipe.
class PluginSession {
public:
    bool start(const wchar_t* exe)
    {
        SECURITY_ATTRIBUTES sa {sizeof sa, nullptr, TRUE};
        HANDLE childIn = nullptr;
        HANDLE childOut = nullptr;
        if (!::CreatePipe(&childIn, &m_inWrite, &sa, 0))
            return false;
        if (!::CreatePipe(&m_outRead, &childOut, &sa, 0)) {
            ::CloseHandle(childIn);
            return false;
        }
        ::SetHandleInformation(m_inWrite, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(m_outRead, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si {sizeof si};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = childIn;
        si.hStdOutput = childOut;
        si.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
        std::wstring cmd = L"\"";
        cmd += exe;
        cmd += L"\"";
        const BOOL ok = ::CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &m_pi);
        ::CloseHandle(childIn);
        ::CloseHandle(childOut);
        if (!ok)
            return false;
        m_reader = std::thread([this] { readLoop(); });
        return true;
    }

    ~PluginSession()
    {
        closeInput();
        if (m_pi.hProcess) {
            if (::WaitForSingleObject(m_pi.hProcess, 3000) == WAIT_TIMEOUT)
                ::TerminateProcess(m_pi.hProcess, 1);
            ::CloseHandle(m_pi.hProcess);
            ::CloseHandle(m_pi.hThread);
        }
        if (m_outRead) {
            ::CancelIoEx(m_outRead, nullptr);
            ::CloseHandle(m_outRead);
            m_outRead = nullptr;
        }
        if (m_reader.joinable())
            m_reader.join();
    }

    void closeInput()
    {
        if (m_inWrite) {
            ::CloseHandle(m_inWrite);
            m_inWrite = nullptr;
        }
    }

    bool send(QJsonObject msg)
    {
        if (!m_inWrite)
            return false;
        msg.insert(u"jsonrpc"_s, u"2.0"_s);
        const QByteArray bytes = QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n';
        DWORD written = 0;
        return ::WriteFile(m_inWrite, bytes.constData(), static_cast<DWORD>(bytes.size()), &written, nullptr) != FALSE
            && written == static_cast<DWORD>(bytes.size());
    }

    QJsonObject request(int id, const QString& method, const QJsonObject& params = {}, int timeoutMs = 4000)
    {
        if (!send({{u"id"_s, id}, {u"method"_s, method}, {u"params"_s, params}}))
            return {};
        const ULONGLONG until = ::GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
        while (::GetTickCount64() < until) {
            QJsonObject line;
            {
                const std::lock_guard lock(m_mutex);
                if (!m_lines.empty()) {
                    line = m_lines.front();
                    m_lines.pop_front();
                }
            }
            if (line.isEmpty()) {
                // Pump this thread's own test windows so cross-process
                // SWP_ASYNCWINDOWPOS from WinShunTopmost.exe is processed.
                MSG msg;
                while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    ::TranslateMessage(&msg);
                    ::DispatchMessageW(&msg);
                }
                ::Sleep(10);
                continue;
            }
            if (line.value(u"method"_s).toString() == u"winshun/tool") {
                send({{u"id"_s, line.value(u"id"_s)}, {u"result"_s, QJsonObject {{u"errors"_s, QJsonObject {}}}}});
                continue;
            }
            if (line.value(u"id"_s).toInt(-1) == id && !line.contains(u"method"_s))
                return line;
        }
        return {};
    }

    DWORD waitExit(DWORD timeoutMs = 3000)
    {
        if (!m_pi.hProcess || ::WaitForSingleObject(m_pi.hProcess, timeoutMs) != WAIT_OBJECT_0)
            return static_cast<DWORD>(-1);
        DWORD code = static_cast<DWORD>(-1);
        ::GetExitCodeProcess(m_pi.hProcess, &code);
        return code;
    }

private:
    void readLoop()
    {
        std::string buffer;
        char chunk[4096];
        DWORD got = 0;
        while (m_outRead && ::ReadFile(m_outRead, chunk, sizeof chunk, &got, nullptr) && got > 0) {
            buffer.append(chunk, got);
            for (std::size_t nl = buffer.find('\n'); nl != std::string::npos; nl = buffer.find('\n')) {
                const QByteArray raw(buffer.data(), static_cast<qsizetype>(nl));
                buffer.erase(0, nl + 1);
                const QJsonDocument doc = QJsonDocument::fromJson(raw);
                if (doc.isObject()) {
                    const std::lock_guard lock(m_mutex);
                    m_lines.push_back(doc.object());
                }
            }
        }
    }

    PROCESS_INFORMATION m_pi {};
    HANDLE m_inWrite = nullptr;
    HANDLE m_outRead = nullptr;
    std::thread m_reader;
    std::mutex m_mutex;
    std::deque<QJsonObject> m_lines;
};

} // namespace

class TopmostTest : public QObject {
    Q_OBJECT

private slots:
    // As Alt+Tab lists them: seen, titled, no dialog of a visible window or
    // tool window unless it says it belongs on the taskbar. Windows owned by a
    // hidden dummy owner (Delphi, WeChat, QQ, Qt/Electron) count as standalone.
    void whichWindowsCount()
    {
        QVERIFY(listed(ordinary()));
        Facts f = ordinary();
        f.visible = false;
        QVERIFY(!listed(f));
        f = ordinary();
        f.cloaked = true; // on another virtual desktop
        QVERIFY(!listed(f));
        f = ordinary();
        f.titled = false;
        QVERIFY(!listed(f));
        f = ordinary();
        f.shell = true; // the desktop, a taskbar, Start
        QVERIFY(!listed(f));
        f = ordinary();
        f.transient = true; // popup menu, tooltip, XAML flyout, WinShun tool popup
        QVERIFY(!listed(f));
        f = ordinary();
        f.ours = true; // the plugin's own note
        QVERIFY(!listed(f));
        f = ordinary();
        f.noActivate = true; // an overlay
        QVERIFY(!listed(f));
        f = ordinary();
        f.toolWindow = true;
        QVERIFY(!listed(f));
        f.appWindow = true;
        QVERIFY(listed(f));
        // Owned by a visible window (a dialog): not listed unless WS_EX_APPWINDOW.
        f = ordinary();
        f.owned = true;
        f.ownerVisible = true;
        QVERIFY(!listed(f));
        f.appWindow = true;
        QVERIFY(listed(f));
        f.noActivate = true;
        QVERIFY(!listed(f));
        // Owned by a hidden dummy / tray-minimized owner: listed as a standalone app window.
        f = ordinary();
        f.owned = true;
        f.ownerVisible = false;
        QVERIFY(listed(f));
        f.toolWindow = true;
        QVERIFY(!listed(f));
    }

    // Foreground windows the shortcut may keep on top: broader than Alt+Tab so
    // floating tool windows, popped-out owned windows, and untitled frameless
    // windows are never rejected with "前面没有可以置顶的窗口".
    void whichForegroundWindowsCanPin()
    {
        QVERIFY(pinnable(ordinary()));

        Facts f = ordinary();
        f.owned = true;
        f.ownerVisible = false; // hidden-owner app (WeChat, QQ, Delphi, Qt)
        QVERIFY(pinnable(f));

        f = ordinary();
        f.owned = true;
        f.ownerVisible = true; // popped-out chat, PiP, floating dialog
        QVERIFY(pinnable(f));

        f = ordinary();
        f.toolWindow = true; // sticky note, mini player, floating tool
        QVERIFY(pinnable(f));

        f = ordinary();
        f.titled = false; // frameless custom-drawn app / media viewer
        QVERIFY(pinnable(f));

        f = ordinary();
        f.sized = false; // 0x0 helper window
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.iconic = true; // minimized
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.visible = false;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.cloaked = true;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.shell = true;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.transient = true;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.noActivate = true;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.ours = true;
        QVERIFY(!pinnable(f));
    }

    void factsOfARealWindow()
    {
        const TestWindow window(L"置顶测试窗口");
        QVERIFY(window.hwnd);
        Facts f = factsOf(window.hwnd);
        QVERIFY(!f.visible && f.titled && f.sized && !f.owned && !f.ownerVisible && !f.toolWindow && !f.shell && !f.transient && f.ours);
        QVERIFY(!isElevatedWindow(window.hwnd));

        // Diagnostic facts must not leak the window title.
        const std::string diag = describeFacts(window.hwnd);
        QVERIFY(diag.find("class=Static") != std::string::npos);
        QVERIFY(diag.find("置顶测试窗口") == std::string::npos);
        QCOMPARE(QString::fromStdString(describeFacts(nullptr)), u"hwnd=null"_s);

        const TestWindow tool(L"工具窗口", WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        f = factsOf(tool.hwnd);
        QVERIFY(f.toolWindow && f.noActivate);

        const TestWindow untitled(L"");
        QVERIFY(!factsOf(untitled.hwnd).titled);

        // Owned by a hidden owner vs visible owner vs disabled visible owner (modal).
        const TestWindow hiddenOwner(L"");
        const TestWindow standaloneOwned(L"独立子窗", 0, hiddenOwner.hwnd);
        f = factsOf(standaloneOwned.hwnd);
        QVERIFY(f.owned && !f.ownerVisible && !f.ownerDisabled);

        const TestWindow visibleOwner(L"主窗口", 0, nullptr, true);
        const TestWindow dialogOwned(L"对话框", 0, visibleOwner.hwnd, true);
        f = factsOf(dialogOwned.hwnd);
        QVERIFY(f.owned && f.ownerVisible && !f.ownerDisabled);
        ::EnableWindow(visibleOwner.hwnd, FALSE);
        f = factsOf(dialogOwned.hwnd);
        QVERIFY(f.owned && f.ownerVisible && f.ownerDisabled);
        ::EnableWindow(visibleOwner.hwnd, TRUE);

        QVERIFY(factsOf(::GetShellWindow()).shell || !::GetShellWindow());
        QVERIFY(!listed(factsOf(nullptr)));
        QVERIFY(!pinnable(factsOf(nullptr)));
    }

    // The switch: on, off, asked twice, owned windows, and a window that has gone.
    void onTopAndOff()
    {
        HWND gone = nullptr;
        {
            const TestWindow window(L"置顶测试窗口");
            QVERIFY(window.hwnd);
            gone = window.hwnd;
            QVERIFY(!pinned(window.hwnd));
            QCOMPARE(setPinned(window.hwnd, true), Result::Done);
            QVERIFY(pinned(window.hwnd));
            QVERIFY(::GetWindowLongPtrW(window.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST);
            QCOMPARE(setPinned(window.hwnd, true), Result::Done); // as it is already
            QVERIFY(pinned(window.hwnd));
            QVERIFY(!::IsWindowVisible(window.hwnd)); // changed, never shown or activated
            QCOMPARE(setPinned(window.hwnd, false), Result::Done);
            QVERIFY(!pinned(window.hwnd));
        }
        QCOMPARE(setPinned(gone, true), Result::Gone);
        QCOMPARE(setPinned(nullptr, true), Result::Gone);

        // Owned window with hidden owner pins and unpins cleanly on its own.
        const TestWindow hiddenOwner(L"");
        const TestWindow owned(L"弹出窗口", 0, hiddenOwner.hwnd, true);
        QCOMPARE(setPinned(owned.hwnd, true), Result::Done);
        QVERIFY(pinned(owned.hwnd));
        QVERIFY(!pinned(hiddenOwner.hwnd));
        QCOMPARE(setPinned(owned.hwnd, false), Result::Done);
        QVERIFY(!pinned(owned.hwnd));
    }

    void describedAndFound()
    {
        const TestWindow window(L"季度报告 Report.docx");
        const Window w = describe(window.hwnd);
        QCOMPARE(QString::fromStdWString(w.title), u"季度报告 Report.docx"_s);
        QCOMPARE(w.pid, ::GetCurrentProcessId());
        QCOMPARE(QString::fromStdWString(w.program).toLower(), u"tst_topmost.exe"_s);
        QVERIFY(QString::fromStdWString(w.path).endsWith(u"tst_topmost.exe"_s, Qt::CaseInsensitive));
        QVERIFY(!w.pinned);
        QVERIFY(matches(w, L""));
        QVERIFY(matches(w, lowered(L"REPORT")));
        QVERIFY(matches(w, L"季度"));
        QVERIFY(matches(w, L"tst_top"));
        QVERIFY(!matches(w, L"合同"));
    }

    // The user's windows as they are now: every one counts by the rule, none
    // is this test's (hidden).
    void theWindowsThereAre()
    {
        const TestWindow window(L"置顶测试窗口");
        for (const Window& w : windows()) {
            QVERIFY(w.hwnd != window.hwnd);
            QVERIFY(listed(factsOf(w.hwnd)) || !::IsWindow(w.hwnd)); // unless it closed meanwhile
            QVERIFY(w.pid != ::GetCurrentProcessId());
        }
    }

    // Which window gets a line, how thick and how round, by the scale and by
    // the corners Windows gives it.
    void theLineOfAWindow()
    {
        const auto at100 = outlineFor(plain());
        QVERIFY(at100);
        QVERIFY(same(at100->frame, plain().frame));
        QCOMPARE(at100->thickness, 2);
        QCOMPARE(at100->radius, 8);

        Shape s = plain();
        s.scale = 1.5f;
        QCOMPARE(outlineFor(s)->thickness, 3);
        QCOMPARE(outlineFor(s)->radius, 12);
        s.scale = 1.25f;
        QCOMPARE(outlineFor(s)->thickness, 3);
        QCOMPARE(outlineFor(s)->radius, 10);
        s.scale = 1.75f;
        QCOMPARE(outlineFor(s)->thickness, 4);
        QCOMPARE(outlineFor(s)->radius, 14);

        s = plain();
        s.corners = Corners::Small;
        QCOMPARE(outlineFor(s)->radius, 4);
        s.corners = Corners::Square;
        QCOMPARE(outlineFor(s)->radius, 0);
        s.corners = Corners::Round;
        s.framed = false;
        QCOMPARE(outlineFor(s)->radius, 8);
        s.corners = Corners::Default; // no frame: Windows 11 leaves it square
        QCOMPARE(outlineFor(s)->radius, 0);
        s = plain();
        s.roundsCorners = false; // Windows 10
        QCOMPARE(outlineFor(s)->radius, 0);

        s = plain();
        s.shown = false; // minimized, hidden, on another desktop
        QVERIFY(!outlineFor(s));
        s = plain();
        s.frame = {};
        QVERIFY(!outlineFor(s));
        s = plain();
        s.frame = s.monitor; // full screen
        QVERIFY(!outlineFor(s));
        s.frame = {-1, -1, 1921, 1081};
        QVERIFY(!outlineFor(s));

        // Maximized: square, cut to the work area (the frame reaches past
        // it, a pixel under the taskbar included).
        s = plain();
        s.maximized = true;
        s.frame = {-8, -8, 1928, 1041};
        const auto maximized = outlineFor(s);
        QVERIFY(maximized);
        QVERIFY(same(maximized->frame, RECT {0, 0, 1920, 1040}));
        QCOMPARE(maximized->radius, 0);
        s.frame = s.monitor; // maximized and over a visible taskbar: full screen
        QVERIFY(!outlineFor(s));
        s.work = s.monitor; // auto-hide taskbar (work == monitor): maximized keeps its line
        QVERIFY(outlineFor(s));
        QVERIFY(same(outlineFor(s)->frame, s.monitor));
        // Auto-hide taskbar with a 2 px reveal strip at the bottom: still keeps its line.
        s.work = {0, 0, 1920, 1078};
        const auto autoHide = outlineFor(s);
        QVERIFY(autoHide);
        QVERIFY(same(autoHide->frame, s.work));
        s.maximized = false; // not maximized + fills monitor: full screen
        QVERIFY(!outlineFor(s));
    }

    // Four pieces that make the whole edge and never overlap.
    void thePiecesOfTheLine()
    {
        Outline o;
        o.frame = {100, 50, 900, 650};
        o.thickness = 3;
        o.radius = 12;
        auto strips = stripsOf(o);
        QVERIFY(same(strips[Top], RECT {100, 50, 900, 62}));
        QVERIFY(same(strips[Bottom], RECT {100, 638, 900, 650}));
        QVERIFY(same(strips[Left], RECT {100, 62, 103, 638}));
        QVERIFY(same(strips[Right], RECT {897, 62, 900, 638}));

        o.radius = 0; // square: the top and bottom are as thin as the sides
        strips = stripsOf(o);
        QVERIFY(same(strips[Top], RECT {100, 50, 900, 53}));
        QVERIFY(same(strips[Left], RECT {100, 53, 103, 647}));

        o.radius = 12; // a window lower than two corners: no sides
        o.frame = {0, 0, 300, 20};
        strips = stripsOf(o);
        QVERIFY(same(strips[Top], RECT {0, 0, 300, 10}));
        QVERIFY(same(strips[Bottom], RECT {0, 10, 300, 20}));
        QVERIFY(::IsRectEmpty(&strips[Left]) && ::IsRectEmpty(&strips[Right]));
    }

    void shapeOfARealWindow()
    {
        const TestWindow window(L"置顶测试窗口");
        const Shape s = shapeOf(window.hwnd);
        QVERIFY(!s.shown && s.framed && !s.maximized);
        QVERIFY(s.scale >= 1 && !::IsRectEmpty(&s.monitor) && !::IsRectEmpty(&s.work) && !::IsRectEmpty(&s.frame));
        QVERIFY(!outlineFor(s)); // not shown: no line
        QVERIFY(!shapeOf(nullptr).shown);
    }

    // Pill colour parsing and placement: centred over a visible window, clamped
    // inside the work area, and centred on the work area when minimized or off-screen.
    void noteColoursAndPlacement()
    {
        QCOMPARE(argbOf("#0f6cbd"), std::uint32_t(0xFF0F6CBD));
        QCOMPARE(argbOf("#33ffffff"), std::uint32_t(0x33FFFFFF));
        QCOMPARE(argbOf("0f6cbd"), std::uint32_t(0));
        QCOMPARE(argbOf("#12345"), std::uint32_t(0));
        QCOMPARE(argbOf("#zzzzzz"), std::uint32_t(0));

        const RECT work {0, 0, 1920, 1040};
        const SIZE pill {200, 32};
        // Normal window centred.
        const POINT p1 = notePosition({100, 50, 900, 650}, true, work, pill, 1.f);
        QCOMPARE(p1.x, 400);
        QCOMPARE(p1.y, 62);
        // 150% DPI margin (12 * 1.5 = 18).
        const POINT p2 = notePosition({100, 50, 900, 650}, true, work, {300, 48}, 1.5f);
        QCOMPARE(p2.x, 350);
        QCOMPARE(p2.y, 68);
        // Window partially off left edge: clamped to work.left.
        const POINT p3 = notePosition({-180, 10, 80, 300}, true, work, pill, 1.f);
        QCOMPARE(p3.x, 0);
        QCOMPARE(p3.y, 22);
        // Minimized / off-screen window (useFrame = false): centred at top of
        // work area, NOT jammed into (0, 0) from (-32000, -32000).
        const POINT p4 = notePosition({-32000, -32000, -31840, -31972}, false, work, pill, 1.f);
        QCOMPARE(p4.x, 860);
        QCOMPARE(p4.y, 12);
    }

    // A line lives as long as its window is on top: it goes when asked, when
    // the window comes off the top by another hand, and when it closes.
    void linesComeAndGo()
    {
        QCOMPARE(stripWindows(), 0);
        {
            Borders borders;
            const TestWindow first(L"置顶测试窗口 一");
            const TestWindow second(L"置顶测试窗口 二");
            borders.add(first.hwnd); // not on top: none
            QTest::qWait(100);
            QCOMPARE(stripWindows(), 0);

            QCOMPARE(setPinned(first.hwnd, true), Result::Done);
            QCOMPARE(setPinned(second.hwnd, true), Result::Done);
            borders.add(first.hwnd);
            borders.add(second.hwnd);
            borders.add(first.hwnd); // twice: still one line
            QTRY_COMPARE(stripWindows(), 8);
            borders.remove(second.hwnd);
            QTRY_COMPARE(stripWindows(), 4);
            borders.add(second.hwnd);
            QTRY_COMPARE(stripWindows(), 8);

            QCOMPARE(setPinned(first.hwnd, false), Result::Done); // by anyone
            QTRY_COMPARE(stripWindows(), 4);
            {
                const TestWindow third(L"置顶测试窗口 三");
                QCOMPARE(setPinned(third.hwnd, true), Result::Done);
                borders.add(third.hwnd);
                QTRY_COMPARE(stripWindows(), 8);
            } // closed
            QTRY_COMPARE(stripWindows(), 4);
            borders.clear();
            QTRY_COMPARE(stripWindows(), 0);
            borders.add(second.hwnd);
            QTRY_COMPARE(stripWindows(), 4);
        } // the lines go with their owner
        QCOMPARE(stripWindows(), 0);
    }

    // Drive the real WinShunTopmost.exe over JSON-RPC stdio against off-screen
    // windows owned by this test process (so the plugin sees them as another
    // program's windows): normal window + hidden-owner window, unique ids,
    // pinning, unpin-all, stale-PID guard, non-default action guard, shutdown.
    void protocolEndToEnd()
    {
        const QString exe = QString::fromUtf8(WINSHUN_TOPMOST_EXE);
        QVERIFY2(QFile::exists(exe), qPrintable(exe));

        const TestWindow normal(L"WinShunTopmostNormal_9182", 0, nullptr, true);
        const TestWindow hiddenOwner(L"");
        const TestWindow hiddenOwned(L"WinShunTopmostHiddenOwner_9182", 0, hiddenOwner.hwnd, true);
        QVERIFY(normal.hwnd && hiddenOwner.hwnd && hiddenOwned.hwnd);
        const auto unpinCleanup = qScopeGuard([&] {
            setPinned(normal.hwnd, false);
            setPinned(hiddenOwned.hwnd, false);
        });

        PluginSession session;
        QVERIFY(session.start(reinterpret_cast<const wchar_t*>(exe.utf16())));

        const QJsonObject init = session.request(1, u"initialize"_s,
            {{u"protocolVersion"_s, u"1"_s},
             {u"capabilities"_s, QJsonObject {{u"hostHotkeys"_s, true}}},
             {u"locale"_s, u"zh"_s},
             {u"theme"_s, u"dark"_s},
             {u"settings"_s, QJsonObject {{u"hotkey"_s, u""_s}, {u"border"_s, true}}}});
        QCOMPARE(init.value(u"result"_s).toObject().value(u"name"_s).toString(), u"winshun.topmost"_s);

        // Both the normal window and the hidden-owner window are listed with
        // distinct window:<handle> ids.
        const QJsonObject q1 = session.request(2, u"query"_s,
            {{u"queryId"_s, 1}, {u"command"_s, u"topmost"_s}, {u"text"_s, u"9182"_s}});
        const QJsonArray items1 = q1.value(u"result"_s).toObject().value(u"items"_s).toArray();
        QCOMPARE(items1.size(), 2);
        QJsonObject normalRow, ownedRow;
        for (const QJsonValue& v : items1) {
            const QJsonObject item = v.toObject();
            QVERIFY(item.value(u"id"_s).toString().startsWith(u"window:"_s));
            if (item.value(u"title"_s).toString().contains(u"Normal"_s))
                normalRow = item;
            else if (item.value(u"title"_s).toString().contains(u"HiddenOwner"_s))
                ownedRow = item;
        }
        QVERIFY(!normalRow.isEmpty());
        QVERIFY(!ownedRow.isEmpty());
        QVERIFY(normalRow.value(u"id"_s).toString() != ownedRow.value(u"id"_s).toString());

        // Unexpected action id must be ignored and leave the window unpinned.
        const QJsonObject noop = session.request(3, u"action"_s,
            {{u"command"_s, u"topmost"_s}, {u"action"_s, u"noop"_s}, {u"item"_s, normalRow}});
        QVERIFY(noop.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());
        QVERIFY(!pinned(normal.hwnd));

        // Pin both via default action.
        const QJsonObject a1 = session.request(4, u"action"_s,
            {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, normalRow}});
        QCOMPARE(a1.value(u"result"_s).toObject().value(u"effects"_s).toArray().size(), 1);
        QVERIFY(pinned(normal.hwnd));

        const QJsonObject a2 = session.request(5, u"action"_s,
            {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, ownedRow}});
        QCOMPARE(a2.value(u"result"_s).toObject().value(u"effects"_s).toArray().size(), 1);
        QVERIFY(pinned(hiddenOwned.hwnd));

        // Stale PID row must not unpin the window.
        QJsonObject stale = normalRow;
        QJsonObject staleData = stale.value(u"data"_s).toObject();
        staleData.insert(u"pid"_s, 4);
        staleData.insert(u"on"_s, false);
        stale.insert(u"data"_s, staleData);
        session.request(6, u"action"_s, {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, stale}});
        QVERIFY(pinned(normal.hwnd));

        // Unfiltered query lists both pinned windows and offers "none" (favoritable).
        const QJsonObject q2 = session.request(7, u"query"_s,
            {{u"queryId"_s, 2}, {u"command"_s, u"topmost"_s}, {u"text"_s, u""_s}});
        const QJsonArray items2 = q2.value(u"result"_s).toObject().value(u"items"_s).toArray();
        QJsonObject noneRow;
        for (const QJsonValue& v : items2) {
            if (v.toObject().value(u"id"_s).toString() == u"none")
                noneRow = v.toObject();
        }
        QVERIFY(!noneRow.isEmpty());
        QVERIFY(noneRow.value(u"favorite"_s).toBool());

        // "none" unpins both; running it again with 0 pinned is also clean.
        session.request(8, u"action"_s, {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, noneRow}});
        QVERIFY(!pinned(normal.hwnd));
        QVERIFY(!pinned(hiddenOwned.hwnd));
        const QJsonObject noneAgain = session.request(9, u"action"_s,
            {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, noneRow}});
        QCOMPARE(noneAgain.value(u"result"_s).toObject().value(u"effects"_s).toArray().size(), 1);

        // Pin one again, then shutdown: plugin unpins it and exits cleanly with 0.
        session.request(10, u"action"_s, {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, normalRow}});
        QVERIFY(pinned(normal.hwnd));
        const QJsonObject shut = session.request(11, u"shutdown"_s);
        QVERIFY(shut.contains(u"result"_s));
        QVERIFY(!pinned(normal.hwnd));
        session.closeInput();
        QCOMPARE(session.waitExit(), DWORD(0));
    }
};

QTEST_APPLESS_MAIN(TopmostTest)
#include "tst_topmost.moc"
