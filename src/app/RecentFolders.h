#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <windows.h>

#include <vector>

// The folders the user was in lately, for the bar beside file dialogs and the
// folder menu (GitHub #22).
namespace ws::recentfolders {

// A path together with when it was last visited (Unix epoch ms; 0 = unknown).
struct TimedPath {
    QString path;
    qint64 lastMs = 0;
};

// Snapshot (path, lastMs) pairs from History on the GUI thread without coupling
// RecentFolders to wscore.
template <typename HistoryT>
[[nodiscard]] QList<TimedPath> fromHistory(const HistoryT& history)
{
    const QStringList& items = history.items();
    QList<TimedPath> out;
    out.reserve(items.size());
    for (const QString& path : items)
        out.append({path, history.use(path).last});
    return out;
}

// The drives of this computer, as they are now. Paths on the others are not
// looked at: a network drive whose server is gone could take long to answer
// (and hold up all that comes after).
class LocalDrives {
public:
    LocalDrives();
    bool contain(const QString& path) const;

private:
    DWORD m_mask = 0;
};

// A folder, or a file's folder; empty when it is not there (or not on one of `drives`).
QString folderOf(const QString& path, const LocalDrives& drives);
// The *.lnk files in `folder` (native paths), newest written first, at most
// `max`. Listed with Win32 alone: a QDir listing reads each shortcut's target
// to tell a link to a folder from one to a file, and a target on a server
// that is gone holds that up for tens of seconds (Windows' Recent folder
// has hundreds of them; a start with 最近使用 on spent 15–45 s in it, and an
// exit meanwhile waited for it).
std::vector<QString> shortcutsNewestFirst(const QString& folder, int max);

// Merge Windows' recent folders and WinShun's own recent folders, newest
// timestamp first (ties keep WinShun's order first so a folder just visited
// through WinShun leads), deduplicated case-insensitively keeping the latest
// timestamp. Entries without a timestamp (lastMs <= 0, legacy history) follow
// timestamped entries in interleaved order.
QStringList mergeRecent(const QList<TimedPath>& windows, const QList<TimedPath>& ours, int max);

// Newest first, at most `max`: the folders of what Windows lists as opened
// lately and those of `history` (Win顺's, with timestamps), merged by recency.
// Needs COM; looks at the disk.
QStringList recent(const QList<TimedPath>& history, int max);
// Legacy overload without timestamps: taken in turns, newest first.
QStringList recent(const QStringList& history, int max);

} // namespace ws::recentfolders
