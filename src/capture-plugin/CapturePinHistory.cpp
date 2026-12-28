#include "CapturePinHistory.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QMetaObject>
#include <QPointer>
#include <QSet>

#include <algorithm>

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
    case OpenRole:
        return item.onScreen;
    case AnnotatedRole:
        return item.annotated;
    case DiskOnlyRole:
        return item.diskOnly;
    case PinnedRole:
        return item.pinned;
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
        {OpenRole, "onScreen"},
        {AnnotatedRole, "annotated"},
        {DiskOnlyRole, "diskOnly"},
        {PinnedRole, "pinned"},
        {RestoreRankRole, "restoreRank"},
    };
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
    const QString& diskFolder, const QStringList& diskIds, const QString& pinHotkey)
{
    if (!m_active)
        return;
    stopDecode();

    m_historyEnabled = history.enabled();
    m_pinsOnly = history.pinsOnly();
    m_orderLabel = history.order() == capture::PinHistoryOrder::CreatedTime ? tr("按截图时间") : tr("最近关闭优先");
    m_hotkeyText = pinHotkey;

    std::vector<Entry> next;
    std::vector<DecodeTask> decodeQueue;
    QSet<QString> keptCacheKeys;
    int restorable = 0;

    if (history.enabled()) {
        const auto ordered = history.ordered();
        next.reserve(ordered.size() + static_cast<std::size_t>(diskIds.size()));
        for (const capture::PinHistoryEntry* entry : ordered) {
            if (!entry)
                continue;
            const bool open = isOpen && isOpen(entry->id);
            const bool eligible = !open && (!m_pinsOnly || (entry->pinned && entry->closedMs > 0));
            Entry row;
            row.key = u"mem:"_s + QString::number(entry->id);
            row.cacheKey = row.key + u":"_s + QString::number(entry->generation);
            row.memoryId = entry->id;
            row.captureHistoryId = entry->captureHistoryId;
            row.pixelSize = entry->imageSize;
            row.timestampMs = history.order() == capture::PinHistoryOrder::CreatedTime
                ? entry->createdMs
                : std::max(entry->createdMs, entry->closedMs);
            row.copiedText = entry->copiedText.simplified().left(80);
            row.onScreen = open;
            row.annotated = !entry->project.isEmpty();
            row.diskOnly = false;
            row.pinned = entry->pinned;
            if (eligible)
                row.restoreRank = ++restorable;

            keptCacheKeys.insert(row.cacheKey);
            if (const auto cached = m_thumbCache.constFind(row.cacheKey); cached != m_thumbCache.constEnd()) {
                row.thumbnail = *cached;
            } else {
                DecodeTask task;
                task.key = row.key;
                task.cacheKey = row.cacheKey;
                task.rawImage = entry->image;
                task.png = entry->png;
                decodeQueue.push_back(std::move(task));
            }
            next.push_back(std::move(row));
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
                row.restoreRank = ++restorable;

                keptCacheKeys.insert(row.cacheKey);
                if (const auto cached = m_thumbCache.constFind(row.cacheKey); cached != m_thumbCache.constEnd()) {
                    row.thumbnail = *cached;
                } else {
                    DecodeTask task;
                    task.key = row.key;
                    task.cacheKey = row.cacheKey;
                    task.diskFolder = diskFolder;
                    task.diskId = diskId;
                    decodeQueue.push_back(std::move(task));
                }
                next.push_back(std::move(row));
                ++addedDisk;
            }
        }
    }

    // Evict stale cache entries for items no longer listed.
    for (auto it = m_thumbCache.begin(); it != m_thumbCache.end();) {
        if (!keptCacheKeys.contains(it.key()))
            it = m_thumbCache.erase(it);
        else
            ++it;
    }

    const std::size_t memBytes = history.visibleBytes();
    if (next.empty())
        m_usageText.clear();
    else if (memBytes > 0)
        m_usageText = tr("%1 项 · %2").arg(next.size()).arg(formatBytes(memBytes));
    else
        m_usageText = tr("%1 项").arg(next.size());

    beginResetModel();
    m_items = std::move(next);
    m_restorableCount = restorable;
    endResetModel();

    emit countChanged();
    emit stateChanged();

    if (!decodeQueue.empty())
        startDecode(std::move(decodeQueue));
}

void CapturePinHistory::releaseThumbnails()
{
    stopDecode();
    m_thumbCache.clear();
    if (!m_items.empty()) {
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

    std::vector<Entry> next;
    next.reserve(entries.size());
    int restorable = 0;
    for (PreviewEntry& src : entries) {
        Entry row;
        row.key = std::move(src.key);
        row.cacheKey = row.key;
        row.thumbnail = std::move(src.thumbnail);
        row.pixelSize = src.pixelSize;
        row.timestampMs = src.timestampMs;
        row.copiedText = std::move(src.copiedText);
        row.onScreen = src.onScreen;
        row.annotated = src.annotated;
        row.diskOnly = src.diskOnly;
        row.pinned = src.pinned;
        row.restoreRank = src.restoreRank;
        if (row.restoreRank > 0)
            ++restorable;
        next.push_back(std::move(row));
    }
    beginResetModel();
    m_items = std::move(next);
    m_restorableCount = restorable;
    endResetModel();
    emit countChanged();
    emit stateChanged();
}

void CapturePinHistory::restore(int index)
{
    if (index < 0 || index >= count())
        return;
    const Entry& item = m_items[static_cast<std::size_t>(index)];
    emit restoreRequested(item.memoryId, item.captureHistoryId);
}

void CapturePinHistory::copy(int index)
{
    if (index < 0 || index >= count())
        return;
    const Entry& item = m_items[static_cast<std::size_t>(index)];
    emit copyRequested(item.memoryId, item.captureHistoryId);
}

void CapturePinHistory::edit(int index)
{
    if (index < 0 || index >= count())
        return;
    const Entry& item = m_items[static_cast<std::size_t>(index)];
    emit editRequested(item.memoryId, item.captureHistoryId);
}

void CapturePinHistory::remove(int index)
{
    if (index < 0 || index >= count())
        return;
    const Entry& item = m_items[static_cast<std::size_t>(index)];
    emit removeRequested(item.memoryId, item.captureHistoryId);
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
