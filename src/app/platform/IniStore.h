#pragma once

#include <QDateTime>
#include <QList>
#include <QMap>
#include <QMutex>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <chrono>
#include <functional>
#include <utility>

namespace ws::ini {

// Win顺's own INI files written without the GUI thread ever waiting.
//
// QSettings writes a file under "<file>.lock" (QLockFile) and, while that file
// is there, sleeps until it is gone or 30 s old: QLockFile::lock() has no
// timeout, and it runs in every flush (~QSettings after a setValue, sync()).
// On the GUI thread that is Windows' "未响应" (diagnostics 2026-11-30: 12.7 s
// and 25.5 s in ~QSettings → QLockFile::tryLock writing state.ini, twice
// ended by the user). A QSettings that only reads waits too: on the per-file
// mutex a writer of the same file holds through that sleep.
//
// So the changes go to one writer thread, in the order asked for. Before it
// opens a QSettings it waits for the lock itself, outside QSettings' mutex: a
// lock file no one holds open is one left behind (Qt keeps a held lock's file
// open), removed at once; one held for more than a second is reported, with
// what the lock file says and which programs have it open.

struct LockWait {
    QString file; // its name only: the folder has the user's name
    qint64 waitedMs = 0;
    bool leftover = false; // a lock file no one held open: removed
    qint64 lockPid = 0; // as the lock file says
    QString lockProgram;
    QList<std::pair<quint32, QString>> holders; // processes with it open (Restart Manager)
};
using LockReporter = std::function<void(const LockWait&)>;
// Called on the writer thread (diagnostics); none: a warning.
void setLockReporter(LockReporter reporter);

// `change` on a QSettings of `file`, on the writer thread, after every change
// asked for before it; `done` (optional) has the status there as well.
void write(const QString& file, std::function<void(QSettings&)> change,
    std::function<void(QSettings::Status)> done = {});

// Waits until what was asked for so far is written, or `timeout` passed;
// true when it is. For the end of the program, and for the few places that
// must have a file on disk before going on (an update about to restart).
bool flush(std::chrono::milliseconds timeout);
// The same for `file` only (any spelling of its path).
bool flush(const QString& file, std::chrono::milliseconds timeout);
// Whether a change to `file` is asked for and not written yet.
bool pending(const QString& file);

// write(), then waits for it up to `timeout`: false only for a definite
// failure (QSettings' status); still on its way after `timeout`, it goes on
// and true is returned.
bool writeAndWait(const QString& file, std::function<void(QSettings&)> change, std::chrono::milliseconds timeout);

// A file only this program writes (state.ini, update.ini), in memory: read
// once, read again when it changed on disk and nothing is on its way to it;
// changes in memory at once and to the file through write(). Any thread.
// Keys as QSettings has them in an INI file: "Group/Key", any case.
class Store {
public:
    static Store& of(const QString& file); // one per file, for the life of the process

    QVariant value(const QString& key, const QVariant& fallback = {}) const;
    bool contains(const QString& key) const;
    QStringList childKeys(const QString& group) const;
    QStringList childGroups() const; // those at the top
    void setValue(const QString& key, const QVariant& value);
    void remove(const QString& key); // and the keys under it, as QSettings::remove
    QString fileName() const { return m_file; }

    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

private:
    explicit Store(QString file);
    void freshLocked() const;
    void written(QSettings::Status status);
    struct Entry {
        QString key; // as written first
        QVariant value;
    };
    const QString m_file;
    mutable QMutex m_mutex;
    mutable QMap<QString, Entry> m_values; // by the key folded to lower case
    mutable bool m_loaded = false;
    mutable qint64 m_size = -1;
    mutable QDateTime m_modified;
    int m_pending = 0; // changes not written yet
};

} // namespace ws::ini
