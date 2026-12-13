#pragma once

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <windows.h>

#include <functional>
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
// RecentFolders to wscore. The user's portable programs among `apps` (an
// AppList, or null) are left out: launching one is no visit to its folder, as
// launching an installed app is none (that one is "app:…" here, no path).
template <typename HistoryT, typename AppsT>
[[nodiscard]] QList<TimedPath> fromHistory(const HistoryT& history, const AppsT* apps)
{
    QSet<QString> programs;
    if (apps) {
        for (const auto& app : *apps) {
            if (app.portable)
                programs.insert(app.id.toCaseFolded());
        }
    }
    const QStringList& items = history.items();
    QList<TimedPath> out;
    out.reserve(items.size());
    for (const QString& path : items) {
        if (programs.isEmpty() || !programs.contains(path.toCaseFolded()))
            out.append({path, history.use(path).last});
    }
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

// Reads the recent folders, again and again at little cost, so that what is
// listed is what there is now (the folder menu reads at every showing): what a
// shortcut says is kept until it is written again, and what a path was (a
// folder, a file, gone) until recheck(), so that no showing waits for a disk
// asleep to say again what it said before. Only what the last read() came
// across is kept. One thread's own; needs COM.
class Reader {
public:
    // `shortcuts`: the folder of them to read; empty for Windows' Recent.
    explicit Reader(QString shortcuts = {});

    // Whether a file is one to name among the files (read's `files`).
    using ListFile = std::function<bool(const QString& path)>;
    // Newest first, at most `max`: the folders of what Windows lists as opened
    // lately and those of `history` (Win顺's), merged by recency. With `files`,
    // those of the files opened that `listFile` takes are set there too, the
    // same way, `max` of their own: they take no folder's place.
    QStringList read(const QList<TimedPath>& history, int max, const ListFile& listFile = {}, QStringList* files = nullptr);
    // Looks at the paths of the last read() again: for after a list was put
    // up, or before a read() that may wait.
    void recheck();

private:
    struct Shortcut {
        qint64 writtenMs = 0;
        QString target; // empty: no file behind it
    };
    struct Known {
        QHash<QString, Shortcut> shortcuts; // by shortcut path
        QHash<QString, DWORD> attributes; // by path
    };
    // The folders of the newest shortcuts, the files among their targets that
    // `listFile` takes added to `files` on the way.
    QList<TimedPath> shortcutFolders(
        int max, const LocalDrives& drives, const Known& before, const ListFile& listFile, QList<TimedPath>& files);
    // A folder, or a file's folder (`file`: which); empty when it is not there
    // (or not on one of `drives`).
    QString folderOf(const QString& path, const LocalDrives& drives, const Known& before, bool& file);

    QString m_shortcuts;
    Known m_known;
};

} // namespace ws::recentfolders
