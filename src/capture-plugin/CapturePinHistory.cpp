#include "CapturePinHistory.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QImageReader>
#include <QMetaObject>
#include <QPointer>
#include <QSet>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace ws::captureplugin {

namespace {

// Card preview area is ~216 x 124 logical px; 360 x 210 physical px stays sharp up to 175% DPI.
constexpr QSize kThumbnailMax(360, 210);
constexpr double kMaxThumbAspect = 3.0;

} // namespace

CapturePinHistory::CapturePinHistory(QObject* parent)
    : QAbstractListModel(parent)
{
}

CapturePinHistory::~CapturePinHistory()
{
    stopDecode();
}

QImage CapturePinHistory::makeThumbnail(const QImage& source)
{
    if (source.isNull())
        return {};
    QImage sample = source;
    const int w = source.width();
    const int h = source.height();
    // Long or ultra-wide screenshots show their top-left portion instead of collapsing to a thin strip.
    if (h > 0 && w > 0) {
        if (static_cast<double>(h) / static_cast<double>(w) > kMaxThumbAspect) {
            const int cutH = std::max(1, static_cast<int>(w * kMaxThumbAspect));
            sample = source.copy(0, 0, w, std::min(h, cutH));
        } else if (static_cast<double>(w) / static_cast<double>(h) > kMaxThumbAspect) {
            const int cutW = std::max(1, static_cast<int>(h * kMaxThumbAspect));
            sample = source.copy(0, 0, std::min(w, cutW), h);
        }
    }
    if (sample.width() <= kThumbnailMax.width() && sample.height() <= kThumbnailMax.height())
        return sample;
    return sample.scaled(kThumbnailMax, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

int CapturePinHistory::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : count();
}

QVariant CapturePinHistory::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= count())
        return {};
    const Entry& item = m_items[static_cast<std::size_t>(index.row())];
    switch (role) {
    case EntryKeyRole:
        return item.key;
    case ThumbnailRole:
        return item.thumbnail;
    case HasThumbRole:
        return !item.thumbnail.isNull();
    case SizeRole:
        return item.pixelSize.isValid() && !item.pixelSize.isEmpty()
            ? tr("%1 × %2").arg(item.pixelSize.width()).arg(item.pixelSize.height())
            : QString();
    case TimeRole:
        return formatTimestamp(item.timestampMs, QDateTime::currentMSecsSinceEpoch());
    case TextRole:
        return item.copiedText;
    case OcrTextRole:
        return item.ocrText;
    case OpenRole:
        return item.onScreen;
    case AnnotatedRole:
        return item.annotated;
    case DiskOnlyRole:
        return item.diskOnly;
    case ClipOnlyRole:
        return item.clipOnly;
    case PinnedRole:
        return item.pinned;
    case ScreenshotRole:
        return item.screenshot;
    case RestoreRankRole:
        return item.restoreRank;
    default:
        return {};
    }
}

QHash<int, QByteArray> CapturePinHistory::roleNames() const
{
    return {
        {EntryKeyRole, "entryKey"},
        {ThumbnailRole, "thumbnail"},
        {HasThumbRole, "hasThumbnail"},
        {SizeRole, "pixels"},
        {TimeRole, "timeText"},
        {TextRole, "copiedText"},
        {OcrTextRole, "ocrText"},
        {OpenRole, "onScreen"},
        {AnnotatedRole, "annotated"},
        {DiskOnlyRole, "diskOnly"},
        {ClipOnlyRole, "clipOnly"},
        {PinnedRole, "pinned"},
        {ScreenshotRole, "isScreenshot"},
        {RestoreRankRole, "restoreRank"},
    };
}

void CapturePinHistory::setFilterMode(const QString& mode)
{
    const QString normalized = (mode == u"screenshots"_s || mode == u"pins"_s) ? mode : u"all"_s;
    if (m_filterMode == normalized)
        return;
    m_filterMode = normalized;
    emit filterChanged();
    if (m_active)
        applyFilter();
}

void CapturePinHistory::setSearchText(const QString& text)
{
    if (m_searchText == text)
        return;
    m_searchText = text;
    emit filterChanged();
    if (m_active)
        applyFilter();
}

void CapturePinHistory::setRecognizing(bool on)
{
    if (m_recognizing == on)
        return;
    m_recognizing = on;
    emit stateChanged();
}

bool CapturePinHistory::matchesFilter(const Entry& entry, const QString& filterMode, const QStringList& terms)
{
    if (filterMode == u"pins"_s && !entry.pinned)
        return false;
    if (filterMode == u"screenshots"_s && !entry.screenshot)
        return false;
    if (terms.isEmpty())
        return true;
    for (const QString& term : terms) {
        const bool inOcr = !entry.ocrText.isEmpty() && entry.ocrText.contains(term, Qt::CaseInsensitive);
        const bool inText = !entry.copiedText.isEmpty() && entry.copiedText.contains(term, Qt::CaseInsensitive);
        if (!inOcr && !inText)
            return false;
    }
    return true;
}

void CapturePinHistory::setActive(bool on)
{
    if (m_active == on)
        return;
    m_active = on;
    if (!m_active)
        releaseThumbnails();
}

QString CapturePinHistory::formatTimestamp(qint64 ms, qint64 nowMs)
{
    if (ms <= 0)
        return {};
    const qint64 diffSec = (nowMs - ms) / 1000;
    if (diffSec >= 0 && diffSec < 60)
        return tr("刚刚");
    if (diffSec >= 60 && diffSec < 3600)
        return tr("%1 分钟前").arg(diffSec / 60);
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(ms);
    const QDateTime now = QDateTime::fromMSecsSinceEpoch(nowMs);
    if (dt.date() == now.date())
        return dt.toString(u"HH:mm"_s);
    if (dt.date().year() == now.date().year())
        return dt.toString(u"MM-dd HH:mm"_s);
    return dt.toString(u"yyyy-MM-dd"_s);
}

QString CapturePinHistory::formatBytes(std::size_t bytes)
{
    if (bytes < 1024)
        return u"%1 B"_s.arg(bytes);
    if (bytes < 1024 * 1024)
        return u"%1 KB"_s.arg(static_cast<double>(bytes) / 1024.0, 0, 'f', 0);
    return u"%1 MB"_s.arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
}

void CapturePinHistory::refresh(const capture::PinHistory& history, const std::function<bool(quint64)>& isOpen,
    const QString& diskFolder, const QStringList& diskIds, const QString& pinHotkey,
    const std::vector<ClipScreenshot>& clipShots, const std::vector<ImageOcr>& imageOcr,
    const QHash<QString, QString>& ocrCache)
{
    if (!m_active)
        return;
    stopDecode();

    m_historyEnabled = history.enabled();
    m_pinsOnly = history.pinsOnly();
    m_orderLabel = history.order() == capture::PinHistoryOrder::CreatedTime ? tr("按截图时间") : tr("最近关闭优先");
    m_hotkeyText = pinHotkey;

    std::vector<Entry> all;
    QSet<QString> keptCacheKeys;
    int restorable = 0;

    std::vector<bool> clipConsumed(clipShots.size(), false);
    const auto timeClose = [](qint64 a, qint64 b) {
        return a > 0 && b > 0 && std::abs(a - b) <= 5000;
    };
    const auto attachClip = [&](Entry& row, qint64 createdMs) {
        if (!row.pixelSize.isValid() || createdMs <= 0)
            return;
        if (row.screenshot) {
            // Prefer an unconsumed match so each clipboard screenshot deduplicates cleanly,
            // but also allow subsequent pins of the same screenshot (#940) to inherit its OCR text
            // without being starved by clipConsumed.
            std::optional<std::size_t> unconsumed;
            std::optional<std::size_t> sharedOcr;
            for (std::size_t i = 0; i < clipShots.size(); ++i) {
                const ClipScreenshot& c = clipShots[i];
                if (c.pixelSize != row.pixelSize
                    || (!timeClose(c.createdMs, createdMs) && !timeClose(c.usedMs, createdMs)))
                    continue;
                if (!clipConsumed[i] && !unconsumed)
                    unconsumed = i;
                if (!sharedOcr || (clipShots[*sharedOcr].ocrText.isEmpty() && !c.ocrText.isEmpty()))
                    sharedOcr = i;
            }
            if (unconsumed) {
                const ClipScreenshot& c = clipShots[*unconsumed];
                clipConsumed[*unconsumed] = true;
                row.clipId = c.clipId;
                if (row.filePath.isEmpty())
                    row.filePath = c.filePath;
                if (row.ocrText.isEmpty() && !c.ocrText.isEmpty()) {
                    row.ocrText = c.ocrText.simplified();
                    row.ocrRead = true;
                } else if (c.ocrRead) {
                    row.ocrRead = true;
                }
                return;
            }
            if (sharedOcr) {
                const ClipScreenshot& c = clipShots[*sharedOcr];
                if (row.filePath.isEmpty())
                    row.filePath = c.filePath;
                if (row.ocrText.isEmpty() && !c.ocrText.isEmpty()) {
                    row.ocrText = c.ocrText.simplified();
                    row.ocrRead = true;
                } else if (c.ocrRead) {
                    row.ocrRead = true;
                }
            }
            return;
        }
        // Non-screenshot image pin (e.g. pinned from clipboard): inherit OCR from matching clipboard image.
        if (row.copiedText.isEmpty() && row.ocrText.isEmpty()) {
            for (const ImageOcr& img : imageOcr) {
                if (img.pixelSize == row.pixelSize && !img.ocrText.isEmpty()
                    && (timeClose(img.createdMs, createdMs) || timeClose(img.usedMs, createdMs))) {
                    row.ocrText = img.ocrText.simplified();
                    row.ocrRead = true;
                    return;
                }
            }
        }
    };

    const auto attachCachedOcr = [&](Entry& row) {
        if (row.ocrRead || !row.ocrText.isEmpty() || !row.copiedText.isEmpty())
            return;
        if (const auto it = ocrCache.constFind(row.cacheKey); it != ocrCache.constEnd()) {
            row.ocrText = it->simplified();
            row.ocrRead = true;
        }
    };

    if (history.enabled()) {
        const auto ordered = history.ordered();
        all.reserve(ordered.size() + static_cast<std::size_t>(diskIds.size()) + clipShots.size());
        for (const capture::PinHistoryEntry* entry : ordered) {
            if (!entry)
                continue;
            const bool open = isOpen && isOpen(entry->id);
            const bool eligible = !open && (!m_pinsOnly || (entry->pinned && entry->closedMs > 0));
            Entry row;
            row.key = u"mem:"_s + QString::number(entry->id);
            row.cacheKey = row.key + u":"_s + QString::number(entry->generation);
            row.memoryId = entry->id;
            row.memoryGeneration = entry->generation;
            row.captureHistoryId = entry->captureHistoryId;
            row.pixelSize = entry->imageSize;
            row.timestampMs = history.order() == capture::PinHistoryOrder::CreatedTime
                ? entry->createdMs
                : std::max(entry->createdMs, entry->closedMs);
            row.copiedText = entry->copiedText.simplified().left(80);
            row.ocrText = entry->ocrText.simplified();
            row.ocrRead = entry->ocrRead || !row.ocrText.isEmpty();
            row.onScreen = open;
            row.annotated = !entry->project.isEmpty();
            row.diskOnly = false;
            row.pinned = entry->pinned;
            row.screenshot = entry->screenshot && entry->copiedText.isEmpty();
            if (eligible)
                row.restoreRank = ++restorable;
            attachCachedOcr(row);
            attachClip(row, entry->createdMs);

            keptCacheKeys.insert(row.cacheKey);
            if (const auto cached = m_thumbCache.constFind(row.cacheKey); cached != m_thumbCache.constEnd()) {
                row.thumbnail = *cached;
            } else {
                row.decodeRaw = entry->image;
                row.decodePng = entry->png;
            }
            all.push_back(std::move(row));
        }

        // Unloaded on-disk CaptureHistory shots are also recalled after a restart
        // when not in pins-only mode and total memory entries remain below limit.
        if (!m_pinsOnly && !diskFolder.isEmpty()) {
            const int remainingSlots = std::max(0, history.limit() - history.count());
            int addedDisk = 0;
            for (const QString& diskId : diskIds) {
                if (addedDisk >= remainingSlots)
                    break;
                if (history.containsCaptureHistoryId(diskId))
                    continue;
                const auto summary = capture::CaptureHistory::readSummary(diskFolder, diskId);
                if (!summary)
                    continue;
                Entry row;
                row.key = u"disk:"_s + diskId;
                row.cacheKey = row.key;
                row.captureHistoryId = diskId;
                row.pixelSize = summary->selectionSize;
                row.timestampMs = summary->createdMs;
                row.annotated = summary->annotated;
                row.diskOnly = true;
                row.pinned = false;
                row.screenshot = true;
                row.restoreRank = ++restorable;
                attachCachedOcr(row);
                attachClip(row, summary->createdMs);

                keptCacheKeys.insert(row.cacheKey);
                if (const auto cached = m_thumbCache.constFind(row.cacheKey); cached != m_thumbCache.constEnd()) {
                    row.thumbnail = *cached;
                } else {
                    row.decodeDiskFolder = diskFolder;
                }
                all.push_back(std::move(row));
                ++addedDisk;
            }
        }
    }

    // Merge remaining host clipboard screenshots (with recognized OCR text) so
    // the unified visual panel can browse and search all recorded screenshots (#921).
    for (std::size_t i = 0; i < clipShots.size(); ++i) {
        if (clipConsumed[i])
            continue;
        const ClipScreenshot& c = clipShots[i];
        if (c.clipId <= 0 || c.filePath.isEmpty())
            continue;
        Entry row;
        row.key = u"clip:"_s + QString::number(c.clipId);
        row.cacheKey = row.key;
        row.clipId = c.clipId;
        row.filePath = c.filePath;
        row.pixelSize = c.pixelSize;
        row.timestampMs = c.createdMs;
        row.ocrText = c.ocrText.simplified();
        row.ocrRead = c.ocrRead || !row.ocrText.isEmpty();
        row.clipOnly = true;
        row.pinned = false;
        row.screenshot = true;
        attachCachedOcr(row);
        keptCacheKeys.insert(row.cacheKey);
        if (const auto cached = m_thumbCache.constFind(row.cacheKey); cached != m_thumbCache.constEnd())
            row.thumbnail = *cached;
        all.push_back(std::move(row));
    }

    // Evict stale cache entries for items no longer listed.
    for (auto it = m_thumbCache.begin(); it != m_thumbCache.end();) {
        if (!keptCacheKeys.contains(it.key()))
            it = m_thumbCache.erase(it);
        else
            ++it;
    }

    const std::size_t memBytes = history.visibleBytes();
    if (all.empty())
        m_usageText.clear();
    else if (memBytes > 0)
        m_usageText = tr("%1 项 · %2").arg(all.size()).arg(formatBytes(memBytes));
    else
        m_usageText = tr("%1 项").arg(all.size());

    m_allItems = std::move(all);
    m_restorableCount = restorable;
    applyFilter();
    emit stateChanged();
}

void CapturePinHistory::applyFilter()
{
    stopDecode();
    const QStringList terms = m_searchText.trimmed().split(u' ', Qt::SkipEmptyParts);
    std::vector<Entry> filtered;
    std::vector<DecodeTask> decodeQueue;
    filtered.reserve(m_allItems.size());
    for (Entry& item : m_allItems) {
        if (!matchesFilter(item, m_filterMode, terms))
            continue;
        if (item.thumbnail.isNull()) {
            if (const auto cached = m_thumbCache.constFind(item.cacheKey); cached != m_thumbCache.constEnd()) {
                item.thumbnail = *cached;
            } else if (!item.decodeRaw.isNull() || !item.decodePng.isEmpty() || !item.decodeDiskFolder.isEmpty()
                || !item.filePath.isEmpty()) {
                DecodeTask task;
                task.key = item.key;
                task.cacheKey = item.cacheKey;
                task.rawImage = item.decodeRaw;
                task.png = item.decodePng;
                task.diskFolder = item.decodeDiskFolder;
                task.diskId = item.captureHistoryId;
                task.filePath = item.filePath;
                decodeQueue.push_back(std::move(task));
            }
        }
        filtered.push_back(item);
    }

    beginResetModel();
    m_items = std::move(filtered);
    endResetModel();
    emit countChanged();

    if (!decodeQueue.empty())
        startDecode(std::move(decodeQueue));
}

std::vector<CapturePinHistory::OcrTarget> CapturePinHistory::pendingOcrTargets() const
{
    std::vector<OcrTarget> primary;
    std::vector<OcrTarget> secondary;
    for (const Entry& item : m_allItems) {
        if (item.ocrRead || !item.ocrText.isEmpty() || !item.copiedText.isEmpty())
            continue;
        const bool inFilter = matchesFilter(item, m_filterMode, {});
        OcrTarget target;
        target.key = item.key;
        target.cacheKey = item.cacheKey;
        target.memoryId = item.memoryId;
        target.memoryGeneration = item.memoryGeneration;
        target.captureHistoryId = item.captureHistoryId;
        target.filePath = item.filePath;
        target.inCurrentFilter = inFilter;
        (inFilter ? primary : secondary).push_back(std::move(target));
    }
    primary.insert(primary.end(), std::make_move_iterator(secondary.begin()), std::make_move_iterator(secondary.end()));
    return primary;
}

bool CapturePinHistory::applyOcrText(const QString& key, const QString& text)
{
    const QString cleaned = text.simplified();
    Entry* found = nullptr;
    for (Entry& item : m_allItems) {
        if (item.key == key) {
            item.ocrText = cleaned;
            item.ocrRead = true;
            found = &item;
            break;
        }
    }
    if (!found)
        return false;
    const QStringList terms = m_searchText.trimmed().split(u' ', Qt::SkipEmptyParts);
    int visibleRow = -1;
    for (int i = 0; i < count(); ++i) {
        if (m_items[static_cast<std::size_t>(i)].key == key) {
            visibleRow = i;
            break;
        }
    }
    if (!terms.isEmpty()) {
        const bool nowMatches = matchesFilter(*found, m_filterMode, terms);
        if (nowMatches != (visibleRow >= 0)) {
            if (m_active)
                applyFilter();
            return true;
        }
    }
    if (visibleRow >= 0) {
        m_items[static_cast<std::size_t>(visibleRow)].ocrText = cleaned;
        m_items[static_cast<std::size_t>(visibleRow)].ocrRead = true;
        const QModelIndex idx = index(visibleRow);
        emit dataChanged(idx, idx, {OcrTextRole});
    }
    return true;
}

void CapturePinHistory::releaseThumbnails()
{
    stopDecode();
    m_thumbCache.clear();
    m_recognizing = false;
    const bool had = !m_items.empty() || !m_allItems.empty();
    m_allItems.clear();
    if (had) {
        beginResetModel();
        m_items.clear();
        m_restorableCount = 0;
        endResetModel();
        emit countChanged();
    }
}

void CapturePinHistory::setPreviewState(bool historyEnabled, bool pinsOnly, const QString& orderLabel,
    const QString& usageText, const QString& hotkeyText, std::vector<PreviewEntry> entries)
{
    stopDecode();
    m_thumbCache.clear();
    m_historyEnabled = historyEnabled;
    m_pinsOnly = pinsOnly;
    m_orderLabel = orderLabel;
    m_usageText = usageText;
    m_hotkeyText = hotkeyText;

    std::vector<Entry> all;
    all.reserve(entries.size());
    int restorable = 0;
    for (PreviewEntry& src : entries) {
        Entry row;
        row.key = std::move(src.key);
        row.cacheKey = row.key;
        row.thumbnail = std::move(src.thumbnail);
        row.pixelSize = src.pixelSize;
        row.timestampMs = src.timestampMs;
        row.copiedText = std::move(src.copiedText);
        row.ocrText = std::move(src.ocrText);
        row.onScreen = src.onScreen;
        row.annotated = src.annotated;
        row.diskOnly = src.diskOnly;
        row.clipOnly = src.clipOnly;
        row.pinned = src.pinned;
        row.screenshot = src.screenshot && row.copiedText.isEmpty();
        row.restoreRank = src.restoreRank;
        if (!row.thumbnail.isNull())
            m_thumbCache.insert(row.cacheKey, row.thumbnail);
        if (row.restoreRank > 0)
            ++restorable;
        all.push_back(std::move(row));
    }
    m_allItems = std::move(all);
    m_restorableCount = restorable;
    applyFilter();
    emit stateChanged();
}

void CapturePinHistory::restore(int index)
{
    if (index < 0 || index >= count())
        return;
    const Entry& item = m_items[static_cast<std::size_t>(index)];
    emit restoreRequested(item.memoryId, item.captureHistoryId, item.clipId, item.filePath);
}

void CapturePinHistory::copy(int index)
{
    if (index < 0 || index >= count())
        return;
    const Entry& item = m_items[static_cast<std::size_t>(index)];
    emit copyRequested(item.memoryId, item.captureHistoryId, item.clipId, item.filePath);
}

void CapturePinHistory::edit(int index)
{
    if (index < 0 || index >= count())
        return;
    const Entry& item = m_items[static_cast<std::size_t>(index)];
    emit editRequested(item.memoryId, item.captureHistoryId, item.clipId, item.filePath);
}

void CapturePinHistory::remove(int index)
{
    if (index < 0 || index >= count())
        return;
    const Entry& item = m_items[static_cast<std::size_t>(index)];
    emit removeRequested(item.memoryId, item.captureHistoryId, item.clipId);
}

void CapturePinHistory::clearAll()
{
    emit clearAllRequested();
}

void CapturePinHistory::stopDecode()
{
    m_loadToken.fetch_add(1, std::memory_order_acq_rel);
    if (m_loader.joinable()) {
        m_loader.request_stop();
        m_loader.join();
    }
}

void CapturePinHistory::startDecode(std::vector<DecodeTask> tasks)
{
    const quint64 token = m_loadToken.fetch_add(1, std::memory_order_acq_rel) + 1;
    QPointer<CapturePinHistory> self(this);
    m_loader = std::jthread([self, token, tasks = std::move(tasks)](std::stop_token stop) mutable {
        for (DecodeTask& task : tasks) {
            if (stop.stop_requested())
                return;
            QImage source;
            try {
                if (!task.rawImage.isNull()) {
                    source = std::move(task.rawImage);
                } else if (!task.png.isEmpty()) {
                    source = capture::PinHistory::decodePng(task.png);
                } else if (!task.diskFolder.isEmpty() && !task.diskId.isEmpty()) {
                    if (const auto shot = capture::CaptureHistory::read(task.diskFolder, task.diskId)) {
                        if (const auto rendered = capture::renderHistoryShot(*shot))
                            source = std::move(rendered->image);
                    }
                } else if (!task.filePath.isEmpty()) {
                    QImageReader reader(task.filePath);
                    reader.setAutoTransform(true);
                    source = reader.read();
                }
            } catch (...) {
                source = {};
            }
            if (stop.stop_requested())
                return;
            if (source.isNull())
                continue;
            const QSize decodedSize = source.size();
            QImage thumb = makeThumbnail(source);
            if (thumb.isNull() || stop.stop_requested())
                continue;
            QMetaObject::invokeMethod(
                qApp,
                [self, token, key = std::move(task.key), cacheKey = std::move(task.cacheKey), thumb = std::move(thumb),
                    decodedSize]() mutable {
                    if (!self)
                        return;
                    self->applyDecoded(token, key, cacheKey, std::move(thumb), decodedSize);
                },
                Qt::QueuedConnection);
        }
    });
}

void CapturePinHistory::applyDecoded(
    quint64 token, const QString& key, const QString& cacheKey, QImage thumb, QSize decodedSize)
{
    if (token != m_loadToken.load(std::memory_order_acquire) || thumb.isNull())
        return;
    m_thumbCache.insert(cacheKey, thumb);
    for (Entry& item : m_allItems) {
        if (item.key == key) {
            item.thumbnail = thumb;
            if (item.pixelSize.isEmpty() && decodedSize.isValid())
                item.pixelSize = decodedSize;
            break;
        }
    }
    for (int i = 0; i < count(); ++i) {
        Entry& item = m_items[static_cast<std::size_t>(i)];
        if (item.key == key) {
            item.thumbnail = thumb;
            if (item.pixelSize.isEmpty() && decodedSize.isValid())
                item.pixelSize = decodedSize;
            const QModelIndex idx = index(i);
            emit dataChanged(idx, idx, {ThumbnailRole, HasThumbRole, SizeRole});
            break;
        }
    }
}

} // namespace ws::captureplugin

#include "moc_CapturePinHistory.cpp"
