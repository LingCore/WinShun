#include "DialogBarVisibility.h"
#include "DialogBarPlacement.h"
#include "platform/DialogOwner.h"
#include "platform/WindowEffects.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QQuickItem>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QTest>

#include <dwmapi.h>

#include <future>
#include <string>
#include <string_view>
#include <thread>

namespace {

HWND handle(QWindow& window)
{
    return reinterpret_cast<HWND>(window.winId());
}

constexpr UINT kZOrderOnly = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;

bool topmost(HWND hwnd)
{
    return ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST;
}

// While the user is working in another program (seen with a windowed game,
// File Explorer and the desktop in front), Windows can ignore this
// process's requests to raise a window over the one in front, to the top of
// its band or into the topmost band, though SetWindowPos succeeds. A window
// merely put in front by a script, given input or a foreground lock, did not
// cause it (2026-10-27). Then the cases below cannot set up the stacking they
// check: each asks for it first, before any of Win顺's code runs, and skips
// if Windows refuses.
constexpr char kNoRaise[] = "Windows ignores this process's requests to raise windows now "
                            "(seen while the user works in another program): run it again when no one is";

// Somewhere above, in Z order.
bool above(HWND top, HWND bottom)
{
    for (HWND next = ::GetWindow(top, GW_HWNDNEXT); next; next = ::GetWindow(next, GW_HWNDNEXT)) {
        if (next == bottom)
            return true;
    }
    return false;
}

// Shown as a foreign dialog is: natively, not activated, unknown to Qt.
void showPassive(QWindow& window)
{
    ::ShowWindow(handle(window), SW_SHOWNOACTIVATE);
}

DWORD cloaked(QQuickWindow& window)
{
    DWORD value = 0;
    ::DwmGetWindowAttribute(handle(window), DWMWA_CLOAKED, &value, sizeof value);
    return value;
}

void prepare(QQuickWindow& window)
{
    window.setFlags(Qt::Tool | Qt::FramelessWindowHint);
    window.setColor(Qt::darkGray);
    window.setGeometry(80, 80, 480, 44);
    window.create();
}

// Deliver a frame from a render thread while the GUI is busy placing the
// bar. A queued reveal must not mark another opening as ready.
void swapFrame(QQuickWindow& window)
{
    std::thread render([&window] {
        emit window.afterSynchronizing();
        emit window.frameSwapped();
    });
    render.join();
}

// An elevated dialog (high integrity) by Win顺's bar (medium): across UIPI.
// A copy of this test at low integrity beside this one at medium meets the
// same boundary, without elevation. Its windows act on the messages below,
// which this side may send down to it.
namespace low {

constexpr wchar_t kClass[] = L"tst_dialogbarvisibility.low";
constexpr UINT kFollow = WM_APP + 1; // lParam: the dialog the companion follows, 0 for none; wParam: elevated
constexpr UINT kFollowOwn = WM_APP + 2; // the companion follows the child's own dialog
constexpr UINT kAdoptMenu = WM_APP + 3; // its menu, as DialogBar::prepareMenuWindow does
constexpr UINT kCanPin = WM_APP + 4; // whether Windows puts the companion on top now (kNoRaise): 1 yes, 2 no

struct Windows {
    HWND companion = nullptr;
    HWND dialog = nullptr; // of the child
    HWND menu = nullptr;
};

Windows g_windows; // the child's

LRESULT CALLBACK childProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case kFollow:
        ws::win::followDialog(g_windows.companion, reinterpret_cast<HWND>(lParam), wParam != 0);
        return 1;
    case kFollowOwn:
        ws::win::followDialog(g_windows.companion, g_windows.dialog, false);
        return 1;
    case kAdoptMenu:
        ws::win::followOwner(g_windows.menu, nullptr);
        ws::win::followOwner(g_windows.menu, g_windows.companion);
        ::ShowWindow(g_windows.menu, SW_SHOWNOACTIVATE);
        return 1;
    case kCanPin: {
        // Asked as followDialog asks it, then let go again.
        ::SetWindowPos(g_windows.companion, HWND_TOPMOST, 0, 0, 0, 0, kZOrderOnly);
        const bool pinned = topmost(g_windows.companion);
        ::SetWindowPos(g_windows.companion, HWND_NOTOPMOST, 0, 0, 0, 0, kZOrderOnly);
        return pinned ? 1 : 2;
    }
    default:
        return ::DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

int runChild()
{
    const HINSTANCE instance = ::GetModuleHandleW(nullptr);
    WNDCLASSW type {};
    type.lpfnWndProc = childProc;
    type.hInstance = instance;
    type.lpszClassName = kClass;
    ::RegisterClassW(&type);
    const auto make = [instance](const wchar_t* name, DWORD exStyle, int y) {
        const HWND hwnd = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | exStyle, kClass, name, WS_POPUP,
            80, y, 160, 40, nullptr, nullptr, instance, nullptr);
        ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        return hwnd;
    };
    // The menu starts on top, as Qt::WindowStaysOnTopHint creates it.
    g_windows = {make(L"companion", 0, 200), make(L"dialog", 0, 260), make(L"menu", WS_EX_TOPMOST, 320)};
    MSG message;
    while (::GetMessageW(&message, nullptr, 0, 0) > 0)
        ::DispatchMessageW(&message);
    return 0;
}

class Child {
public:
    Child() = default;
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child()
    {
        if (!m_process.hProcess)
            return;
        ::TerminateProcess(m_process.hProcess, 0);
        ::WaitForSingleObject(m_process.hProcess, 5000);
        ::CloseHandle(m_process.hThread);
        ::CloseHandle(m_process.hProcess);
    }

    bool start()
    {
        HANDLE own = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(),
                TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_ASSIGN_PRIMARY, &own))
            return false;
        HANDLE token = nullptr;
        const bool duplicated = ::DuplicateTokenEx(own, 0, nullptr, SecurityImpersonation, TokenPrimary, &token);
        ::CloseHandle(own);
        if (!duplicated)
            return false;
        SID_IDENTIFIER_AUTHORITY authority = SECURITY_MANDATORY_LABEL_AUTHORITY;
        PSID sid = nullptr;
        bool started = false;
        if (::AllocateAndInitializeSid(&authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &sid)) {
            TOKEN_MANDATORY_LABEL label {{sid, SE_GROUP_INTEGRITY}};
            wchar_t exe[MAX_PATH] {};
            ::GetModuleFileNameW(nullptr, exe, MAX_PATH);
            std::wstring line = L"\"" + std::wstring(exe) + L"\" --low-companion";
            STARTUPINFOW startup {sizeof startup};
            started = ::SetTokenInformation(token, TokenIntegrityLevel, &label, sizeof label + ::GetLengthSid(sid))
                && ::CreateProcessAsUserW(token, nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                    nullptr, nullptr, &startup, &m_process);
            ::FreeSid(sid);
        }
        ::CloseHandle(token);
        for (int i = 0; started && i < 200 && !found(); ++i)
            ::Sleep(25);
        return started && found();
    }

    const Windows& windows() const { return m_windows; }

    LRESULT send(UINT message, HWND target = nullptr, bool elevated = false) const
    {
        DWORD_PTR result = 0;
        ::SendMessageTimeoutW(m_windows.companion, message, elevated, reinterpret_cast<LPARAM>(target),
            SMTO_ABORTIFHUNG, 5000, &result);
        return static_cast<LRESULT>(result);
    }

private:
    bool found()
    {
        ::EnumWindows(
            [](HWND hwnd, LPARAM self) -> BOOL {
                auto& child = *reinterpret_cast<Child*>(self);
                DWORD process = 0;
                ::GetWindowThreadProcessId(hwnd, &process);
                wchar_t name[32] {};
                if (process != child.m_process.dwProcessId || !::GetClassNameW(hwnd, name, 32)
                    || std::wstring_view(name) != kClass || !::GetWindowTextW(hwnd, name, 32))
                    return TRUE;
                const std::wstring_view title(name);
                HWND& slot = title == L"companion" ? child.m_windows.companion
                    : title == L"dialog"           ? child.m_windows.dialog
                                                   : child.m_windows.menu;
                slot = hwnd;
                return TRUE;
            },
            reinterpret_cast<LPARAM>(this));
        return m_windows.companion && m_windows.dialog && m_windows.menu;
    }

    PROCESS_INFORMATION m_process {};
    Windows m_windows;
};

} // namespace low

} // namespace

class PresentedWindow : public QQuickWindow {
    Q_OBJECT
public:
    int presentations = 0;
    DWORD cloakAtPresentation = DWORD(-1);
public slots:
    void presentNumberHints()
    {
        ++presentations;
        cloakAtPresentation = cloaked(*this);
    }
};

class DialogBarVisibilityTest : public QObject {
    Q_OBJECT

private slots:
    void presentationNotificationFollowsNativeReveal()
    {
        PresentedWindow window;
        prepare(window);
        ws::DialogBarVisibility visibility;
        visibility.setWindow(&window);
        visibility.show();
        QCOMPARE(window.presentations, 0);
        swapFrame(window);
        QTRY_COMPARE_WITH_TIMEOUT(window.presentations, 1, 1500);
        QCOMPARE(window.cloakAtPresentation, DWORD(0));
        QVERIFY(visibility.isRevealed());
        visibility.hide();
        swapFrame(window);
        QTest::qWait(20);
        QCOMPARE(window.presentations, 1); // a frame from the closed opening cannot start another wait
    }

    // 自动 and 下方 (#362): below while the bar itself fits there, its list
    // opening upward, as the dialog moves and grows; beside only when not
    // even the bar does. A side set: there where it fits, else below by two
    // rows. At 150%: the bar and two rows 242 px, a side 726.
    void placementKeepsTheBarBelowWhileItFits()
    {
        using namespace ws::dialogbar;
        const auto side = [](bool bar, int below, int left, int right, Side preferred, Side current) {
            return chooseSide(bar, below, left, right, 242, 726, preferred, current);
        };
        for (Side set : {Side::Auto, Side::Below}) {
            for (int below : {260, 242, 200, 120, 0})
                QCOMPARE(side(true, below, 800, 800, set, Side::Below), Side::Below);
            QCOMPARE(side(true, 0, 800, 800, set, Side::Right), Side::Below); // back as soon as the bar fits
            QCOMPARE(side(false, 0, 800, 800, set, Side::Below), Side::Right); // not even the bar: beside
            QCOMPARE(side(false, 0, 800, 300, set, Side::Below), Side::Left);
            QCOMPARE(side(false, 0, 300, 300, set, Side::Below), Side::Below); // nowhere: place() puts it above or over
        }
        QCOMPARE(side(false, 0, 800, 800, Side::Auto, Side::Left), Side::Left); // keeps its side
        QCOMPARE(side(true, 300, 800, 800, Side::Left, Side::Below), Side::Left);
        QCOMPARE(side(true, 300, 100, 800, Side::Left, Side::Below), Side::Below);
        QCOMPARE(side(true, 200, 800, 800, Side::Right, Side::Below), Side::Right);
        QCOMPARE(side(true, 260, 800, 300, Side::Right, Side::Below), Side::Below);
    }

    // Where the bar goes under a dialog (#362), 150%: gap 6, bar 66, work
    // area to 1000, a 72 px taskbar under it (screen to 1072).
    void barTopUnderGoesOverTheTaskbar()
    {
        using ws::dialogbar::barTopUnder;
        QCOMPARE(barTopUnder(900, 1000, 1072, 6, 66), std::optional<int>(906)); // in the work area
        QCOMPARE(barTopUnder(960, 1000, 1072, 6, 66), std::optional<int>(966)); // reaching over the taskbar
        QCOMPARE(barTopUnder(1000, 1000, 1072, 6, 66), std::optional<int>(1006)); // maximised: on the taskbar
        QCOMPARE(barTopUnder(1000, 1000, 1060, 6, 66), std::optional<int>(994)); // a lower taskbar: a little over the dialog
        QCOMPARE(barTopUnder(1000, 1000, 1000, 6, 66), std::nullopt); // no taskbar under it
        QCOMPARE(barTopUnder(1072, 1000, 1072, 6, 66), std::nullopt); // down to the screen's edge
    }

    // The line that asks under the bar ("以后自动转到资源管理器的文件夹？"): a
    // dialog low on the screen left it room only above the bar, over the
    // dialog's buttons. At 150% as above, the line 60 px. The bar and the line
    // go in the work area or over the taskbar; the bar comes up over the
    // dialog's edge for the line by a quarter of itself at most; else nothing
    // (place() then puts the bar alone, still under the dialog, and does not
    // ask this time: the bar does not leave the buttons for a side).
    void theLineThatAsksHasRoomUnderTheBar()
    {
        using namespace ws::dialogbar;
        QCOMPARE(barTopUnder(800, 1000, 1072, 6, 66, 60), std::optional<int>(806)); // all in the work area
        QCOMPARE(barTopUnder(900, 1000, 1072, 6, 66, 60), std::optional<int>(906)); // the line over the taskbar
        QCOMPARE(barTopUnder(950, 1000, 1072, 6, 66, 60), std::optional<int>(946)); // a little over the dialog's edge
        QCOMPARE(barTopUnder(970, 1000, 1072, 6, 66, 60), std::nullopt); // would cover its buttons
        QCOMPARE(barTopUnder(1000, 1000, 1072, 6, 66, 60), std::nullopt); // against the taskbar: no room for the line
        QCOMPARE(barTopUnder(970, 1000, 1072, 6, 66, 0), std::optional<int>(976)); // the bar alone: still under it
        QCOMPARE(barTopUnder(1000, 1000, 1072, 6, 66, 0), std::optional<int>(1006));
        QVERIFY(fitsUnder(970, 1000, 1072, 6, 66, false)); // the side is chosen by the bar alone

        // Beside a dialog (the line goes below the bar in the work area, else above it).
        QVERIFY(!askGoesAbove(300, 60, 1000));
        QVERIFY(askGoesAbove(960, 60, 1000));
    }

    // Beside a dialog the bar is level with the dialog's bottom edge, by its
    // buttons and the file name (150%: bar 66, work area 0 to 1000): the
    // shortest way from them, not at the top, across the dialog's height.
    void theBarBesideTheDialogIsByItsButtons()
    {
        using ws::dialogbar::barTopBeside;
        QCOMPARE(barTopBeside(900, 0, 1000, 66), 834); // its bottom on the dialog's
        QCOMPARE(barTopBeside(1000, 0, 1000, 66), 934); // a dialog against the taskbar
        QCOMPARE(barTopBeside(1100, 0, 1000, 66), 934); // reaching past the work area: kept in it
        QCOMPARE(barTopBeside(40, 0, 1000, 66), 0); // a dialog higher than the bar is: kept in the work area
        QCOMPARE(barTopBeside(500, 30, 1000, 66), 434);
    }

    // Another program's strip against the dialog (Pulse's jump bar, topmost as
    // ours and put up after it) hid the bar: the room it takes is left to it.
    // As measured with Pulse 1.0.62 at 150 %: the dialog's frame to 1462, the
    // strip right under it down to the work area's 1528, a screen to 1600.
    void anotherProgramsStripIsGoneAround()
    {
        using namespace ws::dialogbar;
        const Box dialog {1149, 424, 2551, 1462};
        const auto taken = [&](const Box& strip) {
            const Taken t = takenByStrip(dialog, strip, 12);
            return std::pair(t.above, t.below);
        };
        QCOMPARE(taken({1158, 1462, 2551, 1528}), std::pair(0, 66)); // under it
        QCOMPARE(taken({1158, 1470, 2551, 1536}), std::pair(0, 74)); // a little off it
        QCOMPARE(taken({1158, 358, 2551, 424}), std::pair(66, 0)); // flipped over it
        QCOMPARE(taken({1158, 1400, 2551, 1466}), std::pair(0, 4)); // held up by the screen's edge
        QCOMPARE(taken({1158, 1500, 2551, 1566}), std::pair(0, 0)); // apart from it
        QCOMPARE(taken({0, 1462, 1100, 1528}), std::pair(0, 0)); // beside it
        QCOMPARE(taken({1158, 440, 2551, 506}), std::pair(0, 0)); // inside its top edge

        // Kept while the strip is down, and as it lags behind a moving dialog;
        // gone over to the other side, the first is free again.
        Taken kept;
        const auto after = [&](const Taken& now) {
            keepTaken(kept, now);
            return std::pair(kept.above, kept.below);
        };
        QCOMPARE(after({0, 66}), std::pair(0, 66));
        QCOMPARE(after({0, 0}), std::pair(0, 66));
        QCOMPARE(after({0, 40}), std::pair(0, 66));
        QCOMPARE(after({66, 0}), std::pair(66, 0));

        // Under the strip only the taskbar is left: a bar free to pick its side
        // goes beside the dialog instead of over the taskbar.
        QVERIFY(fitsUnder(1528, 1528, 1600, 6, 66, false)); // #362, as before
        QVERIFY(!fitsUnder(1528, 1528, 1600, 6, 66, true));
        QVERIFY(fitsUnder(1300, 1528, 1600, 6, 66, true)); // room under the strip
        QVERIFY(!fitsUnder(1600, 1528, 1600, 6, 66, false)); // none anywhere under it

        // The line that asks, under the bar: it takes a little of the taskbar
        // before it would go up over that strip (measured: 4 px short).
        QVERIFY(!askGoesAbove(1472, 60, 1600));
        QVERIFY(askGoesAbove(1560, 60, 1600)); // not even on the screen
    }

    // Never owned by the dialog: an owner on another thread joins the input of
    // the two (#95). Topmost while it follows a dialog, whichever band that one
    // is in, and not after; the dialog untouched.
    void companionIsOnTopByADialog()
    {
        QQuickWindow dialog;
        QQuickWindow companion;
        prepare(dialog);
        prepare(companion);
        const HWND box = handle(dialog);
        const HWND bar = handle(companion);
        const HWND foreground = ::GetForegroundWindow();
        ws::win::followDialog(bar, box, false);
        if (!topmost(bar))
            QSKIP(kNoRaise);
        QCOMPARE(::GetWindow(bar, GW_OWNER), HWND(nullptr));
        QVERIFY(!topmost(box));
        ::SetWindowPos(box, HWND_TOPMOST, 0, 0, 0, 0, kZOrderOnly);
        ws::win::followDialog(bar, box, false);
        QCOMPARE(::GetWindow(bar, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(bar));
        QCOMPARE(::GetWindow(box, GW_HWNDPREV), bar); // a topmost dialog: right above it
        QQuickWindow other;
        prepare(other);
        ws::win::followDialog(bar, handle(other), false);
        QCOMPARE(::GetWindow(bar, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(bar));
        QVERIFY(topmost(box));
        QVERIFY(!topmost(handle(other)));
        // Had the bar an owner (as #95's first fix gave it), it lets go of it.
        ::SetWindowLongPtrW(bar, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(box));
        ws::win::followDialog(bar, handle(other), false);
        QCOMPARE(::GetWindow(bar, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(bar));
        QVERIFY(topmost(box));
        QCOMPARE(::GetForegroundWindow(), foreground);
        ws::win::followDialog(bar, nullptr, false);
        QVERIFY(!topmost(bar));
        QVERIFY(topmost(box));
    }
    // Each real dialog is on another thread: never the bar's owner, so its
    // closing cannot take the bar along either.
    void foreignThreadDialogNeverOwnsTheBar()
    {
        std::promise<std::pair<HWND, DWORD>> ready;
        auto handleReady = ready.get_future();
        std::jthread foreign([&] {
            const HWND dialog = ::CreateWindowExW(0, L"STATIC", L"isolated dialog", WS_POPUP,
                0, 0, 200, 200, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
            MSG message;
            ::PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
            ready.set_value({dialog, ::GetCurrentThreadId()});
            while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
                ::TranslateMessage(&message);
                ::DispatchMessageW(&message);
            }
            ::DestroyWindow(dialog);
        });
        const auto [box, thread] = handleReady.get();
        QQuickWindow companion;
        prepare(companion);
        const HWND bar = handle(companion);
        ws::win::followDialog(bar, box, false);
        const HWND owner = ::GetWindow(bar, GW_OWNER);
        const bool rightAbove = above(bar, box);
        ::PostThreadMessageW(thread, WM_QUIT, 0, 0);
        foreign.join();
        QCOMPARE(owner, HWND(nullptr));
        QVERIFY(rightAbove);
        QVERIFY(!::IsWindow(box));
        QVERIFY(::IsWindow(bar));
    }

    void shownCompanionStaysAboveDialogAndPinnedOwner()
    {
        QQuickWindow pin;
        QQuickWindow dialog;
        QQuickWindow companion;
        prepare(pin);
        prepare(dialog);
        prepare(companion);
        const HWND pinned = handle(pin);
        const HWND owner = handle(dialog);
        const HWND bar = handle(companion);
        // A passive pin -> save dialog -> search bar, without taking focus
        // from the user's actual foreground window.
        ::SetWindowLongPtrW(owner, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(pinned));
        ::SetWindowPos(pinned, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (!topmost(pinned)) {
            ::SetWindowLongPtrW(owner, GWLP_HWNDPARENT, 0);
            QSKIP(kNoRaise);
        }
        ::ShowWindow(pinned, SW_SHOWNOACTIVATE);
        ::ShowWindow(owner, SW_SHOWNOACTIVATE);
        ws::DialogBarVisibility visibility;
        visibility.setWindow(&companion);
        const HWND foreground = ::GetForegroundWindow();
        visibility.show(owner);
        QTRY_VERIFY(visibility.isRevealed());
        QCOMPARE(::GetWindow(bar, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(bar));
        QVERIFY(topmost(pinned));
        QVERIFY(topmost(owner));
        QCOMPARE(::GetWindow(owner, GW_HWNDPREV), bar);
        QVERIFY(above(owner, pinned));
        visibility.hide();
        QQuickWindow ordinary;
        prepare(ordinary);
        visibility.show(handle(ordinary));
        QTRY_VERIFY(visibility.isRevealed());
        QCOMPARE(::GetWindow(bar, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(bar));
        QVERIFY(!topmost(handle(ordinary)));
        QVERIFY(topmost(pinned));
        QVERIFY(topmost(owner));
        QCOMPARE(::GetForegroundWindow(), foreground);
        visibility.hide();
        // The dialog's own owner: let go of before Qt destroys these windows in reverse lifetime order.
        ::SetWindowLongPtrW(owner, GWLP_HWNDPARENT, 0);
    }

    // The bar comes up over its dialog from under the windows behind (the
    // #104 live test) and over what the dialog's program keeps in front of it
    // (an editor's floating panel: Photoshop's lay over the bar's end, and the
    // bar flickered as panels were raised). No other window moves or changes
    // band, and what is raised afterwards stays under the bar.
    void companionComesOverWhatTheProgramRaises()
    {
        QQuickWindow pin;
        QQuickWindow behind;
        QQuickWindow dialog;
        QQuickWindow panel;
        QQuickWindow companion;
        for (QQuickWindow* window : {&pin, &behind, &dialog, &panel, &companion})
            prepare(*window);
        const HWND pinned = handle(pin);
        const HWND owner = handle(dialog);
        const HWND tool = handle(panel);
        const HWND bar = handle(companion);
        ::SetWindowPos(pinned, HWND_TOPMOST, 0, 0, 0, 0, kZOrderOnly);
        for (QQuickWindow* window : {&pin, &behind, &dialog, &panel, &companion})
            showPassive(*window);
        const HWND foreground = ::GetForegroundWindow();
        // The bar under them all, the panel raised over the dialog.
        ::SetWindowPos(bar, HWND_BOTTOM, 0, 0, 0, 0, kZOrderOnly);
        ::SetWindowPos(handle(behind), HWND_TOP, 0, 0, 0, 0, kZOrderOnly);
        ::SetWindowPos(owner, HWND_TOP, 0, 0, 0, 0, kZOrderOnly);
        ::SetWindowPos(tool, HWND_TOP, 0, 0, 0, 0, kZOrderOnly);
        const HWND overPanel = ::GetWindow(tool, GW_HWNDPREV);
        if (overPanel && !topmost(overPanel))
            QSKIP(kNoRaise);
        QVERIFY(above(tool, owner) && above(owner, handle(behind)) && above(handle(behind), bar));
        ws::win::followDialog(bar, owner, false);
        if (!topmost(bar))
            QSKIP(kNoRaise);
        QCOMPARE(::GetWindow(bar, GW_OWNER), HWND(nullptr));
        QVERIFY(above(bar, tool));
        QVERIFY(above(tool, owner));
        QVERIFY(above(owner, handle(behind)));
        QVERIFY(!topmost(owner));
        QVERIFY(!topmost(tool));
        QVERIFY(topmost(pinned));
        // The program raises its panel again, and the dialog: the bar stays over both.
        ::SetWindowPos(tool, HWND_TOP, 0, 0, 0, 0, kZOrderOnly);
        ::SetWindowPos(owner, HWND_TOP, 0, 0, 0, 0, kZOrderOnly);
        QVERIFY(above(bar, tool));
        QVERIFY(above(bar, owner));
        // Followed again (the dialog's thread restacked): the bar is not moved
        // among the topmost windows, so one shown over it meanwhile (a list
        // the dialog dropped down) stays over it.
        ::SetWindowPos(pinned, HWND_TOPMOST, 0, 0, 0, 0, kZOrderOnly);
        if (above(pinned, bar)) {
            ws::win::followDialog(bar, owner, false);
            QVERIFY(above(pinned, bar));
        }
        QCOMPARE(::GetForegroundWindow(), foreground);
        ws::win::followDialog(bar, nullptr, false);
        QVERIFY(!topmost(bar));
    }
    // Through a real Qt show.
    void shownCompanionComesUpOverWindowsBehind()
    {
        QQuickWindow dialog;
        QQuickWindow behind;
        QQuickWindow companion;
        for (QQuickWindow* window : {&dialog, &behind, &companion})
            prepare(*window);
        const HWND owner = handle(dialog);
        const HWND bar = handle(companion);
        showPassive(behind);
        showPassive(dialog);
        ::SetWindowPos(handle(behind), HWND_TOP, 0, 0, 0, 0, kZOrderOnly);
        ::SetWindowPos(owner, HWND_TOP, 0, 0, 0, 0, kZOrderOnly);
        ::SetWindowPos(bar, HWND_BOTTOM, 0, 0, 0, 0, kZOrderOnly);
        ws::DialogBarVisibility visibility;
        visibility.setWindow(&companion);
        const HWND foreground = ::GetForegroundWindow();
        visibility.show(owner);
        QTRY_VERIFY(visibility.isRevealed());
        QCOMPARE(::GetWindow(bar, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(bar));
        QVERIFY(above(bar, owner));
        QVERIFY(above(bar, handle(behind)));
        QCOMPARE(::GetForegroundWindow(), foreground);
        visibility.hide();
    }

    void menuStaysAboveTheBar_data()
    {
        QTest::addColumn<bool>("pinnedDialog");
        QTest::newRow("bar by a normal dialog") << false;
        QTest::newRow("bar by a pinned dialog") << true;
    }

    // A menu or tip, as DialogBar::prepareMenuWindow (without its styling) and
    // ContextMenu.popup() treat it: owned by the bar, on top as it is, above it.
    // Dropping its own on-top flag demotes neither the bar nor a pinned dialog.
    // A pinned dialog clicked into comes up over both: the bar, following it
    // again, takes the menu along. An ordinary one cannot.
    void menuStaysAboveTheBar()
    {
        QFETCH(bool, pinnedDialog);
        QQuickWindow dialog;
        QQuickWindow companion;
        QQuickWindow menu;
        prepare(dialog);
        prepare(companion);
        menu.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
        menu.setColor(Qt::gray);
        menu.setGeometry(100, 140, 240, 120);
        menu.create();
        const HWND owner = handle(dialog);
        const HWND bar = handle(companion);
        const HWND popup = handle(menu);
        if (pinnedDialog)
            ::SetWindowPos(owner, HWND_TOPMOST, 0, 0, 0, 0, kZOrderOnly);
        showPassive(dialog);
        ws::win::followDialog(bar, owner, false);
        showPassive(companion);
        if (!topmost(bar))
            QSKIP(kNoRaise);
        const HWND foreground = ::GetForegroundWindow();
        menu.setProperty("_q_showWithoutActivating", true);
        menu.setTransientParent(nullptr);
        ws::win::followOwner(popup, nullptr);
        menu.setFlag(Qt::WindowStaysOnTopHint, false);
        menu.setTransientParent(&companion);
        ws::win::followOwner(popup, bar);
        menu.show();
        menu.raise();
        QCOMPARE(::GetWindow(popup, GW_OWNER), bar);
        QVERIFY(above(popup, bar));
        QVERIFY(above(bar, owner));
        QVERIFY(topmost(popup));
        QVERIFY(topmost(bar));
        QCOMPARE(topmost(owner), pinnedDialog);
        ::SetWindowPos(owner, HWND_TOP, 0, 0, 0, 0, kZOrderOnly);
        QCOMPARE(above(owner, bar), pinnedDialog);
        ws::win::followDialog(bar, owner, false);
        QVERIFY(above(bar, owner));
        if (pinnedDialog)
            QCOMPARE(::GetWindow(owner, GW_HWNDPREV), bar);
        QVERIFY(above(popup, bar));
        QCOMPARE(::GetWindow(popup, GW_OWNER), bar);
        QVERIFY(topmost(popup));
        QVERIFY(topmost(bar));
        QCOMPARE(topmost(owner), pinnedDialog);
        QCOMPARE(::GetForegroundWindow(), foreground);
        menu.hide();
        menu.setTransientParent(nullptr);
        ws::win::followOwner(popup, nullptr);
    }

    // An elevated dialog: the bar is topmost and unowned, its menu above it,
    // as before #95 (it shows only while that dialog is in front). By a dialog
    // it can follow it is on top as well; by none, it is neither owned nor on
    // top. Across a real integrity boundary: the low
    // copy's bar by this side's window.
    void elevatedDialogKeepsCompanionOnTop()
    {
        QQuickWindow elevated; // of higher integrity than the child
        prepare(elevated);
        showPassive(elevated);
        const HWND higher = handle(elevated);
        const HWND foreground = ::GetForegroundWindow();
        low::Child child;
        QVERIFY2(child.start(), "the low-integrity copy did not start");
        const LRESULT canPin = child.send(low::kCanPin);
        QVERIFY(canPin == 1 || canPin == 2);
        if (canPin == 2)
            QSKIP(kNoRaise);
        const low::Windows& its = child.windows();
        QCOMPARE(child.send(low::kFollow, higher, true), LRESULT(1));
        QCOMPARE(::GetWindow(its.companion, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(its.companion));
        QVERIFY(!topmost(higher));
        QCOMPARE(child.send(low::kFollow, higher, true), LRESULT(1)); // again: as it is
        QCOMPARE(::GetWindow(its.companion, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(its.companion));
        QCOMPARE(child.send(low::kAdoptMenu), LRESULT(1));
        QCOMPARE(::GetWindow(its.menu, GW_OWNER), its.companion);
        QVERIFY(topmost(its.menu));
        QVERIFY(above(its.menu, its.companion));
        QCOMPARE(child.send(low::kFollowOwn), LRESULT(1));
        QCOMPARE(::GetWindow(its.companion, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(its.companion));
        QVERIFY(!topmost(its.dialog));
        QVERIFY(above(its.companion, its.dialog));
        QVERIFY(above(its.menu, its.companion));
        QCOMPARE(child.send(low::kAdoptMenu), LRESULT(1));
        QVERIFY(topmost(its.menu));
        QVERIFY(above(its.menu, its.companion));
        QCOMPARE(child.send(low::kFollow, higher, true), LRESULT(1));
        QCOMPARE(::GetWindow(its.companion, GW_OWNER), HWND(nullptr));
        QVERIFY(topmost(its.companion));
        QVERIFY(!topmost(its.dialog));
        QVERIFY(!topmost(higher));
        QCOMPARE(child.send(low::kFollow), LRESULT(1));
        QCOMPARE(::GetWindow(its.companion, GW_OWNER), HWND(nullptr));
        QVERIFY(!topmost(its.companion));
        QCOMPARE(::GetForegroundWindow(), foreground);
    }

    void frameWaitsForGuiReveal()
    {
        QQuickWindow window;
        prepare(window);
        ws::DialogBarVisibility visibility;
        visibility.setWindow(&window);
        visibility.show();
        QVERIFY(window.isVisible());
        QVERIFY(cloaked(window) != 0);
        swapFrame(window);
        QVERIFY(!visibility.isRevealed());
        QTRY_VERIFY(visibility.isRevealed());
        QCOMPARE(cloaked(window), DWORD(0));
    }

    void previousFrameCannotRevealNewOpening()
    {
        QQuickWindow window;
        prepare(window);
        ws::DialogBarVisibility visibility;
        visibility.setWindow(&window);
        visibility.show();
        swapFrame(window);
        visibility.hide();
        visibility.show();
        // Deliver only the old posted frame, without drawing a new one.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QVERIFY(!visibility.isRevealed());
        QVERIFY(cloaked(window) != 0);
        QTRY_VERIFY(visibility.isRevealed());
        QCOMPARE(cloaked(window), DWORD(0));
    }

    void frameInFlightCannotRevealNewOpening()
    {
        QQuickWindow window;
        prepare(window);
        ws::DialogBarVisibility visibility;
        visibility.setWindow(&window);
        visibility.show();
        std::thread synchronize([&window] { emit window.afterSynchronizing(); });
        synchronize.join();
        visibility.hide();
        visibility.show();
        std::thread present([&window] { emit window.frameSwapped(); });
        present.join();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QVERIFY(!visibility.isRevealed());
        QVERIFY(cloaked(window) != 0);
        QTRY_VERIFY(visibility.isRevealed());
    }

    void externalHideKeepsNativeWindow_data()
    {
        QTest::addColumn<bool>("close");
        QTest::newRow("Qt hide") << false;
        QTest::newRow("Qt close") << true;
    }

    void externalHideKeepsNativeWindow()
    {
        QFETCH(bool, close);
        QQuickWindow window;
        prepare(window);
        ws::DialogBarVisibility visibility;
        visibility.setWindow(&window);
        visibility.show();
        QTRY_VERIFY(visibility.isRevealed());
        const HWND beforeClose = handle(window);
        if (close)
            window.close(); // close/Alt+F4, outside DialogBar::hideWindow
        else
            window.hide();
        QVERIFY(!window.isVisible());
        QVERIFY(!visibility.isRevealed());
        visibility.hide(); // cleanup must also work after Qt already hid it
        QVERIFY(!visibility.isRevealed());
        QVERIFY(::IsWindow(beforeClose));
        visibility.show();
        QTRY_VERIFY(visibility.isRevealed());
        QCOMPARE(handle(window), beforeClose); // DialogJump's companion HWND stays valid
    }

    void nativeHiddenWindowRecoversWithoutActivation()
    {
        QQuickWindow window;
        prepare(window);
        ws::DialogBarVisibility visibility;
        visibility.setWindow(&window);
        visibility.show();
        QTRY_VERIFY(visibility.isRevealed());
        ::ShowWindow(handle(window), SW_HIDE);
        QVERIFY(window.isVisible());
        QVERIFY(!::IsWindowVisible(handle(window)));
        visibility.show();
        QTRY_VERIFY_WITH_TIMEOUT(::IsWindowVisible(handle(window)), 1500);
        QTRY_VERIFY(visibility.isRevealed());
        QVERIFY(::GetForegroundWindow() != handle(window));
        QVERIFY(visibility.isRevealed());
    }

    // GitHub #631. Hidden on a 150% screen and put by a dialog on a 100% one,
    // the bar was told its size by Qt in the scale of the screen it had left
    // (Windows sizes a window before it tells of the other scale): its content
    // two thirds of the window, the window's edge drawn across the bar, until
    // the list opened. The size it is told is the one it has.
    void contentFillsTheWindowToldASizeInAnotherScale()
    {
        QQuickWindow window;
        prepare(window);
        ws::win::styleFramelessWindow(&window);
        window.resize(500, 50);
        QTRY_COMPARE(window.contentItem()->size(), QSizeF(500, 50));
        const QSize real = window.size();
        for (const qreal scale : {1 / 1.5, 1.5}) {
            QResizeEvent told((QSizeF(real) * scale).toSize(), real);
            QCoreApplication::sendEvent(&window, &told);
            QCOMPARE(window.size(), real);
            QCOMPARE(window.contentItem()->size(), QSizeF(real));
        }
        window.resize(540, 62); // and a size it does get
        QTRY_COMPARE(window.contentItem()->size(), QSizeF(540, 62));
    }

    void timeoutShowsWindowWithoutFrameSignal()
    {
        QQuickWindow window;
        prepare(window);
        ws::DialogBarVisibility visibility;
        visibility.setWindow(&window);
        const QSignalBlocker noFrameSignal(&window);
        visibility.show();
        QTRY_VERIFY_WITH_TIMEOUT(visibility.isRevealed(), 1500);
        QVERIFY(visibility.isRevealed());
        QVERIFY(::IsWindowVisible(handle(window)));
        QCOMPARE(cloaked(window), DWORD(0));
        visibility.hide();
        QVERIFY(!visibility.isRevealed());
        QVERIFY(!window.isVisible());
    }
};

int main(int argc, char** argv)
{
    if (argc > 1 && std::string_view(argv[1]) == "--low-companion")
        return low::runChild();
    QGuiApplication app(argc, argv);
    DialogBarVisibilityTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_dialogbarvisibility.moc"
