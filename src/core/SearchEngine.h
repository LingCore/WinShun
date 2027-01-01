#pragma once

#include "AppCatalog.h"
#include "ContentIndex.h"
#include "Favorites.h"
#include "History.h"
#include "SearchTypes.h"
#include "SystemCatalog.h"
#include "WebShortcut.h"
#include "WorkerPool.h"

#include <QObject>
#include <QStringList>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace ws {

class DocExtractor;
class IndexService;
class RecentOnDisk;

// Runs searches on worker threads (name searches apart from content scans and
// drive walks). Only the newest request matters: a new submit() cancels
// whatever is running, so typing never queues up work.
// Name searches also go through the installed apps, the places in Windows
// (`apps` and `places` may be null) and the web shortcuts.
// Signals are emitted from the worker threads (queued to the receivers).
// Whether content match `a` goes before `b`: the better match, or by when
// last written (a time not known last either way, the better match on a tie).
bool rankedBefore(const SearchResult& a, const SearchResult& b, RankBy by) noexcept;

// What a content scan passed over, told once it has looked at every
// candidate (SearchEngine::contentLeftOut): the launcher offers each part
// after the last row, to be searched this once (Request::contentSet).
struct ContentLeftOut {
    int unreadable = 0;
    QStringList unreadableSamples; // bounded examples for the summary/report
    int truncated = 0;
    int indexExcluded = 0;
    qint64 elapsedMs = 0;
    QStringList large; // over the size limit, by path (the content index knew some, the rest were opened)
    int lowPriority = 0; // of a listed type, in system, program and tool folders (not asked for: contentInLowPriority)
    int otherTypes = 0; // text of a kind not listed (OtherTextTypes)
    QStringList otherExtensions; // ... the most numerous few of those kinds, "vue", "kt"
    // Of a listed type, on a share or in WSL, the content index not having
    // read them: their share's contents are not indexed, or not yet (GitHub #114).
    int remote = 0;
    // Automatic search leaves unindexed files, broad terms without grams,
    // and unavailable document text for an explicit content search.
    int deferred = 0;
    friend bool operator==(const ContentLeftOut&, const ContentLeftOut&) = default;
};

// Where a content search looks, as it made out the folders named among its
// words (ContentFolderSpec: "年度报告 abc/") or given (Request::contentFolders),
// told before it reads anything (SearchEngine::contentScope). No places:
// everywhere the settings say.
struct ContentScope {
    enum class Status : std::uint8_t {
        Searched, // its folders are looked in
        NotFound, // a path that is not in the index (not there, left out, a drive not indexed)
        Words, // no folder so named: what was typed is among the words instead
    };
    struct Place {
        QString typed; // as typed ("abc/", "D:\My Files\"); empty for one given
        Status status = Status::Searched;
        // The folders it stands for, your own first, then the shallowest (the
        // first kListed of `count`); the one chosen (Request::contentPick), if
        // one was, alone.
        QStringList folders;
        int count = 0;
        QString chosen; // the folder looked in when one of several was picked; empty: all of them
        bool approximate = false; // none named just so: those whose names hold it (or sound so)
        friend bool operator==(const Place&, const Place&) = default;
    };
    static constexpr qsizetype kListed = 50;
    std::vector<Place> places;
    QString words; // what it looks for, after the folders came out
    QStringList files; // the files it is narrowed to, as typed (ContentQuery::files)
    friend bool operator==(const ContentScope&, const ContentScope&) = default;
};

// What a name search passed over in the index (SearchEngine::nameLeftOut):
// entries in hidden folders (everythingCompat) and files skipped by
// excludedTypes or excludedFileNames. The launcher offers to show them once.
struct NameLeftOut {
    int hiddenFolders = 0;
    int excludedFiles = 0;
    friend bool operator==(const NameLeftOut&, const NameLeftOut&) = default;
};

// How many names a search found of each kind asked about
// (SearchEngine::Request::countTypes, SearchEngine::typeCounts): the numbers
// on 文件's type chips. Counted without the kind chosen, so every chip says
// what choosing it would list.
struct NameTypeCounts {
    qint64 all = 0; // files and folders
    qint64 folders = 0;
    QList<qint64> types; // as Request::countTypes
    friend bool operator==(const NameTypeCounts&, const NameTypeCounts&) = default;
};

// A drive the index leaves out, as a name search found it
// (SearchEngine::leftOutDrives): a removable one (a USB stick, a memory card,
// an external hard disk) with media in it (Settings: includeRemovableDrives),
// or one of the computer's own disks (unchecked in the settings, or not one
// of the chosen folders' disks: GitHub #52). The launcher offers to walk it
// for the query (Request::walkFolder).
struct LeftOutDrive {
    QString root; // "E:"
    QString label; // its volume label; may be empty (always, for the computer's own disks)
    bool removable = true;
    friend bool operator==(const LeftOutDrive&, const LeftOutDrive&) = default;
};
using LeftOutDrives = QList<LeftOutDrive>;

// The open windows that match (Request::openWindows) into a search's rows.
// One found by its program's name goes first: typing "word" asks for Word,
// and it is open. One found only by words of its caption (SearchResult::
// windowByTitle: a browser's tab that happens to say them) goes after the
// programs that lead the list, so that a program typed for is not behind a
// tab (GitHub #591), and first as before when no program leads. The first
// `ahead` rows (the one the typed keyword names) stay before them all.
void placeWindows(SearchResults& results, SearchResults windows, qsizetype ahead = 0);

class SearchEngine : public QObject {
    Q_OBJECT

public:
    // Which files a content search looks in (its candidates): those the
    // settings say, or, asked for after a scan said how many it passed over
    // (ContentLeftOut), one of those parts alone. Those are read this once:
    // the content index is neither asked about them nor given what is read
    // (its own pass keeps to the settings and would drop them again; and a
    // file over the limit has nearly every gram, so it would be read for
    // nearly every phrase).
    enum class ContentSet : std::uint8_t {
        Listed, // the extensions set, and documents if asked; not system folders unless asked
        LowPriority, // only the files of listed types in system, program and tool folders
        OtherTypes, // only the files of text types not listed (OtherTextTypes), where the scan looked
        Given, // only the files named in contentOnly, as they are now
    };

    // Which subset of matching names a name search returns: normally the shown
    // ones, or one of the left-out sets (NameLeftOut) on demand.
    enum class NameSet : std::uint8_t {
        Shown,
        HiddenFolders,
        ExcludedFiles,
    };

    struct Request {
        QString text;
        // A command of the favorites' whose words are looked for as files
        // (Favorite::searchFiles, GitHub #319): `text` is those words alone,
        // this the command's path and the whole text typed (its keyword and
        // the words), for its own row among the rows found.
        QString commandPath;
        QString commandText;
        Scope scope = Scope::All;
        // 文件 with a type chosen (图片…): only files with one of these
        // extensions (without the dot, any case), typed or not; with ext:
        // typed too, those of both. Empty: any file or folder.
        QStringList extensions;
        // Settings' skipped file types (without the dot, any case): files with
        // these never come up, names or content, unless asked for by that
        // extension (in `extensions`, or ext: typed).
        QStringList excludedTypes;
        // And the skipped file names (GitHub #132: "~$*", Office's and WPS's
        // lock files): wildcards against a file's whole name, any case;
        // shown when a word typed is one of them ("~$报告").
        QStringList excludedFileNames;
        // The search panel's filters: when written and how large (with
        // size: and dm: typed, the narrower of the two), and the folders to
        // look under (full paths; empty: anywhere). Names only; 内容 takes
        // its folders as contentFolders.
        EntryFilter filter;
        QStringList folders;
        // The panel's quick filters that are on: each the text of a query
        // ("!$RECYCLE.BIN\", "ext:pdf size:>1mb", never as regex mode reads
        // it), and a file or folder must fit every one as well as `text`
        // (ParsedQuery::conditions). Names, and the files a content search
        // reads. One that cannot be read (a broken regex:) is left out.
        QStringList conditions;
        // 文件类型绑定的范围；与面板位置和输入的路径取交集，不改变其他搜索。
        QStringList typeFolders;
        // Something typed: its matches counted for each of these kinds too
        // (typeCounts, after resultsReady), whatever kind `extensions` and
        // `typeFolders` narrow the list to. Empty: not counted.
        struct CountType {
            QStringList extensions; // without the dot, any case
            QStringList folders; // bound to these (full paths); empty: anywhere
        };
        QList<CountType> countTypes;
        // Typed in a folder's window (Explorer, Directory Opus: GitHub #110):
        // that folder, and `text` is what was typed after it. What it finds
        // in the folder comes first (its own files and folders from the
        // disk, as a typed path lists them, then what lies deeper), then
        // what it finds elsewhere, marked (SearchResult::elsewhere), as
        // Listary lists it; with `currentFolderOnly`, nothing elsewhere.
        // Names only: 内容 is given the folder in its text, as typed.
        QString currentFolder;
        bool currentFolderOnly = false;
        // With currentFolderOnly: not its subfolders either, only what lies
        // directly in it (GitHub #182). Set alone, it means both.
        bool currentFolderLevel = false;
        // Typed in Win顺's own box beside a window that shows `currentFolder`
        // (the dialog bar), not in that window: with the folder first and
        // the rest after it, the words are read as with no folder (a
        // favorite's keyword, the favorites found first, names that only
        // sound alike). The folder alone (currentFolderOnly): no difference.
        bool ownBox = false;
        // The panel's column order; Rank: rankBy.
        SortOrder order;
        // The panel: with nothing typed, every file and folder the filters
        // let through (in `order`), not the start list.
        bool browse = false;
        // Set: not a name search but a walk of this folder on the disk ("E:",
        // a drive the index leaves out: LeftOutDrive; or any folder it does
        // not hold: "D:\work", GitHub #52), for the files and folders named as
        // `text` says (scope, extensions and rankBy as for names). The rows
        // come in batches (driveResults), with how far it is (driveProgress);
        // a new request stops it, as any search. `walkFolders` walks several
        // roots in the given priority order (excluded folders on demand).
        QString walkFolder;
        QStringList walkFolders;
        // An explicit count walks to the end but keeps at most limit rows.
        // An indexed subtree (such as WinShun's plugins) must not count twice.
        bool countWalk = false;
        std::wstring skipWalkTree;
        // One-off reveal of entries left out in the index (NameLeftOut): runs
        // on the names lane and reports via driveResults / driveProgress.
        NameSet nameSet = NameSet::Shown;
        KindOrder kindOrder = KindOrder::FilesFirst; // 全部, 文件
        // Files and folders, and content matches (全部: its apps, places and
        // web shortcuts stay first, by match).
        RankBy rankBy = RankBy::Match;
        // Ranked by match: files of these types (extensions without the dot,
        // any case) before others that match about as well, and first among
        // those named just what was typed ("curl": curl.exe before the folder
        // curl and curl.h); see PreferredTypes. Empty: none.
        QStringList preferredTypes;
        // Ranked by match too: what lies in these folders, at any depth, and
        // the folders themselves, before the rest (优先显示的文件夹, GitHub
        // #784; NameSearchOptions::preferredFolders) but after what is named
        // just what was typed, and before what was only opened lately
        // elsewhere. Full paths, %variables% allowed; one the index does not
        // hold does nothing. Empty: none.
        QStringList preferredFolders;
        StartList startList = StartList::Opened; // nothing typed: what was opened, or written, last
        // The files written last: only those in these folders, at any depth,
        // and then all of them, however many are in one. Paths as above; one
        // the index does not hold has none. Empty: from anywhere.
        QStringList newestFolders;
        // Names; with nothing typed, the files written last. Asked again with
        // a higher one (the launcher, as its user scrolls down), the list
        // starts as the shorter one did, more after it; so do content matches.
        int limit = 100;
        QStringList history; // newest first
        History::Affinities historyAffinity; // entity and query weights, copied on the GUI thread
        // Win顺's own places (its settings, a plugin's; isOwnPlace), also
        // with places not searched: only for a caller that carries them out.
        bool ownPlaces = false;
        // Optional desktop integration. Called on the name worker, only for
        // a plain 全部 query; the caller owns no mutable UI state here.
        std::function<SearchResults()> openWindows;
        QStringList contentExtensions; // e.g. {"txt"}
        ContentSizeLimits contentSizeLimits; // by kind of file
        bool contentDocuments = true; // and Word, Excel, PowerPoint, PDF (documentExtensions())
        // 内容 narrowed to kinds of file (GitHub #447: 图片, 文档): only files
        // with one of these extensions (no dot, any case) are read, and only
        // those are counted as passed over (ContentLeftOut). Empty: any.
        QStringList contentTypes;
        int maxContentResults = 300;
        // Also inside system, program and tool folders (EntryFlag::LowPriority).
        bool contentInLowPriority = false;
        // Files read at once (each open waits for the antivirus, so more
        // than processors). Asked for (内容): many; 全部's own: one.
        int contentThreads = 4;
        // Automatic 全部 search: verify indexed candidates only, never launch
        // document parsers. Explicit 内容 searches retain live file reads.
        bool contentIndexedOnly = false;
        ContentSet contentSet = ContentSet::Listed;
        // ContentSet::Given: the files, by path (the ones a scan before left
        // out for being over the size limit, ContentLeftOut::large, asked for
        // after all). The limits given still apply: the caller raises them.
        QStringList contentOnly;
        // Content: only in these folders (full paths) and the folders in them,
        // unless the text names folders of its own (ContentFolderSpec), which
        // go first. A folder named so is looked in even if it is a system,
        // program or tool folder.
        QStringList contentFolders;
        // A folder named as typed (ContentFolderSpec::typed: "abc/") that
        // stands for several, and the one of them to look in alone.
        struct ContentPick {
            QString typed;
            QString folder;
        } contentPick;
        // 全部: a keyword typed first puts its page or search on top; names find them too.
        WebShortcuts web;
        // Listed first with nothing typed, the first few that match first
        // when typed, a favorite's keyword alone on top (after a web one).
        FavoriteList favorites;
        FavoriteGroupList favoriteGroups;
        // Empty-query filter: "" = all, kUngroupedFavoriteFilter = ungrouped,
        // or a group id. Ignored as soon as any search text is typed.
        QString favoriteGroupFilter;
        bool favoritesOnStart = true; // visibility before typing; still searched by name/keyword
        int recentItems = 5; // recently opened items before typing, bounded to 1..200
        // 全部, nothing typed: these places (as History has them,
        // placePath) listed first, above the favorites, marked statusRow:
        // a switch that is on and must be seen to be ended (keep awake).
        // Others in the start list: none, a switch is never listed there.
        QStringList pinnedPlaces;
        // 全部 also finds apps, and Windows' settings pages, Control Panel
        // items and switches ("关蓝牙"): typed, and in the start list. Off,
        // names and content only (a favorite app or place stays).
        bool apps = true;
        bool places = true;
        // Every term of `text` is a regex (parseQuery's regexTerms for names,
        // contentPattern's regexMode for a content search).
        bool regex = false;
        // Independent FZF subsequence matching policy (Settings::fuzzyMode).
        // Off by default so CLI/MCP/tests stay strictly deterministic; Launcher
        // and DialogBar pass the user's setting. Explicit fz:/fuzzy: terms still
        // work regardless of this mode (except in regex mode).
        FuzzyMode fuzzyMode = FuzzyMode::Off;
        bool matchChineseVariants = false;
    };

    explicit SearchEngine(
        IndexService* index, AppCatalog* apps = nullptr, SystemCatalog* places = nullptr, QObject* parent = nullptr);
    ~SearchEngine() override;

    quint64 submit(Request request);
    void cancel();

signals:
    // Name search, or the (empty) start of a content search.
    void resultsReady(quint64 requestId, const ws::SearchResults& results, qint64 totalMatches, qint64 elapsedUs);
    // Before resultsReady for a name search with a query: how many matches in
    // the index were skipped only by hiddenFolders or excluded file rules.
    void nameLeftOut(quint64 requestId, const ws::NameLeftOut& leftOut);
    // After resultsReady for a name search with a query and
    // Request::countTypes: its matches by kind.
    void typeCounts(quint64 requestId, const ws::NameTypeCounts& counts);
    // Content search delivers matches incrementally.
    void contentResults(quint64 requestId, const ws::SearchResults& results);
    void contentProgress(quint64 requestId, int scanned, int total, bool finished);
    // Once a content scan of ContentSet::Listed has looked at every candidate
    // (not when it stopped at maxContentResults): what it passed over, before
    // the contentProgress that says it finished. The launcher offers each
    // part (Request::contentSet).
    void contentLeftOut(quint64 requestId, const ws::ContentLeftOut& leftOut);
    // A content scan, before it reads anything: where it looks.
    void contentScope(quint64 requestId, const ws::ContentScope& scope);
    // After a name search's resultsReady, when something was typed and the
    // list is all there is (fewer than Request::limit): the drives the index
    // leaves out (none: an empty list). The launcher offers to walk one
    // (Request::walkFolder).
    void leftOutDrives(quint64 requestId, const ws::LeftOutDrives& drives);
    // A walk (Request::walkFolder): its rows as they are found, best of each
    // batch first, and how many files and folders it has looked at.
    void driveResults(quint64 requestId, const ws::SearchResults& results);
    void driveProgress(quint64 requestId, int seen, bool finished, int unlisted = 0, bool incomplete = false);

private:
    struct Job {
        quint64 id = 0;
        Request request;
        std::chrono::steady_clock::time_point submitted;
    };

    // Each request runs on one of two threads (GitHub #115): name searches on
    // one, content scans and drive walks on the other. A scan stops at its own
    // pace (the file in hand: an antivirus checking it, a hard disk spinning
    // up; the content index read off the disk first), and the name search
    // typed meanwhile does not wait for it. Only the newest request runs at
    // all (m_latest): the other thread's, if any, is stopping.
    enum class Lane : std::uint8_t { Names, Scans };
    static Lane laneOf(const Request& request) noexcept
    {
        return request.scope == Scope::Content || !request.walkFolder.isEmpty() || !request.walkFolders.isEmpty()
            ? Lane::Scans
            : Lane::Names;
    }

    void workerLoop(std::stop_token stop, Lane lane);
    void drivesLoop(std::stop_token stop);
    void leaveBehind(std::chrono::steady_clock::time_point now); // m_mutex held, before m_latest moves on
    void runNameSearch(const Job& job);
    void runContentSearch(const Job& job);
    void runDriveWalk(const Job& job);
    LeftOutDrives unindexedDrives(); // the drives thread: as of a moment ago (m_leftOutDrives)
    bool isStale(quint64 id) const noexcept { return m_latest.load(std::memory_order_relaxed) != id; }

    IndexService* m_index;
    std::unique_ptr<DocExtractor> m_documents; // made lazily on first document read
    std::once_flag m_docsOnce;
    DocExtractor& documents();
    AppCatalog* m_apps;
    SystemCatalog* m_places;
    std::unique_ptr<RecentOnDisk> m_onDisk; // whether recent items are still there
    // For testing (GitHub #115): WINSHUN_SLOW_READS=<ms> set as the engine is
    // made, each file a content scan reads keeps it that much longer, a newer
    // search notwithstanding, as a hard disk spinning up or an antivirus
    // holding the file would.
    const std::chrono::milliseconds m_slowReads;
    // The drives left out as last looked at (unindexedDrives), and when:
    // asked of Windows every few seconds at most (a removable drive's label
    // is read from it), the drives thread only.
    LeftOutDrives m_leftOutDrives;
    std::chrono::steady_clock::time_point m_leftOutDrivesAt {};
    WorkerPool& m_pool {WorkerPool::sharedNamesPool()}; // shared across engines
    // The scans lane's own, made at its first scan (most engines never scan):
    // a scan's walk over the whole index must not keep a name search typed
    // meanwhile from its parallel loops (one parallelFor at a time per pool).
    std::unique_ptr<WorkerPool> m_scanPool;
    WorkerPool& scanPool();
    void ensureWorkerLocked(Lane lane);
    void ensureDrivesWorkerLocked();
    // In every engine of the process (the launcher's, MCP's, the file
    // dialog's): how many name searches and content scans are running, for
    // a slow search's log line.
    static std::atomic<int> s_namesRunning;
    static std::atomic<int> s_scansRunning;
    std::mutex m_mutex;
    std::condition_variable_any m_cv; // both lanes and the drives thread
    std::array<std::optional<Job>, 2> m_pending; // by Lane
    // The name search whose rows ask which removable drives there are, on a
    // thread of their own: Windows may take its time to say, and the index's
    // list of volumes waits for its journal work.
    std::optional<quint64> m_drivesFor;
    quint64 m_counter = 0;
    std::atomic<quint64> m_latest {0};
    // The newest search whose unindexed drives may be reported (0: cancelled
    // since): a Shown name search, or an explicit Content-tab scan (never the
    // automatic contentIndexedOnly follow-up in 全部, so 全部 keeps its name
    // search's drives).
    std::atomic<quint64> m_latestNames {0};
    // For the log, how long a content scan left behind took to stop: the one
    // running (0: none; under m_mutex), and when the request came that left
    // it behind (steady_clock ticks).
    quint64 m_scanRunning = 0;
    std::atomic<std::int64_t> m_scanLeftBehindAt {0};
    bool m_destroying = false;
    // Last: started lazily on first use, joined before everything above is destroyed.
    std::jthread m_drivesWorker;
    std::jthread m_scanWorker;
    std::jthread m_nameWorker;
};

// An installed app as a row of results: shown by its name, or (found by
// one of its other names) by otherNames[otherName].
SearchResult appResult(const AppInfo& app, bool recent = false, int otherName = -1);

// A saved favorite as a result, without probing its file or folder.
SearchResult favoriteResult(const Favorite& favorite, const AppList* apps, const PlaceList* places,
    QStringView typed = {}, const FavoriteGroupList* groups = nullptr);

// What explicitly asks how to use Win顺 or where a feature/setting lives
// ("帮助 预览", "怎么改快捷键", "help hotkey"): returns the topic after the
// help prefix, or empty when the text is a regular query or bare "帮助".
QString helpSearchQuery(const QString& text);

} // namespace ws

Q_DECLARE_METATYPE(ws::ContentLeftOut)
Q_DECLARE_METATYPE(ws::ContentScope)
Q_DECLARE_METATYPE(ws::NameLeftOut)
Q_DECLARE_METATYPE(ws::NameTypeCounts)
Q_DECLARE_METATYPE(ws::LeftOutDrive)
