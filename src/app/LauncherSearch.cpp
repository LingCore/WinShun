// Launcher's search: what is asked of the index, the file contents, the drives and the web, and the rows made of it.
#include "Launcher.h"
#include "LauncherParts.h"
#include "ResultColumns.h"
#include "Wsl.h"
#include "CommandLaunch.h"
#include "Details.h"
#include "FileIndex.h"
#include "FilePreview.h"
#include "History.h"
#include "Host.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Merge.h"
#include "ZeroCode.h"
#include "PathText.h"
#include "Query.h"
#include "SearchEngine.h"
#include "Switches.h"
#include "RunLine.h"
#include "SystemCatalog.h"
#include "ToastPolicy.h"
#include "TrayPrograms.h"
#include "Unc.h"
#include "WebDav.h"
#include "platform/FileManagers.h"
#include "platform/Power.h"
#include "platform/Shell.h"
#include "platform/WindowSearch.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <windows.h>

#include <algorithm>
#include <numeric>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace launcherparts;

namespace {

constexpr int kMaxPages = 16;

// Ranked by time: where a content match goes among `count` rows (`at(i)`
// reads one). Among the files, name and content matches alike, in their
// order; not among apps, places, web shortcuts, plugins' rows or folders,
// and never above `floor`. With no file at or below it: before the folders
// at the end (files first), else at the end.
template <typename At>
int timePlace(int count, At at, const SearchResult& r, int floor, RankBy by, KindOrder kindOrder)
{
    int lastFile = -1;
    for (int row = floor; row < count; ++row) {
        const SearchResult& x = at(row);
        if (x.isApp() || x.isDir)
            continue;
        if (rankedBefore(r, x, by))
            return row;
        lastFile = row;
    }
    if (lastFile >= 0)
        return lastFile + 1;
    int row = count;
    while (kindOrder == KindOrder::FilesFirst && row > floor && at(row - 1).isDir)
        --row;
    return row;
}

} // namespace

bool Launcher::busy() const
{
    const auto state = m_index->state();
    return state == IndexService::State::Loading || state == IndexService::State::Building
        || (m_contentRunning && !m_quiet) || m_walkRunning
        // Past a moment (m_slowSearch, m_pluginWait): the search, or the plugins
        // still to answer it. The footer's words leave these to the divider.
        || (m_searchSlow && m_replacePending) || (m_pluginSlow && !m_pluginPending.isEmpty());
}

qreal Launcher::progress() const
{
    // While the index is still being built, that is the work going on.
    if (!m_contentRunning || m_quiet || m_contentTotal <= 0 || m_index->state() != IndexService::State::Ready)
        return -1;
    return std::clamp(qreal(m_contentScanned) / m_contentTotal, 0.0, 1.0);
}

bool Launcher::moreAvailable() const
{
    // Not while a hint's one-off search runs: its rows reaching the end of
    // the list would ask for a page more, which would cut it short.
    return (m_moreNames || m_moreContent) && m_pages < kMaxPages && m_haveResults && !m_replacePending && !m_keyword
        && m_hintRunning.isEmpty();
}

void Launcher::loadMore()
{
    if (!moreAvailable() || searching() || !m_window || !m_window->isVisible())
        return;
    ++m_pages;
    search(true);
}

bool Launcher::hintsSettled() const
{
    if (!m_haveResults || m_replacePending || m_keyword || searchText().isEmpty())
        return false;
    return m_quiet || (!m_pending && !m_contentRunning && !m_walkRunning && !m_contentDebounce.isActive());
}

// Nothing found for words typed in 全部: the row that searches the web for
// them, with the first site of the user's list that searches (the one the
// OCR's 网页搜索 uses too). Not for what is not plain words to look up: a
// folder typed in or a path, a filter, a regular expression, a mistake in
// the query, a command's or a site's keyword (those have their own rows).
std::optional<SearchResult> Launcher::webFallbackRow() const
{
    const QString words = m_query.trimmed();
    if (!m_webFallback || m_scope != All || m_panel || m_folderSearch || m_keyword || m_filePrefix || m_regexMode
        || words.isEmpty() || !m_queryError.isEmpty() || !m_typingPrefix.isEmpty() || !typedQuick().filters.isEmpty()
        || typedKeyword(m_web, m_query) || words.contains(QDir::separator()) || words.contains(u'/') || runLine()
        || favoriteFolderKeyword())
        return std::nullopt;
    const qsizetype first = defaultWebSearch(m_web);
    if (first < 0)
        return std::nullopt;
    const WebShortcut& web = m_web[first];
    SearchResult r; // as SearchEngine's fromWeb makes a search's row
    r.name = web.name;
    r.path = webPath(web.keyword, words);
    r.app = AppKind::Web;
    r.target = web.searchUrl(words);
    r.keyword = web.keyword;
    r.words = words;
    r.icon = web.iconRef();
    return r;
}

// A web address typed in 全部 (GitHub #171): the row that opens it, with the
// web search plugin on. Listed with what else the words find, never in
// place of it: which one Enter means is the user's to see and choose.
std::optional<SearchResult> Launcher::webAddressRow() const
{
    if (m_web.isEmpty() || m_scope != All || m_panel || m_folderSearch || m_keyword || m_filePrefix || m_regexMode
        || !m_queryError.isEmpty() || !m_typingPrefix.isEmpty() || !typedQuick().filters.isEmpty() || typedKeyword(m_web, m_query)
        || runLine() || favoriteFolderKeyword())
        return std::nullopt;
    const QString words = m_query.trimmed();
    const std::optional<QString> address = typedWebAddress(words);
    if (!address)
        return std::nullopt;
    SearchResult r;
    r.name = words; // as typed: the row's second line says what opens
    r.path = webAddressPath(*address);
    r.app = AppKind::Web;
    r.target = *address;
    r.icon = *address; // its site's own
    r.exact = true;
    r.score = 1000; // as a typed keyword's row (SearchEngine's kTypedKeywordScore)
    return r;
}

std::optional<Launcher::RunTarget> Launcher::runLine() const
{
    if (m_scope != All || m_panel || m_filePrefix || m_regexMode)
        return std::nullopt;
    if (typedInFolder()) {
        const QString words = typingWords();
        if (const std::optional<QString> line = runline::typed(words)) {
            const bool signedRun = runline::hasSign(words);
            return RunTarget {*line, signedRun ? m_typingFolder : QString(), signedRun};
        }
        return std::nullopt;
    }
    if (!m_typingPrefix.isEmpty())
        return std::nullopt;
    if (const std::optional<QString> line = runline::typed(m_query)) {
        const bool signedRun = runline::hasSign(m_query);
        return RunTarget {*line, signedRun ? m_contextFolder : QString(), signedRun};
    }
    if (const std::optional<runline::TypedInFolder> inFolder = runline::typedInFolder(m_query))
        return RunTarget {inFolder->line, inFolder->folder, true};
    return std::nullopt;
}

bool Launcher::runPrompt() const
{
    if (m_keyword)
        return false;
    const std::optional<RunTarget> target = runLine();
    return target && target->line.isEmpty();
}

QString Launcher::runFolder() const
{
    if (m_keyword)
        return {};
    const std::optional<RunTarget> target = runLine();
    return target && !target->folder.isEmpty() ? folderLabel(target->folder) : QString();
}

void Launcher::resetContextFolder()
{
    m_contextFolderAsked = false;
    setContextFolder({});
}

void Launcher::setContextFolder(const QString& folder)
{
    const QString clean = folder.trimmed().isEmpty() ? QString() : pathtext::pathFromText(folder);
    if (m_contextFolder == clean)
        return;
    m_contextFolder = clean;
    if (const std::optional<RunTarget> target = m_keyword ? std::nullopt : runLine()) {
        showRows(runRows(*target), {});
        refreshStatus();
        refreshKeyHints();
    }
}

SearchResults Launcher::runRows(const RunTarget& target) const
{
    constexpr qsizetype kBefore = 8; // lines run before, under the one typed
    constexpr qsizetype kBeforeAlone = 20; // with the sign alone
    SearchResults rows;
    if (!target.line.isEmpty()) {
        rows.append(runline::row(target.line, target.folder));
        rows.last().exact = true;
        rows.last().score = 1000; // as a typed keyword's row (SearchEngine's kTypedKeywordScore)
    }
    if (!m_recordHistory)
        return rows;
    const qsizetype limit = rows.size() + (target.line.isEmpty() ? kBeforeAlone : kBefore);
    for (const QString& path : m_history->ranked({}, QDateTime::currentMSecsSinceEpoch())) {
        if (rows.size() >= limit)
            break;
        const QString before = runline::lineOf(path);
        if (before.isEmpty() || before == target.line || !before.contains(target.line, Qt::CaseInsensitive))
            continue;
        rows.append(runline::row(before, target.folder));
        rows.last().recent = true;
    }
    return rows;
}

RankBy Launcher::rankBy() const
{
    if (m_panel && m_panelSort.key == SortKey::Modified)
        return m_panelSort.descending ? RankBy::Newest : RankBy::Oldest;
    // The panel with nothing typed: ranked means nothing, the newest first.
    if (m_panel && m_panelSort.key == SortKey::Rank && searchText().isEmpty())
        return RankBy::Newest;
    // The sorts by a column are the names' (nameOrder); content matches stay as ranked.
    return sort() <= OldestFirst ? static_cast<RankBy>(sort()) : RankBy::Match;
}

SortOrder Launcher::nameOrder() const
{
    if (m_panel)
        return m_panelSort; // its columns; the sorts below are the compact list's
    // By time: ranked so (rankBy), the names in no other order.
    return sort() == NewestFirst || sort() == OldestFirst ? SortOrder {} : columnOrder(sort());
}

void Launcher::searchFor(const char* why, bool filesChanged)
{
    (filesChanged ? m_filesAsked : m_otherAsked) = true;
    m_searchAgainWhy = why;
    if (m_searchAgain.isActive())
        return; // one on its way takes this too
    constexpr qint64 kEvery = 1000;
    const qint64 since = m_lastSearchAgain.isValid() ? m_lastSearchAgain.elapsed() : kEvery;
    m_searchAgain.start(static_cast<int>(std::max<qint64>(0, kEvery - since)));
}

void Launcher::searchAgainNow()
{
    // What is under way searches the index as it is now: its rows come first
    // (asked again, they would never come while the background keeps changing).
    if (m_pending || m_contentRunning || m_walkRunning) {
        m_searchAgain.start(100);
        return;
    }
    if (!m_window || !m_window->isVisible()) {
        m_filesAsked = m_otherAsked = false; // showing the window searches again anyway
        return;
    }
    if ((m_rowsHeld || m_pointerOnRows) && !m_otherAsked) {
        m_searchAgain.start(100); // a menu opened on a row, or the pointer came onto them, meanwhile
        return;
    }
    m_lastSearchAgain.start();
    m_searchWhy = std::exchange(m_searchAgainWhy, nullptr);
    const bool files = std::exchange(m_filesAsked, false);
    const bool other = std::exchange(m_otherAsked, false);
    m_refreshFor = !files ? Refresh::No : other ? Refresh::Files : Refresh::FilesOnly;
    search();
}

bool Launcher::matchesShownRows() const
{
    if (!m_haveResults || m_replacePending)
        return false;
    const QString text = searchText();
    const std::optional<KeywordMode> keyword = m_filePrefix || m_scope == Apps ? std::nullopt : matchKeyword(m_query);
    const QString keywordKey = keyword ? keyword->pluginId + u'/' + keyword->commandId : QString();
    return text == m_shownText && m_scope == m_shownScope
        && fileExtensions() == m_shownExtensions && fileTypeFolders() == m_shownTypeFolders
        && rankBy() == m_shownRankBy && nameOrder() == m_shownOrder && (m_panel || sort() == m_shownSort)
        && m_kindOrder == m_shownKindOrder
        && m_preferredTypes == m_shownPreferredTypes && m_preferredFolders == m_shownPreferredFolders
        && keywordKey == m_shownKeyword
        && (m_scope != Content || (m_contentFolder == m_shownContentFolder && pickKey(m_contentPick) == m_shownPick
                                   && contentTypesKey() == m_shownContentTypes))
        && (!text.isEmpty() || (m_startList == m_shownStartList && m_newestFolders == m_shownNewestFolders && m_favoriteGroup == m_shownFavoriteGroup))
        && panelKey() == m_shownPanelKey
        && typingKey() == m_shownTyping && favoriteFolderKeywordKey() == m_shownFavoriteFolderKeyword
        && m_matchChineseVariants == m_shownChineseVariants
        && regexTerms() == m_shownRegex && m_fuzzyMode == m_shownFuzzyMode
        && (m_scope != Apps || m_appsView == m_shownAppsView);
}

// Nothing is cleared up front: the rows on screen stay until results replace
// them. Searching what is already shown again (the window reopens, the index
// changes) is a refresh: the rows are updated in place, and content matches
// from the last scan stay until the new scan has had a chance to find them.
void Launcher::search(bool more)
{
    m_deferredSearchRefresh = false;
    const QString openKey = openedKey();
    if (!m_openedWords.isEmpty() && openKey != m_openedWords) { // other words or empty-query panel filters: another search
        m_results.clearOpened();
        m_openedWords.clear();
    }
    const char* why = std::exchange(m_searchWhy, nullptr);
    const Refresh refreshFor = std::exchange(m_refreshFor, Refresh::No);
    const bool wasReplacing = m_replacePending && m_replaceClock.isValid();
    // A search its user asked for drops the footer's message; a refresh of the
    // same rows keeps it (已加入收藏夹 is followed by one at once).
    if (!why) {
        m_flash.clear();
        m_liveNote.stop(); // the rows come for what was asked, not for the files
    }
    m_contentDebounce.stop();
    m_slowSearch.stop();
    m_searchSlow = false;
    if (m_liveRefresh) { // the rows are of the files as they are now: nothing is waiting to show (nor again, as it was)
        m_filesSeen = fileStamp();
        m_pausedChanges = false; // held with 暂停, the list is up to date again as asked
        setChangesWaiting(false);
    }
    const QString text = searchText();
    // Sorted another way, or the other start list, the rows are new ones
    // (the first is selected). So is a plugin command's list in place of
    // the names' (or back): "=" and "= " are the same text trimmed.
    std::optional<KeywordMode> keyword = m_filePrefix || m_scope == Apps ? std::nullopt : matchKeyword(m_query);
    const std::optional<RunTarget> line = keyword ? std::nullopt : runLine();
    const QString error = keyword || line || typedKeyword(m_web, m_query) ? QString()
        : m_scope == Content ? contentPattern(splitContentQuery(text, m_regexMode).words, m_regexMode).error
        : parseQuery(nameText(), regexTerms()).error;
    if (m_queryError != error) {
        m_queryError = error;
        emit queryErrorChanged();
    }
    // The folder typed in, first or alone (typingKey), is a list of its own too.
    m_refresh = matchesShownRows();
    m_replacePending = !m_refresh;
    if (m_replacePending) {
        if (!wasReplacing) { // the rows on screen just became another query's
            m_replaceClock.start();
            m_replaceAsks = 0;
            m_replaceWhy.clear();
        } else { // asked again before the new rows came
            ++m_replaceAsks;
            const QString reason = why ? QString::fromLatin1(why) : u"typed on, or another choice"_s;
            if (!m_replaceWhy.contains(reason))
                m_replaceWhy.append(reason);
        }
    }
    // The text is the one shown (another scope, order, kind of file): nobody
    // is typing, so a content scan starts at once, without waiting for a pause.
    m_contentAtOnce = m_refresh || text == m_shownText;
    // A page more of what is listed, or (anything else asking again) the
    // pages there are; a new list starts with one.
    m_loadingMore = more && m_refresh;
    m_hintRunning.clear(); // superseded, as any search is by what follows
    m_walkRunning = false;
    if (!m_refresh) {
        m_pages = 1;
        m_moreNames = false;
        m_moreContent = false;
        m_leftOut = {};
        m_nameLeftOut = {};
        m_webFallbackOnly = false;
        m_drives.clear();
        m_excludedNow.clear(); // a search of its own: the folder is out of it, the note has said it
        m_hintsTaken.clear();
        m_leftOutFound.clear();
        m_extraNames = 0;
        m_dataUnlisted = 0;
        m_dataIncomplete = false;
        m_countByType = false;
        m_approximate = false;
        m_approximateFuzzy = false;
    }
    if (m_scope == Apps) {
        showApps();
        return;
    }
    if (line) {
        // A line to run: its row and the lines run before. Nothing is
        // searched for it, and no plugin or site asked.
        startPluginQuery(m_query, std::nullopt);
        suggest();
        m_withContent = false;
        m_unconfirmed.clear();
        m_quiet = false;
        m_engine->cancel();
        m_requestId = 0;
        m_pending = false;
        m_contentRunning = false;
        showRows(runRows(*line), {});
        refreshStatus();
        emit namesShown();
        if (line->explicitSign && line->folder.isEmpty() && !typedInFolder() && !m_contextFolderAsked) {
            m_contextFolderAsked = true;
            emit contextFolderNeeded();
        }
        return;
    }
    // Searched again for files written, added or gone (自动刷新结果): the
    // keyboard is kept where it was meant (onResults). For that alone, what
    // files do not change stays as it is: the plugins' and sites' rows, and the
    // contents, unless their last scan was quick (reading a disk through takes
    // as long as it takes, the names waiting behind it at every change).
    m_followFiles = refreshFor != Refresh::No && m_refresh;
    const bool filesOnly = refreshFor == Refresh::FilesOnly && m_refresh;
    // The plugins are asked first: a keyword makes the list theirs, and
    // then neither names nor contents are searched (nothing waits for them
    // either way: the window shows with whatever it has). As typed: the
    // space after a keyword is what opens its command (Catalog::match).
    if (!filesOnly) {
        startPluginQuery(m_query, std::move(keyword));
        suggest(); // after the plugins: a plugin's keyword takes the list, and no site is asked
    }
    m_withContent = m_contentEnabled && m_scope == All && !contentNeedle().isEmpty();
    m_scanAgain = !filesOnly || !m_scanComplete || m_lastScan < m_rescanLimit;
    m_unconfirmed.clear();
    // Quietly, unless the rows came from a content scan that was cut short
    // (window hidden mid-scan): that one still shows as the search it is.
    const bool scans = m_scope == Content || m_withContent;
    m_quiet = m_refresh && (!scans || m_scanComplete) && !m_loadingMore;
    if (!m_refresh)
        m_scanComplete = false;
    if (!m_quiet) { // a quiet refresh keeps showing the last scan's figures
        m_contentScanned = 0;
        m_contentTotal = 0;
    }

    if (m_keyword) { // the command's list: its answer replaces the rows (onPluginResults)
        m_engine->cancel();
        m_requestId = 0;
        m_pending = false;
        m_contentRunning = false;
        if (suggestsPaths())
            searchSuggestedPaths();
        refreshStatus();
        if (isShotHistory(m_keyword->pluginId, m_keyword->commandId)) // the screenshots: in memory, at once
            showPluginRows(screenshotRows(m_keyword->words));
        return;
    }

    // The words typed in a file manager are on their way (awaitTyping).
    if (m_typingAwaited && m_query.trimmed() != m_awaitedText)
        setTypingAwaited(false);
    const bool pureEmpty = (m_pureSearch && !m_panel && !m_folderSearch && !m_inTaskbarBox && m_query.trimmed().isEmpty())
        || (m_typingAwaited && m_scope != Content)
        // The panel as set to list nothing of itself (GitHub #321): a filter
        // chosen, or a kind of file, is something asked for, and lists.
        || (m_panel && !m_panelListsAll && m_scope != Content && m_query.trimmed().isEmpty() && !filtersActive()
            && !(m_scope == Files && m_fileType >= 0));
    if (m_scope == Content || pureEmpty) {
        m_engine->cancel();
        m_requestId = 0;
        m_pending = false;
        m_contentRunning = false;
        if (text.isEmpty() || pureEmpty) {
            m_replacePending = false;
            m_results.clear();
            setRowsAreApps(false);
            m_haveResults = false;
            m_shownStale = false;
            m_historyDirty = false;
            m_chosenPath.clear(); // nothing listed, nothing chosen (GitHub #361)
            emit resultsReplaced();
        } else if (m_refresh) {
            // Asked again, the rows not found again go (not those a one-off
            // brought: this scan does not read those files, nor the content
            // providers': their new answer rewrites them, plugin::Merge); for
            // a page more, what is listed stays (the new scan finds those first).
            if (!m_loadingMore) {
                for (int row = 0; row < m_results.count(); ++row) {
                    const SearchResult* r = m_results.at(row);
                    if (!r->isPlugin() && !m_leftOutFound.contains(r->path))
                        m_unconfirmed.insert(r->path);
                }
            }
            // The rows are this query's already: the providers' answers go in
            // as they come (showRows, which says so otherwise, is not called).
            if (m_merge && !m_merge->keywordMode()) {
                m_merge->namesShown();
                if (m_merge->takeBetterFirstRow())
                    emit betterFirstRow();
            }
            startContentSearch(); // at once: nobody is typing
        } else if (m_contentAtOnce) {
            startContentSearch(); // switched to 内容 with the text as it was
        } else {
            m_contentDebounce.start();
        }
        refreshStatus();
        return;
    }

    SearchEngine::Request request;
    request.matchChineseVariants = m_matchChineseVariants;
    request.text = nameText();
    if (const auto files = commandFiles()) {
        request.commandPath = files->command.path;
        request.commandText = searchText();
    }
    const auto folderKey = favoriteFolderKeyword();
    if (folderKey) {
        request.text = folderKey->words;
        request.currentFolder = folderKey->favorite.path;
        request.currentFolderOnly = true;
    }
    // Typed in a folder's window (GitHub #110): its words (or a prefix/filter
    // alone, website feedback 557c2fe5), there first (or only there). The
    // folder alone is listed as the path typed it is.
    if (!typingWords().isEmpty() || (typedInFolder() && (m_filePrefix || !typedQuick().filters.isEmpty()))) {
        request.currentFolder = m_typingFolder;
        request.currentFolderOnly = m_typingOnly;
        request.currentFolderLevel = m_typingOnly && m_typingLevel;
    }
    request.scope = static_cast<ws::Scope>(m_scope);
    request.extensions = fileExtensions();
    request.typeFolders = fileTypeFolders();
    request.kindOrder = m_kindOrder;
    request.rankBy = rankBy();
    request.preferredTypes = m_preferredTypes;
    request.preferredFolders = m_preferredFolders;
    request.excludedTypes = m_excludedTypes;
    request.excludedFileNames = m_excludedFileNames;
    request.startList = m_startList == RecentlyModified ? ws::StartList::Modified : ws::StartList::Opened;
    request.newestFolders = m_newestFolders;
    request.recentItems = m_recentItems;
    request.favoritesOnStart = m_favoritesOnStart;
    request.limit = kPage * m_pages;
    // A quick filter named alone (":nobin") lists what it lets through, as a kind of file does.
    // A folder keyword followed by space ("dev ") lists that folder's contents too (#867).
    request.browse = m_filePrefix.has_value() || (m_scope == Files && m_fileType >= 0) || !typedQuick().filters.isEmpty()
        || folderKey.has_value();
    request.conditions = quickConditions();
    if (m_panel) { // its filters and order; nothing typed lists everything
        request.filter = panelFilter();
        if (!m_folderFilter.isEmpty())
            request.folders = {m_folderFilter};
        request.browse = true;
    }
    if (!showsStartList()) // the start list is in its own order
        request.order = nameOrder();
    // With no start list, nothing opened shows before something is typed.
    if (m_recordHistory && !(text.isEmpty() && m_startList == NoStartList)) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        request.history = m_history->ranked(text, now);
        request.historyAffinity = byOpenCount() ? m_history->counts() : m_history->affinities(text, now);
    }
    request.web = m_web;
    request.apps = m_searchApps;
    if (m_searchApps && m_searchWindows && !m_folderSearch && !typedKeyword(m_web, m_query)) {
        refreshTrayApps();
        request.openWindows = [query = request.text, regex = regexTerms(), apps = m_apps ? m_apps->apps() : nullptr] {
            return windowsearch::matching(windowsearch::snapshot(), query, regex, apps.get());
        };
    }
    request.places = m_searchPlaces;
    request.ownPlaces = true; // carried out here (performPlace)
    request.regex = regexTerms();
    request.fuzzyMode = fuzzyModeFromName(m_fuzzyMode);
    if (m_favorites) {
        request.favorites = m_favorites->items();
        request.favoriteGroups = m_favorites->groups();
        request.favoriteGroupFilter = m_favoriteGroup;
    }
    // Keep awake is Win顺's own state: while it is on it is listed first, to be seen and ended.
    if (m_switches) {
        const SwitchState awake = m_switches->state(u"keep-awake");
        if (awake.ready() && awake.on == SwitchState::Value::On)
            request.pinnedPlaces = {placePath(u"winshun/switch-keep-awake"_s)};
    }
    // 文件 (and 文件夹): what is typed counted for each kind on the strip. The
    // numbers there stay until this search's come: no blink at every letter.
    const bool counting = m_typeCounts && (m_scope == Files || m_scope == Folders) && !request.text.trimmed().isEmpty();
    m_countedTypes.clear();
    if (counting) {
        for (const FileType& type : m_fileTypes)
            request.countTypes.append({type.extensions, type.folder.isEmpty() ? QStringList() : QStringList {type.folder}});
        m_countedTypes = m_fileTypes;
    }
    m_requestId = m_engine->submit(std::move(request)); // also stops a running content scan
    m_nameRequestId = m_requestId;
    m_countRequestId = counting ? m_requestId : 0;
    if (!counting)
        setFileTypeCounts({});
    m_lastAsk.start();
    m_pending = true;
    m_contentRunning = false;
    if (m_replacePending)
        m_slowSearch.start();
    refreshStatus();
}

// Rows for the current query and scope. Replacing another query's rows
// moves the selection back to the first one; a refresh keeps it.
bool Launcher::byOpenCount() const
{
    return sort() == MostOpened && !m_panel && !m_keyword && !searchText().isEmpty();
}

void Launcher::showRows(SearchResults rows, QStringList highlights, QStringList fuzzyHighlights)
{
    // 打开最多: the rows opened most often first, each by its own count; a
    // status row and a keyword typed (a site's) stay first, the rest
    // (never opened) as best matched.
    if (byOpenCount() && m_recordHistory) {
        const auto count = [&](const SearchResult& r) {
            // 1000: a typed keyword's row (SearchEngine's kTypedKeywordScore)
            return r.statusRow || r.score >= 1000 ? std::numeric_limits<int>::max() : m_history->use(r.path).count;
        };
        std::vector<int> counts;
        counts.reserve(rows.size());
        for (const SearchResult& r : rows)
            counts.push_back(count(r));
        std::vector<qsizetype> order(rows.size());
        std::iota(order.begin(), order.end(), 0);
        std::ranges::stable_sort(order, [&](qsizetype a, qsizetype b) { return counts[a] > counts[b]; });
        SearchResults sorted;
        sorted.reserve(rows.size());
        for (const qsizetype i : order)
            sorted.append(std::move(rows[i]));
        rows = std::move(sorted);
    }
    m_webFallbackOnly = false;
    const bool hadDirectLocal = !rows.isEmpty() && !m_approximate;
    if (rows.isEmpty()) {
        if (std::optional<SearchResult> web = webFallbackRow()) {
            rows.append(std::move(*web)); // Enter looks the words up instead of 没有找到 (GitHub #320)
            m_webFallbackOnly = true;
        }
    }
    bool hadWebAddress = false;
    if (std::optional<SearchResult> address = webAddressRow()) {
        hadWebAddress = true;
        // First, but after a file or an app of that very name ("baidu.txt"
        // there on the disk is what Enter opens; the address is the next row).
        const bool named = !rows.isEmpty() && !rows.first().isWeb()
            && rows.first().name.compare(address->name, Qt::CaseInsensitive) == 0;
        rows.removeIf([&](const SearchResult& r) { return r.path == address->path; });
        const qsizetype kept = m_favorites ? indexOfRow(m_favorites->items(), *address) : -1;
        const bool listed = kept >= 0 && std::ranges::any_of(rows, [&](const SearchResult& r) {
            return r.path == m_favorites->items()[kept].path; // its favorite stands for it
        });
        if (!listed) {
            if (kept >= 0) {
                address->favorite = true;
                address->favoriteKeyword = m_favorites->items()[kept].keyword;
            }
            rows.insert(named ? 1 : 0, std::move(*address));
        }
    }
    // The site's suggestions under its search's row, as they were: a new
    // list for the next word typed keeps them until the site answers for it
    // (rows coming and going at every key would make the window jump).
    if (!m_suggestRows.isEmpty() && !m_keyword) {
        rows.removeIf([](const SearchResult& r) { return r.suggestion; });
        if (const std::optional<TypedKeyword> typed = typedKeyword(m_web, m_query)) {
            const QString path = webPath(m_web[typed->index].keyword, typed->words);
            for (qsizetype i = 0; i < rows.size(); ++i) {
                if (rows[i].path == path) {
                    for (qsizetype s = 0; s < m_suggestRows.size(); ++s)
                        rows.insert(i + 1 + s, m_suggestRows[s]);
                    break;
                }
            }
        }
    }
    fillPluginFavorites(rows);
    if (m_rememberAdmin && m_recordHistory) {
        for (SearchResult& r : rows) {
            if (adminRemembered(r))
                r.runAsAdmin = true; // the row says so (管理员)
        }
    }
    if (m_scope != Apps && m_searchApps && m_searchWindows && m_apps) {
        const QSet<QString> inTray = trayHiddenWindowPaths(m_apps->apps());
        if (!inTray.isEmpty()) {
            for (SearchResult& r : rows) {
                if (r.isProgram() && !r.missing && !r.runAsAdmin && inTray.contains(r.path))
                    r.inTray = true;
            }
        }
    }
    // Nothing typed in 全部, the favorites as tiles: their rows first (over
    // a keep-awake's, which the tiles stand over anyway), drawn as tiles by
    // Main.qml and left out of the list there. Rows still, so the keys, the
    // menu, the preview and the selection are a row's.
    SearchResults tiles;
    if (m_favoriteTilesOn && m_favoritesOnStart && !m_panel && !m_keyword && m_scope == All && searchText().isEmpty()) {
        // A favorite switch needs its full row for the live controls (including volume).
        const auto firstRow = std::stable_partition(rows.begin(), rows.end(), [this](const SearchResult& r) {
            return r.favorite && !r.statusRow && !liveSwitch(r);
        });
        tiles.assign(rows.begin(), firstRow);
    }
    const int tileRows = static_cast<int>(tiles.size());
    m_tiles.assign(std::move(tiles), {}); // what the tiles draw: these rows' copies
    if (m_tileRows != tileRows) {
        m_tileRows = tileRows;
        emit tileRowsChanged(); // before the rows: the list counts them out as it takes these
    }
    // 应用's rows are for its tiles alone: the list lets go of its own before
    // they come in, and takes the next scope's once those are there.
    if (m_scope == Apps)
        setRowsAreApps(true);
    else if (m_panel && m_panelSort.key != SortKey::Rank && rows.size() >= 2)
        std::stable_sort(rows.begin(), rows.end(), [&](const auto& a, const auto& b) { return resultColumnLess(a, b, m_panelSort); });
    m_replacingRows = true;
    m_results.assign(std::move(rows), std::move(highlights), std::move(fuzzyHighlights), m_matchChineseVariants);
    m_replacingRows = false;
    if (m_scope == Apps)
        m_appTiles.assign(m_results.items(), {});
    else
        setRowsAreApps(false);
    m_shownText = searchText();
    m_shownScope = m_scope;
    m_shownExtensions = fileExtensions();
    m_shownTypeFolders = fileTypeFolders();
    m_shownRankBy = rankBy();
    m_shownOrder = nameOrder();
    m_shownSort = sort();
    m_shownStartList = m_startList;
    m_shownNewestFolders = m_newestFolders;
    m_shownFavoriteGroup = m_favoriteGroup;
    m_shownKindOrder = m_kindOrder;
    m_shownPreferredTypes = m_preferredTypes;
    m_shownPreferredFolders = m_preferredFolders;
    m_shownKeyword = m_keyword ? m_keyword->pluginId + u'/' + m_keyword->commandId : QString();
    m_shownContentFolder = m_contentFolder;
    m_shownContentTypes = contentTypesKey();
    m_shownPick = pickKey(m_contentPick);
    m_shownPanelKey = panelKey();
    m_shownTyping = typingKey();
    m_shownFavoriteFolderKeyword = favoriteFolderKeywordKey();
    m_shownRegex = regexTerms();
    m_shownFuzzyMode = m_fuzzyMode;
    m_shownChineseVariants = m_matchChineseVariants;
    m_haveResults = true;
    m_shownStale = false;
    m_historyDirty = false;
    const bool replaced = m_replacePending;
    if (m_replacePending) {
        if (m_replaceClock.isValid() && m_replaceClock.elapsed() >= 300) {
            // Dimmed long enough to be seen (after 250 ms): why, in the log.
            qWarning("WinShun: new rows %lld ms after the list asked for them (asked again %d times meanwhile%s%s; "
                     "the last name search answered %lld ms after it was asked, %lld ms of it searching)",
                static_cast<long long>(m_replaceClock.elapsed()), m_replaceAsks, m_replaceWhy.isEmpty() ? "" : ": ",
                qUtf8Printable(m_replaceWhy.join(u", "_s)), static_cast<long long>(m_lastAsk.isValid() ? m_lastAsk.elapsed() : -1),
                static_cast<long long>(m_elapsedUs / 1000));
        }
        m_replaceClock.invalidate();
        m_replacePending = false;
        m_slowSearch.stop();
        m_searchSlow = false;
        forgetRowChanges(); // another list: what changed in the last one says nothing here
        // Its first row is the list's choice, not the user's; back out of a
        // folder, the folder's row (GitHub #361), chosen as it was.
        m_chosenPath = m_results.startRow() >= 0 ? m_results.startPath() : QString();
        if (!m_armedPowerCommand.isEmpty()) {
            const SearchResult* cur = m_results.at(m_currentRow);
            if (!cur || !cur->isPlace() || cur->target != m_armedPowerCommand)
                disarmPower();
        }
        emit resultsReplaced();
        if (const auto held = std::exchange(m_held, std::nullopt))
            emit heldKey(held->first, held->second); // on the rows it was pressed for
        // A Tab that waited for these rows (autocomplete), on them once they
        // are in; as Main.qml's Tab, the scopes when nothing completes.
        if (std::exchange(m_tabHeld, false)) {
            QMetaObject::invokeMethod(this, [this, query = m_query] {
                if (query == m_query && !autocomplete(m_currentRow))
                    cycleScope(1);
            }, Qt::QueuedConnection);
        }
    }
    // Plugins that answered before the names: their rows go in now, among
    // these (after the first row is current again, so they are placed by it).
    if (m_merge && !m_merge->keywordMode()) {
        m_merge->namesShown(!hadDirectLocal && !hadWebAddress);
        if (m_merge->takeBetterFirstRow())
            emit betterFirstRow();
    }
    if (!m_keyword)
        placeScreenshotHint();
    // Re-sort only if plugin/hint rows inserted after assign broke the column
    // order; on a replaced list keep the top/default row instead of following
    // a pre-sort item into the middle (GitHub #841).
    if (sortShownPanel({}, false) && replaced)
        emit panelRowRestored(m_results.defaultRow());
}

// Keyword mode: the command's answer is the list (ModelSink::assign).
void Launcher::showPluginRows(SearchResults rows)
{
    if (m_keyword && !m_keyword->suggest.isEmpty()) {
        m_keywordOwn = std::move(rows);
        showSuggestedPaths();
        return;
    }
    showRows(std::move(rows), m_keyword ? ws::parseQuery(m_keyword->words).highlights : QStringList());
    refreshStatus();
}

bool Launcher::suggestsPaths() const
{
    return m_keyword && !m_keyword->suggest.isEmpty() && !m_keyword->words.trimmed().isEmpty();
}

// "code 项目" (GitHub #344): the words looked for as files or folders, as
// a command of the user's own does (commandFiles), the program's row kept.
void Launcher::searchSuggestedPaths()
{
    SearchEngine::Request request;
    request.matchChineseVariants = m_matchChineseVariants;
    request.text = m_keyword->words.trimmed();
    request.scope = m_keyword->suggest == u"folders" ? ws::Scope::Folders : ws::Scope::Files;
    request.kindOrder = m_kindOrder;
    request.rankBy = rankBy();
    request.preferredTypes = m_preferredTypes;
    request.preferredFolders = m_preferredFolders;
    request.excludedTypes = m_excludedTypes;
    request.excludedFileNames = m_excludedFileNames;
    request.limit = kPage;
    request.order = nameOrder();
    request.regex = regexTerms();
    request.fuzzyMode = fuzzyModeFromName(m_fuzzyMode);
    if (m_recordHistory) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        request.history = m_history->ranked(request.text, now);
        request.historyAffinity = byOpenCount() ? m_history->counts() : m_history->affinities(request.text, now);
    }
    m_requestId = m_engine->submit(std::move(request));
    m_nameRequestId = m_requestId;
    m_lastAsk.start();
    m_pending = true;
}

// The paths found, then the program's own row (the words as they are),
// or that row first when the words are a path there is ("code D:\项目").
void Launcher::showSuggestedPaths()
{
    const QString key = m_keyword->pluginId + u'/' + m_keyword->commandId;
    const QString words = m_keyword->words.trimmed();
    SearchResults rows;
    if (suggestsPaths() && m_keywordFoundFor == key)
        rows = m_keywordFound;
    const QFileInfo typed(words);
    const bool path = typed.isAbsolute() && !words.startsWith(u"\\\\") && typed.exists();
    rows = path ? m_keywordOwn + rows : rows + m_keywordOwn;
    showRows(std::move(rows), ws::parseQuery(words).highlights);
    refreshStatus();
}

bool Launcher::runWithPath(const SearchResult& row)
{
    const plugin::Entry* entry = m_plugins ? m_plugins->catalog().find(m_keyword->pluginId) : nullptr;
    const plugin::Command* command = entry && entry->manifest ? entry->manifest->command(m_keyword->commandId) : nullptr;
    if (!command || command->run.kind != plugin::Run::Kind::Program)
        return false;
    const QString locale = uiLocale();
    const plugin::Items items = plugin::runZeroCode(*command, plugin::zeroCodePathArgument(command->run, row.path), locale);
    if (items.isEmpty())
        return false;
    remember(row.path, m_keyword->words.trimmed()); // found for these words: first for them next time
    performPlugin(plugin::toRow(*entry, *command, items.front(), 0, locale), Open);
    return true;
}

// Only for a site's keyword followed by words: nothing typed otherwise ever
// leaves the computer, and these words go to the site the user is about to
// search anyway.
void Launcher::suggest()
{
    std::optional<TypedKeyword> typed;
    if (m_webSuggestions && m_scope == All && !m_keyword && !m_panel)
        typed = typedKeyword(m_web, m_query);
    const WebShortcut* web = typed && !typed->words.isEmpty() ? &m_web[typed->index] : nullptr;
    if (!web || web->suggestUrl(typed->words).isEmpty()) {
        m_suggester.cancel();
        dropSuggestions();
        return;
    }
    if (!m_suggestRows.isEmpty() && m_suggestRows.first().keyword != web->keyword)
        dropSuggestions(); // another site's: not under this one's row
    // One of them typed out in full is the search's own row now.
    m_suggestRows.removeIf([&](const SearchResult& r) { return r.words.compare(typed->words, Qt::CaseInsensitive) == 0; });
    m_suggester.ask(web->suggest, typed->words);
}

void Launcher::onSuggestions(const QString& endpoint, const QString& words, const QStringList& suggestions)
{
    const std::optional<TypedKeyword> typed = m_scope == All && !m_keyword ? typedKeyword(m_web, m_query) : std::nullopt;
    if (!typed || typed->words != words || m_web[typed->index].suggest != endpoint)
        return; // typed on meanwhile: that is being asked
    const WebShortcut& web = m_web[typed->index];
    SearchResults rows;
    for (const QString& s : suggestions) {
        // A web search's row, as SearchEngine makes one (fromWeb): Enter
        // searches the site for it, as typed out.
        SearchResult r;
        r.name = web.name;
        r.path = webPath(web.keyword, s);
        r.app = AppKind::Web;
        r.target = web.searchUrl(s);
        r.keyword = web.keyword;
        r.words = s;
        r.icon = web.iconRef();
        r.suggestion = true;
        r.exact = true; // a plugin's row goes after them, as after the search's own (plugin::Merge::placeFor)
        r.score = 1000; // the search's own row's (SearchEngine's kTypedKeywordScore): above any plugin's 0–100
        rows.append(r);
    }
    m_suggestRows = rows;
    placeSuggestions();
}

// Under the search's row, in place of those there: rows the same in the
// same place are not touched, so the list does not flicker as they come.
void Launcher::placeSuggestions()
{
    const std::optional<TypedKeyword> typed = typedKeyword(m_web, m_query);
    const int at = typed ? m_results.indexOf(webPath(m_web[typed->index].keyword, typed->words)) : -1;
    if (at < 0)
        return; // the rows are still the last query's: showRows puts them in
    int had = 0;
    while (const SearchResult* r = m_results.at(at + 1 + had)) {
        if (!r->suggestion)
            break;
        ++had;
    }
    const int now = static_cast<int>(m_suggestRows.size());
    for (int i = 0; i < std::min(had, now); ++i) {
        if (*m_results.at(at + 1 + i) != m_suggestRows[i])
            m_results.update(at + 1 + i, m_suggestRows[i]);
    }
    for (int i = had; i < now; ++i)
        m_results.insert(at + 1 + i, m_suggestRows[i]);
    // By place: while being rewritten, two rows may have had one path.
    m_results.removeRange(at + 1 + now, had - now);
    refreshKeyHints();
    refreshStatus();
}

void Launcher::dropSuggestions()
{
    m_suggestRows.clear();
    bool removed = false;
    for (int row = m_results.count() - 1; row >= 0; --row) {
        if (m_results.at(row)->suggestion) {
            m_results.removeRange(row, 1); // by place, not by path: the search's own row may share one
            removed = true;
        }
    }
    if (removed) {
        refreshKeyHints();
        refreshStatus();
    }
}

// 全部 looks for the typed text inside files too, as the 内容 scope does
// (contentPattern: the words, "a phrase", either of some, expressions, or a
// line of code as it is). Not for
// name syntax (ext:, wildcards, !exclusions: "*.log", "report !draft"),
// unless the text reads as code anyway ("if (!ok)", "char* p = s;"). Nor
// after a web shortcut's keyword: that is a search on the web ("gh
// WinShun"), and reading files for it only costs time. Nor for a path
// ("C:\Users\me\x"): that is a place to go to. Nor for a favorite's keyword.
// Nor typed in a folder's window (GitHub #110), whatever the words: every key
// there would start a scan of the whole disk.
QString Launcher::contentNeedle() const
{
    if (typedInFolder())
        return {};
    const QString text = searchText();
    const ParsedQuery query = ws::parseQuery(text, regexTerms());
    if (!query.error.isEmpty())
        return {};
    // "报告 | 总结": each part is a query of its own, and what goes for one
    // goes for them all.
    const std::vector<ParsedQuery> one {query};
    const std::vector<ParsedQuery>& parts = query.alternatives.empty() ? one : query.alternatives;
    const auto anyTerm = [&](const auto& is) {
        return std::ranges::any_of(parts, [&](const ParsedQuery& q) { return std::ranges::any_of(q.terms, is); });
    };
    if (!anyTerm([](const QueryTerm&) { return true; }) || m_keyword || typedKeyword(m_web, m_query)
        || !pathtext::splitTyped(text).folder.isEmpty())
        return {};
    // An expression is one for the text of files too (GitHub #295): in regex
    // mode every word, else the words that say so (regex:). "^IMG" and
    // ".pdf$" are about names.
    if (!regexTerms()) {
        qsizetype expressions = 0;
        for (const ParsedQuery& q : parts)
            expressions += std::ranges::count_if(q.terms, &QueryTerm::regex);
        const QStringList words = ws::queryWords(text);
        const qsizetype said = std::ranges::count_if(words, [](const QString& w) {
            return w.startsWith(u"regex:", Qt::CaseInsensitive) || w.startsWith(u"re:", Qt::CaseInsensitive);
        });
        if (expressions != said)
            return {};
    }
    if (m_favorites && (typedFavoriteKeyword(m_favorites->items(), text) >= 0
        || typedCommandKeyword(m_favorites->items(), text) >= 0 || favoriteFolderKeyword()))
        return {};
    const bool nameSyntax = std::ranges::any_of(parts, [](const ParsedQuery& q) { return !q.extensions.empty(); })
        || anyTerm([](const QueryTerm& t) { return t.negated || t.wildcard || t.fuzzy; });
    if (nameSyntax && !ws::looksLikeCode(text))
        return {};
    return text;
}

SearchEngine::Request Launcher::contentRequest() const
{
    SearchEngine::Request request;
    request.matchChineseVariants = m_matchChineseVariants;
    request.text = m_scope == Content ? searchText() : contentNeedle();
    request.scope = ws::Scope::Content;
    request.regex = m_regexMode; // every word an expression, on the files' text (GitHub #295)
    request.rankBy = rankBy();
    request.excludedTypes = m_excludedTypes;
    request.excludedFileNames = m_excludedFileNames;
    request.maxContentResults = kPage * m_pages;
    request.contentExtensions = m_contentExtensions;
    request.contentSizeLimits = m_contentSizeLimits;
    request.contentDocuments = m_contentDocuments;
    if (m_panel) {
        request.filter = panelFilter();
        if (!m_folderFilter.isEmpty())
            request.contentFolders = {m_folderFilter};
    }
    request.conditions = quickConditions();
    if (m_scope == Content) {
        // Asked for: system and program folders too if so set, and many
        // files at once (each open mostly waits for the antivirus).
        request.contentInLowPriority = m_contentInLowPriority;
        request.contentThreads = kContentThreads;
        setContentPlace(request);
    } else {
        // Typing a file name must not start a parallel document-parsing
        // workload (#153). Verify indexed matches on one reader; offer the
        // unsearched contents explicitly instead of silently omitting them.
        request.contentIndexedOnly = true;
        request.contentThreads = 1;
    }
    return request;
}

namespace {

// What the content pane counts as files: the files' rows, and a plugin's row
// that opens a plain file (a content provider's; GitHub #202) as that file's
// row, unless the file is listed already.
SearchResults paneFiles(const SearchResults& rows)
{
    SearchResults files;
    files.reserve(rows.size());
    QSet<QString> listed;
    for (const SearchResult& row : rows) {
        if (!row.isDir && row.app == AppKind::None) {
            files.append(row);
            listed.insert(row.path.toCaseFolded());
        }
    }
    for (const SearchResult& row : rows) {
        const QString file = plugin::fileOf(row);
        if (file.isEmpty() || listed.contains(file.toCaseFolded()))
            continue;
        listed.insert(file.toCaseFolded());
        SearchResult copy = row;
        copy.path = file;
        copy.app = AppKind::None;
        copy.plugin = {};
        copy.clipId = 0;
        copy.target.clear();
        files.append(std::move(copy));
    }
    return files;
}

} // namespace

void Launcher::syncContentPane()
{
    if (!m_contentPane) return;
    if (m_scope != Content) {
        m_contentPane->setActive(false);
        m_contentPane->cancelReport();
        return;
    }
    SearchResults rows;
    ContentPane::Subject current;
    int pluginRows = 0; // no file's: the summary says how many
    if (!stale()) {
        SearchResults all;
        all.reserve(m_results.count());
        for (int i = 0; i < m_results.count(); ++i) {
            if (const auto* row = m_results.at(i))
                all.append(*row);
        }
        rows = paneFiles(all);
        for (const SearchResult& row : all)
            pluginRows += row.isPlugin() && !plugin::isHintRow(row) && !plugin::isSuggestRow(row);
        pluginRows -= static_cast<int>(rows.size() - std::ranges::count_if(all, [](const SearchResult& row) {
            return !row.isDir && row.app == AppKind::None;
        }));
        if (const SearchResult* row = m_results.at(m_currentRow)) {
            if (!row->isPlugin())
                current = {row->path, row->path};
            else if (const auto details = pluginDetails(*row, m_contentPane->showsDetails()))
                current = {row->path, details->file, row->name, details->text, details->cut, details->message, details->waiting};
            else if (const QString file = plugin::rowFile(*row->plugin); !file.isEmpty())
                current = {row->path, file};
        }
    }
    // A plugin's keyword list: its words (as its details request has them,
    // GitHub #202), not those of the content search before it.
    const QString words = m_keyword ? m_keyword->words
        : m_contentScope.words.isEmpty() ? splitContentQuery(searchText(), m_regexMode).words : m_contentScope.words;
    m_contentPane->setContentIndexEnabled(m_contentIndex);
    m_contentPane->update(contentRequest(), words, searchText() + u'\n' + panelKey() + u'\n' + pickKey(m_contentPick)
            + u'\n' + m_contentFolder, std::move(rows), stale() ? SearchResults{} : paneFiles(m_results.selection()), current,
        m_contentScanned, m_contentTotal, m_scanComplete && !m_moreContent, searching(), m_leftOut, pluginRows);
}

void Launcher::startContentSearch()
{
    m_requestId = m_engine->submit(contentRequest());
    m_pending = true;
    m_contentRunning = true;
    m_scanClock.start();
    refreshStatus();
}

void Launcher::onResults(quint64 id, const SearchResults& results, qint64 total, qint64 elapsedUs)
{
    if (id != m_requestId)
        return; // superseded while in flight
    m_pending = false;
    if (m_contentRunning) {
        refreshStatus();
        return; // the (empty) start of a content scan: rows come with contentResults
    }
    if (m_keyword) { // the paths for a program's words (searchSuggestedPaths)
        m_keywordFound.clear();
        for (const SearchResult& r : results) {
            if (fileRow(r) && !(m_keyword->suggest == u"files" && r.isDir))
                m_keywordFound.append(r);
        }
        m_keywordFoundFor = m_keyword->pluginId + u'/' + m_keyword->commandId;
        m_replacePending = true; // another list: its first row is current (what Enter hands over)
        showSuggestedPaths();
        return;
    }

    // More to list than came: names beyond the page, or the files written
    // lately filling it (the favorites before them not counted).
    if (showsStartList()) {
        m_moreNames = m_startList == RecentlyModified
            && std::ranges::count_if(results, [](const SearchResult& r) { return !r.favorite; }) >= kPage * m_pages;
    } else {
        m_moreNames = total > results.size();
    }
    if (m_loadingMore) {
        // A page more: what is not listed yet goes after the rows, in its
        // order; nothing listed moves (it is where its user is looking).
        SearchResults fresh;
        for (const SearchResult& r : results) {
            if (!r.isPlugin() && m_results.indexOf(r.path) < 0)
                fresh.append(r);
        }
        m_results.append(fresh);
        if (m_withContent)
            startContentSearch(); // its page more too
        else
            m_loadingMore = false;
        refreshStatus();
        return;
    }

    SearchResults rows = results;
    if (const auto files = commandFiles()) {
        // The files and folders its words found, for the command; what a
        // command cannot be handed (apps, settings, sites) is not listed.
        // Its own row, the words as they are: after them, or before when
        // the words are a path there is ("code D:\\项目" runs as ever).
        const QString own = files->command.path;
        rows.removeIf([&](const SearchResult& r) { return r.path != own && !fileRow(r); });
        const auto it = std::ranges::find_if(rows, [&](const SearchResult& r) { return r.path == own; });
        const QFileInfo typed(files->words);
        const bool path = typed.isAbsolute() && !files->words.startsWith(u"\\\\") && typed.exists();
        if (it != rows.end() && !path)
            std::rotate(it, it + 1, rows.end());
    }
    QSet<QString> names;
    if (m_refresh) {
        for (const SearchResult& r : rows)
            names.insert(r.path);
    }
    if (m_refresh && m_withContent) {
        // Keep last scan's content matches below the names until the new
        // scan finds them again (or finishes without them), rather than
        // dropping them only to add them back a moment later.
        // By time, each among the files where it belongs.
        const RankBy by = rankBy();
        for (int row = 0; row < m_results.count(); ++row) {
            const SearchResult* r = m_results.at(row);
            if (r->line > 0 && !names.contains(r->path)) {
                const int at = by == RankBy::Match
                    ? static_cast<int>(rows.size())
                    : timePlace(static_cast<int>(rows.size()), [&](int i) -> const SearchResult& { return rows.at(i); },
                          *r, 0, by, m_kindOrder);
                rows.insert(at, *r);
                if (!m_leftOutFound.contains(r->path)) // a one-off brought it: the scan will not read that file
                    m_unconfirmed.insert(r->path);
            }
        }
    }
    if (m_refresh) {
        // Likewise the rows a walk of a drive brought (searchLeftOut): the
        // index has nothing to find them by again. After the names, as they
        // came; the folder typed in's own before the rest (GitHub #110).
        for (int row = 0; row < m_results.count(); ++row) {
            const SearchResult* r = m_results.at(row);
            if (r->line == 0 && !r->isPlugin() && m_leftOutFound.contains(r->path) && !names.contains(r->path)) {
                const auto at = r->elsewhere
                    ? rows.end()
                    : std::ranges::find_if(rows, [](const SearchResult& x) { return x.elsewhere; });
                rows.insert(at, *r);
            }
        }
    }
    if (m_refresh) {
        // Likewise the plugins' rows, where they are: their new answer
        // rewrites them in place (plugin::Merge) instead of taking them
        // out and putting them back. Not a plugin's function kept in the
        // favorites: that row is the search's, which gives it again (or no
        // more, taken out of them); kept too, it was there once more at
        // every reopening (feedback 2026-11-30: 局域网传输 tiles).
        for (int row = 0; row < m_results.count(); ++row) {
            const SearchResult* r = m_results.at(row);
            if (r->isPlugin() && !r->favorite && !plugin::isSuggestRow(*r))
                rows.insert(std::min<qsizetype>(row, rows.size()), *r);
        }
        // Typed in a folder's window, one of the rows found elsewhere when it
        // now falls among them (GitHub #110), as ModelSink puts one there.
        const SearchResults& listed = std::as_const(rows);
        const qsizetype elsewhere
            = std::ranges::find_if(listed, [](const SearchResult& r) { return r.elsewhere && !r.isPlugin(); }) - listed.begin();
        for (qsizetype i = 0; i < rows.size(); ++i) {
            if (rows.at(i).isPlugin() && rows.at(i).elsewhere != (i > elsewhere))
                rows[i].elsewhere = i > elsewhere;
        }
    }
    m_contentHits = static_cast<int>(m_unconfirmed.size());
    m_totalMatches = total;
    if (!m_refresh)
        m_elapsedUs = elapsedUs; // a refresh keeps the figure the user has seen
    // Content search starts only now: a new request cancels the running one,
    // and the name search must finish first. Before the rows change, so the
    // view knows more are on the way and does not shrink in between.
    if (m_withContent && !m_scanAgain) {
        m_unconfirmed.clear(); // not read again: the content matches stay
    } else if (m_withContent) {
        if (m_refresh || m_contentAtOnce)
            startContentSearch();
        else
            m_contentDebounce.start();
    }
    // Rows found by how their names read (homophone) or by automatic FZF fuzzy
    // fallback: the heading says so (approximateHeading). Homophone highlights
    // are expanded to pinyin; fuzzy fallback keeps the typed query terms for
    // discrete FZF character highlighting.
    const Approximation approximation = approximationOf(results);
    m_approximate = approximation != Approximation::None;
    m_approximateFuzzy = approximation == Approximation::Fuzzy;
    const ParsedQuery query = ws::parseQuery(nameText(), regexTerms()); // typed in a folder, its words each (GitHub #110)
    const auto byType = [](const ParsedQuery& part) {
        return !part.extensions.empty() || std::ranges::any_of(part.terms, [](const QueryTerm& term) {
            return term.wildcard && !term.negated && term.text.starts_with("*.");
        });
    };
    m_countByType = !fileExtensions().isEmpty() || byType(query) || std::ranges::any_of(query.alternatives, byType);
    QStringList highlights = query.highlights;
    QStringList fuzzyHighlights = query.fuzzyHighlights;
    if (m_approximate && !m_approximateFuzzy) {
        highlights.clear();
        fuzzyHighlights.clear();
        for (const ParsedQuery& reading : ws::homophoneQueries(query)) {
            for (const QString& word : reading.highlights) {
                if (!highlights.contains(word))
                    highlights.append(word);
            }
        }
    }
    // Rows that came by themselves, for files changed (自动刷新结果): rows may
    // come in above the keyboard's. By time with no row chosen, the newest
    // stays the selected one, as one watching the top of the list wants; else
    // the keyboard stays on its file. Either way Enter waits a moment when the
    // file under it changed (followCurrentRow).
    const bool follow = m_refresh && std::exchange(m_followFiles, false);
    QStringList before;
    QString currentPath;
    bool holdRow = false;
    if (follow) {
        if (const SearchResult* current = m_results.at(m_currentRow))
            currentPath = current->path;
        for (int i = 0; i < m_results.count(); ++i)
            before.append(m_results.at(i)->path);
        const bool chosen = !m_chosenPath.isEmpty() && pathtext::samePath(currentPath, m_chosenPath);
        const bool previewed = m_panel ? m_panelPreviewOpen : m_preview && m_preview->isOpen();
        holdRow = !chosen && !previewed && newestOnTop() && m_currentRow == m_results.defaultRow();
    }
    m_results.setSizesKept(follow); // the folders' sizes are not worked out again each time
    showRows(std::move(rows), std::move(highlights), std::move(fuzzyHighlights));
    m_results.setSizesKept(false);
    if (follow) {
        followCurrentRow(before, currentPath, holdRow);
        bool moved = before.size() != m_results.count(); // rows came, went or changed places: that is what is seen
        for (int i = 0; !moved && i < m_results.count(); ++i)
            moved = m_results.at(i)->path != before[i];
        if (moved)
            noteLiveUpdate();
    }
    refreshStatus();
    emit namesShown();
}

void Launcher::onContentResults(quint64 id, const SearchResults& results)
{
    if (id != m_requestId)
        return;
    if (m_replacePending) { // 内容, new query: its first matches replace the previous query's rows
        showRows(results, {});
        refreshStatus();
        return;
    }
    SearchResults fresh;
    for (const SearchResult& r : results) {
        bool provided = false;
        if (m_merge) {
            const QString nativePath = QDir::toNativeSeparators(r.path);
            for (int i = 0; i < m_results.count() && !provided; ++i) {
                const auto* existing = m_results.at(i);
                provided = existing->isPlugin()
                    && existing->plugin->openKind == PluginRow::OpenKind::Path
                    && pathtext::samePath(QDir::toNativeSeparators(existing->plugin->openTarget), nativePath)
                    && m_merge->contentRow(*existing);
            }
        }
        if (provided)
            continue;
        const int row = m_results.indexOf(r.path);
        if (row < 0)
            fresh.append(r);
        else if (m_unconfirmed.remove(r.path))
            m_results.update(row, r); // kept from the last scan and found again; the line may have moved
        // else a file whose name matched already has a row
    }
    if (m_scope != Content)
        m_contentHits += static_cast<int>(fresh.size());
    if (!m_hintRunning.isEmpty()) {
        for (const SearchResult& r : fresh)
            m_leftOutFound.insert(r.path);
        m_hintHits += static_cast<int>(fresh.size());
    }
    if (m_loadingMore) { // a page more: after the rows, as they come (loadMore); before the providers' (contentEnd)
        int row = m_merge ? m_merge->contentEnd() : m_results.count();
        if (row <= m_currentRow || row == m_results.count()) { // the keyboard among those: they stay where they are seen
            m_results.append(fresh);
            return;
        }
        for (const SearchResult& r : fresh)
            m_results.insert(row++, r);
        return;
    }
    // Each among the content rows by how well it matches (they come best
    // first, a tie after those already there); by time, among the files
    // (timePlace). Never above the row the keyboard is on, nor the rows
    // above it: they stay where they are seen; on the first row, a better
    // match takes its place. Above the content providers' rows, which come
    // after the native matches, unless the keyboard is among those.
    const int current = m_currentRow;
    const int floor = current > 0 ? current + 1 : 0;
    const RankBy by = rankBy();
    bool aboveFirst = false;
    for (const SearchResult& r : fresh) {
        int row = m_merge ? m_merge->contentEnd() : m_results.count();
        if (row < floor)
            row = m_results.count();
        if (by != RankBy::Match) {
            row = timePlace(
                row, [&](int i) -> const SearchResult& { return *m_results.at(i); }, r, floor, by, m_kindOrder);
        } else {
            while (row > floor) {
                const SearchResult* before = m_results.at(row - 1);
                if (before->line == 0 || before->relevance >= r.relevance)
                    break; // a name match (they come first), or as good
                --row;
            }
        }
        aboveFirst |= row == 0 && current == 0;
        m_results.insert(row, r);
    }
    if (aboveFirst)
        emit betterFirstRow();
}

void Launcher::onContentProgress(quint64 id, int scanned, int total, bool finished)
{
    if (id != m_requestId)
        return;
    m_contentRunning = !finished;
    if (!finished && m_quiet)
        return; // the status keeps the last scan's figures
    m_contentScanned = scanned;
    m_contentTotal = total;
    if (finished && !m_hintRunning.isEmpty()) {
        // A part read after all (searchLeftOut): the scan behind the rows
        // is as it was (this one may have stopped at its limit, which says
        // nothing about that one).
        finishLeftOut(false);
    } else if (finished) {
        m_scanComplete = true;
        m_lastScan = std::chrono::milliseconds(m_scanClock.elapsed());
        m_loadingMore = false;
        // Stopped at its limit before every file was read: more to list.
        m_moreContent = scanned < total;
        if (m_replacePending)
            showRows({}, {}); // 内容, new query: nothing found
        if (!m_unconfirmed.isEmpty()) { // kept from the last scan, but gone now
            const int removed = m_results.removeAll(m_unconfirmed);
            if (m_scope != Content)
                m_contentHits -= removed;
            m_unconfirmed.clear();
        }
    }
    refreshStatus();
}

void Launcher::onNameLeftOut(quint64 id, const NameLeftOut& leftOut)
{
    if (id != m_nameRequestId || !m_hintRunning.isEmpty())
        return; // superseded
    m_nameLeftOut = leftOut;
    if (m_hintsTaken.contains(kHiddenFoldersHint))
        m_nameLeftOut.hiddenFolders = 0;
    if (m_hintsTaken.contains(kExcludedFilesHint))
        m_nameLeftOut.excludedFiles = 0;
}

void Launcher::onTypeCounts(quint64 id, const NameTypeCounts& counts)
{
    if (id != m_nameRequestId || id != m_countRequestId)
        return; // superseded
    // For the kinds as they are now (they may have been edited or moved meanwhile).
    QVariantList list;
    list.reserve(counts.types.size() + 2);
    list << counts.all << counts.folders;
    for (const qint64 count : counts.types)
        list << count;
    setFileTypeCounts(countsInOrder(list, m_countedTypes, m_fileTypes));
}

void Launcher::setFileTypeCounts(QVariantList counts)
{
    if (counts == m_fileTypeCounts)
        return;
    m_fileTypeCounts = std::move(counts);
    emit fileTypeCountsChanged();
}

QString Launcher::countLabel(qint64 count) const
{
    if (count < 10'000)
        return QString::number(std::max<qint64>(0, count));
    // The unit the language counts large numbers in, and how many it stands for.
    struct Unit {
        qint64 size;
        QString name;
    };
    const Unit units[] {{100'000'000, tr("亿", "count unit: 10^8, or M (10^6) in English")},
        {10'000, tr("万", "count unit: 10^4, or k (10^3) in English")}};
    const bool western = units[1].name == u"k";
    for (const Unit& unit : units) {
        const qint64 size = western ? (unit.size == 10'000 ? 1'000 : 1'000'000) : unit.size;
        if (count < size)
            continue;
        const double value = static_cast<double>(count) / static_cast<double>(size);
        // One decimal under ten of them ("1.2万", but "1万"), cut, not rounded up to a figure it has not reached.
        const qint64 tenths = static_cast<qint64>(std::floor(value * 10));
        return (value < 10 && tenths % 10 != 0 ? QString::number(static_cast<double>(tenths) / 10, 'f', 1)
                                               : QString::number(tenths / 10))
            + unit.name;
    }
    return QString::number(count);
}

QString Launcher::keywordSpaceCompletion(const QString& text) const
{
    // Not where a keyword is none: a plugin's own box or the apps tab.
    // Folder typing (m_folderSearch) supports file-type and quick-filter prefixes too (feedback 557c2fe5).
    if (!m_typeKeywordSpace || m_keyword || m_scope == Apps)
        return {};
    return keywordCompleted(text, m_fileTypes, m_folderKeyword, m_quickFilters);
}

void Launcher::setTypeCounts(bool on)
{
    if (on == m_typeCounts)
        return;
    m_typeCounts = on;
    if (!on) {
        m_countRequestId = 0;
        setFileTypeCounts({});
    } else if (m_window && m_window->isVisible() && (m_scope == Files || m_scope == Folders)) {
        search();
    }
}

void Launcher::onContentLeftOut(quint64 id, const ContentLeftOut& leftOut)
{
    if (id != m_requestId || !m_hintRunning.isEmpty())
        return; // superseded
    // Shown once the finishing progress arrives (leftOutHints); the parts
    // read already for this query are not offered again.
    m_leftOut = leftOut;
    if (m_hintsTaken.contains(kLargeHint))
        m_leftOut.large.clear();
    if (m_hintsTaken.contains(kSystemHint))
        m_leftOut.lowPriority = 0;
    if (m_hintsTaken.contains(kTypesHint))
        m_leftOut.otherTypes = 0;
}

void Launcher::onLeftOutDrives(quint64 id, const LeftOutDrives& drives)
{
    const quint64 expected = m_scope == Content ? m_requestId : m_nameRequestId;
    if (id == 0 || id != expected || drives == m_drives)
        return;
    m_drives = drives;
    refreshStatus();
}

// A drive's rows, as the walk finds them: after the rows there are (the hint
// taken up stands there), each file once. Typed in a folder's window with
// its rows first (GitHub #110): a drive's are elsewhere, after the caption;
// the folder's own (not indexed: GitHub #52) go with its rows, before it.
void Launcher::onDriveResults(quint64 id, const SearchResults& results)
{
    if (id != m_requestId)
        return;
    const bool grouped = !m_typingOnly && !typingWords().isEmpty();
    const bool ownFolder = m_hintRunning.startsWith(kFolderHint)
        && pathtext::sameFolder(walkedPath(m_hintRunning), m_typingFolder);
    SearchResults fresh;
    for (SearchResult r : results) {
        if (m_results.indexOf(r.path) < 0) {
            r.elsewhere = grouped && !ownFolder;
            m_leftOutFound.insert(r.path);
            fresh.append(std::move(r));
        }
    }
    if (fresh.isEmpty())
        return;
    const bool hadNoLocal = m_results.count() == 0 || m_webFallbackOnly;
    if (m_webFallbackOnly && m_results.count() == 1 && m_results.at(0)->isWeb()) {
        m_results.removeRange(0, 1);
        m_webFallbackOnly = false;
    }
    m_hintHits += static_cast<int>(fresh.size());
    m_extraNames += static_cast<int>(fresh.size());
    const int at = grouped && ownFolder ? m_results.elsewhereRow() : -1;
    if (at < 0) {
        m_results.append(fresh);
    } else {
        for (qsizetype i = 0; i < fresh.size(); ++i)
            m_results.insert(at + static_cast<int>(i), fresh[i]);
    }
    if (hadNoLocal) {
        emit betterFirstRow();
        emit statusChanged();
    }
}

void Launcher::onDriveProgress(quint64 id, int seen, bool finished, int unlisted, bool incomplete)
{
    if (id != m_requestId)
        return;
    m_walkSeen = seen;
    if (finished) {
        m_walkRunning = false;
        if (m_hintRunning == kOwnDataHint) {
            m_dataUnlisted = unlisted;
            m_extraNames += unlisted;
            m_dataIncomplete = incomplete;
        }
        if (!m_hintRunning.isEmpty())
            finishLeftOut(false);
    }
    refreshStatus();
}

} // namespace ws
