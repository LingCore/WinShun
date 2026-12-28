#include "LauncherSettingsProbe.h"

#include "App.h"
#include "FilePreview.h"
#include "Launcher.h"
#include "PastePlainProbe.h"
#include "PinnedStacking.h"
#include "Placement.h"
#include "Settings.h"
#include "SettingsEditor.h"
#include "TriggerJournal.h"
#include "WindowFrame.h"
#include "platform/DragOut.h"
#include "platform/WindowEffects.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QMutex>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

#include <dwmapi.h>
#include <windows.h>

using namespace Qt::StringLiterals;

namespace ws::preview {

struct LauncherSettingsProbe {
    static void pump(int ms)
    {
        QElapsedTimer timer;
        timer.start();
        do
            QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        while (timer.elapsed() < ms);
    }

    static bool windowShown(QWindow* window)
    {
        if (!window || !window->handle())
            return false;
        const auto hwnd = reinterpret_cast<HWND>(window->winId());
        if (!hwnd || !::IsWindowVisible(hwnd))
            return false;
        DWORD cloaked = 0;
        ::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
        return !cloaked;
    }

    struct Sample {
        double ms = 0;
        bool launcherShown = false;
        bool launcherActive = false;
        bool transparentBg = false;
        double opacity = 1;
        bool tipShown = false;
        bool settingsShown = false;
        bool settingsActive = false;
        bool sameState(const Sample& other) const
        {
            return launcherShown == other.launcherShown && launcherActive == other.launcherActive
                && transparentBg == other.transparentBg && opacity == other.opacity
                && tipShown == other.tipShown && settingsShown == other.settingsShown
                && settingsActive == other.settingsActive;
        }
    };

    static bool logoTipShown(QQuickWindow* launcher)
    {
        if (!launcher)
            return false;
        if (QObject* tip = launcher->findChild<QObject*>(u"searchLogoHint"_s))
            return tip->property("shown").toBool();
        return false;
    }

    static Sample sample(App& app, double ms)
    {
        QQuickWindow* launcher = app.m_window;
        QQuickWindow* settings = app.m_settingsWindow;
        return {
            std::round(ms * 10.0) / 10.0,
            windowShown(launcher),
            launcher && launcher->isActive(),
            launcher && launcher->color().alpha() == 0,
            launcher ? std::round(launcher->opacity() * 1000.0) / 1000.0 : 0.0,
            logoTipShown(launcher),
            windowShown(settings),
            settings && settings->isActive(),
        };
    }

    static bool openLauncherAndSettle(App& app, const QString& query)
    {
        app.showLauncher(query);
        QElapsedTimer limit;
        limit.start();
        while ((!app.m_launcherRevealedAt || app.m_placement->sliding()) && limit.elapsed() < 5000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        pump(250);
        return app.m_window && windowShown(app.m_window) && app.m_window->opacity() == 1.0;
    }

    static QJsonObject traceAction(App& app, const char* name, bool expectSettings, bool animated,
        const std::function<void()>& trigger, bool& ok)
    {
        QQuickWindow* launcher = app.m_window;
        const bool initialActive = launcher && launcher->isActive();
        const bool initialTransparent = launcher && launcher->color().alpha() == 0;

        QElapsedTimer clock;
        clock.start();
        std::vector<Sample> timeline;
        timeline.push_back(sample(app, 0.0));

        trigger();
        const double callMs = std::round(clock.nsecsElapsed() / 100'000.0) / 10.0;
        {
            const Sample after = sample(app, callMs);
            if (!after.sameState(timeline.back()))
                timeline.push_back(after);
        }

        double launcherGoneMs = -1;
        double settingsShownMs = -1;
        while (clock.elapsed() < 2500) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
            const double nowMs = clock.nsecsElapsed() / 1'000'000.0;
            const Sample s = sample(app, nowMs);
            if (!s.sameState(timeline.back()))
                timeline.push_back(s);
            if (launcherGoneMs < 0 && !s.launcherShown)
                launcherGoneMs = s.ms;
            if (settingsShownMs < 0 && s.settingsShown)
                settingsShownMs = s.ms;
            const bool done = launcherGoneMs >= 0 && (!expectSettings || settingsShownMs >= 0);
            if (done && nowMs - std::max(launcherGoneMs, settingsShownMs) > 200)
                break;
        }

        double firstDropMs = -1;
        double prevOpacityMs = 0;
        double maxGapMs = 0;
        int fadeSteps = 0;
        bool deactivatedWhileVisible = false;
        bool opaqueFlashWhileVisible = false;
        bool settingsOverlappedLauncher = false;
        bool tipLingered = false;

        for (std::size_t i = 1; i < timeline.size(); ++i) {
            const Sample& s = timeline[i];
            if (s.launcherShown && s.opacity > 0.0) {
                if (initialActive && !s.launcherActive)
                    deactivatedWhileVisible = true;
                if (initialTransparent && !s.transparentBg)
                    opaqueFlashWhileVisible = true;
                if (s.settingsShown)
                    settingsOverlappedLauncher = true;
                if (s.ms > 30.0 && s.tipShown)
                    tipLingered = true;
            }
            if (s.opacity < 1.0 && s.opacity > 0.0 && s.opacity != timeline[i - 1].opacity) {
                if (firstDropMs < 0)
                    firstDropMs = s.ms;
                ++fadeSteps;
                maxGapMs = std::max(maxGapMs, s.ms - prevOpacityMs);
                prevOpacityMs = s.ms;
            } else if (!s.launcherShown && timeline[i - 1].launcherShown) {
                maxGapMs = std::max(maxGapMs, s.ms - prevOpacityMs);
            }
        }
        maxGapMs = std::round(maxGapMs * 10.0) / 10.0;

        QJsonArray steps;
        for (const Sample& s : timeline) {
            steps.append(QJsonObject {
                {u"ms"_s, s.ms},
                {u"launcher_shown"_s, s.launcherShown},
                {u"launcher_active"_s, s.launcherActive},
                {u"transparent_bg"_s, s.transparentBg},
                {u"opacity"_s, s.opacity},
                {u"tip_shown"_s, s.tipShown},
                {u"settings_shown"_s, s.settingsShown},
                {u"settings_active"_s, s.settingsActive},
            });
        }

        const auto check = [&](bool condition, const char* what) {
            if (!condition) {
                ok = false;
                std::fprintf(stderr, "launcher->settings (%s): FAILED: %s\n", name, what);
            }
        };
        check(launcherGoneMs >= 0, "launcher never hid");
        if (expectSettings) {
            check(settingsShownMs >= 0, "settings never appeared");
            check(!deactivatedWhileVisible, "launcher deactivated while still visible");
            check(!opaqueFlashWhileVisible, "launcher Mica flashed to opaque background while fading");
            check(!settingsOverlappedLauncher, "settings appeared while launcher was still visible");
            check(!tipLingered, "logo hover tip lingered while launcher faded");
            if (animated) {
                check(callMs < 40.0, "click handler stalled GUI thread before fade started");
                check(firstDropMs >= 0 && firstDropMs < 45.0, "fade started too late");
                check(fadeSteps >= 4, "too few fade steps");
                check(maxGapMs < 50.0, "large frame gap during fade-out");
                check(launcherGoneMs >= 90.0 && launcherGoneMs <= 260.0, "launcher hide duration out of range");
            } else {
                check(launcherGoneMs < 40.0, "with animation off, launcher did not hide immediately");
            }
        }

        std::fprintf(stderr,
            "launcher->settings (%s): call=%.1fms firstDrop=%.1fms steps=%d maxGap=%.1fms gone=%.1fms settings=%.1fms "
            "deact=%d opaqueFlash=%d overlap=%d tipLinger=%d\n",
            name, callMs, firstDropMs, fadeSteps, maxGapMs, launcherGoneMs, settingsShownMs,
            int(deactivatedWhileVisible), int(opaqueFlashWhileVisible), int(settingsOverlappedLauncher), int(tipLingered));

        return {
            {u"name"_s, QString::fromLatin1(name)},
            {u"animated"_s, animated},
            {u"initial_active"_s, initialActive},
            {u"initial_transparent_bg"_s, initialTransparent},
            {u"call_ms"_s, callMs},
            {u"first_drop_ms"_s, firstDropMs},
            {u"fade_steps"_s, fadeSteps},
            {u"max_step_gap_ms"_s, maxGapMs},
            {u"launcher_gone_ms"_s, launcherGoneMs},
            {u"settings_shown_ms"_s, settingsShownMs},
            {u"deactivated_while_visible"_s, deactivatedWhileVisible},
            {u"opaque_flash_while_visible"_s, opaqueFlashWhileVisible},
            {u"settings_overlapped_launcher"_s, settingsOverlappedLauncher},
            {u"tip_lingered"_s, tipLingered},
            {u"timeline"_s, steps},
        };
    }

    static void hoverLogo(App& app)
    {
        QQuickItem* logo = app.m_window->findChild<QQuickItem*>(u"searchLogo"_s);
        QObject* tip = app.m_window->findChild<QObject*>(u"searchLogoHint"_s);
        if (logo && tip) {
            tip->setProperty("anchor", QVariant::fromValue(logo));
            tip->setProperty("shownText", u"logo"_s);
            tip->setProperty("shown", true);
            pump(50);
        }
    }

    static bool run(App& app, const QDir& output)
    {
        pump(1500); // let prewarm finish
        app.m_settings.openAnimation = true;
        app.m_placement->setAnimated(true);

        bool ok = true;
        QJsonArray rounds;

        // Round 0: baseline Esc / hideLauncher()
        if (openLauncherAndSettle(app, u"win"_s)) {
            rounds.append(traceAction(app, "baseline-hide", false, true, [&] { app.hideLauncher(); }, ok));
        } else {
            ok = false;
            std::fprintf(stderr, "launcher->settings: FAILED: could not open launcher for baseline\n");
        }
        pump(300);

        // Round 1: first open of Settings via logo handle click (with logo hover tip shown)
        if (openLauncherAndSettle(app, u"win"_s)) {
            hoverLogo(app);
            rounds.append(traceAction(app, "logo-first-open", true, true, [&] {
                emit app.m_frame->handleClicked(Qt::LeftButton);
            }, ok));
            if (app.m_settingsWindow) {
                app.m_settingsWindow->close();
                pump(300);
            }
        } else {
            ok = false;
        }

        // Round 2: second open of Settings via logo handle click (reused SettingsWindow)
        if (openLauncherAndSettle(app, u"win"_s)) {
            hoverLogo(app);
            rounds.append(traceAction(app, "logo-second-open", true, true, [&] {
                emit app.m_frame->handleClicked(Qt::LeftButton);
            }, ok));
            if (app.m_settingsWindow) {
                app.m_settingsWindow->close();
                pump(300);
            }
        } else {
            ok = false;
        }

        // Round 3: openAnimation = false
        app.m_settings.openAnimation = false;
        app.m_placement->setAnimated(false);
        if (openLauncherAndSettle(app, u"win"_s)) {
            rounds.append(traceAction(app, "logo-animation-off", true, false, [&] {
                emit app.m_frame->handleClicked(Qt::LeftButton);
            }, ok));
            if (app.m_settingsWindow) {
                app.m_settingsWindow->close();
                pump(300);
            }
        } else {
            ok = false;
        }

        // Round 4: reopening launcher mid-fade cancels pending Settings
        app.m_settings.openAnimation = true;
        app.m_placement->setAnimated(true);
        if (openLauncherAndSettle(app, u"win"_s)) {
            emit app.m_frame->handleClicked(Qt::LeftButton);
            pump(30);
            app.showLauncher();
            pump(400);
            const bool launcherStillUp = windowShown(app.m_window);
            const bool settingsStayedHidden = !app.m_settingsWindow || !app.m_settingsWindow->isVisible();
            if (!launcherStillUp || !settingsStayedHidden) {
                ok = false;
                std::fprintf(stderr, "launcher->settings (cancel-mid-fade): FAILED: launcherUp=%d settingsHidden=%d\n",
                    int(launcherStillUp), int(settingsStayedHidden));
            } else {
                std::fprintf(stderr, "launcher->settings (cancel-mid-fade): passed\n");
            }
            rounds.append(QJsonObject {
                {u"name"_s, u"cancel-mid-fade"_s},
                {u"launcher_still_up"_s, launcherStillUp},
                {u"settings_stayed_hidden"_s, settingsStayedHidden},
            });
            app.hideLauncher();
            pump(300);
        } else {
            ok = false;
        }

        // Round 5: and back, by the logo in the settings' title bar.
        app.showSettings();
        pump(800);
        QQuickWindow* settings = app.m_settingsWindow;
        QQuickItem* key = settings ? settings->findChild<QQuickItem*>(u"titleBarIconKey"_s) : nullptr;
        if (key) {
            const QPointF at = key->mapToScene(QPointF(key->width() / 2, key->height() / 2));
            const auto hwnd = reinterpret_cast<HWND>(settings->winId());
            POINT on {LONG(std::lround(at.x() * settings->devicePixelRatio())), LONG(std::lround(at.y() * settings->devicePixelRatio()))};
            ::ClientToScreen(hwnd, &on);
            const LRESULT hit = ::SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(on.x, on.y));
            QMouseEvent press(QEvent::MouseButtonPress, at, settings->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(settings, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, at, settings->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(settings, &release);
            pump(800);
            const bool settingsGone = !windowShown(settings);
            const bool launcherUp = windowShown(app.m_window);
            const bool launcherInFront = app.m_window && app.m_window->isActive();
            const bool passed = hit == HTCLIENT && settingsGone && launcherUp && launcherInFront;
            ok = ok && passed;
            std::fprintf(stderr, "settings->launcher (logo): %s hit=%d settingsGone=%d launcherUp=%d active=%d\n",
                passed ? "passed" : "FAILED", int(hit), int(settingsGone), int(launcherUp), int(launcherInFront));
            rounds.append(QJsonObject {{u"name"_s, u"settings-logo"_s}, {u"hit"_s, int(hit)}, {u"settings_gone"_s, settingsGone},
                {u"launcher_up"_s, launcherUp}, {u"launcher_active"_s, launcherInFront}});
            app.hideLauncher();
            pump(300);
        } else {
            ok = false;
            std::fprintf(stderr, "settings->launcher (logo): FAILED: no titleBarIconKey\n");
        }

        QFile file(output.filePath(u"launcher-settings.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly)
            && file.write(QJsonDocument(QJsonObject {{u"passed"_s, ok}, {u"rounds"_s, rounds}}).toJson()) > 0;
        std::fprintf(stderr, "launcher->settings: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    }

    struct OpenSample {
        double ms = 0;
        bool shown = false;
        bool active = false;
        bool transparentBg = false;
        bool sliding = false;
        double opacity = 1;
        QRect rect;
        double shiftY = 0;
        bool sameState(const OpenSample& o) const
        {
            return shown == o.shown && active == o.active && transparentBg == o.transparentBg
                && sliding == o.sliding && opacity == o.opacity && rect == o.rect && shiftY == o.shiftY;
        }
    };

    static QQuickItem* itemNamed(QQuickItem* root, const QString& name)
    {
        if (!root)
            return nullptr;
        if (root->objectName() == name)
            return root;
        for (QQuickItem* child : root->childItems())
            if (QQuickItem* found = itemNamed(child, name))
                return found;
        return nullptr;
    }

    // --expand-hint-check: see the header. Keys and the mouse go to the window as events, the shortcut's presses
    // to App::toggleLauncher as the double tap's do; the settings are the profile's own, which goes after.
    static bool runExpandHint(App& app, const QDir& output)
    {
        pump(1500); // let prewarm finish
        QElapsedTimer wait;
        wait.start();
        while (app.m_launcher && app.m_launcher->busy() && wait.elapsed() < 10000)
            pump(50);

        bool ok = true;
        QJsonArray steps;
        const auto check = [&](const char* what, bool condition) {
            steps.append(QJsonObject {{u"what"_s, QString::fromUtf8(what)}, {u"ok"_s, condition}});
            if (!condition) {
                ok = false;
                std::fprintf(stderr, "expand-hint: FAILED: %s\n", what);
            }
        };
        Launcher* launcher = app.m_launcher.get();
        const auto closed = [&] {
            app.hideLauncher();
            pump(700);
        };
        const auto told = [&] {
            QQuickItem* link = itemNamed(app.m_window->contentItem(), u"footerStatusAction"_s);
            return link && link->isVisible() && !launcher->statusActionText().isEmpty();
        };
        const auto ctrlE = [&] { // Main.qml's Key_E, from the field that has the keyboard
            QQuickItem* field = itemNamed(app.m_window->contentItem(), u"searchField"_s);
            QKeyEvent press(QEvent::KeyPress, Qt::Key_E, Qt::ControlModifier);
            if (field)
                QCoreApplication::sendEvent(field, &press);
            pump(700);
        };
        const auto shortcut = [&] { // a double tap, long enough after the window came to have been seen
            app.toggleLauncher(true, std::nullopt);
            pump(900);
        };
        const auto savedAgain = [&] {
            QFile file(Settings::filePath());
            return file.open(QIODevice::ReadOnly) && file.readAll().contains("ShortcutAgain=panel");
        };

        app.m_settings.shortcutAgain = u"close"_s;
        app.m_settings.clearAfterMinutes = -1;
        // Opened as the tray opens it: no word about a shortcut that did not open it.
        app.showLauncher();
        pump(900);
        check("opened from the tray, the box is the box", windowShown(app.m_window) && !launcher->panel());
        ctrlE();
        check("Ctrl+E expands it with no hint", launcher->panel() && !told());
        closed();
        // Opened by the shortcut, pressing again closing: Ctrl+E expands and the footer says so.
        shortcut();
        check("opened by the shortcut, the box is the box", windowShown(app.m_window) && !launcher->panel());
        launcher->setQuery(u"win"_s);
        pump(300);
        ctrlE();
        check("Ctrl+E expands it, and the footer says pressing again can, with the link", launcher->panel() && told());
        QImage shot = app.m_window->grabWindow();
        check("the picture is saved", shot.save(output.filePath(u"expand-hint.png"_s)));
        if (QQuickItem* link = itemNamed(app.m_window->contentItem(), u"footerStatusAction"_s); link && told()) {
            const QPointF at = link->mapToScene(QPointF(link->width() / 2, link->height() / 2));
            QMouseEvent press(QEvent::MouseButtonPress, at, app.m_window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QMouseEvent release(QEvent::MouseButtonRelease, at, app.m_window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(app.m_window, &press);
            QCoreApplication::sendEvent(app.m_window, &release);
            pump(500);
        }
        check("its link sets it: kept in the settings, and the footer says what changed",
            app.m_settings.shortcutAgain == u"panel" && savedAgain() && !told() && launcher->statusText().contains(u"Esc"));
        check("a settings window made later starts from it", !app.m_settingsEditor || app.m_settingsEditor->shortcutAgain() == u"panel");
        closed();
        // Now pressing the shortcut again expands the box instead of closing it.
        shortcut();
        check("opened by the shortcut again, still the box", windowShown(app.m_window) && !launcher->panel());
        shortcut();
        check("pressed again, the box becomes the panel", windowShown(app.m_window) && launcher->panel());
        shortcut();
        check("and pressed again, the panel closes", !windowShown(app.m_window));

        QFile file(output.filePath(u"expand-hint.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly)
            && file.write(QJsonDocument(QJsonObject {{u"passed"_s, ok}, {u"steps"_s, steps}}).toJson()) > 0;
        std::fprintf(stderr, "expand-hint: %s (%d checks)\n", ok ? "passed" : "FAILED", int(steps.size()));
        return ok && saved;
    }

    // --drag-refresh-check: see the header. The mouse is pressed and moved for
    // real, on the launcher's own row and nowhere else, and let go over the
    // launcher, which takes no drop: nothing is copied or moved.
    static bool runDragRefresh(App& app, const QDir& output)
    {
        pump(1500); // let prewarm finish
        QElapsedTimer wait;
        wait.start();
        while (app.m_launcher && app.m_launcher->busy() && wait.elapsed() < 10000)
            pump(50);

        bool ok = true;
        QJsonObject report;
        const auto check = [&](const char* what, bool condition) {
            if (!condition) {
                ok = false;
                std::fprintf(stderr, "drag-refresh: FAILED: %s\n", what);
            }
        };
        const auto finish = [&] {
            app.hideLauncher();
            pump(350);
            report.insert(u"passed"_s, ok);
            QFile file(output.filePath(u"drag-refresh.json"_s));
            const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
            std::fprintf(stderr, "drag-refresh: %s\n", ok ? "passed" : "FAILED");
            return ok && saved;
        };
        const auto rows = [&] { return app.m_launcher->results()->rowCount(); };
        const auto button = [](DWORD flags, LONG dx = 0) {
            INPUT input {};
            input.type = INPUT_MOUSE;
            input.mi.dwFlags = flags;
            input.mi.dx = dx;
            ::SendInput(1, &input, sizeof(INPUT));
        };

        app.m_settings.clearAfterMinutes = -1;
        app.showLauncher(u"dragprobe"_s); // the caller's file (--idle-open-index <its folder>)
        wait.restart();
        while (rows() == 0 && wait.elapsed() < 15000)
            pump(100);
        pump(700);
        check("the caller's dragprobe file is found (--idle-open-index <folder with it>)", rows() > 0);
        if (!ok)
            return finish();
        const auto hwnd = reinterpret_cast<HWND>(app.m_window->winId());
        QVariant under;
        QMetaObject::invokeMethod(app.m_window, "rowPoint", Q_RETURN_ARG(QVariant, under), Q_ARG(QVariant, 0));
        const QPointF icon = under.toPointF() * app.m_window->devicePixelRatio(); // under the row's icon, near its bottom
        const POINT press {qRound(icon.x()) + 80, qRound(icon.y()) - 14};
        report.insert(u"press_at"_s, u"%1,%2"_s.arg(press.x).arg(press.y));
        check("the row is under the point to press (no press made)",
            ok && windowShown(app.m_window) && ::GetAncestor(::WindowFromPoint(press), GA_ROOT) == hwnd);
        if (!ok)
            return finish();
        // Not while the user is at the mouse or the keys.
        wait.restart();
        for (LASTINPUTINFO last {sizeof last}; wait.elapsed() < 60000;) {
            ::GetLastInputInfo(&last);
            if (::GetTickCount() - last.dwTime >= 1500)
                break;
            pump(200);
        }

        // While the drag's own loop runs: the rows go (another search), as a
        // file moved or a list refreshed takes the row dragged from under it.
        bool refreshedInDrag = false;
        bool released = false;
        QTimer::singleShot(900, app.m_launcher.get(), [&] {
            refreshedInDrag = dragout::inProgress();
            app.m_launcher->setQuery(u"zq9x7k2v5wq8j"_s);
        });
        QTimer::singleShot(1700, app.m_launcher.get(), [&] {
            button(MOUSEEVENTF_LEFTUP); // over the launcher: no drop
            released = true;
        });
        POINT was {};
        ::GetCursorPos(&was);
        ::SetCursorPos(press.x, press.y);
        pump(150);
        button(MOUSEEVENTF_LEFTDOWN);
        pump(120);
        for (int i = 0; i < 8; ++i) { // past the distance that starts a drag
            button(MOUSEEVENTF_MOVE, 4);
            pump(30);
        }
        wait.restart();
        while (!released && wait.elapsed() < 6000)
            pump(50);
        if (!released)
            button(MOUSEEVENTF_LEFTUP); // never left down
        pump(600);
        ::SetCursorPos(was.x, was.y);
        report.insert(u"refreshed_in_drag"_s, refreshedInDrag);
        report.insert(u"rows_after"_s, rows());
        check("the rows were replaced while the drag's loop ran", refreshedInDrag);
        check("the drag ended", released && !dragout::inProgress());
        check("the row dragged went with the rows", rows() == 0);
        // Still here: the row deleted under the drag did not end the program.
        return finish();
    }

    static bool runPanelFill(App& app, const QDir& output)
    {
        pump(1500); // let prewarm finish
        QElapsedTimer wait;
        wait.start();
        while (app.m_launcher && app.m_launcher->busy() && wait.elapsed() < 10000)
            pump(50);

        bool ok = true;
        QJsonArray steps;
        const HWND hwnd = reinterpret_cast<HWND>(app.m_window->winId());
        const auto frame = [&] {
            RECT rect {};
            ::GetWindowRect(hwnd, &rect);
            return QRect(QPoint(rect.left, rect.top), QPoint(rect.right - 1, rect.bottom - 1));
        };
        const auto workArea = [&] {
            MONITORINFO info {.cbSize = sizeof info};
            ::GetMonitorInfoW(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info);
            return QRect(QPoint(info.rcWork.left, info.rcWork.top), QPoint(info.rcWork.right - 1, info.rcWork.bottom - 1));
        };
        const auto text = [](const QRect& r) { return u"%1,%2 %3x%4"_s.arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()); };
        const auto check = [&](const char* what, bool condition) {
            steps.append(QJsonObject {{u"what"_s, QString::fromUtf8(what)}, {u"ok"_s, condition},
                {u"frame"_s, text(frame())}, {u"work"_s, text(workArea())}, {u"filled"_s, app.m_placement->panelFilled()}});
            if (!condition) {
                ok = false;
                std::fprintf(stderr, "panel-fill: FAILED: %s (frame %s, work area %s, filled %d)\n", what,
                    qPrintable(text(frame())), qPrintable(text(workArea())), int(app.m_placement->panelFilled()));
            }
        };
        const auto open = [&](bool byHotkey) {
            if (byHotkey)
                app.panelHotkey({});
            else
                app.showSearchPanel();
            pump(900); // revealed, slid in and settled
        };
        const auto close = [&] {
            app.hideLauncher();
            pump(600);
        };
        const auto filling = [&] { return app.m_placement->panelFilled() && frame() == workArea(); };
        const auto ownSize = [&] { return !app.m_placement->panelFilled() && frame() != workArea(); };

        for (const bool animated : {true, false}) {
            app.m_settings.openAnimation = animated;
            app.m_placement->setAnimated(animated);
            const char* how = animated ? "animated" : "not animated";
            std::fprintf(stderr, "panel-fill: %s\n", how);

            open(false);
            check("opened as the panel, shown, at its own size", windowShown(app.m_window) && app.m_launcher->panel() && ownSize());
            const QRect own = frame();
            app.m_placement->togglePanelFill();
            pump(300);
            check("F11: fills the work area", filling());
            if (animated)
                check("the filled panel draws", app.m_window->grabWindow().save(output.filePath(u"panel-filled.png"_s)));
            close();

            for (const bool byHotkey : {false, true}) {
                open(byHotkey);
                check(byHotkey ? "opened again by its hotkey: fills the work area" : "opened again: fills the work area",
                    windowShown(app.m_window) && app.m_launcher->panel() && filling());
                close();
            }

            // The small box first, made the panel while it is up.
            app.showLauncher();
            pump(700);
            check("the box between: not the panel, not filling", !app.m_launcher->panel() && !app.m_placement->panelFilled());
            app.togglePanel();
            pump(700);
            check("the box made the panel: fills the work area", app.m_launcher->panel() && filling());

            app.m_placement->togglePanelFill();
            pump(300);
            check("one F11: back at its own size, where it was", ownSize() && frame().size() == own.size());
            close();

            open(true);
            check("opened after that: at its own size", windowShown(app.m_window) && ownSize() && frame().size() == own.size());
            if (!animated) {
                app.m_window->resize(app.m_window->minimumSize());
                pump(300);
                check("the smallest panel draws", app.m_window->size() == app.m_window->minimumSize()
                    && app.m_window->grabWindow().save(output.filePath(u"panel-small.png"_s)));
            }
            close();
        }

        QFile file(output.filePath(u"panel-fill.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly)
            && file.write(QJsonDocument(QJsonObject {{u"passed"_s, ok}, {u"steps"_s, steps}}).toJson()) > 0;
        std::fprintf(stderr, "panel-fill: %s (%d checks)\n", ok ? "passed" : "FAILED", int(steps.size()));
        return ok && saved;
    }
};

bool checkDragRefresh(App& app, const QStringList&, const QDir& output)
{
    return LauncherSettingsProbe::runDragRefresh(app, output);
}

bool checkPanelFill(App& app, const QDir& output)
{
    return LauncherSettingsProbe::runPanelFill(app, output);
}

bool checkExpandHint(App& app, const QStringList&, const QDir& output)
{
    return LauncherSettingsProbe::runExpandHint(app, output);
}

} // namespace ws::preview
