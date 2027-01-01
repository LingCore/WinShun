// Launcher's line under the box: what the search could not see, the keys that do something, servers waited for.
#include "Launcher.h"
#include "LauncherParts.h"
#include "Phosphor.h"
#include "RenameCheck.h"
#include "Wsl.h"
#include "CommandLaunch.h"
#include "Crawler.h"
#include "Details.h"
#include "FileIndex.h"
#include "History.h"
#include "Host.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Merge.h"
#include "ZeroCode.h"
#include "PathText.h"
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
#include "platform/FileManagers.h"
#include "platform/Power.h"
#include "platform/ShellContextMenu.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>

#include <windows.h>

#include <algorithm>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace launcherparts;

namespace {

// The most a content size limit can be set to (Settings: roundedSizeMB), the
// limit for the files asked for after being left out (searchLeftOut "large").
constexpr std::int64_t kLargestFile = 4096ll << 20;

// Files on shares and in WSL whose contents are not indexed (GitHub #114):
// the settings' section of those folders, where they are turned on.
constexpr QLatin1StringView kRemoteHint("remote");
constexpr QLatin1StringView kDeferredHint("deferred");

constexpr QLatin1StringView kAddFolderHint("addfolder:");
constexpr QLatin1StringView kFoldersHint("folders");
constexpr QLatin1StringView kFoldersDismissHint("folders-dismiss");
// Typed in a folder's window with only that folder searched (GitHub #110):
// the rest of the index after its rows, this time (switchTypingFolder).
constexpr QLatin1StringView kEverywhereHint("everywhere");
// ... and whether its subfolders are in it (GitHub #182): the other way, this time.
constexpr QLatin1StringView kLevelHint("level");

constexpr QLatin1StringView kExcludedFoldersHint("excluded-folders");

constexpr QLatin1StringView kExcludedSettingsHint("excluded-settings");
// 不再搜索此文件夹 done (excludeFolder): the note's 撤销, and its 改成上一级.
constexpr QLatin1StringView kExcludedNowHint("excluded-now");
constexpr QLatin1StringView kExcludedWiderHint("excluded-wider");
constexpr QLatin1StringView kExcludedFileSettingsHint("excluded-file-settings");
constexpr QLatin1StringView kScopeSettingsHint("scope-settings");
constexpr QLatin1StringView kOwnDataSettingsHint("own-data-settings"); // 也搜索 Win顺 自己的数据文件夹

// How long an action on a file on a server waits for it (GitHub #116: a NAS
// answering after 2.5-4 s): the probe and Windows alike (share::reach); all
// its servers at once, and no longer (share::checkFiles); "正在连接 …" says
// so meanwhile.
constexpr std::chrono::milliseconds kServerWait {8000};
constexpr std::chrono::milliseconds kServersWait = 2 * kServerWait + std::chrono::seconds(1); // share::reach at most
constexpr std::chrono::milliseconds kServerWaitShown = kServersWait + std::chrono::seconds(1);
// WebClient stopped (GitHub #114): an action on a WebDAV file starts it
// first (share::actionSteps), "正在启动 Windows 的 WebDAV 服务…" meanwhile.
// It ran in 70 ms here and its first access took 0.1 s, but that first
// access is said to take up to a minute: Windows waited for that long
// (twice kClientStartWait once the probe said yes), the action's other
// servers with it.
constexpr std::chrono::milliseconds kClientStartWait {30000};
constexpr std::chrono::milliseconds kClientStartsWait = 2 * kClientStartWait + std::chrono::seconds(1);
constexpr std::chrono::milliseconds kClientStartShown = kClientStartsWait + std::chrono::seconds(1);
// A server that answered this recently answers again at once: its
// "正在连接 …" waits a moment, not to flicker past.
constexpr std::chrono::seconds kJustHeard {3};
constexpr std::chrono::milliseconds kQuietWait {300};

// Off the UI thread: whether `path` on a server is there, the probe and
// Windows asked at once (share::reach; Windows gets where the probe may not,
// GitHub #116; a WebDAV one's through WebClient), Windows for `windowsWait`.
share::Reach reachFile(const std::wstring& path, std::chrono::milliseconds windowsWait)
{
    return share::reach(share::actionSteps(path, kServerWait), windowsWait);
}

// Off the UI thread: whether `path` is there, on a server that answered a
// moment ago (reachFile): Windows alone, waited for as long.
share::Reach lookUp(const std::wstring& path, std::chrono::milliseconds windowsWait)
{
    share::ReachSteps steps = share::actionSteps(path, kServerWait);
    steps.probe = [] { return false; }; // asked already
    return share::reach(std::move(steps), windowsWait);
}

// Off the UI thread: what is there of `paths`, all on servers: each server
// asked once (reachFile), the rest of its files then while it answers
// (lookUp); every server at once, kServersWait for all (share::checkFiles).
// With WebClient started first (clientStarts), its servers longer.
QHash<QString, share::Reach> checkServers(const QStringList& paths, bool clientStarting)
{
    std::vector<std::wstring> files;
    for (const QString& path : paths)
        files.push_back(path.toStdWString());
    const auto windowsWait = [clientStarting](const std::wstring& file) {
        return clientStarting && webdav::isWebDavPath(file) ? kClientStartWait : kServerWait;
    };
    share::FileSteps steps;
    steps.server = [](const std::wstring& file) { return serverKey(QString::fromStdWString(file)).toStdWString(); };
    steps.first = [windowsWait](const std::wstring& file) { return reachFile(file, windowsWait(file)); };
    steps.next = [windowsWait](const std::wstring& file) { return lookUp(file, windowsWait(file)); };
    QHash<QString, share::Reach> found;
    for (const auto& [file, reach] : share::checkFiles(files, clientStarting ? kClientStartsWait : kServersWait, steps))
        found.insert(QString::fromStdWString(file), reach);
    return found;
}

// Whether an action on `paths` starts WebClient first (share::actionSteps):
// a WebDAV file among them, the service stopped and not disabled. Asked of
// Windows now: a moment.
bool clientStarts(const QStringList& paths)
{
    const bool webDav = std::any_of(
        paths.cbegin(), paths.cend(), [](const QString& p) { return webdav::isWebDavPath(p.toStdWString()); });
    return webDav && !webdav::clientRunning() && !webdav::clientDisabled();
}

// What an action found out about files on servers goes to the shares they
// are in (GitHub #116, #114), found by the path that holds them, written
// either way for WebDAV (unc::canonical). One Online whose file was not got
// to has its server asked whether it is still there (checkReach: nothing is
// read); an offline one whose server answered comes back (verifyNow, as
// 立即核对). The card shows it, the rows follow (sharesChanged).
void tellShares(ShareIndexer& shares, const QHash<QString, share::Reach>& found)
{
    std::vector<std::pair<std::wstring, ShareIndexer::Status>> roots;
    for (ShareIndexer::Status& s : shares.statuses())
        roots.emplace_back(unc::canonicalRoot(s.path), std::move(s));
    for (auto it = found.cbegin(); it != found.cend(); ++it) {
        if (*it == share::Reach::NoService)
            continue; // Windows did not get as far as the server
        const std::wstring file = unc::canonical(it.key().toStdWString());
        const auto in = std::find_if(roots.cbegin(), roots.cend(), [&](const auto& root) {
            return unc::contains(root.first, file) || webdav::rootHolds(root.first, file);
        });
        if (in == roots.cend())
            continue;
        const ShareIndexer::Status& s = in->second;
        if (*it == share::Reach::Unreachable) {
            if (s.state == ShareIndexer::State::Online)
                shares.checkReach(s.path);
        } else if (s.state == ShareIndexer::State::Problem) {
            shares.verifyNow(s.path);
        }
    }
}

// The drives being read from disk now, with how far: "D: 45%、E:".
QString readingDrives(const IndexService& index)
{
    QStringList drives;
    for (const IndexService::Reading& r : index.readingVolumes()) {
        const QString root = QString::fromStdWString(r.root);
        drives.append(r.percent >= 0 ? u"%1 %2%"_s.arg(root).arg(r.percent) : root);
    }
    return drives.join(Launcher::tr("、"));
}

} // namespace

// In the order they are offered: the content scan's parts (large files in
// any scope; system folders and other kinds of text in 内容, where contents
// are what was asked for: 全部 reads them as a by-product, and under its name
// rows the counts would read oddly), then the drives. The content parts once
// the scan has run to its end (stopped at its limit, more rows come first:
// loadMore), the drives once the names are all listed, for the same reason.
QVariantList Launcher::leftOutHints() const
{
    QVariantList hints;
    if (m_scope == Apps)
        return hints; // nothing is passed over: the apps are all there
    // `action2`: a second link on the row, its own kind (clicked, not Enter).
    const auto add = [&](const QString& kind, const QString& text, const QString& action, const QString& kind2 = {},
                         const QString& action2 = {}) {
        hints.append(QVariantMap {{u"kind"_s, kind}, {u"text"_s, text}, {u"action"_s, action}, {u"kind2"_s, kind2},
            {u"action2"_s, action2}, {u"running"_s, kind == m_hintRunning}});
    };
    if (!m_hintRunning.isEmpty()) {
        QString text;
        if (m_hintRunning == kLargeHint)
            text = tr("正在搜这些大文件…");
        else if (m_hintRunning == kSystemHint)
            text = tr("正在搜系统和程序文件夹里的文件…");
        else if (m_hintRunning == kTypesHint)
            text = tr("正在搜这些类型的文件…");
        else if (m_hintRunning == kHiddenFoldersHint)
            text = tr("正在读取排除目录里的结果…");
        else if (m_hintRunning == kExcludedFilesHint)
            text = tr("正在读取已跳过的文件…");
        else if (m_hintRunning == kExcludedFoldersHint)
            text = tr("正在搜排除目录… 已看 %Ln 项", nullptr, m_walkSeen);
        else if (m_hintRunning == kOwnDataHint)
            text = tr("正在统计 Win顺 数据目录…");
        else
            text = tr("正在搜 %1… 已看 %Ln 项", nullptr, m_walkSeen).arg(QDir::toNativeSeparators(walkedPath(m_hintRunning)));
        add(m_hintRunning, text, tr("停止"));
        return hints;
    }
    // 不再搜索此文件夹 just done: the way back, and a folder up when there is one
    // that is no root. First, and while the search settles too.
    if (!m_excludedNow.isEmpty()) {
        const bool wider = !pathtext::excludeAbove(m_excludedNow).isEmpty();
        add(kExcludedNowHint, tr("已不再搜索“%1”").arg(folderLabel(m_excludedNow)), tr("撤销"),
            wider ? QString(kExcludedWiderHint) : QString(), wider ? tr("改成上一级") : QString());
    }
    if (!hintsSettled())
        return hints;
    // Typed in a folder's window, only that folder searched (GitHub #110):
    // first, the rest of the index after its rows; under no rows at all, the
    // way out of 没有找到. Not drives then: only that folder was asked for.
    const bool onlyTypingFolder = m_typingOnly && !typingWords().isEmpty();
    if (onlyTypingFolder) {
        add(kEverywhereHint,
            m_typingLevel ? tr("只在 %1 这一层搜，不含子文件夹").arg(typingFolder()) : tr("只在 %1 里搜").arg(typingFolder()),
            tr("也搜其他位置"));
        add(kLevelHint, m_typingLevel ? tr("没有搜子文件夹里的") : tr("包含子文件夹里的"),
            m_typingLevel ? tr("含子文件夹") : tr("只搜这一层"));
    }
    // Name-search left-out hints come first so an empty filename search offers
    // excluded folders / skipped files before content size-limit hints.
    const bool noLocalResults = m_results.count() == 0 || m_webFallbackOnly;
    const bool sparseResults = noLocalResults || m_results.count() < m_maxRows;
    // A type count is useful precisely when there are already many matches.
    // Stay in the chosen drives/folders, and never offer this on ordinary keystrokes.
    const bool countData = m_panel && (m_scope == All || m_scope == Files) && m_countByType
        && !onlyTypingFolder && m_queryError.isEmpty()
        && std::ranges::any_of(applicableExcludedFolders(), [&](const ExcludedFolder* entry) {
            return entry->own() && (m_shownTypeFolders.isEmpty() || pathtext::inChosenFolders(m_shownTypeFolders, entry->path));
        });
    if (countData && !m_hintsTaken.contains(kOwnDataHint))
        add(kOwnDataHint, tr("未统计 Win顺 数据目录"), tr("这次也统计"));
    OutsideTarget outside;
    if (m_scope != Content && !m_moreNames) {
        if (!onlyTypingFolder && sparseResults) {
            if (m_nameLeftOut.hiddenFolders > 0 && !m_hintsTaken.contains(kHiddenFoldersHint)) {
                add(kHiddenFoldersHint,
                    noLocalResults ? tr("排除目录里有 %Ln 项", nullptr, m_nameLeftOut.hiddenFolders)
                                   : tr("排除目录里另有 %Ln 项", nullptr, m_nameLeftOut.hiddenFolders),
                    tr("这次也显示"), kExcludedSettingsHint, tr("排除设置…"));
            }
            if (m_nameLeftOut.excludedFiles > 0 && !m_hintsTaken.contains(kExcludedFilesHint)) {
                add(kExcludedFilesHint,
                    noLocalResults ? tr("已跳过的文件里有 %Ln 项", nullptr, m_nameLeftOut.excludedFiles)
                                   : tr("已跳过的文件里另有 %Ln 项", nullptr, m_nameLeftOut.excludedFiles),
                    tr("这次也显示"), kExcludedFileSettingsHint, tr("设置…"));
            }
        }
        outside = outsideTarget();
        const bool outsideOnDrive = !outside.folder.isEmpty()
            && std::any_of(m_drives.cbegin(), m_drives.cend(), [&](const LeftOutDrive& drive) {
                   return drive.removable && outside.folder.startsWith(drive.root, Qt::CaseInsensitive);
               });
        if (outside.kind != OutsideTarget::Kind::None && !outsideOnDrive) {
            const QString walkKind = kFolderHint + outside.folder;
            switch (outside.kind) {
            case OutsideTarget::Kind::Excluded:
                if (!m_hintsTaken.contains(walkKind))
                    add(walkKind, tr("这个文件夹在排除目录里，未建索引"), tr("这次也搜它"), kExcludedSettingsHint, tr("排除设置…"));
                else
                    add(kExcludedSettingsHint, tr("这个文件夹在排除目录里，未建索引"), tr("排除设置…"));
                break;
            case OutsideTarget::Kind::OwnFolder: // searched always when asked for in 搜索范围 (GitHub #714)
                if (!m_hintsTaken.contains(walkKind))
                    add(walkKind, tr("这是 Win顺 自己的文件夹，未建索引"), tr("这次也搜它"), kOwnDataSettingsHint, tr("搜索范围…"));
                else
                    add(kOwnDataSettingsHint, tr("这是 Win顺 自己的文件夹，未建索引"), tr("搜索范围…"));
                break;
            case OutsideTarget::Kind::NotChosen:
                if (!m_hintsTaken.contains(walkKind))
                    add(walkKind, tr("这个文件夹不在索引范围内"), tr("这次也搜它"), kAddFolderHint + outside.folder, tr("加入索引"));
                else if (!m_hintsTaken.contains(kAddFolderHint + outside.folder))
                    add(kAddFolderHint + outside.folder, tr("这个文件夹不在索引范围内"), tr("加入索引"));
                break;
            case OutsideTarget::Kind::UnselectedDrive:
                if (!m_hintsTaken.contains(walkKind))
                    add(walkKind, tr("这个磁盘不在索引范围内"), tr("这次也搜它"), kScopeSettingsHint, tr("搜索范围…"));
                else
                    add(kScopeSettingsHint, tr("这个磁盘不在索引范围内"), tr("搜索范围…"));
                break;
            case OutsideTarget::Kind::None:
                break;
            }
        } else if (!onlyTypingFolder && noLocalResults && m_queryError.isEmpty()
            && !m_hintsTaken.contains(kExcludedFoldersHint)) {
            auto excluded = applicableExcludedFolders();
            if (countData)
                std::erase_if(excluded, [](const ExcludedFolder* entry) { return entry->own(); });
            if (excluded.size() == 1 && excluded.front()->own()) {
                add(kExcludedFoldersHint, tr("Win顺 自己的数据文件夹没搜"), tr("这次也搜它"), kOwnDataSettingsHint, tr("搜索范围…"));
            } else if (excluded.size() == 1) {
                add(kExcludedFoldersHint, tr("排除目录 %1 没搜").arg(excluded.front()->label), tr("这次也搜它"),
                    kExcludedSettingsHint, tr("排除设置…"));
            } else if (!excluded.empty()) {
                const QString text = excluded.front()->priority == 0
                    ? tr("%1 等 %Ln 个排除目录没搜", nullptr, static_cast<int>(excluded.size())).arg(excluded.front()->label)
                    : tr("另有 %Ln 个排除目录没搜", nullptr, static_cast<int>(excluded.size()));
                // The data folder among them: its switch is first in 排除目录, the list below it.
                const bool own = std::ranges::any_of(excluded, [](const ExcludedFolder* entry) { return entry->own(); });
                add(kExcludedFoldersHint, text, tr("也搜这些"), own ? kOwnDataSettingsHint : kExcludedSettingsHint, tr("排除设置…"));
            }
        }
        // Nothing found, and one of the computer's own disks is not in the
        // index (unchecked in 搜索范围, no chosen folder is on it: GitHub #52,
        // or excluded whole: #17): the file may well be there, and 没有找到
        // alone would not say that it was not looked at. Not when a folder
        // was asked for, nor under rows that came.
        if (!onlyTypingFolder && noLocalResults && m_queryError.isEmpty() && outside.kind == OutsideTarget::Kind::None
            && !searchesOneFolder()) {
            for (const LeftOutDrive& drive : m_drives) {
                if (drive.removable)
                    continue; // offered below, whatever was found
                const QString kind = kDriveHint + drive.root;
                const QString text = tr("%1 盘没收录", "a disk of this computer, as D").arg(drive.root.left(1));
                // Where it is kept from now on: the excluded folders, its box
                // in 搜索范围, or the chosen folders, which take it whole.
                const std::wstring root = drive.root.toStdWString();
                const bool excluded = m_excludedCrawler && m_excludedCrawler->isExcludedDir(root, root);
                const bool unchecked = m_selectedDrives && !m_selectedDrives->contains(drive.root, Qt::CaseInsensitive);
                const bool addable = !excluded && !unchecked && m_foldersOnly;
                const QString kind2 = excluded ? QString(kExcludedSettingsHint)
                    : addable                  ? kAddFolderHint + drive.root + u'\\'
                                               : QString(kScopeSettingsHint);
                const QString action2 = excluded ? tr("排除设置…") : addable ? tr("加入索引") : tr("搜索范围…");
                if (!m_hintsTaken.contains(kind))
                    add(kind, text, tr("这次也搜它"), m_hintsTaken.contains(kind2) ? QString() : kind2,
                        m_hintsTaken.contains(kind2) ? QString() : action2);
                else if (!m_hintsTaken.contains(kind2))
                    add(kind2, text, action2);
            }
        }
    }
    if (m_scope == All && m_scanComplete && !m_moreContent && m_leftOut.deferred > 0)
        add(kDeferredHint, tr("还有 %Ln 个文件未搜索内容", nullptr, m_leftOut.deferred), tr("搜索内容"));
    // The counts are of files not read, whatever was typed: offered under
    // every list they would be noise. Only when what was found does not fill
    // the window (Main.qml maxRows), where "is that all?" is the question.
    if (m_scanComplete && !m_moreContent && m_results.count() < m_maxRows) {
        if (!m_leftOut.large.isEmpty()) {
            add(kLargeHint, tr("另有 %Ln 个大文件超过大小上限没搜", nullptr, static_cast<int>(m_leftOut.large.size())),
                tr("也搜这些"));
        }
        if (m_scope == Content && m_leftOut.lowPriority > 0)
            add(kSystemHint, tr("系统和程序文件夹里还有 %Ln 个文件没搜", nullptr, m_leftOut.lowPriority), tr("也搜这些"));
        if (m_scope == Content && m_leftOut.otherTypes > 0) {
            // The two most numerous kinds by name, "等" when there are more.
            QStringList kinds;
            for (const QString& ext : m_leftOut.otherExtensions.first(std::min<qsizetype>(2, m_leftOut.otherExtensions.size())))
                kinds.append(u'.' + ext);
            const QString named = kinds.join(u' ');
            add(kTypesHint,
                m_leftOut.otherExtensions.size() > 2
                    ? tr("还有 %Ln 个 %1 等文件不在内容搜索的类型里", nullptr, m_leftOut.otherTypes).arg(named)
                    : tr("还有 %Ln 个 %1 文件不在内容搜索的类型里", nullptr, m_leftOut.otherTypes).arg(named),
                tr("也搜这些"));
        }
        if (m_scope == Content && m_leftOut.remote > 0)
            add(kRemoteHint, tr("网络位置上还有 %Ln 个文件没建内容索引", nullptr, m_leftOut.remote), tr("设置…"));
        // Nothing found in 内容 either: still tell the user when a local disk
        // (or external drive) is not in the index, rather than only saying no
        // document matched (no 这次也搜它 here: drive walks only match names).
        if (m_scope == Content && noLocalResults && m_queryError.isEmpty() && !searchesOneFolder()
            && m_contentFolder.isEmpty()
            && std::ranges::none_of(m_contentScope.places,
                [](const ContentScope::Place& p) { return p.status != ContentScope::Status::Words; })) {
            for (const LeftOutDrive& drive : m_drives) {
                if (!drive.removable) {
                    const QString text = tr("%1 盘没收录", "a disk of this computer, as D").arg(drive.root.left(1));
                    const std::wstring root = drive.root.toStdWString();
                    const bool excluded = m_excludedCrawler && m_excludedCrawler->isExcludedDir(root, root);
                    const bool unchecked = m_selectedDrives && !m_selectedDrives->contains(drive.root, Qt::CaseInsensitive);
                    const bool addable = !excluded && !unchecked && m_foldersOnly;
                    const QString kind2 = excluded ? QString(kExcludedSettingsHint)
                        : addable                  ? kAddFolderHint + drive.root + u'\\'
                                                   : QString(kScopeSettingsHint);
                    const QString action2 = excluded ? tr("排除设置…") : addable ? tr("加入索引") : tr("搜索范围…");
                    if (!m_hintsTaken.contains(kind2))
                        add(kind2, text, action2);
                } else {
                    const QString text = drive.label.isEmpty()
                        ? tr("U 盘 %1 没收录").arg(drive.root)
                        : tr("U 盘 %1（%2）没收录").arg(drive.root, drive.label);
                    add(kScopeSettingsHint, text, tr("搜索范围…"));
                }
            }
        }
    }
    if (m_scope != Content && !m_moreNames && !onlyTypingFolder) {
        for (const LeftOutDrive& drive : m_drives) {
            const QString kind = kDriveHint + drive.root;
            if (!drive.removable || m_hintsTaken.contains(kind))
                continue;
            add(kind,
                drive.label.isEmpty() ? tr("U 盘 %1 没收录").arg(drive.root) : tr("U 盘 %1（%2）没收录").arg(drive.root, drive.label),
                tr("这次也搜它"));
        }
    }
    // Only the chosen folders are indexed (GitHub #52): when few rows came,
    // a general note once (closed for good).
    if (m_scope != Content && !m_moreNames && outside.kind == OutsideTarget::Kind::None
        && pathtext::scopeNote(m_foldersOnly, false, m_folderNoteDismissed, static_cast<int>(m_results.count()),
               m_maxRows, searchText().size())
            == pathtext::ScopeNote::Chosen) {
        add(kFoldersHint, tr("只索引了你选的文件夹，可能有别的地方没搜到"), tr("设置文件夹…"), kFoldersDismissHint, tr("不再提示"));
    }
    return hints;
}

QString Launcher::approximateLead() const
{
    if (!m_approximate || !m_haveResults || m_shownText.isEmpty())
        return {};
    return tr("没找到");
}

QString Launcher::approximateRest() const
{
    if (!m_approximate || !m_haveResults || m_shownText.isEmpty())
        return {};
    // What was typed, on one line (as Main.qml shows it when nothing is found).
    static const QRegularExpression kSpaces(u"\\s+"_s);
    const QString shown = QString(m_shownText).replace(kSpaces, u" "_s);
    return m_approximateFuzzy ? tr("“%1”，下面是相近的：").arg(shown) : tr("叫“%1”的，下面是读音相近的：").arg(shown);
}

QString Launcher::approximateHeading() const
{
    const QString lead = approximateLead();
    return lead.isEmpty() ? QString() : lead + u' ' + approximateRest();
}

// A hint taken up: the same query over that part alone. The content parts
// are a content scan (SearchEngine::Request::contentSet) whose matches come
// in as content matches do: the files over the limit under the largest limit
// the settings allow, the others under the limits set. A drive is walked
// (Request::walkFolder); its rows go after the rows there are, as they come.
// Not while a search runs, but a quiet refresh (the window opened again) is
// stopped for it: its rows stay as they were, which is what a quiet refresh
// keeps anyway, and a scan that finished without finding them again would
// have taken them for gone.
void Launcher::searchLeftOut(const QString& kind)
{
    if (!m_window || !m_window->isVisible() || !m_hintRunning.isEmpty())
        return;
    const QVariantList offered = leftOutHints();
    if (std::none_of(offered.cbegin(), offered.cend(), [&](const QVariant& h) {
            const QVariantMap hint = h.toMap();
            return hint[u"kind"_s] == kind || hint[u"kind2"_s] == kind;
        }))
        return;
    if (kind == kDeferredHint) {
        setScope(Content); // explicit opt-in to read files, with the same query
        return;
    }
    // Not searches: the settings' page, the note closed, a folder added.
    if (kind == kRemoteHint) {
        emit shareSettingsRequested();
        return;
    }
    if (kind == kExcludedSettingsHint) {
        emit excludedSettingsRequested();
        return;
    }
    if (kind == kExcludedFileSettingsHint) {
        emit excludedFilesSettingsRequested();
        return;
    }
    if (kind == kExcludedNowHint) {
        restoreExcludedFolder();
        return;
    }
    if (kind == kExcludedWiderHint) {
        widenExcludedFolder();
        return;
    }
    if (kind == kScopeSettingsHint) {
        emit folderSettingsRequested();
        return;
    }
    if (kind == kOwnDataSettingsHint) {
        emit ownDataSettingsRequested();
        return;
    }
    if (kind == kFoldersHint || kind == kFoldersDismissHint) {
        m_folderNoteDismissed = true; // its button was taken either way: said once
        emit folderNoteDismissed();
        if (kind == kFoldersHint)
            emit folderSettingsRequested();
        refreshStatus();
        return;
    }
    if (kind.startsWith(kAddFolderHint)) {
        const QString path = kind.mid(kAddFolderHint.size());
        m_hintsTaken.insert(kind); // the app adds it and says so; the note goes meanwhile
        m_hintsTaken.insert(kFolderHint + path);
        emit folderAddRequested(path);
        refreshStatus();
        return;
    }
    if (kind == kEverywhereHint) { // a list of its own, the folder's rows first (GitHub #110)
        setTypingScope(TypingScope::Everywhere);
        return;
    }
    if (kind == kLevelHint) { // the folder's own level, or with its subfolders
        setTypingScope(m_typingLevel ? TypingScope::Folder : TypingScope::Level);
        return;
    }
    if (m_pending || m_contentRunning) {
        m_engine->cancel();
        m_pending = false;
        m_contentRunning = false;
        m_loadingMore = false;
        m_unconfirmed.clear();
    }
    SearchEngine::Request request;
    request.matchChineseVariants = m_matchChineseVariants;
    request.rankBy = rankBy();
    request.preferredTypes = m_preferredTypes;
    request.preferredFolders = m_preferredFolders;
    request.excludedTypes = m_excludedTypes;
    request.excludedFileNames = m_excludedFileNames;
    if (kind == kHiddenFoldersHint || kind == kExcludedFilesHint) {
        request.text = nameText();
        if (!typingWords().isEmpty()) {
            request.currentFolder = m_typingFolder;
            request.currentFolderOnly = m_typingOnly;
            request.currentFolderLevel = m_typingOnly && m_typingLevel;
        }
        request.scope = m_scope == Folders ? ws::Scope::Folders : ws::Scope::Files;
        request.extensions = fileExtensions();
        request.typeFolders = fileTypeFolders();
        request.conditions = quickConditions();
        request.kindOrder = m_kindOrder;
        if (m_panel) {
            request.filter = panelFilter();
            if (!m_folderFilter.isEmpty())
                request.folders = {m_folderFilter};
        }
        request.order = nameOrder();
        request.limit = kPage;
        request.regex = regexTerms();
        request.nameSet = kind == kHiddenFoldersHint ? SearchEngine::NameSet::HiddenFolders
                                                     : SearchEngine::NameSet::ExcludedFiles;
        m_walkRunning = true;
        m_walkSeen = 0;
    } else if (kind == kExcludedFoldersHint) {
        const QString text = searchText();
        const pathtext::TypedPath typed = regexTerms() ? pathtext::TypedPath() : pathtext::splitTyped(text);
        request.text = !typed.folder.isEmpty() ? typed.name.trimmed() : nameText();
        request.scope = m_scope == Folders ? ws::Scope::Folders : ws::Scope::Files;
        request.extensions = fileExtensions();
        request.typeFolders = fileTypeFolders();
        request.conditions = quickConditions();
        if (m_panel)
            request.filter = panelFilter();
        request.limit = kPage;
        const bool separateData = m_hintsTaken.contains(kOwnDataHint) || std::ranges::any_of(offered, [](const QVariant& hint) {
            return hint.toMap().value(u"kind"_s) == kOwnDataHint;
        });
        for (const ExcludedFolder* entry : applicableExcludedFolders()) {
            if (!entry->own() || !separateData)
                request.walkFolders.append(entry->path);
        }
        request.regex = regexTerms();
        m_walkRunning = true;
        m_walkSeen = 0;
    } else if (kind == kOwnDataHint || kind.startsWith(kDriveHint) || kind.startsWith(kFolderHint)) {
        // A folder typed as a path: the words after it are what is looked for
        // (typed in a folder's window, on a drive, or in a panel folder filter: nameText).
        const pathtext::TypedPath typed = pathtext::splitTyped(searchText());
        request.text = !kind.startsWith(kDriveHint) && !typed.folder.isEmpty() ? typed.name.trimmed() : nameText();
        request.scope = m_scope == Folders ? ws::Scope::Folders : ws::Scope::Files; // 全部: its files and folders
        request.extensions = fileExtensions();
        request.typeFolders = fileTypeFolders();
        request.conditions = quickConditions();
        if (m_panel)
            request.filter = panelFilter();
        request.limit = kPage;
        if (kind == kOwnDataHint) {
            request.walkFolder = QString::fromStdWString(m_ownFolders.data);
            request.skipWalkTree = m_ownFolders.plugins;
            request.countWalk = true;
            m_dataIncomplete = true; // also if a refresh or closing the panel interrupts the walk
        } else {
            request.walkFolder = walkedPath(kind);
        }
        request.regex = regexTerms();
        request.fuzzyMode = fuzzyModeFromName(m_fuzzyMode);
        m_walkRunning = true;
        m_walkSeen = 0;
    } else {
        request.text = m_scope == Content ? searchText() : contentNeedle();
        request.scope = ws::Scope::Content;
        request.regex = m_regexMode;
        request.contentExtensions = m_contentExtensions;
        request.contentSizeLimits = m_contentSizeLimits;
        request.contentDocuments = m_contentDocuments;
        request.contentInLowPriority = m_contentInLowPriority;
        request.contentThreads = kContentThreads; // asked for: many files at once (each open mostly waits for the antivirus)
        request.maxContentResults = kPage * m_pages;
        if (m_scope == Content)
            setContentPlace(request); // those parts where the scan looked
        if (kind == kLargeHint) {
            request.contentSet = SearchEngine::ContentSet::Given;
            request.contentOnly = m_leftOut.large;
            request.maxContentResults = static_cast<int>(m_leftOut.large.size()); // a match per file at most: all of them
            request.contentSizeLimits.bytes.fill(kLargestFile);
        } else {
            request.contentSet
                = kind == kSystemHint ? SearchEngine::ContentSet::LowPriority : SearchEngine::ContentSet::OtherTypes;
        }
        m_pending = true;
        m_contentRunning = true;
    }
    m_hintRunning = kind;
    m_hintsTaken.insert(kind);
    m_hintHits = 0;
    m_quiet = false; // the divider shows how far it is
    m_requestId = m_engine->submit(std::move(request));
    refreshStatus();
}

void Launcher::stopLeftOut()
{
    if (m_hintRunning.isEmpty())
        return;
    m_engine->cancel();
    m_requestId = 0;
    m_pending = false;
    m_contentRunning = false;
    m_walkRunning = false;
    m_contentScanned = m_contentTotal; // the scan behind the rows did run to its end (setSort reads the figures)
    finishLeftOut(true);
}

// The rows it brought went in where they rank (content matches), which may
// be out of sight: the footer says what came of it.
void Launcher::finishLeftOut(bool stopped)
{
    const QString kind = std::exchange(m_hintRunning, QString());
    const int hits = m_hintHits;
    if (kind == kOwnDataHint) {
        m_dataIncomplete = m_dataIncomplete || stopped;
        refreshStatus(); // keep the combined count and its scope in the footer
        return;
    }
    if (kind == kLargeHint)
        m_leftOut.large.clear();
    else if (kind == kSystemHint)
        m_leftOut.lowPriority = 0;
    else if (kind == kTypesHint)
        m_leftOut.otherTypes = 0;
    else if (kind == kHiddenFoldersHint)
        m_nameLeftOut.hiddenFolders = 0;
    else if (kind == kExcludedFilesHint)
        m_nameLeftOut.excludedFiles = 0;
    QString said;
    if (stopped)
        said = hits > 0 ? tr("已停止，找到 %Ln 条", nullptr, hits) : tr("已停止");
    else if (kind == kLargeHint)
        said = hits > 0 ? tr("大文件里找到 %Ln 条", nullptr, hits) : tr("这些大文件里也没有");
    else if (kind == kSystemHint)
        said = hits > 0 ? tr("系统和程序文件夹里找到 %Ln 条", nullptr, hits) : tr("系统和程序文件夹里也没有");
    else if (kind == kTypesHint)
        said = hits > 0 ? tr("这些类型的文件里找到 %Ln 条", nullptr, hits) : tr("这些类型的文件里也没有");
    else if (kind == kHiddenFoldersHint)
        said = hits > 0 ? tr("排除目录里显示了 %Ln 项", nullptr, hits) : tr("排除目录里也没有");
    else if (kind == kExcludedFilesHint)
        said = hits > 0 ? tr("已跳过的文件里显示了 %Ln 项", nullptr, hits) : tr("已跳过的文件里也没有");
    else if (kind == kExcludedFoldersHint)
        said = hits > 0 ? tr("排除目录里找到 %Ln 项", nullptr, hits) : tr("排除目录里也没有");
    else {
        const QString root = QDir::toNativeSeparators(walkedPath(kind));
        said = hits > 0 ? tr("%1 里找到 %Ln 项", nullptr, hits).arg(root) : tr("%1 里也没有").arg(root);
    }
    flash(said);
}

// A message of the moment (flash) first. Else the status, and what the list
// that follows the files (自动刷新结果) has to say: held with 暂停 (and whether
// files changed since); with files changed under the pointer, the rows wait for
// it to leave; or just changed by itself, so that nobody wonders why the rows
// moved (noteLiveUpdate).
QString Launcher::statusText() const
{
    if (!m_flash.isEmpty())
        return m_flash;
    const auto said = [this](const QString& note) { return m_status.isEmpty() ? note : m_status + u" · "_s + note; };
    if (m_livePaused && listIsLive())
        return said(m_pausedChanges ? tr("已暂停自动刷新，有新变化") : tr("已暂停自动刷新"));
    if (m_changesWaiting)
        return said(tr("有新变化，鼠标移开后刷新"));
    if (m_liveNote.isActive() && listIsLive())
        return said(tr("文件有变动，列表已自动刷新"));
    return m_status;
}

void Launcher::refreshStatus()
{
    // Only what is worth reading: the left of the footer is the order's
    // switch, and how far a content scan is shows on the divider above
    // (progress()). Not the figures of a search that went as it should.
    const auto state = m_index->state();
    const int items = static_cast<int>(m_index->itemCount());
    QString s;
    if (searchText().isEmpty() || (!m_haveResults && !m_contentRunning)) {
        switch (state) {
        case IndexService::State::Idle:
        case IndexService::State::Loading:
            s = tr("正在加载索引…");
            break;
        case IndexService::State::Building:
            s = tr("正在建立索引… 已收录 %Ln 项", nullptr, items);
            if (const QString drives = readingDrives(*m_index); !drives.isEmpty())
                s += tr(" · 正在读 %1").arg(drives); // a hard disk takes a while: which one it is
            break;
        case IndexService::State::Ready:
            break;
        }
    } else if (m_scope == Content) {
        // Nothing to say: the divider shows the scan, and more matches than
        // listed come as the list is scrolled (loadMore).
    } else if (m_keyword) {
        // The command's list: its failure for a few seconds, or what its
        // plugin says it is doing (winshun/progress). Who is being waited for
        // is the divider's (busy()), and the empty list's (pluginWaiting).
        if (!m_pluginError.isEmpty())
            s = m_pluginError;
        else if (!m_pluginPending.isEmpty() && m_pluginSlow)
            s = m_pluginProgress;
    } else {
        // Not the work going on (a search slower than a moment, plugins yet
        // to answer, 图片文字搜索 among them): that is the divider's. Words
        // that came and went with each key typed pushed the key hints out
        // and back.
        QStringList parts;
        if (state == IndexService::State::Building)
            parts.append(tr("索引尚未建完"));
        if (!m_pluginError.isEmpty())
            parts.append(m_pluginError); // a plugin that gave up
        s = parts.join(u" · "_s);
    }
    // The panel says how many there are in all (a browse of 3 million files
    // lists 256 at a time): a figure worth reading there.
    if (m_panel && m_haveResults && !m_replacePending && !m_keyword && m_scope != Content
        && (totalMatches() > 0 || m_hintsTaken.contains(kOwnDataHint))) {
        QString count = tr("共 %Ln 项", nullptr, totalMatches());
        if (m_hintsTaken.contains(kOwnDataHint)) {
            if (m_dataIncomplete)
                count += tr(" · 数据目录未查完");
            else if (m_dataUnlisted > 0)
                count += tr(" · 数据目录另有 %1 项计入但未列出").arg(m_dataUnlisted);
            else
                count += tr(" · 含 Win顺 数据目录");
        }
        s = s.isEmpty() ? count : count + u" · "_s + s;
    }
    // 内容 there too (GitHub #476): the files listed with the words in them,
    // as a figure that stays while the scan goes on (the divider shows how
    // far it is) and says when scrolling brings more.
    if (m_panel && m_haveResults && !m_replacePending && !m_keyword && m_scope == Content && s.isEmpty()) {
        QSet<QString> files;
        for (int i = 0; i < m_results.count(); ++i) {
            if (const SearchResult* r = m_results.at(i); r && r->line != 0)
                files.insert(r->path);
        }
        if (const int found = static_cast<int>(files.size()); found > 0) {
            s = m_contentRunning ? tr("已找到 %Ln 个文件，还在找…", nullptr, found)
                : m_moreContent  ? tr("已列出 %Ln 个文件，往下滚动列出更多", nullptr, found)
                                 : tr("共 %Ln 个文件", nullptr, found);
        }
    }
    if (const int selected = m_results.selectedCount(); selected > 0)
        s = tr("已选择 %Ln 项", nullptr, selected);
    if (!m_queryError.isEmpty())
        s = m_queryError;
    if (s != m_status) {
        m_status = s;
        emit statusChanged();
    } else {
        emit statusChanged(); // busy/searching may have changed
    }
    refreshKeyHints(); // the rows changed with whatever brought us here
    walkHereSoon();
}

void Launcher::setCurrentRow(int row)
{
    if (row == m_currentRow)
        return;
    m_currentRow = row;
    disarmPower();
    // The keyboard chose another row: that one is meant, unless it changed a
    // moment ago by itself (a number key, an arrow onto a row that just
    // came): then Enter waits a moment as for a row that went. Moving with
    // its own row (followCurrentRow) changes neither.
    if (!m_following) {
        if (rowJustChanged(row))
            m_currentGone.start();
        else
            m_currentGone.invalidate();
    }
    emit currentRowChanged();
    refreshKeyHints();
    followPreview();
}

void Launcher::pointRow(int row)
{
    if (row < 0 || row >= m_results.count())
        row = -1;
    if (row == m_pointedRow)
        return;
    m_pointedRow = row;
    emit pointedRowChanged();
}

// What the keys do on the row the keyboard is on (keyHints), from the same
// cases as menuItems(). Enter on a plugin's row is its first action by
// name, else what its default does; the second key is its second action,
// or 打开位置 for a row with a location; Tab completes the row that offers
// it (the hint row of a keyword, completionRow), else switches the scope,
// which means nothing in keyword mode.
void Launcher::refreshKeyHints()
{
    QString enter;
    QString secondKeys;
    QString second;
    QString tab;
    QString tabKeys = u"Tab"_s; // the volume's row: its place is Alt+←→'s (Tab still does the same)
    switch (tabAction(m_currentRow)) {
    case navigation::TabAction::BrowseFolder: tab = tr("进入文件夹"); break;
    case navigation::TabAction::Complete: tab = tr("补全"); break;
    case navigation::TabAction::SwitchScope:
        // In a folder, the way back out (GitHub #361) where Tab only switches
        // the scope, which goes unsaid; not while a name is typed in it (the
        // key takes that away first, as editing).
        if (pathtext::splitTyped(m_query).name.isEmpty() && stepBack()) {
            tabKeys = u"Ctrl+Backspace"_s;
            tab = tr("返回上一级");
        } else if (!m_query.trimmed().isEmpty() && !keywordAlone()) {
            tab = tr("切换范围");
        }
        break;
    case navigation::TabAction::None: break;
    }
    // A keyword took the list, or leads it typed alone: Shift+Tab looks for
    // the words as names (GitHub #411, #479), or in the scope the command
    // was typed in (followKeywordScope).
    if (tab.isEmpty() && (m_keyword || keywordAlone())) {
        tabKeys = u"Shift+Tab"_s;
        tab = m_keywordFrom == Content ? tr("改搜文件里的文字") : m_keywordFrom == Apps ? tr("改搜应用") : tr("改搜文件名");
    }
    const SearchResult* r = m_results.at(m_currentRow);
    if (!r) {
        // Without a row, a nonblank query can still offer scope switching.
    } else if (r->isPlugin()) {
        const PluginRow& p = *r->plugin;
        if (p.valid) {
            if (!p.setQuery.isEmpty() || !p.searchQuery.isEmpty()) {
                // Enter drills (performPlugin prefers setQuery over actions for
                // a row that has both): the hint must say so, not name action 0.
                enter = !p.searchQuery.isEmpty() ? tr("搜索")
                    : plugin::isHintRow(*r)      ? tr("进入")
                    : plugin::isSuggestRow(*r)   ? tr("执行")
                                                 : tr("填入搜索框");
                if (p.actions.size() > 1) {
                    secondKeys = p.actions[1].key.isEmpty() ? u"Ctrl+Enter"_s : p.actions[1].key;
                    second = p.actions[1].title;
                }
            } else if (!p.actions.isEmpty()) {
                enter = p.actions[0].title;
                if (p.actions.size() > 1) {
                    secondKeys = p.actions[1].key.isEmpty() ? u"Ctrl+Enter"_s : p.actions[1].key;
                    second = p.actions[1].title;
                }
            } else {
                enter = p.openKind == PluginRow::OpenKind::Url ? (!settingsCardOf(p.openTarget, p.pluginId).isEmpty() ? tr("打开设置")
                                                                     : !pluginCommandLinkPath(p.openTarget).isEmpty()                ? tr("开始")
                                                                                                                               : tr("打开网址"))
                    : p.openKind == PluginRow::OpenKind::Path ? tr("打开")
                                                              : tr("复制"); // the plugin's default action copies the row's text
            }
            // A file's row (GitHub #448): Ctrl+Enter shows it in its folder
            // when the plugin has no second action of its own (performPlugin).
            if (second.isEmpty() && p.actions.size() < 2 && !plugin::fileOf(*r).isEmpty()) {
                secondKeys = revealShortcut();
                second = tr("打开位置");
            }
        }
    } else if (r->isWindow()) {
        enter = tr("切换到窗口");
    } else if (r->isWeb()) {
        enter = r->words.isEmpty() ? tr("打开网站") : tr("搜索");
    } else if (r->isPlace()) {
        if (ws::isPowerCommand(r->target)) {
            enter = isPowerArmed(r->target) ? tr("确认%1").arg(r->name)
                  : !ws::powerCommandNeedsConfirm(r->target) ? tr("锁定")
                  : tr("执行");
        } else if (r->target == ws::kEmptyRecycleBinCommand) {
            enter = tr("清空");
        } else if (r->isCommand() && keychord::isCommand(r->target)) {
            enter = tr("按下快捷键"); // which one, the row says (快捷键 · Ctrl+Shift+N)
        } else if (r->isCommand() && isWebAddress(r->target)) {
            enter = tr("打开网站");
        } else if (runline::isPath(r->path)) {
            enter = r->workingDirectory.isEmpty() ? tr("运行") : tr("在此文件夹运行");
        } else {
            enter = ws::isOwnCommand(r->target) ? tr("打开设置") : tr("打开");
        }
        if (!r->switchId.isEmpty())
            switchKeyHints(*r, enter, secondKeys, second);
        if (steppable(*r)) {
            tabKeys = u"Alt+←→"_s;
            tab = tr("调音量");
        }
    } else if (r->isApp()) {
        const bool admin = adminRemembered(*r);
        if (r->inTray && !admin) {
            enter = tr("唤起窗口");
            secondKeys = u"Shift+Enter"_s;
            second = tr("新开一个");
        } else {
            enter = admin ? tr("以管理员身份运行") : tr("打开"); // GitHub #313: said before Enter is pressed
            if (!terminalTypedIn(*r).isEmpty())
                enter = admin ? tr("以管理员身份在此文件夹打开") : tr("在此文件夹打开");
            if (!r->target.isEmpty()) {
                secondKeys = revealShortcut();
                second = r->isPackagedApp() ? tr("打开安装文件夹") : tr("打开位置");
            }
        }
    } else {
        enter = r->isDir ? tr("打开文件夹") : adminRemembered(*r) ? tr("以管理员身份运行") : tr("打开");
        if (!terminalTypedIn(*r).isEmpty())
            enter = adminRemembered(*r) ? tr("以管理员身份在此文件夹打开") : tr("在此文件夹打开");
        secondKeys = revealShortcut();
        // Typed in a folder's window: its direct items are followed there as the
        // keys move; the rest are not (that would navigate the tab), Ctrl+Enter
        // takes the tab to them (App::revealInTypingTab, GitHub #182).
        second = typedInFolder() && !pathtext::sameFolder(QFileInfo(r->path).absolutePath(), m_typingFolder)
            ? tr("在原窗口定位") : tr("打开位置");
    }
    if (r && m_keyword && !m_keyword->suggest.isEmpty() && !r->isPlugin() && fileRow(*r))
        enter = m_keyword->label; // the command's title says what it does with it: 用 VS Code 打开
    else if (const auto files = r && fileRow(*r) ? commandFiles() : std::nullopt)
        enter = tr("用“%1”打开").arg(files->command.name);
    else if (r && r->isCommand() && commandFiles())
        enter = tr("原样传入“%1”").arg(r->words);
    const QVariantMap hints {{u"enter"_s, enter}, {u"secondKeys"_s, secondKeys}, {u"second"_s, second}, {u"tab"_s, tab},
        {u"tabKeys"_s, tabKeys}};
    if (hints == m_keyHints)
        return;
    m_keyHints = hints;
    emit keyHintsChanged();
}

// The words of Enter and of the second key on a system switch's row: the
// state it goes to, not "打开" (that means a file here, and "Esc 关闭" is
// the window). Before the first read, "切换"; a switch that cannot be
// switched here (no device, not allowed) opens its page; one without a
// backend is an ordinary place.
void Launcher::switchKeyHints(const SearchResult& row, QString& enter, QString& secondKeys, QString& second) const
{
    using Kind = SwitchIntent::Kind;
    if (!m_switches)
        return;
    if (row.intent.kind == Kind::OpenSettings) { // "蓝牙设置": the page is what was asked for
        enter = ResultModel::switchWords(row, row.intent, false);
        return;
    }
    if (!liveSwitch(row))
        return;
    if (!drawsSwitch(row)) {
        enter = tr("打开设置");
        return;
    }
    const SwitchState state = m_switches->state(row.switchId);
    const SwitchIntent resolved = m_switches->resolve(row.switchId, row.intent);
    enter = ResultModel::switchWords(row, resolved, false);
    if (row.switchId == u"theme" && state.on == SwitchState::Value::Mixed && row.intent.kind == Kind::Toggle)
        enter = resolved.kind == Kind::On ? tr("全部切到深色") : tr("全部切到浅色");
    if (row.intent.kind == Kind::SetLevel && row.intent.value > 100) // "音量 150"
        enter = tr("%1（最大 100）").arg(enter);
    if (resolved.kind == Kind::Off && state.carriesInternet) // WLAN off, the internet with it: said, not asked
        enter = tr("%1（会断网）").arg(enter);
    secondKeys = u"Ctrl+Enter"_s;
    second = row.switchId == u"keep-awake" ? tr("电源设置") : tr("打开设置");
}

void Launcher::flash(const QString& message, std::chrono::milliseconds shown)
{
    m_flash = message;
    m_flashTimer.start(shown); // sets the interval: every flash says how long
    emit statusChanged();
}

// An action waiting for a slow server is no longer wanted: its answer is
// ignored when it comes, and its "正在连接 …" goes now.
void Launcher::dropServerWait()
{
    ++m_serverWaitId;
    if (!m_serverWaitFlash.isEmpty() && m_flash == m_serverWaitFlash) {
        m_flashTimer.stop();
        m_flash.clear();
        emit statusChanged();
    }
    m_serverWaitFlash.clear();
}

void Launcher::disarmPower()
{
    if (m_armedPowerCommand.isEmpty())
        return;
    m_armedPowerCommand.clear();
    m_armedPowerTimer.stop();
    if (!m_armedPowerFlash.isEmpty() && m_flash == m_armedPowerFlash) {
        m_flashTimer.stop();
        m_flash.clear();
        emit statusChanged();
    }
    m_armedPowerFlash.clear();
    refreshKeyHints();
}

bool Launcher::isPowerArmed(QStringView command) const noexcept
{
    return !m_armedPowerCommand.isEmpty() && m_armedPowerTimer.isActive() && m_armedPowerCommand == command;
}

// `r`, which an action needed, is not there (any more): out of the history
// (and of the list, when it was to be deleted), and said so.
void Launcher::forgetMissing(const SearchResult& r, Action action)
{
    if (action == Recycle)
        m_results.remove(r.path);
    m_history->remove(r.path);
    emit historyChanged();
    // A favorite stays: it may be back (a drive plugged in again), or be picked anew.
    flash(r.favorite ? tr("“%1” 已不存在；右键可从收藏夹移除").arg(r.name) : tr("“%1” 已不存在").arg(r.name));
}

// "正在连接 …" for the server of `path`, which an action waits for off the
// UI thread: at once, the window never waiting with it (GitHub #116). A
// moment later for a server that answered a moment ago: it answers again
// in milliseconds, and the words would only flicker past. WebClient started
// first (GitHub #114) is said instead, at once.
quint64 Launcher::showServerWait(const QString& path, bool clientStarting)
{
    const quint64 id = m_serverWaitId;
    const QString text = clientStarting ? tr("正在启动 Windows 的 WebDAV 服务…") : tr("正在连接 %1…").arg(serverName(path));
    const auto shown = clientStarting ? kClientStartShown : kServerWaitShown;
    const auto show = [this, id, text, shown] {
        if (m_serverWaitId != id)
            return; // answered meanwhile
        m_serverWaitFlash = text;
        flash(text, shown); // until the answer's flash replaces it
    };
    if (!clientStarting && share::lastHeard(path.toStdWString(), kJustHeard).value_or(false))
        QTimer::singleShot(kQuietWait, this, show);
    else
        show();
    return id;
}

// The files go to the shares' cards in any case (tellShares). Joined, the
// check started by the first asking is answered once, for the newest: Enter
// held on a server gone away starts no new thread at each repeat, each one
// queueing behind the last for Windows (askWindows: one at a time).
void Launcher::checkServersThen(const QStringList& paths, std::function<void(const ServerFound&)> then)
{
    QStringList keys;
    for (const QString& path : paths)
        keys.append(pathtext::pathKey(path));
    keys.sort();
    const QString key = keys.join(u'\n');
    const auto underWay = m_serverChecks.constFind(key);
    const bool joined = underWay != m_serverChecks.cend();
    // Joined, as the check under way was started (with WebClient or not).
    const bool clientStarting = joined ? underWay->clientStarting : clientStarts(paths);
    m_serverChecks.insert(key, {showServerWait(paths.first(), clientStarting), clientStarting, std::move(then)});
    if (joined)
        return;
    ++m_serverChecksStarted;
    std::thread([guard = QPointer(this), paths, key, clientStarting] {
        const ServerFound found = checkServers(paths, clientStarting);
        QMetaObject::invokeMethod(qApp, [guard, key, found] {
            if (!guard)
                return;
            tellShares(guard->m_index->shares(), found);
            const ServerCheck check = guard->m_serverChecks.take(key);
            if (!check.then || guard->m_serverWaitId != check.wait)
                return; // another action since, or the launcher went: not wanted any more
            guard->dropServerWait(); // answered: "正在连接 …" goes either way
            check.then(found);
        });
    }).detach();
}

} // namespace ws
