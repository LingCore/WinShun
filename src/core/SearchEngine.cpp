#include "SearchEngine.h"
#include "UnderFolder.h"
#include "ResultColumns.h"
#include "Wsl.h"

#include "AppCatalog.h"
#include "ContentIndex.h"
#include "ContentScanner.h"
#include "Crawler.h"
#include "DocExtractor.h"
#include "Documents.h"
#include "IndexService.h"
#include "FolderSize.h"
#include "NameSearch.h"
#include "PathText.h"
#include "Query.h"
#include "RemoteContent.h"
#include "SystemCatalog.h"
#include "SwitchCommand.h"
#include "ShareLister.h"
#include "ShellDisplayName.h"
#include "TextUtil.h"
#include "Unc.h"
#include "Win32Util.h"
#include "Wtf8.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSet>
#include <QTimeZone>

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <deque>
#include <limits>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <tuple>
#include <unordered_map>
#include <variant>

using namespace std::chrono_literals;

namespace ws {

// Whether recent items are still on disk, asked on a thread per drive. A drive
// can take long to answer: a disk spinning up, a USB stick in trouble, a
// network share whose server is gone (seconds, or minutes). A search waiting
// for it would leave the last query's rows on screen all that time, so a
// search waits a moment only. A drive still busy then answers in its own
// time, and no search waits for it until it does; meanwhile its items keep
// the answer from before, or are left out. The threads hold only the state
// they share: a drive that never answers holds up nothing else, quitting
// included.
class RecentOnDisk {
public:
    struct Item {
        bool isDir = false;
        std::uint32_t modified = 0; // seconds since 1970, UTC
        std::int64_t size = -1; // a file's bytes; -1 for a folder
        FileTime created = 0;
    };

    RecentOnDisk() = default;
    RecentOnDisk(const RecentOnDisk&) = delete;
    RecentOnDisk& operator=(const RecentOnDisk&) = delete;
    ~RecentOnDisk()
    {
        std::lock_guard lock(m_state->mutex);
        m_state->quitting = true;
        m_state->work.notify_all();
    }

    // For each of `paths`, in its place: what is there, or nothing (not there,
    // or no answer in time and none from before). `known`, if given: for each,
    // whether the disk said (so nothing means not there): not when its server
    // did not answer, or it would not say (no access, no disk in the drive).
    std::vector<std::optional<Item>> look(const QStringList& paths, std::vector<bool>* known = nullptr)
    {
        std::vector<std::optional<Item>> found(static_cast<std::size_t>(paths.size()));
        if (known)
            known->assign(found.size(), false);
        if (paths.isEmpty())
            return found;
        State& s = *m_state;
        std::unique_lock lock(s.mutex);
        const auto now = Clock::now();
        const auto counted = qScopeGuard([&] { m_waited += Clock::now() - now; });
        std::vector<qsizetype> awaited;
        std::vector<quint64> since(found.size()); // the answer wanted: from a look begun at this one or later
        std::vector<Drive*> drives(found.size());
        for (qsizetype i = 0; i < paths.size(); ++i) {
            Drive& drive = driveOf(paths[i]);
            drives[static_cast<std::size_t>(i)] = &drive;
            if (drive.busySince && drive.busyPath == paths[i]) {
                since[static_cast<std::size_t>(i)] = drive.busyLook; // being looked at: that answer will do
            } else {
                since[static_cast<std::size_t>(i)] = s.looks + 1;
                if (std::find(drive.queue.cbegin(), drive.queue.cend(), paths[i]) == drive.queue.cend())
                    drive.queue.push_back(paths[i]);
            }
            // Slow today (a search's wait ran out on it, or it is still on an
            // earlier one after the wait, or the last one took longer): not
            // waited for, until it answers in time again.
            if (!drive.missedWait && (!drive.busySince || now - *drive.busySince < kWait) && drive.lastTook < kWait)
                awaited.push_back(i);
        }
        s.work.notify_all();
        const auto answered = [&](qsizetype i) {
            const auto it = s.answers.find(paths[i]);
            return it != s.answers.end() && it->second.look >= since[static_cast<std::size_t>(i)];
        };
        if (!s.answered.wait_until(lock, now + kWait, [&] { return std::all_of(awaited.cbegin(), awaited.cend(), answered); })) {
            // Marked here, not by when its thread began on it: a new thread
            // on a busy computer may begin tens of milliseconds late, and the
            // next search would sit out the whole wait again.
            for (const qsizetype i : awaited) {
                if (!answered(i))
                    drives[static_cast<std::size_t>(i)]->missedWait = true;
            }
        }
        for (qsizetype i = 0; i < paths.size(); ++i) {
            if (const auto it = s.answers.find(paths[i]); it != s.answers.end()) {
                found[static_cast<std::size_t>(i)] = it->second.item;
                if (known)
                    (*known)[static_cast<std::size_t>(i)] = it->second.item || it->second.gone;
            }
        }
        return found;
    }

    // How long look() has taken in all, for the log (the caller's thread only).
    std::chrono::steady_clock::duration waited() const noexcept { return m_waited; }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr auto kWait = 100ms; // a drive that is awake answers in well under a millisecond

    struct Answer {
        quint64 look = 0; // State::looks when it was begun
        std::optional<Item> item; // nothing: not there, or could not be told
        bool gone = false; // nothing, and the disk said so (no such file or path)
    };
    struct Drive {
        std::deque<QString> queue;
        std::optional<Clock::time_point> busySince; // looking at busyPath
        QString busyPath;
        quint64 busyLook = 0;
        Clock::duration lastTook {}; // logged when it grows long
        bool missedWait = false; // a search's wait ran out on it; it has not answered since
    };
    struct State {
        std::mutex mutex;
        std::condition_variable work; // for the drives' threads
        std::condition_variable answered; // for the searches
        std::unordered_map<QString, Drive> drives; // "C:", "\\server\share"; nodes stay put
        std::unordered_map<QString, Answer> answers; // by path
        quint64 looks = 0; // begun so far
        bool quitting = false;
        // For testing: WINSHUN_SILENT_SHARES set as the engine is made, a
        // share's thread never gets to what it is asked, as a server that is
        // not there (without the network) or a thread a busy computer runs late.
        const bool silentShares = qEnvironmentVariableIsSet("WINSHUN_SILENT_SHARES");
    };

    // Caller holds the lock.
    Drive& driveOf(const QString& path)
    {
        const QString key = driveKey(path);
        const auto [it, added] = m_state->drives.try_emplace(key);
        if (added)
            std::thread(&RecentOnDisk::run, m_state, key).detach();
        return it->second;
    }

    static QString driveKey(const QString& path)
    {
        if (path.size() >= 2 && path[1] == u':')
            return path.left(2).toUpper();
        if (path.startsWith(u"\\\\")) {
            const qsizetype server = path.indexOf(u'\\', 2);
            const qsizetype share = server < 0 ? -1 : path.indexOf(u'\\', server + 1);
            return (share < 0 ? path : path.left(share)).toLower();
        }
        return {};
    }

    // With "\\?\" when longer than Windows takes otherwise.
    static std::wstring longPath(const QString& path)
    {
        if (path.size() < MAX_PATH - 12 || path.startsWith(u"\\\\?\\"))
            return path.toStdWString();
        if (path.startsWith(u"\\\\"))
            return L"\\\\?\\UNC\\" + path.mid(2).toStdWString();
        return L"\\\\?\\" + path.toStdWString();
    }

    static void run(std::shared_ptr<State> state, QString key)
    {
        State& s = *state;
        std::unique_lock lock(s.mutex);
        Drive& drive = s.drives[key];
        if (s.silentShares && key.startsWith(u"\\\\")) {
            s.work.wait(lock, [&] { return s.quitting; });
            return;
        }
        for (;;) {
            s.work.wait(lock, [&] { return s.quitting || !drive.queue.empty(); });
            if (s.quitting)
                return;
            const QString path = drive.queue.front();
            drive.queue.pop_front();
            const quint64 look = ++s.looks;
            const auto began = Clock::now();
            drive.busySince = began;
            drive.busyPath = path;
            drive.busyLook = look;
            lock.unlock();

            std::optional<Item> item;
            bool gone = false;
            const auto wide = path.toStdWString();
            const bool canRead = unc::wslDistribution(wide).empty() || wsl::probe(wide) == wsl::State::Running;
            if (canRead) {
                const unc::PathProbeResult probed = unc::probePath(wide, unc::DiskProbe::windows());
                if (probed.found) {
                    const auto seconds = static_cast<qint64>(probed.writtenTicks / 10'000'000) - 11'644'473'600; // since 1601 → since 1970
                    item = Item {probed.isDir,
                        static_cast<std::uint32_t>(std::clamp<qint64>(seconds, 0, std::numeric_limits<std::uint32_t>::max())),
                        probed.isDir ? -1 : probed.size,
                        knownTime(fileTimeOf(probed.createdTicks))};
                } else {
                    gone = probed.gone;
                }
            }
            const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began);

            lock.lock();
            drive.busySince.reset();
            drive.busyPath.clear();
            drive.missedWait = false; // how long it took says from here on
            s.answers[path] = {look, item, gone};
            s.answered.notify_all();
            // Once while it stays slow: a share whose server is gone takes as long every time.
            if (took > 2s && drive.lastTook <= 2s) {
                qWarning("WinShun: drive %ls took %lld ms to say whether a recent item is still there",
                    qUtf16Printable(key), static_cast<long long>(took.count()));
            }
            drive.lastTook = took;
        }
    }

    std::shared_ptr<State> m_state = std::make_shared<State>();
    Clock::duration m_waited {};
};

namespace {

// For the log of a slow search: this process's page faults so far (soft and
// hard alike), and how much of Windows' memory is in use, in percent (-1:
// not told).
DWORD pageFaults() noexcept
{
    PROCESS_MEMORY_COUNTERS counters {};
    counters.cb = sizeof counters;
    return ::GetProcessMemoryInfo(::GetCurrentProcess(), &counters, sizeof counters) ? counters.PageFaultCount : 0;
}

int memoryLoad() noexcept
{
    MEMORYSTATUSEX memory {sizeof memory};
    return ::GlobalMemoryStatusEx(&memory) ? static_cast<int>(memory.dwMemoryLoad) : -1;
}

// ...or, as asked, the files written last: a list to scroll through
// (Request::limit of them). From one folder and one tree of folders, a few
// more than in a short list, so that a clone or an unpacked archive still
// leaves room for the rest; the same however many are asked, so that a
// longer list starts as the shorter one did.
constexpr std::size_t kModifiedPerFolder = 10;
constexpr std::size_t kModifiedPerTree = 30;
constexpr int kRecentPromoted = 3;
constexpr int kFolderRowsBeforeRecent = 5; // foldersBeforeRecent: the recent ones stay in sight
// Places in 全部: the best few. Windows lists over a thousand, and words like
// 设置 or 显示 are in hundreds of their names.
constexpr std::size_t kPlacesShown = 5;
constexpr int kTypedKeywordScore = 1000; // a web keyword's row: above every app, and every plugin row
// Where a path typed from some folder along the way leads ("src/app/"): the
// places looked at, and the best few put first.
constexpr std::size_t kPathsSearched = 200;
constexpr std::size_t kPathsLed = 3;
constexpr std::size_t kFirstContentBatch = 8; // the most rows the launcher shows (maxRows in Main.qml)
// The automatic content search (Request::contentIndexedOnly) reads what the
// content index has, and of the plain-text files it does not have yet those
// written in the last kFreshSeconds: kFreshFiles of them at most, the newest
// first, each kFreshBytes at most and not in a hidden, system or program
// folder (apps rewrite their settings and logs there all the time, and a
// keystroke must not read them again and again). On a volume the indexer
// follows, each is handed to the index (ContentIndexer::Intake): the next
// search knows it.
constexpr std::int64_t kFreshSeconds = 15 * 60;
constexpr std::size_t kFreshFiles = 16;
constexpr std::uint64_t kFreshBytes = 1024 * 1024;

// Request::extensions, as ParsedQuery has them: folded, without the dot.
std::vector<std::string> foldedExtensions(const QStringList& extensions)
{
    std::vector<std::string> folded;
    for (const QString& e : extensions) {
        if (!e.isEmpty())
            folded.push_back(text::foldAscii(wtf8::fromUtf16(wtf8::view(e))));
    }
    return folded;
}

// The files Settings skip and the search shows none of: of these types
// (folded extensions), or so named (folded wildcards, nameMatchesAny).
struct Hidden {
    std::vector<std::string> types;
    std::vector<std::string> names;
    std::vector<ParsedQuery> conditions; // Request::conditions, read: not hidden files, but narrowing as they do
    std::shared_ptr<const HiddenFolders> folders; // ParsedQuery::hiddenFolders: of the index only
    bool empty() const noexcept { return types.empty() && names.empty(); }
};

// Whether a kind's extensions (folded) take every file (kEveryFileExtension).
bool everyFile(const std::vector<std::string>& types)
{
    return std::ranges::find(types, std::string_view(kEveryFileExtension)) != types.end();
}

// Whether the file at `path` (or so named) has one of `types` (folded): any
// file or folder when there are none, never a folder when there are, any
// file for every file's. A file `hidden` names (a skipped type or name) is none.
bool ofType(const QString& path, bool isDir, const std::vector<std::string>& types, const Hidden& hidden = {})
{
    if (types.empty() && hidden.empty())
        return true;
    const bool anyFile = everyFile(types);
    const qsizetype slash = std::max(path.lastIndexOf(u'\\'), path.lastIndexOf(u'/'));
    if (!isDir && !hidden.names.empty() && nameMatchesAny(wtf8::fromUtf16(wtf8::view(path.sliced(slash + 1))), hidden.names))
        return false;
    const qsizetype dot = path.lastIndexOf(u'.');
    if (isDir || dot < 0 || dot + 1 >= path.size() || dot < slash)
        return types.empty() || (anyFile && !isDir);
    const std::string ext = wtf8::fromUtf16(wtf8::view(path.sliced(dot + 1)));
    const auto is = [&](const std::string& t) { return text::equalsFolded(ext, t); };
    return (types.empty() || anyFile || std::any_of(types.begin(), types.end(), is))
        && std::none_of(hidden.types.begin(), hidden.types.end(), is);
}

// Request::excludedTypes and excludedFileNames, folded, less those asked
// for. Shown all the same: a type chosen (`types`) or ext: typed; a name
// that a word typed is ("~$报告" is "~$*", "~$" quoted; a word with
// wildcards, when it is one as it is written: "~$*.docx" too).
Hidden hiddenOf(const SearchEngine::Request& request, const ParsedQuery& query, const std::vector<std::string>& types,
    std::shared_ptr<const HiddenFolders> folders = {})
{
    const auto anywhere = [&](auto&& in) {
        const auto look = [&](auto&& self, const ParsedQuery& part) -> bool {
            return in(part) || std::ranges::any_of(part.alternatives, [&](const ParsedQuery& branch) { return self(self, branch); });
        };
        return look(look, query);
    };
    Hidden hidden {foldedExtensions(request.excludedTypes), foldedExtensions(request.excludedFileNames),
        parseConditions(request.conditions), std::move(folders)};
    std::erase_if(hidden.types, [&](const std::string& h) {
        return std::ranges::find(types, h) != types.end()
            || anywhere([&](const ParsedQuery& part) {
                return std::ranges::find(part.extensions, h) != part.extensions.end()
                    || std::ranges::any_of(part.terms, [&](const QueryTerm& t) {
                        if (t.negated || t.text.size() <= h.size())
                            return false;
                        const std::size_t dot = t.text.size() - h.size() - 1;
                        return t.text[dot] == '.' && std::string_view(t.text).substr(dot + 1) == h;
                    });
            });
    });
    std::erase_if(hidden.names, [&](const std::string& pattern) {
        return anywhere([&](const ParsedQuery& part) {
            return std::ranges::any_of(part.terms, [&](const QueryTerm& t) {
                return !t.negated && !t.text.empty() && text::globMatch(t.text, pattern); // ^~$报告 too
            });
        });
    });
    return hidden;
}

// The query with the type chosen: its extensions, or with ext: typed too,
// those in both (none: an extension no name has, "/"); every file's: files
// alone, ext: typed as it is; and the files skipped.
ParsedQuery withTypes(ParsedQuery query, const std::vector<std::string>& types, const Hidden& hidden, bool whole = true)
{
    for (ParsedQuery& branch : query.alternatives)
        branch = withTypes(std::move(branch), types, hidden, false);
    if (whole) {
        query.conditions = hidden.conditions; // once, over all its branches
        query.hiddenFolders = hidden.folders;
    }
    query.excludedExtensions = hidden.types;
    query.excludedFileNames = hidden.names;
    if (types.empty())
        return query;
    if (everyFile(types)) {
        query.filesOnly = true;
        return query;
    }
    if (query.extensions.empty()) {
        query.extensions = types;
    } else {
        std::erase_if(query.extensions, [&](const std::string& typed) {
            return std::none_of(types.begin(), types.end(), [&](const std::string& t) { return t == typed; });
        });
        if (query.extensions.empty())
            query.extensions.push_back("/");
    }
    return query;
}

// Whether a favorite is listed in the scope, and with a type chosen, is a file of it.
bool favoriteShown(Scope scope, const Favorite& f, const std::vector<std::string>& types)
{
    return scopeShows(scope, f.kind) && (types.empty() || (f.kind == Favorite::Kind::File && ofType(f.path, false, types)));
}

std::shared_ptr<const AppList> appsOf(const AppCatalog* catalog)
{
    static const auto kNone = std::make_shared<const AppList>();
    return catalog ? catalog->apps() : kNone;
}

std::shared_ptr<const PlaceList> placesOf(const SystemCatalog* catalog)
{
    static const auto kNone = std::make_shared<const PlaceList>();
    return catalog ? catalog->places() : kNone;
}

const PlaceInfo* findPlace(const PlaceList& places, const QString& path)
{
    const QString key = placeKeyOf(path);
    if (key.isEmpty())
        return nullptr;
    const auto it = std::find_if(places.begin(), places.end(), [&](const PlaceInfo& p) { return p.key == key; });
    return it == places.end() ? nullptr : &*it;
}

// Found by one of its other names ("计算器" for Calculator): shown by that.
SearchResult fromApp(const AppInfo& app, bool recent, int otherName = -1)
{
    SearchResult r;
    r.name = otherName >= 0 && otherName < app.otherNames.size() ? app.otherNames[otherName] : app.name;
    r.path = app.launchPath();
    r.app = app.kind;
    r.elevatable = app.elevatable;
    r.hosted = app.hosted;
    r.target = app.target;
    r.recent = recent;
    return r;
}

// What asks for a plugin's settings (GitHub #390): the text with its word
// for settings set apart ("截图设置" is "截图 设置"); empty without such a
// word, or with nothing but such words. While it is being typed, "set" and
// "conf" count already.
QString pluginSettingsQuery(const QString& text)
{
    using namespace Qt::StringLiterals;
    static const QStringList kJoined {u"设置"_s, u"配置"_s}; // written right after the name
    static const QStringList kWords {u"设置"_s, u"配置"_s, u"sz"_s};
    QString spaced = text;
    for (const QString& word : kJoined)
        spaced.replace(word, u' ' + word + u' ');
    const QStringList words = spaced.split(u' ', Qt::SkipEmptyParts);
    const auto forSettings = [](const QString& word) {
        return kWords.contains(word, Qt::CaseInsensitive)
            || (word.size() >= 3 && u"settings"_s.startsWith(word, Qt::CaseInsensitive))
            || (word.size() >= 4 && u"config"_s.startsWith(word, Qt::CaseInsensitive));
    };
    if (!std::ranges::any_of(words, forSettings) || std::ranges::all_of(words, forSettings))
        return {};
    return words.join(u' ');
}

// Strips a trailing question particle/punctuation ("怎么预览？" -> "预览")
// and normalizes full-width spaces/colons.
QString cleanHelpTopic(QStringView topic)
{
    QString out = topic.trimmed().toString();
    while (!out.isEmpty()) {
        const QChar c = out.back();
        if (c == u'?' || c == u'？' || c == u'!' || c == u'！' || c == u'。' || c == u'吗' || c == u'呢')
            out.chop(1);
        else
            break;
    }
    return out.trimmed();
}

// Fallback when a colloquial Chinese question starts with an action verb
// ("改快捷键" -> "快捷键", "关闭缩略图" -> "缩略图"). Only used if the raw
// topic matched nothing, so phrases like "开机自启" are never mangled.
QString stripHelpActionVerb(const QString& topic)
{
    static constexpr QStringView kVerbs[] {
        u"怎么用", u"如何用", u"怎么", u"如何", u"打开", u"开启", u"启用", u"关闭", u"关掉", u"停用", u"禁用", u"修改", u"更改",
        u"调整", u"取消", u"使用", u"添加", u"新建", u"设置", u"配置", u"查看", u"找回", u"改",
    };
    for (const QStringView verb : kVerbs) {
        if (topic.startsWith(verb) && topic.size() - verb.size() >= 2)
            return topic.mid(verb.size()).trimmed();
    }
    return {};
}

SearchResult fromPlace(const PlaceInfo& place, bool recent)
{
    SearchResult r;
    r.name = place.name;
    r.path = place.path();
    r.app = place.kind;
    r.target = place.command;
    r.icon = place.icon;
    r.origin = place.origin;
    r.recent = recent;
    r.switchId = place.switchId;
    return r;
}

// Its site, or with `words` a search on it.
SearchResult fromWeb(const WebShortcut& web, const QString& words)
{
    SearchResult r;
    r.name = web.name;
    r.path = webPath(web.keyword, words);
    r.app = AppKind::Web;
    r.target = words.isEmpty() ? web.homeUrl() : web.searchUrl(words);
    r.keyword = web.keyword;
    r.words = words;
    r.icon = web.iconRef(); // its site's icon (or its user's), whichever page it opens
    return r;
}

// `typed` as it was typed, at the start of a word of `name`: "gj" in "GJ",
// "GJ Notes" and "ly" in "ly-notes", not in 效率工具 (its pinyin) nor in
// "family". What a switch or power command found by pinyin or a guess gives
// way to (GitHub #477).
bool spelledIn(QStringView name, QStringView typed)
{
    if (typed.isEmpty())
        return false;
    for (qsizetype at = name.indexOf(typed, 0, Qt::CaseInsensitive); at >= 0;
         at = name.indexOf(typed, at + 1, Qt::CaseInsensitive)) {
        if (at == 0 || !name[at - 1].isLetterOrNumber())
            return true;
    }
    return false;
}

// A file row that only repeats an app row: the app's program, or its
// shortcut in the Start menu.
bool duplicatesApp(const SearchResult& file, const SearchResult& app)
{
    if (app.isWeb())
        return false; // a page on the web, not anything on this computer
    if (app.app == AppKind::Desktop && !app.target.isEmpty() && file.path.compare(app.target, Qt::CaseInsensitive) == 0)
        return true;
    return file.name.size() == app.name.size() + 4 && file.name.endsWith(u".lnk", Qt::CaseInsensitive)
        && file.name.startsWith(app.name, Qt::CaseInsensitive)
        && file.path.contains(u"\\Start Menu\\Programs\\", Qt::CaseInsensitive);
}

// GitHub #391: a folder with nothing in it, as far as the index knows. Not
// a hidden one: Windows' links in a profile (My Documents, Application
// Data) and System Volume Information are hidden, and what is in them is
// never read. Nor one on a share (read now and then, and maybe not that
// deep), a drive, or a cloud placeholder. Caller holds index.readLock().
bool emptyInIndex(const FileIndex& index, EntryId id)
{
    const Entry e = index.entry(id);
    constexpr auto unsure = EntryFlag::Hidden | EntryFlag::Remote | EntryFlag::Root | EntryFlag::Offline | EntryFlag::Deleted;
    return e.isDir() && !(e.flags & unsure) && e.firstChild() == kNoEntry;
}

SearchResult fromIndex(const FileIndex& index, EntryId id)
{
    const EntryScan& e = index.scan(id);
    SearchResult r;
    r.created = knownTime(index.created(id));
    const std::string_view shown = e.isDir() ? index.displayName(id) : std::string_view {};
    r.name = wtf8::toQString(shown.empty() ? index.name(e) : shown);
    r.path = index.path(id);
    r.isDir = e.isDir();
    if (r.isDir) {
        if (const std::string_view icon = index.folderIcon(id); !icon.empty())
            r.icon = wtf8::toQString(icon);
    }
    if (const FileSize size = e.isDir() ? kUnknownSize : index.size(id); size != kUnknownSize)
        r.size = static_cast<std::int64_t>(unpackSize(size));
    r.emptyFolder = e.isDir() && emptyInIndex(index, id);
    return r;
}

// The rows of `hits`, in their order, each with its own time (though a hit
// was ordered as one not known when it was ahead) and, sorted by size, its
// folder's size as the search found it. `insideFirst`: the ones outside the
// folder typed in are marked. Many are made by the pool's threads, a share
// each: ws's 50 000, and as many folders kept apart, took 80 ms one after
// another. Caller holds index.readLock().
SearchResults fromHits(const FileIndex& index, const std::vector<NameHit>& hits, bool insideFirst, WorkerPool& pool)
{
    constexpr std::size_t kShare = 4096;
    SearchResults rows(static_cast<qsizetype>(hits.size()));
    SearchResult* const out = rows.data();
    const auto make = [&](std::size_t share) {
        // Direct-mapped per-worker parent-folder prefix cache: avoids walking
        // 8-12 ancestors and re-decoding parent UTF-8 names for sibling hits.
        struct ParentSlot {
            EntryId id = kNoEntry;
            QString prefix; // always ends with '\\'
        };
        std::array<ParentSlot, 512> parents {};
        const std::size_t end = std::min(hits.size(), (share + 1) * kShare);
        for (std::size_t i = share * kShare; i < end; ++i) {
            const NameHit& hit = hits[i];
            const EntryId id = hit.id;
            const EntryScan& e = index.scan(id);
            SearchResult& row = out[i];
            row.created = knownTime(index.created(id));
            const QString diskName = wtf8::toQString(index.name(e));
            if (e.parent == kNoEntry) {
                row.path = index.path(id);
            } else {
                ParentSlot& slot = parents[e.parent & (parents.size() - 1)];
                if (slot.id != e.parent) {
                    slot.id = e.parent;
                    slot.prefix = index.path(e.parent);
                    if (!slot.prefix.endsWith(u'\\'))
                        slot.prefix.append(u'\\');
                }
                row.path.reserve(slot.prefix.size() + diskName.size());
                row.path = slot.prefix;
                row.path += diskName;
            }
            const std::string_view shown = e.isDir() ? index.displayName(id) : std::string_view {};
            row.name = shown.empty() ? diskName : wtf8::toQString(shown);
            row.isDir = e.isDir();
            if (row.isDir) {
                if (const std::string_view icon = index.folderIcon(id); !icon.empty())
                    row.icon = wtf8::toQString(icon);
            }
            if (const FileSize size = e.isDir() ? kUnknownSize : index.size(id); size != kUnknownSize)
                row.size = static_cast<std::int64_t>(unpackSize(size));
            row.emptyFolder = e.isDir() && emptyInIndex(index, id);
            row.modified = knownTime(index.modified(id));
            row.elsewhere = insideFirst && !hit.inside;
            row.fuzzy = hit.fuzzy;
            row.exact = hit.exactSuffix;
            if (row.isDir && hit.size != kUnknownSize)
                row.size = static_cast<std::int64_t>(unpackSize(hit.size));
        }
    };
    const std::size_t shares = (hits.size() + kShare - 1) / kShare;
    if (shares > 1)
        pool.parallelFor(shares, make);
    else if (shares == 1)
        make(0);
    return rows;
}

// A recent item that is not among the matches found in the index (or one
// listed with nothing typed).
SearchResult fromDisk(const QString& path, const RecentOnDisk::Item& item)
{
    SearchResult r;
    r.path = QDir::toNativeSeparators(path);
    r.name = r.path.mid(r.path.lastIndexOf(u'\\') + 1);
    if (r.name.isEmpty())
        r.name = r.path;
    r.isDir = item.isDir;
    if (r.isDir) {
        const shellname::FolderInfoQ info = shellname::folderInfo(r.path);
        if (!info.displayName.isEmpty())
            r.name = info.displayName;
        if (!info.iconSpec.isEmpty())
            r.icon = info.iconSpec;
    }
    r.recent = true;
    r.modified = item.modified;
    r.created = item.created;
    r.size = item.size;
    return r;
}

// A row as it is, or a path to look up on disk first (RecentOnDisk): the
// recent items are taken in rounds, the paths of a round looked up together.
using RecentItem = std::variant<SearchResult, QString>;

// The folders a content search looks in (ContentScope), and of those the
// system, program and tool folders, named all the same (their files are read).
struct ScopeFolders {
    std::vector<EntryId> folders; // sorted
    std::vector<EntryId> aside; // sorted
};

// Whether entries lie under one of some folders (ScopeFolders), and under
// one of the aside ones; cached by parent folder, as UnderFolder.
class UnderFolders {
public:
    enum class Where : std::uint8_t { Outside, Inside, InsideAside };

    UnderFolders(const FileIndex& index, const ScopeFolders& scope)
        : m_index(index)
        , m_scope(scope)
    {
        m_cache.fill({kNoEntry, Where::Outside});
    }
    Where operator()(EntryId id)
    {
        const EntryId parent = m_index.scan(id).parent;
        if (parent == kNoEntry)
            return Where::Outside;
        Slot& slot = m_cache[parent & (m_cache.size() - 1)];
        if (slot.parent != parent) {
            Where where = Where::Outside;
            for (EntryId cur = parent; cur != kNoEntry; cur = m_index.scan(cur).parent) {
                if (std::ranges::binary_search(m_scope.folders, cur)) { // the innermost says
                    where = std::ranges::binary_search(m_scope.aside, cur) ? Where::InsideAside : Where::Inside;
                    break;
                }
            }
            slot = {parent, where};
        }
        return slot.where;
    }

private:
    struct Slot {
        EntryId parent;
        Where where;
    };
    const FileIndex& m_index;
    const ScopeFolders& m_scope;
    std::array<Slot, 4096> m_cache {};
};

// Folders one name may stand for: a name as common as "src" stands for
// thousands on a developer's PC, and all of them are looked in.
constexpr std::size_t kScopeFolders = 100'000;
constexpr std::size_t kScopeApproximate = 200; // ... when none is named just so

// What a folder named among the words, or given, stands for (ContentScope).
// Caller holds index.readLock().
ContentScope::Place resolvePlace(const FileIndex& index, const ContentFolderSpec& spec,
    const SearchEngine::Request& request, WorkerPool& pool, const std::function<bool()>& isCancelled,
    ScopeFolders& scope)
{
    using Status = ContentScope::Status;
    ContentScope::Place place;
    place.typed = spec.typed;
    std::vector<EntryId> ids;
    if (!spec.path.isEmpty()) {
        const EntryId id = index.findPath(spec.path.toStdWString());
        if (id == kNoEntry || index.scan(id).isDeleted() || !index.scan(id).isDir()) {
            place.status = Status::NotFound;
            place.folders = {spec.path};
            return place;
        }
        ids.push_back(id);
    } else {
        std::vector<std::string> names;
        for (const QString& name : spec.names)
            names.push_back(wtf8::fromUtf16(wtf8::view(name)));
        ids = findRelativePath(index, names, true, kScopeFolders, pool, isCancelled);
        if (ids.empty()) {
            // None named just so: those whose names hold it, or sound so
            // (pinyin), in folders whose names hold the rest.
            QueryTerm term;
            term.text = text::foldAscii(names.back());
            for (std::size_t i = 0; i + 1 < names.size(); ++i)
                term.ancestors.push_back(text::foldAscii(names[i]));
            ParsedQuery query;
            query.terms.push_back(std::move(term));
            const NameSearchOutput out = searchNames(index, NameMatcher(query, false, NameMatcher::spellingFor(request.matchChineseVariants)),
                {.limit = kScopeApproximate, .foldersOnly = true}, pool, isCancelled);
            for (const NameHit& hit : out.hits)
                ids.push_back(hit.id);
            place.approximate = !ids.empty();
        }
        if (ids.empty()) {
            place.status = Status::Words;
            return place;
        }
        // Your own folders so named, not those in program folders and
        // node_modules alike, unless only those are (or those are asked for).
        const auto aside = [&](EntryId id) { return (index.scan(id).flags & EntryFlag::LowPriority) != 0; };
        if (!request.contentInLowPriority && !std::ranges::all_of(ids, aside))
            std::erase_if(ids, aside);
    }
    // Folders on shares and in WSL as well: what the content index has of
    // their files is looked through (GitHub #114), the rest counted
    // (ContentLeftOut::remote).

    // Your own first, then elsewhere, hidden ones, system and program
    // folders; the shallowest first in each.
    UnderFolder inProfile(index, win32::userFolders());
    const auto rank = [&](EntryId id) {
        const EntryScan& e = index.scan(id);
        const int kind = (e.flags & EntryFlag::LowPriority) ? 3
            : (e.flags & EntryFlag::Hidden)                  ? 2
            : (inProfile.contains(id) || inProfile(id))       ? 0
                                                             : 1;
        return std::tuple {kind, index.depth(id), id};
    };
    std::vector<std::tuple<int, int, EntryId>> ranked;
    ranked.reserve(ids.size());
    for (const EntryId id : ids)
        ranked.push_back(rank(id));
    std::ranges::sort(ranked);
    place.count = static_cast<int>(ranked.size());
    for (const auto& [kind, depth, id] : ranked | std::views::take(ContentScope::kListed))
        place.folders.append(QString::fromStdWString(index.wpath(id)));

    // One of them picked (Tab along them): that one alone.
    if (!request.contentPick.folder.isEmpty() && request.contentPick.typed == spec.typed) {
        const EntryId picked = index.findPath(request.contentPick.folder.toStdWString());
        if (std::ranges::find(ids, picked) != ids.end()) {
            ids = {picked};
            place.chosen = QString::fromStdWString(index.wpath(picked));
        }
    }
    for (const EntryId id : ids) {
        scope.folders.push_back(id);
        if (index.scan(id).flags & EntryFlag::LowPriority)
            scope.aside.push_back(id);
    }
    return place;
}

// Where a content search looks (ContentScope), and what for. The folders
// typed go before those given. Caller holds index.readLock().
ContentScope resolveScope(const FileIndex& index, const SearchEngine::Request& request, WorkerPool& pool,
    const std::function<bool()>& isCancelled, ScopeFolders& scope)
{
    ContentScope out;
    const ContentQuery typed = splitContentQuery(request.text, request.regex);
    out.words = typed.words;
    out.files = typed.files;
    for (const ContentFolderSpec& spec : typed.folders) {
        ContentScope::Place place = resolvePlace(index, spec, request, pool, isCancelled, scope);
        if (place.status == ContentScope::Status::Words) // "abc/" is what to find, then
            out.words = out.words.isEmpty() ? spec.typed : out.words + u' ' + spec.typed;
        out.places.push_back(std::move(place));
    }
    const bool typedSome = std::ranges::any_of(
        out.places, [](const ContentScope::Place& p) { return p.status != ContentScope::Status::Words; });
    if (!typedSome) {
        for (const QString& folder : request.contentFolders) {
            ContentFolderSpec given;
            given.path = pathtext::pathFromText(folder);
            if (given.path.isEmpty())
                given.path = folder;
            out.places.push_back(resolvePlace(index, given, request, pool, isCancelled, scope));
        }
    }
    std::ranges::sort(scope.folders);
    scope.folders.erase(std::ranges::unique(scope.folders).begin(), scope.folders.end());
    std::ranges::sort(scope.aside);
    scope.aside.erase(std::ranges::unique(scope.aside).begin(), scope.aside.end());
    return out;
}

// Which recent items promoteHistory may put first, by where they are.
enum class RecentPart : std::uint8_t {
    Anywhere,
    Typed, // in the folder of a path typed, or that folder itself
    Inside, // in the folder typed in (GitHub #110), at any depth: listed first
    Outside, // anywhere else (that folder itself too): listed after those
};

// Recently opened items that match jump to the top (at most a few).
// Returns how many did.
qsizetype promoteHistory(SearchResults& results, const SearchEngine::Request& request, const NameMatcher& matcher,
    RecentOnDisk& onDisk, const QString& folder, RecentPart part)
{
    const bool foldersOnly = request.scope == Scope::Folders;
    // A path typed: only what lies in that folder. The folders typed match
    // names anywhere along an item's way, here as in the index (UnderFolder
    // keeps the index's to the folder): "D:\x\F1\" would bring up what was
    // opened in D:\x\F11 (#49: "search here" on F1 showed F11's files).
    // Typed in a folder's window, its rows and the others each have their
    // own; the folder itself is with the others, as in the index (UnderAny).
    QString stem = part == RecentPart::Anywhere ? QString() : folder;
    while (stem.endsWith(u'\\'))
        stem.chop(1); // "D:\" as "D:", which unc::contains wants
    const std::wstring stemPath = stem.toStdWString();
    const auto fits = [&](const QString& path) {
        if (stem.isEmpty())
            return true;
        const bool in = unc::contains(stemPath, path.toStdWString());
        switch (part) {
        case RecentPart::Typed:
            return in;
        case RecentPart::Inside:
            // This level only: a recent file of a subfolder stays out.
            return request.currentFolderLevel ? pathtext::isDirectChild(folder, path) : in && !pathtext::sameFolder(path, folder);
        case RecentPart::Outside:
            return !in || pathtext::sameFolder(path, folder);
        case RecentPart::Anywhere:
            break;
        }
        return true;
    };
    SearchResults promoted;
    qsizetype next = 0;
    while (promoted.size() < kRecentPromoted && next < request.history.size()) {
        std::vector<RecentItem> round;
        QStringList paths;
        while (next < request.history.size() && promoted.size() + std::ssize(round) < kRecentPromoted) {
            const QString& path = request.history[next++];
            if (isAppLaunchPath(path) || isPlacePath(path))
                continue; // apps and places rank by their own rules (searchApps, searchPlaces)
            if (!fits(path))
                continue;
            const auto it = std::find_if(results.begin(), results.end(),
                [&](const SearchResult& r) { return pathtext::samePath(r.path, path); });
            if (it != results.end()) {
                if (it->fuzzy && matcher.matchPath(path, false) < 0 && matcher.matchPath(path, true) < 0)
                    continue;
                SearchResult r = *it;
                r.recent = true;
                results.erase(it);
                round.emplace_back(std::move(r));
                continue;
            }
            if (matcher.matchPath(path, false) < 0 && matcher.matchPath(path, true) < 0)
                continue; // cheap name check before asking the disk
            round.emplace_back(path);
            paths.push_back(path);
        }
        const auto found = onDisk.look(paths);
        std::size_t k = 0;
        for (RecentItem& item : round) {
            if (auto* r = std::get_if<SearchResult>(&item)) {
                promoted.push_back(std::move(*r));
                continue;
            }
            const QString& path = std::get<QString>(item);
            const std::optional<RecentOnDisk::Item>& there = found[k++];
            if (there && (!foldersOnly || there->isDir) && matcher.matchPath(path, there->isDir) >= 0)
                promoted.push_back(fromDisk(path, *there));
        }
    }
    const qsizetype count = promoted.size();
    if (count > 0) {
        promoted.append(std::move(results));
        results = std::move(promoted);
    }
    return count;
}

// Ranked by time, the recent ones stay where they are, marked.
void markRecent(SearchResults& results, const QStringList& history)
{
    if (history.isEmpty()) {
        for (SearchResult& r : results)
            r.recent = false;
        return;
    }
    if (static_cast<std::size_t>(results.size()) * static_cast<std::size_t>(history.size()) <= 256) {
        for (SearchResult& r : results) {
            r.recent = std::any_of(history.cbegin(), history.cend(),
                [&](const QString& path) { return pathtext::samePath(r.path, path); });
        }
        return;
    }
    // Group local history paths by length (samePath rejects length mismatches
    // immediately) and keep UNC/WSL paths separately: O(1) average per result
    // with zero QString allocations on 50,000-row lists.
    std::unordered_map<qsizetype, std::vector<const QString*>> byLen;
    byLen.reserve(static_cast<std::size_t>(history.size()));
    std::vector<const QString*> uncHistory;
    for (const QString& path : history) {
        if (path.startsWith(u"\\\\"))
            uncHistory.push_back(&path);
        else
            byLen[path.size()].push_back(&path);
    }
    for (SearchResult& r : results) {
        if (r.path.startsWith(u"\\\\")) {
            r.recent = std::any_of(uncHistory.cbegin(), uncHistory.cend(),
                [&](const QString* path) { return pathtext::samePath(r.path, *path); });
            continue;
        }
        const auto it = byLen.find(r.path.size());
        r.recent = it != byLen.end()
            && std::any_of(it->second.cbegin(), it->second.cend(),
                [&](const QString* path) { return pathtext::samePath(r.path, *path); });
    }
}

// Those of `rows` named just what was typed first, in their order; among
// them the files of the types listed first (Request::preferredTypes), so
// that "curl" lists curl.exe before the folder curl and curl.h, whichever
// of files and folders goes first after them (KindOrder). With folders to
// list first (`folders`, Request::preferredFolders) the search has put them
// on top itself, but for those that go after what the folders hold
// (NameSearchOptions::preferredFolders): the ones on top, the folders' own
// first. Returns where the others start.
SearchResults::iterator exactFirst(SearchResults::iterator begin, SearchResults::iterator end, const NameMatcher& matcher,
    const PreferredTypes& preferred, const QStringList& folders = {})
{
    // A matching stem (".pdf.txt") must not displace a real suffix after
    // the index or the live directory listing selected the best hits.
    if (matcher.isSuffixQuery())
        begin = std::stable_partition(begin, end, [](const SearchResult& r) { return r.exact; });
    const auto isExactRow = [&](const SearchResult& r) {
        if (r.fuzzy)
            return false;
        if (matcher.isExactName(r.name, r.isDir))
            return true;
        if (r.isDir && !r.path.isEmpty()) {
            const qsizetype slash = r.path.lastIndexOf(u'\\');
            if (slash >= 0 && slash + 1 < r.path.size())
                return matcher.isExactName(QStringView(r.path).mid(slash + 1), true);
        }
        return false;
    };
    const auto exactEnd
        = folders.isEmpty() ? std::stable_partition(begin, end, isExactRow) : std::find_if_not(begin, end, isExactRow);
    if (!preferred.empty()) {
        std::stable_partition(begin, exactEnd, [&](const SearchResult& r) {
            return !r.isDir && !r.isApp() && preferred.hasName(wtf8::fromUtf16(wtf8::view(r.name)));
        });
    }
    if (!folders.isEmpty()) // chosen one by one: before the types, which most never touched
        std::stable_partition(begin, exactEnd, [&](const SearchResult& r) { return pathtext::inChosenFolders(folders, r.path); });
    return exactEnd;
}

// Whether a name search keeps the best files and the best folders apart,
// each up to the limit: when one kind is listed before the other. Not for the
// panel in a column's order, nor for KindOrder::Mixed: those are one list.
bool kindsApart(const SearchEngine::Request& request)
{
    return request.kindOrder != KindOrder::Mixed && (!request.browse || request.order.key == SortKey::Rank);
}

// The files and folders found, in their order: by match, a few opened
// lately first (promoteHistory), then those named just what was typed
// ("readme" finds README.md and the folder readme; programs and scripts
// first: exactFirst), then the files and the folders apart, as asked, each
// best first. By time, the two kinds apart, newest first. KindOrder::Mixed
// keeps them one list, as the search ordered it. The recent items
// put first are those of `part` (of `folder`: promoteHistory).
void arrangePart(SearchResults& results, const SearchEngine::Request& request, const NameMatcher& matcher, RankBy rankBy,
    RecentOnDisk& onDisk, const QString& folder, RecentPart part, bool queryHasFilters, const PreferredTypes& preferred)
{
    // The launcher sorted by name, folder, type or size (#44) is the same list
    // as by time: nothing put first, the kinds apart as asked. The panel's
    // column order is one list, as it came.
    const bool ordered = request.order.key != SortKey::Rank;
    if (ordered && request.browse) {
        markRecent(results, request.history);
        if (results.size() > request.limit)
            results.resize(request.limit);
        return;
    }
    // Recent items first, as rows of their own (they need not be in the
    // index): not into a list narrowed by when, how large or where, which
    // the history knows nothing of (a recent file would show through the filter).
    const bool filtered = request.filter.any() || !request.folders.isEmpty() || !request.typeFolders.isEmpty()
        || queryHasFilters;
    const qsizetype promoted = rankBy == RankBy::Match && !ordered && !filtered
        ? promoteHistory(results, request, matcher, onDisk, folder, part)
        : 0;
    auto rest = results.begin() + promoted; // after promoteHistory: it puts `results` together anew
    if (rankBy == RankBy::Match && !ordered) {
        const auto exactBegin = rest;
        rest = exactFirst(rest, results.end(), matcher, preferred, request.preferredFolders);
        for (auto it = exactBegin; it != rest; ++it)
            it->exact = true; // a plugin's rows keep below them (plugin::Merge)
    } else {
        markRecent(results, request.history);
    }
    const bool foldersFirst = request.kindOrder == KindOrder::FoldersFirst;
    const auto apart = [&](SearchResults::iterator begin, SearchResults::iterator end) {
        if (request.kindOrder != KindOrder::Mixed)
            std::stable_partition(begin, end, [&](const SearchResult& r) { return r.isDir == foldersFirst; });
    };
    if (rankBy == RankBy::Match && !ordered) {
        // Keep all normal hits (both files and folders) ahead of fuzzy-only hits,
        // applying kindOrder independently inside each tier.
        const auto fuzzyBegin = std::stable_partition(rest, results.end(), [](const SearchResult& r) { return !r.fuzzy; });
        apart(rest, fuzzyBegin);
        apart(fuzzyBegin, results.end());
    } else {
        apart(rest, results.end());
    }
    if (results.size() > request.limit)
        results.resize(request.limit);
}

// The files and folders found, arranged (arrangePart): with a path typed,
// the recent items put first only from its folder (`typedFolder`). Typed in
// a folder's window (Request::currentFolder, GitHub #110), the rows in it
// first and the rest after them (SearchResult::elsewhere), each part
// arranged on its own, so that a file opened lately elsewhere, one named
// just what was typed elsewhere, or the folders elsewhere (文件夹在前) never
// go above what is in the folder: the folder is the first key, whatever the
// order, as Explorer's 分组依据 is above its 排序方式.
void arrange(SearchResults& results, const SearchEngine::Request& request, const NameMatcher& matcher, RankBy rankBy,
    RecentOnDisk& onDisk, const QString& typedFolder, bool queryHasFilters, const PreferredTypes& preferred)
{
    if (request.currentFolder.isEmpty() || request.currentFolderOnly || request.currentFolderLevel) {
        const RecentPart part = !request.currentFolder.isEmpty() ? RecentPart::Inside
            : typedFolder.isEmpty()                              ? RecentPart::Anywhere
                                                                 : RecentPart::Typed;
        arrangePart(results, request, matcher, rankBy, onDisk, typedFolder, part, queryHasFilters, preferred);
        return;
    }
    const auto split = std::stable_partition(results.begin(), results.end(), [](const SearchResult& r) { return !r.elsewhere; });
    SearchResults outside(std::make_move_iterator(split), std::make_move_iterator(results.end()));
    results.erase(split, results.end());
    arrangePart(results, request, matcher, rankBy, onDisk, typedFolder, RecentPart::Inside, queryHasFilters, preferred);
    arrangePart(outside, request, matcher, rankBy, onDisk, typedFolder, RecentPart::Outside, queryHasFilters, preferred);
    for (SearchResult& r : outside)
        r.elsewhere = true; // the recent ones promoteHistory found on the disk too
    results.append(std::move(outside));
    if (results.size() > request.limit)
        results.resize(request.limit);
}

// Whether the list is in an order the user chose: by time, or the launcher's
// sorts (#44). Else it is ranked, best match first.
// Mark results under unreachable shares using a single lock over ShareIndexer.
void markOfflineShares(SearchResults& results, const IndexService& indexService)
{
    const std::vector<std::wstring> offline = indexService.shares().offlineRoots();
    if (offline.empty())
        return;
    for (SearchResult& r : results) {
        if (!r.path.startsWith(u"\\\\"))
            continue;
        const std::wstring wide = r.path.toStdWString();
        r.offline = std::ranges::any_of(offline, [&](const std::wstring& root) { return unc::contains(root, wide); });
    }
}

bool sortedByChoice(const SearchEngine::Request& request)
{
    return request.rankBy != RankBy::Match || request.order.key != SortKey::Rank;
}

// With folders to list first (Request::preferredFolders): a file or folder
// from elsewhere that is on top only for having been opened lately goes after
// the first few rows those folders hold. One chosen for this text, or one
// like it, stays where it is: that is the better guess. Asked once the list is
// whole, for whatever put it on top (promoteHistory, what was learned).
void foldersBeforeRecent(SearchResults::iterator begin, SearchResults::iterator end, const SearchEngine::Request& request)
{
    const auto ofDisk = [](const SearchResult& r) { return r.app == AppKind::None && !r.favorite; };
    const auto inFolders = [&](const SearchResult& r) { return pathtext::inChosenFolders(request.preferredFolders, r.path); };
    const auto affinity = [&](const SearchResult& r) { return History::affinity(request.historyAffinity, r.path); };
    const auto opened = [&](const SearchResult& r) { return r.recent || affinity(r).learned(); };
    const auto onlyRecent = [&](const SearchResult& r) {
        return ofDisk(r) && opened(r) && !inFolders(r) && !(affinity(r).learned() && affinity(r).group < 3);
    };
    auto last = begin; // past the last of their rows that go first
    int rows = 0; // theirs, and those elsewhere named just so
    for (auto it = begin; it != end && rows < kFolderRowsBeforeRecent; ++it) {
        if (!ofDisk(*it))
            continue;
        if (inFolders(*it)) {
            ++rows;
            last = it + 1;
        } else if (it->exact) {
            ++rows;
        } else if (!opened(*it)) {
            break; // the rest
        }
    }
    std::stable_partition(begin, last, [&](const SearchResult& r) { return !onlyRecent(r); });
}

// #141: index roots use UNC paths, while Explorer can hand us a mapped
// letter. Resolve before matching, grouping and merging disk/index rows.
// One lookup per letter per request, on the search worker; never per result
// or on the GUI thread, and no cache that survives a remapped drive.
SearchEngine::Request resolveMappedPaths(SearchEngine::Request request)
{
    std::array<std::optional<QString>, 26> roots;
    const auto resolve = [&](const QString& path) -> QString {
        if (path.size() < 2 || path[1] != u':' || (path.size() > 2 && path[2] != u'\\'))
            return path;
        const auto letter = path[0].toUpper().unicode();
        if (letter < u'A' || letter > u'Z')
            return path;
        auto& root = roots[letter - u'A'];
        if (!root)
            root = QString::fromStdWString(unc::fromMappedDrive(path.left(2).toStdWString()));
        return root->isEmpty() ? path : *root + path.mid(2);
    };
    request.currentFolder = resolve(pathtext::pathFromText(request.currentFolder));
    if (!request.regex) {
        const auto typed = pathtext::splitTyped(request.text);
        const QString folder = resolve(typed.folder);
        if (folder != typed.folder)
            request.text = (folder.endsWith(u'\\') ? folder : folder + u'\\') + typed.name;
    }
    for (QString& folder : request.folders)
        folder = resolve(pathtext::pathFromText(folder));
    for (QString& folder : request.typeFolders)
        folder = resolve(pathtext::pathFromText(folder));
    for (QString& folder : request.preferredFolders)
        folder = resolve(pathtext::pathFromText(folder));
    for (QString& folder : request.newestFolders)
        folder = resolve(pathtext::pathFromText(folder));
    QSet<QString> seen;
    QStringList history;
    history.reserve(request.history.size());
    for (const QString& path : request.history) {
        const QString resolved = resolve(path);
        const QString key = pathtext::pathKey(resolved);
        if (!seen.contains(key)) {
            seen.insert(key);
            history.append(resolved);
        }
    }
    request.history = std::move(history);
    return request;
}

// SearchResults in the order the engine puts index hits in (RankBy, SortOrder),
// for rows that do not come from the index: a typed folder's contents, listed
// from disk (#44). The kinds apart as asked (arrange) unless the list is one
// (the panel, `browse`). A tie compares equal: a stable sort keeps what came.
class ResultOrder {
public:
    explicit ResultOrder(const SearchEngine::Request& request)
        : m_key(request.order.key == SortKey::Rank ? SortKey::Modified : request.order.key)
        , m_descending(request.order.key == SortKey::Rank ? request.rankBy == RankBy::Newest : request.order.descending)
        , m_apart(!request.browse && request.kindOrder != KindOrder::Mixed)
        , m_foldersFirst(request.kindOrder == KindOrder::FoldersFirst)
    {
    }

    bool operator()(const SearchResult& a, const SearchResult& b) const
    {
        if (m_apart && a.isDir != b.isDir)
            return a.isDir == m_foldersFirst;
        switch (m_key) {
        case SortKey::Created:
        case SortKey::Folder:
        case SortKey::Source:
            return resultColumnLess(a, b, {m_key, m_descending});
        case SortKey::Modified: // a time not known last either way
            if (a.modified != b.modified && (a.modified == 0 || b.modified == 0))
                return b.modified == 0;
            return a.modified != b.modified && (m_descending ? a.modified > b.modified : a.modified < b.modified);
        case SortKey::Size: // a size not known, and every folder, last either way
            if (a.size != b.size && (a.size < 0 || b.size < 0))
                return b.size < 0;
            return a.size != b.size && (m_descending ? a.size > b.size : a.size < b.size);
        case SortKey::Name:
            return directed(compareNames(a.name, b.name));
        case SortKey::Path: {
            const int c = compareNames(folderOf(a), folderOf(b));
            return directed(c != 0 ? c : compareNames(a.name, b.name));
        }
        case SortKey::Type: {
            const int c = compareNames(extensionOf(a), extensionOf(b));
            return directed(c != 0 ? c : compareNames(a.name, b.name));
        }
        case SortKey::Rank:
            break;
        }
        return false;
    }

private:
    bool directed(int c) const { return m_descending ? c > 0 : c < 0; }

    // As the index compares names: bytes of the WTF-8, ASCII case aside.
    static int compareNames(const QString& a, const QString& b)
    {
        return compareNames(wtf8::fromUtf16(wtf8::view(a)), wtf8::fromUtf16(wtf8::view(b)));
    }
    static int compareNames(const std::string& a, const std::string& b)
    {
        const std::size_t n = std::min(a.size(), b.size());
        for (std::size_t i = 0; i < n; ++i) {
            const unsigned char x = text::fold(a[i]);
            const unsigned char y = text::fold(b[i]);
            if (x != y)
                return x < y ? -1 : 1;
        }
        return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
    }
    static QString folderOf(const SearchResult& r) { return r.path.left(std::max<qsizetype>(0, r.path.size() - r.name.size())); }
    static QString extensionOf(const SearchResult& r)
    {
        if (r.isDir)
            return {};
        const std::string name = wtf8::fromUtf16(wtf8::view(r.name));
        return QString::fromUtf8(name.substr(name.size() - extensionLength(name, false)));
    }

    SortKey m_key;
    bool m_descending;
    bool m_apart;
    bool m_foldersFirst;
};

constexpr qsizetype kFavoritesPromoted = 5; // of those that match, the first put first
constexpr qsizetype kFavoriteGroupPromoted = 24; // when searching by a group's name

void markFavorite(SearchResult& r, const Favorite& f, const FavoriteGroupList* groups = nullptr)
{
    r.favorite = true;
    r.favoriteKeyword = f.keyword;
    r.favoriteGroup = groups && !f.group.isEmpty() ? favoriteGroupName(*groups, f.group) : QString();
}

// Favorites' rows as things are now, in their order: their app or place, or
// what is at their path (asked of the disk as recent items are). One known
// to be gone is there all the same, `missing`; one that cannot be told yet
// (the apps or places not read yet) is left out. On a share that cannot be
// reached now: `offline`, the disk not asked.
SearchResults favoriteRows(const QList<const Favorite*>& favorites, const AppList& apps, const PlaceList& places,
    RecentOnDisk& onDisk, const IndexService* index, QStringView typed = {}, const FavoriteGroupList* groups = nullptr)
{
    std::vector<std::optional<SearchResult>> rows(static_cast<std::size_t>(favorites.size()));
    QStringList paths;
    std::vector<std::size_t> asked;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Favorite& f = *favorites[static_cast<qsizetype>(i)];
        SearchResult r = favoriteResult(f, &apps, &places, typed, groups);
        if (r.missing && ((f.kind == Favorite::Kind::App && apps.empty())
            || (f.kind == Favorite::Kind::Place && !windowsPlacesRead(places))))
            continue; // its catalog has not been read yet
        if (f.isFileOrFolder()) {
            const std::wstring wide = r.path.toStdWString();
            const std::wstring share = r.path.startsWith(u"\\\\") ? wide : unc::fromMappedDrive(wide);
            if (index && !share.empty() && index->shares().offline(share)) {
                r.offline = true;
            } else {
                paths.push_back(f.path);
                asked.push_back(i);
            }
        }
        rows[i] = std::move(r);
    }
    std::vector<bool> known;
    const auto found = onDisk.look(paths, &known);
    const auto snap = index ? index->index() : nullptr;
    for (std::size_t k = 0; k < asked.size(); ++k) {
        SearchResult& r = *rows[asked[k]];
        if (found[k]) {
            r.isDir = found[k]->isDir;
            r.modified = found[k]->modified;
            if (r.isDir && r.icon.isEmpty() && !r.path.startsWith(u"\\\\")) {
                QString iconSpec;
                if (snap) {
                    const auto lock = snap->readLock();
                    if (const EntryId id = snap->findPath(QDir::toNativeSeparators(r.path).toStdWString());
                        id != kNoEntry && snap->scan(id).isDir() && !snap->scan(id).isDeleted()) {
                        if (const std::string_view icon = snap->folderIcon(id); !icon.empty())
                            iconSpec = wtf8::toQString(icon);
                    }
                }
                if (iconSpec.isEmpty())
                    iconSpec = shellname::folderIcon(r.path);
                r.icon = std::move(iconSpec);
            }
        } else if (known[k]) {
            r.missing = true;
        }
    }
    SearchResults out;
    for (std::optional<SearchResult>& r : rows) {
        if (r)
            out.push_back(std::move(*r));
    }
    return out;
}

bool currentFolderFirst(const SearchEngine::Request& request)
{
    return !request.currentFolder.isEmpty() && !request.currentFolderOnly && !request.currentFolderLevel;
}

// Whether the words are read as anywhere: nothing typed in a folder's window,
// or typed in Win顺's own box beside one with its rows first (Request::ownBox).
bool wordsAsAnywhere(const SearchEngine::Request& request)
{
    return request.currentFolder.isEmpty() || (request.ownBox && currentFolderFirst(request));
}

qsizetype favoriteKeywordForSearch(const SearchEngine::Request& request, bool keywords)
{
    const auto& favorites = request.favorites;
    if (!request.commandPath.isEmpty())
        return indexOfFavorite(favorites, request.commandPath);
    if (keywords) {
        const qsizetype command = typedCommandKeyword(favorites, request.text);
        return command >= 0 ? command : typedFavoriteKeyword(favorites, request.text);
    }

    // Typing in a file manager (#867): only a complete folder shortcut
    // may precede local names. Never launch a command or leave a restricted search.
    if (!currentFolderFirst(request) || request.regex || !request.typeFolders.isEmpty()
        || !request.conditions.isEmpty() || !request.folders.isEmpty() || request.filter.any())
        return -1;
    const qsizetype at = typedFavoriteKeyword(favorites, request.text);
    return at >= 0 && favorites[at].kind == Favorite::Kind::Folder ? at : -1;
}

// What was chosen before puts a row first; one only guessed (`guesses`: fuzzy
// always on, the letters found in order and no more) by having been chosen
// for this text or one like it, not by how much it is used: System Informer,
// opened daily, is not what "tim" asks for.
bool learnedFor(const History::Affinity& affinity, const SearchResult& r, bool guesses) noexcept
{
    return affinity.learned() && (!guesses || !r.fuzzy || affinity.group < 3);
}

// Favorites among the matches: marked; one whose keyword is all that was
// typed on top (below a web shortcut's typed keyword); with `promote`, the
// first few that match (in their order) put first, those the index does not
// hold (a folder left out of it) looked for on disk; with `types` (a type
// chosen), only files of it. With `guesses`, `typed` is the matcher that
// does not guess: a favorite only guessed is marked and stays where it is.
// Adds to `total` what it adds.
void promoteFavorites(SearchResults& results, qint64& total, const SearchEngine::Request& request,
    const NameMatcher& matcher, const NameMatcher& typed, bool guesses, bool promote, bool learnedFirst, const AppList& apps, const PlaceList& places, RecentOnDisk& onDisk,
    const IndexService* index, const std::vector<std::string>& types)
{
    const FavoriteList& favorites = request.favorites;
    if (favorites.isEmpty())
        return;
    const FavoriteGroupList& groups = request.favoriteGroups;
    const auto nameMatches = [&](const QString& name) { return matcher.matchName(wtf8::fromUtf16(wtf8::view(name))) >= 0; };
    for (SearchResult& r : results) {
        const qsizetype i = r.isPlugin() ? -1 : indexOfRow(favorites, r);
        if (i < 0)
            continue;
        markFavorite(r, favorites[i], &groups);
        if (nameMatches(favorites[i].name))
            r.name = favorites[i].name; // its user's name for it, when that is what was typed
    }

    QList<const Favorite*> wanted;
    const bool keywords = wordsAsAnywhere(request) && request.typeFolders.isEmpty();
    const qsizetype keyword = favoriteKeywordForSearch(request, keywords);
    if (keyword >= 0 && favoriteShown(request.scope, favorites[keyword], types))
        wanted.push_back(&favorites[keyword]);
    const bool keyed = !wanted.isEmpty();
    // A keyword being typed ("cm" of "cmda", GitHub #313) finds its favorite
    // as its name does: what was opened so then comes first the next time
    // (learnedFirst), the keyword not typed out again.
    const QStringView text = QStringView(request.text).trimmed();
    const auto keywordStarts = [&](const Favorite& f) {
        return keywords && !request.regex && !text.isEmpty() && f.keyword.size() > text.size()
            && f.keyword.startsWith(text, Qt::CaseInsensitive);
    };
    const auto typedName = [&](const QString& name) { return typed.matchName(wtf8::fromUtf16(wtf8::view(name))) >= 0; };
    QList<const Favorite*> groupWanted;
    const qsizetype directLimit = kFavoritesPromoted + (keyed ? 1 : 0);
    for (qsizetype i = 0; promote && i < favorites.size(); ++i) {
        const Favorite& f = favorites[i];
        if (i == keyword || !favoriteShown(request.scope, f, types))
            continue;
        const bool found = std::any_of(results.cbegin(), results.cend(), [&](const SearchResult& r) {
            return r.favorite && !(guesses && r.fuzzy) && pathtext::samePath(r.path, f.path);
        });
        const bool direct = found || typedName(f.name) || keywordStarts(f)
            || (f.isFileOrFolder() && typed.matchPath(f.path, f.kind == Favorite::Kind::Folder) >= 0);
        if (direct) {
            if (wanted.size() < directLimit)
                wanted.push_back(&f);
            continue;
        }
        if (!f.group.isEmpty() && groupWanted.size() < kFavoriteGroupPromoted) {
            const QString groupName = favoriteGroupName(groups, f.group);
            if (!groupName.isEmpty() && typedName(groupName))
                groupWanted.push_back(&f);
        }
    }
    for (const Favorite* f : std::as_const(groupWanted))
        wanted.push_back(f);
    if (wanted.isEmpty())
        return;

    // Those found taken out as they are, the others asked of the disk.
    SearchResults rows;
    QList<const Favorite*> unfound;
    std::vector<qsizetype> unfoundAt;
    for (const Favorite* f : std::as_const(wanted)) {
        const auto it = std::find_if(results.begin(), results.end(),
            [&](const SearchResult& r) { return r.favorite && pathtext::samePath(r.path, f->path); });
        if (it != results.end()) {
            rows.push_back(std::move(*it));
            results.erase(it);
            --total;
        } else {
            unfound.push_back(f);
            unfoundAt.push_back(rows.size());
            rows.push_back({});
        }
    }
    const SearchResults looked = favoriteRows(unfound, apps, places, onDisk, index,
        request.commandPath.isEmpty() ? request.text : request.commandText, &groups);
    SearchResults put;
    for (qsizetype i = 0, k = 0; i < rows.size(); ++i) {
        if (k < std::ssize(unfoundAt) && unfoundAt[static_cast<std::size_t>(k)] == i) {
            const QString& path = unfound[k++]->path;
            const auto it = std::find_if(looked.cbegin(), looked.cend(), [&](const SearchResult& r) { return r.path == path; });
            if (it != looked.cend())
                put.push_back(*it);
            continue;
        }
        put.push_back(std::move(rows[i]));
    }
    if (keyed && !put.isEmpty() && put.first().path.compare(favorites[keyword].path, Qt::CaseInsensitive) == 0) {
        put.first().score = kTypedKeywordScore; // as a web keyword's row: nothing a plugin pushes goes above it
        put.first().exact = true;
        put.first().elsewhere = false; // an existing hit moved above local rows must not bring the Elsewhere heading
    }
    // A page kept is listed once, as its favorite: its site's row found by the
    // same words goes (a keyword typed keeps its row, and its suggestions).
    total -= results.removeIf([&](const SearchResult& r) {
        const qsizetype kept = r.isWeb() && r.score != kTypedKeywordScore ? indexOfRow(favorites, r) : -1;
        return kept >= 0 && std::any_of(put.cbegin(), put.cend(), [&](const SearchResult& listed) {
            return listed.path == favorites[kept].path;
        });
    });
    total += put.size();
    // Below a web shortcut's keyword typed (the same word cannot be both; one typed with words can).
    const qsizetype at = !results.isEmpty() && results.first().isWeb() && results.first().score == kTypedKeywordScore ? 1 : 0;
    for (qsizetype i = 0; i < put.size(); ++i)
        results.insert(at + i, std::move(put[i]));
    if (learnedFirst) {
        // A favorite is a useful default, not a permanent pin above actual
        // choices (GitHub #161). Reuse the same decaying affinity as search;
        // explicit keywords and switch commands remain deliberate actions.
        std::stable_sort(results.begin(), results.end(), [&](const SearchResult& a, const SearchResult& b) {
            const bool aExplicit = a.score == kTypedKeywordScore;
            const bool bExplicit = b.score == kTypedKeywordScore;
            if (aExplicit || bExplicit)
                return aExplicit && !bExplicit;
            const auto aa = History::affinity(request.historyAffinity, a.path);
            const auto ba = History::affinity(request.historyAffinity, b.path);
            // Guessed switches must keep their conservative placement.
            const bool aLearned = learnedFor(aa, a, guesses) && (a.switchId.isEmpty() || a.recent);
            const bool bLearned = learnedFor(ba, b, guesses) && (b.switchId.isEmpty() || b.recent);
            if (aLearned != bLearned)
                return aLearned;
            if (!aLearned)
                return false;
            if (aa.group != ba.group)
                return aa.group < ba.group;
            if (aa.preferenceWeight() != ba.preferenceWeight())
                return aa.preferenceWeight() > ba.preferenceWeight();
            return aa.last > ba.last;
        });
    }
    if (results.size() > request.limit)
        results.resize(request.limit);
}

} // namespace

SearchResult appResult(const AppInfo& app, bool recent, int otherName)
{
    return fromApp(app, recent, otherName);
}

SearchResult favoriteResult(const Favorite& f, const AppList* apps, const PlaceList* places, QStringView typed,
    const FavoriteGroupList* groups)
{
    SearchResult r;
    switch (f.kind) {
    case Favorite::Kind::Folder:
    case Favorite::Kind::File:
        r.path = f.path;
        r.isDir = f.kind == Favorite::Kind::Folder;
        break;
    case Favorite::Kind::Command:
        r.path = f.path;
        r.app = AppKind::Tool;
        r.target = f.command;
        r.workingDirectory = f.workingDirectory;
        r.silent = f.silent;
        r.runAsAdmin = f.runAsAdmin;
        r.icon = f.icon;
        r.words = commandWords(f, typed);
        break;
    case Favorite::Kind::Plugin:
        r = pluginFavoriteRow(f);
        break;
    case Favorite::Kind::App:
        if (const AppInfo* app = apps ? findApp(*apps, f.path) : nullptr)
            r = fromApp(*app, false);
        else if (f.isPortableApp())
            r = {.path = f.path, .app = AppKind::Desktop, .elevatable = true, .target = f.path};
        else
            r = {.path = f.path, .missing = true, .app = AppKind::Desktop};
        break;
    case Favorite::Kind::Place:
        if (const PlaceInfo* place = places ? findPlace(*places, f.path) : nullptr)
            r = fromPlace(*place, false);
        else
            r = {.path = f.path, .missing = true, .app = AppKind::Tool};
        break;
    }
    r.name = f.name;
    markFavorite(r, f, groups);
    return r;
}

bool rankedBefore(const SearchResult& a, const SearchResult& b, RankBy by) noexcept
{
    if (by != RankBy::Match) {
        // Dated more than a day ahead: ordered as not known (sortTime).
        const FileTime until = trustedUntil();
        const FileTime ta = sortTime(a.modified, until);
        const FileTime tb = sortTime(b.modified, until);
        if (ta != tb) {
            if (ta == 0 || tb == 0)
                return tb == 0;
            return by == RankBy::Newest ? ta > tb : ta < tb;
        }
    }
    return a.relevance > b.relevance;
}

SearchEngine::SearchEngine(IndexService* index, AppCatalog* apps, SystemCatalog* places, QObject* parent)
    : QObject(parent)
    , m_index(index)
    , m_apps(apps)
    , m_places(places)
    , m_onDisk(std::make_unique<RecentOnDisk>())
    , m_slowReads(qEnvironmentVariableIntValue("WINSHUN_SLOW_READS"))
{
    qRegisterMetaType<ws::SearchResults>();
    qRegisterMetaType<ws::ContentLeftOut>();
    qRegisterMetaType<ws::ContentScope>();
    qRegisterMetaType<ws::NameLeftOut>();
    qRegisterMetaType<ws::NameTypeCounts>();
    qRegisterMetaType<ws::LeftOutDrives>();
}

SearchEngine::~SearchEngine()
{
    {
        std::lock_guard lock(m_mutex);
        m_destroying = true;
        for (std::optional<Job>& pending : m_pending)
            pending.reset();
        m_drivesFor.reset();
        leaveBehind(std::chrono::steady_clock::now());
        m_latest.store(~quint64 {0}); // marks any running job stale
        m_latestNames.store(0);
    }
    for (std::jthread* worker : {&m_nameWorker, &m_scanWorker, &m_drivesWorker})
        worker->request_stop();
    m_cv.notify_all();
    for (std::jthread* worker : {&m_nameWorker, &m_scanWorker, &m_drivesWorker}) {
        if (worker->joinable())
            worker->join();
    }
}

std::atomic<int> SearchEngine::s_namesRunning {0};
std::atomic<int> SearchEngine::s_scansRunning {0};

DocExtractor& SearchEngine::documents()
{
    std::call_once(m_docsOnce, [this] {
        m_documents = std::make_unique<DocExtractor>(4, DocExtractor::Priority::Normal);
    });
    return *m_documents;
}

void SearchEngine::ensureWorkerLocked(Lane lane)
{
    if (m_destroying)
        return;
    std::jthread& slot = (lane == Lane::Scans) ? m_scanWorker : m_nameWorker;
    if (!slot.joinable()) {
        slot = std::jthread([this, lane](std::stop_token stop) {
            try {
                workerLoop(stop, lane);
            } catch (...) {
            }
        });
    }
}

void SearchEngine::ensureDrivesWorkerLocked()
{
    if (m_destroying || m_drivesWorker.joinable())
        return;
    m_drivesWorker = std::jthread([this](std::stop_token stop) {
        try {
            drivesLoop(stop);
        } catch (...) {
        }
    });
}

WorkerPool& SearchEngine::scanPool()
{
    if (!m_scanPool) // the scans thread only
        m_scanPool = std::make_unique<WorkerPool>(WorkerPool::defaultThreadCount());
    return *m_scanPool;
}

quint64 SearchEngine::submit(Request request)
{
    std::lock_guard lock(m_mutex);
    const quint64 id = ++m_counter;
    const auto now = std::chrono::steady_clock::now();
    const Lane lane = laneOf(request);
    leaveBehind(now);
    m_latest.store(id);
    if ((lane == Lane::Names && request.nameSet == NameSet::Shown)
        || (lane == Lane::Scans && request.scope == Scope::Content && !request.contentIndexedOnly
            && request.contentSet == ContentSet::Listed)) {
        m_latestNames.store(id);
    }
    for (std::optional<Job>& pending : m_pending)
        pending.reset(); // one waiting on the other lane is old now too
    m_pending[static_cast<std::size_t>(lane)] = Job {id, std::move(request), now};
    ensureWorkerLocked(lane);
    m_cv.notify_all();
    return id;
}

void SearchEngine::cancel()
{
    std::lock_guard lock(m_mutex);
    leaveBehind(std::chrono::steady_clock::now());
    m_latest.store(++m_counter);
    m_latestNames.store(0);
    for (std::optional<Job>& pending : m_pending)
        pending.reset();
    m_drivesFor.reset();
}

void SearchEngine::leaveBehind(std::chrono::steady_clock::time_point now)
{
    static_assert(std::is_same_v<std::chrono::steady_clock::rep, std::int64_t>); // m_scanLeftBehindAt holds its ticks
    if (m_scanRunning != 0 && m_scanRunning == m_latest.load())
        m_scanLeftBehindAt.store(now.time_since_epoch().count());
}

void SearchEngine::workerLoop(std::stop_token stop, Lane lane)
{
    std::optional<Job>& pending = m_pending[static_cast<std::size_t>(lane)];
    const bool scans = lane == Lane::Scans;
    for (;;) {
        Job job;
        {
            std::unique_lock lock(m_mutex);
            if (scans)
                m_scanRunning = 0;
            if (!m_cv.wait(lock, stop, [&] { return pending.has_value(); }))
                return;
            job = std::move(*pending);
            pending.reset();
            if (scans)
                m_scanRunning = job.id;
        }
        if (isStale(job.id))
            continue;
        std::atomic<int>& running = scans ? s_scansRunning : s_namesRunning;
        running.fetch_add(1, std::memory_order_relaxed);
        const auto done = qScopeGuard([&] { running.fetch_sub(1, std::memory_order_relaxed); });
        if (!scans)
            runNameSearch(job);
        else if (job.request.scope == Scope::Content)
            runContentSearch(job);
        else
            runDriveWalk(job);
    }
}

void SearchEngine::drivesLoop(std::stop_token stop)
{
    // Told for the newest name search only, even when a content scan came
    // after it (全部): the launcher keeps the drives of the names' request.
    const auto current = [this](quint64 id) { return m_latestNames.load(std::memory_order_relaxed) == id; };
    for (;;) {
        quint64 id = 0;
        {
            std::unique_lock lock(m_mutex);
            if (!m_cv.wait(lock, stop, [this] { return m_drivesFor.has_value(); }))
                return;
            id = *std::exchange(m_drivesFor, std::nullopt);
        }
        if (!current(id))
            continue;
        const LeftOutDrives drives = unindexedDrives(); // told even when there are none: one unplugged goes
        if (current(id))
            emit leftOutDrives(id, drives);
    }
}

void SearchEngine::runNameSearch(const Job& job)
{
    QElapsedTimer timer;
    timer.start();
    Request request = resolveMappedPaths(job.request);
    const ParsedQuery query = parseQuery(request.text, request.regex);
    if (!query.error.isEmpty() && !typedKeyword(request.web, request.text)) {
        emit resultsReady(job.id, {}, 0, 0);
        return;
    }
    SearchResults results;
    qint64 total = 0;
    const auto apps = appsOf(m_apps);
    const auto places = placesOf(m_places);

    // For the log, when it takes long.
    using Clock = std::chrono::steady_clock;
    const auto began = Clock::now();
    const auto onDiskBefore = m_onDisk->waited();
    const WorkerPool::Waits poolBefore = WorkerPool::waits();
    const DWORD faultsBefore = pageFaults();
    Clock::duration lockWait {};
    Clock::duration names {};
    Clock::duration alike {}; // the names that sound the same (homophoneQueries)
    Clock::duration windowsTime {}; // the open windows (request.openWindows)
    const char* phase = "starting"; // where it was when it ended (left behind: where it noticed)
    // From its request on, 300 ms or more (the list is dimmed after 250 ms),
    // left behind by a newer request too: said in the log, with what it
    // waited for and where its time went, and how short of memory Windows
    // was: memory read back from the disk shows as page faults by the
    // thousand (GitHub #471). No words, no paths.
    const auto slowLog = qScopeGuard([&] {
        const auto end = Clock::now();
        if (end - job.submitted < std::chrono::milliseconds(300))
            return;
        const auto ms = [](Clock::duration d) {
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(d).count());
        };
        const WorkerPool::Waits pool = WorkerPool::waits();
        const auto onDisk = m_onDisk->waited() - onDiskBefore;
        const auto rest = end - began - lockWait - names - onDisk - alike - windowsTime;
        qWarning("WinShun: a name search took %lld ms%s (%lld queued behind the one before, %lld for the index, "
                 "%lld finding names, %lld asking the disk about recent items and favorites, %lld names that sound the "
                 "same, %lld listing the open windows, %lld the rest; its parallel loops waited %lld for their turn and "
                 "%lld for the pool's threads; ended at: %s; running now in all of WinShun: %d name searches, %d content scans; "
                 "Windows' memory %d%% in use, %lu page faults in all of WinShun meanwhile)",
            ms(end - job.submitted), isStale(job.id) ? ", left behind by a newer request" : "", ms(began - job.submitted),
            ms(lockWait), ms(names), ms(onDisk), ms(alike), ms(windowsTime), std::max(0LL, ms(rest)),
            ms(pool.forTurn - poolBefore.forTurn), ms(pool.forThreads - poolBefore.forThreads), phase,
            s_namesRunning.load(std::memory_order_relaxed), s_scansRunning.load(std::memory_order_relaxed), memoryLoad(),
            static_cast<unsigned long>(pageFaults() - faultsBefore));
    });

    const bool foldersOnly = request.scope == Scope::Folders;
    // 文件 with a type chosen: only its files, whatever is typed or listed.
    const std::vector<std::string> types = foldersOnly ? std::vector<std::string>() : foldedExtensions(request.extensions);
    const Hidden hidden = hiddenOf(request, query, types, m_index ? m_index->hiddenFolders() : nullptr); // skipped, and not asked for
    // Narrowed by when, how large or where (the panel's filters, size: and
    // dm: typed): files and folders alone, in the index's own terms. Nothing
    // typed in the panel lists them all the same (browse).
    const bool filtered = request.filter.any() || !request.folders.isEmpty() || !request.typeFolders.isEmpty() || query.hasFilters();
    const bool listing = filtered || (request.browse && query.isEmpty());
    NameLeftOut leftOut;
    // The matches by kind (Request::countTypes), told after the results: what
    // the search counted on its way, or a pass of its own still to run.
    std::optional<TypeCounts> kindCounts;
    std::function<std::optional<TypeCounts>()> countLater;
    if (request.nameSet == NameSet::Shown && query.isEmpty() && request.startList == StartList::Modified && !listing) {
        // The files written last (in 文件夹, the folders they are in), newest first.
        // A day ahead at most: later is a clock gone wrong, not new work.
        // In folders chosen for it, all that is new: no share for each.
        const bool chosen = !request.newestFolders.isEmpty();
        const auto most = [&](std::size_t share) { return chosen ? static_cast<std::size_t>(request.limit) : share; };
        NewestOptions options {.limit = static_cast<std::size_t>(request.limit),
            .folders = foldersOnly,
            .perFolder = most(kModifiedPerFolder),
            .perTree = most(kModifiedPerTree),
            .notAfter = trustedUntil(),
            .extensions = everyFile(types) ? std::vector<std::string>() : types, // files alone, whichever
            .excludedExtensions = hidden.types,
            .excludedFileNames = hidden.names,
            .hiddenFolders = hidden.folders};
        const auto index = m_index->index();
        phase = "waiting for the index";
        const auto lock = index->readLock();
        lockWait = Clock::now() - began;
        phase = "listing the newest files";
        for (const QString& folder : request.newestFolders) {
            const EntryId id = index->findPath(folder.toStdWString());
            options.within.push_back(id == kNoEntry ? kNoEntry - 1 : id);
        }
        std::ranges::sort(options.within);
        const NewestOutput out = newestFiles(*index, options, m_pool, [&] { return isStale(job.id); });
        if (out.cancelled || isStale(job.id))
            return;
        for (const NameHit& hit : out.hits) {
            SearchResult r = fromIndex(*index, hit.id);
            r.modified = hit.modified;
            results.push_back(std::move(r));
        }
        markRecent(results, request.history);
        total = results.size();
    } else if (request.nameSet == NameSet::Shown && query.isEmpty() && !listing) {
        phase = "listing the recent items";
        const int recentLimit = std::min(std::max(0, request.limit), std::clamp(request.recentItems, 1, 200));
        qsizetype next = 0;
        while (results.size() < recentLimit && next < request.history.size() && !isStale(job.id)) {
            std::vector<RecentItem> round;
            QStringList paths;
            while (next < request.history.size() && results.size() + std::ssize(round) < recentLimit) {
                const QString& path = request.history[next++];
                if (request.favoritesOnStart && indexOfFavorite(request.favorites, path) >= 0)
                    continue; // listed above them
                // A portable program (#505) is its path: its app's row while
                // apps are listed, under the name the user gave it; else the
                // file's, below.
                const AppInfo* app = request.scope == Scope::All && request.apps ? findApp(*apps, path) : nullptr;
                if (app || isAppLaunchPath(path)) {
                    if (app)
                        round.emplace_back(fromApp(*app, true));
                    continue;
                }
                if (isPlacePath(path)) {
                    const PlaceInfo* place = request.scope == Scope::All && request.places ? findPlace(*places, path) : nullptr;
                    // A switch is never listed here: Enter on the first row as
                    // the window opens would flip it back (pinnedPlaces).
                    if (place && place->switchId.isEmpty())
                        round.emplace_back(fromPlace(*place, true));
                    continue;
                }
                if (path.startsWith(u"winshun-command:")) {
                    // A favorite's command run from here (GitHub #313): no
                    // file to ask the disk about. One removed since is gone.
                    const qsizetype at = indexOfFavorite(request.favorites, path);
                    if (at >= 0 && favoriteShown(request.scope, request.favorites[at], types)) {
                        SearchResults rows = favoriteRows({&request.favorites[at]}, *apps, *places, *m_onDisk, m_index,
                            {}, &request.favoriteGroups);
                        if (!rows.isEmpty()) {
                            rows.first().recent = true;
                            round.emplace_back(std::move(rows.first()));
                        }
                    }
                    continue;
                }
                // Ask disk unless neither a file nor a folder at this path could pass.
                if (!ofType(path, false, types, hidden) && !ofType(path, true, types, hidden))
                    continue;
                round.emplace_back(path);
                paths.push_back(path);
            }
            const auto found = m_onDisk->look(paths);
            std::size_t k = 0;
            for (RecentItem& item : round) {
                if (auto* r = std::get_if<SearchResult>(&item)) {
                    results.push_back(std::move(*r));
                    continue;
                }
                const std::optional<RecentOnDisk::Item>& there = found[k++];
                if (there && (!foldersOnly || there->isDir)
                    && ofType(std::get<QString>(item), there->isDir, types, hidden))
                    results.push_back(fromDisk(std::get<QString>(item), *there));
            }
        }
        total = results.size();
    } else {
        const PreferredTypes preferred(foldedExtensions(request.preferredTypes)); // searchNames: by match only
        const auto index = m_index->index();
        const RankBy rankBy = request.rankBy;
        // A path typed or pasted ("C:\Users\me\Tencent Files\x"): what that
        // folder holds and is so named, from the disk as Explorer lists it,
        // then what lies deeper in it and is so named, from the index. Typed
        // in a folder's window (Request::currentFolder, GitHub #110), the
        // same for its words, then what is so named elsewhere (insideFirst),
        // unless only that folder is asked for.
        const bool typedIn = !request.currentFolder.isEmpty();
        const bool levelOnly = typedIn && request.currentFolderLevel;
        const bool insideFirst = currentFolderFirst(request);
        const pathtext::TypedPath typedPath = typedIn
            ? pathtext::TypedPath {pathtext::pathFromText(request.currentFolder), request.text}
            : request.regex ? pathtext::TypedPath() : pathtext::splitTyped(request.text);

        // Explicitly searching inside a hidden folder (everythingCompat): show
        // its contents instead of hiding what the user specifically asked for.
        Hidden searchHidden = hidden;
        if (request.nameSet == NameSet::Shown && searchHidden.folders) {
            const bool typedHidden
                = !typedPath.folder.isEmpty() && !insideFirst && searchHidden.folders->hidesPath(typedPath.folder.toStdWString());
            const bool filteredHidden = !request.folders.isEmpty()
                && std::ranges::all_of(request.folders, [&](const QString& f) {
                    return searchHidden.folders->hidesPath(f.toStdWString());
                });
            if (typedHidden || filteredHidden)
                searchHidden.folders.reset();
        }
        const FuzzyMode effectiveFuzzy = request.regex ? FuzzyMode::Off : request.fuzzyMode;
        const bool autoFuzzyNow = effectiveFuzzy == FuzzyMode::On;
        // A share may be indexed at a subfolder: its UNC prefix is a single
        // root entry, not a chain of ancestor names. Search the words alone
        // and constrain by the folder's identity, as for Explorer typing.
        const ParsedQuery named = withTypes(
            !typedIn && !typedPath.folder.isEmpty() ? parseQuery(typedPath.name) : query, types, searchHidden);
        const auto spelling = NameMatcher::spellingFor(request.matchChineseVariants);
        const NameMatcher matcher(named, autoFuzzyNow, spelling);
        // A path typed from some folder along the way ("tools/out/"); none in regex mode.
        const auto relative = [&] { return request.regex ? pathtext::RelativePath() : pathtext::splitRelative(request.text); };
        EntryFilter filter = request.filter;
        filter.merge(query.filter);
        std::vector<EntryId> typeFolders;
        std::vector<EntryId> preferredFolders;
        const NameSearchOptions::SkipMode skipMode = request.nameSet == NameSet::HiddenFolders
            ? NameSearchOptions::SkipMode::OnlyHiddenFolders
            : request.nameSet == NameSet::ExcludedFiles ? NameSearchOptions::SkipMode::OnlyExcludedFiles
                                                        : NameSearchOptions::SkipMode::Shown;
        EntryId insideFolder = kNoEntry;
        {
            phase = "waiting for the index";
            const auto lock = index->readLock();
            lockWait = Clock::now() - began;
            phase = "finding names";
            // The folders to look under, as the index has them (one not in
            // it finds nothing: a folder of its own that is not there).
            for (const QString& folder : request.folders) {
                const EntryId id = index->findPath(folder.toStdWString());
                filter.folders.push_back(id == kNoEntry ? kNoEntry - 1 : id);
            }
            const EntryId folder = typedPath.folder.isEmpty() ? kNoEntry : index->findPath(typedPath.folder.toStdWString());
            insideFolder = folder;
            // A typed path, or typing set to search only this folder: constrain
            // before choosing the top hits, including a share indexed at this
            // subfolder. A similarly named folder is a different place (#49).
            // This level only: the entry's parent is the folder itself, which
            // is also the whole of "under" for those names, so no ancestor walk.
            if (levelOnly)
                filter.directIn = folder == kNoEntry ? kNoEntry - 1 : folder;
            else if (!typedPath.folder.isEmpty() && (!typedIn || request.currentFolderOnly))
                filter.folders.push_back(folder == kNoEntry ? kNoEntry - 1 : folder);
            std::ranges::sort(filter.folders);
            for (const QString& path : request.typeFolders) {
                const EntryId id = index->findPath(path.toStdWString());
                typeFolders.push_back(id == kNoEntry ? kNoEntry - 1 : id);
            }
            std::ranges::sort(typeFolders);
            request.preferredFolders.removeIf([&](const QString& path) { // one not in it: as if not chosen
                const EntryId id = index->findPath(path.toStdWString());
                if (id != kNoEntry)
                    preferredFolders.push_back(id);
                return id == kNoEntry;
            });
            std::ranges::sort(preferredFolders);
            // Counted by kind too: in this very pass when no kind narrows it;
            // else in a pass of its own without the kind, once the results
            // are out (they never wait for the numbers).
            TypeTally tally;
            const bool counting = !request.countTypes.isEmpty() && skipMode == NameSearchOptions::SkipMode::Shown
                && !query.isEmpty();
            if (counting) {
                for (const Request::CountType& type : request.countTypes) {
                    TypeTally::Type kind {.extensions = foldedExtensions(type.extensions)};
                    for (const QString& path : type.folders) {
                        const EntryId id = index->findPath(path.toStdWString());
                        kind.folders.push_back(id == kNoEntry ? kNoEntry - 1 : id);
                    }
                    std::ranges::sort(kind.folders);
                    tally.types.push_back(std::move(kind));
                }
            }
            const bool countNow = counting && types.empty() && typeFolders.empty() && !foldersOnly;
            // Nothing typed and no folder chosen: Win顺's own files are not listed.
            const OwnFolders unasked = query.isEmpty() && filter.folders.empty() && typeFolders.empty()
                ? m_index->contentIndexer()->options().unread
                : OwnFolders {};
            NameSearchOptions options {.limit = static_cast<std::size_t>(request.limit),
                .foldersOnly = foldersOnly,
                .rankBy = rankBy,
                .kindsApart = kindsApart(request),
                .filter = filter,
                .typeFolders = typeFolders,
                .insideFirst = insideFirst ? folder : kNoEntry, // one not in the index: everything is elsewhere
                .order = request.order,
                .trustedUntil = trustedUntil(),
                .recencyNow = rankBy == RankBy::Match && request.order.key == SortKey::Rank ? currentFileTime() : FileTime {0},
                .preferred = preferred,
                .preferredFolders = preferredFolders,
                .skipMode = skipMode,
                .tally = countNow ? &tally : nullptr,
                .leaveOut = unasked.data.empty() ? nullptr : &unasked};
            NameSearchOutput out = searchNames(*index, matcher, options, m_pool, [&] { return isStale(job.id); });
            if (countNow && !out.cancelled) {
                kindCounts = out.typeCounts;
            } else if (counting) {
                // The same words, bounds and skipped files, without the kind.
                ParsedQuery words = !typedIn && !typedPath.folder.isEmpty() ? parseQuery(typedPath.name) : query;
                countLater = [this, index, id = job.id, autoFuzzyNow, spelling, filter, tally = std::move(tally),
                                 words = withTypes(std::move(words), {}, searchHidden)]() -> std::optional<TypeCounts> {
                    const auto lock = index->readLock();
                    const NameMatcher all(words, autoFuzzyNow, spelling);
                    const NameSearchOptions count {.limit = 1, .filter = filter, .tally = &tally, .countOnly = true};
                    const NameSearchOutput out = searchNames(*index, all, count, m_pool, [&] { return isStale(id); });
                    return out.cancelled ? std::nullopt : std::optional<TypeCounts>(out.typeCounts);
                };
            }
            names = Clock::now() - began - lockWait;
            if (out.cancelled || isStale(job.id))
                return;
            total = static_cast<qint64>(out.totalMatches);
            const auto capped = [](std::size_t n) {
                return static_cast<int>(std::min<std::size_t>(n, static_cast<std::size_t>(std::numeric_limits<int>::max())));
            };
            leftOut.hiddenFolders = capped(out.hiddenFolderMatches);
            leftOut.excludedFiles = capped(out.excludedFileMatches);
            // Keep the exact-folder boundary when other folder filters are
            // present too. A folder absent from the index has only the disk
            // listing below, never a similarly named folder's hits (#49).
            UnderFolder under(*index, folder);
            if (!typedIn && !typedPath.folder.isEmpty())
                total -= static_cast<qint64>(std::erase_if(out.hits, [&](const NameHit& hit) { return !under(hit.id); }));
            results = fromHits(*index, out.hits, insideFirst, m_pool);
        }
        phase = "putting recent items first";
        const bool queryHasFilters = query.hasFilters();
        arrange(results, request, matcher, rankBy, *m_onDisk, typedPath.folder, queryHasFilters, preferred);
        if (request.nameSet != NameSet::Shown) {
            markOfflineShares(results, *m_index);
            phase = "done";
            if (!isStale(job.id)) {
                if (!results.isEmpty())
                    emit driveResults(job.id, results);
                emit driveProgress(job.id, static_cast<int>(results.size()), true);
            }
            return;
        }
        phase = "apps, places, typed paths, favorites";

        // Typed in a folder's window, words that are a path from it ("合同\20"
        // in D:\Work, GitHub #454): the disk lists the folder they lead to, as
        // the box completes them (navigation::typedIn), the index's rows still
        // the window folder's. Other words ("报告", "*.pdf"): that folder's.
        const pathtext::TypedPath listedPath = [&] {
            if (!typedIn || request.regex || !(request.text.contains(u'\\') || request.text.contains(u'/')))
                return typedPath;
            const QString& folder = typedPath.folder;
            pathtext::TypedPath from = pathtext::splitTyped((folder.endsWith(u'\\') ? folder : folder + u'\\') + request.text);
            return from.folder.isEmpty() ? typedPath : from;
        }();
        // A network folder is listed only when its server answers: one that
        // is not there would hold the search up for the half minute Windows
        // waits. Known to be away (a share searched), or not answering now
        // (Windows asked, on a server it got to where the probe did not:
        // GitHub #116).
        const auto listable = [&] {
            const std::wstring folder = listedPath.folder.toStdWString();
            return !unc::isUnc(folder) || (!m_index->shares().offline(folder) && share::answersNow(folder, false));
        };
        if (!listedPath.folder.isEmpty() && !filtered && listable()) {
            // Typed in a folder's window: with the rows in the folder, before
            // the others (arrange), which wait meanwhile.
            SearchResults outside;
            if (insideFirst) {
                const auto split = std::ranges::find_if(results, [](const SearchResult& r) { return r.elsewhere; });
                outside = SearchResults(std::make_move_iterator(split), std::make_move_iterator(results.end()));
                results.erase(split, results.end());
            }
            // The ones named just so first; with nothing more typed than the
            // folder, the folder itself (listTyped puts it first).
            // In an order the user chose (time, or the launcher's sorts #44) the
            // folder's contents are sorted with the other matches, so every one
            // is listed, not the first `limit` of listTyped's own order.
            const bool byChoice = sortedByChoice(request);
            SearchResults rows
                = pathtext::listTyped(listedPath, foldersOnly, byChoice ? std::numeric_limits<int>::max() : static_cast<int>(request.limit));
            rows.removeIf([&](const SearchResult& r) { return !ofType(r.path, r.isDir, types, hidden); });
            if (!byChoice)
                exactFirst(rows.begin(), rows.end(), matcher, PreferredTypes(foldedExtensions(request.preferredTypes)));
            QSet<QString> listed;
            listed.reserve(rows.size());
            {
                const auto lock = index->readLock();
                // By size, its folders go by what the index holds in them (GitHub #701).
                const std::shared_ptr<const std::vector<FileSize>> folderSizesPtr
                    = request.order.key == SortKey::Size && std::ranges::any_of(rows, &SearchResult::isDir)
                    ? index->cachedFolderSizes()
                    : nullptr;
                for (SearchResult& row : rows) {
                    listed.insert(pathtext::pathKey(row.path));
                    const EntryId id = index->findPath(row.path.toStdWString());
                    // Listed from the disk: empty as the index knows it (GitHub #391).
                    row.emptyFolder = id != kNoEntry && row.isDir && emptyInIndex(*index, id);
                    if (row.isDir && folderSizesPtr && id < folderSizesPtr->size() && (*folderSizesPtr)[id] != kUnknownSize)
                        row.size = static_cast<std::int64_t>(unpackSize((*folderSizesPtr)[id]));
                    // The count includes every index match, even those past
                    // this page. Only disk rows not counted there are new.
                    // Subtracting duplicates just from the visible page made
                    // the total change as more rows were requested (#141).
                    if (id != kNoEntry) {
                        const EntryScan& entry = index->scan(id);
                        if (!(entry.flags & (EntryFlag::Deleted | EntryFlag::Root))
                            && (!foldersOnly || entry.isDir()) && matcher.match(*index, entry) >= 0)
                            continue;
                    }
                    ++total;
                }
            }
            results.removeIf([&](const SearchResult& row) { return listed.contains(pathtext::pathKey(row.path)); });
            if (byChoice) {
                // The folder itself (nothing typed after it) stays on top as
                // the current place; the rest, rows and matches, in the order.
                const bool self = listedPath.name.trimmed().isEmpty() && !rows.isEmpty()
                    && rows.front().path.compare(listedPath.folder, Qt::CaseInsensitive) == 0;
                SearchResults merged = std::move(results); // the index's first: a tie keeps them ahead
                for (auto it = rows.begin() + (self ? 1 : 0); it != rows.end(); ++it)
                    merged.push_back(std::move(*it));
                std::stable_sort(merged.begin(), merged.end(), ResultOrder(request));
                if (self)
                    merged.prepend(std::move(rows.front()));
                results = std::move(merged);
                if (results.size() > request.limit)
                    results.resize(request.limit);
            } else {
                rows.append(std::move(results));
                if (rows.size() > request.limit)
                    rows.resize(request.limit);
                results = std::move(rows);
            }
            if (!outside.isEmpty()) {
                results.append(std::move(outside));
                if (results.size() > request.limit)
                    results.resize(request.limit);
            }
        }
        // On a share that cannot be reached now: shown all the same, dimmed.
        markOfflineShares(results, *m_index);

        // 全部: a web shortcut's keyword typed first ("gh", "gh WinShun")
        // puts its site or search on top. Then every app found, the best few
        // places and web shortcuts by name; learned query choices can cross
        // these type boundaries before the result limit is applied.
        if (request.scope == Scope::All && typedPath.folder.isEmpty() && !listing) {
            struct Ranked {
                int score;
                SearchResult result;
                bool guessedAction = false; // a switch or power command found by a guess (PlaceHit::weak)
                bool askedInPinyin = false; // a power command asked for by its whole name, in pinyin ("gj")
            };
            std::vector<Ranked> ranked;
            // Win顺's own places (GitHub #389, #390, #601), whether or not
            // places are searched, remembered as any place: its settings as a
            // place is found; a plugin's, a page's and an option's for their
            // name with a word for settings ("截图设置", "translate settings",
            // "备份设置"), or without one when asked explicitly with a help
            // prefix ("帮助 预览", "怎么改快捷键", "help hotkey"), which also
            // searches curated feature guides and gallery plugins.
            if (request.ownPlaces) {
                const QString asked = pluginSettingsQuery(request.text);
                const QString askedHelp = asked.isEmpty() ? helpSearchQuery(request.text) : QString();
                PlaceList settings;
                PlaceList within; // a plugin's, a page, an option
                PlaceList help; // everything of Win顺's own, feature guides included
                for (const PlaceInfo& place : *places) {
                    if (!isOwnPlace(place))
                        continue;
                    if (place.command == kSettingsCommand)
                        settings.push_back(place);
                    else if (!askedHelp.isEmpty())
                        help.push_back(place);
                    else if (!asked.isEmpty() && !isHelpPlace(place))
                        within.push_back(place);
                }
                for (const PlaceHit& hit : searchPlaces(settings, query, matcher, request.history, request.historyAffinity))
                    ranked.push_back({hit.score + 50, fromPlace(settings[hit.index], false)});
                if (!within.empty()) {
                    const ParsedQuery withinQuery = parseQuery(asked);
                    const NameMatcher withinMatcher(withinQuery, false, spelling);
                    std::size_t shownWithin = 0;
                    for (const PlaceHit& hit : searchPlaces(within, withinQuery, withinMatcher, request.history, request.historyAffinity)) {
                        if (shownWithin++ >= kPlacesShown)
                            break;
                        ranked.push_back({hit.score + 50, fromPlace(within[hit.index], false)});
                    }
                }
                if (!help.empty()) {
                    const auto runHelp = [&](const QString& topic) {
                        const ParsedQuery helpQuery = parseQuery(topic);
                        const NameMatcher helpMatcher(helpQuery, false, spelling);
                        return searchPlaces(help, helpQuery, helpMatcher, request.history, request.historyAffinity);
                    };
                    std::vector<PlaceHit> helpHits = runHelp(askedHelp);
                    if (helpHits.empty()) {
                        if (const QString fallback = stripHelpActionVerb(askedHelp); !fallback.isEmpty())
                            helpHits = runHelp(fallback);
                    }
                    constexpr std::size_t kHelpShown = 8;
                    std::size_t shownHelp = 0;
                    for (const PlaceHit& hit : helpHits) {
                        if (shownHelp++ >= kHelpShown)
                            break;
                        const PlaceInfo& place = help[hit.index];
                        const int bonus = isHelpPlace(place) ? 65 : 50;
                        ranked.push_back({hit.score + bonus, fromPlace(place, false)});
                    }
                }
            }
            for (const AppHit& hit : request.apps
                    ? searchApps(*apps, query, matcher, request.history, request.historyAffinity, effectiveFuzzy)
                    : std::vector<AppHit> {}) {
                ranked.push_back({hit.score, fromApp((*apps)[hit.index], false, hit.otherName)});
                ranked.back().result.exact = hit.exact; // by name, another name or an abbreviation ("ps")
                ranked.back().result.fuzzy = hit.fuzzy;
            }
            const std::size_t appCount = ranked.size();
            std::size_t shown = 0; // places other than switches (those are few, and each one a concept)
            const std::vector<PlaceHit> placeHits
                = request.places ? searchPlaces(*places, query, matcher, request.history, request.historyAffinity) : std::vector<PlaceHit> {};
            // A power command that asks before it acts, its whole name typed
            // ("gj": 关机, "cq": 重启): Enter only asks, so it is no guess and
            // ranks as any place does. A word for all of them ("dy": 电源)
            // names none; one that acts at once (锁定) stays a guess.
            const auto askedFor = [&](const PlaceHit& hit) {
                return hit.entire && powerCommandNeedsConfirm((*places)[hit.index].command);
            };
            const bool oneAskedFor = std::ranges::count_if(placeHits, askedFor) == 1;
            for (const PlaceHit& hit : placeHits) {
                const PlaceInfo& place = (*places)[hit.index];
                if (isOwnPlace(place)) // above
                    continue;
                const bool isSwitch = !place.switchId.isEmpty();
                const bool isPower = isPowerCommand(place.command);
                if (!isSwitch && shown >= kPlacesShown)
                    continue;
                // An app of that name (控制面板) is the same thing.
                const bool isApp = std::any_of(ranked.cbegin(), ranked.cbegin() + appCount,
                    [&](const Ranked& r) { return r.result.name.compare(place.name, Qt::CaseInsensitive) == 0; });
                if (isApp)
                    continue;
                const bool asked = hit.weak && oneAskedFor && askedFor(hit);
                ranked.push_back({hit.score, fromPlace(place, false), (isSwitch || isPower) && hit.weak && !asked, asked});
                shown += isSwitch ? 0 : 1;
            }
            // A wrong Enter on an app opens it; on a switch or power command it
            // changes system state. So one found only by a weak guess ("ly", "sp")
            // goes behind every app and page found as well, and first only where
            // there are none.
            int behind = std::numeric_limits<int>::max();
            for (const Ranked& r : ranked) {
                if (r.result.switchId.isEmpty() && !isPowerCommand(r.result.target))
                    behind = std::min(behind, r.score);
            }
            // Asked for in pinyin ("gj": 关机), it still gives way to what has
            // those letters in its name as typed ("GJ Notes"); the files so
            // named are below (yielding).
            const QString typedText = request.text.trimmed();
            int behindSpelled = std::numeric_limits<int>::max();
            for (const Ranked& r : ranked) {
                if (!r.askedInPinyin && !r.guessedAction && spelledIn(r.result.name, typedText))
                    behindSpelled = std::min(behindSpelled, r.score);
            }
            for (Ranked& r : ranked) {
                if (r.guessedAction)
                    r.score = std::min(r.score, behind - 1);
                else if (r.askedInPinyin)
                    r.score = std::min(r.score, behindSpelled - 1);
            }
            // "关蓝牙", "音量 30", "蓝牙设置": the switch with what was asked of
            // it, above everything but a typed keyword; the plain row of the
            // same switch and the page that opens the same place give way.
            // A state word alone ("深色") only tells the plain row what Enter
            // then does.
            std::optional<SearchResult> commandRow;
            if (const std::optional<SwitchCommand> command = request.places ? parseSwitchCommand(request.text, *places) : std::nullopt) {
                const PlaceInfo& target = (*places)[command->place];
                if (command->onTop) {
                    commandRow = fromPlace(target, false);
                    commandRow->intent = command->intent;
                    commandRow->score = kTypedKeywordScore;
                    std::erase_if(ranked, [&](const Ranked& r) {
                        return r.result.switchId == target.switchId
                            || (r.result.switchId.isEmpty() && r.result.isPlace()
                                && r.result.target.compare(target.command, Qt::CaseInsensitive) == 0);
                    });
                } else {
                    for (Ranked& r : ranked) {
                        if (r.result.switchId == target.switchId)
                            r.result.intent = command->intent;
                    }
                }
            }
            const std::optional<TypedKeyword> typed = typedKeyword(request.web, request.text);
            for (const WebHit& hit : searchWebShortcuts(request.web, matcher)) {
                if (!typed || hit.index != typed->index) // else on top already
                    ranked.push_back({hit.score, fromWeb(request.web[hit.index], {})});
            }
            // Equal scores: apps first.
            std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) { return a.score > b.score; });
            SearchResults top;
            if (typed) {
                top.push_back(fromWeb(request.web[typed->index], typed->words));
                top.back().score = kTypedKeywordScore; // nothing a plugin pushes goes above it
                top.back().exact = true;
            }
            if (commandRow)
                top.push_back(std::move(*commandRow));
            const qsizetype explicitRows = top.size();
            QSet<QString> guessedActions;
            QSet<QString> yielding; // a switch or power command not asked for as spelled
            total += static_cast<qint64>(ranked.size()) + top.size();
            for (Ranked& r : ranked) {
                if (r.guessedAction)
                    guessedActions.insert(r.result.path);
                if (r.guessedAction || r.askedInPinyin)
                    yielding.insert(r.result.path);
                r.result.score = r.score;
                top.push_back(std::move(r.result));
            }
            if (!top.isEmpty()) {
                total -= results.removeIf([&](const SearchResult& file) {
                    return std::any_of(top.cbegin(), top.cend(), [&](const SearchResult& app) { return duplicatesApp(file, app); });
                });
                top.append(std::move(results));
                if (rankBy == RankBy::Match && request.order.key == SortKey::Rank && !filtered && !insideFirst) {
                    const auto learned = [&](const SearchResult& r) {
                        return !guessedActions.contains(r.path)
                            && learnedFor(History::affinity(request.historyAffinity, r.path), r, autoFuzzyNow);
                    };
                    std::stable_sort(top.begin() + explicitRows, top.end(), [&](const SearchResult& a, const SearchResult& b) {
                        const bool aLearned = learned(a);
                        const bool bLearned = learned(b);
                        if (aLearned != bLearned)
                            return aLearned;
                        if (!aLearned)
                            return false;
                        const auto aMatch = History::affinity(request.historyAffinity, a.path);
                        const auto bMatch = History::affinity(request.historyAffinity, b.path);
                        if (aMatch.group != bMatch.group)
                            return aMatch.group < bMatch.group;
                        // Once learned, another choice can take over after a
                        // few picks even if the old one has years of use.
                        const double aWeight = aMatch.preferenceWeight();
                        const double bWeight = bMatch.preferenceWeight();
                        if (aWeight != bWeight)
                            return aWeight > bWeight;
                        return aMatch.last > bMatch.last;
                    });
                    for (auto it = top.begin() + explicitRows; it != top.end() && learned(*it); ++it) {
                        it->recent = true;
                        it->score = std::max(it->score, 300 + History::affinity(request.historyAffinity, it->path).bonus());
                    }
                }
                // Files come after the apps and places, so a switch or power
                // command found by pinyin or a guess ("gj": 关机) would still
                // stand above a folder named so (GJ, GitHub #477): it moves
                // behind the last row whose name has the text as typed.
                if (rankBy == RankBy::Match && request.order.key == SortKey::Rank && !yielding.isEmpty()
                    && !typedText.isEmpty()) {
                    const auto spelled = [&](const SearchResult& r) {
                        return !yielding.contains(r.path) && spelledIn(r.name, typedText);
                    };
                    const auto last = std::find_if(top.rbegin(), top.rend() - explicitRows, spelled);
                    if (last != top.rend() - explicitRows) {
                        // Before it, in their order; after it, as they were.
                        std::stable_partition(top.begin() + explicitRows, last.base(),
                            [&](const SearchResult& r) { return !yielding.contains(r.path); });
                    }
                }
                // Fuzzy always on: apps come before files, so an app only
                // guessed (System Informer for "tim") would stand above a
                // file named as typed. Guesses go after every row that is
                // not one, in their order; one chosen for this text stays.
                if (autoFuzzyNow && rankBy == RankBy::Match && request.order.key == SortKey::Rank && !insideFirst) {
                    std::stable_partition(top.begin() + explicitRows, top.end(), [&](const SearchResult& r) {
                        return !r.fuzzy || learnedFor(History::affinity(request.historyAffinity, r.path), r, true);
                    });
                }
                if (top.size() > request.limit)
                    top.resize(request.limit);
                results = std::move(top);
            }
        }

        // A path typed from some folder along the way ("tools/out/covers/",
        // "src\app\App.cpp"): where it leads first, so Enter goes there, not
        // to the best of what lies in it or is named like it. Several such
        // places: the one opened last, then your own, then the shallowest.
        if (const pathtext::RelativePath typed = typedPath.folder.isEmpty() && !filtered
                ? relative()
                : pathtext::RelativePath();
            !typed.names.isEmpty()) {
            std::vector<std::string> steps;
            for (const QString& name : typed.names)
                steps.push_back(wtf8::fromUtf16(wtf8::view(name)));
            struct Led {
                SearchResult row;
                qsizetype opened; // in the history; its size when not there
                bool aside; // under system, program or tool folders, or hidden
                int depth;
            };
            std::vector<Led> led;
            {
                const auto lock = index->readLock();
                const std::vector<EntryId> ids = findRelativePath(*index, steps, foldersOnly || typed.folder,
                    kPathsSearched, m_pool, [&] { return isStale(job.id); });
                for (const EntryId id : ids) {
                    SearchResult row = fromIndex(*index, id);
                    if (!ofType(row.path, row.isDir, types, hidden))
                        continue;
                    row.modified = index->modified(id);
                    const qsizetype opened = request.history.indexOf(row.path, 0, Qt::CaseInsensitive);
                    const bool aside = index->scan(id).flags & (EntryFlag::LowPriority | EntryFlag::Hidden);
                    led.push_back({std::move(row), opened < 0 ? request.history.size() : opened, aside, index->depth(id)});
                }
            }
            if (isStale(job.id))
                return;
            const auto keep = std::min(led.size(), kPathsLed);
            const FileTime until = trustedUntil();
            std::ranges::partial_sort(led, led.begin() + static_cast<std::ptrdiff_t>(keep), [until](const Led& a, const Led& b) {
                if (a.opened != b.opened)
                    return a.opened < b.opened;
                if (a.aside != b.aside)
                    return !a.aside;
                if (a.depth != b.depth)
                    return a.depth < b.depth;
                return sortTime(a.row.modified, until) > sortTime(b.row.modified, until);
            });
            led.resize(keep);
            if (!led.empty()) {
                total -= results.removeIf([&](const SearchResult& r) {
                    return std::ranges::any_of(
                        led, [&](const Led& l) { return l.row.path.compare(r.path, Qt::CaseInsensitive) == 0; });
                });
                SearchResults rows;
                for (Led& l : led)
                    rows.push_back(std::move(l.row));
                total += rows.size();
                rows.append(std::move(results));
                if (rows.size() > request.limit)
                    rows.resize(request.limit);
                results = std::move(rows);
            }
        }

        // Favorites first, but not before what a typed path leads to, nor
        // among rows ranked by time (marked there only). Typed in our own
        // box beside a folder (ownBox): before its rows, as before any.
        const bool anywhere = typedIn ? wordsAsAnywhere(request) : typedPath.folder.isEmpty();
        const bool promote = rankBy == RankBy::Match && anywhere && !listing && relative().names.isEmpty();
        const bool learnedFirst = promote && request.order.key == SortKey::Rank && !filtered && !insideFirst;
        // Fuzzy always on: a favorite found by a guess alone is not put first.
        const std::optional<NameMatcher> asTyped = autoFuzzyNow ? std::optional<NameMatcher>(std::in_place, named, false, spelling) : std::nullopt;
        promoteFavorites(results, total, request, matcher, asTyped ? *asTyped : matcher, autoFuzzyNow, promote, learnedFirst, *apps, *places, *m_onDisk, m_index, types);

        // Nothing at all is named as typed (no file or folder, no app, place
        // or favorite either): the query read aloud, for the names that sound
        // the same (年度报告 for 年度报高), listed under a heading that says
        // so (approximate). Only then: a query that finds anything costs
        // nothing more. Each reading (行: xing, hang) is a search of its own;
        // an entry found by several keeps its best score. Typed in our own
        // box beside a folder: what is in it first here too.
        if (results.isEmpty() && anywhere && relative().names.isEmpty() && !isStale(job.id)) {
            phase = "names that sound the same";
            const auto alikeBegan = Clock::now();
            const auto alikeOnDisk = m_onDisk->waited(); // its recent items: counted with the others
            const auto counted = qScopeGuard([&] { alike = Clock::now() - alikeBegan - (m_onDisk->waited() - alikeOnDisk); });
            std::vector<ParsedQuery> readings = homophoneQueries(query);
            for (ParsedQuery& reading : readings)
                reading.filter = query.filter; // the bounds stay as typed
            std::unordered_map<EntryId, NameHit> best;
            for (const ParsedQuery& reading : readings) {
                const NameMatcher spoken(withTypes(reading, types, hidden), false, spelling);
                const auto lock = index->readLock();
                const NameSearchOptions options {.limit = static_cast<std::size_t>(request.limit),
                    .foldersOnly = foldersOnly,
                    .rankBy = rankBy,
                    .kindsApart = kindsApart(request),
                    .filter = filter,
                    .typeFolders = typeFolders,
                    .insideFirst = insideFirst ? insideFolder : kNoEntry,
                    .order = request.order,
                    .trustedUntil = trustedUntil(),
                    .recencyNow = rankBy == RankBy::Match && request.order.key == SortKey::Rank ? currentFileTime() : FileTime {0},
                    .preferred = preferred,
                    .preferredFolders = preferredFolders};
                const NameSearchOutput out = searchNames(*index, spoken, options, m_pool, [&] { return isStale(job.id); });
                if (out.cancelled || isStale(job.id))
                    return;
                for (const NameHit& hit : out.hits) {
                    const auto [it, added] = best.try_emplace(hit.id, hit);
                    if (!added && hit.score > it->second.score)
                        it->second = hit;
                }
            }
            if (!best.empty()) {
                // In a name search's order: by match, a tie to the one written
                // last; by time as asked, one not known last.
                std::vector<NameHit> hits;
                hits.reserve(best.size());
                for (const auto& [id, hit] : best)
                    hits.push_back(hit);
                std::ranges::sort(hits, [rankBy, insideFirst](const NameHit& a, const NameHit& b) {
                    if (insideFirst && a.inside != b.inside)
                        return a.inside;
                    if (rankBy != RankBy::Match && a.modified != b.modified) {
                        if (a.modified == 0 || b.modified == 0)
                            return b.modified == 0;
                        return rankBy == RankBy::Newest ? a.modified > b.modified : a.modified < b.modified;
                    }
                    if (a.score != b.score)
                        return a.score > b.score;
                    if (a.modified != b.modified)
                        return a.modified > b.modified;
                    return a.id < b.id;
                });
                if (std::ssize(hits) > request.limit)
                    hits.resize(static_cast<std::size_t>(request.limit));
                {
                    const auto lock = index->readLock();
                    results = fromHits(*index, hits, insideFirst, m_pool);
                }
                total = static_cast<qint64>(best.size());
                arrange(results, request, NameMatcher(withTypes(readings.front(), types, hidden), false, spelling), rankBy, *m_onDisk,
                    typedPath.folder, queryHasFilters, preferred);
                for (SearchResult& r : results)
                    r.approximate = true; // the recent ones arrange() puts first too
            }
        }

        // Nothing matched literally, by pinyin or by homophone: when fuzzyMode
        // is Fallback and the query has an eligible unquoted plain term (>=3
        // chars), run an independent FZF V2 pass and mark rows approximate +
        // fuzzy so the UI displays a clear banner and discrete highlights.
        if (results.isEmpty() && effectiveFuzzy == FuzzyMode::Fallback && (typedPath.folder.isEmpty() || typedIn)
            && relative().names.isEmpty() && isFuzzyEligible(query) && !isStale(job.id)) {
            phase = "fuzzy fallback";
            const auto fuzzyBegan = Clock::now();
            const auto fuzzyOnDisk = m_onDisk->waited();
            const auto counted = qScopeGuard([&] { alike += Clock::now() - fuzzyBegan - (m_onDisk->waited() - fuzzyOnDisk); });
            const NameMatcher fuzzyMatcher(withTypes(query, types, hidden), true, spelling);
            NameSearchOutput out;
            {
                const auto lock = index->readLock();
                const NameSearchOptions options {.limit = static_cast<std::size_t>(request.limit),
                    .foldersOnly = foldersOnly,
                    .rankBy = rankBy,
                    .kindsApart = kindsApart(request),
                    .filter = filter,
                    .typeFolders = typeFolders,
                    .insideFirst = insideFirst ? insideFolder : kNoEntry,
                    .order = request.order,
                    .trustedUntil = trustedUntil(),
                    .recencyNow = rankBy == RankBy::Match && request.order.key == SortKey::Rank ? currentFileTime() : FileTime {0},
                    .preferred = preferred,
                    .preferredFolders = preferredFolders};
                out = searchNames(*index, fuzzyMatcher, options, m_pool, [&] { return isStale(job.id); });
                if (out.cancelled || isStale(job.id))
                    return;
                results = fromHits(*index, out.hits, insideFirst, m_pool);
            }
            total = static_cast<qint64>(out.totalMatches);
            arrange(results, request, fuzzyMatcher, rankBy, *m_onDisk, typedPath.folder, queryHasFilters, preferred);
            // Every row here is a guess, and said to be: favorites first among them.
            promoteFavorites(results, total, request, fuzzyMatcher, fuzzyMatcher, false, promote, learnedFirst, *apps, *places,
                *m_onDisk, m_index, types);
            for (SearchResult& r : results) {
                r.approximate = true;
                r.fuzzy = true;
            }
            markOfflineShares(results, *m_index);
        }
    }

    if (!query.isEmpty() && !listing && !request.preferredFolders.isEmpty() && !sortedByChoice(request)) {
        const auto elsewhere = std::ranges::find_if(results, [](const SearchResult& r) { return r.elsewhere; });
        foldersBeforeRecent(results.begin(), elsewhere, request);
        foldersBeforeRecent(elsewhere, results.end(), request);
    }

    // Nothing typed: every favorite (or those in the chosen group) first, in
    // its user's order; the recent items after them (not twice).
    if (query.isEmpty() && !listing && request.favoritesOnStart && !request.favorites.isEmpty() && !isStale(job.id)) {
        QList<const Favorite*> shown;
        for (const Favorite& f : request.favorites) {
            if (favoriteShown(request.scope, f, types) && favoriteMatchesGroupFilter(f, request.favoriteGroupFilter))
                shown.push_back(&f);
        }
        SearchResults rows = favoriteRows(shown, *apps, *places, *m_onDisk, m_index, {}, &request.favoriteGroups);
        results.removeIf([&](const SearchResult& r) { return indexOfFavorite(request.favorites, r.path) >= 0; });
        total = rows.size() + results.size();
        rows.append(std::move(results));
        results = std::move(rows);
    }

    // Nothing typed, 全部: the switches to keep in view (a keep-awake that is
    // on) above everything else, even the favorites.
    if (query.isEmpty() && !listing && request.scope == Scope::All && !request.pinnedPlaces.isEmpty() && !isStale(job.id)) {
        SearchResults rows;
        for (const QString& path : request.pinnedPlaces) {
            const PlaceInfo* place = findPlace(*places, path);
            if (!place || place->switchId.isEmpty())
                continue;
            if (std::any_of(rows.cbegin(), rows.cend(), [&](const SearchResult& r) { return r.path == path; }))
                continue;
            // Keep the favorite's name and actions when it also serves as a status row.
            const auto existing = std::ranges::find(results, path, &SearchResult::path);
            if (existing != results.end()) {
                rows.push_back(std::move(*existing));
                results.erase(existing);
                --total;
            } else {
                rows.push_back(fromPlace(*place, false));
            }
            rows.back().statusRow = true;
        }
        total += rows.size();
        rows.append(std::move(results));
        results = std::move(rows);
    }

    if (request.openWindows && request.scope == Scope::All && !query.isEmpty()
        && !query.hasFilters() && query.extensions.empty() && !listing && request.currentFolder.isEmpty()
        && request.extensions.isEmpty() && request.folders.isEmpty() && !request.filter.any()
        && request.order.key == SortKey::Rank && request.rankBy == RankBy::Match && !isStale(job.id)) {
        phase = "listing the open windows";
        const auto windowsBegan = Clock::now();
        SearchResults windows = request.openWindows();
        windowsTime = Clock::now() - windowsBegan;
        total += windows.size();
        // What the words name by its keyword, a command or a favorite, stays
        // first, ahead of any window.
        qsizetype named = typedCommandKeyword(request.favorites, request.text);
        if (named < 0)
            named = typedFavoriteKeyword(request.favorites, request.text);
        const bool keyed = named >= 0 && !results.isEmpty()
            && pathtext::samePath(results.first().path, request.favorites[named].path);
        placeWindows(results, std::move(windows), keyed ? 1 : 0);
    }

    // The rows of the query before stay on screen (dimmed) until these come;
    // how long that took goes in the log when it was long (slowLog).
    phase = "done";
    if (isStale(job.id))
        return;
    if (!query.isEmpty())
        emit nameLeftOut(job.id, leftOut);
    emit resultsReady(job.id, results, total, timer.nsecsElapsed() / 1000);
    if (countLater && !isStale(job.id)) {
        phase = "counting by kind";
        kindCounts = countLater();
    }
    if (kindCounts && !isStale(job.id)) {
        NameTypeCounts counts {.all = static_cast<qint64>(kindCounts->all), .folders = static_cast<qint64>(kindCounts->folders)};
        for (const std::size_t count : kindCounts->types)
            counts.types.append(static_cast<qint64>(count));
        emit typeCounts(job.id, counts);
    } else if (!request.countTypes.isEmpty() && !isStale(job.id)) {
        emit typeCounts(job.id, {}); // nothing typed, or a list that is not counted: no numbers
    }
    // Something typed, and the list is all there is: whether a drive the
    // index leaves out could hold what was not found (the launcher offers to
    // walk it). Not while the list goes on past what was asked for: there,
    // the end of the list is a page more, not the end of what there is.
    // Asked on the drives thread (drivesLoop): the next name search goes
    // ahead meanwhile.
    if (!query.isEmpty() && results.size() < request.limit) {
        std::lock_guard lock(m_mutex);
        m_drivesFor = job.id;
        ensureDrivesWorkerLocked();
        m_cv.notify_all();
    }
}

void placeWindows(SearchResults& results, SearchResults windows, qsizetype ahead)
{
    // Stable: each group keeps the order it came in (best match first, then front to back).
    const auto byTitle = std::stable_partition(windows.begin(), windows.end(),
        [](const SearchResult& window) { return !window.windowByTitle; });
    const auto rest = results.begin() + std::clamp<qsizetype>(ahead, 0, results.size());
    const auto programs = std::find_if_not(rest, results.end(), [](const SearchResult& r) { return r.isProgram(); });
    SearchResults placed;
    placed.reserve(windows.size() + results.size());
    std::move(results.begin(), rest, std::back_inserter(placed));
    std::move(windows.begin(), byTitle, std::back_inserter(placed));
    std::move(rest, programs, std::back_inserter(placed));
    std::move(byTitle, windows.end(), std::back_inserter(placed));
    std::move(programs, results.end(), std::back_inserter(placed));
    results = std::move(placed);
}

LeftOutDrives SearchEngine::unindexedDrives()
{
    const auto now = std::chrono::steady_clock::now();
    if (now - m_leftOutDrivesAt < 3s)
        return m_leftOutDrives; // as a moment ago: the drives are asked about with every keystroke
    m_leftOutDrivesAt = now;
    m_leftOutDrives.clear();
    const std::vector<std::wstring> indexed = m_index->volumeRoots();
    // The computer's own disks once the index has planned its volumes: before
    // (loading, the first build) none is listed yet, and every one would be.
    const bool planned = m_index->state() == IndexService::State::Ready;
    const DWORD mask = ::GetLogicalDrives();
    for (int i = 2; i < 26; ++i) { // not A: and B:, floppy drives that take seconds to say they are empty
        if (!(mask & (1u << i)))
            continue;
        const wchar_t root[] = {static_cast<wchar_t>(L'A' + i), L':', L'\\', 0};
        // USB sticks, memory cards and external hard disks (isExternalVolume:
        // these say DRIVE_FIXED) the index leaves out (Settings); and the
        // computer's own disks it does not hold: unchecked, or no chosen
        // folder is on them (GitHub #52). A file that is on one is not found,
        // and nothing would say why.
        const UINT type = ::GetDriveTypeW(root);
        if (type != DRIVE_REMOVABLE && type != DRIVE_FIXED)
            continue;
        const std::wstring_view letter(root, 2);
        if (std::any_of(indexed.begin(), indexed.end(), [&](const std::wstring& r) { return win32::equalsIgnoreCase(r, letter); }))
            continue;
        if (!isExternalVolume(letter)) {
            // Not its label: reading it could wake a disk asleep, with every
            // few keys. Not a subst drive's letter: a folder of another
            // drive ("\??\C:\work"), not a disk.
            wchar_t device[MAX_PATH] {};
            const std::wstring name(letter);
            if (planned && ::QueryDosDeviceW(name.c_str(), device, MAX_PATH) > 0
                && !std::wstring_view(device).starts_with(L"\\??\\"))
                m_leftOutDrives.push_back({QString::fromWCharArray(root, 2), {}, false});
            continue;
        }
        wchar_t label[MAX_PATH + 1] = {};
        if (!::GetVolumeInformationW(root, label, MAX_PATH + 1, nullptr, nullptr, nullptr, nullptr, 0))
            continue; // no media (an empty card reader), or not ready
        m_leftOutDrives.push_back({QString::fromWCharArray(root, 2), QString::fromWCharArray(label), true});
    }
    return m_leftOutDrives;
}

// A removable drive the index leaves out, or any folder it does not hold
// (only the folders chosen are indexed: GitHub #52; or excluded folders walked
// on demand), walked on the disk for the names (Request::walkFolder /
// walkFolders): each folder read once, in the priority order given, each file
// and folder matched as a path from the history is (NameMatcher::matchPath:
// pinyin, folders, ext:, size:, dm: and exclusions as for the index), with a
// zero-allocation nameMayMatch() pre-filter on every entry. USB sticks and
// spinning disks are read one folder at a time (handles closed between folders
// so a removable drive can eject); local SSDs walk in parallel on scanPool().
// Stops at Request::limit rows unless asked to count the rest as well.
void SearchEngine::runDriveWalk(const Job& job)
{
    const Request& request = job.request;
    const ParsedQuery query = parseQuery(request.text, request.regex);
    const bool foldersOnly = request.scope == Scope::Folders;
    const std::vector<std::string> types = foldersOnly ? std::vector<std::string>() : foldedExtensions(request.extensions);
    const Hidden hidden = hiddenOf(request, query, types);
    const NameMatcher matcher(withTypes(query, types, hidden), !request.regex && request.fuzzyMode == FuzzyMode::On,
        NameMatcher::spellingFor(request.matchChineseVariants));
    const bool prefilter = matcher.filtersNames();
    const bool needFile = !types.empty();
    const EntryFilter& extraFilter = request.filter;
    const RankBy rankBy = request.rankBy;
    const auto stale = [&] { return isStale(job.id); };
    std::optional<PreferredTypes> preferred;
    if (rankBy == RankBy::Match && !request.preferredTypes.isEmpty())
        preferred.emplace(foldedExtensions(request.preferredTypes));
    QStringList preferredFolders;
    if (rankBy == RankBy::Match) {
        for (const QString& folder : request.preferredFolders)
            preferredFolders.append(pathtext::pathFromText(folder));
    }

    // Normalize and deduplicate roots while preserving priority order: a child
    // of another listed root is dropped so nothing is walked or returned twice.
    std::vector<std::wstring> rawRoots;
    if (!request.walkFolders.isEmpty()) {
        rawRoots.reserve(static_cast<std::size_t>(request.walkFolders.size()));
        for (const QString& f : request.walkFolders) {
            std::wstring s = QDir::toNativeSeparators(f.trimmed()).toStdWString();
            while (!s.empty() && s.back() == L'\\')
                s.pop_back();
            if (!s.empty())
                rawRoots.push_back(std::move(s));
        }
    } else if (!request.walkFolder.isEmpty()) {
        std::wstring s = QDir::toNativeSeparators(request.walkFolder.trimmed()).toStdWString();
        while (!s.empty() && s.back() == L'\\')
            s.pop_back();
        if (!s.empty())
            rawRoots.push_back(std::move(s));
    }
    const auto under = [](std::wstring_view path, std::wstring_view ancestor) {
        return path.size() > ancestor.size() && path[ancestor.size()] == L'\\'
            && win32::equalsIgnoreCase(path.substr(0, ancestor.size()), ancestor);
    };
    std::vector<std::wstring> roots;
    roots.reserve(rawRoots.size());
    for (std::size_t i = 0; i < rawRoots.size(); ++i) {
        const std::wstring& candidate = rawRoots[i];
        const bool duplicate = std::any_of(rawRoots.begin(), rawRoots.begin() + static_cast<std::ptrdiff_t>(i),
            [&](const std::wstring& prev) { return win32::equalsIgnoreCase(prev, candidate); });
        const bool nested = std::ranges::any_of(rawRoots, [&](const std::wstring& other) { return under(candidate, other); });
        if (!duplicate && !nested)
            roots.push_back(candidate);
    }

    struct Hit {
        SearchResult row;
        int score;
    };
    std::mutex emitMutex;
    std::atomic<int> found {0};
    std::atomic<bool> incomplete {false};
    const auto emitBatch = [&](std::vector<Hit>& batch, int totalSeen, bool finished) {
        std::lock_guard emitLock(emitMutex);
        if (stale())
            return;
        const FileTime until = trustedUntil();
        std::ranges::stable_sort(batch, [rankBy, until](const Hit& a, const Hit& b) {
            if (a.row.exact != b.row.exact)
                return a.row.exact;
            const FileTime ta = sortTime(a.row.modified, until);
            const FileTime tb = sortTime(b.row.modified, until);
            if (rankBy != RankBy::Match && ta != tb) {
                if (ta == 0 || tb == 0)
                    return tb == 0;
                return rankBy == RankBy::Newest ? ta > tb : ta < tb;
            }
            return a.score > b.score;
        });
        SearchResults rows;
        rows.reserve(static_cast<qsizetype>(batch.size()));
        for (Hit& hit : batch)
            rows.push_back(std::move(hit.row));
        batch.clear();
        if (!rows.isEmpty())
            emit driveResults(job.id, rows);
        const int unlisted = finished && request.countWalk ? std::max(0, found.load() - request.limit) : 0;
        emit driveProgress(job.id, totalSeen, finished, unlisted, incomplete.load());
    };

    std::atomic<int> seen {0};
    std::atomic<bool> stopWalk {false};
    std::mutex batchMutex;
    std::vector<Hit> sharedBatch;
    auto lastSent = std::chrono::steady_clock::now();
    bool sentAny = false;

    const auto maybeFlush = [&](bool force) {
        std::vector<Hit> toSend;
        bool shouldEmit = false;
        {
            std::lock_guard lock(batchMutex);
            const auto now = std::chrono::steady_clock::now();
            if (force || (!sentAny && !sharedBatch.empty()) || now - lastSent > 200ms) {
                toSend.swap(sharedBatch);
                lastSent = now;
                if (!toSend.empty())
                    sentAny = true;
                shouldEmit = true;
            }
        }
        if (shouldEmit)
            emitBatch(toSend, seen.load(std::memory_order_relaxed), false);
    };

    // Match one entry; uses reusable UTF-8 buffer for zero-alloc name pre-filtering.
    const auto tryMatch = [&](const std::wstring& folder, std::wstring_view name, bool isDir, int depth, FileTime modified,
                              FileTime created, std::uint64_t bytes, std::string& utf8Buf, std::vector<Hit>& out) {
        if ((foldersOnly && !isDir) || (needFile && isDir))
            return;
        const FileSize packedSize = isDir ? kUnknownSize : packSize(bytes);
        if (extraFilter.any() && !extraFilter.fits(modified, packedSize, isDir))
            return;
        if (prefilter) {
            utf8Buf.clear();
            wtf8::append(utf8Buf, wtf8::view(name));
            const std::size_t nameLen = utf8Buf.size();
            utf8Buf.append(text::kReadPastEnd, '\0');
            const std::string_view nameView(utf8Buf.data(), nameLen);
            if (!matcher.nameMayMatch(nameView, extensionLength(nameView, false), pinyin::hasHan(nameView)))
                return;
        }
        const std::wstring path = folder.empty() ? std::wstring(name) : folder + L'\\' + std::wstring(name);
        const QString qpath = QString::fromStdWString(path);
        if (!request.typeFolders.isEmpty() && !pathtext::inChosenFolders(request.typeFolders, qpath))
            return;
        if (!hidden.empty() && !ofType(qpath, isDir, {}, hidden))
            return;
        const auto match = matcher.matchPathDetailed(qpath, isDir, modified, packedSize);
        if (!match.matched())
            return;
        const int prev = found.fetch_add(1, std::memory_order_relaxed);
        if (prev >= request.limit)
            return;
        if (prev + 1 >= request.limit && !request.countWalk)
            stopWalk.store(true, std::memory_order_relaxed);
        int score = match.score - std::min(depth + 1, kDeepest); // as a name search ranks depth
        SearchResult r;
        r.exact = rankBy == RankBy::Match && match.exactSuffix;
        r.path = qpath;
        r.name = QString::fromWCharArray(name.data(), static_cast<qsizetype>(name.size()));
        const bool isPref = preferred && !isDir && preferred->hasName(wtf8::fromUtf16(wtf8::view(r.name)));
        if (isPref)
            score += PreferredTypes::kBonus; // as a name search ranks the types listed first
        else if (rankBy == RankBy::Match && request.order.key == SortKey::Rank && !isDir)
            score += recencyBonus(knownTime(modified), currentFileTime(), trustedUntil());
        if (!preferredFolders.isEmpty() && pathtext::inChosenFolders(preferredFolders, qpath))
            score += kPreferredFolderBonus; // and the folders
        r.isDir = isDir;
        if (isDir)
            r.icon = shellname::folderIcon(qpath);
        r.modified = modified;
        r.created = created;
        if (!isDir)
            r.size = static_cast<std::int64_t>(bytes);
        out.push_back({std::move(r), score});
    };

    const bool multiWalk = !request.walkFolders.isEmpty();
    for (const std::wstring& start : roots) {
        if (stale() || stopWalk.load(std::memory_order_relaxed))
            break;
        const bool driveRoot = start.size() == 2 && start[1] == L':';
        // When walking excluded folders on demand, check whether the excluded
        // folder itself matches the query too.
        if (multiWalk && !driveRoot) {
            const PathProbe probed = probePath(start);
            if (probed.attributes == INVALID_FILE_ATTRIBUTES || !(probed.attributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            const std::size_t slash = start.find_last_of(L'\\');
            if (slash != std::wstring::npos && slash + 1 < start.size()) {
                std::string utf8Buf;
                std::vector<Hit> rootHit;
                tryMatch(start.substr(0, slash), std::wstring_view(start).substr(slash + 1), true, 0,
                    knownTime(probed.modified), knownTime(probed.created), 0, utf8Buf, rootHit);
                if (!rootHit.empty()) {
                    std::lock_guard lock(batchMutex);
                    sharedBatch.insert(sharedBatch.end(), std::make_move_iterator(rootHit.begin()),
                        std::make_move_iterator(rootHit.end()));
                }
            }
        }

        int threads = 1;
        if (start.size() >= 2 && start[1] == L':') {
            const std::wstring_view drive(start.data(), 2);
            if (!isExternalVolume(drive) && !placementOf(drive).seeks)
                threads = std::clamp(scanPool().size(), 1, 4);
        }

        struct WalkState {
            std::mutex mutex;
            std::condition_variable cv;
            std::deque<std::pair<std::wstring, int>> queue;
            int active = 0;
        } state;
        state.queue.emplace_back(start, 0);

        const auto runWorker = [&](std::size_t) {
            std::string utf8Buf;
            utf8Buf.reserve(256);
            std::vector<std::pair<std::wstring, int>> subdirs;
            std::vector<Hit> localHits;
            for (;;) {
                std::wstring folder;
                int depth = 0;
                {
                    std::unique_lock lock(state.mutex);
                    state.cv.wait(lock, [&] {
                        return stopWalk.load(std::memory_order_relaxed) || !state.queue.empty() || state.active == 0;
                    });
                    if (stopWalk.load(std::memory_order_relaxed) || state.queue.empty())
                        break;
                    auto& front = state.queue.front();
                    folder = std::move(front.first);
                    depth = front.second;
                    state.queue.pop_front();
                    ++state.active;
                }

                subdirs.clear();
                localHits.clear();
                int localSeen = 0;
                WIN32_FIND_DATAW fd;
                const win32::UniqueFind find(::FindFirstFileExW(win32::longPath(folder + L"\\*").c_str(), FindExInfoBasic,
                    &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));
                if (find.valid()) {
                    do {
                        if ((localSeen & 255) == 0 && (stale() || stopWalk.load(std::memory_order_relaxed))) {
                            stopWalk.store(true, std::memory_order_relaxed);
                            break;
                        }
                        const std::wstring_view name(fd.cFileName);
                        if (name == L"." || name == L"..")
                            continue;
                        const bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                        if (isDir && !request.skipWalkTree.empty()
                            && win32::equalsIgnoreCase(folder + L'\\' + std::wstring(name), request.skipWalkTree))
                            continue;
                        // Windows' own folders at the root hold nothing of the user's.
                        if (isDir && driveRoot && depth == 0
                            && (name == L"System Volume Information" || name == L"$RECYCLE.BIN"))
                            continue;
                        ++localSeen;
                        if (isDir && Crawler::shouldDescend(fd.dwFileAttributes, fd.dwReserved0))
                            subdirs.emplace_back(folder + L'\\' + std::wstring(name), depth + 1);
                        const auto modified = knownTime(fileTimeOf(win32::ticks(fd.ftLastWriteTime)));
                        const auto created = knownTime(fileTimeOf(win32::ticks(fd.ftCreationTime)));
                        const auto bytes = (std::uint64_t(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
                        tryMatch(folder, name, isDir, depth, modified, created, bytes, utf8Buf, localHits);
                        if (stopWalk.load(std::memory_order_relaxed))
                            break;
                    } while (::FindNextFileW(find.get(), &fd));
                    if (request.countWalk && ::GetLastError() != ERROR_NO_MORE_FILES)
                        incomplete.store(true);
                } else if (request.countWalk && ::GetLastError() != ERROR_FILE_NOT_FOUND) {
                    incomplete.store(true);
                }

                seen.fetch_add(localSeen, std::memory_order_relaxed);
                if (!localHits.empty()) {
                    std::lock_guard lock(batchMutex);
                    sharedBatch.insert(sharedBatch.end(), std::make_move_iterator(localHits.begin()),
                        std::make_move_iterator(localHits.end()));
                }
                {
                    std::lock_guard lock(state.mutex);
                    --state.active;
                    if (!stopWalk.load(std::memory_order_relaxed) && !stale()) {
                        for (auto& sub : subdirs)
                            state.queue.push_back(std::move(sub));
                    } else {
                        stopWalk.store(true, std::memory_order_relaxed);
                    }
                    state.cv.notify_all();
                }
                maybeFlush(false);
            }
        };

        if (threads > 1)
            scanPool().parallelFor(static_cast<std::size_t>(threads), runWorker);
        else
            runWorker(0);
    }

    std::vector<Hit> remaining;
    {
        std::lock_guard lock(batchMutex);
        remaining.swap(sharedBatch);
    }
    emitBatch(remaining, seen.load(std::memory_order_relaxed), true);
}

void SearchEngine::runContentSearch(const Job& job)
{
    QElapsedTimer timer;
    timer.start();
    const Request& request = job.request;
    const bool byTime = request.rankBy != RankBy::Match;
    const FileTime until = trustedUntil(); // candidates by time: one dated ahead as not known
    emit resultsReady(job.id, {}, 0, 0);
    if (request.text.trimmed().isEmpty()) {
        emit contentProgress(job.id, 0, 0, true);
        return;
    }
    // Stopped by a newer search: said in the log when that took long, with
    // what it was doing then (GitHub #115: a search waited for it). No paths
    // and no words: what kind of file held it up, and for how long.
    const char* phase = "looking for the folders named";
    const auto enter = [&](const char* next) {
        if (!isStale(job.id))
            phase = next; // else the one it was stopped in stays
    };
    // Of the files in hand as it stopped, the slowest: its milliseconds times
    // two, plus one for a document (one value, so both are of the same file).
    std::atomic<long long> slowestFile {0};
    const auto stopLog = qScopeGuard([&] {
        using Clock = std::chrono::steady_clock;
        const Clock::time_point leftBehind {Clock::duration(m_scanLeftBehindAt.load())};
        if (!isStale(job.id) || leftBehind < job.submitted)
            return; // not stopped by a request (the time is an earlier scan's)
        if (const auto took = Clock::now() - leftBehind; took > 1s) {
            const long long file = slowestFile.load();
            qWarning("WinShun: a content scan took %lld ms to stop (%s; the slowest file in hand %lld ms, %s)",
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(took).count()), phase,
                file / 2, file % 2 ? "a document" : "text");
        }
    });
    const auto index = m_index->index();
    // Where it looks, and what for: "年度报告 abc/" in the folders named abc.
    // Named, and none found there (a path not in the index): nowhere, not
    // everywhere.
    ScopeFolders scope;
    ContentScope where;
    {
        // Long reads (FileIndex::longReadLock): a writer waiting meanwhile
        // waits at its gate, not in front of the name searches typed now.
        const auto lock = index->longReadLock();
        where = resolveScope(*index, request, scanPool(), [&] { return isStale(job.id); }, scope);
    }
    if (isStale(job.id))
        return;
    emit contentScope(job.id, where);
    // A name no folder has is among the words (Status::Words): no scope of its own.
    const bool scoped = request.contentSet != ContentSet::Given
        && std::ranges::any_of(where.places, [](const ContentScope::Place& p) { return p.status != ContentScope::Status::Words; });
    // What for: words, either of some ("马上|立即"), regular expressions
    // (GitHub #295). One that cannot be read finds nothing: the launcher
    // says why (ContentPattern::error).
    const ContentPattern pattern = contentPattern(where.words, request.regex);
    const QStringList terms = pattern.words(); // for ranking: those in a file's name
    if (pattern.isEmpty() || (scoped && scope.folders.empty())) {
        emit contentProgress(job.id, 0, 0, true);
        return;
    }

    // Candidates: the files of the chosen types, not cloud placeholders. Only
    // their ids are kept (there can be millions: every .js under
    // node_modules); a file's path is looked up when it is read, and the ids
    // are pinned until then. The content index answers for the files it
    // knows without opening them: those it says match are read first (for
    // the line and snippet), then the ones it does not know, your own files
    // before the rest. Those are read whole and handed to the content index
    // (ContentIndexer::Intake): the next search knows them. Ranked by time,
    // the newest (or oldest) first within those two, so that the matches
    // kept when there are too many are the ones listed first.
    struct Candidate {
        EntryId id;
        std::uint8_t order; // lower first
        bool indexed; // the content index knows it
        FileTime modified; // knownTime: 0 when not known
        bool remote = false; // on a share or in WSL: its text as indexed, the file never opened (GitHub #114)
        bool fresh = false; // Request::contentIndexedOnly, and read all the same: written lately (kFresh*)
    };
    using ContentSet = SearchEngine::ContentSet;
    const ContentSet set = request.contentSet;
    const bool oneOff = set != ContentSet::Listed; // a part passed over, read this once (see ContentSet)
    // The kinds of text the list leaves out: counted as the candidates are
    // picked, or (ContentSet::OtherTypes) the candidates themselves.
    const OtherTextTypes otherTypes(request.contentExtensions);
    const QStringList listed
        = request.contentDocuments ? request.contentExtensions + documentExtensions() : request.contentExtensions;
    const ContentFilter filter {ExtensionFilter(set == ContentSet::OtherTypes ? otherTypes.extensions() : listed),
        request.contentInLowPriority || set == ContentSet::LowPriority};
    const ExtensionFilter skipped(request.excludedTypes); // packed once, asked of each candidate
    const ExtensionFilter onlyTypes(request.contentTypes); // the kinds 内容 is narrowed to; empty: any
    // The files named among the words ("ext:py", "*.md"): by their names, as a name search.
    const ParsedQuery typedFiles = parseQuery(where.files.join(u' '));
    const std::optional<NameMatcher> onlyFiles
        = typedFiles.isEmpty() || !typedFiles.error.isEmpty() ? std::nullopt : std::optional<NameMatcher>(std::in_place, typedFiles, false,
            NameMatcher::spellingFor(request.matchChineseVariants));
    const std::vector<std::string> skippedNames = foldedExtensions(request.excludedFileNames);
    // The quick filters: a file to read is one they let through, by its name,
    // folders, size and time, as a name search would.
    std::vector<NameMatcher> conditions;
    for (const ParsedQuery& condition : parseConditions(request.conditions))
        conditions.emplace_back(condition, false, NameMatcher::Spelling::Literal);
    const std::shared_ptr<const HiddenFolders> hiddenFolders = m_index->hiddenFolders(); // GitHub #351
    const auto content = m_index->contentIndex();
    const ContentIndex::SearchGuard searching(content.get()); // the content indexer waits meanwhile
    std::vector<Candidate> candidates;
    int ruledOut = 0;
    // What the scan passes over, told once it has looked at every candidate
    // (contentLeftOut), so that each part can be asked for after all. The
    // files over the size limit by path: the content index knows some as
    // such, the rest are seen when opened (largeMutex: by the readers).
    ContentLeftOut leftOut;
    std::mutex largeMutex;
    FileIndex::IdPin pin;
    {
        const auto lock = index->readLock();
        pin = index->pinIds(); // from here on the index is not compacted: the content index's ids stay its own
    }
    // Not under the lock: the content index may have to be read from disk
    // first (on a hard disk, one that may first have to spin up), and the
    // index would wait for that, and name searches behind it.
    QElapsedTimer lookupTimer;
    lookupTimer.start();
    enter("asking the content index");
    const ContentIndex::Lookup lookup = content && !oneOff ? content->lookup(pattern) : ContentIndex::Lookup();
    enter("picking the files to read");
    if (lookupTimer.elapsed() > 50) // a few milliseconds from the cache: it was read off the disk
        m_index->prewarmSoon(std::chrono::seconds(5));
    if (isStale(job.id))
        return;
    // Where a file is, for ranking (contentRelevance): your own folders
    // first, then elsewhere, hidden ones, system and program folders.
    const auto priorityOf = [](const EntryScan& e, EntryId id, UnderFolder& inProfile) -> std::uint8_t {
        if (e.flags & EntryFlag::LowPriority)
            return 3;
        if (e.flags & EntryFlag::Hidden)
            return 2;
        return inProfile(id) ? 0 : 1;
    };
    const auto personalFolders = win32::userFolders();
    const auto localFolders = m_index->contentIndexer()->options().localFolders;
    const OwnFolders unread = m_index->contentIndexer()->options().unread;
    if (set == ContentSet::Given) {
        // The files asked for, as they are now; none as the content index
        // knows it (as too large, or as it was when it fit the limit).
        const auto lock = index->readLock();
        UnderFolder inProfile(*index, personalFolders);
        std::optional<UnderFolder> localScope;
        if (!localFolders.empty())
            localScope.emplace(*index, localFolders);
        for (const QString& file : request.contentOnly) {
            const EntryId id = index->findPath(file.toStdWString());
            if (id == kNoEntry || index->scan(id).isDeleted())
                continue;
            if (localScope && !(index->scan(id).flags & EntryFlag::Remote) && !(*localScope)(id))
                continue;
            candidates.push_back({id, priorityOf(index->entry(id), id, inProfile), false,
                byTime ? sortTime(index->modified(id), until) : FileTime {0}});
        }
    } else {
        // Every entry is looked at: a chunk of them per worker (on one
        // thread, 3 million take some 15 ms). On the way, what is passed
        // over is counted (ContentLeftOut): the files of listed types in
        // system and program folders, and the files of text types not listed,
        // each kind of those on its own (the hint names the most numerous).
        const auto lock = index->longReadLock(); // the whole index: see resolveScope above
        constexpr std::uint32_t kMatch = ContentIndex::Lookup::kMatch;
        std::vector<std::vector<Candidate>> found(index->chunkCount());
        std::vector<int> ruledOutOf(index->chunkCount(), 0);
        std::vector<std::vector<EntryId>> largeOf(index->chunkCount());
        std::vector<int> lowPriorityOf(index->chunkCount(), 0);
        std::vector<int> remoteOf(index->chunkCount(), 0);
        std::vector<int> deferredOf(index->chunkCount(), 0);
        // contentIndexedOnly: those written lately, by when (kFresh*).
        std::vector<std::vector<std::pair<FileTime, Candidate>>> freshOf(index->chunkCount());
        const auto freshSince = static_cast<std::int64_t>(QDateTime::currentSecsSinceEpoch()) - kFreshSeconds;
        const ExtensionFilter documentTypes(documentExtensions());
        std::vector<std::vector<int>> otherTypesOf(index->chunkCount()); // per kind (otherTypes.count()), made when first met
        const bool bounded = request.filter.byTime() || request.filter.bySize(); // the panel's: when written, how large
        scanPool().parallelFor(index->chunkCount(), [&](std::size_t c) {
            if (isStale(job.id))
                return;
            UnderFolder inProfile(*index, personalFolders);
            UnderFolders inScope(*index, scope);
            std::optional<UnderFolder> localScope;
            if (!localFolders.empty())
                localScope.emplace(*index, localFolders);
            std::vector<NameMatcher::Folders> conditionFolders(conditions.size());
            NameMatcher::Folders onlyFilesFolders;
            HiddenFolders::Memo hiddenMemo;
            UnderOwn own(*index, unread);
            const auto first = static_cast<EntryId>(c << FileIndex::kChunkBits);
            auto k = static_cast<std::size_t>(std::lower_bound(lookup.known.begin(), lookup.known.end(), first,
                [](std::uint32_t known, EntryId id) { return (known & ~kMatch) < id; }) - lookup.known.begin());
            const auto entries = index->scanChunk(c);
            for (std::size_t i = 0; i < entries.size(); ++i) {
                const EntryScan& e = entries[i];
                const auto id = static_cast<EntryId>(first + i);
                if (localScope && !(e.flags & EntryFlag::Remote) && !(*localScope)(id))
                    continue;
                // Outside the folders named: neither read nor counted as passed over.
                const auto within = scoped ? inScope(id) : UnderFolders::Where::Inside;
                if (within == UnderFolders::Where::Outside)
                    continue;
                const bool aside = within == UnderFolders::Where::InsideAside; // a system folder named: read
                if (set == ContentSet::LowPriority && (aside || !(e.flags & EntryFlag::LowPriority)))
                    continue; // only those: the rest were read
                // Win顺's own files are read only where their folder is named.
                if (!aside && (e.flags & EntryFlag::LowPriority) && own(id))
                    continue;
                std::string_view name;
                std::size_t extLength = 0;
                bool remote = false;
                const ContentVerdict verdict = filter.classify(*index, e, name, extLength);
                // Not of the kinds chosen: neither read nor counted as passed over.
                if (verdict != ContentVerdict::Never && !onlyTypes.empty() && !onlyTypes.matches(name, extLength))
                    continue;
                // Nor of the files typed: the same.
                if (verdict != ContentVerdict::Never && onlyFiles
                    && onlyFiles->match(*index, e, onlyFilesFolders, static_cast<EntryId>(first + i)) < 0)
                    continue;
                switch (verdict) {
                case ContentVerdict::Never:
                    continue;
                case ContentVerdict::Remote:
                    // On a share or in WSL (GitHub #114): looked through as
                    // the content index has it, never opened here; not in a
                    // part read this once, which the index does not answer.
                    if (oneOff)
                        continue;
                    remote = true;
                    break;
                case ContentVerdict::LowPriority:
                    if (aside)
                        break;
                    ++lowPriorityOf[c];
                    continue;
                case ContentVerdict::OtherType:
                    // Of a kind the one-off over them would read: where this scan looks.
                    if (set == ContentSet::Listed && (filter.includeLowPriority || aside || !(e.flags & EntryFlag::LowPriority))) {
                        if (const int t = otherTypes.indexOf(name, extLength); t >= 0) {
                            if (otherTypesOf[c].empty())
                                otherTypesOf[c].assign(otherTypes.count(), 0);
                            ++otherTypesOf[c][static_cast<std::size_t>(t)];
                        }
                    }
                    continue;
                case ContentVerdict::Read:
                    break;
                }
                // A skipped type or name (Settings): neither read nor counted as passed over.
                if (!skipped.empty() && skipped.matches(name, extLength))
                    continue;
                if (!skippedNames.empty() && nameMatchesAny(name, skippedNames))
                    continue;
                if (bounded && !request.filter.fits(index->modified(id), index->size(id), false))
                    continue; // neither read nor counted as passed over
                bool let = true;
                for (std::size_t m = 0; let && m < conditions.size(); ++m)
                    let = conditions[m].match(*index, e, conditionFolders[m], id) >= 0;
                if (!let || (hiddenFolders && hiddenFolders->hides(*index, e, hiddenMemo)))
                    continue; // the same
                bool indexed = false;
                bool likely = false;
                while (k < lookup.known.size() && (lookup.known[k] & ~kMatch) < id)
                    ++k;
                // On a share or in WSL, written to since it was read (another
                // size or time as listed; read again a while later,
                // ShareContent::kReadAgain): what the index has is not the
                // file's, neither a match nor a miss. Not read yet, then
                // (GitHub #114).
                if (k < lookup.known.size() && (lookup.known[k] & ~kMatch) == id)
                    indexed = !remote || content->docStamp(id) == remotecontent::stampOf(*index, id);
                if (indexed) {
                    // Known to be over the size limit: left out whatever the
                    // phrase (opening it would only find that out again).
                    if (!lookup.large.empty() && std::ranges::binary_search(lookup.large, id)) {
                        if (!remote) // a share's is not offered (the hint's search would read it over the network)
                            largeOf[c].push_back(id);
                        ++ruledOutOf[c];
                        continue;
                    }
                    if (lookup.usable) {
                        if (!(lookup.known[k] & kMatch)) {
                            ++ruledOutOf[c];
                            continue;
                        }
                        likely = true;
                    }
                }
                if (remote && !indexed) {
                    ++remoteOf[c];
                    continue;
                }
                if (request.contentIndexedOnly && (!indexed || !lookup.usable)) {
                    // Written (or made: a copy keeps its time) lately, and not
                    // read by the indexer yet: it waits while the search box is
                    // open, and someone may search right after saving. Plain
                    // text, small, closed (its size known) and in sight only:
                    // documents never, as an automatic search starts no
                    // WinShunExtract.exe (#153); kFresh* for the rest.
                    const FileTime written = std::max(knownTime(index->modified(id)), knownTime(index->created(id)));
                    const FileSize size = index->size(id);
                    const std::uint8_t priority = priorityOf(e, id, inProfile);
                    const std::int64_t most
                        = request.contentSizeLimits.bytes[ContentSizeLimits::kindOf(name.substr(name.size() - extLength))];
                    const std::uint64_t limit = most > 0 ? std::min(kFreshBytes, static_cast<std::uint64_t>(most)) : kFreshBytes;
                    if (lookup.usable && priority <= 1 && written >= freshSince && written <= until
                        && !documentTypes.matches(name, extLength) && size != kUnknownSize && unpackSize(size) <= limit) {
                        freshOf[c].push_back({written,
                            {id, static_cast<std::uint8_t>(4 + priority), false,
                                byTime ? sortTime(index->modified(id), until) : FileTime {0}, false, true}});
                        continue;
                    }
                    ++deferredOf[c];
                    continue;
                }
                const std::uint8_t priority = priorityOf(e, id, inProfile);
                found[c].push_back({id, static_cast<std::uint8_t>(likely ? priority : 4 + priority), indexed,
                    byTime ? sortTime(index->modified(id), until) : FileTime {0}, remote});
            }
        });
        if (isStale(job.id))
            return;
        std::size_t count = 0;
        for (const auto& f : found)
            count += f.size();
        candidates.reserve(count);
        std::vector<int> otherCounts(otherTypes.count(), 0);
        for (std::size_t c = 0; c < found.size(); ++c) {
            candidates.insert(candidates.end(), found[c].begin(), found[c].end());
            ruledOut += ruledOutOf[c];
            for (const EntryId id : largeOf[c])
                leftOut.large.append(QString::fromStdWString(index->wpath(id)));
            leftOut.lowPriority += lowPriorityOf[c];
            leftOut.remote += remoteOf[c];
            leftOut.deferred += deferredOf[c];
            for (std::size_t t = 0; t < otherTypesOf[c].size(); ++t)
                otherCounts[t] += otherTypesOf[c][t];
        }
        // Of the files written lately, the newest: the rest wait for the indexer.
        std::vector<std::pair<FileTime, Candidate>> fresh;
        for (const auto& f : freshOf)
            fresh.insert(fresh.end(), f.begin(), f.end());
        std::ranges::sort(fresh, [](const auto& a, const auto& b) {
            return a.first != b.first ? a.first > b.first : a.second.id < b.second.id;
        });
        const std::size_t freshRead = std::min(fresh.size(), kFreshFiles);
        for (std::size_t i = 0; i < freshRead; ++i)
            candidates.push_back(fresh[i].second);
        leftOut.deferred += static_cast<int>(fresh.size() - freshRead);
        // The kinds not listed, the most numerous first; the hint names a few.
        std::vector<std::size_t> kinds;
        for (std::size_t t = 0; t < otherCounts.size(); ++t) {
            if (otherCounts[t] > 0)
                kinds.push_back(t);
        }
        std::ranges::stable_sort(kinds, [&](std::size_t a, std::size_t b) { return otherCounts[a] > otherCounts[b]; });
        for (const std::size_t t : kinds) {
            leftOut.otherTypes += otherCounts[t];
            if (leftOut.otherExtensions.size() < 3)
                leftOut.otherExtensions.append(otherTypes.extension(t));
        }
    }
    enter("putting the files in order");
    if (byTime) {
        const bool newest = request.rankBy == RankBy::Newest;
        std::stable_sort(candidates.begin(), candidates.end(), [newest](const Candidate& a, const Candidate& b) {
            if ((a.order < 4) != (b.order < 4))
                return a.order < 4;
            if (a.modified != b.modified) {
                if (a.modified == 0 || b.modified == 0)
                    return b.modified == 0;
                return newest ? a.modified > b.modified : a.modified < b.modified;
            }
            return a.order < b.order;
        });
    } else {
        std::stable_sort(candidates.begin(), candidates.end(),
            [](const Candidate& a, const Candidate& b) { return a.order < b.order; });
    }

    const ContentScanner scanner(pattern);
    const std::int64_t now = QDateTime::currentSecsSinceEpoch();
    // Before the reads, gone once they are done. Not for a part read this
    // once: the index is to stay as it is about those files (see ContentSet).
    ContentIndexer::Intake intake(oneOff ? nullptr : m_index->contentIndexer());
    const int total = static_cast<int>(candidates.size()) + ruledOut;
    std::atomic<std::size_t> next {0};
    std::atomic<int> scanned {ruledOut};
    std::atomic<int> found {0};
    std::mutex batchMutex;
    SearchResults batch;
    std::mutex doneMutex;
    std::condition_variable doneCv;
    const int threadCount = static_cast<int>(
        std::clamp<std::size_t>(candidates.size(), 1, static_cast<std::size_t>(std::clamp(request.contentThreads, 1, 64))));
    int running = threadCount;

    const auto stale = [&] { return isStale(job.id); };
    const auto flush = [&](bool finished) {
        SearchResults out;
        {
            std::lock_guard lock(batchMutex);
            out.swap(batch);
        }
        if (stale())
            return;
        // In the list's order (the launcher places them among the rows it has).
        std::ranges::stable_sort(
            out, [&](const SearchResult& a, const SearchResult& b) { return rankedBefore(a, b, request.rankBy); });
        if (!out.isEmpty())
            emit contentResults(job.id, out);
        if (finished && !oneOff && scanned.load() == total) {
            // Every candidate was looked at (the scan did not stop at its
            // limit): the files left out for their size are all known.
            std::lock_guard lock(largeMutex);
            leftOut.indexExcluded = ruledOut;
            leftOut.elapsedMs = timer.elapsed();
            emit contentLeftOut(job.id, leftOut);
        }
        emit contentProgress(job.id, scanned.load(), total, finished);
    };

    enter("reading files");
    {
        std::vector<std::jthread> workers;
        workers.reserve(threadCount);
        for (int t = 0; t < threadCount; ++t) {
            workers.emplace_back([&] {
                ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                struct ResolvedMeta {
                    std::size_t index = 0;
                    std::wstring path;
                    FileTime modified = 0;
                    FileTime created = 0;
                    FileSize size = kUnknownSize;
                    bool gone = false;
                };
                constexpr std::size_t kMaxMetaBatch = 8;
                const std::size_t metaBatch = candidates.size() >= 64 ? kMaxMetaBatch : 1;
                std::array<ResolvedMeta, kMaxMetaBatch> metaBuf {};
                std::size_t metaAt = 0;
                std::size_t metaEnd = 0;
                while (!stale() && found.load() < request.maxContentResults) {
                    if (metaAt == metaEnd) {
                        const std::size_t from = next.fetch_add(metaBatch);
                        if (from >= candidates.size())
                            break;
                        const std::size_t count = std::min(metaBatch, candidates.size() - from);
                        {
                            const auto lock = index->readLock();
                            for (std::size_t k = 0; k < count; ++k) {
                                ResolvedMeta& m = metaBuf[k];
                                const EntryId cid = candidates[from + k].id;
                                m.index = from + k;
                                m.gone = index->scan(cid).isDeleted();
                                if (!m.gone) {
                                    m.path = index->wpath(cid); // as it is now: it may have moved
                                    m.modified = index->modified(cid);
                                    m.created = index->created(cid);
                                    m.size = index->size(cid);
                                }
                            }
                        }
                        metaAt = 0;
                        metaEnd = count;
                    }
                    const ResolvedMeta& meta = metaBuf[metaAt++];
                    const Candidate& candidate = candidates[meta.index];
                    // The file in hand as the scan is stopped: how long it held it up (stopLog).
                    const auto fileStart = std::chrono::steady_clock::now();
                    bool fileIsDocument = false;
                    const auto inHand = qScopeGuard([&] {
                        if (!stale())
                            return;
                        const long long took = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - fileStart).count();
                        const long long mine = took * 2 + (fileIsDocument ? 1 : 0);
                        long long slowest = slowestFile.load();
                        while (mine / 2 > slowest / 2 && !slowestFile.compare_exchange_weak(slowest, mine)) {
                        }
                    });
                    if (m_slowReads > 0ms)
                        std::this_thread::sleep_for(m_slowReads); // WINSHUN_SLOW_READS: a disk that keeps it waiting
                    const bool gone = meta.gone;
                    const std::wstring& path = meta.path;
                    const FileTime modified = meta.modified;
                    const FileTime created = meta.created;
                    const FileSize size = meta.size;
                    if (gone) {
                        scanned.fetch_add(1);
                        continue;
                    }
                    const std::int64_t maxBytes = request.contentSizeLimits.of(path);
                    std::optional<ContentMatch> match;
                    doctext::Location location;
                    bool overLimit = false; // more than maxBytes: left unread
                    bool unreadable = false;
                    const bool document = isDocumentPath(path);
                    fileIsDocument = document;
                    const auto scanText = [&](const doctext::DocText& text) {
                        std::size_t at = 0;
                        const std::string& s = text.text;
                        return scanner.scan(
                            [&](char* buffer, std::size_t capacity) {
                                const std::size_t n = std::min(capacity, s.size() - at);
                                std::memcpy(buffer, s.data() + at, n);
                                at += n;
                                return n;
                            },
                            ContentScanner::kChunkBytes, stale);
                    };
                    if (candidate.remote) {
                        // Its text as the index keeps it, a text file's too: no
                        // network, nor the server at all. None now (read
                        // again since, its contents turned off): passed over.
                        if (const std::optional<doctext::DocText> text = content->textOf(candidate.id)) {
                            match = scanText(*text);
                            if (match && document)
                                location = doctext::locate(*text, static_cast<std::uint32_t>(match->line));
                        }
                    } else if (document) {
                        // Its text as the index keeps it; else read now (not
                        // indexed yet, changed since, or on a volume not
                        // followed), and kept for next time if it can be.
                        std::optional<doctext::DocText> text
                            = candidate.indexed ? content->textOf(candidate.id) : std::nullopt;
                        if (!text && request.contentIndexedOnly) {
                            // A missing/corrupt cache is not permission to
                            // parse documents during an automatic search.
                            std::lock_guard lock(largeMutex);
                            ++leftOut.deferred;
                        } else if (!text && intake.wants(path)) {
                            const std::uint64_t since = intake.since();
                            ContentIndexer::FileText read
                                = ContentIndexer::readFile(path, maxBytes, stale, &documents());
                            intake.take(candidate.id, read, since);
                            text = std::move(read.document);
                            overLimit = read.large;
                        } else if (!text) {
                            DocExtractor::Result read = documents().extractFile(path, maxBytes, stale);
                            if (read.status == extractproto::Status::Ok)
                                text = std::move(read.text);
                            overLimit = read.large;
                        }
                        if (text) {
                            if (text->truncated) {
                                std::lock_guard lock(largeMutex);
                                ++leftOut.truncated;
                            }
                            match = scanText(*text);
                            if (match)
                                location = doctext::locate(*text, static_cast<std::uint32_t>(match->line));
                        } else if (!request.contentIndexedOnly && !overLimit && !stale()) {
                            unreadable = true;
                        }
                    } else if (!candidate.indexed && intake.wants(path)) {
                        const std::uint64_t since = intake.since();
                        ContentIndexer::Scanned read = ContentIndexer::scanFile(path, maxBytes, scanner, stale);
                        intake.take(candidate.id, read.text, since);
                        match = std::move(read.match);
                        overLimit = read.text.large;
                        unreadable = read.text.error != 0 && !overLimit;
                    } else {
                        match = scanner.scanFile(path, maxBytes, stale, &overLimit, &unreadable);
                    }
                    if (unreadable && candidate.fresh) {
                        // Still held by its writer, most likely: the indexer reads it later.
                        std::lock_guard lock(largeMutex);
                        ++leftOut.deferred;
                    } else if (unreadable) {
                        std::lock_guard lock(largeMutex);
                        ++leftOut.unreadable;
                        if (leftOut.unreadableSamples.size() < 50) leftOut.unreadableSamples.append(QString::fromStdWString(path));
                    }
                    if (overLimit) {
                        std::lock_guard lock(largeMutex);
                        leftOut.large.append(QString::fromStdWString(path));
                    }
                    scanned.fetch_add(1);
                    if (!match)
                        continue;
                    SearchResult r;
                    r.path = QString::fromStdWString(path);
                    r.name = r.path.mid(r.path.lastIndexOf(u'\\') + 1);
                    r.modified = modified;
                    r.created = knownTime(created);
                    if (size != kUnknownSize) r.size = static_cast<std::int64_t>(unpackSize(size));
                    // Found in what was indexed while its share answered: dimmed as its name rows are.
                    r.offline = candidate.remote && m_index->shares().offline(path);
                    r.line = match->line;
                    if (document) {
                        switch (location.kind) {
                        case doctext::PlaceKind::Page:
                            r.where = SearchResult::Where::Page;
                            break;
                        case doctext::PlaceKind::Slide:
                            r.where = SearchResult::Where::Slide;
                            break;
                        case doctext::PlaceKind::Row:
                            r.where = SearchResult::Where::Row;
                            r.sheet = QString::fromUtf8(location.sheet);
                            break;
                        case doctext::PlaceKind::None:
                            r.where = SearchResult::Where::Document;
                            break;
                        }
                        r.placeNumber = static_cast<int>(location.number);
                    }
                    r.snippet = match->snippet;
                    r.snippetMatches = std::move(match->matches);
                    r.relevance = contentRelevance(*match, terms, r.name, candidate.order & 3,
                        modified ? now - static_cast<std::int64_t>(modified) : -1);
                    std::lock_guard lock(batchMutex);
                    if (found.load() < request.maxContentResults) {
                        batch.push_back(std::move(r));
                        found.fetch_add(1);
                    }
                }
                {
                    std::lock_guard lock(doneMutex);
                    --running;
                }
                doneCv.notify_all();
            });
        }

        // The first matches go out once they fill the window or 50 ms have
        // passed (a new query's rows replace the last one's with them: one
        // row alone would flash), or, later than that, as soon as there is
        // one (not at the next 100 ms tick); the rest every 100 ms.
        const auto start = std::chrono::steady_clock::now();
        bool first = true;
        for (;;) {
            std::unique_lock lock(doneMutex);
            if (doneCv.wait_for(lock, first ? 5ms : 100ms, [&] { return running == 0; }))
                break;
            lock.unlock();
            if (first) {
                std::size_t ready = 0;
                {
                    std::lock_guard batchLock(batchMutex);
                    ready = static_cast<std::size_t>(batch.size());
                }
                if (ready == 0 || (ready < kFirstContentBatch && std::chrono::steady_clock::now() - start < 50ms))
                    continue;
                first = false;
            }
            flush(false);
        }
    }
    flush(true);
    if (!request.contentIndexedOnly && request.contentSet == ContentSet::Listed && !isStale(job.id)
        && found.load() < request.maxContentResults) {
        std::lock_guard lock(m_mutex);
        m_drivesFor = job.id;
        ensureDrivesWorkerLocked();
        m_cv.notify_all();
    }
    enter("giving its memory back");
    candidates = decltype(candidates)(); // free them before compacting (`= {}` keeps the capacity)
    ::HeapCompact(::GetProcessHeap(), 0); // return the scan's scratch memory to the OS
}

QString helpSearchQuery(const QString& text)
{
    QString s = text;
    s.replace(QChar(0x3000), u' ');
    s = s.trimmed();
    if (s.isEmpty())
        return {};
    const auto isSep = [](QChar c) { return c == u' ' || c == u':' || c == u'：'; };
    // Explicit help/question prefixes followed by a space or colon ("帮助 预览", "help hotkey", "bz 剪贴板").
    static constexpr QStringView kSpaced[] {
        u"how to", u"怎么用", u"帮助", u"怎么", u"如何", u"用法", u"功能", u"教程", u"说明", u"求助", u"guide", u"help", u"how", u"bz",
    };
    for (const QStringView prefix : kSpaced) {
        if (s.compare(prefix, Qt::CaseInsensitive) == 0)
            return {};
        if (s.size() > prefix.size() && s.startsWith(prefix, Qt::CaseInsensitive) && isSep(s[prefix.size()])) {
            qsizetype pos = prefix.size();
            while (pos < s.size() && isSep(s[pos]))
                ++pos;
            return cleanHelpTopic(QStringView(s).mid(pos));
        }
    }
    // Natural Chinese question starters written without a space ("怎么改快捷键", "如何同步", "帮助截图").
    static constexpr QStringView kDirect[] {u"怎么用", u"帮助", u"怎么", u"如何"};
    for (const QStringView prefix : kDirect) {
        if (s.size() > prefix.size() && s.startsWith(prefix))
            return cleanHelpTopic(QStringView(s).mid(prefix.size()));
    }
    return {};
}

} // namespace ws

#include "moc_SearchEngine.cpp"
