#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <vector>

namespace ws {

struct QuickGridPin {
    int slot = 0; // 0..8
    QString path; // original launchable path
    QString name; // display name snapshot
    QString kind; // desktopApp | packagedApp | shortcut | folder | document | otherFile
};

struct QuickGridBlocked {
    QString path;
    QString name;
    QString kind;
};

// Isolated JSON-backed configuration and pin/blacklist state for Quick Grid.
// Stored beside history.txt in the active profile dataDir (<dataDir>/quickgrid.json)
// so upstream Settings.h / SettingsEditor stay untouched.
class QuickGridStore final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")

    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed FINAL)
    Q_PROPERTY(int columns READ columns WRITE setColumns NOTIFY changed FINAL)
    Q_PROPERTY(int rows READ rows WRITE setRows NOTIFY changed FINAL)
    Q_PROPERTY(int slotCount READ slotCount NOTIFY changed FINAL)
    Q_PROPERTY(QString displayMode READ displayMode WRITE setDisplayMode NOTIFY changed FINAL)
    Q_PROPERTY(QString sortMode READ sortMode WRITE setSortMode NOTIFY changed FINAL)
    Q_PROPERTY(int minimumCount READ minimumCount WRITE setMinimumCount NOTIFY changed FINAL)
    Q_PROPERTY(QString openMode READ openMode WRITE setOpenMode NOTIFY changed FINAL)
    Q_PROPERTY(QString density READ density WRITE setDensity NOTIFY changed FINAL)
    Q_PROPERTY(bool showNames READ showNames WRITE setShowNames NOTIFY changed FINAL)

    Q_PROPERTY(bool includeDesktopApps READ includeDesktopApps WRITE setIncludeDesktopApps NOTIFY changed FINAL)
    Q_PROPERTY(bool includePackagedApps READ includePackagedApps WRITE setIncludePackagedApps NOTIFY changed FINAL)
    Q_PROPERTY(bool includeShortcuts READ includeShortcuts WRITE setIncludeShortcuts NOTIFY changed FINAL)
    Q_PROPERTY(bool includeFolders READ includeFolders WRITE setIncludeFolders NOTIFY changed FINAL)
    Q_PROPERTY(bool includeDocuments READ includeDocuments WRITE setIncludeDocuments NOTIFY changed FINAL)
    Q_PROPERTY(bool includeOtherFiles READ includeOtherFiles WRITE setIncludeOtherFiles NOTIFY changed FINAL)
    Q_PROPERTY(QStringList extensions READ extensions WRITE setExtensions NOTIFY changed FINAL)

    Q_PROPERTY(QVariantList pinnedItems READ pinnedItems NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList blockedItems READ blockedItems NOTIFY changed FINAL)
    Q_PROPERTY(int shownCount READ shownCount NOTIFY statusChanged FINAL)
    Q_PROPERTY(QString statusSummary READ statusSummary NOTIFY statusChanged FINAL)
    Q_PROPERTY(bool configReadOnly READ configReadOnly NOTIFY changed FINAL)
    Q_PROPERTY(QString configError READ configError NOTIFY changed FINAL)

public:
    static constexpr int kMinDimension = 1;
    static constexpr int kMaxDimension = 8;
    static constexpr int kDefaultColumns = 3;
    static constexpr int kDefaultRows = 3;
    static constexpr int kMaxSlotCount = kMaxDimension * kMaxDimension;
    static constexpr int kSchemaVersion = 1;

    explicit QuickGridStore(QString filePath, QObject* parent = nullptr);

    void load();
    bool save() const;
    const QString& filePath() const noexcept { return m_filePath; }

    bool enabled() const noexcept { return m_enabled; }
    void setEnabled(bool on);

    int columns() const noexcept { return m_columns; }
    void setColumns(int cols);
    int rows() const noexcept { return m_rows; }
    void setRows(int rows);
    int slotCount() const noexcept { return m_columns * m_rows; }

    const QString& displayMode() const noexcept { return m_displayMode; }
    void setDisplayMode(const QString& mode);

    const QString& sortMode() const noexcept { return m_sortMode; }
    void setSortMode(const QString& mode);

    int minimumCount() const noexcept { return m_minimumCount; }
    void setMinimumCount(int count);

    const QString& openMode() const noexcept { return m_openMode; }
    void setOpenMode(const QString& mode);

    const QString& density() const noexcept { return m_density; }
    void setDensity(const QString& density);

    bool showNames() const noexcept { return m_showNames; }
    void setShowNames(bool on);

    bool includeDesktopApps() const noexcept { return m_includeDesktopApps; }
    void setIncludeDesktopApps(bool on);

    bool includePackagedApps() const noexcept { return m_includePackagedApps; }
    void setIncludePackagedApps(bool on);

    bool includeShortcuts() const noexcept { return m_includeShortcuts; }
    void setIncludeShortcuts(bool on);

    bool includeFolders() const noexcept { return m_includeFolders; }
    void setIncludeFolders(bool on);

    bool includeDocuments() const noexcept { return m_includeDocuments; }
    void setIncludeDocuments(bool on);

    bool includeOtherFiles() const noexcept { return m_includeOtherFiles; }
    void setIncludeOtherFiles(bool on);

    const QStringList& extensions() const noexcept { return m_extensions; }
    void setExtensions(const QStringList& exts);

    const std::vector<QuickGridPin>& pins() const noexcept { return m_pins; }
    const std::vector<QuickGridBlocked>& blocked() const noexcept { return m_blocked; }

    QVariantList pinnedItems() const;
    QVariantList blockedItems() const;

    int shownCount() const noexcept { return m_shownCount; }
    const QString& statusSummary() const noexcept { return m_statusSummary; }
    void setLiveStatus(int shownCount, const QString& summary);

    bool configReadOnly() const noexcept { return m_readOnlyFallback; }
    const QString& configError() const noexcept { return m_configError; }

    bool isPinnedKey(const QString& key) const;
    int pinnedSlotForKey(const QString& key) const;
    bool isBlockedKey(const QString& key) const;

    Q_INVOKABLE bool pinItem(int slot, const QString& path, const QString& name, const QString& kind);
    Q_INVOKABLE bool unpinSlot(int slot);
    Q_INVOKABLE bool unpinPath(const QString& path);
    Q_INVOKABLE bool movePin(int fromSlot, int toSlot);
    Q_INVOKABLE void clearPins();

    Q_INVOKABLE bool blockItem(const QString& path, const QString& name, const QString& kind);
    Q_INVOKABLE bool unblockPath(const QString& path);
    Q_INVOKABLE void clearBlocked();

    Q_INVOKABLE bool addExtension(const QString& ext);
    Q_INVOKABLE bool removeExtension(const QString& ext);
    Q_INVOKABLE void resetPreferences();
    Q_INVOKABLE bool recoverConfig();
    Q_INVOKABLE void requestRefresh();

    static QString normalizeExtension(const QString& raw);
    static QStringList defaultExtensions();

signals:
    void changed();
    void statusChanged();
    void refreshRequested();

private:
    bool persistAndNotify();

    QString m_filePath;
    bool m_readOnlyFallback = false;
    QString m_configError;

    bool m_enabled = true;
    int m_columns = kDefaultColumns; // 1..8
    int m_rows = kDefaultRows;       // 1..8
    QString m_displayMode; // "always" | "empty"
    QString m_sortMode;    // "frecency" | "count" | "recent"
    int m_minimumCount = 2;
    QString m_openMode;    // "single" | "follow"
    QString m_density;     // "compact" | "normal" | "spacious"
    bool m_showNames = false;

    bool m_includeDesktopApps = true;
    bool m_includePackagedApps = true;
    bool m_includeShortcuts = true;
    bool m_includeFolders = true;
    bool m_includeDocuments = false;
    bool m_includeOtherFiles = false;
    QStringList m_extensions;

    std::vector<QuickGridPin> m_pins;
    std::vector<QuickGridBlocked> m_blocked;

    int m_shownCount = 0;
    QString m_statusSummary;
};

} // namespace ws
