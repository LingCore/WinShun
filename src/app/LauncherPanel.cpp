// Launcher's search panel: its filters, its order, the details beside its rows.
#include "Launcher.h"
#include "LauncherParts.h"
#include "ResultColumns.h"
#include "Settings.h"
#include "CommandLaunch.h"
#include "FileIndex.h"
#include "FilePreview.h"
#include "KeyChord.h"
#include "Query.h"
#include "SearchEngine.h"
#include "RunLine.h"
#include "TrayPrograms.h"
#include "Unc.h"
#include "platform/FileManagers.h"
#include "platform/IniStore.h"
#include "platform/Shell.h"
#include "platform/WindowSearch.h"

#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QPointer>
#include <QSettings>
#include <QTimeZone>

#include <windows.h>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace launcherparts;

namespace {

bool defaultDescending(SortKey key) noexcept
{
    return key == SortKey::Size || key == SortKey::Modified || key == SortKey::Created;
}

QString formatPanelSort(SortOrder order)
{
    const auto keyName = [](SortKey key) -> QStringView {
        switch (key) {
        case SortKey::Rank: return u"rank";
        case SortKey::Name: return u"name";
        case SortKey::Path: return u"path";
        case SortKey::Size: return u"size";
        case SortKey::Modified: return u"modified";
        case SortKey::Type: return u"type";
        case SortKey::Created: return u"created";
        case SortKey::Folder: return u"folder";
        case SortKey::Source: return u"source";
        }
        return u"rank";
    };
    if (order.key == SortKey::Rank)
        return u"rank"_s;
    return keyName(order.key).toString() + (order.descending ? u":desc"_s : u":asc"_s);
}

std::optional<SortOrder> parsePanelSort(QStringView text)
{
    const QString trimmed = text.trimmed().toString().toLower();
    if (trimmed.isEmpty())
        return std::nullopt;
    const QString keyPart = trimmed.section(u':', 0, 0);
    const QString dirPart = trimmed.section(u':', 1, 1);
    std::optional<SortKey> key;
    if (keyPart == u"rank") key = SortKey::Rank;
    else if (keyPart == u"name") key = SortKey::Name;
    else if (keyPart == u"path") key = SortKey::Path;
    else if (keyPart == u"size") key = SortKey::Size;
    else if (keyPart == u"modified") key = SortKey::Modified;
    else if (keyPart == u"type") key = SortKey::Type;
    else if (keyPart == u"created") key = SortKey::Created;
    else if (keyPart == u"folder") key = SortKey::Folder;
    else if (keyPart == u"source") key = SortKey::Source;
    if (!key)
        return std::nullopt;
    if (*key == SortKey::Rank)
        return SortOrder {SortKey::Rank, false};
    bool descending = defaultDescending(*key);
    if (dirPart == u"desc")
        descending = true;
    else if (dirPart == u"asc")
        descending = false;
    else if (!dirPart.isEmpty())
        return std::nullopt;
    return SortOrder {*key, descending};
}

} // namespace

void Launcher::loadPanelSort(const QString& settingsFile)
{
    m_panelSortFile = settingsFile;
    if (settingsFile.isEmpty()) {
        m_savedPanelSort.reset();
        return;
    }
    ini::flush(settingsFile, std::chrono::seconds(3));
    const QString saved = QSettings(settingsFile, QSettings::IniFormat).value(u"Panel/Sort"_s).toString();
    m_savedPanelSort = parsePanelSort(saved);
    if (m_panel && m_savedPanelSort && !m_filterSort && m_panelSort != *m_savedPanelSort) {
        m_panelSort = *m_savedPanelSort;
        emit panelSortChanged();
    }
}

void Launcher::savePanelSort() const
{
    if (m_panelSortFile.isEmpty())
        return;
    const QString value = m_savedPanelSort ? formatPanelSort(*m_savedPanelSort) : QString();
    ini::write(m_panelSortFile, [value](QSettings& s) {
        if (value.isEmpty())
            s.remove(u"Panel/Sort"_s);
        else
            s.setValue(u"Panel/Sort"_s, value);
    });
}

// ---- the search panel -------------------------------------------------------------

void Launcher::setPanel(bool on)
{
    if (on == m_panel)
        return;
    // The compact box and the panel have separate views. Keep the same
    // result when transferring an open preview between them.
    const QString previewPath = m_panelPreviewOpen || (m_preview && m_preview->isOpen())
        ? m_results.pathAt(m_currentRow) : QString();
    if (on) {
        m_panelSort = m_filterSort ? columnOrder(*m_filterSort) : m_savedPanelSort.value_or(columnOrder(sort()));
        emit panelSortChanged();
    }
    m_panel = on;
    followFilterSort(); // the chips count in the panel only
    m_results.setFolderSizesEnabled(on);
    emit panelChanged();
    if (!previewPath.isEmpty()) {
        m_results.setStartPath(previewPath);
        emit currentRowMoved(m_results.indexOf(previewPath));
    }
    handOverPreview();
    if (m_appsTabWanted)
        appsTabMoved(); // 程序 is the box's
    refreshStatus();
    if (m_window && m_window->isVisible() && !m_keyword)
        search(); // the rows as the panel (or the box) lists them; the same ones stay where they are
}

void Launcher::togglePanel()
{
    const bool expanding = !m_panel;
    emit panelToggleRequested(); // the app sets it, at once
    if (expanding && m_panel)
        tellExpandHint(); // after the search the panel starts: it would drop the footer's words
}

void Launcher::setOpenedByShortcut(bool byShortcut, bool againExpands)
{
    m_openedByShortcut = byShortcut;
    m_againExpands = againExpands;
}

void Launcher::setExpandHintsTold(int told)
{
    if (m_expandHintsTold == told)
        return;
    m_expandHintsTold = told;
    if (!m_stateFile.isEmpty())
        ini::Store::of(m_stateFile).setValue(u"Hints/ExpandAfterAgain"_s, told);
}

// Expanded with Ctrl+E or the button, from a box the shortcut opened, while
// pressing the shortcut again would close it: many go to the panel at every
// search, and that setting (设置 › 快捷键 › 再次按下快捷键时) is where nobody
// looks. Said in the footer when the box has just become the panel, with a
// link that turns it on; kExpandHints times at most, never once it is on. The
// default stays: pressing again closes what it opened.
void Launcher::tellExpandHint()
{
    if (!m_openedByShortcut || m_againExpands || m_expandHintsTold >= kExpandHints)
        return;
    setExpandHintsTold(m_expandHintsTold + 1);
    m_expandHintFlash = tr("呼出键再按一次，也能展开面板（关闭改用 Esc）");
    flash(m_expandHintFlash, 8s);
}

// The word of the footer's link, what the words beside it offer (a passing
// message first, as in statusText).
Launcher::StatusAction Launcher::statusAction() const
{
    if (!m_flash.isEmpty())
        return m_flash == m_expandHintFlash ? StatusAction::EnableExpand : StatusAction::None;
    if (m_livePaused && listIsLive())
        return StatusAction::ResumeLive;
    // Under the pointer the list waits anyway, and the way off the rows is the way to the link.
    if (!m_changesWaiting && m_liveNote.isActive() && listIsLive())
        return StatusAction::PauseLive;
    return StatusAction::None;
}

QString Launcher::statusActionText() const
{
    switch (statusAction()) {
    case StatusAction::EnableExpand:
        return tr("启用");
    case StatusAction::PauseLive:
        return tr("暂停");
    case StatusAction::ResumeLive:
        return tr("继续");
    case StatusAction::None:
        break;
    }
    return {};
}

// The footer's link was clicked. 启用: the shortcut pressed again expands from
// now on (the app keeps it in the settings and says so, expandOnAgainRequested).
// 暂停 / 继续: the list that refreshes by itself holds still, or goes on.
void Launcher::takeStatusAction()
{
    switch (statusAction()) {
    case StatusAction::EnableExpand:
        setExpandHintsTold(kExpandHints); // found: nothing more to tell
        m_againExpands = true;
        m_flashTimer.stop();
        m_flash.clear();
        m_expandHintFlash.clear();
        emit statusChanged();
        emit expandOnAgainRequested();
        break;
    case StatusAction::PauseLive:
        setLivePaused(true);
        break;
    case StatusAction::ResumeLive:
        setLivePaused(false);
        break;
    case StatusAction::None:
        break;
    }
}

void Launcher::setPanelSidebarVisible(bool visible)
{
    if (m_panelSidebarVisible == visible)
        return;
    m_panelSidebarVisible = visible;
    ini::write(Settings::filePath(), [visible](QSettings& s) { s.setValue(u"Panel/SidebarVisible"_s, visible); });
    emit panelSidebarVisibleChanged();
}

void Launcher::setPanelFiltersOnTop(bool top)
{
    if (m_panelFiltersOnTop == top)
        return;
    m_panelFiltersOnTop = top;
    ini::write(Settings::filePath(), [top](QSettings& s) { s.setValue(u"Panel/FiltersOnTop"_s, top); });
    emit panelFiltersOnTopChanged();
}

void Launcher::setPinned(bool on)
{
    if (on == m_pinned)
        return;
    m_pinned = on;
    emit pinnedChanged();
    if (on)
        setPinHintsTold(kPinHints); // found: nothing more to tell (tellPinHint)
    // Said in the footer as well: Ctrl+T leaves no other trace near the keys (short,
    // so the key hints keep their room).
    if (m_window && m_window->isVisible())
        flash(on ? tr("已钉住") : tr("已取消钉住")); // what pinning means is in the pin button's tip
}

void Launcher::setPinHintsTold(int told)
{
    if (m_pinHintsTold == told)
        return;
    m_pinHintsTold = told;
    if (!m_stateFile.isEmpty())
        ini::Store::of(m_stateFile).setValue(u"Hints/PinAfterOpen"_s, told);
}

void Launcher::leftToLook()
{
    if (m_pinned)
        return;
    m_lookedAt.start();
    m_lookedQuery = m_query;
}

// A file opened from here, or the folder it is in, and here again within the minute with the same
// words still typed: going through the results one after another, the box
// closing each time. That is what pinning is for, and Ctrl+T is not found by
// itself; said in the footer, kPinHints times at most, never once it was pinned.
void Launcher::tellPinHint()
{
    constexpr qint64 kBackWithin = 60'000;
    const bool back = m_lookedAt.isValid() && m_lookedAt.elapsed() < kBackWithin && !m_query.isEmpty() && m_query == m_lookedQuery;
    m_lookedAt.invalidate();
    if (!back || m_pinned || m_pinHintsTold >= kPinHints)
        return;
    setPinHintsTold(m_pinHintsTold + 1);
    flash(tr("要接着看别的结果？按 Ctrl+T 钉住，打开后搜索框不收起"), 8s);
}

void Launcher::setClosing(bool on)
{
    if (on == m_closing)
        return;
    m_closing = on;
    emit closingChanged();
}

bool Launcher::filtersActive() const
{
    return m_dateChoice != 0 || m_sizeChoice != 0 || !m_folderFilter.isEmpty() || !m_quickFiltersOn.isEmpty() || !m_nameCondition.isEmpty();
}

QVariantList Launcher::quickFilters() const
{
    QVariantList filters;
    for (const QuickFilter& f : m_quickFilters)
        filters.append(QVariantMap {{u"name"_s, f.name}, {u"query"_s, f.query}, {u"keyword"_s, f.keyword}, {u"sort"_s, f.sort}});
    return filters;
}

QStringList Launcher::quickConditions() const
{
    QStringList conditions;
    const QList<int>& typed = typedQuick().filters;
    for (qsizetype i = 0; i < m_quickFilters.size(); ++i) {
        if ((m_panel && m_quickFiltersOn.contains(m_quickFilters[i].name)) || typed.contains(int(i)))
            conditions.append(m_quickFilters[i].query);
    }
    if (m_panel && !m_nameCondition.isEmpty()) // 名称: one more condition, the panel's
        conditions.append(m_nameCondition);
    return conditions;
}

const QuickFilterQuery& Launcher::typedQuick() const
{
    if (!m_typedQuickRead || m_typedQuickFor != m_query) {
        m_typedQuick = splitQuickFilterQuery(m_query.trimmed(), m_quickFilters);
        m_typedQuickFor = m_query;
        m_typedQuickRead = true;
    }
    return m_typedQuick;
}

// GitHub #392: a quick filter with an order of its own ("大文件", largest
// first) puts the list in that order while it is on: named in the box, or
// its chip in the panel. The first one on that has an order decides. The
// order chosen is kept as it was (chosenSort, the one remembered): with the
// filter gone, it is in force again. Choosing another meanwhile (setSort, a
// column of the panel) sets the filter's aside until another one comes.
void Launcher::followFilterSort()
{
    QString from;
    std::optional<Sort> wanted;
    const QList<int>& typed = typedQuick().filters;
    for (qsizetype i = 0; i < m_quickFilters.size() && !wanted; ++i) {
        const QuickFilter& f = m_quickFilters[i];
        if (isSortName(f.sort) && ((m_panel && m_quickFiltersOn.contains(f.name)) || typed.contains(int(i)))) {
            from = f.sort + u'|' + f.name; // no '|' in a sort's name
            wanted = static_cast<Sort>(sortIndex(f.sort));
        }
    }
    // A favorite folder opened by its shortcut (browseNewest): the newest in
    // it first, until the box leaves the folder. A quick filter's order first.
    if (!m_newestIn.isEmpty()) {
        if (!m_query.startsWith(m_newestIn, Qt::CaseInsensitive)) {
            m_newestIn.clear();
        } else if (!wanted) {
            from = u"newest|"_s + m_newestIn; // no '|' in a path
            wanted = NewestFirst;
        }
    }
    if (from == m_filterSortFrom)
        return; // the same: in force, or set aside
    const std::optional<Sort> was = m_filterSort;
    const Sort before = sort();
    const SortOrder panelBefore = m_panelSort;
    m_filterSortFrom = from;
    m_filterSort = wanted;
    // The panel's columns too: the filter's order, the one before given back
    // after, unless a column was clicked meanwhile.
    if (wanted) {
        if (!was) // the panel's own, or the one it would open with
            m_panelSortBeforeFilter = m_panel ? m_panelSort : m_savedPanelSort.value_or(columnOrder(m_sort));
        m_panelSort = columnOrder(*wanted);
    } else if (was && m_panelSort == columnOrder(*was)) {
        m_panelSort = m_panelSortBeforeFilter;
    }
    if (sort() != before)
        emit sortChanged();
    if (m_panelSort != panelBefore)
        emit panelSortChanged();
}

void Launcher::setQuickFilters(const QuickFilters& filters)
{
    if (filters == m_quickFilters)
        return;
    const QStringList before = quickConditions();
    const QString words = searchText();
    const SortOrder order = nameOrder();
    const RankBy ranked = rankBy();
    m_quickFilters = filters;
    m_typedQuickRead = false; // a keyword given or taken away: what is typed reads otherwise
    updateQueryPrefix();
    // Renamed or removed: off, as nothing shows it any more.
    m_quickFiltersOn.removeIf([&](const QString& name) {
        return std::ranges::none_of(filters, [&](const QuickFilter& f) { return f.name == name; });
    });
    emit quickFiltersChanged();
    emit filtersChanged();
    followFilterSort(); // its order changed, or it is no more
    const bool reordered = nameOrder() != order || rankBy() != ranked;
    if ((quickConditions() != before || searchText() != words || reordered) && m_window && m_window->isVisible())
        search(); // one that is on was edited: its rows, in place
}

void Launcher::toggleQuickFilter(int index)
{
    if (index < 0 || index >= m_quickFilters.size())
        return;
    const QString name = m_quickFilters[index].name;
    if (!m_quickFiltersOn.removeOne(name))
        m_quickFiltersOn.append(name);
    m_chosenPath.clear();
    m_results.setStartPath({});
    emit filtersChanged();
    followFilterSort();
    if (m_panel)
        search();
}

void Launcher::editQuickFilters()
{
    // What is typed as the new one's query ("!node_modules\ ext:js"), as
    // Everything's "Add to filters": names only, and only what can be one.
    const QString typed = m_scope == Content || regexTerms() ? QString() : searchText().trimmed();
    emit quickFilterSettingsRequested(Settings::quickFilterProblem(typed).isEmpty() ? typed : QString());
}

QVariantList Launcher::favoriteFolders() const
{
    QVariantList folders;
    if (!m_favorites)
        return folders;
    for (const Favorite& f : m_favorites->items()) {
        if (f.kind == Favorite::Kind::Folder)
            folders.append(QVariantMap {{u"name"_s, f.name}, {u"path"_s, f.path}});
    }
    return folders;
}

namespace {

FileTime fileTimeOf(const QDateTime& when)
{
    const qint64 secs = when.toSecsSinceEpoch();
    return secs <= 0 ? 0 : secs >= 0xFFFF'FFFFll ? 0xFFFF'FFFFu : static_cast<FileTime>(secs);
}

// The panel's own size boxes: "40 KB", "1.5 GB", or a bare number of MB (GitHub #394).
std::optional<std::uint64_t> sizeBoundOf(const QString& text)
{
    return ws::parseSizeValue(text, std::uint64_t {1} << 20);
}

} // namespace

bool Launcher::readsAsSize(const QString& text) const
{
    return text.trimmed().isEmpty() || sizeBoundOf(text).has_value();
}

bool Launcher::readsAsDate(const QString& text) const
{
    return text.trimmed().isEmpty() || ws::parseDateValue(text).has_value();
}

EntryFilter Launcher::panelFilter() const
{
    EntryFilter f;
    const QDateTime now = QDateTime::currentDateTime();
    const QDate today = now.date();
    switch (m_dateChoice) {
    case 1:
        f.after = fileTimeOf(today.startOfDay());
        break;
    case 2:
        f.after = fileTimeOf(now.addDays(-7));
        break;
    case 3:
        f.after = fileTimeOf(now.addDays(-30));
        break;
    case 4:
        f.after = fileTimeOf(QDate(today.year(), 1, 1).startOfDay());
        break;
    case 5: {
        // "2026" or "2026-3" as well: from its first day, to its last.
        const auto from = ws::parseDateValue(m_dateFrom);
        const auto to = ws::parseDateValue(m_dateTo);
        if (from)
            f.after = fileTimeOf(from->first);
        if (to)
            f.before = fileTimeOf(to->second);
        if (!from && !to)
            f.after = 1; // a bound all the same: times not known stay out, as the choice says
        break;
    }
    default:
        break;
    }
    constexpr std::uint64_t mb = 1 << 20;
    switch (m_sizeChoice) {
    case 1:
        narrowBySize(f, 0, mb - 1);
        break;
    case 2:
        narrowBySize(f, mb, 100 * mb);
        break;
    case 3:
        narrowBySize(f, 100 * mb, 1024 * mb);
        break;
    case 4:
        narrowBySize(f, 1024 * mb + 1);
        break;
    case 5:
        narrowBySize(f, sizeBoundOf(m_sizeMin).value_or(0), sizeBoundOf(m_sizeMax));
        break;
    default:
        break;
    }
    return f;
}

QString Launcher::panelKey() const
{
    // Only what changes the rows: the box's list is the panel's when nothing
    // narrows or reorders it, so expanding keeps the rows (and the selection).
    QString key;
    if (const QStringList conditions = quickConditions(); !conditions.isEmpty())
        key += u"q:"_s + conditions.join(QChar(0x1f)) + u';'; // in the box too: named by keyword
    if (!m_panel)
        return key;
    if (filtersActive()) {
        key += u"f:%1,%2,%3,%4,%5,%6,%7;"_s.arg(m_dateChoice).arg(m_dateFrom, m_dateTo).arg(m_sizeChoice).arg(m_sizeMin, m_sizeMax, m_folderFilter);
    }
    if (m_panelSort.key != SortKey::Rank)
        key += u"o:%1,%2;"_s.arg(static_cast<int>(m_panelSort.key)).arg(m_panelSort.descending ? 1 : 0);
    if (searchText().isEmpty())
        key += u"browse;"_s;
    return key;
}

QJsonObject Launcher::pluginFilters() const
{
    QJsonObject content {{u"contentEnabled"_s, m_scope == Content || (m_contentEnabled && !contentNeedle().isEmpty())},
        {u"contentWords"_s, m_scope == Content ? searchText() : contentNeedle()},
        {u"excludedExtensions"_s, QJsonArray::fromStringList(m_excludedTypes)},
        {u"excludedFileNames"_s, QJsonArray::fromStringList(m_excludedFileNames)}};
    if (m_scope == Content) {
        const QStringList typeFolders = contentTypeFolders();
        content.insert(u"folder"_s, !m_contentFolder.isEmpty() ? m_contentFolder
                : !m_folderFilter.isEmpty() || typeFolders.size() != 1 ? m_folderFilter : typeFolders.front());
        content.insert(u"contentPick"_s, m_contentPick.folder);
        if (!m_contentTypes.isEmpty()) { // the kinds chosen (GitHub #447), as the panel's filters name them
            QJsonArray kinds;
            for (int type : m_contentTypes)
                kinds.append(m_fileTypes[type].id.isEmpty() ? m_fileTypes[type].name : m_fileTypes[type].id);
            content.insert(u"kinds"_s, kinds);
            content.insert(u"extensions"_s, QJsonArray::fromStringList(contentTypeExtensions()));
        }
    }
    if (!m_panel)
        return content;
    const EntryFilter filter = panelFilter();
    const auto time = [](FileTime value) -> QJsonValue {
        return value == 0 ? QJsonValue(QJsonValue::Null)
                          : QJsonValue(QDateTime::fromSecsSinceEpoch(value, QTimeZone::UTC).toString(Qt::ISODate));
    };
    QJsonArray kinds;
    QStringList extensions = fileExtensions();
    if (listsEveryFile(extensions))
        extensions.clear(); // every file: no extension to narrow to, as the plugins read it (docs/plugins.md)
    if (m_fileType >= 0 && m_fileType < m_fileTypes.size()) {
        for (int type : selectedFileTypes())
            kinds.append(m_fileTypes[type].id.isEmpty() ? m_fileTypes[type].name : m_fileTypes[type].id);
    } else if (m_scope == Folders)
        kinds.append(u"folders"_s);
    else if (m_scope == Files)
        kinds.append(u"files"_s);
    else if (m_scope == Content)
        kinds.append(u"content"_s);
    const auto size = [](FileSize bound) -> QJsonValue {
        if (bound == kUnknownSize)
            return QJsonValue::Null;
        if (bound >= packSize(std::numeric_limits<qint64>::max()))
            return std::numeric_limits<qint64>::max();
        return qint64(unpackSize(bound));
    };
    const bool hasMinimum = filter.minSize != 0 || (filter.requireKnownSize && filter.maxSize == kUnknownSize);
    QJsonObject result {{u"modifiedFrom"_s, time(filter.after)}, {u"modifiedTo"_s, time(filter.before)},
        {u"minSize"_s, hasMinimum ? size(filter.minSize) : QJsonValue(QJsonValue::Null)},
        {u"maxSize"_s, size(filter.maxSize)},
        {u"kinds"_s, kinds}, {u"extensions"_s, QJsonArray::fromStringList(extensions)},
        {u"folder"_s, m_folderFilter}};
    for (auto it = content.begin(); it != content.end(); ++it)
        result.insert(it.key(), it.value());
    return result;
}

bool Launcher::sortShownPanel(const QString& currentPath, bool keepRow)
{
    if (!m_panel || m_scope == Apps || m_panelSort.key == SortKey::Rank || m_results.count() < 2)
        return false;
    const auto less = [&](const SearchResult& a, const SearchResult& b) { return resultColumnLess(a, b, m_panelSort); };
    bool alreadySorted = true;
    for (int i = 1; i < m_results.count(); ++i) {
        if (less(*m_results.at(i), *m_results.at(i - 1))) {
            alreadySorted = false;
            break;
        }
    }
    if (alreadySorted)
        return false;
    const SearchResult* current = keepRow ? m_results.at(m_currentRow) : nullptr;
    const QString kept = keepRow ? (currentPath.isEmpty() && current ? current->path : currentPath) : QString();
    SearchResults rows;
    rows.reserve(m_results.count());
    for (int i = 0; i < m_results.count(); ++i)
        rows.push_back(*m_results.at(i));
    std::stable_sort(rows.begin(), rows.end(), less);
    const ParsedQuery parsed = ws::parseQuery(searchText(), regexTerms());
    m_results.assign(std::move(rows), parsed.highlights, parsed.fuzzyHighlights, m_matchChineseVariants);
    if (keepRow && !kept.isEmpty())
        emit panelRowRestored(m_results.indexOf(kept));
    return true;
}

void Launcher::setDateChoice(int choice)
{
    choice = std::clamp(choice, 0, 5);
    if (choice == m_dateChoice)
        return;
    m_dateChoice = choice;
    m_chosenPath.clear();
    m_results.setStartPath({});
    emit filtersChanged();
    if (m_panel)
        search();
}

void Launcher::setDateRange(const QString& from, const QString& to)
{
    if (from == m_dateFrom && to == m_dateTo && m_dateChoice == 5)
        return;
    m_dateFrom = from;
    m_dateTo = to;
    m_dateChoice = 5;
    m_chosenPath.clear();
    m_results.setStartPath({});
    emit filtersChanged();
    if (m_panel)
        search();
}

void Launcher::setSizeChoice(int choice)
{
    choice = std::clamp(choice, 0, 5);
    if (choice == m_sizeChoice)
        return;
    m_sizeChoice = choice;
    m_chosenPath.clear();
    m_results.setStartPath({});
    emit filtersChanged();
    if (m_panel)
        search();
}

void Launcher::setSizeRange(const QString& minMb, const QString& maxMb)
{
    if (minMb == m_sizeMin && maxMb == m_sizeMax && m_sizeChoice == 5)
        return;
    m_sizeMin = minMb;
    m_sizeMax = maxMb;
    m_sizeChoice = 5;
    m_chosenPath.clear();
    m_results.setStartPath({});
    emit filtersChanged();
    if (m_panel)
        search();
}

void Launcher::setNameFilter(const QString& starts, const QString& ends, const QString& lacks, const QString& contains)
{
    if (starts == m_nameStarts && ends == m_nameEnds && lacks == m_nameLacks && contains == m_nameContains)
        return;
    m_nameStarts = starts;
    m_nameEnds = ends;
    m_nameContains = contains;
    m_nameLacks = lacks;
    m_nameCondition = nameCondition(starts, ends, lacks, contains);
    m_chosenPath.clear();
    m_results.setStartPath({});
    emit filtersChanged();
    if (m_panel)
        search();
}

void Launcher::clearNameFilter()
{
    m_nameStarts.clear();
    m_nameEnds.clear();
    m_nameContains.clear();
    m_nameLacks.clear();
    m_nameCondition.clear();
}

void Launcher::setFolderFilter(const QString& path)
{
    QString folder = QDir::toNativeSeparators(path.trimmed());
    while (folder.size() > 3 && folder.endsWith(u'\\'))
        folder.chop(1);
    if (folder == m_folderFilter)
        return;
    m_folderFilter = folder;
    m_chosenPath.clear();
    m_results.setStartPath({});
    emit filtersChanged();
    if (m_panel)
        search();
}

void Launcher::pickFolderFilter()
{
    // The dialog is a window of ours over the launcher: the launcher stays
    // (App's activeChanged lets a command of ours keep it, systemCommandRunning).
    const auto owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    m_systemCommand = true;
    const QString path = shell::pickFolder(owner, tr("选择要在其中搜索的文件夹"), m_folderFilter);
    m_systemCommand = false;
    if (m_window)
        m_window->requestActivate();
    if (path.isEmpty())
        return;
    setFolderFilter(path);
    if (!m_panel)
        emit panelToggleRequested(); // not the hand of Ctrl+E: no word about the shortcut
}

void Launcher::clearFilters()
{
    if (!filtersActive())
        return;
    m_dateChoice = 0;
    m_dateFrom.clear();
    m_dateTo.clear();
    m_sizeChoice = 0;
    m_sizeMin.clear();
    m_sizeMax.clear();
    m_folderFilter.clear();
    m_quickFiltersOn.clear();
    clearNameFilter();
    m_chosenPath.clear();
    m_results.setStartPath({});
    emit filtersChanged();
    if (m_panel)
        search();
}

void Launcher::sortBy(int key)
{
    const auto sortKey = static_cast<SortKey>(std::clamp(key, 0, 8));
    SortOrder order;
    if (sortKey == m_panelSort.key && sortKey != SortKey::Rank) {
        // Three-state cycle: column's natural direction -> reversed -> back to
        // default ranking so a user can always return to Best Match by mouse (GitHub #841).
        if (m_panelSort.descending == defaultDescending(sortKey))
            order = {sortKey, !m_panelSort.descending};
        else
            order = {SortKey::Rank, false};
    } else {
        // Names and paths up (a to z); sizes and times down (the largest, the newest first).
        order = {sortKey, defaultDescending(sortKey)};
    }
    setPanelSort(order);
}

int Launcher::panelSortChoice() const
{
    for (int sort = BestMatch; sort < MostOpened; ++sort) {
        if (columnOrder(static_cast<Sort>(sort)) == m_panelSort)
            return sort;
    }
    return -1;
}

bool Launcher::panelSortCustom() const
{
    return m_savedPanelSort.has_value() || m_panelSort != columnOrder(sort());
}

void Launcher::choosePanelSort(int sort)
{
    setPanelSort(columnOrder(static_cast<Sort>(std::clamp(sort, int(BestMatch), int(MostOpened)))));
}

void Launcher::resetPanelSort()
{
    const bool hadSaved = m_savedPanelSort.has_value();
    m_savedPanelSort.reset();
    if (hadSaved)
        savePanelSort();
    const SortOrder target = columnOrder(sort());
    if (target == m_panelSort) {
        if (hadSaved)
            emit panelSortChanged();
        return;
    }
    setPanelSort(target, false);
}

void Launcher::setPanelSort(SortOrder order, bool persist)
{
    const bool changed = order != m_panelSort;
    if (persist) {
        const std::optional<SortOrder> nextSaved = !m_filterSort && order == columnOrder(sort())
            ? std::nullopt : std::optional<SortOrder>(order);
        if (nextSaved != m_savedPanelSort) {
            m_savedPanelSort = nextSaved;
            savePanelSort();
            if (!changed)
                emit panelSortChanged();
        }
    }
    if (!changed)
        return;
    m_panelSort = order;
    // User chose a new sort: start at the top of that order, not a stale row (GitHub #841).
    m_chosenPath.clear();
    m_results.setStartPath({});
    emit panelSortChanged();
    if (m_keyword) {
        sortShownPanel({}, false);
        emit resultsReplaced();
    }
    if (m_panel && m_window && m_window->isVisible() && !m_keyword)
        search();
}

} // namespace ws
