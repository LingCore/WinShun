#pragma once

#include "PathText.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QString>

#include <algorithm>
#include <mutex>
#include <vector>

namespace ws {

// Per-program last-used folder memory for Open / Save file dialogs
// (dialog-folders.json in the data folder). Thread-safe so DialogJump's
// COM worker can query and update entries without blocking the GUI thread.
class DialogMemory {
public:
    static constexpr int kMaxEntries = 200;

    explicit DialogMemory(QString filePath = {})
        : m_filePath(std::move(filePath))
    {
    }

    static QString normalizeProgram(const QString& program)
    {
        QString name = program.trimmed();
        const qsizetype slash = std::max(name.lastIndexOf(u'\\'), name.lastIndexOf(u'/'));
        if (slash >= 0)
            name = name.mid(slash + 1);
        return name.toLower();
    }

    static QString normalizeFolder(const QString& folder)
    {
        QString path = QDir::toNativeSeparators(folder.trimmed());
        if (path.isEmpty())
            return {};
        const bool hasDrive = path.size() >= 2 && path[0].isLetter() && path[1] == u':';
        const bool isUnc = path.startsWith(u"\\\\");
        if (!hasDrive && !isUnc)
            return {};
        if (hasDrive && path.size() == 2)
            path += u'\\';
        while (path.size() > 3 && path.endsWith(u'\\'))
            path.chop(1);
        return path;
    }

    void load()
    {
        const std::lock_guard lock(m_mutex);
        m_entries.clear();
        if (m_filePath.isEmpty())
            return;
        QFile file(m_filePath);
        if (!file.open(QIODevice::ReadOnly))
            return;
        const QJsonObject root = QJsonDocument::fromJson(file.read(512 * 1024)).object();
        const QJsonObject apps = root.value(QStringLiteral("apps")).toObject();
        for (auto it = apps.begin(); it != apps.end(); ++it) {
            const QString key = normalizeProgram(it.key());
            if (key.isEmpty())
                continue;
            const QJsonObject item = it.value().toObject();
            const QString folder = normalizeFolder(item.value(QStringLiteral("folder")).toString());
            if (folder.isEmpty())
                continue;
            const qint64 updated = item.value(QStringLiteral("updated")).toInteger(0);
            m_entries.insert(key, Entry {folder, updated});
        }
        trimLocked();
    }

    bool remember(const QString& program, const QString& folder, qint64 nowMs = 0)
    {
        const QString key = normalizeProgram(program);
        const QString path = normalizeFolder(folder);
        if (key.isEmpty() || path.isEmpty())
            return false;
        const qint64 stamp = nowMs > 0 ? nowMs : QDateTime::currentMSecsSinceEpoch();
        const std::lock_guard lock(m_mutex);
        const auto existing = m_entries.constFind(key);
        if (existing != m_entries.cend() && pathtext::sameFolder(existing->folder, path)) {
            if (stamp > existing->updated)
                m_entries[key].updated = stamp;
            return false;
        }
        m_entries.insert(key, Entry {path, stamp});
        trimLocked();
        saveLocked();
        return true;
    }

    QString folderFor(const QString& program) const
    {
        const QString key = normalizeProgram(program);
        if (key.isEmpty())
            return {};
        const std::lock_guard lock(m_mutex);
        const auto it = m_entries.constFind(key);
        return it != m_entries.cend() ? it->folder : QString();
    }

    int count() const
    {
        const std::lock_guard lock(m_mutex);
        return static_cast<int>(m_entries.size());
    }

    void clear()
    {
        const std::lock_guard lock(m_mutex);
        m_entries.clear();
        saveLocked();
    }

private:
    struct Entry {
        QString folder;
        qint64 updated = 0;
    };

    void trimLocked()
    {
        if (m_entries.size() <= kMaxEntries)
            return;
        std::vector<std::pair<QString, qint64>> order;
        order.reserve(static_cast<std::size_t>(m_entries.size()));
        for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it)
            order.emplace_back(it.key(), it.value().updated);
        std::ranges::sort(order, [](const auto& a, const auto& b) { return a.second > b.second; });
        for (std::size_t i = kMaxEntries; i < order.size(); ++i)
            m_entries.remove(order[i].first);
    }

    void saveLocked() const
    {
        if (m_filePath.isEmpty())
            return;
        QDir().mkpath(QFileInfo(m_filePath).absolutePath());
        QJsonObject apps;
        for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it) {
            apps.insert(it.key(),
                QJsonObject {{QStringLiteral("folder"), it.value().folder}, {QStringLiteral("updated"), it.value().updated}});
        }
        QJsonObject root {{QStringLiteral("version"), 1}, {QStringLiteral("apps"), apps}};
        QSaveFile file(m_filePath);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
            file.commit();
        }
    }

    QString m_filePath;
    mutable std::mutex m_mutex;
    QHash<QString, Entry> m_entries;
};

} // namespace ws
