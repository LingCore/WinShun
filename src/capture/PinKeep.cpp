#include "PinKeep.h"

#include "../core/HeldFile.h"
#include "PinHistory.h"
#include "PinTools.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::capture::pinkeep {

namespace {

constexpr auto kIndex = "index.json";
constexpr int kIndexVersion = 1;
constexpr qint64 kMostText = qint64 {4} << 20; // bytes of a text file read back

// A name of ours: "pin-<pin>-<file>" and what it holds. Nothing else in the
// folder is the store's to delete.
bool ownName(const QString& name)
{
    static const QRegularExpression pattern(u"^pin-\\d{1,20}-\\d{1,20}(-t)?\\.(png|wsedit|txt)$"_s);
    return pattern.matchView(name).hasMatch();
}

QString formName(PinForm form)
{
    switch (form) {
    case PinForm::Tile: return u"tile"_s;
    case PinForm::Edge: return u"edge"_s;
    case PinForm::Full: break;
    }
    return u"full"_s;
}

PinForm formFromName(const QString& name)
{
    if (name == u"tile")
        return PinForm::Tile;
    if (name == u"edge")
        return PinForm::Edge;
    return PinForm::Full;
}

QJsonObject toJson(const Item& item)
{
    const State& s = item.state;
    const auto name = [](const QString& path) { return QFileInfo(path).fileName(); };
    QJsonObject o {{u"id"_s, qint64(item.id)},
        {u"picture"_s, name(item.files.picture)},
        {u"w"_s, item.size.width()},
        {u"h"_s, item.size.height()},
        {u"created"_s, item.createdMs},
        {u"x"_s, s.origin.x()},
        {u"y"_s, s.origin.y()},
        {u"zoom"_s, s.zoom},
        {u"fitZoom"_s, s.fitZoom},
        {u"opacity"_s, s.opacity},
        {u"topmost"_s, s.topmost},
        {u"clickThrough"_s, s.clickThrough},
        {u"framed"_s, s.framed},
        {u"screenshot"_s, s.screenshot},
        {u"form"_s, formName(s.form)}};
    // Only what a pin has: most have none of these.
    if (!s.scroll.isNull()) {
        o.insert(u"scrollX"_s, s.scroll.x());
        o.insert(u"scrollY"_s, s.scroll.y());
    }
    if (s.form == PinForm::Edge) {
        o.insert(u"tabX"_s, s.tab.x());
        o.insert(u"tabY"_s, s.tab.y());
    }
    if (!s.group.isEmpty())
        o.insert(u"group"_s, s.group);
    if (!s.sourcePath.isEmpty())
        o.insert(u"source"_s, s.sourcePath);
    if (!item.files.translated.isEmpty()) {
        o.insert(u"translated"_s, name(item.files.translated));
        o.insert(u"translationShown"_s, s.translationShown);
    }
    if (!item.files.project.isEmpty())
        o.insert(u"project"_s, name(item.files.project));
    if (!item.files.text.isEmpty())
        o.insert(u"text"_s, name(item.files.text));
    if (!item.files.words.isEmpty())
        o.insert(u"words"_s, name(item.files.words));
    return o;
}

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QByteArray readBytes(const QString& path, qint64 most)
{
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > most)
        return {};
    return file.readAll();
}

} // namespace

Store::Store(QString folder)
    : m_folder(QDir::cleanPath(std::move(folder)))
{
}

bool Store::present(const QString& folder)
{
    return QFileInfo(QDir(folder).filePath(QLatin1StringView(kIndex))).isFile();
}

void Store::load()
{
    m_items.clear();
    m_nextId = 1;
    m_nextFile = 1;
    m_dirty = false;
    const QDir dir(m_folder);
    const QString indexPath = dir.filePath(QLatin1StringView(kIndex));
    m_held = fileHeld(QDir::toNativeSeparators(indexPath).toStdWString(), std::chrono::seconds(2));
    if (m_held) {
        qWarning().noquote() << u"PinKeep: another program holds %1, the pins are kept for the next start"_s.arg(indexPath);
        return;
    }
    QFile file(indexPath);
    QJsonObject root;
    if (file.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = file.readAll();
        file.close();
        if (!bytes.trimmed().isEmpty()) {
            QJsonParseError parseError {};
            const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
            if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
                const QString backup = dir.filePath(u"index.corrupt-%1.json"_s.arg(QDateTime::currentMSecsSinceEpoch()));
                QFile::copy(indexPath, backup);
                qWarning().noquote() << u"PinKeep: corrupt %1 (%2), backed up to %3 and skipping orphan cleanup"_s
                                            .arg(indexPath, parseError.errorString(), backup);
                return;
            }
            root = doc.object();
        }
    }
    QStringList named;
    for (const QJsonValue& value : root.value(u"items"_s).toArray()) {
        const QJsonObject o = value.toObject();
        const auto id = quint64(o.value(u"id"_s).toInteger());
        Item item;
        item.id = id;
        bool sound = id != 0 && !find(id);
        // A name the list gives is used only when it is one of ours: a
        // damaged list leads nowhere else.
        const auto path = [&](QLatin1StringView key, bool needed) {
            const QString name = o.value(key).toString();
            if (name.isEmpty()) {
                sound = sound && !needed;
                return QString();
            }
            if (!ownName(name)) {
                sound = false;
                return QString();
            }
            return dir.filePath(name);
        };
        item.files.picture = path("picture"_L1, true);
        item.files.translated = path("translated"_L1, false);
        item.files.project = path("project"_L1, false);
        item.files.text = path("text"_L1, false);
        item.files.words = path("words"_L1, false);
        item.size = QSize(o.value(u"w"_s).toInt(), o.value(u"h"_s).toInt());
        if (!sound || item.size.isEmpty() || !QFileInfo(item.files.picture).isFile()) {
            m_dirty = true;
            continue; // its other files are not named now: taken away below
        }
        // What went missing beside the picture: the pin comes back without it.
        for (QString* extra : {&item.files.translated, &item.files.project, &item.files.text, &item.files.words}) {
            if (!extra->isEmpty() && !QFileInfo(*extra).isFile()) {
                extra->clear();
                m_dirty = true;
            }
        }
        item.createdMs = o.value(u"created"_s).toInteger();
        State& s = item.state;
        s.origin = QPoint(o.value(u"x"_s).toInt(), o.value(u"y"_s).toInt());
        s.zoom = std::clamp(o.value(u"zoom"_s).toDouble(1.0), 0.01, 64.0);
        s.fitZoom = std::clamp(o.value(u"fitZoom"_s).toDouble(1.0), 0.01, 1.0);
        s.opacity = std::clamp(o.value(u"opacity"_s).toDouble(1.0), 0.1, 1.0);
        s.scroll = QPoint(std::max(0, o.value(u"scrollX"_s).toInt()), std::max(0, o.value(u"scrollY"_s).toInt()));
        s.topmost = o.value(u"topmost"_s).toBool(true);
        s.clickThrough = o.value(u"clickThrough"_s).toBool();
        s.framed = o.value(u"framed"_s).toBool(true);
        s.screenshot = o.value(u"screenshot"_s).toBool(true);
        s.translationShown = !item.files.translated.isEmpty() && o.value(u"translationShown"_s).toBool();
        s.form = formFromName(o.value(u"form"_s).toString());
        s.tab = QPoint(o.value(u"tabX"_s).toInt(), o.value(u"tabY"_s).toInt());
        s.group = o.value(u"group"_s).toString();
        s.sourcePath = o.value(u"source"_s).toString();
        for (const QString& kept : {item.files.picture, item.files.translated, item.files.project, item.files.text, item.files.words}) {
            if (!kept.isEmpty())
                named.append(QFileInfo(kept).fileName());
        }
        m_nextId = std::max(m_nextId, id + 1);
        m_items.append(std::move(item));
    }
    m_nextId = std::max(m_nextId, quint64(root.value(u"nextId"_s).toInteger()));
    m_nextFile = std::max(m_nextFile, quint64(root.value(u"nextFile"_s).toInteger()));
    // A content written whose list was not (the process ended between), or a
    // pin whose picture is gone: files of ours nothing names.
    for (const QString& name : dir.entryList(QDir::Files | QDir::NoSymLinks | QDir::Hidden)) {
        if (ownName(name) && !named.contains(name, Qt::CaseInsensitive))
            removeOwn(dir.filePath(name));
    }
    save();
}

const Item* Store::find(quint64 id) const
{
    const auto it = std::ranges::find(m_items, id, &Item::id);
    return it == m_items.end() ? nullptr : &*it;
}

quint64 Store::add(const State& state, QSize size, qint64 nowMs)
{
    Item item;
    item.id = m_nextId++;
    item.state = state;
    item.size = size;
    item.createdMs = nowMs;
    m_items.append(std::move(item));
    return m_items.back().id; // nothing for the disk yet: it has no picture there
}

bool Store::setState(quint64 id, const State& state)
{
    const auto it = std::ranges::find(m_items, id, &Item::id);
    if (it == m_items.end() || it->state == state)
        return false;
    it->state = state;
    m_dirty = m_dirty || !it->files.picture.isEmpty();
    return true;
}

Files Store::reserve(quint64 id, const Content& content)
{
    const QDir dir(m_folder);
    // Never over a file that is there: of a list that could not be read.
    QString stem;
    do
        stem = u"pin-%1-%2"_s.arg(id).arg(m_nextFile++);
    while (QFileInfo::exists(dir.filePath(stem + u".png"_s)));
    Files files;
    files.picture = dir.filePath(stem + u".png"_s);
    if (!content.translated.isNull())
        files.translated = dir.filePath(stem + u"-t.png"_s);
    if (!content.project.isEmpty())
        files.project = dir.filePath(stem + u".wsedit"_s);
    if (!content.text.isEmpty())
        files.text = dir.filePath(stem + u".txt"_s);
    if (!content.words.isEmpty())
        files.words = dir.filePath(stem + u"-t.txt"_s);
    return files;
}

void Store::written(quint64 id, const Files& files, QSize size)
{
    const auto it = std::ranges::find(m_items, id, &Item::id);
    if (it == m_items.end()) { // closed while its picture was being written
        removeFiles(files);
        return;
    }
    if (it->files == files)
        return;
    const Files before = std::exchange(it->files, files);
    it->size = size;
    m_dirty = true;
    save(); // the list names the new files before the old ones go
    removeFiles(before);
}

void Store::discard(const Files& files)
{
    const bool used = std::ranges::any_of(m_items, [&](const Item& item) { return item.files == files; });
    if (!used)
        removeFiles(files);
}

bool Store::remove(quint64 id)
{
    const auto it = std::ranges::find(m_items, id, &Item::id);
    if (it == m_items.end())
        return false;
    const Files files = it->files;
    m_dirty = m_dirty || !files.picture.isEmpty();
    m_items.erase(it);
    save();
    removeFiles(files);
    return true;
}

void Store::clear()
{
    QList<Item> gone = std::exchange(m_items, {});
    m_dirty = m_dirty || std::ranges::any_of(gone, [](const Item& item) { return !item.files.picture.isEmpty(); });
    save();
    for (const Item& item : std::as_const(gone))
        removeFiles(item.files);
}

void Store::removeFiles(const Files& files) const
{
    for (const QString& path : {files.picture, files.translated, files.project, files.text, files.words})
        removeOwn(path);
}

// Only a plain file of our naming directly in the folder: never a folder,
// never a link, never anything a damaged list points at elsewhere.
bool Store::removeOwn(const QString& path) const
{
    const QFileInfo info(path);
    if (path.isEmpty() || !info.isAbsolute() || !ownName(info.fileName()))
        return false;
    if (QDir::cleanPath(info.absolutePath()).compare(m_folder, Qt::CaseInsensitive) != 0)
        return false;
    if (!info.exists() || !info.isFile() || info.isSymLink() || info.isJunction())
        return false;
    return QFile::remove(path);
}

void Store::save()
{
    if (!m_dirty || m_held)
        return;
    QJsonArray items;
    for (const Item& item : std::as_const(m_items)) {
        if (!item.files.picture.isEmpty())
            items.append(toJson(item));
    }
    if (!QDir().mkpath(m_folder))
        return;
    QSaveFile file(QDir(m_folder).filePath(QLatin1StringView(kIndex)));
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(QJsonObject {{u"version"_s, kIndexVersion},
                                 {u"nextId"_s, qint64(m_nextId)},
                                 {u"nextFile"_s, qint64(m_nextFile)},
                                 {u"items"_s, items}})
                   .toJson(QJsonDocument::Compact));
    if (file.commit())
        m_dirty = false;
}

bool write(const Files& files, const Content& content)
{
    if (files.picture.isEmpty() || !QDir().mkpath(QFileInfo(files.picture).absolutePath()))
        return false;
    const QByteArray png = content.png.isEmpty() ? PinHistory::encodePng(content.picture) : content.png;
    bool ok = !png.isEmpty() && writeBytes(files.picture, png);
    // Without one of the rest the pin still comes back, as a picture alone.
    if (ok && !files.translated.isEmpty()) {
        const QByteArray other = PinHistory::encodePng(content.translated);
        if (other.isEmpty() || !writeBytes(files.translated, other))
            QFile::remove(files.translated);
    }
    if (ok && !files.project.isEmpty() && !writeBytes(files.project, content.project))
        QFile::remove(files.project);
    if (ok && !files.text.isEmpty() && !writeBytes(files.text, content.text.toUtf8()))
        QFile::remove(files.text);
    if (ok && !files.words.isEmpty() && !writeBytes(files.words, content.words.toUtf8()))
        QFile::remove(files.words);
    if (!ok)
        QFile::remove(files.picture);
    return ok;
}

Content read(const Files& files)
{
    Content content;
    // The pin's own format, as PinWindow keeps it: opaque, or see-through as it was written.
    const auto picture = [](const QString& path) {
        if (path.isEmpty())
            return QImage();
        return pinPixels(PinHistory::decodePng(readBytes(path, qint64 {1} << 31)));
    };
    content.picture = picture(files.picture);
    if (content.picture.isNull())
        return content;
    content.translated = picture(files.translated);
    if (content.translated.size() != content.picture.size())
        content.translated = {};
    content.project = readBytes(files.project, qint64 {256} << 20);
    content.text = QString::fromUtf8(readBytes(files.text, kMostText));
    if (!content.translated.isNull())
        content.words = QString::fromUtf8(readBytes(files.words, kMostText));
    return content;
}

QPoint reachable(const QRect& picture, const std::vector<QRect>& monitors)
{
    if (monitors.empty() || picture.isEmpty())
        return picture.topLeft();
    const int needW = std::min(kHold, picture.width());
    const int needH = std::min(kHold, picture.height());
    for (const QRect& monitor : monitors) {
        const QRect shown = monitor.intersected(picture);
        if (shown.width() >= needW && shown.height() >= needH)
            return picture.topLeft();
    }
    // The monitor nearest its middle; its top left stays on it, and as much
    // of the rest as fits.
    const QPoint middle = picture.center();
    const auto distance = [&](const QRect& monitor) {
        const qint64 dx = std::max({monitor.left() - middle.x(), 0, middle.x() - monitor.right()});
        const qint64 dy = std::max({monitor.top() - middle.y(), 0, middle.y() - monitor.bottom()});
        return dx * dx + dy * dy;
    };
    const QRect& nearest = *std::ranges::min_element(monitors, {}, distance);
    const int x = std::clamp(picture.left(), nearest.left(), std::max(nearest.left(), nearest.right() + 1 - picture.width()));
    const int y = std::clamp(picture.top(), nearest.top(), std::max(nearest.top(), nearest.bottom() + 1 - picture.height()));
    return QPoint(x, y);
}

} // namespace ws::capture::pinkeep
