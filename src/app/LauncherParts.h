#pragma once

// What the files Launcher is written in share: Launcher*.cpp, one for each part of what it does.

#include "Launcher.h"
#include "ShareReach.h"

#include <QHash>
#include <QStringList>
#include <QVariantList>

namespace ws::launcherparts {

// A sort of the compact list as the panel's columns order it (setPanel, a
// quick filter's own order); by best match or most opened: as ranked.
SortOrder columnOrder(Launcher::Sort sort);

// A plugin's link into Win顺's settings: "winshun:settings" is its own card,
// "winshun:settings/plugin/<id>" another plugin's (capability settingsLinks:
// the local models' row opening Translate's card). The card's plugin, or
// empty for a link that is not one (handed to the shell as before).
QString settingsCardOf(const QString& url, const QString& own);

// Files 内容 reads at once. Opening a file waits for the antivirus to scan
// it, so throughput grows well past the processor count: about 2x at 16
// threads over 6, and little more beyond 32 (measured with Defender).
constexpr int kContentThreads = 16;

// The strip's numbers (all, folders, then one for each of `counted`) for the
// kinds `kinds`: each kind keeps its own wherever it stands now, -1 (no
// number) for a kind not counted. Empty when there are none.
QVariantList countsInOrder(const QVariantList& counts, const FileTypes& counted, const FileTypes& kinds);

// The hints' kinds (leftOutHints), and a drive's root from its kind.
constexpr QLatin1StringView kLargeHint("large");
constexpr QLatin1StringView kSystemHint("system");
constexpr QLatin1StringView kTypesHint("types");

constexpr QLatin1StringView kDriveHint("drive:"); // + "E:"
// With only the chosen folders indexed (GitHub #52): a folder not among them
// walked for the query (+ its path), the same folder added to them (+ its
// path), the settings' page of them, and the general note closed for good.
constexpr QLatin1StringView kFolderHint("folder:");

// Matches left out by exclusion rules: in-memory counts (everythingCompat or
// skipped files), on-demand disk walk of excludedPaths, and settings links.
constexpr QLatin1StringView kHiddenFoldersHint("hidden-folders");
constexpr QLatin1StringView kExcludedFilesHint("excluded-files");

constexpr QLatin1StringView kOwnDataHint("own-data");

// What a hint that walks the disk walks: a drive's root, or a folder.
QString walkedPath(const QString& kind);

// Rows asked for at a time: names, content matches, files written lately.
// Scrolled to the end, a page more (loadMore), up to kMaxPages.
constexpr int kPage = 256;

// Whether the server of a network path answers, asked here and now
// (share::reachablePath: a few milliseconds, at most 1.5 seconds; a WebDAV
// server over HTTP, GitHub #114); true for a local path, WSL's state without
// asking. Asked afresh, as asking Windows about a file on a server that
// went away (even seconds ago) holds the launcher up for half a minute.
// Actions on files on servers ask off the UI thread (checkServers).
bool serverAnswers(const QString& path);

// A path on an SMB or WebDAV server: asked about off the UI thread
// (checkServers). WSL's are not: wsl::probe, and its own state.
bool onServer(const QString& path);

// How the footer names the server of a path: "nas", "nas:5006" (WebDAV).
QString serverName(const QString& path);

// The server of a path, for asking each once: an SMB one and a WebDAV one
// of the same name are two.
QString serverKey(const QString& path);

// Why nothing was done with files on servers: the most telling of what was
// found for them (`paths` in their order; others left out). A server that
// did not answer, a share not there now, WebClient off; empty when they
// are gone (what is done says so then), or there.
QString whyNot(const QStringList& paths, const QHash<QString, share::Reach>& found);

// The folder a file is in: "D:\工作文档", "C:\" for one at a drive's root;
// empty for a path with no folder.
QString folderOf(const QString& file);

// The interface's language, as the plugins' texts are picked (Text::pick).
QString uiLocale();

// The screenshot history's rows are a plugin's in all but where they come
// from: these ids, never a plugin's (a plugin's id has a dot after its
// author's name too, but "winshun." is Win顺's own, not given out).
constexpr QStringView kShotPlugin = u"winshun.capture";
constexpr QStringView kShotCommand = u"history";

// The screenshot plugin is winshun.capture too (its own "cap" keyword, command "capture"): the history
// is told from it by its command, or "cap 白板" would list pictures and never ask the plugin.
bool isShotHistory(const QString& pluginId, const QString& commandId);

// Menu IDs are separate from plugin commands. Capture the chosen path at
// dispatch so editing the list while a remote file is checked cannot retarget it.
static constexpr int kProgramAction = 10000;

// A real disk/share file or folder path (not an app, place, web, plugin,
// window, custom command, screenshot row, drive root, or bare UNC share root).
bool isDeletablePath(const SearchResult& r);

bool recyclable(const SearchResult& r);
bool renamable(const SearchResult& r);
bool aliasable(const SearchResult& r);
// The file or folder path whose Windows Properties sheet can be shown for `r`;
// empty when `r` has none (missing, offline, places, web, windows, non-file plugins).
QString propertiesPath(const SearchResult& r);

} // namespace ws::launcherparts
