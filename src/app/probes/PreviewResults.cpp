// --preview-results: the result rows, the home page, the content pane.
#include "Preview.h"
#include "PreviewParts.h"
#include "UiLanguage.h"
#include "miniz.h"
#include "WebFavorites.h"
#include "PreviewInteractionProbe.h"
#include "NavigationProbe.h"
#include "ForegroundMemoryProbe.h"
#include "MenuFirstFrameProbe.h"
#include "ForegroundUseProbe.h"
#include "IdleOpenProbe.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "ClipScrollBench.h"
#include "ArchivePreviewProbe.h"
#include "AudioPreviewProbe.h"
#include "HexPreviewProbe.h"
#include "ContentPaneProbe.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "AiSettings.h"
#include "App.h"
#include "Clipboard.h"
#include "DiagnosticLog.h"
#include "AppCatalog.h"
#include "History.h"
#include "IndexService.h"
#include "Onboarding.h"
#include "Launcher.h"
#include "Placement.h"
#include "SystemCatalog.h"
#include "TrayPrograms.h"
#include "platform/WindowSearch.h"
#include "CommandLine.h"
#include "FileIconProvider.h"
#include "PluginSettings.h"
#include "ResultModel.h"
#include "ThumbnailProvider.h"
#include "ClipThumbnailProvider.h"
#include "Settings.h"
#include "SettingsSyncFiles.h"
#include "SystemTheme.h"
#include "Switches.h"
#include "WindowFrame.h"
#include "DropPie.h"
#include "FolderMenu.h"
#include "Query.h"
#include "Host.h"
#include "Merge.h"
#include "Version.h"
#include "PdfPreviewProbe.h"
#include "Secrets.h"
#include "platform/SiteIcons.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Shell.h"
#include "platform/TaskbarSearch.h"
#include "platform/WindowEffects.h"
#include "platform/VolumeNotifier.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QEventLoop>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QtMath>
#include <QTimer>
#include <QTime>
#include <QTranslator>

#include <windows.h>
#include <dbt.h>
#include <winioctl.h>
#include <tlhelp32.h>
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
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <optional>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

namespace {

// --apps-grid (GitHub #296): 应用 as the settings bring it, with this PC's own
// apps: the tab last among the scopes and gone with the setting, the grid in
// place of the rows, the strip's three choices, words typed matched as 全部
// matches apps, the star, and the keys along the tiles.
// --tray-app-row: 全部 search row for a tray-resident app with a hidden main
// window (GitHub #859): single row with inline pill, New Instance button,
// Enter/Shift+Enter footer hints and context menu; tray-only helper stays plain.
bool checkTrayAppRow(QQmlEngine* qmlEngine, const QDir& output, int width)
{
    keepWindowsUnseen();
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition)
            qWarning().noquote() << u"tray app row: "_s + reason;
    };
    QTemporaryDir temporary;
    IndexService::Options options;
    options.content.enabled = false;
    IndexService index(temporary.path(), options);
    AppCatalog apps;
    AppInfo wechat;
    wechat.name = u"微信"_s;
    wechat.id = u"Weixin"_s;
    wechat.target = u"D:\\SoftInstall\\Weixin\\Weixin.exe"_s;
    wechat.kind = AppKind::Desktop;
    wechat.elevatable = true;
    wechat.prepare();
    AppInfo helper;
    helper.name = u"Google Chrome"_s;
    helper.id = u"Chrome"_s;
    helper.target = u"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"_s;
    helper.kind = AppKind::Desktop;
    helper.elevatable = true;
    helper.prepare();
    apps.setApps(std::make_shared<const AppList>(AppList {wechat, helper}));
    SystemCatalog places;
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    SearchEngine search(&index, &apps, &places);
    const QString stateFile = temporary.filePath(u"state.ini"_s);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setFavorites(&favorites);
    launcher.setSwitches(nullptr, stateFile);
    launcher.setSearchWindows(true);
    launcher.setTrayPrograms([](const AppList& list, const SearchResults&) {
        std::vector<tray::TrayApp> found;
        for (std::size_t i = 0; i < list.size(); ++i) {
            const QString target = list[i].target.toLower();
            if (target.endsWith(u"\\weixin.exe"_s) || list[i].id == u"Weixin"_s)
                found.push_back({i, {target}, true});
            else if (target.endsWith(u"\\chrome.exe"_s) || list[i].id == u"Chrome"_s)
                found.push_back({i, {target}, false});
        }
        return found;
    });
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(stateFile, u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) {
        qWarning().noquote() << component.errorString();
        return false;
    }
    window->create();
    if (width > 0)
        window->setWidth(width);
    launcher.setWindow(window);
    window->show();
    // Do not call handleShown(false) which triggers m_apps->refresh() and replaces
    // our isolated AppCatalog with this PC's Start Menu; trigger search + tray scan directly.
    launcher.setQuery(u"wx"_s);
    const auto waitFor = [&](const std::function<bool()>& done, int limit = 5000) {
        QElapsedTimer waited;
        waited.start();
        while (!done() && waited.elapsed() < limit)
            pump(20);
        settle(window, 2);
        return done();
    };
    waitFor([&] {
        return launcher.results()->count() > 0
            && launcher.results()->data(launcher.results()->index(0), ResultModel::TrayResultRole).toBool();
    });
    settle(window, 4);

    check(launcher.results()->count() == 1, u"single WeChat row (no duplicate): "_s + QString::number(launcher.results()->count()));
    const QModelIndex first = launcher.results()->index(0);
    check(launcher.results()->data(first, ResultModel::TrayResultRole).toBool(), u"WeChat row is marked inTray"_s);
    launcher.chooseRow(0);
    settle(window, 4);

    const QVariantMap hints = launcher.keyHints();
    check(hints.value(u"enter"_s).toString() == Launcher::tr("唤起窗口"), u"footer Enter hint says 唤起窗口: "_s + hints.value(u"enter"_s).toString());
    check(hints.value(u"secondKeys"_s).toString() == u"Shift+Enter"_s, u"footer secondKeys is Shift+Enter"_s);
    check(hints.value(u"second"_s).toString() == Launcher::tr("新开一个"), u"footer second hint says 新开一个: "_s + hints.value(u"second"_s).toString());

    const QVariantList menu = launcher.menuItems(0);
    check(menu.size() >= 2
            && menu[0].toMap().value(u"text"_s).toString() == Launcher::tr("唤起窗口")
            && menu[1].toMap().value(u"text"_s).toString() == Launcher::tr("新开一个")
            && menu[1].toMap().value(u"shortcut"_s).toString() == u"Shift+Enter"_s,
        u"context menu offers 唤起窗口 + 新开一个"_s);

    auto* row0 = visualNamed(window->contentItem(), u"resultRow-0"_s);
    auto* tag = row0 ? visualNamed(row0, u"emptyTag"_s) : nullptr;
    auto* launchBtn = row0 ? visualNamed(row0, u"launchNewAction"_s) : nullptr;
    check(tag && tag->isVisible(), u"tray pill tag is visible"_s);
    check(launchBtn && launchBtn->isVisible(), u"inline launch-new button is visible"_s);
    if (tag && launchBtn) {
        const QRectF tagRect(tag->mapToScene(QPointF(0, 0)), QSizeF(tag->width(), tag->height()));
        const QRectF btnRect(launchBtn->mapToScene(QPointF(0, 0)), QSizeF(launchBtn->width(), launchBtn->height()));
        check(!tagRect.intersects(btnRect), u"tray pill and inline button do not overlap"_s);
    }
    check(saveGrab(window, output.filePath(u"tray-app-row.png"_s)), u"render tray-app-row"_s);

    // Tray-only helper without a hidden main window (Chrome background mode) must stay untouched.
    launcher.setQuery(u"chrome"_s);
    waitFor([&] {
        return launcher.results()->count() > 0
            && launcher.results()->data(launcher.results()->index(0), ResultModel::NameRole).toString() == u"Google Chrome"_s;
    });
    settle(window, 4);
    check(!launcher.results()->data(launcher.results()->index(0), ResultModel::TrayResultRole).toBool(),
        u"tray-only helper without hidden main window is NOT marked inTray"_s);
    check(launcher.keyHints().value(u"enter"_s).toString() == Launcher::tr("打开"),
        u"tray-only helper keeps Enter=打开"_s);

    window->hide();
    return ok;
}

bool checkAppsGrid(QQmlEngine* qmlEngine, const QDir& output)
{
    keepWindowsUnseen(); // its Placement brings it onto the screen, under the PC's own pointer
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition)
            qWarning().noquote() << u"apps grid: "_s + reason;
    };
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    std::stop_source stop;
    apps.setApps(std::make_shared<const AppList>(loadInstalledApps(stop.get_token())));
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    SearchEngine search(&index, &apps, &places);
    const QString stateFile = temporary.filePath(u"state.ini"_s);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setFavorites(&favorites);
    launcher.setSwitches(nullptr, stateFile);
    launcher.setContentOptions(true, {u"txt"_s}, ContentSizeLimits {}, false, false);
    Settings settings;
    settings.fileTypes = Settings::defaultFileTypes();
    launcher.setFileTypes(settings.namedFileTypes());
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(stateFile, u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    settle(window);
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}) {
        QKeyEvent event(QEvent::KeyPress, code, modifiers);
        QCoreApplication::sendEvent(window, &event);
        settle(window, 2);
    };
    const auto count = [&] { return launcher.results()->count(); };
    const auto name = [&](int row) { return launcher.results()->data(launcher.results()->index(row), ResultModel::NameRole).toString(); };
    const auto favorite = [&](int row) { return launcher.results()->data(launcher.results()->index(row), ResultModel::FavoriteRole).toBool(); };
    auto* tabs = visualNamed(window->contentItem(), u"searchScopeTabs"_s);
    auto* grid = visualNamed(window->contentItem(), u"appsGrid"_s);
    auto* strip = visualNamed(window->contentItem(), u"searchTypeStrip"_s);
    auto* field = visualNamed(window->contentItem(), u"searchField"_s);
    check(tabs && grid && strip && field, u"the production tabs, grid, strip and field"_s);
    if (!tabs || !grid || !strip || !field)
        return false;
    field->forceActiveFocus();

    // Off, as it comes: no tab, Tab never reaches it, and it cannot be set.
    check(tabs->property("labels").toList().size() == 3, u"without the setting there are not three tabs"_s);
    launcher.setScope(Launcher::Apps);
    check(launcher.scope() == Launcher::All, u"应用 could be chosen without its tab"_s);
    for (int i = 0; i < 3; ++i)
        launcher.cycleScope(1);
    check(launcher.scope() == Launcher::All, u"Tab did not go 全部, 文件, 内容 and back without the tab"_s);

    launcher.setAppsTab(true);
    settle(window);
    check(tabs->property("labels").toList().size() == 4
              && tabs->property("labels").toList().last().toString() == QCoreApplication::translate("ScopeTabs", "应用"),
        u"应用 is not the fourth and last tab"_s);
    launcher.cycleScope(-1); // Shift+Tab from 全部
    settle(window, 6);
    check(launcher.scope() == Launcher::Apps && tabs->property("current").toInt() == 3, u"Shift+Tab from 全部 is not 应用, shown current"_s);
    check(grid->isVisible() && window->property("view").value<QObject*>() == grid, u"the grid is not the window's view"_s);
    check(strip->property("shown").toBool() && strip->property("apps").toBool() && strip->property("chips").toList().size() == 4,
        u"the strip does not show the apps' four choices"_s);
    const QList<int> counts = launcher.appCounts();
    say(u"apps: %1 frequent, %2 favorites, %3 in all; %4 columns"_s.arg(counts.value(0)).arg(counts.value(1)).arg(counts.value(2))
            .arg(grid->property("columns").toInt()));
    check(counts.value(2) > 10, u"this PC's apps were not read"_s);
    check(launcher.appsView() == Launcher::FrequentApps && count() == counts.value(0), u"常用 does not list the frequent apps"_s);
    check(saveGrab(window, output.filePath(u"apps-frequent.png"_s)), u"render 常用"_s);

    key(Qt::Key_Tab, Qt::ControlModifier);
    check(launcher.appsView() == Launcher::FavoriteApps && count() == 0, u"Ctrl+Tab did not go on to an empty 收藏"_s);
    check(saveGrab(window, output.filePath(u"apps-favorites-empty.png"_s)), u"render 收藏, empty"_s);
    key(Qt::Key_Tab, Qt::ControlModifier);
    check(launcher.appsView() == Launcher::AllApps && count() == counts.value(2), u"全部 does not list every app"_s);
    check(QSettings(stateFile, QSettings::IniFormat).value(u"Search/AppsView"_s).toString() == u"all", u"the strip's choice was not kept"_s);
    check(grid->property("count").toInt() == count() && grid->property("currentIndex").toInt() == 0, u"the grid's tiles are not the rows, the first current"_s);
    settle(window, 8);
    check(saveGrab(window, output.filePath(u"apps-all.png"_s)), u"render 全部"_s);

    // The keys along the tiles: nothing typed, so ← → move too (wrapping at ends,
    // and Home/End jump to the first/last tile; GitHub #756).
    const int columns = grid->property("columns").toInt();
    const int totalApps = grid->property("count").toInt();
    if (totalApps >= 2) {
        key(Qt::Key_Left);
        check(grid->property("currentIndex").toInt() == totalApps - 1, u"#756: ← from first app did not wrap to last"_s);
        key(Qt::Key_Right);
        check(grid->property("currentIndex").toInt() == 0, u"#756: → from last app did not wrap to first"_s);
        key(Qt::Key_End);
        check(grid->property("currentIndex").toInt() == totalApps - 1, u"#756: End did not jump to last app"_s);
        key(Qt::Key_Home);
        check(grid->property("currentIndex").toInt() == 0, u"#756: Home did not jump to first app"_s);
    }
    key(Qt::Key_Right);
    check(grid->property("currentIndex").toInt() == 1, u"→ did not go to the second tile"_s);
    key(Qt::Key_Down);
    check(grid->property("currentIndex").toInt() == 1 + columns, u"↓ did not go one row of tiles down"_s);
    key(Qt::Key_Left);
    check(grid->property("currentIndex").toInt() == columns, u"← did not go one tile back"_s);
    key(Qt::Key_Up);
    check(grid->property("currentIndex").toInt() == 0, u"↑ did not go one row of tiles up"_s);
    key(Qt::Key_PageDown);
    const int paged = grid->property("currentIndex").toInt();
    check(paged > 0 && paged % columns == 0, u"Page Down did not go whole rows down (%1)"_s.arg(paged));
    check(grid->property("contentY").toReal() > 0, u"the grid did not scroll to the current tile"_s);
    check(saveGrab(window, output.filePath(u"apps-all-paged.png"_s)), u"render a page down"_s);

    // Another scope and back: the tiles are the same ones, not made again, and the
    // list of rows makes none of the apps (both were, 32 ms at each change to 应用).
    grid->setProperty("currentIndex", 0);
    settle(window, 2);
    const auto tileAt = [&](int index) {
        QQuickItem* tile = nullptr;
        QMetaObject::invokeMethod(grid, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, tile), index);
        return QPointer<QQuickItem>(tile);
    };
    const QList<QPointer<QQuickItem>> made {tileAt(0), tileAt(1), tileAt(columns), tileAt(columns * 3 + 1)};
    check(std::ranges::all_of(made, [](const auto& tile) { return tile; }), u"the first rows of tiles were not made"_s);
    auto* list = visualNamed(window->contentItem(), u"launcherResults"_s);
    check(list && list->property("count").toInt() == 0, u"the list of rows took the apps too"_s);
    for (const Launcher::Scope other : {Launcher::Content, Launcher::All}) {
        launcher.setScope(other);
        settle(window, 4);
        check(!grid->isVisible() && list->property("count").toInt() == count(), u"the next scope's rows are not in the list"_s);
        launcher.setScope(Launcher::Apps);
        settle(window, 4);
        check(grid->isVisible() && list->property("count").toInt() == 0 && grid->property("count").toInt() == totalApps, u"the apps did not come back"_s);
        check(made == QList<QPointer<QQuickItem>> {tileAt(0), tileAt(1), tileAt(columns), tileAt(columns * 3 + 1)}, u"the tiles were made again"_s);
    }

    const auto waitFor = [&](const std::function<bool()>& done, int limit = 5000) {
        QElapsedTimer waited;
        waited.start();
        while (!done() && waited.elapsed() < limit)
            pump(20);
        settle(window, 2);
        return done();
    };
    // The rows follow a change of the favorites at most once a second (Launcher::searchFor).
    const auto starred = [&](int favorites) { return waitFor([&] { return launcher.appCounts().value(1) == favorites; }, 3000); };

    // The mouse: the tile under it, its star, a click on each.
    auto* star = visualNamed(window->contentItem(), u"appsGridStar"_s);
    // No event loop between a move and what is looked at or clicked: Windows, whose pointer is
    // elsewhere, has the window told that the mouse left it.
    const auto hover = [&](QPointF at) {
        for (const QPointF step : {at - QPointF(3, 3), at})
            qt_handleMouseEvent(window, step, window->mapToGlobal(step), Qt::NoButton, Qt::NoButton, QEvent::MouseMove, Qt::NoModifier, 0);
    };
    // A click on the star, and only there: anywhere else on a tile it would start the app on this PC.
    const auto clickStar = [&](QQuickItem* tile) {
        const QPointF at = tile->mapToScene({tile->width() - 16, 16});
        hover(at);
        if (!star || !star->isVisible() || QLineF(star->mapToScene({12, 12}), at).length() > 0.01)
            return false;
        systemMouse(window, QEvent::MouseButtonPress, at);
        systemMouse(window, QEvent::MouseButtonRelease, at);
        return true;
    };
    auto* under = visualNamed(window->contentItem(), u"appsGridHover"_s);
    check(star && under && !star->isVisible() && !under->isVisible(), u"a star or a hover with no mouse on a tile"_s);
    if (star && under && made.at(2)) {
        QQuickItem* second = made.at(2); // the first tile of the second line
        hover(second->mapToScene({second->width() / 2, second->height() / 2}));
        const auto isAt = [&](QQuickItem* item, QPointF place) {
            const QPointF at = item->mapToItem(second, QPointF());
            say(u"%1 at %2, %3 in its tile"_s.arg(item->objectName()).arg(at.x()).arg(at.y()));
            return item->isVisible() && QLineF(at, place).length() < 0.01;
        };
        check(isAt(under, {2, 2}), u"the hover is not on the tile under the mouse"_s);
        check(isAt(star, {second->width() - 28, 4}), u"the star is not at that tile's corner"_s);
        check(saveGrab(window, output.filePath(u"apps-hover.png"_s)), u"render the hovered tile"_s);
        for (const QPointF edge : {QPointF(1, 1), QPointF(second->width() - 1, 1), QPointF(1, second->height() - 1), QPointF(second->width() - 1, second->height() - 1)}) {
            hover(second->mapToScene(edge));
            check(grid->property("pointed").value<QQuickItem*>() == second, u"at %1, %2 in a tile the mouse is on another one"_s.arg(edge.x()).arg(edge.y()));
        }
        // A name cut off: its tip is asked for; one that fits has none.
        for (int i = 0; i < 2 * columns; ++i) {
            QQuickItem* tile = tileAt(i);
            const auto* label = tile ? tile->property("label").value<QQuickItem*>() : nullptr;
            if (!label)
                continue;
            hover(tile->mapToScene({tile->width() / 2, 40}));
            check((grid->property("tipped").value<QQuickItem*>() == tile) == label->property("truncated").toBool(), u"tile %1's tip is not for a name cut off"_s.arg(i));
        }
        // The wheel over a tile: a line of tiles a notch.
        const auto wheel = [&](int angle) {
            const qreal before = grid->property("contentY").toReal();
            const QPointF at = second->mapToScene({second->width() / 2, 40});
            QWheelEvent event(at, window->mapToGlobal(at), {}, {0, angle}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(window, &event);
            settle(window, 2);
            return grid->property("contentY").toReal() - before;
        };
        check(qFuzzyCompare(wheel(-120), second->height()) && qFuzzyCompare(wheel(120), -second->height()), u"a notch of the wheel does not move the grid by a line of tiles"_s);
        check(clickStar(second), u"the star went as the mouse came onto it"_s);
        check(starred(1) && favorite(columns), u"a click on the star did not make the tile's app a favorite"_s);
        check(saveGrab(window, output.filePath(u"apps-hover-star.png"_s)), u"render the star clicked"_s);
        launcher.trigger(columns, Launcher::RemoveFavorite);
        check(starred(0) && !favorite(columns), u"the star did not go from the app"_s);
        hover({4, 4});
        check(!star->isVisible() && !under->isVisible(), u"the hover stayed as the mouse left"_s);
        // A right click, its menu on that tile (a left one would start the app here).
        const QPointF middle = second->mapToScene({second->width() / 2, second->height() / 2});
        qt_handleMouseEvent(window, middle, window->mapToGlobal(middle), Qt::RightButton, Qt::RightButton, QEvent::MouseButtonPress, Qt::NoModifier, 5000);
        qt_handleMouseEvent(window, middle, window->mapToGlobal(middle), Qt::NoButton, Qt::RightButton, QEvent::MouseButtonRelease, Qt::NoModifier, 5050);
        settle(window, 2);
        check(window->property("menuOpen").toBool() && grid->property("currentIndex").toInt() == columns, u"a right click did not open the menu of the tile under it"_s);
        QMetaObject::invokeMethod(window, "closeContextMenu", Q_ARG(QVariant, false));
        settle(window, 2);
    }

    // The star: the row's own favorite action.
    grid->setProperty("currentIndex", 0);
    const QString starredApp = name(0);
    launcher.trigger(0, Launcher::AddFavorite);
    check(starred(1) && favorite(0), u"the star did not make the first app a favorite"_s);
    launcher.setAppsView(Launcher::FavoriteApps);
    settle(window, 4);
    check(count() == 1 && name(0) == starredApp && favorite(0), u"收藏 does not list the starred app"_s);
    check(saveGrab(window, output.filePath(u"apps-favorites.png"_s)), u"render 收藏"_s);
    auto* area = visualNamed(window->contentItem(), u"appsGridArea"_s);
    if (QQuickItem* only = tileAt(0); only && area) {
        // A finger's tap, with no mouse over the tile: on the star that shows, for the star. Asked, not tapped.
        hover({4, 4});
        const auto forStar = [&](QPointF inTile) {
            const QPointF at = only->mapToItem(area, inTile);
            bool yes = false;
            QMetaObject::invokeMethod(area, "onStar", Q_RETURN_ARG(bool, yes), Q_ARG(QVariant, (QVariantMap {{u"x"_s, at.x()}, {u"y"_s, at.y()}})));
            return yes;
        };
        check(forStar({only->width() - 16, 16}) && !forStar({only->width() / 2, 40}), u"a tap on a favorite's star is not the star's"_s);
        check(clickStar(only), u"收藏's tile has no star under the mouse"_s); // clicked: gone from here
    }
    check(starred(0) && count() == 0, u"the star taken away, the app is still in 收藏"_s);

    // Words typed: as 全部 finds apps, among the ones chosen.
    launcher.setAppsView(Launcher::AllApps);
    launcher.setQuery(u"jsq"_s);
    settle(window, 4);
    say(u"jsq: %1 tile(s), first \"%2\""_s.arg(count()).arg(count() > 0 ? name(0) : QString()));
    check(count() > 0 && count() < counts.value(2), u"the pinyin initials jsq did not narrow the apps"_s);
    check(saveGrab(window, output.filePath(u"apps-typed.png"_s)), u"render the typed search"_s);
    // To a scope whose rows are still to come: the tiles stay until they are in,
    // never as rows of the list; with no tile there is nothing to keep.
    const auto leave = [&](Launcher::Scope next, bool tilesStay) {
        launcher.setScope(next);
        const bool waits = launcher.results()->count() > 0 && launcher.rowsAreApps();
        check(grid->isVisible() == waits && (!waits || list->property("count").toInt() == 0) && (tilesStay || !waits),
            u"the apps were shown as rows on the way to another scope"_s);
        settle(window, 4);
        check(!grid->isVisible() && !launcher.rowsAreApps() && list->property("count").toInt() == count(), u"the tiles stayed over the next scope's rows"_s);
        launcher.setScope(Launcher::Apps);
        settle(window, 4);
        check(grid->isVisible() && grid->property("count").toInt() == count(), u"typed, the apps did not come back"_s);
    };
    leave(Launcher::All, true);
    leave(Launcher::Content, true);
    // What Windows lists the software under, not what its shortcuts are called
    // (said, not checked: it is this PC's own software).
    for (const QString& typed : {u"microsoft office"_s, u"office ltsc"_s, u"visio"_s, u"blender foundation"_s}) {
        launcher.setQuery(typed);
        settle(window, 4);
        QStringList found;
        for (int i = 0; i < qMin(count(), 6); ++i)
            found.append(name(i));
        say(u"%1: %2 tile(s): %3"_s.arg(typed).arg(count()).arg(found.join(u", "_s)));
    }
    launcher.setQuery(u"zzzqqqxxx"_s);
    settle(window, 4);
    check(count() == 0 && !window->property("showEmptyState").toBool(), u"nothing found is not the grid's own line alone"_s);
    check(saveGrab(window, output.filePath(u"apps-none.png"_s)), u"render nothing found"_s);
    leave(Launcher::Content, false);
    launcher.setQuery({});
    settle(window, 4);
    check(count() == counts.value(2), u"the words gone, the apps are not all back"_s);

    // 运行: the windows open now as tiles (this probe's own are not among
    // them), no star on them, narrowed by the words typed; kept as the choice.
    // The apps in the tray are this probe's own to say (none, to begin with):
    // what this PC runs in its tray is not something to test by.
    std::mutex trayLock; // the launcher asks from a thread of its own
    std::vector<std::size_t> inTray;
    const Launcher::TrayPrograms fromProbe = [&](const AppList&, const SearchResults&) {
        const std::scoped_lock hold(trayLock);
        std::vector<tray::TrayApp> apps;
        for (const std::size_t i : inTray)
            apps.push_back({i, {}});
        return apps;
    };
    launcher.setTrayPrograms(fromProbe);
    const auto setInTray = [&](std::vector<std::size_t> apps) {
        const std::scoped_lock hold(trayLock);
        inTray = std::move(apps);
    };
    launcher.setAppsView(Launcher::RunningApps);
    settle(window, 6);
    const int running = launcher.appCounts().value(Launcher::RunningApps);
    say(u"运行: %1 window(s), first \"%2\""_s.arg(running).arg(count() > 0 ? name(0) : QString()));
    check(running > 0 && count() == running, u"运行 does not list the open windows"_s);
    check(count() == 0 || launcher.results()->data(launcher.results()->index(0), ResultModel::WindowResultRole).toBool(),
        u"运行's tiles are not windows"_s);
    check(QSettings(stateFile, QSettings::IniFormat).value(u"Search/AppsView"_s).toString() == u"running", u"运行 was not kept as the choice"_s);
    check(saveGrab(window, output.filePath(u"apps-running.png"_s)), u"render 运行"_s);
    grid->setProperty("currentIndex", qMin(1, count() - 1));
    pump(1700); // past a tick: the same windows are not laid out again
    check(grid->property("currentIndex").toInt() == qMin(1, count() - 1), u"运行's tick took the selection back to the first tile"_s);
    launcher.setQuery(u"zzzqqqxxx"_s);
    settle(window, 4);
    check(count() == 0, u"words no window has still list windows"_s);
    // Not running, not here: it says where such a program is (GitHub #738).
    auto* none = visualNamed(window->contentItem(), u"appsEmptyText"_s);
    check(none && none->isVisible()
            && none->property("text").toString()
                == QCoreApplication::translate("Main", "没有正在运行的程序叫这个名字。没打开的程序，到“全部”里找"),
        u"运行 with nothing of that name does not point at 全部"_s);
    check(saveGrab(window, output.filePath(u"apps-running-none.png"_s)), u"render 运行 with nothing found"_s);
    launcher.setQuery({});
    settle(window, 4);

    // An app running in the tray has no window to switch to (GitHub #738): it is a tile
    // after the windows, marked, named like any app, counted, and Enter would start it.
    const std::shared_ptr<const AppList> installed = apps.apps();
    std::size_t kept = 0;
    while (kept < installed->size() && (*installed)[kept].auxiliary)
        ++kept;
    check(kept < installed->size(), u"no app to keep in the tray"_s);
    if (kept < installed->size()) {
        const QString keptName = (*installed)[kept].name;
        const int windows = count();
        const auto trayRole = [&](int row) { return launcher.results()->data(launcher.results()->index(row), ResultModel::TrayResultRole).toBool(); };
        setInTray({kept});
        launcher.setTrayPrograms(fromProbe); // asked afresh, not by the answer kept
        launcher.setAppsView(Launcher::AllApps);
        launcher.setAppsView(Launcher::RunningApps);
        waitFor([&] { return count() == windows + 1; }); // the answer comes from its thread
        say(u"运行 with %1 in the tray: %2 tile(s) after %3 window(s)"_s.arg(keptName).arg(count()).arg(windows));
        check(count() == windows + 1 && name(windows) == keptName && trayRole(windows), u"运行 does not list the app in the tray after the windows"_s);
        check(windows == 0 || (!trayRole(0) && launcher.results()->data(launcher.results()->index(0), ResultModel::WindowResultRole).toBool()),
            u"a window's tile is marked as one in the tray"_s);
        check(launcher.appCounts().value(Launcher::RunningApps) == windows + 1, u"运行's count leaves out the app in the tray"_s);
        check(saveGrab(window, output.filePath(u"apps-running-tray.png"_s)), u"render 运行 with an app in the tray"_s);
        launcher.setQuery(keptName);
        settle(window, 4);
        bool found = false;
        for (int i = 0; i < count(); ++i)
            found = found || (trayRole(i) && name(i) == keptName);
        check(found, u"the app in the tray is not found by its name in 运行"_s);
        launcher.setQuery({});
        settle(window, 4);
        // The tick follows it: gone from the tray, gone from the grid; and not asked again for nothing.
        grid->setProperty("currentIndex", count() - 1);
        pump(1700);
        check(count() == windows + 1 && grid->property("currentIndex").toInt() == count() - 1,
            u"运行's tick laid the same apps out again"_s);
        setInTray({});
        check(waitFor([&] { return count() == windows; }), u"运行 still lists an app that left the tray"_s);
    }
    { // the real thing, on this PC (said, not checked: it is this PC's own tray)
        const SearchResults windows = windowsearch::snapshot(windowsearch::Own::Included);
        std::vector<tray::TrayApp> real = tray::running(*installed, windows); // the first reads the registry
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 20; ++i)
            real = tray::running(*installed, windows);
        QStringList names;
        for (const tray::TrayApp& inTray : real)
            names.append((*installed)[inTray.app].name);
        const tray::Registered known = tray::registered();
        say(u"tray::running on this PC: %1 app(s) (%2) of %3 remembered tray program(s), %4 ms a scan"_s.arg(real.size())
                .arg(names.join(u", "_s)).arg(known.programs.size()).arg(timer.nsecsElapsed() / 20.0 / 1000000.0, 0, 'f', 2));
        // And through the launcher with nothing of the probe's own in it: what the scan found is in the grid.
        launcher.setTrayPrograms({});
        launcher.setAppsView(Launcher::AllApps);
        launcher.setAppsView(Launcher::RunningApps);
        const auto tilesInTray = [&] {
            QStringList shown;
            for (int i = 0; i < count(); ++i) {
                if (launcher.results()->data(launcher.results()->index(i), ResultModel::TrayResultRole).toBool())
                    shown.append(name(i));
            }
            return shown;
        };
        waitFor([&] { return tilesInTray().size() == static_cast<qsizetype>(real.size()); });
        say(u"运行 through the real scan: %1 tile(s) in the tray (%2)"_s.arg(tilesInTray().size()).arg(tilesInTray().join(u", "_s)));
        check(tilesInTray().size() == static_cast<qsizetype>(real.size()), u"运行 does not show the apps the real scan found in the tray"_s);
    }
    key(Qt::Key_Tab, Qt::ControlModifier);
    check(launcher.appsView() == Launcher::FrequentApps, u"Ctrl+Tab from 运行 is not 常用"_s);
    // 常用 context menu offers 不在常用应用里显示 and hides the app immediately.
    if (count() > 0) {
        const QString hiddenName = name(0);
        const QVariantList freqMenu = launcher.menuItems(0);
        const bool hasHide = std::ranges::any_of(freqMenu, [](const QVariant& v) {
            return v.toMap().value(u"action"_s).toInt() == Launcher::HideFrequentApp;
        });
        check(hasHide, u"常用 context menu does not offer 不在常用应用里显示"_s);
        const int beforeFreq = count();
        launcher.trigger(0, Launcher::HideFrequentApp);
        settle(window, 4);
        check(count() == beforeFreq - 1 && !launcher.homeAppsHidden().isEmpty(),
            u"不在常用应用里显示 did not remove the app from 常用 (%1)"_s.arg(hiddenName));
        launcher.setHomeAppsHidden({});
        settle(window, 4);
    }
    // 运行 window context menu offers 关闭窗口 (checked without closing any live desktop window).
    launcher.setAppsView(Launcher::RunningApps);
    settle(window, 4);
    if (count() > 0 && launcher.results()->data(launcher.results()->index(0), ResultModel::WindowResultRole).toBool()) {
        const QVariantList winMenu = launcher.menuItems(0);
        const bool hasClose = std::ranges::any_of(winMenu, [](const QVariant& v) {
            return v.toMap().value(u"action"_s).toInt() == Launcher::CloseWindow;
        });
        check(hasClose, u"运行 window context menu does not offer 关闭窗口"_s);
    }

    launcher.setAppsView(Launcher::AllApps);
    settle(window, 4);

    // Whole-row grid height: bottom row labels must never be sliced in half.
    const int tileH = grid->property("tileHeight").toInt();
    const int gridInner = qRound(grid->height()) - 8;
    check(tileH >= 96 && gridInner > 0 && (gridInner % tileH) == 0,
        u"appsGrid height (%1) is not aligned to whole tile rows (tileHeight=%2)"_s.arg(grid->height()).arg(tileH));

    // Multi-select is disabled in apps grid (Shift+arrows and Ctrl+A keep single selection).
    grid->setProperty("currentIndex", 0);
    settle(window, 2);
    key(Qt::Key_Right, Qt::ShiftModifier);
    check(launcher.results()->selectedCount() == 0 && grid->property("currentIndex").toInt() == 1,
        u"Shift+Right in apps grid created multi-selection"_s);
    key(Qt::Key_A, Qt::ControlModifier);
    check(launcher.results()->selectedCount() == 0, u"Ctrl+A in apps grid selected multiple apps"_s);

    // TypeStrip right-side count & manage portable apps button.
    auto* stripCount = visualNamed(window->contentItem(), u"appsStripCount"_s);
    auto* stripManage = visualNamed(window->contentItem(), u"appsStripManage"_s);
    check(stripCount && stripManage && stripManage->isVisible(), u"apps strip count or manage button missing"_s);
    int userAppsAsked = 0;
    QObject::connect(&launcher, &Launcher::userAppsSettingsRequested, window, [&] { ++userAppsAsked; });
    if (stripManage) {
        const QPointF at = stripManage->mapToScene({stripManage->width() / 2, stripManage->height() / 2});
        systemMouse(window, QEvent::MouseButtonPress, at);
        systemMouse(window, QEvent::MouseButtonRelease, at);
        settle(window, 2);
        check(userAppsAsked == 1, u"clicking apps strip manage button did not emit userAppsSettingsRequested"_s);
    }

    // A–Z / # index rail in 全部: visible, jumps accurately on click, hides while typing.
    auto* rail = visualNamed(window->contentItem(), u"appsLetterRail"_s);
    const QVariantList letters = launcher.appLetters();
    check(rail && rail->isVisible() && letters.size() == 27, u"apps A–Z index rail not shown in 全部"_s);
    int jumpBucket = -1;
    for (int i = 10; i < letters.size(); ++i) {
        if (letters[i].toMap().value(u"index"_s).toInt() > columns * 2) {
            jumpBucket = i;
            break;
        }
    }
    if (rail && jumpBucket >= 0) {
        const QVariantMap bucket = letters[jumpBucket].toMap();
        const QString letter = bucket.value(u"letter"_s).toString();
        const int targetIndex = bucket.value(u"index"_s).toInt();
        auto* slot = visualNamed(rail, u"appsLetterSlot_"_s + letter);
        check(slot != nullptr, u"letter slot %1 not found"_s.arg(letter));
        if (slot) {
            const QPointF pt = slot->mapToScene({slot->width() / 2, slot->height() / 2});
            systemMouse(window, QEvent::MouseButtonPress, pt);
            systemMouse(window, QEvent::MouseButtonRelease, pt);
            settle(window, 4);
            check(grid->property("currentIndex").toInt() == targetIndex && grid->property("contentY").toReal() > 0
                      && rail->property("activeLetter").toString() == letter,
                u"clicking letter %1 did not jump to index %2 (at %3, rail=%4)"_s
                    .arg(letter).arg(targetIndex).arg(grid->property("currentIndex").toInt()).arg(rail->property("activeLetter").toString()));
            check(saveGrab(window, output.filePath(u"apps-all-rail.png"_s)), u"render 全部 jumped via A–Z rail"_s);
        }
        launcher.setQuery(u"a"_s);
        settle(window, 4);
        check(!rail->isVisible(), u"A–Z rail stayed visible while typing a search query"_s);
        launcher.setQuery({});
        settle(window, 4);
    }

    // F2 alias rename box on a tile must be comfortably wide (>= 220 px) and stay inside the window.
    grid->setProperty("currentIndex", 0);
    settle(window, 2);
    key(Qt::Key_F2);
    auto* renameBox = visualNamed(window->contentItem(), u"renameBox"_s);
    if (renameBox && renameBox->isVisible()) {
        check(renameBox->width() >= 220 && renameBox->x() >= 0 && renameBox->x() + renameBox->width() <= window->width(),
            u"F2 alias box on app tile is too narrow or out of bounds (x=%1, w=%2, win=%3)"_s
                .arg(renameBox->x()).arg(renameBox->width()).arg(window->width()));
        check(saveGrab(window, output.filePath(u"apps-rename.png"_s)), u"render F2 alias box in apps grid"_s);
        key(Qt::Key_Escape);
        settle(window, 2);
    }

    // 收藏 view: favorite groups strip + filtering + Alt+Left/Right reordering.
    if (totalApps >= 3) {
        const QString gWork = favorites.addGroup(u"办公"_s);
        const QString gTools = favorites.addGroup(u"工具"_s);
        launcher.trigger(0, Launcher::AddFavorite);
        launcher.trigger(1, Launcher::AddFavorite);
        launcher.trigger(2, Launcher::AddFavorite);
        check(starred(3), u"could not star 3 apps for favorite group/reorder checks"_s);
        const QString p0 = launcher.results()->data(launcher.results()->index(0), ResultModel::PathRole).toString();
        const QString p1 = launcher.results()->data(launcher.results()->index(1), ResultModel::PathRole).toString();
        const QString p2 = launcher.results()->data(launcher.results()->index(2), ResultModel::PathRole).toString();
        favorites.setItemGroup(p0, gWork);
        favorites.setItemGroup(p1, gWork);
        favorites.setItemGroup(p2, gTools);
        launcher.setAppsView(Launcher::FavoriteApps);
        settle(window, 6);
        auto* favGroupBar = visualNamed(window->contentItem(), u"appFavoriteGroupsBar"_s);
        check(favGroupBar && favGroupBar->isVisible() && count() == 3,
            u"收藏 favorite group bar not shown or wrong count (%1)"_s.arg(count()));
        check(saveGrab(window, output.filePath(u"apps-favorites-groups.png"_s)), u"render 收藏 with group strip"_s);
        // Alt+Right moves the first favorite app to index 1.
        grid->setProperty("currentIndex", 0);
        settle(window, 2);
        const QString before0 = name(0);
        const QString before1 = name(1);
        key(Qt::Key_Right, Qt::AltModifier);
        settle(window, 4);
        check(grid->property("currentIndex").toInt() == 1 && name(0) == before1 && name(1) == before0,
            u"Alt+Right did not reorder favorite app tiles"_s);
        key(Qt::Key_Left, Qt::AltModifier);
        settle(window, 4);
        check(grid->property("currentIndex").toInt() == 0 && name(0) == before0 && name(1) == before1,
            u"Alt+Left did not move favorite app tile back"_s);
        // Group filtering in 收藏.
        launcher.setAppFavoriteGroup(gTools);
        settle(window, 4);
        check(count() == 1, u"filtering 收藏 by group did not show 1 app (got %1)"_s.arg(count()));
        launcher.setAppFavoriteGroup({});
        favorites.removeGroup(gWork);
        favorites.removeGroup(gTools);
        favorites.removeAll({p0, p1, p2});
        launcher.setAppsView(Launcher::AllApps);
        settle(window, 4);
    }

    // Narrow window layout check (minimum supported width ~520 px).
    const int origWidth = window->width();
    window->setWidth(520);
    settle(window, 6);
    check(grid->property("columns").toInt() >= 3 && (!rail || !rail->isVisible() || rail->x() >= 480),
        u"narrow window apps grid layout broke (cols=%1)"_s.arg(grid->property("columns").toInt()));
    check(saveGrab(window, output.filePath(u"apps-narrow.png"_s)), u"render narrow apps grid"_s);
    window->setWidth(origWidth);
    settle(window, 4);

    // The panel has no grid: 应用 gives way to 全部 there, and is back with the box.
    launcher.setPanel(true);
    settle(window, 6);
    check(launcher.scope() == Launcher::All && !launcher.appsTab(), u"应用 stayed in the panel"_s);
    launcher.setPanel(false);
    settle(window, 6);
    check(launcher.scope() == Launcher::Apps, u"应用 did not come back with the box"_s);
    launcher.cycleScope(1);
    check(launcher.scope() == Launcher::All, u"Tab from 应用 is not 全部"_s);
    launcher.setScope(Launcher::Apps);
    launcher.setAppsTab(false);
    settle(window, 4);
    check(launcher.scope() == Launcher::All && tabs->property("labels").toList().size() == 3 && !grid->isVisible(),
        u"the setting off, 应用 is still there"_s);
    QElapsedTimer settling;
    settling.start();
    while (launcher.searching() && settling.elapsed() < 2000)
        pump(10);
    launcher.setSwitches(nullptr, {});
    return ok;
}

// --icon-stand-in: a row whose icon Windows keeps waiting (its lookup held
// here as a shell call that does not come back holds it) shows what it is, a
// program's glyph, where its icon will be, not a hole; the other rows have
// their icons meanwhile; the icon takes the glyph's place the moment it is
// there. Programs of Windows' own stand for the user's apps.
std::atomic<bool> g_iconHeld {false};
QString g_iconHeldOf; // the path whose icon is held, set before any lookup

bool checkIconStandIn(QQmlEngine* qmlEngine, const QDir& output)
{
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition)
            qWarning().noquote() << u"icon stand-in: "_s + reason;
    };
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    const QString windows = QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s));
    const auto program = [&](const QString& name, const QString& file) {
        AppInfo app;
        app.name = name;
        app.id = app.target = windows + u'\\' + file;
        app.portable = true; // opened by its path, its icon the file's
        app.prepare();
        return app;
    };
    const AppList list {program(u"记事本"_s, u"System32\\notepad.exe"_s), program(u"记事清理"_s, u"System32\\cleanmgr.exe"_s),
        program(u"记事计算"_s, u"System32\\charmap.exe"_s)};
    apps.setApps(std::make_shared<const AppList>(list));
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    SearchEngine search(&index, &apps, &places);
    const QString stateFile = temporary.filePath(u"state.ini"_s);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setFavorites(&favorites);
    launcher.setSwitches(nullptr, stateFile);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(stateFile, u"Launcher"_s);
    WindowFrame frame(false);

    g_iconHeldOf = FileIconProvider::iconUrl(list[0].target, false).section(u'/', -1); // the address's last part
    g_iconHeld = true;
    FileIconProvider::setLoadHook([](const QString& id) {
        while (g_iconHeld.load() && id.endsWith(g_iconHeldOf))
            ::Sleep(5);
    });
    const auto letGo = qScopeGuard([] {
        g_iconHeld = false;
        FileIconProvider::setLoadHook(nullptr);
    });

    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    settle(window);

    // Every row's icon slot with its Image and, where one was made, its stand-in.
    struct Slot { QQuickItem* slot; QQuickItem* image; QQuickItem* standIn; };
    const auto iconSlots = [&] {
        std::vector<Slot> found;
        std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
            if (item->objectName() == u"resultIcon" && item->isVisible()) {
                Slot slot {item, nullptr, nullptr};
                for (QQuickItem* child : item->childItems()) {
                    if (QString::fromLatin1(child->metaObject()->className()).startsWith(u"QQuickImage") && !slot.image)
                        slot.image = child;
                    if (QQuickItem* glyph = visualNamed(child, u"iconStandIn"_s))
                        slot.standIn = glyph;
                }
                found.push_back(slot);
                return;
            }
            for (QQuickItem* child : item->childItems())
                walk(child);
        };
        walk(window->contentItem());
        std::ranges::sort(found, {}, [](const Slot& s) { return s.slot->mapToScene(QPointF()).y(); });
        return found;
    };
    constexpr int kReady = 1, kLoading = 2; // Image.status

    launcher.setQuery(u"记事"_s);
    settle(window, 2);
    check(launcher.results()->count() == 3, u"%1 rows for the three programs"_s.arg(launcher.results()->count()));
    std::vector<Slot> rows = iconSlots();
    check(rows.size() == 3 && rows[0].image && rows[1].image && rows[2].image, u"the rows' icons were not found"_s);
    if (rows.size() != 3 || !rows[0].image)
        return false;
    check(rows[0].image->property("status").toInt() == kLoading, u"the first row's icon is not held"_s);
    pump(900); // later than any icon that is only slow to start
    settle(window, 1);
    rows = iconSlots();
    check(rows[0].standIn && rows[0].standIn->isVisible(), u"the row whose icon is held shows no stand-in"_s);
    if (rows[0].standIn) {
        const QPointF glyph = rows[0].standIn->mapToItem(rows[0].slot, QPointF(rows[0].standIn->width() / 2, rows[0].standIn->height() / 2));
        say(u"stand-in %1 px in a %2 px slot, its middle at %3, %4"_s.arg(rows[0].standIn->width()).arg(rows[0].slot->width())
                .arg(glyph.x()).arg(glyph.y()));
        check(rows[0].standIn->width() == 24 && qAbs(glyph.x() - 16) <= 0.5 && qAbs(glyph.y() - 16) <= 0.5,
            u"the stand-in is not 24 px in the middle of the slot"_s);
    }
    for (int row = 1; row < 3; ++row)
        check(rows[row].image->property("status").toInt() == kReady && !rows[row].standIn,
            u"row %1 does not simply have its icon"_s.arg(row + 1));
    check(saveGrab(window, output.filePath(u"icon-stand-in-held.png"_s)), u"render the held icon"_s);

    g_iconHeld = false;
    pump(300);
    settle(window, 1);
    rows = iconSlots();
    check(rows.size() == 3 && rows[0].image->property("status").toInt() == kReady && !rows[0].standIn,
        u"the icon did not take the stand-in's place when it came"_s);
    check(saveGrab(window, output.filePath(u"icon-stand-in-back.png"_s)), u"render the icon back"_s);
    return ok;
}

// --home-apps: the row of apps in the box opened from the taskbar, with
// programs of Windows' own standing for the user's apps. Those opened most;
// the row's menu by a right click, its ⋯ and the Menu key; one app taken out
// of it and the next moving up; the favorite apps instead, the line that says
// there is none yet, one unfavorited from the row; no row; the choices handed
// on for the settings to keep. No app is ever opened: nothing here clicks a
// tile with the left button or presses Enter on one.
bool checkHomeApps(QQmlEngine* qmlEngine, const QDir& output, bool placeholder)
{
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition)
            qWarning().noquote() << u"home apps: "_s + reason;
    };
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    const QString windows = QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s));
    const auto program = [&](const QString& name, const QString& file) {
        AppInfo app;
        app.name = name;
        app.id = app.target = windows + u'\\' + file;
        app.portable = true; // opened by its path, its icon the file's
        app.prepare();
        return app;
    };
    const AppList list = placeholder ? AppList{} : AppList {program(u"记事本"_s, u"System32\\notepad.exe"_s),
        program(u"Windows PowerShell ISE"_s, u"System32\\WindowsPowerShell\\v1.0\\powershell_ise.exe"_s),
        program(u"文件资源管理器"_s, u"explorer.exe"_s), program(u"命令提示符"_s, u"System32\\cmd.exe"_s),
        program(u"注册表编辑器"_s, u"regedit.exe"_s), program(u"任务管理器"_s, u"System32\\Taskmgr.exe"_s),
        program(u"字符映射表"_s, u"System32\\charmap.exe"_s), program(u"磁盘清理"_s, u"System32\\cleanmgr.exe"_s)};
    apps.setApps(std::make_shared<const AppList>(list));
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (std::size_t i = 0; i < list.size(); ++i) { // the first opened most, and so on down
        for (std::size_t n = i; n < list.size(); ++n)
            history.record(list[i].launchPath(), now - 60'000 * static_cast<qint64>(n + 1));
    }
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    SearchEngine search(&index, &apps, &places);
    const QString stateFile = temporary.filePath(u"state.ini"_s);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setFavorites(&favorites);
    launcher.setSwitches(nullptr, stateFile);
    launcher.setRecordHistory(true);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(now), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(stateFile, u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    if (placeholder) {
        const auto app = QCoreApplication::applicationDirPath();
        const auto id = u"winshun.yiyan"_s;
        // test.ps1 builds the program without staging the whole library.
        const auto root = temporary.filePath(u"plugins"_s);
        const auto folder = root + u'/' + id;
        if (!QDir().mkpath(folder)
            || !QFile::copy(app + u"/generated/winshun.yiyan.json"_s, folder + u"/plugin.json"_s)
            || !QFile::copy(app + u"/WinShunYiyan.exe"_s, folder + u"/WinShunYiyan.exe"_s))
            return false;
        plugin::Host host({.userPluginDir = root,
            .runnerExe = QDir::toNativeSeparators(app + u"/WinShunPluginHost.exe"_s),
            .appDir = app, .version = QStringLiteral(WINSHUN_VERSION)});
        host.catalog().scan();
        host.setEnabled(id, true);
        launcher.setPluginHost(&host);
        host.setPluginSettings(id, {{u"format"_s, u"{date} {weekday} · {time}"_s}});
        host.preload();
        showOffScreen(window);
        launcher.handleShown(true);
        settle(window);
        window->setWidth(640);
        const auto wait = [&](auto ready) {
            QElapsedTimer elapsed;
            elapsed.start();
            while (!ready() && elapsed.elapsed() < 5000)
                pump(20);
            settle(window);
            return ready();
        };
        check(wait([&] { return launcher.pluginPlaceholder().contains(u':'); }), u"clock missing"_s);
        auto* hint = visualNamed(window->contentItem(), u"launcherPlaceholder"_s);
        check(hint && hint->isVisible() && hint->property("text").toString() == launcher.pluginPlaceholder()
                && !hint->property("truncated").toBool(), u"clock not shown in full"_s);
        check(window->grabWindow().save(output.filePath(u"clock.png"_s)), u"clock screenshot"_s);
        launcher.setQuery(u"WinShun"_s);
        settle(window);
        check(hint && !hint->isVisible(), u"hint overlaps input"_s);
        launcher.setQuery({});
        host.setPluginSettings(id, {{u"format"_s, u"{quote}"_s}, {u"lines"_s, u"<b>Win顺</b>"_s}});
        check(wait([&] { return launcher.pluginPlaceholder() == u"<b>Win顺</b>"; }), u"settings change"_s);
        host.setEnabled(id, false);
        settle(window);
        check(launcher.pluginPlaceholder().isEmpty() && hint && hint->isVisible()
                && !hint->property("text").toString().contains(u"<b>"), u"disabled provider"_s);
        launcher.handleHidden();
        launcher.setPluginHost(nullptr);
        host.shutdown(false);
        return ok;
    }
    // The row shows only in the box standing on the taskbar, which Placement
    // keeps there: on the screen, then, but unseen and taking no click.
    window->setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
    window->setProperty("_q_showWithoutActivating", true);
    window->setOpacity(0);
    std::optional<taskbar::Spot> spot = taskbar::locate(false);
    if (!spot) { // no taskbar here: one along the bottom of the main screen
        const QRect screen = QGuiApplication::primaryScreen()->geometry();
        const qreal ratio = QGuiApplication::primaryScreen()->devicePixelRatio();
        const QPoint corner = screen.topLeft();
        const LONG right = corner.x() + qRound(screen.width() * ratio);
        const LONG bottom = corner.y() + qRound(screen.height() * ratio);
        spot = taskbar::Spot {RECT {corner.x(), bottom - qRound(48 * ratio), right, bottom}, taskbar::Edge::Bottom,
            POINT {(corner.x() + right) / 2, bottom - qRound(24 * ratio)}};
    }
    placement.attachTaskbar(*spot);
    window->show();
    launcher.handleShown(true); // not this PC's apps read in place of the ones above, nor Windows' record of the ones started
    settle(window);

    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}) {
        QKeyEvent event(QEvent::KeyPress, code, modifiers);
        QCoreApplication::sendEvent(window, &event);
        settle(window, 2);
    };
    const auto mouse = [&](QQuickItem* item, Qt::MouseButton button) {
        if (!item)
            return;
        const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), button, button, {});
        QCoreApplication::sendEvent(window, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), button, {}, {});
        QCoreApplication::sendEvent(window, &release);
        settle(window, 2);
    };
    const auto named = [&](const QString& name) { return visualNamed(window->contentItem(), name); };
    const auto shown = [&] {
        QStringList names;
        for (const QVariant& app : launcher.frequentApps())
            names.append(app.toMap().value(u"name"_s).toString());
        return names;
    };
    const auto names = [&](std::initializer_list<int> order) {
        QStringList out;
        for (const int i : order)
            out.append(list[static_cast<std::size_t>(i)].name);
        return out;
    };
    const auto home = [&] { return window->property("showHome").toBool(); };
    const auto homeIndex = [&] { return window->property("homeIndex").toInt(); };
    const auto heading = [&] {
        QQuickItem* text = named(u"homeAppsHeading"_s);
        return text && text->isVisible() ? text->property("text").toString() : QString();
    };
    // The row's menu: its entries' words (— for a line), and the entry of an action.
    const auto menu = [&]() -> QQuickWindow* { return qobject_cast<QQuickWindow*>(window->property("contextMenu").value<QObject*>()); };
    const auto menuOpen = [&] { return window->property("menuOpen").toBool(); };
    // An entry as its action's number, ✓ before the one that is on (the words are the language's).
    QStringList texts; // of the menu read last, to say
    const auto on = [](Launcher::HomeAction action) { return u"✓"_s + QString::number(action); };
    const auto entry = [](Launcher::HomeAction action) { return QString::number(action); };
    const auto entries = [&] {
        QStringList words;
        texts.clear();
        if (QQuickWindow* m = menu(); m && menuOpen()) {
            for (const QVariant& entry : m->property("entries").toList()) {
                const QVariantMap e = entry.toMap();
                words.append(e.value(u"separator"_s).toBool() ? u"—"_s
                        : (e.value(u"checked"_s).toBool() ? u"✓"_s : QString()) + QString::number(e.value(u"action"_s).toInt()));
                texts.append(e.value(u"text"_s).toString());
            }
        }
        return words;
    };
    const auto entryOf = [&](Launcher::HomeAction action) {
        const QVariantList all = menu() ? menu()->property("entries").toList() : QVariantList();
        for (qsizetype i = 0; i < all.size(); ++i) {
            const QVariantMap e = all[i].toMap();
            if (!e.value(u"separator"_s).toBool() && e.value(u"action"_s).toInt() == action)
                return static_cast<int>(i);
        }
        return -1;
    };
    const auto choose = [&](Launcher::HomeAction action) {
        const int at = entryOf(action);
        if (!menuOpen() || at < 0)
            return false;
        QMetaObject::invokeMethod(menu(), "activate", Q_ARG(QVariant, at));
        settle(window, 3);
        return true;
    };
    QStringList kept; // what the settings would be handed
    QObject::connect(&launcher, &Launcher::homeAppsChanged, window, [&] { kept.append(QString::number(launcher.homeApps())); });
    int settingsAsked = 0;
    QObject::connect(&launcher, &Launcher::homeAppsSettingsRequested, window, [&] { ++settingsAsked; });

    QQuickItem* field = named(u"searchField"_s);
    QQuickItem* more = named(u"homeAppsMore"_s);
    check(field && more, u"the production field and the row's ⋯"_s);
    if (!field || !more)
        return false;
    field->forceActiveFocus();
    QMetaObject::invokeMethod(window, "prewarmMenus"); // the menu's window made, unseen: to stay so when it opens
    settle(window, 2);
    if (QQuickWindow* m = menu())
        m->setOpacity(0);

    // As it comes: the six opened most, in that order, under 常用应用.
    say(u"window %1x%2 at the taskbar %3, opacity %4; row: %5"_s.arg(window->width()).arg(window->height())
            .arg(placement.atTaskbar()).arg(window->opacity()).arg(shown().join(u", "_s)));
    check(placement.atTaskbar() && home(), u"the box on the taskbar does not show the row"_s);
    const QString frequentHeading = heading(); // 常用应用
    check(launcher.homeApps() == Launcher::FrequentHome && !frequentHeading.isEmpty(), u"the row has no heading"_s);
    check(shown() == names({0, 1, 2, 3, 4, 5}), u"the row is not the six apps opened most: %1"_s.arg(shown().join(u", "_s)));
    QQuickItem* first = named(u"homeApp-0"_s);
    QQuickItem* last = named(u"homeApp-5"_s);
    check(first && last && !named(u"homeApp-6"_s), u"six tiles"_s);
    if (!first || !last)
        return false;
    {
        // The ⋯ on the heading's line, its right edge 12 off the window's, clear of the tiles.
        const QRectF button = more->mapRectToScene(QRectF(0, 0, more->width(), more->height()));
        const QRectF tile = last->mapRectToScene(QRectF(0, 0, last->width(), last->height()));
        const QQuickItem* line = more->parentItem();
        const QRectF lineBox = line->mapRectToScene(QRectF(0, 0, line->width(), line->height()));
        say(u"⋯ at %1,%2 %3x%4; heading line %5..%6; tiles from %7; window %8 wide"_s.arg(button.x()).arg(button.y()).arg(button.width())
                .arg(button.height()).arg(lineBox.top()).arg(lineBox.bottom()).arg(tile.top()).arg(window->width()));
        check(qAbs(button.right() - (window->width() - 12)) < 0.01 && qAbs(button.center().y() - lineBox.center().y()) <= 0.5
                && button.bottom() <= tile.top() + 0.01 && tile.right() <= window->width(),
            u"the ⋯ is not on the heading's line at the right, clear of the tiles"_s);
    }
    check(saveGrab(window, output.filePath(u"home-frequent.png"_s)), u"render the row"_s);

    // ↑ from the first row goes to the row, → along it; ←/→ wrap and Home/End jump (#756);
    // the Menu key there is the app's menu.
    key(Qt::Key_Up);
    const int freqCount = static_cast<int>(launcher.frequentApps().size());
    if (freqCount >= 2) {
        key(Qt::Key_Left);
        check(homeIndex() == freqCount - 1, u"#756: ← on home apps did not wrap to last (%1)"_s.arg(homeIndex()));
        key(Qt::Key_Right);
        check(homeIndex() == 0, u"#756: → on home apps did not wrap to first (%1)"_s.arg(homeIndex()));
        key(Qt::Key_End);
        check(homeIndex() == freqCount - 1, u"#756: End on home apps did not jump to last (%1)"_s.arg(homeIndex()));
        key(Qt::Key_Home);
        check(homeIndex() == 0, u"#756: Home on home apps did not jump to first (%1)"_s.arg(homeIndex()));
    }
    key(Qt::Key_Right);
    check(homeIndex() == 1, u"↑ then → is not the second app (%1)"_s.arg(homeIndex()));
    key(Qt::Key_O, Qt::ControlModifier); // the menu's own key
    check(menuOpen() && entries().size() == 9, u"Ctrl+O on an app did not open its menu"_s);
    key(Qt::Key_Escape);
    check(!menuOpen() && homeIndex() == 1, u"Esc did not close the menu and leave the keyboard on the app"_s);
    emit launcher.contextMenuKeyPressed(false); // the Menu key, as App hands it on
    settle(window, 2);
    check(entries() == QStringList({entry(Launcher::HomeOpen), entry(Launcher::HomeHide), entry(Launcher::HomeHotkey), u"—"_s, on(Launcher::HomeShowFrequent),
                         entry(Launcher::HomeShowFavorites), entry(Launcher::HomeShowNone), u"—"_s, entry(Launcher::HomeSettings)}),
        u"the Menu key on an app did not open its menu: %1"_s.arg(entries().join(u' ')));
    say(u"menu of an app: %1"_s.arg(texts.join(u" | "_s)));
    if (QQuickWindow* m = menu(); m && menuOpen()) {
        say(u"menu window %1x%2, opacity %3"_s.arg(m->width()).arg(m->height()).arg(m->opacity()));
        check(saveGrab(m, output.filePath(u"home-menu-app.png"_s)), u"render the app's menu"_s);
    }
    check(saveGrab(window, output.filePath(u"home-keyboard.png"_s)), u"render the keyboard on the row"_s);
    // ↓ to 不在常用应用里显示, and Enter only if that is where it is: never on 打开.
    key(Qt::Key_Down);
    const int highlighted = menu() ? menu()->property("highlighted").toInt() : -1;
    check(highlighted == entryOf(Launcher::HomeHide) && highlighted > 0, u"↓ in the menu is not on 不在常用应用里显示 (%1)"_s.arg(highlighted));
    if (highlighted == entryOf(Launcher::HomeHide) && highlighted > 0)
        key(Qt::Key_Return);
    else
        key(Qt::Key_Escape);
    check(!menuOpen(), u"the menu stayed open"_s);
    check(launcher.homeAppsHidden() == QStringList {list[1].launchPath()}, u"the second app was not taken out of the row"_s);
    check(shown() == names({0, 2, 3, 4, 5, 6}), u"the next app did not move up: %1"_s.arg(shown().join(u", "_s)));
    check(launcher.statusText().contains(list[1].name) && homeIndex() == 1, u"taking it out is not said, or the keyboard left the row (%1, %2)"_s
            .arg(launcher.statusText()).arg(homeIndex()));
    say(u"said: %1"_s.arg(launcher.statusText()));
    check(saveGrab(window, output.filePath(u"home-hidden-one.png"_s)), u"render the row without it"_s);
    key(Qt::Key_Down);
    check(homeIndex() == -1, u"↓ did not leave the row"_s);

    // A right click on an app: the same menu, for that one; Esc closes it. On
    // the heading's line, and from the ⋯: the row's alone.
    first = named(u"homeApp-0"_s);
    mouse(first, Qt::RightButton);
    check(entries().value(0) == entry(Launcher::HomeOpen) && entries().size() == 9 && window->property("homeMenuIndex").toInt() == 0,
        u"a right click on an app is not its menu: %1"_s.arg(entries().join(u' ')));
    // 设置全局快捷键 there (GitHub #678): recorded under the app, kept with it.
    check(choose(Launcher::HomeHotkey), u"设置全局快捷键 could not be chosen"_s);
    QQuickItem* hotkeyBox = named(u"rowHotkeyBox"_s);
    check(hotkeyBox && hotkeyBox->isVisible() && launcher.recordingHotkey()
            && hotkeyBox->y() + hotkeyBox->height() <= window->height(),
        u"the box does not record under the app"_s);
    check(saveGrab(window, output.filePath(u"home-hotkey.png"_s)), u"render the box under the app"_s);
    const QString hotkeyFor = launcher.frequentApps().value(0).toMap().value(u"name"_s).toString();
    key(Qt::Key_F9, Qt::ControlModifier);
    const auto withKeys = std::ranges::find(favorites.items(), hotkeyFor, &Favorite::name);
    check(hotkeyBox && !hotkeyBox->isVisible() && withKeys != favorites.items().end() && withKeys->hotkey == u"Ctrl+F9",
        u"the app's keys are not kept (%1)"_s.arg(launcher.statusText()));
    if (withKeys != favorites.items().end())
        favorites.remove(withKeys->path); // the rest of the check counts the favorites
    settle(window);
    mouse(named(u"homeApp-0"_s), Qt::RightButton);
    key(Qt::Key_Escape);
    check(!menuOpen(), u"Esc did not close the menu"_s);
    mouse(more->parentItem(), Qt::RightButton);
    check(entries() == QStringList({on(Launcher::HomeShowFrequent), entry(Launcher::HomeShowFavorites), entry(Launcher::HomeShowNone), u"—"_s,
                         entry(Launcher::HomeSettings)}),
        u"a right click on the heading's line is not the row's menu: %1"_s.arg(entries().join(u' ')));
    key(Qt::Key_Escape);
    mouse(more, Qt::LeftButton);
    check(entries().size() == 5 && window->property("homeMenuIndex").toInt() == -1, u"the ⋯ did not open the row's menu"_s);
    if (QQuickWindow* m = menu(); m && menuOpen())
        check(saveGrab(m, output.filePath(u"home-menu-row.png"_s)), u"render the row's menu"_s);

    // 显示收藏的应用, and none yet: the row stays, with how one gets there; the keyboard has nowhere to go in it.
    check(choose(Launcher::HomeShowFavorites), u"显示收藏的应用 could not be chosen"_s);
    check(launcher.homeApps() == Launcher::FavoriteHome && shown().isEmpty() && home() && !heading().isEmpty() && heading() != frequentHeading,
        u"the favorite apps, none yet: the row is gone or not headed so (%1)"_s.arg(heading()));
    QQuickItem* empty = named(u"homeAppsEmpty"_s);
    check(empty && empty->isVisible() && !empty->property("truncated").toBool(), u"the line on how to get one is not there, or cut"_s);
    key(Qt::Key_Up);
    check(homeIndex() == -1, u"↑ went to a row with no app"_s);
    check(saveGrab(window, output.filePath(u"home-favorites-empty.png"_s)), u"render the favorite apps, none"_s);

    // Three favorites, in the favorites' order; the one taken out of the ones opened most is among them all the same.
    for (const int i : {6, 1, 3}) {
        Favorite favorite;
        favorite.kind = Favorite::Kind::App;
        favorite.path = list[static_cast<std::size_t>(i)].launchPath();
        favorite.name = list[static_cast<std::size_t>(i)].name;
        favorites.add(favorite);
    }
    settle(window, 3);
    check(shown() == names({6, 1, 3}) && empty && !empty->isVisible(),
        u"the row is not the favorite apps in their order: %1"_s.arg(shown().join(u", "_s)));
    check(saveGrab(window, output.filePath(u"home-favorites.png"_s)), u"render the favorite apps"_s);
    mouse(named(u"homeApp-1"_s), Qt::RightButton);
    check(entries().value(1) == entry(Launcher::HomeUnfavorite) && entries().value(5) == on(Launcher::HomeShowFavorites),
        u"a favorite app's menu: %1"_s.arg(entries().join(u' ')));
    check(choose(Launcher::HomeUnfavorite), u"从收藏夹移除 could not be chosen"_s);
    check(shown() == names({6, 3}) && favorites.items().size() == 2, u"the app unfavorited is still in the row: %1"_s.arg(shown().join(u", "_s)));
    launcher.setRecordHistory(false); // the user's own choice: kept without the history
    settle(window, 2);
    check(shown() == names({6, 3}), u"the favorite apps went with the history"_s);
    launcher.setRecordHistory(true);

    // Words typed: no row; gone again, it is back.
    launcher.setQuery(u"zz"_s);
    settle(window, 3);
    check(!home(), u"the row stayed over what was typed"_s);
    launcher.setQuery({});
    settle(window, 3);
    check(home(), u"the row did not come back"_s);

    // 设置… asks for the settings' row; 不显示这一行: gone, and said where it comes back.
    mouse(more, Qt::LeftButton);
    check(choose(Launcher::HomeSettings) && settingsAsked == 1, u"设置… did not ask for the settings"_s);
    mouse(more, Qt::LeftButton);
    const QString saidBefore = launcher.statusText();
    check(choose(Launcher::HomeShowNone), u"不显示这一行 could not be chosen"_s);
    check(launcher.homeApps() == Launcher::NoHome && !home() && shown().isEmpty() && launcher.statusText() != saidBefore
            && !launcher.statusText().isEmpty(),
        u"不显示这一行 left the row, or does not say where it comes back (%1)"_s.arg(launcher.statusText()));
    say(u"said: %1"_s.arg(launcher.statusText()));
    check(saveGrab(window, output.filePath(u"home-none.png"_s)), u"render no row"_s);

    // Back from the settings: the ones opened most, still without the one taken out; restored, all six as at first.
    launcher.setHomeApps(Launcher::FrequentHome);
    settle(window, 3);
    check(home() && shown() == names({0, 2, 3, 4, 5, 6}), u"back to the ones opened most: %1"_s.arg(shown().join(u", "_s)));
    launcher.setHomeAppsHidden({});
    settle(window, 3);
    check(shown() == names({0, 1, 2, 3, 4, 5}), u"restored, the app is not back: %1"_s.arg(shown().join(u", "_s)));
    check(kept == QStringList({u"1"_s, u"2"_s, u"0"_s}), u"the choices were not handed on for the settings: %1"_s.arg(kept.join(u' ')));
    say(u"window opacity at the end %1"_s.arg(window->opacity()));

    QElapsedTimer settling;
    settling.start();
    while (launcher.searching() && settling.elapsed() < 2000)
        pump(10);
    window->hide();
    launcher.setSwitches(nullptr, {});
    return ok;
}

// The tip of the footer's order chips (GitHub #576). A click on a chip takes
// it down, and it stays down while the pointer rests there; it does not ride
// with a footer that moves as the list above it comes or goes; and with no
// rows, the footer right under the search box, it is shown under the window,
// not over the box. Real Main.qml and Launcher over a made-up index.
bool checkFooterTip(QQmlEngine* qmlEngine, const QDir& output, int width)
{
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition)
            qWarning().noquote() << "footer tip:" << reason;
    };
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const auto root = files->addRoot(QDir::toNativeSeparators(temporary.path()).toStdString());
        for (int i = 1; i <= 12; ++i) {
            const QString name = u"编号_%1"_s.arg(i, 2, 10, QLatin1Char('0'));
            check(QDir(temporary.path()).mkdir(name), u"could not create isolated folder"_s);
            files->add(root, name.toStdString(), EntryFlag::Directory);
        }
    }
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    window->resize(width, 620);
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    launcher.setScope(Launcher::All);
    const auto query = [&](const QString& text) {
        launcher.setQuery(text);
        QElapsedTimer timer;
        timer.start();
        while (launcher.searching() && timer.elapsed() < 3000)
            pump(10);
        check(!launcher.searching(), u"the search did not settle"_s);
    };
    query(u"编号"_s);
    settle(window);
    auto* footer = visualNamed(window->contentItem(), u"launcherFooter"_s);
    auto* order = footer ? visualNamed(footer, u"footerOrder"_s) : nullptr;
    auto* tip = footer ? footer->findChild<QObject*>(u"footerTip"_s) : nullptr;
    if (!footer || !order || !tip) {
        check(false, u"the footer, its chips or their tip is missing"_s);
        return false;
    }
    const auto shown = [&] { return tip->property("shown").toBool(); };
    const auto detached = [&] { return tip->property("detached").toBool(); };
    const auto footerTop = [&] { return footer->mapToScene({0, 0}).y(); };
    const qreal boxEnd = footer->property("tipTop").toReal();
    const auto moveTo = [&](QPointF at) {
        QMouseEvent move(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &move);
    };
    // Over the chip a `share` of the way along the chips.
    const auto chip = [&](qreal share) { return order->mapToScene({order->width() * share, order->height() / 2}); };
    const auto away = [&] {
        moveTo(QPointF(window->width() - 4, 4));
        pump(400); // past the tip's linger and fade
    };
    const auto click = [&](QPointF at) {
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
        QCoreApplication::sendEvent(window, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
        QCoreApplication::sendEvent(window, &release);
    };

    // Rows above the footer: the tip in the window, over the chips.
    check(boxEnd > 20 && footerTop() > boxEnd + 100, u"rows: the list is not between the box and the footer"_s);
    moveTo(chip(0.45));
    pump(600);
    settle(window, 1);
    {
        auto* bubble = tip->property("bubble").value<QQuickItem*>();
        const qreal top = tip->property("bubbleY").toReal();
        check(shown() && !detached() && bubble, u"rows: resting on the chips brings no tip in the window"_s);
        check(bubble && top >= boxEnd && top + bubble->height() <= footerTop() + order->y(),
            u"rows: the tip is not between the search box and the chips"_s);
        check(saveGrab(window, output.filePath(u"footer-tip-rows.png"_s)), u"rows: the window did not render"_s);
    }
    click(chip(0.45)); // 最新
    pump(40);
    check(launcher.sort() == Launcher::NewestFirst, u"rows: the click did not choose the second chip"_s);
    check(!shown(), u"rows: the tip stayed up after the click"_s);
    pump(800);
    check(!shown(), u"rows: the tip came back while the pointer rested on the chip clicked"_s);
    away();
    moveTo(chip(0.45));
    pump(600);
    check(shown(), u"rows: the tip did not come back when the pointer came to the chips anew"_s);
    away();
    check(!shown(), u"rows: the tip stayed after the pointer left"_s);
    launcher.setSort(Launcher::BestMatch);

    // Nothing typed and nothing opened yet: the footer right under the box.
    query({});
    settle(window);
    pump(300);
    check(footer->isVisible() && order->isVisible(), u"start: no footer or no chips with nothing typed"_s);
    const qreal gap = footerTop() - boxEnd;
    check(gap >= 0 && gap < 30, u"start: the footer is not right under the search box (%1 px)"_s.arg(gap));
    moveTo(chip(0.75)); // 最近修改
    pump(600);
    settle(window, 1);
    auto* popup = tip->findChild<QQuickWindow*>(u"hoverTipWindow"_s);
    check(shown() && detached() && popup && popup->isVisible(), u"start: the tip is not in a window of its own"_s);
    if (popup) {
        check(popup->y() >= window->y() + window->height(), u"start: the tip's window lies over the launcher (y %1, launcher ends at %2)"_s
            .arg(popup->y()).arg(window->y() + window->height()));
        check(popup->y() - (window->y() + window->height()) <= 8, u"start: the tip's window is far from the launcher"_s);
        check(popup->flags().testFlag(Qt::WindowDoesNotAcceptFocus) && popup->flags().testFlag(Qt::WindowTransparentForInput),
            u"start: the tip's window takes the focus or the mouse"_s);
        check(saveGrab(popup, output.filePath(u"footer-tip-start.png"_s)), u"start: the tip did not render"_s);
    }
    check(saveGrab(window, output.filePath(u"footer-tip-start-window.png"_s)), u"start: the window did not render"_s);
    click(chip(0.75));
    pump(40);
    check(launcher.startList() == Launcher::RecentlyModified, u"start: the click did not choose 最近修改"_s);
    check(!shown(), u"start: the tip stayed up after the click"_s);
    pump(800);
    check(!shown(), u"start: the tip came back while the pointer rested on the chip clicked"_s);
    check(!popup || !popup->isVisible(), u"start: the tip's window stayed after the click"_s);

    // The tip up, and rows come (typed, or a start list that has some): the
    // footer goes down from under the pointer, and the tip does not go with it.
    away();
    moveTo(chip(0.75));
    pump(600);
    check(shown(), u"moved: no tip to begin with"_s);
    const qreal before = footerTop();
    launcher.setQuery(u"编号"_s);
    bool rode = false;
    QElapsedTimer watching;
    watching.start();
    while (watching.elapsed() < 1500) {
        settle(window, 1);
        if (footerTop() > before + 40 && shown())
            rode = true;
        pump(16);
    }
    check(footerTop() > before + 100, u"moved: the rows did not push the footer down"_s);
    check(!rode && !shown(), u"moved: the tip went along with the footer, away from the pointer"_s);
    check(tip->property("target").value<QObject*>() == nullptr, u"moved: the chips still count as pointed at"_s);
    check(saveGrab(window, output.filePath(u"footer-tip-moved.png"_s)), u"moved: the window did not render"_s);
    say(u"footer tip: down at a click, not riding with the footer, under the window when the footer is right under the box"_s);
    return ok;
}

// The footer while a plugin that joins ordinary searches is slow to answer
// (图片文字搜索 does: a content provider): its wait shows on the divider; the
// footer's words and key hints stay as they were. A "正在等 图片文字搜索…"
// there pushed Ctrl+Enter's hint out and back with each key typed. Real
// Main.qml, Launcher and plugin host, with a resident PowerShell plugin that
// answers 1.5 s late; nothing of the user's is touched.
// --pairing-keys uses the same isolated resident host to check the default
// action for a notification's single request with Enter and a row click.
bool checkResidentPlugin(QQmlEngine* qmlEngine, const QDir& output, int width, bool pairingKeys)
{
    bool ok = true;
    QStringList failures;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition) {
            failures.append(reason);
            qWarning().noquote() << "footer status:" << reason;
        }
    };
    QTemporaryDir temporary;
    const QString pluginFolder = temporary.filePath(u"plugins/test.slow"_s);
    QDir().mkpath(pluginFolder);
    {
        // Named as the one seen: the width of its name is what pushed the hints.
        QFile manifest(QDir(pluginFolder).filePath(u"plugin.json"_s));
        check(manifest.open(QIODevice::WriteOnly), u"could not write the fixture plugin"_s);
        manifest.write(R"({"manifest":1,"id":"test.slow","name":{"zh":"图片文字搜索","en":"Image text search"},"version":"1.0.0",
            "runtime":{"mode":"resident","program":"powershell","script":"main.ps1","timeoutMs":10000},
            "commands":[{"id":"find","keyword":"slowfind","title":"Slow","triggers":[{"regex":".+"}]}]})");
        QFile script(QDir(pluginFolder).filePath(u"main.ps1"_s));
        check(script.open(QIODevice::WriteOnly), u"could not write the fixture script"_s);
        script.write(R"([Console]::OutputEncoding = [Text.Encoding]::UTF8
[Console]::InputEncoding = [Text.Encoding]::UTF8
$in = [Console]::In
$out = [Console]::Out
function Send($m) { $m.jsonrpc = '2.0'; $out.WriteLine(($m | ConvertTo-Json -Compress -Depth 8)); $out.Flush() }
while ($null -ne ($line = $in.ReadLine())) {
    if ($line.Trim() -eq '') { continue }
    try { $m = $line | ConvertFrom-Json } catch { continue }
    switch ($m.method) {
        'initialize' { Send @{ id = $m.id; result = @{ protocolVersion = '1'; name = 'test.slow' } } }
        'query' {
            if ($m.params.text -eq 'pair #7') {
                $request = @{ id='pair-7'; title='Code 123 456'; subtitle='Compare the codes before agreeing'; data=@{pair=7}
                    actions=@(@{id='accept';title='Agree';key='Enter'},@{id='decline';title='Decline';key='Ctrl+Enter'}) }
                Send @{id=$m.id; result=@{items=@($request)}}
            } else { Start-Sleep -Milliseconds 1500; Send @{ id = $m.id; result = @{ items = @() } } }
        }
        'action' {
            $answer = $m.params.action + '-' + $m.params.item.data.pair
            Send @{id=$m.id; result=@{effects=@(@{type='setQuery';text=$answer},@{type='keep'})}}
        }
        'shutdown' { Send @{ id = $m.id; result = @{} }; exit 0 }
        default { if ($null -ne $m.id) { Send @{ id = $m.id; result = @{} } } }
    }
}
)");
    }
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const auto root = files->addRoot(QDir::toNativeSeparators(temporary.path()).toStdString());
        for (int i = 1; i <= 12; ++i) {
            const QString name = u"编号_%1"_s.arg(i, 2, 10, QLatin1Char('0'));
            check(QDir(temporary.path()).mkdir(name), u"could not create isolated folder"_s);
            files->add(root, name.toStdString(), EntryFlag::Directory);
        }
    }
    QStringList hostLog; // before the host: it logs as it stops
    plugin::Host host({.userPluginDir = temporary.filePath(u"plugins"_s),
        .runnerExe = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + u"/WinShunPluginHost.exe"_s)});
    QObject::connect(&host, &plugin::Host::logged, &host, [&](const QString& line) { hostLog.append(line); });
    host.catalog().scan();
    host.setEnabled(u"test.slow"_s, true);
    launcher.setPluginHost(&host);
    const auto detach = qScopeGuard([&] { launcher.setPluginHost(nullptr); });
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    window->resize(width, 620);
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    launcher.setScope(Launcher::All);
    if (pairingKeys) {
        const auto until = [&](auto ready) {
            QElapsedTimer timer;
            timer.start();
            while (!ready() && timer.elapsed() < 6000)
                pump(10);
            return ready();
        };
        launcher.handleShown();
        for (bool keyboard : {true, false}) {
            launcher.openedFromToast(u"test.slow"_s);
            launcher.setQuery(u"slowfind pair #7"_s);
            if (!until([&] {
                    const auto* row = launcher.results()->at(0);
                    return launcher.currentRow() == 0 && row && row->name == u"Code 123 456" && !launcher.stale();
                })) {
                check(false, u"pair request did not receive keyboard focus"_s);
                break;
            }
            settle(window);
            if (keyboard) {
                QKeyEvent down(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QKeyEvent up(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &down);
                QCoreApplication::sendEvent(window, &up);
            } else {
                launcher.clickRow(0, false);
            }
            check(until([&] { return launcher.query() == u"accept-7"; }),
                keyboard ? u"Enter did not approve request 7"_s : u"row click did not approve request 7"_s);
        }
        launcher.handleHidden();
        window->hide();
        return ok;
    }
    auto* status = visualNamed(window->contentItem(), u"footerStatus"_s);
    auto* hints = visualNamed(window->contentItem(), u"footerKeyHints"_s);
    if (!status || !hints) {
        check(false, u"footer status or key hints missing"_s);
        return false;
    }

    // Typed as a person types, then left until the plugin has answered:
    // every 20 ms what the footer says, how many hints gave way, and whether
    // the divider shows the wait.
    QJsonArray rounds;
    QString grabbed;
    const auto type = [&](const QString& name, const QStringList& keys) {
        QSet<QString> said;
        int mostGiven = 0, givenChanges = 0, lastGiven = hints->property("given").toInt();
        bool busyWhileWaiting = false, waited = false;
        const auto sample = [&] {
            if (const QString text = status->property("text").toString(); !text.isEmpty())
                said.insert(text);
            const int given = hints->property("given").toInt();
            mostGiven = std::max(mostGiven, given);
            givenChanges += given != lastGiven;
            lastGiven = given;
        };
        for (const QString& text : keys) {
            launcher.setQuery(text);
            QElapsedTimer between;
            between.start();
            while (between.elapsed() < 180) {
                pump(20);
                sample();
            }
        }
        QElapsedTimer waiting;
        waiting.start();
        while (launcher.searching() && waiting.elapsed() < 8000) {
            pump(20);
            sample();
            if (waiting.elapsed() > 450) { // past the plugin's 150 ms and the divider's 400 ms
                waited = true;
                busyWhileWaiting = busyWhileWaiting || launcher.busy();
                if (grabbed.isEmpty()) {
                    settle(window, 2);
                    grabbed = u"footer-status-%1.png"_s.arg(name);
                    check(saveGrab(window, output.filePath(grabbed)), u"%1: the window did not render"_s.arg(name));
                }
            }
        }
        check(!launcher.searching(), u"%1: the plugin never answered"_s.arg(name));
        check(waited, u"%1: the plugin answered before it was slow (fixture too fast)"_s.arg(name));
        pump(60);
        sample();
        QStringList saidList(said.begin(), said.end());
        saidList.sort();
        rounds.append(QJsonObject {{u"round"_s, name}, {u"said"_s, QJsonArray::fromStringList(saidList)},
            {u"mostHintsGivenWay"_s, mostGiven}, {u"hintChanges"_s, givenChanges},
            {u"dividerBusyWhileWaiting"_s, busyWhileWaiting}, {u"busyAfter"_s, launcher.busy()}});
        return std::tuple {saidList, givenChanges, busyWhileWaiting};
    };

    // Once first, as in use: the index has listed something and the plugin's
    // process is up (no 正在加载索引… of an index that is not loaded).
    launcher.setQuery(u"编号"_s);
    {
        QElapsedTimer warming;
        warming.start();
        while ((launcher.searching() || launcher.results()->count() == 0) && warming.elapsed() < 15000)
            pump(20);
        check(!launcher.searching() && launcher.results()->count() > 0, u"warming up: the search or the plugin did not settle"_s);
    }
    // Ordinary search (the plugin pushes into 全部): the footer says nothing of the wait.
    {
        // The same kind of row all along: the hints have no reason to change
        // (in a narrow window Ctrl+Enter's may be out from the start).
        const auto [said, changes, busy] = type(u"typing"_s, {u"编号_"_s, u"编号_0"_s, u"编号_01"_s, u"编号_0"_s});
        check(said.isEmpty(), u"typing: the footer spoke of the wait: %1"_s.arg(said.join(u" | "_s)));
        check(changes == 0, u"typing: the key hints gave way and came back %1 time(s)"_s.arg(changes));
        check(busy, u"typing: the divider did not show the plugin being waited for"_s);
        check(!launcher.busy(), u"typing: the divider still showed work once the plugin answered"_s);
    }
    // The plugin's own list (its keyword): the list area says who is being
    // waited for while it is empty; the footer does not.
    {
        QString waitingWords;
        const auto watch = QObject::connect(&launcher, &Launcher::statusChanged, &launcher, [&] {
            if (const QString w = launcher.pluginWaiting(); !w.isEmpty())
                waitingWords = w;
        });
        // (Its rows have other key hints: what they change to is not looked at.)
        const auto [said, changes, busy] = type(u"keyword"_s, {u"slowfind 编号"_s});
        Q_UNUSED(changes);
        QObject::disconnect(watch);
        check(said.isEmpty(), u"keyword: the footer spoke of the wait: %1"_s.arg(said.join(u" | "_s)));
        check(busy, u"keyword: the divider did not show the plugin being waited for"_s);
        check(waitingWords.contains(u"图片文字搜索"_s) || waitingWords.contains(u"Slow"_s),
            u"keyword: the empty list no longer said who is being waited for"_s);
    }
    launcher.setQuery({});
    pump(50);
    window->hide();

    QFile report(output.filePath(u"footer-status.json"_s));
    if (report.open(QIODevice::WriteOnly))
        report.write(QJsonDocument(QJsonObject {{u"passed"_s, ok}, {u"width"_s, width}, {u"rounds"_s, rounds},
            {u"failures"_s, QJsonArray::fromStringList(failures)}, {u"grab"_s, grabbed},
            {u"hostLog"_s, QJsonArray::fromStringList(hostLog)}}).toJson());
    say(ok ? u"footer status: a slow plugin's wait shows on the divider; the footer's words and key hints stay put (width %1)"_s.arg(width)
           : u"footer status: FAILED (%1)"_s.arg(failures.join(u"; "_s)));
    return ok;
}

// The folder `nativePath` in a test index, made with the folders above it.
EntryId ensureIndexedFolder(FileIndex& files, const QString& nativePath)
{
    const QStringList parts = QDir::toNativeSeparators(nativePath).split(u'\\', Qt::SkipEmptyParts);
    if (parts.isEmpty()) return kNoEntry;
    EntryId cur = kNoEntry;
    const std::string rootName = parts.first().toUtf8().toStdString();
    for (const EntryId r : files.roots()) {
        if (files.name(r) == rootName) {
            cur = r;
            break;
        }
    }
    if (cur == kNoEntry)
        cur = files.addRoot(rootName);
    for (qsizetype i = 1; i < parts.size(); ++i) {
        const std::string seg = parts[i].toUtf8().toStdString();
        EntryId child = files.findChild(cur, seg);
        if (child == kNoEntry)
            child = files.add(cur, seg, EntryFlag::Directory);
        cur = child;
    }
    return cur;
}

// --exclude-folder-menu: production Main.qml/Panel.qml/Launcher: 不再搜索此文件夹
// in a file's and a folder's menu, what it asks of the app, the rows that go
// at once, the note's 撤销 and 改成上一级, and where it is not offered.
bool checkExcludeFolderMenu(QQmlEngine* qml, const QDir& output)
{
    QTemporaryDir temporary;
    if (!temporary.isValid()) return false;
    const QString root = QDir::toNativeSeparators(temporary.filePath(u"indexed"_s));
    const QString noisy = root + u"\\noisy"_s;
    const QString build = noisy + u"\\build"_s;
    const QString keep = root + u"\\keep"_s;
    const QString alpha = build + u"\\alpha_report.txt"_s;
    const QString beta = build + u"\\beta_report.txt"_s;
    const QString gamma = noisy + u"\\gamma_report.txt"_s;
    const QString delta = keep + u"\\delta_report.txt"_s;
    for (const QString& path : {alpha, beta, gamma, delta}) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write("fixture\n") < 0) return false;
    }

    IndexService::Options opts;
    opts.content.enabled = false;
    IndexService index(temporary.filePath(u"index"_s), opts);
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        for (const QString& path : {alpha, beta, gamma, delta})
            files->add(ensureIndexedFolder(*files, QFileInfo(path).absolutePath()), QFileInfo(path).fileName().toUtf8().toStdString(), 0);
    }

    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits{}, false, false);
    launcher.setExcludedFolders({}, {}, false);

    QStringList asked; // "folder|replacing", as the app is asked
    QStringList restored;
    QObject::connect(&launcher, &Launcher::excludeFolderRequested, &launcher,
        [&](const QString& folder, const QString& replacing) { asked.append(folder + u'|' + replacing); });
    QObject::connect(&launcher, &Launcher::restoreFolderRequested, &launcher,
        [&](const QString& folder) { restored.append(folder); });

    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);

    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitFor = [&](const auto& ready) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < 15000) wait(10);
        return ready();
    };
    QJsonObject report;
    bool passed = true;
    const auto check = [&](const QString& name, bool okay) {
        report.insert(name, okay);
        passed = passed && okay;
        if (!okay) say(u"exclude folder menu failed: "_s + name);
    };
    const auto findHint = [&](const QString& kind) -> QVariantMap {
        for (const QVariant& h : launcher.leftOutHints()) {
            const QVariantMap m = h.toMap();
            if (m.value(u"kind"_s).toString() == kind) return m;
        }
        return {};
    };
    const auto hasPath = [&](const QString& path) { return launcher.results()->indexOf(path) >= 0; };
    const auto settled = [&] { return !launcher.searching() && !launcher.busy(); };
    // The menu's entry for the row of `path`: empty when it has none.
    const auto entryFor = [&](const QString& path) -> QVariantMap {
        for (const QVariant& item : launcher.menuItems(launcher.results()->indexOf(path))) {
            const QVariantMap entry = item.toMap();
            if (entry.value(u"action"_s).toInt() == Launcher::ExcludeFolder) return entry;
        }
        return {};
    };
    // The four files listed anew (what was typed before is something else, so that it is searched again).
    const auto search4 = [&] {
        launcher.setScope(Launcher::All);
        launcher.setQuery(u"zzz_none"_s);
        waitFor(settled);
        launcher.setQuery(u"report"_s);
        return waitFor([&] { return settled() && launcher.results()->count() == 4; });
    };

    // 1. A file's row says "the folder it is in", a folder's own "this folder".
    check(u"four_rows"_s, search4());
    const QVariantMap fileEntry = entryFor(alpha);
    check(u"file_menu_entry"_s, fileEntry.value(u"text"_s) == Launcher::tr("不再搜索所在文件夹")
        && fileEntry.value(u"glyph"_s) == u"ph:folder-simple-minus"_s);
    launcher.setQuery(u"build"_s);
    check(u"folder_row"_s, waitFor([&] { return settled() && hasPath(build); }));
    check(u"folder_menu_entry"_s, entryFor(build).value(u"text"_s) == Launcher::tr("不再搜索此文件夹"));
    check(u"four_rows_again"_s, search4());
    launcher.results()->setSelection({alpha, beta});
    check(u"none_for_a_selection"_s, entryFor(alpha).isEmpty());
    launcher.results()->setSelection({});

    // The real menu, as it is drawn.
    QMetaObject::invokeMethod(window, "openContextMenu", Q_ARG(QVariant, launcher.results()->indexOf(alpha)), Q_ARG(QVariant, QVariant()));
    settle(window);
    if (auto* menu = qobject_cast<QQuickWindow*>(window->property("contextMenu").value<QObject*>())) {
        check(u"menu_opens"_s, menu->isVisible());
        settle(menu);
        check(u"menu_picture"_s, saveGrab(menu, output.filePath(u"exclude-menu.png"_s)));
        QMetaObject::invokeMethod(window, "closeContextMenu", Q_ARG(QVariant, false));
        settle(window);
    } else {
        check(u"menu_opens"_s, false);
    }

    // 2. One click: the folder goes from the list and the app is asked; the note offers the way back.
    launcher.trigger(launcher.results()->indexOf(alpha), Launcher::ExcludeFolder);
    check(u"app_asked"_s, asked == QStringList {build + u'|'});
    check(u"folder_rows_gone"_s, !hasPath(alpha) && !hasPath(beta) && hasPath(gamma) && hasPath(delta));
    const QVariantMap note = findHint(u"excluded-now"_s);
    check(u"note_undo"_s, note.value(u"action"_s) == Launcher::tr("撤销") && note.value(u"text"_s).toString().contains(u"build"_s));
    check(u"note_wider"_s, note.value(u"kind2"_s) == u"excluded-wider"_s && note.value(u"action2"_s) == Launcher::tr("改成上一级"));
    check(u"footer_says"_s, launcher.statusText().contains(u"build"_s));
    settle(window);
    check(u"note_picture"_s, saveGrab(window, output.filePath(u"exclude-note.png"_s)));

    // 3. A folder up in its place: the app is told which one it takes the place of.
    launcher.searchLeftOut(u"excluded-wider"_s);
    check(u"wider_asked"_s, asked.size() == 2 && asked.last() == noisy + u'|' + build);
    check(u"wider_rows_gone"_s, !hasPath(gamma) && hasPath(delta));
    check(u"wider_note"_s, findHint(u"excluded-now"_s).value(u"text"_s).toString().contains(u"noisy"_s));

    // 4. 撤销 takes that one out again and the note goes.
    launcher.searchLeftOut(u"excluded-now"_s);
    check(u"restored"_s, restored == QStringList {noisy});
    check(u"note_gone"_s, findHint(u"excluded-now"_s).isEmpty()
        && launcher.statusText() == Launcher::tr("已恢复搜索“%1”，几秒后就能搜到").arg(u"noisy"_s));

    // 5. Not offered for what is left out already (a row shown by 这次也显示) - only that folder's.
    launcher.setExcludedFolders({build}, {}, false);
    check(u"four_rows_with_rule"_s, search4());
    check(u"no_entry_inside_excluded"_s, entryFor(alpha).isEmpty() && !entryFor(gamma).isEmpty());
    launcher.setExcludedFolders({}, {}, false);

    // 6. In the panel, where the rows' notes are not listed: the bar at the foot of the list.
    launcher.setPanel(true);
    window->resize(760, 500);
    check(u"panel_rows"_s, search4());
    asked.clear();
    restored.clear();
    launcher.trigger(launcher.results()->indexOf(delta), Launcher::ExcludeFolder);
    check(u"panel_asked"_s, asked == QStringList {keep + u'|'});
    settle(window);
    auto* button = visualNamed(window->contentItem(), u"panelContentSearch"_s);
    check(u"panel_bar"_s, button && button->isVisible() && button->property("text").toString() == Launcher::tr("撤销"));
    check(u"panel_picture"_s, saveGrab(window, output.filePath(u"exclude-note-panel.png"_s)));
    if (button)
        QMetaObject::invokeMethod(button, "clicked");
    check(u"panel_undo"_s, restored == QStringList {keep});
    window->hide();

    QFile result(output.filePath(u"exclude-folder-menu.json"_s));
    if (!result.open(QIODevice::WriteOnly) || result.write(QJsonDocument(report).toJson()) < 0) return false;
    return passed;
}

// --preferred-folders (GitHub #784): production Main.qml/Launcher/SearchEngine
// over a made-up index. A word found all over the disk, then with the folder of
// the user's work among 优先显示的文件夹: the list on screen is put in the new
// order at once, what that folder holds first, the one named just what was
// typed still on top; taken out again, it is as it was. Then 最近修改 from the
// folders chosen for it.
bool checkPreferredFolders(QQmlEngine* qml, const QDir& output)
{
    keepWindowsUnseen();
    QTemporaryDir temporary;
    if (!temporary.isValid()) return false;
    IndexService::Options opts;
    opts.content.enabled = false;
    opts.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    opts.selectedDrives = std::vector<std::wstring> {}; // no local disk: none is read
    opts.rescanOnStartup = false;
    IndexService index(temporary.filePath(u"index"_s), opts);
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits {}, false, false);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);

    bool passed = true;
    const auto check = [&](const QString& what, bool okay) {
        say((okay ? u"ok: "_s : u"FAIL: "_s) + what);
        passed = passed && okay;
    };
    const auto settled = [&] {
        QElapsedTimer timer;
        for (timer.start(); (launcher.searching() || launcher.stale()) && timer.elapsed() < 10'000;)
            pump(10);
        pump(60);
    };
    index.start();
    {
        QElapsedTimer timer;
        for (timer.start(); index.state() != IndexService::State::Ready && timer.elapsed() < 30'000;)
            pump(10);
        const auto files = index.index();
        const auto lock = files->writeLock();
        const auto folder = [&](EntryId parent, std::initializer_list<const char*> names) {
            for (const char* name : names)
                parent = files->add(parent, name, EntryFlag::Directory);
            return parent;
        };
        const EntryId d = files->addRoot("D:");
        const EntryId downloads = folder(d, {"Downloads"});
        for (const char* name : {"合同模板.docx", "合同扫描.pdf", "合同范本大全.docx", "合同法全文.pdf"})
            files->add(downloads, name, 0);
        for (int i = 1; i <= 200; ++i) // more than one page of the list
            files->add(downloads, "合同模板 (" + std::to_string(i) + ").docx", 0);
        files->add(folder(d, {"归档"}), "合同.docx", 0);
        const EntryId work = folder(d, {"Work", "客户资料"});
        files->add(work, "合同 签字版.pdf", 0);
        const EntryId year = folder(work, {"2026", "华东区"});
        files->add(year, "合同补充协议.docx", 0);
        files->add(year, "采购合同 最终版.docx", 0);
        FileTime t = 1'700'000'000;
        for (std::size_t i = 0; i < files->slotCount(); ++i)
            files->setModified(static_cast<EntryId>(i), t += 86'400);
    }
    launcher.setScope(Launcher::All);
    showOffScreen(window);
    launcher.handleShown();
    settled();
    const QString work = u"D:\\Work\\客户资料"_s;
    const auto first = [&](int count) {
        QStringList paths;
        for (int i = 0; i < std::min(count, launcher.results()->count()); ++i)
            paths.append(launcher.results()->pathAt(i));
        return paths;
    };
    launcher.setQuery(u"合同"_s);
    settled();
    const QStringList before = first(8);
    check(u"without it, none of the folder's is among the first"_s,
        before.size() == 8 && !std::ranges::any_of(before, [&](const QString& path) { return path.startsWith(work); }));
    check(u"pictured"_s, saveGrab(window, output.filePath(u"preferred-folders-without.png"_s)));
    launcher.setPreferredFolders({work});
    settled();
    const QStringList with = first(8);
    say(with.join(u'\n'));
    check(u"the one named just so is still on top"_s, with.value(0) == u"D:\\归档\\合同.docx");
    check(u"then the folder's three, in folders of its own too"_s,
        with.size() == 8 && std::ranges::all_of(with.mid(1, 3), [&](const QString& path) { return path.startsWith(work); })
            && !with[4].startsWith(work));
    check(u"pictured"_s, saveGrab(window, output.filePath(u"preferred-folders-with.png"_s)));
    launcher.setPreferredFolders({});
    settled();
    check(u"taken out, the list is as it was"_s, first(8) == before);

    // Nothing typed, 最近修改 (官网 a9c98ca9): from the folder alone at once, as
    // the settings change under the open window, and from anywhere again.
    launcher.setQuery({});
    launcher.setStartList(Launcher::RecentlyModified);
    settled();
    const QStringList anywhere = first(100);
    launcher.setNewestFolders({work});
    settled();
    const QStringList chosen = first(100);
    say(chosen.join(u'\n'));
    check(u"最近修改 lists the chosen folder's three files alone"_s,
        chosen.size() == 3 && std::ranges::all_of(chosen, [&](const QString& path) { return path.startsWith(work); }));
    check(u"pictured"_s, saveGrab(window, output.filePath(u"newest-folders.png"_s)));
    launcher.setNewestFolders({});
    settled();
    check(u"none chosen, it lists files from anywhere"_s, first(100) == anywhere && anywhere.size() > 3);
    window->hide();
    return passed;
}

// --empty-footer: stop at the last line of favorites. A message or a single
// control must be able to bring the footer back after it has disappeared.
bool checkEmptyFooter(QQuickWindow* window, Launcher& launcher, Favorites& favorites, const QDir& output)
{
    auto* footer = visualNamed(window->contentItem(), u"launcherFooter"_s);
    auto* tiles = visualNamed(window->contentItem(), u"favoriteTiles"_s);
    if (!footer || !tiles)
        return false;
    bool passed = true;
    const auto check = [&](const QString& name, bool shown) {
        settle(window);
        const qreal bottom = tiles->mapToScene({0, tiles->height()}).y();
        const qreal gap = window->height() - bottom;
        const bool ok = tiles->isVisible() && tiles->height() > 0 && footer->isVisible() == shown
            && qAbs(gap - (shown ? footer->height() : 0)) < 1;
        say(u"%1 %2: window %3, tiles end %4, footer visible %5"_s.arg(ok ? u"ok"_s : u"FAIL"_s, name)
                .arg(window->height()).arg(bottom).arg(footer->isVisible()));
        passed = saveGrab(window, output.filePath(name + u".png"_s)) && ok && passed;
    };
    launcher.setKeyboardHints(false, false);
    check(u"favorites"_s, false);
    launcher.setPinned(true);
    check(u"pinned"_s, true);
    QElapsedTimer elapsed;
    for (elapsed.start(); !launcher.statusText().isEmpty() && elapsed.elapsed() < 3000;)
        pump(20);
    check(u"quiet"_s, false);
    launcher.setUpdateVersion(u"1.2.3"_s);
    check(u"update"_s, true);
    launcher.setUpdateVersion({});
    launcher.setKeyboardHints(true, false);
    check(u"help"_s, true);
    launcher.setKeyboardHints(false, true);
    check(u"keys"_s, true);
    launcher.setCurrentRow(-1); // hints enabled but no key has a label
    check(u"no-keys"_s, false);
    launcher.setCurrentRow(0);
    check(u"keys-back"_s, true);
    launcher.setKeyboardHints(false, false);
    check(u"hidden-again"_s, false);

    const auto heading = [&](const QString& name, bool add, bool more, bool groups) {
        settle(window);
        const auto shown = [&](const QString& id) { return shownNamed(tiles, id) != nullptr; };
        const bool ok = shown(u"favoriteTilesAddButton"_s) == add && shown(u"favoriteTilesMore"_s) == more
            && shown(u"favoriteTilesGroupStrip"_s) == groups;
        say((ok ? u"ok: "_s : u"FAIL: "_s) + name);
        passed = saveGrab(window, output.filePath(name + u".png"_s)) && ok && passed;
    };
    launcher.setFavoriteTileLines(1);
    heading(u"overflow"_s, true, true, false);
    launcher.setFavoriteTileLines(2);
    heading(u"all-fit"_s, false, false, false);

    // Compact icons-only mode: shorter tile height, more columns per row,
    // no permanent bottom label, and hover still surfaces the name tip.
    const int namedCols = tiles->property("columns").toInt();
    const int namedTileHeight = tiles->property("tileHeight").toInt();
    launcher.setFavoriteTiles(true, true);
    settle(window);
    const int iconCols = tiles->property("columns").toInt();
    const int iconTileHeight = tiles->property("tileHeight").toInt();
    const bool compactOk = iconCols > namedCols && iconTileHeight < namedTileHeight && iconTileHeight == 56
        && tiles->isVisible() && tiles->height() > 0 && !footer->isVisible();
    say(u"%1 icons-only: cols %2->%3, tileHeight %4->%5, window %6"_s.arg(compactOk ? u"ok"_s : u"FAIL"_s)
            .arg(namedCols).arg(iconCols).arg(namedTileHeight).arg(iconTileHeight).arg(window->height()));
    passed = saveGrab(window, output.filePath(u"icons-only.png"_s)) && compactOk && passed;
    launcher.setFavoriteTiles(true, false);
    settle(window);

    // The star's menu opens on the first favorite. End reaches management,
    // even beyond the first page. Never press Enter on a favorite.
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}) {
        QKeyEvent event(QEvent::KeyPress, code, modifiers);
        QCoreApplication::sendEvent(window, &event);
        pump(100);
    };
    key(Qt::Key_B, Qt::AltModifier);
    QQuickWindow* menu = nullptr;
    for (auto* other : QGuiApplication::allWindows()) {
        if (other->isVisible() && other->objectName() == u"searchFavoritesMenu")
            menu = qobject_cast<QQuickWindow*>(other);
    }
    if (!menu || menu->property("highlighted").toInt() != 0)
        return false;
    key(Qt::Key_End);
    settle(menu);
    const auto entries = menu->property("entries").toList();
    const bool manage = entries.size() == launcher.tileRows() + 2 && menu->property("highlighted").toInt() == entries.size() - 1
        && entries.last().toMap().value(u"text"_s) == QCoreApplication::translate("FavoriteTiles", "添加或管理收藏");
    passed = saveGrab(menu, output.filePath(u"manage.png"_s)) && passed;
    int requests = 0;
    const auto connection = QObject::connect(&launcher, &Launcher::favoriteSettingsRequested, [&](const QString& path) {
        if (path.isEmpty()) ++requests;
    });
    key(manage ? Qt::Key_Return : Qt::Key_Escape);
    QObject::disconnect(connection);
    if (requests != 1 || menu->isVisible()) {
        say(u"FAIL: the star menu did not open favorite settings"_s);
        passed = false;
    }

    launcher.setStartList(Launcher::RecentlyOpened);
    check(u"recent"_s, true);
    launcher.setRecordHistory(true);
    heading(u"with-history"_s, true, false, false);
    launcher.setStartList(Launcher::NoStartList);
    if (favorites.addGroup(u"Work"_s).isEmpty()) return false;
    heading(u"grouped"_s, true, false, true);
    return passed;
}

// --plugin-suggest: production Main.qml/Launcher/SearchEngine/plugin::Host.
// Verifies content-matched command suggestions (commands[].suggest): appears
// at row 0 above web fallback when no local result matches, Enter enters
// `<keyword> <input>`, stays out of the way when local apps/files match, and
// captures plugin-suggest.png at the requested width/locale/theme.
bool checkPluginSuggest(QQmlEngine* qml, const QDir& output, int width)
{
    keepWindowsUnseen();
    QTemporaryDir temporary;
    if (!temporary.isValid()) return false;
    IndexService::Options opts;
    opts.content.enabled = false;
    opts.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    opts.selectedDrives = std::vector<std::wstring> {};
    opts.rescanOnStartup = false;
    IndexService index(temporary.filePath(u"index"_s), opts);

    AppCatalog apps;
    apps.setApps(std::make_shared<const AppList>());
    SystemCatalog places;
    PlaceInfo place;
    place.name = u"Unified Monitor"_s;
    place.key = u"test/unified-monitor"_s;
    place.command = u"C:\\Windows\\notepad.exe"_s;
    place.icon = u"C:\\Windows\\notepad.exe"_s;
    place.kind = AppKind::Tool;
    place.prepare();
    places.setPlaces(std::make_shared<const PlaceList>(PlaceList {place}));
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits {}, false, false);
    WebShortcut baidu;
    baidu.keyword = u"baidu"_s;
    baidu.name = u"百度"_s;
    baidu.url = u"https://www.baidu.com/s?wd=%s"_s;
    launcher.setWebShortcuts({baidu});
    launcher.setWebFallback(true);

    const QString userDir = temporary.filePath(u"plugins"_s);
    const auto writeJson = [&](const QString& id, const QJsonObject& obj) {
        const QString dir = userDir + u'/' + id;
        if (!QDir().mkpath(dir)) return false;
        QFile f(dir + u"/plugin.json"_s);
        return f.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && f.write(QJsonDocument(obj).toJson(QJsonDocument::Compact)) > 0;
    };
    const QJsonObject trManifest {
        {u"manifest"_s, 1},
        {u"id"_s, u"winshun.translate"_s},
        {u"name"_s, QJsonObject {{u"zh"_s, u"翻译"_s}, {u"zh_TW"_s, u"翻譯"_s}, {u"en"_s, u"Translate"_s}, {u"ru"_s, u"Перевод"_s}}},
        {u"version"_s, u"2.16.0"_s},
        {u"commands"_s, QJsonArray {
            QJsonObject {
                {u"id"_s, u"tr"_s},
                {u"keyword"_s, QJsonArray {u"tr"_s, u"fy"_s}},
                {u"title"_s, QJsonObject {{u"zh"_s, u"翻译"_s}, {u"zh_TW"_s, u"翻譯"_s}, {u"en"_s, u"Translate"_s}, {u"ru"_s, u"Перевод"_s}}},
                {u"icon"_s, u"glyph:U+E8C1"_s},
                {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"id"_s, u"ok"_s}, {u"title"_s, u"translated"_s}}}}}},
                {u"suggest"_s, QJsonArray {
                    QJsonObject {
                        {u"regex"_s, u"^(?!\\s*(?:[\\{\\[/]|~/))(?!.*(?:://|\\\\\\\\|[A-Za-z]:\\\\))(?=.*[A-Za-z]{2,}\\s+.*[A-Za-z]{2,})[\\s\\S]{4,4000}$"_s},
                        {u"minLength"_s, 4},
                        {u"maxLength"_s, 4000},
                        {u"whenEmpty"_s, true},
                        {u"title"_s, QJsonObject {{u"zh"_s, u"翻译这段文字"_s}, {u"zh_TW"_s, u"翻譯這段文字"_s}, {u"en"_s, u"Translate this text"_s}, {u"ru"_s, u"Перевести этот текст"_s}}},
                    },
                }},
            },
        }},
    };
    const QJsonObject otpManifest {
        {u"manifest"_s, 1},
        {u"id"_s, u"winshun.otp"_s},
        {u"name"_s, QJsonObject {{u"zh"_s, u"两步验证码"_s}, {u"zh_TW"_s, u"兩步驗證碼"_s}, {u"en"_s, u"Two-step codes"_s}, {u"ru"_s, u"Коды 2FA"_s}}},
        {u"version"_s, u"1.0.4"_s},
        {u"commands"_s, QJsonArray {
            QJsonObject {
                {u"id"_s, u"otp"_s},
                {u"keyword"_s, u"otp"_s},
                {u"title"_s, QJsonObject {{u"zh"_s, u"两步验证码"_s}, {u"en"_s, u"Two-step codes"_s}}},
                {u"icon"_s, u"ph:password"_s},
                {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"id"_s, u"ok"_s}, {u"title"_s, u"otp"_s}}}}}},
                {u"suggest"_s, QJsonArray {
                    QJsonObject {
                        {u"regex"_s, u"^(?i)otpauth(?:-migration)?://\\S+$"_s},
                        {u"minLength"_s, 12},
                        {u"maxLength"_s, 4096},
                        {u"whenEmpty"_s, false},
                        {u"title"_s, QJsonObject {{u"zh"_s, u"添加到两步验证码"_s}, {u"zh_TW"_s, u"新增到兩步驗證碼"_s}, {u"en"_s, u"Add to Two-step codes"_s}, {u"ru"_s, u"Добавить в коды 2FA"_s}}},
                    },
                }},
            },
        }},
    };
    if (!writeJson(u"winshun.translate"_s, trManifest) || !writeJson(u"winshun.otp"_s, otpManifest))
        return false;

    plugin::Host::Options hostOpts;
    hostOpts.userPluginDir = userDir;
    hostOpts.dataRoot = temporary.filePath(u"plugin-data"_s);
    plugin::Host host(hostOpts);
    host.catalog().scan();
    host.catalog().setEnabled({u"winshun.translate"_s, u"winshun.otp"_s});
    launcher.setPluginHost(&host);

    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    const int boxWidth = width > 0 ? width : 640;
    placement.rememberWidth(boxWidth, 640);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    window->setWidth(boxWidth);
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);

    const auto waitFor = [&](const std::function<bool()>& done, int limit = 8000) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < limit)
            pump(15);
        settle(window, 3);
        return done();
    };
    const auto settled = [&] { return waitFor([&] { return !launcher.searching() && !launcher.stale(); }); };

    QJsonObject report;
    bool passed = true;
    const auto check = [&](const QString& name, bool okay) {
        report.insert(name, okay);
        passed = passed && okay;
        if (!okay) say(u"plugin suggest failed: "_s + name);
    };

    // 1. English sentence with no local match -> translate suggestion at row 0 above web fallback.
    const QString sentence = u"Unified stat ...... log guard"_s;
    launcher.setQuery(sentence);
    check(u"sentence_settled"_s, settled());
    check(u"sentence_has_two_rows"_s, launcher.results()->count() == 2);
    const SearchResult* row0 = launcher.results()->at(0);
    const SearchResult* row1 = launcher.results()->at(1);
    check(u"row0_is_suggest"_s, row0 && plugin::isSuggestRow(*row0) && row0->plugin->pluginId == u"winshun.translate"_s);
    check(u"row1_is_web_fallback"_s, row1 && row1->isWeb());
    launcher.chooseRow(0);
    settle(window, 4);
    check(u"enter_hint_says_run"_s, launcher.keyHints().value(u"enter"_s).toString() == Launcher::tr("执行"));
    const QVariantList menu = launcher.menuItems(0);
    int enterEntries = 0;
    for (const QVariant& v : menu)
        enterEntries += v.toMap().value(u"shortcut"_s).toString() == u"Enter"_s;
    check(u"menu_single_enter_run"_s, enterEntries == 1 && !menu.isEmpty()
        && menu[0].toMap().value(u"text"_s).toString() == Launcher::tr("执行"));
    check(u"screenshot_saved"_s, saveGrab(window, output.filePath(u"plugin-suggest.png"_s)));

    // 2. Enter on row 0 switches to `tr <sentence>` and enters keyword mode.
    launcher.trigger(0, Launcher::Open);
    check(u"enter_enters_keyword"_s, settled() && launcher.query() == u"tr "_s + sentence && launcher.pluginKeyword() == u"tr"_s);

    // 3. Matching local app suppresses whenEmpty suggestion.
    launcher.setQuery(u"Unified Monitor"_s);
    check(u"local_app_settled"_s, settled());
    bool anySuggest = false;
    for (int i = 0; i < launcher.results()->count(); ++i)
        anySuggest = anySuggest || (launcher.results()->at(i) && plugin::isSuggestRow(*launcher.results()->at(i)));
    check(u"local_app_suppresses_when_empty"_s, !anySuggest && launcher.results()->count() >= 1);

    // 4. whenEmpty: false (otpauth://) appears cleanly.
    launcher.setQuery(u"otpauth://totp/Example:me?secret=JBSWY3DPEHPK3PXP"_s);
    check(u"otp_settled"_s, settled());
    const SearchResult* otp0 = launcher.results()->at(0);
    check(u"otp_suggested"_s, otp0 && plugin::isSuggestRow(*otp0) && otp0->plugin->pluginId == u"winshun.otp"_s);

    QFile out(output.filePath(u"plugin-suggest.json"_s));
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        out.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
    return passed;
}

// --plugin-favorite-reopen: production Main.qml/Launcher/SearchEngine. A
// plugin's function kept in the favorites (局域网传输, the command's own row)
// came once more each time the window was closed and opened again
// (feedback 2026-11-30): reopened, the same words are searched again in
// place, and the plugins' rows on screen were put back among the new ones,
// though the favorites' come with them. Nothing typed (the tiles) and typed
// (the favorite promoted), each reopened twice: the favorite there once.
bool checkFavoriteTiles(QQmlEngine* qml, const QDir& output, bool emptyFooter)
{
    keepWindowsUnseen();
    QTemporaryDir temporary;
    if (!temporary.isValid()) return false;
    IndexService::Options opts;
    opts.content.enabled = false;
    opts.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    opts.selectedDrives = std::vector<std::wstring> {}; // no local disk: none is read
    opts.rescanOnStartup = false;
    IndexService index(temporary.filePath(u"index"_s), opts);

    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits {}, false, false);

    const QString file = QDir::toNativeSeparators(temporary.filePath(u"收藏的文件.txt"_s));
    {
        QFile f(file);
        if (!f.open(QIODevice::WriteOnly) || f.write("kept\n") != 5) return false;
    }
    const QString pluginPath = u"winshun-plugin:winshun.localsend/send/#hint"_s;
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    favorites.load();
    Favorite kept = favoriteForPath(file, false);
    Favorite plugin {Favorite::Kind::Plugin, pluginPath, u"局域网传输"_s, {}};
    plugin.pluginItem = QJsonObject {{u"id"_s, u"#hint"_s}, {u"title"_s, u"局域网传输"_s}};
    if (!favorites.add(kept) || !favorites.add(plugin)) return false;
    if (emptyFooter) {
        launcher.setStartList(Launcher::NoStartList);
        launcher.setScopeButton(true);
        launcher.setRecordHistory(false);
        history.record(QDir::toNativeSeparators(temporary.path()), QDateTime::currentMSecsSinceEpoch());
        for (int i = 1; i <= 10; ++i) {
            const QString path = temporary.filePath(u"Folder %1"_s.arg(i));
            if (!QDir().mkdir(path) || !favorites.add(favoriteForPath(QDir::toNativeSeparators(path), true)))
                return false;
        }
    }
    launcher.setFavorites(&favorites);
    launcher.setStartOptions(5, true);
    launcher.setFavoriteTiles(true);

    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);

    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitFor = [&](const auto& ready, int ms = 15000) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < ms) wait(10);
        return ready();
    };
    const auto settled = [&] { return waitFor([&] { return !launcher.searching() && !launcher.stale(); }); };
    const auto times = [&](const ResultModel& model, const QString& path) {
        int n = 0;
        for (int i = 0; i < model.count(); ++i) n += model.at(i) && model.at(i)->path == path;
        return n;
    };
    // Closed and opened again, as the app does it (App::hideLauncher, showLauncher).
    const auto reopen = [&] {
        launcher.handleHidden();
        window->hide();
        showOffScreen(window);
        launcher.handleShown();
        wait(100);
        return settled();
    };

    QJsonObject report;
    bool passed = true;
    const auto check = [&](const QString& name, bool okay) {
        report.insert(name, okay);
        passed = passed && okay;
        if (!okay) say(u"favorite tiles failed: "_s + name);
    };
    index.start();
    check(u"index_ready"_s, waitFor([&] { return index.state() == IndexService::State::Ready; }, 30000));
    launcher.setScope(Launcher::All);
    if (emptyFooter)
        placement.rememberWidth(640, 640);
    showOffScreen(window);
    launcher.handleShown(/*deferBackgroundWork=*/emptyFooter); // the footer only needs the isolated favorites
    if (emptyFooter) {
        check(u"two_lines"_s, settled() && launcher.tileRows() == 12 && window->width() == 640);
        check(u"empty_footer"_s, checkEmptyFooter(window, launcher, favorites, output));
        launcher.handleHidden();
        window->hide();
        index.shutdown();
        return passed;
    }
    check(u"first_shown"_s, settled() && waitFor([&] { return launcher.tileRows() == 2; }));

    // Nothing typed: the two favorites as tiles, the plugin's once, each time.
    for (int i = 1; i <= 2; ++i) {
        const QString at = u"blank_reopen_%1_"_s.arg(i);
        check(at + u"settled"_s, reopen());
        report.insert(at + u"tile_rows"_s, launcher.tileRows());
        report.insert(at + u"plugin_rows"_s, times(*launcher.results(), pluginPath));
        check(at + u"tiles"_s, launcher.tileRows() == 2 && launcher.favoriteTiles()->count() == 2);
        check(at + u"plugin_once_in_tiles"_s, times(*launcher.favoriteTiles(), pluginPath) == 1);
        check(at + u"plugin_once_in_rows"_s, times(*launcher.results(), pluginPath) == 1);
        check(at + u"file_once"_s, times(*launcher.results(), file) == 1);
    }
    check(u"blank_screenshot"_s, saveGrab(window, output.filePath(u"plugin-favorite-reopen.png"_s)));

    // Typed: the favorite found by its name, on top, once, reopened or not.
    launcher.setQuery(u"局域网"_s);
    check(u"typed_settled"_s, settled());
    check(u"typed_listed"_s, times(*launcher.results(), pluginPath) == 1);
    for (int i = 1; i <= 2; ++i) {
        const QString at = u"typed_reopen_%1_"_s.arg(i);
        check(at + u"settled"_s, reopen());
        report.insert(at + u"plugin_rows"_s, times(*launcher.results(), pluginPath));
        check(at + u"plugin_once"_s, times(*launcher.results(), pluginPath) == 1);
    }

    // Taken out of the favorites with nothing typed: its tile goes at once
    // (the rows refreshed in place keep no plugin favorite of before).
    launcher.setQuery(QString());
    check(u"cleared_settled"_s, settled() && waitFor([&] { return launcher.tileRows() == 2; }));
    check(u"removed"_s, favorites.remove(pluginPath));
    check(u"removed_settled"_s, settled() && waitFor([&] { return launcher.tileRows() == 1; }, 3000));
    report.insert(u"removed_plugin_rows"_s, times(*launcher.results(), pluginPath));
    check(u"removed_gone"_s, times(*launcher.results(), pluginPath) == 0 && times(*launcher.favoriteTiles(), pluginPath) == 0);

    // GitHub #537: a command kept in the favorites, its plugin there (one of
    // no code, standing for 局域网传输 and its keyword 传). Nothing typed, Tab
    // on another row is that row's or the scopes', never the keyword; on the
    // command itself, and with its keyword typed, Tab completes it.
    {
        const QString pluginDir = temporary.filePath(u"plugins/test.send"_s);
        QDir().mkpath(pluginDir);
        QFile manifest(QDir(pluginDir).filePath(u"plugin.json"_s));
        check(u"tab_plugin_written"_s, manifest.open(QIODevice::WriteOnly)
            && manifest.write(R"({"manifest":1,"id":"test.send","name":"局域网传输","version":"1.0.0","commands":[
                {"id":"send","keyword":"传","title":"局域网传输","run":{"items":[{"id":"r","title":"要发送的文件"}]}}]})") > 0);
        manifest.close();
        plugin::Host host({.userPluginDir = temporary.filePath(u"plugins"_s)});
        host.catalog().scan();
        host.setEnabled(u"test.send"_s, true);
        launcher.setPluginHost(&host);
        const QString sendPath = u"winshun-plugin:test.send/send/#hint"_s;
        Favorite send {Favorite::Kind::Plugin, sendPath, u"局域网传输"_s, {}};
        send.pluginItem = QJsonObject {{u"id"_s, u"#hint"_s}, {u"title"_s, u"局域网传输"_s}};
        check(u"tab_favorite_added"_s, favorites.add(send));
        check(u"tab_blank_settled"_s, settled() && waitFor([&] { return launcher.tileRows() == 2; }, 3000));
        const int fileRow = launcher.results()->indexOf(file);
        const int sendRow = launcher.results()->indexOf(sendPath);
        const SearchResult* sendResult = launcher.results()->at(sendRow);
        check(u"tab_command_is_hint_row"_s, sendResult && sendResult->isPlugin() && sendResult->plugin->autocomplete == u"传 "_s);
        launcher.setCurrentRow(fileRow);
        report.insert(u"tab_blank_hint"_s, launcher.keyHints().value(u"tab"_s).toString());
        check(u"tab_blank_not_completion"_s, fileRow >= 0 && launcher.keyHints().value(u"tab"_s).toString() != u"补全"_s);
        check(u"tab_blank_screenshot"_s, saveGrab(window, output.filePath(u"plugin-favorite-tab-blank.png"_s)));
        // The key itself, as Main.qml takes it: the scopes, the box left as it was.
        if (QObject* list = window->property("view").value<QObject*>())
            list->setProperty("currentIndex", fileRow);
        QKeyEvent tabPress(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &tabPress);
        QKeyEvent tabRelease(QEvent::KeyRelease, Qt::Key_Tab, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &tabRelease);
        report.insert(u"tab_blank_query"_s, launcher.query());
        check(u"tab_blank_key_keeps_box"_s, launcher.query().isEmpty() && launcher.scope() != Launcher::All);
        launcher.setScope(Launcher::All);
        check(u"tab_blank_back_in_all"_s, settled() && waitFor([&] { return launcher.tileRows() == 2; }, 3000));
        // On the command's own tile, Tab is its keyword.
        launcher.setCurrentRow(launcher.results()->indexOf(sendPath));
        check(u"tab_on_command_completes"_s, launcher.keyHints().value(u"tab"_s).toString() == u"补全"_s);
        // Its keyword typed: completed, as ever.
        launcher.setQuery(u"传"_s);
        check(u"tab_typed_settled"_s, settled());
        report.insert(u"tab_typed_hint"_s, launcher.keyHints().value(u"tab"_s).toString());
        check(u"tab_typed_completes"_s, launcher.keyHints().value(u"tab"_s).toString() == u"补全"_s
            && launcher.autocomplete(launcher.currentRow()) && launcher.query() == u"传 "_s);
        launcher.setQuery(QString());
        check(u"tab_favorite_removed"_s, favorites.remove(sendPath));
        launcher.setPluginHost(nullptr);
        check(u"tab_cleanup_settled"_s, settled() && waitFor([&] { return launcher.tileRows() == 1; }, 3000));
    }

    // #527: the volume favorite keeps its live controls below the ordinary tiles.
    PlaceInfo volume;
    volume.key = u"winshun/switch-volume"_s;
    volume.name = u"音量"_s;
    volume.command = u"ms-settings:sound"_s;
    volume.kind = AppKind::Setting;
    volume.switchId = u"volume"_s;
    volume.prepare();
    places.setPlaces(std::make_shared<const PlaceList>(PlaceList {volume}));
    SwitchState sound;
    sound.availability = SwitchState::Availability::Ready;
    sound.on = SwitchState::Value::On;
    sound.level = 40;
    Switches::Remote remote;
    remote.ids = {volume.switchId};
    remote.read = [&](const QString&, auto done) { done(sound); };
    remote.write = [&](const QString&, SwitchIntent intent, auto done) {
        sound.level = static_cast<qint8>(intent.value);
        done(SwitchWrite {true, true, {}, sound});
    };
    Switches switches(std::move(remote));
    launcher.setSwitches(&switches, temporary.filePath(u"state.ini"_s));
    const auto volumeRow = [&] { return launcher.results()->indexOf(volume.path()); };
    const auto menuHas = [&](Launcher::Action action) {
        const QVariantList menu = launcher.menuItems(volumeRow());
        return std::ranges::any_of(menu, [action](const QVariant& item) {
            return item.toMap().value(u"action"_s).toInt() == action;
        });
    };
    launcher.setQuery(volume.name);
    check(u"volume_has_add_action"_s, settled() && volumeRow() >= 0 && menuHas(Launcher::AddFavorite));
    launcher.trigger(volumeRow(), Launcher::AddFavorite);
    check(u"volume_favorited"_s, favorites.contains(volume.path()));
    launcher.setQuery({});
    check(u"volume_kept_after_reopen"_s, reopen() && volumeRow() >= 0 && times(*launcher.results(), volume.path()) == 1);
    settle(window);
    auto* controlRow = visualNamed(window->contentItem(), u"resultRow-%1"_s.arg(volumeRow()));
    check(u"volume_controls_below_tiles"_s, launcher.tileRows() == 1 && volumeRow() >= launcher.tileRows() && controlRow
        && controlRow->isVisible() && controlRow->property("levelShown").toBool() && sound.level == 40);
    QObject* view = window->property("view").value<QObject*>();
    if (view && volumeRow() >= 0) {
        view->setProperty("currentIndex", volumeRow());
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Right, Qt::AltModifier);
        QCoreApplication::sendEvent(window, &press);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Right, Qt::AltModifier);
        QCoreApplication::sendEvent(window, &release);
    }
    check(u"volume_adjusts_from_favorite"_s, waitFor([&] { return sound.level == 45; }, 1500));
    check(u"volume_favorite_screenshot"_s, saveGrab(window, output.filePath(u"volume-favorite.png"_s)));
    check(u"volume_has_remove_action"_s, menuHas(Launcher::RemoveFavorite));
    launcher.trigger(volumeRow(), Launcher::RemoveFavorite);
    check(u"volume_removed_from_favorites"_s, !favorites.contains(volume.path()));
    check(u"volume_removed_from_start"_s, waitFor([&] { return volumeRow() < 0 && !launcher.searching(); }, 3000));
    launcher.setSwitches(nullptr, {});

    launcher.handleHidden();
    window->hide();
    index.shutdown();
    report.insert(u"passed"_s, passed);
    QFile result(output.filePath(u"plugin-favorite-reopen.json"_s));
    if (!result.open(QIODevice::WriteOnly) || result.write(QJsonDocument(report).toJson()) < 0) return false;
    return passed;
}

} // namespace

bool checkStyleWindows(QQmlEngine* engine, const QDir& output)
{
    bool passed = true;
    const auto check = [&](bool condition, const QString& what) {
        if (!condition)
            say(u"style windows: %1 FAILED"_s.arg(what));
        passed = passed && condition;
    };
    const auto shoot = [&](QQuickWindow* window, const QString& name, const QRectF& crop = {}) {
        settle(window);
        pump(300);
        settle(window, 2);
        check(saveGrab(window, output.filePath(name + u".png"_s), crop), name);
    };
    const auto evaluate = [](QObject* object, const QString& expression) {
        QQmlExpression run(qmlContext(object), object, expression);
        const QVariant value = run.evaluate();
        if (run.hasError())
            say(u"style windows: %1"_s.arg(run.error().toString()));
        return value;
    };
    QTemporaryDir temporary;

    { // DropMenu and InputBox's caret
        QQmlComponent component(engine);
        component.setData(R"(
            import QtQuick
            import WinShun
            Window {
                id: fixture
                property alias box: box
                width: 420; height: 260; color: Theme.page
                WindowEdge { fill: Theme.page }
                FlatButton { id: add; x: 220; y: 20; width: 180; text: "添加插件" }
                DropMenu {
                    id: menu
                    anchor: add
                    menuWidth: 180
                    entries: [{ text: "从文件安装…", glyph: "\uE8E5" }, { text: "打开插件文件夹", glyph: "\uE838" },
                              { text: "删除", glyph: "\uE74D", danger: true }]
                }
                InputBox { id: box; x: 20; y: 200; width: 240; text: "可以编辑的文字" }
            }
        )", QUrl(u"qrc:/qt/qml/WinShun/StyleControls.qml"_s));
        std::unique_ptr<QObject> object(component.create());
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"controls: "_s + component.errorString());
        if (window) {
            showOffScreen(window);
            auto* box = window->property("box").value<QObject*>();
            pump(100); // its content item sized: DropMenu.place() reads it
            // Dropped once the window has its size (DropMenu.place()), the pointer on its second entry.
            evaluate(window, u"menu.open = true; menu.hovered = 1"_s);
            // The caret shown without making the window active (the user's focus stays where it is).
            evaluate(box, u"takeFocus(); for (const c of children) if (c.cursorVisible !== undefined) { c.cursorPosition = 4; c.cursorVisible = true }"_s);
            shoot(window, u"style-controls"_s);
            window->hide();
        }
    }

    { // ScreenshotConfirm
        WindowFrame frame(false);
        QQmlComponent component(engine, u"WinShun"_s, u"ScreenshotConfirm"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"frame"_s, QVariant::fromValue(&frame)},
            {u"client"_s, u"Claude Code"_s}, {u"monitor"_s, u"显示器 1（2560 × 1600，主显示器）"_s}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"confirm: "_s + component.errorString());
        if (window) {
            frame.setWindow(window);
            showOffScreen(window);
            shoot(window, u"style-confirm"_s);
            window->hide();
        }
    }

    { // OnboardingWindow
        Onboarding setup(Settings::defaults());
        WindowFrame frame(false);
        QQmlComponent component(engine, u"WinShun"_s, u"OnboardingWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties(
            {{u"setup"_s, QVariant::fromValue(&setup)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"onboarding: "_s + component.errorString());
        if (window) {
            frame.setWindow(window);
            showOffScreen(window);
            shoot(window, u"style-onboarding"_s);
            window->hide();
        }
    }

    { // NameTip
        QObject host;
        QQmlComponent component(engine, u"WinShun"_s, u"NameTip"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"host"_s, QVariant::fromValue(&host)},
            {u"name"_s, u"2026 年度工程设计与交付文档（最终确认版本）.docx"_s},
            {u"folder"_s, u"F:\\项目资料\\2026\\客户项目\\工程设计与交付文档"_s},
            {u"size"_s, u"1.2 MB"_s}, {u"modified"_s, u"2026-10-15 14:32"_s}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"name tip: "_s + component.errorString());
        if (window) {
            showOffScreen(window);
            pump(100);
            window->resize(qCeil(evaluate(window, u"lines.width + 2 * padX"_s).toReal()),
                qCeil(evaluate(window, u"lines.height + 2 * padY"_s).toReal()));
            shoot(window, u"style-nametip"_s);
            window->hide();
        }
    }

    { // FolderMenuWindow
        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        FolderMenu menu(nullptr, &favorites);
        menu.setRecordHistory(false);
        QQmlComponent component(engine, u"WinShun"_s, u"FolderMenuWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"folderMenu"_s, QVariant::fromValue(&menu)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"folder menu: "_s + component.errorString());
        if (window) {
            menu.setWindow(window);
            const auto entry = [](const QString& text, const QString& glyph, const QString& detail = {}) {
                return QVariantMap {{u"text"_s, text}, {u"detail"_s, detail}, {u"glyph"_s, glyph}, {u"action"_s, 0}};
            };
            const QVariantList folders {entry(u"项目资料"_s, u"\uE8B7"_s), entry(u"年度报告"_s, u"\uE8B7"_s)};
            menu.previewEntries({
                QVariantMap {{u"text"_s, u"收藏夹"_s}, {u"glyph"_s, u"\uE734"_s}, {u"children"_s, folders}, {u"detail"_s, u"2"_s}},
                QVariantMap {{u"text"_s, u"最近的文件夹"_s}, {u"glyph"_s, u"\uE81C"_s}, {u"children"_s, QVariantList()},
                    {u"detail"_s, u"0"_s}, {u"disabled"_s, true}},
                QVariantMap {{u"separator"_s, true}},
                entry(u"在“项目资料”里搜索"_s, u"\uE721"_s), entry(u"在此打开命令提示符"_s, u"\uE756"_s),
                entry(u"收藏这个文件夹"_s, u"\uE734"_s),
                QVariantMap {{u"separator"_s, true}},
                entry(u"菜单设置…"_s, u"\uE713"_s)});
            showOffScreen(window);
            pump(100);
            window->setProperty("highlighted", 3);
            shoot(window, u"style-foldermenu"_s);
            // 收藏夹 opened by the keys: its column beside the menu (#348),
            // the two as they stand side by side.
            QMetaObject::invokeMethod(window, "activate", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0), Q_ARG(QVariant, false));
            auto* column = window->findChild<QQuickWindow*>(u"folderMenuColumn1"_s);
            check(column && column->isVisible(), u"folder menu column"_s);
            if (column) {
                settle(window);
                settle(column);
                pump(300);
                const qreal dpr = window->devicePixelRatio();
                const QRect bounds = window->geometry() | column->geometry();
                QImage image(bounds.size() * dpr, QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                for (QQuickWindow* shown : {window, column}) {
                    QImage grab = shown->grabWindow();
                    grab.setDevicePixelRatio(1);
                    painter.drawImage(QPointF((shown->x() - bounds.x()) * dpr, (shown->y() - bounds.y()) * dpr), grab);
                }
                painter.end();
                check(image.save(output.filePath(u"style-foldermenu-cascade.png"_s)), u"style-foldermenu-cascade"_s);
            }
            menu.dismiss();
            window->hide();
        }
    }

    { // FolderMenuWindow with its groups at the first level (收藏夹 and 最近的文件夹 全部,
      // the favorite apps' section unfolded, 已打开的文件夹 a submenu): the rows as
      // FolderMenu groups them (favoriteGroupEntries, groupEntries, assembleGroups).
        Favorites favorites(temporary.filePath(u"favorites-inline.json"_s));
        FolderMenu menu(nullptr, &favorites);
        menu.setRecordHistory(false);
        QQmlComponent component(engine, u"WinShun"_s, u"FolderMenuWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"folderMenu"_s, QVariant::fromValue(&menu)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"folder menu inline: "_s + component.errorString());
        if (window) {
            menu.setWindow(window);
            const auto row = [](const QString& text, const QString& glyph, const QString& icon, const QString& detail = {}) {
                return QVariantMap {{u"text"_s, text}, {u"detail"_s, detail}, {u"glyph"_s, glyph}, {u"icon"_s, icon},
                    {u"action"_s, 0}};
            };
            const QString folderIcon = FileIconProvider::iconUrl({}, true);
            const QVariantList primary {row(u"项目资料"_s, u""_s, folderIcon, u"xm"_s),
                row(u"年度报告"_s, u""_s, folderIcon, u"nb"_s),
                row(u"合同扫描件.pdf"_s, u""_s, FileIconProvider::iconUrl(u"合同扫描件.pdf"_s, false))};
            const QVariantList apps {
                row(u"微信"_s, u""_s,
                    FileIconProvider::appIconUrl(u"{6D809377-6AF0-444B-8957-A3773F02200E}\\Tencent\\Weixin\\Weixin.exe"_s, false, false)),
                row(u"Visual Studio Code"_s, u""_s, FileIconProvider::appIconUrl(u"Microsoft.VisualStudioCode"_s, false, false)),
                row(u"终端"_s, u""_s, FileIconProvider::appIconUrl(u"Microsoft.WindowsTerminal_8wekyb3d8bbwe!App"_s, true, false))};
            const QVariantList recent {row(u"2026 第三季度"_s, u""_s, folderIcon), row(u"客户资料"_s, u""_s, folderIcon),
                row(u"下载"_s, u""_s, folderIcon)};
            const QVariantList windows {row(u"发票"_s, u""_s, folderIcon), row(u"照片"_s, u""_s, folderIcon)};
            QVariantList entries = FolderMenu::assembleGroups({
                FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u""_s, primary, apps, true, FolderMenu::kInlineAll),
                FolderMenu::groupEntries(u"最近的文件夹"_s, u""_s, recent, FolderMenu::kInlineAll),
                FolderMenu::groupEntries(u"已打开的文件夹"_s, u""_s, windows, 0)});
            entries.append(QVariantMap {{u"separator"_s, true}});
            entries.append(row(u"在“项目资料”里搜索"_s, u""_s, {}));
            entries.append(row(u"在此打开命令提示符"_s, u""_s, {}));
            entries.append(QVariantMap {{u"separator"_s, true}});
            entries.append(row(u"菜单设置…"_s, u""_s, {}));
            int highlight = -1; // Visual Studio Code's row
            for (int i = 0; i < entries.size(); ++i) {
                if (entries.at(i).toMap().value(u"text"_s).toString() == u"Visual Studio Code"_s)
                    highlight = i;
            }
            check(highlight >= 0, u"folder menu inline: the apps' rows unfolded"_s);
            menu.previewEntries(entries);
            showOffScreen(window);
            pump(400); // the icons, read on the provider's threads
            window->setProperty("highlighted", highlight);
            shoot(window, u"style-foldermenu-inline"_s);
            menu.dismiss();
            window->hide();
        }
    }

    { // DropPieWindow
        Favorites favorites(temporary.filePath(u"pie-favorites.json"_s));
        for (const QString& name : {u"项目资料"_s, u"年度报告"_s, u"设计素材"_s, u"客户合同"_s, u"归档备份"_s}) {
            const QString folder = temporary.filePath(name);
            QDir().mkpath(folder);
            favorites.add({Favorite::Kind::Folder, QDir::toNativeSeparators(folder), name});
        }
        piedrop::FileOperations operations;
        DropPie pie(&favorites, nullptr, &operations, {});
        QQmlComponent component(engine, u"WinShun"_s, u"DropPieWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"dropPie"_s, QVariant::fromValue(&pie)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"drop pie: "_s + component.errorString());
        if (window) {
            pie.setWindow(window);
            QElapsedTimer waiting;
            waiting.start();
            while (pie.sectors().size() < 5 && waiting.elapsed() < 5000)
                pump(20);
            check(pie.sectors().size() >= 5, u"drop pie: its folders"_s);
            QScreen* primary = QGuiApplication::primaryScreen();
            const QPoint centre = primary->geometry().center();
            const qreal scale = primary->devicePixelRatio();
            QStringList recent;
            for (const QString& name : {u"季度汇报"_s, u"设计初稿"_s, u"报销凭证"_s, u"交付归档"_s}) {
                const QString folder = temporary.filePath(u"recent/"_s + name);
                QDir().mkpath(folder);
                recent.append(QDir::toNativeSeparators(folder));
            }
            pie.setRecentFoldersForPreview(recent);
            pie.preview(POINT {LONG(std::lround(centre.x() * scale)), LONG(std::lround(centre.y() * scale))}, 1);
            const QSize size = window->size();
            showOffScreen(window);
            window->resize(size);
            pump(400); // its reveal
            shoot(window, u"style-droppie"_s, pie.drawnRect());
            pie.previewOpenRecent();
            pie.previewColumnPointer(0, 1);
            pump(120);
            shoot(window, u"style-droppie-recent"_s, pie.drawnRect());
            window->hide();
        }
    }
    say(u"style windows: %1"_s.arg(passed ? u"passed"_s : u"FAILED"_s));
    return passed;
}

int runResults(const QStringList& args)
{
    QTranslator translator;
    applyPreviewLanguage(translator, args);
    const QDir out(valueAfter(args, kResultsFlag));
    QDir().mkpath(out.path());
    const QString baseline = valueAfter(args, u"--rows-source");
    SystemTheme::setUiSize(valueAfter(args, u"--size", u"standard"_s));
    const QString corners = valueAfter(args, u"--corners", Settings::defaults().corners);
    if (corners == u"round" || corners == u"square")
        SystemTheme::setRoundedCorners(corners == u"round");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    QFont font = QGuiApplication::font();
    if (const QString family = valueAfter(args, u"--font"); !family.isEmpty())
        font.setFamily(family); // 界面字体, as chosen in the settings
    font.setStyleStrategy(QFont::NoSubpixelAntialias);
    QGuiApplication::setFont(font);
    if (args.contains(u"--clipboard-scroll"_s)) // its own engine
        return runClipScrollBench(out, args);
    QQmlApplicationEngine engine;
    engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
    engine.addImageProvider(u"clipthumb"_s, new ClipThumbnailProvider); // the clipboard rows' pictures
    if (args.contains(u"--menu-first-frame"_s))
        return checkMenuFirstFrame(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--foreground-memory"_s))
        return checkForegroundMemory(&engine, out, args.contains(u"--require-lazy-panel"_s), args.contains(u"--preload-panel"_s))
            ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--preview-interactions"_s))
        return checkPreviewInteractions(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--preview-reveal"_s))
        return checkPreviewReveal(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--archive-preview"_s) || args.contains(u"--design-preview"_s))
        return checkArchivePreview(&engine, out, valueAfter(args, u"--fixtures"), args.contains(u"--narrow"_s),
                   valueAfter(args, u"--width").toInt(), valueAfter(args, u"--design-preview"), valueAfter(args, u"--file"))
            ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--pdf-preview"_s))
        return checkPdfPreview(&engine, out, valueAfter(args, u"--file"), args.contains(u"--narrow"_s)) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--audio-preview"_s))
        return checkAudioPreview(&engine, out, args.contains(u"--narrow"_s)) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--hex-preview"_s))
        return checkHexPreview(&engine, out, args.contains(u"--narrow"_s), valueAfter(args, u"--width").toInt()) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--drop-pie-sources"_s))
        return checkDropPieSources(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--pairing-keys"_s))
        return checkResidentPlugin(&engine, out, 680, true) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-sync"_s))
        return checkClipboardInteractions(&engine, out, ClipboardCheck::Sync) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-rows"_s))
        return checkClipboardInteractions(&engine, out, ClipboardCheck::Rows) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-sizing"_s))
        return checkClipboardInteractions(&engine, out, ClipboardCheck::Sizing) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-hold-pick"_s))
        return checkClipboardHoldPick(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-clear"_s))
        return checkClipboardClear(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--list-row-names"_s))
        return checkListRowNames(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--navigation-workflows"_s))
        return checkNavigationWorkflows(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--row-states"_s))
        return checkRowStatesPoster(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--panel-opened-tag"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkPanelOpenedTag(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--rows-hold"_s))
        return checkRowsHold(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--search-experience"_s))
        return checkSearchExperience(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--approximate-note"_s))
        return checkApproximateNote(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--apps-grid"_s))
        return checkAppsGrid(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--tray-app-row"_s))
        return checkTrayAppRow(&engine, out, valueAfter(args, u"--width").toInt()) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--icon-stand-in"_s))
        return checkIconStandIn(&engine, out) ? 0 : 4; // the held lookup is named in the log, as it should be
    if (args.contains(u"--placeholder"_s))
        QLocale::setDefault(QLocale(previewLanguage(args)));
    if (args.contains(u"--home-apps"_s) || args.contains(u"--placeholder"_s))
        return checkHomeApps(&engine, out, args.contains(u"--placeholder"_s)) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--spreadsheet-preview"_s))
        return checkSpreadsheetPreview(&engine, out, valueAfter(args, u"--width").toInt()) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--content-pane"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkContentPane(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--exclude-folder-menu"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkExcludeFolderMenu(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--preferred-folders"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkPreferredFolders(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--plugin-suggest"_s)) {
        QLocale::setDefault(QLocale(previewLanguage(args)));
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkPluginSuggest(&engine, out, args.contains(u"--narrow"_s) ? 640 : valueAfter(args, u"--width").toInt())
            ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--plugin-favorite-reopen"_s) || args.contains(u"--empty-footer"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkFavoriteTiles(&engine, out, args.contains(u"--empty-footer"_s)) ? std::min(g_warnings, 100) : 4;
    }
    ResultModel results;
    results.setThumbnails(false); // synthetic paths: no thumbnail handler or real file access
    engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
    SearchResults rows;
    const bool latin = args.contains(u"--latin-names"_s);
    const bool numbered = args.contains(u"--numbered-names"_s);
    const bool kanaNames = args.contains(u"--kana-names"_s);
    const bool chinese = args.contains(u"--chinese-names"_s);
    const bool namePreview = latin || numbered || kanaNames || chinese;
    QStringList names;
    QStringList highlights;
    QString parent;
    if (chinese) {
        names = {u"图书馆"_s, u"圖書館"_s, u"图書館"_s, u"H₂O"_s, u"m²"_s, u"圖書館 H₂O"_s, u"装订 m²"_s, u"附录"_s};
        highlights = {u"图书馆"_s, u"h2o"_s, u"m2"_s};
        parent = u"F:\\資料\\圖書館\\"_s;
    } else if (kanaNames) {
        names = {u"がいど"_s, u"ガイド"_s, u"ｶﾞｲﾄﾞ"_s, u"か\u3099いと\u3099"_s, u"旅ガイド"_s,
            u"東京がいど"_s, u"旅行ｶﾞｲﾄﾞ"_s, u"ガイドブック"_s};
        highlights = {u"がいど"_s};
        parent = u"F:\\旅行\\日本\\"_s;
    } else if (numbered) {
        names = {u"第10章"_s, u"第⑩章"_s, u"第１０章"_s, u"❿ Notes"_s, u"➉ Design"_s, u"⓾ Stage"_s,
            u"Step ➓"_s, u"附录"_s};
        highlights = {u"10"_s};
        parent = u"F:\\Notes\\第⑩章\\"_s;
    } else if (latin) {
        names = {u"Cafe Strasse"_s, u"Café Straße"_s, u"Cafe\u0301 Straße"_s, u"Ｃａｆｅ Ｓｔｒａｓｓｅ"_s,
            u"CAFÉ STRAẞE"_s, u"Straße · Café"_s, u"Berlin – Café Hauptstraße"_s, u"Café Müller"_s};
        highlights = {u"cafe"_s, u"strasse"_s};
        parent = u"F:\\Berlin\\Gartenstraße\\"_s;
    } else {
        names = {u"设计"_s, u"图纸"_s, u"照片"_s, u"合同"_s, u"资料"_s, u"归档"_s, u"参考"_s, u"备份"_s};
        highlights = {u"项目资料"_s};
        parent = u"F:\\项目资料\\2026\\客户项目\\工程设计与交付文档\\机械设备\\最终确认版本\\"_s;
    }
    for (const QString& name : names) {
        SearchResult row;
        row.name = name;
        row.path = parent + name;
        row.isDir = true;
        row.recent = true;
        row.modified = static_cast<std::uint32_t>(QDateTime::currentSecsSinceEpoch() - 86400);
        rows.push_back(row);
    }
    results.assign(std::move(rows), highlights, {}, chinese);
    engine.rootContext()->setContextProperty(u"previewResults"_s, &results);
    QString qml = uR"(
        import QtQuick
        import WinShun
        %1
        Window {
            id: window
            property bool folderMode: false
            readonly property int previewRowHeight: folderMode ? 40 : Theme.rowHeight
            width: 800; height: 60 + 8 * previewRowHeight
            color: Theme.background
            property alias hints: hints
            property alias field: field
            property alias resultList: resultList
            property bool sizeOrder: false
            property bool showFileSize: false
            property bool showDate: true
            Binding { target: previewResults; property: "highlightColor"; value: Theme.matchColor }
            Binding { target: previewResults; property: "highlightWeight"; value: Theme.matchWeight }
            NumberHints { id: hints; key: Qt.Key_Control; listening: true }
            TextInput {
                id: field
                x: 20; y: 16; width: parent.width - 40
                text: "%4"; color: Theme.text; font.pixelSize: Theme.uiTitle
                focus: true; cursorVisible: false
                Keys.onPressed: event => hints.press(event)
                Keys.onReleased: event => hints.release(event)
            }
            ListView {
                id: resultList
                y: 60; width: parent.width; height: 8 * window.previewRowHeight
                model: previewResults; currentIndex: -1
                delegate: %2ResultRow {
                    objectName: "metadataRow-" + index
                    compact: window.folderMode
                    width: resultList.width
                    height: heading ? structuredHeight : structured && !dense ? Math.max(window.previewRowHeight, structuredHeight) : window.previewRowHeight
                    hint: index + 1; hintTaken: index < 3
                    %3
                }
            }
        }
    )"_s.arg(baseline.isEmpty() ? QString() : u"import \"%1\" as Baseline"_s.arg(QUrl::fromLocalFile(baseline).toString()),
             baseline.isEmpty() ? QString() : u"Baseline."_s,
             baseline.isEmpty() ? u"hintOpacity: hints.hintOpacity; reserveHintSpace: hints.key >= 0 && hints.mode !== 'off'; showSize: window.showFileSize || window.sizeOrder; showModified: window.showDate"_s : QString(),
             namePreview ? highlights.join(u' ') : u"文件夹 · 可读性预览"_s);
    QQmlComponent component(&engine);
    component.setData(qml.toUtf8(), QUrl(u"qrc:/results-preview.qml"_s));
    auto* window = qobject_cast<QQuickWindow*>(component.create());
    if (!window) {
        say(component.errorString());
        return 3;
    }
    if (namePreview) {
        window->setWidth(valueAfter(args, u"--width", u"640"_s).toInt());
        window->setProperty("folderMode", window->width() < 640); // below the launcher's minimum, use the folder box
    }
    QTimer watchdog;
    // GitHub #116's readouts wait about 30 s for a server that never answers,
    // and the file gallery's checks have grown past a minute and a half
    // (cut short at 90 s, the clipboard's and the last rows' never ran).
    armWatchdog(watchdog, 240);
    showOffScreen(window);
    settle(window);
    pump(500);
    auto* hints = window->property("hints").value<QObject*>();
    auto* field = window->property("field").value<QObject*>();
    bool saved = true;
    const auto grab = [&](const QString& name) {
        saved = saveGrab(window, out.filePath(name + u".png"_s)) && saved;
    };
    const auto key = [&](QEvent::Type type) {
        QKeyEvent event(type, Qt::Key_Control, Qt::ControlModifier);
        QCoreApplication::sendEvent(field, &event);
    };
    hints->setProperty("mode", u"always"_s);
    const bool picked = args.contains(u"--picked"_s);
    if (picked) { // rows 2 and 5 picked (Ctrl+click): the style's highlight on rows that are not current
        const QString folder = u"F:\\项目资料\\2026\\客户项目\\工程设计与交付文档\\机械设备\\最终确认版本\\"_s;
        results.setSelection({folder + u"图纸"_s, folder + u"资料"_s});
        pump(600); // past any fade
    }
    pump(150);
    grab(u"always"_s);
    if (numbered) {
        // The two highlighted full-width digits fit even at the folder
        // minimum. A second elision by Text must not turn １０ into １.
        auto* row = visualNamed(window->contentItem(), u"metadataRow-2"_s);
        auto* title = row ? visualNamed(row, u"resultTitle"_s) : nullptr;
        if (!title || title->property("truncated").toBool() || !title->property("text").toString().contains(u"１０")) {
            qWarning("preview: the full-width 10 is not fully visible");
            saved = false;
        }
    }
    if (chinese) {
        // At the folder minimum the two hits might not fit together.
        // The first one still fits, just as it does by itself in row 1.
        auto* row = visualNamed(window->contentItem(), u"metadataRow-5"_s);
        auto* title = row ? visualNamed(row, u"resultTitle"_s) : nullptr;
        if (!title || title->property("truncated").toBool() || !title->property("text").toString().contains(u"圖書館")) {
            qWarning("preview: the first hit in a multi-term name was cut");
            saved = false;
        }
        for (int i = 0; i < 5; ++i) {
            const auto span = results.data(results.index(i), ResultModel::NameMatchesRole).toList();
            if (span.size() != 2 || span[0].toInt() != 0 || span[1].toInt() != names[i].size()) {
                qWarning("preview: incomplete name highlight in row %d", i);
                saved = false;
            }
        }
    }
    if (kanaNames) {
        auto* row = visualNamed(window->contentItem(), u"metadataRow-3"_s);
        auto* title = row ? visualNamed(row, u"resultTitle"_s) : nullptr;
        if (!title || title->property("truncated").toBool() || !title->property("text").toString().contains(u"がいど")
            || results.data(results.index(3), ResultModel::NameRole).toString() != names[3]) {
            qWarning("preview: decomposed kana must render as whole syllables without changing the source name");
            saved = false;
        }
        for (int i = 0; i < 4; ++i) {
            const auto span = results.data(results.index(i), ResultModel::NameMatchesRole).toList();
            if (span.size() != 2 || span[0].toInt() != 0 || span[1].toInt() != names[i].size()) {
                qWarning("preview: incomplete kana highlight in row %d", i);
                saved = false;
            }
        }
    }
    if (!baseline.isEmpty() || picked || namePreview)
        return finish(window, saved);
    hints->setProperty("mode", u"held"_s);
    pump(100);
    grab(u"held-idle"_s);
    key(QEvent::KeyPress);
    pump(100);
    grab(u"held-100ms"_s);
    pump(200);
    grab(u"held-300ms"_s);
    if (!hints->property("shown").toBool())
        qWarning("preview: held Ctrl did not show hints");
    key(QEvent::KeyRelease);
    // Off-screen windows do not get every display frame: finish the fade
    // with explicit frames before recording its settled state.
    QElapsedTimer fade;
    fade.start();
    do {
        pump(20);
        (void)window->grabWindow();
    } while (hints->property("hintOpacity").toReal() > 0 && fade.elapsed() < 500);
    settle(window, 2); // the GPU grab can still hold the preceding frame
    grab(u"held-released"_s);
    for (int tap = 0; tap < 2; ++tap) {
        key(QEvent::KeyPress);
        pump(40);
        key(QEvent::KeyRelease);
        pump(40);
        if (hints->property("hintOpacity").toReal() != 0)
            qWarning("preview: quick Ctrl tap flashed hints");
    }
    grab(u"quick-taps"_s);
    hints->setProperty("mode", u"off"_s);
    key(QEvent::KeyPress);
    pump(300);
    grab(u"off"_s);
    key(QEvent::KeyRelease);
    if (args.contains(u"--footer-tip"_s))
        return finish(window, checkFooterTip(&engine, out, valueAfter(args, u"--width", u"760"_s).toInt()) && saved);
    if (args.contains(u"--footer-status"_s))
        return finish(window, checkResidentPlugin(&engine, out, valueAfter(args, u"--width", u"760"_s).toInt(), false) && saved);
    if (args.contains(u"--shortcut-panel"_s))
        return finish(window, checkShortcutPanels(&engine, out) && saved);
    if (args.contains(u"--search-caret"_s))
        return finish(window, checkSearchCaret(&engine, out) && saved);
    if (args.contains(u"--row-hotkey"_s))
        return finish(window, checkRowHotkey(&engine, out) && saved);
    if (args.contains(u"--keyword-scope"_s))
        return finish(window, checkKeywordScope(&engine, out) && saved);
    if (args.contains(u"--style-windows"_s))
        return finish(window, checkStyleWindows(&engine, out) && saved);
    if (args.contains(u"--search-navigation"_s)) {
        try {
            checkLauncherFilters(window, &engine, out, true, true);
            return finish(window, saved);
        } catch (const std::exception& error) {
            say(QString::fromUtf8(error.what()));
            return finish(window, false);
        }
    }
    if (args.contains(u"--file-type-folder"_s)) {
        bool passed = true;
        checkLauncherFilters(window, &engine, out, false, false, &passed);
        const bool sortPassed = checkPanelSortSelection(&engine, out);
        passed = passed && sortPassed;
        say(passed ? u"文件类型范围与面板排序选中：验证通过"_s : u"文件类型范围或面板排序选中验证失败"_s);
        return finish(window, passed && saved);
    }
    if (args.contains(u"--file-metadata"_s)) {
        checkLauncherFilters(window, &engine, out, false);
        saved = checkClipboardInteractions(&engine, out) && saved;
    }
    // --row-metadata: just the six size/date combinations and their layout,
    // without running the clipboard and filter workflows.
    if (args.contains(u"--file-metadata"_s) || args.contains(u"--row-metadata"_s)) {
        SearchResults files;
        const QDateTime when(QDate(2024, 3, 5), QTime(14, 32));
        const QDateTime now(QDate(2026, 10, 25), QTime(15, 0));
        const auto stamp = static_cast<std::uint32_t>(when.toSecsSinceEpoch());
        const QString withTime = ResultModel::modifiedText(stamp, now, true);
        const QString withoutTime = ResultModel::modifiedText(stamp, now, false);
        if (withTime == withoutTime || !withTime.contains(QLocale().toString(when.time(), QLocale::ShortFormat)))
            qWarning("preview: older dates lost their modification time");
        for (int i = 0; i < 8; ++i) {
            SearchResult file;
            file.name = u"项目交付与验收报告-%1.pdf"_s.arg(i + 1);
            file.path = u"F:\\项目资料\\2026\\"_s + file.name;
            file.modified = stamp;
            file.size = (8 - i) * 1234567;
            files.append(file);
        }
        results.assign(std::move(files), {});
        results.setShowModifiedTime(true);
        field->setProperty("text", u"文件修改时间"_s);
        settle(window);
        grab(u"date-time"_s);
        window->setProperty("showFileSize", true);
        field->setProperty("text", u"文件大小与修改时间"_s);
        settle(window);
        grab(u"size-and-date"_s);
        window->setProperty("showDate", false);
        field->setProperty("text", u"只显示文件大小"_s);
        settle(window);
        grab(u"size-only"_s);
        window->setProperty("showFileSize", false);
        window->setProperty("sizeOrder", true);
        field->setProperty("text", u"按大小排序"_s);
        settle(window);
        grab(u"size-order"_s);

        // Real delegates/model over edge fixtures: unknown is blank, zero is
        // not, and folders/apps never pretend to have an aggregate size.
        SearchResults edges;
        for (int i = 0; i < 8; ++i)
            edges.append(*results.at(i));
        edges[1].size = 0;
        edges[2].size = -1;
        edges[3].isDir = true;
        edges[4].app = AppKind::Desktop;
        edges[5].modified = 0;
        edges[6].line = 12;
        edges[6].snippet = u"在文档中找到的内容"_s;
        edges[7].name = u"名称很长的项目交付与验收报告-最终确认版本-v3.pdf"_s;
        results.assign(std::move(edges), {});
        auto* list = window->property("resultList").value<QObject*>();
        struct MetadataMode { bool size; bool date; bool sort; };
        const MetadataMode modes[]{{false, true, false}, {true, true, false}, {true, false, false},
            {false, false, false}, {false, false, true}, {false, true, true}};
        for (const int width : {640, 760}) {
            window->setWidth(width);
            for (const auto mode : modes) {
                window->setProperty("showFileSize", mode.size);
                window->setProperty("showDate", mode.date);
                window->setProperty("sizeOrder", mode.sort);
                for (const int current : {-1, 0}) {
                    list->setProperty("currentIndex", current);
                    settle(window, 2);
                    for (int i = 0; i < results.count(); ++i) {
                        QQuickItem* row = visualNamed(window->contentItem(), u"metadataRow-%1"_s.arg(i));
                        QQuickItem* size = row ? visualNamed(row, u"fileSizeLabel"_s) : nullptr;
                        QQuickItem* date = row ? visualNamed(row, u"modifiedLabel"_s) : nullptr;
                        QQuickItem* meta = row ? visualNamed(row, u"resultMetadata"_s) : nullptr;
                        QQuickItem* text = row ? visualNamed(row, u"resultText"_s) : nullptr;
                        if (!size || !date || !meta || !text) {
                            qWarning("preview: missing metadata delegate %d", i);
                            continue;
                        }
                        const QString sizeText = results.data(results.index(i), ResultModel::SizeRole).toString();
                        const QString dateText = results.data(results.index(i), ResultModel::ModifiedRole).toString();
                        const bool sizeVisible = (mode.size || mode.sort) && !sizeText.isEmpty();
                        const bool dateVisible = mode.date && !dateText.isEmpty();
                        // Hidden labels must not lay out values. Turning them
                        // back on must still pick up the current row.
                        if (size->isVisible() != sizeVisible || date->isVisible() != dateVisible
                            || size->property("text").toString() != (sizeVisible ? sizeText : QString())
                            || date->property("text").toString() != (dateVisible ? dateText : QString()))
                            qWarning("preview: wrong metadata for row %d", i);
                        if (meta->isVisible() && (text->width() < 0 || text->x() + text->width() + 15 > meta->x()
                            || meta->x() + meta->width() > row->width()))
                            qWarning("preview: metadata overlaps text or leaves row %d", i);
                        // Two lines set on the name's and the folder's baselines (ResultRow):
                        // their boxes may touch, their letters must not. A line's letters
                        // stand on its baseline, no taller than its font.
                        const auto baseline = [](QQuickItem* label) { return label->y() + label->property("baselineOffset").toReal(); };
                        // 密集 (GitHub #352): side by side on one baseline, 12 apart.
                        const bool sideBySide = SystemTheme::uiSize() == u"dense";
                        if (sizeVisible && dateVisible
                            && (sideBySide ? size->x() + size->width() + 12 > date->x() + 0.5
                                           : baseline(date) - baseline(size) < date->property("font").value<QFont>().pixelSize()))
                            qWarning("preview: size and date overlap in row %d", i);
                    }
                }
            }
            grab(u"metadata-edges-%1"_s.arg(width));
        }
        say(u"file metadata: real delegates/model, six display combinations at 640/760px, selected/idle, zero/unknown/folder/app/content checked"_s);
    }
    say(u"renderer D3D11, DPR %1; Qt events only, not a global double-Ctrl gesture"_s.arg(window->devicePixelRatio()));
    return finish(window, saved);
}

} // namespace ws::preview

#pragma optimize("", on)
