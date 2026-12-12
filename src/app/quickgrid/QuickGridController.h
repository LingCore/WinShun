#pragma once

#include "AppCatalog.h"
#include "QuickGridModel.h"
#include "QuickGridPlacement.h"
#include "QuickGridStore.h"

#include <QHash>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QQuickWindow>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class QScreen;
class QWindow;

namespace ws {

class Favorites;
class History;
class IndexService;
class Launcher;

// Coordinates the detached non-activating Quick Grid window beside the main
// launcher, keeping ranking, visibility, preview mutex, and menu actions
// isolated from upstream App / Launcher internals.
class QuickGridController final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")

    Q_PROPERTY(ws::QuickGridStore* store READ store CONSTANT FINAL)
    Q_PROPERTY(ws::QuickGridModel* model READ model CONSTANT FINAL)
    Q_PROPERTY(bool doubleClickToOpen READ doubleClickToOpen NOTIFY interactionChanged FINAL)
    Q_PROPERTY(bool menuOpen READ menuOpen NOTIFY menuOpenChanged FINAL)

public:
    enum MenuAction {
        ActionOpen = 1,
        ActionRunAsAdmin,
        ActionRunAsUser,
        ActionReveal,
        ActionCopyPath,
        ActionToggleFavorite,
        ActionTogglePin,
        ActionMoveToFirst,
        ActionClearCount,
        ActionBlock,
        ActionSettings,
    };
    Q_ENUM(MenuAction)

    using WindowFactory = std::function<QQuickWindow*()>;
    using OpenSettingsCallback = std::function<void()>;

    QuickGridController(
        QString storePath,
        History* history,
        AppCatalog* appCatalog,
        IndexService* indexService,
        Favorites* favorites,
        Launcher* launcher,
        QObject* parent = nullptr);
    ~QuickGridController() override;

    void setWindowFactory(WindowFactory factory) { m_makeWindow = std::move(factory); }
    void setOpenSettingsCallback(OpenSettingsCallback callback) { m_openSettings = std::move(callback); }
    void setLauncherWindow(QWindow* launcherWindow);
    void setPreviewWindow(QWindow* previewWindow);
    void setDarkMode(bool dark);

    // Lifecycle hooks invoked from App (keep thin)
    void launcherRevealed();
    void launcherHiding();
    void restack();
    void syncVisibility();
    void refreshNow();

    // Summary of QML-only launcher states (IME composing, rename box, plugin mode, etc.)
    Q_INVOKABLE void setQmlEligible(bool eligible);
    Q_INVOKABLE void setMenuOpen(bool open);
    Q_INVOKABLE void closeMenu();
    Q_INVOKABLE void raiseTooltip(QWindow* tip);

    QuickGridStore* store() noexcept { return &m_store; }
    QuickGridModel* model() noexcept { return &m_model; }
    QQuickWindow* window() const noexcept { return m_window; }
    bool doubleClickToOpen() const;
    bool menuOpen() const noexcept { return m_menuOpen; }

    Q_INVOKABLE void activate(int slot, const QString& expectedKey);
    Q_INVOKABLE void openMenu(int slot, qreal globalX, qreal globalY);
    Q_INVOKABLE QVariantList menuItems(int slot) const;
    Q_INVOKABLE void trigger(int slot, const QString& expectedKey, int action);
    Q_INVOKABLE QString slotKey(int slot) const;

signals:
    void interactionChanged();
    void menuOpenChanged();
    void menuRequested(int slot, const QString& key, const QVariantList& entries, const QPointF& globalPos);
    void menuCloseRequested();
    void tooltipDismissRequested();

private:
    struct DiskProbe {
        bool exists = false;
        bool isDir = false;
    };

    void rebuildAppIndex();
    void releaseIdleResources();
    void refreshSlots(bool allowBackgroundProbe);
    void scheduleBackgroundProbe(std::vector<QString> paths);
    void scheduleSync();
    void connectLauncherScreen();
    bool previewWindowVisible() const;
    bool displayModeAllowsQuery() const;
    void hideGridWindow();
    void destroyGridWindow();
    void raiseTooltipNow();
    std::optional<QuickGridItem> resolvePathToItem(
        const QString& path,
        const QString& fallbackName,
        const QString& fallbackKind,
        int count,
        qint64 last,
        double weight,
        bool isPinned,
        std::vector<QString>& pathsToProbe) const;
    // Non-blocking lookup: checks FileIndex (tryReadLock) and cached async probe results.
    // Returns true if resolved without disk I/O; false means caller may queue async probe.
    bool lookupDiskPathCached(const QString& path, bool& isDir, bool& exists) const;

    QuickGridStore m_store;
    QuickGridModel m_model;
    History* m_history = nullptr;
    AppCatalog* m_appCatalog = nullptr;
    IndexService* m_indexService = nullptr;
    Favorites* m_favorites = nullptr;
    Launcher* m_launcher = nullptr;

    WindowFactory m_makeWindow;
    OpenSettingsCallback m_openSettings;

    QPointer<QWindow> m_launcherWindow;
    QPointer<QScreen> m_launcherScreen;
    QPointer<QWindow> m_previewWindow;
    QPointer<QQuickWindow> m_window;
    QPointer<QWindow> m_tipWindow;
    QMetaObject::Connection m_tipFrameConn;
    bool m_tipPostFramePending = false;
    int m_lastColumns = QuickGridStore::kDefaultColumns;
    int m_lastRows = QuickGridStore::kDefaultRows;

    // Shared immutable snapshot from AppCatalog; hash maps pathKey -> index (zero AppInfo copies).
    std::shared_ptr<const AppList> m_appsSnapshot;
    QHash<QString, std::size_t> m_appIndex;
    QHash<QString, DiskProbe> m_diskProbeCache;
    std::uint64_t m_probeGen = 0;

    QTimer m_syncTimer;

    QuickGridSide m_lastSide = QuickGridSide::None;
    QRect m_lastArea;
    bool m_launcherRevealed = false;
    bool m_sessionActive = false; // true while revealed; keeps auto-ranking frozen within the session
    bool m_rankingDirty = true;
    bool m_qmlEligible = true;
    bool m_menuOpen = false;
    bool m_dark = false;
};

} // namespace ws
