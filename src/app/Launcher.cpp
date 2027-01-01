// Launcher: what is typed, the settings it follows, being shown and hidden. The rest of it is in LauncherSearch.cpp,
// LauncherScope.cpp, LauncherHome.cpp, LauncherPanel.cpp, LauncherPreview.cpp, LauncherActions.cpp, LauncherRows.cpp,
// LauncherPlugins.cpp and LauncherHints.cpp.
#include "Launcher.h"
#include "LauncherParts.h"
#include "Crawler.h"
#include "FilePreview.h"
#include "UiLanguage.h"
#include "platform/ContentOpen.h"
#include "PreviewShortcut.h"
#include "Settings.h"
#include "Wsl.h"
#include "AppCatalog.h"
#include "Details.h"
#include "platform/SiteIcons.h"
#include "FileIndex.h"
#include "History.h"
#include "Host.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Merge.h"
#include "ZeroCode.h"
#include "PathText.h"
#include "Query.h"
#include "SearchEngine.h"
#include "ShareLister.h"
#include "ShareReach.h"
#include "Switches.h"
#include "RunLine.h"
#include "SystemCatalog.h"
#include "ToastPolicy.h"
#include "TrayPrograms.h"
#include "Unc.h"
#include "WebDav.h"
#include "platform/DragOut.h"
#include "platform/IniStore.h"
#include "platform/Shell.h"
#include "platform/ShortcutCapture.h"
#include "platform/WindowSearch.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QLocale>
#include <QPointer>
#include <QScopedValueRollback>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QStyleHints>

#include <windows.h>

#include <algorithm>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws::launcherparts {

SortOrder columnOrder(Launcher::Sort sort)
{
    switch (sort) {
    case Launcher::NewestFirst:
        return {SortKey::Modified, true};
    case Launcher::OldestFirst:
        return {SortKey::Modified, false};
    case Launcher::ByName:
        return {SortKey::Name, false};
    case Launcher::ByFolder:
        return {SortKey::Path, false};
    case Launcher::ByType:
        return {SortKey::Type, false};
    case Launcher::LargestFirst:
        return {SortKey::Size, true};
    case Launcher::SmallestFirst:
        return {SortKey::Size, false};
    case Launcher::BestMatch:
    case Launcher::MostOpened:
        break;
    }
    return {};
}

QString settingsCardOf(const QString& url, const QString& own)
{
    if (url.compare(u"winshun:settings", Qt::CaseInsensitive) == 0)
        return own;
    if (url.startsWith(ws::kPluginSettingsCommand, Qt::CaseInsensitive)) {
        const QString id = url.mid(ws::kPluginSettingsCommand.size());
        if (plugin::validPluginId(id))
            return id;
    }
    return {};
}

QVariantList countsInOrder(const QVariantList& counts, const FileTypes& counted, const FileTypes& kinds)
{
    if (counts.size() != counted.size() + 2)
        return {};
    QVariantList list {counts[0], counts[1]};
    list.reserve(kinds.size() + 2);
    for (const FileType& kind : kinds) {
        const qsizetype at = counted.indexOf(kind);
        list.append(at >= 0 ? counts[at + 2] : QVariant(qint64 {-1}));
    }
    return list;
}

QString walkedPath(const QString& kind)
{
    if (kind.startsWith(kDriveHint))
        return kind.mid(kDriveHint.size());
    if (kind.startsWith(kFolderHint))
        return kind.mid(kFolderHint.size());
    return {};
}

bool serverAnswers(const QString& path)
{
    if (!path.startsWith(u"\\\\"))
        return true;
    const std::wstring p = path.toStdWString();
    if (!unc::wslDistribution(p).empty())
        return wsl::cachedState(p) == wsl::State::Running;
    return share::reachablePath(p, true);
}

bool onServer(const QString& path)
{
    const std::wstring p = path.toStdWString();
    return unc::isUnc(p) && unc::wslDistribution(p).empty();
}

QString serverName(const QString& path)
{
    return QString::fromStdWString(webdav::displayHost(unc::host(path.toStdWString())));
}

QString serverKey(const QString& path)
{
    return serverName(path).toLower() + (share::smbPath(path.toStdWString()) ? u""_s : u" webdav"_s);
}

QString whyNot(const QStringList& paths, const QHash<QString, share::Reach>& found)
{
    using R = share::Reach;
    QString shareAway;
    QString noService;
    for (const QString& path : paths) {
        const auto it = found.constFind(path);
        if (it == found.cend())
            continue;
        switch (*it) {
        case R::There:
        case R::Missing:
            break;
        case R::ShareAway:
            if (shareAway.isEmpty())
                shareAway = Launcher::tr("%1 上的共享暂时不可用，稍后再试").arg(serverName(path));
            break;
        case R::NoService:
            if (!share::smbPath(path.toStdWString())) {
                if (noService.isEmpty())
                    noService = webdav::clientDisabled() ? Launcher::tr("WebClient 服务被禁用，打不开 WebDAV 文件夹")
                                                         : Launcher::tr("WebClient 服务没能启动，打不开 WebDAV 文件夹");
                break;
            }
            [[fallthrough]]; // no service of WebDAV's: the network's
        case R::Unreachable:
            return Launcher::tr("连不上 %1（离线或不在同一网络）").arg(serverName(path));
        }
    }
    return !shareAway.isEmpty() ? shareAway : noService;
}

QString folderOf(const QString& file)
{
    const QString path = QDir::toNativeSeparators(file);
    const qsizetype slash = path.lastIndexOf(u'\\');
    if (slash <= 0)
        return {};
    return slash == 2 && path[1] == u':' ? path.left(3) : path.left(slash);
}

QString uiLocale()
{
    return uiLanguage::code(QLocale());
}

bool isShotHistory(const QString& pluginId, const QString& commandId)
{
    return pluginId == kShotPlugin && commandId == kShotCommand;
}

bool isDeletablePath(const SearchResult& r)
{
    if (r.isApp() || r.isCommand() || r.clipId != 0 || r.name.isEmpty())
        return false;
    QString path = QDir::toNativeSeparators(r.path);
    while (path.size() > 3 && path.endsWith(u'\\'))
        path.chop(1);
    if (path.size() <= 3 || path.lastIndexOf(u'\\') <= 1)
        return false;
    const std::wstring wide = path.toStdWString();
    if (unc::isUnc(wide)) {
        const std::wstring_view root = unc::shareRoot(wide);
        if (root.empty() || wide.size() <= root.size() + 1)
            return false;
    }
    return true;
}

bool recyclable(const SearchResult& r)
{
    return isDeletablePath(r) && !r.missing && !r.offline;
}

bool renamable(const SearchResult& r)
{
    return recyclable(r);
}

bool aliasable(const SearchResult& r)
{
    if (r.missing || r.offline)
        return false;
    if (r.app == AppKind::Desktop || r.isPackagedApp())
        return true;
    return r.app == AppKind::None && renamable(r) && !r.isDir && isListedProgram(r.path)
        && !r.path.startsWith(u"\\\\"_s); // not a share's: maybe not there when the list is made
}

QString propertiesPath(const SearchResult& r)
{
    if (r.missing || r.offline || r.clipId > 0 || r.isCommand())
        return {};
    if (r.isPlugin())
        return plugin::fileOf(r);
    if (r.isProgram())
        return r.target;
    if (!r.isApp())
        return r.path;
    return {};
}

} // namespace ws::launcherparts

namespace ws {

using namespace launcherparts;

// QML sees Launcher::Scope; the engine takes ws::Scope. One cast between them.
static_assert(Launcher::All == static_cast<int>(ws::Scope::All) && Launcher::Files == static_cast<int>(ws::Scope::Files)
    && Launcher::Content == static_cast<int>(ws::Scope::Content)
    && Launcher::Folders == static_cast<int>(ws::Scope::Folders));

static_assert(Launcher::BestMatch == static_cast<int>(RankBy::Match)
    && Launcher::NewestFirst == static_cast<int>(RankBy::Newest)
    && Launcher::OldestFirst == static_cast<int>(RankBy::Oldest));

static_assert(Launcher::RecentlyOpened == static_cast<int>(ws::StartList::Opened)
    && Launcher::RecentlyModified == static_cast<int>(ws::StartList::Modified));

static_assert(std::size(kSortNames) == Launcher::MostOpened + 1); // a quick filter's sort is one by name

// The result model as plugin::Merge writes it: a plugin's whole list goes
// through showRows (keyword mode); pushed rows go in and out one by one.
class Launcher::ModelSink : public plugin::RowSink {
public:
    explicit ModelSink(Launcher& launcher)
        : m_launcher(launcher)
    {
    }
    int count() const override { return m_launcher.m_results.count(); }
    const SearchResult& row(int index) const override { return *m_launcher.m_results.at(index); }
    int currentRow() const override { return m_launcher.m_currentRow; }
    void assign(SearchResults rows) override { m_launcher.showPluginRows(std::move(rows)); }
    // Typed in a folder's window (GitHub #110), a row put among the rows
    // found elsewhere is listed as one of them: they stay together, under
    // their caption (ResultModel::elsewhereRow).
    void append(const SearchResults& rows) override
    {
        SearchResults placed = rows;
        for (SearchResult& r : placed)
            r.elsewhere = m_launcher.m_results.elsewhereRow() >= 0;
        m_launcher.m_results.append(placed);
    }
    void insert(int index, const SearchResult& row) override
    {
        const int elsewhere = m_launcher.m_results.elsewhereRow();
        SearchResult placed = row;
        placed.elsewhere = elsewhere >= 0 && index > elsewhere;
        m_launcher.m_results.insert(index, placed);
    }
    void update(int index, const SearchResult& row) override
    {
        SearchResult placed = row;
        if (const SearchResult* was = m_launcher.m_results.at(index))
            placed.elsewhere = was->elsewhere;
        m_launcher.m_results.update(index, placed);
    }
    void remove(int index) override
    {
        if (const SearchResult* r = m_launcher.m_results.at(index))
            m_launcher.m_results.remove(r->path);
    }

private:
    Launcher& m_launcher;
};

Launcher::Launcher(IndexService* index, AppCatalog* apps, SystemCatalog* places, SearchEngine* engine, History* history,
    QObject* parent)
    : QObject(parent)
    , m_index(index)
    , m_apps(apps)
    , m_places(places)
    , m_engine(engine)
    , m_history(history)
    , m_queryHistory(QFileInfo(history->filePath()).dir().filePath(u"query-history.json"_s))
    , m_sink(std::make_unique<ModelSink>(*this))
{
    m_columns.load(Settings::filePath());
    loadPanelSort(Settings::filePath());
    m_queryHistory.load();
    m_panelSidebarVisible = QSettings(Settings::filePath(), QSettings::IniFormat).value(u"Panel/SidebarVisible"_s, true).toBool();
    m_panelFiltersOnTop = QSettings(Settings::filePath(), QSettings::IniFormat).value(u"Panel/FiltersOnTop"_s, false).toBool();
    m_contentPane = std::make_unique<ContentPane>(index);
    connect(this, &Launcher::scopeChanged, this, &Launcher::favoriteGroupsChanged);
    const auto syncPane = [this] { syncContentPane(); };
    connect(this, &Launcher::currentRowChanged, this, syncPane);
    connect(this, &Launcher::statusChanged, this, syncPane);
    connect(this, &Launcher::scopeChanged, this, syncPane);
    connect(this, &Launcher::folderChipsChanged, this, syncPane);
    connect(&m_results, &ResultModel::selectionChanged, this, syncPane);
    connect(m_contentPane.get(), &ContentPane::openRequested, this, [this](const QString& key, const QString& path, int line) {
        // A plugin's row (GitHub #202): its file, only as its own Enter
        // would open it (and only while the plugin is on).
        if (plugin::isPluginPath(key)) {
            const int row = m_results.indexOf(key);
            const SearchResult* r = m_results.at(row);
            if (r && r->isPlugin() && plugin::asksDetails(*r->plugin)) {
                trigger(row, Open); // no file of its own: what its Enter does
                return;
            }
            if (!r || !r->isPlugin() || plugin::rowFile(*r->plugin).compare(path, Qt::CaseInsensitive) != 0
                || !pluginOpenAllowed(r->plugin->pluginId))
                return;
        }
        remember(path, m_query);
        contentopen::open(path, line, reportFailure(QFileInfo(path).fileName()));
    });
    m_results.setFolderIndex([index] { return index ? index->index() : nullptr; });
    // A plugin's details row on show when the pane comes to its matches,
    // text or preview: asked for now.
    const auto paneShown = [this] {
        const SearchResult* r = m_results.at(m_currentRow);
        if (r && r->isPlugin() && plugin::asksDetails(*r->plugin))
            syncContentPane();
    };
    connect(m_contentPane.get(), &ContentPane::preferencesChanged, this, paneShown);
    connect(m_contentPane.get(), &ContentPane::activeChanged, this, paneShown);
    // Into the panel's details and out again: the preview window gives way to
    // their 预览 tab, and comes back after (GitHub #224).
    connect(this, &Launcher::scopeChanged, this, &Launcher::handOverPreview);
    connect(m_contentPane.get(), &ContentPane::preferencesChanged, this, &Launcher::handOverPreview);
    m_detailsTimer.setSingleShot(true);
    m_detailsTimer.setInterval(120ms); // as a once plugin's queries: not for each row the keys pass
    connect(&m_detailsTimer, &QTimer::timeout, this, &Launcher::askDetails);
    connect(this, &Launcher::resultsReplaced, this, [this] {
        m_detailsFailed.clear();
        m_selectingAll = false; // another search: its rows were not asked for
    });
    // Ctrl+A with more to list (selectAllRows): each page taken as it comes,
    // from the event loop (the status is said in the middle of a search's work).
    connect(this, &Launcher::statusChanged, this, [this] {
        if (m_selectingAll)
            QMetaObject::invokeMethod(this, &Launcher::continueSelectAll, Qt::QueuedConnection);
    });
    m_pluginWait.setSingleShot(true);
    m_pluginWait.setInterval(150ms); // a plugin that answers within it shows nothing of the wait
    connect(&m_pluginWait, &QTimer::timeout, this, [this] {
        m_pluginSlow = true;
        refreshStatus();
    });
    m_pluginErrorTimer.setSingleShot(true);
    m_pluginErrorTimer.setInterval(3s);
    connect(&m_pluginErrorTimer, &QTimer::timeout, this, [this] {
        m_pluginError.clear();
        refreshStatus();
    });

    m_contentDebounce.setSingleShot(true);
    m_contentDebounce.setInterval(300ms); // content search reads files: wait for a pause in typing
    connect(&m_contentDebounce, &QTimer::timeout, this, [this] {
        // The pause waited for is no lateness: how long the rows take is
        // counted from here (showRows' line in the log; it came with every
        // search of 内容 otherwise).
        if (m_replacePending && m_replaceClock.isValid())
            m_replaceClock.restart();
        startContentSearch();
    });

    m_flashTimer.setSingleShot(true);
    m_flashTimer.setInterval(2s);
    connect(&m_flashTimer, &QTimer::timeout, this, [this] {
        m_flash.clear();
        emit statusChanged();
    });

    m_liveNote.setSingleShot(true); // the footer's word for a list that changed by itself (noteLiveUpdate)
    m_liveNote.setInterval(5s);
    connect(&m_liveNote, &QTimer::timeout, this, [this] { emit statusChanged(); });

    m_armedPowerTimer.setSingleShot(true);
    m_armedPowerTimer.setInterval(5s);
    connect(&m_armedPowerTimer, &QTimer::timeout, this, [this] { disarmPower(); });

    m_runningTick.setInterval(1500ms);
    connect(&m_runningTick, &QTimer::timeout, this, &Launcher::runningTicked);

    m_placeholderTimer.setSingleShot(true);
    m_placeholderTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_placeholderTimer, &QTimer::timeout, this, [this] { requestPlaceholder(false); });
    m_statusPoll.setInterval(500ms); // live item count while the index is being built
    connect(&m_statusPoll, &QTimer::timeout, this, [this] {
        if (m_index->state() != IndexService::State::Ready || m_index->isRefreshing())
            refreshStatus();
        watchFiles();
    });

    m_awakeTick.setSingleShot(true);
    connect(&m_awakeTick, &QTimer::timeout, this, [this] {
        m_results.switchChanged(u"keep-awake"_s); // its second line counts the minutes
        scheduleAwakeTick();
    });

    m_slowSearch.setSingleShot(true);
    m_slowSearch.setInterval(1s);
    connect(&m_slowSearch, &QTimer::timeout, this, [this] {
        m_searchSlow = true;
        refreshStatus();
    });

    connect(&m_results, &ResultModel::selectionChanged, this, &Launcher::refreshStatus);
    connect(&m_results, &ResultModel::dataChanged, this, &Launcher::followRows);
    connect(&m_results, &ResultModel::rowsInserted, this, &Launcher::followRows);
    connect(&m_results, &ResultModel::rowsRemoved, this, &Launcher::followRows);
    connect(this, &Launcher::scopeChanged, this, [this] {
        if (m_scope != Apps && m_results.count() == 0)
            setRowsAreApps(false); // no tile to keep in sight: not "没有找到应用" over the next scope's search
    });
    connect(&m_suggester, &WebSuggester::answered, this, &Launcher::onSuggestions);
    connect(m_engine, &SearchEngine::resultsReady, this, &Launcher::onResults);
    connect(m_engine, &SearchEngine::nameLeftOut, this, &Launcher::onNameLeftOut);
    connect(m_engine, &SearchEngine::typeCounts, this, &Launcher::onTypeCounts);
    connect(m_engine, &SearchEngine::contentResults, this, &Launcher::onContentResults);
    connect(m_engine, &SearchEngine::contentProgress, this, &Launcher::onContentProgress);
    connect(m_engine, &SearchEngine::contentLeftOut, this, &Launcher::onContentLeftOut);
    connect(m_engine, &SearchEngine::contentScope, this, &Launcher::onContentScope);
    connect(this, &Launcher::typingFolderChanged, this, &Launcher::refreshKeyHints);
    connect(this, &Launcher::folderChipsChanged, this, &Launcher::refreshKeyHints); // Tab: 换个文件夹, or none to go to
    connect(this, &Launcher::queryChanged, this, &Launcher::folderChipsChanged); // a folder typed, or no longer
    connect(this, &Launcher::scopeChanged, this, &Launcher::folderChipsChanged);
    connect(m_engine, &SearchEngine::leftOutDrives, this, &Launcher::onLeftOutDrives);
    connect(m_engine, &SearchEngine::driveResults, this, &Launcher::onDriveResults);
    connect(m_engine, &SearchEngine::driveProgress, this, &Launcher::onDriveProgress);
    m_indexSettled = m_index->state() == IndexService::State::Ready && !m_index->isRefreshing();
    m_searchAgain.setSingleShot(true);
    connect(&m_searchAgain, &QTimer::timeout, this, &Launcher::searchAgainNow);
    connect(m_index, &IndexService::stateChanged, this, [this] {
        // A finished index (built, or read again) can only improve the
        // current results: once, when it gets there, not at every word of it.
        const bool settled = m_index->state() == IndexService::State::Ready && !m_index->isRefreshing();
        if (settled && !std::exchange(m_indexSettled, settled) && m_window && m_window->isVisible() && m_scope != Content)
            searchFor("the index's state changed");
        m_indexSettled = settled;
        refreshStatus();
    });
    connect(m_index, &IndexService::contentScopeChanged, this, [this] {
        if (!m_contentEnabled || (m_scope != Content && m_scope != All) || m_query.isEmpty())
            return;
        if (m_window && m_window->isVisible())
            searchFor("the content scope changed");
        else
            m_shownStale = true;
    });
    connect(m_index, &IndexService::sharesChanged, this, [this] {
        // A share gone offline or back: its rows say so now, as its card
        // does, not at the next search (GitHub #116); only those that change.
        if (!m_window || !m_window->isVisible())
            return;
        bool current = false;
        for (int row = 0; row < m_results.count(); ++row) {
            const SearchResult* r = m_results.at(row);
            if (!r || r->isApp() || !r->path.startsWith(u"\\\\"))
                continue;
            if (const bool offline = m_index->shares().offline(r->path.toStdWString()); offline != r->offline) {
                SearchResult changed = *r;
                changed.offline = offline;
                m_results.update(row, changed);
                current = current || row == m_currentRow;
            }
        }
        if (current)
            followPreview(); // an offline row's file is not previewed
    });
    connect(m_apps, &AppCatalog::changed, this, [this] {
        // Apps installed or removed (or the first list arrived): 全部 shows them.
        if (m_window && m_window->isVisible() && (m_scope == All || m_scope == Apps)) {
            refreshTrayApps();
            searchFor("the apps changed");
        }
        refreshFrequentApps(); // one whose program was deleted goes from the row too (#207)
        refreshStatus();
    });
    connect(m_places, &SystemCatalog::changed, this, [this] {
        if (m_window && m_window->isVisible() && m_scope == All)
            searchFor("the settings places changed");
    });
    if (QStyleHints* hints = QGuiApplication::styleHints()) {
        connect(hints, &QStyleHints::colorSchemeChanged, this, [this] {
            refreshFrequentApps(false);
            if (m_keyword) {
                if (const std::optional<KeywordMode> updated = matchKeyword(m_query);
                    updated && updated->pluginId == m_keyword->pluginId
                    && updated->commandId == m_keyword->commandId
                    && updated->icon != m_keyword->icon) {
                    m_keyword->icon = updated->icon;
                    emit pluginChanged();
                }
            }
        });
    }
    refreshStatus();
}

Launcher::~Launcher()
{
    m_keyCapture.reset(); // its thread posts to the window, which may outlast this
    m_windowsUsesWorker.request_stop();
    if (m_windowsUsesWorker.joinable())
        m_windowsUsesWorker.join();
}

void Launcher::setPluginHost(plugin::Host* host)
{
    m_plugins = host;
    updatePlaceholderProvider();
    m_merge.reset();
    if (!host)
        return;
    m_merge = std::make_unique<plugin::Merge>(*m_sink, host->catalog());
    m_merge->setLocale(uiLocale());
    m_merge->setMoreText(tr("（%1 查看全部）"));
    m_merge->setHintText(tr("按空格进入；Enter 或 Tab 也行"));
    m_merge->setPrefixHintText(tr("按 Tab 补全；Enter 直接进入"));
    m_merge->setSuggestText(tr("Enter 执行 · 关键词 %1"));
    connect(&host->catalog(), &plugin::Catalog::changed, this, &Launcher::updatePlaceholderProvider);
    connect(host, &plugin::Host::placeholderSettingsChanged, this, [this](const QString& id) {
        if (id == m_placeholderProvider)
            requestPlaceholder(false);
    });
    connect(host, &plugin::Host::stateChanged, this, [this](const QString& id) {
        if (id == m_placeholderProvider)
            updatePlaceholderProvider();
    });
    connect(host, &plugin::Host::queryTaken, this, &Launcher::onPluginTaken);
    connect(host, &plugin::Host::results, this, &Launcher::onPluginResults);
    connect(host, &plugin::Host::queryFinished, this, &Launcher::onPluginFinished);
    connect(host, &plugin::Host::queryFailed, this, &Launcher::onPluginFailed);
    connect(host, &plugin::Host::progress, this, &Launcher::onPluginProgress);
    connect(host, &plugin::Host::notice, this, [this](const QString&, const QString& text) { flash(text); });
    // A card's button (获取密钥): an http(s) page, opened as a row's link is.
    connect(host, &plugin::Host::statusLink, this, [](const QString&, const QString& url) { shell::openUrl(url); });
    connect(host, &plugin::Host::actionDone, this, &Launcher::onPluginActionDone);
}

void Launcher::setPluginPlaceholder(QString text)
{
    if (m_pluginPlaceholder != text) {
        m_pluginPlaceholder = std::move(text);
        emit pluginPlaceholderChanged();
    }
}

void Launcher::updatePlaceholderProvider()
{
    QString provider;
    if (m_plugins) {
        for (const auto& entry : m_plugins->catalog().entries()) {
            if (entry.manifest && entry.manifest->searchPlaceholder && m_plugins->catalog().enabled(entry.id)) {
                provider = entry.id;
                break;
            }
        }
    }
    if (provider != m_placeholderProvider || (!provider.isEmpty()
            && m_plugins->state(provider).status != plugin::Host::State::Status::Running)) {
        ++m_placeholderRequest;
        m_placeholderTimer.stop();
        setPluginPlaceholder({});
        m_placeholderProvider = provider;
    }
    requestPlaceholder(false);
}

void Launcher::requestPlaceholder(bool opened)
{
    if (!m_plugins || m_placeholderProvider.isEmpty() || !m_statusPoll.isActive())
        return;
    m_placeholderTimer.stop();
    // A reply from before a hide, provider change or newer opening is stale.
    m_plugins->request(m_placeholderProvider, u"placeholder"_s, {{u"opened"_s, opened}, {u"locale"_s, uiLocale()}},
        [self = QPointer<Launcher>(this), serial = ++m_placeholderRequest](bool ok, const QJsonValue& reply) {
            if (!self || serial != self->m_placeholderRequest)
                return;
            const auto result = ok ? reply.toObject() : QJsonObject{};
            const QString text = result.value(u"text"_s).toString().simplified();
            self->setPluginPlaceholder(text.size() <= 512 ? text : QString{});
            const int delay = result.value(u"refreshMs"_s).toInt();
            if (delay > 0)
                self->m_placeholderTimer.start(std::clamp(delay, 1000, 60000));
        });
}

void Launcher::updateQueryPrefix()
{
    // Less the quick filters named in it: ":nobin :pic 报告" is both.
    const FileTypeQuery parsed = splitFileTypeQuery(typedQuick().filters.isEmpty() ? m_query : typedQuick().words, m_fileTypes, m_folderKeyword);
    const Scope oldScope = m_scope;
    const int oldType = m_fileType;
    const auto oldExtra = m_extraFileTypes;
    const bool oldFolders = m_foldersChosen;
    if (parsed.type) {
        if (!m_filePrefix) {
            QStringList keys;
            for (int type : selectedFileTypes())
                keys.append(fileTypeKey(m_fileTypes[type]));
            m_filePrefix = PrefixScope{m_scope, keys, m_foldersChosen};
        }
        m_prefixWords = parsed.words;
        m_scope = *parsed.type == kFoldersChip ? Folders : Files;
        m_fileType = std::max(-1, *parsed.type);
        m_extraFileTypes = parsed.types;
        m_extraFileTypes.removeAll(m_fileType);
        m_foldersChosen = m_scope == Folders;
    } else if (m_filePrefix) {
        m_scope = m_filePrefix->scope;
        QList<int> types;
        for (const QString& key : m_filePrefix->typeKeys) {
            const int type = fileTypeIndex(key);
            if (type >= 0)
                types.append(type);
        }
        m_fileType = types.isEmpty() ? -1 : types.takeFirst();
        m_extraFileTypes = types;
        m_foldersChosen = m_filePrefix->folders;
        m_filePrefix.reset();
        m_prefixWords.clear();
    }
    if (oldType != m_fileType || oldExtra != m_extraFileTypes)
        emit fileTypeChanged();
    if (oldType != m_fileType || oldExtra != m_extraFileTypes || oldFolders != m_foldersChosen)
        emit fileChoiceChanged();
    if (oldScope != m_scope || oldType != m_fileType || oldExtra != m_extraFileTypes)
        emit scopeChanged();
}

bool Launcher::clearQueryPrefix()
{
    if (!m_filePrefix)
        return false;
    m_query = m_prefixWords;
    m_filePrefix.reset();
    m_prefixWords.clear();
    emit queryChanged();
    // The prefix's kinds stay on the strip as the user's own now; what is
    // kept was the strip before the prefix (fileChoice) until here.
    emit fileChoiceChanged();
    return true;
}

void Launcher::setFolderKeyword(const QString& keyword)
{
    if (m_folderKeyword == keyword)
        return;
    m_folderKeyword = keyword;
    emit fileTypesChanged();
    updateQueryPrefix();
    if (m_window && m_window->isVisible())
        search();
    else
        m_shownStale = true;
}

void Launcher::setSearchWindows(bool on)
{
    if (on == m_searchWindows)
        return;
    m_searchWindows = on;
    if (m_window && m_window->isVisible()) {
        if (on)
            refreshTrayApps();
        else
            applyTrayMarks();
        search();
    } else {
        m_shownStale = true;
    }
}

void Launcher::setSearchKinds(bool apps, bool places)
{
    if (apps == m_searchApps && places == m_searchPlaces)
        return;
    m_searchApps = apps;
    m_searchPlaces = places;
    if (m_window && m_window->isVisible())
        search();
    else
        m_shownStale = true;
}

void Launcher::setMatchChineseVariants(bool on)
{
    if (m_matchChineseVariants == on)
        return;
    m_matchChineseVariants = on;
    if (m_window && m_window->isVisible())
        search();
    else
        m_shownStale = true;
}

void Launcher::setRegexMode(bool on)
{
    if (on == m_regexMode)
        return;
    m_regexMode = on;
    emit regexModeChanged();
    if (m_window && m_window->isVisible())
        search();
    else
        m_shownStale = true;
}

void Launcher::toggleRegexMode()
{
    setRegexMode(!m_regexMode);
    if (m_window && m_window->isVisible())
        flash(!m_regexMode ? tr("已关闭正则模式")
            : m_scope == Content ? tr("正则模式：每个词都按正则表达式匹配文件里的文字")
            : tr("正则模式：每个词都按正则表达式匹配名字"));
}

void Launcher::setFuzzyMode(const QString& mode)
{
    const QString clean = fuzzyModeName(fuzzyModeFromName(mode));
    if (clean == m_fuzzyMode)
        return;
    if (clean != u"on")
        m_fuzzyBeforeOn = clean;
    m_fuzzyMode = clean;
    emit fuzzyModeChanged();
    if (m_window && m_window->isVisible())
        search();
}

void Launcher::toggleFuzzyMode()
{
    const bool turningOff = m_fuzzyMode == u"on";
    setFuzzyMode(turningOff ? m_fuzzyBeforeOn : u"on"_s);
    if (m_window && m_window->isVisible()) {
        flash(m_fuzzyMode == u"on" ? tr("已始终开启模糊匹配（常规结果仍排在前面）")
            : m_fuzzyMode == u"off" ? tr("已关闭模糊匹配（仍可用 fz: 按需触发）")
            : tr("已切回无结果时自动模糊兜底"));
    }
}

void Launcher::setQuery(const QString& query)
{
    if (query == m_query)
        return;
    disarmPower();
    m_query = query;
    m_queryRecorded = false;
    if (!m_recallingQuery) m_queryHistory.resetNavigation();
    // The folder typed in, edited: a path typed from now on (GitHub #110).
    if (!m_typingPrefix.isEmpty() && !m_query.startsWith(m_typingPrefix, Qt::CaseInsensitive))
        setTypingFolder({});
    // GitHub #361: the list for these words starts on its first row, chosen
    // by nobody; back out of a folder (returnTo), on that folder's row. The
    // steps into folders the box has left are forgotten.
    m_chosenPath = m_returnRow;
    m_results.setStartPath(m_returnRow);
    m_tabHeld = false; // typed on: a Tab waiting for the rows before is not for these
    const QString inFolder = pathtext::splitTyped(m_query).folder;
    while (!m_folderSteps.isEmpty() && (inFolder.isEmpty() || !navigation::within(m_folderSteps.last().folder, inFolder)))
        m_folderSteps.removeLast();
    updateQueryPrefix();
    followKeywordScope();
    emit queryChanged();
    followFilterSort(); // a quick filter typed by its keyword, or taken away
    m_results.setSelection({});
    m_held.reset(); // typed on: a key held for the rows before is not for these
    search();
}

void Launcher::setMergeFileScope(bool merged)
{
    if (m_mergeFileScope == merged) return;
    m_mergeFileScope = merged;
    if (merged && m_scope == Files && m_fileType < 0) setScope(All);
    emit scopeChanged();
}

void Launcher::setHistoryKeys(const QString& keys)
{
    if (m_historyKeys == keys) return;
    m_historyKeys = keys;
    emit historyChanged();
}

void Launcher::setHistoryHover(bool on)
{
    if (m_historyHover == on)
        return;
    m_historyHover = on;
    emit historyChanged();
}

void Launcher::setLogoRightClick(const QString& action)
{
    if (m_logoRightClick == action) return;
    m_logoRightClick = action;
    emit logoRightClickChanged();
}

void Launcher::setSearchLogo(bool on)
{
    if (m_searchLogo == on) return;
    m_searchLogo = on;
    emit searchLogoChanged();
}

void Launcher::rememberQuery()
{
    // A plugin's keyword too ("= 3*7", GitHub #395), unless its command keeps
    // what is typed to it out (hashes, Base64: passwords and tokens go there).
    if (m_recordHistory && !m_queryRecorded && (!m_keyword || m_keyword->history) && !m_systemCommand && !m_folderSearch) {
        m_queryRecorded = true;
        if (m_queryHistory.record(m_query)) {
            emit queryHistoryChanged();
            emit historyChanged();
        }
    }
}

bool Launcher::navigateQueryHistory(int direction)
{
    if (!m_recordHistory) return false;
    const auto query = m_queryHistory.step(m_query, direction);
    if (!query) return false;
    const QScopedValueRollback recalling(m_recallingQuery, true);
    setQuery(*query);
    emit caretRequested(static_cast<int>(m_query.size()), false);
    return true;
}

void Launcher::recallQuery(int index)
{
    if (!m_recordHistory || index < 0 || index >= m_queryHistory.items().size()) return;
    setQuery(m_queryHistory.items()[index]);
    emit caretRequested(static_cast<int>(m_query.size()), false);
}

void Launcher::removeQuery(int index)
{
    if (index >= 0 && index < m_queryHistory.items().size() && m_queryHistory.items()[index] == m_query.trimmed())
        m_queryRecorded = true;
    if (m_queryHistory.remove(index)) {
        emit queryHistoryChanged();
        emit historyChanged();
    }
}

void Launcher::clearQueryHistory()
{
    if (!m_queryHistory.clear())
        return;
    m_queryRecorded = true; // what is in the box now is not put back as it is left
    emit queryHistoryChanged();
    emit historyChanged();
}

QString Launcher::placeholder() const
{
    return tr("搜点什么...");
}

void Launcher::setContentIndex(bool on)
{
    if (std::exchange(m_contentIndex, on) != on)
        emit contentIndexChanged();
}

void Launcher::setContentOptions(
    bool enabled, QStringList extensions, const ContentSizeLimits& sizeLimits, bool inLowPriority, bool documents)
{
    const bool wasEnabled = std::exchange(m_contentEnabled, enabled);
    if (!enabled) {
        m_contentFolder.clear();
        m_contentPick = {};
    }
    m_contentInLowPriority = inLowPriority;
    m_contentDocuments = documents;
    for (QString& ext : extensions) {
        ext = ext.trimmed();
        while (ext.startsWith(u'.') || ext.startsWith(u'*'))
            ext.remove(0, 1);
    }
    extensions.removeAll(QString());
    // An explicitly empty list means documents alone (if enabled), just
    // as it does for the content indexer. Defaults belong to Settings.
    m_contentExtensions = extensions;
    m_contentPane->setTextExtensions(extensions); // its 预览 shows them as text, as the content search reads them
    m_contentSizeLimits = sizeLimits;
    if (!enabled && m_scope == Content) {
        setScope(All);
        return;
    }
    emit scopeChanged(); // placeholder text mentions the extensions
    if (enabled != wasEnabled && m_scope == All) {
        if (m_window && m_window->isVisible())
            search(); // 全部: content matches below the names come or go
        else
            m_shownStale = true;
    }
}

void Launcher::setWebShortcuts(const WebShortcuts& shortcuts)
{
    if (shortcuts == m_web)
        return;
    m_web = shortcuts;
    // A suggestion address edited or added counts from the next key typed:
    // nothing kept from before is shown again, and the rows on screen (whose
    // site may have changed its name or address) wait for the new answer.
    m_suggester.clearCache();
    dropSuggestions();
    if (m_scope == All && !searchText().isEmpty()) {
        if (m_window && m_window->isVisible())
            search();
        else
            m_shownStale = true;
    }
}

void Launcher::openWebAddress(const QString& url) const
{
    if (m_webBrowser.isEmpty())
        shell::openUrl(url);
    else
        shell::openUrlWith(m_webBrowser, url);
}

void Launcher::openWebPage(const QString& url, bool suggestion) const
{
    // WINSHUN_WEB_DRYRUN (tests): said in the log (WINSHUN_LOG_INFO), not opened.
    static const bool dryRun = qEnvironmentVariableIsSet("WINSHUN_WEB_DRYRUN");
    qInfo().noquote() << (dryRun ? u"Web: would open %1%2%3"_s : u"Web: open %1%2%3"_s)
                             .arg(url, suggestion ? u" (a suggestion)"_s : QString(),
                                 m_webBrowser.isEmpty() ? QString() : u" in "_s + m_webBrowser);
    if (!dryRun)
        openWebAddress(url);
}

void Launcher::setWebFallback(bool on)
{
    if (on == m_webFallback)
        return;
    m_webFallback = on;
    if (m_scope == All && !searchText().isEmpty()) {
        if (m_window && m_window->isVisible())
            search();
        else
            m_shownStale = true;
    }
}

void Launcher::setWebSuggestions(bool on)
{
    if (on == m_webSuggestions)
        return;
    m_webSuggestions = on;
    if (!on) {
        m_suggester.cancel();
        dropSuggestions();
    } else if (m_window && m_window->isVisible() && m_scope == All && !searchText().isEmpty()) {
        search();
    }
}

void Launcher::setSwitches(Switches* switches, const QString& stateFile)
{
    if (m_switches)
        disconnect(m_switches, nullptr, this, nullptr);
    m_switches = switches;
    m_switchWaiting.clear();
    m_stateFile = stateFile;
    if (!stateFile.isEmpty()) {
        const QString view = ini::Store::of(stateFile).value(u"Search/AppsView"_s).toString();
        m_appsView = view == u"favorites" ? FavoriteApps
            : view == u"all"          ? AllApps
            : view == u"running"      ? RunningApps
                                      : FrequentApps;
        emit appsViewChanged();
        m_favoriteGroup = ini::Store::of(stateFile).value(u"Search/FavoriteGroup"_s).toString();
        normalizeFavoriteGroup();
        emit favoriteGroupChanged();
        m_appFavoriteGroup = ini::Store::of(stateFile).value(u"Search/AppFavoriteGroup"_s).toString();
        normalizeAppFavoriteGroup();
        emit appFavoriteGroupChanged();
    }
    m_contentPane->loadPreferences(stateFile);
    m_switchPageTold = !stateFile.isEmpty() && ini::Store::of(stateFile).value(u"Hints/SwitchPage"_s).toBool();
    m_pinHintsTold = stateFile.isEmpty() ? kPinHints : ini::Store::of(stateFile).value(u"Hints/PinAfterOpen"_s).toInt();
    m_expandHintsTold = stateFile.isEmpty() ? kExpandHints : ini::Store::of(stateFile).value(u"Hints/ExpandAfterAgain"_s).toInt();
    m_previewWanted = !stateFile.isEmpty() && ini::Store::of(stateFile).value(u"Launcher/PreviewOpen"_s).toBool();
    m_results.setSwitches(switches);
    refreshKeyHints();
    scheduleAwakeTick();
    if (m_window && m_window->isVisible())
        search(); // remove a keep-awake status row when its provider is off
    if (!switches)
        return;
    // What Enter does on the row the keyboard is on follows its switch, whoever changed it.
    connect(switches, &Switches::changed, this, [this](const QString& id) {
        const SearchResult* r = m_results.at(m_currentRow);
        if (r && r->switchId == id)
            refreshKeyHints();
        if (id == u"keep-awake" && m_window && m_window->isVisible()) {
            scheduleAwakeTick(); // turned on or off, or given another end time
            if (m_scope == All && m_query.trimmed().isEmpty()) {
                bool pinned = false;
                for (int row = 0; row < m_results.count(); ++row) {
                    const SearchResult* item = m_results.at(row);
                    if (item->statusRow && item->switchId == id) {
                        pinned = true;
                        break;
                    }
                }
                const SwitchState awake = m_switches->state(id);
                const bool wanted = awake.ready() && awake.on == SwitchState::Value::On;
                if (m_pending || pinned != wanted)
                    searchFor("keep-awake changed"); // async startup, expiry or a provider crash changed the status row
            }
        }
    });
    // A toggle that had to wait for the state is done, or given up.
    connect(switches, &Switches::waitEnded, this, [this](const QString& id, Switches::Outcome outcome) {
        const auto waiting = m_switchWaiting.find(id);
        if (waiting == m_switchWaiting.end())
            return;
        const SearchResult row = waiting.value();
        m_switchWaiting.erase(waiting);
        if (m_window && m_window->isVisible()) // closed meanwhile: it is not opened or said after the fact
            switchOutcome(row, {}, static_cast<int>(outcome));
    });
}

void Launcher::setResultOptions(KindOrder kindOrder, bool showModified, bool showFileSize, bool thumbnails, const QString& numberKeys)
{
    m_results.setThumbnails(thumbnails);
    const QString keys = numberKeys == u"off" ? QString() : numberKeys;
    if (kindOrder == m_kindOrder && showModified == m_showModified && showFileSize == m_showFileSize && keys == m_numberKeys)
        return;
    const bool reorder = kindOrder != m_kindOrder;
    m_kindOrder = kindOrder;
    m_showModified = showModified;
    m_showFileSize = showFileSize;
    m_numberKeys = keys;
    emit resultOptionsChanged();
    if (reorder && m_window && m_window->isVisible() && m_scope != Content)
        search();
}

void Launcher::setDoubleClickToOpen(bool on)
{
    if (on == m_doubleClickToOpen)
        return;
    m_doubleClickToOpen = on;
    emit resultOptionsChanged();
}

void Launcher::setDefaultSystemMenu(bool on)
{
    if (on == m_defaultSystemMenu)
        return;
    m_defaultSystemMenu = on;
    emit resultOptionsChanged();
}

void Launcher::setClickPreviews(bool on)
{
    if (on == m_clickPreviews)
        return;
    m_clickPreviews = on;
    emit resultOptionsChanged();
}

void Launcher::setTabEntersFavoriteFolder(bool on)
{
    if (on == m_tabEntersFavoriteFolder)
        return;
    m_tabEntersFavoriteFolder = on;
    refreshKeyHints();
}

void Launcher::setPreferredTypes(const QStringList& types)
{
    if (types == m_preferredTypes)
        return;
    m_preferredTypes = types;
    // Their order shows only ranked by match, among names (not 内容's rows).
    if (m_window && m_window->isVisible() && m_scope != Content && rankBy() == RankBy::Match)
        search();
}

void Launcher::setPreferredFolders(const QStringList& folders)
{
    if (folders == m_preferredFolders)
        return;
    m_preferredFolders = folders;
    if (m_window && m_window->isVisible() && m_scope != Content && rankBy() == RankBy::Match)
        search();
}

void Launcher::setExcludedFiles(const QStringList& types, const QStringList& names)
{
    if (types == m_excludedTypes && names == m_excludedFileNames)
        return;
    m_excludedTypes = types;
    m_excludedFileNames = names;
    // Files come or go in whatever is listed now: asked again, in place.
    if (m_window && m_window->isVisible())
        search();
    else
        m_shownStale = true;
}

void Launcher::setLetterJump(bool on, const QString& key, const QString& keys)
{
    if (m_letterJump == on && m_letterJumpKey == key && m_letterJumpKeys == keys)
        return;
    m_letterJump = on;
    m_letterJumpKey = key;
    m_letterJumpKeys = keys;
    emit resultOptionsChanged();
}

void Launcher::setLetterJumpOnOpen(bool on)
{
    if (m_letterJumpOnOpen == on)
        return;
    m_letterJumpOnOpen = on;
    emit resultOptionsChanged();
}

void Launcher::setLetterJumpOnOpenDelayMs(int delayMs)
{
    if (m_letterJumpOnOpenDelayMs == delayMs)
        return;
    m_letterJumpOnOpenDelayMs = delayMs;
    emit resultOptionsChanged();
}

void Launcher::setNumberHints(const QString& hints)
{
    if (m_numberHints == hints)
        return;
    m_numberHints = hints;
    emit resultOptionsChanged();
}

void Launcher::setRowActions(const QStringList& order)
{
    if (m_rowActions == order)
        return;
    m_rowActions = order;
    emit resultOptionsChanged();
}

void Launcher::setKeyboardHints(bool help, bool footer)
{
    if (m_shortcutHelp == help && m_footerHints == footer)
        return;
    m_shortcutHelp = help;
    m_footerHints = footer;
    emit resultOptionsChanged();
}

void Launcher::setUpdateVersion(const QString& version)
{
    if (m_updateVersion == version)
        return;
    m_updateVersion = version;
    emit updateVersionChanged();
}

void Launcher::setMaxRows(int rows)
{
    rows = std::clamp(rows, 4, 20);
    if (m_maxRows == rows)
        return;
    m_maxRows = rows;
    emit resultOptionsChanged();
    emit statusChanged();
}

void Launcher::setScopeButton(bool on)
{
    if (m_scopeButton == on)
        return;
    m_scopeButton = on;
    emit resultOptionsChanged();
}

void Launcher::setPureSearch(bool on)
{
    if (m_pureSearch == on)
        return;
    m_pureSearch = on;
    emit resultOptionsChanged();
    if (m_query.trimmed().isEmpty()) {
        if (m_window && m_window->isVisible())
            search();
        else
            m_shownStale = true;
    }
}

void Launcher::setPanelListsAll(bool on)
{
    if (m_panelListsAll == on)
        return;
    m_panelListsAll = on;
    if (m_panel && m_query.trimmed().isEmpty()) {
        if (m_window && m_window->isVisible())
            search();
        else
            m_shownStale = true;
    }
}

void Launcher::setOpenHotkey(const QString& shortcut)
{
    const QString value = previewkeys::normalizedOpen(shortcut);
    if (m_openHotkey == value)
        return;
    m_openHotkey = value;
    m_openSequence = QKeySequence::fromString(value, QKeySequence::PortableText);
    emit resultOptionsChanged();
}

bool Launcher::isOpenKey(int key, int modifiers) const
{
    return previewkeys::matches(m_openSequence, key, modifiers);
}

void Launcher::setFileActions(const QString& terminalKey, const QList<rowactions::Program>& programs, const QString& revealKey)
{
    if (m_terminalHotkey == terminalKey && m_resultPrograms == programs && m_revealHotkey == revealKey)
        return;
    m_revealHotkey = revealKey;
    refreshKeyHints();
    m_terminalHotkey = terminalKey;
    m_resultPrograms = programs;
    m_fileActionKeys.clear();
    const auto bind = [&](const QString& key, int action) {
        const auto sequence = QKeySequence::fromString(key, QKeySequence::PortableText);
        if (!sequence.isEmpty())
            m_fileActionKeys.insert(sequence[0].toCombined(), action);
    };
    bind(revealKey, RevealLocation);
    bind(terminalKey, OpenTerminal);
    for (int i = 0; i < programs.size(); ++i)
        bind(programs[i].hotkey, kProgramAction + i);
    emit resultOptionsChanged();
}

int Launcher::fileActionKey(int key, int modifiers) const
{
    return m_fileActionKeys.value(key | (modifiers & ~int(Qt::KeypadModifier)), -1);
}

void Launcher::setNumberKeysLeft(unsigned digits)
{
    if (digits == m_numberKeysLeft)
        return;
    m_numberKeysLeft = digits;
    emit resultOptionsChanged();
}

void Launcher::setSort(Sort sort)
{
    // Chosen: in force from now on, a quick filter's own set aside (GitHub #392).
    const Sort before = this->sort();
    const bool chosen = sort != m_sort;
    m_filterSort.reset();
    m_sort = sort;
    if (chosen || sort != before)
        emit sortChanged();
    if (sort == before)
        return;
    // User chose a new sort: start at the top of that order, not a stale row (GitHub #841).
    m_chosenPath.clear();
    m_results.setStartPath({});
    // Not the start list, in its own order: a quick filter named alone (":nobin")
    // and a kind of file chosen list theirs in this one.
    if (!m_window || !m_window->isVisible() || showsStartList() || (m_scope == Content && searchText().isEmpty()) || m_keyword)
        return; // hidden: handleShown() searches
    // 内容, every match on screen: put in the other order, not searched again
    // (that would read the files once more).
    if (m_scope == Content && m_shownScope == Content && m_haveResults && !m_replacePending && m_scanComplete
        && !m_contentRunning && m_contentScanned >= m_contentTotal && m_shownText == searchText()) {
        SearchResults rows;
        rows.reserve(m_results.count());
        for (int row = 0; row < m_results.count(); ++row)
            rows.append(*m_results.at(row));
        const RankBy by = rankBy();
        std::ranges::stable_sort(rows, [by](const SearchResult& a, const SearchResult& b) { return rankedBefore(a, b, by); });
        std::ranges::stable_partition(rows, [](const SearchResult& r) { return !r.isPlugin(); }); // the providers' last
        m_replacePending = true; // new rows: the first is selected
        showRows(std::move(rows), {});
        refreshStatus();
        return;
    }
    search();
}

void Launcher::setStartList(StartList list)
{
    if (list == m_startList)
        return;
    m_startList = list;
    emit startListChanged();
    if (m_window && m_window->isVisible() && showsStartList())
        search();
}

void Launcher::setNewestFolders(const QStringList& folders)
{
    if (folders == m_newestFolders)
        return;
    m_newestFolders = folders;
    emit newestFoldersChanged();
    if (m_window && m_window->isVisible() && showsStartList() && m_startList == RecentlyModified)
        search();
}

void Launcher::setFavoriteTileLines(int lines)
{
    lines = std::clamp(lines, 1, 10);
    if (m_favoriteTileLines == lines)
        return;
    m_favoriteTileLines = lines;
    emit resultOptionsChanged();
}

void Launcher::setFavoriteTiles(bool on, bool iconsOnly)
{
    const bool compact = on && iconsOnly;
    const bool tilesChanged = m_favoriteTilesOn != on;
    if (!tilesChanged && m_favoriteIconsOnly == compact)
        return;
    m_favoriteTilesOn = on;
    m_favoriteIconsOnly = compact;
    emit resultOptionsChanged();
    if (tilesChanged && searchText().isEmpty()) {
        if (m_window && m_window->isVisible())
            search();
        else
            m_shownStale = true;
    }
}

bool Launcher::moveFavoriteTile(int from, int to)
{
    const SearchResult* a = m_tiles.at(from);
    const SearchResult* b = m_tiles.at(to);
    if (!m_favorites || !a || !b)
        return false;
    const qsizetype at = m_favorites->indexOf(a->path);
    const qsizetype there = m_favorites->indexOf(b->path);
    if (at >= 0 && there >= 0 && at != there)
        return m_favorites->move(at, there); // saved; the tiles come again in the new order (setFavorites)
    return false;
}

bool Launcher::moveAppFavorite(int from, int to)
{
    if (m_scope != Apps || m_appsView != FavoriteApps || !searchText().trimmed().isEmpty())
        return false;
    const SearchResult* a = m_appTiles.at(from);
    const SearchResult* b = m_appTiles.at(to);
    if (!m_favorites || !a || !b)
        return false;
    const qsizetype at = m_favorites->indexOf(a->path);
    const qsizetype there = m_favorites->indexOf(b->path);
    if (at >= 0 && there >= 0 && at != there && m_favorites->move(at, there)) {
        if (m_window && m_window->isVisible())
            showApps();
        return true;
    }
    return false;
}

void Launcher::setStartOptions(int recentItems, bool favorites)
{
    if (m_recentItems == recentItems && m_favoritesOnStart == favorites)
        return;
    m_recentItems = recentItems;
    m_favoritesOnStart = favorites;
    emit resultOptionsChanged();
    if (searchText().isEmpty()) {
        if (m_window && m_window->isVisible())
            search();
        else
            m_shownStale = true;
    }
}

void Launcher::setInTaskbarBox(bool on)
{
    if (on == m_inTaskbarBox)
        return;
    m_inTaskbarBox = on;
    if (!m_window || !m_window->isVisible())
        m_shownStale = true;
    emit inTaskbarBoxChanged();
}

void Launcher::setKeysRouted(bool routed)
{
    if (routed == m_keysRouted)
        return;
    m_keysRouted = routed;
    emit keysRoutedChanged();
}

void Launcher::reportField(
    const QString& text, int cursor, int selectionStart, int selectionEnd, const QString& composition)
{
    emit fieldReported(text, cursor, selectionStart, selectionEnd, composition);
}

void Launcher::pressNumber(int number)
{
    if (number < 1 || number > 9 || m_numberKeys.isEmpty() || holdUntilShown(Open, number))
        return;
    emit numberPressed(number);
}

bool Launcher::holdUntilShown(int action, int number)
{
    if (!m_replacePending || !searching())
        return false; // the rows on screen are the query's
    m_held = {action, number};
    return true;
}

void Launcher::startOver()
{
    m_keywordFrom.reset();
    m_filePrefix.reset();
    m_prefixWords.clear();
    setTypingFolder({});
    if (!m_contentFolder.isEmpty() || !m_contentPick.folder.isEmpty()) {
        m_contentFolder.clear();
        m_contentPick = {};
        emit folderChipsChanged();
    }
    if (filtersActive()) { // the panel's, as at first too (its order stays)
        m_dateChoice = 0;
        m_dateFrom.clear();
        m_dateTo.clear();
        m_sizeChoice = 0;
        m_sizeMin.clear();
        m_sizeMax.clear();
        m_folderFilter.clear();
        m_quickFiltersOn.clear();
        clearNameFilter();
        emit filtersChanged();
    }
    if (m_scope != All) {
        m_scope = All;
        emit scopeChanged();
    }
    if (!m_query.isEmpty()) {
        m_query.clear();
        updateQueryPrefix();
        emit queryChanged();
    }
    m_folderSteps.clear(); // no folder to step back out of (GitHub #361)
    m_results.setSelection({});
    m_held.reset();
    refreshKeyHints();
}

void Launcher::handleShown(bool deferBackgroundWork)
{
    m_queryHistory.resetNavigation();
    m_index->contentIndexer()->setSearchBoxOpen(true); // the files it searches are read before the indexer's
    m_statusPoll.start();
    if (m_liveRefresh)
        m_filesSeen = fileStamp(); // what changed while it was shut is in the search below
    scheduleAwakeTick();
    m_previewResume = m_previewWanted;
    // Up again, it starts on its first row, as ever: the row a step out of a
    // folder came back to, or one chosen before, is no longer meant (GitHub #361).
    m_chosenPath.clear();
    m_results.setStartPath({});
    // Unless it is to come back where it was left (Settings::reopenWhereLeft):
    // the same words still there (not cleared on opening), on the row left
    // on, the pages scrolled through listed again.
    if (m_reopenWhereLeft && !m_leftPath.isEmpty() && m_query == m_leftQuery) {
        m_chosenPath = m_leftPath;
        m_results.setStartPath(m_leftPath);
        m_pages = m_leftPages;
    }
    m_tabHeld = false;
    m_deferredCatalogRefresh = deferBackgroundWork;
    if (!deferBackgroundWork) {
        m_apps->refresh(); // reads the list again only if apps were installed or removed
        m_places->refresh(); // ... if Windows was updated or its language changed
        if (m_switches)
            m_switches->refresh(); // the switches' rows show what they are now
    }
    // Reopening to the exact list already on screen: reveal immediately and
    // refresh quietly in place once visible (finishShownRefresh), instead of
    // holding the window cloaked behind a cold FileIndex scan or disk stat.
    const bool recentNeedsFresh = searchText().isEmpty() && m_startList == RecentlyOpened && m_historyDirty;
    const bool deferSearch = deferBackgroundWork && !m_typingAwaited && !m_shownStale && !recentNeedsFresh
        && m_scope != Apps && matchesShownRows();
    m_deferredSearchRefresh = deferSearch;
    if (!deferSearch)
        search(); // new query, changed settings, or updated recent history
    if (!deferBackgroundWork)
        refreshTrayApps();
    emit historyChanged(); // things were opened since
    refreshFrequentApps(!deferBackgroundWork);
    if (!deferSearch)
        tellPinHint(); // else after that search, which clears what the footer says (finishShownRefresh)
    requestPlaceholder(true);
    emit shown();
}

void Launcher::handleBroughtForward()
{
    if (searchText().isEmpty()) {
        handleShown();
        return;
    }
    refreshTrayApps();
    m_queryHistory.resetNavigation();
    emit broughtForward();
}

void Launcher::finishShownRefresh()
{
    if (!m_window || !m_window->isVisible()) {
        m_deferredCatalogRefresh = false;
        m_deferredSearchRefresh = false;
        return;
    }
    refreshTrayApps();
    if (std::exchange(m_deferredCatalogRefresh, false)) {
        m_apps->refresh();
        m_places->refresh();
        if (m_switches)
            m_switches->refresh();
        refreshFrequentApps(true);
    }
    if (std::exchange(m_deferredSearchRefresh, false)) {
        m_searchWhy = "deferred open refresh";
        search();
        tellPinHint();
    }
}

void Launcher::retranslate()
{
    requestPlaceholder(false);
    m_columns.retranslate();
    m_results.retranslate();
    m_appTiles.retranslate();
    if (m_merge) {
        m_merge->setLocale(uiLocale());
        m_merge->setMoreText(tr("（%1 查看全部）"));
        m_merge->setHintText(tr("按空格进入；Enter 或 Tab 也行"));
        m_merge->setPrefixHintText(tr("按 Tab 补全；Enter 直接进入"));
        m_merge->setSuggestText(tr("Enter 执行 · 关键词 %1"));
    }
    emit scopeChanged(); // placeholder, contentFilesLabel
    refreshStatus();
}

void Launcher::handleHidden()
{
    setTypingAwaited(false);
    rememberQuery();
    closePreview(); // the wish to have it stays (m_previewWanted) ...
    if (!m_previewRestore)
        setPreviewWanted(false); // ... unless the user has it close with the launcher (GitHub #258)
    dropServerWait();
    m_previewResume = false;
    m_previewHandedOver = false; // back with the launcher as left (m_previewWanted), wherever it opens
    m_index->contentIndexer()->setSearchBoxOpen(false);
    m_systemCommand = false;
    // Where it was left, should it open there again (handleShown).
    m_leftQuery = m_query;
    m_leftPath = m_results.pathAt(m_currentRow);
    m_leftPages = m_pages;
    m_results.setSelection({});
    m_held.reset();
    m_statusPoll.stop();
    m_placeholderTimer.stop();
    ++m_placeholderRequest;
    m_awakeTick.stop();
    m_contentDebounce.stop();
    m_slowSearch.stop();
    m_searchSlow = false;
    m_replaceClock.invalidate(); // nobody waits for those rows now
    m_searchAgain.stop(); // showing the window searches again
    m_filesAsked = false;
    m_otherAsked = false;
    m_followFiles = false;
    setChangesWaiting(false); // showing the window searches again
    m_liveNote.stop(); // so does it end a 暂停: held for this opening only
    m_livePaused = false;
    m_pausedChanges = false;
    m_suggester.cancel(); // nobody is looking; shown again, the same words come from the cache
    if (m_contentRunning || m_pending || m_walkRunning) {
        m_engine->cancel();
        m_requestId = 0;
        m_pending = false;
        m_contentRunning = false;
        m_walkRunning = false;
    }
    m_hintRunning.clear(); // whatever was asked is over; the hint is not offered again (m_hintsTaken)
    m_hereFolder.clear();
    m_excludedNow.clear(); // its note is for the window it was said in
    if (m_plugins)
        m_plugins->cancelAll(); // nobody is looking: whatever they were asked is moot
    m_pluginPending.clear();
    m_pluginWait.stop();
    m_pluginSlow = false;
    forgetRowChanges();
    // Opened again, a page, as quick as ever; more as it is scrolled again.
    m_pages = 1;
    m_loadingMore = false;
    m_deferredCatalogRefresh = false;
    m_deferredSearchRefresh = false;
}

QString Launcher::queryError() const
{
    return m_queryError;
}

void Launcher::setGallery(bool gallery)
{
    if (m_gallery == gallery)
        return;
    m_gallery = gallery;
    emit galleryChanged();
}

void Launcher::setThumbnailSize(int size)
{
    size = std::clamp(size, 96, 320);
    if (size == m_thumbnailSize)
        return;
    m_thumbnailSize = size;
    emit galleryChanged();
}

void Launcher::setSeasonalPromptPending(bool on)
{
    if (m_seasonalPromptPending == on)
        return;
    m_seasonalPromptPending = on;
    emit seasonalPromptChanged();
}

void Launcher::acceptSeasonalFullTheme()
{
    setSeasonalPromptPending(false);
    emit seasonalFullThemeAccepted();
}

void Launcher::dismissSeasonalPrompt()
{
    setSeasonalPromptPending(false);
    emit seasonalPromptDismissed();
}

void Launcher::dismiss()
{
    disarmPower();
    emit escaped();
    emit dismissRequested();
}

} // namespace ws

#include "moc_Launcher.cpp"
