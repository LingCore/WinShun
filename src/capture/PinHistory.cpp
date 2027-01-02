#include "PinHistory.h"

#include <QBuffer>
#include <QDateTime>
#include <QImageReader>
#include <QImageWriter>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::capture {

namespace {

// Matches CaptureHistory: fast zlib level 1 PNG compression.
constexpr int kPngQuality = 80;

// An entry the user actually pinned on screen and later closed.
bool isClosedPin(const PinHistoryEntry& entry)
{
    return entry.pinned && entry.closedMs > 0;
}

QSize pngSize(const QByteArray& png)
{
    if (png.isEmpty())
        return {};
    QBuffer buffer;
    buffer.setData(png);
    if (!buffer.open(QIODevice::ReadOnly))
        return {};
    QImageReader reader(&buffer, "png");
    return reader.size();
}

} // namespace

PinHistoryOrder pinHistoryOrderFromName(const QString& name)
{
    return name.trimmed().compare(u"created"_s, Qt::CaseInsensitive) == 0 ? PinHistoryOrder::CreatedTime
                                                                          : PinHistoryOrder::RecentClosed;
}

QString pinHistoryOrderName(PinHistoryOrder order)
{
    return order == PinHistoryOrder::CreatedTime ? u"created"_s : u"closed"_s;
}

void PinHistory::setLimit(int count)
{
    m_limit = std::clamp(count, 0, kMaxLimit);
    prune();
}

void PinHistory::setMaxBytes(std::size_t bytes)
{
    m_maxBytes = bytes;
    prune();
}

// What an entry keeps for itself: its PNG and project. A picture not encoded
// yet is the pin's own (shared, and soon a PNG): counted, one full-screen
// capture of 3 monitors (100 MB) would push every other entry out.
std::size_t PinHistory::entryBytes(const PinHistoryEntry& entry)
{
    return static_cast<std::size_t>(entry.png.size()) + static_cast<std::size_t>(entry.project.size());
}

std::size_t PinHistory::totalBytes() const
{
    std::size_t total = 0;
    for (const PinHistoryEntry& entry : m_entries)
        total += entryBytes(entry);
    return total;
}

std::size_t PinHistory::visibleBytes() const
{
    if (!enabled())
        return 0;
    std::size_t total = 0;
    for (const PinHistoryEntry& entry : m_entries) {
        if (m_pinsOnly && !entry.pinned)
            continue;
        total += entryBytes(entry);
    }
    return total;
}

quint64 PinHistory::record(PinHistoryEntry entry)
{
    if (!enabled() || (entry.image.isNull() && entry.png.isEmpty()))
        return 0;
    if (m_pinsOnly && !entry.pinned)
        return 0;
    if (entry.createdMs <= 0)
        entry.createdMs = QDateTime::currentMSecsSinceEpoch();
    if (entry.imageSize.isEmpty())
        entry.imageSize = !entry.image.isNull() ? entry.image.size() : pngSize(entry.png);
    if (!entry.captureHistoryId.isEmpty()) {
        for (PinHistoryEntry& existing : m_entries) {
            if (existing.captureHistoryId == entry.captureHistoryId) {
                existing.image = std::move(entry.image);
                existing.png = std::move(entry.png);
                existing.imageSize = entry.imageSize;
                existing.project = std::move(entry.project);
                existing.origin = entry.origin;
                existing.anchor = entry.anchor;
                existing.fitted = entry.fitted;
                existing.screenshot = entry.screenshot;
                existing.pinned = existing.pinned || entry.pinned;
                existing.sourcePath = std::move(entry.sourcePath);
                existing.copiedText = std::move(entry.copiedText);
                if (entry.ocrRead || !entry.ocrText.isEmpty()) {
                    existing.ocrText = entry.ocrText.simplified();
                    existing.ocrRead = true;
                } else {
                    existing.ocrText.clear();
                    existing.ocrRead = false;
                }
                existing.clipboardOriginId = std::move(entry.clipboardOriginId);
                if (entry.clipboardSeq != 0)
                    existing.clipboardSeq = entry.clipboardSeq;
                existing.createdMs = entry.createdMs;
                if (entry.closedMs > 0)
                    existing.closedMs = entry.closedMs;
                ++existing.generation;
                prune();
                return existing.id;
            }
        }
    }
    if (!entry.ocrText.isEmpty()) {
        entry.ocrText = entry.ocrText.simplified();
        entry.ocrRead = true;
    }
    entry.id = m_nextId++;
    entry.generation = 1;
    m_entries.push_back(std::move(entry));
    const quint64 id = m_entries.back().id;
    prune();
    return id;
}

void PinHistory::markPinned(quint64 id)
{
    if (PinHistoryEntry* entry = findMutable(id))
        entry->pinned = true;
}

void PinHistory::markClosed(quint64 id, qint64 closedMs, const QImage& image, const QByteArray& project,
    std::optional<QPoint> origin, std::optional<QString> sourcePath, std::optional<QString> ocrText)
{
    PinHistoryEntry* entry = findMutable(id);
    if (!entry)
        return;
    entry->pinned = true;
    entry->closedMs = closedMs > 0 ? closedMs : QDateTime::currentMSecsSinceEpoch();
    if (!image.isNull()) {
        entry->image = image;
        entry->imageSize = image.size();
        entry->png.clear();
        ++entry->generation;
        if (!ocrText) {
            entry->ocrText.clear();
            entry->ocrRead = false;
        }
    }
    if (ocrText) {
        entry->ocrText = ocrText->simplified();
        entry->ocrRead = true;
    }
    if (!project.isEmpty() || !image.isNull())
        entry->project = project;
    if (origin) {
        entry->origin = *origin;
        // A pin moved or reopened after closing returns to where it was closed.
        entry->anchor = *origin;
    }
    if (sourcePath)
        entry->sourcePath = *sourcePath;
    prune();
}

quint64 PinHistory::updateImage(quint64 id, const QImage& image, const QByteArray& project)
{
    PinHistoryEntry* entry = findMutable(id);
    if (!entry || image.isNull())
        return 0;
    entry->image = image;
    entry->imageSize = image.size();
    entry->png.clear();
    entry->project = project;
    entry->ocrText.clear();
    entry->ocrRead = false;
    const quint64 gen = ++entry->generation;
    prune();
    return gen;
}

bool PinHistory::setOcrText(quint64 id, quint64 generation, QString text)
{
    PinHistoryEntry* entry = findMutable(id);
    if (!entry || entry->generation != generation)
        return false;
    const QString cleaned = text.simplified();
    const bool changed = !entry->ocrRead || entry->ocrText != cleaned;
    entry->ocrText = cleaned;
    entry->ocrRead = true;
    return changed;
}

void PinHistory::setEncodedPng(quint64 id, quint64 generation, QByteArray png)
{
    if (png.isEmpty())
        return;
    PinHistoryEntry* entry = findMutable(id);
    if (!entry || entry->generation != generation)
        return;
    entry->png = std::move(png);
    entry->image = {};
    prune();
}

quint64 PinHistory::generationOf(quint64 id) const
{
    const PinHistoryEntry* entry = find(id);
    return entry ? entry->generation : 0;
}

int PinHistory::pinCount() const
{
    return static_cast<int>(std::ranges::count_if(m_entries, [](const PinHistoryEntry& entry) { return entry.pinned; }));
}

bool PinHistory::remove(quint64 id)
{
    if (id == 0)
        return false;
    const auto it = std::ranges::find(m_entries, id, &PinHistoryEntry::id);
    if (it == m_entries.end())
        return false;
    m_entries.erase(it);
    return true;
}

std::vector<const PinHistoryEntry*> PinHistory::ordered() const
{
    std::vector<const PinHistoryEntry*> list;
    if (!enabled())
        return list;
    list.reserve(m_entries.size());
    for (const PinHistoryEntry& entry : m_entries) {
        if (m_pinsOnly && !entry.pinned)
            continue;
        list.push_back(&entry);
    }
    std::ranges::sort(list, [this](const PinHistoryEntry* a, const PinHistoryEntry* b) {
        const qint64 ka = sortKey(*a);
        const qint64 kb = sortKey(*b);
        return ka != kb ? ka > kb : a->id > b->id;
    });
    return list;
}

std::optional<PinHistoryEntry> PinHistory::nextToRestore(const std::function<bool(quint64)>& isOpen) const
{
    if (!enabled() || m_entries.empty())
        return std::nullopt;
    const PinHistoryEntry* best = nullptr;
    for (const PinHistoryEntry& entry : m_entries) {
        if (m_pinsOnly && !isClosedPin(entry))
            continue;
        if (isOpen && isOpen(entry.id))
            continue;
        if (!best) {
            best = &entry;
            continue;
        }
        const qint64 key = sortKey(entry);
        const qint64 bestKey = sortKey(*best);
        if (key > bestKey || (key == bestKey && entry.id > best->id))
            best = &entry;
    }
    return best ? std::optional<PinHistoryEntry>(*best) : std::nullopt;
}

bool PinHistory::containsCaptureHistoryId(const QString& captureHistoryId) const
{
    if (captureHistoryId.isEmpty())
        return false;
    return std::ranges::any_of(m_entries, [&](const PinHistoryEntry& e) { return e.captureHistoryId == captureHistoryId; });
}

std::optional<quint64> PinHistory::findByClipboardOrigin(const QString& originId) const
{
    if (originId.isEmpty())
        return std::nullopt;
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it) {
        if (it->clipboardOriginId == originId)
            return it->id;
    }
    return std::nullopt;
}

std::optional<quint64> PinHistory::findByClipboardSeq(quint32 seq) const
{
    if (seq == 0)
        return std::nullopt;
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it) {
        if (it->clipboardSeq == seq)
            return it->id;
    }
    return std::nullopt;
}

const PinHistoryEntry* PinHistory::find(quint64 id) const
{
    if (id == 0)
        return nullptr;
    const auto it = std::ranges::find(m_entries, id, &PinHistoryEntry::id);
    return it == m_entries.end() ? nullptr : &*it;
}

PinHistoryEntry* PinHistory::findMutable(quint64 id)
{
    if (id == 0)
        return nullptr;
    const auto it = std::ranges::find(m_entries, id, &PinHistoryEntry::id);
    return it == m_entries.end() ? nullptr : &*it;
}

qint64 PinHistory::sortKey(const PinHistoryEntry& entry) const
{
    return m_order == PinHistoryOrder::CreatedTime ? entry.createdMs : std::max(entry.createdMs, entry.closedMs);
}

void PinHistory::prune()
{
    if (m_limit <= 0) {
        m_entries.clear();
        return;
    }
    const bool overCount = std::ssize(m_entries) > m_limit;
    std::size_t used = 0;
    const bool checkBytes = m_maxBytes > 0 && m_entries.size() > 1;
    if (checkBytes)
        used = totalBytes();
    if (!overCount && (!checkBytes || used <= m_maxBytes))
        return;
    std::ranges::sort(m_entries, [this](const PinHistoryEntry& a, const PinHistoryEntry& b) {
        // In pins-only mode, evict unpinned raw captures before entries that were
        // actually pinned, so old captures cannot crowd out history pins.
        if (m_pinsOnly && a.pinned != b.pinned)
            return a.pinned;
        const qint64 ka = sortKey(a);
        const qint64 kb = sortKey(b);
        return ka != kb ? ka > kb : a.id > b.id;
    });
    if (overCount)
        m_entries.resize(static_cast<std::size_t>(m_limit));
    if (m_maxBytes > 0 && m_entries.size() > 1) {
        used = totalBytes();
        while (m_entries.size() > 1 && used > m_maxBytes) {
            used -= entryBytes(m_entries.back());
            m_entries.pop_back();
        }
    }
}

QByteArray PinHistory::encodePng(const QImage& image)
{
    if (image.isNull())
        return {};
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly))
        return {};
    QImageWriter writer(&buffer, "png");
    writer.setQuality(kPngQuality);
    const QImage opaque = image.hasAlphaChannel() ? image.convertToFormat(QImage::Format_ARGB32_Premultiplied) : image;
    return writer.write(opaque) ? bytes : QByteArray();
}

QImage PinHistory::decodePng(const QByteArray& png)
{
    if (png.isEmpty())
        return {};
    QBuffer buffer;
    buffer.setData(png);
    if (!buffer.open(QIODevice::ReadOnly))
        return {};
    QImageReader reader(&buffer, "png");
    reader.setAllocationLimit(0);
    return reader.read();
}

QImage PinHistory::resolveImage(const PinHistoryEntry& entry)
{
    return !entry.image.isNull() ? entry.image : decodePng(entry.png);
}

} // namespace ws::capture
