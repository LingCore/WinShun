#include "Placement.h"
#include "SavedWindowSize.h"
#include "WindowAvoidance.h"
#include "platform/IniStore.h"
#include "platform/WindowEffects.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QScreen>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>

#include <windows.h>

#include <cmath>
#include <memory>

using namespace Qt::StringLiterals;

namespace {

// The file as written: the code under test writes it on ini::write()'s thread.
QString settled(const QString& file)
{
    ws::ini::flush(std::chrono::seconds(10));
    return file;
}


// A window as ours (frameless: all of it client area), at the settings
// window's size; hidden, so the user's desktop stays as it was.
std::unique_ptr<QWindow> settingsLikeWindow()
{
    auto window = std::make_unique<QWindow>();
    window->setFlags(Qt::Window | Qt::FramelessWindowHint);
    window->resize(920, 720);
    window->setMinimumSize({760, 420});
    window->create();
    return window;
}

void nativeResize(QWindow& window, QSize logical)
{
    const qreal dpr = window.devicePixelRatio();
    ::SetWindowPos(reinterpret_cast<HWND>(window.winId()), nullptr, 0, 0, qRound(logical.width() * dpr),
        qRound(logical.height() * dpr), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// The system's sizing loop: an edge dragged sends WM_SIZING, a move does not.
void sizingLoop(QWindow& window, QSize to, bool edge)
{
    const HWND hwnd = reinterpret_cast<HWND>(window.winId());
    ::SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
    nativeResize(window, to);
    if (edge) {
        RECT rect {};
        ::GetWindowRect(hwnd, &rect);
        ::SendMessageW(hwnd, WM_SIZING, WMSZ_BOTTOMRIGHT, reinterpret_cast<LPARAM>(&rect));
    }
    ::SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
}

} // namespace

class DisplayGeometryTest : public QObject {
    Q_OBJECT
private slots:

    // The delayed display restore is too late for the first frame. Simulate a
    // hidden window retaining its previous pixel extent in either direction.
    void hiddenPopupFitsBeforeShow()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        QWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint);
        const QSize content(480, 300);
        window.resize(content);
        window.create();
        ws::Placement placement(temporary.filePath(u"state.ini"_s), u"Clipboard"_s);
        placement.setWindow(&window);
        placement.setContentSize(content);
        for (QScreen* screen : QGuiApplication::screens()) {
            for (const qreal ratio : {1.25 / 1.50, 1.50 / 1.25}) {
                nativeResize(window, content * ratio);
                placement.placeOn(screen);
                QCOMPARE(window.size(), content);
                nativeResize(window, content * ratio);
                const QRect work = screen->availableGeometry();
                placement.attach(QRect(work.bottomRight() - QPoint(8, 8), QSize(1, 1)), screen);
                QCOMPARE(window.size(), content);
                QVERIFY(work.contains(window.geometry()));
                QVERIFY(!window.isVisible());
            }
        }
    }

    void centeringKeepsSizeAndSavesEachMode()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString statePath = temporary.filePath(u"state.ini"_s);
        for (QScreen* screen : QGuiApplication::screens()) {
            QWindow window;
            window.setFlags(Qt::FramelessWindowHint);
            window.setScreen(screen);
            window.resize(640, 300);
            window.create();
            ws::Placement placement(statePath, u"Launcher"_s);
            placement.setWindow(&window);
            placement.setRoomNeeded(240);
            placement.placeOn(screen);
            const QRect area = screen->availableGeometry();
            for (const bool panel : {false, true}) {
                if (panel) placement.enterPanel(screen);
                else placement.attach(QRect(area.topLeft() + QPoint(40, 20), QSize(200, 40)), screen);
                const QSize size = window.size();
                placement.centerOnScreen();
                const QPoint target(area.x() + (area.width() - size.width()) / 2,
                    area.y() + (area.height() - size.height()) / 2);
                QVERIFY((window.position() - target).manhattanLength() <= 2);
                QCOMPARE(window.size(), size);
                QVERIFY(!placement.atTaskbar());
                QVERIFY(!placement.above());
                const QPoint centered = window.position();
                if (panel) {
                    placement.leavePanel();
                    placement.enterPanel(screen);
                } else {
                    window.setPosition(area.topLeft());
                    placement.placeOn(screen);
                }
                QVERIFY((window.position() - centered).manhattanLength() <= 2);
                QSettings state(settled(statePath), QSettings::IniFormat);
                // Native pixel alignment can move a half-pixel centre by one pixel.
                QVERIFY(std::abs(state.value(panel ? u"Panel/CenterX"_s : u"Launcher/CenterX"_s).toReal() - 0.5)
                    * area.width() <= 1);
                QVERIFY(state.value(panel ? u"Panel/Top"_s : u"Launcher/Top"_s).toReal() > 0);
            }
        }
    }

    // GitHub #712: opened on one monitor after another, whatever their scales,
    // it comes up in the middle each time. As App shows the search window:
    // placed while hidden, shown cloaked, slid in; as wide as Main.qml binds it.
    void launcherOpensInTheMiddleOfEveryScreen()
    {
        const QList<QScreen*> screens = QGuiApplication::screens();
        if (screens.size() < 2)
            QSKIP("One monitor only: nothing to move between");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        QWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.resize(760, 420);
        window.create();
        ws::win::setCloaked(&window, true); // never seen
        ws::Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
        connect(&placement, &ws::Placement::boxWidthChanged, &window, [&] { window.setWidth(placement.boxWidth()); });
        placement.rememberWidth(760, 640);
        placement.setWindow(&window);
        placement.setContentSize({760, 420});
        QList<QScreen*> order;
        for (int round = 0; round < 2; ++round)
            order += screens;
        order += QList<QScreen*>(screens.rbegin(), screens.rend());
        for (QScreen* screen : order) {
            placement.placeOn(screen);
            window.show();
            placement.slideIn();
            QTest::qWait(500);
            const HWND hwnd = reinterpret_cast<HWND>(window.winId());
            RECT box {};
            QVERIFY(::GetWindowRect(hwnd, &box));
            MONITORINFO monitor {sizeof monitor};
            QVERIFY(::GetMonitorInfoW(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor));
            const RECT& work = monitor.rcWork;
            const QString where = u"%1 (x%2): window %3..%4 wide %5, work area %6..%7"_s.arg(screen->name())
                .arg(screen->devicePixelRatio()).arg(box.left).arg(box.right).arg(box.right - box.left)
                .arg(work.left).arg(work.right);
            qInfo().noquote() << where;
            QVERIFY2(screen->geometry().contains(window.geometry().center()), qPrintable(where));
            QVERIFY2(std::abs((box.left + box.right) - (work.left + work.right)) <= 4, qPrintable(where));
            QVERIFY2(std::abs((box.right - box.left) - 760 * screen->devicePixelRatio()) <= 2, qPrintable(where));
            window.hide();
            QTest::qWait(100);
        }
    }

    // GitHub #759: opening the search panel (and reopening while still in panel
    // mode) places it on the requested monitor at that monitor's scale, both at
    // its own size and when filling the work area.
    void panelFollowsTargetScreen()
    {
        const QList<QScreen*> screens = QGuiApplication::screens();
        QVERIFY(!screens.isEmpty());
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        QWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.resize(760, 420);
        window.create();
        ws::win::setCloaked(&window, true);
        ws::Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
        placement.setWindow(&window);

        QList<QScreen*> order = screens;
        if (screens.size() >= 2)
            order += QList<QScreen*>(screens.rbegin(), screens.rend());
        for (QScreen* screen : order) {
            placement.enterPanel(screen);
            window.show();
            QTest::qWait(120);
            const QRect area = screen->availableGeometry();
            QVERIFY2(screen->geometry().contains(window.geometry().center()), qPrintable(screen->name()));
            QVERIFY2(area.contains(window.geometry()), qPrintable(screen->name()));
            placement.leavePanel();
            window.hide();
            QTest::qWait(60);
        }

        // Re-placing while already in panel mode (e.g. reopened during slide-out) moves to the new screen too.
        placement.enterPanel(screens.first());
        for (QScreen* screen : order) {
            placement.placePanelOn(screen);
            QTest::qWait(60);
            QVERIFY2(screen->geometry().contains(window.geometry().center()), qPrintable(screen->name()));
            QVERIFY2(screen->availableGeometry().contains(window.geometry()), qPrintable(screen->name()));
        }
        placement.leavePanel();
    }

    // GitHub #401: the settings window's size, between runs.
    void savedSizeFitsTheWorkArea()
    {
        using ws::SavedWindowSize;
        const QSize least(760, 420);
        // 2048 × 1152 at 125 %: as wide as wanted, as tall as fits.
        QCOMPARE(SavedWindowSize::fit({1400, 1000}, least, {1638, 870}), QSize(1400, 830));
        QCOMPARE(SavedWindowSize::fit({1400, 1000}, least, {2560, 1392}), QSize(1400, 1000));
        QCOMPARE(SavedWindowSize::fit({920, 720}, least, {800, 560}), QSize(760, 520));
        QCOMPARE(SavedWindowSize::fit({500, 300}, least, {2560, 1392}), least); // saved under the least
        QCOMPARE(SavedWindowSize::fit({920, 720}, least, {700, 400}), QSize(700, 400)); // a screen smaller than that
    }

    void draggedSizeOutlivesARestart()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString statePath = temporary.filePath(u"state.ini"_s);
        const auto saved = [&] {
            const QSettings state(settled(statePath), QSettings::IniFormat);
            return state.contains(u"Settings/Width"_s)
                ? QSize(state.value(u"Settings/Width"_s).toInt(), state.value(u"Settings/Height"_s).toInt()) : QSize();
        };
        {
            const auto window = settingsLikeWindow();
            ws::SavedWindowSize size(statePath, u"Settings"_s);
            size.setWindow(window.get());
            QCOMPARE(size.wanted(), QSize(920, 720)); // nothing saved: as made
            sizingLoop(*window, {1100, 900}, false); // snapped at the end of a move: not its user's size
            QCOMPARE(saved(), QSize());
            sizingLoop(*window, {1400, 1000}, true);
            QCOMPARE(saved(), QSize(1400, 1000));
            QCOMPARE(size.wanted(), QSize(1400, 1000));
            // Opened cut short by a smaller screen, then only widened: the height wished stays.
            nativeResize(*window, {1400, 830});
            sizingLoop(*window, {1500, 830}, true);
            QCOMPARE(saved(), QSize(1500, 1000));
        }
        {
            const auto window = settingsLikeWindow();
            ws::SavedWindowSize size(statePath, u"Settings"_s);
            size.setWindow(window.get());
            QCOMPARE(size.wanted(), QSize(1500, 1000)); // the next run
            QScreen* screen = QGuiApplication::primaryScreen();
            size.placeOn(screen);
            const QSize expected = ws::SavedWindowSize::fit({1500, 1000}, {760, 420}, screen->availableGeometry().size());
            QTRY_COMPARE(window->size(), expected);
            QVERIFY(screen->availableGeometry().contains(window->geometry()));
            // A double click on an edge: as made again, and nothing saved.
            ::SendMessageW(reinterpret_cast<HWND>(window->winId()), WM_NCLBUTTONDBLCLK, HTRIGHT, 0);
            QCOMPARE(size.wanted(), QSize(920, 720));
            QCOMPARE(saved(), QSize());
            QTRY_COMPARE(window->size(), ws::SavedWindowSize::fit({920, 720}, {760, 420}, screen->availableGeometry().size()));
        }
        // Junk in the file: as made.
        QSettings(settled(statePath), QSettings::IniFormat).setValue(u"Settings/Width"_s, u"wide"_s);
        QSettings(settled(statePath), QSettings::IniFormat).setValue(u"Settings/Height"_s, 99999);
        const auto window = settingsLikeWindow();
        ws::SavedWindowSize size(statePath, u"Settings"_s);
        size.setWindow(window.get());
        QCOMPARE(size.wanted(), QSize(920, 720));
    }

    // Maximized and closed (✕ takes the native window with it), the settings
    // window came back as an ordinary one lying over the whole work area, and
    // its maximise button put it in the top left corner from then on.
    void maximizedOutlivesClosing()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto window = settingsLikeWindow();
        ws::SavedWindowSize size(temporary.filePath(u"state.ini"_s), u"Settings"_s);
        size.setWindow(window.get());
        size.placeOn(QGuiApplication::primaryScreen());
        ws::win::showInItsState(window.get());
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));
        const QRect normal = window->geometry();
        const auto command = [&](int show) { ::ShowWindow(reinterpret_cast<HWND>(window->winId()), show); };

        // Qt has been told both, as it has before anyone could press ✕.
        const auto maximized = [&] { return window->width() > normal.width() && window->windowState() == Qt::WindowMaximized; };

        command(SW_MAXIMIZE);
        for (int opened = 0; opened < 2; ++opened) {
            QTRY_VERIFY(maximized());
            window->close();
            QVERIFY(!window->isVisible());
            size.placeOn();
            ws::win::showInItsState(window.get());
            QVERIFY(zoomed(*window));
        }
        QTRY_VERIFY(maximized());
        command(SW_RESTORE);
        QTRY_COMPARE(window->geometry(), normal);
        QTRY_COMPARE(window->windowState(), Qt::WindowNoState);
        // Left as it is now, it opens so.
        window->close();
        size.placeOn();
        ws::win::showInItsState(window.get());
        QTRY_COMPARE(window->geometry(), normal);
        QVERIFY(!zoomed(*window));
    }

    // Asked for again while it is up (the tray's 设置, another file handed to
    // it): QWindow::show() would put a maximized one back to its normal size.
    void askedForAgainStaysMaximized()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto window = settingsLikeWindow();
        ws::SavedWindowSize size(temporary.filePath(u"state.ini"_s), u"Settings"_s);
        size.setWindow(window.get());
        size.placeOn(QGuiApplication::primaryScreen());
        ws::win::showInItsState(window.get());
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));
        ::ShowWindow(reinterpret_cast<HWND>(window->winId()), SW_MAXIMIZE);
        QTRY_COMPARE(window->windowState(), Qt::WindowMaximized);
        ws::win::showInItsState(window.get());
        QCoreApplication::processEvents();
        QVERIFY(zoomed(*window));
        ::ShowWindow(reinterpret_cast<HWND>(window->winId()), SW_MINIMIZE);
        QTRY_VERIFY(window->windowStates() & Qt::WindowMinimized);
        ws::win::showInItsState(window.get()); // minimized: back as it was
        QTRY_VERIFY(zoomed(*window));
        QVERIFY(!::IsIconic(reinterpret_cast<HWND>(window->winId())));
    }

    // Folder-typing corner box keeps its own FolderWidth in state.ini: customWidth()
    // reports it too so Settings' "恢复默认宽度" enables and clears both widths,
    // while double-clicking an edge (resetWidth) resets only the active mode.
    void folderWidthCountsAsCustomAndResetsWithSettings()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString statePath = temporary.filePath(u"state.ini"_s);
        {
            QSettings state(statePath, QSettings::IniFormat);
            state.setValue(u"Launcher/Width"_s, 860);
            state.setValue(u"Launcher/FolderWidth"_s, 620);
            state.sync();
        }

        QWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.resize(760, 300);
        window.create();
        ws::win::setCloaked(&window, true);

        ws::Placement placement(statePath, u"Launcher"_s);
        placement.setWindow(&window);
        placement.rememberWidth(760, 640);
        QVERIFY(placement.customWidth());

        // Double-clicking the main box's edge resets only Width, keeping FolderWidth.
        placement.resetWidth();
        QVERIFY(placement.customWidth());
        {
            QSettings mid(settled(statePath), QSettings::IniFormat);
            QVERIFY(!mid.contains(u"Launcher/Width"_s));
            QCOMPARE(mid.value(u"Launcher/FolderWidth"_s).toInt(), 620);
        }

        // Settings' reset clears FolderWidth even when outside folder mode.
        placement.resetAllWidths();
        QVERIFY(!placement.customWidth());
        {
            QSettings after(settled(statePath), QSettings::IniFormat);
            QVERIFY(!after.contains(u"Launcher/Width"_s));
            QVERIFY(!after.contains(u"Launcher/FolderWidth"_s));
        }

        // And when last placed inside a folder list, resetAllWidths still clears both.
        {
            QSettings state(settled(statePath), QSettings::IniFormat);
            state.setValue(u"Launcher/Width"_s, 860);
            state.setValue(u"Launcher/FolderWidth"_s, 620);
            state.sync();
        }
        ws::Placement inFolder(statePath, u"Launcher"_s);
        inFolder.setWindow(&window);
        inFolder.rememberWidth(760, 640);
        QScreen* screen = QGuiApplication::primaryScreen();
        QVERIFY(screen);
        const QRect listNative = QRect(0, 0, qRound(1200 * screen->devicePixelRatio()), qRound(800 * screen->devicePixelRatio()));
        inFolder.avoidNative(listNative, screen, true);
        QVERIFY(inFolder.customWidth());
        inFolder.resetAllWidths();
        QVERIFY(!inFolder.customWidth());
        QSettings finalState(settled(statePath), QSettings::IniFormat);
        QVERIFY(!finalState.contains(u"Launcher/Width"_s));
        QVERIFY(!finalState.contains(u"Launcher/FolderWidth"_s));
    }

private:
    static bool zoomed(QWindow& window) { return ::IsZoomed(reinterpret_cast<HWND>(window.winId())) != FALSE; }
};

QTEST_MAIN(DisplayGeometryTest)
#include "tst_displaygeometry.moc"
