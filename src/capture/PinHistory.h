#pragma once

#include <QByteArray>
#include <QImage>
#include <QPoint>
#include <QString>

#include <functional>
#include <optional>
#include <vector>

namespace ws::capture {

// Restoration order when pressing the global pin hotkey repeatedly (#446):
// - RecentClosed: most recently active first — max(createdMs, closedMs) descending,
//   so a freshly taken screenshot or a just-closed pin comes back first.
// - CreatedTime: strictly by capture/creation timestamp descending.
enum class PinHistoryOrder { RecentClosed, CreatedTime };

PinHistoryOrder pinHistoryOrderFromName(const QString& name);
QString pinHistoryOrderName(PinHistoryOrder order);

// One remembered pin or screenshot entry for repeated-hotkey recall.
// Large bitmaps are compressed to PNG off the GUI thread (setEncodedPng) so
// dozens of entries take a few megabytes instead of hundreds.
struct PinHistoryEntry {
    quint64 id = 0;
    quint64 generation = 1; // incremented whenever pixels change; drops stale background PNG encodings
    QImage image; // cleared once encoded to `png`
    QByteArray png;
    QSize imageSize; // physical pixels, kept even after `image` is freed to PNG
    QByteArray project; // editable annotations (.wsedit), empty if none
    QPoint origin; // physical, virtual desktop (where it was captured or closed)
    QPoint anchor; // physical anchor for pinFitted()
    bool fitted = false;
    bool screenshot = true;
    bool pinned = false; // true once the entry is, or was, a pin on screen
    QString sourcePath; // original writable image file path (#427), if any
    QString copiedText; // copied-text pin payload (#388), if any
    QString ocrText; // recognized text inside image, for history search (#940)
    bool ocrRead = false; // true once OCR has completed for the current pixels
    QString captureHistoryId; // on-disk CaptureHistory id, for deduplication
    QString clipboardOriginId; // WinShun capture origin id placed on clipboard
    quint32 clipboardSeq = 0; // clipboard sequence number when captured from clipboard
    qint64 createdMs = 0;
    qint64 closedMs = 0; // 0 until the pin is closed
};

// Bounded, pure-logic history stack for pin recall (#446).
// Keeps no window handles or threads of its own so every ordering, eviction,
// edit-update and deduplication rule is unit-tested directly (tst_pinhistory).
class PinHistory {
public:
    static constexpr int kDefaultLimit = 20;
    static constexpr int kMaxLimit = 100;
    // Upper bound on what the remembered entries hold (their PNGs and
    // editable projects; a picture still being encoded is not counted). The
    // newest entry always stays, so even a single huge screenshot recalls.
    static constexpr std::size_t kDefaultMaxBytes = std::size_t {48} << 20;

    void setLimit(int count);
    int limit() const { return m_limit; }
    bool enabled() const { return m_limit > 0; }

    void setMaxBytes(std::size_t bytes);
    std::size_t maxBytes() const { return m_maxBytes; }
    std::size_t totalBytes() const;
    // Bytes held by entries visible under the current mode (excludes hidden unpinned captures in pinsOnly mode).
    std::size_t visibleBytes() const;

    void setOrder(PinHistoryOrder order) { m_order = order; }
    PinHistoryOrder order() const { return m_order; }

    void setPinsOnly(bool on) { m_pinsOnly = on; }
    bool pinsOnly() const { return m_pinsOnly; }

    int count() const { return static_cast<int>(m_entries.size()); }
    int pinCount() const; // entries that are or were pins on screen (unpinned captures excluded)
    bool empty() const { return m_entries.empty(); }
    bool remove(quint64 id);
    void clear() { m_entries.clear(); }

    // Entries visible under the current mode (respecting pinsOnly), sorted in exact
    // recall order (same key and tie-break as nextToRestore).
    std::vector<const PinHistoryEntry*> ordered() const;

    // Records a new entry and returns its assigned id (0 when disabled or empty image/png).
    // Deduplicates by non-empty captureHistoryId (updating the existing entry instead).
    // While pinsOnly is on, unpinned captures are not recorded.
    quint64 record(PinHistoryEntry entry);

    // Marks an existing entry as having been pinned on screen (e.g. when a raw
    // capture is restored onto the screen in another mode).
    void markPinned(quint64 id);

    // Records that a pin closed: stamps `closedMs`, optionally refreshes its
    // edited/transformed image, project, origin, sourcePath and recognized OCR text.
    void markClosed(quint64 id, qint64 closedMs, const QImage& image = {}, const QByteArray& project = {},
        std::optional<QPoint> origin = std::nullopt, std::optional<QString> sourcePath = std::nullopt,
        std::optional<QString> ocrText = std::nullopt);

    // Updates an existing entry's pixels/project (e.g. after editing a pin in place).
    // Returns the new generation (0 if `id` is not found).
    quint64 updateImage(quint64 id, const QImage& image, const QByteArray& project);

    // Stores recognized OCR text and marks the entry read when `generation` still matches.
    bool setOcrText(quint64 id, quint64 generation, QString text);

    // Stores the background-encoded PNG and releases the uncompressed QImage when
    // `generation` still matches the entry's current generation.
    void setEncodedPng(quint64 id, quint64 generation, QByteArray png);

    // Current generation for `id`, or 0 if absent.
    quint64 generationOf(quint64 id) const;

    // Picks the next entry not currently open on screen according to `m_order`.
    // With pinsOnly, only entries that were actually pinned and then closed are
    // eligible (including pictures and text cards explicitly pinned by the user);
    // unpinned captures are skipped. Returns nullopt when disabled, empty, or nothing eligible is closed.
    std::optional<PinHistoryEntry> nextToRestore(const std::function<bool(quint64)>& isOpen) const;

    // Lookup helpers for deduplication against on-disk CaptureHistory and clipboard state.
    bool containsCaptureHistoryId(const QString& captureHistoryId) const;
    std::optional<quint64> findByClipboardOrigin(const QString& originId) const;
    std::optional<quint64> findByClipboardSeq(quint32 seq) const;
    const PinHistoryEntry* find(quint64 id) const;

    // Fast PNG codec helpers (zlib level 1, matching CaptureHistory).
    static QByteArray encodePng(const QImage& image);
    static QImage decodePng(const QByteArray& png);
    static QImage resolveImage(const PinHistoryEntry& entry);

private:
    static std::size_t entryBytes(const PinHistoryEntry& entry);
    qint64 sortKey(const PinHistoryEntry& entry) const;
    void prune();
    PinHistoryEntry* findMutable(quint64 id);

    int m_limit = kDefaultLimit;
    std::size_t m_maxBytes = kDefaultMaxBytes;
    PinHistoryOrder m_order = PinHistoryOrder::RecentClosed;
    bool m_pinsOnly = false;
    quint64 m_nextId = 1;
    std::vector<PinHistoryEntry> m_entries;
};

} // namespace ws::capture
