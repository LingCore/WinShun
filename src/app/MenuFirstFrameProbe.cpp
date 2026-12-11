#include "MenuFirstFrameProbe.h"

#include "AppCatalog.h"
#include "Clipboard.h"
#include "History.h"
#include "IndexService.h"
#include "Launcher.h"
#include "Placement.h"
#include "Preview.h"
#include "SearchEngine.h"
#include "SystemCatalog.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "platform/ClipboardWatcher.h"
#include "platform/MemoryCensus.h"
#include "platform/WindowEffects.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlatformSurfaceEvent>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>

#include <atomic>
#include <memory>

using namespace Qt::StringLiterals;

namespace ws::preview {
namespace {

void settle(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// The item called `name` in `item`'s visual tree.
QQuickItem* itemNamed(QQuickItem* item, const QString& name)
{
    if (!item || item->objectName() == name)
        return item;
    for (QQuickItem* child : item->childItems()) {
        if (QQuickItem* found = itemNamed(child, name))
            return found;
    }
    return nullptr;
}

QJsonObject memoryAt(const QString& stage)
{
    const memory::Census c = memory::census(false);
    return {{u"stage"_s, stage}, {u"commit_mb"_s, c.commit / 1048576.0},
        {u"private_working_set_mb"_s, c.privateWorkingSet / 1048576.0},
        {u"video_dedicated_mb"_s, c.videoDedicated / 1048576.0}, {u"video_shared_mb"_s, c.videoShared / 1048576.0}};
}

// When a window of the probe's gets its device and draws its first frame,
// stamped from the render thread; and how many windows were made. Whether a
// menu is seen before it is drawn is not told here (the probe's windows are
// all cloaked, its menu with its launcher): tst_popupreveal and the live
// test in docs/validation/menu-first-show-live look at that.
class FrameClock : public QObject
{
public:
    explicit FrameClock(QQuickWindow* launcher) : m_launcher(launcher) { m_clock.start(); }

    qint64 now() const { return m_clock.nsecsElapsed(); }
    void reset()
    {
        m_device = -1;
        m_frame = -1;
    }
    qint64 device() const { return m_device.load(); }
    qint64 frame() const { return m_frame.load(); }
    int windowsMade() const { return m_made; }

    void track(QQuickWindow* window)
    {
        if (!window || m_tracked.contains(window))
            return;
        m_tracked.insert(window);
        connect(window, &QQuickWindow::sceneGraphInitialized, this, [this] {
            qint64 none = -1;
            m_device.compare_exchange_strong(none, now());
        }, Qt::DirectConnection);
        connect(window, &QQuickWindow::frameSwapped, this, [this] {
            qint64 none = -1;
            m_frame.compare_exchange_strong(none, now());
        }, Qt::DirectConnection);
        connect(window, &QObject::destroyed, this, [this, window] { m_tracked.remove(window); });
    }

protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::PlatformSurface
            && static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
            if (auto* window = qobject_cast<QQuickWindow*>(object); window && window != m_launcher) {
                ++m_made;
                track(window);
            }
        }
        return false;
    }

private:
    QQuickWindow* m_launcher;
    QElapsedTimer m_clock;
    std::atomic<qint64> m_device {-1};
    std::atomic<qint64> m_frame {-1};
    QSet<QQuickWindow*> m_tracked;
    int m_made = 0;
};

} // namespace

bool checkMenuFirstFrame(QQmlEngine* engine, const QDir& output)
{
    bool passed = true;
    QJsonArray checks, openings, samples;
    const auto check = [&](bool okay, const QString& name) {
        passed &= okay;
        checks.append(QJsonObject {{u"check"_s, name}, {u"passed"_s, okay}});
        note((okay ? u"ok: "_s : u"FAILED: "_s) + name);
    };
    QTemporaryDir profile;
    const QString file = profile.filePath(u"menu-probe.txt"_s);
    if (QFile f(file); f.open(QIODevice::WriteOnly))
        f.write("menu probe");
    IndexService index(profile.filePath(u"index"_s), {});
    AppCatalog apps;
    apps.setApps(std::make_shared<const AppList>());
    SystemCatalog places;
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(profile.filePath(u"history.txt"_s));
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.results()->setThumbnails(false);
    launcher.setFileCopier([](const QStringList&) {});
    launcher.setFolderOpener([](const QString&) { return true; });
    ClipStore store(profile.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"isolated clipboard opens"_s);
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(profile.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);

    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"production Main loads: "_s + component.errorString());
    if (!window)
        return false;
    FrameClock clock(window);
    qApp->installEventFilter(&clock);
    // On the screen (the menu is placed by it), cloaked: neither it nor its
    // menu (an owned window, cloaked with it) is seen.
    window->setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    window->setProperty("_q_showWithoutActivating", true);
    const QRect area = QGuiApplication::primaryScreen()->availableGeometry();
    window->setPosition(area.topLeft() + QPoint(40, 40));
    window->create();
    win::setCloaked(window, true);
    frame.setWindow(window);
    placement.setWindow(window);
    launcher.setWindow(window);
    window->resize(760, 420);
    window->show();
    settle(500);
    SearchResult row;
    row.name = u"menu-probe.txt"_s;
    row.path = file;
    launcher.results()->assign({row}, {});
    settle(300);

    // The row menu of `owner` (the launcher, or the clipboard's page).
    const auto menuOf = [](QObject* owner) {
        return owner ? qobject_cast<QQuickWindow*>(owner->property("contextMenu").value<QObject*>()) : nullptr;
    };
    // Row 0 of `owner` right-clicked (from the keyboard: placed under the
    // row), until its menu has drawn a frame; then closed.
    const auto open = [&](const QString& what, QObject* owner = nullptr) {
        owner = owner ? owner : window;
        QPointer<QQuickWindow> before = menuOf(owner);
        clock.track(before);
        const int madeBefore = clock.windowsMade();
        clock.reset();
        const qint64 start = clock.now();
        QMetaObject::invokeMethod(owner, "openContextMenu", Q_ARG(QVariant, 0), Q_ARG(QVariant, QVariant()));
        const qint64 returned = clock.now();
        QElapsedTimer waited;
        waited.start();
        while (clock.frame() < 0 && waited.elapsed() < 8000)
            settle(1);
        QQuickWindow* menu = menuOf(owner);
        const auto ms = [&](qint64 at) { return at < 0 ? -1.0 : (at - start) / 1e6; };
        const QJsonObject opening {{u"what"_s, what}, {u"new_window"_s, clock.windowsMade() > madeBefore},
            {u"same_window_as_before"_s, before && menu == before.data()},
            {u"gui_thread_held_ms"_s, ms(returned)}, {u"device_made_ms"_s, ms(clock.device())},
            {u"first_frame_ms"_s, ms(clock.frame())}, {u"menu_visible"_s, menu && menu->isVisible()},
            {u"menu_open"_s, owner->property("menuOpen").toBool()}};
        note(u"menu %1: %2"_s.arg(what, QString::fromUtf8(QJsonDocument(opening).toJson(QJsonDocument::Compact))));
        openings.append(opening);
        check(clock.frame() >= 0, what + u": the menu draws a frame"_s);
        check(opening.value(u"menu_open"_s).toBool(), what + u": the menu is open"_s);
        if (owner == window)
            QMetaObject::invokeMethod(window, "closeContextMenu", Q_ARG(QVariant, false));
        else
            QMetaObject::invokeMethod(owner, "closeContextMenu");
        settle(200);
        return opening;
    };
    // `owner`'s menu drawn ahead by `prewarm` (on the window holding it):
    // seen by no one, nor taken for open meanwhile, and hidden again.
    const auto drawAhead = [&](const QString& what, QObject* prewarm, QObject* owner) {
        clock.track(menuOf(owner));
        clock.reset();
        const qint64 start = clock.now();
        QMetaObject::invokeMethod(prewarm, "prewarmMenus");
        const bool takenForOpen = owner->property("menuOpen").toBool();
        QElapsedTimer waited;
        waited.start();
        while ((clock.frame() < 0 || (menuOf(owner) && menuOf(owner)->isVisible())) && waited.elapsed() < 8000)
            settle(1);
        const QJsonObject prewarmed {{u"first_frame_ms"_s, clock.frame() < 0 ? -1.0 : (clock.frame() - start) / 1e6},
            {u"hidden_after_ms"_s, (clock.now() - start) / 1e6}};
        note(u"%1: "_s.arg(what) + QString::fromUtf8(QJsonDocument(prewarmed).toJson(QJsonDocument::Compact)));
        openings.append(QJsonObject {{u"what"_s, what}, {u"detail"_s, prewarmed}});
        check(clock.frame() >= 0 && menuOf(owner) && !menuOf(owner)->isVisible(), what + u": drawn, then hidden again"_s);
        check(!takenForOpen, what + u": not taken for an open menu meanwhile"_s);
        settle(300);
    };

    samples.append(memoryAt(u"launcher_shown_no_menu"_s));
    // As the app does once the launcher is up, should Main have it (the
    // menus drawn ahead): the time it takes.
    const bool canPrewarm = window->metaObject()->indexOfMethod("prewarmMenus()") >= 0;
    if (canPrewarm)
        drawAhead(u"prewarm"_s, window, window);
    const QJsonObject first = open(u"first right-click"_s);
    samples.append(memoryAt(u"menu_made_and_closed"_s));
    const QJsonObject again = open(u"second right-click"_s);
    window->hide(); // the launcher goes (Esc, a click elsewhere) and comes back
    settle(400);
    samples.append(memoryAt(u"launcher_hidden"_s));
    window->show();
    settle(500);
    const QJsonObject reopened = open(u"first right-click after the launcher was shown again"_s);
    const QJsonObject reopenedAgain = open(u"second right-click after that"_s);

    const auto quick = [](const QJsonObject& o) { return o.value(u"first_frame_ms"_s).toDouble() >= 0
        && !o.value(u"new_window"_s).toBool() && o.value(u"device_made_ms"_s).toDouble() < 0; };
    check(quick(again), u"a second right-click reuses the drawn menu"_s);
    check(quick(reopened), u"the first right-click after showing the launcher again reuses the drawn menu"_s);
    check(quick(reopenedAgain), u"the second right-click after that reuses the drawn menu"_s);
    if (canPrewarm)
        check(quick(first), u"the first right-click of all finds the menu drawn ahead"_s);

    // The clipboard window's row menu, drawn ahead as the app does once that
    // window has been drawn ahead itself (App::finishClipPrewarm), then
    // right-clicked with the window shown; and kept as the window goes.
    store.add(ClipCapture {.kind = ClipKind::Text, .text = u"菜单实测"_s, .source = u"记事本"_s}, QDateTime::currentMSecsSinceEpoch());
    clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
    clipboard.setActive(true);
    clipboard.handleShown();
    Placement clipPlacement(profile.filePath(u"clipboard-state.ini"_s), u"Clipboard"_s);
    WindowFrame clipFrame(false);
    QQmlComponent clipComponent(engine, u"WinShun"_s, u"ClipboardWindow"_s);
    std::unique_ptr<QObject> clipRoot(clipComponent.createWithInitialProperties({{u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&clipPlacement)}, {u"frame"_s, QVariant::fromValue(&clipFrame)}}));
    auto* clipWindow = qobject_cast<QQuickWindow*>(clipRoot.get());
    check(clipWindow != nullptr, u"production ClipboardWindow loads: "_s + clipComponent.errorString());
    if (clipWindow && clipWindow->metaObject()->indexOfMethod("prewarmMenus()") >= 0) {
        clipWindow->setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        clipWindow->setProperty("_q_showWithoutActivating", true);
        clipWindow->setPosition(area.topLeft() + QPoint(40, 40));
        clipWindow->create();
        win::setCloaked(clipWindow, true);
        clipFrame.setWindow(clipWindow);
        clipPlacement.setWindow(clipWindow);
        clipWindow->resize(520, 420);
        clipWindow->show();
        clipboard.handlePlaced();
        clipboard.setSeen(true);
        settle(500);
        clipWindow->hide(); // as the app's prewarm leaves it
        settle(200);
        QObject* page = itemNamed(clipWindow->contentItem(), u"clipboardPage"_s);
        check(page != nullptr, u"production clipboard page"_s);
        if (page) {
            samples.append(memoryAt(u"clipboard_window_drawn_ahead"_s));
            drawAhead(u"clipboard prewarm"_s, clipWindow, page);
            samples.append(memoryAt(u"clipboard_menu_drawn_ahead"_s));
            clipWindow->show();
            settle(500);
            const QPointer<QQuickWindow> drawn = menuOf(page);
            check(quick(open(u"clipboard first right-click"_s, page)), u"the clipboard's first right-click finds the menu drawn ahead"_s);
            clipWindow->hide();
            settle(300);
            check(drawn && menuOf(page) == drawn.data(), u"the clipboard, hidden, keeps its menu window"_s);
        }
    }
    check(!window->isActive(), u"probe never takes desktop focus"_s);
    qApp->removeEventFilter(&clock);

    QFile report(output.filePath(u"menu-first-frame.json"_s));
    if (!report.open(QIODevice::WriteOnly))
        return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, passed}, {u"checks"_s, checks}, {u"openings"_s, openings},
        {u"memory"_s, samples}}).toJson());
    return passed;
}

} // namespace ws::preview
