// --preview-results' checks of the search box, its menus, keys and places.
#include "Preview.h"
#include "PreviewParts.h"
#include "UiLanguage.h"
#include "NavigationProbe.h"
#include "ForegroundUseProbe.h"
#include "IdleOpenProbe.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "ContentPaneProbe.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "AiSettings.h"
#include "App.h"
#include "Clipboard.h"
#include "DiagnosticLog.h"
#include "DialogBar.h"
#include "AppCatalog.h"
#include "History.h"
#include "IndexService.h"
#include "Launcher.h"
#include "Placement.h"
#include "SystemCatalog.h"
#include "TrayPrograms.h"
#include "platform/WindowSearch.h"
#include "CommandLine.h"
#include "FilePreview.h"
#include "ContentPane.h"
#include "ThumbnailProvider.h"
#include "QuickLook.h"
#include "PluginSettings.h"
#include "ResultModel.h"
#include "Settings.h"
#include "SettingsCommand.h"
#include "SettingsEditor.h"
#include "SettingsSyncFiles.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "Host.h"
#include "Secrets.h"
#include "platform/SiteIcons.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/DragOut.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QInputMethodEvent>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalBlocker>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QtMath>

#include <windows.h>
#include <dwmapi.h>
#include <dbt.h>
#include <winioctl.h>
#include <ncrypt.h>
#include <ole2.h>
#include <shellapi.h>
#include <exdisp.h>
#include <uiautomation.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

void checkPreviewPlacement(Launcher& launcher, QQuickWindow* window, FilePreview& preview, const QDir* output)
{
    const auto check = [](bool okay, const QString& name) {
        if (!okay) qWarning("preview placement regression: %s", qUtf8Printable(name));
    };
    QScreen* screen = window->screen();
    if (!screen || launcher.results()->count() == 0) {
        check(false, u"no screen or no rows"_s);
        return;
    }
    const QRect area = screen->availableGeometry();
    const QRect before = window->geometry();
    const auto physical = [](QWindow* w) {
        RECT r {};
        ::GetWindowRect(reinterpret_cast<HWND>(w->winId()), &r);
        return QRect(QPoint(r.left, r.top), QPoint(r.right - 1, r.bottom - 1));
    };
    const QString path = launcher.results()->pathAt(0);
    const FilePreview::Item item {path, QFileInfo(path).fileName()};
    for (const bool roomy : {true, false}) {
        // Room beside: the default width in the middle, low (the sides go
        // above its top). No room: nearly as wide and tall as the screen.
        const QSize size = roomy ? QSize(760, 480) : area.size() - QSize(160, 200);
        window->setGeometry(area.left() + (area.width() - size.width()) / 2,
            roomy ? area.top() + area.height() * 2 / 5 : area.top() + 40, size.width(), size.height());
        settle(window);
        preview.show(item);
        QElapsedTimer loaded;
        loaded.start();
        while ((preview.reading() || !preview.window() || !preview.window()->isVisible())
            && loaded.elapsed() < 3000)
            pump(10);
        pump(50);
        QWindow* shown = preview.window();
        check(shown && shown->isVisible(), u"preview window shown"_s);
        if (shown) {
            const QRect launcherRect = physical(window), previewRect = physical(shown);
            say(u"preview placement (%1): launcher %2,%3 %4x%5, preview %6,%7 %8x%9 (physical)"_s
                    .arg(roomy ? u"room beside"_s : u"no room"_s)
                    .arg(launcherRect.x()).arg(launcherRect.y()).arg(launcherRect.width()).arg(launcherRect.height())
                    .arg(previewRect.x()).arg(previewRect.y()).arg(previewRect.width()).arg(previewRect.height()));
            if (roomy) {
                check(!previewRect.intersects(launcherRect), u"room beside: the preview covered the launcher"_s);
            } else {
                const int names = launcherRect.left() + launcherRect.width() * 40 / 100;
                check(previewRect.left() >= names || previewRect.right() <= launcherRect.right() - launcherRect.width() * 40 / 100,
                    u"no room: the preview covered the names"_s);
            }
            MONITORINFO monitor {.cbSize = sizeof(MONITORINFO)};
            ::GetMonitorInfoW(::MonitorFromWindow(reinterpret_cast<HWND>(window->winId()), MONITOR_DEFAULTTONEAREST), &monitor);
            const RECT& work = monitor.rcWork;
            check(QRect(QPoint(work.left, work.top), QPoint(work.right - 1, work.bottom - 1)).contains(previewRect),
                u"the preview stays in the work area"_s);
        }
        preview.close();
        pump(50);
    }
    // Enlarged (the key in its header, a double click on the header): the
    // work area's whole height, the launcher's names still never under it,
    // the same size for the next file; and back as it was.
    {
        const QSize size(760, 480);
        window->setGeometry(area.left() + (area.width() - size.width()) / 2, area.top() + area.height() * 2 / 5, size.width(), size.height());
        settle(window);
        const auto showAndWait = [&](const FilePreview::Item& file) {
            preview.show(file);
            QElapsedTimer loaded;
            loaded.start();
            while ((preview.reading() || !preview.isShowing(file.path) || !preview.window()
                       || !preview.window()->isVisible())
                && loaded.elapsed() < 3000)
                pump(10);
            pump(100);
        };
        showAndWait(item);
        QQuickWindow* shown = preview.window();
        QQuickItem* key = shown ? visualNamed(shown->contentItem(), u"previewEnlarge"_s) : nullptr;
        check(key && key->isVisible() && !preview.enlarged(), u"enlarged: the key is in the header, off at first"_s);
        if (key) {
            const auto hwnd = reinterpret_cast<HWND>(shown->winId());
            const qreal dpr = shown->devicePixelRatio();
            const auto screenPoint = [&](QPointF scene) {
                RECT bounds {};
                ::GetWindowRect(hwnd, &bounds);
                return MAKELPARAM(bounds.left + qRound(scene.x() * dpr), bounds.top + qRound(scene.y() * dpr));
            };
            const QRect usual = physical(shown);
            const QPointF onKey = key->mapToScene({key->width() / 2, key->height() / 2});
            check(::SendMessageW(hwnd, WM_NCHITTEST, 0, screenPoint(onKey)) == HTCLIENT, u"enlarged: the key is the window's own, not a drag of it"_s);
            systemMouse(shown, QEvent::MouseButtonPress, onKey);
            systemMouse(shown, QEvent::MouseButtonRelease, onKey);
            pump(150);
            const QRect large = physical(shown), launcherRect = physical(window);
            MONITORINFO monitor {.cbSize = sizeof(MONITORINFO)};
            ::GetMonitorInfoW(::MonitorFromWindow(reinterpret_cast<HWND>(window->winId()), MONITOR_DEFAULTTONEAREST), &monitor);
            const QRect work(QPoint(monitor.rcWork.left, monitor.rcWork.top), QPoint(monitor.rcWork.right - 1, monitor.rcWork.bottom - 1));
            const int gap = qCeil(8 * dpr) + 2;
            say(u"preview placement (enlarged): launcher %1,%2 %3x%4, preview %5,%6 %7x%8, before %9x%10 (physical)"_s
                    .arg(launcherRect.x()).arg(launcherRect.y()).arg(launcherRect.width()).arg(launcherRect.height())
                    .arg(large.x()).arg(large.y()).arg(large.width()).arg(large.height()).arg(usual.width()).arg(usual.height()));
            check(preview.enlarged() && large.width() > usual.width() && large.height() > usual.height(),
                u"enlarged: a click on the key did not enlarge the window"_s);
            check(work.contains(large) && large.top() - work.top() <= gap && work.bottom() - large.bottom() <= gap
                    && work.right() - large.right() <= gap,
                u"enlarged: not the work area's height to its right edge"_s);
            check(large.left() >= launcherRect.left() + launcherRect.width() * 40 / 100 - 1, u"enlarged: the preview covered the names"_s);
            const QString next = launcher.results()->pathAt(1);
            showAndWait({next, QFileInfo(next).fileName()});
            check(physical(shown) == large, u"enlarged: the next file changed the window's size"_s);
            if (output)
                check(saveGrab(shown, output->filePath(u"preview-enlarged.png"_s)), u"enlarged: screenshot"_s);
            QQuickItem* header = key->parentItem() ? key->parentItem()->parentItem() : nullptr;
            const QPointF onHeader = header ? header->mapToScene({header->width() / 3, header->height() / 2}) : QPointF();
            check(header && ::SendMessageW(hwnd, WM_NCHITTEST, 0, screenPoint(onHeader)) == HTCAPTION, u"enlarged: the header still drags the window"_s);
            ::SendMessageW(hwnd, WM_NCLBUTTONDBLCLK, HTCAPTION, screenPoint(onHeader));
            pump(150);
            showAndWait(item);
            check(!preview.enlarged() && physical(shown).size() == usual.size(),
                u"enlarged: a double click on the header did not put it back"_s);
        }
        preview.setEnlarged(false);
        preview.close();
        pump(50);
    }
    // Sized at an edge (GitHub #186): that size is every file's, beside the
    // launcher as before; enlarged goes over it and comes back to it; a
    // double click on an edge gives the size back to the files.
    {
        const QSize size(760, 480);
        window->setGeometry(area.left() + (area.width() - size.width()) / 2, area.top() + area.height() * 2 / 5, size.width(), size.height());
        settle(window);
        const auto showAndWait = [&](const FilePreview::Item& file) { showInPreview(preview, file); };
        showAndWait(item);
        // Beside the launcher is where these look for it: a screen too small
        // for that at this scale (1280 wide) is not what is checked here.
        const auto sides = previewplacement::rooms(area, window->geometry());
        const bool roomBeside = previewplacement::usable(sides[0]) || previewplacement::usable(sides[1]);
        if (!roomBeside) {
            say(u"preview placement (sized): no room beside the launcher on this screen at this scale, not checked"_s);
        } else if (QQuickWindow* shown = preview.window()) {
            const auto hwnd = reinterpret_cast<HWND>(shown->winId());
            const qreal dpr = shown->devicePixelRatio();
            const QRect usual = physical(shown);
            const auto hit = [&](int x, int y) { return ::SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(x, y)); };
            check(hit(usual.right(), usual.center().y()) == HTRIGHT && hit(usual.center().x(), usual.bottom()) == HTBOTTOM
                    && hit(usual.left(), usual.bottom()) == HTBOTTOMLEFT,
                u"sized: the window's edges do not size it"_s);
            // The system's sizing loop, as an edge dragged: narrower, less tall, and left where the drag ended.
            const QSize chosen(400, 320); // logical
            const auto drag = [&](QSize logical, QPoint by) {
                ::SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
                RECT rect {};
                ::GetWindowRect(hwnd, &rect);
                ::SetWindowPos(hwnd, nullptr, rect.left + by.x(), rect.top + by.y(), qRound(logical.width() * dpr), qRound(logical.height() * dpr),
                    SWP_NOZORDER | SWP_NOACTIVATE);
                ::GetWindowRect(hwnd, &rect);
                ::SendMessageW(hwnd, WM_SIZING, WMSZ_BOTTOMRIGHT, reinterpret_cast<LPARAM>(&rect));
                ::SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
                pump(150);
            };
            drag(chosen, {37, 23});
            const QSize chosenPhysical(qRound(chosen.width() * dpr), qRound(chosen.height() * dpr));
            const auto beside = [&](const QRect& rect) {
                const QRect launcherRect = physical(window);
                const int gap = qCeil(8 * dpr) + 2;
                return !rect.intersects(launcherRect) && std::abs(rect.top() - launcherRect.top()) <= 1
                    && (std::abs(rect.left() - launcherRect.right()) <= gap || std::abs(launcherRect.left() - rect.right()) <= gap);
            };
            const QRect sized = physical(shown);
            say(u"preview placement (sized): preview %1,%2 %3x%4, before %5x%6 (physical)"_s
                    .arg(sized.x()).arg(sized.y()).arg(sized.width()).arg(sized.height()).arg(usual.width()).arg(usual.height()));
            check(preview.userSize() == chosen, u"sized: the size dragged out is not the preview's"_s);
            check(std::abs(sized.width() - chosenPhysical.width()) <= 1 && std::abs(sized.height() - chosenPhysical.height()) <= 1,
                u"sized: the window is not the size it was dragged to"_s);
            check(beside(sized), u"sized: the window was not put back beside the launcher"_s);
            const QString next = launcher.results()->pathAt(1);
            showAndWait({next, QFileInfo(next).fileName()});
            check(physical(shown) == sized, u"sized: the next file changed the window"_s);
            if (output)
                check(saveGrab(shown, output->filePath(u"preview-sized.png"_s)), u"sized: screenshot"_s);
            // Enlarged over it, and back to it.
            preview.setEnlarged(true);
            pump(150);
            check(physical(shown).height() > sized.height() && preview.userSize() == chosen, u"sized: enlarged did not go over the size"_s);
            preview.setEnlarged(false);
            pump(150);
            check(physical(shown) == sized, u"sized: back from enlarged is not the size dragged out"_s);
            // Dragged out of the enlarged window: that is the size, no longer enlarged.
            preview.setEnlarged(true);
            pump(150);
            drag({520, 360}, {0, 0});
            check(!preview.enlarged() && preview.userSize() == QSize(520, 360) && beside(physical(shown)),
                u"sized: an edge dragged while enlarged did not give the window that size"_s);
            // A double click on an edge: each file's own size again.
            ::SendMessageW(hwnd, WM_NCLBUTTONDBLCLK, HTRIGHT, 0);
            pump(150);
            showAndWait(item);
            check(preview.userSize().isEmpty() && physical(shown).size() == usual.size(),
                u"sized: a double click on an edge did not give the size back to the files"_s);
        } else {
            check(false, u"sized: preview window shown"_s);
        }
        preview.close();
        pump(50);
    }
    // GitHub #186, the report's own: the launcher at the foot of a screen, on
    // each screen this PC has (a portrait one has no room beside it there,
    // nor under it: the preview goes above). Wherever there is room, all of
    // the preview is in the work area and none of it over the launcher; the
    // launcher nudged a few pixels to and fro, the preview keeps its side
    // and its size (it shook at the edges). A window of the launcher's size
    // stands in for it: the real one places itself, and would not stay there.
    QWindow stand;
    stand.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    stand.setProperty("_q_showWithoutActivating", true);
    stand.create();
    win::setCloaked(&stand, true); // there for the rules, not for the eye
    const auto launcherAgain = qScopeGuard([&] { preview.setLauncherWindow(window); });
    preview.setLauncherWindow(&stand);
    for (QScreen* each : QGuiApplication::screens()) {
        QWindow* const window = &stand; // the launcher, for this check
        const QRect on = each->availableGeometry();
        const QSize size(760, 480);
        const QPoint foot(on.left() + (on.width() - size.width()) / 2, on.bottom() + 1 - size.height() - 8);
        stand.setGeometry(QRect(foot, size));
        stand.show();
        pump(150);
        if (stand.screen() != each || stand.geometry() != QRect(foot, size)) {
            check(false, u"at the foot: the stand-in did not go to the foot of the screen at %1,%2"_s.arg(on.left()).arg(on.top()));
            continue;
        }
        showInPreview(preview, item);
        QQuickWindow* shown = preview.window();
        check(shown && shown->isVisible(), u"at the foot: preview window shown"_s);
        if (shown && shown->isVisible()) {
            MONITORINFO monitor {.cbSize = sizeof(MONITORINFO)};
            ::GetMonitorInfoW(::MonitorFromWindow(reinterpret_cast<HWND>(window->winId()), MONITOR_DEFAULTTONEAREST), &monitor);
            const QRect work(QPoint(monitor.rcWork.left, monitor.rcWork.top), QPoint(monitor.rcWork.right - 1, monitor.rcWork.bottom - 1));
            const QRect first = physical(shown), launcherRect = physical(window);
            const auto sideOf = [](const QRect& rect, const QRect& by) {
                return rect.bottom() < by.top() ? 'A' : rect.left() > by.right() ? 'R' : rect.right() < by.left() ? 'L' : rect.top() > by.bottom() ? 'B' : 'O';
            };
            // The rooms as the rules see them (logical): which sides can take a window at all.
            const auto rooms = previewplacement::rooms(on, window->geometry());
            const bool beside = previewplacement::usable(rooms[0]) || previewplacement::usable(rooms[1]);
            const bool room = beside || previewplacement::usable(rooms[2]) || previewplacement::usable(rooms[3]);
            const char side = sideOf(first, launcherRect);
            const QString where = u"at the foot of the %1 screen at %2,%3: "_s
                .arg(on.height() > on.width() ? u"portrait"_s : u"landscape"_s).arg(on.left()).arg(on.top());
            say(u"preview placement (%1work %2x%3, launcher %4,%5 %6x%7, preview %8,%9 %10x%11, side %12; physical)"_s
                    .arg(where).arg(work.width()).arg(work.height())
                    .arg(launcherRect.x()).arg(launcherRect.y()).arg(launcherRect.width()).arg(launcherRect.height())
                    .arg(first.x()).arg(first.y()).arg(first.width()).arg(first.height()).arg(QChar::fromLatin1(side)));
            check(work.contains(first), where + u"the preview left the work area"_s);
            if (room)
                check(side != 'O', where + u"the preview covered the launcher though there was room"_s);
            if (!beside && previewplacement::usable(rooms[3]))
                check(side == 'A', where + u"the preview did not go above the launcher"_s);
            int changes = 0;
            for (const int dx : {3, -3, 6, -6, 2, -2, 0}) {
                window->setPosition(foot + QPoint(dx, 0));
                pump(80);
                const QRect now = physical(shown), by = physical(window);
                if (sideOf(now, by) != side || now.size() != first.size()) {
                    ++changes;
                    say(u"nudged by %1: preview %2,%3 %4x%5 (was %6x%7), side %8, %9 kind %10 enlarged %11 panel %12"_s.arg(dx).arg(now.x()).arg(now.y()).arg(now.width()).arg(now.height()).arg(first.width()).arg(first.height()).arg(QChar::fromLatin1(sideOf(now, by)), preview.path()).arg(int(preview.kind())).arg(preview.enlarged()).arg(launcher.panel()));
                }
                check(work.contains(now), where + u"nudged, the preview left the work area"_s);
            }
            check(changes == 0, where + u"small moves of the launcher changed the preview's side or size"_s);
            if (output)
                check(saveGrab(shown, output->filePath(u"preview-at-the-foot.png"_s)), where + u"screenshot"_s);
        }
        preview.close();
        pump(50);
    }
    stand.hide();
    window->setGeometry(before);
    settle(window);
}

void checkSearchMenuKeys(Launcher& launcher, SystemCatalog& places, QQuickWindow* window, FilePreview& preview, const QDir& output)
{
    QJsonArray checks;
    bool passed = true;
    const auto check = [&](bool okay, const QString& name) {
        checks.append(QJsonObject {{u"name"_s, name}, {u"passed"_s, okay}});
        passed = okay && passed;
        if (!okay) qWarning("search navigation regression: %s", qUtf8Printable(name));
    };
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}, const QString& text = {}, bool repeated = false) {
        QKeyEvent event(QEvent::KeyPress, code, modifiers, text, repeated);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto menuOpen = [&] { return window->property("menuOpen").toBool(); };
    const QString query = launcher.query();
    for (const bool panel : {false, true}) {
        launcher.setPanel(panel);
        window->resize(panel ? QSize(1200, 680) : QSize(760, 600));
        settle(window);
        const QString mode = panel ? u"panel: "_s : u"box: "_s;
        auto* field = visualNamed(window->contentItem(), panel ? u"panelSearchField"_s : u"searchField"_s);
        QObject* view = window->property("view").value<QObject*>();
        check(field && view, mode + u"production search field and list"_s);
        if (!field || !view) continue;
        field->forceActiveFocus();
        field->setProperty("cursorPosition", query.size());
        for (const auto [alias, arrow] : {std::pair{Qt::Key_J, Qt::Key_Down}, {Qt::Key_N, Qt::Key_Down},
                 {Qt::Key_K, Qt::Key_Up}, {Qt::Key_P, Qt::Key_Up}, {Qt::Key_U, Qt::Key_PageUp}, {Qt::Key_D, Qt::Key_PageDown}}) {
            for (const int start : {0, 2, 17}) {
                view->setProperty("currentIndex", start);
                key(arrow);
                const int expected = view->property("currentIndex").toInt();
                view->setProperty("currentIndex", start);
                key(alias, Qt::ControlModifier);
                check(view->property("currentIndex").toInt() == expected && launcher.query() == query && field->hasActiveFocus(),
                    mode + u"Ctrl+%1 matches %2 from row %3, retaining text and focus"_s.arg(int(alias)).arg(int(arrow)).arg(start));
            }
        }
        view->setProperty("currentIndex", 2);
        key(Qt::Key_J, Qt::ControlModifier, {}, true);
        check(view->property("currentIndex").toInt() == 3, mode + u"holding a navigation alias repeats"_s);
        view->setProperty("currentIndex", 2);
        key(Qt::Key_J, Qt::ControlModifier | Qt::AltModifier);
        check(view->property("currentIndex").toInt() == 2, mode + u"AltGr is not navigation"_s);
        QInputMethodEvent aliasComposition(u"shi"_s, {});
        QCoreApplication::sendEvent(field, &aliasComposition);
        key(Qt::Key_J, Qt::ControlModifier);
        check(view->property("currentIndex").toInt() == 2, mode + u"aliases do not move results during IME composition"_s);
        QInputMethodEvent aliasCompositionEnded;
        QCoreApplication::sendEvent(field, &aliasCompositionEnded);
        view->setProperty("currentIndex", 2);
        key(Qt::Key_Right);
        auto* menu = qobject_cast<QQuickWindow*>(window->property("contextMenu").value<QObject*>());
        check(menu && menuOpen(), mode + u"Right opens the selected row's menu"_s);
        if (!menu) continue;
        check(menu->property("row").toInt() == 2 && menu->property("highlighted").toInt() == 0,
            mode + u"menu starts on the first action for the selected file"_s);
        check(field->hasActiveFocus(), mode + u"menu keeps focus in the search field"_s);
        check(saveGrab(menu, output.filePath(panel ? u"search-menu-panel.png"_s : u"search-menu-box.png"_s)),
            mode + u"render the production menu"_s);
        const QVariantList entries = menu->property("entries").toList();
        const int count = static_cast<int>(entries.size());
        check(count > 0, mode + u"production menu entries are available to the probe"_s);
        const auto selectable = [&](int i) {
            const auto entry = entries[i].toMap();
            return !entry.value(u"separator"_s).toBool() && entry.value(u"enabled"_s, true).toBool();
        };
        key(Qt::Key_Up);
        int last = count - 1;
        while (last >= 0 && !selectable(last)) --last;
        check(last >= 0 && menu->property("highlighted").toInt() == last, mode + u"Up wraps to the last available action"_s);
        key(Qt::Key_Down);
        check(menu->property("highlighted").toInt() == 0, mode + u"Down wraps to the first action"_s);
        key(Qt::Key_Right, {}, {}, true);
        key(Qt::Key_O, Qt::ControlModifier, {}, true);
        check(menuOpen() && menu->property("highlighted").toInt() == 0, mode + u"holding a menu shortcut keeps the menu open"_s);
        bool skipped = count > 0;
        for (int i = 1; i < count; ++i) {
            if (!selectable(i)) continue;
            key(Qt::Key_Down);
            skipped = skipped && menu->property("highlighted").toInt() == i;
        }
        check(skipped, mode + u"Down visits available actions and skips separators"_s);
        key(Qt::Key_Left);
        check(!menuOpen() && field->hasActiveFocus() && launcher.query() == query
                && field->property("cursorPosition").toInt() == query.size() && view->property("currentIndex").toInt() == 2,
            mode + u"Left returns to the same result without editing the query"_s);
        key(Qt::Key_Right, {}, {}, true);
        check(!menuOpen(), mode + u"holding Right to edit does not open a menu"_s);
        field->setProperty("cursorPosition", 1);
        key(Qt::Key_Right);
        check(!menuOpen() && field->property("cursorPosition").toInt() == 2, mode + u"Right within the query moves the caret"_s);
        QMetaObject::invokeMethod(field, "select", Q_ARG(int, 0), Q_ARG(int, query.size()));
        key(Qt::Key_Right);
        check(!menuOpen() && field->property("selectedText").toString().isEmpty(), mode + u"Right collapses a text selection"_s);
        for (const auto modifier : {Qt::ShiftModifier, Qt::ControlModifier, Qt::AltModifier, Qt::MetaModifier}) {
            field->setProperty("cursorPosition", query.size());
            key(Qt::Key_Right, modifier);
            check(!menuOpen(), mode + u"modified Right stays out of the menu (%1)"_s.arg(int(modifier)));
        }
        field->setProperty("cursorPosition", query.size());
        QInputMethodEvent composing(u"shi"_s, {});
        QCoreApplication::sendEvent(field, &composing);
        check(field->property("preeditText").toString() == u"shi", mode + u"IME fixture is composing"_s);
        key(Qt::Key_Right);
        check(!menuOpen(), mode + u"Right does not open a menu during IME composition"_s);
        QInputMethodEvent composingForShortcut(u"shi"_s, {});
        QCoreApplication::sendEvent(field, &composingForShortcut);
        check(field->property("preeditText").toString() == u"shi", mode + u"Ctrl+O fixture is composing"_s);
        key(Qt::Key_O, Qt::ControlModifier);
        check(!menuOpen(), mode + u"Ctrl+O does not open a menu during IME composition"_s);
        QInputMethodEvent ended;
        QCoreApplication::sendEvent(field, &ended);
        field->setProperty("cursorPosition", 1);
        key(Qt::Key_O, Qt::ControlModifier);
        check(menuOpen(), mode + u"Ctrl+O opens the menu from any caret position"_s);
        key(Qt::Key_Escape);
        check(!menuOpen() && field->property("cursorPosition").toInt() == 1 && launcher.query() == query,
            mode + u"Escape returns without moving the caret or clearing the query"_s);
        key(Qt::Key_O, Qt::ControlModifier);
        QInputMethodEvent resumedComposition(u"shi"_s, {});
        QCoreApplication::sendEvent(field, &resumedComposition);
        // The letters being composed are searched where they will go (GitHub #157); the field keeps its own text.
        check(!menuOpen() && field->property("text").toString() == query
                && launcher.query() == query.left(1) + u"shi"_s + query.mid(1),
            mode + u"starting IME composition closes the menu, its letters in the search"_s);
        QCoreApplication::sendEvent(field, &ended);
        check(launcher.query() == query, mode + u"a composition given up leaves the query as typed"_s);
        QElapsedTimer rowsBack; // the rows of the query as typed, for the checks below
        rowsBack.start();
        while (launcher.searching() && rowsBack.elapsed() < 2000)
            pump(10);
        for (const auto modifier : {Qt::ControlModifier | Qt::ShiftModifier, Qt::ControlModifier | Qt::AltModifier,
                 Qt::ControlModifier | Qt::MetaModifier}) {
            key(Qt::Key_O, modifier);
            check(!menuOpen(), mode + u"Ctrl+O requires its exact modifiers (%1)"_s.arg(modifier.toInt()));
        }
        field->setProperty("cursorPosition", query.size());
        key(Qt::Key_Right);
        int previewAction = -1;
        for (int i = 0; i < count; ++i) {
            if (entries[i].toMap().value(u"action"_s, -1).toInt() == Launcher::Preview) previewAction = i;
        }
        check(previewAction >= 0, mode + u"the real file has a Preview action"_s);
        if (previewAction >= 0) {
            for (int i = 1; i <= previewAction; ++i)
                if (selectable(i)) key(Qt::Key_Down);
            key(Qt::Key_Return);
            const bool opened = panel ? launcher.panelPreviewOpen() && !preview.isOpen() : preview.isOpen();
            check(!menuOpen() && opened, mode + u"Enter executes the highlighted production action"_s);
            launcher.closePanelPreview();
            preview.close();
        }
        key(Qt::Key_Right);
        key(Qt::Key_Z, {}, u"z"_s);
        check(!menuOpen() && launcher.query() == query + u'z' && field->hasActiveFocus(), mode + u"typing closes the menu and resumes search"_s);
        launcher.setQuery(query);
        QElapsedTimer timeout;
        timeout.start();
        while (launcher.searching() && timeout.elapsed() < 2000) pump(10);
        check(!launcher.searching() && launcher.results()->count() == 18, mode + u"the real search recovers after editing"_s);
        // #937: the real file selected in the box and panel, without opening Explorer.
        view->setProperty("currentIndex", 2);
        const QString chosen = launcher.results()->pathAt(2);
        QStringList revealed;
        launcher.setRevealer([&](const QString& path) { revealed.append(path); return true; });
        launcher.setFileActions({}, {}, u"Ctrl+G"_s);
        key(Qt::Key_G, Qt::ControlModifier | Qt::ShiftModifier);
        key(Qt::Key_G, Qt::ControlModifier);
        key(Qt::Key_G, Qt::ControlModifier, {}, true);
        check(!chosen.isEmpty() && revealed == QStringList{chosen}, mode + u"the location key reveals the chosen file once"_s);
        key(Qt::Key_O, Qt::ControlModifier);
        key(Qt::Key_G, Qt::ControlModifier);
        check(!menuOpen() && revealed == QStringList{chosen, chosen}, mode + u"the menu accepts the location shortcut"_s);
        revealed.clear();
        key(Qt::Key_Return, Qt::ControlModifier);
        launcher.setFileActions({}, {}, {});
        key(Qt::Key_G, Qt::ControlModifier);
        check(revealed == QStringList{chosen}, mode + u"Ctrl+Enter still works and clearing the extra key takes effect"_s);
        launcher.setRevealer({});
        view->setProperty("currentIndex", -1);
        field->setProperty("cursorPosition", query.size());
        key(Qt::Key_Right);
        key(Qt::Key_O, Qt::ControlModifier);
        check(!menuOpen(), mode + u"no selected result opens no menu"_s);
        if (!panel && launcher.results()->at(0)) {
            const QString folder = QFileInfo(launcher.results()->at(0)->path).absolutePath();
            const QString prefix = QDir::toNativeSeparators(folder) + u"\\ "_s;
            launcher.setTypingFolder(prefix);
            launcher.setQuery(prefix + query);
            timeout.restart();
            while (launcher.searching() && timeout.elapsed() < 2000) pump(10);
            const bool only = launcher.typingFolderOnly();
            key(Qt::Key_D, Qt::ControlModifier);
            check(launcher.typingFolderOnly() == only, mode + u"Ctrl+D pages without changing the folder filter"_s);
            const bool level = launcher.typingFolderLevel();
            key(Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
            const bool onlyThen = launcher.typingFolderOnly();
            const bool levelThen = launcher.typingFolderLevel();
            check(onlyThen != only || levelThen != level, mode + u"Ctrl+Shift+D switches the current folder filter"_s);
            key(Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
            key(Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
            check(launcher.typingFolderOnly() == only && launcher.typingFolderLevel() == level,
                mode + u"Ctrl+Shift+D comes round to the start again (everywhere, folder, this level)"_s);
            launcher.setTypingFolder({});
            launcher.setQuery(query);
            timeout.restart();
            while (launcher.searching() && timeout.elapsed() < 2000) pump(10);
        }
        view->setProperty("currentIndex", 0);
    }
    const auto previousScope = launcher.scope();
    launcher.setScope(Launcher::All);
    launcher.setSearchKinds(false, false);
    places.setOwnPlaces({settingsPlace(u"Win顺 设置"_s, {})}); // as App gives them (GitHub #389)
    launcher.setQuery(u"设置"_s);
    QElapsedTimer settingsWait;
    settingsWait.start();
    while (launcher.searching() && settingsWait.elapsed() < 3000) pump(10);
    const auto* settingsRow = launcher.results()->at(0);
    check(settingsRow && settingsRow->isSettings(), u"settings are searchable with app and Windows place searches disabled"_s);
    check(launcher.results()->data(launcher.results()->index(0), ResultModel::SettingsActionRole).toBool()
            && !launcher.results()->data(launcher.results()->index(0), ResultModel::FolderRole).toString().contains(u"winshun:"),
        u"settings have an action-only row and a user-facing description"_s);
    int settingsOpened = 0;
    const auto settingsConnection = QObject::connect(&launcher, &Launcher::settingsRequested, [&] { ++settingsOpened; });
    auto* settingsField = visualNamed(window->contentItem(), u"panelSearchField"_s);
    if (settingsField) settingsField->forceActiveFocus();
    window->property("view").value<QObject*>()->setProperty("currentIndex", 0);
    launcher.setFileActions({}, {}, u"Ctrl+G"_s);
    key(Qt::Key_G, Qt::ControlModifier);
    check(settingsOpened == 0, u"the location key does not invoke a non-file row's secondary action"_s);
    launcher.setFileActions({}, {}, {});
    key(Qt::Key_Return);
    check(settingsOpened == 1, u"Enter on the settings result dispatches the internal settings action"_s);
    key(Qt::Key_Comma, Qt::ControlModifier);
    key(Qt::Key_Comma, Qt::ControlModifier, {}, true);
    check(settingsOpened == 2, u"Ctrl+, opens settings once, ignoring auto-repeat"_s);
    // The second key for Enter (GitHub #293): through Main.qml, what Enter
    // does on the row; never Space; nothing with none set.
    key(Qt::Key_Q, Qt::AltModifier);
    check(settingsOpened == 2, u"Alt+Q does nothing with no open key set"_s);
    launcher.setOpenHotkey(u"Space"_s);
    check(launcher.openHotkey().isEmpty(), u"Space is refused as the open key"_s);
    launcher.setOpenHotkey(u"Alt+Q"_s);
    key(Qt::Key_Q, Qt::AltModifier | Qt::ShiftModifier);
    check(settingsOpened == 2, u"the open key needs its exact modifiers"_s);
    key(Qt::Key_Q, Qt::AltModifier);
    key(Qt::Key_Q, Qt::AltModifier, {}, true);
    check(settingsOpened == 3, u"the open key opens the row as Enter does, once a press"_s);
    key(Qt::Key_Return);
    check(settingsOpened == 4, u"Enter still opens with an open key set"_s);
    launcher.setOpenHotkey({});
    key(Qt::Key_Q, Qt::AltModifier);
    check(settingsOpened == 4, u"clearing the open key disables it"_s);
    // Its menu (GitHub #389, #390): open them, copy their link, keep them among the favorites; nothing of a file's.
    const QVariantList settingsMenu = launcher.menuItems(0);
    const auto said = [&](const QString& text) {
        return std::ranges::any_of(settingsMenu, [&](const QVariant& item) { return item.toMap().value(u"text"_s).toString() == text; });
    };
    check(!settingsMenu.isEmpty() && settingsMenu.first().toMap().value(u"text"_s).toString() == u"打开设置"_s && said(u"复制链接"_s)
            && !said(u"打开所在位置"_s) && !said(u"复制打开命令"_s),
        u"settings' menu opens them and copies their link, nothing of a file's"_s);
    settle(window, 3);
    check(saveGrab(window, output.filePath(u"search-settings-entry.png"_s)), u"render the settings entry"_s);
    // The settings' pages and options (GitHub #601), as App gives them: found by their name with a
    // word for settings, never without one, and opened by Win顺 itself, at the page or the row.
    {
        PlaceList own {settingsPlace(u"Win顺 设置"_s, {})};
        std::ranges::move(aisettings::settingsPlaces(u"Win顺 设置"_s, {}), std::back_inserter(own));
        places.setOwnPlaces(std::move(own));
        QStringList opened;
        const auto placeConnection = QObject::connect(&launcher, &Launcher::settingsPlaceRequested,
            [&](const QString& command) { opened.append(command); });
        const auto rows = [&](const QString& text) {
            launcher.setQuery(text);
            settingsWait.restart();
            while (launcher.searching() && settingsWait.elapsed() < 3000) pump(10);
            QStringList names; // each as its row reads: the name, and where it is
            for (int i = 0; i < launcher.results()->count(); ++i) {
                names.append(launcher.results()->at(i)->name + u" ("_s
                    + launcher.results()->data(launcher.results()->index(i), ResultModel::FolderRole).toString() + u')');
            }
            return names;
        };
        const auto enter = [&] {
            window->property("view").value<QObject*>()->setProperty("currentIndex", 0);
            key(Qt::Key_Return);
        };
        QStringList found = rows(u"剪贴板设置"_s);
        check(found.value(0) == u"Win顺 设置 › 剪贴板 (设置页)" && found.size() > 1 && found.size() <= 6
                && found.value(1).endsWith(u"(Win顺 设置 › 剪贴板)") && !found.join(u' ').contains(u"winshun:"),
            u"a page's name with 设置 lists the page first, then options so named, each saying where it is: "_s + found.join(u" | "));
        settle(window, 3);
        check(saveGrab(window, output.filePath(u"search-settings-pages.png"_s)), u"render the settings' pages and options found"_s);
        enter();
        found = rows(u"自动检查更新 设置"_s);
        check(found.value(0) == u"自动检查更新 (Win顺 设置 › 常规)", u"an option's name with 设置 lists the option with its page: "_s + found.join(u" | "));
        enter();
        found = rows(u"备份设置"_s);
        check(found.value(0) == u"Win顺 设置 › 常规 (设置页)", u"a heading of a page leads to the page: "_s + found.join(u" | "));
        found = rows(u"ai settings"_s);
        check(found.value(0) == u"Win顺 设置 › AI 助手 (设置页)", u"a page that is no section of the catalog is found too: "_s + found.join(u" | "));
        enter();
        check(opened == (QStringList {u"winshun:settings/clipboard"_s, u"winshun:settings/option/Update/Automatic"_s, u"winshun:settings/ai"_s})
                && settingsOpened == 4,
            u"Enter asks for that page or option, not the settings as a whole: "_s + opened.join(u" | "));
        const auto within = [](const QStringList& names) { // a page (so named) or an option (so placed)
            return std::ranges::count_if(names, [](const QString& name) { return name.contains(u"Win顺 设置 ›"); });
        };
        check(within(rows(u"剪贴板"_s)) == 0 && within(rows(u"设置"_s)) == 0 && within(rows(u"更新"_s)) == 0,
            u"without a word for settings, or with it alone, none of them is listed"_s);
        QObject::disconnect(placeConnection);
        places.setOwnPlaces({settingsPlace(u"Win顺 设置"_s, {})});
    }
    QObject::disconnect(settingsConnection);
    launcher.setSearchKinds(true, true);
    launcher.setScope(previousScope);
    // Main.qml empty-box Space preview when previewHotkey is "Space" (GitHub #836).
    {
        launcher.setPanel(false);
        window->resize(760, 600);
        launcher.setStartList(Launcher::RecentlyModified);
        launcher.setPreviewHotkey(u"Space"_s);
        launcher.setQuery({});
        settingsWait.restart();
        while ((launcher.searching() || launcher.results()->count() == 0) && settingsWait.elapsed() < 3000)
            pump(10);
        settle(window);
        auto* boxField = visualNamed(window->contentItem(), u"searchField"_s);
        QObject* boxView = window->property("view").value<QObject*>();
        if (boxField)
            boxField->forceActiveFocus();
        if (boxView)
            boxView->setProperty("currentIndex", 0);
        preview.close();
        key(Qt::Key_Space, Qt::ShiftModifier, u" "_s);
        check(!preview.isOpen(), u"launcher: Shift+Space on an empty box types a space instead of previewing"_s);
        launcher.setQuery({});
        settingsWait.restart();
        while ((launcher.searching() || launcher.results()->count() == 0) && settingsWait.elapsed() < 3000)
            pump(10);
        settle(window);
        if (boxView)
            boxView->setProperty("currentIndex", 0);
        key(Qt::Key_Space, Qt::NoModifier, u" "_s);
        check(preview.isOpen(), u"launcher: Space previews row 0 directly on an empty box when previewHotkey is Space"_s);
        key(Qt::Key_Space, Qt::NoModifier, u" "_s);
        check(!preview.isOpen(), u"launcher: pressing Space again closes the empty-box preview"_s);
        launcher.setPreviewHotkey(u"Alt+P"_s);
        launcher.setStartList(Launcher::RecentlyOpened);
        launcher.setPanel(true);
        window->resize(1200, 680);
        settle(window);
    }
    launcher.setQuery(query);
    settingsWait.restart();
    while (launcher.searching() && settingsWait.elapsed() < 3000) pump(10);
    QFile report(output.filePath(u"search-navigation.json"_s));
    check(report.open(QIODevice::WriteOnly), u"write the regression report"_s);
    if (report.isOpen()) report.write(QJsonDocument(QJsonObject {{u"passed"_s, passed}, {u"checks"_s, checks}}).toJson());
    say(u"search navigation: %1 checks, production Main.qml/Launcher/ContextMenu, local Qt key and IME events, %2"_s
        .arg(checks.size()).arg(passed ? u"passed" : u"FAILED"));
    if (!passed)
        throw std::runtime_error("Production search navigation regression failed; see search-navigation.json");
}

void checkFolderSteps(Launcher& launcher, IndexService& index, QQuickWindow* window, const QDir& output)
{
    QJsonArray checks;
    bool passed = true;
    const auto check = [&](bool okay, const QString& name) {
        checks.append(QJsonObject {{u"name"_s, name}, {u"passed"_s, okay}});
        passed = okay && passed;
        if (!okay) qWarning("folder steps regression: %s", qUtf8Printable(name));
    };
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}, const QString& text = {}) {
        QKeyEvent event(QEvent::KeyPress, code, modifiers, text);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto rows = [&] { // the rows of what the box holds now
        QElapsedTimer timeout;
        timeout.start();
        while (launcher.searching() && timeout.elapsed() < 3000)
            pump(10);
        pump(30);
    };
    const auto type = [&](const QString& text) {
        launcher.setQuery(text);
        rows();
    };
    QTemporaryDir temporary;
    const QString base = QDir::toNativeSeparators(temporary.path());
    QDir(temporary.path()).mkpath(u"合同资料/2026"_s);
    QDir(temporary.path()).mkpath(u"未索引"_s);
    for (const QString& name : {u"合同资料/说明.txt"_s, u"合同资料/2026/清单.txt"_s, u"未索引/备注.txt"_s}) {
        QFile file(temporary.filePath(name));
        check(file.open(QIODevice::WriteOnly) && file.write("x") == 1, u"create "_s + name);
    }
    const QString contracts = base + u"\\合同资料"_s;
    const QString year = contracts + u"\\2026"_s;
    const QString unindexed = base + u"\\未索引"_s;
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const auto root = files->addRoot(base.toStdString());
        const auto folder = files->add(root, "合同资料", EntryFlag::Directory);
        files->add(folder, "说明.txt", 0);
        files->add(files->add(folder, "2026", EntryFlag::Directory), "清单.txt", 0);
    }
    const QString folderHint = QCoreApplication::translate("ws::Launcher", "进入文件夹");
    const QString backHint = QCoreApplication::translate("ws::Launcher", "返回上一级");
    const auto tabHint = [&] { return launcher.keyHints().value(u"tab"_s).toString(); };
    const auto rowOf = [&](const QString& path) { return launcher.results()->indexOf(path); };
    const auto previousScope = launcher.scope();
    const int previousType = launcher.fileType();
    const QString previousQuery = launcher.query();
    const QSize previousSize = window->size();
    for (const bool panel : {false, true}) {
        launcher.setPanel(panel);
        window->resize(panel ? QSize(1200, 680) : QSize(760, 600));
        settle(window, 2);
        const QString mode = panel ? u"panel: "_s : u"box: "_s;
        auto* field = visualNamed(window->contentItem(), panel ? u"panelSearchField"_s : u"searchField"_s);
        QObject* view = window->property("view").value<QObject*>();
        check(field && view, mode + u"production search field and list"_s);
        if (!field || !view)
            continue;
        field->forceActiveFocus();
        const auto current = [&] { return view->property("currentIndex").toInt(); };
        const auto caretAtEnd = [&] {
            return field->property("text").toString() == launcher.query()
                && field->property("cursorPosition").toInt() == launcher.query().size();
        };
        // The keyboard onto `row` as the user puts it there: an arrow from the
        // row next to it (↑ on the first row, which keeps it there).
        const auto arrive = [&](int row) {
            const int count = view->property("count").toInt();
            if (row < 0 || row >= count)
                return false;
            view->setProperty("currentIndex", row > 0 ? row - 1 : std::min(1, count - 1));
            key(row > 0 ? Qt::Key_Down : Qt::Key_Up);
            return current() == row;
        };
        launcher.setScope(Launcher::All);
        type(u"合同资料"_s);
        int row = rowOf(contracts);
        check(row >= 0, mode + u"the folder is found by its name"_s);
        view->setProperty("currentIndex", row); // where the list put the keyboard, nobody chose it
        key(Qt::Key_Tab);
        rows();
        check(launcher.scope() != Launcher::All && launcher.query() == u"合同资料", mode + u"Tab on a folder nobody chose switches the scope"_s);
        key(Qt::Key_Backtab, Qt::ShiftModifier);
        rows();
        check(launcher.scope() == Launcher::All, mode + u"Shift+Tab comes back to 全部"_s);
        row = rowOf(contracts);
        check(arrive(row) && tabHint() == folderHint, mode + u"chosen with the arrows, the footer says Tab goes into it"_s);
        key(Qt::Key_Tab);
        check(launcher.query() == contracts + u'\\' && launcher.scope() == Launcher::All && caretAtEnd(),
            mode + u"Tab puts the folder chosen in the box, the caret after it"_s);
        rows();
        check(current() == 0 && launcher.results()->pathAt(0) == contracts && rowOf(year) > 0
                && rowOf(year) < rowOf(contracts + u"\\说明.txt"_s),
            mode + u"its listing: the folder itself on top, folders first"_s);
        check(tabHint() == backHint && launcher.keyHints().value(u"tabKeys"_s).toString() == u"Ctrl+Backspace",
            mode + u"in the folder, the footer gives the way back"_s);
        check(arrive(rowOf(year)), mode + u"down onto the folder in it"_s);
        key(Qt::Key_Tab);
        rows();
        check(launcher.query() == year + u'\\' && rowOf(year + u"\\清单.txt"_s) > 0, mode + u"Tab goes on down"_s);
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.query() == contracts + u'\\' && caretAtEnd() && current() == rowOf(year) && tabHint() == folderHint,
            mode + u"Ctrl+Backspace comes back, on the folder it left, chosen"_s);
        key(Qt::Key_Tab);
        rows();
        check(launcher.query() == year + u'\\', mode + u"Tab goes into it again"_s);
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.query() == u"合同资料" && launcher.scope() == Launcher::All && caretAtEnd() && current() == rowOf(contracts)
                && tabHint() == folderHint,
            mode + u"Ctrl+Backspace twice: back at the words, on the folder"_s);
        check(field->hasActiveFocus() && !window->property("menuOpen").toBool(), mode + u"the keyboard stays in the box"_s);
        if (panel)
            continue;
        // In 文件夹: back to it.
        launcher.setScope(Launcher::Folders);
        type(u"合同资料"_s);
        check(arrive(rowOf(contracts)), mode + u"文件夹: on the folder"_s);
        key(Qt::Key_Tab);
        rows();
        check(launcher.scope() == Launcher::All && launcher.query() == contracts + u'\\', mode + u"文件夹: Tab goes in, in 全部"_s);
        settle(window, 2);
        const QQuickItem* footerHint = shownNamed(window->contentItem(), u"footerTabHint"_s);
        check(footerHint && footerHint->property("label").toString() == backHint
                && footerHint->property("keys").toString() == u"Ctrl+Backspace",
            mode + u"the footer shows Ctrl+Backspace 返回上一级"_s);
        saveGrab(window, output.filePath(u"folder-steps-box.png"_s));
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.scope() == Launcher::Folders && launcher.query() == u"合同资料", mode + u"文件夹: Ctrl+Backspace comes back to it"_s);
        launcher.setScope(Launcher::All);
        // A part of a name typed: the folder it completes takes Tab at once.
        type(base + u"\\合同"_s);
        check(current() == 0 && launcher.results()->pathAt(0) == contracts && tabHint() == folderHint,
            mode + u"a part of a name typed: the folder it completes is offered"_s);
        key(Qt::Key_Tab);
        rows();
        check(launcher.query() == contracts + u'\\', mode + u"Tab completes the path"_s);
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.query() == base + u"\\合同"_s, mode + u"Ctrl+Backspace brings back the path as typed"_s);
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.query() == base + u'\\' && current() == 0, mode + u"then takes the name typed away"_s);
        // Tab a moment after typing, before the rows for it came: on those
        // rows, never on a folder of the last query's (未索引, for "…\未").
        type(base + u"\\未"_s);
        launcher.setQuery(base + u"\\合同"_s);
        const bool coming = launcher.searching();
        key(Qt::Key_Tab);
        rows();
        pump(50); // the Tab that waited goes after the rows are in
        rows();
        check(launcher.query() == contracts + u'\\' && launcher.scope() == Launcher::All,
            mode + u"Tab right after typing completes from the rows for it (they were %1 yet)"_s
                .arg(coming ? u"not there"_s : u"there"_s));
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.query() == base + u'\\', mode + u"and back out to the folder typed"_s);
        // A folder not indexed, listed from the disk.
        check(arrive(rowOf(unindexed)), mode + u"onto a folder not indexed"_s);
        key(Qt::Key_Tab);
        rows();
        check(launcher.query() == unindexed + u'\\' && rowOf(unindexed + u"\\备注.txt"_s) > 0,
            mode + u"Tab lists a folder not indexed"_s);
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.query() == base + u'\\' && current() == rowOf(unindexed), mode + u"and comes back out of it"_s);
        // A path typed, not stepped into: a level up, the folder left chosen there.
        type(year + u'\\');
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.query() == contracts + u'\\' && current() == rowOf(year) && tabHint() == folderHint,
            mode + u"Ctrl+Backspace on a path typed goes up, on the folder it left"_s);
        // The caret elsewhere, or words selected: Ctrl+Backspace edits as ever.
        type(year + u'\\');
        field->setProperty("cursorPosition", 3);
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.query() != contracts + u'\\' && launcher.query().size() < year.size() + 1,
            mode + u"with the caret inside the path, Ctrl+Backspace deletes a word"_s);
        type(year + u'\\');
        QMetaObject::invokeMethod(field, "selectAll");
        key(Qt::Key_Backspace, Qt::ControlModifier);
        rows();
        check(launcher.query() != contracts + u'\\', mode + u"with the words selected, Ctrl+Backspace deletes them"_s);
        // → on a folder: its menu, with 进入此文件夹搜索, as before.
        type(u"合同资料"_s);
        check(arrive(rowOf(contracts)), mode + u"onto the folder for its menu"_s);
        field->setProperty("cursorPosition", launcher.query().size());
        key(Qt::Key_Right);
        auto* menu = qobject_cast<QQuickWindow*>(window->property("contextMenu").value<QObject*>());
        bool browses = false;
        for (const QVariant& entry : menu ? menu->property("entries").toList() : QVariantList())
            browses = browses || entry.toMap().value(u"action"_s, -1).toInt() == Launcher::BrowseFolder;
        check(window->property("menuOpen").toBool() && browses, mode + u"→ opens the folder's menu, with its browse action"_s);
        key(Qt::Key_Escape);
        check(!window->property("menuOpen").toBool() && launcher.query() == u"合同资料", mode + u"Esc closes it, the words kept"_s);
        // Regex mode: the words are patterns, Tab is the scopes'.
        key(Qt::Key_R, Qt::ControlModifier);
        rows();
        check(launcher.regexMode() && arrive(rowOf(contracts)), mode + u"regex mode: on the folder"_s);
        key(Qt::Key_Tab);
        rows();
        check(launcher.query() == u"合同资料" && launcher.scope() != Launcher::All, mode + u"regex mode: Tab switches the scope"_s);
        key(Qt::Key_R, Qt::ControlModifier);
        launcher.setScope(Launcher::All);
        rows();
        check(!launcher.regexMode(), mode + u"regex mode off again"_s);
    }
    if (previousType >= 0)
        launcher.chooseFileType(previousType);
    else
        launcher.setScope(previousScope);
    window->resize(previousSize);
    type(previousQuery);
    QFile report(output.filePath(u"folder-steps.json"_s));
    check(report.open(QIODevice::WriteOnly), u"write the regression report"_s);
    if (report.isOpen()) report.write(QJsonDocument(QJsonObject {{u"passed"_s, passed}, {u"checks"_s, checks}}).toJson());
    report.close(); // written before a throw ends the process
    say(u"folder steps (#361): %1 checks, production Main.qml/Launcher, local Qt key events, %2"_s
        .arg(checks.size()).arg(passed ? u"passed" : u"FAILED"));
    if (!passed)
        throw std::runtime_error("Folder step regression failed; see folder-steps.json");
}

namespace {

// The windows filedialog::kind takes for an Open dialog of Windows Vista and
// later: the view host, the address bar's crumbs and the file name box
// (cmb13). Their names only, as tests/FakeFileDialog.h; never shown, and
// they do nothing.
class OpenDialogStandIn {
public:
    OpenDialogStandIn()
    {
        for (const wchar_t* name : {L"DUIViewWndClassName", L"WorkerW", L"ReBarWindow32", L"Address Band Root",
                 L"msctls_progress32", L"Breadcrumb Parent", L"ToolbarWindow32", L"ComboBoxEx32"}) {
            WNDCLASSW wc {};
            wc.lpfnWndProc = ::DefWindowProcW;
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.lpszClassName = name;
            ::RegisterClassW(&wc); // this module's, before the system's of that name; fails harmlessly once there
        }
        m_dialog = make(L"#32770", nullptr);
        make(L"DUIViewWndClassName", m_dialog);
        HWND parent = m_dialog;
        for (const wchar_t* name : {L"WorkerW", L"ReBarWindow32", L"Address Band Root", L"msctls_progress32",
                 L"Breadcrumb Parent", L"ToolbarWindow32"})
            parent = make(name, parent);
        make(L"ComboBoxEx32", m_dialog, 0x47C); // cmb13
    }
    ~OpenDialogStandIn()
    {
        if (m_dialog)
            ::DestroyWindow(m_dialog);
    }
    OpenDialogStandIn(const OpenDialogStandIn&) = delete;
    OpenDialogStandIn& operator=(const OpenDialogStandIn&) = delete;

    HWND window() const { return m_dialog; }

private:
    static HWND make(const wchar_t* className, HWND parent, int id = 0)
    {
        return ::CreateWindowExW(0, className, L"", parent ? WS_CHILD : WS_POPUP, 0, 0, 10, 10, parent,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), ::GetModuleHandleW(nullptr), nullptr);
    }

    HWND m_dialog = nullptr;
};

} // namespace

void checkDialogSearchKeys(IndexService& index, QQmlEngine* engine, const QDir& output)
{
    QTemporaryDir temporary;
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(temporary.filePath(u"history.tsv"_s));
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    DialogBar bar(&search, &history, &favorites, {});
    QQmlComponent component(engine, u"WinShun"_s, u"DialogBarWindow"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(&bar)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << "dialog search navigation:" << component.errorString(); return; }
    bar.setWindow(window);
    window->resize(760, 360);
    showOffScreen(window);
    const QString query = u"测试照片"_s;
    bar.setQuery(query);
    QElapsedTimer timeout;
    timeout.start();
    while (bar.results()->count() != 18 && timeout.elapsed() < 2000) pump(10);
    QJsonArray checks;
    bool passed = true;
    const auto check = [&](bool okay, const QString& name) {
        checks.append(QJsonObject {{u"name"_s, name}, {u"passed"_s, okay}});
        passed = okay && passed;
        if (!okay) qWarning("dialog search navigation regression: %s", qUtf8Printable(name));
    };
    check(bar.results()->count() == 18, u"the dialog bar receives the real name search results"_s);
    auto* field = visualNamed(window->contentItem(), u"dialogSearchField"_s);
    auto* list = visualNamed(window->contentItem(), u"dialogResults"_s);
    check(field && list, u"production dialog field and result list"_s);
    settle(window);
    auto* logo = visualNamed(window->contentItem(), u"dialogSearchLogo"_s);
    check(logo && logo->isVisible() && logo->property("status").toInt() == 1,
        u"the dialog search bar loads its inline program logo"_s);
    check(logo && field && logo->x() + logo->width() + 8 <= field->x() && field->x() == 40,
        u"the program logo keeps the original input alignment and spacing"_s);
    const QString originalQuery = bar.query();
    const int originalHeight = window->height();
    bar.setQuery({});
    window->setHeight(bar.barHeight());
    settle(window);
    check(saveGrab(window, output.filePath(u"dialog-search-logo.png"_s)), u"render the dialog logo with the empty search field"_s);
    // 搜索框显示 Logo off (GitHub #547): no Logo, the words where its left edge was.
    if (logo && field) {
        const qreal logoLeft = logo->x();
        bar.setSearchLogo(false);
        settle(window);
        check(!logo->isVisible() && field->x() == logoLeft, u"without the Logo the dialog field starts where the Logo's left edge was"_s);
        check(saveGrab(window, output.filePath(u"dialog-search-no-logo.png"_s)), u"render the dialog bar without the Logo"_s);
        bar.setSearchLogo(true);
        settle(window);
        check(logo->isVisible() && field->x() == 40, u"the Logo back on restores the dialog field's place"_s);
    }
    window->setHeight(originalHeight);
    bar.setQuery(originalQuery);
    timeout.restart();
    while (bar.results()->count() != 18 && timeout.elapsed() < 2000) pump(10);
    if (field && list) {
        // Native dialog placement/activation is outside this key test. Show
        // its real view offscreen without changing the desktop's focus.
        list->setVisible(true);
        list->setHeight(5 * bar.rowHeight());
        settle(window);
        // #245: two lines belong together; the gap to the next result must
        // remain larger than the space between a name and its folder.
        const QString previousSize = SystemTheme::uiSize();
        for (const QString& size : {u"dense"_s, u"compact"_s, u"standard"_s, u"roomy"_s}) {
            SystemTheme::setUiSize(size);
            DialogBar::setUiSize(size);
            list->setHeight(5 * bar.rowHeight());
            settle(window);
            auto* text = visualNamed(list, u"dialogResultText"_s);
            auto* name = text ? visualNamed(text, u"dialogResultName"_s) : nullptr;
            auto* folder = text ? visualNamed(text, u"dialogResultFolder"_s) : nullptr;
            check(text && name && folder, size + u": production dialog text layout"_s);
            if (text && name && folder) {
                const qreal innerGap = folder->y() - name->parentItem()->height();
                const qreal outerGap = bar.rowHeight() - text->height();
                check(text->y() >= 4 && outerGap >= std::max(8.0, innerGap + 2),
                    size + u": dialog result spacing (inner %1, outer %2)"_s.arg(innerGap).arg(outerGap));
                check(saveGrab(window, output.filePath(u"dialog-result-spacing-%1.png"_s.arg(size))), size + u": render dialog result spacing"_s);
            }
        }
        SystemTheme::setUiSize(previousSize);
        DialogBar::setUiSize(previousSize);
        list->setHeight(5 * bar.rowHeight());
        settle(window);
        field->forceActiveFocus();
        field->setProperty("cursorPosition", query.size());
        list->setProperty("currentIndex", 2);
        const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}, bool repeated = false) {
            QKeyEvent event(QEvent::KeyPress, code, modifiers, {}, repeated);
            QCoreApplication::sendEvent(window, &event);
        };
        const auto menuOpen = [&] { return window->property("menuOpen").toBool(); };
        for (const auto [alias, arrow] : {std::pair{Qt::Key_J, Qt::Key_Down}, {Qt::Key_N, Qt::Key_Down},
                 {Qt::Key_K, Qt::Key_Up}, {Qt::Key_P, Qt::Key_Up}, {Qt::Key_U, Qt::Key_PageUp}, {Qt::Key_D, Qt::Key_PageDown}}) {
            list->setProperty("currentIndex", 2);
            key(arrow);
            const int expected = list->property("currentIndex").toInt();
            list->setProperty("currentIndex", 2);
            key(alias, Qt::ControlModifier);
            check(list->property("currentIndex").toInt() == expected && bar.query() == query && field->hasActiveFocus(),
                u"dialog Ctrl+%1 matches the existing navigation key"_s.arg(int(alias)));
        }
        // 字母直达 as in the launcher and the clipboard (GitHub #357): the
        // numbers keep their column on the rows' left, the letters take it,
        // Shift+letter only selects, Esc only puts the numbers back.
        auto* hints = visualNamed(window->contentItem(), u"dialogNumberHints"_s);
        bar.setLetterJump(true, u"auto"_s, u"ASDFGHJKLQWERTYUIOPZXCVBNM"_s);
        settle(window);
        const auto letterOf = [&](int row) {
            QVariant letter;
            QMetaObject::invokeMethod(window, "letterOf", Q_RETURN_ARG(QVariant, letter), Q_ARG(QVariant, row));
            return letter.toString();
        };
        auto* number = visualNamed(list, u"dialogResultNumber"_s);
        check(hints && number && number->isVisible() && number->x() < 30, u"dialog rows keep their number on the left"_s);
        // Position indicator, scroll-bar wake-up and shortcut HoverTip:
        // left 1–9 stay viewport-relative shortcuts while the bar shows where
        // the viewport sits in the list and the scroll bar wakes on scroll.
        auto* posLabel = visualNamed(window->contentItem(), u"dialogPositionLabel"_s);
        auto* scrollBar = visualNamed(window->contentItem(), u"dialogListScrollBar"_s);
        check(posLabel && posLabel->isVisible() && posLabel->property("text").toString() == u"1–5 / 18",
            u"dialog position label shows the visible range at the top"_s);
        check(scrollBar && scrollBar->isVisible() && !scrollBar->property("scrolling").toBool(),
            u"dialog scroll bar is visible on an overflowing list and calm at rest"_s);
        list->setProperty("contentY", 7.0 * bar.rowHeight());
        check(scrollBar && scrollBar->property("scrolling").toBool(),
            u"dialog scroll bar wakes up while scrolling"_s);
        settle(window, 1);
        QVariant firstNumberAfterScroll;
        QMetaObject::invokeMethod(window, "numberOf", Q_RETURN_ARG(QVariant, firstNumberAfterScroll), Q_ARG(QVariant, 7));
        check(firstNumberAfterScroll.toInt() == 1, u"dialog shortcut numbers stay viewport-relative when scrolled"_s);
        check(posLabel && posLabel->isVisible() && posLabel->property("text").toString() == u"8–12 / 18",
            u"dialog position label tracks the scrolled range"_s);
        check(saveGrab(window, output.filePath(u"dialog-scrolled-position.png"_s)), u"render the scrolled dialog list with position label"_s);
        pump(1000);
        check(scrollBar && !scrollBar->property("scrolling").toBool(),
            u"dialog scroll bar relaxes after scrolling stops"_s);
        // Shrinking the list while scrolled shifts ListView.originY; shortcut
        // numbering and the range label must stay anchored to originY.
        if (const SearchResult* firstItem = bar.results()->at(0)) {
            bar.setQuery(firstItem->name);
            timeout.restart();
            while (bar.results()->count() >= 5 && timeout.elapsed() < 2000) pump(10);
            settle(window, 2);
            QVariant num0;
            QMetaObject::invokeMethod(window, "numberOf", Q_RETURN_ARG(QVariant, num0), Q_ARG(QVariant, 0));
            check(window->property("firstShownRow").toInt() == 0 && num0.toInt() == 1,
                u"shrinking a scrolled dialog list keeps shortcut 1 on row 0 despite originY"_s);
            bar.setQuery(originalQuery);
            timeout.restart();
            while (bar.results()->count() != 18 && timeout.elapsed() < 2000) pump(10);
            settle(window, 2);
            QMetaObject::invokeMethod(window, "numberOf", Q_RETURN_ARG(QVariant, num0), Q_ARG(QVariant, 0));
            check(window->property("firstShownRow").toInt() == 0 && num0.toInt() == 1
                    && posLabel && posLabel->property("text").toString() == u"1–5 / 18",
                u"re-querying after a scrolled shrink keeps row 0 numbered 1 and resets range"_s);
        }
        // Non-overflowing list: neither scroll bar nor position range shows.
        list->setProperty("contentY", list->property("originY").toDouble() - 4.0);
        list->setHeight(20 * bar.rowHeight());
        settle(window);
        check(scrollBar && !scrollBar->isVisible(), u"dialog scroll bar hides when all rows fit"_s);
        check(posLabel && !posLabel->isVisible(), u"dialog position label hides when all rows fit"_s);
        list->setHeight(5 * bar.rowHeight());
        list->setProperty("contentY", list->property("originY").toDouble() - 4.0);
        settle(window);
        // Hovering a left shortcut number explains the shortcut (and any conflict).
        auto* topNumber = visualNamed(list, u"dialogResultNumber"_s);
        auto* rowTip = topNumber && topNumber->parentItem() ? topNumber->parentItem()->findChild<QObject*>(u"dialogRowTip"_s) : nullptr;
        if (topNumber && rowTip) {
            const QPointF at = topNumber->mapToScene(QPointF(topNumber->width() / 2, topNumber->height() / 2));
            QMouseEvent move(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &move);
            settle(window);
            check(rowTip->property("target").value<QObject*>() == topNumber
                    && rowTip->property("shortcut").toString() == u"Ctrl+1"
                    && !rowTip->property("text").toString().isEmpty(),
                u"hovering a dialog shortcut number explains the Ctrl+1 shortcut"_s);
            bar.setNumberKeysLeft(1u << 1);
            settle(window);
            check(rowTip->property("target").value<QObject*>() == topNumber
                    && rowTip->property("shortcut").toString().isEmpty()
                    && rowTip->property("text").toString().contains(u"Ctrl+1"_s),
                u"hovering a taken dialog shortcut number explains the conflict"_s);
            bar.setNumberKeysLeft(0);
            QMouseEvent away(QEvent::MouseMove, QPointF(window->width() - 4, 4), window->mapToGlobal(QPointF(window->width() - 4, 4)),
                Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &away);
            settle(window);
        } else {
            check(false, u"dialog shortcut HoverTip missing"_s);
        }
        if (hints) {
            hints->setProperty("jumping", true);
            settle(window);
            check(letterOf(0) == u"A" && letterOf(1) == u"S" && field->property("readOnly").toBool(),
                u"dialog letters on the rows shown, the box read-only meanwhile"_s);
            list->setProperty("currentIndex", 0);
            key(Qt::Key_D, Qt::ShiftModifier);
            check(list->property("currentIndex").toInt() == 2 && bar.query() == query && !hints->property("jumping").toBool()
                    && !field->property("readOnly").toBool(),
                u"dialog Shift+letter selects its row and leaves the letters"_s);
            hints->setProperty("jumping", true);
            key(Qt::Key_Escape);
            check(!hints->property("jumping").toBool() && bar.query() == query, u"dialog Esc only puts the numbers back"_s);
            hints->setProperty("jumping", true);
            key(Qt::Key_X);
            check(!hints->property("jumping").toBool() && bar.query() == query, u"dialog letter past the rows shown does nothing"_s);
            // With number keys off and numberHints = always, passive letters preview
            // calmly (editable box, no keycap) and pop into keycaps once armed.
            bar.setResultOptions(true, true, u"off"_s);
            bar.setNumberHints(u"always"_s);
            settle(window);
            auto* slot0 = visualNamed(list, u"dialogResultNumber"_s);
            auto* cap0 = slot0 ? visualNamed(slot0, u"hintKeyCap"_s) : nullptr;
            auto* hl = list->property("highlightItem").value<QQuickItem*>();
            check(!hl || !slot0 || !slot0->parentItem() || slot0->parentItem()->z() > hl->z(),
                u"dialog delegate stays above ListView highlightItem"_s);
            check(letterOf(0) == u"A" && letterOf(1) == u"S" && !field->property("readOnly").toBool()
                    && cap0 && !cap0->isVisible(),
                u"dialog passive letter preview shows calm letters without arming the box"_s);
            hints->setProperty("jumping", true);
            settle(window);
            check(letterOf(0) == u"A" && field->property("readOnly").toBool() && cap0 && cap0->isVisible(),
                u"arming dialog letter jump switches passive preview into accent keycaps"_s);
            hints->setProperty("jumping", false);
            bar.setResultOptions(true, true, u"ctrl"_s);
            settle(window);
        }
        bar.setLetterJump(false, u"auto"_s, u"ASDFGHJKLQWERTYUIOPZXCVBNM"_s);
        list->setProperty("currentIndex", 2);
        key(Qt::Key_Right);
        auto* menu = qobject_cast<QQuickWindow*>(window->property("contextMenu").value<QObject*>());
        check(menu && menuOpen() && menu->property("row").toInt() == 2, u"Right opens the selected dialog result's menu"_s);
        if (menu) {
            check(saveGrab(menu, output.filePath(u"search-menu-dialog.png"_s)), u"render the production dialog menu"_s);
            key(Qt::Key_Right, {}, true);
            key(Qt::Key_O, Qt::ControlModifier, true);
            check(menuOpen(), u"holding the shortcut keeps the dialog menu open"_s);
            key(Qt::Key_Left);
            check(!menuOpen() && field->hasActiveFocus() && bar.query() == query
                    && list->property("currentIndex").toInt() == 2 && field->property("cursorPosition").toInt() == query.size(),
                u"Left returns to the same dialog result and query"_s);
            field->setProperty("cursorPosition", 1);
            key(Qt::Key_Right);
            check(!menuOpen() && field->property("cursorPosition").toInt() == 2, u"Right within the dialog query edits its caret"_s);
            QMetaObject::invokeMethod(field, "select", Q_ARG(int, 0), Q_ARG(int, query.size()));
            key(Qt::Key_Right);
            check(!menuOpen() && field->property("selectedText").toString().isEmpty(), u"Right collapses a dialog text selection"_s);
            key(Qt::Key_Right, Qt::ShiftModifier);
            check(!menuOpen(), u"modified Right does not open a dialog menu"_s);
            field->setProperty("cursorPosition", 1);
            key(Qt::Key_O, Qt::ControlModifier);
            check(menuOpen(), u"Ctrl+O opens the dialog menu from within the query"_s);
            QInputMethodEvent composing(u"shi"_s, {});
            QCoreApplication::sendEvent(field, &composing);
            check(!menuOpen() && field->property("preeditText").toString() == u"shi", u"IME composition closes the dialog menu"_s);
            key(Qt::Key_Right);
            check(!menuOpen(), u"Right does not open a dialog menu while composing"_s);
            QInputMethodEvent composingForShortcut(u"shi"_s, {});
            QCoreApplication::sendEvent(field, &composingForShortcut);
            check(field->property("preeditText").toString() == u"shi", u"the dialog Ctrl+O fixture is composing"_s);
            key(Qt::Key_O, Qt::ControlModifier);
            check(!menuOpen(), u"Ctrl+O does not open a dialog menu while composing"_s);
            QInputMethodEvent ended;
            QCoreApplication::sendEvent(field, &ended);
            key(Qt::Key_O, Qt::ControlModifier);
            key(Qt::Key_Escape);
            check(!menuOpen() && bar.query() == query, u"Escape returns without clearing the dialog query"_s);
            list->setVisible(false);
            key(Qt::Key_O, Qt::ControlModifier);
            check(!menuOpen(), u"a hidden dialog list opens no result menu"_s);
        }
        // Favorite keyword tag matches the launcher's "收藏 · <keyword>", and
        // typing the keyword in DialogBar brings that favorite to the top;
        // a folder keyword followed by space searches strictly inside that folder (#867).
        if (const SearchResult* firstItem = bar.results()->at(0)) {
            Favorite fav;
            fav.kind = firstItem->isDir ? Favorite::Kind::Folder : Favorite::Kind::File;
            fav.path = firstItem->path;
            fav.name = firstItem->name;
            fav.keyword = u"zp"_s;
            favorites.add(fav);
            bar.setQuery(u"zp"_s);
            timeout.restart();
            while ((bar.tags().isEmpty() || !bar.tags().first().contains(u"zp"_s)) && timeout.elapsed() < 2000) pump(10);
            check(!bar.tags().isEmpty() && bar.tags().first() == DialogBar::tr("收藏 · %1").arg(u"zp"_s),
                u"dialog favorite rows display their keyword tag"_s);
        }
        {
            const QString devDir = QDir::toNativeSeparators(temporary.filePath(u"dev-dir"_s));
            const QString otherDir = QDir::toNativeSeparators(temporary.filePath(u"other-dir"_s));
            QDir().mkpath(devDir);
            QDir().mkpath(otherDir);
            QFile f1(QDir(devDir).filePath(u"alpha-inside.txt"_s));
            QFile f2(QDir(otherDir).filePath(u"alpha-outside.txt"_s));
            if (f1.open(QIODevice::WriteOnly)) f1.write("in");
            if (f2.open(QIODevice::WriteOnly)) f2.write("out");
            Favorite folderFav = favoriteForPath(devDir, true);
            folderFav.keyword = u"dv"_s;
            favorites.add(folderFav);
            bar.setQuery(u"dv alpha"_s);
            timeout.restart();
            while ((bar.results()->count() == 0 || !bar.results()->at(0)->name.contains(u"alpha-inside"_s))
                && timeout.elapsed() < 2000) pump(10);
            bool onlyInside = bar.results()->count() > 0;
            for (int i = 0; i < bar.results()->count(); ++i) {
                const SearchResult* r = bar.results()->at(i);
                onlyInside = onlyInside && r && !r->name.contains(u"alpha-outside"_s);
            }
            check(onlyInside && bar.results()->at(0)->name == u"alpha-inside.txt",
                u"#867: dialog folder keyword + space searches strictly inside the favorite folder"_s);
        }
    }
    {
        // GitHub #507: the way back from the folder alone (the bar's menu,
        // Ctrl+Shift+D) goes where the settings say, the whole PC unless
        // 当前文件夹优先 was chosen, and says so; going there keeps that choice.
        const auto toggleText = [&bar] {
            for (const QVariant& item : bar.menuItems(-1)) {
                const QVariantMap entry = item.toMap();
                if (entry.value(u"action"_s).toInt() == DialogBar::ToggleFolderOnly)
                    return entry.value(u"text"_s).toString();
            }
            return QString();
        };
        int scopes = 0;
        QList<bool> kept;
        const QMetaObject::Connection onScope = QObject::connect(&bar, &DialogBar::scopeChanged, &bar, [&scopes] { ++scopes; });
        const QMetaObject::Connection onKept
            = QObject::connect(&bar, &DialogBar::folderOnlyRequested, &bar, [&kept](bool on) { kept.append(on); });
        bar.setScope(true, false);
        check(!bar.folderFirst() && toggleText() == DialogBar::tr("搜索整个电脑"),
            u"#507: from the folder alone back to the whole PC, so labelled"_s);
        bar.setScope(true, true);
        check(bar.folderFirst() && scopes >= 1 && toggleText() == DialogBar::tr("也搜其他位置"),
            u"#507: with 当前文件夹优先 chosen, back to the folder first, so labelled"_s);
        bar.toggleFolderOnly();
        check(kept == QList<bool> {false} && bar.folderFirst(),
            u"#507: Ctrl+Shift+D back from the folder alone keeps 当前文件夹优先"_s);
        QObject::disconnect(onScope);
        QObject::disconnect(onKept);
        bar.setScope(false, false);
        check(!bar.folderFirst() && toggleText().isEmpty(),
            u"#507: the whole PC, no dialog folder: nothing to narrow to"_s);
    }
    {
        // DialogBar Favorites / Recent quick views, Alt+B / Alt+R shortcuts,
        // navigation history bubbling to row 0 of Recent, privacy gating, and
        // narrow-width layout check.
        wchar_t prevRecentEnv[32] {};
        const DWORD hadPrevRecentEnv = ::GetEnvironmentVariableW(L"WINSHUN_RECENT", prevRecentEnv, 32);
        ::SetEnvironmentVariableW(L"WINSHUN_RECENT", L"own");
        const auto restoreRecentEnv = qScopeGuard([&] {
            ::SetEnvironmentVariableW(L"WINSHUN_RECENT", hadPrevRecentEnv > 0 ? prevRecentEnv : nullptr);
        });

        QTemporaryDir quickDir;
        History quickHistory(quickDir.filePath(u"history.tsv"_s));
        Favorites quickFavorites(quickDir.filePath(u"favorites.json"_s));
        QStringList favPaths;
        for (int i = 1; i <= 7; ++i) {
            const QString folder = QDir::toNativeSeparators(quickDir.filePath(u"收藏目录_%1"_s.arg(i)));
            QDir().mkpath(folder);
            favPaths.append(folder);
            Favorite fav;
            fav.kind = Favorite::Kind::Folder;
            fav.path = folder;
            fav.name = u"收藏目录_%1"_s.arg(i);
            if (i == 1)
                fav.keyword = u"sc"_s;
            quickFavorites.add(fav);
        }
        QStringList recentPaths;
        const qint64 baseTime = QDateTime::currentMSecsSinceEpoch() - 60'000;
        for (int i = 1; i <= 12; ++i) {
            const QString folder = QDir::toNativeSeparators(quickDir.filePath(u"最近目录_%1"_s.arg(i)));
            QDir().mkpath(folder);
            recentPaths.append(folder);
            quickHistory.record(folder, baseTime + i * 1000); // 12 is newest
        }
        const QString jumpedFolder = QDir::toNativeSeparators(quickDir.filePath(u"刚跳转的项目目录"_s));
        QDir().mkpath(jumpedFolder);

        QString movedTo;
        DialogBar quickBar(&search, &quickHistory, &quickFavorites,
            [&](HWND, std::wstring path, filedialog::Destination) { movedTo = QString::fromStdWString(path); });
        QQmlComponent quickComp(engine, u"WinShun"_s, u"DialogBarWindow"_s);
        std::unique_ptr<QObject> quickObj(quickComp.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(&quickBar)}}));
        auto* quickWin = qobject_cast<QQuickWindow*>(quickObj.get());
        check(quickWin != nullptr, u"quick-view production DialogBarWindow builds"_s);
        if (quickWin) {
            quickBar.setWindow(quickWin);
            quickWin->resize(760, quickBar.barHeight() + 9 + 5 * quickBar.rowHeight());
            showOffScreen(quickWin);
            quickBar.refreshSuggestions();
            timeout.restart();
            while ((!quickBar.hasFavorites() || !quickBar.hasRecent()) && timeout.elapsed() < 2000)
                pump(10);
            settle(quickWin);

            auto* quickField = visualNamed(quickWin->contentItem(), u"dialogSearchField"_s);
            auto* quickList = visualNamed(quickWin->contentItem(), u"dialogResults"_s);
            auto* favBtn = visualNamed(quickWin->contentItem(), u"dialogFavoritesButton"_s);
            auto* recentBtn = visualNamed(quickWin->contentItem(), u"dialogRecentButton"_s);
            auto* moreBtn = visualNamed(quickWin->contentItem(), u"dialogMoreButton"_s);
            check(quickBar.hasFavorites() && quickBar.hasRecent() && favBtn && favBtn->isVisible()
                    && recentBtn && recentBtn->isVisible() && moreBtn && moreBtn->isVisible(),
                u"dialog quick-view Favorites and Recent buttons show when sources are populated"_s);
            if (favBtn && recentBtn && moreBtn && quickList && quickField) {
                const auto clickBtn = [&](QQuickItem* btn) {
                    const QPointF at = btn->mapToScene({btn->width() / 2, btn->height() / 2});
                    const QPointF global = quickWin->mapToGlobal(at);
                    QMouseEvent move(QEvent::MouseMove, at, global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                    QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QCoreApplication::sendEvent(quickWin, &move);
                    QCoreApplication::sendEvent(quickWin, &press);
                    QCoreApplication::sendEvent(quickWin, &release);
                    pump(20);
                };
                const auto moveAway = [&] {
                    const QPointF at(4, 4);
                    QMouseEvent away(QEvent::MouseMove, at, quickWin->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                    QCoreApplication::sendEvent(quickWin, &away);
                    pump(20);
                };
                const QPointF favPos = favBtn->mapToScene({0, 0});
                const QPointF recentPos = recentBtn->mapToScene({0, 0});
                const QPointF morePos = moreBtn->mapToScene({0, 0});
                check(favPos.x() + favBtn->width() <= recentPos.x() && recentPos.x() + recentBtn->width() <= morePos.x()
                        && std::abs(favPos.y() - morePos.y()) < 0.5 && std::abs(recentPos.y() - morePos.y()) < 0.5,
                    u"Favorites and Recent buttons sit cleanly aligned left of More"_s);

                quickList->setVisible(true);
                quickList->setHeight(5 * quickBar.rowHeight());

                // Click Favorites button -> isolates all 7 favorites; tip stays muted post-click.
                clickBtn(favBtn);
                settle(quickWin);
                auto* barTip = quickWin->findChild<QObject*>(u"dialogBarTip"_s);
                check(quickBar.quickView() == DialogBar::FavoritesView && quickBar.results()->count() == 7
                        && !quickBar.tags().isEmpty() && quickBar.tags().first() == DialogBar::tr("收藏 · %1").arg(u"sc"_s)
                        && (!barTip || !barTip->property("shown").toBool()),
                    u"clicking Favorites shows only favorites with their tags and keeps tooltip muted"_s);
                moveAway();
                settle(quickWin);
                check(saveGrab(quickWin, output.filePath(u"dialog-quickview-favorites.png"_s)),
                    u"render dialog bar in Favorites quick view"_s);

                // Click Recent button -> switches directly to all 12 recent folders (newest first).
                clickBtn(recentBtn);
                settle(quickWin);
                check(quickBar.quickView() == DialogBar::RecentView && quickBar.results()->count() == 12
                        && quickBar.results()->pathAt(0).compare(recentPaths.last(), Qt::CaseInsensitive) == 0,
                    u"clicking Recent shows all 12 recent folders newest first"_s);
                moveAway();
                settle(quickWin);
                check(saveGrab(quickWin, output.filePath(u"dialog-quickview-recent.png"_s)),
                    u"render dialog bar in Recent quick view"_s);

                // Click Recent button again -> toggles back to All view (7 favorites + 10 capped recent + any open explorer/clipboard).
                clickBtn(recentBtn);
                moveAway();
                settle(quickWin);
                check(quickBar.quickView() == DialogBar::AllView && quickBar.results()->count() >= 17,
                    u"clicking active Recent toggles back to mixed All suggestions"_s);
                check(saveGrab(quickWin, output.filePath(u"dialog-quickview-all.png"_s)),
                    u"render dialog bar in All view with quick-view buttons"_s);

                // Keyboard Alt+B / Alt+R toggle views cleanly.
                quickField->forceActiveFocus();
                const auto quickKey = [&](int code, Qt::KeyboardModifiers mods = {}) {
                    QKeyEvent ev(QEvent::KeyPress, code, mods);
                    QCoreApplication::sendEvent(quickWin, &ev);
                };
                quickKey(Qt::Key_B, Qt::AltModifier);
                settle(quickWin);
                check(quickBar.quickView() == DialogBar::FavoritesView, u"Alt+B activates Favorites view"_s);
                quickKey(Qt::Key_R, Qt::AltModifier);
                settle(quickWin);
                check(quickBar.quickView() == DialogBar::RecentView, u"Alt+R switches to Recent view"_s);
                quickKey(Qt::Key_R, Qt::AltModifier);
                settle(quickWin);
                check(quickBar.quickView() == DialogBar::AllView, u"Alt+R again returns to All view"_s);

                // Typing exits quick view immediately (no modal trap); clicking Favorites clears query.
                quickBar.toggleQuickView(DialogBar::RecentView);
                quickBar.setQuery(u"测试"_s);
                settle(quickWin);
                check(quickBar.quickView() == DialogBar::AllView && quickBar.query() == u"测试"_s,
                    u"typing exits quick view into normal search"_s);
                clickBtn(favBtn);
                settle(quickWin);
                check(quickBar.quickView() == DialogBar::FavoritesView && quickBar.query().isEmpty(),
                    u"clicking Favorites while typed clears query and opens Favorites"_s);

                // Navigating to a folder via DialogBar records History and immediately bubbles it to row 0 of Recent.
                QWindow dummyDialogWin;
                dummyDialogWin.create(); // never shown: follow() leaves quickWin offscreen
                quickBar.setDialog(reinterpret_cast<HWND>(dummyDialogWin.winId()));
                quickBar.setQuery(jumpedFolder + u"\\"_s);
                timeout.restart();
                while ((quickBar.results()->count() == 0
                           || quickBar.results()->pathAt(0).compare(jumpedFolder, Qt::CaseInsensitive) != 0)
                    && timeout.elapsed() < 2000)
                    pump(10);
                quickBar.choose(0);
                check(movedTo.compare(jumpedFolder, Qt::CaseInsensitive) == 0,
                    u"DialogBar choose invokes mover with target folder"_s);
                quickBar.setDialog(nullptr);
                showOffScreen(quickWin);
                quickBar.toggleQuickView(DialogBar::RecentView);
                settle(quickWin);
                check(quickBar.results()->count() > 0
                        && quickBar.results()->pathAt(0).compare(jumpedFolder, Qt::CaseInsensitive) == 0
                        && quickHistory.items().constFirst().compare(jumpedFolder, Qt::CaseInsensitive) == 0,
                    u"navigating via DialogBar records History and places the folder at row 0 of Recent"_s);

                // Narrow bar width (480 px): buttons stay inside and input keeps generous width.
                quickWin->resize(480, quickBar.barHeight() + 9 + 5 * quickBar.rowHeight());
                settle(quickWin);
                check(quickField->width() >= 140
                        && moreBtn->mapToScene({moreBtn->width(), 0}).x() <= quickWin->width(),
                    u"narrow 480 px dialog bar preserves input width and keeps buttons inside"_s);
                check(saveGrab(quickWin, output.filePath(u"dialog-quickview-narrow.png"_s)),
                    u"render narrow 480 px dialog bar with quick-view buttons"_s);

                // Privacy: disabling Recent hides its button and leaves RecentView.
                quickBar.setSuggestionSources({true, true, true, false});
                settle(quickWin);
                check(!quickBar.hasRecent() && !recentBtn->isVisible() && quickBar.quickView() == DialogBar::AllView,
                    u"disabling Recent source hides Recent button and exits Recent view"_s);
            }
        }
    }
    {
        // A click on a row does what Enter does, Ctrl+click what Ctrl+Enter
        // does: by an Open dialog a file's row opens the file, with Ctrl the
        // dialog only goes to it; a folder's row goes there. Real mouse events
        // into the production rows; where the dialog is taken is what the bar
        // hands its mover (DialogJump::go in the app).
        QTemporaryDir clickDir;
        const QString folder = QDir::toNativeSeparators(clickDir.filePath(u"点击打开"_s));
        const QString subfolder = folder + u"\\子文件夹"_s;
        const QString file = folder + u"\\报价单.txt"_s;
        QDir().mkpath(subfolder);
        if (QFile made(file); made.open(QIODevice::WriteOnly))
            made.write("1");
        History clickHistory(clickDir.filePath(u"history.tsv"_s));
        Favorites clickFavorites(clickDir.filePath(u"favorites.json"_s));
        struct Moved {
            QString path;
            filedialog::Destination destination;
        };
        QList<Moved> moved;
        DialogBar clickBar(&search, &clickHistory, &clickFavorites, [&](HWND, std::wstring path, filedialog::Destination destination) {
            moved.append({QString::fromStdWString(path), destination});
        });
        QQmlComponent clickComponent(engine, u"WinShun"_s, u"DialogBarWindow"_s);
        std::unique_ptr<QObject> clickObject(
            clickComponent.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(&clickBar)}}));
        auto* clickWindow = qobject_cast<QQuickWindow*>(clickObject.get());
        const OpenDialogStandIn dialog;
        check(clickWindow && dialog.window() && filedialog::kind(dialog.window()) == filedialog::Kind::Open,
            u"row clicks: production DialogBarWindow by a stand-in Open dialog"_s);
        if (clickWindow && dialog.window()) {
            clickBar.setWindow(clickWindow);
            clickWindow->resize(760, clickBar.barHeight() + 9 + 5 * clickBar.rowHeight());
            clickBar.setDialog(dialog.window());
            showOffScreen(clickWindow);
            check(clickBar.canOpen(), u"row clicks: the stand-in is a dialog that opens files"_s);
            auto* clickList = visualNamed(clickWindow->contentItem(), u"dialogResults"_s);
            if (clickList) { // as above: the list is the bar's own to show, with the keyboard
                clickList->setVisible(true);
                clickList->setHeight(5 * clickBar.rowHeight());
            }
            // The row of `path` among what the folder holds, clicked in its middle.
            const auto clickRow = [&](const QString& path, Qt::KeyboardModifiers modifiers) {
                moved.clear();
                clickBar.setQuery(folder + u'\\');
                int row = -1;
                timeout.restart();
                while (row < 0 && timeout.elapsed() < 3000) {
                    pump(10);
                    for (int at = 0; at < clickBar.results()->count(); ++at) {
                        if (QDir::toNativeSeparators(clickBar.results()->pathAt(at)).compare(path, Qt::CaseInsensitive) == 0)
                            row = at;
                    }
                }
                QQuickItem* item = nullptr;
                if (row >= 0 && clickList) {
                    settle(clickWindow);
                    QMetaObject::invokeMethod(clickList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, item), Q_ARG(int, row));
                }
                if (!item || !item->isVisible())
                    return false;
                const QPointF at = item->mapToScene({item->width() / 2, item->height() / 2});
                const QPointF global = clickWindow->mapToGlobal(at);
                QMouseEvent move(QEvent::MouseMove, at, global, Qt::NoButton, Qt::NoButton, modifiers);
                QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, modifiers);
                QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, modifiers);
                QCoreApplication::sendEvent(clickWindow, &move);
                QCoreApplication::sendEvent(clickWindow, &press);
                QCoreApplication::sendEvent(clickWindow, &release);
                pump(20);
                return true;
            };
            const auto went = [&](const QString& path, filedialog::Destination destination) {
                return moved.size() == 1 && moved.constFirst().path.compare(path, Qt::CaseInsensitive) == 0
                    && moved.constFirst().destination == destination;
            };
            check(clickRow(file, Qt::NoModifier) && went(file, filedialog::Destination::OpenFile),
                u"a click on a file's row opens the file, as Enter"_s);
            check(clickBar.query().isEmpty(), u"the click leaves the box as it was before typing"_s);
            check(clickRow(file, Qt::ControlModifier) && went(file, filedialog::Destination::FileName),
                u"Ctrl+click on a file's row only goes to it, as Ctrl+Enter"_s);
            check(clickRow(subfolder, Qt::NoModifier) && went(subfolder, filedialog::Destination::Folder),
                u"a click on a folder's row goes there"_s);
            clickBar.setDialog(nullptr);
        }
    }
    {
        // GitHub #836: file quick preview in the Open/Save dialog search bar:
        // Space on an empty box (even with Alt+P), previewHotkey (Alt+P or Space
        // after moving selection), middle-click, menu Preview, arrow follow,
        // Esc closing preview before clearing query, and header Open leaving the
        // dialog mover untouched.
        QTemporaryDir previewDir;
        const QString folder = QDir::toNativeSeparators(previewDir.filePath(u"预览核对"_s));
        const QString firstFile = folder + u"\\合同定稿.txt"_s;
        const QString secondFile = folder + u"\\付款凭证.txt"_s;
        QDir().mkpath(folder);
        if (QFile f(firstFile); f.open(QIODevice::WriteOnly))
            f.write("2026 年度合同正文内容\n第一条：交付清单核对\n");
        if (QFile f(secondFile); f.open(QIODevice::WriteOnly))
            f.write("付款凭证编号 2026-12-23\n金额核对无误\n");
        History prevHistory(previewDir.filePath(u"history.tsv"_s));
        Favorites prevFavorites(previewDir.filePath(u"favorites.json"_s));
        prevFavorites.add(favoriteForPath(firstFile, false));
        prevFavorites.add(favoriteForPath(secondFile, false));
        int movedCount = 0;
        DialogBar prevBar(&search, &prevHistory, &prevFavorites,
            [&](HWND, std::wstring, filedialog::Destination) { ++movedCount; });
        FilePreview dialogPreview(u"dialogpreview"_s, false);
        dialogPreview.setBuiltInOnly(true);
        dialogPreview.addImageProviders(engine);
        WindowFrame previewFrame(false);
        std::unique_ptr<QObject> previewObject;
        dialogPreview.setWindowFactory([&]() -> QQuickWindow* {
            QQmlComponent previewComp(engine, u"WinShun"_s, u"PreviewWindow"_s);
            previewObject.reset(previewComp.createWithInitialProperties({
                {u"preview"_s, QVariant::fromValue(&dialogPreview)},
                {u"frame"_s, QVariant::fromValue(&previewFrame)}}));
            auto* win = qobject_cast<QQuickWindow*>(previewObject.get());
            if (win) {
                win->create();
                previewFrame.setWindow(win);
                previewFrame.setResizable(true);
            }
            return win;
        });
        QStringList externalOpened;
        QObject::connect(&dialogPreview, &FilePreview::openRequested, &dialogPreview, [&](const QString& path) {
            dialogPreview.close();
            externalOpened.append(path);
        });
        prevBar.setPreview(&dialogPreview);
        prevBar.setSuggestionSources({false, false, true, false});
        QQmlComponent prevComp(engine, u"WinShun"_s, u"DialogBarWindow"_s);
        std::unique_ptr<QObject> prevObj(
            prevComp.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(&prevBar)}}));
        auto* prevWin = qobject_cast<QQuickWindow*>(prevObj.get());
        const OpenDialogStandIn dialog;
        check(prevWin && dialog.window(), u"dialog preview: production DialogBarWindow builds"_s);
        if (prevWin && dialog.window()) {
            prevBar.setWindow(prevWin);
            dialogPreview.setLauncherWindow(prevWin);
            prevWin->resize(760, prevBar.barHeight() + 9 + 5 * prevBar.rowHeight());
            prevBar.setDialog(dialog.window());
            showOffScreen(prevWin);
            prevBar.refreshSuggestions();
            timeout.restart();
            while (!prevBar.hasFavorites() && timeout.elapsed() < 2000)
                pump(10);
            prevBar.toggleQuickView(DialogBar::FavoritesView);
            timeout.restart();
            while (prevBar.results()->count() < 2 && timeout.elapsed() < 2000)
                pump(10);
            check(prevBar.results()->count() >= 2, u"dialog preview: empty-box suggestions list both favorite files"_s);
            auto* prevField = visualNamed(prevWin->contentItem(), u"dialogSearchField"_s);
            auto* prevList = visualNamed(prevWin->contentItem(), u"dialogResults"_s);
            if (prevList) {
                prevList->setVisible(true);
                prevList->setHeight(5 * prevBar.rowHeight());
                prevList->setProperty("currentIndex", 0);
            }
            if (prevField)
                prevField->forceActiveFocus();
            settle(prevWin);
            const auto sendBarKey = [&](int code, Qt::KeyboardModifiers mods = {}, const QString& text = {}) {
                QKeyEvent ev(QEvent::KeyPress, code, mods, text);
                QCoreApplication::sendEvent(prevWin, &ev);
                pump(20);
            };
            // 1. Empty box + default Alt+P: plain Space previews row 0, Space again closes, Shift+Space types.
            sendBarKey(Qt::Key_Space, Qt::NoModifier, u" "_s);
            check(dialogPreview.isOpen() && dialogPreview.isShowing(firstFile),
                u"dialog preview: Space on empty box opens preview even with Alt+P configured"_s);
            timeout.restart();
            while (dialogPreview.reading() && timeout.elapsed() < 2000)
                pump(10);
            if (QQuickWindow* pw = dialogPreview.window()) {
                settle(pw);
                check(saveGrab(pw, output.filePath(u"dialog-preview-window.png"_s)),
                    u"dialog preview: render preview window"_s);
            }
            sendBarKey(Qt::Key_Space, Qt::NoModifier, u" "_s);
            check(!dialogPreview.isOpen(), u"dialog preview: pressing Space again closes preview"_s);
            sendBarKey(Qt::Key_Space, Qt::ShiftModifier, u" "_s);
            check(!dialogPreview.isOpen() && prevBar.query() == u" "_s,
                u"dialog preview: Shift+Space on empty box still types a space"_s);
            // 2. Typed query + default Alt+P: Space types a space, Alt+P opens preview, Down follows, Esc closes preview first.
            prevBar.setQuery(folder + u'\\');
            timeout.restart();
            while (prevBar.results()->count() < 2 && timeout.elapsed() < 3000)
                pump(10);
            settle(prevWin);
            int firstRow = -1;
            int secondRow = -1;
            for (int r = 0; r < prevBar.results()->count(); ++r) {
                const QString p = QDir::toNativeSeparators(prevBar.results()->pathAt(r));
                if (p.compare(firstFile, Qt::CaseInsensitive) == 0) firstRow = r;
                if (p.compare(secondFile, Qt::CaseInsensitive) == 0) secondRow = r;
            }
            check(firstRow >= 0 && secondRow >= 0, u"dialog preview: browsed folder lists both test files"_s);
            if (prevList && firstRow >= 0)
                prevList->setProperty("currentIndex", firstRow);
            const QString typedBefore = prevBar.query();
            sendBarKey(Qt::Key_Space, Qt::NoModifier, u" "_s);
            check(!dialogPreview.isOpen() && prevBar.query() == typedBefore + u' ',
                u"dialog preview: Space while typing with Alt+P types a space instead of previewing"_s);
            prevBar.setQuery(folder + u'\\');
            timeout.restart();
            while (prevBar.results()->count() < 2 && timeout.elapsed() < 3000)
                pump(10);
            settle(prevWin);
            if (prevList && firstRow >= 0)
                prevList->setProperty("currentIndex", firstRow);
            sendBarKey(Qt::Key_P, Qt::AltModifier);
            check(dialogPreview.isOpen() && dialogPreview.isShowing(firstFile),
                u"dialog preview: Alt+P opens preview on typed results"_s);
            if (secondRow == firstRow + 1) {
                sendBarKey(Qt::Key_Down);
                check(dialogPreview.isOpen() && dialogPreview.isShowing(secondFile),
                    u"dialog preview: Down moves preview to the next row"_s);
            }
            sendBarKey(Qt::Key_Escape);
            check(!dialogPreview.isOpen() && prevBar.query() == folder + u'\\',
                u"dialog preview: first Esc closes preview without clearing query"_s);
            sendBarKey(Qt::Key_Escape);
            check(prevBar.query().isEmpty(), u"dialog preview: second Esc clears query"_s);
            // 3. Typed query + previewHotkey = Space: Space right after typing types a space; after Down, Space toggles preview.
            prevBar.setPreviewHotkey(u"Space"_s);
            prevBar.setQuery(folder + u'\\');
            timeout.restart();
            while (prevBar.results()->count() < 2 && timeout.elapsed() < 3000)
                pump(10);
            settle(prevWin);
            if (prevList && firstRow >= 0)
                prevList->setProperty("currentIndex", firstRow);
            sendBarKey(Qt::Key_Space, Qt::NoModifier, u" "_s);
            check(!dialogPreview.isOpen(),
                u"dialog preview: with Space hotkey, Space right after typing still types a space"_s);
            prevBar.setQuery(folder + u'\\');
            timeout.restart();
            while (prevBar.results()->count() < 2 && timeout.elapsed() < 3000)
                pump(10);
            settle(prevWin);
            if (prevList && firstRow >= 0)
                prevList->setProperty("currentIndex", firstRow);
            sendBarKey(Qt::Key_Down);
            sendBarKey(Qt::Key_Space, Qt::NoModifier, u" "_s);
            check(dialogPreview.isOpen(),
                u"dialog preview: with Space hotkey, Space previews after moving selection"_s);
            sendBarKey(Qt::Key_Space, Qt::NoModifier, u" "_s);
            check(!dialogPreview.isOpen(), u"dialog preview: second Space closes preview"_s);
            prevBar.setPreviewHotkey(u"Alt+P"_s);
            // 4. Context menu includes Preview with shortcut and opens preview; header Open does not invoke mover.
            const QVariantList rowMenu = prevBar.menuItems(firstRow >= 0 ? firstRow : 0);
            bool hasPreviewEntry = false;
            for (const QVariant& entry : rowMenu) {
                const QVariantMap m = entry.toMap();
                if (m.value(u"action"_s).toInt() == DialogBar::Preview && m.value(u"shortcut"_s).toString() == u"Alt+P"_s)
                    hasPreviewEntry = true;
            }
            check(hasPreviewEntry, u"dialog preview: row context menu includes Preview with configured shortcut"_s);
            QMetaObject::invokeMethod(prevWin, "openMenu", Q_ARG(QVariant, firstRow >= 0 ? firstRow : 0), Q_ARG(QVariant, QVariant()));
            pump(40);
            if (auto* menuWin = qobject_cast<QQuickWindow*>(prevWin->property("contextMenu").value<QObject*>())) {
                settle(menuWin);
                check(saveGrab(menuWin, output.filePath(u"dialog-preview-menu.png"_s)),
                    u"dialog preview: render row context menu with Preview entry"_s);
            }
            QMetaObject::invokeMethod(prevWin, "closeMenu");
            pump(20);
            prevBar.trigger(firstRow >= 0 ? firstRow : 0, DialogBar::Preview);
            pump(20);
            check(dialogPreview.isOpen() && dialogPreview.isShowing(firstFile),
                u"dialog preview: menu Preview action opens preview"_s);
            movedCount = 0;
            dialogPreview.openFile();
            pump(20);
            check(!dialogPreview.isOpen() && externalOpened.size() == 1
                    && externalOpened.constFirst().compare(firstFile, Qt::CaseInsensitive) == 0 && movedCount == 0,
                u"dialog preview: header Open opens in default app without submitting to dialog"_s);
            // 5. Middle-click toggles preview; choose() closes open preview.
            QQuickItem* rowItem = nullptr;
            if (prevList && firstRow >= 0) {
                settle(prevWin);
                QMetaObject::invokeMethod(prevList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, rowItem), Q_ARG(int, firstRow));
            }
            if (rowItem && rowItem->isVisible()) {
                const QPointF at = rowItem->mapToScene({rowItem->width() / 2, rowItem->height() / 2});
                const QPointF global = prevWin->mapToGlobal(at);
                QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::MiddleButton, Qt::MiddleButton, Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::MiddleButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(prevWin, &press);
                QCoreApplication::sendEvent(prevWin, &release);
                pump(20);
                check(dialogPreview.isOpen() && dialogPreview.isShowing(firstFile),
                    u"dialog preview: middle-clicking a row opens preview"_s);
                prevBar.choose(firstRow, true);
                pump(20);
                check(!dialogPreview.isOpen() && movedCount == 1,
                    u"dialog preview: choosing a row closes the open preview"_s);
            } else {
                check(false, u"dialog preview: row item visible for middle-click check"_s);
            }
            dialogPreview.close();
            prevBar.setDialog(nullptr);
        }
    }
    QFile report(output.filePath(u"dialog-navigation.json"_s));
    check(report.open(QIODevice::WriteOnly), u"write the dialog regression report"_s);
    if (report.isOpen()) {
        report.write(QJsonDocument(QJsonObject {{u"passed"_s, passed}, {u"checks"_s, checks}}).toJson());
        report.close();
    }
    say(u"dialog search navigation: %1 checks, production DialogBarWindow/DialogBar, local Qt input, %2"_s
        .arg(checks.size()).arg(passed ? u"passed" : u"FAILED"));
    if (!passed)
        throw std::runtime_error("Production dialog search navigation regression failed; see dialog-navigation.json");
}

// GitHub #844: reopening a hidden PreviewWindow for another file (e.g. desktop
// space preview -> Arke previewFile) must stay cloaked until a fresh frame is
// rendered so DWM never flashes the previous file's swapchain frame at the new
// window's geometry.
bool checkPreviewReveal(QQmlEngine* engine, const QDir& output)
{
    bool passed = true;
    QJsonArray checks;
    const auto check = [&](bool ok, const QString& name) {
        checks.append(QJsonObject {{u"name"_s, name}, {u"passed"_s, ok}});
        if (!ok) {
            passed = false;
            qWarning().noquote() << u"preview reveal regression: "_s + name;
        }
    };
    const auto isCloaked = [](QWindow* w) {
        DWORD value = 0;
        if (!w || !w->handle())
            return false;
        return SUCCEEDED(::DwmGetWindowAttribute(
                   reinterpret_cast<HWND>(w->winId()), DWMWA_CLOAKED, &value, sizeof value))
            && value != 0;
    };
    QTemporaryDir temp;
    const QString folder = QDir::toNativeSeparators(temp.filePath(u"文档目录"_s));
    QDir().mkpath(folder);
    const QString fileA = folder + u"\\合同定稿.txt"_s;
    const QString fileB = folder + u"\\付款凭证.txt"_s;
    if (QFile f(fileA); f.open(QIODevice::WriteOnly))
        f.write("2026 年度合同正文内容\n第一条：交付清单核对\n");
    if (QFile f(fileB); f.open(QIODevice::WriteOnly))
        f.write("付款凭证编号 2026-12-23\n金额核对无误\n审批人：张明\n");

    // Folder preview samples only the first few direct, visible pictures.
    for (int i = 0; i < 8; ++i) {
        QImage sample(i % 2 ? 96 : 144, i % 2 ? 144 : 96, QImage::Format_RGB32);
        sample.fill(QColor::fromHsv(15 + i * 36, 140, 192));
        check(sample.save(folder + u"\\色样 %1.png"_s.arg(i + 1)), u"write sample picture"_s);
    }
    QuickLook quickLook(temp.filePath(u"quicklook-state.ini"_s));
    FilePreview* look = quickLook.preview();
    look->setBuiltInOnly(true);
    look->addImageProviders(engine);
    WindowFrame lookFrame(false);
    std::unique_ptr<QObject> lookObj;
    look->setWindowFactory([&]() -> QQuickWindow* {
        QQmlComponent comp(engine, u"WinShun"_s, u"PreviewWindow"_s);
        lookObj.reset(comp.createWithInitialProperties({
            {u"preview"_s, QVariant::fromValue(look)},
            {u"frame"_s, QVariant::fromValue(&lookFrame)},
            {u"quickLook"_s, QVariant::fromValue(&quickLook)}}));
        auto* win = qobject_cast<QQuickWindow*>(lookObj.get());
        if (win) {
            win->create();
            lookFrame.setWindow(win);
            lookFrame.setNoActivate(true);
            lookFrame.setResizable(true);
        }
        return win;
    });

    QElapsedTimer timeout;
    const qint64 cachedBefore = ThumbnailProvider::cachedBytes();
    qint64 addedBytes = 0;
    // 1. Preview file A (folder), wait until drawn & revealed, then close.
    look->show({.path = folder, .name = u"文档目录"_s, .isDir = true});
    timeout.restart();
    while ((look->reading() || !look->window() || !look->window()->isVisible() || isCloaked(look->window()))
        && timeout.elapsed() < 2000)
        pump(10);
    QQuickWindow* lookWin = look->window();
    check(lookWin && lookWin->isVisible() && !isCloaked(lookWin), u"#844: initial preview opens and uncloaks"_s);
    qint64 arkeRevealMs = -1;
    qint64 sameFileRevealMs = -1;
    if (lookWin) {
        settle(lookWin);
        const auto shownSamples = [](QQuickItem* root) {
            const auto* row = shownNamed(root, u"folderPictures"_s);
            if (!row)
                return 0;
            int visible = 0;
            for (auto* child : row->childItems()) {
                if (child->isVisible() && child->width() > 0)
                    ++visible;
            }
            return visible;
        };
        timeout.restart();
        while (shownSamples(lookWin->contentItem()) < 6 && timeout.elapsed() < 4000)
            pump(20);
        addedBytes = ThumbnailProvider::cachedBytes() - cachedBefore;
        check(shownSamples(lookWin->contentItem()) == 6 && look->folderThumbnails().size() == 6,
            u"folder shows six loaded thumbnails for eight pictures"_s);
        check(saveGrab(lookWin, output.filePath(u"folder-pictures.png"_s)), u"save folder preview"_s);
        lookWin->resize(360, 280);
        pump(150);
        check(shownSamples(lookWin->contentItem()) == 6 && shownNamed(lookWin->contentItem(), u"previewArchiveRows"_s),
            u"narrow preview keeps the pictures and folder tree"_s);
        check(saveGrab(lookWin, output.filePath(u"folder-narrow.png"_s)), u"save narrow folder preview"_s);
        quickLook.close();
        pump(20);
        check(!lookWin->isVisible() && !isCloaked(lookWin), u"#844: closed preview is hidden and not left cloaked"_s);
        const auto closed = quickLook.diagnosticStatus().value(u"last_closed"_s).toObject();
        const auto closedRect = closed.value(u"rect"_s).toArray();
        check(closed.value(u"visible"_s).toBool() && closed.value(u"on_monitor"_s).toBool()
                && closed.value(u"topmost"_s).toBool() && !closed.value(u"cloaked"_s).toBool(true)
                && closed.value(u"cloaked_bits"_s).toInt(-1) == 0 && !closed.value(u"preview_cloaked"_s).toBool(true)
                && !closed.value(u"reveal_pending"_s).toBool(true) && closed.value(u"reason"_s).toString() == u"asked"_s
                && closedRect.size() == 4 && closedRect.at(2).toInt() > 0 && closedRect.at(3).toInt() > 0,
            u"diagnostics retain the preview's display state, topmost, rect and reason from before it was hidden"_s);

        // #875: opening settings changes the foreground, and the second
        // report falls inside the journal's throttle for the same reason.
        for (int mask : {1, 8})
            quickLook.recordIgnored(u"modifiers"_s, {{u"surface"_s, u"opus"_s}, {u"modifiers"_s, mask}});
        const auto ignored = quickLook.diagnosticStatus().value(u"last_ignored"_s).toObject();
        check(ignored.value(u"surface"_s).toString() == u"opus" && ignored.value(u"why"_s).toString() == u"modifiers"
                && ignored.value(u"modifiers"_s).toInt() == 8 && ignored.value(u"ms_ago"_s).toInteger(-1) >= 0,
            u"diagnostics keep the latest ignored preview even when the journal throttles it"_s);

        // The search panel embeds the same body, without PreviewWindow.
        {
            ContentPane pane(nullptr);
            pane.filePreview()->addImageProviders(engine);
            QQuickWindow host;
            host.resize(320, 360);
            QQmlComponent component(engine, u"WinShun"_s, u"ContentPreviewView"_s);
            std::unique_ptr<QObject> view(component.createWithInitialProperties({{u"pane"_s, QVariant::fromValue(&pane)}}));
            auto* item = qobject_cast<QQuickItem*>(view.get());
            check(item != nullptr, u"create search panel preview"_s);
            if (item) {
                item->setParentItem(host.contentItem());
                item->setSize(host.size());
                showOffScreen(&host);
                pane.setResultPreview(true, FilePreview::Item {.path = folder, .name = u"文档目录"_s, .isDir = true});
                timeout.restart();
                while (shownSamples(item) < 6 && timeout.elapsed() < 4000)
                    pump(20);
                check(shownSamples(item) == 6, u"folder thumbnails in search panel"_s);
            }
        }

        // 2. Reopen via Arke previewFile on file B (different size & kind): must start cloaked and reveal on frameSwapped.
        WNDCLASSW arkeClass {};
        arkeClass.hInstance = ::GetModuleHandleW(nullptr);
        arkeClass.lpfnWndProc = ::DefWindowProcW;
        arkeClass.lpszClassName = L"ArkeWindow";
        const ATOM arkeAtom = ::RegisterClassW(&arkeClass);
        // Visible on this test's isolated desktop so QuickLook::watch() does not dismiss it as gone().
        HWND arkeOwner = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"ArkeWindow", L"", WS_POPUP,
            0, 0, 16, 16, nullptr, nullptr, arkeClass.hInstance, nullptr);
        if (arkeOwner)
            ::ShowWindow(arkeOwner, SW_SHOWNOACTIVATE);
        bool sawShow = false;
        bool cloakedOnShow = false;
        QElapsedTimer revealClock;
        const auto watchShow = QObject::connect(lookWin, &QWindow::visibleChanged, lookWin, [&](bool visible) {
            if (visible && !sawShow) {
                sawShow = true;
                revealClock.start();
                cloakedOnShow = isCloaked(lookWin);
            }
        });
        quickLook.previewFile(arkeOwner, fileB);
        timeout.restart();
        while ((!sawShow || look->reading() || !lookWin->isVisible() || isCloaked(lookWin))
            && timeout.elapsed() < 2000)
            pump(5);
        QObject::disconnect(watchShow);
        if (sawShow && !isCloaked(lookWin))
            arkeRevealMs = revealClock.elapsed();
        check(shownSamples(lookWin->contentItem()) == 0 && look->folderThumbnails().isEmpty(),
            u"switching to text releases folder thumbnails"_s);
        check(sawShow && cloakedOnShow, u"#844: reopening preview for Arke stays cloaked until fresh frame renders"_s);
        check(lookWin->isVisible() && !isCloaked(lookWin), u"#844: reopened preview reveals once fresh frame swaps"_s);
        check(arkeRevealMs >= 0 && arkeRevealMs < 250, u"#844: Arke reopen uncloaks via frameSwapped before 300 ms fallback"_s);
        check(saveGrab(lookWin, output.filePath(u"arke-reopened.png"_s)), u"#844: reopened preview renders cleanly"_s);

        // 3. Reopening the exact same file (same geometry) still uncloaks via frameSwapped, not fallback timeout.
        quickLook.close();
        pump(20);
        sawShow = false;
        cloakedOnShow = false;
        const auto watchSame = QObject::connect(lookWin, &QWindow::visibleChanged, lookWin, [&](bool visible) {
            if (visible && !sawShow) {
                sawShow = true;
                revealClock.start();
                cloakedOnShow = isCloaked(lookWin);
            }
        });
        quickLook.previewFile(arkeOwner, fileB);
        timeout.restart();
        while ((!sawShow || look->reading() || !lookWin->isVisible() || isCloaked(lookWin))
            && timeout.elapsed() < 2000)
            pump(5);
        QObject::disconnect(watchSame);
        if (sawShow && !isCloaked(lookWin))
            sameFileRevealMs = revealClock.elapsed();
        check(sawShow && cloakedOnShow && lookWin->isVisible() && !isCloaked(lookWin),
            u"#844: reopening same file stays cloaked and reveals on fresh frame"_s);
        check(sameFileRevealMs >= 0 && sameFileRevealMs < 250,
            u"#844: same-file reopen uncloaks via frameSwapped before 300 ms fallback"_s);

        // 4. Closing immediately on show (before frame swaps) leaves window hidden and uncloaked.
        quickLook.close();
        pump(20);
        bool closedOnShow = false;
        const auto watchClose = QObject::connect(lookWin, &QWindow::visibleChanged, lookWin, [&](bool visible) {
            if (visible && !closedOnShow) {
                closedOnShow = true;
                quickLook.close();
            }
        });
        look->show({.path = fileA, .name = u"合同定稿.txt"_s});
        timeout.restart();
        while (!closedOnShow && timeout.elapsed() < 2000)
            pump(10);
        QObject::disconnect(watchClose);
        pump(20);
        check(closedOnShow && !lookWin->isVisible() && !isCloaked(lookWin),
            u"#844: closing before first frame hides cleanly without leaving cloak"_s);

        // 5. Without frameSwapped, window starts cloaked and fallback timeout still uncloaks it.
        {
            const QSignalBlocker noFrame(lookWin);
            look->show({.path = fileA, .name = u"合同定稿.txt"_s});
            timeout.restart();
            while ((look->reading() || !lookWin->isVisible()) && timeout.elapsed() < 2000)
                pump(10);
            check(lookWin->isVisible() && isCloaked(lookWin),
                u"#844: without frameSwapped, window starts cloaked"_s);
            timeout.restart();
            while (isCloaked(lookWin) && timeout.elapsed() < 1500)
                pump(20);
            check(lookWin->isVisible() && !isCloaked(lookWin),
                u"#844: fallback timeout uncloaks window even without frameSwapped"_s);
        }
        quickLook.close();
        if (arkeOwner)
            ::DestroyWindow(arkeOwner);
        if (arkeAtom)
            ::UnregisterClassW(L"ArkeWindow", arkeClass.hInstance);
    }

    // A result preview takes no focus. Moving or stretching it across the
    // search box must still put it in front (官网 ade02b77).
    {
        QWindow launcher;
        launcher.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        const QPoint origin = launcher.screen()->availableGeometry().topLeft() + QPoint(12, 12);
        launcher.setGeometry(QRect(origin, QSize(260, 180)));
        launcher.show();
        pump(20);
        FilePreview preview;
        WindowFrame frame(false);
        std::unique_ptr<QObject> root;
        preview.setLauncherWindow(&launcher);
        preview.setBuiltInOnly(true);
        preview.setUserSize({360, 280});
        preview.setWindowFactory([&]() {
            QQmlComponent component(engine, u"WinShun"_s, u"PreviewWindow"_s);
            root.reset(component.createWithInitialProperties({
                {u"preview"_s, QVariant::fromValue(&preview)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
            auto* win = qobject_cast<QQuickWindow*>(root.get());
            if (win) {
                win->create();
                frame.setWindow(win);
                frame.setNoActivate(true);
                frame.setResizable(true);
            }
            return win;
        });
        preview.show({.path = fileA, .name = u"合同定稿.txt"_s});
        timeout.restart();
        while ((preview.reading() || !preview.window() || isCloaked(preview.window())) && timeout.elapsed() < 2500)
            pump(10);
        auto* win = preview.window();
        check(win && win->isVisible(), u"result preview opens"_s);
        if (win) {
            const auto above = [&] {
                for (HWND w = ::GetWindow(reinterpret_cast<HWND>(launcher.winId()), GW_HWNDPREV); w; w = ::GetWindow(w, GW_HWNDPREV))
                    if (w == reinterpret_cast<HWND>(win->winId()))
                        return true;
                return false;
            };
            win->setPosition(origin + QPoint(280, 0));
            pump(30);
            check(!above(), u"beside the search box"_s);
            win->setPosition(origin + QPoint(120, 0));
            pump(30);
            check(above(), u"dragged over the search box"_s);
            auto* summary = visualNamed(win->contentItem(), u"previewSummary"_s);
            check(summary && summary->property("text").toString().contains(u"UTF-8"_s)
                    && !summary->property("truncated").toBool(), u"narrow preview shows the encoding in full"_s);
            check(saveGrab(win, output.filePath(u"result-overlap.png"_s)), u"narrow result preview"_s);
            win->setPosition(origin + QPoint(280, 0));
            pump(30);
            check(!above(), u"back beside the search box"_s);
            launcher.setPosition(origin + QPoint(380, 0));
            pump(60);
            win->setGeometry(QRect(origin, QSize(360, 280)));
            pump(30);
            check(!above(), u"before resizing beside the search box"_s);
            win->resize(420, 280);
            pump(30);
            check(above(), u"resized over the search box"_s);
            preview.close();
        }
    }

    QFile report(output.filePath(u"preview-reveal.json"_s));
    if (report.open(QIODevice::WriteOnly)) {
        report.write(QJsonDocument(QJsonObject {
            {u"passed"_s, passed},
            {u"folder_cache_bytes"_s, addedBytes},
            {u"arke_reveal_ms"_s, arkeRevealMs},
            {u"same_file_reveal_ms"_s, sameFileRevealMs},
            {u"checks"_s, checks},
        }).toJson());
        report.close();
    }
    say(u"preview reveal (#844): %1 checks, arke=%2 ms, same=%3 ms, %4"_s
        .arg(checks.size()).arg(arkeRevealMs).arg(sameFileRevealMs).arg(passed ? u"passed" : u"FAILED"));
    return passed;
}

bool checkShortcutPanels(QQmlEngine* engine, const QDir& output)
{
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    for (int i = 0; i < 12; ++i)
        store.add(ClipCapture {.kind = ClipKind::Text, .text = u"Clipboard entry number %1 with some text to read"_s.arg(i)},
            QDateTime::currentMSecsSinceEpoch() + i);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    Placement clipPlacement(temporary.filePath(u"clipboard.ini"_s), u"Clipboard"_s);
    WindowFrame frame(false);
    WindowFrame clipFrame(false);
    int launcherAsked = 0, clipboardAsked = 0, guideAsked = 0; // the last row's requests for the settings
    QObject::connect(&launcher, &Launcher::shortcutSettingsRequested, [&] { ++launcherAsked; });
    QObject::connect(&launcher, &Launcher::guideRequested, [&] { ++guideAsked; });
    QObject::connect(&clipboard, &Clipboard::shortcutSettingsRequested, [&] { ++clipboardAsked; });
    QJsonArray checks;
    bool passed = true;
    const auto check = [&](bool okay, const QString& name) {
        checks.append(QJsonObject {{u"name"_s, name}, {u"passed"_s, okay}});
        passed = okay && passed;
        if (!okay) qWarning("shortcut panel regression: %s", qUtf8Printable(name));
    };
    const auto click = [](QQuickWindow* window, QQuickItem* item) {
        const QPointF at = item->mapToScene({item->width() / 2, item->height() / 2});
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
        QCoreApplication::sendEvent(window, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
        QCoreApplication::sendEvent(window, &release);
        pump(120);
    };
    const auto tipWindow = [] {
        for (QWindow* window : QGuiApplication::allWindows()) {
            if (window->objectName() == u"shortcutTip" && window->isVisible())
                return qobject_cast<QQuickWindow*>(window);
        }
        return static_cast<QQuickWindow*>(nullptr);
    };
    // The panel of one window: opens on a click and not on hovering, shows
    // its keys in groups, closes on a click elsewhere and on the button,
    // and its last row asks for the settings.
    const auto panel = [&](QQuickWindow* window, int& asked, const QString& name,
                           const QStringList& expected, const QStringList& absent, QQuickItem* elsewhere) {
        QQuickItem* button = shownNamed(window->contentItem(), u"shortcutsButton"_s);
        check(button && button->isVisible(), name + u": the info button shows"_s);
        if (!button) return;
        const QPointF at = button->mapToScene({button->width() / 2, button->height() / 2});
        QMouseEvent hover(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, {}, {});
        QCoreApplication::sendEvent(window, &hover);
        pump(500);
        check(!tipWindow(), name + u": hovering opens nothing"_s);
        click(window, button);
        QQuickWindow* tip = tipWindow();
        check(tip && button->property("open").toBool(), name + u": a click opens the panel"_s);
        if (!tip) return;
        const QVariantList rows = tip->property("rows").toList();
        QStringList keys, groups;
        for (const QVariant& row : rows) {
            keys << row.toMap().value(u"keys"_s).toString();
            const QString group = row.toMap().value(u"group"_s).toString();
            if (!groups.contains(group)) groups << group;
        }
        check(groups.size() >= 2 && rows.size() < 20, name + u": compact and grouped (%1 keys in %2 groups)"_s.arg(rows.size()).arg(groups.size()));
        for (const QString& key : expected)
            check(keys.contains(key), name + u": lists " + key);
        for (const QString& key : absent)
            check(!keys.contains(key), name + u": leaves out " + key);
        check(visualNamed(tip->contentItem(), u"shortcutLink"_s) != nullptr, name + u": the last row leads to all shortcuts"_s);
        { // the search syntax (GitHub #516) and 功能一览 link: the launcher's alone, no overlap
            const QQuickItem* allLink = visualNamed(tip->contentItem(), u"shortcutLink"_s);
            const QQuickItem* guideLink = visualNamed(tip->contentItem(), u"shortcutGuideLink"_s);
            const QQuickItem* syntax = visualNamed(tip->contentItem(), u"shortcutSyntaxLink"_s);
            check((syntax && syntax->isVisible()) == (name == u"launcher"), name + u": the search syntax only on the launcher's card"_s);
            check((guideLink && guideLink->isVisible()) == (name == u"launcher"), name + u": the guide link only on the launcher's card"_s);
            if (name == u"launcher" && allLink && guideLink && syntax) {
                const qreal allRight = allLink->mapToScene({allLink->width(), 0}).x();
                const qreal guideLeft = guideLink->mapToScene({0, 0}).x();
                const qreal guideRight = guideLink->mapToScene({guideLink->width(), 0}).x();
                const qreal syntaxLeft = syntax->mapToScene({0, 0}).x();
                check(guideLeft >= allRight + 8 && syntaxLeft >= guideRight + 8,
                    name + u": footer links have clean spacing (%1 / %2..%3 / %4)"_s.arg(allRight).arg(guideLeft).arg(guideRight).arg(syntaxLeft));
            }
        }
        { // what a key does in a menu's words at this 界面大小, as the capture's and the pin's key cards
            const QObject* theme = engine->singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
            const QQuickItem* words = visualNamed(tip->contentItem(), u"shortcutText"_s);
            const int size = words ? words->property("font").value<QFont>().pixelSize() : 0;
            check(theme && size == theme->property("menuTextSize").toInt(),
                name + u": the keys' words at the menus' size (%1 px)"_s.arg(size));
        }
        settle(tip, 2);
        saveGrab(tip, output.filePath(u"shortcut-panel-%1.png"_s.arg(name)));
        click(window, elsewhere);
        check(!tipWindow() && !button->property("open").toBool(), name + u": a click elsewhere closes it"_s);
        click(window, button);
        check(tipWindow() != nullptr, name + u": opens again"_s);
        click(window, button);
        check(!tipWindow(), name + u": the button closes it"_s);
        click(window, button);
        tip = tipWindow();
        QQuickItem* link = tip ? visualNamed(tip->contentItem(), u"shortcutLink"_s) : nullptr;
        if (link) click(tip, link);
        check(asked == 1 && !tipWindow(), name + u": the last row asks for the settings and closes the panel"_s);
        if (name == u"launcher") {
            click(window, button);
            tip = tipWindow();
            QQuickItem* guide = tip ? visualNamed(tip->contentItem(), u"shortcutGuideLink"_s) : nullptr;
            if (guide) click(tip, guide);
            check(guideAsked == 1 && !tipWindow(), name + u": the guide link asks for 功能一览 and closes the panel"_s);
        }
    };

    {
        QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
            {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        if (!window) {
            qWarning().noquote() << "shortcut panel:" << component.errorString();
            return false;
        }
        window->create();
        launcher.setWindow(window);
        frame.setWindow(window);
        placement.setWindow(window);
        placement.rememberWidth(760, 640);
        showOffScreen(window);
        launcher.setQuery(u"panel"_s);
        launcher.results()->assign({SearchResult{.name = u"Example.txt"_s, .path = u"T:\\Example.txt"_s}}, {});
        placement.placeOn(window->screen());
        settle(window);
        QQuickItem* field = visualNamed(window->contentItem(), u"searchField"_s);
        saveGrab(window, output.filePath(u"launcher.png"_s));
        check(field != nullptr, u"launcher: the search field shows"_s);
        { // the footer's 更多 sort menu: Esc closes just it, and it is shut when the launcher hides
            QQuickItem* footer = visualNamed(window->contentItem(), u"launcherFooter"_s);
            QQuickItem* order = visualNamed(window->contentItem(), u"footerOrder"_s);
            check(footer && order, u"sort menu: the footer and its chips exist"_s);
            if (footer && order && field) {
                const auto isOpen = [&] { return footer->property("sortMenuOpen").toBool(); };
                const auto escape = [&] {
                    QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                    QCoreApplication::sendEvent(window, &press);
                    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
                    QCoreApplication::sendEvent(window, &release);
                    pump(120);
                };
                field->forceActiveFocus();
                const QPointF at = order->mapToScene({order->width() - 18, order->height() / 2});
                QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
                QCoreApplication::sendEvent(window, &press);
                QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
                QCoreApplication::sendEvent(window, &release);
                pump(150);
                check(isOpen(), u"sort menu: a click on 更多 opens it"_s);
                say(u"sort menu: open %1, field focus %2, window focus item %3"_s.arg(isOpen())
                        .arg(field->hasActiveFocus()).arg(window->activeFocusItem() ? window->activeFocusItem()->objectName() : u"none"_s));
                settle(window);
                saveGrab(window, output.filePath(u"launcher-sortmenu-open.png"_s));
                escape();
                check(!isOpen(), u"sort menu: Esc closes it"_s);
                check(window->isVisible(), u"sort menu: Esc left the launcher showing"_s);
                footer->setProperty("sortMenuOpen", true);
                pump(60);
                window->hide();
                pump(100);
                check(!isOpen(), u"sort menu: hiding the launcher closes it"_s);
                showOffScreen(window);
                pump(100);
                check(!isOpen(), u"sort menu: still shut when the launcher shows again"_s);
                settle(window);
            }
        }
        if (field)
            panel(window, launcherAsked, u"launcher"_s,
                  {u"Shift+Tab"_s, u"Ctrl+Tab"_s, u"Ctrl+S"_s, u"Ctrl+T"_s}, {u"Ctrl+C"_s, u"Ctrl+Shift+Enter"_s, u"Ctrl+J / N · Ctrl+K / P"_s}, field);
        // GitHub #516: the search syntax, a link away on the launcher's card; an
        // example picked is added to what is typed, a path to go into is the query.
        if (QQuickItem* button = field ? shownNamed(window->contentItem(), u"shortcutsButton"_s) : nullptr) {
            const auto namedIn = [](QQuickItem* root, const QString& name) {
                QList<QQuickItem*> found;
                const std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
                    if (item->objectName() == name && item->isVisible())
                        found << item;
                    for (QQuickItem* child : item->childItems())
                        walk(child);
                };
                walk(root);
                return found;
            };
            const auto rowOf = [&](QQuickWindow* tip, const QString& example) -> QQuickItem* {
                for (QQuickItem* row : namedIn(tip->contentItem(), u"syntaxRow"_s)) {
                    const QQuickItem* text = visualNamed(row, u"syntaxExample"_s);
                    if (text && text->property("text").toString() == example)
                        return row;
                }
                return nullptr;
            };
            const auto openSyntax = [&]() -> QQuickWindow* {
                click(window, button);
                QQuickWindow* tip = tipWindow();
                QQuickItem* link = tip ? visualNamed(tip->contentItem(), u"shortcutSyntaxLink"_s) : nullptr;
                if (!link || !link->isVisible())
                    return nullptr;
                click(tip, link);
                return tip->property("page").toString() == u"syntax" ? tip : nullptr;
            };
            launcher.setQuery(u"报告 "_s);
            pump(150);
            QQuickWindow* tip = openSyntax();
            check(tip != nullptr, u"syntax: the launcher's card leads to the search syntax"_s);
            if (tip) {
                settle(tip, 2);
                const QList<QQuickItem*> rows = namedIn(tip->contentItem(), u"syntaxRow"_s);
                check(rows.size() >= 20, u"syntax: lists the syntax (%1 rows)"_s.arg(rows.size()));
                const QObject* theme = engine->singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
                bool sized = true, fits = true;
                for (QQuickItem* row : rows) {
                    const QQuickItem* words = visualNamed(row, u"syntaxText"_s);
                    const QQuickItem* example = visualNamed(row, u"syntaxExample"_s);
                    sized = sized && words && words->property("font").value<QFont>().pixelSize() == theme->property("menuTextSize").toInt();
                    // each row's words and example within the row, the row within the card
                    const QRectF inCard = row->mapRectToItem(tip->contentItem(), QRectF(0, 0, row->width(), row->height()));
                    fits = fits && words && example && words->x() + words->width() <= row->width() + 0.5
                           && example->parentItem()->x() + example->parentItem()->width() < words->x()
                           && inCard.right() <= tip->width() + 0.5 && inCard.bottom() <= tip->height() + 0.5;
                }
                check(sized, u"syntax: the rows' words at the menus' size"_s);
                check(fits, u"syntax: every example and its words within its row and the card"_s);
                const QRect area = tip->screen()->availableGeometry();
                check(tip->height() <= area.height() && tip->width() <= area.width(),
                    u"syntax: the card fits the screen (%1x%2 in %3x%4)"_s.arg(tip->width()).arg(tip->height()).arg(area.width()).arg(area.height()));
                saveGrab(tip, output.filePath(u"shortcut-panel-syntax.png"_s));
                // A short screen (a large 界面大小 on a small one): the card stays on
                // it, the columns scroll.
                const QVariant room = tip->property("roomHeight");
                tip->setProperty("roomHeight", 360);
                settle(tip, 2);
                const QQuickItem* scroll = visualNamed(tip->contentItem(), u"syntaxScroll"_s);
                check(tip->height() <= 360 && scroll && scroll->property("interactive").toBool()
                          && scroll->property("contentHeight").toReal() > scroll->height(),
                    u"syntax: on a short screen the card keeps within it and its rows scroll (%1 high)"_s.arg(tip->height()));
                saveGrab(tip, output.filePath(u"shortcut-panel-syntax-short.png"_s));
                tip->setProperty("roomHeight", room);
                settle(tip, 2);
                check(scroll && !scroll->property("interactive").toBool(), u"syntax: with room again, nothing to scroll"_s);
                QQuickItem* today = rowOf(tip, u"dm:today"_s);
                check(today != nullptr, u"syntax: lists dm:today"_s);
                if (today) {
                    click(tip, today);
                    check(!tipWindow(), u"syntax: a pick closes the card"_s);
                    check(launcher.query() == u"报告 dm:today"_s,
                        u"syntax: the pick is added to what was typed (%1)"_s.arg(launcher.query()));
                    check(field->property("cursorPosition").toInt() == field->property("text").toString().size(),
                        u"syntax: the caret after it"_s);
                }
            }
            tip = openSyntax();
            QQuickItem* path = tip ? rowOf(tip, u"C:\\Windows\\"_s) : nullptr;
            check(path != nullptr, u"syntax: lists a path to go into"_s);
            if (path) {
                click(tip, path);
                check(launcher.query() == u"C:\\Windows\\"_s, u"syntax: a path is the whole query (%1)"_s.arg(launcher.query()));
            }
            tip = openSyntax();
            QQuickItem* back = tip ? visualNamed(tip->contentItem(), u"syntaxBackLink"_s) : nullptr;
            if (back)
                click(tip, back);
            check(tip && tip->property("page").toString() == u"keys" && visualNamed(tip->contentItem(), u"shortcutLink"_s),
                u"syntax: ‹ 快捷键 goes back to the keys"_s);
            click(window, button);
            click(window, button);
            tip = tipWindow();
            check(tip && tip->property("page").toString() == u"keys", u"syntax: the card opens on its keys again"_s);
            click(window, button);
            launcher.setQuery(u"panel"_s);
            launcher.results()->assign({SearchResult{.name = u"Example.txt"_s, .path = u"T:\\Example.txt"_s}}, {});
            settle(window);
        }

        Settings settings;
        SettingsEditor editor(settings, u"software"_s);
        QObject::connect(&editor, &SettingsEditor::edited, &launcher, [&launcher](const Settings& changed) {
            launcher.setKeyboardHints(changed.shortcutHelp, changed.footerHints);
        });
        QQuickItem* help = shownNamed(window->contentItem(), u"shortcutsButton"_s);
        QQuickItem* hints = shownNamed(window->contentItem(), u"footerKeyHints"_s);
        check(help && hints, u"launcher: help and footer controls exist"_s);
        if (help && hints) {
            const qreal withHelp = hints->mapToScene({hints->width(), 0}).x();
            click(window, help);
            editor.setShortcutHelp(false);
            settle(window);
            check(!tipWindow() && !help->isVisible(), u"launcher: disabling help closes its open panel"_s);
            check(hints->mapToScene({hints->width(), 0}).x() > withHelp,
                u"launcher: hiding help releases the button's space"_s);
            for (const bool showHelp : {false, true}) {
                for (const bool showFooter : {false, true}) {
                    editor.setShortcutHelp(showHelp);
                    editor.setFooterHints(showFooter);
                    settle(window);
                    check(help->isVisible() == showHelp && hints->isVisible() == showFooter,
                        u"launcher: help=%1 and footer=%2 apply independently"_s.arg(showHelp).arg(showFooter));
                    check(showFooter || hints->width() == 0, u"launcher: hidden hints release their width"_s);
                    Settings restored;
                    restored.load();
                    check(restored.shortcutHelp == showHelp && restored.footerHints == showFooter,
                        u"launcher: both hint options persist"_s);
                    saveGrab(window, output.filePath(u"hints-%1-%2.png"_s.arg(showHelp).arg(showFooter)));
                }
            }
        }
        for (const QString& query : {QString(), u"   "_s, u"no-matching-file"_s}) {
            launcher.setQuery(query);
            pump(200);
            launcher.results()->assign({}, {});
            launcher.setCurrentRow(-1);
            settle(window);
            // The scope buttons beside the box carry Tab's 切换范围 (their tip
            // names the key, GitHub #244): the footer leaves it out, typed or
            // not, no results included; its other Tab hints stay (补全 …).
            QQuickItem* tab = hints ? visualNamed(hints, u"footerTabHint"_s) : nullptr;
            check(tab && !tab->isVisible(),
                u"launcher: the footer leaves 切换范围 to the scope buttons, including no results"_s);
        }
        struct AdminCase {
            QString name;
            bool expected;
            bool directory = false;
            bool missing = false;
            bool offline = false;
            AppKind app = AppKind::None;
        };
        const AdminCase adminCases[] {
            {u"Portable.ExE"_s, true}, {u"Setup.msi"_s, true}, {u"Script.cmd"_s, true}, {u"Notes.txt"_s, false},
            {.name = u"Folder.exe"_s, .expected = false, .directory = true},
            {.name = u"Missing.exe"_s, .expected = false, .missing = true},
            {.name = u"Offline.exe"_s, .expected = false, .offline = true},
            {.name = u"Installed.exe"_s, .expected = true, .app = AppKind::Desktop},
            {.name = u"StoreApp.exe"_s, .expected = false, .app = AppKind::Store},
        };
        // Programs made up in the temporary folder: no icon of their own is
        // what the log should say of them (madeUpProgramIcon), not a warning to count.
        g_madeUpPrograms.append(QDir::toNativeSeparators(temporary.path() + u'/')); // as Windows logs the path
        for (const AdminCase& test : adminCases) {
            SearchResult result;
            result.name = test.name;
            result.path = temporary.filePath(test.name);
            result.isDir = test.directory;
            result.missing = test.missing;
            result.offline = test.offline;
            result.app = test.app;
            result.elevatable = test.app == AppKind::Desktop;
            launcher.results()->assign({result}, {});
            launcher.setCurrentRow(0);
            settle(window);
            check(launcher.results()->data(launcher.results()->index(0), ResultModel::ElevatableRole).toBool() == test.expected,
                u"launcher: elevation capability for "_s + test.name);
            QQuickItem* row = visualNamed(window->contentItem(), u"resultRow-0"_s);
            QQuickItem* shield = row ? visualNamed(row, u"adminAction"_s) : nullptr;
            check(shield && shield->isVisible() == test.expected, u"launcher: shield visibility for "_s + test.name);
            bool menuAdmin = false;
            for (const QVariant& item : launcher.menuItems(0))
                menuAdmin = menuAdmin || item.toMap().value(u"action"_s).toInt() == Launcher::RunAsAdmin;
            check(menuAdmin == test.expected, u"launcher: shield agrees with the menu for "_s + test.name);
            if (test.name == u"Portable.ExE")
                saveGrab(window, output.filePath(u"portable-admin.png"_s));
        }
        {
            // 显示删除按钮 (GitHub #316): a file's row has the button unless
            // the settings take it away; its other buttons and its menu's 更多选项 stay.
            SearchResult file;
            file.name = u"Notes.txt"_s;
            file.path = temporary.filePath(file.name);
            launcher.results()->assign({file}, {});
            launcher.setCurrentRow(0);
            settle(window);
            const auto shown = [&](const QString& name) {
                QQuickItem* row = visualNamed(window->contentItem(), u"resultRow-0"_s);
                QQuickItem* action = row ? visualNamed(row, name) : nullptr;
                return action && action->isVisible();
            };
            const auto menuHasAction = [&](int row, Launcher::Action action, bool* danger = nullptr) {
                for (const QVariant& item : launcher.menuItems(row)) {
                    const QVariantMap map = item.toMap();
                    if (map.value(u"action"_s, -1).toInt() == action) {
                        if (danger)
                            *danger = map.value(u"danger"_s).toBool();
                        return true;
                    }
                }
                return false;
            };
            check(shown(u"deleteAction"_s) && shown(u"copyPathAction"_s), u"launcher: a file's row has its delete button"_s);
            launcher.setRowActions({u"admin"_s, u"reveal"_s, u"terminal"_s, u"copy"_s, u"copyPath"_s});
            settle(window);
            check(!shown(u"deleteAction"_s) && shown(u"copyPathAction"_s),
                u"launcher: the delete button goes with its setting, the other buttons stay"_s);
            bool singleRecycleDanger = false;
            check(menuHasAction(0, Launcher::Recycle, &singleRecycleDanger) && singleRecycleDanger,
                u"launcher: quick context menu directly offers Move to Recycle Bin with danger styling"_s);
            check(menuHasAction(0, Launcher::SystemMenu), u"launcher: the row's menu still leads to Windows' own"_s);
            saveGrab(window, output.filePath(u"row-without-delete.png"_s));
            launcher.setRowActions(rowactions::defaults());
            settle(window);
            check(shown(u"deleteAction"_s), u"launcher: the delete button is back with its setting"_s);

            // The buttons chosen and ordered in the settings (Results/RowActions):
            // only those named, left to right as named; the ones that are not
            // there by default too (including rename and properties, GitHub #935).
            {
                const auto lefts = [&](const QStringList& names) {
                    QList<qreal> xs;
                    QQuickItem* row = visualNamed(window->contentItem(), u"resultRow-0"_s);
                    for (const QString& name : names) {
                        QQuickItem* action = row ? visualNamed(row, name) : nullptr;
                        xs.append(action && action->isVisible() ? action->mapToScene({0, 0}).x() : -1);
                    }
                    return xs;
                };
                const auto clickAction = [&](const QString& name) {
                    QQuickItem* row = visualNamed(window->contentItem(), u"resultRow-0"_s);
                    QQuickItem* action = row ? visualNamed(row, name) : nullptr;
                    if (!action || !action->isVisible())
                        return false;
                    const QPointF at = action->mapToScene({action->width() / 2, action->height() / 2});
                    const QPointF global = window->mapToGlobal(at);
                    QMouseEvent move(QEvent::MouseMove, at, global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                    QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QCoreApplication::sendEvent(window, &move);
                    QCoreApplication::sendEvent(window, &press);
                    QCoreApplication::sendEvent(window, &release);
                    settle(window);
                    return true;
                };
                check(!shown(u"previewAction"_s) && !shown(u"copyNameAction"_s) && !shown(u"favoriteAction"_s)
                        && !shown(u"renameAction"_s) && !shown(u"propertiesAction"_s),
                    u"row buttons: the ones to be chosen show without having been"_s);
                check(menuHasAction(0, Launcher::Properties), u"launcher: a file's menu offers Properties"_s);
                launcher.setRowActions({u"delete"_s, u"preview"_s, u"rename"_s, u"properties"_s, u"copyPath"_s, u"favorite"_s, u"copyName"_s});
                settle(window);
                const QList<qreal> chosen = lefts({u"deleteAction"_s, u"previewAction"_s, u"renameAction"_s, u"propertiesAction"_s,
                    u"copyPathAction"_s, u"favoriteAction"_s, u"copyNameAction"_s});
                check(std::ranges::all_of(chosen, [](qreal x) { return x >= 0; }) && std::ranges::is_sorted(chosen)
                        && std::ranges::adjacent_find(chosen) == chosen.end(),
                    u"row buttons: the chosen seven do not stand in the order chosen"_s);
                check(!shown(u"terminalAction"_s), u"row buttons: one not chosen still shows"_s);
                saveGrab(window, output.filePath(u"row-buttons-chosen.png"_s));

                // Clicking rename opens renameBox in place for the file; Esc cancels it cleanly.
                QQuickItem* renameBox = visualNamed(window->contentItem(), u"renameBox"_s);
                check(clickAction(u"renameAction"_s) && renameBox && renameBox->isVisible()
                        && renameBox->property("text").toString() == file.name && !renameBox->property("alias").toBool(),
                    u"row buttons: clicking rename opens the in-place rename box for the file"_s);
                if (renameBox && renameBox->isVisible()) {
                    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                    QCoreApplication::sendEvent(window, &esc);
                    settle(window);
                }
                check(!renameBox || !renameBox->isVisible(), u"row buttons: Esc closes the rename box"_s);

                // Properties: row button, Alt+Enter, and multi-selection all dispatch through Properties.
                const QString file1Path = QDir::toNativeSeparators(temporary.filePath(u"Notes.txt"_s));
                const QString file2Path = QDir::toNativeSeparators(temporary.filePath(u"Notes2.txt"_s));
                for (const QString& p : {file1Path, file2Path}) {
                    QFile f(p);
                    if (f.open(QIODevice::WriteOnly))
                        f.write("notes");
                }
                SearchResult file1;
                file1.name = u"Notes.txt"_s;
                file1.path = file1Path;
                SearchResult file2;
                file2.name = u"Notes2.txt"_s;
                file2.path = file2Path;
                launcher.results()->assign({file1, file2}, {});
                launcher.setCurrentRow(0);
                settle(window);

                QStringList openedProperties;
                int dismissedForProperties = 0;
                const auto dismissConn = QObject::connect(&launcher, &Launcher::dismissRequested, &launcher,
                    [&] { ++dismissedForProperties; });
                launcher.setPropertiesOpener([&](const QStringList& paths) {
                    openedProperties = paths;
                    return true;
                });

                check(clickAction(u"propertiesAction"_s) && openedProperties == QStringList {file1Path}
                        && dismissedForProperties == 1,
                    u"row buttons: clicking properties opens Properties for the file and dismisses"_s);
                openedProperties.clear();
                {
                    QKeyEvent altEnter(QEvent::KeyPress, Qt::Key_Return, Qt::AltModifier);
                    QCoreApplication::sendEvent(window, &altEnter);
                    settle(window);
                }
                check(openedProperties == QStringList {file1Path} && dismissedForProperties == 2,
                    u"launcher: Alt+Enter opens Properties for the current file"_s);

                // Multi-selection: rename hides while properties stays and receives both files.
                launcher.results()->setSelection({file1Path, file2Path});
                settle(window);
                check(!shown(u"renameAction"_s) && shown(u"propertiesAction"_s),
                    u"row buttons: multi-selection hides rename and keeps properties"_s);
                check(menuHasAction(0, Launcher::Properties), u"launcher: multi-selection menu offers Properties"_s);
                openedProperties.clear();
                check(clickAction(u"propertiesAction"_s) && openedProperties == QStringList({file1Path, file2Path}),
                    u"row buttons: properties on a multi-selection opens Properties for all selected files"_s);
                launcher.clearSelection();

                // App row: rename switches to alias mode (设置别名), properties targets the app's file;
                // a Windows Settings place hides both.
                g_madeUpPrograms.append(u"app \"Sample.App\""_s); // made-up app below: no icon is expected of it
                SearchResult desktopApp;
                desktopApp.name = u"SampleApp"_s;
                desktopApp.path = u"shell:AppsFolder\\Sample.App"_s;
                desktopApp.app = AppKind::Desktop;
                desktopApp.target = file1Path;
                launcher.results()->assign({desktopApp}, {});
                launcher.setCurrentRow(0);
                settle(window);
                check(shown(u"renameAction"_s) && shown(u"propertiesAction"_s),
                    u"row buttons: a desktop app with a target shows rename (alias) and properties"_s);
                check(clickAction(u"renameAction"_s) && renameBox && renameBox->isVisible()
                        && renameBox->property("alias").toBool(),
                    u"row buttons: clicking rename on an app opens the alias box"_s);
                if (renameBox && renameBox->isVisible()) {
                    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                    QCoreApplication::sendEvent(window, &esc);
                    settle(window);
                }
                openedProperties.clear();
                check(clickAction(u"propertiesAction"_s) && openedProperties == QStringList {file1Path},
                    u"row buttons: clicking properties on an app opens Properties for its target"_s);

                SearchResult settingPlace;
                settingPlace.name = u"显示设置"_s;
                settingPlace.path = u"winshun-place:ms-settings:display"_s;
                settingPlace.app = AppKind::Setting;
                settingPlace.target = u"ms-settings:display"_s;
                launcher.results()->assign({settingPlace}, {});
                launcher.setCurrentRow(0);
                settle(window);
                check(!shown(u"renameAction"_s) && !shown(u"propertiesAction"_s),
                    u"row buttons: a Settings place hides both rename and properties"_s);
                check(!menuHasAction(0, Launcher::Properties), u"launcher: a Settings place menu has no Properties"_s);

                QObject::disconnect(dismissConn);
                launcher.setPropertiesOpener({});
                launcher.results()->assign({file}, {});
                launcher.setCurrentRow(0);
                settle(window);

                launcher.setRowActions({});
                settle(window);
                check(!shown(u"deleteAction"_s) && !shown(u"copyPathAction"_s) && !shown(u"previewAction"_s)
                        && !shown(u"renameAction"_s) && !shown(u"propertiesAction"_s),
                    u"row buttons: none chosen, some still show"_s);
                launcher.setRowActions(rowactions::defaults());
                settle(window);
                const QList<qreal> usual = lefts({u"terminalAction"_s, u"copyPathAction"_s, u"deleteAction"_s});
                check(std::ranges::all_of(usual, [](qreal x) { return x >= 0; }) && std::ranges::is_sorted(usual)
                        && !shown(u"previewAction"_s) && !shown(u"renameAction"_s) && !shown(u"propertiesAction"_s),
                    u"row buttons: back as they come, not in their usual order"_s);
            }

            // GitHub #448: a plugin's row that stands for a file (图片文字搜索's)
            // has the file's buttons: its folder, 复制 (the file) and 复制完整路径;
            // a plugin's row of text keeps its one 复制 (its text, Ctrl+C).
            {
                const QString picturePath = QDir::toNativeSeparators(temporary.filePath(u"牛蛙.png"_s));
                QImage picture(48, 32, QImage::Format_RGB32);
                picture.fill(QColor(0x2f, 0x8f, 0x6f));
                picture.save(picturePath);
                const auto pluginRow = [](const QString& name, const QString& copy, const QString& file) {
                    auto row = std::make_shared<PluginRow>();
                    row->pluginId = u"test.ocr"_s;
                    row->source = u"图片文字搜索"_s;
                    row->subtitle = u"OCR · 图片 · 牛蛙 识别出的文字"_s;
                    row->copy = copy;
                    if (!file.isEmpty()) {
                        row->openKind = PluginRow::OpenKind::Path;
                        row->openTarget = file;
                    }
                    SearchResult result {.name = name, .path = u"winshun-plugin:test.ocr/q/"_s + name};
                    result.app = AppKind::Plugin;
                    result.plugin.row = std::move(row);
                    return result;
                };
                const auto showOnly = [&](const SearchResult& result) {
                    launcher.results()->assign({result}, {});
                    launcher.setCurrentRow(-1); // the footer's hints are the new row's
                    launcher.setCurrentRow(0);
                    settle(window);
                };
                const auto ctrlEnter = [&] { return launcher.keyHints().value(u"second"_s).toString(); };
                showOnly(pluginRow(u"牛蛙.png"_s, u"牛蛙 识别出的文字"_s, picturePath));
                QQuickItem* row = visualNamed(window->contentItem(), u"resultRow-0"_s);
                QQuickItem* copyPath = row ? visualNamed(row, u"copyPathAction"_s) : nullptr;
                check(shown(u"copyPathAction"_s) && copyPath && copyPath->property("tip").toString() == u"复制完整路径"
                        && copyPath->property("tipShortcut").toString() == u"Ctrl+Shift+C" && ctrlEnter() == u"打开位置",
                    u"#448: a plugin's row of a file lacks the file's 复制完整路径 button or Ctrl+Enter 打开位置"_s);
                check(row && row->property("draggable").toBool() && row->property("copyable").toBool()
                        && row->property("revealable").toBool(),
                    u"#448: a plugin's row of a file cannot be dragged out, copied or shown in its folder"_s);
                saveGrab(window, output.filePath(u"plugin-file-row.png"_s));
                showOnly(pluginRow(u"6 × 7 = 42"_s, u"42"_s, {}));
                row = visualNamed(window->contentItem(), u"resultRow-0"_s);
                copyPath = row ? visualNamed(row, u"copyPathAction"_s) : nullptr;
                check(shown(u"copyPathAction"_s) && copyPath && copyPath->property("tip").toString() == u"复制"
                        && copyPath->property("tipShortcut").toString() == u"Ctrl+C" && row && !row->property("draggable").toBool()
                        && !row->property("copyable").toBool() && ctrlEnter().isEmpty(),
                    u"#448: a plugin's row of text lost its one 复制 button, or took a file's"_s);
                saveGrab(window, output.filePath(u"plugin-text-row.png"_s));
            }

            // Cross-folder multi-select delete in quick context menu (#434):
            // supports files across distinct folders, prunes nested children, skips apps/drive roots,
            // keeps systemCommandRunning true while in flight, and removes deleted rows.
            QDir().mkpath(temporary.filePath(u"dirA/nested"_s));
            QDir().mkpath(temporary.filePath(u"dirB"_s));
            const QString fileA = QDir::toNativeSeparators(temporary.filePath(u"dirA/alpha.txt"_s));
            const QString dirNested = QDir::toNativeSeparators(temporary.filePath(u"dirA/nested"_s));
            const QString fileNested = QDir::toNativeSeparators(temporary.filePath(u"dirA/nested/inner.txt"_s));
            const QString fileB = QDir::toNativeSeparators(temporary.filePath(u"dirB/beta.txt"_s));
            for (const QString& p : {fileA, fileNested, fileB}) {
                QFile f(p);
                check(f.open(QIODevice::WriteOnly), u"launcher: create temp file for recycle check"_s);
                f.write("data");
            }
            SearchResult rA; rA.name = u"alpha.txt"_s; rA.path = fileA;
            SearchResult rNestedDir; rNestedDir.name = u"nested"_s; rNestedDir.path = dirNested; rNestedDir.isDir = true;
            SearchResult rNestedFile; rNestedFile.name = u"inner.txt"_s; rNestedFile.path = fileNested;
            SearchResult rB; rB.name = u"beta.txt"_s; rB.path = fileB;
            g_madeUpPrograms.append(u"app \"Fake\""_s); // as the log names the made-up app below: no icon is expected of it
            SearchResult rApp; rApp.name = u"FakeApp"_s; rApp.path = u"shell:AppsFolder\\Fake"_s; rApp.app = AppKind::Desktop;
            SearchResult rRoot; rRoot.name = u"C:\\"_s; rRoot.path = u"C:\\"_s; rRoot.isDir = true;
            launcher.results()->assign({rA, rNestedDir, rNestedFile, rB, rApp, rRoot}, {});
            check(!menuHasAction(4, Launcher::Recycle), u"launcher: app row does not offer Move to Recycle Bin"_s);
            check(!menuHasAction(5, Launcher::Recycle), u"launcher: drive root does not offer Move to Recycle Bin"_s);
            launcher.results()->setSelection({fileA, dirNested, fileNested, fileB, rApp.path, rRoot.path});
            bool multiRecycleDanger = false;
            check(menuHasAction(0, Launcher::Recycle, &multiRecycleDanger) && multiRecycleDanger,
                u"launcher: cross-folder multi-select menu offers Move to Recycle Bin with danger styling"_s);
            // Open the actual QML ContextMenu window for the multi-selection and grab it for visual inspection.
            QMetaObject::invokeMethod(window, "openContextMenu", Q_ARG(QVariant, 0), Q_ARG(QVariant, QVariant()));
            settle(window);
            if (auto* ctxMenu = qobject_cast<QQuickWindow*>(window->property("contextMenu").value<QObject*>())) {
                check(ctxMenu->isVisible(), u"launcher: multi-select context menu opens"_s);
                settle(ctxMenu);
                saveGrab(ctxMenu, output.filePath(u"context-menu-multi-recycle.png"_s));
                QMetaObject::invokeMethod(window, "closeContextMenu", Q_ARG(QVariant, false));
                settle(window);
            }
            // Footer's clear-history button uses Phosphor's broom at the same icon size
            // as the neighbouring ShortcutsButton (info): both containers are 18 px.
            history.record(fileA, u"alpha"_s, QDateTime::currentMSecsSinceEpoch());
            emit launcher.historyChanged();
            settle(window);
            if (QQuickItem* clearBtn = visualNamed(window->contentItem(), u"clearHistoryButton"_s)) {
                check(clearBtn->isVisible(), u"footer: clearHistory shows when history is non-empty"_s);
                check(clearBtn->property("iconName").toString() == u"broom"_s, u"footer: clearHistory uses broom icon"_s);
                const QQuickItem* info = visualNamed(window->contentItem(), u"shortcutsButton"_s);
                const QQuickItem* infoGlyph = nullptr;
                if (info)
                    for (QQuickItem* child : info->childItems())
                        if (QString::fromLatin1(child->metaObject()->className()).startsWith(u"Glyph"_s)) {
                            infoGlyph = child;
                            break;
                        }
                check(infoGlyph && qFuzzyCompare(clearBtn->property("iconSize").toReal(), infoGlyph->property("size").toReal()),
                    u"footer: clearHistory iconSize matches the info button's glyph"_s);
                saveGrab(window, output.filePath(u"footer-clear-history.png"_s));
            }
            QStringList recycledBatch;
            bool runningDuringRecycle = false;
            launcher.setFileRecycler([&](const QStringList& batch, std::function<void(bool)> done) {
                recycledBatch = batch;
                runningDuringRecycle = launcher.systemCommandRunning();
                for (const QString& p : batch) {
                    QFileInfo info(p);
                    if (info.isDir())
                        QDir(p).removeRecursively();
                    else
                        QFile::remove(p);
                }
                done(true);
            });
            launcher.trigger(0, Launcher::Recycle);
            settle(window);
            launcher.setFileRecycler({});
            check(runningDuringRecycle, u"launcher: systemCommandRunning stays true while recycle runs"_s);
            check(!launcher.systemCommandRunning(), u"launcher: systemCommandRunning clears after recycle completes"_s);
            check(recycledBatch == QStringList({fileA, dirNested, fileB}),
                u"launcher: cross-folder multi-select recycle deduplicates and prunes nested descendants"_s);
            check(launcher.results()->count() == 2,
                u"launcher: deleted files and nested child rows are removed while non-deletable rows remain"_s);
        }
        window->hide();
    }
    {
        QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"clipboard"_s, QVariant::fromValue(&clipboard)},
            {u"placement"_s, QVariant::fromValue(&clipPlacement)}, {u"frame"_s, QVariant::fromValue(&clipFrame)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        if (!window) {
            qWarning().noquote() << "shortcut panel:" << component.errorString();
            return false;
        }
        window->create();
        clipFrame.setWindow(window);
        clipPlacement.setWindow(window);
        clipboard.setActive(true);
        clipboard.handleShown();
        showOffScreen(window);
        settle(window);
        QQuickItem* field = visualNamed(window->contentItem(), u"clipboardSearchField"_s);
        check(field != nullptr, u"clipboard: the search field shows"_s);
        if (field)
            panel(window, clipboardAsked, u"clipboard"_s,
                  {u"Shift+Tab"_s, u"Ctrl+P"_s, u"Delete"_s}, {u"Ctrl+C"_s, u"Esc"_s}, field);
        // 剪贴板大小: every step's own type and row height, one line a row in 密集.
        struct Step { const char* size; int row; };
        const Step steps[] = {{"dense", 32}, {"compact", 52}, {"standard", 60}, {"roomy", 68}};
        for (const Step& step : steps) {
            const QString name = QString::fromLatin1(step.size);
            clipboard.setRowOptions(u"select"_s, u"standard"_s, name);
            settle(window);
            pump(200);
            QQuickItem* row = visualNamed(window->contentItem(), u"clipboardRow-0"_s);
            check(row && qRound(row->height()) == step.row, name + u": a row is %1 px high"_s.arg(step.row));
            check(clipboard.uiSize() == name, name + u": the window follows the clipboard's size"_s);
            saveGrab(window, output.filePath(u"clipboard-%1.png"_s.arg(name)));
        }
        clipboard.setActive(false);
        window->hide();
    }
    QFile report(output.filePath(u"shortcut-panel.json"_s));
    if (report.open(QIODevice::WriteOnly)) report.write(QJsonDocument(QJsonObject {{u"passed"_s, passed}, {u"checks"_s, checks}}).toJson());
    say(u"shortcut panels and clipboard sizes: %1 checks, production QML, %2"_s.arg(checks.size()).arg(passed ? u"passed" : u"FAILED"));
    return passed;
}

bool checkSearchCaret(QQmlEngine* engine, const QDir& output)
{
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) {
        qWarning().noquote() << "search caret:" << component.errorString();
        return false;
    }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    placement.rememberWidth(760, 640);
    showOffScreen(window);
    placement.placeOn(window->screen());
    launcher.results()->assign({}, {});

    bool passed = true;
    const auto check = [&](bool okay, const QString& what) {
        if (!okay)
            say(u"search caret: %1 FAILED"_s.arg(what));
        passed = okay && passed;
    };
    auto* field = visualNamed(window->contentItem(), u"searchField"_s);
    auto* logo = visualNamed(window->contentItem(), u"searchLogo"_s);
    check(field && logo, u"the production search field and logo"_s);
    if (!field || !logo)
        return false;
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    const qreal dpr = window->devicePixelRatio();
    say(u"search caret: device pixel ratio %1"_s.arg(dpr));

    const QString previousStyle = SystemTheme::uiStyle();
    const Qt::ColorScheme previousScheme = QGuiApplication::styleHints()->colorScheme();
    for (const QString& style : {u"fluent"_s, u"brand"_s, u"tactile"_s, u"liquid"_s}) {
        for (const bool dark : {false, true}) {
            SystemTheme::setUiStyle(style);
            QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
            for (const QString& query : {QString(), u"测试"_s}) {
                const QString name = u"%1 %2 %3"_s.arg(style, dark ? u"dark"_s : u"light"_s, query.isEmpty() ? u"empty"_s : u"words"_s);
                launcher.setQuery(query);
                launcher.setKeysRouted(false);
                logo->forceActiveFocus();
                settle(window);
                const QImage off = window->grabWindow();
                // Shown as with the keys routed to it: steady, the window not made active.
                launcher.setKeysRouted(true);
                field->setProperty("cursorPosition", field->property("length"));
                settle(window);
                const QRectF at = field->mapRectToScene(field->property("cursorRectangle").toRectF());
                const int left = static_cast<int>(std::floor(at.left() * dpr)) - 2;
                const int right = static_cast<int>(std::ceil((at.left() + 1) * dpr)) + 2;
                const int top = static_cast<int>(std::ceil((at.center().y() - at.height() * 0.3) * dpr));
                const int bottom = static_cast<int>(std::floor((at.center().y() + at.height() * 0.3) * dpr));
                const int needed = std::max(3, (bottom - top) / 2);
                int seen = 0;
                QImage on;
                for (int grab = 0; grab < 6 && seen < needed; ++grab) {
                    if (grab > 0)
                        pump(130);
                    on = window->grabWindow();
                    for (int x = std::max(0, left); x <= right && x < on.width() && x < off.width(); ++x) {
                        int column = 0;
                        for (int y = std::max(0, top); y < bottom && y < on.height() && y < off.height(); ++y) {
                            const QColor a = on.pixelColor(x, y);
                            const QColor b = off.pixelColor(x, y);
                            column += std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()), std::abs(a.blue() - b.blue())}) >= 48;
                        }
                        seen = std::max(seen, column);
                    }
                }
                const QPointF fieldAt = field->mapToScene(QPointF());
                say(u"search caret: %1: field x %2 device px, caret %3-%4 device px, %5 of %6 rows seen"_s.arg(name)
                        .arg(fieldAt.x() * dpr).arg(at.left() * dpr).arg((at.left() + 1) * dpr).arg(seen).arg(bottom - top));
                check(seen >= needed, name + u": the caret is seen"_s);
                if (!on.isNull()) {
                    const QRectF box = field->mapRectToScene(QRectF(QPointF(), field->size())).adjusted(-24, -8, 24, 8);
                    on.copy(QRectF(box.topLeft() * dpr, box.size() * dpr).toAlignedRect().intersected(on.rect()))
                        .save(output.filePath(u"search-caret-%1-%2-%3.png"_s.arg(style, dark ? u"dark"_s : u"light"_s,
                            query.isEmpty() ? u"empty"_s : u"words"_s)));
                }
            }
            // A click at the start of the words: the box's own (no drag, no
            // caption), the caret goes there and the box takes the keys.
            launcher.setKeysRouted(false);
            logo->forceActiveFocus();
            settle(window);
            RECT client {};
            ::GetClientRect(hwnd, &client);
            const QPointF start = field->mapToScene(QPointF(1, field->height() / 2));
            POINT native {qRound(start.x() * client.right / window->width()), qRound(start.y() * client.bottom / window->height())};
            POINT screen = native;
            ::ClientToScreen(hwnd, &screen);
            const LRESULT hit = ::SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(screen.x, screen.y));
            ::SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(native.x, native.y));
            ::SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(native.x, native.y));
            settle(window, 2);
            check(hit == HTCLIENT && field->hasActiveFocus() && field->property("cursorPosition").toInt() == 0,
                u"%1 %2: a click at the start of the words puts the caret there"_s.arg(style, dark ? u"dark"_s : u"light"_s));
        }
    }
    launcher.setKeysRouted(false);
    SystemTheme::setUiStyle(previousStyle);
    QGuiApplication::styleHints()->setColorScheme(previousScheme);
    window->hide();
    say(u"search caret: %1"_s.arg(passed ? u"all checks passed"_s : u"FAILED"_s));
    return passed;
}

bool checkRowHotkey(QQmlEngine* engine, const QDir& output)
{
    QTemporaryDir temporary;
    const QString notes = QDir::toNativeSeparators(temporary.filePath(u"会议纪要.txt"_s));
    {
        QFile file(notes);
        if (!file.open(QIODevice::WriteOnly))
            return false;
    }
    IndexService index(temporary.path(), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    AppInfo word;
    word.name = u"Word"_s;
    word.id = u"Microsoft.Office.WINWORD.EXE.15"_s;
    word.target = uR"(C:\Program Files\Microsoft Office\root\Office16\WINWORD.EXE)"_s;
    word.prepare();
    AppInfo wordPad = word;
    wordPad.name = u"WordPad"_s;
    wordPad.id = wordPad.target = QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s)) + uR"(\System32\cmd.exe)"_s;
    wordPad.portable = true; // a file there is, for its icon
    wordPad.prepare();
    apps.setApps(std::make_shared<const AppList>(AppList {word, wordPad}));
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    launcher.setFavorites(&favorites);
    const auto letGo = qScopeGuard([&] { launcher.setFavorites(nullptr); });
    // What the app would say of keys another program has.
    launcher.setHotkeyCheck([&](const QString& path) {
        const qsizetype at = favorites.indexOf(path);
        return at >= 0 && favorites.items()[at].hotkey == u"Ctrl+Alt+T" ? u"“Ctrl+Alt+T” 已被其他程序或系统占用，请换一个。"_s : QString();
    });
    ClipStore store(temporary.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) {
        qWarning().noquote() << "row hotkey:" << component.errorString();
        return false;
    }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    placement.rememberWidth(760, 640);
    showOffScreen(window);
    placement.placeOn(window->screen());

    bool passed = true;
    const auto check = [&](bool okay, const QString& what) {
        if (!okay)
            say(u"row hotkey: %1 FAILED (%2)"_s.arg(what, launcher.statusText()));
        passed = okay && passed;
    };
    const QString wordPath = word.launchPath();
    const QString padPath = wordPad.launchPath();

    const auto menuKeys = [&](const QVariantList& items, int action) -> std::optional<QString> {
        for (const QVariant& item : items) {
            if (item.toMap().value(u"action"_s).toInt() == action && !item.toMap().value(u"separator"_s).toBool())
                return item.toMap().value(u"shortcut"_s).toString();
        }
        return std::nullopt;
    };
    SearchResult notesRow {.name = u"会议纪要.txt"_s, .path = notes};
    launcher.results()->assign({notesRow}, {});
    check(menuKeys(launcher.menuItems(0), Launcher::SetHotkey).has_value(), u"设置全局快捷键 in a file's menu"_s);
    const auto rowOf = [&](const QString& path) { return launcher.results()->indexOf(path); };
    launcher.setQuery(u"word"_s);
    for (int i = 0; i < 100 && (rowOf(wordPath) < 0 || rowOf(padPath) < 0); ++i)
        pump(20);
    settle(window);
    check(rowOf(wordPath) >= 0 && rowOf(padPath) >= 0, u"the two apps found"_s);
    check(menuKeys(launcher.menuItems(rowOf(wordPath)), Launcher::SetHotkey) == std::optional(QString()),
        u"设置全局快捷键 in an app's menu, no keys yet"_s);

    auto* box = visualNamed(window->contentItem(), u"rowHotkeyBox"_s);
    auto* field = visualNamed(window->contentItem(), u"searchField"_s);
    check(box && field, u"the box and the search field"_s);
    if (!box || !field)
        return false;
    const auto press = [&](int code, Qt::KeyboardModifiers modifiers = {}) {
        QKeyEvent down(QEvent::KeyPress, code, modifiers);
        QCoreApplication::sendEvent(window, &down);
        QKeyEvent up(QEvent::KeyRelease, code, modifiers);
        QCoreApplication::sendEvent(window, &up);
        pump(80);
    };
    const auto start = [&](int row) {
        QMetaObject::invokeMethod(window, "startHotkey", Q_ARG(QVariant, row));
        settle(window);
    };
    const auto keysOf = [&](const QString& path) -> std::optional<QString> {
        const qsizetype at = favorites.indexOf(path);
        return at < 0 ? std::nullopt : std::optional(favorites.items()[at].hotkey);
    };
    constexpr auto kCtrlAlt = Qt::ControlModifier | Qt::AltModifier;

    start(rowOf(wordPath));
    check(box->isVisible() && box->property("recording").toBool() && launcher.recordingHotkey()
            && launcher.statusText().contains(u"Word"),
        u"the box records over the row, the footer says for what"_s);
    check(box->x() + box->width() <= window->width() && box->y() >= 0 && box->y() + box->height() <= window->height(),
        u"the box lies within the window"_s);
    check(saveGrab(window, output.filePath(u"row-hotkey-recording.png"_s)), u"the box's picture"_s);
    press(Qt::Key_E, kCtrlAlt);
    check(!box->isVisible() && !launcher.recordingHotkey() && keysOf(wordPath) == std::optional(u"Ctrl+Alt+E"_s),
        u"keys pressed: kept as a favorite with them"_s);
    check(launcher.statusText().contains(u"Ctrl+Alt+E"), u"the footer says so"_s);
    check(window->activeFocusItem() == field, u"the search box has the keyboard again"_s);
    pump(1500); // the favorites changed: the list refreshed
    check(launcher.statusText().contains(u"Ctrl+Alt+E"), u"the refresh keeps what the footer said"_s);
    check(menuKeys(launcher.menuItems(rowOf(wordPath)), Launcher::SetHotkey) == std::optional(u"Ctrl+Alt+E"_s),
        u"the menu shows its keys"_s);

    // Keys another favorite has, and keys Windows would not give: nothing
    // changes, and the box waits for others.
    start(rowOf(padPath));
    press(Qt::Key_E, kCtrlAlt);
    check(box->isVisible() && launcher.recordingHotkey() && !keysOf(padPath) && launcher.statusText().contains(u"Word"),
        u"another favorite's keys: refused, said, still recording"_s);
    press(Qt::Key_T, kCtrlAlt);
    check(box->isVisible() && launcher.recordingHotkey() && !keysOf(padPath) && launcher.statusText().contains(u"占用"),
        u"keys not to be had: not kept, said, still recording"_s);
    // The favorites changing refreshes the list a moment later: the box stays
    // on its row, and the footer keeps saying why.
    pump(1500);
    const QRectF boxAt(box->position(), box->size());
    QVariant rowVariant;
    QMetaObject::invokeMethod(window, "rowItemAt", Q_RETURN_ARG(QVariant, rowVariant), Q_ARG(QVariant, rowOf(padPath)));
    auto* rowItem = rowVariant.value<QQuickItem*>();
    check(rowItem && box->isVisible()
            && boxAt.intersects(rowItem->mapRectToScene(QRectF(0, 0, rowItem->width(), rowItem->height()))),
        u"the box stays on its row through a refresh"_s);
    check(launcher.statusText().contains(u"占用"), u"the refresh keeps the footer's reason"_s);
    check(saveGrab(window, output.filePath(u"row-hotkey-taken.png"_s)), u"the refusal's picture"_s);
    press(Qt::Key_Escape);
    check(!box->isVisible() && !launcher.recordingHotkey() && !keysOf(padPath) && window->activeFocusItem() == field,
        u"Esc leaves it as it was"_s);

    pump(1500);
    start(rowOf(wordPath));
    check(box->property("hotkey").toString() == u"Ctrl+Alt+E", u"the box starts from its keys"_s);
    press(Qt::Key_Backspace);
    check(!box->isVisible() && keysOf(wordPath) == std::optional(QString()), u"Backspace takes the keys away"_s);

    // A shortcut to press keys takes none of its own.
    Favorite pressing;
    pressing.kind = Favorite::Kind::Command;
    pressing.path = u"winshun-command:row-hotkey-test"_s;
    pressing.name = u"新建文件夹"_s;
    pressing.command = u"winshun:keys/Ctrl+Shift+N"_s;
    check(favorites.add(pressing) && favorites.items()[favorites.indexOf(pressing.path)].pressesKeys(), u"the shortcut to press"_s);
    SearchResult keysRow {.name = pressing.name, .path = pressing.path};
    keysRow.app = AppKind::Tool;
    keysRow.target = pressing.command;
    launcher.results()->assign({keysRow}, {});
    settle(window);
    check(!menuKeys(launcher.menuItems(0), Launcher::SetHotkey).has_value(), u"no 设置全局快捷键 for a shortcut to press"_s);

    window->hide();
    say(u"row hotkey: %1"_s.arg(passed ? u"all checks passed"_s : u"FAILED"_s));
    return passed;
}

bool checkKeywordScope(QQmlEngine* engine, const QDir& output)
{
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const auto root = files->addRoot("T:");
        files->add(root, "sum 资料", EntryFlag::Directory);
        files->add(root, "sum 报告.txt", 0);
    }
    const QString pluginFolder = temporary.filePath(u"plugins/test.keys"_s);
    QDir().mkpath(pluginFolder);
    {
        QFile manifest(QDir(pluginFolder).filePath(u"plugin.json"_s));
        if (!manifest.open(QIODevice::WriteOnly)) {
            say(u"keyword scope: could not make the plugin FAILED"_s);
            return false;
        }
        manifest.write(R"({"manifest":1,"id":"test.keys","name":"Keys fixture","version":"1.0.0","commands":[
            {"id":"sum","keyword":"sum","title":"求和","icon":"ph:arrows-clockwise","run":{"items":[{"id":"r","title":"3*7 = 21"}]}},
            {"id":"empty","keyword":"empty","title":"空列表","run":{"items":[]}},
            {"id":"calc","keyword":"calc","mode":"instant","title":"Calc","run":{"items":[{"id":"r","title":"1+1 = 2"}]}}]})");
    }
    plugin::Host host({.userPluginDir = temporary.filePath(u"plugins"_s)});
    host.catalog().scan();
    host.setEnabled(u"test.keys"_s, true);
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    Settings settings;
    settings.fileTypes = Settings::defaultFileTypes();
    launcher.setFileTypes(settings.namedFileTypes());
    const QString stateFile = temporary.filePath(u"state.ini"_s);
    launcher.setSwitches(nullptr, stateFile);
    launcher.setPluginHost(&host);
    launcher.setWebShortcuts({{.keyword = u"example"_s, .name = u"Example"_s, .url = u"https://example.com/?q=%s"_s}});
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits {}, false, false); // the tabs: 全部, 文件, 应用
    launcher.setAppsTab(true);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(stateFile, u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) {
        qWarning().noquote() << "keyword scope:" << component.errorString();
        return false;
    }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    placement.rememberWidth(640, 640);
    showOffScreen(window);
    placement.placeOn(window->screen());

    bool passed = true;
    const auto check = [&](bool okay, const QString& what) {
        if (!okay)
            say(u"keyword scope: %1 FAILED"_s.arg(what));
        passed = okay && passed;
    };
    auto* field = visualNamed(window->contentItem(), u"searchField"_s);
    auto* tabs = visualNamed(window->contentItem(), u"searchScopeTabs"_s);
    check(field && tabs, u"the search field and the scope tabs"_s);
    if (!field || !tabs)
        return false;
    const auto settled = [&] {
        QElapsedTimer timeout;
        timeout.start();
        while (launcher.searching() && timeout.elapsed() < 3000)
            pump(10);
        settle(window);
    };
    const auto key = [&](int code, const QString& text = {}, Qt::KeyboardModifiers modifiers = {}) {
        QKeyEvent down(QEvent::KeyPress, code, modifiers, text);
        QCoreApplication::sendEvent(window, &down);
        QKeyEvent up(QEvent::KeyRelease, code, modifiers, text);
        QCoreApplication::sendEvent(window, &up);
    };
    const auto type = [&](const QString& text) { // key by key, as typed
        for (const QChar c : text)
            key(c == u' ' ? Qt::Key_Space : 0, QString(c));
        settled();
    };
    const auto erase = [&](int count) {
        for (int i = 0; i < count; ++i)
            key(Qt::Key_Backspace);
        settled();
    };
    const auto pluginRows = [&] {
        int count = 0;
        for (int i = 0; i < launcher.results()->count(); ++i)
            count += launcher.results()->at(i)->isPlugin() ? 1 : 0;
        return count;
    };
    const auto kept = [&] {
        ws::ini::flush(stateFile, std::chrono::seconds(2));
        return QSettings(stateFile, QSettings::IniFormat).value(u"Search/Scope"_s).toString();
    };
    // The tabs show 全部 › 求和 (ScopeTabs: the plugin's chip in the first tab, current).
    const auto commandShown = [&] {
        return tabs->property("current").toInt() == 0 && tabs->property("pluginLabel").toString() == u"求和";
    };

    struct Start {
        QString name;
        bool merged;
        std::function<void()> choose;
        Launcher::Scope scope;
        int tab; // ScopeTabs.current there
    };
    const QList<Start> starts {
        {u"文件夹 chip, 全部 and 文件 one tab"_s, true, [&] { launcher.chooseFileType(Launcher::kFoldersChip); }, Launcher::Folders, 0},
        {u"a kind's chip, 全部 and 文件 one tab"_s, true, [&] { launcher.chooseFileType(0); }, Launcher::Files, 0},
        {u"文件 tab"_s, false, [&] { launcher.chooseScope(Launcher::Files); }, Launcher::Files, 1},
        {u"应用 tab"_s, false, [&] { launcher.chooseScope(Launcher::Apps); }, Launcher::Apps, 2},
    };
    bool pictured = false;
    for (const Start& start : starts) {
        launcher.setMergeFileScope(start.merged);
        launcher.chooseFileType(-1);
        launcher.chooseScope(Launcher::All);
        launcher.setQuery({});
        start.choose();
        settled();
        field->forceActiveFocus();
        const int fileType = launcher.fileType();
        const QString keptBefore = kept();
        check(launcher.scope() == start.scope && tabs->property("current").toInt() == start.tab, start.name + u": chosen"_s);

        type(u"sum"_s);
        check(launcher.scope() == start.scope && launcher.pluginKeyword().isEmpty() && pluginRows() == 0,
            start.name + u": \"sum\" alone stays a name, no plugin row (#193)"_s);
        type(u" 3*7"_s);
        check(launcher.query() == u"sum 3*7" && launcher.scope() == Launcher::All && launcher.pluginKeyword() == u"sum"
                && pluginRows() > 0 && commandShown(),
            start.name + u": \"sum 3*7\" opens the command in 全部 › 求和"_s);
        const QString wordsGo = start.scope == Launcher::Apps ? QCoreApplication::translate("ws::Launcher", "改搜应用")
                                                              : QCoreApplication::translate("ws::Launcher", "改搜文件名");
        check(launcher.keyHints().value(u"tab"_s).toString() == wordsGo, start.name + u": Shift+Tab says where the words go"_s);
        if (!pictured) {
            pictured = saveGrab(window, output.filePath(u"keyword-scope-command.png"_s));
            // Check the rendered strokes. A white tint can still leave a grey glyph.
            const auto* slot = visualNamed(tabs, u"pluginIconSlot"_s);
            int peak = 0;
            if (slot) {
                const QImage image = window->grabWindow();
                const qreal scale = image.devicePixelRatio();
                const QRect area = QRectF(slot->mapToScene(QPointF()) * scale, slot->size() * scale)
                                       .toAlignedRect().intersected(image.rect());
                for (int y = area.top(); y <= area.bottom(); ++y)
                    for (int x = area.left(); x <= area.right(); ++x) {
                        const QColor c = image.pixelColor(x, y);
                        peak = std::max(peak, std::min({c.red(), c.green(), c.blue()}));
                    }
            }
            check(peak >= 220, u"command icon has white strokes (peak %1)"_s.arg(peak));
        }
        erase(4);
        check(launcher.query() == u"sum" && launcher.scope() == start.scope && launcher.fileType() == fileType
                && launcher.pluginKeyword().isEmpty() && tabs->property("current").toInt() == start.tab,
            start.name + u": the keyword's space erased, back where it was"_s);
        if (start.merged && start.scope == Launcher::Folders)
            saveGrab(window, output.filePath(u"keyword-scope-back.png"_s));
        type(u" 3*7"_s);
        key(Qt::Key_Backtab, {}, Qt::ShiftModifier); // the words searched where the box was
        settled();
        check(launcher.query() == u"\"sum\" 3*7" && launcher.scope() == start.scope && launcher.pluginKeyword().isEmpty(),
            start.name + u": Shift+Tab searches the words in the scope left"_s);
        launcher.setQuery({});
        type(u"calc 1+1"_s);
        check(launcher.scope() == Launcher::All && launcher.pluginKeyword() == u"calc",
            start.name + u": an instant command's keyword and words run it"_s);
        launcher.setQuery({});
        settled();
        check(launcher.scope() == start.scope, start.name + u": the box emptied, back where it was"_s);
        type(u"example 天气"_s);
        const SearchResult* first = launcher.results()->at(0);
        check(launcher.scope() == Launcher::All && first && first->isWeb(), start.name + u": a site's keyword and words offer its search"_s);
        launcher.setQuery(u"sum 9"_s); // the command finds nothing: the list's hint says where Shift+Tab sends the words too
        settled();
        check(launcher.results()->count() == 0 && window->property("emptyHint").toString().contains(wordsGo),
            start.name + u": the empty list's hint says where Shift+Tab sends the words"_s);
        launcher.setQuery({});
        settled();
        type(u"sum 3*7"_s);
        start.choose(); // chosen meanwhile: the user's, the words searched there
        settled();
        check(launcher.scope() == start.scope && launcher.pluginKeyword().isEmpty(), start.name + u": a scope chosen over the command stays"_s);
        launcher.setQuery({});
        settled();
        check(launcher.scope() == start.scope && kept() == keptBefore, start.name + u": what is kept is the user's choice"_s);
        say(u"keyword scope, %1: \"sum\" a name, \"sum 3*7\" in 全部 › 求和, back when erased"_s.arg(start.name));
    }
    check(pictured, u"the command's picture"_s);
    // Favorite folder keyword followed by space ("dv " / "dv alpha") searches directly
    // inside that folder without needing Tab first (#867).
    {
        const QString devDir = QDir::toNativeSeparators(temporary.filePath(u"launcher-dev"_s));
        const QString siblingDir = QDir::toNativeSeparators(temporary.filePath(u"launcher-other"_s));
        QDir().mkpath(devDir);
        QDir().mkpath(siblingDir);
        if (QFile f(QDir(devDir).filePath(u"alpha-inside.txt"_s)); f.open(QIODevice::WriteOnly)) f.write("in");
        if (QFile f(QDir(siblingDir).filePath(u"alpha-outside.txt"_s)); f.open(QIODevice::WriteOnly)) f.write("out");
        Favorites favs(temporary.filePath(u"folder-kw-favorites.json"_s));
        Favorite folderFav = favoriteForPath(devDir, true);
        folderFav.keyword = u"dv"_s;
        favs.add(folderFav);
        launcher.setFavorites(&favs);
        launcher.setScope(Launcher::All);

        launcher.setQuery(u"dv"_s);
        settled();
        check(launcher.results()->count() > 0 && pathtext::samePath(launcher.results()->at(0)->path, devDir),
            u"#867: folder keyword alone puts the favorite folder at row 1"_s);

        launcher.setQuery(u"dv "_s);
        settled();
        bool sawInsideOnBlank = false;
        for (int i = 0; i < launcher.results()->count(); ++i) {
            if (launcher.results()->at(i)->name == u"alpha-inside.txt")
                sawInsideOnBlank = true;
        }
        check(sawInsideOnBlank, u"#867: folder keyword + space lists files inside the favorite folder"_s);

        launcher.setQuery(u"dv alpha"_s);
        settled();
        bool foundInside = false;
        bool leakedOutside = false;
        for (int i = 0; i < launcher.results()->count(); ++i) {
            const SearchResult* r = launcher.results()->at(i);
            if (r->name == u"alpha-inside.txt") foundInside = true;
            if (r->name == u"alpha-outside.txt") leakedOutside = true;
        }
        check(foundInside && !leakedOutside, u"#867: folder keyword + space + query searches strictly inside the favorite folder"_s);
        launcher.setFavorites(nullptr);
    }
    // #921: empty keyword/screenshot-history states must not say "没有找到“jt”",
    // non-empty keyword searches must quote only the words after the keyword,
    // and "jt " must also work inside the search panel's non-All scopes.
    {
        std::vector<Launcher::Screenshot> fakeShots;
        QString reason;
        Launcher::ScreenshotHooks hooks;
        hooks.list = [&](const QString& words) {
            std::vector<Launcher::Screenshot> out;
            for (const Launcher::Screenshot& s : fakeShots) {
                if (words.isEmpty() || s.ocr.contains(words, Qt::CaseInsensitive))
                    out.push_back(s);
            }
            return out;
        };
        hooks.emptyReason = [&] { return reason; };
        launcher.setScreenshots(u"jt"_s, std::move(hooks));
        launcher.setScope(Launcher::All);

        launcher.setQuery(u"jt "_s);
        settled();
        const QString blankShotTitle = window->property("emptyTitle").toString();
        const QString blankShotHint = window->property("emptyHint").toString();
        check(launcher.screenshotMode() && launcher.results()->count() == 0 && !blankShotTitle.contains(u"jt"_s)
                && !blankShotHint.isEmpty(),
            u"#921: empty screenshot history does not claim \"jt\" was not found (got: %1)"_s.arg(blankShotTitle));
        saveGrab(window, output.filePath(u"keyword-scope-shot-empty.png"_s));

        reason = u"clipboardOff"_s;
        launcher.refreshScreenshots();
        settled();
        const QString clipOffTitle = window->property("emptyTitle").toString();
        const QString clipOffHint = window->property("emptyHint").toString();
        check(clipOffTitle != blankShotTitle && clipOffHint != blankShotHint && !clipOffTitle.contains(u"jt"_s),
            u"#921: clipboardOff screenshot history explains why it is empty (got: %1 | %2)"_s.arg(clipOffTitle, clipOffHint));
        saveGrab(window, output.filePath(u"keyword-scope-shot-clip-off.png"_s));

        reason = u"paused"_s;
        launcher.refreshScreenshots();
        settled();
        const QString pausedTitle = window->property("emptyTitle").toString();
        check(pausedTitle != blankShotTitle && pausedTitle != clipOffTitle && !pausedTitle.contains(u"jt"_s),
            u"#921: paused screenshot history explains clipboard is paused (got: %1)"_s.arg(pausedTitle));

        reason = u"screenshotsOff"_s;
        launcher.refreshScreenshots();
        settled();
        const QString shotsOffTitle = window->property("emptyTitle").toString();
        check(shotsOffTitle != blankShotTitle && shotsOffTitle != clipOffTitle && !shotsOffTitle.contains(u"jt"_s),
            u"#921: screenshotsOff screenshot history explains recording is off (got: %1)"_s.arg(shotsOffTitle));
        saveGrab(window, output.filePath(u"keyword-scope-shot-off.png"_s));

        reason.clear();
        launcher.setQuery(u"jt 发票"_s);
        settled();
        const QString missShotTitle = window->property("emptyTitle").toString();
        check(launcher.screenshotMode() && launcher.results()->count() == 0 && missShotTitle.contains(u"发票"_s)
                && !missShotTitle.contains(u"jt"_s),
            u"#921: screenshot history miss quotes only the search words, not the keyword (got: %1)"_s.arg(missShotTitle));

        launcher.setQuery(u"empty "_s);
        settled();
        const QString blankPluginTitle = window->property("emptyTitle").toString();
        check(launcher.pluginKeyword() == u"empty" && launcher.results()->count() == 0
                && window->property("showEmptyState").toBool() && !blankPluginTitle.contains(u"empty"_s),
            u"#921: empty plugin keyword list does not claim the keyword itself was not found (got: %1)"_s.arg(blankPluginTitle));

        fakeShots.push_back({1, {}, u"示例截图文字"_s, 1280, 720, QDateTime::currentMSecsSinceEpoch()});
        launcher.setPanel(true);
        launcher.chooseScope(Launcher::Files);
        launcher.setQuery(u"jt "_s);
        settled();
        check(launcher.screenshotMode() && launcher.results()->count() == 1,
            u"#921: screenshot history keyword \"jt \" works in the search panel's Files scope"_s);
        launcher.setPanel(false);
        launcher.setScope(Launcher::All);
        launcher.setScreenshots({}, {});
    }
    launcher.setQuery({});
    settled();
    window->hide();
    launcher.setPluginHost(nullptr);
    say(u"keyword scope: %1"_s.arg(passed ? u"all checks passed"_s : u"FAILED"_s));
    return passed;
}

} // namespace ws::preview

#pragma optimize("", on)
