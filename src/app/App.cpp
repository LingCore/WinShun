// App: starting up, its windows, how they look, and the settings taken in. The rest of it is in AppHotkeys.cpp,
// AppLauncherWindow.cpp, AppClipboardWindow.cpp, AppTyping.cpp, AppDialogs.cpp, AppSettingsWindow.cpp, AppIndex.cpp,
// AppPlugins.cpp, AppAi.cpp and AppTray.cpp.
#include "App.h"
#include "AppParts.h"
#include "DialogMemory.h"
#include "DialogRuleStore.h"
#include "platform/PluginHotkeys.h"
#include "platform/PointerWatch.h"
#include "platform/ServiceCaptureSurface.h"
#include "KeyPresser.h"
#include "UiLanguage.h"
#include "DoubleTapAction.h"
#include "TrayAction.h"
#include "UiFont.h"
#include "UiSize.h"
#include "AdminDialogHint.h"
#include "AdminTapHint.h"
#include "WebSearchProvider.h"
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
#include "ClipboardDisplay.h"
#include "DialogBar.h"
#include "Diagnostics.h"
#include "DisplayDiagnostics.h"
#include "Favorites.h"
#include "FileIconProvider.h"
#include "FilePreview.h"
#include "VideoView.h"
#include "QuickLook.h"
#include "ThumbnailProvider.h"
#include "ClipThumbnailProvider.h"
#include "DropPie.h"
#include "DropPieHelper.h"
#include "FolderMenu.h"
#include "History.h"
#include "Host.h"
#include "TranslateText.h"
#include "IndexFolder.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "LauncherNavigation.h"
#include "McpServer.h"
#include "McpTools.h"
#include "MissingFiles.h"
#include "Onboarding.h"
#include "MovedPlugins.h"
#include "PhosphorGlyph.h"
#include "Placement.h"
#include "PluginCommands.h"
#include "PluginSettings.h"
#include "PluginUiManager.h"
#include "PluginUpdates.h"
#include "ProxyAddress.h"
#include "SavedFile.h"
#include "SavedWindowSize.h"
#include "SearchEngine.h"
#include "Secrets.h"
#include "ServiceVolumeAccess.h"
#include "ShortcutAgain.h"
#include "SettingsCommand.h"
#include "SettingsEditor.h"
#include "SeasonalTheme.h"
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
#include "platform/ComWorker.h"
#include "platform/Credentials.h"
#include "platform/DialogJump.h"
#include "platform/DisplaySetup.h"
#include "platform/SecuritySetup.h"
#include "platform/ExternalPreview.h"
#include "platform/EverythingServer.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Foreground.h"
#include "platform/Http.h"
#include "platform/HardFaults.h"
#include "platform/HotPages.h"
#include "platform/IdleTrim.h"
#include "platform/IniStore.h"
#include "platform/ThreadQos.h"
#include "platform/CpuBusy.h"
#include "platform/UiStall.h"
#include "platform/MemoryReport.h"
#include "BackgroundStatus.h"
#include "HealthMonitor.h"
#include "platform/Integrity.h"
#include "platform/KeyListener.h"
#include "platform/MessageWindow.h"
#include "platform/PlainHotkeys.h"
#include "platform/NetworkNotifier.h"
#include "platform/ScreenScale.h"
#include "CaptureSurfaceProtocol.h"
#include "platform/ServiceDialogNav.h"
#include "platform/ServiceKeyListener.h"
#include "platform/Shell.h"
#include "platform/ShellContextMenu.h"
#include "platform/ShellMenu.h"
#include "platform/SiteIcons.h"
#include "SwitchPlugin.h"
#include "platform/TypeToSearch.h"
#include "platform/FolderViewHit.h"
#include "platform/SelectionMark.h"
#include "platform/TaskbarSearch.h"
#include "platform/TextCaret.h"
#include "platform/VolumeNotifier.h"
#include "platform/WinV.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"
#include "platform/HotkeyText.h"

#include <QClipboard>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QJsonObject>
#include <QVersionNumber>
#include <QGuiApplication>
#include <QPixmapCache>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QStyleHints>
#include <QSurfaceFormat>
#include <QWinEventNotifier>

#include <windows.h>
#include <tlhelp32.h>

#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws::appparts {

bool localSendNeedsUpdate(const plugin::Catalog& catalog)
{
    const auto* entry = catalog.find(u"winshun.localsend"_s);
    return entry && entry->manifest && QVersionNumber::fromString(entry->manifest->version) < QVersionNumber(1, 0, 1);
}

QScreen* screenOf(HMONITOR monitor)
{
    for (QScreen* screen : QGuiApplication::screens()) {
        const auto* native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
        if (native && native->handle() == monitor)
            return screen;
    }
    return QGuiApplication::primaryScreen();
}

void reconcileScreenScale(const char* when)
{
    static QElapsedTimer told;
    if (told.isValid() && told.elapsed() < 10'000)
        return;
    const int stale = screenscale::reconcile();
    if (stale == 0)
        return;
    told.start();
    diagnostics::record(u"screen-scale-reread"_s,
        {{u"when"_s, QString::fromLatin1(when)}, {u"stale_screens"_s, std::max(stale, 0)}, {u"qt_told"_s, stale > 0}});
    qWarning("Screens: Qt has %d screen(s) at a scale that is not the monitor's (%s); %s", std::max(stale, 0), when,
        stale > 0 ? "told to read the monitors again" : "its observer of display changes was not found");
}

QList<std::pair<QString, QString>> favoriteKeywords(const Favorites& favorites)
{
    QList<std::pair<QString, QString>> keywords;
    for (const Favorite& f : favorites.items()) {
        if (!f.keyword.isEmpty())
            keywords.append({f.keyword, f.name});
    }
    return keywords;
}

bool serviceAbsent(ntfs::ServiceState state)
{
    return state == ntfs::ServiceState::NotInstalled || state == ntfs::ServiceState::Disabled
        || state == ntfs::ServiceState::Stopped;
}

bool serviceLongAbsent(ntfs::ServiceState state)
{
    return state == ntfs::ServiceState::NotInstalled || state == ntfs::ServiceState::Disabled;
}

AccessChoice chooseVolumeAccess(const QString& mode)
{
    AccessChoice choice;
    const bool elevated = integrity::processElevated();
    if (elevated && mode != u"service" && mode != u"walk") {
        choice.access = std::make_shared<ntfs::DirectVolumeAccess>();
        return choice;
    }
    if (mode == u"walk") {
        choice.access = std::make_shared<ntfs::NoVolumeAccess>();
        return choice;
    }
    // auto and service; direct too while not running as administrator (the
    // settings offer the restart), rather than nothing.
    choice.wantsService = true;
    choice.state = ntfs::ServiceVolumeAccess::state();
    auto service = std::make_shared<ntfs::ServiceVolumeAccess>();
    if (serviceAbsent(choice.state)) {
        choice.why = kServiceNotRunning;
        choice.access = std::make_shared<ntfs::NoVolumeAccess>();
        return choice;
    }
    if (service->probe()) {
        choice.access = std::move(service);
        return choice;
    }
    choice.why = QString::fromStdWString(service->lastError());
    qWarning("WinShun: the index service is not used: %ls (pipe %ls)", service->lastError().c_str(),
        service->pipeName().c_str());
    choice.access = std::make_shared<ntfs::NoVolumeAccess>();
    return choice;
}

bool isDarkMode()
{
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

QString statePath()
{
    return Settings::dataDir() + u"\\state.ini"_s;
}

void styleWindow(QWindow* window, bool backdrop)
{
    win::styleFramelessWindow(window, backdrop);
}

HealthMonitor::Blocks keptBlocks(const std::shared_ptr<HotPages>& launcher, const std::shared_ptr<HotPages>& clipboard,
    const std::shared_ptr<HotPages>& bar, std::size_t most)
{
    const PageSet kept = HotPages::kept({launcher.get(), clipboard.get(), bar.get()}, most);
    HealthMonitor::Blocks blocks;
    blocks.reserve(kept.ranges().size());
    for (const PageSet::Range& r : kept.ranges())
        blocks.emplace_back(reinterpret_cast<const void*>(r.start), r.bytes);
    return blocks;
}

const plugin::Command* commandOf(const plugin::Catalog& catalog, const QString& pluginId, const QString& commandId)
{
    const plugin::Entry* entry = catalog.find(pluginId);
    if (!entry || !entry->manifest)
        return nullptr;
    const auto command = std::ranges::find(entry->manifest->commands, commandId, &plugin::Command::id);
    return command == entry->manifest->commands.end() ? nullptr : &*command;
}

QString shortcutRuns(const plugin::Catalog& catalog, const QString& pluginId, const QString& commandId)
{
    const plugin::Command* command = commandOf(catalog, pluginId, commandId);
    return command ? command->shortcutRuns : QString();
}

winv::Origin winKeyOrigin(bool initial)
{
    if (!initial)
        return winv::Origin::Toggle;
    return Settings::profile().isEmpty() ? winv::Origin::Startup : winv::Origin::StartupOtherProfile;
}

QString searchBoxHiddenName(taskbar::SearchBox::Hidden why)
{
    static const char* const names[] = {"", "pending", "notaskbar", "unreadable", "offscreen", "vertical", "noroom"};
    return QString::fromLatin1(names[static_cast<int>(why)]);
}

QString searchBoxFormName(std::optional<taskbar::Form> form)
{
    if (!form)
        return {};
    static const char* const names[] = {"box", "label", "icon"};
    return QString::fromLatin1(names[static_cast<int>(*form)]);
}

} // namespace ws::appparts

namespace ws {

using namespace appparts;

namespace {

// `folders`: only the chosen ones are indexed (App::foldersInEffect, GitHub #52).
IndexService::Options indexOptions(const Settings& settings, bool folders)
{
    IndexService::Options options;
    options.rules = settings.crawlRules();
    options.hidden = settings.hiddenRules();
    options.includeRemovable = settings.includeRemovableDrives;
    if (settings.selectedDrives) {
        options.selectedDrives.emplace();
        for (const QString& root : *settings.selectedDrives)
            options.selectedDrives->push_back(root.toStdWString());
    }
    options.rescanOnStartup = settings.rescanOnStartup;
    options.shares = settings.shareOptions();
    // The local disks' contents ([Content] Index), and each share's on its own
    // (GitHub #114). Neither: the index is cleared.
    const bool shareContent = std::ranges::any_of(options.shares.shares, &ShareConfig::content);
    options.content.enabled = settings.contentSearch && (settings.contentIndex || shareContent);
    options.content.local = settings.contentIndex;
    options.contentPaused = settings.contentIndexPaused;
    options.contentWhenIdle = settings.contentIndexWhenIdle;
    options.content.extensions = settings.contentExtensions;
    options.content.sizeLimits = settings.contentSizeLimits();
    options.content.includeLowPriority = settings.contentInLowPriority;
    options.content.documents = settings.contentDocuments;
    options.content.hidden = options.hidden;
    options.content.unread = settings.ownFolders();
    for (const QString& path : settings.contentFolders)
        options.content.localFolders.push_back(Settings::indexFolderPath(path));
    if (folders)
        options.folders = settings.indexFolderPaths();
    else
        options.extraFolders = settings.indexFolderPaths();
    options.followIndexedLinks = settings.followIndexedLinks;
    options.folderVerifyEvery = std::chrono::hours(settings.folderVerifyHours);
    return options;
}

// The index service (GitHub #21) comes up a moment after the user's Win顺 at
// login: the index waits this long for it (IndexService::Options::accessWaitMs)
// rather than walk a volume whose journal position it has, probing on the
// graduated schedule in ntfs::serviceRetryDelay() meanwhile and every
// kServiceRecheck once healthy in use.
constexpr auto kServiceWait = 30s;

// A program run as administrator stays in front this long before it is told
// of (AdminTapHint): Alt+Tab past Task Manager says nothing.
constexpr auto kAdminTapDwell = 1500ms;

} // namespace

App::App()
{
    m_settingsReload.setSingleShot(true);
    m_settingsReload.setInterval(400ms); // editors often write a file in several steps
    connect(&m_settingsReload, &QTimer::timeout, this, &App::reloadSettings);
    m_indexOptionsApply.setSingleShot(true);
    m_indexOptionsApply.setInterval(1s);
    connect(&m_indexOptionsApply, &QTimer::timeout, this, [this] {
        // 索引哪些地方 and the folders are settings too: no telling the user what they chose.
        m_foldersInEffect = foldersInEffect(m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None);
        if (m_foldersInEffect)
            takeDefaultIndexFolders();
        m_index->setOptions(indexOptions(m_settings, m_foldersInEffect));
        tellLauncherFolders();
        refreshIndexAccess();
        refreshFolderStatuses();
    });
    m_darkFrameGuard.setInterval(10ms);
    connect(&m_darkFrameGuard, &QTimer::timeout, this, [this] {
        if (m_darkFrameWatch.elapsed() < 50) // Qt's own, after some 5 ms, first
            return;
        // Qt sets every window's, so every native window here: the notices,
        // panels and menus too, shown or not.
        for (QWindow* window : QGuiApplication::topLevelWindows()) {
            if (window->handle() && win::isDarkFrame(window) != m_darkFrame)
                win::setDarkFrame(window, m_darkFrame);
        }
        if (m_darkFrameWatch.elapsed() > 1000)
            m_darkFrameGuard.stop();
    });
    m_holdTimer.setInterval(std::chrono::milliseconds(hotkeysteps::kPollMs));
    connect(&m_holdTimer, &QTimer::timeout, this, &App::checkClipboardHold);
    m_cliTallyTimer.setSingleShot(true);
    m_cliTallyTimer.setInterval(500ms);
    connect(&m_cliTallyTimer, &QTimer::timeout, this, &App::refreshCliTally);
    m_contentStatusTimer.setInterval(2s);
    connect(&m_contentStatusTimer, &QTimer::timeout, this, [this] {
        if (!m_settingsWindow || !m_settingsWindow->isVisible())
            return;
        // Only Scope page (or active Settings search) displays content index / share / folder statuses.
        const bool searching = m_settingsWindow->property("searching").toBool();
        const int page = m_settingsWindow->property("currentPage").toInt();
        const int scopePage = m_settingsWindow->property("scopePage").toInt();
        if (!searching && page != scopePage)
            return;
        refreshContentIndexStatus();
        refreshShareStatuses(); // counts while reading
        refreshFolderStatuses(); // "10 分钟前" moves on
    });
    m_serviceRetry.setSingleShot(true); // serviceProbed() starts the next
    connect(&m_serviceRetry, &QTimer::timeout, this, &App::probeService);
    m_settingsUnload.setSingleShot(true);
    m_settingsUnload.setInterval(m_settingsUnloadMs);
    connect(&m_settingsUnload, &QTimer::timeout, this, &App::unloadClosedSettings);
    m_idleCacheTrim.setSingleShot(true);
    m_idleCacheTrim.setInterval(60s);
    connect(&m_idleCacheTrim, &QTimer::timeout, this, [this] {
        ThumbnailProvider::trimCache(4LL * 1024 * 1024);
        ClipThumbnailProvider::trimCache(4LL * 1024 * 1024);
        FileIconProvider::trimCache(4LL * 1024 * 1024);
        PhosphorGlyph::clearMaskCache();
        QPixmapCache::clear();
        if (m_qml)
            m_qml->collectGarbage();
        if (m_idleTrim)
            m_idleTrim->poke();
    });
    if (qGuiApp) {
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive)
                m_idleCacheTrim.stop();
            else
                m_idleCacheTrim.start();
            if (m_typing)
                m_typing->checkFront();
        });
    }
}

App::~App()
{
    FilePreview::setDiagnosticsExporter({});
    VideoView::setFallbackDecoder({});
    VideoView::setPluginOpener({});
    VideoView::setSoundPersistence(1.0, false, {});
    // Hidden first, while everything it reaches is still there: its reset
    // (SettingsWindow.resetForReopen) then, never from inside its destructor.
    if (m_settingsWindow)
        m_settingsWindow->hide();
    m_uiStall.reset(); // closing may take its time: not a stall
    m_cpuBusy.reset();
    // The plugins told to go while all they may still ask for is here: a
    // plugin's last call (the screenshot giving its keys back) reaches the
    // tools of setUpAppTools. Left to the host's destructor, that came after
    // the members those tools use were gone (a crash on the way out wherever
    // aboutToQuit had not ended them first: the onboarding probe with the
    // screenshot installed). Nothing more to do where aboutToQuit did.
    if (m_pluginUi) {
        m_pluginUi->closeAll();
        m_pluginUi.reset();
    }
    if (m_pluginHost)
        m_pluginHost->shutdown(::GetSystemMetrics(SM_SHUTTINGDOWN) == 0);
    m_clipDisplay.reset();
    delete m_onboardingWindow.data();
    m_onboardingQml.reset();
    m_onboarding.reset();
    m_onboardingEditor.reset();
    m_onboardingFrame.reset();
    if (m_launcher)
        m_launcher->setSwitches(nullptr, {});
    m_switches.reset();
    m_switchPlugin.reset();
    cancelTypingSelection();
    hideSelectionMark();
    m_typingWorker.reset();
    m_selectionMark.reset();
    if (m_launcherFrontHook)
        ::UnhookWinEvent(m_launcherFrontHook);
    g_launcherApp = nullptr; // a change of the front queued already finds no one
    m_clipImport.reset(); // its thread joined before the history it fills goes
    siteicons::shutdown(); // an icon arriving now would be told to no one
    m_keyRouter.reset(); // no keys taken from here on
    m_launcherRouting.router.reset();
    m_copilotKey.reset();
    m_numberKeyHook.reset();
    m_drainingNumberKeyHook.reset();
    m_drainingRouters.clear();
    m_launcherRouting.draining.clear();
    m_holdWatch.reset();
    m_drainingWatch.reset();
    m_keyListenerMode = -1; // recorder teardown must not recreate input listeners
    plainkeys::setChanged(nullptr); // hotkeys let go of from here on change nothing
    m_serviceKeyListener.reset();
    m_keyListener.reset(); // no double click told to the folder menu
    // DialogJump's worker may be asking m_serviceNav about an elevated dialog,
    // and its hooks reach the bar: it goes while both are here (joined), the
    // bar and then the navigator at the end, as applyDialogs does.
    m_dialogJump.reset();
    if (m_screenshotAsk && m_screenshotAsk->window)
        delete m_screenshotAsk->window.data(); // before the QML engine, and before its frame
    m_screenshotAsk.reset();
    if (m_settingsAsk && m_settingsAsk->window)
        delete m_settingsAsk->window.data(); // likewise
    m_settingsAsk.reset();
    // The AI's host asks the app (to close that card) while it goes: it goes
    // before the members the app's own order would take first.
    m_aiBridge.reset();
    m_mcpServer.reset();
    m_mcpHost.reset();
    m_mcpEngine.reset();
    m_mcpContentEngine.reset();
    delete m_noticeWindow.data();
    m_noticeFrame.reset();
    delete m_pointerNote.data();
    delete m_folderMenuWindow; // before its view-model and the QML engine
    m_folderMenu.reset();
    delete m_dropPieWindow; // likewise
    m_dropPie.reset();
    delete m_settingsWindow; // before the QML engine it was created with
    m_settingsWindow = nullptr;
    if (m_settingsQml) {
        m_settingsQml->setIncubationController(nullptr);
        m_settingsQml.reset();
    }
    if (m_dialogPreview) {
        m_dialogPreview->close();
        delete m_dialogPreview->window();
    }
    delete m_barWindow;
    delete m_clipWindow;
    m_dialogBar.reset(); // after its window
    m_dialogPreview.reset(); // after the bar
    m_dialogPreviewFrame.reset();
    m_serviceNav.reset(); // after the two that use it (members would go the other way round)
}

bool App::start(const StartOptions& options)
{
    if (QThreadPool* global = QThreadPool::globalInstance()) {
        global->setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 4, 8));
        global->setExpiryTimeout(15'000);
    }
    m_clipDisplayProbe = options.clipboardDisplayProbe;
    m_settingsProbe = options.settingsProbe;
    m_mcpPipe = options.mcpPipe;
    ocr::setComponentsRoot(Settings::dataDir() + u"/components"_s);
    if (QThreadPool* global = QThreadPool::globalInstance()) {
        const QString root = ocr::componentsRoot();
        global->start([root] { ocr::sweepLeftovers(root); });
    }
    const bool firstRun = !Settings::exists();
    // Updated from a version without the clipboard history: tell about it once.
    const bool clipboardIsNew = !firstRun && !Settings::hasClipboardSettings();
    m_settings.load();
    if (m_settings.unread)
        m_settingsReload.start(); // until it can be read: reloadSettings
    filemanager::setProgramMemory(statePath()); // a portable file manager seen running is known when closed too
    filemanager::setRustyfilesOff([app = QPointer(this)] { // on the file-manager workers
        QMetaObject::invokeMethod(qApp, [app] { if (app) app->rustyfilesStateOff(); }, Qt::QueuedConnection);
    });
    uifont::apply(m_settings.uiFont); // before QML text items take their default font
    applyAutostartLevel(); // may set the mode (an old elevated task): before the index is made
    applyAppearance(); // before any window: the first frame is already in the chosen theme and language
    m_ocrPackage = std::make_unique<OcrPackage>();
    m_renderer = Settings::resolveRenderer(m_settings.renderer);
    if (m_renderer == u"software")
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    else if (m_renderer == u"d3d11")
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    // The software renderer draws a window with an alpha channel as a layered
    // window, which DWM puts no backdrop behind.
    SystemTheme::setBackdropAvailable(m_renderer == u"d3d11" && win::backdropSupported());
    if (SystemTheme::backdropAvailable()) {
        // Grey-scale text, not ClearType: a window see-through to Mica has
        // alpha 0 under its text, and subpixel glyphs blended there come out
        // with colour fringes, blue and orange the wrong way round (GitHub
        // #12). Qt draws them only where the ClearType tuner was run
        // (HKLM Avalon.Graphics\DISPLAY1 PixelStructure). For every window
        // and from the start: the transparency can be turned on at any
        // time, and the text items copy the application font when made.
        QFont font = QGuiApplication::font();
        font.setStyleStrategy(QFont::StyleStrategy(font.styleStrategy() | QFont::NoSubpixelAntialias));
        QGuiApplication::setFont(font);
    }

    if (options.elevateAfterUpdate)
        elevateOnceUpdated();
    ntfs::ServiceVolumeAccess::start(); // it stopped with the last Win顺
    if (!m_settings.onboardingComplete)
        return showOnboarding(options);
    return startRuntime(options, firstRun, clipboardIsNew);
}

namespace {

// The process that started this one: Setup's, for --setup-page (for an
// install that asks for administrator rights, its unelevated first process,
// which starts the programs run as the user and lasts until Setup ends).
DWORD parentProcessId()
{
    const win32::UniqueHandle snapshot(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry {sizeof entry};
    const DWORD self = ::GetCurrentProcessId();
    if (snapshot.valid() && ::Process32FirstW(snapshot.get(), &entry)) {
        do {
            if (entry.th32ProcessID == self)
                return entry.th32ParentProcessID;
        } while (::Process32NextW(snapshot.get(), &entry));
    }
    return 0;
}

} // namespace

bool App::showOnboarding(const StartOptions& options)
{
    // Made first, so that a second start finds it at once: what it hands
    // over waits until the guide below is made (sendToRunningInstance waits
    // for the answer). Setup's Finish says "show" (the guide comes up), Finish
    // with "run Win顺" unticked says "quit"; any other start brings the guide
    // up, there being nothing else yet to show.
    MessageWindow::Callbacks guide;
    guide.commandReceived = [this](const QString& command) {
        if (command == u"quit")
            QCoreApplication::exit(0);
        else
            revealOnboarding();
    };
    m_guideMessages = std::make_unique<MessageWindow>(std::move(guide));
    m_onboarding = std::make_unique<Onboarding>(m_settings);
    m_onboardingFrame = std::make_unique<WindowFrame>(true);
    m_onboardingQml = std::make_unique<QQmlApplicationEngine>();
    m_onboardingQml->addImageProvider(u"fileicon"_s, new FileIconProvider);
    m_onboardingQml->setInitialProperties({
        {u"setup"_s, QVariant::fromValue(m_onboarding.get())},
        {u"frame"_s, QVariant::fromValue(m_onboardingFrame.get())},
    });
    m_onboardingQml->loadFromModule(u"WinShun"_s, u"OnboardingWindow"_s);
    const auto roots = m_onboardingQml->rootObjects();
    if (roots.isEmpty())
        return false;
    auto* window = qobject_cast<QQuickWindow*>(roots.constFirst());
    if (!window)
        return false;
    m_onboardingWindow = window;
    window->setObjectName(u"onboardingWindow"_s);
    m_onboardingFrame->setWindow(window);
    m_onboardingFrame->setFixedSize(true); // as large as what it holds (OnboardingWindow.qml), within the screen
    m_onboarding->setWindow(window);
    styleWindow(window, SystemTheme::backdropAvailable());
    win::setDarkFrame(window, isDarkMode());
    const QRect area = QGuiApplication::primaryScreen()->availableGeometry();
    window->setPosition(area.center() - QPoint(window->width() / 2, window->height() / 2));
    connect(m_onboarding.get(), &Onboarding::accepted, this, [this, options] {
        m_settings = m_onboarding->settings();
        m_guideMessages.reset(); // the runtime's own takes over (startRuntime)
        StartOptions quiet;
        quiet.background = true;
        if (!startRuntime(quiet, true, false, true)) {
            QCoreApplication::exit(1);
            return;
        }
        if (!m_settings.onboardingCapturePending || !m_pluginHost) {
            finishOnboarding(options);
            return;
        }
        m_onboardingEditor = std::make_unique<SettingsEditor>(m_settings, m_renderer);
        m_onboardingEditor->setWindow(m_onboardingWindow);
        connect(m_onboardingEditor.get(), &SettingsEditor::edited, this, &App::settingsEdited);
        auto* plugins = m_onboardingEditor->plugins();
        plugins->setLocale(m_language);
        plugins->setHost(m_pluginHost.get());
        m_onboarding->attachPlugins(plugins, m_pluginHost.get());
    });
    connect(m_onboarding.get(), &Onboarding::captureActivated, this, [this] {
        m_settings.onboardingCapturePending = false;
        m_settings.save();
        if (m_onboardingEditor)
            m_onboardingEditor->setSettings(m_settings);
    });
    connect(m_onboarding.get(), &Onboarding::finished, this, [this, options] { finishOnboarding(options); });
    // Started by Setup while its last page is up: the guide would come over
    // that page, and Finish then start Win顺 a second time. It waits for
    // Finish ("show"), made and ready, so that it comes up at once.
    if (options.setupPage) {
        // Should Setup end without a word from Finish (closed some other
        // way, its second start lost), the guide comes up all the same: what
        // it did before it waited.
        const DWORD setup = parentProcessId();
        HANDLE process = setup ? ::OpenProcess(SYNCHRONIZE, FALSE, setup) : nullptr;
        if (!process) {
            qWarning() << "Welcome guide: Setup's process not found, shown at once";
            revealOnboarding();
            return true;
        }
        qInfo() << "Welcome guide: waits for Setup's Finish";
        auto* ended = new QWinEventNotifier(process, window);
        connect(ended, &QObject::destroyed, [process] { ::CloseHandle(process); });
        connect(ended, &QWinEventNotifier::activated, this, [this, ended] {
            ended->setEnabled(false);
            ended->deleteLater();
            QTimer::singleShot(10s, this, [this] {
                if (m_onboardingWindow && !m_onboardingWindow->isVisible()) {
                    qWarning() << "Welcome guide: Setup ended without asking for it, shown";
                    revealOnboarding();
                }
            });
        });
        return true;
    }
    revealOnboarding();
    return true;
}

void App::revealOnboarding()
{
    QQuickWindow* window = m_onboardingWindow;
    if (!window)
        return;
    if (!window->isVisible()) {
        window->setProperty("arriving", true);
        win::expectActivation(window);
        window->show();
    }
    window->raise();
    win::bringToFront(window);
    window->requestActivate();
}

void App::finishOnboarding(const StartOptions& options)
{
    // apply()/finish() can be on the QML call stack. Destroy its window and
    // model on the next turn, after all signals and permission callbacks.
    QTimer::singleShot(0, this, [this, options] {
        if (!m_onboarding)
            return;
        delete m_onboardingWindow.data();
        m_onboardingQml.reset();
        m_onboarding.reset();
        m_onboardingEditor.reset();
        m_onboardingFrame.reset();
        if (options.settings) {
            showSettings([settingsAt = options.settingsAt](QQuickWindow* window) {
                if (!settingsAt.isEmpty())
                    QMetaObject::invokeMethod(window, "showPlace", Q_ARG(QVariant, QVariant(settingsAt)));
            });
        } else {
            // Finishing a visible welcome screen is an explicit interaction,
            // including an installer or login start that originally used --background.
            showLauncher(options.query);
        }
    });
}

bool App::startRuntime(const StartOptions& options, bool firstRun, bool clipboardIsNew, bool fromOnboarding)
{
    const QString dataDir = Settings::dataDir();
    QDir().mkpath(dataDir);
    m_history = std::make_unique<History>(dataDir + u"\\history.txt"_s);
    m_history->load();
    // The dialog bar's pinned folders of old become favorites, once.
    m_favorites = std::make_unique<Favorites>(dataDir + u"\\favorites.json"_s, dataDir + u"\\dialog-pins.txt"_s);
    m_favorites->load();
    connect(m_favorites.get(), &Favorites::changed, this, [this] {
        if (m_pluginHost)
            m_pluginHost->setFavoriteKeywords(favoriteKeywords(*m_favorites));
        applyScreenshots(); // a favorite given the word takes it
        applyMenuCommands();
        applyFavoriteHotkeys(); // one given a shortcut, or gone with its own
        if (m_sync)
            m_sync->soon();
    });
    applyMenuCommands();
    // Sites' icons: fetched when a row of theirs is first shown, not before.
    siteicons::setFolder(dataDir + u"\\icons\\web"_s);
    IndexService::Options indexStart;
    {
        AccessChoice choice = chooseVolumeAccess(m_settings.indexAccess);
        m_serviceWanted = choice.wantsService;
        m_serviceWhy = choice.why;
        m_serviceState = choice.state;
        m_foldersInEffect = foldersInEffect(choice.access->kind() == ntfs::VolumeAccess::Kind::None);
        if (m_foldersInEffect)
            takeDefaultIndexFolders(); // before the settings window and the backups are there
        indexStart = indexOptions(m_settings, m_foldersInEffect);
        // On its way, maybe; not when it is not installed or switched off.
        if (m_serviceWanted && choice.access->kind() == ntfs::VolumeAccess::Kind::None && !serviceLongAbsent(choice.state))
            indexStart.accessWaitMs = static_cast<int>(std::chrono::milliseconds(kServiceWait).count());
        indexStart.volumeAccess = std::move(choice.access);
    }
    m_index = std::make_unique<IndexService>(startIndexFolder(), std::move(indexStart));
    connect(m_index.get(), &IndexService::moveProgress, this, [this](int percent) {
        m_indexMoveProgress = percent;
        if (m_background)
            m_background->setMovePercent(percent);
        refreshIndexFolder();
    });
    connect(m_index.get(), &IndexService::moveFinished, this, &App::indexMoved);
    // Files still in the default place go where the settings say, once read.
    connect(m_index.get(), &IndexService::stateChanged, this, &App::applyIndexFolder);
    connect(m_index.get(), &IndexService::sharesChanged, this, &App::refreshShareStatuses);
    connect(m_index.get(), &IndexService::foldersChanged, this, &App::refreshFolderStatuses);
    connect(m_index.get(), &IndexService::stateChanged, this, &App::refreshIdleFolders);
    // Shares that could not be reached are tried again when the network changes.
    m_network = std::make_unique<NetworkNotifier>([index = m_index.get()] { index->shares().networkChanged(); });
    m_idleTrim = std::make_unique<IdleTrim>([this]() -> const char* {
        // A recording: its media thread and its keycaps' low-level hooks
        // touch their pages all the time. Emptied, the next hook call can
        // wait on hard faults past Windows' timeout, and the hook is taken
        // out (GitHub #98).
        if (!m_index || m_index->state() != IndexService::State::Ready)
            return "loading";
        if (m_index->isRefreshing())
            return "catching up";
        if (m_index->readingContent())
            return "reading content";
        if (m_index->moving())
            return "moving";
        return nullptr;
    }, [this] {
        // Up and in use without the focus: the clipboard (the keys routed to
        // it, the focus left where it was), a pinned launcher, a file dialog's bar.
        return (m_clipWindow && m_clipWindow->isVisible() && !m_clipPrewarming.load())
            || (m_launcher && m_launcher->pinned() && launcherShown()) || (m_dialogBar && m_dialogBar->isShown());
    }, [this](IdleTrim::Keep keep) {
        if (const std::shared_ptr<FileIndex> index = m_index ? m_index->index() : nullptr)
            index->trimCaches();
        // What the launcher and the clipboard need to come up stays (HotPages),
        // up to m_keptMost: HotPages::keptBytes() for this computer, less for a probe.
        if (keep == IdleTrim::Keep::Lean)
            return HotPages::kept({m_launcherPages.get(), m_clipPages.get(), m_barPages.get()}, m_keptMost.load());
        // Windows short of memory: more of those, what a use of the launcher
        // needs past its opening (m_usePages), and what every name search
        // reads of the file index from end to end. Given back, they would be
        // other programs' within minutes and come from the disk a page at a
        // time under the first search (GitHub #471). The settings' pages, the
        // pictures and all else go as ever (GitHub #500).
        PageSet pages = HotPages::kept({m_launcherPages.get(), m_clipPages.get(), m_barPages.get(), m_usePages.get()},
            HotPages::keptBytesShort());
        if (const std::shared_ptr<FileIndex> index = m_index ? m_index->index() : nullptr) {
            const auto lock = index->longReadLock();
            pages = pages.united(PageSet::within(index->searchBlocks()));
        }
        return pages;
    });
    // Above the floor it grew past: 16 MiB, half of IdleTrim's default 32. A
    // plugin's process sets its own, lower still (4: a window of rows, or the
    // capture editor), its idle footprint being smaller. What the launcher
    // takes between two of these is mostly rows and windows already closed;
    // left there, it is what the next opening then reads from the disk.
    m_idleTrim->setTrimAbove(std::size_t {16} << 20);
    // Qt's cache of drawn pictures: 4 MB, against the 10 it starts with. The
    // two thumbnail caches hold the rows' pictures, and all of them are emptied
    // when Win顺 is left.
    QPixmapCache::setCacheLimit(4 * 1024);
    // Stuck, with nothing to say where (GitHub #111): from now on the journal has it.
    // With the other threads' calls: showing a window, this thread waits for
    // the one that draws it, and what that one waited for (the disk, the
    // graphics driver) is the whole answer (GitHub #564).
    if (diagnostics::enabled()) {
        m_uiStall = std::make_unique<UiStallWatch>(
            [](const QString& event, QJsonObject details) { diagnostics::record(event, std::move(details)); },
            UiStallWatch::Options {.others = true});
        // And what keeps the processor busy or writes heavily while nothing is
        // asked of Win顺: the busiest threads' calls, which window kept drawing,
        // and automatic self-protection + one-click diagnostics alert if a
        // runaway CPU or disk-write storm persists.
        diagnostics::countFrames();
        m_cpuBusy = std::make_unique<CpuBusyWatch>(
            [](const QString& event, QJsonObject details) { diagnostics::record(event, std::move(details)); },
            CpuBusyWatch::Options {
                .context = &diagnostics::framesDrawn,
                .bulkBytes = [index = m_index.get()]() -> std::uint64_t {
                    const auto* content = index ? index->contentIndexer() : nullptr;
                    return content ? content->bulkStats().bytes : 0;
                },
                .expectedBusy = [index = m_index.get()] {
                    if (!index)
                        return false;
                    if (index->state() != IndexService::State::Ready)
                        return true;
                    if (const auto* content = index->contentIndexer(); content && content->reading())
                        return content->noProgressMs() < 3 * 60 * 1000; // active progressing build; stalled passes still alert
                    return false;
                },
                .onAnomaly = [this](const CpuBusyWatch::Anomaly& anomaly) {
                    QMetaObject::invokeMethod(this, [this, anomaly] {
                        bool autoPaused = false;
                        if (m_index && m_index->contentIndexer() && m_index->contentIndexer()->reading()
                            && !m_index->contentIndexer()->userPaused()) {
                            m_index->contentIndexer()->setUserPaused(true);
                            autoPaused = true;
                        }
                        const qint64 mins = std::max<qint64>(1, (anomaly.seconds + 30) / 60);
                        const qint64 writeMb = static_cast<qint64>(anomaly.writeBytes >> 20);
                        const qint64 readMb = static_cast<qint64>(anomaly.readBytes >> 20);
                        const QString kind = anomaly.kind == CpuBusyWatch::Anomaly::Kind::DiskWrite
                            ? u"disk-write"_s : u"sustained-cpu"_s;
                        qWarning("WinShun: background health anomaly (%ls): %lld s, %.2f cores, write %lld MB, read %lld MB, auto_paused_content=%d",
                            qUtf16Printable(kind), static_cast<long long>(anomaly.seconds), anomaly.cores,
                            static_cast<long long>(writeMb), static_cast<long long>(readMb), autoPaused ? 1 : 0);
                        diagnostics::record(u"health-anomaly"_s,
                            {{u"kind"_s, kind}, {u"seconds"_s, anomaly.seconds}, {u"cores"_s, anomaly.cores},
                                {u"write_mb"_s, writeMb}, {u"read_mb"_s, readMb},
                                {u"auto_paused_content"_s, autoPaused}});
                        if (!m_messages)
                            return;
                        const QString title = anomaly.kind == CpuBusyWatch::Anomaly::Kind::DiskWrite
                            ? tr("Win顺 检测到后台异常写盘")
                            : tr("Win顺 检测到后台持续高占用");
                        const QString body = anomaly.kind == CpuBusyWatch::Anomaly::Kind::DiskWrite
                            ? (autoPaused
                                      ? tr("过去 %1 分钟写入了约 %2 MB，已自动暂停后台内容索引以保护硬盘。点这里导出诊断日志发给开发者排查。")
                                            .arg(mins)
                                            .arg(writeMb)
                                      : tr("过去 %1 分钟写入了约 %2 MB，请点这里导出诊断日志发给开发者排查。")
                                            .arg(mins)
                                            .arg(writeMb))
                            : (autoPaused
                                      ? tr("过去 %1 分钟持续占用约 %2 个核心，已自动暂停后台内容索引。点这里导出诊断日志发给开发者排查。")
                                            .arg(mins)
                                            .arg(QString::number(anomaly.cores, 'f', 1))
                                      : tr("过去 %1 分钟持续占用约 %2 个核心，请点这里导出诊断日志发给开发者排查。")
                                            .arg(mins)
                                            .arg(QString::number(anomaly.cores, 'f', 1)));
                        m_messages->showNotification(title, body, [this] {
                            exportDiagnostics([this](const QString& error) {
                                if (!error.isEmpty() && m_messages)
                                    m_messages->showNotification(tr("导出诊断失败"), error);
                            });
                        });
                    }, Qt::QueuedConnection);
                },
            });
    }
    // Loaded, caught up, done reading: emptied now, not at the next recheck.
    connect(m_index.get(), &IndexService::stateChanged, m_idleTrim.get(), &IdleTrim::poke);
    m_launcherPages = std::make_shared<HotPages>();
    m_clipPages = std::make_shared<HotPages>();
    m_barPages = std::make_shared<HotPages>();
    m_usePages = std::make_shared<HotPages>();
    m_apps = std::make_unique<AppCatalog>();
    m_places = std::make_unique<SystemCatalog>();
    m_engine = std::make_unique<SearchEngine>(m_index.get(), m_apps.get(), m_places.get());
    // Any preview (launcher, 空格预览, search panel, clipboard) can export WinShun-diagnostics.zip.
    FilePreview::setDiagnosticsExporter([this](std::function<void(const QString&)> done) {
        exportDiagnostics(std::move(done));
    });
    // Fallback media decoder (winshun.media plugin, FFmpeg LGPL) for videos and
    // sounds Windows' Media Foundation cannot play (e.g. Sony 10-bit 4:2:2 H.265 + LPCM).
    VideoView::setFallbackDecoder([this]() -> QString {
        if (!m_pluginHost || !m_pluginHost->catalog().enabled(u"winshun.media"_s))
            return {};
        const plugin::Entry* entry = m_pluginHost->catalog().find(u"winshun.media"_s);
        return entry ? QDir(entry->dir).filePath(u"WinShunMediaDecode.exe"_s) : QString();
    });
    VideoView::setPluginOpener([this] { showPluginSettings(u"winshun.media"_s); });
    m_launcher
        = std::make_unique<Launcher>(m_index.get(), m_apps.get(), m_places.get(), m_engine.get(), m_history.get());
    m_launcher->setFavorites(m_favorites.get());
    m_launcher->setSwitches(nullptr, statePath());
    // Markdown laid out or as source, as last chosen in any preview (GitHub #691).
    FilePreview::setMarkdownSource(ini::Store::of(statePath()).value(u"Preview/MarkdownSource"_s).toBool(),
        [](bool source) { ini::Store::of(statePath()).setValue(u"Preview/MarkdownSource"_s, source); });
    FilePreview::setPdfThumbnails(ini::Store::of(statePath()).value(u"Preview/PdfThumbnails"_s, true).toBool(),
        [](bool on) { ini::Store::of(statePath()).setValue(u"Preview/PdfThumbnails"_s, on); });
    FilePreview::setMarkdownOutline(ini::Store::of(statePath()).value(u"Preview/MarkdownOutline"_s, true).toBool(),
        [](bool on) { ini::Store::of(statePath()).setValue(u"Preview/MarkdownOutline"_s, on); });
    // Audio/video preview volume and muting across restarts (GitHub #923).
    VideoView::setSoundPersistence(
        ini::Store::of(statePath()).value(u"Preview/MediaVolume"_s, 1.0).toDouble(),
        ini::Store::of(statePath()).value(u"Preview/MediaMuted"_s, false).toBool(),
        [state = statePath()](double volume, bool muted) {
            ini::Store::of(state).setValue(u"Preview/MediaVolume"_s, volume);
            ini::Store::of(state).setValue(u"Preview/MediaMuted"_s, muted);
        });
    m_preview = std::make_unique<FilePreview>();
    m_preview->setWindowFactory([this] { return createPreviewWindow(); });
    m_launcher->setPreview(m_preview.get());
    // A script can read the foreground before the launcher finishes fading
    // out. Give it back once, without waiting or overriding a user's switch.
    connect(m_launcher.get(), &Launcher::launchingExternal, this, [this] {
        const HWND target = m_runContextWindow;
        if (!m_launchFocus || !target || !m_window || m_launcher->pinned() || m_launcherClosing)
            return;
        DWORD pid = 0;
        if (!::GetWindowThreadProcessId(target, &pid) || pid != m_launchPid
            || ::GetAncestor(m_launchFocus, GA_ROOT) != target || !::IsWindowVisible(m_launchFocus)
            || ::IsIconic(target) || !::IsWindowEnabled(target) || isCloaked(target)
            || win::isShellView(target) || win::isShellFlyout(target)
            || ::GetForegroundWindow() != reinterpret_cast<HWND>(m_window->winId()))
            return;
        cancelTypingSelection();
        restoreLauncherInputMode();
        ::AllowSetForegroundWindow(ASFW_ANY); // as in shell::open, before giving up that permission
        if (!::SetForegroundWindow(target)) {
            qInfo() << "Launcher: Windows declined to return focus to the original window before launch";
            diagnostics::record(u"launch-focus-refused"_s, {{u"desktop"_s, target == ::GetShellWindow()}});
        }
    });
    // Done with it (a result opened, a command run): hidden, unless pinned to
    // stay for the next one too.
    connect(m_launcher.get(), &Launcher::dismissRequested, this, [this] {
        if (!m_launcher->pinned() || (m_settings.keepPinned && m_settings.pinnedCloses))
            hideLauncher();
        else
            launcherOpenedSomething();
    });
    // Opened by typing in an Explorer window, Esc hands the keyboard back to
    // it (allowed: the launcher is in front), as closing a menu would; not a
    // result opened, whose program is coming to the front instead. Esc hides
    // it, pinned or not (dismissRequested follows, for the rest).
    connect(m_launcher.get(), &Launcher::escaped, this, [this] {
        m_pendingSettings.reset();
        cancelTypingSelection();
        hideSelectionMark();
        const HWND back = std::exchange(m_typingOrigin, {}).root;
        if (back && ::IsWindow(back) && m_window && m_window->isActive())
            ::SetForegroundWindow(back);
        hideLauncher();
    });
    // ... and a folder opened goes to that tab, which comes back to the
    // front the same way (GitHub #39).
    m_launcher->setFolderOpener([this](const QString& folder) { return openInTypingTab(folder); });
    m_launcher->setRevealer([this](const QString& path) { return revealInTypingTab(path); });
    m_typingSelectionTimer.setSingleShot(true);
    m_typingSelectionTimer.setInterval(60ms);
    connect(m_launcher.get(), &Launcher::currentRowChanged, this, &App::followTypingSelection);
    // The row the mouse moved onto, which the keys are for until the keyboard
    // moves again: its file, and back to the keyboard's once the mouse is off the rows.
    connect(m_launcher.get(), &Launcher::pointedRowChanged, this, &App::followTypingSelection);
    // Another query can replace the current file without changing its row or the result count (#182).
    connect(m_launcher.get(), &Launcher::resultsReplaced, this, &App::followTypingSelection);
    connect(m_launcher->results(), &ResultModel::countChanged, this, &App::followTypingSelection);
    connect(&m_typingSelectionTimer, &QTimer::timeout, this, [this] {
        const int pointed = m_launcher->pointedRow();
        const auto* row = m_launcher->results()->at(pointed >= 0 ? pointed : m_launcher->currentRow());
        if (!row || row->isApp() || row->elsewhere || !m_typingOrigin.tab || m_typingOrigin.shortcutManager
            || m_typingOrigin.in != TypingIn::Explorer || !launcherShown()) {
            hideSelectionMark(); // no file of that folder: what Explorer has selected is not the row's
            return;
        }
        const auto origin = m_typingOrigin;
        const auto stop = m_typingSelection.get_token();
        const HWND window = reinterpret_cast<HWND>(m_window->winId());
        const auto current = [stop, window, origin] {
            return !stop.stop_requested() && ::GetForegroundWindow() == window && ::IsWindowVisible(window)
                && ::IsWindow(origin.tab) && ::GetAncestor(origin.tab, GA_ROOT) == origin.root;
        };
        if (!current()) {
            hideSelectionMark();
            return;
        }
        if (!m_typingWorker)
            m_typingWorker = std::make_unique<ComWorker>();
        m_typingWorker->post([this, origin, path = row->path.toStdWString(), current, stop, frame = m_settings.explorerTypingFrame] {
            const bool selected = filemanager::selectInExplorer(origin.tab, origin.folder.toStdWString(), path, current);
            // Where it is shown, to frame it there (GitHub #548), unless the frame is turned off (#556).
            const auto bounds = frame && selected && current() ? folderview::explorerSelectedItem(origin.root, origin.tab) : std::nullopt;
            QMetaObject::invokeMethod(this, [this, stop, selected, bounds] {
                if (stop.stop_requested())
                    return; // another row since: its answer places the frame
                if (selected)
                    placeSelectionMark(bounds);
                else
                    hideSelectionMark();
            }, Qt::QueuedConnection);
        });
    });
    m_selectionMarkTimer.setInterval(250ms);
    connect(&m_selectionMarkTimer, &QTimer::timeout, this, &App::followSelectionMark);
    connect(m_launcher.get(), &Launcher::pinnedChanged, this, &App::launcherPinnedChanged);
    connect(m_launcher.get(), &Launcher::pinRequested, this,
        [this](const QString& path, bool screenshot) { pictureAction(u"pin"_s, 0, path, screenshot); });
    connect(m_launcher.get(), &Launcher::editPictureRequested, this,
        [this](const QString& path) { pictureAction(u"edit"_s, 0, path, false); });
    connect(m_launcher.get(), &Launcher::settingsRequested, this, [this] { showSettings(); });
    connect(m_launcher.get(), &Launcher::seasonalFullThemeAccepted, this, [this] {
        const QString holiday = SystemTheme::seasonalHoliday();
        const QString key = seasonal::holidayKey(holiday);
        m_settings.seasonalFullTheme = true;
        if (!key.isEmpty())
            m_settings.seasonalPrompted = key;
        m_settings.save();
        applyAppearance();
        if (m_settingsEditor)
            m_settingsEditor->setSeasonalFullTheme(true);
    });
    connect(m_launcher.get(), &Launcher::seasonalPromptDismissed, this, [this] {
        const QString holiday = SystemTheme::seasonalHoliday();
        const QString key = seasonal::holidayKey(holiday);
        if (!key.isEmpty())
            m_settings.seasonalPrompted = key;
        m_settings.save();
    });
    connect(m_launcher.get(), &Launcher::shortcutSettingsRequested, this, &App::showShortcutSettings);
    connect(m_launcher.get(), &Launcher::guideRequested, this,
        [this] { showSettingsAt(winshunuri::parse(u"winshun:settings/guide"_s)); });
    connect(m_launcher.get(), &Launcher::uiSizeStepRequested, this, [this](int delta) { stepUiSize(delta, false); });
    // Only the chosen folders are indexed (GitHub #52): the notes under the results.
    connect(m_launcher.get(), &Launcher::folderSettingsRequested, this, [this] { showSettingsFor(u"Index/Folders"_s); });
    connect(m_launcher.get(), &Launcher::excludedSettingsRequested, this, [this] { showSettingsFor(u"Index/ExcludedPaths"_s); });
    connect(m_launcher.get(), &Launcher::ownDataSettingsRequested, this, [this] { showSettingsFor(u"Index/SearchOwnData"_s); });
    connect(m_launcher.get(), &Launcher::excludedFilesSettingsRequested, this, [this] { showSettingsFor(u"Index/ExcludedTypes"_s); });
    // Not a setting the AI settings know of: the section, by its row's title (SettingsWindow.qml).
    connect(m_launcher.get(), &Launcher::shareSettingsRequested, this, [this] {
        showSettings([](QQuickWindow* window) {
            QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, u"scope"_s), Q_ARG(QVariant, 3),
                Q_ARG(QVariant, QCoreApplication::translate("SettingsWindow", "网络与 WSL 文件夹")));
        });
    });
    connect(m_launcher.get(), &Launcher::folderAddRequested, this, &App::addFolderFromLauncher);
    connect(m_launcher.get(), &Launcher::excludeFolderRequested, this, &App::excludeFolderFromLauncher);
    connect(m_launcher.get(), &Launcher::restoreFolderRequested, this, &App::restoreFolderFromLauncher);
    connect(m_launcher.get(), &Launcher::folderNoteDismissed, this, [this] {
        if (m_settings.folderHintDismissed)
            return;
        m_settings.folderHintDismissed = true;
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings); // its copy must not bring the note back with its next change
        m_backup->soon();
    });
    connect(m_launcher.get(), &Launcher::panelToggleRequested, this, &App::togglePanel);
    connect(m_launcher.get(), &Launcher::expandOnAgainRequested, this, &App::expandOnAgain);
    connect(m_launcher.get(), &Launcher::openFailed, this, [this](const QString& name) {
        m_messages->showNotification(tr("没有打开“%1”").arg(name),
            integrity::processElevated()
                ? tr("找不到资源管理器，没法用普通权限打开它。请稍后再试，或按 Ctrl+Shift+Enter 以管理员身份运行。")
                : tr("Windows 没能打开它。请稍后再试，或按 Ctrl+Shift+Enter 以管理员身份运行。"));
    });
    connect(m_launcher.get(), &Launcher::keysRequested, this, [this](const QString& command, const QString& name) {
        pressFavoriteKeys(command, name, m_launcherTarget); // asked for before the launcher goes: it has the front to give
    });
    connect(m_launcher.get(), &Launcher::unseenNotice, this, [this](const QString& title, const QString& text) {
        m_messages->showNotification(title, text);
    });
    connect(m_launcher.get(), &Launcher::contextFolderNeeded, this, &App::resolveRunContextFolder);
    connect(m_launcher.get(), &Launcher::namesShown, this, [this] {
        if ((m_typedRows == TypedRows::FirstFrame || m_typedRows == TypedRows::Awaited) && !m_launcher->typingAwaited())
            typedRowsShown(); // the rows of the key typed in a folder: seen with the frame that has them
        else if (m_launcherReveal.pending())
            armReveal();
    });
    connect(m_launcher.get(), &Launcher::webSettingsRequested, this, &App::showWebSettings);
    connect(m_launcher.get(), &Launcher::fileTypeSettingsRequested, this, &App::showFileTypeSettings);
    connect(m_launcher.get(), &Launcher::userAppsSettingsRequested, this, &App::showUserAppsSettings);
    // A chip of the strip dragged to another place: the order of the kinds (and 文件夹) in the settings.
    connect(m_launcher.get(), &Launcher::fileChipMoveRequested, this, [this](int from, int to) {
        Settings settings = m_settings;
        if (!settings.moveStripChip(from, to))
            return;
        settings.save();
        settingsEdited(settings);
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    });
    // A name typed for an app over its row (#505): kept in the settings, the list made again with it.
    connect(m_launcher.get(), &Launcher::appNameRequested, this, [this](const QString& path, const QString& name) {
        Settings settings = m_settings;
        if (!settings.setAppName(path, name))
            return;
        settings.save();
        settingsEdited(settings);
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    });
    connect(m_launcher.get(), &Launcher::quickFilterSettingsRequested, this, &App::showQuickFilterSettings);
    connect(m_launcher.get(), &Launcher::favoriteSettingsRequested, this, &App::showFavoriteSettings);
    connect(m_launcher.get(), &Launcher::recordingHotkeyChanged, this, &App::applyRecordingHotkey);
    m_launcher->setHotkeyCheck([this](const QString& path) { return m_favoriteHotkeyErrors.value(path.toCaseFolded()); });
    connect(m_launcher.get(), &Launcher::pluginSettingsRequested, this, &App::showPluginSettings);
    connect(m_launcher.get(), &Launcher::settingsPlaceRequested, this,
        [this](const QString& command) { showSettingsAt(winshunuri::parse(command)); });
    connect(m_launcher.get(), &Launcher::elevatedRestartRequested, this, [this] { restart({}, Elevation::Elevated); });
    // 剪贴板历史 picked in the search box. The front goes back to the window
    // the box was opened over first: the clipboard pastes into what has it.
    connect(m_launcher.get(), &Launcher::clipboardRequested, this, [this] {
        if (m_launcherTarget && ::IsWindow(m_launcherTarget) && m_window && m_window->isActive())
            ::SetForegroundWindow(m_launcherTarget);
        if (!m_launcher->pinned())
            hideLauncher();
        QTimer::singleShot(100ms, this, &App::showClipboard);
    });
    // The 内容 strip's switch: as the settings' 建立内容索引 (built or cleared a second later).
    connect(m_launcher.get(), &Launcher::contentIndexRequested, this, [this](bool on) {
        if (m_settings.contentIndex == on)
            return;
        Settings settings = m_settings;
        settings.contentIndex = on;
        settings.save();
        settingsEdited(settings);
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    });
    connect(m_launcher.get(), &Launcher::fieldReported, this, &App::mirrorField);
    connect(m_launcher.get(), &Launcher::scopeChanged, this, &App::updateSearchBoxLook); // the placeholder
    m_boxPressGrace.setSingleShot(true);
    m_boxPressGrace.setInterval(400ms);
    connect(&m_boxPressGrace, &QTimer::timeout, this, [this] {
        if (m_window && m_window->isVisible() && !m_window->isActive() && !m_launcher->pinned())
            hideLauncher();
    });
    m_strandedWatch.setInterval(30ms); // a click is held longer than that
    m_adminTapDwell.setSingleShot(true);
    m_adminTapDwell.setInterval(kAdminTapDwell);
    connect(&m_adminTapDwell, &QTimer::timeout, this, &App::adminTapCheck);
    connect(&m_strandedWatch, &QTimer::timeout, this, &App::checkStrandedLauncher);
    // The footer's switches (the order, the start list): remembered.
    const auto remember = [this](QString Settings::* field, QString value) {
        if (m_settings.*field == value)
            return;
        m_settings.*field = std::move(value);
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    };
    connect(m_launcher.get(), &Launcher::sortChanged, this, [this, remember] {
        remember(&Settings::sort, kSortNames[m_launcher->chosenSort()].toString()); // not a quick filter's own (#392)
    });
    connect(m_launcher.get(), &Launcher::startListChanged, this, [this, remember] {
        static constexpr QStringView kLists[] {u"opened", u"modified", u"none"};
        remember(&Settings::startList, kLists[m_launcher->startList()].toString());
    });
    // The menu of the row of apps: which apps it has, and the ones taken out of it.
    connect(m_launcher.get(), &Launcher::homeAppsChanged, this, [this, remember] {
        static constexpr QStringView kApps[] {u"frequent", u"favorites", u"none"};
        remember(&Settings::homeApps, kApps[m_launcher->homeApps()].toString());
    });
    connect(m_launcher.get(), &Launcher::homeAppsHiddenChanged, this, [this] {
        if (m_settings.homeAppsHidden == m_launcher->homeAppsHidden())
            return;
        m_settings.homeAppsHidden = m_launcher->homeAppsHidden();
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    });
    connect(m_launcher.get(), &Launcher::homeAppsSettingsRequested, this, [this] { showSettingsFor(u"Results/HomeApps"_s); });
    connect(m_launcher.get(), &Launcher::regexModeChanged, this, [this] {
        if (m_settings.regexMode == m_launcher->regexMode())
            return;
        m_settings.regexMode = m_launcher->regexMode();
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    });
    connect(m_launcher.get(), &Launcher::fuzzyModeChanged, this, [this] {
        if (m_settings.fuzzyMode == m_launcher->fuzzyMode())
            return;
        m_settings.fuzzyMode = m_launcher->fuzzyMode();
        m_settings.save();
        if (m_dialogBar)
            m_dialogBar->setFuzzyMode(m_settings.fuzzyMode);
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    });
    createPluginHost();
    moveCapture();

    // Clipboard history (Win+V), in clipboard\ next to the index.
    m_clipStore = std::make_unique<ClipStore>(dataDir + u"\\clipboard"_s);
    // The user's limits before open(), which prunes: with the defaults it
    // would drop what a longer limit (or none) keeps, on every start.
    m_clipStore->setLimits({m_settings.clipboardMaxItems, m_settings.clipboardMaxDays}, QDateTime::currentMSecsSinceEpoch());
    m_clipStore->setKeepsPlaceOnPaste(m_settings.clipboardKeepPlace);
    m_clipStore->setKeepsDuplicates(m_settings.clipboardDuplicates);
    if (m_settings.clipboard && !m_clipStore->open(QDateTime::currentMSecsSinceEpoch()))
        qWarning() << "Clipboard history: cannot be kept";
    ClipboardWatcher::Callbacks clipCallbacks;
    // On the watcher's thread: hop to the GUI thread.
    clipCallbacks.captured = [this](ClipCapture capture) {
        auto copied = std::make_shared<ClipCapture>(std::move(capture));
        QMetaObject::invokeMethod(this, [this, copied] { clipCaptured(*copied); }, Qt::QueuedConnection);
    };
    clipCallbacks.startMenuName = [this](const QString& programPath) { // the list is safe to read on that thread
        const std::shared_ptr<const AppList> apps = m_apps->apps();
        return apps ? startMenuNameOf(*apps, programPath) : QString();
    };
    clipCallbacks.isBrowser = &shell::isBrowser;
    clipCallbacks.reused = [this](qint64 id) { // pasted from the history: it moves up
        QMetaObject::invokeMethod(this, [this, id] {
            if (!m_settings.clipboard || !m_clipStore->isOpen())
                return;
            m_clipStore->touch(id, QDateTime::currentMSecsSinceEpoch());
            m_clipboard->historyChanged();
        }, Qt::QueuedConnection);
    };
    m_clipWatcher = std::make_unique<ClipboardWatcher>(clipboardOptions(), std::move(clipCallbacks));
    m_clipboard = std::make_unique<Clipboard>(m_clipStore.get(), m_clipWatcher.get());
    // The screenshot plugin's 贴图 reads the clipboard: told when a copy of ours
    // is on its way there, it reads once it has landed — not the picture before
    // it, or its own capture, as a pin pressed meanwhile used to.
    // The watcher passes over Win顺's own writes: a copy made here sounds too.
    connect(m_clipboard.get(), &Clipboard::copied, this, &App::soundCopy);
    connect(m_clipboard.get(), &Clipboard::clipboardWriteStarted, this, [this] {
        if (m_pluginHost)
            m_pluginHost->notify(u"winshun.capture"_s, u"clipboard-write"_s, {{u"state"_s, u"started"_s}});
    });
    connect(m_clipboard.get(), &Clipboard::clipboardWritten, this, [this](qint64 sequence) {
        if (m_pluginHost)
            m_pluginHost->notify(u"winshun.capture"_s, u"clipboard-write"_s,
                {{u"state"_s, u"done"_s}, {u"sequence"_s, sequence}});
    });
    connect(m_ocrPackage.get(), &OcrPackage::changed, m_clipboard.get(), [this] {
        if (m_ocrPackage->available())
            m_clipboard->refreshRecognition();
    });
    // Another reading model (the larger one or the user's own, installed or
    // removed): the history's pictures are read again by what reads now
    // (TextRecognizer::engine).
    const auto readingModel = [this] {
        const OcrModel* model = m_ocrPackage->preciseModel();
        return model->ownName() + (model->installed() ? u"|small"_s : u"|tiny"_s);
    };
    connect(m_ocrPackage->preciseModel(), &OcrModel::changed, m_clipboard.get(), [this, readingModel, reading = readingModel()]() mutable {
        if (const QString now = readingModel(); now != reading) { // not its progress or a message
            reading = now;
            m_clipboard->refreshRecognition();
        }
    });
    connect(m_clipboard.get(), &Clipboard::quickPasteFailed, this,
        [this](const QString& message) { m_messages->showNotification(tr("快捷粘贴"), message); });
    connect(m_clipboard.get(), &Clipboard::saveProblem, this,
        [this](const QString& message) { m_messages->showNotification(tr("保存为文件"), message); });
    connect(m_clipboard.get(), &Clipboard::activeChanged, this, &App::applyQuickPasteHotkeys);
    connect(m_clipboard.get(), &Clipboard::entryHotkeysChanged, this, &App::applyEntryHotkeys);
    connect(m_clipboard.get(), &Clipboard::hotkeyRequested, this, [this](qint64 id) {
        hideClipboard(false);
        showEntryHotkeySettings(id);
    });
    connect(qApp, &QGuiApplication::focusWindowChanged, this, &App::applyQuickPasteHotkeys);
    connect(qApp, &QGuiApplication::focusWindowChanged, this, &App::updateNumberKeyHook);
    // Pinned, it stays up through a paste or a file opened (hideClipboard);
    // Esc hands the focus back too.
    connect(m_clipboard.get(), &Clipboard::dismissRequested, this, [this] { hideClipboard(); });
    connect(m_clipboard.get(), &Clipboard::shortcutSettingsRequested, this, [this] {
        hideClipboard(false);
        showShortcutSettings();
    });
    connect(m_clipboard.get(), &Clipboard::uiSizeStepRequested, this, &App::stepClipboardUiSize);
    connect(m_clipboard.get(), &Clipboard::keepSpotRequested, this, &App::keepClipboardSpot);
    // 打开时显示这里 in a tab's menu (GitHub #404): the same setting as 设置 › 剪贴板 › 打开时显示.
    connect(m_clipboard.get(), &Clipboard::openTabChosen, this, [this](const QString& key) {
        if (m_settings.clipboardOpenTab == key)
            return;
        m_settings.clipboardOpenTab = key;
        m_settings.save();
        if (m_settingsEditor) // its copy must not bring the old value back with its next change
            m_settingsEditor->setSettings(m_settings);
    });
    connect(m_clipboard.get(), &Clipboard::pinRequested, this,
        [this](qint64 id, const QString& file, int slot) { pictureAction(u"pin"_s, id, file, false, slot); });
    connect(m_clipboard.get(), &Clipboard::pinTextRequested, this, &App::pinText);
    connect(m_clipboard.get(), &Clipboard::translateTextRequested, this, [this](const QString& text) {
        const QString keyword = translatorKeyword();
        if (keyword.isEmpty() || text.isEmpty())
            return;
        if (m_launcher && m_launcher->panel())
            setPanel(false);
        openCommand(keyword + u' ', text);
    });
    connect(m_clipboard.get(), &Clipboard::editRequested, this,
        [this](qint64 id, const QString& file) { pictureAction(u"edit"_s, id, file, false); });
    connect(m_clipboard.get(), &Clipboard::syncRequested, this, [this](const QString& text, const QStringList& files) {
        const QString id = u"winshun.sync"_s;
        hideClipboard(false);
        const QString keyword = m_pluginHost && m_pluginHost->catalog().enabled(id)
            ? m_pluginHost->catalog().keywordsOf(id, u"sync").value(0) : QString();
        if (keyword.isEmpty()) {
            showPluginSettings(id);
            return;
        }
        if (m_launcher->panel())
            setPanel(false);
        if (text.isEmpty() && files.isEmpty()) {
            showLauncher(keyword + u' ');
        } else {
            showLauncher();
            m_launcher->runPluginCommand(id, u"sync"_s, u"clipboard"_s, text, files);
        }
    });
    connect(m_clipboard.get(), &Clipboard::lanSendSetupRequested, this, [this](bool update) {
        hideClipboard(false);
        if (update) {
            showSettings([](QQuickWindow* window) {
                QMetaObject::invokeMethod(window, "showPluginLibrary", Q_ARG(QVariant, QVariant(u"winshun.localsend"_s)));
            });
        } else {
            showPluginSettings(u"winshun.localsend"_s);
        }
    });
    connect(m_clipboard.get(), &Clipboard::lanSendRequested, this,
        [this](const QString& text, const QStringList& files) { lanSend(text, files, true); });
    // The history changed (a screenshot taken, removed, put back): the
    // launcher's screenshot list too, while it shows it.
    connect(m_clipboard.get(), &Clipboard::categoriesChanged, m_launcher.get(), &Launcher::refreshScreenshots);
    connect(m_clipboard.get(), &Clipboard::keysReleased, this, [this] {
        if (m_clipWindow && m_clipWindow->isVisible())
            releaseClipboard(true);
    });
    connect(m_clipboard.get(), &Clipboard::pinnedChanged, this, &App::clipboardPinnedChanged);
    connect(m_clipboard.get(), &Clipboard::keysWanted, this, &App::engageClipboard);
    connect(m_clipboard.get(), &Clipboard::focusNeeded, this, &App::activateClipboard);
    // A group's name and an entry's note are typed in the window itself,
    // Chinese with the input method, which only works in the window with
    // the focus; pinned, the keys elsewhere, nothing typed came at all
    // (GitHub #267).
    connect(m_clipboard.get(), &Clipboard::groupNameRequested, this, &App::activateClipboard);
    connect(m_clipboard.get(), &Clipboard::noteRequested, this, &App::activateClipboard);
    connect(m_clipboard.get(), &Clipboard::textEditRequested, this, &App::activateClipboard);
    connect(m_clipboard.get(), &Clipboard::fieldRequested, this, &App::returnToField);
    // Its hotkey held: a row picked makes letting go paste; a paste or a
    // drag of its own ends the hold (GitHub #539).
    connect(m_clipboard.get(), &Clipboard::holdPicked, this, [this] {
        ++m_holdPicks;
        if (m_hold)
            m_hold->pick();
    });
    connect(m_clipboard.get(), &Clipboard::holdInterrupted, this, [this] {
        if (m_hold)
            endClipboardHold("own-paste");
    });
    connect(m_clipboard.get(), &Clipboard::turnOnRequested, this, [this] {
        Settings settings = m_settings;
        settings.clipboard = true;
        settings.save();
        settingsEdited(settings);
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    });
    // Its entries of copied files that are gone since: hidden or cleaned out
    // as set, the disk asked while the window is put away.
    m_missingFiles
        = std::make_unique<MissingFiles>(m_clipStore.get(), m_settings.clipboard
                ? MissingFiles::modeOf(m_settings.clipboardMissingFiles) : MissingFiles::Mode::Keep);
    connect(m_clipboard.get(), &Clipboard::activeChanged, m_missingFiles.get(),
        [this] { m_missingFiles->setListShown(m_clipboard->active()); });
    connect(m_missingFiles.get(), &MissingFiles::changed, this, [this] {
        m_clipboard->historyChanged();
        if (m_settingsEditor)
            m_settingsEditor->setClipboardCount(static_cast<int>(m_clipStore->clips().size()));
    });

    m_updater = std::make_unique<Updater>();
    m_background = std::make_unique<BackgroundStatus>(m_index.get(), m_updater.get());
    // A big job (more than two minutes) is over: told once, as a tray notice.
    m_background->onFinished = [this](const QString& title, const QString& text) {
        if (m_messages)
            m_messages->showNotification(title, text);
    };
    // The 运行状况 page samples only while it is shown.
    HealthMonitor::Sources sources;
    sources.fileIndex = [this](HealthMonitor::Blocks& blocks, std::uint64_t& tableBytes) {
        const auto index = m_index->index();
        if (!index)
            return true; // none: nothing held
        const auto lock = index->tryReadLock(); // never wait for a writer on the GUI thread
        if (!lock.owns_lock())
            return false;
        blocks = index->memoryBlocks();
        const FileIndex::MemoryUse use = index->memoryUse();
        tableBytes = use.folderRecords + use.childTables + use.intern;
        return true;
    };
    sources.cachedPictures = [] {
        return static_cast<std::uint64_t>(ThumbnailProvider::cachedBytes() + ClipThumbnailProvider::cachedBytes());
    };
    sources.kept = [this, launcher = m_launcherPages, clipboard = m_clipPages, bar = m_barPages] {
        return keptBlocks(launcher, clipboard, bar, m_keptMost.load()); // asked on the GUI thread, by the App's own monitor
    };
    sources.tasks = [this] { return m_background->toVariant(); };
    sources.trim = [this] { return m_idleTrim->account(); };
    m_health = std::make_unique<HealthMonitor>(std::move(sources));
    connect(m_index.get(), &IndexService::stateChanged, m_health.get(), &HealthMonitor::poke);
    connect(m_index.get(), &IndexService::activityChanged, m_health.get(), &HealthMonitor::poke);
    m_backup = std::make_unique<Backup>();
    connect(m_backup.get(), &Backup::restartRequested, this, [this] { restart({u"--settings"_s}); });
    // A plugin's backup (the cloud's) waits for the user's choice under 恢复设置.
    connect(m_backup.get(), &Backup::restoreOffered, this, [this] {
        showSettings([](QQuickWindow* window) {
            QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, window->property("generalPage")),
                Q_ARG(QVariant, QVariant(0)), Q_ARG(QVariant, QVariant(QCoreApplication::translate("SettingsWindow", "恢复设置"))));
        });
    });
    m_sync = std::make_unique<SettingsSync>(SettingsSync::Host {Settings::filePath(), Settings::dataDir(), m_favorites.get(),
                                                [this] { // another computer's settings are in the file: applied as an edit of it
                                                    reloadSettings();
                                                    m_backup->soon();
                                                }},
        backupfiles::computerName());
    connect(m_sync.get(), &SettingsSync::stateChanged, this, [this] { m_backup->setSync(m_sync->state()); });
    m_updater->setChinese(uiLanguage::isChinese(m_language));
    connect(m_updater.get(), &Updater::changed, this, [this] {
        // Where the tray's badge is for a newer Win顺, the footer's word is
        // too: the one place seen with the icon off or folded away, or the
        // notice missed. Not for plugins: most go in by themselves.
        m_launcher->setUpdateVersion(m_updater->badge() ? m_updater->availableVersion() : QString());
        refreshTrayBadge();
    });
    connect(m_launcher.get(), &Launcher::updateRequested, this, [this] { showUpdate(); });
    // A notice nobody could be shown is not counted as given (the next one
    // would be days away): the tray icon carries it, or the open settings do.
    m_updater->setNoticeShowable([this] {
        return (m_messages && m_messages->trayVisible()) || (m_settingsWindow && m_settingsWindow->isVisible());
    });
    connect(m_updater.get(), &Updater::found, this, [this](bool manual) {
        // Asked for, or the settings window is open: show it there. Otherwise
        // a tray notification, which does not take the keyboard from anyone.
        if (manual || (m_settingsWindow && m_settingsWindow->isVisible())) {
            showUpdate();
            return;
        }
        if (m_updater->urgent())
            m_messages->showNotification(tr("Win顺 %1 是重要更新").arg(m_updater->availableVersion()),
                tr("建议尽快更新，点这里查看更新内容"), [this] { showUpdate(); });
        else
            m_messages->showNotification(tr("Win顺 %1 可以更新了").arg(m_updater->availableVersion()),
                tr("点这里查看更新内容"), [this] { showUpdate(); });
    });
    // After an update put in place from here: whether it came in.
    connect(m_updater.get(), &Updater::notice, this,
        [this](const QString& title, const QString& text) { m_messages->showNotification(title, text); });
    // The plugins come along when Win顺 updates itself: what their list
    // allows for the new version is kept aside while the package downloads,
    // and the switch waits for it (a minute at most); one restart for both.
    if (m_pluginUpdates) {
        m_updater->setPluginsPending([this] { return m_pluginUpdates && m_pluginUpdates->following(); });
        m_updater->setPluginsProgress([this] {
            if (!m_pluginUpdates)
                return Updater::PluginProgress {};
            const PluginUpdates::FollowProgress p = m_pluginUpdates->followProgress();
            return Updater::PluginProgress {p.checking, p.current, p.total, p.received, p.itemSize};
        });
        connect(m_updater.get(), &Updater::installStarted, m_pluginUpdates.get(), &PluginUpdates::follow);
        connect(m_pluginUpdates.get(), &PluginUpdates::followed, m_updater.get(), &Updater::pluginsReady);
        connect(m_pluginUpdates.get(), &PluginUpdates::followProgressChanged, m_updater.get(), &Updater::refreshPluginProgress);
        connect(m_updater.get(), &Updater::installChanged, m_pluginUpdates.get(), [this] {
            if (m_updater->installStage().isEmpty())
                m_pluginUpdates->unfollow(); // cancelled or failed: this version stays
        });
        connect(m_pluginUpdates.get(), &PluginUpdates::changed, this, &App::refreshTrayBadge);
    }
    m_updater->setPluginsUpdated(m_pluginsUpdatedAtStart);
    m_updater->afterStart();

    if (!createWindow())
        return false;

    MessageWindow::Callbacks callbacks;
    callbacks.trayActivated = [this](std::uint32_t time) {
        runTrayAction(m_settings.trayLeftAction, tickTime(time, ::GetTickCount64()));
    };
    callbacks.trayMiddleClicked = [this](std::uint32_t time) {
        runTrayAction(m_settings.trayMiddleAction, tickTime(time, ::GetTickCount64()));
    };
    callbacks.trayMenuRequested = [this] { showTrayMenu(); };
    callbacks.trayMenuSoon = [this] { prefetchTrayMenus(); };
    callbacks.hotkeyPressed = [this](int id, std::uint32_t time) {
        // When the keys were pressed, on the clock of a window's reveal (seenBy).
        const std::uint64_t pressedAt = tickTime(time, ::GetTickCount64());
        if (id >= kEntryHotkeyId && id < kEntryHotkeyId + kEntryHotkeys) {
            const auto it = std::ranges::find(m_entryHotkeys, id, &EntryHotkey::id);
            if (it != m_entryHotkeys.end() && m_settings.clipboard && m_clipStore->isOpen())
                m_clipboard->pasteByHotkey(it->clip, ::GetForegroundWindow());
        } else if (id > kQuickPasteHotkeyId && id <= kQuickPasteHotkeyId + 9) {
            const int number = id - kQuickPasteHotkeyId;
            // A message already queued before the keys were suspended must
            // not paste into the program behind our newly opened panel.
            if ((m_quickPasteKeys & (1u << number)) && !quickPasteSuspended())
                m_clipboard->pasteDirect(m_clipStore->quickPasteEntry(number, m_clipboard->pinnedFirst()),
                    ::GetForegroundWindow());
        } else if (id == kWinVHotkeyId || id == kClipboardHotkeyId) {
            // Pressed again while held since it opened the window (#107): a
            // step, never a second press (no seenBy, not a trigger).
            if (m_settings.clipboardPauseInFullScreen && fullScreenShortcutBlocked(foreground::facts(), true))
                return;
            if (clipboardStepPress(id))
                return;
            beginTrigger(id == kWinVHotkeyId ? TriggerSource::WinV : TriggerSource::ClipboardHotkey, pressedAt);
            armClipboardHold(id, pressedAt); // before the window: the keys from the opening press on
            toggleClipboard(pressedAt);
            if (m_holdWatch && !m_keyRouter) { // own keyboard after all: browse without a hook or a paste on release
                endClipboardHold("not-routed");
                m_browseHotkey = m_holdHotkey;
                m_browseModifiers = m_holdModifiers;
                m_browseVk = m_holdVk;
                m_holdTimer.start();
            }
        } else if (id == kWinSHotkeyId)
            m_settings.taskbarWinS ? toggleAtTaskbar(false) : openWindowsSearch();
        else if (id == kScreenClipHotkeyId)
            startScreenClip();
        else if (id == kFolderMenuHotkeyId)
            folderMenuHotkey();
        else if (id == kPastePlainHotkeyId)
            m_clipboard->pastePlainNow(::GetForegroundWindow());
        else if (id == kPanelHotkeyId) {
            beginTrigger(TriggerSource::Hotkey, pressedAt);
            panelHotkey(pressedAt);
        }
        else if (id == kSettingsHotkeyId)
            settingsHotkey();
        else if (id == kDropPieHotkeyId)
            dropPieForSelection();
        else if (id >= kPreviewHotkeyId && id < kPreviewHotkeyId + int(std::size(kPreviewHolds))) {
            if (m_quickLook)
                m_quickLook->heldKey(kPreviewHolds[id - kPreviewHotkeyId].vk);
        } else if (id != kDialogJumpHotkeyId) {
            beginTrigger(TriggerSource::Hotkey, pressedAt);
            toggleLauncher(true, pressedAt);
        } else if (m_dialogJump && m_dialogJump->registered() && !clipboardInCharge())
            m_dialogJump->jump();
    };
    callbacks.shellRestarted = [this] { // Explorer let go of Win+V or Win+S, or took them back
        applyClipboardHotkeys();
        applyTaskbarHotkeys();
        if (m_searchBox)
            m_searchBox->reattach(); // onto the new taskbar
        if (m_dropPieHelper)
            m_dropPieHelper->retry(); // the user's token to start it with is there now
        QTimer::singleShot(3s, this, [this] { // once it has registered its own keys
            applyClipboardHotkeys();
            applyTaskbarHotkeys();
            applyWinKeyedHotkeys(); // ours, as the user chose them, if Explorer left them
            renewFolderWatch();
        });
    };
    callbacks.commandReceived = [this](const QString& command) { handleCommand(command); };
    // Explorer's "search here" (WinShunSearch.exe): the folder typed, words to come.
    callbacks.lanSend = [this](const QStringList& files) { lanSend({}, files, false); };
    callbacks.pinPicture = [this](const QString& file) { pictureAction(u"pin"_s, 0, file, false); };
    callbacks.hangPicture = [this](const QString& file) { hangPicture(file); };
    callbacks.runCommand = [this](const QString& id, const QString& path) { runMenuCommand(id, path); };
    callbacks.uri = [this](const QString& link) { openLink(link); };
    // Queued: the program that asked is waiting on its message.
    callbacks.preview = [this](HWND owner, const QString& path) {
        QMetaObject::invokeMethod(this, [this, owner, path] { previewForProgram(owner, path); }, Qt::QueuedConnection);
    };
    callbacks.searchHere = [this](const QString& folder) {
        m_launcher->noteSearchHere(folder); // not indexed (GitHub #52): searched on the disk all the same
        const bool asPanel = m_settings.openMode != u"box" || m_settings.autoPanelForContent;
        showLauncher(folder.endsWith(u'\\') ? folder + u' ' : folder + u"\\ "_s, {}, false, nullptr, nullptr, false, {}, asPanel);
    };
    // Directory Opus's double or middle click on blank space (WinShunSearch.exe,
    // put into Opus's settings by SettingsEditor::setOpusFolderMenu): Opus runs
    // it for both, and these settings say which opens the menu. Not with the
    // menu turned off: it may be there for its hotkey alone.
    callbacks.folderMenu = [this](const QString& folder, bool middle) {
        if (m_folderMenu && m_settings.folderMenu != u"off"
            && (middle ? m_settings.folderMenuMiddle : m_settings.folderMenuDouble)) // as set for every window (触发方式)
            m_folderMenu->requested(folder);
    };
    // Windows ends us right after this returns, or a few seconds in: the
    // clipboard history and the index saved first. Past those seconds its
    // "preventing shutdown" screen says why rather than a bare name.
    callbacks.sessionEnding = [this] {
        const HWND window = m_messages ? m_messages->hwnd() : nullptr;
        if (window)
            ::ShutdownBlockReasonCreate(window, reinterpret_cast<LPCWSTR>(tr("正在保存文件索引").utf16()));
        if (m_clipStore)
            m_clipStore->flush(); // what was copied just now
        m_index->shutdown();
        if (window)
            ::ShutdownBlockReasonDestroy(window);
    };
    callbacks.deviceChange = [this](WPARAM event, LPARAM data) -> LRESULT {
        return m_volumeNotifier ? m_volumeNotifier->handle(event, data) : TRUE;
    };
    // Once the disks have settled: after hibernating, the file cache is gone.
    callbacks.clipboardChanged = [this] { copyNoticed(); };
    callbacks.resumed = [this] {
        m_index->prewarmSoon(30s);
        m_index->recheckUnreadyVolumes(); // slow-mounting or BitLocker drives may be ready now
        m_index->shares().networkChanged(); // the servers may have gone, or come back, meanwhile
        if (m_switches)
            m_switches->refresh(); // keep awake whose end time passed while asleep ends now
        // Its pages are read back from the disk now, while the user signs in,
        // not at the first double Ctrl: after a hibernation, Windows had
        // dropped those IdleTrim handed back (~8,700 page faults, a first
        // opening ~260 ms instead of ~30, GitHub #111). Once the drivers and
        // the graphics device are back; after a sleep, everything is still
        // in memory and this costs one frame. IdleTrim keeps them until the
        // first use (IdleTrim::resumed): handed back at wake, they went while
        // every program read its own back (GitHub #111). The clipboard's too:
        // the first hotkey after a while away may be its.
        m_idleTrim->resumed();
        // The hotkeys are Windows' to keep (GitHub #736): registered again
        // at once, before another program waking up asks for the same keys,
        // and twice more once the session has settled.
        recheckHotkeys(u"resume"_s, true);
        QTimer::singleShot(5s, this, [this] { recheckHotkeys(u"resume+5s"_s, false); });
        QTimer::singleShot(30s, this, [this] { recheckHotkeys(u"resume+30s"_s, false); });
        // Before the prewarm below draws at it, and again once the displays
        // have had time to come back.
        for (const auto after : {2s, 12s, 40s})
            QTimer::singleShot(after, this, [] { reconcileScreenScale("resumed"); });
        QTimer::singleShot(5s, this, [this] {
            if (!launcherShown())
                prewarmLauncher();
        });
        QTimer::singleShot(6s, this, &App::prewarmClipboard);
    };
    callbacks.drawingMessage = [](UINT message, WPARAM wParam) { diagnostics::noteSystemMessage(message, wParam); };
    m_messages = std::make_unique<MessageWindow>(std::move(callbacks));
    watchCopies(); // the settings were applied before there was a window to listen with
    // Its hotkeys and the plugins' with no modifier: the listener that holds
    // them back over administrators' windows is told (GitHub #243). Once for
    // all the changes of a moment: a plugin's start registers several.
    plainkeys::setChanged([this] {
        if (std::exchange(m_plainHotkeysPending, true))
            return;
        QMetaObject::invokeMethod(this, &App::plainHotkeysChanged, Qt::QueuedConnection);
    });

    // Drives: let go of one being ejected or locked; index new ones, drop gone ones.
    VolumeNotifier::Callbacks volumeCallbacks;
    volumeCallbacks.releaseRequested = [this](const std::wstring& root) { m_index->suspendVolume(root); };
    volumeCallbacks.released = [this](const std::wstring& root) { m_index->resumeVolume(root); };
    volumeCallbacks.volumesChanged = [this] { m_index->refreshVolumes(); };
    m_volumeNotifier = std::make_unique<VolumeNotifier>(m_messages->hwnd(), std::move(volumeCallbacks));
    connect(m_index.get(), &IndexService::volumesChanged, this,
        [this] { m_volumeNotifier->track(m_index->heldVolumeRoots()); });
    m_messages->setTrayIconBadge(trayBadge());
    m_messages->showTrayIcon(trayTooltip());

    // The button on the taskbar (WinShunSearch.exe) sets it: over the taskbar,
    // or away again. Set before Win顺 was up (it started Win顺), it opens now.
    if (Settings::profile().isEmpty() || !Settings::portableFolder().isEmpty()) {
        m_taskbarEvent = win32::UniqueHandle(taskbar::createEvent());
        if (m_taskbarEvent.valid()) {
            m_taskbarNotifier = std::make_unique<QWinEventNotifier>(m_taskbarEvent.get());
            connect(m_taskbarNotifier.get(), &QWinEventNotifier::activated, this, [this] { toggleAtTaskbar(true); });
        } else {
            qWarning() << "No event for the taskbar button:" << ::GetLastError();
        }
    }

    applySettings(true);
    // The launcher's strip of kinds of file as its user left it (after
    // applySettings: the kinds are known by then).
    m_launcher->setFileChoice(ini::Store::of(statePath()).value(u"Search/FileType"_s).toString());
    // And the scope the user left it in (GitHub #263; after the strip's
    // choice, which says 文件 or 文件夹). Not where every opening starts
    // over in 全部 (clearAfterMinutes == 0): there is nothing to come back to.
    if (m_settings.clearAfterMinutes != 0)
        m_launcher->restoreScope();
    {
        const ini::Store& state = ini::Store::of(statePath());
        m_launcher->setGallery(state.value(u"Search/Gallery"_s, false).toBool());
        m_launcher->setThumbnailSize(state.value(u"Search/ThumbnailSize"_s, 160).toInt());
    }
    connect(m_launcher.get(), &Launcher::galleryChanged, this, [this] {
        ini::Store& state = ini::Store::of(statePath());
        state.setValue(u"Search/Gallery"_s, m_launcher->gallery());
        state.setValue(u"Search/ThumbnailSize"_s, m_launcher->thumbnailSize());
    });
    connect(m_launcher.get(), &Launcher::fileChoiceChanged, this, [this] {
        ini::Store::of(statePath()).setValue(u"Search/FileType"_s, m_launcher->fileChoice());
    });
    // 0.11 and before: where the taskbar box was dragged to. It has one
    // place now (taskbar::SearchBox), not to be dragged.
    if (ini::Store& state = ini::Store::of(statePath()); state.childGroups().contains(u"SearchBox"_s))
        state.remove(u"SearchBox"_s);
    applyTheme();
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, &App::applyTheme);

    m_settingsWatcher.addPath(Settings::filePath());
    connect(&m_settingsWatcher, &QFileSystemWatcher::fileChanged, this, [this] { m_settingsReload.start(); });

    m_index->start();
    if (m_serviceWanted) {
        if (m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None)
            startServiceRetry(); // the index waits for it meanwhile (accessWaitMs)
        else {
            m_serviceRetry.start(kServiceRecheck); // in use: looked at now and then, in case it goes away
            // Its version from the handshake at start; older than this copy (just
            // updated), it is said once the tray is up (ServiceUpdate.h).
            if (const auto service = std::dynamic_pointer_cast<ntfs::ServiceVolumeAccess>(m_index->volumeAccess())) {
                m_serviceVersionSeen = QString::fromStdWString(service->serviceVersion());
                QTimer::singleShot(std::chrono::seconds(5), this, &App::serviceUpdateHint);
            }
        }
    }
    QTimer::singleShot(std::chrono::seconds(5), this, &App::noGraphicsDriverHint); // once the tray is up
    m_apps->refresh(true); // in the background; about half a second
    m_places->refresh(true); // likewise

    if (Settings::profile().isEmpty() || !Settings::portableFolder().isEmpty())
        autostart::adoptIfOrphaned();
    if (firstRun) {
        // Autostart is on by default; the settings switch turns it off for good
        // (the settings file exists from now on, so this runs once). The task
        // is one for every copy: not taken from another copy that has it (the
        // installed one, when a portable copy first starts), and not by a
        // --profile copy at all (a second set of settings, or a test run).
        const bool otherProfile = !Settings::profile().isEmpty() && Settings::portableFolder().isEmpty();
        if (!otherProfile && !autostart::isSetUp())
            autostart::setEnabled(true);
        // A portable copy walks the folders (no UAC, like Everything's): the
        // settings offer the index service and running as administrator.
        const bool walking = !Settings::portableFolder().isEmpty()
            && m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None;
        // An account that cannot install the service (GitHub #52) is not told
        // to; with no service, the known folders are indexed, not the disks.
        const bool cannotInstall = m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None
            && m_serviceState == ntfs::ServiceState::NotInstalled && !userIsAdministrator();
        // None of the known folders on this PC's disks (all on a server, say:
        // GitHub #52 review): nothing is indexed until some are added.
        const bool noFolders = m_foldersInEffect && m_settings.indexFolderPaths().empty();
        std::function<void()> onClick;
        if (noFolders)
            onClick = [this] { showSettingsFor(u"Index/Folders"_s); };
        if (!fromOnboarding)
            m_messages->showNotification(tr("Win顺已在后台运行"),
            noFolders ? tr("双击 Ctrl 打开搜索。还没有要索引的文件夹，点这里在设置里添加；放在服务器上的文件夹，请加到“网络共享”里。")
                : m_foldersInEffect ? tr("双击 Ctrl 打开搜索。Win顺 先索引你常用的文件夹（桌面、文档、下载等），可以在设置里增减。")
                : cannotInstall ? tr("双击 Ctrl 打开搜索。Win顺 按文件夹遍历建立索引，首次运行需要一点时间。")
                : walking ? tr("双击 Ctrl 打开搜索。便携版按文件夹遍历建立索引；要快一些，可以在设置里安装索引服务，或以管理员身份运行。")
                          : tr("双击 Ctrl 打开搜索。首次运行需要一点时间建立文件索引。"),
            std::move(onClick));
    } else if (clipboardIsNew) {
        m_messages->showNotification(tr("Win顺 现在有剪贴板历史了"),
            m_settings.clipboard ? tr("复制过的文字、图片和文件都能找回来。点这里设置用 Win+V 打开它。")
                                 : tr("复制过的文字、图片和文件都能找回来。点这里打开它。"),
            [this] { showClipboardSettings(); });
    } else if (m_settings.onboardingCapturePending && !fromOnboarding) {
        m_messages->showNotification(tr("截图尚未启用"), tr("点这里在插件库中继续安装并确认权限。"),
            [this] { showPluginSettings(u"winshun.capture"_s); });
    } else if (!m_indexFolderProblem.isEmpty()) {
        m_messages->showNotification(tr("索引位置"), m_indexFolderProblem);
    }
    if (options.settings) {
        showSettings([settingsAt = options.settingsAt](QQuickWindow* window) {
            if (!settingsAt.isEmpty())
                QMetaObject::invokeMethod(window, "showPlace", Q_ARG(QVariant, QVariant(settingsAt)));
        });
    } else if (!options.background || !options.query.isEmpty())
        showLauncher(options.query);
    QTimer::singleShot(1s, this, &App::prewarmLauncher);
    QTimer::singleShot(1500ms, this, &App::prewarmClipboard);
    // Once the rush of a computer starting up is over.
    QTimer::singleShot(60s, this, [this] { m_fontListing = std::jthread(&uifont::listEveryFont); });
    return true;
}

bool App::createWindow()
{
    m_qml = std::make_unique<QQmlApplicationEngine>();
    m_qml->addImageProvider(u"fileicon"_s, new FileIconProvider); // engine takes ownership
    m_qml->addImageProvider(u"thumbnail"_s, new ThumbnailProvider); // result rows' pictures, videos, PDFs
    m_qml->addImageProvider(u"clipthumb"_s, new ClipThumbnailProvider); // clipboard rows' pictures
    m_preview->addImageProviders(m_qml.get()); // the picture in the preview (Alt+P)
    m_launcher->contentPane()->filePreview()->addImageProviders(m_qml.get()); // the search panel's 预览 tab
    m_clipboard->filePreview()->addImageProviders(m_qml.get()); // a copied file, beside the clipboard's list
    m_placement = std::make_unique<Placement>(Settings::dataDir() + u"\\state.ini"_s, u"Launcher"_s);
    m_placement->setAnimated(m_settings.openAnimation); // 弹出动画 (applySettings came before it)
    m_frame = std::make_unique<WindowFrame>(false);
    m_qml->setInitialProperties({
        {u"launcher"_s, QVariant::fromValue(m_launcher.get())},
        {u"clipboard"_s, QVariant::fromValue(m_clipboard.get())},
        {u"placement"_s, QVariant::fromValue(m_placement.get())},
        {u"frame"_s, QVariant::fromValue(m_frame.get())},
    });
    m_qml->loadFromModule(u"WinShun"_s, u"Main"_s);
    const auto roots = m_qml->rootObjects();
    if (roots.isEmpty())
        return false;
    // The Theme made now, whatever Main uses: it writes the look C++ draws
    // by (SystemTheme::nativeLook) as it is made and as it changes. The
    // plugins started before it get it at once, and every change after.
    m_qml->singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
    const auto nativeLookChanged = [this] {
        if (m_pluginHost)
            m_pluginHost->setAppearance(m_language, isDarkMode() ? u"dark"_s : u"light"_s, pluginLook());
        updateSearchBoxLook();
    };
    nativeLookChanged();
    SystemTheme::onNativeLookChanged(this, nativeLookChanged);
    m_window = qobject_cast<QQuickWindow*>(roots.constFirst());
    if (!m_window)
        return false;
    // Load Panel.qml on demand when expanded rather than bloating startup with
    // 2,000+ unused panel objects; trim D3D11 driver scratch buffers once hidden.
    win::attachIdleGraphics(m_window, 3s);

    // This window changes height on every frame of the scope strip's
    // animation. A vsync-throttled D3D11 swapchain can hold its first resize
    // for ~100 ms, then skip most of the transition. Present without that
    // wait; the desktop compositor still controls what reaches the screen.
    if (m_renderer == u"d3d11") {
        QSurfaceFormat format = m_window->requestedFormat();
        format.setSwapInterval(0);
        m_window->setFormat(format);
    }
    win::keepAlpha(m_window);
    m_window->create(); // native handle now, so DWM styling applies before the first show
    m_window->installEventFilter(this);
    diagnostics::watchWindow(m_window, u"launcher"_s);
    shellcontext::watchKeys(reinterpret_cast<HWND>(m_window->winId())); // which key asks for a context menu (eventFilter)
    m_inputModeWatch = std::make_unique<win::InputModeWatch>(
        reinterpret_cast<HWND>(m_window->winId()),
        [this] {
            if (!m_switchingLetters && (m_lettersPending || m_lettersGuard))
                QMetaObject::invokeMethod(this, &App::recheckLettersOnOpen, Qt::QueuedConnection);
        },
        [this] { disarmLettersGuard(); });
    m_lettersSettleTimer.setSingleShot(true);
    m_lettersSettleTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_lettersSettleTimer, &QTimer::timeout, this, &App::advanceLettersGuard);
    m_launcher->setWindow(m_window);
    m_preview->setLauncherWindow(m_window);
    m_placement->setWindow(m_window);
    m_frame->setWindow(m_window);
    // Its width is its user's: dragged at the left or right edge, both edges
    // move (the centre stays); a double click there goes back to 760.
    m_placement->rememberWidth(760, 640);
    // Off the middle, it was dragged there: said in the diagnostics, for a
    // report of a window that comes up off centre (GitHub #712).
    const auto noteSpot = [this](const QString& by) {
        const QPointF spot = m_placement->spot();
        if (spot.x() != 0.5)
            diagnostics::record(u"launcher-spot"_s, {{u"by"_s, by}, {u"x"_s, spot.x()}, {u"top"_s, spot.y()}});
    };
    noteSpot(u"saved"_s);
    connect(m_placement.get(), &Placement::userMoved, this, [noteSpot] { noteSpot(u"drag"_s); });
    m_frame->setSideSizing(true);
    connect(m_frame.get(), &WindowFrame::sideGrabbed, m_placement.get(), &Placement::beginSizing);
    connect(m_frame.get(), &WindowFrame::sideDoubleClicked, m_placement.get(), &Placement::resetWidth);
    connect(m_placement.get(), &Placement::widthReset, this, [this] {
        if (launcherShown())
            m_launcher->flash(tr("已恢复默认宽度"));
    });
    const auto tellSettings = [this] {
        if (m_settingsEditor)
            m_settingsEditor->setLauncherWidthSet(m_placement->customWidth());
    };
    connect(m_placement.get(), &Placement::boxWidthChanged, this, tellSettings);
    connect(m_placement.get(), &Placement::widthReset, this, tellSettings);
    m_searchField = m_window->findChild<QQuickItem*>(u"searchField"_s);
    if (m_searchField)
        m_searchField->installEventFilter(this); // the input method's questions, while it is in the box
    connect(m_window, &QWindow::activeChanged, this, [this] {
        if (m_window && !m_window->isActive()) {
            if (!m_lettersPending)
                m_lettersFirstActivation = false;
            disarmLettersGuard();
            launcherLostFront();
        } else if (m_window && m_window->isActive()) {
            if (::GetForegroundWindow() == reinterpret_cast<HWND>(m_window->winId()))
                stopLauncherRouting(); // in front after all (a click on it): its keys are its own
            if (m_pinnedStacking.standsBack()) { // over the other windows again, if kept so
                m_pinnedStacking.inFront();
                applyLauncherPin();
            }
            m_launcher->systemCommandDone();
            m_boxPressGrace.stop();
            lettersOnOpen();
            deliverTyping(); // asked for by typing elsewhere: the keys, if it is ready for them now
        }
        updateNumberKeys();
    });
    // Windows refused to bring it to the front (bringToFront: the taskbar's
    // box pressed again and again, say). The refused try made it the active
    // window of this thread all the same, in the background; another
    // program's window coming to the front then tells it nothing, and a
    // click elsewhere left it up. The front changing to another program's
    // window, Qt still holding it active, is that click. Out of context:
    // told through this (the GUI) thread's message loop.
    g_launcherApp = this;
    m_launcherFrontHook = ::SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &App::foregroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT);
    // Fresh rows coming in while it slides in beat a launcher that comes
    // late: keep the existing 60 ms fallback even if no frame arrives.
    // 200 ms for a frame that does not come. It was 60: with the software
    // renderer (a PC without a usable GPU, a virtual machine) the first
    // frame takes longer, and the window was seen before anything was drawn
    // in it, white or black (seen on Windows 10 in a VM, GitHub #234).
    m_launcherReveal.setWindow(m_window, 200ms, [this] { revealLauncher(); });
    connect(m_window, &QQuickWindow::sceneGraphInitialized, this, [] {
        qos::keepCurrentThreadResponsive(); // QSGRenderThread: stay off EcoQoS after long idle
    }, Qt::DirectConnection);
    connect(m_window, &QQuickWindow::frameSwapped, this, [this] {
        if (m_prewarming.load())
            QMetaObject::invokeMethod(this, &App::finishPrewarm, Qt::QueuedConnection);
    }, Qt::DirectConnection);
    // Cap how long we stay cloaked waiting for a cold name search or slow disk
    // stat: reveal on time and let fresh rows arrive in place.
    m_namesRevealWait.setSingleShot(true);
    m_namesRevealWait.setInterval(60ms);
    m_namesRevealWait.setTimerType(Qt::PreciseTimer);
    connect(&m_namesRevealWait, &QTimer::timeout, this, [this] {
        if (m_launcherReveal.pending() && m_typedRows == TypedRows::No)
            armReveal();
    });
    // Keys typed elsewhere wait for it (deliverTyping): its field becoming
    // the focus object (Qt has given the window its input method context by
    // then), and the cap. Then a moment's watch of what came of them. The
    // input method into English first, should that be set (the keys go
    // through it).
    connect(qGuiApp, &QGuiApplication::focusObjectChanged, this, &App::lettersOnOpen);
    connect(qGuiApp, &QGuiApplication::focusObjectChanged, this, &App::deliverTyping);
    m_typingCap.setSingleShot(true);
    m_typingCap.setTimerType(Qt::PreciseTimer);
    connect(&m_typingCap, &QTimer::timeout, this, &App::deliverTyping);
    m_typedRowsCap.setSingleShot(true);
    m_typedRowsCap.setInterval(kTypedRowsCap);
    m_typedRowsCap.setTimerType(Qt::PreciseTimer);
    connect(&m_typedRowsCap, &QTimer::timeout, this, [this] {
        if (m_typedRows == TypedRows::Awaited)
            revealLauncher(); // a slow search, or keys that typed nothing: seen as it is
    });
    m_handoffWatch.setSingleShot(true);
    m_handoffWatch.setInterval(500ms);
    connect(&m_handoffWatch, &QTimer::timeout, this, &App::endHandoff);
    m_keysWatch = std::make_unique<LauncherKeysWatch>(); // kept: the render thread's calls below use it
    connect(m_window, &QQuickWindow::afterSynchronizing, this, [watch = m_keysWatch.get()] {
        watch->synchronized();
    }, Qt::DirectConnection);
    connect(m_window, &QQuickWindow::frameSwapped, this, [watch = m_keysWatch.get()] {
        watch->frameSwapped();
    }, Qt::DirectConnection);
    return true;
}

// The clipboard's own window (ClipboardWindow.qml): not the launcher's, so
// that it can drop down under any search box of ours, and be as wide as it
// needs.
bool App::createClipWindow()
{
    m_clipPlacement = std::make_unique<Placement>(Settings::dataDir() + u"\\state.ini"_s, u"Clipboard"_s);
    m_clipPlacement->setAnimated(m_settings.openAnimation); // 弹出动画, as the launcher's (applySettings came before it)
    m_textCaret = std::make_unique<win::TextCaret>();
    m_clipFrame = std::make_unique<WindowFrame>(false);
    QQmlComponent component(m_qml.get(), u"WinShun"_s, u"ClipboardWindow"_s);
    QObject* object = component.createWithInitialProperties({
        {u"clipboard"_s, QVariant::fromValue(m_clipboard.get())},
        {u"placement"_s, QVariant::fromValue(m_clipPlacement.get())},
        {u"frame"_s, QVariant::fromValue(m_clipFrame.get())},
    });
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << component.errorString();
        delete object;
        return false;
    }
    m_clipWindow = window;
    win::attachIdleGraphics(window, 3s);
    connect(window, &QQuickWindow::sceneGraphInitialized, this, [] {
        qos::keepCurrentThreadResponsive(); // QSGRenderThread: stay off EcoQoS after long idle
    }, Qt::DirectConnection);
    win::keepAlpha(window);
    window->create();
    window->installEventFilter(this); // the Menu key, pasting into its search box
    styleWindow(window, SystemTheme::backdropAvailable());
    win::setDarkFrame(window, isDarkMode());
    m_clipboard->setWindow(window);
    m_clipPlacement->setWindow(window);
    m_clipPlacement->enableWindowSizing();
    m_clipFrame->setWindow(window);
    m_clipFrame->setResizable(true);
    m_clipDisplay = std::make_unique<ClipboardDisplay>(m_clipboard.get(), window, m_clipPlacement.get(), m_clipDisplayProbe);
    window->setProperty("displayController", QVariant::fromValue<QObject*>(m_clipDisplay.get()));
    connect(m_clipDisplay.get(), &ClipboardDisplay::geometryEdited, m_clipPlacement.get(), &Placement::adoptDisplayGeometry);
    connect(m_clipPlacement.get(), &Placement::userMoved, this, &App::offerClipboardSpot);
    connect(m_clipDisplay.get(), &ClipboardDisplay::focusLost, this, [this] { hideClipboard(true, "display-lost-focus"); });
    connect(m_clipDisplay.get(), &ClipboardDisplay::lost, this, [this] {
        if (!m_clipDisplayWanted || !m_clipWindow) return;
        m_clipDisplayWanted = false;
        m_clipWindow->setProperty("controllerEventsEnabled", true);
        emit m_clipboard->queryChanged();
        emit m_clipboard->placed();
        const HWND target = m_clipboard->target();
        stopKeyRouting();
        if (!m_clipWindow->isVisible()) return;
        if (win::isShellFlyout(target)) avoidClipboardShellFlyout(target);
        const bool keepFocus = startKeyRouting(target) || win::isShellFlyout(target);
        m_clipFrame->setNoActivate(keepFocus);
        win::setCloaked(m_clipWindow, false);
        ::SetWindowPos(reinterpret_cast<HWND>(m_clipWindow->winId()), HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        QMetaObject::invokeMethod(m_clipWindow, "presentNumberHints");
    });
    m_clipDisplay->start();
    connect(window, &QWindow::activeChanged, this, &App::updateDialogHotkey);
    connect(window, &QWindow::visibleChanged, this, &App::updateDialogHotkey);
    connect(window, &QWindow::activeChanged, this, [this] {
        // Clicking elsewhere or switching apps hides it, like a menu. Not at
        // once: on the way to another window of ours (the field it goes back
        // to), the focus may first go to none.
        if (m_clipWindow && !m_clipWindow->isActive())
            QMetaObject::invokeMethod(this, [this] {
                if (!m_clipWindow || m_clipWindow->isActive())
                    return;
                // Taken by a copied file's preview (as the launcher's, by
                // its own): a window of ours gives it back at once; the
                // handler's program, by itself.
                if (const FilePreview* preview = m_clipboard->filePreview(); preview->ownsForeground()) {
                    m_clipFrontLent = true;
                    if (preview->foregroundIsOurs())
                        win::bringToFront(m_clipWindow);
                    return;
                }
                if (takeClipboardFrontBack())
                    return;
                hideClipboard(true, "inactive");
            }, Qt::QueuedConnection);
    });
    m_clipReveal.setWindow(window, 150ms, [this] { uncloakClipboard(); });
    connect(window, &QQuickWindow::frameSwapped, this, [this] {
        if (m_clipPrewarming.load())
            QMetaObject::invokeMethod(this, &App::finishClipPrewarm, Qt::QueuedConnection);
    }, Qt::DirectConnection); // on the render thread
    updateCompanions();
    return true;
}

// The preview's window (FilePreview, PreviewWindow.qml): made the first time
// Alt+P is pressed, styled as the launcher, never activated. Sized at its
// edges (GitHub #186): the size dragged out is kept (state.ini [Preview]) and
// is every file's from then on; FilePreview still places it by the launcher.
QQuickWindow* App::createPreviewWindow()
{
    return makePreviewWindow(*m_preview, nullptr, m_previewFrame, u"Preview"_s);
}

// 空格预览's, the same window in the middle of the screen, with a size of its
// own (state.ini [QuickLook]).
QQuickWindow* App::createQuickLookWindow()
{
    // Its pictures from the preview there is now (turned off and on, a new one).
    m_quickLook->preview()->addImageProviders(m_qml.get());
    return makePreviewWindow(*m_quickLook->preview(), m_quickLook.get(), m_quickLookFrame, u"QuickLook"_s);
}

// DialogBar's preview window (GitHub #836): made lazily the first time a row
// in a file dialog's search bar is previewed, placed beside or above the bar.
QQuickWindow* App::createDialogPreviewWindow()
{
    m_dialogPreview->addImageProviders(m_qml.get());
    return makePreviewWindow(*m_dialogPreview, nullptr, m_dialogPreviewFrame, u"DialogPreview"_s);
}

QQuickWindow* App::makePreviewWindow(
    FilePreview& preview, QuickLook* quickLook, std::unique_ptr<WindowFrame>& frame, const QString& sizeGroup)
{
    frame = std::make_unique<WindowFrame>(false);
    QQmlComponent component(m_qml.get(), u"WinShun"_s, u"PreviewWindow"_s);
    QVariantMap properties {
        {u"preview"_s, QVariant::fromValue(&preview)},
        {u"frame"_s, QVariant::fromValue(frame.get())},
    };
    if (quickLook)
        properties.insert(u"quickLook"_s, QVariant::fromValue(quickLook));
    QObject* object = component.createWithInitialProperties(properties);
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << component.errorString();
        delete object;
        return nullptr;
    }
    win::keepAlpha(window);
    window->create();
    styleWindow(window, SystemTheme::backdropAvailable());
    win::setDarkFrame(window, isDarkMode());
    frame->setWindow(window);
    frame->setNoActivate(true); // the launcher (or Explorer) keeps the keyboard; Mica drawn as active all the same
    frame->setResizable(true);
    auto* size = new SavedWindowSize(statePath(), sizeGroup, window);
    size->setOwnerPlaced(true);
    size->setWindow(window);
    connect(size, &SavedWindowSize::chosenChanged, &preview, [&preview, size] { preview.setUserSize(size->chosen()); });
    preview.setUserSize(size->chosen());
    win::attachIdleGraphics(window, 3s, 60s, [this] {
        if (m_qml)
            m_qml->collectGarbage();
        if (m_idleTrim)
            m_idleTrim->poke();
    });
    return window;
}

// The first search of the web shortcuts is the default (defaultWebSearchUrl).
// WINSHUN_WEB_DRYRUN (tests): said in the log (WINSHUN_LOG_INFO), not opened.
const WebShortcuts& App::activeWebShortcuts() const
{
    static const WebShortcuts empty;
    return m_pluginHost && webplugin::available(m_pluginHost->catalog()) ? m_settings.webShortcuts : empty;
}

void App::applyWebSearch()
{
    if (!m_pluginHost || !m_launcher)
        return;
    const auto& shortcuts = activeWebShortcuts();
    QList<std::pair<QString, QString>> keywords;
    for (const auto& shortcut : shortcuts)
        keywords.append({shortcut.keyword, shortcut.name});
    m_pluginHost->setWebKeywords(keywords);
    m_launcher->setWebShortcuts(shortcuts);
    m_launcher->setWebSuggestions(!shortcuts.isEmpty() && m_settings.webSuggestions);
    m_launcher->setWebFallback(m_settings.webFallback);
    m_launcher->setWebBrowser(m_settings.webBrowser);
}

void App::openBrowserUrl(const QString& url)
{
    if (url.isEmpty())
        return;
    static const bool dryRun = qEnvironmentVariableIsSet("WINSHUN_WEB_DRYRUN");
    qInfo().noquote() << (dryRun ? u"Web: would open %1"_s : u"Web: open %1"_s).arg(url);
    if (!dryRun && m_settings.webBrowser.isEmpty())
        shell::openUrl(url);
    else if (!dryRun)
        shell::openUrlWith(m_settings.webBrowser, url);
}

bool App::openWebSearch(const QString& query)
{
    const QString url = selectedWordsUrl(activeWebShortcuts(), query);
    if (url.isEmpty())
        return false;
    openBrowserUrl(url);
    return true;
}

bool App::eventFilter(QObject* watched, QEvent* event)
{
    // Qt has just set this window's frame light, and every other frameless
    // one's: the application palette changed, the scheme maybe not (an
    // accent colour; Windows' own colours coming in after sign-in, GitHub
    // #120), and then applyTheme does not run.
    if (event->type() == QEvent::ApplicationPaletteChange)
        guardDarkFrames();
    // A click in the clipboard window while its hotkey is held: one on a row
    // picks it (Ctrl+click several), and letting go pastes them (GitHub
    // #539, Clipboard::pickHeld); any other press ends the hold, the mouse
    // taking over (#107). Told once Qt is through with the release (the
    // row's click comes with it).
    if (m_hold && watched == m_clipWindow) {
        const QEvent::Type type = event->type();
        const bool mouse = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick
            || type == QEvent::MouseButtonRelease;
        const Qt::MouseButton button = mouse ? static_cast<QMouseEvent*>(event)->button() : Qt::NoButton;
        if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick) {
            if (button == Qt::LeftButton)
                m_holdClickFrom = m_holdPicks;
            else
                endClipboardHold("click");
        } else if (type == QEvent::MouseButtonRelease && button == Qt::LeftButton && m_holdClickFrom) {
            QMetaObject::invokeMethod(this, [this, from = *m_holdClickFrom] {
                if (m_hold && m_holdPicks == from)
                    endClipboardHold("click");
            }, Qt::QueuedConnection);
            m_holdClickFrom.reset();
        }
    }
    // Held over an administrator's program: the window's own keys tell what
    // a hook would (m_ownWatch). Once Qt is through with this one.
    if (m_ownWatch && watched == m_clipWindow) {
        if (event->type() == QEvent::KeyRelease) {
            QMetaObject::invokeMethod(this, &App::checkClipboardHold, Qt::QueuedConnection);
        } else if (event->type() == QEvent::KeyPress) {
            const auto* key = static_cast<QKeyEvent*>(event);
            const unsigned vk = key->nativeVirtualKey();
            const Qt::KeyboardModifiers qt = key->modifiers();
            const unsigned held = (qt & Qt::ControlModifier ? hotkeysteps::kCtrl : 0u)
                | (qt & Qt::AltModifier ? hotkeysteps::kAlt : 0u) | (qt & Qt::ShiftModifier ? hotkeysteps::kShift : 0u)
                | (qt & Qt::MetaModifier ? hotkeysteps::kWin : 0u);
            if (!key->isAutoRepeat() && vk != m_ownWatch->vk() && hotkeysteps::modifierOf(vk) == 0)
                clipboardHoldNote(m_ownWatch->other(vk, held), ::GetTickCount64()); // the key itself goes on to the window
        }
    }
    if (m_browseHotkey && watched == m_clipWindow) {
        bool done = event->type() == QEvent::MouseButtonPress;
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
            const auto* key = static_cast<QKeyEvent*>(event);
            const unsigned vk = key->nativeVirtualKey();
            const unsigned modifier = hotkeysteps::modifierOf(vk);
            done = event->type() == QEvent::KeyRelease
                ? (modifier & m_browseModifiers) != 0
                : vk != m_browseVk && modifier == 0;
        }
        if (done)
            m_browseHotkey = 0;
    }
    if (event->type() == QEvent::Close && (watched == m_window || watched == m_clipWindow)) {
        // These windows are kept between openings. QWindow::close would
        // destroy the HWND and detach Placement and WindowFrame.
        event->ignore();
        if (watched == m_window)
            hideLauncher();
        else {
            m_clipboard->setPinned(false); // a system close also closes a pinned clipboard
            hideClipboard();
        }
        return true;
    }
    // The launcher's field, drawn in the box on the taskbar: the input
    // method's window goes by the caret there.
    if (watched == m_searchField && event->type() == QEvent::InputMethodQuery && m_launcher->inTaskbarBox()) {
        auto* query = static_cast<QInputMethodQueryEvent*>(event);
        const Qt::InputMethodQueries rects = query->queries() & (Qt::ImCursorRectangle | Qt::ImAnchorRectangle);
        if (const std::optional<QRectF> caret = rects ? boxCaretInField() : std::nullopt) {
            static_cast<QObject*>(m_searchField)->event(event); // the field's own answers to the rest
            if (rects & Qt::ImCursorRectangle)
                query->setValue(Qt::ImCursorRectangle, *caret);
            if (rects & Qt::ImAnchorRectangle)
                query->setValue(Qt::ImAnchorRectangle, *caret);
            return true;
        }
    }
    // Keys typed elsewhere just went to the launcher (GitHub #103): when its
    // field first got a composition or text from them. Never what.
    if (watched == m_searchField && m_keysWatch && m_keysWatch->watching()) {
        if (event->type() == QEvent::InputMethod) {
            const auto* input = static_cast<QInputMethodEvent*>(event);
            if (!input->commitString().isEmpty())
                m_keysWatch->fieldGot(true);
            else if (!input->preeditString().isEmpty())
                m_keysWatch->fieldGot(false);
        } else if (event->type() == QEvent::KeyPress && !static_cast<QKeyEvent*>(event)->text().isEmpty()) {
            m_keysWatch->fieldGot(true);
        }
    }
    // Pasted into a one-line field (the search boxes, the settings' fields):
    // several lines go in as one. Before the field sees the keys.
    if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->matches(QKeySequence::Paste)) {
        if (auto* window = qobject_cast<QQuickWindow*>(watched); window && textfield::pasteOneLine(window->activeFocusItem()))
            return true;
    }
    if (watched == m_window && event->type() == QEvent::ContextMenu
        && static_cast<QContextMenuEvent*>(event)->reason() == QContextMenuEvent::Keyboard) {
        // Shift+Menu and Ctrl+Shift+F10 ask for the shell's menu, the Menu
        // key and Shift+F10 for Win顺's. Main.qml takes the chords as keys
        // when Qt hands them on as such; an IME in its Chinese mode keeps
        // the press for itself, and only this event (from the release)
        // tells, so the key is looked up (shellcontext::watchKeys). Not
        // when the shell's menu is up or about to be (opened from the key):
        // that is the release's event, and the menu has the keyboard.
        const Qt::KeyboardModifiers modifiers = static_cast<QContextMenuEvent*>(event)->modifiers();
        const UINT key = shellcontext::lastKeyPressed();
        const bool system = (modifiers & Qt::ShiftModifier)
            && (key == VK_APPS || (key == VK_F10 && (modifiers & Qt::ControlModifier)));
        if (!m_launcher->systemMenuBusy())
            emit m_launcher->contextMenuKeyPressed(system);
        return true;
    }
    if (watched == m_clipWindow && event->type() == QEvent::ContextMenu
        && static_cast<QContextMenuEvent*>(event)->reason() == QContextMenuEvent::Keyboard) {
        emit m_clipboard->contextMenuKeyPressed();
        return true;
    }
    if (watched == m_barWindow && m_dialogBar && event->type() == QEvent::ContextMenu
        && static_cast<QContextMenuEvent*>(event)->reason() == QContextMenuEvent::Keyboard) {
        emit m_dialogBar->contextMenuKeyPressed();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

void App::applyTheme()
{
    const bool dark = isDarkMode();
    win::setMenuTheme(dark);
    if (m_pluginHost)
        m_pluginHost->setAppearance(m_language, dark ? u"dark"_s : u"light"_s, pluginLook());
    if (m_window) {
        styleWindow(m_window, SystemTheme::backdropAvailable());
        applySearchShadow();
    }
    if (m_clipWindow)
        styleWindow(m_clipWindow, SystemTheme::backdropAvailable());
    if (QQuickWindow* preview = m_preview ? m_preview->window() : nullptr)
        styleWindow(preview, SystemTheme::backdropAvailable());
    if (m_preview)
        m_preview->setDark(dark);
    if (m_quickLook) {
        if (QQuickWindow* preview = m_quickLook->preview()->window())
            styleWindow(preview, SystemTheme::backdropAvailable());
        m_quickLook->preview()->setDark(dark);
    }
    if (m_dialogPreview) {
        if (QQuickWindow* preview = m_dialogPreview->window())
            styleWindow(preview, SystemTheme::backdropAvailable());
        m_dialogPreview->setDark(dark);
    }
    if (m_settingsWindow)
        styleWindow(m_settingsWindow, SystemTheme::backdropAvailable());
    if (m_pluginUi)
        m_pluginUi->restyleAll(SystemTheme::backdropAvailable(), dark);
    if (m_barWindow)
        styleWindow(m_barWindow);
    updateSearchBoxLook(); // the accent
    guardDarkFrames();
}

// The box's shadow as set. The panel keeps the standard one: sized at its
// edges, it has a sizing frame (WS_THICKFRAME), and DWM gives any such window
// its full shadow (pitfalls: 搜索框阴影); Main.qml's WindowEdge likewise.
void App::applySearchShadow()
{
    if (m_window)
        win::setWindowShadow(m_window, m_launcher && m_launcher->panel()
                ? win::WindowShadow::Standard : static_cast<win::WindowShadow>(SystemTheme::searchShadow()));
}

void App::guardDarkFrames()
{
    // The frames' dark mode only once Qt has set its own (light) one, a few
    // milliseconds later; then watch them for a while (see win::setDarkFrame).
    m_darkFrame = isDarkMode();
    m_darkFrameWatch.start();
    m_darkFrameGuard.start();
}

// Theme and language take effect at once, in every window, without a restart.
void App::applyAppearance()
{
    SystemTheme::setRoundedCorners(m_settings.corners == u"round");
    SystemTheme::setSearchShadow(m_settings.searchShadow); // 搜索框阴影 (GitHub #412)
    applySearchShadow(); // not made yet the first time: applyTheme sets it then
    SystemTheme::setUiStyle(m_settings.uiStyle);
    SystemTheme::setSeasonalMode(m_settings.seasonalTheme);
    SystemTheme::setSeasonalFullTheme(m_settings.seasonalFullTheme);
    SystemTheme::setGlassAppearance(m_settings.glassTransparency, m_settings.glassClarity);
    SystemTheme::setHoverTips(m_settings.hoverTips); // 悬停提示 (GitHub #368)
    SystemTheme::setHoverTipKinds(m_settings.hoverTipsInterface, m_settings.hoverTipsActions, m_settings.hoverTipsPaths); // GitHub #440
    SavedWindowSize::setRemembering(m_settings.rememberWindowSize); // 记住窗口大小 (GitHub #401)
    updateSearchBoxLook(); // the native child redraws on its own thread
    // 界面大小: QML follows SystemTheme; the bar by file dialogs is placed by its heights.
    if (SystemTheme::uiSize() != m_settings.uiSize) {
        SystemTheme::setUiSize(m_settings.uiSize);
        DialogBar::setUiSize(m_settings.uiSize);
        if (m_placement)
            m_placement->resized();
        if (m_clipboard && m_settings.clipboardUiSize == u"follow")
            m_clipboard->setRowOptions(m_settings.clipboardClickAction, m_settings.clipboardPictureSize, m_settings.uiSize);
        if (m_clipPlacement)
            m_clipPlacement->resized();
        if (m_dropPieHelper)
            m_dropPieHelper->update(m_settings);
    }
    SystemTheme::setBackdropOn(m_settings.transparency == u"on"); // Mica stays set up behind, covered when off
    // Unknown follows Windows. Everything else reads the scheme from the style
    // hints and listens to colorSchemeChanged (see applyTheme, SystemTheme).
    QGuiApplication::styleHints()->setColorScheme(m_settings.theme == u"dark" ? Qt::ColorScheme::Dark
            : m_settings.theme == u"light"                                     ? Qt::ColorScheme::Light
                                                                               : Qt::ColorScheme::Unknown);

    const QString language = Settings::resolveLanguage(m_settings.language);
    if (language == m_language) {
        if (m_pluginHost) // the plugins' windows look the same (corners, size, transparency, theme)
            m_pluginHost->setAppearance(m_language, isDarkMode() ? u"dark"_s : u"light"_s, pluginLook());
        return;
    }
    m_language = language;
    uiLanguage::apply(m_translator, u"winshun"_s, language);
    QGuiApplication::setApplicationDisplayName(tr("Win顺"));
    if (m_updater)
        m_updater->setChinese(uiLanguage::isChinese(language));

    if (m_pluginHost)
        m_pluginHost->setAppearance(language, isDarkMode() ? u"dark"_s : u"light"_s, pluginLook());
    applyOwnPlaces(); // their names

    if (!m_qml)
        return; // starting up: nothing shown yet
    m_qml->retranslate();
    if (m_settingsQml)
        m_settingsQml->retranslate();
    updateDoubleTapActions();
    m_launcher->retranslate();
    updateSearchBoxLook();
    m_clipboard->retranslate();
    if (m_settingsEditor) {
        m_settingsEditor->plugins()->setLocale(language); // the cards' names and texts
        m_settingsEditor->retranslateFolders(); // GitHub #52: the indexed folders' cards
        refreshIndexAccess(); // and the line saying what is indexed now
    }
    m_messages->setTrayTooltip(trayTooltip());
    applyHotkey(); // its error message
    applyFolderMenuHotkey();
    applyPastePlainHotkey();
    refreshContentIndexStatus();
}

void App::stepUiSize(int delta, bool fromDialogBar)
{
    const uisize::StepResult next = uisize::step(uisize::parse(m_settings.uiSize), delta);
    if (next.changed) {
        m_settings.uiSize = uisize::name(next.size).toString();
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
        applyAppearance();
    }
    const QString message = uisize::feedback(next, delta);
    if (fromDialogBar) {
        if (m_dialogBar)
            m_dialogBar->flash(message);
    } else if (m_launcher) {
        m_launcher->notifyUiSize(message, uisize::index(next.size));
    }
}

// GitHub #682: dragged out of the way, it came back beside the mouse next time,
// and 剪贴板打开位置 › 上次的位置 was not found. Offered in the window, a few times
// in all.
void App::offerClipboardSpot()
{
    constexpr int kOffers = 3;
    if (m_settings.clipboardOpenAt == u"last" || !m_clipWindow || !m_clipWindow->isVisible() || m_clipboard->spotOffered())
        return;
    ini::Store& state = ini::Store::of(statePath());
    const int offered = state.value(u"Hints/KeepClipboardSpot"_s).toInt();
    if (offered >= kOffers)
        return;
    state.setValue(u"Hints/KeepClipboardSpot"_s, offered + 1);
    m_clipboard->offerSpot();
}

void App::keepClipboardSpot()
{
    m_settings.clipboardOpenAt = u"last"_s;
    m_settings.save();
    if (m_settingsEditor) // its copy must not bring the old value back with its next change
        m_settingsEditor->setSettings(m_settings);
    m_backup->soon();
    m_clipPlacement->keepHere();
    m_clipboard->flash(tr("以后都开在这里，设置 › 剪贴板里可以改回"));
}

// The footer's 启用 after the box was expanded by hand (Launcher::tellExpandHint):
// the shortcut pressed again expands it from now on. What it costs is said, as
// is the way back: it no longer closes the box.
void App::expandOnAgain()
{
    if (m_settings.shortcutAgain == u"panel")
        return;
    m_settings.shortcutAgain = u"panel"_s;
    m_settings.save();
    if (m_settingsEditor) // its copy must not bring the old value back with its next change
        m_settingsEditor->setSettings(m_settings);
    m_backup->soon();
    m_launcher->flash(tr("已启用：呼出键再按一次展开，Esc 关闭（设置里可改回）"), 8s);
}

void App::stepClipboardUiSize(int delta)
{
    const bool wasFollowing = m_settings.clipboardUiSize == u"follow";
    const uisize::Size globalSize = uisize::parse(m_settings.uiSize);
    const uisize::Size current = wasFollowing ? globalSize : uisize::parse(m_settings.clipboardUiSize);
    if (delta == 0) {
        const bool changed = !wasFollowing;
        if (changed) {
            m_settings.clipboardUiSize = u"follow"_s;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
            if (m_clipboard)
                m_clipboard->setRowOptions(m_settings.clipboardClickAction, m_settings.clipboardPictureSize, m_settings.uiSize);
            if (m_clipPlacement)
                m_clipPlacement->resized();
        }
        if (m_clipboard)
            m_clipboard->flash(uisize::feedback({globalSize, changed, false}, 0, true, true));
        return;
    }
    const uisize::StepResult next = uisize::step(current, delta);
    if (next.changed) {
        m_settings.clipboardUiSize = uisize::name(next.size).toString();
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
        if (m_clipboard)
            m_clipboard->setRowOptions(m_settings.clipboardClickAction, m_settings.clipboardPictureSize, m_settings.clipboardUiSize);
        if (m_clipPlacement)
            m_clipPlacement->resized();
    }
    if (m_clipboard)
        m_clipboard->flash(uisize::feedback(next, delta, true, false));
}

QString App::trayTooltip() const
{
    QString tip = m_settings.doubleCtrl && m_settings.doubleTapAction == u"launcher"
        ? tr("Win顺 — %1 打开").arg(doubleCtrlName()) : tr("Win顺");
    const SwitchState awake = m_switches ? m_switches->state(u"keep-awake") : SwitchState {};
    if (awake.on == SwitchState::Value::On)
        tip = awake.until.isValid() ? tr("%1 · 保持唤醒到 %2").arg(tip, awake.until.time().toString(u"HH:mm"_s))
                                    : tr("%1 · 保持唤醒").arg(tip);
    if (m_updater && m_updater->badge())
        tip = tr("%1 · 有新版本 %2").arg(tip, m_updater->availableVersion());
    else if (const int plugins = m_pluginUpdates ? m_pluginUpdates->count() : 0; plugins > 0)
        tip = tr("%1 · %n 个插件有新版本", "", plugins).arg(tip);
    return tip;
}

// The dot on the tray icon: a newer Win顺, or plugin versions waiting for the
// user (自动更新插件 off, new permissions, a failed try), which the tray
// menu's first line and the settings' 插件 then show. Only seen in the menu
// and the open settings before, missed by whoever opened neither.
bool App::trayBadge() const
{
    return (m_updater && m_updater->badge()) || (m_pluginUpdates && m_pluginUpdates->count() > 0);
}

void App::refreshTrayBadge()
{
    if (!m_messages)
        return;
    const bool badge = trayBadge();
    if (badge != m_trayBadge) {
        m_trayBadge = badge;
        qInfo().noquote() << "Tray: the dot" << (badge ? u"on"_s : u"off"_s) << "- a newer WinShun:" << (m_updater && m_updater->badge())
                          << "plugins waiting:" << (m_pluginUpdates ? m_pluginUpdates->count() : 0);
    }
    m_messages->setTrayIconBadge(badge);
    m_messages->setTrayTooltip(trayTooltip());
}

// "双击 Ctrl", "双击左 Alt", "双击 Shift": the key as set. Without the
// search's double tap, the clipboard's own.
QString App::doubleCtrlName() const
{
    if (!m_settings.doubleCtrl)
        return tr("双击 %1").arg(SettingsEditor::tapKeyName(m_settings.clipboardTapKey()));
    const QString key = m_settings.doubleTapKey == u"alt" ? u"Alt"_s : m_settings.doubleTapKey == u"shift" ? u"Shift"_s : u"Ctrl"_s;
    if (m_settings.doubleCtrlKey == u"left")
        return tr("双击左 %1").arg(key);
    if (m_settings.doubleCtrlKey == u"right")
        return tr("双击右 %1").arg(key);
    return tr("双击 %1").arg(key);
}

void App::applySettings(bool initial)
{
    const Settings* prev = (!initial && m_appliedSettings) ? &*m_appliedSettings : nullptr;
    const bool hostChanged = m_appliedPluginHost != static_cast<bool>(m_pluginHost);
    const auto changed = [prev, this](auto&& proj) -> bool {
        return !prev || proj(*prev) != proj(m_settings);
    };

    // Answering for Everything (GitHub #40): its window only while the switch is on.
    if (m_settings.everythingCompat != static_cast<bool>(m_everything)) {
        if (m_settings.everythingCompat)
            m_everything = std::make_unique<EverythingServer>([service = m_index.get()] { return service->index(); });
        else
            m_everything.reset();
    }
    // 网络代理 (GitHub #84): for every request over WinHTTP, from the next on. A
    // manual address that is not a good one follows the system's, as the page says.
    if (changed([](const Settings& s) { return std::tie(s.proxyMode, s.proxyAddress); })) {
        if (const proxy::Address address = proxy::parse(m_settings.proxyAddress); m_settings.proxyMode == u"none")
            http::setProxy(http::Proxy::None);
        else if (m_settings.proxyMode == u"manual" && address.ok())
            http::setProxy(http::Proxy::Named, address.server);
        else
            http::setProxy(http::Proxy::System);
    }

    const bool languageChanged = changed([](const Settings& s) { return s.language; });
    const bool pluginsListChanged = changed([](const Settings& s) { return s.plugins; });
    const bool globalHotkeysChanged = languageChanged || pluginsListChanged
        || changed([](const Settings& s) {
            return std::tie(s.hotkey, s.panelHotkey, s.settingsHotkey, s.dropPie, s.dropPieHotkey, s.folderMenu,
                s.folderMenuHotkey, s.pastePlainHotkey, s.clipboardHotkey, s.clipboardWinV, s.clipboardNumberKeys,
                s.clipboardQuickPaste, s.numberKeys, s.taskbarWinS, s.doubleCtrl, s.doubleTapKey, s.doubleCtrlKey,
                s.doubleTapAction);
        });
    const bool keyListenerChanged = globalHotkeysChanged
        || changed([](const Settings& s) {
            return std::tie(s.doubleCtrlPauseInGames, s.doubleCtrlPauseInFullScreen, s.doubleCtrlExcludedApps,
                s.clipboardDoubleTap, s.folderMenuDouble, s.folderMenuMiddle, s.folderMenuExplorer,
                s.folderMenuDesktop, s.folderMenuArke);
        });
    const bool appearanceChanged = languageChanged
        || changed([](const Settings& s) {
            return std::tie(s.corners, s.searchShadow, s.uiStyle, s.seasonalTheme, s.seasonalFullTheme, s.glassTransparency, s.glassClarity, s.hoverTips,
                s.hoverTipsInterface, s.hoverTipsActions, s.hoverTipsPaths, s.rememberWindowSize, s.uiSize,
                s.clipboardUiSize, s.clipboardClickAction, s.clipboardPictureSize, s.transparency, s.theme,
                s.taskbarIcon, s.taskbarSearchBoxStyle, s.taskbarSearchBoxSide);
        });
    const bool clipboardCoreChanged = globalHotkeysChanged
        || changed([](const Settings& s) {
            return std::tie(s.clipboard, s.clipboardMaxItems, s.clipboardMaxDays, s.clipboardKeepPlace,
                s.clipboardDuplicates, s.clipboardMissingFiles, s.clipboardImages, s.clipboardPrivateWindows, s.clipboardExcludedApps,
                s.clipboardDoubleTap, s.clipboardKeys);
        });
    const bool taskbarChanged = globalHotkeysChanged
        || changed([](const Settings& s) {
            return std::tie(s.winShiftS, s.taskbarStartTyping, s.taskbarSearchBox, s.taskbarSearchBoxStyle, s.taskbarSearchBoxSide,
                s.explorerTyping, s.explorerTypingFrame, s.opusTyping, s.oneCommanderTyping, s.arkeTyping,
                s.desktopTyping, s.pasteFileEnabled, s.pasteFileCtrlV, s.spacePreview, s.spacePreviewFolders,
                s.spacePreviewSkipTypes, s.dialogBar, s.dialogTyping);
        });
    const bool mcpChanged = pluginsListChanged
        || changed([](const Settings& s) {
            return std::tie(s.mcp, s.mcpAllowOpen, s.mcpClipboard, s.clipboard, s.mcpScreenshot, s.mcpSettings,
                s.mcpExcludedPaths, s.mcpPlugins, s.mcpPluginActions, s.contentSearch, s.contentExtensions,
                s.contentMaxSizeMB, s.contentDocuments, s.contentInLowPriority, s.excludedTypes, s.excludedFileNames,
                s.kindOrder);
        });

    applyFolderMenu(); // before the listener, which tells it double clicks
    if (appearanceChanged || changed([](const Settings& s) { return std::tie(s.dropPie, s.dropPieHotkey); }))
        applyDropPie(); // likewise its key
    if (keyListenerChanged) {
        applyKeyListener();
        refreshDoubleTapNote();
    }
    applyDialogs();
    if (initial || clipboardCoreChanged)
        applyClipboard(initial);
    if (initial || taskbarChanged)
        applyTaskbar(initial);
    // The tray's icon and the taskbar box's: Win顺's colours, or the taskbar's one.
    if (appearanceChanged)
        m_messages->setTrayIconMono(m_settings.taskbarIcon == u"mono");
    if (keyListenerChanged || languageChanged)
        m_messages->setTrayTooltip(trayTooltip()); // which Ctrl
    if (appearanceChanged || taskbarChanged)
        updateSearchBoxLook();
    if (mcpChanged)
        applyMcp();
    if (changed([](const Settings& s) { return std::tie(s.portableFolders, s.appNames, s.hiddenApps); }))
        m_apps->setUserApps(m_settings.userApps()); // portable programs and the names given to apps (#505)
    filemanager::setCustomCommands(m_settings.fileManagerOpenCommand, m_settings.fileManagerRevealCommand);
    for (const auto& [kind, name] : filemanager::kSettingNames) {
        if (m_settings.fileManager == QLatin1StringView(name))
            shell::setFileManager(kind);
    }

    if (!initial && appearanceChanged)
        applyAppearance();
    if (changed([](const Settings& s) { return s.explorerMenu; }))
        shellmenu::apply(m_settings.explorerMenu); // in Windows' language, not Win顺's (GitHub #190)
    if ((hostChanged || pluginsListChanged || changed([](const Settings& s) { return s.explorerPinPicture; }))
        && (m_pluginHost || !m_settings.explorerPinPicture))
        shellmenu::applyPinPicture(m_settings.explorerPinPicture && !picturePlugin(u"pin"_s).isEmpty());
    if ((hostChanged || pluginsListChanged || changed([](const Settings& s) { return s.explorerHangPicture; }))
        && (m_pluginHost || !m_settings.explorerHangPicture))
        shellmenu::applyHangPicture(m_settings.explorerHangPicture && !picturePlugin(u"pin"_s).isEmpty());
    if (changed([](const Settings& s) { return s.uriProtocol; }))
        shellmenu::applyUriProtocol(m_settings.uriProtocol);
    if (changed([](const Settings& s) { return s.pasteFileEnabled && s.pasteFileMenu; }))
        shellmenu::applyPasteFile(m_settings.pasteFileEnabled && m_settings.pasteFileMenu);
    m_updater->setNotify(m_settings.updateNotify);
    m_updater->setAutomatic(m_settings.autoUpdate);
    m_updater->setReporting(m_settings.usageReport);
    if (m_pluginUpdates
        && (pluginsListChanged
            || changed([](const Settings& s) { return std::tie(s.autoUpdate, s.pluginAutoUpdate, s.pluginDeveloperMode); }))) {
        m_pluginUpdates->setChecks(m_settings.autoUpdate);
        m_pluginUpdates->setAutomatic(m_settings.pluginAutoUpdate);
        m_pluginUpdates->setPolicy(m_settings.pluginDeveloperMode, m_settings.plugins);
    }
    if (changed([](const Settings& s) { return std::tie(s.backupKeep, s.backupFolder); })) {
        m_backup->setKeep(m_settings.backupKeep);
        m_backup->setFolder(m_settings.backupFolder);
    }
    if (pluginsListChanged)
        updateCloudBackupPlugin();
    if (m_sync
        && (pluginsListChanged
            || changed([](const Settings& s) { return std::tie(s.settingsSync, s.backupFolder, s.settingsSyncFavorites); }))) {
        // Besides the backup folder, settings sync can go through the cloud
        // backup plugin once it is installed, on and has an address.
        const PluginConfig* cloud = m_settings.plugin(u"winshun.cloudbackup");
        const bool installedAndOn = !m_pluginHost || m_pluginHost->catalog().enabled(u"winshun.cloudbackup");
        const bool throughCloud = installedAndOn && cloud && cloud->enabled && std::ranges::any_of(cloud->settings, [](const auto& setting) {
            return (setting.first == u"webdavUrl" || setting.first == u"githubRepo") && !setting.second.trimmed().isEmpty();
        });
        m_sync->configure(m_settings.settingsSync, m_settings.backupFolder, throughCloud, m_settings.settingsSyncFavorites);
    }
    m_launcher->setRecordHistory(m_settings.recordHistory);
    m_launcher->setRememberAdmin(m_settings.rememberAdmin);
    m_launcher->setLiveRefresh(m_settings.liveRefresh);
    m_launcher->setMergeFileScope(m_settings.mergeFileScope);
    m_launcher->setAppsTab(m_settings.appsTab);
    m_launcher->setHistoryKeys(m_settings.queryHistoryKeys);
    m_launcher->setHistoryHover(m_settings.queryHistoryHover);
    m_launcher->setLogoRightClick(m_settings.logoRightClick);
    m_launcher->setSearchLogo(m_settings.searchLogo);
    m_launcher->setResultOptions(m_settings.resultKindOrder(), m_settings.showModified, m_settings.showFileSize, m_settings.thumbnails, m_settings.numberKeys);
    m_launcher->setTypeCounts(m_settings.typeCounts);
    m_launcher->setTypeKeywordSpace(m_settings.typeKeywordSpace);
    m_launcher->setDoubleClickToOpen(m_settings.doubleClickToOpen);
    m_launcher->setClickPreviews(m_settings.clickPreviews);
    m_launcher->setDefaultSystemMenu(m_settings.defaultSystemMenu);
    m_launcher->setTabEntersFavoriteFolder(m_settings.tabEntersFavoriteFolder);
    m_launcher->setSearchKinds(m_settings.searchApps, m_settings.searchSystem);
    m_launcher->setSearchWindows(m_settings.searchWindows);
    m_launcher->setMatchChineseVariants(m_settings.matchChineseVariants);
    m_launcher->setRegexMode(m_settings.regexMode);
    m_launcher->setFuzzyMode(m_settings.fuzzyMode);
    m_launcher->setFolderTyping(m_settings.folderTyping);
    m_launcher->results()->setShowModifiedTime(m_settings.showModifiedTime);
    if (changed([](const Settings& s) { return s.preferredTypes; }))
        m_launcher->setPreferredTypes(m_settings.preferredTypes);
    if (changed([](const Settings& s) { return s.preferredFolders; })) {
        m_launcher->setPreferredFolders(m_settings.preferredFolders);
        refreshIdleFolders();
    }
    if (changed([](const Settings& s) { return s.newestFolders; })) {
        m_launcher->setNewestFolders(m_settings.newestFolders);
        refreshIdleFolders();
    }
    m_launcher->setFolderKeyword(m_settings.folderKeyword);
    if (changed([](const Settings& s) { return std::tie(s.excludedTypes, s.excludedFileNames); }))
        m_launcher->setExcludedFiles(m_settings.excludedTypes, m_settings.excludedFileNames);
    // Changed in the settings only: a quick filter's own order in force is not set aside by any other change.
    if (const auto sort = static_cast<Launcher::Sort>(sortIndex(m_settings.sort)); sort != m_launcher->chosenSort())
        m_launcher->setSort(sort);
    m_launcher->setStartList(m_settings.startList == u"modified" ? Launcher::RecentlyModified
            : m_settings.startList == u"none"                     ? Launcher::NoStartList
                                                                 : Launcher::RecentlyOpened);
    m_launcher->setStartOptions(m_settings.recentItems, m_settings.favoritesOnStart);
    m_launcher->setHomeApps(m_settings.homeApps == u"favorites" ? Launcher::FavoriteHome
            : m_settings.homeApps == u"none"                    ? Launcher::NoHome
                                                                : Launcher::FrequentHome);
    m_launcher->setHomeAppsHidden(m_settings.homeAppsHidden);
    m_launcher->setFavoriteTiles(m_settings.favoriteTiles(), m_settings.favoriteIconsOnly());
    m_launcher->setFavoriteTileLines(m_settings.favoriteTileLines);
    m_preview->setBuiltInOnly(m_settings.previewWith == u"builtin");
    if (m_dialogPreview)
        m_dialogPreview->setBuiltInOnly(m_settings.previewWith == u"builtin");
    m_launcher->setPreviewHotkey(m_settings.previewHotkey);
    m_launcher->setOpenHotkey(m_settings.openHotkey);
    m_launcher->setFileActions(m_settings.terminalHotkey, m_settings.resultPrograms, m_settings.revealHotkey);
    m_launcher->setTerminal(m_settings.terminal, m_settings.terminalCommand);
    m_launcher->setPreviewFollowsPointer(m_settings.previewFollowsPointer);
    m_launcher->setPreviewRestore(m_settings.previewRestore);
    m_launcher->setReopenWhereLeft(m_settings.reopenWhereLeft);
    // Pinned from the start, if set so; and as the setting is turned on or
    // off. No other change of the settings: Ctrl+T unpins it for this run.
    if (std::exchange(m_keptPinned, m_settings.keepPinned) != m_settings.keepPinned)
        m_launcher->setPinned(m_settings.keepPinned);
    applyLauncherPin();
    if (changed([](const Settings& s) { return s.contentExtensions; })) {
        m_preview->setTextExtensions(m_settings.contentExtensions);
        if (m_quickLook)
            m_quickLook->preview()->setTextExtensions(m_settings.contentExtensions);
        if (m_dialogPreview)
            m_dialogPreview->setTextExtensions(m_settings.contentExtensions);
        m_clipboard->filePreview()->setTextExtensions(m_settings.contentExtensions);
    }
    m_clipboard->setNumberKeys(m_settings.clipboardNumberKeys);
    const bool clipKeysChanged = m_clipboard->keys() != m_settings.clipboardKeys;
    m_clipboard->setActionKeys(m_settings.clipboardKeys);
    if (clipKeysChanged && m_keyRouter && m_keyRouterTarget)
        startKeyRouting(m_keyRouterTarget);
    m_launcher->setNumberHints(m_settings.numberHints);
    m_launcher->setLetterJump(m_settings.letterJump, m_settings.letterJumpKey, m_settings.letterJumpKeys);
    m_launcher->setLetterJumpOnOpen(m_settings.letterJumpLauncherOnOpen);
    m_launcher->setLetterJumpOnOpenDelayMs(m_settings.letterJumpOnOpenDelayMs);
    if (changed([](const Settings& s) { return s.clipboardFillSeconds; }))
        watchCopies();
    m_launcher->setRowActions(m_settings.rowActions);
    m_launcher->setScopeButton(m_settings.scopeButton);
    if (m_placement) {
        m_placement->setAnimated(m_settings.openAnimation);
        m_placement->setDefaultPanelFilled(m_settings.openMode == u"fullscreen");
    }
    if (m_clipPlacement)
        m_clipPlacement->setAnimated(m_settings.openAnimation); // the clipboard as the launcher (GitHub #377)
    m_launcher->setKeyboardHints(m_settings.shortcutHelp, m_settings.footerHints);
    m_launcher->setMaxRows(m_settings.maxRows);
    m_launcher->setPureSearch(m_settings.pureSearch && !m_launcherOverBox);
    m_launcher->setPanelListsAll(m_settings.panelListsAll);
    m_launcher->setAutoPanelForContent(m_settings.autoPanelForContent);
    if (changed([](const Settings& s) { return std::tie(s.indexScope, s.indexFolders); }))
        tellLauncherFolders();
    m_clipboard->setNumberHints(m_settings.numberHints);
    m_clipboard->setLetterJump(m_settings.letterJump, m_settings.letterJumpKey, m_settings.letterJumpKeys);
    m_clipboard->setLetterJumpOnOpen(m_settings.letterJumpClipboardOnOpen);
    m_clipboard->setLetterJumpOnOpenDelayMs(m_settings.letterJumpOnOpenDelayMs);
    const QString clipboardSize = m_settings.clipboardUiSize == u"follow" ? m_settings.uiSize : m_settings.clipboardUiSize;
    const bool clipboardResized = clipboardSize != m_clipboard->uiSize();
    m_clipboard->setRowOptions(m_settings.clipboardClickAction, m_settings.clipboardPictureSize, clipboardSize);
    m_clipboard->setListOptions(m_settings.clipboardHoverPreview, m_settings.clipboardRowButtons);
    m_clipboard->setPastePlain(m_settings.clipboardPlainByDefault);
    m_clipboard->setTypeTextPaste(m_settings.clipboardTypeTextPaste);
    if (clipboardResized && m_clipPlacement)
        m_clipPlacement->resized(); // the rows have another height
    m_clipboard->setLayoutOptions(m_settings.clipboardFlipAbove, m_settings.clipboardSearchBoxSide == u"far", m_settings.clipboardSearchBox);
    if (m_settings.clipboardSimple != m_clipboard->simple()) {
        m_clipboard->setSimple(m_settings.clipboardSimple);
        if (m_clipPlacement)
            m_clipPlacement->resized(); // no footer, or one again: another height
    }
    m_clipboard->setSearchLogo(m_settings.searchLogo); // one switch for every search box of ours (GitHub #547)
    m_clipboard->setHoldToStep(m_settings.clipboardHoldToStep);
    m_clipboard->setPasteElevated(m_settings.clipboardPasteElevated);
    m_clipboard->setShiftInsertApps(m_settings.clipboardShiftInsertApps);
    m_clipboard->setPreviewRestore(m_settings.clipboardPreviewRestore);
    m_clipboard->setLinkTitles(m_settings.clipboardLinkTitles);
    m_clipboard->setMaskSecrets(m_settings.clipboardMaskSecrets);
    m_clipboard->setOpenTab(m_settings.clipboardOpenTab);
    if (!m_settings.clipboardHoldToStep && (m_hold || m_browseHotkey))
        endClipboardHold("setting-off");
    if (globalHotkeysChanged) {
        updateNumberKeys();
        applyHotkey();
        applyFolderMenuHotkey(); // after applyFolderMenu: the menu it brings up
        applyPastePlainHotkey();
    }
    const bool pluginsChanged = hostChanged || mcpChanged || globalHotkeysChanged
        || changed([](const Settings& s) {
            return std::tie(s.pluginDeveloperMode, s.pluginMaxResident, s.webShortcuts, s.webBrowser,
                s.webFallback, s.webSuggestions, s.captureKeyword, s.capturePrintScreenBefore,
                s.explorerPinPicture, s.explorerHangPicture);
        });
    if (pluginsChanged) {
        applyScreenshots();
        restorePrintScreen();
    }
    if (changed([](const Settings& s) {
            return std::tie(s.contentSearch, s.contentExtensions, s.contentMaxSizeMB, s.contentInLowPriority,
                s.contentDocuments, s.contentIndex);
        })) {
        m_launcher->setContentOptions(m_settings.contentSearch, m_settings.contentExtensions,
            m_settings.contentSizeLimits(), m_settings.contentInLowPriority, m_settings.contentDocuments);
        m_launcher->setContentIndex(m_settings.contentIndex);
    }
    if (languageChanged || changed([](const Settings& s) { return std::tie(s.fileTypes, s.folderChipAt); }))
        m_launcher->setFileTypes(m_settings.namedFileTypes(), m_settings.folderChipAt); // after applyAppearance: the built-in ones' names
    if (changed([](const Settings& s) { return s.quickFilters; }))
        m_launcher->setQuickFilters(m_settings.quickFilters);
    if (pluginsChanged)
        applyPlugins();
    if (!initial) {
        const bool indexChanged = changed([](const Settings& s) {
            return std::tie(s.indexScope, s.indexAccess, s.indexFolder, s.indexFolders, s.includeRemovableDrives,
                s.selectedDrives, s.rescanOnStartup, s.searchOwnData, s.excludedPaths, s.excludedNames, s.shares,
                s.networkScanScheduled, s.networkScanFrom, s.networkScanUntil, s.contentSearch, s.contentIndex,
                s.contentIndexPaused, s.contentIndexWhenIdle, s.contentExtensions, s.contentMaxSizeMB,
                s.contentInLowPriority, s.contentDocuments, s.contentFolders, s.followIndexedLinks,
                s.folderVerifyHours);
        });
        if (indexChanged) {
            m_indexOptionsApply.start();
            applyIndexFolder();
        }
    }
    m_appliedSettings = m_settings;
    m_appliedPluginHost = static_cast<bool>(m_pluginHost);
}

// 〔现在就归还〕: this process and Win顺's own under it, busy or not (what the
// background reads next comes back by itself). Off the GUI thread: ~10 ms per
// 100 MB, a little more with several processes.
void App::giveMemoryBack()
{
    if (m_settingsWindow && m_settingsWindow->isVisible())
        QMetaObject::invokeMethod(m_settingsWindow, "trimUnusedPagesNow");
    // Ask the screenshot plugin to unlock any VirtualLock'd pages of its own
    // before trimAll() runs SetProcessWorkingSetSizeEx on child processes.
    if (m_pluginHost)
        m_pluginHost->notify(u"winshun.capture"_s, u"trimMemory"_s, {});
    ThumbnailProvider::trimCache(2LL * 1024 * 1024);
    ClipThumbnailProvider::trimCache(2LL * 1024 * 1024);
    FileIconProvider::trimCache(2LL * 1024 * 1024);
    PhosphorGlyph::clearMaskCache();
    QPixmapCache::clear();
    win::trimD3d11Device(m_window);
    win::trimD3d11Device(m_clipWindow);
    win::trimD3d11Device(m_settingsWindow);
    for (QQuickWindow* secondary : {m_barWindow.data(), m_folderMenuWindow.data(), m_dropPieWindow.data(), m_noticeWindow.data(), m_pointerNote.data()})
        win::releaseWindowGraphics(secondary);
    if (m_qml) {
        m_qml->collectGarbage();
        m_qml->trimComponentCache();
    }
    if (m_settingsQml) {
        m_settingsQml->collectGarbage();
        m_settingsQml->trimComponentCache();
    }
    // Give deleteLater() from unloaded settings pages a turn before unlocking
    // pinned pages and trimming working sets.
    QTimer::singleShot(200ms, this, [this] {
        if (m_settingsQml)
            m_settingsQml->collectGarbage();
        if (m_idleTrim) {
            m_idleTrim->giveBackNow(&memory::trimAll, [self = QPointer<App>(this)] {
                if (self && self->m_health)
                    self->m_health->refreshMemory();
            });
        }
    });
}

} // namespace ws

#include "moc_App.cpp"
