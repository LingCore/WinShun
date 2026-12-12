#include "QuickGridStore.h"

#include "PathText.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QSaveFile>
#include <QSet>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

QString sanitizeDisplayMode(const QString& value)
{
    if (value == u"empty"_s)
        return u"empty"_s;
    return u"always"_s;
}

QString sanitizeSortMode(const QString& value)
{
    if (value == u"count"_s || value == u"recent"_s)
        return value;
    return u"frecency"_s;
}

QString sanitizeOpenMode(const QString& value)
{
    if (value == u"follow"_s)
        return u"follow"_s;
    return u"single"_s;
}

QString sanitizeDensity(const QString& value)
{
    if (value == u"compact"_s || value == u"spacious"_s)
        return value;
    return u"normal"_s;
}

int sanitizeDimension(int value)
{
    return std::clamp(value, QuickGridStore::kMinDimension, QuickGridStore::kMaxDimension);
}

int sanitizeMinimumCount(int count)
{
    if (count <= 1)
        return 1;
    if (count == 2)
        return 2;
    if (count <= 4)
        return 3;
    if (count <= 7)
        return 5;
    return 10;
}

QStringList sanitizeExtensions(const QStringList& raw)
{
    QStringList result;
    QSet<QString> seen;
    for (const QString& item : raw) {
        const QString normalized = QuickGridStore::normalizeExtension(item);
        if (!normalized.isEmpty() && !seen.contains(normalized)) {
            seen.insert(normalized);
            result.append(normalized);
        }
    }
    return result;
}

} // namespace

QuickGridStore::QuickGridStore(QString filePath, QObject* parent)
    : QObject(parent)
    , m_filePath(std::move(filePath))
    , m_displayMode(u"always"_s)
    , m_sortMode(u"frecency"_s)
    , m_openMode(u"single"_s)
    , m_density(u"normal"_s)
    , m_extensions(defaultExtensions())
{
}

QString QuickGridStore::normalizeExtension(const QString& raw)
{
    QString s = raw.trimmed().toLower();
    while (s.startsWith(u'.'))
        s.remove(0, 1);
    if (s.isEmpty() || s.size() > 24)
        return {};
    for (const QChar ch : s) {
        if (ch.isSpace() || ch == u'/' || ch == u'\\' || ch == u':' || ch == u'*' || ch == u'?'
            || ch == u'"' || ch == u'<' || ch == u'>' || ch == u'|' || ch == u'.') {
            return {};
        }
    }
    return s;
}

QStringList QuickGridStore::defaultExtensions()
{
    return {
        u"pdf"_s, u"doc"_s, u"docx"_s, u"xls"_s, u"xlsx"_s,
        u"ppt"_s, u"pptx"_s, u"txt"_s, u"md"_s,
    };
}

void QuickGridStore::load()
{
    m_readOnlyFallback = false;
    m_configError.clear();
    if (m_filePath.isEmpty())
        return;

    QFile file(m_filePath);
    if (!file.exists())
        return;
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning().noquote() << u"QuickGrid: failed to open %1: %2"_s.arg(m_filePath, file.errorString());
        m_readOnlyFallback = true;
        m_configError = tr("无法读取配置文件，已进入只读保护模式以防覆盖原数据。");
        return;
    }

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        qWarning().noquote() << u"QuickGrid: invalid JSON in %1 (%2); keeping file untouched"_s
                                    .arg(m_filePath, err.errorString());
        m_readOnlyFallback = true;
        m_configError = tr("配置文件 JSON 损坏，已保持只读保护避免覆盖原文件。");
        return;
    }

    const QJsonObject root = doc.object();
    const int version = root.value(u"version"_s).toInt(0);
    if (version <= 0 || version > kSchemaVersion) {
        qWarning().noquote() << u"QuickGrid: unsupported schema version %1 in %2; keeping file untouched"_s
                                    .arg(version)
                                    .arg(m_filePath);
        m_readOnlyFallback = true;
        m_configError = tr("配置文件来自更新版本（v%1），已保持只读保护避免覆盖原文件。").arg(version);
        return;
    }

    m_enabled = root.value(u"enabled"_s).toBool(true);
    const int legacyGridSize = root.contains(u"gridSize"_s)
        ? sanitizeDimension(root.value(u"gridSize"_s).toInt(kDefaultColumns))
        : kDefaultColumns;
    m_columns = sanitizeDimension(root.value(u"columns"_s).toInt(legacyGridSize));
    m_rows = sanitizeDimension(root.value(u"rows"_s).toInt(legacyGridSize));
    m_displayMode = sanitizeDisplayMode(root.value(u"displayMode"_s).toString(u"always"_s));
    m_sortMode = sanitizeSortMode(root.value(u"sortMode"_s).toString(u"frecency"_s));
    m_minimumCount = sanitizeMinimumCount(root.value(u"minimumCount"_s).toInt(2));
    m_openMode = sanitizeOpenMode(root.value(u"openMode"_s).toString(u"single"_s));

    const QJsonObject cats = root.value(u"categories"_s).toObject();
    m_includeDesktopApps = cats.value(u"desktopApps"_s).toBool(true);
    m_includePackagedApps = cats.value(u"packagedApps"_s).toBool(true);
    m_includeShortcuts = cats.value(u"shortcuts"_s).toBool(true);
    m_includeFolders = cats.value(u"folders"_s).toBool(true);
    m_includeDocuments = cats.value(u"documents"_s).toBool(false);
    m_includeOtherFiles = cats.value(u"otherFiles"_s).toBool(false);

    if (root.contains(u"extensions"_s) && root.value(u"extensions"_s).isArray()) {
        QStringList exts;
        for (const QJsonValue& v : root.value(u"extensions"_s).toArray())
            exts.append(v.toString());
        m_extensions = sanitizeExtensions(exts);
    }

    const QJsonObject appearance = root.value(u"appearance"_s).toObject();
    m_density = sanitizeDensity(appearance.value(u"density"_s).toString(u"normal"_s));
    m_showNames = appearance.value(u"showNames"_s).toBool(false);

    m_pins.clear();
    QSet<int> usedSlots;
    QSet<QString> seenPinKeys;
    for (const QJsonValue& v : root.value(u"pins"_s).toArray()) {
        const QJsonObject obj = v.toObject();
        const int slot = obj.value(u"slot"_s).toInt(-1);
        const QString path = obj.value(u"path"_s).toString().trimmed();
        if (slot < 0 || slot >= kMaxSlotCount || path.isEmpty() || usedSlots.contains(slot))
            continue;
        const QString key = pathtext::pathKey(path);
        if (key.isEmpty() || seenPinKeys.contains(key))
            continue;
        usedSlots.insert(slot);
        seenPinKeys.insert(key);
        m_pins.push_back(QuickGridPin {
            slot,
            path,
            obj.value(u"name"_s).toString(),
            obj.value(u"kind"_s).toString(),
        });
    }
    std::sort(m_pins.begin(), m_pins.end(), [](const QuickGridPin& a, const QuickGridPin& b) {
        return a.slot < b.slot;
    });

    m_blocked.clear();
    QSet<QString> seenBlockedKeys;
    for (const QJsonValue& v : root.value(u"blocked"_s).toArray()) {
        const QJsonObject obj = v.toObject();
        const QString path = obj.value(u"path"_s).toString().trimmed();
        if (path.isEmpty())
            continue;
        const QString key = pathtext::pathKey(path);
        if (key.isEmpty() || seenBlockedKeys.contains(key))
            continue;
        seenBlockedKeys.insert(key);
        m_blocked.push_back(QuickGridBlocked {
            path,
            obj.value(u"name"_s).toString(),
            obj.value(u"kind"_s).toString(),
        });
    }
}

bool QuickGridStore::save() const
{
    if (m_filePath.isEmpty() || m_readOnlyFallback)
        return false;

    const QFileInfo fi(m_filePath);
    QDir().mkpath(fi.absolutePath());

    QJsonObject cats;
    cats.insert(u"desktopApps"_s, m_includeDesktopApps);
    cats.insert(u"packagedApps"_s, m_includePackagedApps);
    cats.insert(u"shortcuts"_s, m_includeShortcuts);
    cats.insert(u"folders"_s, m_includeFolders);
    cats.insert(u"documents"_s, m_includeDocuments);
    cats.insert(u"otherFiles"_s, m_includeOtherFiles);

    QJsonArray exts;
    for (const QString& e : m_extensions)
        exts.append(e);

    QJsonObject appearance;
    appearance.insert(u"density"_s, m_density);
    appearance.insert(u"showNames"_s, m_showNames);

    QJsonArray pinsArr;
    for (const QuickGridPin& p : m_pins) {
        QJsonObject o;
        o.insert(u"slot"_s, p.slot);
        o.insert(u"path"_s, p.path);
        o.insert(u"name"_s, p.name);
        o.insert(u"kind"_s, p.kind);
        pinsArr.append(o);
    }

    QJsonArray blockedArr;
    for (const QuickGridBlocked& b : m_blocked) {
        QJsonObject o;
        o.insert(u"path"_s, b.path);
        o.insert(u"name"_s, b.name);
        o.insert(u"kind"_s, b.kind);
        blockedArr.append(o);
    }

    QJsonObject root;
    root.insert(u"version"_s, kSchemaVersion);
    root.insert(u"enabled"_s, m_enabled);
    root.insert(u"columns"_s, m_columns);
    root.insert(u"rows"_s, m_rows);
    root.insert(u"displayMode"_s, m_displayMode);
    root.insert(u"sortMode"_s, m_sortMode);
    root.insert(u"minimumCount"_s, m_minimumCount);
    root.insert(u"openMode"_s, m_openMode);
    root.insert(u"categories"_s, cats);
    root.insert(u"extensions"_s, exts);
    root.insert(u"appearance"_s, appearance);
    root.insert(u"pins"_s, pinsArr);
    root.insert(u"blocked"_s, blockedArr);

    QSaveFile out(m_filePath);
    if (!out.open(QIODevice::WriteOnly)) {
        qWarning().noquote() << u"QuickGrid: failed to open %1 for writing: %2"_s.arg(m_filePath, out.errorString());
        return false;
    }
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (out.write(bytes) != bytes.size() || !out.commit()) {
        qWarning().noquote() << u"QuickGrid: failed to commit %1: %2"_s.arg(m_filePath, out.errorString());
        return false;
    }
    return true;
}

bool QuickGridStore::persistAndNotify()
{
    // Never silently overwrite a corrupt or newer-version config file on regular edits.
    if (m_readOnlyFallback)
        return false;
    const bool ok = m_filePath.isEmpty() ? true : save();
    emit changed();
    return ok;
}

void QuickGridStore::requestRefresh()
{
    emit refreshRequested();
}

bool QuickGridStore::recoverConfig()
{
    m_readOnlyFallback = false;
    m_configError.clear();
    m_pins.clear();
    m_blocked.clear();
    resetPreferences();
    return m_filePath.isEmpty() || !m_readOnlyFallback;
}

void QuickGridStore::setEnabled(bool on)
{
    if (m_readOnlyFallback || m_enabled == on)
        return;
    m_enabled = on;
    persistAndNotify();
}

void QuickGridStore::setColumns(int cols)
{
    const int s = sanitizeDimension(cols);
    if (m_readOnlyFallback || m_columns == s)
        return;
    m_columns = s;
    persistAndNotify();
}

void QuickGridStore::setRows(int rows)
{
    const int s = sanitizeDimension(rows);
    if (m_readOnlyFallback || m_rows == s)
        return;
    m_rows = s;
    persistAndNotify();
}

void QuickGridStore::setDisplayMode(const QString& mode)
{
    const QString s = sanitizeDisplayMode(mode);
    if (m_readOnlyFallback || m_displayMode == s)
        return;
    m_displayMode = s;
    persistAndNotify();
}

void QuickGridStore::setSortMode(const QString& mode)
{
    const QString s = sanitizeSortMode(mode);
    if (m_readOnlyFallback || m_sortMode == s)
        return;
    m_sortMode = s;
    persistAndNotify();
}

void QuickGridStore::setMinimumCount(int count)
{
    const int s = sanitizeMinimumCount(count);
    if (m_readOnlyFallback || m_minimumCount == s)
        return;
    m_minimumCount = s;
    persistAndNotify();
}

void QuickGridStore::setOpenMode(const QString& mode)
{
    const QString s = sanitizeOpenMode(mode);
    if (m_readOnlyFallback || m_openMode == s)
        return;
    m_openMode = s;
    persistAndNotify();
}

void QuickGridStore::setDensity(const QString& density)
{
    const QString s = sanitizeDensity(density);
    if (m_readOnlyFallback || m_density == s)
        return;
    m_density = s;
    persistAndNotify();
}

void QuickGridStore::setShowNames(bool on)
{
    if (m_readOnlyFallback || m_showNames == on)
        return;
    m_showNames = on;
    persistAndNotify();
}

void QuickGridStore::setIncludeDesktopApps(bool on)
{
    if (m_readOnlyFallback || m_includeDesktopApps == on)
        return;
    m_includeDesktopApps = on;
    persistAndNotify();
}

void QuickGridStore::setIncludePackagedApps(bool on)
{
    if (m_readOnlyFallback || m_includePackagedApps == on)
        return;
    m_includePackagedApps = on;
    persistAndNotify();
}

void QuickGridStore::setIncludeShortcuts(bool on)
{
    if (m_readOnlyFallback || m_includeShortcuts == on)
        return;
    m_includeShortcuts = on;
    persistAndNotify();
}

void QuickGridStore::setIncludeFolders(bool on)
{
    if (m_readOnlyFallback || m_includeFolders == on)
        return;
    m_includeFolders = on;
    persistAndNotify();
}

void QuickGridStore::setIncludeDocuments(bool on)
{
    if (m_readOnlyFallback || m_includeDocuments == on)
        return;
    m_includeDocuments = on;
    persistAndNotify();
}

void QuickGridStore::setIncludeOtherFiles(bool on)
{
    if (m_readOnlyFallback || m_includeOtherFiles == on)
        return;
    m_includeOtherFiles = on;
    persistAndNotify();
}

void QuickGridStore::setExtensions(const QStringList& exts)
{
    const QStringList clean = sanitizeExtensions(exts);
    if (m_readOnlyFallback || m_extensions == clean)
        return;
    m_extensions = clean;
    persistAndNotify();
}

QVariantList QuickGridStore::pinnedItems() const
{
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_pins.size()));
    const int activeSlots = slotCount();
    for (const QuickGridPin& p : m_pins) {
        out.append(QVariantMap {
            {u"slot"_s, p.slot},
            {u"path"_s, p.path},
            {u"key"_s, pathtext::pathKey(p.path)},
            {u"name"_s, p.name},
            {u"kind"_s, p.kind},
            {u"outOfRange"_s, p.slot >= activeSlots},
        });
    }
    return out;
}

QVariantList QuickGridStore::blockedItems() const
{
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_blocked.size()));
    for (const QuickGridBlocked& b : m_blocked) {
        out.append(QVariantMap {
            {u"path"_s, b.path},
            {u"key"_s, pathtext::pathKey(b.path)},
            {u"name"_s, b.name},
            {u"kind"_s, b.kind},
        });
    }
    return out;
}

void QuickGridStore::setLiveStatus(int shownCount, const QString& summary)
{
    if (m_shownCount == shownCount && m_statusSummary == summary)
        return;
    m_shownCount = shownCount;
    m_statusSummary = summary;
    emit statusChanged();
}

bool QuickGridStore::isPinnedKey(const QString& key) const
{
    return pinnedSlotForKey(key) >= 0;
}

int QuickGridStore::pinnedSlotForKey(const QString& key) const
{
    if (key.isEmpty())
        return -1;
    for (const QuickGridPin& p : m_pins) {
        if (pathtext::pathKey(p.path) == key)
            return p.slot;
    }
    return -1;
}

bool QuickGridStore::isBlockedKey(const QString& key) const
{
    if (key.isEmpty())
        return false;
    for (const QuickGridBlocked& b : m_blocked) {
        if (pathtext::pathKey(b.path) == key)
            return true;
    }
    return false;
}

bool QuickGridStore::pinItem(int slot, const QString& path, const QString& name, const QString& kind)
{
    if (m_readOnlyFallback)
        return false;
    const QString trimmed = path.trimmed();
    if (slot < 0 || slot >= slotCount() || trimmed.isEmpty())
        return false;
    const QString key = pathtext::pathKey(trimmed);
    if (key.isEmpty())
        return false;

    // Remove from blocked list if explicitly pinned
    std::erase_if(m_blocked, [&](const QuickGridBlocked& b) {
        return pathtext::pathKey(b.path) == key;
    });
    // Remove existing pin for this key or occupying this slot
    std::erase_if(m_pins, [&](const QuickGridPin& p) {
        return p.slot == slot || pathtext::pathKey(p.path) == key;
    });
    m_pins.push_back(QuickGridPin {slot, trimmed, name, kind});
    std::sort(m_pins.begin(), m_pins.end(), [](const QuickGridPin& a, const QuickGridPin& b) {
        return a.slot < b.slot;
    });
    return persistAndNotify();
}

bool QuickGridStore::unpinSlot(int slot)
{
    if (m_readOnlyFallback)
        return false;
    const auto removed = std::erase_if(m_pins, [slot](const QuickGridPin& p) { return p.slot == slot; });
    if (removed == 0)
        return false;
    return persistAndNotify();
}

bool QuickGridStore::unpinPath(const QString& path)
{
    if (m_readOnlyFallback)
        return false;
    const QString key = pathtext::pathKey(path);
    if (key.isEmpty())
        return false;
    const auto removed = std::erase_if(m_pins, [&](const QuickGridPin& p) {
        return pathtext::pathKey(p.path) == key;
    });
    if (removed == 0)
        return false;
    return persistAndNotify();
}

bool QuickGridStore::movePin(int fromSlot, int toSlot)
{
    if (m_readOnlyFallback)
        return false;
    if (fromSlot < 0 || fromSlot >= kMaxSlotCount || toSlot < 0 || toSlot >= slotCount() || fromSlot == toSlot)
        return false;

    auto fromIt = std::find_if(m_pins.begin(), m_pins.end(), [fromSlot](const QuickGridPin& p) {
        return p.slot == fromSlot;
    });
    if (fromIt == m_pins.end())
        return false;

    auto toIt = std::find_if(m_pins.begin(), m_pins.end(), [toSlot](const QuickGridPin& p) {
        return p.slot == toSlot;
    });
    if (toIt != m_pins.end()) {
        std::swap(fromIt->slot, toIt->slot);
    } else {
        fromIt->slot = toSlot;
    }
    std::sort(m_pins.begin(), m_pins.end(), [](const QuickGridPin& a, const QuickGridPin& b) {
        return a.slot < b.slot;
    });
    return persistAndNotify();
}

void QuickGridStore::clearPins()
{
    if (m_readOnlyFallback || m_pins.empty())
        return;
    m_pins.clear();
    persistAndNotify();
}

bool QuickGridStore::blockItem(const QString& path, const QString& name, const QString& kind)
{
    if (m_readOnlyFallback)
        return false;
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty())
        return false;
    const QString key = pathtext::pathKey(trimmed);
    if (key.isEmpty())
        return false;

    // Blacklist always overrides pin
    const auto unpinned = std::erase_if(m_pins, [&](const QuickGridPin& p) {
        return pathtext::pathKey(p.path) == key;
    });
    const bool alreadyBlocked = isBlockedKey(key);
    if (!alreadyBlocked) {
        m_blocked.push_back(QuickGridBlocked {trimmed, name, kind});
    }
    if (alreadyBlocked && unpinned == 0)
        return false;
    return persistAndNotify();
}

bool QuickGridStore::unblockPath(const QString& path)
{
    if (m_readOnlyFallback)
        return false;
    const QString key = pathtext::pathKey(path);
    if (key.isEmpty())
        return false;
    const auto removed = std::erase_if(m_blocked, [&](const QuickGridBlocked& b) {
        return pathtext::pathKey(b.path) == key;
    });
    if (removed == 0)
        return false;
    return persistAndNotify();
}

void QuickGridStore::clearBlocked()
{
    if (m_readOnlyFallback || m_blocked.empty())
        return;
    m_blocked.clear();
    persistAndNotify();
}

bool QuickGridStore::addExtension(const QString& ext)
{
    if (m_readOnlyFallback)
        return false;
    const QString norm = normalizeExtension(ext);
    if (norm.isEmpty() || m_extensions.contains(norm))
        return false;
    m_extensions.append(norm);
    return persistAndNotify();
}

bool QuickGridStore::removeExtension(const QString& ext)
{
    if (m_readOnlyFallback)
        return false;
    const QString norm = normalizeExtension(ext);
    if (norm.isEmpty())
        return false;
    if (m_extensions.removeAll(norm) == 0)
        return false;
    return persistAndNotify();
}

void QuickGridStore::resetPreferences()
{
    if (m_readOnlyFallback)
        return;
    m_enabled = true;
    m_columns = kDefaultColumns;
    m_rows = kDefaultRows;
    m_displayMode = u"always"_s;
    m_sortMode = u"frecency"_s;
    m_minimumCount = 2;
    m_openMode = u"single"_s;
    m_density = u"normal"_s;
    m_showNames = false;
    m_includeDesktopApps = true;
    m_includePackagedApps = true;
    m_includeShortcuts = true;
    m_includeFolders = true;
    m_includeDocuments = false;
    m_includeOtherFiles = false;
    m_extensions = defaultExtensions();
    persistAndNotify();
}

} // namespace ws
