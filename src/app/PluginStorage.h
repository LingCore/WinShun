#pragma once

#include <QDir>
#include <QFile>
#include <QUuid>

#include <functional>

namespace ws::pluginstorage {
using namespace Qt::StringLiterals;

// Local to a profile, never in a backup or a sync. A drive letter alone
// cannot identify a disk. Never create a fresh catalog on the wrong disk.
inline QString defaultFolder(const QString& data)
{
    return QDir::cleanPath(QDir(data).filePath(u"plugins"_s));
}

inline QString locationFile(const QString& data)
{
    return QDir(data).filePath(u"plugin-location.txt"_s);
}

inline const auto marker = u"/.winshun-store"_s;

inline QString folder(const QString& data)
{
    QFile location(locationFile(data));
    if (!location.exists())
        return defaultFolder(data);
    if (!location.open(QIODevice::ReadOnly))
        return {};
    const QByteArray token = location.readLine(64).trimmed();
    const QString path = QString::fromUtf8(location.read(32768));
    if (QUuid::fromString(QString::fromLatin1(token)).isNull() || path.size() < 4
        || path.at(1) != u':' || path.at(2) != u'/' || !QDir::isAbsolutePath(path)
        || !path.endsWith(u"/WinShun/plugins") || path != QDir::cleanPath(path))
        return {};
    const QFileInfo root(path);
    if (root.isJunction() || root.isSymbolicLink())
        return {};
    QFile id(path + marker);
    if (!id.open(QIODevice::ReadOnly) || id.read(64) != token)
        return {};
    return path;
}

enum class Result { Ok, Conflict, Unavailable, Space, Copy, Cleanup };
using Progress = std::function<void(int)>;
qint64 size(const QString& path);
Result check(const QString& data, const QString& target);
Result move(const QString& data, const QString& target, const Progress& progress = {});

} // namespace ws::pluginstorage
