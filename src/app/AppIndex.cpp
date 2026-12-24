// App's index: the folders in it, the service that reads the volumes, shares, where the index is kept.
#include "App.h"
#include "AppParts.h"
#include "UiLanguage.h"
#include "UiSize.h"
#include "AdminDialogHint.h"
#include "AdminTapHint.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"
#include "Backup.h"
#include "ClipBackupFiles.h"
#include "ScoopInstall.h"
#include "ServiceUpdate.h"
#include "Diagnostics.h"
#include "DisplayDiagnostics.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "HostedExplorer.h"
#include "IndexFolder.h"
#include "IndexService.h"
#include "Launcher.h"
#include "MovedPlugins.h"
#include "ProxyAddress.h"
#include "Secrets.h"
#include "ServiceVolumeAccess.h"
#include "SettingsEditor.h"
#include "SystemCatalog.h"
#include "PathText.h"
#include "Unc.h"
#include "UpdatePackage.h"
#include "WebDav.h"
#include "WinShunUri.h"
#include "platform/Credentials.h"
#include "platform/DisplaySetup.h"
#include "platform/SecuritySetup.h"
#include "platform/ExternalPreview.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Http.h"
#include "platform/IniStore.h"
#include "ActivityText.h"
#include "platform/Integrity.h"
#include "platform/MessageWindow.h"
#include "platform/Shell.h"
#include "platform/FolderViewHit.h"
#include "Version.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocale>
#include <QQuickWindow>
#include <QStorageInfo>

#include <windows.h>

#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

namespace {

// '/' separated and cleaned, as IndexService keeps it.
QString folderPath(const QString& path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path));
}

bool sameFolder(const QString& a, const QString& b)
{
    return folderPath(a).compare(folderPath(b), Qt::CaseInsensitive) == 0;
}

// "D:\" for "D:/...", else nothing.
QString driveRoot(const QString& folder)
{
    if (folder.size() < 3 || !folder[0].isLetter() || folder[1] != u':' || folder[2] != u'/')
        return {};
    return QDir::toNativeSeparators(folder.left(3));
}

UINT driveType(const QString& folder)
{
    const QString root = driveRoot(folder);
    return root.isEmpty() ? DRIVE_UNKNOWN : ::GetDriveTypeW(reinterpret_cast<LPCWSTR>(root.utf16()));
}

} // namespace

void App::refreshContentIndexStatus()
{
    if (!m_settingsEditor) {
        m_contentStatusTimer.stop();
        return;
    }
    QString status;
    QString tone = u"ok"_s;
    double progress = -1;
    if (m_settings.contentSearch && m_settings.contentIndex) {
        const ContentIndex::Stats stats = m_index->contentIndex()->stats();
        // This PC's files alone: the network locations' are told on their cards (GitHub #114).
        std::size_t remote = 0;
        for (const remotecontent::Indexer::Status& s : m_index->shareContent())
            remote += s.progress.indexed;
        const int files = static_cast<int>(stats.documents - std::min(remote, stats.documents));
        const ContentIndexer::Progress pass = m_index->contentIndexer()->progress();
        const auto number = [](std::size_t n) { return QLocale().toString(static_cast<qulonglong>(n)); };
        const bool reading = m_index->readingContent();
        if (m_settings.contentIndexPaused) {
            // What it read stays; 继续 goes on with the rest. What the pass cut
            // short had left (not known after a restart: none ran since).
            tone = u"idle"_s;
            status = tr("已暂停，已收录 %Ln 个文件", nullptr, files);
            if (pass.total > pass.done)
                status += tr("，还有 %1 个没读").arg(number(pass.total - pass.done));
        } else if (m_index->contentIndexer()->status().waitingForIdle) {
            // Built only while the computer is idle, and someone uses it: the
            // round waits, what it read is kept (ContentIndexer::setIdleOnly).
            tone = u"idle"_s;
            status = tr("已收录 %Ln 个文件，还有 %1 个等电脑空闲时读", nullptr, files)
                         .arg(number(pass.total - std::min(pass.done, pass.total)));
        } else if (reading) {
            tone = u"busy"_s;
            status = tr("正在建立索引… 已收录 %Ln 个文件", nullptr, files)
                + tr("，这一轮读到 %1 / %2").arg(number(pass.done), number(pass.total));
            if (pass.total > 0)
                progress = std::min(1.0, static_cast<double>(pass.done) / static_cast<double>(pass.total));
        } else if (files == 0 && m_index->contentDisks() == std::optional<std::size_t>(0)) {
            // No local disk or folder is in the index scope (all drives
            // unchecked, or folder-only walk mode with no folders chosen).
            tone = u"warn"_s;
            status = m_foldersInEffect
                ? tr("没有已收录的文件夹，先在“磁盘”里添加要索引的文件夹")
                : tr("没有已勾选的本机磁盘，先在“磁盘”里勾选要索引的磁盘");
        } else if (files == 0) {
            tone = u"idle"_s;
            status = tr("文件索引一建好，就开始建立");
        } else {
            status = tr("已收录 %Ln 个文件，占用 %1 磁盘空间", nullptr, files)
                         .arg(QLocale().formattedDataSize(static_cast<qint64>(stats.segmentBytes + stats.textBytes), 0,
                             QLocale::DataSizeTraditionalFormat));
        }
        if (stats.pending > 0 && !reading) {
            status += m_settings.contentIndexPaused ? tr("；%Ln 个文件有改动，继续后更新", nullptr, static_cast<int>(stats.pending))
                                                     : tr("；%Ln 个文件有改动，稍后更新", nullptr, static_cast<int>(stats.pending));
        }
    }
    m_settingsEditor->setContentIndexStatus(status, tone, progress);
}

void App::refreshShareStatuses()
{
    using State = ShareIndexer::State;
    std::vector<ShareIndexer::Status> statuses = m_index->shares().statuses();
    // A share read for the first time: told once it is, unless the settings,
    // where it was added, still show it.
    for (const ShareIndexer::Status& s : statuses) {
        const auto building = std::ranges::find(m_sharesBuilding, s.path);
        if (s.state == State::Building && building == m_sharesBuilding.end()) {
            m_sharesBuilding.push_back(s.path);
        } else if (s.state != State::Building && building != m_sharesBuilding.end()) {
            m_sharesBuilding.erase(building);
            const bool shown = m_settingsWindow && m_settingsWindow->isVisible();
            if (s.state == State::Online && !shown)
                m_messages->showNotification(tr("%1 可以搜索了").arg(QString::fromStdWString(s.name.empty() ? s.path : s.name)),
                    tr("已收录 %L1 项，之后有变化会自动更新。").arg(static_cast<qulonglong>(s.items)));
        }
    }
    if (m_settingsEditor) {
        m_settingsEditor->setShareStatuses(std::move(statuses));
        m_settingsEditor->setShareContentStatuses(m_index->shareContent()); // GitHub #114
    }
}

// Windows' own dialog for the user name and password of the server of
// `path`, then connecting with them in the background; asked again while
// they are wrong. The share is read again once connected.
void App::signInToServer(const QString& path, unsigned long error, const QString& user)
{
    const std::wstring host(unc::host(path.toStdWString()));
    if (host.empty())
        return;
    const HWND owner = m_settingsWindow ? reinterpret_cast<HWND>(m_settingsWindow->winId()) : nullptr;
    auto entered = std::make_shared<credentials::Entered>();
    const QString server = QString::fromStdWString(host);
    if (!credentials::prompt(owner, tr("连接到 %1").arg(server).toStdWString(),
            tr("输入 %1 上的账户（例如 NAS 的用户名）和密码。勾选“记住我的凭据”，资源管理器以后也不用再输入。")
                .arg(server)
                .toStdWString(),
            error, user.toStdWString(), *entered))
        return;
    std::thread([this, guard = QPointer<QObject>(this), path, entered] {
        const unsigned long result = credentials::connect(path.toStdWString(), *entered);
        // An http WebDAV server that takes the password in the clear alone,
        // which Windows does not send (BasicAuthLevel): Windows says the
        // folder is not there (67), whatever is typed; the server, asked,
        // wants a password (GitHub #114).
        const bool clear = result != NO_ERROR && webdav::httpSignInBlocked(path.toStdWString())
            && webdav::wantsClearPassword(path.toStdWString());
        QMetaObject::invokeMethod(qApp, [this, guard, path, entered, result, clear] {
            if (!guard)
                return;
            // Asked again, it would fail again, and say nothing of why.
            if (clear) {
                if (m_settingsEditor)
                    m_settingsEditor->setSignedIn(path, SettingsEditor::httpSignInText(true));
                return;
            }
            if (result == ERROR_LOGON_FAILURE || result == ERROR_INVALID_PASSWORD || result == ERROR_ACCOUNT_RESTRICTION) {
                signInToServer(path, result, QString::fromStdWString(entered->user)); // wrong: again, saying so
                return;
            }
            QString problem;
            if (result != NO_ERROR) {
                const share::Problem p = share::classify(result, true);
                problem = p == share::Problem::Offline ? tr("连不上 %1").arg(QString::fromStdWString(std::wstring(unc::host(path.toStdWString()))))
                    : p == share::Problem::GuestBlocked ? tr("这台服务器只允许来宾访问，Windows 不允许这样连接")
                    : p == share::Problem::NotFound     ? tr("服务器上没有这个共享文件夹")
                                                        : tr("没有连上（错误 %1）").arg(result);
            }
            if (m_settingsEditor)
                m_settingsEditor->setSignedIn(path, problem);
            if (result != NO_ERROR)
                return;
            // Every share on the server is worth trying again now.
            const std::wstring signedIn = path.toStdWString();
            for (const ShareIndexer::Status& s : m_index->shares().statuses()) {
                if (s.state == ShareIndexer::State::Problem && unc::sameHost(s.path, signedIn))
                    m_index->shares().verifyNow(s.path);
            }
        });
    }).detach();
}

QString App::startIndexFolder()
{
    const QString dataDir = folderPath(Settings::dataDir());
    const QString wanted = folderPath(m_settings.indexDir());
    m_indexFolder = m_settings.indexFolder;
    m_indexDir = dataDir;
    if (sameFolder(wanted, dataDir))
        return m_indexDir;
    const QString native = QDir::toNativeSeparators(wanted);
    // A disk that is not there today (not plugged in, not unlocked yet): the
    // default place for now, and the setting is kept for the next start.
    const auto later = [&] {
        m_indexFolderProblem
            = tr("%1 现在用不了，这次先把索引放在默认位置，下次启动 Win顺 时再试。").arg(native);
        return m_indexDir;
    };
    if (driveType(wanted) == DRIVE_NO_ROOT_DIR)
        return later();
    // A place that will not do (an external disk, say; set in the INI file):
    // back to the default one, setting and all.
    QString problem = indexFolderProblem(wanted);
    if (problem.isEmpty() && !indexfolder::onlyIndexFiles(wanted))
        problem = tr("那里已有别的文件");
    if (!problem.isEmpty()) {
        m_indexFolderProblem = tr("索引不能放在 %1：%2。已改回默认位置。").arg(native, problem);
        m_settings.indexFolder.clear();
        m_settings.save();
        m_indexFolder.clear();
        return m_indexDir;
    }
    if (!QDir().mkpath(wanted))
        return later();
    if (indexfolder::hasIndex(wanted) || !indexfolder::hasIndex(dataDir)) {
        indexfolder::remove(dataDir); // left from a start without that disk, or a move cut short
        m_indexDir = wanted;
    } else {
        // Still in the default place (the setting was changed while Win顺 was
        // not running): moved there once it runs.
        m_indexFolder.clear();
    }
    return m_indexDir;
}

void App::applyIndexFolder()
{
    // Not before the snapshot has been read (the worker would wait for the
    // move, and stopWorker() for the worker): stateChanged() comes then.
    // After a move, indexMoved() looks again.
    const IndexService::State state = m_index->state();
    if (state == IndexService::State::Idle || state == IndexService::State::Loading || m_index->moving()
        || m_settings.indexFolder == m_indexFolder)
        return;
    const QString to = folderPath(m_settings.indexDir());
    if (sameFolder(to, m_indexDir)) { // written another way, or back where the files stayed
        m_indexFolder = m_settings.indexFolder;
        m_indexFolderProblem.clear();
        refreshIndexFolder();
        return;
    }
    const QString native = QDir::toNativeSeparators(to);
    const bool toDefault = sameFolder(to, Settings::dataDir());
    QString problem = toDefault ? QString() : indexFolderProblem(to);
    if (problem.isEmpty() && !toDefault && !indexfolder::onlyIndexFiles(to))
        problem = tr("%1 里已有别的文件，请选择一个空文件夹").arg(native);
    if (problem.isEmpty()) {
        const auto needed = static_cast<qint64>(indexfolder::size(m_indexDir)) + (64ll << 20); // and room to grow
        const QStorageInfo disk(to.left(3));
        if (disk.isValid() && disk.bytesAvailable() < needed) {
            const auto size = [](qint64 bytes) {
                return QLocale().formattedDataSize(bytes, 0, QLocale::DataSizeTraditionalFormat);
            };
            problem = tr("%1 盘的剩余空间不够：索引需要 %2，只剩 %3")
                          .arg(to.left(1).toUpper(), size(needed), size(disk.bytesAvailable()));
        }
    }
    if (!problem.isEmpty()) {
        indexMoveFailed(m_settings.indexFolder, problem);
        return;
    }
    m_indexMoveFolder = m_settings.indexFolder;
    m_indexMoveDir = to;
    m_indexMoveMadeDir = !QFileInfo::exists(to);
    m_indexMoveProgress = 0;
    m_indexFolderProblem.clear();
    m_index->moveTo(to);
    refreshIndexFolder();
}

QString App::indexFolderProblem(const QString& folder) const
{
    // On a disk built into this computer: "D:/...".
    if (driveRoot(folder).isEmpty())
        return tr("%1 不在这台电脑的硬盘上").arg(QDir::toNativeSeparators(folder));
    const QString external = tr("U 盘、移动硬盘这类外接的磁盘拔下或弹出后就用不了索引了，请选择电脑内置的硬盘");
    switch (driveType(folder)) {
    case DRIVE_FIXED: // 移动硬盘 as well
    case DRIVE_REMOVABLE: // Windows To Go may report DRIVE_REMOVABLE for its system disk
        return indexfolder::onExternalDisk(folder) ? external : QString();
    case DRIVE_NO_ROOT_DIR:
        return tr("找不到 %1 盘").arg(folder.left(1).toUpper());
    case DRIVE_REMOTE:
        return tr("网络位置不能存放索引，请选择这台电脑硬盘上的文件夹");
    default:
        return tr("%1 盘不能存放索引，请选择这台电脑硬盘上的文件夹").arg(folder.left(1).toUpper());
    }
}

void App::indexMoved(int error)
{
    if (error == ERROR_CANCELLED)
        return; // Win顺 is closing
    if (error == 0) {
        const QString from = std::exchange(m_indexDir, m_indexMoveDir);
        m_indexFolder = m_indexMoveFolder;
        if (!sameFolder(from, Settings::dataDir()))
            QDir().rmdir(from); // a folder of its own, empty now
        refreshIndexFolder(true);
        if (!m_settingsWindow || !m_settingsWindow->isVisible()) {
            m_messages->showNotification(
                tr("索引已经移好"), tr("现在存放在 %1").arg(QDir::toNativeSeparators(m_indexDir)));
        }
    } else {
        if (m_indexMoveMadeDir)
            QDir().rmdir(m_indexMoveDir); // made for the move (and empty again)
        indexMoveFailed(m_indexMoveFolder,
            tr("没能把索引移到 %1：%2")
                .arg(QDir::toNativeSeparators(m_indexMoveDir), qt_error_string(error).trimmed()));
    }
    applyIndexFolder(); // the setting may have changed again meanwhile
}

// The files stay where they are, and so the setting goes back to that
// (unless it was changed again since `attempted`). Why is shown next to it
// in the settings window, or in a notification.
void App::indexMoveFailed(const QString& attempted, const QString& problem)
{
    m_indexFolderProblem = problem;
    if (m_settings.indexFolder == attempted) {
        m_settings.indexFolder = m_indexFolder;
        m_settings.save();
        m_indexOptionsApply.start(); // the folder left out of searches goes back too
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    }
    if (m_settingsWindow && m_settingsWindow->isVisible())
        refreshIndexFolder();
    else
        m_messages->showNotification(tr("索引没有移动"), problem);
}

void App::refreshIndexFolder(bool measure)
{
    if (!m_settingsEditor)
        return;
    if (measure) {
        m_indexBytes = indexfolder::size(m_indexDir);
        m_indexOnHardDisk = indexfolder::onSpinningDisk(m_indexDir) == true;
    }
    SettingsEditor::IndexFolderState state;
    state.folder = QDir::toNativeSeparators(m_indexDir);
    state.isDefault = m_settings.indexFolder.isEmpty();
    if (m_indexBytes > 0)
        state.size = QLocale().formattedDataSize(
            static_cast<qint64>(m_indexBytes), 0, QLocale::DataSizeTraditionalFormat);
    state.moveProgress = m_index->moving() ? m_indexMoveProgress : -1;
    state.problem = m_indexFolderProblem;
    if (m_indexOnHardDisk) // nothing to choose: a hint, not a warning (IndexService::prewarmSoon)
        state.note = tr("这是机械硬盘：文件名搜索不受影响；内容索引会在后台预读进内存，硬盘休眠后第一次内容搜索可能要等它转起来");
    m_settingsEditor->setIndexFolderState(state);
}

void App::applyIndexAccess()
{
    const bool elevated = integrity::processElevated();
    const bool wantElevated = m_settings.indexAccess == u"direct" && userIsAdministrator();
    autostart::setElevated(wantElevated);
    if (wantElevated && !elevated) {
        // Only an elevated process may register the task so: the copy started
        // as administrator does, as it starts. UAC asks once.
        restart({u"--settings"_s, u"--settings-at"_s, u"indexAccess"_s}, Elevation::Elevated);
        return;
    }
    reconcileAutostart(autostart::taskElevated()); // elevated, this copy may write either level
    if (!wantElevated && elevated) {
        restart({u"--settings"_s, u"--settings-at"_s, u"indexAccess"_s}, Elevation::Unelevated); // the user's normal rights, as the task has it now
        return;
    }
    // The same rights as before: the way to the volumes changes in place.
    AccessChoice choice = chooseVolumeAccess(m_settings.indexAccess);
    m_serviceWanted = choice.wantsService;
    m_serviceWhy = choice.why;
    m_serviceState = choice.state;
    const bool none = choice.access->kind() == ntfs::VolumeAccess::Kind::None;
    if (const auto service = std::dynamic_pointer_cast<ntfs::ServiceVolumeAccess>(choice.access))
        m_serviceVersionSeen = QString::fromStdWString(service->serviceVersion());
    m_index->setVolumeAccess(std::move(choice.access));
    m_serviceRetry.stop();
    if (m_serviceWanted) {
        if (none)
            startServiceRetry();
        else
            m_serviceRetry.start(kServiceRecheck);
    }
    applyIndexScope(false); // the user's own choice: the settings say what came of it
}

void App::startServiceRetry()
{
    m_serviceRetrySince.start();
    // Not installed or switched off: no hurry; Starting or booting: graduated retry.
    m_serviceRetry.start(ntfs::serviceRetryDelay(false, m_serviceState, 0ms));
}

void App::probeService()
{
    if (m_serviceProbing.exchange(true))
        return; // the last look is not back yet
    if (m_serviceProbe.joinable())
        m_serviceProbe.join(); // done: its outcome was handled (or dropped) on this thread
    // Not on the GUI thread: connecting waits for an instance of the pipe
    // (2 s at most) when every one is taken.
    m_serviceProbe = std::jthread([this] {
        ntfs::ServiceVolumeAccess::start(); // stopped meanwhile (updated, or by hand)
        auto service = std::make_shared<ntfs::ServiceVolumeAccess>();
        const ntfs::ServiceState state = ntfs::ServiceVolumeAccess::state(); // looked at each time: it may be installed or started meanwhile
        const bool reached = !serviceAbsent(state) && service->probe();
        QMetaObject::invokeMethod(
            this, [this, service = std::move(service), reached, state] { serviceProbed(service, reached, state); },
            Qt::QueuedConnection);
    });
}

void App::serviceProbed(std::shared_ptr<ntfs::ServiceVolumeAccess> service, bool reached, ntfs::ServiceState state)
{
    m_serviceProbing = false;
    m_serviceState = state;
    if (!m_serviceWanted || !m_index)
        return;
    if (reached) {
        m_serviceVersionSeen = QString::fromStdWString(service->serviceVersion()); // a restarted (updated) one too
        // Not in use yet (it came up after us), or in use but failing of late
        // (away for a while: its journals were given up, those volumes
        // walked): taken from now on, the walked volumes read from their MFT.
        const auto inUse = std::dynamic_pointer_cast<ntfs::ServiceVolumeAccess>(m_index->volumeAccess());
        if (!inUse || !inUse->lastError().empty()) {
            qWarning("WinShun: the index service (%ls) is used from now on", service->serviceVersion().c_str());
            m_index->setVolumeAccess(service);
        }
        m_serviceWhy.clear();
    } else {
        m_serviceWhy = serviceAbsent(state) ? kServiceNotRunning : QString::fromStdWString(service->lastError());
        // Uninstalled or disabled while in use (GitHub #52): given up, so
        // that the chosen folders take over where they would. With whole
        // disks the failing service stays, as before: those are walked.
        if (serviceLongAbsent(state) && m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::Service
            && foldersInEffect(true)) {
            qWarning("WinShun: the index service is gone (%s): only the chosen folders from now on",
                ntfs::ServiceVolumeAccess::stateName(state));
            m_index->setVolumeAccess(std::make_shared<ntfs::NoVolumeAccess>());
        }
    }
    const bool healthy = reached && m_index->volumeAccessKind() != ntfs::VolumeAccess::Kind::None;
    const auto elapsed = m_serviceRetrySince.isValid()
        ? std::chrono::milliseconds(m_serviceRetrySince.elapsed())
        : std::chrono::milliseconds::max();
    m_serviceRetry.start(ntfs::serviceRetryDelay(healthy, state, elapsed));
    applyIndexScope(true);
    if (reached)
        serviceUpdateHint();
}

bool App::serviceUpdateDue() const
{
    if (m_serviceVersionSeen.isEmpty())
        return false;
    const QString appDir = QCoreApplication::applicationDirPath();
    serviceupdate::Facts f;
    f.portable = !Settings::portableFolder().isEmpty();
    f.installable = userIsAdministrator() && QFile::exists(appDir + u"/WinShunService.exe"_s);
    if (f.portable && f.installable) { // the SCM asked only when it can matter
        const std::wstring from = ntfs::ServiceVolumeAccess::installedFrom();
        f.ownCopy = !from.empty() && scoop::sameCopy(QString::fromStdWString(from), appDir + u"/WinShun.exe"_s);
    }
    f.serviceVersion = m_serviceVersionSeen;
    f.appVersion = QStringLiteral(WINSHUN_VERSION);
    return serviceupdate::due(f);
}

// Said once a version, the first time this copy finds its own service older
// (after an in-app update, a new zip, scoop update): a click opens the row and
// starts the update there (UAC asks once), so nobody has to know to look.
void App::serviceUpdateHint()
{
    const QString version = QStringLiteral(WINSHUN_VERSION);
    if (m_serviceUpdateHintShown || m_serviceBusy || m_settings.serviceUpdateHinted == version || !serviceUpdateDue())
        return;
    m_serviceUpdateHintShown = true;
    m_settings.serviceUpdateHinted = version;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    if (m_backup)
        m_backup->soon();
    qWarning().noquote() << u"The index service (%1) is older than this Win顺 (%2), which installed it: offered to update it"_s.arg(
        m_serviceVersionSeen, version);
    m_messages->showNotification(tr("索引服务可以更新了"),
        tr("索引服务还是 %1 版，比这份 Win顺 旧。点这里更新，Windows 会请你确认一次。").arg(m_serviceVersionSeen), [this] {
            showSettings([this](QQuickWindow* window) {
                refreshIndexAccess(); // a window made just now knows nothing yet of this copy
                QMetaObject::invokeMethod(window, "showPlace", Q_ARG(QVariant, QVariant(u"indexService"_s)));
            });
            if (serviceUpdateDue())
                installIndexService(true);
        });
}

// Windows has no graphics driver here (Microsoft Basic Display Adapter, a
// virtual machine): every window is drawn by the processor, which on a weak
// one makes Win顺 slow and the fan loud. Not something Win顺 can mend, so it is
// said: in the log and the journal each run, in a notification once ever (if
// the tray icon is there to show it, else tried again the next run).
void App::noGraphicsDriverHint()
{
    if (!diagnostics::noGraphicsDriver())
        return;
    diagnostics::record(u"no-graphics-driver"_s);
    qWarning().noquote() << u"Windows has no graphics driver on this PC: the windows are drawn by the processor"_s;
    if (m_settings.noGraphicsDriverHinted || !m_messages || !m_messages->trayVisible())
        return;
    m_settings.noGraphicsDriverHinted = true;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    if (m_backup)
        m_backup->soon();
    m_messages->showNotification(tr("这台电脑没有装显卡驱动"),
        tr("界面只能由处理器来画，Win顺 可能卡顿、处理器占用偏高。装上显卡驱动后会顺畅很多；在虚拟机里可以忽略。"));
}

bool App::foldersInEffect(bool walked) const
{
    return m_settings.foldersInEffect(walked, integrity::processElevated(), m_serviceWanted, m_serviceState);
}

void App::applyIndexScope(bool told)
{
    const bool folders = foldersInEffect(m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None);
    if (folders != m_foldersInEffect) {
        if (told)
            m_messages->showNotification(tr("索引范围"), folders ? tr("索引服务不可用：改为只索引选中的文件夹（可在设置里改）")
                                                                  : tr("索引服务可用了：改为索引整个磁盘"));
        m_foldersInEffect = folders;
        if (folders)
            takeDefaultIndexFolders();
        m_index->setScope(folders ? std::optional(m_settings.indexFolderPaths()) : std::nullopt);
        tellLauncherFolders();
    }
    refreshIndexAccess();
    refreshFolderStatuses();
}

void App::takeDefaultIndexFolders()
{
    if (!m_settings.chooseDefaultIndexFolders())
        return;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not drop the flag with its next change
    if (m_backup)
        m_backup->soon();
}

void App::tellLauncherFolders()
{
    if (!m_launcher)
        return;
    QStringList chosen;
    for (const std::wstring& path : m_settings.indexFolderPaths())
        chosen.push_back(QString::fromStdWString(path));
    m_launcher->setChosenFolders(m_foldersInEffect, chosen, m_settings.folderHintDismissed);
    m_launcher->setExcludedFolders(m_settings.excludedPaths, m_settings.excludedNames, m_settings.everythingCompat,
        m_settings.selectedDrives, m_settings.unindexedFolders());
}

void App::addFolderFromLauncher(const QString& path)
{
    QString problem;
    bool added = false;
    if (m_settingsEditor) { // open: its copy of the settings is the one to change
        problem = m_settingsEditor->addFolder(path);
        added = problem.isEmpty();
    } else {
        problem = SettingsEditor::addFolderTo(m_settings, path, added);
        if (added) {
            m_settings.save();
            applySettings(false);
            m_backup->soon();
        }
    }
    if (added) {
        m_launcher->flash(tr("已加入索引，几秒后就能直接搜到"));
    } else if (!problem.isEmpty()) {
        m_messages->showNotification(tr("没能加入索引"), problem);
    }
}

void App::excludeFolderFromLauncher(const QString& folder, const QString& replacing)
{
    QString problem;
    if (m_settingsEditor) { // open: its copy of the settings is the one to change
        if (!replacing.isEmpty())
            m_settingsEditor->removeExcludedFolder(replacing);
        problem = m_settingsEditor->addExcludedPath(folder);
    } else {
        bool added = false;
        const bool removed = !replacing.isEmpty() && SettingsEditor::removeExcludedPathFrom(m_settings, replacing);
        problem = SettingsEditor::addExcludedPathTo(m_settings, folder, added);
        if (added || removed) {
            m_settings.save();
            applySettings(false);
            m_backup->soon();
        }
    }
    if (!problem.isEmpty())
        m_messages->showNotification(tr("没能排除这个文件夹"), problem);
}

void App::restoreFolderFromLauncher(const QString& folder)
{
    if (m_settingsEditor) {
        m_settingsEditor->removeExcludedFolder(folder);
    } else if (SettingsEditor::removeExcludedPathFrom(m_settings, folder)) {
        m_settings.save();
        applySettings(false);
        m_backup->soon();
    }
}

void App::refreshFolderStatuses()
{
    if (m_settingsEditor)
        m_settingsEditor->setFolderStatuses(m_index->folderStatuses());
    refreshIdleFolders();
}

// Which of 优先显示的文件夹, and of those 最近修改 is listed from, the index does
// not hold, for the settings to say: such a one does nothing. Not known while
// the index is being read or made.
void App::refreshIdleFolders()
{
    if (!m_settingsEditor)
        return;
    QStringList preferred;
    QStringList newest;
    if (!(m_settings.preferredFolders.isEmpty() && m_settings.newestFolders.isEmpty())
        && m_index->state() == IndexService::State::Ready) {
        const auto index = m_index->index();
        const auto lock = index->tryReadLock(); // never wait for a writer on the GUI thread
        if (!lock.owns_lock())
            return;
        const auto held = [&index](const QString& folder) {
            std::wstring path = pathtext::pathFromText(folder).toStdWString();
            if (const std::wstring share = path.size() >= 2 && path[1] == L':' ? unc::fromMappedDrive(path.substr(0, 2)) : std::wstring();
                !share.empty())
                path.replace(0, 2, share); // as the search takes it (GitHub #141)
            return index->findPath(path) != kNoEntry;
        };
        std::ranges::remove_copy_if(m_settings.preferredFolders, std::back_inserter(preferred), held);
        std::ranges::remove_copy_if(m_settings.newestFolders, std::back_inserter(newest), held);
    }
    m_settingsEditor->setIdleFolders(preferred, newest);
}

QString App::serviceProblem(ntfs::ServiceState state) const
{
    // What is indexed meanwhile (GitHub #52): the chosen folders, or every disk, walked.
    const bool folders = m_foldersInEffect;
    const QString appDir = QCoreApplication::applicationDirPath();
    const bool portable = !Settings::portableFolder().isEmpty();
    const bool shipped = QFile::exists(appDir + u"/WinShunService.exe"_s);
    const bool allUsers = update::installKind(appDir, portable) == update::Kind::AllUsers;
    const bool installed = state != ntfs::ServiceState::NotInstalled && state != ntfs::ServiceState::Unknown;
    const bool registeredMissing = installed && state != ntfs::ServiceState::Running
        && ntfs::ServiceVolumeAccess::registeredBinaryMissing();
    if (ntfs::ServiceVolumeAccess::isBinaryMissing(
            installed, state == ntfs::ServiceState::Running, registeredMissing, shipped, allUsers)) {
        return folders ? tr("缺少 WinShunService.exe（可能被安全软件误报隔离），现在只索引你选的文件夹。")
                       : tr("缺少 WinShunService.exe（可能被安全软件误报隔离），现在按文件夹遍历整个磁盘。");
    }
    switch (state) {
    case ntfs::ServiceState::NotInstalled:
        // An account that cannot install it is not told to (GitHub #52).
        if (!userIsAdministrator())
            return folders ? tr("你在这台电脑上没有管理员权限，装不了索引服务。Win顺 会索引你选的文件夹，并定时核对。")
                           : tr("你在这台电脑上没有管理员权限，装不了索引服务。现在按文件夹遍历整个磁盘。");
        return folders ? tr("没有安装索引服务，现在只索引你选的文件夹。装上服务可以索引整个磁盘，更快。")
                       : tr("没有安装索引服务，现在按文件夹遍历整个磁盘。装上服务可以更快。");
    case ntfs::ServiceState::Disabled:
        return folders ? tr("索引服务被停用了，现在只索引你选的文件夹。") : tr("索引服务被停用了，现在按文件夹遍历整个磁盘。");
    case ntfs::ServiceState::Stopped:
        return folders ? tr("索引服务没有运行，现在只索引你选的文件夹。") : tr("索引服务没有运行，现在按文件夹遍历整个磁盘。");
    case ntfs::ServiceState::Starting:
        return tr("正在等索引服务启动…");
    case ntfs::ServiceState::Unknown:
    case ntfs::ServiceState::Running:
        break;
    }
    if (m_serviceProbing)
        return tr("正在等索引服务启动…");
    if (m_serviceWhy.contains(u"another version") || m_serviceWhy.contains(u"run the installer again"))
        return tr("索引服务的版本和 Win顺 不配，请重新运行安装程序");
    if (m_serviceWhy.contains(u"not running"))
        return folders ? tr("索引服务没有运行，现在只索引你选的文件夹。") : tr("索引服务没有运行，现在按文件夹遍历整个磁盘。");
    return folders ? tr("索引服务在运行，但连不上（%1），现在只索引你选的文件夹。").arg(m_serviceWhy)
                   : tr("索引服务在运行，但连不上（%1），现在按文件夹遍历。").arg(m_serviceWhy);
}

void App::refreshIndexAccess()
{
    if (!m_settingsEditor)
        return;
    SettingsEditor::IndexAccessState state;
    const ntfs::VolumeAccess::Kind kind = m_index->volumeAccessKind();
    // Query the SCM once for both installed status and live state so the row
    // stays accurate even in direct/walk mode or after an external change.
    const ntfs::ServiceState scmState = ntfs::ServiceVolumeAccess::state();
    // If the service came up externally while we were waiting on the slow retry,
    // probe it right away (one-way transition from absent -> running).
    if (scmState == ntfs::ServiceState::Running && m_serviceWanted && kind == ntfs::VolumeAccess::Kind::None
        && !m_serviceProbing && serviceAbsent(m_serviceState)) {
        m_serviceState = scmState;
        probeService();
    }
    const QString appDir = QCoreApplication::applicationDirPath();
    state.elevated = integrity::processElevated();
    state.administrator = userIsAdministrator();
    state.portable = !Settings::portableFolder().isEmpty();
    state.serviceInstalled = scmState != ntfs::ServiceState::NotInstalled && scmState != ntfs::ServiceState::Unknown;
    state.serviceShipped = QFile::exists(appDir + u"/WinShunService.exe"_s);
    state.serviceState = QString::fromLatin1(ntfs::ServiceVolumeAccess::stateName(scmState));
    state.serviceInstallable = state.administrator;
    const bool allUsersInstall = update::installKind(appDir, state.portable) == update::Kind::AllUsers;
    const bool registeredMissing = state.serviceInstalled && scmState != ntfs::ServiceState::Running
        && ntfs::ServiceVolumeAccess::registeredBinaryMissing();
    state.serviceBinaryMissing = ntfs::ServiceVolumeAccess::isBinaryMissing(
        state.serviceInstalled, scmState == ntfs::ServiceState::Running, registeredMissing, state.serviceShipped,
        allUsersInstall);
    // An older portable copy may have registered the service from a
    // user-writable folder, where a non-administrator could replace it and run
    // as SYSTEM (a local privilege escalation). The settings offer to repair it
    // (reinstall, which now copies into a protected folder).
    state.serviceUnsafeLocation
        = state.serviceInstalled && !state.serviceBinaryMissing && ntfs::ServiceVolumeAccess::registeredInUnsafeLocation();
    state.serviceUnreachable = state.serviceInstalled && scmState == ntfs::ServiceState::Running
        && m_serviceWanted && kind == ntfs::VolumeAccess::Kind::None && !m_serviceProbing && !m_serviceWhy.isEmpty();
    state.serviceBusy = m_serviceBusy;
    state.serviceMessage = m_serviceMessage;
    state.serviceUpdate = state.serviceInstalled && !state.serviceUnsafeLocation && serviceUpdateDue();
    const auto activeService = kind == ntfs::VolumeAccess::Kind::Service
        ? std::dynamic_pointer_cast<ntfs::ServiceVolumeAccess>(m_index->volumeAccess())
        : nullptr;
    const QString version = !m_serviceVersionSeen.isEmpty() ? m_serviceVersionSeen
        : activeService                                     ? QString::fromStdWString(activeService->serviceVersion())
                                                            : QString();
    state.serviceVersion = state.serviceInstalled ? version : QString();
    switch (kind) {
    case ntfs::VolumeAccess::Kind::Direct:
        state.effective = u"direct"_s;
        state.status = tr("现在：以管理员身份直接读取磁盘的主文件表和变更日志");
        break;
    case ntfs::VolumeAccess::Kind::Service: {
        state.effective = u"service"_s;
        state.status = version.isEmpty() ? tr("现在：通过索引服务读取磁盘的主文件表和变更日志")
                                         : tr("现在：通过索引服务读取磁盘的主文件表和变更日志（服务版本 %1）").arg(version);
        break;
    }
    case ntfs::VolumeAccess::Kind::None:
        state.effective = u"walk"_s;
        state.status = m_serviceWanted ? tr("现在：%1").arg(serviceProblem(scmState))
            : m_foldersInEffect        ? tr("现在：按文件夹遍历，只索引你选的文件夹")
                                       : tr("现在：按文件夹遍历，不读取主文件表");
        break;
    }
    // 索引哪些地方 (GitHub #52): with the disks read whole, the chosen folders
    // cannot be; nor while the index service is on its way (Settings::foldersInEffect).
    const bool serviceOnItsWay
        = kind == ntfs::VolumeAccess::Kind::None && m_serviceWanted && !serviceLongAbsent(scmState);
    state.foldersInEffect = m_foldersInEffect;
    state.foldersPossible = kind == ntfs::VolumeAccess::Kind::None && !serviceOnItsWay;
    state.scopeStatus = m_foldersInEffect                ? tr("现在：只索引选中的文件夹")
        : kind == ntfs::VolumeAccess::Kind::Service      ? tr("现在：索引整个磁盘。使用索引服务时总是索引整个磁盘")
        : kind == ntfs::VolumeAccess::Kind::Direct       ? tr("现在：索引整个磁盘。管理员直读时总是索引整个磁盘")
        : serviceOnItsWay ? tr("现在：索引整个磁盘。装了索引服务、没有停用它时总是索引整个磁盘，它暂时没在运行也一样")
                          : tr("现在：索引整个磁盘");
    // The third choice greyed: what to change for it to be there.
    if (!state.foldersPossible)
        state.scopeStatus += u'\n' + tr("要只索引选中的文件夹：把“磁盘”页的“索引方式”改为“遍历”");
    QStringList notes;
    if (m_settings.indexAccess == u"direct" && !state.elevated) {
        notes << (state.administrator ? tr("“管理员直读”要以管理员身份运行；这次是以普通权限启动的，点“以管理员身份重新启动”。")
                                      : tr("这个账户不是管理员，“管理员直读”在这里没有意义，请改选别的方式。"));
    }
    if (m_accessTakenFromTask)
        notes << tr("升级前开机自启是以管理员身份运行的，所以记成了“管理员直读”；改选别的方式，开机自启就改用普通权限。");
    if (const std::optional<bool> task = autostart::taskElevated(); task && *task != autostart::elevated()) {
        // Written by the elevated copy only (reconcileAutostart).
        notes << (*task ? tr("开机自启的任务还在以管理员身份启动 Win顺：下次登录由它启动时会改成普通权限。")
                        : tr("开机自启的任务还在以普通权限启动 Win顺：以管理员身份重新启动后会改过来。"));
    }
    state.note = notes.join(u'\n');
    m_settingsEditor->setIndexAccessState(state);
    refreshDoubleTapNote(); // the same service makes the double tap heard everywhere
}

void App::installIndexService(bool install)
{
    if (m_serviceBusy)
        return;
    // A Scoop copy is registered through its "current" (the service records where it was installed from).
    const QString exe = scoop::stablePath(QCoreApplication::applicationDirPath() + u"/WinShunService.exe"_s);
    if (!QFile::exists(exe)) {
        m_serviceMessage = tr("Win顺 旁边没有 WinShunService.exe（可能被安全软件误报隔离）");
        refreshIndexAccess();
        return;
    }
    enum class ServiceAction { Install, Update, Repair, Enable, Start, Uninstall };
    ServiceAction action = ServiceAction::Uninstall;
    if (install) {
        const ntfs::ServiceState scmState = ntfs::ServiceVolumeAccess::state();
        const bool installed = scmState != ntfs::ServiceState::NotInstalled && scmState != ntfs::ServiceState::Unknown;
        const bool missing = installed && scmState != ntfs::ServiceState::Running
            && ntfs::ServiceVolumeAccess::registeredBinaryMissing();
        const bool unsafe = installed && !missing && ntfs::ServiceVolumeAccess::registeredInUnsafeLocation();
        const bool unreachable = installed && scmState == ntfs::ServiceState::Running
            && m_serviceWanted && m_index && m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None
            && !m_serviceWhy.isEmpty();
        if (missing || unsafe || unreachable)
            action = ServiceAction::Repair;
        else if (installed && scmState == ntfs::ServiceState::Disabled)
            action = ServiceAction::Enable;
        else if (installed && scmState == ntfs::ServiceState::Stopped)
            action = ServiceAction::Start;
        else if (serviceUpdateDue())
            action = ServiceAction::Update;
        else
            action = ServiceAction::Install;
    }
    m_serviceBusy = true;
    // Over an existing service, --install upgrades, repairs, re-enables and
    // starts it in place (stops it, copies the executable into the protected
    // folder if needed, sets it to start on demand, and starts it).
    switch (action) {
    case ServiceAction::Update:
        m_serviceMessage = tr("正在更新索引服务…");
        break;
    case ServiceAction::Repair:
        m_serviceMessage = tr("正在修复索引服务…");
        break;
    case ServiceAction::Enable:
        m_serviceMessage = tr("正在启用并启动索引服务…");
        break;
    case ServiceAction::Start:
        m_serviceMessage = tr("正在启动索引服务…");
        break;
    case ServiceAction::Install:
        m_serviceMessage = tr("正在安装索引服务…");
        break;
    case ServiceAction::Uninstall:
        m_serviceMessage = tr("正在卸载索引服务…");
        break;
    }
    refreshIndexAccess();
    // Registered from where this copy is: moved, it has to be installed again.
    // SW_HIDE: WinShunService.exe is a console binary, so hide its window and
    // surface any failure here (and in service.log) instead of flashing stderr.
    const bool portable = !Settings::portableFolder().isEmpty();
    shell::runElevated(
        exe.toStdWString(), install ? L"--install" : L"--uninstall",
        [this, install, action, portable](std::optional<unsigned long> code) {
            QMetaObject::invokeMethod(
                this,
                [this, install, action, portable, code] {
                    m_serviceBusy = false;
                    if (!code) {
                        m_serviceMessage = tr("没有进行：需要管理员权限（在 UAC 里选“是”）");
                    } else if (*code != 0) {
                        QString failure;
                        switch (action) {
                        case ServiceAction::Update:
                            failure = tr("更新索引服务失败（错误 %1）");
                            break;
                        case ServiceAction::Repair:
                            failure = tr("修复索引服务失败（错误 %1）");
                            break;
                        case ServiceAction::Enable:
                            failure = tr("启用索引服务失败（错误 %1）");
                            break;
                        case ServiceAction::Start:
                            failure = tr("启动索引服务失败（错误 %1）");
                            break;
                        case ServiceAction::Install:
                            failure = tr("安装索引服务失败（错误 %1）");
                            break;
                        case ServiceAction::Uninstall:
                            failure = tr("卸载索引服务失败（错误 %1）");
                            break;
                        }
                        m_serviceMessage = failure.arg(*code);
                    } else if (install) {
                        switch (action) {
                        case ServiceAction::Update:
                            m_serviceMessage = tr("索引服务已更新。");
                            break;
                        case ServiceAction::Repair:
                            m_serviceMessage = tr("索引服务已修复并启动。");
                            break;
                        case ServiceAction::Enable:
                            m_serviceMessage = tr("索引服务已启用并启动。");
                            break;
                        case ServiceAction::Start:
                            m_serviceMessage = tr("索引服务已启动。");
                            break;
                        case ServiceAction::Install:
                            m_serviceMessage = portable
                                ? tr("索引服务已安装并启动。以后换了新版本的 Win顺，会提醒你点一下更新它。")
                                : tr("索引服务已安装并启动。");
                            break;
                        case ServiceAction::Uninstall:
                            break;
                        }
                        m_serviceVersionSeen.clear(); // re-read fresh version from the started/updated/repaired service
                        m_serviceWhy.clear();
                        m_serviceState = ntfs::ServiceVolumeAccess::state();
                        if (m_serviceWanted)
                            probeService(); // taken into use as soon as it answers; the new version seen
                    } else {
                        m_serviceMessage = tr("索引服务已卸载。");
                        m_serviceVersionSeen.clear();
                        m_serviceState = ntfs::ServiceVolumeAccess::state();
                        if (m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::Service)
                            m_index->setVolumeAccess(std::make_shared<ntfs::NoVolumeAccess>()); // walked and watched from here on
                        applyIndexScope(true); // the chosen folders, where they would be without it
                    }
                    refreshIndexAccess();
                },
                Qt::QueuedConnection);
        },
        SW_HIDE);
}

} // namespace ws
