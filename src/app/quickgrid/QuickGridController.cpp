#include "QuickGridController.h"

#include "Favorites.h"
#include "FileIconProvider.h"
#include "FileIndex.h"
#include "History.h"
#include "IndexService.h"
#include "Launcher.h"
#include "PathText.h"
#include "SearchEngine.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"

#include <QDateTime>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMetaObject>
#include <QScreen>
#include <QThreadPool>
#include <QWindow>

#include <utility>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

bool isUncPath(QStringView path) noexcept
{
    return path.startsWith(u"\\\\") || path.startsWith(u"//");
}

QString fallbackDisplayName(const QString& path)
{
    if (isAppLaunchPath(path))
        return appIdOf(path);
    const QFileInfo fi(path);
    const QString name = fi.fileName();
    return name.isEmpty() ? path : name;
}

bool canElevateItem(const QuickGridItem& item)
{
    if (!item.available)
        return false;
    if (item.result.isApp())
        return item.result.elevatable;
    if (item.result.isDir)
        return false;
    return shell::canRunAsAdministrator(item.path);
}

bool canRevealItem(const QuickGridItem& item)
{
    if (!item.available)
        return false;
    if (item.result.isApp())
        return !item.result.target.isEmpty();
    return !item.path.isEmpty();
}

bool canCopyPathItem(const QuickGridItem& item)
{
    if (item.result.isApp())
        return !item.result.target.isEmpty();
    return !item.path.isEmpty() && !isAppLaunchPath(item.path);
}

} // namespace

QuickGridController::QuickGridController(
    QString storePath,
    History* history,
    AppCatalog* appCatalog,
    IndexService* indexService,
    Favorites* favorites,
    Launcher* launcher,
    QObject* parent)
    : QObject(parent)
    , m_store(std::move(storePath), this)
    , m_model(this)
    , m_history(history)
    , m_appCatalog(appCatalog)
    , m_indexService(indexService)
    , m_favorites(favorites)
    , m_launcher(launcher)
{
    m_store.load();
    m_lastColumns = m_store.columns();
    m_lastRows = m_store.rows();

    m_syncTimer.setSingleShot(true);
    m_syncTimer.setInterval(0);
    connect(&m_syncTimer, &QTimer::timeout, this, &QuickGridController::syncVisibility);

    connect(&m_store, &QuickGridStore::changed, this, [this] {
        emit interactionChanged();
        if (!m_store.enabled()) {
            releaseIdleResources();
            m_store.setLiveStatus(0, tr("已关闭九宫格"));
            return;
        }
        if (m_lastColumns != m_store.columns() || m_lastRows != m_store.rows()) {
            m_lastColumns = m_store.columns();
            m_lastRows = m_store.rows();
            emit menuCloseRequested();
            emit tooltipDismissRequested();
            ++m_probeGen;
        }
        m_rankingDirty = true;
        refreshSlots(true);
        scheduleSync();
    });

    connect(&m_store, &QuickGridStore::refreshRequested, this, &QuickGridController::refreshNow);

    if (m_appCatalog) {
        connect(m_appCatalog, &AppCatalog::changed, this, [this] {
            if (!m_store.enabled())
                return;
            rebuildAppIndex();
            m_rankingDirty = true;
            // Do not reshuffle mid-session; refresh on next reveal.
            if (!m_sessionActive)
                scheduleSync();
        });
    }

    if (m_launcher) {
        connect(m_launcher, &Launcher::queryChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcher, &Launcher::scopeChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcher, &Launcher::panelChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcher, &Launcher::inTaskbarBoxChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcher, &Launcher::resultOptionsChanged, this, &QuickGridController::interactionChanged);
        connect(m_launcher, &Launcher::historyChanged, this, [this] {
            if (!m_store.enabled())
                return;
            m_rankingDirty = true;
            // Privacy invariant: if history was disabled or cleared, drop auto items immediately.
            const bool historyOff = !m_launcher->queryHistoryEnabled();
            const bool historyEmpty = !m_history || m_history->items().isEmpty();
            if (historyOff || historyEmpty) {
                refreshSlots(false);
                scheduleSync();
            }
        });
    }

    // Do not scan history in constructor (before Settings::recordHistory is applied).
    if (!m_store.enabled())
        m_store.setLiveStatus(0, tr("已关闭九宫格"));
}

QuickGridController::~QuickGridController()
{
    ++m_probeGen;
    destroyGridWindow();
}

void QuickGridController::setLauncherWindow(QWindow* launcherWindow)
{
    if (m_launcherWindow == launcherWindow)
        return;
    if (m_launcherWindow)
        m_launcherWindow->disconnect(this);
    m_launcherWindow = launcherWindow;
    if (m_launcherWindow) {
        connect(m_launcherWindow, &QWindow::xChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcherWindow, &QWindow::yChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcherWindow, &QWindow::widthChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcherWindow, &QWindow::heightChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcherWindow, &QWindow::windowStateChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcherWindow, &QWindow::screenChanged, this, [this] {
            connectLauncherScreen();
            scheduleSync();
        });
        connectLauncherScreen();
    }
    scheduleSync();
}

void QuickGridController::connectLauncherScreen()
{
    if (m_launcherScreen)
        m_launcherScreen->disconnect(this);
    m_launcherScreen = m_launcherWindow ? m_launcherWindow->screen() : nullptr;
    if (m_launcherScreen) {
        connect(m_launcherScreen, &QScreen::availableGeometryChanged, this, &QuickGridController::scheduleSync);
        connect(m_launcherScreen, &QScreen::logicalDotsPerInchChanged, this, &QuickGridController::scheduleSync);
    }
}

void QuickGridController::setPreviewWindow(QWindow* previewWindow)
{
    if (m_previewWindow == previewWindow)
        return;
    if (m_previewWindow)
        m_previewWindow->disconnect(this);
    m_previewWindow = previewWindow;
    if (m_previewWindow) {
        connect(m_previewWindow, &QWindow::visibleChanged, this, &QuickGridController::scheduleSync);
    }
    scheduleSync();
}

void QuickGridController::setDarkMode(bool dark)
{
    if (m_dark == dark)
        return;
    m_dark = dark;
    if (!m_store.enabled())
        return;
    m_rankingDirty = true;
    // Refresh icons immediately if currently shown, otherwise defer until next reveal.
    if (m_sessionActive)
        refreshSlots(false);
}

void QuickGridController::launcherRevealed()
{
    m_launcherRevealed = true;
    if (!m_store.enabled())
        return;
    if (!m_sessionActive || m_rankingDirty) {
        m_sessionActive = true;
        refreshSlots(true);
    }
    syncVisibility();
}

void QuickGridController::launcherHiding()
{
    m_launcherRevealed = false;
    m_sessionActive = false;
    m_syncTimer.stop();
    emit menuCloseRequested();
    hideGridWindow();
}

void QuickGridController::restack()
{
    if (!m_window || !m_window->isVisible() || !m_launcherWindow)
        return;
    win::stackBy(m_window, m_launcherWindow, false);
    raiseTooltipNow();
}

void QuickGridController::raiseTooltip(QWindow* tip)
{
    if (!tip)
        return;
    if (m_tipWindow != tip) {
        if (m_tipFrameConn)
            disconnect(m_tipFrameConn);
        m_tipWindow = tip;
        if (auto* qw = qobject_cast<QQuickWindow*>(tip)) {
            m_tipFrameConn = connect(qw, &QQuickWindow::frameSwapped, this, [this] {
                if (!m_tipPostFramePending)
                    return;
                m_tipPostFramePending = false;
                raiseTooltipNow();
            }, Qt::QueuedConnection);
        }
    }
    m_tipPostFramePending = true;
    raiseTooltipNow();
}

void QuickGridController::raiseTooltipNow()
{
    if (!m_tipWindow || !m_tipWindow->isVisible())
        return;
    QWindow* anchor = (m_launcherWindow && m_launcherWindow->isVisible())
        ? m_launcherWindow.data()
        : static_cast<QWindow*>(m_window.data());
    if (anchor)
        win::stackBy(m_tipWindow, anchor, true);
}

void QuickGridController::setQmlEligible(bool eligible)
{
    if (m_qmlEligible == eligible)
        return;
    m_qmlEligible = eligible;
    scheduleSync();
}

void QuickGridController::setMenuOpen(bool open)
{
    if (m_menuOpen == open)
        return;
    m_menuOpen = open;
    emit menuOpenChanged();
}

void QuickGridController::closeMenu()
{
    emit menuCloseRequested();
}

void QuickGridController::refreshNow()
{
    if (!m_store.enabled()) {
        m_store.setLiveStatus(0, tr("已关闭九宫格"));
        return;
    }
    m_rankingDirty = true;
    refreshSlots(true);
    scheduleSync();
}

bool QuickGridController::doubleClickToOpen() const
{
    return m_store.openMode() == u"follow"_s && m_launcher && m_launcher->doubleClickToOpen();
}

void QuickGridController::scheduleSync()
{
    if (!m_syncTimer.isActive())
        m_syncTimer.start();
}

bool QuickGridController::previewWindowVisible() const
{
    return m_previewWindow && m_previewWindow->isVisible();
}

bool QuickGridController::displayModeAllowsQuery() const
{
    if (!m_launcher)
        return false;
    if (m_store.displayMode() == u"always"_s)
        return true;
    return m_launcher->scope() == Launcher::All && m_launcher->query().isEmpty();
}

void QuickGridController::hideGridWindow()
{
    if (m_window && m_window->isVisible())
        m_window->hide();
}

void QuickGridController::destroyGridWindow()
{
    emit menuCloseRequested();
    emit tooltipDismissRequested();
    if (m_tipFrameConn)
        disconnect(m_tipFrameConn);
    m_tipWindow = nullptr;
    m_tipPostFramePending = false;
    if (m_window) {
        m_window->hide();
        delete m_window.data();
        m_window = nullptr;
    }
}

void QuickGridController::releaseIdleResources()
{
    ++m_probeGen;
    m_sessionActive = false;
    m_rankingDirty = true;
    m_appsSnapshot.reset();
    m_appIndex.clear();
    m_diskProbeCache.clear();
    m_model.setSlots(m_store.columns(), m_store.rows(), QuickGridSlots(static_cast<std::size_t>(m_store.slotCount())));
    destroyGridWindow();
}

void QuickGridController::syncVisibility()
{
    const bool launcherVisible = m_launcherWindow
        && m_launcherWindow->isVisible()
        && !(m_launcherWindow->windowStates() & Qt::WindowMinimized);

    const bool basicEligible = m_store.enabled()
        && m_launcherRevealed
        && launcherVisible
        && m_launcher
        && !m_launcher->panel()
        && !m_launcher->inTaskbarBox()
        && m_qmlEligible
        && !previewWindowVisible()
        && displayModeAllowsQuery()
        && m_model.filledCount() > 0;

    if (!basicEligible) {
        emit menuCloseRequested();
        hideGridWindow();
        return;
    }

    QScreen* screen = m_launcherWindow->screen();
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen) {
        hideGridWindow();
        return;
    }

    const QRect area = screen->availableGeometry();
    if (m_lastArea != area) {
        m_lastArea = area;
        m_lastSide = QuickGridSide::None;
    }

    const int prefTile = quickgridplacement::tileSizeForDensity(m_store.density());
    const QuickGridPlacement place = quickgridplacement::placeQuickGrid(
        area, m_launcherWindow->geometry(), m_model.columns(), m_model.rows(), prefTile, quickgridplacement::kMinTile, m_lastSide);

    if (!place.valid()) {
        emit menuCloseRequested();
        hideGridWindow();
        return;
    }
    m_lastSide = place.side;

    if (!m_window) {
        if (!m_makeWindow)
            return;
        m_window = m_makeWindow();
        if (!m_window)
            return;
    }

    if (m_window->geometry() != place.rect)
        m_window->setGeometry(place.rect);

    if (!m_window->isVisible()) {
        m_window->setProperty("_q_showWithoutActivating", true);
        m_window->show();
        m_window->setProperty("_q_showWithoutActivating", QVariant());
    }
    restack();
}

void QuickGridController::rebuildAppIndex()
{
    m_appIndex.clear();
    m_appsSnapshot = m_appCatalog ? m_appCatalog->apps() : nullptr;
    if (!m_appsSnapshot)
        return;
    m_appIndex.reserve(static_cast<qsizetype>(m_appsSnapshot->size()));
    for (std::size_t i = 0; i < m_appsSnapshot->size(); ++i) {
        const QString key = pathtext::pathKey((*m_appsSnapshot)[i].launchPath());
        if (!key.isEmpty())
            m_appIndex.insert(key, i);
    }
}

bool QuickGridController::lookupDiskPathCached(const QString& path, bool& isDir, bool& exists) const
{
    isDir = false;
    exists = false;
    if (path.isEmpty() || isAppLaunchPath(path))
        return true;

    // 1. Non-blocking in-memory FileIndex check (tryReadLock never blocks on index writer)
    if (const std::shared_ptr<FileIndex> fileIndex = m_indexService ? m_indexService->index() : nullptr) {
        const auto lock = fileIndex->tryReadLock();
        if (lock.owns_lock()) {
            const EntryId id = fileIndex->findPath(path.toStdWString());
            if (id != kNoEntry) {
                isDir = fileIndex->scan(id).isDir();
                exists = true;
                return true;
            }
        }
    }

    // 2. Check cached async disk probe result (never call QFileInfo::exists on GUI thread!)
    const QString key = pathtext::pathKey(path);
    if (const auto it = m_diskProbeCache.constFind(key); it != m_diskProbeCache.constEnd()) {
        exists = it->exists;
        isDir = it->isDir;
        return true;
    }

    return false;
}

std::optional<QuickGridItem> QuickGridController::resolvePathToItem(
    const QString& path,
    const QString& fallbackName,
    const QString& fallbackKind,
    int count,
    qint64 last,
    double weight,
    bool isPinned,
    std::vector<QString>& pathsToProbe) const
{
    if (quickgridranking::isUnsupportedVirtualPath(path))
        return std::nullopt;

    const QString key = pathtext::pathKey(path);
    if (key.isEmpty())
        return std::nullopt;

    QuickGridItem item;
    item.key = key;
    item.path = path;
    item.pinned = isPinned;
    item.count = count;
    item.last = last;
    item.weight = weight;

    if (m_appsSnapshot) {
        if (const auto appIt = m_appIndex.constFind(key); appIt != m_appIndex.constEnd() && appIt.value() < m_appsSnapshot->size()) {
            const AppInfo& app = (*m_appsSnapshot)[appIt.value()];
            item.result = appResult(app, true);
            item.name = app.name.isEmpty() ? fallbackName : app.name;
            item.target = app.target;
            item.kind = quickgridranking::classifyKind(path, app.kind, false, m_store.extensions());
            const bool packaged = app.kind == AppKind::Store || app.kind == AppKind::Package || app.kind == AppKind::System;
            item.iconUrl = app.portable
                ? FileIconProvider::iconUrl(app.id, false)
                : FileIconProvider::appIconUrl(app.id, packaged, m_dark);
            item.available = true;
            return item;
        }
    }

    if (isAppLaunchPath(path)) {
        if (!isPinned)
            return std::nullopt;
        item.name = fallbackName.isEmpty() ? fallbackDisplayName(path) : fallbackName;
        item.kind = fallbackKind.isEmpty() ? u"desktopApp"_s : fallbackKind;
        item.available = false;
        item.result.name = item.name;
        item.result.path = path;
        item.result.app = item.kind == u"packagedApp"_s ? AppKind::Store : AppKind::Desktop;
        item.result.missing = true;
        item.iconUrl = FileIconProvider::appIconUrl(appIdOf(path), item.kind == u"packagedApp"_s, m_dark);
        return item;
    }

    bool isDir = false;
    bool exists = false;
    const bool known = lookupDiskPathCached(path, isDir, exists);
    if (!known && !isUncPath(path)) {
        pathsToProbe.push_back(path);
    }

    if (!exists && !isPinned)
        return std::nullopt;

    if (!exists && isPinned)
        isDir = (fallbackKind == u"folder"_s);

    item.available = exists;
    item.kind = exists
        ? quickgridranking::classifyKind(path, AppKind::None, isDir, m_store.extensions())
        : (fallbackKind.isEmpty() ? quickgridranking::classifyKind(path, AppKind::None, isDir, m_store.extensions()) : fallbackKind);
    if (item.kind.isEmpty())
        return std::nullopt;

    item.name = fallbackName.isEmpty() ? fallbackDisplayName(path) : fallbackName;
    if (exists) {
        const QString diskName = fallbackDisplayName(path);
        if (!diskName.isEmpty())
            item.name = diskName;
    }
    item.result.name = item.name;
    item.result.path = path;
    item.result.isDir = isDir;
    item.result.missing = !exists;
    item.result.recent = true;
    item.iconUrl = FileIconProvider::iconUrl(path, isDir);
    return item;
}

void QuickGridController::scheduleBackgroundProbe(std::vector<QString> paths)
{
    if (paths.empty() || !m_store.enabled())
        return;

    const std::uint64_t gen = ++m_probeGen;
    QPointer<QuickGridController> guard(this);
    QThreadPool::globalInstance()->start([guard, gen, paths = std::move(paths)]() {
        QHash<QString, DiskProbe> results;
        results.reserve(static_cast<qsizetype>(paths.size()));
        for (const QString& p : paths) {
            const QString key = pathtext::pathKey(p);
            if (key.isEmpty() || results.contains(key))
                continue;
            const QFileInfo fi(p);
            const bool ex = fi.exists();
            results.insert(key, DiskProbe {ex, ex && fi.isDir()});
        }
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard.data(), [guard, gen, results = std::move(results)]() {
            if (!guard || guard->m_probeGen != gen || !guard->m_store.enabled())
                return;
            bool changed = false;
            for (auto it = results.constBegin(); it != results.constEnd(); ++it) {
                const auto cur = guard->m_diskProbeCache.constFind(it.key());
                if (cur == guard->m_diskProbeCache.constEnd() || cur->exists != it->exists || cur->isDir != it->isDir) {
                    guard->m_diskProbeCache.insert(it.key(), it.value());
                    changed = true;
                }
            }
            if (changed) {
                // Only update live slots if grid isn't mid-session, OR if grid had 0 items before probe completed
                if (!guard->m_sessionActive || guard->m_model.filledCount() == 0) {
                    guard->refreshSlots(false);
                    guard->scheduleSync();
                } else {
                    guard->m_rankingDirty = true;
                }
            }
        }, Qt::QueuedConnection);
    });
}

void QuickGridController::refreshSlots(bool allowBackgroundProbe)
{
    if (!m_store.enabled()) {
        m_store.setLiveStatus(0, tr("已关闭九宫格"));
        return;
    }

    if (!m_appsSnapshot && m_appCatalog)
        rebuildAppIndex();

    const bool historyEnabled = !m_launcher || m_launcher->queryHistoryEnabled();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    std::vector<QuickGridCandidate> candidates;
    std::vector<QString> pathsToProbe;
    History::Affinities affinities;

    if (m_history && historyEnabled) {
        affinities = m_history->affinities(QString(), now);
        const QStringList& items = m_history->items();
        candidates.reserve(static_cast<std::size_t>(items.size()));
        for (const QString& path : items) {
            const History::Use usage = m_history->use(path);
            const History::Affinity aff = History::affinity(affinities, path);
            auto resolved = resolvePathToItem(
                path, QString(), QString(), usage.count, usage.last, aff.weight, false, pathsToProbe);
            if (resolved.has_value()) {
                candidates.push_back(QuickGridCandidate {std::move(*resolved)});
            }
        }
    }

    const auto resolvePin = [&](const QuickGridPin& pin) -> std::optional<QuickGridItem> {
        int count = 0;
        qint64 last = 0;
        double weight = 0.0;
        if (m_history && historyEnabled) {
            const History::Use u = m_history->use(pin.path);
            count = u.count;
            last = u.last;
            weight = History::affinity(affinities, pin.path).weight;
        }
        return resolvePathToItem(pin.path, pin.name, pin.kind, count, last, weight, true, pathsToProbe);
    };

    QuickGridSlots computed = quickgridranking::computeSlots(m_store, candidates, resolvePin, historyEnabled);

    // Trim trailing completely empty rows so the panel only grows as rows are actually populated.
    int lastOccupiedSlot = -1;
    for (int i = 0; i < static_cast<int>(computed.size()); ++i) {
        if (computed[static_cast<std::size_t>(i)].has_value())
            lastOccupiedSlot = i;
    }
    const int cols = m_store.columns();
    const int visibleRows = lastOccupiedSlot >= 0
        ? std::clamp((lastOccupiedSlot / cols) + 1, 1, m_store.rows())
        : 1;
    computed.resize(static_cast<std::size_t>(cols * visibleRows));

    m_model.setSlots(cols, visibleRows, computed);
    m_rankingDirty = false;

    if (allowBackgroundProbe && !pathsToProbe.empty())
        scheduleBackgroundProbe(std::move(pathsToProbe));

    // Update live status shown on Settings -> 九宫格
    const int filled = m_model.filledCount();
    const int totalSlots = m_store.slotCount();
    QString summary;
    if (filled > 0) {
        summary = tr("当前可展示 %1 / %2 项（%3×%4）").arg(filled).arg(totalSlots).arg(m_store.columns()).arg(m_store.rows());
    } else if (!historyEnabled) {
        summary = tr("当前可展示 0 / %1 项（Win顺 历史记录已关闭，仅显示手动固定项）").arg(totalSlots);
    } else if (!m_history || m_history->items().isEmpty()) {
        summary = tr("当前可展示 0 / %1 项（暂无打开历史，使用 Win顺 打开应用满 %2 次后自动出现）")
                      .arg(totalSlots)
                      .arg(m_store.minimumCount());
    } else {
        summary = tr("当前可展示 0 / %1 项（现有历史未达到 %2 次门槛或未命中已勾选类别）")
                      .arg(totalSlots)
                      .arg(m_store.minimumCount());
    }
    m_store.setLiveStatus(filled, summary);
}

void QuickGridController::activate(int slot, const QString& expectedKey)
{
    const auto& cell = m_model.itemAt(slot);
    if (!cell.has_value() || !m_launcher)
        return;
    if (!expectedKey.isEmpty() && cell->key != expectedKey)
        return;
    const QuickGridItem item = *cell;
    if (!item.available) {
        m_launcher->flash(tr("“%1”已不存在，右键可取消固定").arg(item.name));
        return;
    }
    // Always delegate to Launcher::Open so Launcher::perform() applies official adminRemembered() policy
    m_launcher->performExternalResult(item.result, Launcher::Open);
}

QString QuickGridController::slotKey(int slot) const
{
    const auto& cell = m_model.itemAt(slot);
    return cell.has_value() ? cell->key : QString();
}

QVariantList QuickGridController::menuItems(int slot) const
{
    const auto entry = [](MenuAction action, const QString& text, const QString& glyph) {
        return QVariantMap {{u"action"_s, static_cast<int>(action)}, {u"text"_s, text}, {u"glyph"_s, glyph}};
    };
    const QVariantMap separator {{u"separator"_s, true}};

    QVariantList items;
    const auto& cell = m_model.itemAt(slot);

    // Empty slot menu
    if (!cell.has_value()) {
        items.append(entry(ActionSettings, tr("管理固定项与九宫格设置…"), u"ph:gear"_s));
        return items;
    }

    const QuickGridItem& item = *cell;
    const bool historyEnabled = m_launcher && m_launcher->queryHistoryEnabled();
    const int liveCount = (historyEnabled && m_history) ? m_history->use(item.path).count : 0;

    // Missing pinned item menu
    if (!item.available) {
        if (item.pinned)
            items.append(entry(ActionTogglePin, tr("取消固定"), u"ph:push-pin-slash"_s));
        if (liveCount > 0)
            items.append(entry(ActionClearCount, tr("清空打开次数与历史记录（%1 次）").arg(liveCount), u"ph:eraser"_s));
        items.append(entry(ActionBlock, tr("不再推荐此项"), u"ph:eye-slash"_s));
        items.append(separator);
        items.append(entry(ActionSettings, tr("九宫格设置…"), u"ph:gear"_s));
        return items;
    }

    // Group 1: Launch (respects Launcher's official adminRemembered policy)
    const bool rememberedAdmin = m_launcher && m_launcher->isExternalAdminRemembered(item.result);
    items.append(entry(
        ActionOpen,
        rememberedAdmin ? tr("以管理员身份运行") : tr("打开"),
        rememberedAdmin ? u"ph:shield"_s : u"ph:arrow-square-out"_s));
    if (rememberedAdmin) {
        items.append(entry(ActionRunAsUser, tr("以普通权限运行"), u"ph:arrow-square-out"_s));
    } else if (canElevateItem(item)) {
        items.append(entry(ActionRunAsAdmin, tr("以管理员身份运行"), u"ph:shield"_s));
    }

    // Group 2: File & Favorites
    QVariantList fileGroup;
    if (canRevealItem(item))
        fileGroup.append(entry(ActionReveal, item.result.isPackagedApp() ? tr("打开安装文件夹") : tr("打开所在位置"), u"ph:folder-open"_s));
    if (canCopyPathItem(item))
        fileGroup.append(entry(ActionCopyPath, tr("复制完整路径"), u"copyPath"_s));
    if (m_favorites) {
        const bool fav = m_favorites->contains(item.path);
        fileGroup.append(entry(ActionToggleFavorite, fav ? tr("取消收藏") : tr("添加到收藏夹"), u"ph:star"_s));
    }
    if (!fileGroup.isEmpty()) {
        items.append(separator);
        items.append(fileGroup);
    }

    // Group 3: Quick Grid management
    items.append(separator);
    items.append(entry(
        ActionTogglePin,
        item.pinned ? tr("取消固定") : tr("固定到当前格位"),
        item.pinned ? u"ph:push-pin-slash"_s : u"ph:push-pin"_s));
    if (item.pinned && slot > 0)
        items.append(entry(ActionMoveToFirst, tr("移至第 1 格"), u"ph:arrow-line-up"_s));
    if (liveCount > 0)
        items.append(entry(ActionClearCount, tr("清空打开次数与历史记录（%1 次）").arg(liveCount), u"ph:eraser"_s));
    items.append(entry(ActionBlock, tr("不再推荐此项"), u"ph:eye-slash"_s));

    // Group 4: Settings
    items.append(separator);
    items.append(entry(ActionSettings, tr("九宫格设置…"), u"ph:gear"_s));

    return items;
}

void QuickGridController::openMenu(int slot, qreal globalX, qreal globalY)
{
    const QString key = slotKey(slot);
    const QVariantList entries = menuItems(slot);
    if (entries.isEmpty())
        return;
    emit menuRequested(slot, key, entries, QPointF(globalX, globalY));
}

void QuickGridController::trigger(int slot, const QString& expectedKey, int action)
{
    const auto act = static_cast<MenuAction>(action);
    if (act == ActionSettings) {
        if (m_openSettings)
            m_openSettings();
        return;
    }

    const auto& cell = m_model.itemAt(slot);
    if (!cell.has_value())
        return;

    // Re-validate identity to prevent acting on a different item if slots changed while menu was open
    if (!expectedKey.isEmpty() && cell->key != expectedKey)
        return;

    const QuickGridItem item = *cell;
    const auto reportSaveFailed = [this] {
        if (m_launcher)
            m_launcher->flash(tr("九宫格配置当前处于只读保护或保存失败，请前往「九宫格设置」检查"));
    };

    switch (act) {
    case ActionOpen:
        if (m_launcher)
            m_launcher->performExternalResult(item.result, Launcher::Open);
        break;
    case ActionRunAsAdmin:
        if (m_launcher)
            m_launcher->performExternalResult(item.result, Launcher::RunAsAdmin);
        break;
    case ActionRunAsUser:
        if (m_launcher)
            m_launcher->performExternalResult(item.result, Launcher::RunAsUser);
        break;
    case ActionReveal:
        if (m_launcher)
            m_launcher->performExternalResult(item.result, Launcher::Reveal);
        break;
    case ActionCopyPath:
        if (m_launcher)
            m_launcher->performExternalResult(item.result, Launcher::CopyPath);
        break;
    case ActionToggleFavorite:
        if (m_launcher && m_favorites) {
            const bool fav = m_favorites->contains(item.path);
            m_launcher->performExternalResult(item.result, fav ? Launcher::RemoveFavorite : Launcher::AddFavorite);
        }
        break;
    case ActionTogglePin:
        if (item.pinned) {
            if (m_store.unpinSlot(slot)) {
                if (m_launcher)
                    m_launcher->flash(tr("已取消固定“%1”").arg(item.name));
            } else {
                reportSaveFailed();
            }
        } else {
            if (m_store.pinItem(slot, item.path, item.name, item.kind)) {
                if (m_launcher)
                    m_launcher->flash(tr("已将“%1”固定到第 %2 格").arg(item.name).arg(slot + 1));
            } else {
                reportSaveFailed();
            }
        }
        break;
    case ActionMoveToFirst:
        if (item.pinned && slot > 0) {
            if (m_store.movePin(slot, 0)) {
                if (m_launcher)
                    m_launcher->flash(tr("已将“%1”移至第 1 格").arg(item.name));
            } else {
                reportSaveFailed();
            }
        }
        break;
    case ActionClearCount:
        if (m_launcher && m_launcher->queryHistoryEnabled() && m_history && m_history->use(item.path).count > 0) {
            m_launcher->performExternalResult(item.result, Launcher::ForgetRecent);
            refreshNow();
            m_launcher->flash(tr("已清空“%1”的打开次数与历史记录").arg(item.name));
        }
        break;
    case ActionBlock:
        if (m_store.blockItem(item.path, item.name, item.kind)) {
            if (m_launcher)
                m_launcher->flash(tr("已从九宫格移除，可在「九宫格设置」中恢复"));
        } else {
            reportSaveFailed();
        }
        break;
    case ActionSettings:
        break;
    }
}

} // namespace ws
