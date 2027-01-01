// Launcher's keywords and the plugins behind them.
#include "Launcher.h"
#include "LauncherParts.h"
#include "platform/ContentOpen.h"
#include "CommandLaunch.h"
#include "Details.h"
#include "FileIconProvider.h"
#include "FileIndex.h"
#include "Host.h"
#include "KeyChord.h"
#include "Merge.h"
#include "ZeroCode.h"
#include "PathText.h"
#include "Query.h"
#include "RunLine.h"
#include "ToastPolicy.h"
#include "TrayPrograms.h"
#include "Unc.h"
#include "WebDav.h"
#include "platform/FileManagers.h"
#include "platform/Power.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"
#include "platform/WindowSearch.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <QScopedValueRollback>
#include <QScreen>
#include <QSet>
#include <QTimer>
#include <QStyleHints>

#include <windows.h>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace launcherparts;

constexpr QStringView kShotIcon = u"glyph:U+E722"; // Camera
constexpr int kShotRows = 500;

// ---- plugins ------------------------------------------------------------------

QString Launcher::pluginKeyword() const
{
    return m_keyword ? m_keyword->keyword : QString();
}

QString Launcher::keywordWords() const
{
    return m_keyword ? m_keyword->words.trimmed() : QString();
}

QString Launcher::pluginLabel() const
{
    return m_keyword ? m_keyword->label : QString();
}

QString Launcher::pluginIcon() const
{
    return m_keyword ? m_keyword->icon : QString();
}

// After the keyword, while nothing follows it: the user is about to type
// the words, so the hint sits where they go.
QString Launcher::pluginHint() const
{
    return m_keyword && m_keyword->words.isEmpty() && m_query.endsWith(u' ') ? m_keyword->hint : QString();
}

QString Launcher::pluginWaiting() const
{
    if (!m_keyword || m_pluginPending.isEmpty() || !m_pluginSlow)
        return {};
    return m_pluginProgress.isEmpty() ? tr("正在等 %1…").arg(m_keyword->label) : m_pluginProgress;
}

QString Launcher::pluginName(const QString& pluginId) const
{
    if (m_plugins) {
        if (const plugin::Entry* e = m_plugins->catalog().find(pluginId); e && e->manifest)
            return e->manifest->name.pick(uiLocale());
    }
    return pluginId;
}

bool Launcher::clearToKeyword()
{
    if (!m_keyword || m_keyword->words.isEmpty())
        return false;
    setQuery(m_keyword->keyword + u' ');
    return true;
}

// The row with an autocomplete: `row` itself, else (outside keyword mode,
// where the row's own is all Tab means) the hint row offering a keyword
// that begins with what was typed, which sits among the rows, not under
// the keyboard ("uu": Tab gives "uuid " from the app row above it). A
// command kept in the favorites is a hint row in the start list too, with
// nothing typed: only the keyboard on it has Tab complete it (GitHub #537).
const SearchResult* Launcher::completionRow(int row) const
{
    const SearchResult* r = m_results.at(row);
    if (r && ((r->isPlugin() && !r->plugin->autocomplete.isEmpty()) || r->suggestion || completesWebKeyword(*r)))
        return r;
    if (m_keyword)
        return nullptr;
    for (int i = 0; i < m_results.count(); ++i) {
        const SearchResult* h = m_results.at(i);
        if (plugin::isHintRow(*h) && navigation::offersKeyword(m_query, h->plugin->autocomplete))
            return h;
    }
    return nullptr;
}

// A site's own row, found by a part of its keyword or by its name ("b" or
// "百度" for baidu, GitHub #303): Tab puts its keyword and a space in the
// box, the words to search for typed on from there. Not for a page that
// takes no words, nor once the box holds just that.
bool Launcher::completesWebKeyword(const SearchResult& r) const
{
    if (!r.isWeb() || r.suggestion || !r.words.isEmpty() || r.keyword.isEmpty() || m_keyword)
        return false;
    const auto web = std::ranges::find_if(m_web, [&](const WebShortcut& w) { return w.keyword.compare(r.keyword, Qt::CaseInsensitive) == 0; });
    if (web == m_web.end() || !web->searches())
        return false;
    return !(m_query.endsWith(u' ') && m_query.trimmed().compare(r.keyword, Qt::CaseInsensitive) == 0);
}

navigation::TabAction Launcher::tabAction(int row) const
{
    if (m_scope == Apps)
        return navigation::TabAction::SwitchScope;
    const SearchResult* r = m_results.at(row);
    // The folder the box lists already (the first row under "D:\Work\"):
    // going into it changes nothing, Tab is the scopes' there (GitHub #361).
    const pathtext::TypedPath typed = pathtext::splitTyped(m_query);
    if (r && typed.name.isEmpty() && pathtext::sameFolder(typed.folder, r->path))
        r = nullptr;
    return navigation::tabAction(static_cast<ws::Scope>(m_scope), bool(m_keyword), m_tabEntersFavoriteFolder, r,
        completionRow(row) != nullptr, r && stepsInto(*r));
}

// GitHub #361: a folder the user chose in this list (chooseRow), or the one
// that completes the path being typed ("D:\Wo" on D:\Work, as a shell
// completes it). Not where the words are no names or no path: a plugin's
// keyword, regex mode. Typed in a folder's window (GitHub #454), the words
// are a path from that folder: "合" there is completed by its folder 合同.
bool Launcher::stepsInto(const SearchResult& r) const
{
    if (m_keyword || regexTerms() || !navigation::canBrowseFolder(r))
        return false;
    if (!m_chosenPath.isEmpty() && pathtext::samePath(r.path, m_chosenPath))
        return true;
    // A moment after typing, the rows on screen are the last query's: none
    // of them completes what is typed now (autocomplete waits for this one's).
    return !rowsComing() && navigation::completesPath(typedPath(), r.path);
}

pathtext::TypedPath Launcher::typedPath() const
{
    return typedInFolder() ? navigation::typedIn(m_typingFolder, typingWords()) : pathtext::splitTyped(m_query);
}

bool Launcher::completingPath() const
{
    if (m_keyword || regexTerms() || m_scope == Content || m_scope == Apps)
        return false;
    const pathtext::TypedPath typed = typedPath();
    return !typed.folder.isEmpty() && !typed.name.isEmpty() && !typed.name.front().isSpace();
}

void Launcher::leaveKeyword()
{
    if (m_keyword)
        setQuery({});
}

bool Launcher::searchKeywordAsWords()
{
    // Only the first word as typed is a keyword (Catalog::match): quoted, it
    // is a word of the name, as any quoted word is.
    QString keyword;
    QString words;
    if (m_keyword) {
        keyword = m_keyword->keyword;
        words = m_keyword->words.trimmed();
    } else if (keywordAlone()) {
        keyword = m_query.trimmed();
    } else {
        return false;
    }
    setQuery(u'"' + keyword + u'"' + (words.isEmpty() ? u" "_s : u' ' + words));
    emit caretRequested(static_cast<int>(m_query.size()), false);
    return true;
}

bool Launcher::keywordAlone() const
{
    if (m_keyword || m_filePrefix || !m_queryError.isEmpty())
        return false;
    if (!m_shotKeyword.isEmpty() && m_shotHooks.list && m_scope == All
        && searchText().compare(m_shotKeyword, Qt::CaseInsensitive) == 0)
        return true;
    // Where Merge offers it (startPluginQuery's begin(): 全部, or the panel outside 内容).
    return m_plugins && m_merge && (m_scope == All || m_panel) && m_scope != Content && m_scope != Apps
        && m_plugins->catalog().loneKeyword(m_query);
}

// ---- The screenshot history (jt) ----------------------------------------

void Launcher::setScreenshots(const QString& keyword, ScreenshotHooks hooks)
{
    const bool changed = keyword != m_shotKeyword;
    m_shotKeyword = keyword;
    m_shotHooks = std::move(hooks);
    if ((changed || screenshotMode()) && m_window && m_window->isVisible())
        search(); // the keyword typed is one no longer, now is, or its empty state changed
    else if (screenshotMode())
        emit pluginChanged();
}

bool Launcher::screenshotMode() const
{
    return m_keyword && isShotHistory(m_keyword->pluginId, m_keyword->commandId);
}

QString Launcher::screenshotEmptyReason() const
{
    return screenshotMode() && m_shotHooks.emptyReason ? m_shotHooks.emptyReason() : QString();
}

void Launcher::refreshScreenshots()
{
    if (screenshotMode() && m_window && m_window->isVisible())
        search();
}

bool Launcher::undoScreenshotRemoval()
{
    if (!screenshotMode() || !m_shotHooks.undo || !m_shotHooks.undo())
        return false;
    search();
    return true;
}

// As a plugin's keyword: first in the box, then a space; the words after it
// are looked for in what was read in the pictures. In 全部 only (matchKeyword).
std::optional<Launcher::KeywordMode> Launcher::matchScreenshotKeyword(const QString& text) const
{
    if (m_shotKeyword.isEmpty() || !m_shotHooks.list)
        return std::nullopt;
    QStringView typed(text);
    while (!typed.isEmpty() && typed.front().isSpace())
        typed = typed.mid(1);
    if (typed.size() <= m_shotKeyword.size() || !typed.startsWith(m_shotKeyword, Qt::CaseInsensitive)
        || !typed.at(m_shotKeyword.size()).isSpace())
        return std::nullopt;
    const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    return KeywordMode {kShotPlugin.toString(), kShotCommand.toString(), typed.left(m_shotKeyword.size()).toString(),
        typed.mid(m_shotKeyword.size() + 1).trimmed().toString(), tr("截图历史"), tr("输入文字，在截图里识别出的文字中找"),
        FileIconProvider::pluginIconUrl(kShotPlugin.toString(), kShotIcon.toString(), dark)};
}

// A row per screenshot, newest first: the start of its words for a title,
// its size and when it was taken under it, its picture for an icon.
SearchResults Launcher::screenshotRows(const QString& words) const
{
    SearchResults rows;
    if (!m_shotHooks.list)
        return rows;
    const std::vector<Screenshot> shots = m_shotHooks.list(words);
    for (const Screenshot& shot : shots) {
        if (rows.size() >= kShotRows)
            break;
        auto p = std::make_shared<PluginRow>();
        p->pluginId = kShotPlugin.toString();
        p->commandId = kShotCommand.toString();
        p->itemId = u'#' + QString::number(shot.id);
        p->source = tr("截图");
        const QString taken = QDateTime::fromMSecsSinceEpoch(shot.created).toString(u"yyyy-MM-dd HH:mm"_s);
        p->subtitle = tr("%1 × %2 · %3").arg(shot.width).arg(shot.height).arg(taken);
        p->icon = kShotIcon.toString();
        const QString text = shot.ocr.simplified();
        p->copy = text;
        p->actions = {{u"paste"_s, tr("复制并粘贴"), u"Enter"_s}, {u"pin"_s, tr("贴到屏幕"), u"Ctrl+Enter"_s},
            {u"edit"_s, tr("编辑"), u"Shift+Enter"_s}};
        SearchResult r;
        r.name = text.isEmpty() ? tr("（没有识别出文字）") : text.left(120);
        r.path = plugin::pluginPath(p->pluginId, p->commandId, p->itemId);
        r.target = shot.imagePath;
        r.modified = static_cast<std::uint32_t>(std::max<qint64>(0, shot.created / 1000));
        r.app = AppKind::Plugin;
        r.score = 100;
        r.clipId = shot.id;
        r.plugin.row = std::move(p);
        rows.append(std::move(r));
    }
    return rows;
}

// The keyword typed alone ("jt"): a row offering it, first and current, as
// a plugin keyword's hint row (plugin::hintRow): Enter, Tab or a space
// opens the list.
void Launcher::placeScreenshotHint()
{
    if (m_shotKeyword.isEmpty() || !m_shotHooks.list || m_scope != All
        || searchText().compare(m_shotKeyword, Qt::CaseInsensitive) != 0)
        return;
    auto p = std::make_shared<PluginRow>();
    p->pluginId = kShotPlugin.toString();
    p->commandId = kShotCommand.toString();
    p->itemId = plugin::kHintItem.toString();
    p->source = tr("截图");
    p->subtitle = tr("按空格进入；Enter 或 Tab 也行");
    p->icon = kShotIcon.toString();
    p->autocomplete = m_shotKeyword + u' ';
    p->setQuery = p->autocomplete;
    p->score = 100;
    SearchResult r;
    r.name = m_shotKeyword + u" — "_s + tr("截图历史");
    r.path = plugin::pluginPath(p->pluginId, p->commandId, p->itemId);
    r.app = AppKind::Plugin;
    r.score = 100;
    r.plugin.row = std::move(p);
    for (int i = 0; i < m_results.count(); ++i) {
        if (m_results.at(i)->path == r.path)
            return;
    }
    m_results.insert(0, r);
    emit betterFirstRow();
}

void Launcher::performScreenshot(const SearchResult& result, Action action)
{
    const qint64 id = result.clipId;
    switch (static_cast<int>(action)) {
    case Open:
    case PluginAction:
        if (m_shotHooks.paste)
            m_shotHooks.paste(id);
        return;
    case Reveal:
    case PinPicture:
    case PluginAction + 1:
        if (!m_pictureVerbs.pin)
            return;
        emit pinRequested(result.target, true);
        emit dismissRequested();
        return;
    case Alternate:
    case EditPicture:
    case PluginAction + 2:
        if (m_shotHooks.edit) {
            emit dismissRequested(); // first: the editing window takes the front
            m_shotHooks.edit(id);
        }
        return;
    case CopyItem:
        if (m_shotHooks.copy)
            m_shotHooks.copy(id);
        flash(tr("已复制截图"));
        return;
    case CopyName:
    case CopyPath:
        if (result.plugin && !result.plugin->copy.isEmpty()) {
            copyText(result.plugin->copy);
            flash(tr("已复制文字"));
        }
        return;
    case RemoveScreenshot:
        if (m_shotHooks.remove) {
            m_shotHooks.remove(id);
            search();
            flash(tr("已从历史删除；Ctrl+Z 撤销"));
        }
        return;
    default:
        return;
    }
}

std::optional<Launcher::KeywordMode> Launcher::matchKeyword(const QString& text) const
{
    // 全部's (a command typed in another scope brings the box there:
    // followKeywordScope); the panel's plugins and screenshot history answer in its every scope.
    if (m_scope == All)
        return keywordOf(text, true);
    return m_panel ? keywordOf(text, true) : std::nullopt;
}

std::optional<Launcher::KeywordMode> Launcher::keywordOf(const QString& text, bool shots) const
{
    if (shots) {
        if (std::optional<KeywordMode> found = matchScreenshotKeyword(text))
            return found;
    }
    if (!m_plugins || !m_merge || text.trimmed().isEmpty())
        return std::nullopt;
    for (const plugin::Match& m : m_plugins->catalog().match(text)) {
        // An instant command's keyword alone leaves the list the search's:
        // its rows lead it (plugin::Merge, GitHub #242).
        if (m.kind != plugin::Match::Kind::Keyword || m.alone)
            continue;
        const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
        const QString locale = uiLocale();
        const QString icon = !m.command->icon.isEmpty() ? m.command->icon : m.entry->manifest->icon;
        return KeywordMode {m.entry->id, m.command->id, m.keyword, m.text,
            m.command->title.pick(locale).isEmpty() ? m.entry->manifest->name.pick(locale) : m.command->title.pick(locale),
            m.command->hint.pick(locale), FileIconProvider::pluginIconUrl(m.entry->id, icon, dark),
            m.command->run.kind == plugin::Run::Kind::Program ? m.command->run.suggest : QString(), m.command->history};
    }
    return std::nullopt;
}

bool Launcher::typedCommand(const QString& text) const
{
    if (keywordOf(text, true))
        return true;
    if (!m_panel && !m_folderSearch && !m_filePrefix && !m_regexMode
        && (runline::typed(text) || runline::typedInFolder(text)))
        return true; // a line to run is 全部's, whichever tab it is typed in
    // A site's search, from the space after its keyword on ("baidu ", then
    // "baidu 天气"). Not a page's: its keyword and more words are a name.
    const std::optional<TypedKeyword> typed = typedKeyword(m_web, text);
    return typed && !typed->atEnd && m_web[typed->index].searches()
        && (!typed->words.isEmpty() || (!text.isEmpty() && text.back().isSpace()));
}

void Launcher::followKeywordScope()
{
    if (m_keywordFrom) {
        if (typedCommand(m_query))
            return; // the command's still
        Scope back = *std::exchange(m_keywordFrom, std::nullopt);
        if ((back == Content && !m_contentEnabled) || (back == Apps && !appsTab()))
            back = All; // its tab went meanwhile
        if (m_filePrefix) { // typed in the command's place (":pic 报告"): the scope after that prefix
            m_filePrefix->scope = back;
            return;
        }
        if (back == m_scope)
            return;
        m_scope = back;
    } else {
        // The panel takes keywords in its every scope (matchKeyword), the
        // bar on a folder keeps to its own; a prefix gives its scope.
        if (m_scope == All || m_panel || m_folderSearch || m_filePrefix || !typedCommand(m_query))
            return;
        m_keywordFrom = m_scope;
        m_scope = All;
    }
    emit scopeChanged();
    refreshKeyHints();
}

// Part of search(): the plugins the text triggers are asked (and the
// earlier query cancelled); a keyword's command takes the list (m_keyword).
void Launcher::startPluginQuery(const QString& text, std::optional<KeywordMode> keyword)
{
    const bool was = m_keyword.has_value();
    m_keyword.reset();
    m_pluginPending.clear();
    m_pluginWait.stop();
    m_pluginSlow = false;
    m_pluginProgress.clear();
    if (!m_queryError.isEmpty() || (!keyword && runLine())) {
        ++m_pluginQueryId;
        if (m_plugins)
            m_plugins->cancelAll();
        if (m_merge)
            m_merge->begin(m_pluginQueryId, text, {}, {});
        if (was)
            emit pluginChanged();
        return;
    }
    if (keyword && isShotHistory(keyword->pluginId, keyword->commandId)) {
        // Win顺's own list: no plugin is asked, and whatever they were
        // asked before is moot (their answers come for an older id).
        const std::uint64_t id = ++m_pluginQueryId;
        if (m_plugins)
            m_plugins->cancelAll();
        m_keyword = std::move(keyword);
        if (m_merge)
            m_merge->begin(id, text, m_keyword->pluginId, m_keyword->commandId);
        emit pluginChanged();
        return;
    }
    if (!m_plugins || !m_merge) {
        if (was)
            emit pluginChanged();
        return;
    }
    const auto scope = keyword && m_panel ? ws::Scope::All : static_cast<ws::Scope>(m_scope);
    const std::uint64_t id = ++m_pluginQueryId;
    m_keyword = std::move(keyword);
    // 内容 narrowed to kinds of file: the providers' rows too (GitHub #447), as the scan's (setContentPlace).
    const bool kinds = m_scope == Content && !m_keyword;
    m_merge->setContentKinds(kinds ? contentTypeExtensions() : QStringList(),
        kinds && m_contentFolder.isEmpty() && m_folderFilter.isEmpty() ? contentTypeFolders() : QStringList());
    m_merge->setContentFiles(kinds ? splitContentQuery(text, m_regexMode).files : QStringList());
    // The keywords offered as rows are 全部's (matchKeyword): in 文件 and 文件夹 they could not be run.
    m_merge->setSuggestionsEnabled(m_scope == All && !m_panel && !m_folderSearch && !m_filePrefix && !m_regexMode
        && m_typingPrefix.isEmpty() && typedQuick().filters.isEmpty() && !favoriteFolderKeyword());
    m_merge->begin(id, text, m_keyword ? m_keyword->pluginId : QString(), m_keyword ? m_keyword->commandId : QString(),
        m_scope == Content, m_scope == All || m_panel);
    m_pluginTimer.start();
    m_plugins->query(text, scope, id, pluginFilters()); // zero-code ones answer within
    if (!m_pluginPending.isEmpty())
        m_pluginWait.start();
    if (was || m_keyword)
        emit pluginChanged();
    if (was != m_keyword.has_value())
        refreshKeyHints(); // Shift+Tab's, before any row comes
}

void Launcher::onPluginTaken(std::uint64_t queryId, const QString& pluginId)
{
    if (queryId == m_pluginQueryId)
        m_pluginPending.insert(pluginId);
}

void Launcher::onPluginResults(std::uint64_t queryId, const QString& pluginId, const QString& commandId,
    const QList<ws::plugin::Item>& items, bool partial, bool replace)
{
    if (queryId != m_pluginQueryId || !m_merge)
        return;
    const SearchResult* current = m_results.at(m_currentRow);
    const QString currentPath = current ? current->path : QString();
    // The keyword's list as it stands, when this changes it by itself (a
    // rerun, a later batch: not the first rows for what was typed).
    const bool update = m_keyword && m_keyword->pluginId == pluginId && !m_replacePending && !m_panel;
    QStringList before;
    if (update) {
        before.reserve(m_results.count());
        for (int i = 0; i < m_results.count(); ++i)
            before.append(m_results.at(i)->path);
    }
    plugin::Items filtered = items;
    const QStringList typeFolders = fileTypeFolders();
    if (!m_keyword && !typeFolders.isEmpty()) {
        const QStringList extensions = fileExtensions();
        filtered.removeIf([&](const plugin::Item& item) {
            if (item.open.kind != plugin::Open::Kind::Path || !pathtext::inChosenFolders(typeFolders, item.open.target))
                return true;
            return !listsEveryFile(extensions) && !extensions.contains(QFileInfo(item.open.target).suffix(), Qt::CaseInsensitive);
        });
    }
    if (m_panel) {
        const EntryFilter filter = panelFilter();
        // The quick filters, for a row that opens a file: by its path, as a
        // file's own row. The rest (a note, a web page) are in no folder.
        ws::ParsedQuery gate;
        gate.conditions = ws::parseConditions(quickConditions());
        const ws::NameMatcher quick(gate);
        const QStringList extensions = fileExtensions();
        const bool filterByExt = !extensions.isEmpty() && !listsEveryFile(extensions);
        filtered.removeIf([&](const plugin::Item& item) {
            if (!gate.conditions.empty() && item.open.kind == plugin::Open::Kind::Path
                && quick.matchPath(QDir::toNativeSeparators(item.open.target), false, item.modified,
                       item.size >= 0 ? packSize(static_cast<std::uint64_t>(item.size)) : kUnknownSize)
                    < 0)
                return true;
            if (item.modified != 0 && filter.byTime()) {
                const EntryFilter time {.after = filter.after, .before = filter.before};
                if (!time.fits(item.modified, kUnknownSize, false))
                    return true;
            }
            if (item.size >= 0 && filter.bySize()) {
                const FileSize size = packSize(item.size);
                if (size < filter.minSize || size > filter.maxSize)
                    return true;
            }
            if (!m_folderFilter.isEmpty() && item.open.kind == plugin::Open::Kind::Path) {
                const QString folder = QDir::toNativeSeparators(m_folderFilter);
                const QString path = QDir::toNativeSeparators(item.open.target);
                if (path.compare(folder, Qt::CaseInsensitive) != 0
                    && !path.startsWith(folder.endsWith(u'\\') ? folder : folder + u'\\', Qt::CaseInsensitive))
                    return true;
            }
            if (filterByExt) {
                if (item.open.kind != plugin::Open::Kind::Path)
                    return true;
                const QString extension = QFileInfo(item.open.target).suffix();
                if (extension.isEmpty() || !extensions.contains(extension, Qt::CaseInsensitive))
                    return true;
            }
            return false;
        });
    }
    m_merge->results(queryId, pluginId, commandId, filtered, partial, replace);
    // 内容: the providers' rows do not wait for the native scan (with no
    // content index it reads file after file); they take the place of the
    // last query's rows, and its matches go in above them as they come.
    if (m_merge->contentOnly() && !m_merge->namesReady() && m_merge->answerHeld()) {
        if (m_replacePending)
            showRows({}, {}); // namesShown
        else
            m_merge->namesShown();
    }
    if (m_merge->takeBetterFirstRow())
        emit betterFirstRow();
    sortShownPanel(currentPath);
    if (update)
        followCurrentRow(before, currentPath);
    refreshStatus();
}

// A keyword's list changed by itself (onPluginResults): rows come and go
// above the keyboard's (a request arrives, a device shows up), so the row
// the keyboard is on would be another under the same Enter. The keyboard
// follows its row, the first row's too (GitHub #113: a request coming in on
// top never takes an Enter meant for the row below; the user moves onto it).
// A row that went, or a row clicked that changed, does nothing for a moment
// (trigger, clickRow). Only right after the list opened from that plugin's
// notification (openedFromToast) does the first row stay first, once: the
// list opens as it was when hidden, and the request the notification was
// about comes in on top a moment later. Enter waits a moment there too.
void Launcher::followCurrentRow(const QStringList& before, const QString& currentPath, bool holdRow)
{
    const int count = m_results.count();
    if (!m_rowClock.isValid())
        m_rowClock.start();
    m_rowChangedAt.resize(count);
    QStringList after;
    after.reserve(count);
    for (int i = 0; i < count; ++i) {
        after.append(m_results.at(i)->path);
        if (i >= before.size() || after[i] != before[i])
            m_rowChangedAt[i] = m_rowClock.elapsed() + 1;
    }
    const bool standIn = m_currentGone.isValid() && m_currentGone.elapsed() < 800;
    const bool openedForIt = m_toastOpened.isValid() && m_toastOpened.elapsed() < kToastOpenMs && m_keyword
                             && m_keyword->pluginId == m_toastPlugin;
    const navigation::RowFollow follow
        = navigation::followRow(before, after, m_currentRow, currentPath, standIn, openedForIt, holdRow);
    if (follow.kind == navigation::RowFollow::Kind::Stay)
        return;
    const QScopedValueRollback following(m_following, true);
    if (follow.kind == navigation::RowFollow::Kind::Wait) {
        // Past the end of a shorter list it goes to the last row, still
        // waiting (the list would move it there later, as if chosen).
        if (m_currentRow == 0 && openedForIt)
            m_toastOpened.invalidate(); // once: what the notification was about came
        m_currentGone.start();
        if (m_currentRow != 0)
            emit currentRowMoved(m_currentRow < count ? -1 : count - 1); // -1: only closes a menu opened on it
        followPreview(); // the selected row shows another file
        return;
    }
    emit currentRowMoved(follow.row);
}

void Launcher::openedFromToast(const QString& pluginId)
{
    m_toastPlugin = pluginId;
    m_toastOpened.start();
}

bool Launcher::rowJustChanged(int row) const
{
    if (row < 0 || row >= m_rowChangedAt.size() || m_rowChangedAt[row] == 0)
        return false;
    return m_rowClock.elapsed() + 1 - m_rowChangedAt[row] < 800;
}

void Launcher::forgetRowChanges()
{
    m_rowChangedAt.clear();
    m_currentGone.invalidate();
}

void Launcher::onPluginFinished(std::uint64_t queryId, const QString& pluginId)
{
    if (queryId == m_pluginQueryId)
        pluginSettled(pluginId);
}

void Launcher::onPluginFailed(std::uint64_t queryId, const QString& pluginId, const QString& why)
{
    if (queryId != m_pluginQueryId)
        return;
    m_pluginError = tr("%1：%2").arg(pluginName(pluginId), why);
    m_pluginErrorTimer.start();
    // The keyword's command gave nothing: an empty list, not the last query's rows.
    if (m_keyword && m_keyword->pluginId == pluginId && m_replacePending)
        showPluginRows({});
    pluginSettled(pluginId);
}

void Launcher::onPluginProgress(std::uint64_t queryId, const QString& pluginId, const QString& text)
{
    if (queryId != m_pluginQueryId || !m_keyword || m_keyword->pluginId != pluginId)
        return;
    m_pluginProgress = text;
    refreshStatus();
}

void Launcher::pluginSettled(const QString& pluginId)
{
    m_pluginPending.remove(pluginId);
    if (m_pluginPending.isEmpty()) {
        m_pluginWait.stop();
        m_pluginSlow = false;
        m_pluginElapsedUs = m_pluginTimer.isValid() ? m_pluginTimer.nsecsElapsed() / 1000 : 0;
    }
    refreshStatus();
}

// A plugin row's action: Enter, Ctrl+Enter and Shift+Enter are the first
// three of its actions (its own, else its command's); the menu names them
// by number. The default one is done here when the row says how (open,
// setQuery, search: no round trip, and no process needed); every other
// goes to the plugin, whose effects come back (onPluginActionDone). Never
// as administrator: a plugin's rows open with the user's rights, always.
void Launcher::fillPluginFavorites(SearchResults& rows) const
{
    std::optional<plugin::FavoriteTexts> texts; // made for the first such row
    for (SearchResult& r : rows) {
        if (!r.isPlugin() || !r.favorite || !r.plugin)
            continue;
        if (!m_plugins) {
            r.missing = true;
            continue;
        }
        if (!texts)
            texts = plugin::FavoriteTexts {tr("打开"), tr("%1 · 关键词 %2")};
        plugin::fillFavoriteRow(r, m_plugins->catalog(), uiLocale(), *texts);
    }
}

bool Launcher::performPluginLink(const QString& url)
{
    const QString path = pluginCommandLinkPath(url);
    if (path.isEmpty())
        return false;
    Favorite link;
    link.kind = Favorite::Kind::Plugin;
    link.path = path;
    const PluginFavoritePath parts = pluginFavoritePath(path);
    link.pluginItem = QJsonObject {{u"id"_s, parts.itemId}};
    SearchResults rows {pluginFavoriteRow(link)};
    fillPluginFavorites(rows);
    if (rows.first().missing) {
        // Not installed, or off: where that is put right, not a word that it cannot be done.
        emit pluginSettingsRequested(parts.pluginId);
        emit dismissRequested();
        return true;
    }
    if (const QString words = performPluginFavorite(rows.first()); !words.isEmpty())
        setQuery(words);
    return true;
}

QString Launcher::performPluginFavorite(const SearchResult& row)
{
    if (!row.isPlugin() || !row.plugin)
        return {};
    if (!row.plugin->setQuery.isEmpty())
        return row.plugin->setQuery;
    performPlugin(row, Open);
    return {};
}

// Why a plugin favorite's row does nothing (`missing`): its plugin off, or
// gone (uninstalled, its command dropped by an update).
QString Launcher::pluginFavoriteMissing(const SearchResult& result) const
{
    const QString name = pluginName(result.plugin->pluginId);
    if (m_plugins && m_plugins->catalog().find(result.plugin->pluginId) && !m_plugins->catalog().enabled(result.plugin->pluginId))
        return tr("“%1”的插件“%2”没有启用，可在设置的“插件”里打开").arg(result.name, name);
    return tr("“%1”的插件已不在（卸载了，或新版本没有这项）；右键可从收藏夹移除").arg(result.name);
}

void Launcher::performPlugin(const SearchResult& result, Action action)
{
    const PluginRow& p = *result.plugin;
    if (result.missing && result.favorite && (action == Open || action == Reveal || action == Alternate || action >= PluginAction)) {
        const QString why = pluginFavoriteMissing(result);
        if (m_window && m_window->isVisible())
            flash(why);
        else
            emit unseenNotice(m_plugins && m_plugins->catalog().find(p.pluginId) ? pluginName(p.pluginId) : tr("收藏夹"), why);
        return;
    }
    const QString text = p.copy.isEmpty() ? result.name : p.copy;
    // A row that stands for a file (图片文字搜索's) is copied, its path copied
    // and its folder opened as the file's own row; its text is the menu's
    // 复制文字 (GitHub #448).
    const QString file = plugin::fileOf(result);
    switch (action) {
    case CopyItem:
        if (!file.isEmpty()) {
            copyFiles({file});
            flash(tr("已复制，可在资源管理器中粘贴"));
            return;
        }
        copyText(text, p.secret);
        flash(tr("已复制"));
        return;
    case CopyPath:
        copyText(file.isEmpty() ? text : file, p.secret);
        flash(file.isEmpty() ? tr("已复制") : tr("已复制路径"));
        return;
    case CopyText:
        copyText(text, p.secret);
        flash(tr("已复制文字"));
        return;
    case Reveal:
        if (!file.isEmpty() && p.actions.size() < 2) { // else the plugin's second action, below
            if (!m_revealer || !m_revealer(file))
                shell::reveal(file);
            emit dismissRequested();
            return;
        }
        break;
    case CopyName:
        copyText(result.name, p.secret);
        flash(tr("已复制名称"));
        return;
    case Properties:
        if (!file.isEmpty()) {
            if (QFileInfo::exists(file))
                openProperties({file}, result.name);
            else
                flash(tr("“%1” 已不存在").arg(result.name));
        }
        return;
    case RunAsAdmin:
        flash(tr("插件的结果不以管理员身份运行"));
        return;
    case Recycle:
    case ForgetRecent:
    case EditWebShortcuts:
        return;
    default:
        break;
    }
    const int index = action == Open ? 0 : action == Reveal ? 1 : action == Alternate ? 2 : action >= PluginAction ? action - PluginAction : -1;
    if (index < 0 || !p.valid)
        return;
    if (index == 0) {
        switch (p.openKind) {
        case PluginRow::OpenKind::Path: {
            // A program with arguments or a working folder is started as
            // such; anything else opens as the shell would open it (the
            // plugin off: nothing, the launcher stays open to say so).
            if (!pluginOpenAllowed(p.pluginId))
                return;
            if (p.openArgs.isEmpty() && p.openCwd.isEmpty())
                shell::open(p.openTarget, false, reportFailure(result.name));
            else if (!shell::startUnelevated(p.openTarget.toStdWString(), p.openArgs.toStdWString(), p.openCwd.toStdWString()).valid())
                emit openFailed(result.name);
            emit dismissRequested();
            return;
        }
        case PluginRow::OpenKind::Url: {
            // "winshun:settings": Win顺's own settings at the plugin's card
            // (a row saying what to set up), or another plugin's
            // (settingsCardOf); never handed to the shell.
            if (const QString card = settingsCardOf(p.openTarget, p.pluginId); !card.isEmpty()) {
                emit pluginSettingsRequested(card);
                emit dismissRequested();
                return;
            }
            // Another plugin's row (Translate's 截图翻译): done by that plugin, as its own Enter.
            if (performPluginLink(p.openTarget))
                return;
            if (!pluginOpenAllowed(p.pluginId))
                return;
            shell::openUrl(p.openTarget);
            emit dismissRequested();
            return;
        }
        case PluginRow::OpenKind::None:
            break;
        }
        if (!p.searchQuery.isEmpty()) {
            const QString scope = p.searchScope.toLower();
            setScope(scope == u"files" ? Files : scope == u"folders" ? Folders : scope == u"content" ? Content : All);
            setQuery(p.searchQuery);
            return;
        }
        if (!p.setQuery.isEmpty()) {
            setQuery(p.setQuery);
            return;
        }
    }
    if (index >= p.actions.size() && !(index == 0 && p.actions.isEmpty()))
        return; // no such action
    if (!m_plugins)
        return;
    const QString actionId = index < p.actions.size() ? p.actions[index].id : u"default"_s;
    m_plugins->action(++m_pluginRequest, p.pluginId, p.commandId, actionId, p.item, pluginWords(result));
}

void Launcher::onPluginActionDone(std::uint64_t requestId, const QString& pluginId, const QList<ws::plugin::Effect>& effects, bool ok, const QString& error)
{
    (void)requestId;
    if (!ok) {
        const QString why = error.isEmpty() ? tr("插件没有完成这个操作") : error;
        if (m_window && m_window->isVisible())
            flash(why);
        else
            emit unseenNotice(pluginName(pluginId), why); // a favorite chosen in the folder menu, or the window closed meanwhile
        return;
    }
    applyEffects(pluginId, effects);
}

bool Launcher::fileCommandPaths(int row, QStringList* paths, QList<bool>* folders) const
{
    const SearchResult* at = m_results.at(row);
    if (!at)
        return false;
    const SearchResults items = m_results.isSelected(row) && m_results.selectedCount() > 1 ? m_results.selection()
                                                                                         : SearchResults {*at};
    for (const SearchResult& r : items) {
        if (r.isApp() || r.clipId > 0 || r.missing || r.offline || r.path.isEmpty())
            return false;
        paths->append(QDir::toNativeSeparators(r.path));
        folders->append(r.isDir);
    }
    return !paths->isEmpty();
}

// A plugin's `files` command from a file's menu (menuItems): one action
// request with every path, its effects as an action's (onPluginActionDone).
// The plugin and command the menu named, for the files it was for, if they
// still take them (GitHub #113: by its place alone, the files could go to
// another plugin once the plugins changed under the menu).
void Launcher::runFileCommand(int row, int index)
{
    dropServerWait(); // a server still being waited for no longer matters
    if (index < 0 || static_cast<std::size_t>(index) >= m_menuFileCommands.size())
        return;
    const MenuFileCommand chosen = m_menuFileCommands[static_cast<std::size_t>(index)];
    QStringList paths;
    QList<bool> folders;
    if (!m_plugins || !fileCommandPaths(row, &paths, &folders))
        return;
    if (paths != chosen.paths || !plugin::Catalog::hasFileCommand(m_plugins->catalog().fileCommands(paths, folders), chosen.pluginId, chosen.commandId)) {
        flash(tr("插件或选中的文件刚刚变了，再打开一次菜单"));
        return;
    }
    m_plugins->action(++m_pluginRequest, chosen.pluginId, chosen.commandId, u"files"_s, QJsonObject {}, QString(), paths);
}

void Launcher::runPluginCommand(const QString& pluginId, const QString& commandId, const QString& actionId,
    const QString& text, const QStringList& files)
{
    if (!m_plugins)
        return;
    setScope(All);
    clearFilters();
    setQuery({});
    m_plugins->action(++m_pluginRequest, pluginId, commandId, actionId, QJsonObject {}, text, files);
}

// Win顺 carries out a plugin's declarative open (an item's default action, or
// an `open` effect), whatever it opens, as its manifest's `processes` is the
// plugin's word only. Not for a plugin that is off.
bool Launcher::pluginOpenAllowed(const QString& pluginId)
{
    // Off, or a newer version waiting for the user's OK on more permissions
    // (Catalog::setConfirmed): its rows still on show open nothing, as its
    // manifest's permissions are not the user's word yet.
    if (m_plugins && !m_plugins->catalog().enabled(pluginId)) {
        flash(m_plugins->catalog().awaitingConsent(pluginId).isEmpty()
                ? tr("“%1”已停用").arg(pluginName(pluginId))
                : tr("“%1”的新版本要更多权限，到设置里同意后才能用").arg(pluginName(pluginId)));
        return false;
    }
    return true;
}

// What a plugin asked for after an action, in its order: hide (the default),
// keep, setQuery, notify, copy, open, replace (its items as the list), reveal.
// `pluginId`: whose action it was (onPluginActionDone): its `open` only while it is on.
void Launcher::applyEffects(const QString& pluginId, const QList<ws::plugin::Effect>& effects)
{
    bool hide = false;
    for (const plugin::Effect& e : effects) {
        switch (e.kind) {
        case plugin::Effect::Kind::Hide:
            hide = true;
            break;
        case plugin::Effect::Kind::Keep:
            break;
        case plugin::Effect::Kind::SetQuery:
            setQuery(e.text);
            break;
        case plugin::Effect::Kind::Notify:
            if (m_window && m_window->isVisible())
                flash(e.text);
            else if (!e.text.isEmpty())
                emit unseenNotice(pluginName(pluginId), e.text); // a favorite chosen in the folder menu
            break;
        case plugin::Effect::Kind::Copy:
            copyText(e.text, e.secret);
            break;
        case plugin::Effect::Kind::Open:
            if (e.open.kind == plugin::Open::Kind::Url
                && !settingsCardOf(e.open.target, u"-"_s).isEmpty()) { // "-": any card, its own named below
                const QString own = !pluginId.isEmpty() ? pluginId : (m_keyword ? m_keyword->pluginId : QString());
                const QString card = settingsCardOf(e.open.target, own);
                if (!card.isEmpty())
                    emit pluginSettingsRequested(card); // its own card (see performPlugin)
            } else if (pluginOpenAllowed(pluginId)) {
                if (e.open.kind == plugin::Open::Kind::Url)
                    shell::openUrl(e.open.target);
                else if (e.open.args.isEmpty() && e.open.cwd.isEmpty())
                    shell::open(e.open.target, false);
                else
                    shell::startUnelevated(e.open.target.toStdWString(), e.open.args.toStdWString(), e.open.cwd.toStdWString());
            }
            break;
        case plugin::Effect::Kind::Replace:
            if (m_merge && m_keyword) {
                // As a rerun's rows (onPluginResults): the keyboard stays on its row.
                const SearchResult* current = m_results.at(m_currentRow);
                const QString currentPath = current ? current->path : QString();
                QStringList before;
                for (int i = 0; i < m_results.count(); ++i)
                    before.append(m_results.at(i)->path);
                m_merge->replace(m_keyword->pluginId, m_keyword->commandId, e.items);
                if (!m_panel)
                    followCurrentRow(before, currentPath);
            }
            break;
        case plugin::Effect::Kind::Reveal: {
            // Only selects (as show_in_folder): no program starts, no processes
            // permission. Gone by now: its folder, if that is still there (#194).
            if ((m_plugins && !m_plugins->catalog().enabled(pluginId)) || !plugin::plainLocalPath(e.open.target))
                break;
            const QFileInfo item(e.open.target);
            if (item.exists())
                shell::reveal(QDir::toNativeSeparators(item.absoluteFilePath()));
            else if (QFileInfo(item.absolutePath()).isDir())
                shell::open(QDir::toNativeSeparators(item.absolutePath()), false);
            break;
        }
        }
    }
    if (hide)
        emit dismissRequested();
}

QRectF Launcher::screenArea(QPointF globalPos) const
{
    QScreen* screen = QGuiApplication::screenAt(globalPos.toPoint());
    if (!screen && m_window)
        screen = m_window->screen();
    return screen ? QRectF(screen->availableGeometry()) : QRectF();
}

void Launcher::prepareMenuWindow(QWindow* menu) const
{
    if (!menu)
        return;
    // Showing it must not take the focus from the launcher: losing it
    // dismisses the launcher, and the search box keeps handling the keys.
    menu->setProperty("_q_showWithoutActivating", true);
    const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    win::styleFramelessWindow(menu);
    win::setDarkFrame(menu, dark);
}

} // namespace ws
