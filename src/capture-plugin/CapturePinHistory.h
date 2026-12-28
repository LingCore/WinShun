#pragma once

#include "CaptureHistory.h"
#include "PinHistory.h"

#include <QAbstractListModel>
#include <QHash>
#include <QImage>
#include <QSize>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <functional>
#include <thread>
#include <vector>

namespace ws::captureplugin {

// 历史贴图 overview (GitHub #868), what PinHistoryPanel.qml shows:
// every entry currently recallable by the pin hotkey (in-memory PinHistory in
// exact recall order, plus unloaded on-disk CaptureHistory shots when not in
// pins-only mode), along with quick links to the existing screenshot history
// (jt) and recording / screenshot save folders. Thumbnails are decoded and
// scaled off the GUI thread and released completely when the window closes.
class CapturePinHistory : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
    Q_PROPERTY(int restorableCount READ restorableCount NOTIFY countChanged FINAL)
    Q_PROPERTY(bool historyEnabled READ historyEnabled NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool pinsOnly READ pinsOnly NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString orderLabel READ orderLabel NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString usageText READ usageText NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString hotkeyText READ hotkeyText NOTIFY stateChanged FINAL)

public:
    enum Role {
        EntryKeyRole = Qt::UserRole + 1,
        ThumbnailRole,
        HasThumbRole,
        SizeRole,
        TimeRole,
        TextRole,
        OpenRole,
        AnnotatedRole,
        DiskOnlyRole,
        PinnedRole,
        RestoreRankRole,
    };

    struct PreviewEntry {
        QString key;
        QImage thumbnail;
        QSize pixelSize;
        qint64 timestampMs = 0;
        QString copiedText;
        bool onScreen = false;
        bool annotated = false;
        bool diskOnly = false;
        bool pinned = true;
        int restoreRank = 0;
    };

    explicit CapturePinHistory(QObject* parent = nullptr);
    ~CapturePinHistory() override;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return static_cast<int>(m_items.size()); }
    int restorableCount() const { return m_restorableCount; }
    int cachedThumbnails() const { return static_cast<int>(m_thumbCache.size()); }
    bool active() const { return m_active; }
    bool historyEnabled() const { return m_historyEnabled; }
    bool pinsOnly() const { return m_pinsOnly; }
    QString orderLabel() const { return m_orderLabel; }
    QString usageText() const { return m_usageText; }
    QString hotkeyText() const { return m_hotkeyText; }

    // Inactive while the panel window is hidden: release cached thumbnails and
    // ignore passive refresh() calls so idle memory and background decoding stay zero.
    void setActive(bool on);

    // Rebuilds the view model from live PinHistory + optional on-disk CaptureHistory.
    // Reuses cached thumbnails for unchanged entries and decodes missing ones asynchronously.
    void refresh(const capture::PinHistory& history, const std::function<bool(quint64)>& isOpen,
        const QString& diskFolder, const QStringList& diskIds, const QString& pinHotkey);

    // Releases all rows and cached thumbnails when the window is hidden/destroyed.
    void releaseThumbnails();

    // Populates synthetic entries for off-screen preview rendering (--pin-history).
    void setPreviewState(bool historyEnabled, bool pinsOnly, const QString& orderLabel, const QString& usageText,
        const QString& hotkeyText, std::vector<PreviewEntry> entries);

    void say(const QString& text, bool failed = false) { emit noticed(text, failed); }

    Q_INVOKABLE void restore(int index);
    Q_INVOKABLE void copy(int index);
    Q_INVOKABLE void edit(int index);
    Q_INVOKABLE void remove(int index);
    Q_INVOKABLE void clearAll();
    Q_INVOKABLE void openScreenshotHistory() { emit screenshotHistoryRequested(); }
    Q_INVOKABLE void openRecordingFolder() { emit recordingFolderRequested(); }
    Q_INVOKABLE void openSaveFolder() { emit saveFolderRequested(); }
    Q_INVOKABLE void openSettings() { emit settingsRequested(); }
    Q_INVOKABLE void close() { emit closeRequested(); }

    static QImage makeThumbnail(const QImage& source);

signals:
    void countChanged();
    void stateChanged();
    void noticed(const QString& text, bool failed);
    void restoreRequested(quint64 memoryId, const QString& captureHistoryId);
    void copyRequested(quint64 memoryId, const QString& captureHistoryId);
    void editRequested(quint64 memoryId, const QString& captureHistoryId);
    void removeRequested(quint64 memoryId, const QString& captureHistoryId);
    void clearAllRequested();
    void screenshotHistoryRequested();
    void recordingFolderRequested();
    void saveFolderRequested();
    void settingsRequested();
    void closeRequested();

private:
    struct Entry {
        QString key;
        QString cacheKey;
        quint64 memoryId = 0;
        QString captureHistoryId;
        QImage thumbnail;
        QSize pixelSize;
        qint64 timestampMs = 0;
        QString copiedText;
        bool onScreen = false;
        bool annotated = false;
        bool diskOnly = false;
        bool pinned = true;
        int restoreRank = 0;
    };

    struct DecodeTask {
        QString key;
        QString cacheKey;
        QImage rawImage;
        QByteArray png;
        QString diskFolder;
        QString diskId;
    };

    static QString formatTimestamp(qint64 ms, qint64 nowMs);
    static QString formatBytes(std::size_t bytes);
    void startDecode(std::vector<DecodeTask> tasks);
    void stopDecode();
    void applyDecoded(quint64 token, const QString& key, const QString& cacheKey, QImage thumb, QSize decodedSize);

    std::vector<Entry> m_items;
    QHash<QString, QImage> m_thumbCache;
    int m_restorableCount = 0;
    bool m_active = true;
    bool m_historyEnabled = true;
    bool m_pinsOnly = false;
    QString m_orderLabel;
    QString m_usageText;
    QString m_hotkeyText;
    std::atomic<quint64> m_loadToken {0};
    std::jthread m_loader;
};

} // namespace ws::captureplugin
