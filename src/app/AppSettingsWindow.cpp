// App's settings window, the ways into it, and links and commands from outside.
#include "App.h"
#include "AppParts.h"
#include "DoubleTapAction.h"
#include "HeldFile.h"
#include "UiSize.h"
#include "AdminDialogHint.h"
#include "AdminTapHint.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"
#include "AiBridge.h"
#include "AppCatalog.h"
#include "Backup.h"
#include "BackupFiles.h"
#include "SettingsSync.h"
#include "ClipBackupFiles.h"
#include "ClipImportJob.h"
#include "ClipStore.h"
#include "Clipboard.h"
#include "DialogBar.h"
#include "Diagnostics.h"
#include "DisplayDiagnostics.h"
#include "Favorites.h"
#include "FileIconProvider.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "ThumbnailProvider.h"
#include "ClipThumbnailProvider.h"
#include "DropPie.h"
#include "DropPieHelper.h"
#include "HostedExplorer.h"
#include "History.h"
#include "Host.h"
#include "TranslateText.h"
#include "IndexFolder.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "MovedPlugins.h"
#include "PhosphorGlyph.h"
#include "Placement.h"
#include "PluginCommands.h"
#include "PluginSettings.h"
#include "PluginUpdates.h"
#include "ProxyAddress.h"
#include "SavedWindowSize.h"
#include "Secrets.h"
#include "ServiceVolumeAccess.h"
#include "SettingsCommand.h"
#include "SettingsEditor.h"
#include "Switches.h"
#include "SystemCatalog.h"
#include "SystemTheme.h"
#include "TextField.h"
#include "Tools.h"
#include "TriggerJournal.h"
#include "Unc.h"
#include "Updater.h"
#include "UpdatePackage.h"
#include "WebDav.h"
#include "WindowFrame.h"
#include "WinShunUri.h"
#include "platform/ClipboardWatcher.h"
#include "platform/Credentials.h"
#include "platform/DialogRules.h"
#include "platform/DisplaySetup.h"
#include "platform/SecuritySetup.h"
#include "platform/ExternalPreview.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Foreground.h"
#include "platform/Http.h"
#include "platform/HotPages.h"
#include "platform/IdleTrim.h"
#include "platform/IniStore.h"
#include "HealthMonitor.h"
#include "platform/Integrity.h"
#include "platform/KeyListener.h"
#include "platform/MessageWindow.h"
#include "platform/ServiceDialogNav.h"
#include "CaptureSurfaceProtocol.h"
#include "platform/Shell.h"
#include "platform/SiteIcons.h"
#include "SwitchPlugin.h"
#include "platform/SelectionMark.h"
#include "platform/TextCaret.h"
#include "platform/TypeToSearch.h"
#include "platform/WinV.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"
#include "platform/WindowGraphics.h"
#include "PrintScreen.h" // restorePrintScreen
#include "platform/HotkeyText.h"
#include "UserAppsSettings.h"
#include "FavoritesSettings.h"
#include "DialogRuleStore.h"

#include <QClipboard>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QGuiApplication>
#include <QPixmapCache>
#include <QJsonDocument>
#include <QQmlComponent>
#include <QQuickWindow>
#include <QSettings>

#include <windows.h>

#include <cmath>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

void App::setClipboardPaused(bool paused)
{
    m_clipboardPaused = paused;
    m_clipWatcher->setOptions(clipboardOptions());
    m_clipboard->setState(m_settings.clipboard, m_clipboardPaused, m_clipboardShortcut);
    if (m_launcher)
        m_launcher->refreshScreenshots();
}

void App::setContentIndexPaused(bool paused)
{
    if (m_settings.contentIndexPaused == paused)
        return;
    Settings settings = m_settings;
    settings.contentIndexPaused = paused;
    settings.settle(); // no 暂停 for an index that is off
    if (settings == m_settings)
        return;
    settings.save();
    settingsEdited(settings);
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
    if (paused) {
        m_messages->showNotification(tr("已暂停建立内容索引"),
            tr("已收录的文件会留着，在托盘菜单或设置里继续，就从停下的地方接着读。"));
    }
}

void App::reloadSettings()
{
    const QString file = Settings::filePath();
    if (!m_settingsWatcher.files().contains(file))
        m_settingsWatcher.addPath(file); // editors that save by replacing the file drop the watch
    // Our own save still on its way (ini::write): the file changes again when
    // it is written, and is read then. Not waited for here, on the GUI thread.
    if (ini::pending(file))
        return;
    if (fileHeld(QDir::toNativeSeparators(file).toStdWString(), 0ms)) { // looked at again soon, not taken for an empty one
        m_settingsReload.start();
        return;
    }
    Settings fresh;
    fresh.load();
    if (fresh == m_settings)
        return; // our own save from the settings window
    const bool accessChanged = fresh.indexAccess != m_settings.indexAccess;
    m_settings = fresh;
    applySettings(false);
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
    if (m_onboardingEditor)
        m_onboardingEditor->setSettings(m_settings);
    if (accessChanged)
        applyIndexAccess();
}

void App::settingsEdited(const Settings& edited)
{
    Settings settings = edited;
    settings.settle(); // the content index turned off: its 暂停 goes with it
    const bool settled = !(settings == edited);
    const bool accessChanged = settings.indexAccess != m_settings.indexAccess;
    m_settings = settings;
    if (settled) {
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    }
    applySettings(false);
    if (m_onboardingEditor)
        m_onboardingEditor->setSettings(m_settings);
    m_backup->soon();
    if (m_sync)
        m_sync->soon();
    if (accessChanged)
        applyIndexAccess();
}

bool App::settingsShown() const
{
    return m_settingsWindow && m_settingsWindow->isVisible();
}

namespace {

// A window closed a while gives up what it draws with. Each window has a
// Direct3D device, a swap chain and textures of its own (Qt's render loop
// shares nothing between windows): ~33 MB of this process's memory and, for
// 920 x 720 at 200%, ~60 MB of the graphics card's, which an integrated card
// takes from the PC's own. Hidden, it kept all of it for as long as Win顺 ran.
// Made again with the window's next frame. Only for this one release: closed
// and opened again soon, the window is there at once, as before.
void releaseGraphics(QQuickWindow* window)
{
    win::releaseWindowGraphics(window);
}

} // namespace

// The pages are put away one per turn of the event loop, and destroy() is a
// deleteLater: what they held is free a moment later, in the heap and still
// in the working set. Then the JavaScript side goes (a collection before that
// finds every object still there), and it is all given back at once, the
// window open as it is (IdleTrim::freed).
void App::settingsPagesWentAway()
{
    QTimer::singleShot(1s, this, [this] {
        if (m_settingsQml)
            m_settingsQml->collectGarbage();
        if (m_idleTrim)
            m_idleTrim->freed();
    });
}

void App::unloadClosedSettings()
{
    if (!m_settingsWindow || m_settingsWindow->isVisible())
        return;
    // Keep the window alive while a background plugin download or bulk update
    // owns callbacks on PluginGallery; try again once it settles.
    if (m_settingsEditor && m_settingsEditor->plugins()) {
        const PluginGallery* gallery = m_settingsEditor->plugins()->gallery();
        if (gallery && (gallery->downloading() || gallery->updatingAll())) {
            m_settingsUnload.start();
            return;
        }
    }
    QQuickWindow* window = m_settingsWindow.data();
    m_settingsWindow = nullptr;
    m_settingsEditor = nullptr;
    m_settingsSize = nullptr;
    window->removeEventFilter(this);
    releaseGraphics(window);
    delete window;
    if (m_settingsQml) {
        m_settingsQml->setIncubationController(nullptr);
        m_settingsQml.reset();
    }
    PhosphorGlyph::clearMaskCache();
    QPixmapCache::clear();
    QTimer::singleShot(1s, this, [this] {
        if (m_idleTrim)
            m_idleTrim->poke();
    });
}

// Made the first time, then kept: closed, it is hidden (SettingsWindow.onClosing)
// and puts itself back as a window made anew would be (resetForReopen). What
// changes meanwhile is either told to its editor as it happens (the hotkeys'
// state, the taskbar's search box, …) or read again after the first frame of
// each opening (settingsFirstFrame), not before it: opening again takes some
// 30 ms instead of 500.
void App::showSettings(const std::function<void(QQuickWindow*)>& at)
{
    // Let the search box or clipboard finish fading out before creating or
    // showing Settings: otherwise constructing and activating Settings stalls
    // the GUI thread during slideOut / fadeOutCopy, drops the active Mica
    // backdrop mid-fade, and uncloaks Settings behind the still-visible window.
    if (m_window && m_window->isVisible() && !m_prewarming.load())
        hideLauncher();
    if (m_launcherClosing || m_clipClosing) {
        m_pendingSettings = at;
        return;
    }
    m_pendingSettings.reset();
    showSettingsNow(at);
}

void App::showSettingsNow(const std::function<void(QQuickWindow*)>& at)
{
    const bool created = !m_settingsWindow;
    const bool opening = created || !m_settingsWindow->isVisible();
    if (opening) {
        SystemTheme::refreshSeasonalDate();
        m_settingsOpenClock.start();
        ++m_settingsOpening.count;
        m_settingsOpening.reused = !created;
        m_settingsOpening.firstFrameMs = -1;
    }
    if (!m_settingsWindow) {
        if (!m_settingsQml) {
            m_settingsQml = std::make_unique<QQmlEngine>();
            m_settingsQml->addImageProvider(u"fileicon"_s, new FileIconProvider);
            m_settingsQml->addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        }
        auto* editor = new SettingsEditor(m_settings, m_renderer);
        editor->useOcrPackage(m_ocrPackage.get());
        auto* frame = new WindowFrame(true, editor); // its own title bar; goes with the editor
        QQmlComponent component(m_settingsQml.get(), u"WinShun"_s, u"SettingsWindow"_s);
        QObject* object = component.createWithInitialProperties({
            {u"editor"_s, QVariant::fromValue(editor)},
            {u"frame"_s, QVariant::fromValue(frame)},
            {u"updater"_s, QVariant::fromValue(m_updater.get())},
            {u"backup"_s, QVariant::fromValue(m_backup.get())},
        });
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << component.errorString();
            delete object;
            delete editor;
            return;
        }
        m_settingsQml->setIncubationController(window->incubationController());
        editor->setParent(window);
        editor->setWindow(window);
        editor->setPlaces(m_places.get()); // Windows' settings, when its search finds none of its own
        connect(editor, &SettingsEditor::edited, this, &App::settingsEdited);
        editor->setMonitor(m_health.get());
        connect(editor, &SettingsEditor::giveBackMemoryRequested, this, &App::giveMemoryBack);
        connect(editor, &SettingsEditor::pagesWentAway, this, &App::settingsPagesWentAway);
        connect(editor, &SettingsEditor::recordingHotkeyChanged, this, &App::applyRecordingHotkey);
        editor->favorites()->setHotkeyErrors(m_favoriteHotkeyErrors);
        editor->plugins()->setOwnShortcuts(m_pluginCommandKeys);
        editor->plugins()->setCommandHotkeyErrors(m_commandHotkeyErrors);
        editor->plugins()->setSettingHotkeyErrors(m_settingHotkeyErrors);
        // Queued: the recorder that sent the keys stops first, then its list is made again.
        connect(editor, &SettingsEditor::clipboardEntryHotkeyRequested, this, &App::setEntryHotkey, Qt::QueuedConnection);
        editor->setClipboardEntryHotkeys(entryHotkeyRows());
        editor->setHotkeyProbe([](unsigned modifiers, unsigned vk) {
            constexpr int kProbeId = 0xBF02;
            if (!::RegisterHotKey(nullptr, kProbeId, modifiers | MOD_NOREPEAT, vk))
                return ::GetLastError() != ERROR_HOTKEY_ALREADY_REGISTERED;
            ::UnregisterHotKey(nullptr, kProbeId);
            return true;
        });
        connect(editor, &SettingsEditor::explorerRestartRequested, this, &App::restartExplorer);
        connect(editor, &SettingsEditor::copySoundRequested, this, &CopySound::play);
        connect(editor, &SettingsEditor::settingsPlaceRequested, this,
            [this](const QString& command) { showSettingsAt(winshunuri::parse(command)); }, Qt::QueuedConnection);
        connect(editor, &SettingsEditor::featureRequested, this, &App::tryFeature, Qt::QueuedConnection);
        connect(editor->plugins()->gallery(), &PluginGallery::indexUpdated, this, &App::applyOwnPlaces);
        connect(editor, &SettingsEditor::giveBackRequested, this, &App::giveBackWinKey);
        connect(editor, &SettingsEditor::autostartRequested, this, &App::setAutostart);
        // 打开时显示's list: the tabs as the window has them, groups renamed, added or removed too.
        editor->setClipboardOpenTabs(m_clipboard->openTabChoices());
        connect(m_clipboard.get(), &Clipboard::categoriesChanged, editor, [this, editor] {
            editor->setClipboardOpenTabs(m_clipboard->openTabChoices());
        });
        connect(editor, &SettingsEditor::clipboardClearRequested, this, [this, editor] {
            if (!m_clipStore->isOpen() && !m_clipStore->open(QDateTime::currentMSecsSinceEpoch()))
                return;
            m_clipStore->clearHistory();
            m_clipboard->historyChanged();
            editor->setClipboardCount(static_cast<int>(m_clipStore->clips().size()));
            if (!m_settings.clipboard && !m_clipImport)
                applyClipboard();
        });
        connect(editor, &SettingsEditor::clipboardImportRequested, this, [this, editor](const QString& path, int split) {
            clipimport::Report none;
            if (m_clipImport) {
                none.error = clipimport::Error::Busy;
                editor->setClipboardImportDone(none, {});
                return;
            }
            if (!m_clipStore || (!m_clipStore->isOpen() && !m_clipStore->open(QDateTime::currentMSecsSinceEpoch()))) {
                none.error = clipimport::Error::NoHistory;
                editor->setClipboardImportDone(none, {});
                return;
            }
            m_clipImport = std::make_unique<ClipImportJob>(m_clipStore.get());
            ClipImportJob* job = m_clipImport.get();
            connect(job, &ClipImportJob::progress, editor, &SettingsEditor::setClipboardImportProgress);
            // The window's rows are places in the store's list: told as soon as it changes.
            connect(job, &ClipImportJob::batchAdded, this, [this, guard = QPointer<SettingsEditor>(editor)] {
                m_clipboard->historyChanged();
                if (guard)
                    guard->setClipboardCount(static_cast<int>(m_clipStore->clips().size()));
            });
            connect(editor, &SettingsEditor::clipboardImportCancelled, job, &ClipImportJob::cancel);
            // The history is told even when the settings window was closed meanwhile.
            connect(job, &ClipImportJob::finished, this, [this, guard = QPointer<SettingsEditor>(editor)](const clipimport::Report& report, const QString& group) {
                m_clipboard->historyChanged();
                if (guard) {
                    guard->setClipboardCount(static_cast<int>(m_clipStore->clips().size()));
                    guard->setClipboardImportDone(report, group);
                }
                m_clipImport.release()->deleteLater();
                if (!m_settings.clipboard)
                    applyClipboard();
            });
            job->start(path, split == 0 ? clipimport::Split::Lines : split == 2 ? clipimport::Split::Whole : clipimport::Split::Paragraphs);
        });
        // The clipboard history into a zip, and back from one (ClipBackupFiles.h):
        // off the GUI thread, the store's queued writes on disk first.
        connect(editor, &SettingsEditor::clipboardBackupRequested, this, [this, editor](const QString& path) {
            if (m_clipStore && m_clipStore->isOpen())
                m_clipStore->flush();
            QThreadPool::globalInstance()->start([guard = QPointer<SettingsEditor>(editor), path,
                                                     folder = clipbackup::historyFolder(Settings::dataDir()),
                                                     version = QCoreApplication::applicationVersion()] {
                const clipbackup::Summary done = clipbackup::pack(folder, path, version, QDateTime::currentDateTime());
                diagnostics::record(u"clipboard-backup"_s,
                    {{u"ok"_s, done.problem.isEmpty()}, {u"entries"_s, done.entries}, {u"pictures"_s, done.pictures}});
                const QString message = done.problem.isEmpty()
                    ? tr("已备份 %n 条：%1", "", done.entries).arg(QDir::toNativeSeparators(path))
                    : tr("没有备份成功：%1").arg(done.problem);
                QMetaObject::invokeMethod(qApp, [guard, message] {
                    if (guard)
                        guard->setClipboardBackupDone(message);
                });
            });
        });
        // Checked and unpacked beside the history; the next start puts it in
        // its place (main.cpp), so Win顺 starts again once it is ready.
        connect(editor, &SettingsEditor::clipboardRestoreRequested, this, [this, editor](const QString& path) {
            QThreadPool::globalInstance()->start([self = QPointer<App>(this), guard = QPointer<SettingsEditor>(editor), path,
                                                     staged = clipbackup::stagedFolder(Settings::dataDir())] {
                const QString part = staged + u".part"_s;
                clipbackup::Summary done = clipbackup::unpack(path, part);
                // Just unpacked: the antivirus may still be reading it.
                if (done.problem.isEmpty()
                    && (!backupfiles::patiently([&] { return !QFileInfo::exists(staged) || QDir(staged).removeRecursively(); })
                        || !backupfiles::patiently([&] { return QDir().rename(part, staged); }))) {
                    QDir(part).removeRecursively();
                    done.problem = tr("写不进 %1").arg(QDir::toNativeSeparators(QFileInfo(staged).path()));
                }
                diagnostics::record(u"clipboard-restore"_s,
                    {{u"ok"_s, done.problem.isEmpty()}, {u"entries"_s, done.entries}, {u"pictures"_s, done.pictures}});
                QMetaObject::invokeMethod(qApp, [self, guard, problem = done.problem] {
                    if (!problem.isEmpty()) {
                        if (guard)
                            guard->setClipboardBackupDone(tr("没有还原：%1").arg(problem));
                    } else if (self) {
                        self->restart({u"--settings"_s});
                    }
                });
            });
        });
        // What this start did with a backup waiting: told once.
        if (const clipbackup::Started started = clipbackup::started();
            started.what != clipbackup::Start::Nothing && !std::exchange(m_clipRestoreTold, true))
            editor->setClipboardBackupDone(started.what == clipbackup::Start::Restored
                    ? tr("剪贴板历史已还原")
                    : tr("没有还原：%1").arg(started.problem),
                true);
        connect(editor, &SettingsEditor::pluginMoveRequested, this, [this](const QString& target) {
            m_pluginMoveTarget = target;
            restart({u"--settings"_s, u"--settings-at"_s, u"pluginStorage"_s});
        });
        connect(editor, &SettingsEditor::restartRequested, this, [this] { restart({u"--settings"_s}); });
        connect(editor, &SettingsEditor::historyClearRequested, this, [this, editor] {
            m_launcher->clearHistory();
            if (m_dialogBar)
                m_dialogBar->historyCleared();
            editor->setHistoryCount(0);
        });
        editor->setLauncherWidthSet(m_placement->customWidth());
        connect(editor, &SettingsEditor::launcherWidthResetRequested, this, [this, editor] {
            m_placement->resetAllWidths();
            editor->setLauncherWidthSet(m_placement->customWidth());
        });
        connect(editor, &SettingsEditor::shareVerifyRequested, this,
            [this](const QString& path) { m_index->shares().verifyNow(path.toStdWString()); });
        connect(editor, &SettingsEditor::shareAcceptRequested, this,
            [this](const QString& path) { m_index->shares().acceptMissing(path.toStdWString()); });
        connect(editor, &SettingsEditor::folderVerifyRequested, this,
            [this](const QString& path) { m_index->verifyFolder(path.toStdWString()); });
        connect(editor, &SettingsEditor::signInRequested, this, [this](const QString& path) { signInToServer(path); });
        connect(editor, &SettingsEditor::elevatedRestartRequested, this,
            [this] { restart({u"--settings"_s, u"--settings-at"_s, u"indexAccess"_s}, Elevation::Elevated); });
        connect(editor, &SettingsEditor::indexServiceInstallRequested, this, &App::installIndexService);
        connect(editor, &SettingsEditor::dialogRuleLearnRequested, this, [this] { dialogRules().learn(); });
        connect(editor, &SettingsEditor::dialogRulesFileRequested, this, [this] {
            const QString file = dialogRules().ensureFile();
            shell::open(file.isEmpty() ? Settings::dataDir() : file);
        });
        connect(editor, &SettingsEditor::diagnosticsExportRequested, this, [this] { exportDiagnostics(); });
        connect(editor, &SettingsEditor::opusRestarted, this, [this] { // the settings window back over it
            if (m_settingsWindow && m_settingsWindow->isVisible()) {
                m_settingsWindow->raise();
                win::bringToFront(m_settingsWindow);
                m_settingsWindow->requestActivate();
            }
        });
        editor->plugins()->setLocale(m_language);
        editor->plugins()->setHost(m_pluginHost.get());
        editor->plugins()->setUpdates(m_pluginUpdates.get());
        editor->plugins()->setRecoveryState(m_pluginRecoveryMessage, m_pluginRecoveryBusy);
        connect(editor->plugins(), &PluginSettings::recoveryRequested, this, &App::installMovedPlugins);
        // From a plugin's card (GitHub #288): the settings come back where they were.
        connect(editor->plugins(), &PluginSettings::elevatedRestartRequested, this,
            [this] { restart({u"--settings"_s}, Elevation::Elevated); });
        editor->favorites()->setCatalogs(m_apps.get(), m_places.get());
        editor->favorites()->setPluginNames([this](const QString& id) {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
            return e && e->manifest ? e->manifest->name.pick(m_language) : QString();
        });
        editor->userApps()->setCatalog(m_apps.get());
        editor->favorites()->setStore(m_favorites.get());
        m_settingsWindow = window;
        m_settingsEditor = editor;
        // There at once when opened, without Windows' own fade and zoom for a
        // window shown (it is kept hidden between openings, so each one had
        // it): shown cloaked, on the screen with its first frame
        // (settingsFirstFrame), and cloaked again as it is hidden. Not by
        // win::disableTransitions, which costs a maximized window its backdrop (#301).
        updateDoubleTapActions();
        // What the app tells the editor as it changes, from now on (hidden or not):
        // where it stands now.
        updateScreenshotPlugin();
        updateCloudBackupPlugin();
        applyHotkey(); // shows whether the current hotkey works
        applyClipboardHotkeys(); // ... and where Win+V stands
        applyTaskbarHotkeys(); // ... and Win+S
        applyFolderMenuHotkey(); // ... and the folder menu's
        applyPastePlainHotkey(); // ... and 粘贴为纯文本's
        editor->setSearchBoxShown(searchBoxHiddenName(m_searchBoxHidden));
        editor->setSearchBoxForm(searchBoxFormName(m_searchBoxForm));
        editor->setClassicTaskbar(m_classicTaskbar);

        win::keepAlpha(window, true); // once: the format is the window's for good
        window->create();
        win::attachIdleGraphics(window, 3s); // return D3D11 staging/command buffers 3s after hide while keeping instant reopen
        window->installEventFilter(this); // pasting into its fields
        frame->setWindow(window);
        styleWindow(window, SystemTheme::backdropAvailable()); // applyTheme styles it again, hidden or not
        win::setDarkFrame(window, isDarkMode()); // likewise guardDarkFrames, every window of ours
        // Centred on the screen under the mouse, at the size its user left it,
        // the last run too (GitHub #401); a double click on an edge: 920 × 720 again.
        m_settingsSize = new SavedWindowSize(statePath(), u"Settings"_s, window);
        m_settingsSize->setWindow(window);
        m_settingsSize->placeOn();
        connect(window, &QWindow::visibleChanged, this, [this, window](bool visible) {
            if (!visible) {
                win::setCloaked(window, true); // before the native window goes: no fade out either
                // Hidden under the pointer (its ✕ clicked): nothing left hovered for the next opening.
                QEvent leave(QEvent::Leave);
                QCoreApplication::sendEvent(window, &leave);
                m_contentStatusTimer.stop();
                m_idleTrim->poke(); // Qt may stay "active" after this close; do not wait for a focus event
                m_settingsUnload.start(); // not opened again soon: it goes (unloadClosedSettings)
                // An entry 设置快捷键 was for, left without keys, is not listed next time.
                if (m_entryHotkeyPending != 0 || !m_entryHotkeyRefused.second.isEmpty()) {
                    m_entryHotkeyPending = 0;
                    m_entryHotkeyRefused = {};
                    m_settingsEditor->setClipboardEntryHotkeys(entryHotkeyRows());
                }
            } else {
                m_settingsUnload.stop();
            }
        });
    } else if (opening) {
        // Shown again. A hotkey another program held may be free now: tried
        // again where one did not work (working ones are left registered).
        if (!m_settingsEditor->hotkeyError().isEmpty() || !m_settingsEditor->panelHotkeyError().isEmpty()
            || !m_settingsEditor->settingsHotkeyError().isEmpty() || !m_settingsEditor->dropPieHotkeyError().isEmpty())
            applyHotkey();
        if (!m_settingsEditor->folderMenuHotkeyError().isEmpty())
            applyFolderMenuHotkey();
        if (!m_settingsEditor->pastePlainHotkeyError().isEmpty())
            applyPastePlainHotkey();
        if (!m_settingsEditor->clipboardHotkeyError().isEmpty() || !m_entryHotkeyErrors.isEmpty())
            applyClipboardHotkeys();
        // On the screen under the mouse again, at its user's size within it;
        // maximized it stays maximized, where it was (as Windows' own windows
        // reopen), never minimized.
        m_settingsSize->placeOn();
    }
    // Cheap, and on the first page or the next: before the first frame.
    m_settingsEditor->setHistoryCount(static_cast<int>(m_history->items().size()) + m_launcher->queryHistoryCount());
    m_settingsEditor->setClipboardCount(m_clipStore->isOpen() ? static_cast<int>(m_clipStore->clips().size()) : -1);
    m_contentStatusTimer.start();
    if (opening) {
        // The rest waits for the first frame (or a second, should none come:
        // shown minimized). Activation waits for it too (windowActivated).
        m_settingsEditor->beginOpening();
        const int serial = m_settingsOpening.count;
        connect(m_settingsWindow, &QQuickWindow::frameSwapped, this, [this, serial] { settingsFirstFrame(serial); },
            Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection)); // emitted on the render thread
        QTimer::singleShot(1s, this, [this, serial] { settingsFirstFrame(-serial); });
    } else {
        // Already on show: read again now, as each showSettings() always did.
        refreshContentIndexStatus();
        refreshShareStatuses();
        refreshFolderStatuses();
        readAutostart();
    }
    // Where it opens, before it is shown: its pages are made when first needed
    // (SettingsWindow.loadPage), and showing makes the one current then.
    if (at)
        at(m_settingsWindow);
    if (m_settingsProbe) {
        // Isolated runtime QA: on screen, never activated or brought to the
        // front (bringToFront may send an empty mouse event).
        m_settingsWindow->setProperty("_q_showWithoutActivating", true);
        win::showInItsState(m_settingsWindow);
        return;
    }
    if (opening) {
        // As it will look once in front, from its first frame (SettingsWindow.arriving).
        m_settingsWindow->setProperty("arriving", true);
        win::expectActivation(m_settingsWindow);
        win::setCloaked(m_settingsWindow, true); // until that frame
    }
    win::showInItsState(m_settingsWindow);
    m_settingsWindow->raise();
    win::bringToFront(m_settingsWindow);
    m_settingsWindow->requestActivate();
}

// `opening`: the serial of the opening whose first frame was drawn; negated
// when none came within a second (it is done all the same then).
void App::settingsFirstFrame(int opening)
{
    const bool drawn = opening > 0;
    if (m_settingsWindow && m_settingsWindow->isVisible())
        win::setCloaked(m_settingsWindow, false); // shown cloaked (showSettings); whichever call comes first
    if (std::abs(opening) != m_settingsOpening.count || !m_settingsEditor || !m_settingsEditor->opening())
        return; // done already, or a later opening's
    const qint64 ms = m_settingsOpenClock.elapsed();
    if (drawn)
        m_settingsOpening.firstFrameMs = ms;
    // One line per opening, in the diagnostics journal: made or shown again, how long to its first frame.
    diagnostics::record(u"settings-open"_s, {{u"reused"_s, m_settingsOpening.reused}, {u"firstFrameMs"_s, drawn ? ms : -1}});
    m_settingsEditor->finishOpening(); // the taskbar, file managers, AI clients, places offered …
    if (m_settingsWindow)
        QMetaObject::invokeMethod(m_settingsWindow, "refreshAfterOpen");
    refreshContentIndexStatus();
    refreshShareStatuses();
    refreshFolderStatuses();
    refreshIndexFolder(true); // measures the index folder
    refreshIndexAccess(); // asks the service manager
    refreshMcpStatus();
    readAutostart(); // changed outside WinShun since it was last read? (in the background)
    if (m_serviceWanted && m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None)
        probeService(); // installed meanwhile? Looked for now, not in five minutes
}

void App::showClipboardSettings()
{
    showSettings([](QQuickWindow* window) { QMetaObject::invokeMethod(window, "showClipboardPage"); });
}

void App::showShortcutSettings()
{
    showSettings([](QQuickWindow* window) { QMetaObject::invokeMethod(window, "showShortcutsPage"); });
}

void App::showWebSettings()
{
    showSettings([](QQuickWindow* window) { QMetaObject::invokeMethod(window, "showWebPage"); });
}

void App::showFileTypeSettings()
{
    showSettings([](QQuickWindow* window) { QMetaObject::invokeMethod(window, "showFileTypesPage"); });
}

void App::showUserAppsSettings()
{
    showSettings([](QQuickWindow* window) { QMetaObject::invokeMethod(window, "showUserAppsPage"); });
}

void App::showQuickFilterSettings(const QString& draft)
{
    showSettings([draft](QQuickWindow* window) {
        QMetaObject::invokeMethod(window, "showQuickFiltersPage", Q_ARG(QVariant, QVariant(draft)));
    });
}

void App::showFavoriteSettings(const QString& path)
{
    const QString group = path.isEmpty() && m_launcher ? m_launcher->favoriteGroup() : QString();
    showSettings([this, path, group](QQuickWindow* window) {
        if (m_settingsEditor && !group.isEmpty() && group != kUngroupedFavoriteFilter)
            m_settingsEditor->favorites()->setSelectedGroup(group);
        QMetaObject::invokeMethod(window, "showFavoritesPage", Q_ARG(QVariant, QVariant(path)));
    });
}

void App::showPluginSettings(const QString& pluginId)
{
    showSettings([pluginId](QQuickWindow* window) {
        QMetaObject::invokeMethod(window, "showPluginPage", Q_ARG(QVariant, QVariant(pluginId)));
    });
}

void App::showPluginUpdates()
{
    showSettings([](QQuickWindow* window) { QMetaObject::invokeMethod(window, "showPluginUpdates"); });
}

void App::showUpdate()
{
    showSettings([](QQuickWindow* window) { QMetaObject::invokeMethod(window, "showUpdateDialog"); });
}

void App::lanSend(const QString& text, const QStringList& files, bool fromHistory)
{
    if (!m_pluginHost || !m_pluginHost->catalog().enabled(u"winshun.localsend"_s)
        || localSendNeedsUpdate(m_pluginHost->catalog())) {
        hideClipboard(false);
        showPluginSettings(u"winshun.localsend"_s);
        return;
    }
    if (m_launcher->panel())
        setPanel(false);
    showLauncher();
    m_launcher->runPluginCommand(u"winshun.localsend"_s, u"send"_s, fromHistory ? u"clipboard"_s : u"files"_s, text, files);
}

void App::handleCommand(const QString& command)
{
    if (command == u"toggle") {
        beginTrigger(TriggerSource::Command, ::GetTickCount64()); // its time is when it got here
        toggleLauncher();
    } else if (command == u"quit")
        // Explicit exit must bypass the retained windows' Close vetoes.
        // App's destructor saves the index and disposes of those windows.
        QCoreApplication::exit(0);
    else if (QString place; settingscommand::parse(command, &place)) {
        showSettings([place](QQuickWindow* window) {
            if (!place.isEmpty())
                QMetaObject::invokeMethod(window, "showPlace", Q_ARG(QVariant, QVariant(place)));
        });
    } else if (command.startsWith(u"query:"))
        showLauncher(command.mid(6));
    else if (command.startsWith(u"dump:"))
        dumpLauncher(command.mid(5));
    else
        showLauncher();
}

void App::openLink(const QString& link)
{
    const winshunuri::Request request = winshunuri::parse(link);
    qInfo() << "winshun:// link:"
            << (request.kind == winshunuri::Kind::Search ? "search"
                       : request.kind == winshunuri::Kind::Settings ? "settings"
                                                                    : "open"); // not what it says: that may be private
    switch (request.kind) {
    case winshunuri::Kind::Search:
        showLauncher(request.text);
        break;
    case winshunuri::Kind::Settings:
        showSettingsAt(request);
        break;
    case winshunuri::Kind::Open:
        showLauncher();
        break;
    }
}

void App::showSettingsAt(const winshunuri::Request& request)
{
    // A plugin's card (GitHub #390); one option's row (GitHub #601); a page by the id open_settings
    // knows (AiSettings' sections) or the window's own; another, or none: the window as it is.
    if (!request.plugin.isEmpty()) {
        showPluginSettings(request.plugin);
    } else if (!request.option.isEmpty() && !openAiSettings(request.option, {}).isError) {
        // there
    } else if (!request.page.isEmpty() && request.page == u"syntax") {
        showSettings([](QQuickWindow* window) {
            QMetaObject::invokeMethod(window, "showSyntaxPage");
        });
    } else if (!request.page.isEmpty() && aisettings::sectionOf(request.page)) {
        openAiSettings({}, request.page);
    } else if (std::ranges::find(aisettings::otherPages(), request.page, &aisettings::Section::id) != aisettings::otherPages().end()) {
        showSettings([page = request.page](QQuickWindow* window) {
            QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, page), Q_ARG(QVariant, -1), Q_ARG(QVariant, QString()));
        });
    } else {
        showSettings();
    }
}

void App::tryFeature(const QString& what)
{
    if (what == u"search") {
        m_launcher->setScope(Launcher::All);
        showLauncher();
    } else if (what == u"panel") {
        m_launcher->setScope(Launcher::All);
        showSearchPanel();
    } else if (what == u"content") {
        m_launcher->setScope(Launcher::Content);
        showLauncher();
    } else if (what == u"settings") {
        m_launcher->setScope(Launcher::All);
        showLauncher(tr("蓝牙", "an example typed in the search box"));
    } else if (what == u"clipboard") {
        showClipboard();
    } else {
        m_launcher->performPluginLink(what); // the plugin gone or off since: its card instead
    }
}

void App::dumpLauncher(const QString& file) const
{
    QJsonObject state;
    state[u"visible"_s] = m_window && m_window->isVisible();
    state[u"panel"_s] = m_launcher->panel();
    state[u"pinned"_s] = m_launcher->pinned();
    state[u"active"_s] = m_window && m_window->isActive();
    // Up from typing in a file manager: the original file display; "0" otherwise.
    state[u"typingTab"_s] = QString::number(reinterpret_cast<quintptr>(m_typingOrigin.tab), 16);
    state[u"typingManager"_s] = m_typingOrigin.tab ? typingManager(m_typingOrigin.in) : QString();
    state[u"doubleCtrlService"_s] = m_keyListener && m_keyListener->serviceActive();
    if (m_window) {
        const QRect g = m_window->geometry();
        state[u"geometry"_s] = QJsonArray {g.x(), g.y(), g.width(), g.height()};
        RECT r {};
        ::GetWindowRect(reinterpret_cast<HWND>(m_window->winId()), &r);
        state[u"native"_s] = QJsonArray {int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top)};
        state[u"dpr"_s] = m_window->devicePixelRatio();
        state[u"boxWidth"_s] = m_placement->boxWidth();
        state[u"customWidth"_s] = m_placement->customWidth();
        // The tip over a row whose name is cut (NameTip.qml): up, where, saying what.
        if (const auto* tip = m_window->findChild<QQuickWindow*>(u"nameTip"_s)) {
            const QRect t = tip->geometry();
            state[u"tip"_s] = QJsonObject {{u"visible"_s, tip->isVisible()},
                {u"geometry"_s, QJsonArray {t.x(), t.y(), t.width(), t.height()}},
                {u"name"_s, tip->property("name").toString()}, {u"folder"_s, tip->property("folder").toString()},
                {u"details"_s, tip->property("details").toString()}};
        }
    }
    state[u"query"_s] = m_launcher->query();
    state[u"regexMode"_s] = m_launcher->regexMode();
    state[u"scope"_s] = static_cast<int>(m_launcher->scope());
    state[u"fileType"_s] = m_launcher->fileType();
    state[u"dateChoice"_s] = m_launcher->dateChoice();
    state[u"sizeChoice"_s] = m_launcher->sizeChoice();
    state[u"folderFilter"_s] = m_launcher->folderFilter();
    state[u"sortKey"_s] = m_launcher->panelSortKey();
    state[u"sortDescending"_s] = m_launcher->panelSortDescending();
    state[u"totalMatches"_s] = m_launcher->totalMatches();
    state[u"status"_s] = m_launcher->statusText();
    state[u"searching"_s] = m_launcher->searching();
    state[u"selected"_s] = m_launcher->results()->selectedCount();
    state[u"currentRow"_s] = m_launcher->currentRow();
    state[u"keyHints"_s] = QJsonObject::fromVariantMap(m_launcher->keyHints()); // Enter, the second key, Tab: what they do on the current row
    // Typed in a folder's window (GitHub #110): that folder, whether only it
    // is searched, where 其他位置 begins, and the hint rows under the list.
    state[u"typingFolder"_s] = m_launcher->typingFolder();
    state[u"typingFolderOnly"_s] = m_launcher->typingFolderOnly();
    state[u"typingFolderLevel"_s] = m_launcher->typingFolderLevel();
    state[u"elsewhereRow"_s] = m_launcher->results()->elsewhereRow();
    state[u"leftOutHints"_s] = QJsonArray::fromVariantList(m_launcher->leftOutHints());
    state[u"elapsedUs"_s] = static_cast<double>(m_launcher->elapsedUs());
    QJsonArray rows;
    const ResultModel* model = m_launcher->results();
    for (int i = 0; i < model->count(); ++i) {
        const SearchResult* r = model->at(i);
        const QModelIndex at = model->index(i);
        QJsonObject row {{u"name"_s, r->name}, {u"path"_s, r->path}, {u"isDir"_s, r->isDir},
            {u"size"_s, static_cast<double>(r->size)}, {u"sizeText"_s, model->data(at, ResultModel::SizeRole).toString()},
            {u"modified"_s, static_cast<double>(r->modified)},
            {u"modifiedDate"_s, model->data(at, ResultModel::ModifiedDateRole).toString()}, {u"app"_s, r->isApp()},
            {u"window"_s, r->isWindow()}, {u"inTray"_s, r->inTray}, // 应用 › 运行: a window, or a program kept in the tray
            {u"elsewhere"_s, r->elsewhere}};
        if (!r->switchId.isEmpty()) { // a system switch's row: its title, what it asks, and its state as the row draws it
            static constexpr const char16_t* kAvailability[] {u"unknown", u"ready", u"noDevice", u"denied", u"blocked", u"unsupported"};
            static constexpr const char16_t* kKind[] {u"toggle", u"on", u"off", u"setLevel", u"stepLevel", u"awakeFor", u"awakeUntil", u"openSettings"};
            const SwitchState switchState = m_switches ? m_switches->state(r->switchId) : SwitchState {};
            row[u"switchId"_s] = r->switchId;
            row[u"title"_s] = model->data(at, ResultModel::NameRole).toString();
            row[u"secondLine"_s] = model->data(at, ResultModel::FolderRole).toString();
            row[u"intent"_s] = QString::fromUtf16(kKind[static_cast<int>(r->intent.kind)]);
            row[u"intentValue"_s] = r->intent.value;
            row[u"switchAvailability"_s] = QString::fromUtf16(kAvailability[static_cast<int>(switchState.availability)]);
            row[u"switchReady"_s] = model->data(at, ResultModel::SwitchReadyRole).toBool();
            row[u"switchOn"_s] = model->data(at, ResultModel::SwitchOnRole).toInt();
            row[u"switchLevel"_s] = model->data(at, ResultModel::SwitchLevelRole).toInt();
            row[u"switchBusy"_s] = model->data(at, ResultModel::SwitchBusyRole).toBool();
            row[u"switchNote"_s] = model->data(at, ResultModel::SwitchNoteRole).toString();
            row[u"switchError"_s] = model->data(at, ResultModel::SwitchErrorRole).toString();
            row[u"openInstead"_s] = switchState.openInstead;
            row[u"statusRow"_s] = r->statusRow;
            row[u"switchUntil"_s] = switchState.until.isValid() ? switchState.until.toString(Qt::ISODate) : QString();
        }
        rows.append(row);
    }
    state[u"rows"_s] = rows;
    QFile out(file);
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        out.write(QJsonDocument(state).toJson());
}

void App::exportDiagnostics(std::function<void(const QString&)> done)
{
    const auto tell = [this, &done](const QString& error) {
        if (done)
            done(error);
        else if (m_settingsEditor)
            m_settingsEditor->finishDiagnosticsExport(error);
    };
    if (m_diagnosticsExporting) {
        tell(tr("诊断包正在生成，完成后会打开文件夹"));
        return;
    }
    const auto log = diagnostics::current();
    if (!log) {
        tell(tr("诊断记录尚未初始化，请重新启动 Win顺 后重试"));
        return;
    }
    QJsonObject context {{u"content_search_enabled"_s, m_settings.contentSearch}, {u"content_index_enabled"_s, m_settings.contentIndex},
        {u"documents_enabled"_s, m_settings.contentDocuments},
        {u"include_system_folders"_s, m_settings.contentInLowPriority}};
    const KeyboardRawInput pieKeyboard = keyboardRawInput();
    QJsonObject pie {
        {u"enabled"_s, m_settings.dropPie},
        {u"runtime"_s, m_dropPie ? u"local"_s : m_dropPieHelper ? u"helper"_s : u"off"_s},
        {u"local_drop_target_ready"_s, m_dropPie && m_dropPie->dropReady()},
        {u"local_listener_active"_s, m_dropPie && m_keyListener && m_keyListener->isActive()},
        {u"local_keyboard_input"_s, !m_dropPie || !m_keyListener ? u"off"_s
            : pieKeyboard.error ? u"unknown"_s : !pieKeyboard.registration ? u"none"_s
            : pieKeyboard.registration->hwndTarget == m_keyListener->window() ? u"ok"_s : u"other"_s},
        // Explorer elevated too (UAC off, the built-in Administrator):
        // the helper is then as well (GitHub #150).
        {u"shell_elevated"_s, integrity::elevated(::GetShellWindow())},
        {u"uac"_s, QSettings(u"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System"_s,
            QSettings::NativeFormat).value(u"EnableLUA"_s, 1).toInt() != 0},
    };
    if (m_dropPieKeyRefused)
        pie.insert(u"local_key_refused"_s, qint64(m_dropPieKeyRefused));
    context[u"drop_pie"_s] = pie;
    if (m_dropPieHelper)
        context[u"drop_pie_helper"_s] = m_dropPieHelper->state();
    if (const auto service = std::dynamic_pointer_cast<ntfs::ServiceVolumeAccess>(m_index->volumeAccess()))
        context[u"index_service_version"_s] = QString::fromStdWString(service->serviceVersion());
    context[u"index_service_state"_s] = QString::fromLatin1(ntfs::ServiceVolumeAccess::stateName(ntfs::ServiceVolumeAccess::state()));
    context[u"index_service_installable"_s] = userIsAdministrator();
    auto* index = m_index.get(); // export thread joins before this object is destroyed
    const auto access = m_index->volumeAccessKind();
    context[u"index_access"_s] = access == ntfs::VolumeAccess::Kind::Direct ? u"direct"_s
        : access == ntfs::VolumeAccess::Kind::Service ? u"service"_s : u"directory-walk"_s;
    // As set (索引方式): a PC that walks with the service running chose to.
    context[u"index_access_setting"_s] = m_settings.indexAccess;
    // 索引哪些地方 (GitHub #52): in effect, as set, and each chosen folder's
    // last walk (no paths: they name the user).
    context[u"index_scope"_s] = m_foldersInEffect ? u"folders"_s : u"whole-disks"_s;
    context[u"index_scope_setting"_s] = m_settings.indexScope;
    // 搜索范围's disks: all, or those checked ("C:", "D:").
    context[u"index_drives_setting"_s] = m_settings.selectedDrives
        ? QJsonValue(QJsonArray::fromStringList(*m_settings.selectedDrives)) : QJsonValue(u"all"_s);
    context[u"include_removable_drives"_s] = m_settings.includeRemovableDrives;
    context[u"follow_indexed_links"_s] = m_settings.followIndexedLinks;
    context[u"folder_verify_hours"_s] = m_settings.folderVerifyHours;
    context[u"chosen_folder_count"_s] = static_cast<int>(m_settings.indexFolders.size());
    QJsonArray chosen;
    for (const IndexService::FolderStatus& f : m_index->folderStatuses()) {
        using FolderState = IndexService::FolderStatus::State;
        static constexpr std::pair<FolderState, const char*> kStates[] {{FolderState::Waiting, "waiting"},
            {FolderState::Verifying, "verifying"}, {FolderState::Ready, "ready"}, {FolderState::NotFound, "not-found"},
            {FolderState::Unreadable, "unreadable"}, {FolderState::Excluded, "excluded"},
            {FolderState::Offline, "offline"}, {FolderState::WholeDrive, "whole-drive"}};
        const auto state = std::ranges::find(kStates, f.state, &std::pair<FolderState, const char*>::first);
        chosen.append(QJsonObject {
            {u"state"_s, QString::fromLatin1(state != std::end(kStates) ? state->second : "?")},
            {u"items"_s, static_cast<qint64>(f.items)},
            {u"failed"_s, static_cast<qint64>(f.failed)},
            {u"last_verified"_s, f.lastVerified ? QDateTime::fromSecsSinceEpoch(f.lastVerified).toString(Qt::ISODate) : QString()},
            {u"took_ms"_s, static_cast<qint64>(f.took.count())},
            {u"watching"_s, f.watching},
        });
    }
    context[u"chosen_folders"_s] = chosen;
    QJsonObject display = diagnostics::display(m_renderer, SystemTheme::backdropAvailable()); // fonts: this thread's
    // Why a window meant to be see-through may not be (GitHub #690).
    display[u"materials"_s] = win::materialsEnabled(); // 透明效果 on, no high contrast
    display[u"energy_saver"_s] = win::energySaverOn();
    context[u"display"_s] = display;
    // "A double tap does nothing over Task Manager" (GitHub #695): who
    // hears it there (admintap::Listener), and whether it is heard at all.
    context[u"double_tap"_s] = QJsonObject {{u"enabled"_s, m_settings.anyDoubleTap()},
        {u"key"_s, m_settings.doubleTapKey}, {u"elevated"_s, integrity::processElevated()},
        {u"listening"_s, m_keyListener && m_keyListener->isActive()},
        {u"over_administrator_windows"_s, QString::fromLatin1(admintap::name(tapListener()))}};
    // Space preview hook & QuickLook state (GitHub #831; no paths or titles).
    {
        QJsonObject spacePreview {
            {u"enabled"_s, m_settings.spacePreview},
            {u"folders"_s, m_settings.spacePreviewFolders},
            {u"skip_types_count"_s, static_cast<int>(m_settings.spacePreviewSkipTypes.size())},
            {u"typing_running"_s, m_typing != nullptr},
        };
        if (m_typing) {
            const TypeToSearch::DiagnosticStatus ts = m_typing->diagnosticStatus();
            spacePreview[u"hooked"_s] = ts.hooked;
            spacePreview[u"hook_events"_s] = static_cast<qint64>(ts.hookEvents);
            spacePreview[u"front_ours"_s] = ts.frontOurs;
            spacePreview[u"explorer_front"_s] = ts.explorerFront;
            spacePreview[u"opus_front"_s] = ts.opusFront;
            spacePreview[u"pane_front"_s] = ts.paneFront;
            spacePreview[u"desktop_front"_s] = ts.desktopFront;
            spacePreview[u"dialog_front"_s] = ts.dialogFront;
            spacePreview[u"waiting_behind"_s] = ts.waitingBehind;
            spacePreview[u"routed"_s] = static_cast<int>(ts.routed);
            spacePreview[u"preview_state"_s] = static_cast<int>(ts.previewState);
        }
        if (m_quickLook)
            spacePreview[u"quicklook"_s] = m_quickLook->diagnosticStatus();
        context[u"space_preview"_s] = spacePreview;
    }
    if (m_clipWatcher)
        context[u"clipboard"_s] = m_clipWatcher->diagnosticStatus();
    // "The clipboard stalls" (官网反馈 dcc3b147): how long its history is, a
    // count only.
    if (m_clipStore && m_clipStore->isOpen()) {
        QJsonObject clipboard = context[u"clipboard"_s].toObject();
        clipboard[u"history_entries"_s] = static_cast<qint64>(m_clipStore->clips().size());
        clipboard[u"history_groups"_s] = static_cast<qint64>(m_clipStore->groups().size());
        context[u"clipboard"_s] = clipboard;
    }
    // "Win顺 uses a lot of memory" (GitHub #459): what holds the memory
    // from going back, here; where it is, on the export thread below.
    if (m_idleTrim)
        context[u"idle_trim"_s] = m_idleTrim->status();
    // File-dialog integration switches (no paths, titles or excluded app names).
    context[u"dialog"_s] = QJsonObject {
        {u"bar"_s, m_settings.dialogBar},
        {u"bar_place"_s, m_settings.dialogBarPlace},
        {u"jump"_s, m_settings.dialogJump},
        {u"auto_jump"_s, m_settings.dialogAutoJump},
        {u"auto_jump_when"_s, m_settings.dialogAutoJumpWhen},
        {u"remember_folder"_s, m_settings.dialogRememberFolder},
        {u"typing"_s, m_settings.dialogTyping},
        {u"hover"_s, m_settings.dialogBarHover},
        {u"suggestions"_s, m_settings.dialogBarSuggestions},
        {u"excluded_apps_count"_s, static_cast<int>(m_settings.dialogBarExcludedApps.size())},
        {u"custom_rules"_s, dialogrules::any()},
        {u"elevated_nav"_s, !m_serviceNav ? u"off"_s
            : m_serviceNav->reach() == ServiceDialogNav::Reach::Available ? u"available"_s
            : m_serviceNav->reach() == ServiceDialogNav::Reach::OtherCopy ? u"other-copy"_s
            : m_serviceNav->reach() == ServiceDialogNav::Reach::NoService ? u"no-service"_s
                                                                          : u"unavailable"_s},
    };
    // Installed plugins: id, version, switched on (nothing else: no settings, no paths).
    if (m_pluginHost) {
        QJsonArray plugins;
        for (const plugin::Entry& e : m_pluginHost->catalog().entries())
            plugins.append(QJsonObject {{u"id"_s, e.id}, {u"version"_s, e.manifest ? e.manifest->version : QString()},
                {u"enabled"_s, m_pluginHost->catalog().enabled(e.id)}, {u"usable"_s, e.usable()}});
        context[u"plugins"_s] = plugins;
    }
    // Why a plugin is behind (2026-11-30: one 16 versions old): the
    // switches, the last check and each plugin against the list.
    context[u"updates"_s] = QJsonObject {{u"app_automatic"_s, m_settings.autoUpdate},
        {u"plugins"_s, m_pluginUpdates ? m_pluginUpdates->facts() : QJsonObject()}};
    // "It downloads without the proxy, not with it" (GitHub #594):
    // which proxy Win顺 goes through and what Windows has set, no address.
    context[u"network"_s] = http::proxyFacts();
    // "The screenshot key does nothing" with only a journal to go on:
    // which keys each plugin holds (the screenshot's), those Windows
    // refused, and who has Win+S, Win+Shift+S, Win+V and PrtScn.
    {
        QJsonObject held;
        for (const auto& [plugin, keys] : m_pluginHotkeys)
            held.insert(plugin, QJsonArray::fromStringList(keys));
        QStringList refused = m_settingHotkeyErrors.keys(); // "plugin/key"
        refused.sort();
        context[u"hotkeys"_s] = QJsonObject {{u"plugins"_s, held},
            {u"plugin_refused"_s, QJsonArray::fromStringList(refused)}, {u"win_s"_s, m_winSState}, {u"win_shift_s"_s, m_settings.winShiftS},
            {u"win_v"_s, m_winVState}, {u"explorer_without_s"_s, winv::releasedByExplorer(L'S')},
            {u"explorer_without_v"_s, winv::releasedByExplorer(L'V')},
            // PrintScreenKeyForSnippingEnabled: anything but 0 is the Snipping Tool's.
            {u"print_screen_snipping"_s, printscreen::encode(printscreen::read())}};
    }
    const QString appDir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
    const QString dataFolder = Settings::dataDir();
    const QString indexFolder = m_indexDir.isEmpty() ? m_settings.indexDir() : m_indexDir;
    const bool portable = !Settings::portableFolder().isEmpty();
    const auto kind = update::installKind(appDir, portable);
    const QString installKind = kind == update::Kind::Portable    ? u"portable"_s
                              : kind == update::Kind::AllUsers    ? u"all-users"_s
                              : kind == update::Kind::CurrentUser ? u"current-user"_s
                              : kind == update::Kind::Scoop       ? u"scoop"_s
                                                                  : u"other"_s;
    const QString serviceFolder = QDir(QString::fromStdWString(win32::expandEnvironment(L"%ProgramData%")))
                                      .filePath(u"WinShun"_s);
    const QString updatesFolder = update::updatesFolder(kind, Settings::profile(), Settings::portableFolder(),
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));
    m_diagnosticsExporting = true;
    m_diagnosticsExport = std::jthread([this, log, context = std::move(context), index, appDir, dataFolder, indexFolder,
                                           portable, installKind, serviceFolder, updatesFolder,
                                           launcherPages = m_launcherPages, clipPages = m_clipPages, barPages = m_barPages,
                                           done = std::move(done)]() mutable {
        diagnostics::Exported exported;
        try {
            context[u"file_index_ready"_s] = index->state() == IndexService::State::Ready;
            context[u"file_index_entries"_s] = static_cast<qint64>(index->itemCount());
            HealthMonitor::Blocks indexBlocks; // addresses only: compared with, never read
            std::uint64_t indexTables = 0;
            if (const auto files = index->index()) {
                const auto lock = files->readLock();
                const auto use = files->memoryUse();
                indexBlocks = files->memoryBlocks();
                indexTables = use.folderRecords + use.childTables + use.intern;
                context[u"file_index_storage"_s] = QJsonObject {
                    {u"slots"_s, qint64(files->slotCount())}, {u"live"_s, qint64(files->liveCount())},
                    {u"entries_bytes"_s, qint64(use.entries)}, {u"times_bytes"_s, qint64(use.times)},
                    {u"names_bytes"_s, qint64(use.names)}, {u"private_chunks_bytes"_s, qint64(use.privateChunks)},
                    {u"mapped_file_bytes"_s, qint64(use.mappedFiles)}, {u"mapping_failures"_s, qint64(use.mappingFailures)},
                    {u"folder_tables_bytes"_s, qint64(use.folderRecords)},
                    {u"child_tables_bytes"_s, qint64(use.childTables)}, {u"intern_bytes"_s, qint64(use.intern)}};
            }
            // The 运行状况 page's breakdown as of now (the settings window is
            // up for this export, so its own share is in "windows").
            context[u"memory"_s] = HealthMonitor::snapshot(std::move(indexBlocks), indexTables,
                static_cast<std::uint64_t>(ThumbnailProvider::cachedBytes() + ClipThumbnailProvider::cachedBytes()),
                keptBlocks(launcherPages, clipPages, barPages, m_keptMost.load()));
            context[u"file_index_refreshing"_s] = index->isRefreshing();
            context[u"content"_s] = index->contentIndexer()->diagnosticStatus();
            QJsonArray disks;
            for (const auto& root : index->volumeRoots()) {
                const VolumePlacement placement = placementOf(root);
                disks.append(QJsonObject {{u"volume"_s, QString::fromStdWString(root)},
                    {u"type"_s, placement.seeks ? u"HDD-or-unknown"_s : u"SSD"_s}});
            }
            context[u"disks"_s] = disks;
            // Every local drive, and whether the index holds it: "a file on
            // D: is not found" is told from here (no labels: they may name
            // the user or their work).
            QJsonArray drives;
            const std::vector<std::wstring> indexedRoots = index->volumeRoots();
            const DWORD mask = ::GetLogicalDrives();
            for (int i = 2; i < 26; ++i) {
                if (!(mask & (1u << i)))
                    continue;
                const wchar_t root[] = {static_cast<wchar_t>(L'A' + i), L':', L'\\', 0};
                const UINT type = ::GetDriveTypeW(root);
                if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
                    continue;
                const std::wstring_view letter(root, 2);
                wchar_t fileSystem[MAX_PATH + 1] {};
                const bool ready = ::GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fileSystem, MAX_PATH + 1);
                const DWORD notReady = ready ? ERROR_SUCCESS : ::GetLastError(); // locked (BitLocker), no media
                wchar_t device[MAX_PATH] {};
                const std::wstring name(letter);
                const bool subst = ::QueryDosDeviceW(name.c_str(), device, MAX_PATH) > 0
                    && std::wstring_view(device).starts_with(L"\\??\\");
                drives.append(QJsonObject {{u"root"_s, QString::fromWCharArray(root, 2)},
                    {u"type"_s, type == DRIVE_REMOVABLE ? u"removable"_s : u"fixed"_s},
                    {u"external"_s, isExternalVolume(letter)},
                    {u"system_disk"_s, isSystemDiskVolume(letter)},
                    {u"subst"_s, subst},
                    {u"file_system"_s, QString::fromWCharArray(fileSystem)},
                    {u"not_ready_error"_s, static_cast<qint64>(notReady)},
                    {u"indexed"_s, std::ranges::any_of(indexedRoots,
                                       [&](const std::wstring& r) { return win32::equalsIgnoreCase(r, letter); })}});
            }
            context[u"drives"_s] = drives;
            QJsonArray unready;
            for (const UnreadyVolume& v : index->unreadyVolumes()) {
                unready.append(QJsonObject {{u"root"_s, QString::fromStdWString(v.root)},
                    {u"error"_s, static_cast<qint64>(v.error)}});
            }
            if (!unready.isEmpty())
                context[u"unready_volumes"_s] = unready;
            // How the displays are set up, off the UI thread (the event log, the drivers' keys).
            QJsonObject display = context[u"display"_s].toObject();
            display[u"monitors"_s] = diagnostics::monitors();
            display[u"graphics_settings"_s] = diagnostics::graphicsSettings();
            display[u"driver_settings"_s] = diagnostics::driverSettings();
            display[u"display_events"_s] = diagnostics::displayEvents();
            // Whether Windows says it draws its materials (GitHub #690): beside "materials" and "energy_saver".
            display[u"effects"_s] = diagnostics::windowEffects();
            context[u"display"_s] = display;
            // Who may refuse to start Win顺's programs (a plugin's "错误 5").
            context[u"security"_s] = QJsonObject {{u"products"_s, diagnostics::securityProducts()},
                {u"blocks"_s, diagnostics::programBlocks()}};
            // Autostart task, Run key, StartupApproved and RUNASADMIN state (no user names or personal paths).
            context[u"autostart"_s] = autostart::diagnosticStatus();
            // Office / PDF preview handlers registered on this PC and recent failures (GitHub #764).
            context[u"preview"_s] = FilePreview::diagnosticStatus();
            // Disk usage by WinShun's own categories (bytes only, no paths or filenames).
            context[u"storage"_s] = diagnostics::storageSummary(appDir, dataFolder, indexFolder, portable, installKind);
            // Installed OCR runtime and active recognition model (built-in id only, no custom paths).
            context[u"ocr"_s] = ocr::diagnosticStatus(appDir);
            exported = diagnostics::exportArchive(*log, dataFolder, serviceFolder, std::move(context), updatesFolder);
        } catch (...) {
            qWarning("WinShun: diagnostics export threw an unexpected exception");
            exported.error = QCoreApplication::translate("ws::diagnostics", "生成诊断包失败");
        }
        QMetaObject::invokeMethod(this, [this, exported, done = std::move(done)] {
            m_diagnosticsExporting = false;
            if (done)
                done(exported.error);
            if (m_settingsEditor && (!done || m_settingsEditor->diagnosticsBusy()))
                m_settingsEditor->finishDiagnosticsExport(exported.error);
            if (exported.error.isEmpty())
                shell::open(QFileInfo(exported.path).absolutePath());
        }, Qt::QueuedConnection);
    });
}

} // namespace ws
