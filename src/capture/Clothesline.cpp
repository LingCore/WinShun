#include "Clothesline.h"

#include "../core/HeldFile.h"
#include "Geometry.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace ws::capture::line {

namespace {

constexpr auto kIndex = "index.json";
constexpr int kIndexVersion = 2; // 2: the list is the row as it hangs (cards moved by hand)

// A name of ours in the index: a bare file name, nothing that leads elsewhere.
bool bareName(const QString& name)
{
    return !name.isEmpty() && name != u"."_s && name != u".."_s && !name.contains(u'/') && !name.contains(u'\\')
        && !name.contains(u':');
}

} // namespace

double sag(double width)
{
    return std::min(28.0, std::max(0.0, width) * 0.016);
}

double ropeY(double x, double width)
{
    if (width <= 0)
        return kRopeTop;
    const double f = std::clamp(x / width, 0.0, 1.0);
    return kRopeTop + 4 * sag(width) * f * (1 - f);
}

int panelHeight(double width)
{
    return int(std::ceil(kRopeTop + sag(width) + kCardBelowRope + kThumbHeight + 2 * kInset + kBelowCards));
}

QSize windowPixels(QSize monitor, double scale)
{
    if (monitor.isEmpty() || scale <= 0)
        return {};
    const auto whole = [scale](int logical) {
        const double pixels = logical * scale;
        return std::abs(pixels - std::round(pixels)) < 1e-6;
    };
    int width = std::max(1, int(std::floor(monitor.width() / scale + 1e-6)));
    while (width > 1 && !whole(width))
        --width;
    int height = panelHeight(width);
    while (!whole(height))
        ++height;
    return {int(std::lround(width * scale)), int(std::lround(height * scale))};
}

QList<double> centres(int count, double width, std::optional<double> near)
{
    QList<double> result;
    if (count <= 0)
        return result;
    result.reserve(count);
    const double card = kThumbWidth + 2 * kInset;
    const double room = std::max(0.0, width - 2 * kSideMargin - card);
    const double step = count > 1 ? std::min(double(kPitch), room / (count - 1)) : 0;
    const double span = step * (count - 1);
    const double lowest = kSideMargin + card / 2;
    const double highest = std::max(lowest, width - lowest - span);
    const double first = near && room > 0 ? std::clamp(*near - span / 2, lowest, highest) : width / 2 - span / 2;
    for (int i = 0; i < count; ++i)
        result.append(first + step * i);
    return result;
}

QList<double> centresWithout(const QList<double>& centres, int taken)
{
    if (taken < 0 || taken >= centres.size())
        return centres;
    // Those after it each move one place over, into the places up to the
    // last but one; the last one taken, those before it move the other way.
    return taken < centres.size() - 1 ? centres.first(centres.size() - 1) : centres.last(centres.size() - 1);
}

Pull pull(QPoint pressed, QPoint now, double scale, int cards, bool along)
{
    const QPoint moved = now - pressed;
    if (!along && moved.manhattanLength() <= std::lround(kPullStart * scale))
        return Pull::None;
    if (cards < 2 || moved.y() > std::lround(kPullOut * scale))
        return Pull::Out;
    if (!along && moved.y() > 0 && moved.y() >= 2 * std::abs(moved.x()))
        return Pull::Out;
    return Pull::Along;
}

int slotAt(const QList<double>& centres, double x)
{
    int nearest = -1;
    for (int i = 0; i < int(centres.size()); ++i) {
        if (nearest < 0 || std::abs(centres[i] - x) < std::abs(centres[nearest] - x))
            nearest = i;
    }
    return nearest;
}

QSize thumbPixels(QSize picture, double dpr)
{
    if (picture.width() <= 0 || picture.height() <= 0 || dpr <= 0)
        return {};
    const int boxWidth = std::max(1, int(std::lround(kThumbWidth * dpr)));
    const int boxHeight = std::max(1, int(std::lround(kThumbHeight * dpr)));
    if (picture.width() <= boxWidth && picture.height() <= boxHeight)
        return picture;
    const double scale = std::min(double(boxWidth) / picture.width(), double(boxHeight) / picture.height());
    return {std::clamp(int(std::lround(picture.width() * scale)), 1, boxWidth),
        std::clamp(int(std::lround(picture.height() * scale)), 1, boxHeight)};
}

QSizeF cardSize(QSize picture, double dpr, Style style)
{
    const QSize pixels = thumbPixels(picture, dpr);
    if (pixels.isEmpty())
        return {};
    const double frame = 2 * std::round(fit(style).inset * dpr) / dpr;
    return {std::max(pixels.width() / dpr, double(kThumbFloorWidth)) + frame,
        std::max(pixels.height() / dpr, double(kThumbFloorHeight)) + frame};
}

QRectF cardRect(double centre, double width, QSizeF card, Style style)
{
    return {centre - card.width() / 2, ropeY(centre, width) + fit(style).below, card.width(), card.height()};
}

QRect zoomRect(QSize picture, const QRect& card, const QRect& monitor, double scale)
{
    if (picture.isEmpty() || card.isEmpty() || monitor.isEmpty())
        return {};
    const int margin = static_cast<int>(std::lround(kZoomMargin * scale));
    const int top = card.bottom() + 1 + static_cast<int>(std::lround(kZoomBelowCard * scale));
    const QRect room(monitor.left() + margin, top, monitor.width() - 2 * margin, monitor.bottom() + 1 - margin - top);
    if (room.width() <= 0 || room.height() <= 0)
        return {};
    QSize size = picture;
    if (size.width() > room.width() || size.height() > room.height())
        size.scale(room.size(), Qt::KeepAspectRatio);
    const QSize shown = thumbPixels(picture, scale);
    if (size.isEmpty() || size.width() < shown.width() * kZoomWorth || size.height() < shown.height() * kZoomWorth)
        return {};
    const int x = std::clamp(card.left() + (card.width() - size.width()) / 2, room.left(), room.right() + 1 - size.width());
    return {QPoint(x, top), size};
}

QImage thumbnail(const QImage& picture)
{
    if (picture.isNull())
        return {};
    const QSize size = thumbPixels(picture.size(), kThumbFile);
    if (size == picture.size())
        return picture;
    return picture.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

// ---- EdgeWatch, AwayWatch -----------------------------------------------------------

bool EdgeWatch::feed(const Sample& sample)
{
    if (sample.band.isNull() || !sample.band.contains(sample.pos)) {
        reset();
        return false;
    }
    if (sample.button) {
        m_clicked = true;
        m_since = -1;
        return false;
    }
    if (m_clicked)
        return false;
    if (!sample.key) {
        m_since = -1;
        return false;
    }
    if (m_since < 0 || (sample.pos - m_anchor).manhattanLength() > sample.still) {
        m_since = sample.ms;
        m_anchor = sample.pos;
        return false;
    }
    if (sample.ms - m_since < sample.rest)
        return false;
    m_since = -1;
    return true;
}

void EdgeWatch::reset()
{
    m_since = -1;
    m_clicked = false;
}

QRect restBand(const QRect& monitor, double scale, bool open)
{
    const int width = monitor.width() / 3;
    const int aside = (monitor.width() - width) / 2;
    return edgeBand(monitor, scale, open).adjusted(aside, 0, aside + width - monitor.width(), 0);
}

QRect edgeBand(const QRect& monitor, double scale, bool open)
{
    if (monitor.isEmpty())
        return {};
    const int depth = open ? std::max(2, int(std::lround(6 * scale))) : std::max(1, int(std::lround(2 * scale)));
    return {monitor.x(), monitor.y(), monitor.width(), depth};
}

QRect hangerRect(QPoint from, const QRect& monitor, double scale)
{
    const int size = int(std::lround(kHangerSize * scale));
    const int margin = int(std::lround(kHangerMargin * scale));
    const int left = monitor.left() + margin;
    const int right = std::max(left, monitor.right() + 1 - margin - size);
    return {std::clamp(from.x() - size / 2, left, right), monitor.top() + int(std::lround(kHangerTop * scale)), size, size};
}

void HangerWatch::show(QPoint from, const QRect& hanger, const QRect& monitor, double scale, qint64 ms)
{
    const int round = int(std::lround(4 * scale));
    const int margin = int(std::lround(kHangerMargin * scale));
    m_target = hanger.adjusted(-round, -round, round, round);
    // In a corner the pointer comes straight down along the monitor's side, past the hanger.
    if (hanger.left() - monitor.left() <= margin)
        m_target.setLeft(monitor.left());
    if (monitor.right() - hanger.right() <= margin)
        m_target.setRight(monitor.right());
    const int reach = int(std::lround(kReach * scale));
    m_way = m_target.united(QRect(QPoint(from.x() - reach, monitor.top()), QPoint(from.x() + reach, hanger.bottom())));
    m_shownAt = ms;
    m_onSince = -1;
    m_awaySince = -1;
}

HangerWatch::Now HangerWatch::feed(QPoint pos, bool button, qint64 ms)
{
    if (!showing())
        return Now::Gone;
    const auto over = [this](Now what) {
        reset();
        return what;
    };
    if (button) // something there was clicked, or is being dragged
        return over(Now::Gone);
    if (m_target.contains(pos)) {
        m_awaySince = -1;
        if (m_onSince < 0)
            m_onSince = ms;
        return ms - m_onSince >= kOnMs ? over(Now::Down) : Now::Stay;
    }
    m_onSince = -1;
    if (ms - m_shownAt >= kShownMs)
        return over(Now::Gone);
    if (m_way.contains(pos)) {
        m_awaySince = -1;
        return Now::Stay;
    }
    if (m_awaySince < 0)
        m_awaySince = ms;
    return ms - m_awaySince >= kAwayMs ? over(Now::Gone) : Now::Stay;
}

bool AwayWatch::feed(bool inside, bool busy, qint64 ms)
{
    if (inside || busy || ms < m_holdUntil) {
        m_since = -1;
        return false;
    }
    if (m_since < 0) {
        m_since = ms;
        return false;
    }
    if (ms - m_since < kAwayMs)
        return false;
    reset();
    return true;
}

void AwayWatch::reset()
{
    m_since = -1;
    m_holdUntil = 0;
}

QRect reachZone(const std::vector<QRect>& cards, const QRect& monitor, double scale)
{
    QRect zone;
    for (const QRect& card : cards)
        zone = zone.united(card);
    if (zone.isNull())
        zone = QRect(monitor.x() + monitor.width() / 3, monitor.y(), monitor.width() / 3, int(std::lround(96 * scale)));
    const int reach = int(std::lround(kReach * scale));
    zone.adjust(-reach, 0, reach, reach);
    zone.setTop(monitor.top());
    return zone;
}

QRect approachZone(QPoint from, const QRect& zone, double scale)
{
    if (zone.isNull())
        return {};
    const int reach = int(std::lround(kReach * scale));
    QRect way = zone;
    way.setLeft(std::min(zone.left(), from.x() - reach));
    way.setRight(std::max(zone.right(), from.x() + reach));
    return way;
}

bool TakenWatch::at(QPoint pointer, const QRect& zone)
{
    if (zone.contains(pointer)) {
        m_was = {}; // at the cards that are left: as ever from here
        return true;
    }
    if (m_was.contains(pointer))
        return true;
    m_was = {};
    return false;
}

// ---- Store ------------------------------------------------------------------------

Store::Store(QString folder)
    : m_folder(QDir::cleanPath(std::move(folder)))
{
}

bool Store::load()
{
    m_items.clear();
    m_next = 1;
    const QDir dir(m_folder);
    const QString indexPath = dir.filePath(QLatin1StringView(kIndex));
    m_held = fileHeld(QDir::toNativeSeparators(indexPath).toStdWString(), std::chrono::seconds(1));
    if (m_held)
        return false;
    QFile file(indexPath);
    if (!file.open(QIODevice::ReadOnly))
        return true;
    const QByteArray bytes = file.readAll();
    file.close();
    if (bytes.trimmed().isEmpty())
        return true;
    QJsonParseError parseError {};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        const QString backup = dir.filePath(u"index.corrupt-%1.json"_s.arg(QDateTime::currentMSecsSinceEpoch()));
        QFile::copy(indexPath, backup);
        qWarning().noquote() << u"Clothesline: corrupt %1 (%2), backed up to %3"_s
                                    .arg(indexPath, parseError.errorString(), backup);
        return true;
    }
    const QJsonObject root = doc.object();
    bool changed = false;
    for (const QJsonValue& value : root.value(u"items"_s).toArray()) {
        const QJsonObject o = value.toObject();
        const QString name = o.value(u"file"_s).toString();
        const QString thumb = o.value(u"thumb"_s).toString();
        const QString project = o.value(u"project"_s).toString();
        const auto id = quint64(o.value(u"id"_s).toInteger());
        if (id == 0 || !bareName(name) || !bareName(thumb) || (!project.isEmpty() && !bareName(project))) {
            changed = true;
            continue;
        }
        Item item;
        item.id = id;
        item.file = dir.filePath(name);
        item.thumb = dir.filePath(thumb);
        item.project = project.isEmpty() ? QString() : dir.filePath(project);
        item.size = QSize(o.value(u"w"_s).toInt(), o.value(u"h"_s).toInt());
        item.createdMs = o.value(u"created"_s).toInteger();
        item.kept = o.value(u"kept"_s).toBool();
        const bool known = std::ranges::any_of(m_items, [&](const Item& other) { return other.id == id; });
        if (known || !QFileInfo(item.file).isFile() || !QFileInfo(item.thumb).isFile() || item.size.isEmpty()) {
            if (!known)
                removeFiles(item); // half of it is of no use
            changed = true;
            continue;
        }
        if (!item.project.isEmpty() && !QFileInfo(item.project).isFile()) {
            item.project.clear();
            changed = true;
        }
        m_next = std::max(m_next, id + 1);
        m_items.append(std::move(item));
    }
    m_next = std::max(m_next, quint64(root.value(u"next"_s).toInteger()));
    // Before the cards could be moved (version 1) the list was by age, and
    // the kept ones hung first: the same row, now as the list has it.
    if (root.value(u"version"_s).toInt() < kIndexVersion) {
        std::ranges::stable_sort(m_items, {}, &Item::createdMs);
        std::ranges::stable_partition(m_items, &Item::kept);
        changed = true;
    }
    if (changed)
        save();
    return true;
}

const Item* Store::find(quint64 id) const
{
    const auto it = std::ranges::find(m_items, id, &Item::id);
    return it == m_items.end() ? nullptr : &*it;
}

Item Store::reserve(QSize size, bool project, qint64 nowMs)
{
    const QDir dir(m_folder);
    Item item;
    item.id = m_next++;
    item.size = size;
    item.createdMs = nowMs;
    // Two in one second: the first one's file may not be written yet.
    const QString name = screenshotFileName(QDateTime::fromMSecsSinceEpoch(nowMs), [&](const QString& candidate) {
        const QString path = dir.filePath(candidate);
        return QFileInfo::exists(path) || m_reserved.contains(path, Qt::CaseInsensitive);
    });
    item.file = dir.filePath(name);
    item.thumb = dir.filePath(u"thumb-%1.png"_s.arg(item.id));
    if (project)
        item.project = dir.filePath(u"project-%1.wsedit"_s.arg(item.id));
    m_reserved.append(item.file);
    return item;
}

QList<Item> Store::add(const Item& item)
{
    m_reserved.removeAll(item.file);
    if (item.id == 0 || find(item.id))
        return {};
    m_items.append(item);
    QList<Item> gone = prune();
    save();
    return gone;
}

void Store::discard(const Item& item)
{
    m_reserved.removeAll(item.file);
    if (!find(item.id))
        removeFiles(item);
}

std::optional<Replacement> Store::prepareReplace(quint64 id, QSize size, bool project)
{
    const Item* existing = find(id);
    if (!existing || size.isEmpty())
        return std::nullopt;
    const QDir dir(m_folder);
    const auto freshPath = [&](const QString& prefix, const QString& ext) {
        QString path;
        do {
            path = dir.filePath(u"%1-%2-%3.%4"_s.arg(prefix).arg(id).arg(m_next++).arg(ext));
        } while (QFileInfo::exists(path) || m_reserved.contains(path, Qt::CaseInsensitive)
            || path.compare(existing->thumb, Qt::CaseInsensitive) == 0
            || path.compare(existing->project, Qt::CaseInsensitive) == 0);
        m_reserved.append(path);
        return path;
    };
    Replacement replacement;
    replacement.id = id;
    replacement.file = existing->file;
    replacement.thumb = freshPath(u"thumb"_s, u"png"_s);
    if (project)
        replacement.project = freshPath(u"project"_s, u"wsedit"_s);
    replacement.size = size;
    return replacement;
}

bool Store::applyReplace(const Replacement& replacement)
{
    m_reserved.removeAll(replacement.thumb);
    if (!replacement.project.isEmpty())
        m_reserved.removeAll(replacement.project);
    const auto it = std::ranges::find(m_items, replacement.id, &Item::id);
    if (it == m_items.end() || replacement.size.isEmpty())
        return false;
    const QString oldThumb = it->thumb;
    const QString oldProject = it->project;
    it->size = replacement.size;
    it->thumb = replacement.thumb;
    it->project = replacement.project;
    save();
    if (!oldThumb.isEmpty() && oldThumb.compare(it->thumb, Qt::CaseInsensitive) != 0)
        removeOwn(oldThumb);
    if (!oldProject.isEmpty() && oldProject.compare(it->project, Qt::CaseInsensitive) != 0)
        removeOwn(oldProject);
    return true;
}

void Store::discardReplace(const Replacement& replacement)
{
    m_reserved.removeAll(replacement.thumb);
    if (!replacement.project.isEmpty())
        m_reserved.removeAll(replacement.project);
    const auto inUse = [&](const QString& path) {
        if (path.isEmpty())
            return true;
        return std::ranges::any_of(m_items, [&](const Item& item) {
            return item.thumb.compare(path, Qt::CaseInsensitive) == 0
                || item.project.compare(path, Qt::CaseInsensitive) == 0;
        });
    };
    if (!inUse(replacement.thumb))
        removeOwn(replacement.thumb);
    if (!inUse(replacement.project))
        removeOwn(replacement.project);
}

bool Store::remove(quint64 id)
{
    const auto it = std::ranges::find(m_items, id, &Item::id);
    if (it == m_items.end())
        return false;
    removeFiles(*it);
    m_items.erase(it);
    save();
    return true;
}

bool Store::setKept(quint64 id, bool kept)
{
    const auto it = std::ranges::find(m_items, id, &Item::id);
    if (it == m_items.end())
        return false;
    if (it->kept == kept)
        return true;
    if (kept && std::ranges::count(m_items, true, &Item::kept) >= kMaxKept)
        return false;
    // Let go of, it stays until a new picture needs its place: not gone at the click.
    it->kept = kept;
    if (kept) { // after the others that are kept, at the left
        Item item = std::move(*it);
        m_items.erase(it);
        const auto afterKept = std::find_if(m_items.rbegin(), m_items.rend(), [](const Item& other) { return other.kept; }).base();
        m_items.insert(afterKept, std::move(item));
    }
    save();
    return true;
}

bool Store::move(quint64 id, int index)
{
    const auto it = std::ranges::find(m_items, id, &Item::id);
    const qsizetype to = std::clamp<qsizetype>(index, 0, m_items.size() - 1);
    if (it == m_items.end() || it - m_items.begin() == to)
        return false;
    m_items.move(it - m_items.begin(), to);
    save();
    return true;
}

QList<Item> Store::setLimit(int limit)
{
    m_limit = std::clamp(limit, 1, 50);
    QList<Item> gone = prune();
    if (!gone.isEmpty())
        save();
    return gone;
}

void Store::clear(bool keptToo)
{
    const qsizetype before = m_items.size();
    for (auto it = m_items.begin(); it != m_items.end();) {
        if (it->kept && !keptToo) {
            ++it;
            continue;
        }
        removeFiles(*it);
        it = m_items.erase(it);
    }
    if (m_items.size() != before)
        save();
}

// The oldest that are not kept go while more than the limit hang, wherever they hang.
QList<Item> Store::prune()
{
    QList<Item> gone;
    for (qsizetype loose = std::ranges::count(m_items, false, &Item::kept); loose > m_limit; --loose) {
        auto oldest = m_items.end();
        for (auto it = m_items.begin(); it != m_items.end(); ++it) {
            if (!it->kept && (oldest == m_items.end() || it->createdMs < oldest->createdMs))
                oldest = it;
        }
        removeFiles(*oldest);
        gone.append(*oldest);
        m_items.erase(oldest);
    }
    return gone;
}

void Store::removeFiles(const Item& item) const
{
    removeOwn(item.file);
    removeOwn(item.thumb);
    if (!item.project.isEmpty())
        removeOwn(item.project);
}

// Only a plain file directly in the line's folder: never a folder, never a
// link, never anything a damaged index points at elsewhere.
bool Store::removeOwn(const QString& path) const
{
    const QFileInfo info(path);
    if (path.isEmpty() || !info.isAbsolute() || !bareName(info.fileName()))
        return false;
    if (QDir::cleanPath(info.absolutePath()).compare(m_folder, Qt::CaseInsensitive) != 0)
        return false;
    if (!info.exists() || !info.isFile() || info.isSymLink() || info.isJunction())
        return false;
    return QFile::remove(path);
}

void Store::save() const
{
    if (m_held)
        return;
    QDir().mkpath(m_folder);
    QJsonArray items;
    for (const Item& item : m_items) {
        QJsonObject o {{u"id"_s, qint64(item.id)},
            {u"file"_s, QFileInfo(item.file).fileName()},
            {u"thumb"_s, QFileInfo(item.thumb).fileName()},
            {u"w"_s, item.size.width()},
            {u"h"_s, item.size.height()},
            {u"created"_s, item.createdMs},
            {u"kept"_s, item.kept}};
        if (!item.project.isEmpty())
            o.insert(u"project"_s, QFileInfo(item.project).fileName());
        items.append(o);
    }
    QSaveFile file(QDir(m_folder).filePath(QLatin1StringView(kIndex)));
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(QJsonObject {{u"version"_s, kIndexVersion}, {u"next"_s, qint64(m_next)}, {u"items"_s, items}}).toJson(QJsonDocument::Compact));
    file.commit();
}

} // namespace ws::capture::line
