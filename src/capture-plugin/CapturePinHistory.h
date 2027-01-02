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

// Unified 截图与贴图历史 overview (GitHub #868, #921), what PinHistoryPanel.qml
// shows: every entry recallable by the pin hotkey (in-memory PinHistory + on-disk
// CaptureHistory), merged with host clipboard screenshot history + OCR text when
// available, with live filter tabs ("all" / "screenshots" / "pins") and text search.
// Thumbnails are decoded off the GUI thread and released completely when closed.
class CapturePinHistory : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countChanged FINAL)
    Q_PROPERTY(int restorableCount READ restorableCount NOTIFY countChanged FINAL)
    Q_PROPERTY(bool historyEnabled READ historyEnabled NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool pinsOnly READ pinsOnly NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString orderLabel READ orderLabel NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString usageText READ usageText NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString hotkeyText READ hotkeyText NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString filterMode READ filterMode WRITE setFilterMode NOTIFY filterChanged FINAL)
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY filterChanged FINAL)
    Q_PROPERTY(bool recognizing READ recognizing NOTIFY stateChanged FINAL)

public:
    enum Role {
        EntryKeyRole = Qt::UserRole + 1,
        ThumbnailRole,
        HasThumbRole,
        SizeRole,
        TimeRole,
        TextRole,
        OcrTextRole,
        OpenRole,
        AnnotatedRole,
        DiskOnlyRole,
        ClipOnlyRole,
        PinnedRole,
        ScreenshotRole,
        RestoreRankRole,
    };

    struct ClipScreenshot {
        qint64 clipId = 0;
        QString filePath;
        QString ocrText;
        QSize pixelSize;
        qint64 createdMs = 0;
        qint64 usedMs = 0;
        bool ocrRead = false;
    };

    // OCR text from non-screenshot clipboard images: used solely to attach text
    // to matching pinned clipboard entries, never added as standalone cards (#940).
    struct ImageOcr {
        QSize pixelSize;
        qint64 createdMs = 0;
        qint64 usedMs = 0;
        QString ocrText;
    };

    // Unread image entry waiting for on-demand OCR while the panel is open (#940).
    struct OcrTarget {
        QString key;
        QString cacheKey;
        quint64 memoryId = 0;
        quint64 memoryGeneration = 0;
        QString captureHistoryId;
        QString filePath;
        bool inCurrentFilter = false;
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
        QString ocrText;
        bool screenshot = true;
        bool clipOnly = false;
    };

    explicit CapturePinHistory(QObject* parent = nullptr);
    ~CapturePinHistory() override;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return static_cast<int>(m_items.size()); }
    int totalCount() const { return static_cast<int>(m_allItems.size()); }
    int restorableCount() const { return m_restorableCount; }
    int cachedThumbnails() const { return static_cast<int>(m_thumbCache.size()); }
    bool active() const { return m_active; }
    bool historyEnabled() const { return m_historyEnabled; }
    bool pinsOnly() const { return m_pinsOnly; }
    QString orderLabel() const { return m_orderLabel; }
    QString usageText() const { return m_usageText; }
    QString hotkeyText() const { return m_hotkeyText; }
    QString filterMode() const { return m_filterMode; }
    void setFilterMode(const QString& mode);
    QString searchText() const { return m_searchText; }
    void setSearchText(const QString& text);
    bool recognizing() const { return m_recognizing; }
    void setRecognizing(bool on);

    // Inactive while the panel window is hidden: release cached thumbnails and
    // ignore passive refresh() calls so idle memory and background decoding stay zero.
    void setActive(bool on);

    // Rebuilds the view model from live PinHistory + optional on-disk CaptureHistory
    // + optional host clipboard screenshots & clipboard image OCR + plugin OCR cache.
    // Reuses cached thumbnails for unchanged entries and decodes missing ones asynchronously.
    void refresh(const capture::PinHistory& history, const std::function<bool(quint64)>& isOpen,
        const QString& diskFolder, const QStringList& diskIds, const QString& pinHotkey,
        const std::vector<ClipScreenshot>& clipShots = {}, const std::vector<ImageOcr>& imageOcr = {},
        const QHash<QString, QString>& ocrCache = {});

    // Image entries still lacking OCR text, prioritizing entries in the active filter tab.
    std::vector<OcrTarget> pendingOcrTargets() const;

    // Applies recognized OCR text in place and updates active search results live.
    bool applyOcrText(const QString& key, const QString& text);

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
    void filterChanged();
    void noticed(const QString& text, bool failed);
    void restoreRequested(quint64 memoryId, const QString& captureHistoryId, qint64 clipId, const QString& filePath);
    void copyRequested(quint64 memoryId, const QString& captureHistoryId, qint64 clipId, const QString& filePath);
    void editRequested(quint64 memoryId, const QString& captureHistoryId, qint64 clipId, const QString& filePath);
    void removeRequested(quint64 memoryId, const QString& captureHistoryId, qint64 clipId);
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
        quint64 memoryGeneration = 0;
        QString captureHistoryId;
        qint64 clipId = 0;
        QString filePath;
        QImage thumbnail;
        QSize pixelSize;
        qint64 timestampMs = 0;
        QString copiedText;
        QString ocrText;
        bool ocrRead = false;
        bool onScreen = false;
        bool annotated = false;
        bool diskOnly = false;
        bool clipOnly = false;
        bool pinned = true;
        bool screenshot = true;
        int restoreRank = 0;
        // Backing source for on-demand thumbnail decoding when filter reveals an entry.
        QImage decodeRaw;
        QByteArray decodePng;
        QString decodeDiskFolder;
    };

    struct DecodeTask {
        QString key;
        QString cacheKey;
        QImage rawImage;
        QByteArray png;
        QString diskFolder;
        QString diskId;
        QString filePath;
    };

    static QString formatTimestamp(qint64 ms, qint64 nowMs);
    static QString formatBytes(std::size_t bytes);
    static bool matchesFilter(const Entry& entry, const QString& filterMode, const QStringList& terms);
    void applyFilter();
    void startDecode(std::vector<DecodeTask> tasks);
    void stopDecode();
    void applyDecoded(quint64 token, const QString& key, const QString& cacheKey, QImage thumb, QSize decodedSize);

    std::vector<Entry> m_allItems;
    std::vector<Entry> m_items;
    QHash<QString, QImage> m_thumbCache;
    int m_restorableCount = 0;
    bool m_active = true;
    bool m_historyEnabled = true;
    bool m_pinsOnly = false;
    QString m_orderLabel;
    QString m_usageText;
    QString m_hotkeyText;
    QString m_filterMode = QStringLiteral("all");
    QString m_searchText;
    bool m_recognizing = false;
    std::atomic<quint64> m_loadToken {0};
    std::jthread m_loader;
};

} // namespace ws::captureplugin
