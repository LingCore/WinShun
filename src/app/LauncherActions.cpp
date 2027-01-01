// Launcher's rows opened: by Enter, a click, a number or an action; several at once; what comes of it.
#include "Launcher.h"
#include "LauncherParts.h"
#include "UiLanguage.h"
#include "platform/ContentOpen.h"
#include "Phosphor.h"
#include "RenameCheck.h"
#include "Wsl.h"
#include "ClipStore.h"
#include "CommandLaunch.h"
#include "Details.h"
#include "WebFavorites.h"
#include "platform/SiteIcons.h"
#include "FilePreview.h"
#include "Host.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Merge.h"
#include "ZeroCode.h"
#include "PathText.h"
#include "PictureFile.h"
#include "SearchEngine.h"
#include "ShareLister.h"
#include "ShareReach.h"
#include "Switches.h"
#include "RunLine.h"
#include "SystemCatalog.h"
#include "ToastPolicy.h"
#include "Unc.h"
#include "WebDav.h"
#include "DragPicture.h"
#include "platform/DragOut.h"
#include "platform/FileManagers.h"
#include "platform/IniStore.h"
#include "platform/Integrity.h"
#include "platform/Power.h"
#include "platform/Shell.h"
#include "platform/ShellContextMenu.h"
#include "platform/WindowSearch.h"

#include <QDateTime>
#include <QFileInfo>
#include <QClipboard>
#include <QGuiApplication>
#include <QHash>
#include <QPointer>
#include <QScopedValueRollback>
#include <QSet>
#include <QTimer>
#include <QStyleHints>

#include <windows.h>

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace launcherparts;

namespace {

// A drag asks no server that did not answer this recently (each try would
// hold the window up again), nor one heard to answer this recently (Windows
// getting there too: the probe may say no there, GitHub #116); the others
// all at once, for this long together.
constexpr std::chrono::seconds kNoAgain {10};
constexpr std::chrono::seconds kTrustYes {30};
constexpr std::chrono::milliseconds kDragWait {1500};

// A mapped network drive letter ("Z:\work") whose backing UNC share is known:
// checked off the UI thread via checkServersThen, and reachable even when
// WinShun runs elevated without EnableLinkedConnections (GitHub #627).
QString mappedNetworkPath(const QString& path)
{
    if (path.size() < 2 || path[1] != u':' || !path[0].isLetter() || (path.size() > 2 && path[2] != u'\\'))
        return {};
    const wchar_t root[] {static_cast<wchar_t>(path[0].unicode()), L':', L'\\', L'\0'};
    const UINT type = ::GetDriveTypeW(root);
    if (type != DRIVE_REMOTE && type != DRIVE_NO_ROOT_DIR)
        return {};
    const std::wstring mapped = unc::fromMappedDrive(path.toStdWString());
    return !mapped.empty() && unc::wslDistribution(mapped).empty() ? QString::fromStdWString(mapped) : QString();
}

// Elevated processes do not see non-persistent or virtual drive letters mapped
// in the user's normal logon session; avoid rejecting them with elevated
// QFileInfo::exists() so unelevated shell::open() can still reach them.
bool hiddenDriveWhileElevated(const QString& path)
{
    if (!integrity::processElevated() || path.size() < 2 || path[1] != u':' || !path[0].isLetter()
        || (path.size() > 2 && path[2] != u'\\'))
        return false;
    const wchar_t root[] {static_cast<wchar_t>(path[0].unicode()), L':', L'\\', L'\0'};
    return ::GetDriveTypeW(root) == DRIVE_NO_ROOT_DIR;
}

// For a drag, which starts now or not at all (the shell reads the files as
// it goes: a server gone away holds it up for long): which of `asked` (a
// path on each server) answer. A server heard from lately is taken at its
// word (kNoAgain; Windows' yes for kTrustYes, the probe's no since
// notwithstanding); the others are asked all at once, kDragWait for all of
// them on the UI thread (a WebDAV server's name looked up within it too:
// webdav::answers).
QSet<QString> dragAnswers(const QStringList& asked)
{
    struct Probes {
        std::mutex mutex;
        std::condition_variable cv;
        QSet<QString> yes;
        int asking = 0;
    };
    const auto probes = std::make_shared<Probes>(); // a probe late for the drag still holds it
    QSet<QString> answer;
    for (const QString& path : asked) {
        const std::wstring p = path.toStdWString();
        if (const std::optional<bool> heard = share::lastHeard(p, kNoAgain, kTrustYes)) {
            if (*heard)
                answer.insert(path);
            continue;
        }
        {
            std::lock_guard lock(probes->mutex);
            ++probes->asking;
        }
        std::thread([probes, path, p] {
            const bool yes = share::reachablePath(p, true, kDragWait - std::chrono::milliseconds(100));
            std::lock_guard lock(probes->mutex);
            if (yes)
                probes->yes.insert(path);
            --probes->asking;
            probes->cv.notify_all();
        }).detach();
    }
    std::unique_lock lock(probes->mutex);
    probes->cv.wait_for(lock, kDragWait, [&] { return probes->asking == 0; });
    answer.unite(probes->yes);
    return answer;
}

} // namespace

void Launcher::copyFiles(const QStringList& files)
{
    if (m_fileCopier)
        m_fileCopier(files);
    else
        shell::copyFiles(files);
}

void Launcher::cutFiles(const QStringList& files)
{
    if (m_fileCutter)
        m_fileCutter(files);
    else
        shell::cutFiles(files);
}

void Launcher::pasteInto(const SearchResult& folder)
{
    if (!folder.isDir || folder.isApp() || folder.missing || folder.offline || !m_window)
        return;
    if (!shell::clipboardHasFiles()) {
        flash(tr("剪贴板里没有文件：先在别处复制或剪切文件"));
        return;
    }
    dropServerWait(); // a server still being waited for no longer matters
    const auto paste = [this, path = folder.path, name = folder.name] {
        if (!m_window)
            return;
        const bool pasted = shellcontext::invoke({path}, L"paste", reinterpret_cast<HWND>(m_window->winId()));
        flash(pasted ? tr("已粘贴到“%1”").arg(name) : tr("没能粘贴到“%1”").arg(name));
    };
    if (onServer(folder.path)) {
        // Asked off the UI thread first, as before its menu (showSystemMenu):
        // a share that does not answer would hold the shell up for long.
        checkServersThen({folder.path}, [this, paste, path = folder.path, name = folder.name](const ServerFound& found) {
            if (found.value(path, share::Reach::Unreachable) == share::Reach::There)
                paste(); // from the event loop already
            else if (const QString why = whyNot({path}, found); !why.isEmpty())
                flash(why);
            else
                flash(tr("“%1” 已不存在").arg(name));
        });
        return;
    }
    // From the event loop, not from inside the menu's click: the paste may
    // show windows of its own, and the rows may change under it meanwhile.
    QMetaObject::invokeMethod(this, paste, Qt::QueuedConnection);
}

void Launcher::copyText(const QString& text, bool secret)
{
    if (m_textCopier)
        m_textCopier(text, secret);
    else
        shell::copyText(text, secret);
}

void Launcher::openProperties(const QStringList& paths, const QString& fallbackName)
{
    if (paths.isEmpty())
        return;
    if (m_propertiesOpener) {
        if (m_propertiesOpener(paths))
            emit dismissRequested();
        else
            flash(fallbackName.isEmpty() ? tr("无法打开属性") : tr("无法打开“%1”的属性").arg(fallbackName));
        return;
    }
    // From the event loop, not from inside the click's signal handler:
    // IContextMenu / ShellExecuteEx may pump messages while setting up the sheet.
    // Hide the launcher first (as runSystemMenu does for 属性) so the sheet
    // comes straight to the front without the launcher fading over it.
    QMetaObject::invokeMethod(this, [self = QPointer(this), paths, fallbackName] {
        if (!self)
            return;
        emit self->dismissRequested();
        if (!shellcontext::showProperties(paths)) {
            const QString name = fallbackName.isEmpty() ? tr("属性") : tr("“%1”的属性").arg(fallbackName);
            emit self->openFailed(name);
        }
    }, Qt::QueuedConnection);
}

void Launcher::recycleFiles(const QStringList& files, std::function<void(bool)> done)
{
    const QStringList prepared = shell::prepareRecyclePaths(files);
    if (prepared.isEmpty()) {
        done(false);
        return;
    }
    ++m_shellOpsInFlight;
    auto finish = [self = QPointer(this), done = std::move(done)](bool ok) mutable {
        QMetaObject::invokeMethod(qApp, [self, done = std::move(done), ok] {
            if (!self)
                return;
            self->m_shellOpsInFlight = std::max(0, self->m_shellOpsInFlight - 1);
            done(ok);
        }, Qt::QueuedConnection);
    };
    if (m_fileRecycler) {
        m_fileRecycler(prepared, std::move(finish));
        return;
    }
    const auto owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    shell::recycle(prepared, owner, std::move(finish));
}

void Launcher::trigger(int row, int action)
{
    dropServerWait(); // a server still being waited for no longer matters: this is asked now
    if (row == m_currentRow && m_currentGone.isValid() && m_currentGone.elapsed() < 800) {
        // Its row went a moment ago (a plugin's list changed by itself): the
        // key was meant for that one, not for what took its place.
        flash(tr("这一行刚刚变了，看清楚再按一次"));
        return;
    }
    if (action == SystemMenu) { // takes the selection itself, from Win顺's menu (Main.qml says where)
        showSystemMenu(row);
        return;
    }
    if (action >= kProgramAction) {
        const auto* r = m_results.at(row);
        if (!r || r->isApp() || r->isCommand() || r->clipId > 0 || r->missing || r->path.isEmpty())
            return;
        if (action - kProgramAction < m_resultPrograms.size())
            perform(*r, OpenWithProgram, false, OpenSource::Search, m_resultPrograms[action - kProgramAction].path);
        return;
    }
    if (action >= PluginFileAction) { // one request for the whole selection, not one per row
        runFileCommand(row, action - PluginFileAction);
        return;
    }
    if (action == Preview) { // the row it was asked on, not a selection
        togglePreview(row);
        return;
    }
    // A terminal opens for the row it was asked on, not for each of a selection.
    if (action != OpenTerminal && action != OpenTerminalAdmin && m_results.isSelected(row) && m_results.selectedCount() > 1) {
        performMany(m_results.selection(), static_cast<Action>(action));
        return;
    }
    if (const SearchResult* r = m_results.at(row))
        perform(*r, static_cast<Action>(action));
}

void Launcher::clickRow(int row, bool onSwitch)
{
    if (rowJustChanged(row)) { // another row under the pointer a moment ago
        flash(tr("这一行刚刚变了，看清楚再点一次"));
        return;
    }
    const SearchResult* r = m_results.at(row);
    if (r && drawsSwitch(*r)) {
        // Two clicks within the system's double-click interval are one: the
        // second would switch it back (the first press of a double click gets
        // its clicked(), the second may not: see pitfalls, so decided here).
        if (m_clickedSwitch == r->path && m_switchClicked.isValid()
            && m_switchClicked.elapsed() < QGuiApplication::styleHints()->mouseDoubleClickInterval())
            return;
        m_clickedSwitch = r->path;
        m_switchClicked.start();
        if (onSwitch && r->intent.kind != SwitchIntent::Kind::Toggle) { // its switch is the state, whatever the row asks
            SearchResult plain = *r;
            plain.intent = {};
            perform(plain, Open);
            return;
        }
    }
    trigger(row, Open);
}

bool Launcher::isSwitchRow(int row) const
{
    const SearchResult* r = m_results.at(row);
    return r && drawsSwitch(*r);
}

bool Launcher::stepSwitch(int row, int steps)
{
    const SearchResult* r = m_results.at(row);
    if (!r || !steppable(*r))
        return false;
    const SearchResult stepped = *r;
    const SwitchState state = m_switches->state(stepped.switchId);
    const int step = m_switches->levelStep();
    const SwitchIntent resolved = state.level >= 0 ? Switches::stepped(state.level, steps, step)
                                                   : SwitchIntent {SwitchIntent::Kind::StepLevel, steps * step};
    // Not remembered as a use (Enter is): a key held down would count dozens.
    // Nor are the words selected: the keys go on with the same row.
    switch (m_switches->step(stepped.switchId, steps)) {
    case Switches::Outcome::Already: // at 0 or 100 already
        flash(switchAlready(stepped, resolved));
        emit m_results.switchNudged(stepped.switchId);
        break;
    case Switches::Outcome::NotRead:
        flash(tr("还没读到%1的状态").arg(stepped.name));
        break;
    default: // Started; Busy: that level is on its way already
        break;
    }
    return true;
}

void Launcher::triggerSelection(int action)
{
    if (action >= PluginFileAction) {
        if (m_results.selectedCount() > 0)
            runFileCommand(m_results.indexOf(m_results.selection().first().path), action - PluginFileAction);
        return;
    }
    const SearchResults items = m_results.selection();
    if (items.size() == 1)
        perform(items.first(), static_cast<Action>(action));
    else if (!items.isEmpty())
        performMany(items, static_cast<Action>(action));
}

void Launcher::dragOut(int row)
{
    const SearchResult* at = m_results.at(row);
    if (!at)
        return;
    dropServerWait(); // a server still being waited for no longer matters
    const SearchResults items = m_results.isSelected(row) && m_results.selectedCount() > 1 ? m_results.selection()
                                                                                         : SearchResults {*at};
    // A share that does not answer would hold the shell up for long: each
    // server asked by its first file, all together (dragAnswers).
    QHash<QString, QString> asker; // serverKey: the file it is asked by
    QStringList asked;
    // What goes: a file's or folder's own path, the file a plugin's row
    // stands for (GitHub #448); nothing of apps, places, other plugins' rows.
    const auto dragged = [](const SearchResult& r) {
        return r.offline ? QString() : r.isPlugin() ? plugin::fileOf(r) : r.isApp() ? QString() : r.path;
    };
    for (const SearchResult& r : items) {
        if (const QString path = dragged(r); !path.isEmpty() && onServer(path) && !asker.contains(serverKey(path))) {
            asker.insert(serverKey(path), path);
            asked.append(path);
        }
    }
    const QSet<QString> answering = dragAnswers(asked);
    QStringList paths;
    QString away; // the first that did not answer
    for (const SearchResult& r : items) {
        const QString path = dragged(r);
        if (path.isEmpty())
            continue;
        bool answers = true;
        if (onServer(path)) {
            answers = answering.contains(asker.value(serverKey(path)));
            if (!answers && away.isEmpty())
                away = serverName(path);
        } else {
            answers = serverAnswers(path); // WSL: its state, without asking
        }
        if (answers)
            paths.append(path);
    }
    if (paths.isEmpty() && !away.isEmpty())
        flash(tr("连不上 %1（离线或不在同一网络）").arg(away));
    if (paths.isEmpty() || !m_window)
        return;
    // From the event loop, not from here: this is called by the row's own
    // signal handler, and the drag runs Windows' message loop until the
    // button is let go. Rows replaced meanwhile (the file moved, another
    // search, the launcher put away) delete that row under its handler, which
    // Qt ends the program for ("destroyed while one of its QML signal
    // handlers is in progress": three times in one user's log, website
    // feedback d2e51511). The button is still down when the loop comes to it.
    QMetaObject::invokeMethod(this, [this, paths] {
        if (!m_window || dragout::inProgress())
            return;
        const auto hwnd = reinterpret_cast<HWND>(m_window->winId());
        const DragPicture picture = dragPicture(paths, m_window->devicePixelRatio());
        dragout::drag(paths, hwnd, true, picture.image, picture.hotspot);
    }, Qt::QueuedConnection);
}

void Launcher::toggleSelected(int row)
{
    const SearchResult* r = m_results.at(row);
    if (!r || drawsSwitch(*r)) // a switch's row is acted on alone: Enter switches it
        return;
    m_selectingAll = false; // a choice of the user's own: no more rows are added to it
    QSet<QString> paths = m_results.selectedPaths();
    if (!paths.remove(r->path))
        paths.insert(r->path);
    m_results.setSelection(std::move(paths));
}

void Launcher::selectRange(int from, int to, bool add)
{
    m_selectingAll = false;
    QSet<QString> paths = add ? m_results.selectedPaths() : QSet<QString>();
    for (int row = std::max(0, std::min(from, to)); row <= std::max(from, to); ++row) {
        if (const SearchResult* r = m_results.at(row); r && !drawsSwitch(*r))
            paths.insert(r->path);
    }
    m_results.setSelection(std::move(paths));
}

void Launcher::clearSelection()
{
    m_selectingAll = false;
    m_results.setSelection({});
}

void Launcher::selectAllRows()
{
    if (m_results.count() == 0)
        return;
    m_selectingAll = true;
    continueSelectAll();
}

void Launcher::continueSelectAll()
{
    if (!m_selectingAll)
        return;
    if (!m_window || !m_window->isVisible()) {
        m_selectingAll = false; // put away meanwhile: what is picked stays, no more is fetched
        return;
    }
    QSet<QString> paths;
    for (int row = 0; row < m_results.count(); ++row) {
        if (const SearchResult* r = m_results.at(row); r && !drawsSwitch(*r))
            paths.insert(r->path);
    }
    m_results.setSelection(std::move(paths));
    if (searching())
        return; // a page on its way: taken when it is here (statusChanged)
    if (moreAvailable()) {
        loadMore();
        return;
    }
    m_selectingAll = false;
    // As many as are ever listed, and there are more: said, so that "all"
    // is not taken for every match.
    if (m_moreNames || m_moreContent)
        flash(tr("已选中前 %Ln 项；结果太多，缩小范围后再全选", nullptr, m_results.selectedCount()));
}

bool Launcher::canCutRow(int row) const
{
    const SearchResult* r = m_results.at(row);
    return r && recyclable(*r) && !r->isPlugin();
}

void Launcher::perform(const SearchResult& result, Action action, bool fileChecked, OpenSource source, QString program)
{
    if (action == RevealLocation) {
        if (!ResultModel::canReveal(result))
            return;
        action = Reveal;
    }
    const SearchResult r = result; // the model may change underneath us
    const bool fromSearch = source == OpenSource::Search;
    m_adminNote.reset(); // set below for the row being run, taken by remember()
    // A path found for a program's words (GitHub #344): Enter hands it over.
    if (fromSearch && action == Open && m_keyword && !m_keyword->suggest.isEmpty() && !r.isPlugin() && fileRow(r) && runWithPath(r))
        return;
    // A file or folder found for a command (commandFiles): Enter hands it over.
    if (const auto files = fromSearch && action == Open && fileRow(r) ? commandFiles() : std::nullopt) {
        const Favorite& command = files->command;
        remember(command.path, m_shownText);
        if (!command.runAsAdmin)
            emit launchingExternal();
        shell::runCustom(command.command, command.workingDirectory, r.path, reportFailure(command.name),
            {command.silent, command.runAsAdmin});
        emit dismissRequested();
        return;
    }
    if (!fileChecked)
        dropServerWait(); // a server still being waited for no longer matters
    if (r.isWindow()) {
        if (action == Open || action == Alternate) {
            switch (windowsearch::activate(r)) {
            case windowsearch::Activation::Switched:
                rememberWindow(r);
                emit dismissRequested();
                break;
            case windowsearch::Activation::Gone:
                flash(tr("窗口已关闭或内容已改变，请重新搜索"));
                break;
            case windowsearch::Activation::Refused:
                flash(tr("无法切换到此窗口，请从任务栏打开"));
                break;
            }
        } else if (action == CloseWindow) {
            if (windowsearch::closeWindow(r)) {
                flash(tr("已请求关闭“%1”").arg(r.name));
                if (m_scope == Apps && m_appsView == RunningApps)
                    QTimer::singleShot(180, this, &Launcher::runningTicked);
            } else {
                flash(tr("窗口已关闭或内容已改变，请重新搜索"));
            }
        } else if (action == CopyItem || action == CopyName || action == CopyPath) {
            copyText(r.name);
            flash(tr("已复制名称"));
        }
        return;
    }
    if (action == EditWebShortcuts) {
        emit webSettingsRequested();
        return;
    }
    if (action == AddFavorite || action == RemoveFavorite || action == FavoriteFolder || action == EditFavorite) {
        performFavorite(r, action);
        return;
    }
    if (action == BrowseFolder) {
        browseFolder(r);
        return;
    }
    if (r.clipId > 0) {
        performScreenshot(r, action);
        return;
    }
    if (action == PinPicture) {
        if (!r.isApp() && !r.isDir && m_pictureVerbs.pin) {
            emit pinRequested(r.path, false);
            emit dismissRequested();
        }
        return;
    }
    if (action == EditPicture) {
        if (!r.isApp() && !r.isDir && m_pictureVerbs.edit && isPinnablePicture(r.path)) {
            emit dismissRequested(); // first: the editing window takes the front
            emit editPictureRequested(r.path);
        }
        return;
    }
    if (r.isPlugin()) {
        performPlugin(r, action);
        return;
    }
    const bool trayProgram = r.inTray && r.isProgram() && !r.missing;
    if (action == Alternate && !trayProgram)
        action = Open; // Shift+Enter: plugin row's third action, or launch a new instance of a tray app (GitHub #859)
    // A favorite app uninstalled, a place gone with an update of Windows.
    if (r.missing && r.isApp() && (action == Open || action == RunAsAdmin || action == Reveal || action == CopyItem || action == Properties)) {
        flash(tr("“%1” 已不存在；右键可从收藏夹移除").arg(r.name));
        return;
    }
    if (r.isWeb()) {
        performWeb(r, action);
        return;
    }
    if (r.isPlace()) {
        performPlace(r, action == RunAsUser ? Open : action, fromSearch);
        return;
    }
    // 记住以管理员身份运行 (GitHub #313): Enter runs as it was last run from
    // here. remember() keeps which with the row. Not on the second pass for
    // a file checked meanwhile: `action` is already what it became.
    if (action == RunAsUser) {
        action = Open;
        if (canRememberAdmin(r))
            m_adminNote = false;
    } else if (action == RunAsAdmin && canRememberAdmin(r)) {
        m_adminNote = true;
    } else if (!fileChecked && action == Open && adminRemembered(r)) {
        action = RunAsAdmin;
    }
    if (r.isApp()) {
        performApp(r, action, fromSearch);
        return;
    }
    if (action == ExcludeFolder) {
        if (const QString folder = excludableFolder(r); !folder.isEmpty())
            excludeFolder(folder, {});
        return;
    }
    const bool needsFile
        = action == Open || action == Reveal || action == RunAsAdmin || action == Recycle
        || action == OpenTerminal || action == OpenTerminalAdmin || action == OpenWithProgram
        || action == Properties;
    const std::wstring sourcePath = r.path.toStdWString();
    const auto distro = unc::wslDistribution(sourcePath);
    if (needsFile && !distro.empty() && !fileChecked) {
        const QString key = pathtext::pathKey(r.path);
        if (m_wslOpening.contains(key))
            return;
        m_wslOpening.insert(key);
        // The user may just have started WSL elsewhere. Refresh and check the
        // actual file off the UI thread, including a slow first access to 9P.
        flash(tr("正在连接 WSL…"));
        std::thread([guard = QPointer(this), r, action, key, source, program] {
            const auto state = action == Recycle ? wsl::probe(r.path.toStdWString(), true)
                                                 : wsl::connectForOpen(r.path.toStdWString());
            const bool exists = state == wsl::State::Running && QFileInfo::exists(r.path);
            QMetaObject::invokeMethod(qApp, [guard, r, action, key, state, exists, source, program] {
                if (!guard)
                    return;
                guard->m_wslOpening.remove(key);
                if (state != wsl::State::Running) {
                    const std::wstring path = r.path.toStdWString();
                    const auto name = unc::wslDistribution(path);
                    guard->flash(state == wsl::State::Stopped && action == Recycle
                        ? tr("WSL：请先启动 %1，再重试；也可以在设置的“网络与 WSL”中启动")
                            .arg(QString::fromStdWString(std::wstring(name)))
                        : tr("暂时无法连接这个 WSL 发行版，请在终端检查后重试"));
                } else if (!exists) {
                    guard->flash(tr("“%1” 已不存在，或当前 Linux 用户没有访问权限").arg(r.name));
                } else {
                    guard->perform(r, action, true, source, program);
                }
            });
        }).detach();
        return;
    }
    const QString serverCheckPath = onServer(r.path) ? r.path : mappedNetworkPath(r.path);
    if (needsFile && !fileChecked && !serverCheckPath.isEmpty()) {
        // Never asked on the UI thread (GitHub #116, #627): an online server
        // answers in milliseconds, but one gone away holds Windows up for
        // half a minute (even seconds after it last answered), and a NAS just
        // started takes seconds. The probe and Windows at once; the action
        // once they answered.
        checkServersThen({serverCheckPath}, [this, r, action, source, serverCheckPath, program](const ServerFound& found) {
            switch (found.value(serverCheckPath, share::Reach::Unreachable)) {
            case share::Reach::There:
                perform(r, action, true, source, program);
                break;
            case share::Reach::Missing:
                forgetMissing(r, action);
                break;
            case share::Reach::ShareAway: // nothing forgotten: it comes back
            case share::Reach::NoService:
            case share::Reach::Unreachable:
                flash(whyNot({serverCheckPath}, found));
                break;
            }
        });
        return;
    }
    if (needsFile && r.offline && !distro.empty())
        m_index->shares().networkChanged(); // WSL answers again: its share is back
    if (action == SearchInFolder) {
        if (!r.isDir)
            return;
        // 内容 there, the box emptied for what to find in it.
        m_contentFolder = r.path;
        m_contentPick = {};
        m_results.setSelection({});
        if (!m_query.isEmpty()) {
            m_query.clear();
            updateQueryPrefix();
            emit queryChanged();
        }
        if (m_scope != Content) {
            setScope(Content);
        } else {
            refreshKeyHints();
            search();
        }
        emit scopeChanged(); // the placeholder names the folder
        emit folderChipsChanged();
        return;
    }
    if (needsFile && !fileChecked && !hiddenDriveWhileElevated(r.path) && !QFileInfo::exists(r.path)) {
        forgetMissing(r, action);
        return;
    }
    switch (action) {
    case OpenWithProgram:
        remember(r.path, m_shownText);
        emit launchingExternal();
        shell::openWith(program, r.path, reportFailure(QFileInfo(program).fileName()));
        if (fromSearch)
            markOpened(r);
        emit dismissRequested();
        break;
    case Open:
    case RunAsAdmin:
        remember(r.path, fromSearch ? m_shownText : QString());
        // Opened by typing in Explorer, a folder goes to that tab (GitHub #39).
        if (action == Open && r.where == SearchResult::Where::Line && r.line > 0 && !r.isDir)
            contentopen::open(r.path, r.line, reportFailure(r.name)); // at the matching line, in an editor that can
        else if (fromSearch && openTerminalTypedIn(r, action == RunAsAdmin))
            ; // a terminal's program, typed in a folder: opened there (GitHub #430)
        else if (action != Open || !r.isDir || !m_folderOpener || !m_folderOpener(r.path)) {
            if (action == Open && !r.isDir)
                emit launchingExternal();
            shell::open(r.path, action == RunAsAdmin, reportFailure(r.name));
        }
        if (fromSearch)
            markOpened(r);
        if (fromSearch && action == Open)
            leftToLook(); // back soon with the same words: tellPinHint
        emit dismissRequested();
        break;
    case Reveal:
        remember(r.path, m_shownText);
        if (!m_revealer || !m_revealer(r.path))
            shell::reveal(r.path);
        if (fromSearch)
            leftToLook(); // looking where each one is, too (GitHub #819)
        emit dismissRequested();
        break;
    case CopyPath:
        copyText(r.path);
        flash(tr("已复制路径"));
        break;
    case CopyName:
        copyText(r.name);
        flash(tr("已复制名称"));
        break;
    case CopyItem:
        copyFiles({r.path});
        flash(tr("已复制，可在资源管理器中粘贴"));
        break;
    case ForgetRecent:
        forgetRecent({r.path});
        break;
    case Recycle: {
        if (!isDeletablePath(r))
            break;
        recycleFiles({r.path}, [this, r](bool ok) { onRecycled(r, ok); });
        break;
    }
    case CutItem:
        if (!recyclable(r)) { // what cannot be moved away: a drive, a share's root, a file gone
            flash(tr("“%1”不能剪切").arg(r.name));
            break;
        }
        cutFiles({r.path});
        flash(tr("已剪切，在目标文件夹里粘贴就移过去"));
        break;
    case PasteInto:
        pasteInto(r);
        break;
    case Properties:
        openProperties({r.path}, r.name);
        break;
    case EditWebShortcuts:
    case AddFavorite:
    case RemoveFavorite:
    case OpenTerminal:
    case OpenTerminalAdmin: {
        const QString folder = r.isDir ? r.path : folderOf(r.path);
        const bool asAdmin = action == OpenTerminalAdmin;
        remember(r.path, m_shownText);
        if (!m_terminalOpener || !m_terminalOpener({m_terminal, {}, folder, asAdmin}))
            shell::openTerminalIn(m_terminal, m_terminalCommand, folder, reportFailure(r.name), asAdmin);
        emit dismissRequested();
        break;
    }
    case FavoriteFolder:
    case EditFavorite:
    case SystemMenu:
    case Rename:
    case SetAlias:
    case SetHotkey:
    case ExcludeFolder:
    case HideFrequentApp:
    case CloseWindow:
        break; // not for a file, or done above (SystemMenu: trigger; Rename, SetAlias, SetHotkey: Main.qml's box)
    }
}

// An installed app opens through the shell (shell:AppsFolder\<id>), as the
// Start menu opens it; its "location" is its program or install folder.
void Launcher::performApp(const SearchResult& app, Action action, bool fromSearch)
{
    switch (action) {
    case Open:
    case Alternate:
    case RunAsAdmin:
        if (action == RunAsAdmin && !app.elevatable) {
            flash(tr("“%1”不能以管理员身份运行").arg(app.name));
            return;
        }
        remember(app.path, fromSearch ? m_shownText : QString());
        if (app.inTray && action == Open && showTrayWindow(app)) { // before the launcher gives up the front
            emit dismissRequested();
            break;
        }
        // A terminal found while typing in a folder opens in that folder (terminalTypedIn).
        if (!fromSearch || !openTerminalTypedIn(app, action == RunAsAdmin)) {
            if (action != RunAsAdmin)
                emit launchingExternal();
            shell::launchApp(app.path, action == RunAsAdmin, reportFailure(app.name));
        }
        emit dismissRequested();
        break;
    case Reveal:
        if (app.target.isEmpty() || !QFileInfo::exists(app.target)) {
            flash(tr("“%1”没有可以打开的位置").arg(app.name));
            return;
        }
        remember(app.path, m_shownText);
        if (app.isPackagedApp()) {
            // Its install folder; the folder above it is not readable.
            if (!m_folderOpener || !m_folderOpener(app.target))
                shell::open(app.target);
        } else if (!m_revealer || !m_revealer(app.target)) {
            shell::reveal(app.target);
        }
        emit dismissRequested();
        break;
    case CopyItem:
        if (app.hasCopyableTarget() && QFileInfo::exists(app.target)) {
            shell::copyFiles({app.target});
            flash(tr("已复制，可在资源管理器中粘贴"));
            break;
        }
        [[fallthrough]]; // nothing to paste: copy where it is instead
    case CopyPath:
        copyText(app.target.isEmpty() ? app.path : app.target);
        flash(tr("已复制路径"));
        break;
    case CopyName:
        copyText(app.name);
        flash(tr("已复制名称"));
        break;
    case ForgetRecent:
        forgetRecent({app.path});
        break;
    case HideFrequentApp: {
        QStringList hidden = m_homeHidden;
        hidden.append(app.path);
        setHomeAppsHidden(hidden);
        flash(tr("常用应用里不再显示“%1”，可在设置里恢复").arg(app.name));
        break;
    }
    case Properties:
        if (app.target.isEmpty() || !QFileInfo::exists(app.target)) {
            flash(tr("“%1”没有可以查看的属性").arg(app.name));
            return;
        }
        openProperties({app.target}, app.name);
        break;
    case CloseWindow:
    case Recycle: // apps are uninstalled in Windows Settings
    case EditWebShortcuts:
    case AddFavorite:
    case RemoveFavorite:
    case FavoriteFolder:
    case EditFavorite:
    case SetHotkey:
    case OpenTerminal:
    case OpenTerminalAdmin:
        break;
    }
}

// A place in Windows opens by its command, with the user's normal rights
// (Settings and Control Panel ask for more themselves when they need it).
// It has no file of its own to reveal or copy: copying takes the command.
void Launcher::openOwnPlace(const QString& command)
{
    if (command == ws::kSettingsCommand)
        openSettings();
    else if (command.startsWith(ws::kPluginSettingsCommand))
        emit pluginSettingsRequested(command.mid(ws::kPluginSettingsCommand.size()));
    else
        emit settingsPlaceRequested(command);
}

void Launcher::performPlace(const SearchResult& place, Action action, bool fromSearch)
{
    if (fromSearch && !place.switchId.isEmpty() && performSwitch(place, action))
        return;
    const bool own = ws::isOwnCommand(place.target); // Win顺's settings, or a plugin's (GitHub #389, #390)
    const bool clipboard = place.target == ws::kClipboardCommand;
    if ((own || clipboard) && (action == Alternate || action == Reveal))
        action = Open; // where else would it go
    switch (action) {
    case Open:
    case RunAsAdmin:
        if (clipboard) {
            remember(place.path, fromSearch ? m_shownText : QString());
            emit clipboardRequested(); // App takes the box away first
            return;
        }
        if (place.target == ws::kRestartElevatedCommand) { // Win顺's own: nothing for the shell
            emit dismissRequested();
            emit elevatedRestartRequested();
            return;
        }
        if (place.target == ws::kEmptyRecycleBinCommand) { // Windows asks before deleting (GitHub #696)
            emit dismissRequested();
            shell::emptyRecycleBin([self = QPointer(this), name = place.name](const QString& problem) {
                if (problem.isEmpty())
                    return;
                QMetaObject::invokeMethod(QCoreApplication::instance(), [self, name, problem] {
                    if (self)
                        emit self->unseenNotice(name, problem);
                }, Qt::QueuedConnection);
            });
            return;
        }
        if (ws::isPowerCommand(place.target)) { // Win顺's own power/session commands (GitHub #428)
            const auto powerAction = power::parseAction(ws::powerCommandAction(place.target).toString());
            if (!powerAction) {
                flash(tr("暂不支持“%1”").arg(place.name));
                return;
            }
            if (ws::powerCommandNeedsConfirm(place.target) && !isPowerArmed(place.target)) {
                m_armedPowerCommand = place.target;
                m_armedPowerFlash = tr("再按一次 Enter 或再点一次确认%1 · Esc 取消").arg(place.name);
                m_armedPowerTimer.start(5s);
                flash(m_armedPowerFlash, 5s);
                refreshKeyHints();
                return;
            }
            disarmPower();
            emit dismissRequested();
            power::execute(*powerAction, [self = QPointer(this), name = place.name](const QString& error) {
                if (!error.isEmpty() && self)
                    emit self->openFailed(u"%1（%2）"_s.arg(name, error));
            });
            return;
        }
        remember(place.path, fromSearch ? m_shownText : QString());
        if (own) {
            openOwnPlace(place.target);
            emit dismissRequested();
            return;
        }
        if (place.isCommand() && keychord::isCommand(place.target)) // a shortcut: as administrator means nothing
            emit keysRequested(place.target, place.name);
        else if (place.isCommand() && isWebAddress(place.target)) // a web favorite: as its site's row opens
            openWebPage(place.target);
        else if (const bool runLine = runline::isPath(place.path); runLine || place.isCommand()) {
            const bool admin = place.runAsAdmin || action == RunAsAdmin;
            if (!admin)
                emit launchingExternal();
            if (runLine)
                shell::runLine(place.target, admin, reportFailure(place.name), place.workingDirectory);
            else
                shell::runCustom(place.target, place.workingDirectory, place.words, reportFailure(place.name), {place.silent, admin});
        } else
            shell::run(place.target, reportFailure(place.name));
        emit dismissRequested();
        break;
    case Reveal:
        flash(tr("“%1”没有可以打开的位置").arg(place.name));
        break;
    case CopyItem:
    case CopyPath:
        if (clipboard || place.target == ws::kRestartElevatedCommand || ws::isPowerCommand(place.target)) {
            flash(tr("“%1”没有可复制的命令").arg(place.name));
            break;
        }
        if (own) { // as a winshun:// link opens it (WinShunUri)
            copyText(u"winshun://"_s + place.target.mid(place.target.indexOf(u':') + 1));
            flash(tr("已复制链接"));
            break;
        }
        if (place.isCommand() && isWebAddress(place.target)) {
            copyText(place.target);
            flash(tr("已复制网址"));
            break;
        }
        if (place.isCommand() && keychord::isCommand(place.target)) {
            copyText(place.target.mid(keychord::kCommandPrefix.size()));
            flash(tr("已复制快捷键"));
            break;
        }
        copyText(place.target);
        flash(tr("已复制打开它的命令"));
        break;
    case CopyName:
        copyText(place.name);
        flash(tr("已复制名称"));
        break;
    case ForgetRecent:
        forgetRecent({place.path});
        break;
    case Recycle:
    case EditWebShortcuts:
    case AddFavorite:
    case RemoveFavorite:
    case FavoriteFolder:
    case EditFavorite:
    case SetHotkey:
    case OpenTerminal:
    case OpenTerminalAdmin:
    case SwitchOn:
    case SwitchOff:
    case Properties:
        break;
    }
}

bool Launcher::liveSwitch(const SearchResult& row) const
{
    return !row.switchId.isEmpty() && m_switches
        && m_switches->state(row.switchId).availability != SwitchState::Availability::Unsupported;
}

bool Launcher::drawsSwitch(const SearchResult& row) const
{
    if (!liveSwitch(row))
        return false;
    const auto availability = m_switches->state(row.switchId).availability;
    return availability == SwitchState::Availability::Ready || availability == SwitchState::Availability::Unknown;
}

bool Launcher::steppable(const SearchResult& row) const
{
    return row.switchId == u"volume" && drawsSwitch(row);
}

// A system switch's row: Enter (a click, a number key) switches it with the
// window left open, Ctrl+Enter opens its page. False: no backend for it yet,
// an ordinary place; likewise for copying and the like.
bool Launcher::performSwitch(const SearchResult& row, Action action)
{
    if (!liveSwitch(row))
        return false;
    SwitchIntent intent = row.intent;
    switch (action) {
    case Reveal:
        openSwitchPage(row);
        return true;
    case SwitchOn:
        intent = {SwitchIntent::Kind::On, 0};
        break;
    case SwitchOff:
        intent = {SwitchIntent::Kind::Off, 0};
        break;
    case Open:
    case RunAsAdmin: // no switch needs more rights
        break;
    default:
        return false;
    }
    const SwitchIntent resolved = m_switches->resolve(row.switchId, intent);
    switchOutcome(row, resolved, static_cast<int>(m_switches->apply(row.switchId, intent)));
    return true;
}

void Launcher::switchOutcome(const SearchResult& row, const SwitchIntent& resolved, int outcome)
{
    using Outcome = Switches::Outcome;
    switch (static_cast<Outcome>(outcome)) {
    case Outcome::OpenPage: // nothing to switch here (no device, not allowed): the page, as before
        openSwitchPage(row);
        return;
    case Outcome::NotRead:
        flash(tr("还没读到%1的状态").arg(row.name));
        break;
    case Outcome::Started:
        remember(row.path, m_shownText); // counted for the next search; the list on screen does not move
        if (!m_switchPageTold) { // who pressed Enter on 蓝牙 for its page, once
            m_switchPageTold = true;
            if (!m_stateFile.isEmpty())
                ini::Store::of(m_stateFile).setValue(u"Hints/SwitchPage"_s, true);
            flash(tr("要打开设置页：Ctrl+Enter"));
        }
        break;
    case Outcome::Already:
        flash(switchAlready(row, resolved));
        emit m_results.switchNudged(row.switchId);
        break;
    case Outcome::Waiting:
        m_switchWaiting.insert(row.switchId, row);
        break;
    case Outcome::Busy:
        break;
    }
    // The window stays and the keyboard with it: the words are selected, so that
    // what is typed next is the next command.
    emit selectionRequested(0, static_cast<int>(m_query.size()));
}

void Launcher::scheduleAwakeTick()
{
    m_awakeTick.stop();
    if (!m_switches)
        return;
    const SwitchState awake = m_switches->state(u"keep-awake");
    if (awake.on != SwitchState::Value::On || !awake.until.isValid())
        return;
    // The minutes left round up, so the text changes as the time left passes a whole minute.
    const qint64 left = QDateTime::currentDateTime().msecsTo(awake.until);
    if (left <= 0)
        return; // ending: the switch's own timer says so
    const qint64 untilNext = left % 60'000 == 0 ? 60'000 : left % 60'000;
    m_awakeTick.start(static_cast<int>(untilNext) + 100);
}

void Launcher::openSwitchPage(const SearchResult& row)
{
    const QString instead = m_switches ? m_switches->state(row.switchId).openInstead : QString();
    remember(row.path, m_shownText);
    shell::run(instead.isEmpty() ? row.target : instead, reportFailure(row.name));
    emit dismissRequested();
}

QString Launcher::switchAlready(const SearchResult& row, const SwitchIntent& resolved) const
{
    using Kind = SwitchIntent::Kind;
    if (resolved.kind == Kind::SetLevel || resolved.kind == Kind::LevelOnly)
        return tr("音量已经是 %1").arg(resolved.value);
    if (resolved.kind != Kind::On && resolved.kind != Kind::Off)
        return tr("%1已经是这样了").arg(row.name);
    const bool on = resolved.kind == Kind::On;
    const QString& id = row.switchId;
    if (id == u"theme")
        return on ? tr("已经是深色") : tr("已经是浅色");
    if (id == u"hidden-files")
        return on ? tr("已经显示隐藏的文件") : tr("已经不显示隐藏的文件");
    if (id == u"file-extensions")
        return on ? tr("已经显示文件扩展名") : tr("已经隐藏文件扩展名");
    if (id == u"volume")
        return on ? tr("声音已经是开的") : tr("已经静音");
    if (id == u"keep-awake")
        return on ? tr("保持唤醒已经开着") : tr("保持唤醒没有开着");
    return on ? tr("%1已经是开的").arg(row.name) : tr("%1已经是关的").arg(row.name);
}

// A web shortcut's site or search opens in the default browser, with the
// user's normal rights like everything else. Nothing of it is remembered:
// what one searches the web for stays out of the list of recent items.
void Launcher::performWeb(const SearchResult& web, Action action)
{
    switch (action) {
    case Open:
    case RunAsAdmin:
        openWebPage(web.target, web.suggestion);
        emit dismissRequested();
        break;
    case Reveal:
        flash(tr("“%1”没有可以打开的位置").arg(web.name));
        break;
    case CopyItem:
    case CopyPath:
        copyText(web.target);
        flash(tr("已复制网址"));
        break;
    case CopyName:
        copyText(web.name);
        flash(tr("已复制名称"));
        break;
    case ForgetRecent:
    case Recycle:
    case EditWebShortcuts: // see perform()
    case AddFavorite:
    case RemoveFavorite:
    case FavoriteFolder:
    case EditFavorite:
    case SetHotkey:
    case OpenTerminal:
    case OpenTerminalAdmin:
    case Properties:
        break;
    }
}

namespace {

// A site's row kept with the picture its user gave the site (网页搜索);
// without one, a web favorite shows the site's own.
void keepSiteIcon(Favorite& favorite, const SearchResult& row)
{
    if (!favorite.opensAddress() || !row.icon.startsWith(u"custom:"))
        return;
    const QString icon = u"data:image/png;base64,"_s + QString::fromLatin1(siteicons::customPng(row.icon.mid(7)).toBase64());
    if (!favoriteIconPng(icon).isEmpty())
        favorite.icon = icon;
}

} // namespace

// The favorites: a row in or out, the folder a file is in, or the row's
// favorite in the settings. The rows refresh on their own (setFavorites);
// the footer says what was done after that (a search clears it).
void Launcher::performFavorite(const SearchResult& result, Action action)
{
    if (!m_favorites)
        return;
    switch (action) {
    case AddFavorite:
        if (indexOfRow(m_favorites->items(), result) >= 0) {
            flash(tr("已在收藏夹里"));
        } else if (std::optional<Favorite> f = favoriteOf(result)) {
            keepSiteIcon(*f, result);
            const QString groupId = activeEmptyAddGroup();
            f->group = groupId;
            if (m_favorites->add(*f)) {
                flash(groupId.isEmpty() ? tr("已加入收藏夹") : tr("已加入“%1”").arg(m_favorites->groupName(groupId)));
                if (result.isWeb() && result.keyword.isEmpty()) // an address typed out: named by its page
                    webfavorites::nameByPage(m_favorites, f->path);
            } else {
                flash(tr("已在收藏夹里"));
            }
        }
        break;
    case RemoveFavorite:
        if (const qsizetype at = indexOfRow(m_favorites->items(), result); at >= 0) {
            const QString path = m_favorites->items()[at].path;
            if (m_favorites->remove(path))
                flash(tr("已从收藏夹移除"));
        }
        break;
    case FavoriteFolder: {
        Favorite f;
        f.kind = Favorite::Kind::Folder;
        f.path = result.isApp() || result.isDir ? QString() : folderOf(result.path);
        if (f.path.isEmpty())
            break;
        f.name = f.path.size() == 3 ? f.path : f.path.mid(f.path.lastIndexOf(u'\\') + 1);
        const QString groupId = activeEmptyAddGroup();
        f.group = groupId;
        if (m_favorites->add(f))
            flash(groupId.isEmpty() ? tr("已把“%1”加入收藏夹").arg(f.name) : tr("已把“%1”加入“%2”").arg(f.name, m_favorites->groupName(groupId)));
        else
            flash(tr("“%1”已在收藏夹里").arg(f.name));
        break;
    }
    case EditFavorite:
        if (const qsizetype at = indexOfRow(m_favorites->items(), result); at >= 0)
            emit favoriteSettingsRequested(m_favorites->items()[at].path);
        break;
    default:
        break;
    }
}

// Several selected results at once. Those an action does not apply to
// (running a folder as administrator, recycling an app) are left out.
void Launcher::performMany(const SearchResults& items, Action action, const ServerFound* found)
{
    if (!found)
        dropServerWait(); // a server still being waited for no longer matters
    if (action == Alternate)
        action = Open;
    if (action == RevealLocation)
        action = Reveal; // the selection's Reveal already skips rows without a location
    // Not for copying, as for one row: the files go to the clipboard as they
    // are, and Explorer finds out on pasting.
    if (!found && (action == Open || action == RunAsAdmin || action == Reveal || action == Recycle || action == Properties)) {
        // Files on servers asked about off the UI thread first, each server
        // once (see perform); the action once they answered.
        QStringList network;
        QSet<QString> seen;
        bool elsewhere = false; // some not on a server: what is done with them says so
        for (const SearchResult& r : items) {
            // What the action looks up for it: an app's target where that is
            // shown (its shortcut starts it as it is).
            const QString path = r.isPlugin() ? plugin::fileOf(r)
                : !r.isApp()                  ? r.path
                : (action == Reveal || action == Properties) ? r.target
                                              : QString();
            if (!onServer(path))
                elsewhere = true;
            else if (!seen.contains(path)) {
                seen.insert(path);
                network.append(path);
            }
        }
        if (!network.isEmpty()) {
            checkServersThen(network, [this, items, action, network, elsewhere](const ServerFound& found) {
                performMany(items, action, &found);
                // Why nothing was done, when it was all on servers; else what was done says so.
                const bool anyThere
                    = std::any_of(found.cbegin(), found.cend(), [](share::Reach r) { return r == share::Reach::There; });
                if (const QString why = whyNot(network, found); !anyThere && !elsewhere && !why.isEmpty())
                    flash(why);
            });
            return;
        }
    }
    // Files on SMB and WebDAV servers were looked up just now (`found`);
    // WSL's go by its state, unasked.
    const auto exists = [found](const QString& path) {
        if (onServer(path))
            return found && found->value(path, share::Reach::Unreachable) == share::Reach::There;
        return serverAnswers(path) && QFileInfo::exists(path);
    };
    if (action == AddFavorite && m_favorites) {
        const QString groupId = activeEmptyAddGroup();
        FavoriteList favorites;
        QStringList typedAddresses; // to be named by their pages once kept
        for (const SearchResult& r : items) {
            std::optional<Favorite> f = indexOfRow(m_favorites->items(), r) < 0 ? favoriteOf(r) : std::nullopt;
            if (!f || (f->opensAddress() && indexOfAddress(favorites, f->command) >= 0))
                continue;
            keepSiteIcon(*f, r);
            f->group = groupId;
            if (r.isWeb() && r.keyword.isEmpty())
                typedAddresses.append(f->path);
            favorites.append(std::move(*f));
        }
        const int added = m_favorites->addAll(favorites);
        for (const QString& path : std::as_const(typedAddresses))
            webfavorites::nameByPage(m_favorites, path);
        flash(added > 0
                ? (groupId.isEmpty() ? tr("已加入收藏夹 %Ln 项", nullptr, added)
                                     : tr("已加入“%1” %2 项").arg(m_favorites->groupName(groupId)).arg(added))
                : tr("选中的项目都已在收藏夹里"));
        return;
    }
    if (action == RemoveFavorite && m_favorites) {
        QStringList paths;
        for (const SearchResult& r : items) {
            if (const qsizetype at = indexOfRow(m_favorites->items(), r); at >= 0)
                paths.append(m_favorites->items()[at].path);
        }
        if (const int removed = m_favorites->removeAll(paths); removed > 0)
            flash(tr("已从收藏夹移除 %Ln 项", nullptr, removed));
        return;
    }
    switch (action) {
    case Open:
    case RunAsAdmin: {
        constexpr qsizetype kMaxBulkOpen = 20;
        if (items.size() > kMaxBulkOpen) {
            flash(tr("一次最多打开 %1 项，请减少选中数量").arg(kMaxBulkOpen));
            return;
        }
        const bool admin = action == RunAsAdmin;
        int started = 0;
        for (const SearchResult& r : items) {
            if (r.isWindow()) {
                if (!admin && windowsearch::activate(r) == windowsearch::Activation::Switched) {
                    rememberWindow(r);
                    ++started;
                }
                continue;
            }
            if (r.isPlugin()) { // its own default action (which may close the window itself)
                if (admin)
                    continue;
                performPlugin(r, Open);
                ++started;
                continue;
            }
            if (r.isWeb() || (r.isCommand() && isWebAddress(r.target))) {
                if (admin)
                    continue;
                openWebPage(r.target);
                ++started;
                continue; // a site's row is not remembered (see performWeb)
            }
            if (r.isPlace()) {
                if (admin || drawsSwitch(r) || ws::comesWithSwitches(r.target) || r.target == ws::kRestartElevatedCommand
                    || r.target == ws::kClipboardCommand)
                    continue; // switches, power/elevation actions, emptying the bin and the clipboard are never batch-opened
                if (ws::isOwnCommand(r.target)) // Win顺's own (GitHub #389, #390, #601): never the shell
                    openOwnPlace(r.target);
                else
                    shell::run(r.target, reportFailure(r.name));
            } else if (r.isApp()) {
                if (admin && !r.elevatable)
                    continue;
                if (!(r.inTray && !admin && showTrayWindow(r)))
                    shell::launchApp(r.path, admin, reportFailure(r.name));
            } else {
                if (!exists(r.path) || (admin && (r.isDir || !shell::canRunAsAdministrator(r.path))))
                    continue;
                shell::open(r.path, admin, reportFailure(r.name));
                markOpened(r);
            }
            remember(r.path, m_shownText);
            ++started;
        }
        if (started == 0) {
            flash(admin ? tr("选中的项目都不能以管理员身份运行") : tr("选中的项目都已不存在"));
            return;
        }
        emit dismissRequested();
        break;
    }
    case Reveal: {
        QStringList paths;
        int shown = 0;
        for (const SearchResult& r : items) {
            const QString place = r.isPlugin() ? plugin::fileOf(r) : r.isApp() ? r.target : r.path;
            if (r.isWindow() || r.isPlace() || place.isEmpty() || !exists(place))
                continue;
            remember(r.path, m_shownText);
            if (r.isPackagedApp())
                shell::open(place); // its install folder; the folder above it is not readable
            else
                paths.append(place);
            ++shown;
        }
        if (shown == 0) {
            flash(tr("选中的项目没有可以打开的位置"));
            return;
        }
        if (paths.size() != 1 || shown != 1 || !m_revealer || !m_revealer(paths.first()))
            shell::reveal(paths);
        emit dismissRequested();
        break;
    }
    case CopyItem: {
        QStringList files;
        for (const SearchResult& r : items) {
            const QString file = r.isPlugin() ? plugin::fileOf(r)
                : r.isApp()                   ? (r.hasCopyableTarget() ? r.target : QString())
                                              : r.path;
            if (!file.isEmpty() && (onServer(file) || exists(file))) // on a server: not asked (see above)
                files.append(file);
        }
        if (files.isEmpty()) {
            flash(tr("选中的项目没有可以复制的文件"));
            return;
        }
        copyFiles(files);
        flash(tr("已复制 %Ln 项，可在资源管理器中粘贴", nullptr, static_cast<int>(files.size())));
        break;
    }
    case CutItem: {
        // The files and folders among them that can be moved away, each once;
        // apps, settings and what is gone are left out. On a server: not
        // asked (as copying), the paste finds out.
        QStringList files;
        QSet<QString> seen;
        for (const SearchResult& r : items) {
            const QString key = pathtext::pathKey(r.path);
            if (!recyclable(r) || r.isPlugin() || seen.contains(key) || !(onServer(r.path) || exists(r.path)))
                continue;
            seen.insert(key);
            files.append(r.path);
        }
        if (files.isEmpty()) {
            flash(tr("选中的项目没有可以剪切的文件"));
            return;
        }
        cutFiles(files);
        flash(tr("已剪切 %Ln 项，在目标文件夹里粘贴就移过去", nullptr, static_cast<int>(files.size())));
        break;
    }
    case CopyPath: {
        QStringList paths;
        for (const SearchResult& r : items) {
            if (r.isWindow())
                paths.append(r.name);
            else if (const QString file = plugin::fileOf(r); !file.isEmpty())
                paths.append(file);
            else if (r.isPlugin())
                paths.append(r.plugin->copy.isEmpty() ? r.name : r.plugin->copy);
            else
                paths.append(r.isApp() && !r.target.isEmpty() ? r.target : r.path);
        }
        copyText(paths.join(u'\n'));
        flash(tr("已复制 %Ln 个路径", nullptr, static_cast<int>(paths.size())));
        break;
    }
    case CopyName: {
        QStringList names;
        for (const SearchResult& r : items)
            names.append(r.name);
        copyText(names.join(u'\n'));
        flash(tr("已复制 %Ln 个名称", nullptr, static_cast<int>(names.size())));
        break;
    }
    case ForgetRecent: {
        QStringList paths;
        for (const SearchResult& r : items) {
            if (r.recent)
                paths.append(r.path);
        }
        forgetRecent(paths);
        break;
    }
    case Recycle: {
        SearchResults files;
        QStringList paths;
        QSet<QString> seen;
        for (const SearchResult& r : items) {
            if (!isDeletablePath(r))
                continue;
            const QString key = pathtext::pathKey(r.path);
            if (seen.contains(key))
                continue;
            seen.insert(key);
            if (!exists(r.path)) {
                // Gone: out of the list. One on a server is not asked again
                // here (it may hold the window up): out when its server said
                // so; kept when it did not answer, or its share is away.
                if (!onServer(r.path))
                    forgetRecycled(r);
                else if (found && found->value(r.path, share::Reach::Unreachable) == share::Reach::Missing)
                    forgetRow(r);
                continue;
            }
            files.append(r);
            paths.append(r.path);
        }
        if (files.isEmpty()) {
            refreshStatus();
            flash(tr("选中的项目不能删除"));
            return;
        }
        recycleFiles(paths, [this, files](bool ok) { onRecycledMany(files, ok); });
        break;
    }
    case Properties: {
        QStringList paths;
        QSet<QString> seen;
        for (const SearchResult& r : items) {
            const QString path = propertiesPath(r);
            if (path.isEmpty())
                continue;
            const QString key = pathtext::pathKey(path);
            if (seen.contains(key) || !exists(path))
                continue;
            seen.insert(key);
            paths.append(path);
        }
        if (paths.isEmpty()) {
            flash(tr("选中的项目没有可以查看的属性"));
            return;
        }
        openProperties(paths);
        break;
    }
    case EditWebShortcuts:
        emit webSettingsRequested();
        break;
    }
}

void Launcher::chooseRow(int row)
{
    const SearchResult* r = m_results.at(row);
    const QString path = r ? r->path : QString();
    if (path == m_chosenPath)
        return;
    m_chosenPath = path;
    refreshKeyHints();
}

void Launcher::browseFolder(const SearchResult& folder)
{
    if (!navigation::canBrowseFolder(folder))
        return;
    const QString query = navigation::browseQuery(folder.path);
    // Where Ctrl+Backspace comes back to (stepOut, GitHub #361): these words,
    // in the scope under them (a prefix such as ":folder" sets its own again).
    // Typed in a folder's window (GitHub #454), the box goes on as a path
    // typed in full (setQuery drops the folder typed in); back out, it is
    // that window's folder again, searched as it was.
    const bool typedIn = typedInFolder();
    const FolderStep step {m_query, m_filePrefix ? m_filePrefix->scope : m_scope, folder.path,
        typedIn ? m_typingPrefix : QString(), typedIn && m_typingOnly, typedIn && m_typingLevel};
    const bool moved = query != m_query;
    if (m_scope != All)
        setScope(All);
    setQuery(query);
    if (moved)
        m_folderSteps.append(step);
    emit caretRequested(static_cast<int>(m_query.size()), false);
}

std::optional<Launcher::StepBack> Launcher::stepBack() const
{
    if (m_keyword || regexTerms() || typedInFolder() || m_scope == Content || m_scope == Apps)
        return std::nullopt;
    const pathtext::TypedPath typed = pathtext::splitTyped(m_query);
    if (typed.folder.isEmpty())
        return std::nullopt;
    if (typed.name.isEmpty() && !m_folderSteps.isEmpty() && pathtext::sameFolder(m_folderSteps.last().folder, typed.folder)) {
        const FolderStep& step = m_folderSteps.last();
        return StepBack {step.from, step.folder, step.scope != m_scope ? std::optional(step.scope) : std::nullopt, true};
    }    const std::optional<navigation::Up> up = navigation::upFrom(typed);
    if (!up)
        return std::nullopt;
    return StepBack {up->query, up->row, std::nullopt, false};
}

bool Launcher::stepOut()
{
    const std::optional<StepBack> out = stepBack();
    if (!out)
        return false;
    if (out->back) {
        const FolderStep step = m_folderSteps.takeLast();
        if (!step.typingPrefix.isEmpty()) { // back in the folder's window it was typed in (GitHub #454)
            m_typingPrefix = step.typingPrefix;
            m_typingFolder = pathtext::pathFromText(step.typingPrefix);
            m_typingOnly = step.typingOnly;
            m_typingLevel = step.typingLevel;
            emit typingFolderChanged();
        }
    }
    if (out->scope)
        setScope(*out->scope); // as it was, not remembered as chosen (chooseScope, GitHub #263)
    returnTo(out->query, out->row);
    return true;
}

void Launcher::returnTo(const QString& query, const QString& row)
{
    const QScopedValueRollback back(m_returnRow, row);
    setQuery(query);
    emit caretRequested(static_cast<int>(m_query.size()), false);
}

bool Launcher::autocomplete(int row)
{
    // GitHub #361: Tab right after a part of a name was typed in a path, its
    // rows not here yet: it waits for them (showRows), neither taking a
    // folder of the last query's rows for the completion nor the scopes.
    if (rowsComing() && completingPath()) {
        m_tabHeld = true;
        return true;
    }
    const navigation::TabAction action = tabAction(row);
    if (action == navigation::TabAction::BrowseFolder) {
        browseFolder(*m_results.at(row));
        return true;
    }
    if (action != navigation::TabAction::Complete)
        return false;
    const SearchResult* r = completionRow(row);
    // A site's suggestion: into the box after its keyword, to type on from.
    setQuery(r->suggestion ? r->keyword + u' ' + r->words : r->isWeb() ? r->keyword + u' ' : r->plugin->autocomplete);
    return true;
}

bool Launcher::clipboardHasText() const
{
    // Clipboard change signals are blocked app-wide. Ask Windows on demand
    // without opening the clipboard or making its owner render the text.
    return ::IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE;
}

QString Launcher::clipboardPasteText() const
{
    if (!clipboardHasText())
        return {};
    return normalizePastedQuery(QGuiApplication::clipboard()->text());
}

} // namespace ws
