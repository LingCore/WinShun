#include "UiLanguage.h"
#include "App.h"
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
#include "UserAppsSettings.h"
#include "Backup.h"
#include "BackupFiles.h"
#include "SettingsSync.h"
#include "Grabber.h" // take_screenshot (MCP)
#include "CliSetup.h"
#include "ClipBackupFiles.h"
#include "ScoopInstall.h"
#include "ServiceUpdate.h"
#include "ClipImportJob.h"
#include "ClipStore.h"
#include "Clipboard.h"
#include "ClipboardDisplay.h"
#include "DialogBar.h"
#include "Diagnostics.h"
#include "DisplayDiagnostics.h"
#include "Favorites.h"
#include "FavoritesSettings.h"
#include "FileIconProvider.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "ThumbnailProvider.h"
#include "ClipThumbnailProvider.h"
#include "DropPie.h"
#include "platform/ExplorerSelection.h"
#include "DropPieHelper.h"
#include "FolderMenu.h"
#include "HostedExplorer.h"
#include "History.h"
#include "Host.h"
#include "TranslateText.h"
#include "IndexFolder.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "KeyPresser.h"
#include "Launcher.h"
#include "LauncherNavigation.h"
#include "LoneAlt.h"
#include "McpServer.h"
#include "McpTools.h"
#include "MissingFiles.h"
#include "Onboarding.h"
#include "Mojibake.h"
#include "MovedPlugins.h"
#include "PhosphorGlyph.h"
#include "Pipe.h"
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
#include "Switches.h"
#include "SystemCatalog.h"
#include "SystemTheme.h"
#include "TextField.h"
#include "Tools.h"
#include "TrayMenu.h"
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
#include "DialogRuleStore.h"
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
#include "ActivityText.h"
#include "platform/Integrity.h"
#include "platform/KeyListener.h"
#include "platform/MessageWindow.h"
#include "platform/PlainHotkeys.h"
#include "platform/PluginHotkeys.h"
#include "platform/NetworkNotifier.h"
#include "platform/Paster.h"
#include "platform/PointerWatch.h"
#include "platform/Power.h"
#include "platform/ScreenScale.h"
#include "platform/SelectedText.h"
#include "CaptureSurfaceProtocol.h"
#include "platform/ServiceCaptureSurface.h"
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
#include "PrintScreen.h" // restorePrintScreen
#include "platform/HotkeyText.h"

#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonObject>
#include <QOperatingSystemVersion>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QVersionNumber>
#include <QGuiApplication>
#include <QPixmapCache>
#include <QInputMethod>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QStyleHints>
#include <QSurfaceFormat>
#include <QUrl>
#include <QWinEventNotifier>

#include <windows.h>
#include <dwmapi.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <cmath>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

bool localSendNeedsUpdate(const plugin::Catalog& catalog)
{
    const auto* entry = catalog.find(u"winshun.localsend"_s);
    return entry && entry->manifest && QVersionNumber::fromString(entry->manifest->version) < QVersionNumber(1, 0, 1);
}

constexpr int kHotkeyId = 1;
constexpr int kDialogJumpHotkeyId = 2; // Ctrl+G, while a file dialog is in front
constexpr int kWinVHotkeyId = 3; // Win+V: the clipboard history, once Explorer gave it up (winv::)
constexpr int kClipboardHotkeyId = 4; // another shortcut for the clipboard history
constexpr int kWinSHotkeyId = 5; // Win+S: the launcher over the taskbar, once Explorer gave it up (winv::)
constexpr int kScreenClipHotkeyId = 6; // Win+Shift+S, which Explorer gives up with Win+S: the screen capture
constexpr int kFolderMenuHotkeyId = 7; // the folder menu in the window in front (GitHub #25)
constexpr int kPanelHotkeyId = 8; // directly open the full search panel (#206)
constexpr int kPastePlainHotkeyId = 9; // the clipboard pasted as plain text into the window in front (#408)
constexpr int kSettingsHotkeyId = 10; // directly open or toggle the settings window
constexpr int kPreviewHotkeyId = 11; // + 0…3: Esc, Delete, F2, Ctrl+C while another program's preview is up
constexpr int kDropPieHotkeyId = 15; // the drop pie for the files selected (GitHub #687)
constexpr int kQuickPasteHotkeyId = 20; // + 1…9: paste without opening the clipboard
// + 0…kEntryHotkeys - 1: entries' own shortcuts (Clip::hotkey), pasting each anywhere.
constexpr int kEntryHotkeyId = 100;
constexpr int kEntryHotkeys = 200;
// PluginHotkeys' owner of the commands' shortcuts (applyCommandHotkeys): no
// plugin's id, which has no colon. As many as one owner may register.
constexpr QLatin1StringView kCommandKeysOwner(":commands");
constexpr int kCommandHotkeys = 32;
// And of the favorites' own shortcuts (applyFavoriteHotkeys).
constexpr QLatin1StringView kFavoriteKeysOwner(":favorites");
constexpr int kFavoriteHotkeys = 32;
// For another program to tell where its text caret is: longer, and the
// clipboard would open late; it opens by the mouse pointer then.
constexpr auto kCaretWait = 100ms;
constexpr DWORD kSlowMenuMs = 100; // a tray menu slower than this to appear is logged

// The screen a monitor is, as Qt knows it; the primary when none is.
QScreen* screenOf(HMONITOR monitor)
{
    for (QScreen* screen : QGuiApplication::screens()) {
        const auto* native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
        if (native && native->handle() == monitor)
            return screen;
    }
    return QGuiApplication::primaryScreen();
}

// Qt's screens at the scale Windows has for them (platform/ScreenScale.h:
// after a sleep or hibernation Qt may have every monitor at 100%, and the
// windows a size too small). Before a window is shown and a while after
// waking; said in the log when it had to be put right, with `when`. Not
// asked again within ten seconds: a monitor still dark stays unread.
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

// The favorites' keywords (keyword, name), which the plugins' give way to.
QList<std::pair<QString, QString>> favoriteKeywords(const Favorites& favorites)
{
    QList<std::pair<QString, QString>> keywords;
    for (const Favorite& f : favorites.items()) {
        if (!f.keyword.isEmpty())
            keywords.append({f.keyword, f.name});
    }
    return keywords;
}

enum TrayCommand {
    ShowCommand = 1,
    IndexInfo,
    AccessInfo, // the index service wanted and not reached: walking meanwhile
    ContentInfo,
    RebuildCommand,
    AutostartCommand,
    SettingsCommand,
    UpdateCommand,
    CheckUpdateCommand,
    RestartCommand,
    QuitCommand,
    ClipboardCommand,
    PauseClipboardCommand,
    KeepAwakeCommand, // 保持唤醒（到 16:42）: only while it is on; ends it
    PluginUpdatesCommand, // N plugins have a newer version
    PauseContentIndexCommand, // 暂停建立内容索引: while it is built, or paused
    GuideCommand, // 功能一览…
    PluginMenuCommand = 1000 // and up: the entries of the plugins' submenus (trayMenu)
};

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
constexpr auto kServiceRecheck = 5min;
// A program run as administrator stays in front this long before it is told
// of (AdminTapHint): Alt+Tab past Task Manager says nothing.
constexpr auto kAdminTapDwell = 1500ms;
// The service's UIAccess listener answers within this of the key listener's
// start; until then a service that runs is waited for, not told of as missing.
constexpr qint64 kAdminTapSettleMs = 30000;

// Where the index reads NTFS volumes from (Settings::indexAccess, GitHub
// #21): the volumes themselves when running as administrator (unless told
// service or walk), else the index service (WinShunService.exe) when it
// answers, else nowhere: the volumes are walked and watched. `wantsService`:
// the service would be used, so it is looked for again while it is not
// (App::startServiceRetry); a portable copy too, for one installed from its
// settings. WINSHUN_PIPE names another pipe, for tests with
// `WinShunService.exe --console --pipe NAME`.
struct AccessChoice {
    std::shared_ptr<ntfs::VolumeAccess> access;
    bool wantsService = false;
    QString why; // the service wanted and not used: why (English, from the pipe client)
    ntfs::ServiceState state = ntfs::ServiceState::Unknown; // the SCM's word, when the service is wanted
};

// Not installed, disabled or stopped: nothing listens on the pipe, so it is
// not asked (WINSHUN_SERVICE pretends one of these on a computer that has it).
bool serviceAbsent(ntfs::ServiceState state)
{
    return state == ntfs::ServiceState::NotInstalled || state == ntfs::ServiceState::Disabled
        || state == ntfs::ServiceState::Stopped;
}

// Never there (or switched off by someone): no waiting for it at start, and
// looked for again only now and then.
bool serviceLongAbsent(ntfs::ServiceState state)
{
    return state == ntfs::ServiceState::NotInstalled || state == ntfs::ServiceState::Disabled;
}

const QString kServiceNotRunning = QStringLiteral("the index service is not running");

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

bool isDarkMode()
{
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

// Before create(): see-through where the window's background is (Theme.qml),
// for the Mica behind it. And it stays so: the window's color turns opaque
// while it is inactive, QQuickWindow::setColor() then takes the alpha out of
// the format, though the swap chain made with it keeps its alpha, and Qt's
// D3D11 backend logged a warning about that on every resize after.
void prepareBackdrop(QQuickWindow* window)
{
    // Without Mica too (Windows 10) wherever Direct3D draws: a swap chain
    // without alpha is not scaled, and the frame in which its size and the
    // window's differ (every time the window grows or shrinks) had the
    // difference filled black: the box typed open in a folder flashed black
    // under its rows (GitHub #234). With alpha it is a composition swap
    // chain, stretched for that frame. The software renderer has none.
    if (!SystemTheme::backdropAvailable() && QQuickWindow::graphicsApi() != QSGRendererInterface::Direct3D11)
        return;
    const auto keepAlpha = [window] {
        QSurfaceFormat format = window->requestedFormat();
        if (format.alphaBufferSize() < 8) {
            format.setAlphaBufferSize(8);
            window->setFormat(format);
        }
    };
    keepAlpha();
    QObject::connect(window, &QQuickWindow::colorChanged, window, keepAlpha);
}

// What is remembered between runs that is not a setting: the windows'
// spots and sizes, the launcher's last choices.
QString statePath()
{
    return Settings::dataDir() + u"\\state.ini"_s;
}

// Rounded corners and the shadow, for our windows without a system title bar
// (the launcher, the clipboard, the bar by file dialogs, the settings
// window). Windows 11 draws their borders; WindowEdge.qml is the Windows 10 fallback.
void styleWindow(QWindow* window, bool backdrop = false)
{
    win::styleFramelessWindow(window, backdrop);
}

App* g_launcherApp = nullptr; // for foregroundChanged, a hook's callback

// Of the pages in memory now, those no window has among its own yet
// (HotPages::learn takes them as what an opening or a use brought back),
// less the file index: that is most of the memory, a search reads it on its
// own threads, and it stays by its blocks. Any thread.
PageSet notKeptYet(PageSet resident, std::initializer_list<const HotPages*> known, const std::shared_ptr<FileIndex>& index)
{
    for (const HotPages* pages : known) {
        if (pages)
            resident = resident.without(pages->pages());
    }
    if (index) {
        const auto lock = index->longReadLock();
        resident = resident.without(PageSet::within(index->memoryBlocks()));
    }
    return resident;
}

// The pages that stay when the memory is given back (IdleTrim's `keep`), as
// blocks for the 运行状况 page and the diagnostics package: addresses to ask
// Windows about, never read. Any thread.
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
    connect(&m_contentStatusTimer, &QTimer::timeout, this, &App::refreshContentIndexStatus);
    connect(&m_contentStatusTimer, &QTimer::timeout, this, &App::refreshShareStatuses); // counts while reading
    connect(&m_contentStatusTimer, &QTimer::timeout, this, &App::refreshFolderStatuses); // "10 分钟前" moves on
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
        });
    }
}

App::~App()
{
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
    delete m_barWindow;
    delete m_clipWindow;
    m_dialogBar.reset(); // after its window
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
    const bool firstRun = !Settings::exists();
    // Updated from a version without the clipboard history: tell about it once.
    const bool clipboardIsNew = !firstRun && !Settings::hasClipboardSettings();
    m_settings.load();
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
        if (!m_settings.onboardingCapturePending) {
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
        // And what keeps the processor busy while nothing is asked of Win顺:
        // the busiest threads' calls, and which window kept drawing.
        diagnostics::countFrames();
        m_cpuBusy = std::make_unique<CpuBusyWatch>(
            [](const QString& event, QJsonObject details) { diagnostics::record(event, std::move(details)); },
            CpuBusyWatch::Options {.context = &diagnostics::framesDrawn});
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
    m_launcher
        = std::make_unique<Launcher>(m_index.get(), m_apps.get(), m_places.get(), m_engine.get(), m_history.get());
    m_launcher->setFavorites(m_favorites.get());
    m_launcher->setSwitches(nullptr, statePath());
    // Markdown laid out or as source, as last chosen in any preview (GitHub #691).
    FilePreview::setMarkdownSource(ini::Store::of(statePath()).value(u"Preview/MarkdownSource"_s).toBool(),
        [](bool source) { ini::Store::of(statePath()).setValue(u"Preview/MarkdownSource"_s, source); });
    m_preview = std::make_unique<FilePreview>();
    m_preview->setWindowFactory([this] { return createPreviewWindow(); });
    m_launcher->setPreview(m_preview.get());
    // Done with it (a result opened, a command run): hidden, unless pinned.
    connect(m_launcher.get(), &Launcher::dismissRequested, this, [this] {
        if (!m_launcher->pinned())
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
        if (!row || row->isApp() || row->elsewhere || !m_typingOrigin.tab || m_typingOrigin.in != TypingIn::Explorer
            || !launcherShown()) {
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
    connect(m_launcher.get(), &Launcher::shortcutSettingsRequested, this, &App::showShortcutSettings);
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
    connect(m_clipboard.get(), &Clipboard::editRequested, this,
        [this](qint64 id, const QString& file) { pictureAction(u"edit"_s, id, file, false); });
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
    m_updater->setChinese(m_language == u"zh");
    connect(m_updater.get(), &Updater::changed, this, [this] {
        // Where the tray's badge is, the footer's word is too: the one place
        // seen with the icon off or folded away, or the notice missed.
        m_launcher->setUpdateVersion(m_updater->badge() ? m_updater->availableVersion() : QString());
        if (!m_messages)
            return;
        m_messages->setTrayIconBadge(m_updater->badge());
        m_messages->setTrayTooltip(trayTooltip());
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
        connect(m_updater.get(), &Updater::installStarted, m_pluginUpdates.get(), &PluginUpdates::follow);
        connect(m_pluginUpdates.get(), &PluginUpdates::followed, m_updater.get(), &Updater::pluginsReady);
        connect(m_updater.get(), &Updater::installChanged, m_pluginUpdates.get(), [this] {
            if (m_updater->installStage().isEmpty())
                m_pluginUpdates->unfollow(); // cancelled or failed: this version stays
        });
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
            toggleAtTaskbar(false);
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
        else if (id >= kPreviewHotkeyId && id < kPreviewHotkeyId + 4) {
            constexpr UINT kKeys[] {VK_ESCAPE, VK_DELETE, VK_F2, 'C'};
            if (m_quickLook)
                m_quickLook->heldKey(kKeys[id - kPreviewHotkeyId]);
        } else if (id != kDialogJumpHotkeyId) {
            beginTrigger(TriggerSource::Hotkey, pressedAt);
            toggleLauncher(true, pressedAt);
        } else if (clipboardInCharge())
            emit m_clipboard->groupSearchRequested(); // Ctrl+G belongs to the visible clipboard, even above a file dialog
        else if (m_dialogJump && m_settings.dialogJump)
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
        showLauncher(folder.endsWith(u'\\') ? folder + u' ' : folder + u"\\ "_s);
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
    // over in 全部 (clearOnOpen): there is nothing to come back to.
    if (!m_settings.clearOnOpen)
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
    return true;
}

bool App::createWindow()
{
    m_qml = std::make_unique<QQmlApplicationEngine>();
    m_qml->addImageProvider(u"fileicon"_s, new FileIconProvider); // engine takes ownership
    m_qml->addImageProvider(u"thumbnail"_s, new ThumbnailProvider); // result rows' pictures, videos, PDFs
    m_qml->addImageProvider(u"clipthumb"_s, new ClipThumbnailProvider); // clipboard rows' pictures
    m_qml->addImageProvider(u"preview"_s, m_preview->imageProvider()); // the picture in the preview (Alt+P)
    m_qml->addImageProvider(u"panepreview"_s, m_launcher->contentPane()->filePreview()->imageProvider()); // the search panel's 预览 tab
    m_qml->addImageProvider(u"clippreview"_s, m_clipboard->filePreview()->imageProvider()); // a copied file, beside the clipboard's list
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
    prepareBackdrop(m_window);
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
    prepareBackdrop(window);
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
    m_qml->removeImageProvider(u"quicklook"_s);
    m_qml->addImageProvider(u"quicklook"_s, m_quickLook->preview()->imageProvider());
    return makePreviewWindow(*m_quickLook->preview(), m_quickLook.get(), m_quickLookFrame, u"QuickLook"_s);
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
    prepareBackdrop(window);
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

bool App::openWebSearch(const QString& query)
{
    if (activeWebShortcuts().isEmpty())
        return false;
    const QString url = defaultWebSearchUrl(activeWebShortcuts(), query);
    if (url.isEmpty())
        return false;
    static const bool dryRun = qEnvironmentVariableIsSet("WINSHUN_WEB_DRYRUN");
    qInfo().noquote() << (dryRun ? u"Web: would open %1 (the words read from a picture)"_s : u"Web: open %1 (the words read from a picture)"_s).arg(url);
    if (!dryRun && m_settings.webBrowser.isEmpty())
        shell::openUrl(url);
    else if (!dryRun)
        shell::openUrlWith(m_settings.webBrowser, url);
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
        m_updater->setChinese(language == u"zh");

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
    return tip;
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

void App::applyKeyListener(bool force)
{
    if (m_keyListenerMode < 0) return;
    // Double clicks: for File Explorer and the desktop; Directory Opus says
    // so itself. Not when the menu is there for its hotkey alone.
    const bool clickMenu = m_folderMenu && m_settings.folderMenu != u"off"
        && (m_settings.folderMenuExplorer || m_settings.folderMenuDesktop || m_settings.folderMenuArke);
    const bool doubleClicks = clickMenu && m_settings.folderMenuDouble;
    const bool middleClicks = clickMenu && m_settings.folderMenuMiddle;
    // Plain hotkeys (F1, PrintScreen alone) of Win顺's or a plugin's: the
    // service's UIAccess listener holds them back over administrators'
    // windows and tells this one (GitHub #243), double tap or not.
    const std::vector<std::uint32_t> plainKeys = plainkeys::relayed();
    const bool doubleTap = m_settings.anyDoubleTap();
    const int listenTo = (doubleTap ? 1 : 0) | (doubleClicks ? 2 : 0) | (m_dropPie ? 4 : 0) | (middleClicks ? 8 : 0)
        | (plainKeys.empty() ? 0 : 16);
    {
        const std::scoped_lock lock(m_tapExceptionsMutex);
        m_tapExceptions = m_settings.doubleCtrlExcludedApps;
    }
    if (force || listenTo != m_keyListenerMode) {
        m_serviceKeyListener.reset();
        m_keyListener.reset(); // the process's one mouse registration goes with it first
        m_keyListenerMode = listenTo;
        if (listenTo != 0) {
            // Called on the listener thread: hop to the GUI thread.
            KeyListener::Callbacks callbacks;
            if (doubleTap)
                callbacks.doubleCtrl = [this](const KeyListener::Tap& tap) {
                    // A program made the taps: which keys came, for "it opens by itself".
                    // A few times a run (a key remapped to Ctrl makes every one).
                    static std::atomic<int> logged {0};
                    if (!tap.sent.empty() && logged.fetch_add(1) < 10)
                        qWarning().noquote() << "Double tap partly sent by a program:" << QString::fromStdString(tap.sent);
                    // Counted only by a release and press no finger makes
                    // that quick: held up by a program's slow hook (GitHub #111).
                    static std::atomic<int> queued {0};
                    if (tap.queuedMs && queued.fetch_add(1) < 10)
                        qWarning() << "Double tap: its first press seemed" << tap.queuedMs
                                   << "ms long, let go as the second was pressed: both waited behind a program's slow "
                                      "keyboard hook";
                    // With the tap's own time: how long it waited for the
                    // GUI thread, and whether the launcher was there to be
                    // seen before it (GitHub #111).
                    QMetaObject::invokeMethod(this, [this, tap] { onDoubleCtrl(tap); }, Qt::QueuedConnection);
                };
            if (doubleTap) // an administrator's window keeps its keys from this listener (GitHub #606)
                callbacks.keysUnseenIn = &integrity::higherThanOurs;
            if (doubleTap) // a browser would take the keyboard to its menu on a double Alt's taps
                callbacks.keepLoneAltFrom = [this](HWND window) {
                    wchar_t name[64] {};
                    const int length = ::GetClassNameW(window, name, static_cast<int>(std::size(name)));
                    if (length <= 0 || !loneAltTakesKeyboard({name, static_cast<std::size_t>(length)}))
                        return false;
                    // Where the double tap does nothing, Alt stays the program's.
                    const QString program = foreground::programOf(window);
                    const std::scoped_lock lock(m_tapExceptionsMutex);
                    return !m_tapExceptions.contains(program, Qt::CaseInsensitive);
                };
            if (doubleTap) // a double tap that came to nothing, for the journal
                callbacks.note = [this](const KeyListener::Note& note) {
                    QMetaObject::invokeMethod(this, [this, note] { journalTapNote(note); }, Qt::QueuedConnection);
                };
            if (FolderMenu* menu = doubleClicks ? m_folderMenu.get() : nullptr)
                callbacks.doubleClick = [menu](HWND window, POINT pt) { menu->doubleClicked(window, pt); };
            if (FolderMenu* menu = middleClicks ? m_folderMenu.get() : nullptr)
                callbacks.middleClick = [menu](HWND window, POINT pt) { menu->doubleClicked(window, pt, true); };
            if (DropPie* pie = m_dropPie.get()) {
                callbacks.dragMenu = [pie](POINT pt, HWND capture, DWORD pid) { pie->summoned(pt, capture, pid); };
                callbacks.leftButtonUp = [pie] { pie->buttonReleased(); };
                callbacks.dragMenuPage = [pie](bool back) { pie->pageKey(back); };
                // Another program's hotkey has the key: the pie never comes (GitHub #150).
                callbacks.dragKeyRefused = [this](unsigned, unsigned long error) {
                    QMetaObject::invokeMethod(this, [this, error] {
                        m_dropPieKeyRefused = error;
                        if (error == ERROR_HOTKEY_ALREADY_REGISTERED && m_messages && keyTakenFirstTime())
                            m_messages->showNotification(DropPie::keyTakenTitle(), DropPie::keyTakenText());
                    }, Qt::QueuedConnection);
                };
            }
            callbacks.plainHotkey = [this](std::uint32_t vk, bool sent) {
                QMetaObject::invokeMethod(this, [this, vk, sent] { onPlainHotkey(vk, sent); }, Qt::QueuedConnection);
            };
            callbacks.log = [](const std::string& line) { qWarning().noquote() << QString::fromStdString(line); };
            m_keyListener = std::make_unique<KeyListener>(std::move(callbacks));
            m_keyListenerMade.start();
            if ((doubleTap || !plainKeys.empty()) && m_keyListener->isActive())
                m_serviceKeyListener = std::make_unique<ServiceKeyListener>(m_keyListener->window(),
                    [this, listener = m_keyListener.get()](DWORD pid) {
                        listener->setServiceProcess(pid);
                        // Its first heartbeat follows at once: the settings'
                        // line about it is right again after that.
                        QMetaObject::invokeMethod(
                            this, [this] { QTimer::singleShot(1500ms, this, &App::refreshDoubleTapNote); }, Qt::QueuedConnection);
                    },
                    plainKeys);
        }
    }
    if (m_keyListener) {
        using Keys = KeyListener::Keys;
        using Side = DoubleTapDetector::Side;
        const auto pairOf = [](QStringView key) {
            return key == u"ctrl" ? Keys::Ctrl : key == u"alt" ? Keys::Alt : key == u"shift" ? Keys::Shift : Keys::None;
        };
        // The search's key and the clipboard's own: a pair with its side, or
        // one without a pair.
        const QString clipboard = m_settings.clipboardTapKey();
        const Keys search = m_settings.doubleCtrl ? pairOf(m_settings.doubleTapKey) : Keys::None;
        const Keys own = pairOf(tapkey::family(clipboard));
        const std::uint32_t other = tapkey::virtualKey(clipboard);
        m_keyListener->setOtherKey(other);
        m_keyListener->setKeys(search | own | (other ? Keys::Other : Keys::None));
        m_keyListener->setSide(Side::Both);
        if (search != Keys::None)
            m_keyListener->setSide(m_settings.doubleCtrlKey == u"left" ? Side::Left
                    : m_settings.doubleCtrlKey == u"right"            ? Side::Right
                                                                      : Side::Both,
                search);
        // Both on one pair: each keeps to its own side (onDoubleCtrl tells them apart).
        if (own != Keys::None)
            m_keyListener->setSide(own == search                    ? Side::Both
                    : tapkey::side(clipboard) == u'l'             ? Side::Left
                    : tapkey::side(clipboard) == u'r'             ? Side::Right
                                                                  : Side::Both,
                own);
    }
    // With double tap paused in games: whether a hidden pointer was Windows'
    // doing for typing, by the keys the listener saw (GameGuard, GitHub #111).
    if (m_keyListener && doubleTap && m_settings.doubleCtrlPauseInGames) {
        if (!m_pointerWatch)
            m_pointerWatch = std::make_unique<PointerWatch>([this](std::uint32_t atOrBefore) {
                return m_keyListener ? m_keyListener->keyDownAtOrBefore(atOrBefore) : std::nullopt;
            });
    } else {
        m_pointerWatch.reset();
    }
}

void App::plainHotkeysChanged()
{
    m_plainHotkeysPending = false;
    if (m_keyListenerMode < 0)
        return;
    // Keys where there were none, or none left: the listener made, or let
    // go of, as applyKeyListener has it. Other keys: started anew with them.
    const std::vector<std::uint32_t> keys = plainkeys::relayed();
    if (keys.empty() == ((m_keyListenerMode & 16) == 0) && m_serviceKeyListener)
        m_serviceKeyListener->setKeys(keys);
    else
        applyKeyListener();
}

void App::onPlainHotkey(std::uint32_t vk, bool sent)
{
    const bool delivered = plainkeys::deliver(vk);
    // Which key, for "the screenshot key does nothing over that program"; a few times a run.
    static int logged = 0;
    if (logged < 10 || !delivered) {
        ++logged;
        qInfo().noquote() << u"Plain hotkey vk 0x%1 over an administrator's window, from the service's listener%2%3"_s
                                 .arg(vk, 2, 16, QChar(u'0'))
                                 .arg(sent ? u" (sent by a program)"_s : QString())
                                 .arg(delivered ? QString() : u": no longer registered here"_s);
    }
}

void App::applySettings(bool initial)
{
    // Answering for Everything (GitHub #40): its window only while the switch is on.
    if (m_settings.everythingCompat != static_cast<bool>(m_everything)) {
        if (m_settings.everythingCompat)
            m_everything = std::make_unique<EverythingServer>([service = m_index.get()] { return service->index(); });
        else
            m_everything.reset();
    }
    // 网络代理 (GitHub #84): for every request over WinHTTP, from the next on. A
    // manual address that is not a good one follows the system's, as the page says.
    if (const proxy::Address address = proxy::parse(m_settings.proxyAddress); m_settings.proxyMode == u"none")
        http::setProxy(http::Proxy::None);
    else if (m_settings.proxyMode == u"manual" && address.ok())
        http::setProxy(http::Proxy::Named, address.server);
    else
        http::setProxy(http::Proxy::System);
    applyFolderMenu(); // before the listener, which tells it double clicks
    applyDropPie(); // likewise its key
    applyKeyListener();
    refreshDoubleTapNote();
    applyDialogs();
    applyClipboard(initial);
    applyTaskbar(initial);
    // The tray's icon and the taskbar box's: Win顺's colours, or the taskbar's one.
    m_messages->setTrayIconMono(m_settings.taskbarIcon == u"mono");
    m_messages->setTrayTooltip(trayTooltip()); // which Ctrl
    updateSearchBoxLook();
    applyMcp();
    m_apps->setUserApps(m_settings.userApps()); // portable programs and the names given to apps (#505)
    filemanager::setCustomCommands(m_settings.fileManagerOpenCommand, m_settings.fileManagerRevealCommand);
    for (const auto& [kind, name] : filemanager::kSettingNames) {
        if (m_settings.fileManager == QLatin1StringView(name))
            shell::setFileManager(kind);
    }

    if (!initial)
        applyAppearance();
    shellmenu::apply(m_settings.explorerMenu); // in Windows' language, not Win顺's (GitHub #190)
    if (m_pluginHost || !m_settings.explorerPinPicture)
        shellmenu::applyPinPicture(m_settings.explorerPinPicture && !picturePlugin(u"pin"_s).isEmpty());
    if (m_pluginHost || !m_settings.explorerHangPicture)
        shellmenu::applyHangPicture(m_settings.explorerHangPicture && !picturePlugin(u"pin"_s).isEmpty());
    shellmenu::applyUriProtocol(m_settings.uriProtocol);
    shellmenu::applyPasteFile(m_settings.pasteFileEnabled && m_settings.pasteFileMenu);
    m_updater->setNotify(m_settings.updateNotify);
    m_updater->setAutomatic(m_settings.autoUpdate);
    m_updater->setReporting(m_settings.usageReport);
    if (m_pluginUpdates) {
        m_pluginUpdates->setAutomatic(m_settings.pluginAutoUpdate);
        m_pluginUpdates->setPolicy(m_settings.pluginDeveloperMode, m_settings.plugins);
    }
    m_backup->setKeep(m_settings.backupKeep);
    m_backup->setFolder(m_settings.backupFolder);
    if (m_sync) {
        // Besides the backup folder, settings sync can go through the cloud
        // backup plugin once it is on and has an address.
        const PluginConfig* cloud = m_settings.plugin(u"winshun.cloudbackup");
        const bool throughCloud = cloud && cloud->enabled && std::ranges::any_of(cloud->settings, [](const auto& setting) {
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
    m_launcher->setRegexMode(m_settings.regexMode);
    m_launcher->setFuzzyMode(m_settings.fuzzyMode);
    m_launcher->setFolderTyping(m_settings.folderTyping);
    m_launcher->results()->setShowModifiedTime(m_settings.showModifiedTime);
    m_launcher->setPreferredTypes(m_settings.preferredTypes);
    m_launcher->setFolderKeyword(m_settings.folderKeyword);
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
    m_launcher->setFavoriteTiles(m_settings.favoriteTiles);
    m_launcher->setFavoriteTileLines(m_settings.favoriteTileLines);
    m_preview->setBuiltInOnly(m_settings.previewWith == u"builtin");
    m_launcher->setPreviewHotkey(m_settings.previewHotkey);
    m_launcher->setOpenHotkey(m_settings.openHotkey);
    m_launcher->setFileActions(m_settings.terminalHotkey, m_settings.resultPrograms);
    m_launcher->setTerminal(m_settings.terminal, m_settings.terminalCommand);
    m_launcher->setPreviewFollowsPointer(m_settings.previewFollowsPointer);
    m_launcher->setPreviewRestore(m_settings.previewRestore);
    m_launcher->setReopenWhereLeft(m_settings.reopenWhereLeft);
    // Pinned from the start, if set so; and as the setting is turned on or
    // off. No other change of the settings: Ctrl+T unpins it for this run.
    if (std::exchange(m_keptPinned, m_settings.keepPinned) != m_settings.keepPinned)
        m_launcher->setPinned(m_settings.keepPinned);
    applyLauncherPin();
    m_preview->setTextExtensions(m_settings.contentExtensions);
    if (m_quickLook)
        m_quickLook->preview()->setTextExtensions(m_settings.contentExtensions);
    m_clipboard->filePreview()->setTextExtensions(m_settings.contentExtensions);
    m_clipboard->setNumberKeys(m_settings.clipboardNumberKeys);
    const bool clipKeysChanged = m_clipboard->keys() != m_settings.clipboardKeys;
    m_clipboard->setActionKeys(m_settings.clipboardKeys);
    if (clipKeysChanged && m_keyRouter && m_keyRouterTarget)
        startKeyRouting(m_keyRouterTarget);
    m_launcher->setNumberHints(m_settings.numberHints);
    m_launcher->setLetterJump(m_settings.letterJump, m_settings.letterJumpKey, m_settings.letterJumpKeys);
    m_launcher->setLetterJumpOnOpen(m_settings.letterJumpLauncherOnOpen);
    m_launcher->setLetterJumpOnOpenDelayMs(m_settings.letterJumpOnOpenDelayMs);
    watchCopies();
    m_launcher->setRowActions(m_settings.rowActions);
    m_launcher->setScopeButton(m_settings.scopeButton);
    if (m_placement)
        m_placement->setAnimated(m_settings.openAnimation);
    if (m_clipPlacement)
        m_clipPlacement->setAnimated(m_settings.openAnimation); // the clipboard as the launcher (GitHub #377)
    m_launcher->setKeyboardHints(m_settings.shortcutHelp, m_settings.footerHints);
    m_launcher->setMaxRows(m_settings.maxRows);
    m_launcher->setPureSearch(m_settings.pureSearch && !m_launcherOverBox);
    m_launcher->setPanelListsAll(m_settings.panelListsAll);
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
    m_clipboard->setPreviewRestore(m_settings.clipboardPreviewRestore);
    m_clipboard->setLinkTitles(m_settings.clipboardLinkTitles);
    m_clipboard->setMaskSecrets(m_settings.clipboardMaskSecrets);
    m_clipboard->setOpenTab(m_settings.clipboardOpenTab);
    if (!m_settings.clipboardHoldToStep && (m_hold || m_browseHotkey))
        endClipboardHold("setting-off");
    updateNumberKeys();
    applyHotkey();
    applyFolderMenuHotkey(); // after applyFolderMenu: the menu it brings up
    applyPastePlainHotkey();
    applyScreenshots();
    restorePrintScreen();
    m_launcher->setContentOptions(m_settings.contentSearch, m_settings.contentExtensions,
        m_settings.contentSizeLimits(), m_settings.contentInLowPriority, m_settings.contentDocuments);
    m_launcher->setContentIndex(m_settings.contentIndex);
    m_launcher->setFileTypes(m_settings.namedFileTypes(), m_settings.folderChipAt); // after applyAppearance: the built-in ones' names
    m_launcher->setQuickFilters(m_settings.quickFilters);
    applyPlugins();
    if (!initial) {
        m_indexOptionsApply.start();
        applyIndexFolder();
    }
}

void App::applyHotkey()
{
    m_messages->unregisterHotkey(kHotkeyId);
    m_messages->unregisterHotkey(kPanelHotkeyId);
    m_messages->unregisterHotkey(kSettingsHotkeyId);
    m_messages->unregisterHotkey(kDropPieHotkeyId);
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const auto registerChord = [this](int id, const QString& raw, const QString& settingKey) {
        const QString chord = raw.trimmed();
        QString error;
        if (!chord.isEmpty() && !m_messages->registerHotkey(id, chord)) {
            UINT modifiers = 0;
            UINT vk = 0;
            error = MessageWindow::parseHotkey(chord, &modifiers, &vk)
                ? hotkeyTakenMessage(chord)
                : tr("无法识别“%1”，请重新设置。").arg(chord);
        }
        noteApplyProblem(settingKey, error);
        if (!settingsShown() && !error.isEmpty() && !m_aiApplying)
            m_messages->showNotification(tr("快捷键不可用"), error);
        return error;
    };
    const QString hotkey = m_settings.hotkey.trimmed();
    const QString hotkeyError = registerChord(kHotkeyId, hotkey, u"Launcher/Hotkey"_s);
    // Over a program run as administrator only a hotkey with a modifier
    // comes (docs/pitfalls.md): the one AdminTapHint names.
    UINT hotkeyModifiers = 0;
    UINT hotkeyKey = 0;
    m_hotkeyOverAdmin = !hotkey.isEmpty() && hotkeyError.isEmpty()
        && MessageWindow::parseHotkey(hotkey, &hotkeyModifiers, &hotkeyKey)
        && (hotkeyModifiers & (MOD_ALT | MOD_CONTROL | MOD_SHIFT | MOD_WIN)) != 0;
    const QString panelError = registerChord(kPanelHotkeyId, m_settings.panelHotkey, u"Launcher/PanelHotkey"_s);
    const QString settingsError = registerChord(kSettingsHotkeyId, m_settings.settingsHotkey, u"Launcher/SettingsHotkey"_s);
    const QString pieError = registerChord(kDropPieHotkeyId, m_settings.dropPie ? m_settings.dropPieHotkey : QString(),
        u"Favorites/DropPieHotkey"_s);
    if (m_settingsEditor) {
        m_settingsEditor->setHotkeyError(hotkeyError); // shown next to the shortcut
        m_settingsEditor->setPanelHotkeyError(panelError);
        m_settingsEditor->setSettingsHotkeyError(settingsError);
        m_settingsEditor->setDropPieHotkeyError(pieError);
    }
}

// A registered hotkey is Windows' to keep, and a program only learns that one
// is gone when its keys stop coming: after a sleep Alt+Space did nothing while
// the tray icon went on working (GitHub #736). Each is registered again; the
// ones Windows had let go are told, in the log and the diagnostics (which of
// "all along", "the keys were free" and "another program holds them" it was
// is what the next report needs). One another program holds is given its
// error as at start: the key's row in the settings and a notification, which
// say why it does not work. Not while keys are recorded: they are let go then.
void App::recheckHotkeys(const QString& when, bool recordAlways)
{
    if (!m_messages || recordingHotkey())
        return;
    QStringList restored;
    QStringList taken;
    qsizetype held = 0;
    for (const MessageWindow::HotkeyCheck& check : m_messages->recheckHotkeys()) {
        switch (check.state) {
        case hotkeycheck::State::Held: ++held; break;
        case hotkeycheck::State::Restored: restored.append(check.shortcut); break;
        case hotkeycheck::State::Taken: taken.append(check.shortcut); break;
        }
    }
    if (!recordAlways && restored.isEmpty() && taken.isEmpty())
        return;
    diagnostics::record(u"hotkeys-recheck"_s,
        {{u"when"_s, when}, {u"held"_s, static_cast<int>(held)}, {u"restored"_s, restored.join(u' ')},
            {u"taken"_s, taken.join(u' ')}});
    if (!restored.isEmpty() || !taken.isEmpty()) {
        qWarning().noquote() << "Hotkeys at" << when << ": gone and registered again:" << restored
                             << "- gone, another program holds them:" << taken;
    }
    if (!taken.isEmpty())
        applyRecordingHotkey(); // every family again: the ones that fail say so
}

// The drop pie for the files selected in the window in front, by its
// shortcut, which a mouse gesture can send (GitHub #687: the gesture cannot
// hold a file with the left button and press the key).
void App::dropPieForSelection()
{
    // As administrator the pie is a helper's (the user's rights, to take
    // drops): what is selected is read here all the same, and handed to it.
    const bool helped = integrity::processElevated();
    if (helped ? !m_dropPieHelper : !m_dropPie)
        return;
    if (helped ? m_dropPieHelper->picking() : m_dropPie->picking()) { // its shortcut again: away
        if (helped)
            m_dropPieHelper->pick({}, {});
        else
            m_dropPie->cancel();
        return;
    }
    const HWND front = ::GetForegroundWindow();
    POINT at {};
    ::GetPhysicalCursorPos(&at);
    // Explorer is asked on a thread of its own: it may answer slowly.
    std::thread([self = QPointer(this), front, at] {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::optional<std::vector<std::wstring>> files = explorerselection::selectedFiles(front);
        if (SUCCEEDED(com))
            ::CoUninitialize();
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, files = std::move(files), at] {
            if (!self)
                return;
            if (files && !files->empty()) {
                if (self->m_dropPie)
                    self->m_dropPie->openFor(at, *files);
                else if (self->m_dropPieHelper && !self->m_dropPieHelper->pick(at, *files))
                    self->m_messages->showNotification(tr("收藏圆盘"), tr("收藏圆盘还没准备好，请稍后再按一次。"));
                return;
            }
            qInfo().noquote() << u"Drop pie: its shortcut with %1"_s.arg(files ? u"nothing selected"_s : u"no file window in front"_s);
            // Not a balloon: a gesture drawn without selecting left one up for long (GitHub #687).
            self->showPointerNote(tr("先在文件夹里选中文件，再按快捷键"));
        }, Qt::QueuedConnection);
    }).detach();
}

// The folder menu's hotkey (GitHub #25). Over the launcher itself, the
// launcher goes first (as on Esc) and the menu is for the window Windows
// brings to the front after it: a window of ours in front could not have
// the keys taken for the menu (keyboard Raw Input, see KeyListener), and
// the user pressed the menu's key, not the launcher's. The launcher slides
// out: the menu waits for it to be gone.
void App::folderMenuHotkey()
{
    if (!m_folderMenu)
        return;
    if (m_folderMenu->isOpen() || !launcherShown() || !m_window->isActive()) {
        m_folderMenu->hotkeyPressed();
        return;
    }
    hideLauncher();
    auto wait = std::make_shared<std::function<void(int)>>();
    *wait = [this, wait](int left) {
        if (!m_folderMenu)
            return;
        if (m_window && m_window->isVisible() && left > 0) {
            QTimer::singleShot(30ms, this, [wait, left] { (*wait)(left - 1); });
            return;
        }
        m_folderMenu->hotkeyPressed();
    };
    (*wait)(20);
}

void App::applyFolderMenuHotkey()
{
    m_messages->unregisterHotkey(kFolderMenuHotkeyId);
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const QString hotkey = m_settings.folderMenuHotkey.trimmed();
    QString hotkeyError;
    if (!hotkey.isEmpty() && !m_messages->registerHotkey(kFolderMenuHotkeyId, hotkey)) {
        UINT modifiers = 0;
        UINT vk = 0;
        hotkeyError = MessageWindow::parseHotkey(hotkey, &modifiers, &vk)
            ? hotkeyTakenMessage(hotkey)
            : tr("无法识别“%1”，请重新设置。").arg(hotkey);
    }
    noteApplyProblem(u"Launcher/FolderMenuHotkey"_s, hotkeyError);
    if (m_settingsEditor)
        m_settingsEditor->setFolderMenuHotkeyError(hotkeyError); // shown next to the shortcut
    if (!settingsShown() && !hotkeyError.isEmpty() && !m_aiApplying)
        m_messages->showNotification(tr("快捷键不可用"), hotkeyError);
}

// 粘贴为纯文本 anywhere (GitHub #408), with the history on or off.
void App::applyPastePlainHotkey()
{
    m_messages->unregisterHotkey(kPastePlainHotkeyId);
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const QString hotkey = m_settings.pastePlainHotkey.trimmed();
    QString hotkeyError;
    if (!hotkey.isEmpty() && !m_messages->registerHotkey(kPastePlainHotkeyId, hotkey)) {
        UINT modifiers = 0;
        UINT vk = 0;
        hotkeyError = MessageWindow::parseHotkey(hotkey, &modifiers, &vk)
            ? hotkeyTakenMessage(hotkey)
            : tr("无法识别“%1”，请重新设置。").arg(hotkey);
    }
    noteApplyProblem(u"Clipboard/PastePlainHotkey"_s, hotkeyError);
    if (m_settingsEditor)
        m_settingsEditor->setPastePlainHotkeyError(hotkeyError); // shown next to the shortcut
    if (!settingsShown() && !hotkeyError.isEmpty() && !m_aiApplying)
        m_messages->showNotification(tr("快捷键不可用"), hotkeyError);
}

// ---- 截图历史 (jt): screenshots in the clipboard history, while the screenshot plugin is on ----

QString App::screenshotKeyword() const
{
    const QString word = m_settings.captureKeyword.trimmed();
    if (!screenshotPluginOn() || word.isEmpty() || !isValidWebKeyword(word))
        return {};
    // They keep theirs (the settings refuse the word; WinShun.ini may be
    // edited by hand).
    for (const WebShortcut& w : activeWebShortcuts()) {
        if (w.keyword.compare(word, Qt::CaseInsensitive) == 0)
            return {};
    }
    if (m_favorites) {
        for (const Favorite& f : m_favorites->items()) {
            if (f.keyword.compare(word, Qt::CaseInsensitive) == 0)
                return {};
        }
    }
    return word;
}

// The screenshot history (jt) is the clipboard history's pictures the
// capture took (Clip::screenshot), listed by the launcher in a keyword mode
// of its own; a plugin's keyword alike gives way to it.
void App::applyScreenshots()
{
    const QString keyword = screenshotKeyword();
    if (m_pluginHost) {
        QList<std::pair<QString, QString>> builtin;
        if (!keyword.isEmpty())
            builtin.append({keyword, tr("截图历史")});
        m_pluginHost->setBuiltinKeywords(builtin);
    }
    if (!m_launcher)
        return;
    Launcher::ScreenshotHooks hooks;
    if (!keyword.isEmpty()) {
        hooks.list = [this](const QString& words) {
            std::vector<Launcher::Screenshot> shots;
            if (!m_clipStore || !m_clipStore->isOpen())
                return shots;
            ClipFilter filter;
            filter.screenshots = true;
            filter.query = words;
            const std::vector<Clip>& clips = m_clipStore->clips();
            for (const int i : m_clipStore->find(filter)) {
                const Clip& c = clips[static_cast<std::size_t>(i)];
                shots.push_back({c.id, m_clipStore->imagePath(c.id), c.ocr, c.width, c.height, c.created});
            }
            return shots;
        };
        // As 粘贴 in the clipboard window: into what was in front when the
        // launcher opened (on the clipboard only, if nothing can take it).
        hooks.paste = [this](qint64 id) {
            if (m_clipStore->imagePending(id)) { // taken a moment ago: said where the user looks
                m_launcher->flash(tr("图片还在保存，请稍后再试"));
                return;
            }
            const HWND target = m_launcherTarget;
            if (!m_launcher->pinned()) // pinned: it stays where it is, for the next one (nothing was opened)
                hideLauncher();
            m_clipboard->pasteEntry(id, target);
        };
        hooks.copy = [this](qint64 id) { m_clipboard->pasteEntry(id, nullptr); };
        hooks.edit = [this](qint64 id) { pictureAction(u"edit"_s, id, {}, true); };
        hooks.remove = [this](qint64 id) { m_clipboard->removeEntries({id}); };
        hooks.undo = [this] {
            if (!m_clipboard->canUndo())
                return false;
            m_clipboard->undo();
            return true;
        };
    }
    m_launcher->setScreenshots(keyword, std::move(hooks));
}

// ---- plugins with windows of their own: the screenshot (GitHub #138) ---------------

namespace {

constexpr QStringView kScreenshotPlugin = u"winshun.capture";

const plugin::Command* commandOf(const plugin::Catalog& catalog, const QString& pluginId, const QString& commandId)
{
    const plugin::Entry* entry = catalog.find(pluginId);
    if (!entry || !entry->manifest)
        return nullptr;
    const auto command = std::ranges::find(entry->manifest->commands, commandId, &plugin::Command::id);
    return command == entry->manifest->commands.end() ? nullptr : &*command;
}

// The item a plugin command's own shortcut runs (Command::shortcutRuns);
// empty: it opens the search box.
QString shortcutRuns(const plugin::Catalog& catalog, const QString& pluginId, const QString& commandId)
{
    const plugin::Command* command = commandOf(catalog, pluginId, commandId);
    return command ? command->shortcutRuns : QString();
}

// A picture the screenshot plugin hands over (clipboard_add_image): its
// pixels behind a small header (writeClipboardImageFile), so neither side
// encodes a PNG for the other. Null if it is not one.
QImage readHandedPicture(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    qint32 header[6] {};
    if (file.read(reinterpret_cast<char*>(header), sizeof header) != qint64(sizeof header))
        return {};
    const auto [magic, version, width, height, stride, format] = header;
    // At most 2 GB of pixels: a long screenshot is tall, not that tall.
    if (magic != 0x474D4957 || version != 1 || format != QImage::Format_ARGB32_Premultiplied || width <= 0 || height <= 0
        || width > 65535 || stride < width * 4 || qint64(stride) * height > (qint64(1) << 31)
        || file.size() != qint64(sizeof header) + qint64(stride) * height)
        return {};
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return {};
    const qint64 row = qint64(width) * 4;
    for (int y = 0; y < height; ++y) {
        if (file.read(reinterpret_cast<char*>(image.scanLine(y)), row) != row || (stride > row && !file.skip(stride - row)))
            return {};
    }
    return image;
}

// `path` is a file inside `folder` (a plugin's data folder).
bool insideFolder(const QString& path, const QString& folder)
{
    if (path.isEmpty() || !QFileInfo(path).isAbsolute())
        return false;
    const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
    const QString base = QDir::cleanPath(QDir::fromNativeSeparators(folder)) + u'/';
    return clean.startsWith(base, Qt::CaseInsensitive) && !clean.contains(u"/../"_s);
}

mcp::ToolResult toolError(const QString& text)
{
    return {{}, true, text};
}

} // namespace

bool App::screenshotPluginOn() const
{
    return m_pluginHost && m_pluginHost->catalog().enabled(kScreenshotPlugin);
}

constexpr QStringView kCommandPrefix = u"winshun-command:"; // a command favorite's path, then its id

// Explorer's Win顺 命令 ›: the commands that ask to be there, in the favorites' order.
void App::applyMenuCommands()
{
    QList<shellmenu::MenuCommand> commands;
    for (const Favorite& f : m_favorites->items()) {
        if (f.kind == Favorite::Kind::Command && f.fileMenu && f.path.startsWith(kCommandPrefix))
            commands.append({f.path.mid(kCommandPrefix.size()), f.name});
    }
    shellmenu::applyCommands(commands);
}

// One of them chosen on a file or a folder: run as its keyword would run it
// with that path typed, in that item's folder unless the command names its own.
void App::runMenuCommand(const QString& id, const QString& path)
{
    const auto& items = m_favorites->items();
    const auto found = std::ranges::find_if(items, [&](const Favorite& f) {
        return f.kind == Favorite::Kind::Command && f.fileMenu && f.path.startsWith(kCommandPrefix) && f.path.mid(kCommandPrefix.size()) == id;
    });
    if (found == items.end())
        return; // taken out of the menu since Explorer listed it
    const QString name = found->name;
    const QString directory = !found->workingDirectory.isEmpty() ? found->workingDirectory
        : QFileInfo(path).isDir()                                 ? path
                                                                  : QFileInfo(path).absolutePath();
    shell::runCustom(found->command, QDir::toNativeSeparators(directory), path,
        [guard = QPointer(this), name](bool ok) {
            if (ok)
                return;
            QMetaObject::invokeMethod(qApp, [guard, name] {
                if (guard && guard->m_messages)
                    guard->m_messages->showNotification(tr("没有打开“%1”").arg(name), tr("请检查命令和工作文件夹。"));
            }, Qt::QueuedConnection);
        },
        {found->silent, found->runAsAdmin});
}

void App::pressFavoriteKeys(const QString& command, const QString& name, HWND target)
{
    if (!m_keyPresser) {
        m_keyPresser = std::make_unique<KeyPresser>();
        connect(m_keyPresser.get(), &KeyPresser::failed, this, [this](const QString& title, const QString& why) {
            m_messages->showNotification(title, why);
        });
    }
    if (const std::optional<keychord::Chord> chord = keychord::ofCommand(command))
        m_keyPresser->press(*chord, target, name);
    else // written by a newer Win顺, or by hand
        m_messages->showNotification(tr("没有按下“%1”").arg(name), tr("这个快捷键读不了，请在“设置 › 收藏夹”里重新录制。"));
}

QString App::picturePlugin(const QString& verb) const
{
    if (!m_pluginHost)
        return {};
    for (const plugin::Entry& e : m_pluginHost->catalog().entries()) {
        if (e.manifest && e.manifest->pictures.contains(verb) && m_pluginHost->catalog().enabled(e.id))
            return e.id;
    }
    return {};
}

void App::pluginPicturesChanged()
{
    const bool pin = !picturePlugin(u"pin"_s).isEmpty();
    const bool edit = !picturePlugin(u"edit"_s).isEmpty();
    if (m_launcher)
        m_launcher->setPictureVerbs(pin, edit);
    if (m_clipboard)
        m_clipboard->setPictureVerbs(pin, edit);
    shellmenu::applyPinPicture(pin && m_settings.explorerPinPicture); // Explorer's 贴到屏幕 on a picture, while enabled and something pins
    shellmenu::applyHangPicture(pin && m_settings.explorerHangPicture); // 挂到晾衣绳 under it: the same plugin's
    updateScreenshotPlugin();
}

// What the settings say of the screenshot plugin: the history's keyword (剪贴板
// page) and the hotkey row (常规 page).
void App::updateScreenshotPlugin()
{
    if (!m_settingsEditor || !m_pluginHost)
        return;
    const auto keys = m_pluginHotkeys.find(kScreenshotPlugin.toString());
    QStringList shortcuts = keys == m_pluginHotkeys.end() ? QStringList() : keys->second;
    // And one recorded on its card beside a command, which captures too (#647).
    for (const Settings::CommandHotkey& h : std::as_const(m_commandHotkeys)) {
        if (h.plugin == kScreenshotPlugin && !shortcutRuns(m_pluginHost->catalog(), h.plugin, h.command).isEmpty())
            shortcuts.append(h.keys);
    }
    m_settingsEditor->setScreenshotPlugin(m_pluginHost->catalog().find(kScreenshotPlugin) != nullptr,
                                          screenshotPluginOn(), shortcuts);
}

// 贴到屏幕 and 编辑 go to the plugin that does them (`picture`), with the
// picture's file, and its project when the entry has one; the plugin reads
// both from where they are. A picture file (no entry): only its path.
// `slot`: the place among several pinned at once (the plugin sets each a
// little off the one before; one before 1.1.33 puts them all at the pointer).
void App::pictureAction(const QString& verb, qint64 clipId, const QString& path, bool screenshot, int slot)
{
    const QString plugin = picturePlugin(verb);
    if (plugin.isEmpty())
        return;
    QJsonObject params {{u"action"_s, verb}, {u"screenshot"_s, screenshot}};
    if (slot > 0)
        params.insert(u"slot"_s, slot);
    if (clipId > 0) {
        if (!m_clipStore || !m_clipStore->isOpen())
            return;
        if (m_clipStore->imagePending(clipId)) { // taken a moment ago: said where the user looks
            m_messages->showNotification(verb == u"edit" ? tr("编辑") : tr("贴到屏幕"), tr("图片还在保存，请稍后再试"));
            return;
        }
        const QString file = m_clipStore->imagePath(clipId);
        if (file.isEmpty() || !QFileInfo::exists(file)) {
            m_messages->showNotification(tr("没能打开这张图片"), tr("它已不在历史里，或读不出来。"));
            return;
        }
        params.insert(u"clipId"_s, clipId);
        params.insert(u"file"_s, QDir::toNativeSeparators(file));
        if (const QString project = m_clipStore->projectPath(clipId); !project.isEmpty() && QFileInfo::exists(project))
            params.insert(u"project"_s, QDir::toNativeSeparators(project));
        if (const Clip* clip = m_clipStore->clip(clipId))
            params.insert(u"screenshot"_s, clip->screenshot);
    } else {
        params.insert(u"file"_s, QDir::toNativeSeparators(path));
    }
    if (!m_pluginHost->request(plugin, u"picture"_s, params, {}, true))
        m_messages->showNotification(tr("截图插件还没准备好"), tr("请稍后再试。"));
}

void App::pictureEdited(const QString& session, const pictureedit::Session& edit, QJsonObject result)
{
    result.insert(u"session"_s, session);
    if (m_pluginHost)
        m_pluginHost->notify(edit.owner, u"pictureEdited"_s, result);
}

// Copied words as a card on the screen (GitHub #388), by the plugin that
// pins pictures. One from before 0.38.0 does not know words: it answers
// without "pinned", and is to be updated.
void App::pinText(const QString& text)
{
    const QString plugin = picturePlugin(u"pin"_s);
    if (plugin.isEmpty() || text.trimmed().isEmpty())
        return;
    const QJsonObject params {{u"action"_s, u"pinText"_s}, {u"text"_s, text}};
    const auto answered = [this](bool ok, const QJsonValue& result) {
        if (ok && !result.toObject().value(u"pinned"_s).toBool())
            m_messages->showNotification(tr("贴到屏幕"), tr("请把截图插件更新到最新版本，就能把文字贴到屏幕。"));
    };
    if (!m_pluginHost->request(plugin, u"picture"_s, params, answered, true))
        m_messages->showNotification(tr("截图插件还没准备好"), tr("请稍后再试。"));
}

// Explorer's 挂到晾衣绳（Win顺）on a picture file: onto the 晾衣绳 of the
// plugin that pins pictures. One from before 1.1.65 does not know it: it
// answers without "hung", and is to be updated (no new word in its
// plugin.json's `pictures`: an older Win顺 would refuse the plugin for it).
void App::hangPicture(const QString& file)
{
    const QString plugin = picturePlugin(u"pin"_s);
    if (plugin.isEmpty())
        return;
    const QJsonObject params {{u"action"_s, u"hang"_s}, {u"file"_s, QDir::toNativeSeparators(file)}};
    const auto answered = [this](bool ok, const QJsonValue& result) {
        if (ok && !result.toObject().value(u"hung"_s).toBool())
            m_messages->showNotification(tr("挂到晾衣绳"), tr("请把截图插件更新到最新版本，就能把图片挂到晾衣绳。"));
    };
    if (!m_pluginHost->request(plugin, u"picture"_s, params, answered, true))
        m_messages->showNotification(tr("截图插件还没准备好"), tr("请稍后再试。"));
}

// The tray icon is pressed: each plugin's submenu is asked for, and is here
// (a millisecond or two) before the button comes up and the menu is shown.
void App::prefetchTrayMenus()
{
    if (!m_pluginHost)
        return;
    for (const plugin::Entry& e : m_pluginHost->catalog().entries()) {
        if (!e.manifest || e.manifest->trayMenu.isEmpty())
            continue;
        if (!m_pluginHost->catalog().enabled(e.id)) {
            m_trayMenus.erase(e.id);
            continue;
        }
        m_pluginHost->request(e.id, u"trayMenu"_s, {}, [this, id = e.id](bool ok, const QJsonValue& result) {
            if (ok)
                m_trayMenus[id] = result.toObject().value(u"items"_s).toArray();
        });
    }
}

QJsonObject App::pluginLook() const
{
    QJsonObject look {{u"locale"_s, m_language}, {u"themeSetting"_s, m_settings.theme}, {u"corners"_s, m_settings.corners},
        {u"uiStyle"_s, m_settings.uiStyle}, {u"uiSize"_s, m_settings.uiSize},
        {u"uiFont"_s, m_settings.uiFont}, {u"resolvedUiFont"_s, QGuiApplication::font().family()},
        {u"transparency"_s, m_settings.transparency}, {u"renderer"_s, m_settings.renderer},
        {u"glassTransparency"_s, m_settings.glassTransparency}, {u"glassClarity"_s, m_settings.glassClarity},
        {u"hoverTips"_s, m_settings.hoverTips && m_settings.hoverTipsInterface}, {u"rememberWindowSize"_s, m_settings.rememberWindowSize}};
    // The style's colours and radii, for plugins that draw without QML (see
    // docs/plugins.md, "外观"); none until the launcher's Theme is made.
    if (const QJsonObject native = SystemTheme::nativeLookJson(); !native.isEmpty())
        look.insert(u"nativeLook"_s, native);
    return look;
}

void App::setUpAppTools()
{
    std::vector<plugin::Host::AppTool> tools;
    tools.push_back({u"register_hotkeys"_s, plugin::Permission::Ui,
        [this](const QString& owner, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QJsonValue value = arguments.value(u"keys"_s);
            QStringList keys;
            if (value.isArray()) {
                for (const QJsonValue& key : value.toArray()) {
                    if (!key.isString()) {
                        done(toolError(u"keys must contain shortcut strings"_s));
                        return;
                    }
                    keys.append(key.toString());
                }
            }
            if (!value.isArray() || !PluginHotkeys::valid(keys)) {
                done(toolError(u"keys must contain at most 32 global shortcuts"_s));
                return;
            }
            // A key not allowed is reported in errors; the others still register.
            const QJsonObject errors = m_pluginKeyRelay->replace(owner, keys);
            setPluginHotkeyErrors(owner, errors);
            // For a plugin that shows its own errors: who, when it is Win顺.
            QJsonObject reasons;
            for (auto it = errors.constBegin(); it != errors.constEnd(); ++it) {
                if (it->toInt() == int(ERROR_HOTKEY_ALREADY_REGISTERED) && !hotkeyHolder(it.key()).isEmpty())
                    reasons.insert(it.key(), hotkeyTakenMessage(it.key()));
            }
            // Only plugins using the host's hotkey notification contract can
            // be double-tap targets. A legacy plugin's informational list
            // alone does not mean that it understands the `hotkey` message.
            keys.removeIf([](const QString& key) { return !PluginHotkeys::allowed(key); });
            keys.removeDuplicates();
            if (keys.isEmpty())
                m_pluginTapActions.erase(owner);
            else
                m_pluginTapActions[owner] = keys;
            updateDoubleTapActions();
            done({{{u"errors"_s, errors}, {u"reasons"_s, reasons}}});
        }});
    // A picture into the clipboard history: the plugin's file in its own
    // data folder (and the annotations beside it), read off the GUI thread
    // and deleted. `copy`: onto the clipboard too (else recorded only, as
    // Ctrl+S and F3 do); `screenshot`: for 截图历史, gated by
    // Clipboard/Screenshots ("all", "copied", "off") independently of
    // Clipboard/Images. Nothing kept while the history is off or paused.
    tools.push_back({u"clipboard_add_image"_s, plugin::Permission::ClipboardWrite,
        [this](const QString&, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString file = arguments.value(u"file"_s).toString();
            const QString project = arguments.value(u"project"_s).toString();
            if (!insideFolder(file, dataDir) || (!project.isEmpty() && !insideFolder(project, dataDir))) {
                done(toolError(u"file and project must be files in the plugin's data folder"_s));
                return;
            }
            const bool copy = arguments.value(u"copy"_s).toBool(true);
            const bool screenshot = arguments.value(u"screenshot"_s).toBool();
            const bool quiet = arguments.value(u"quiet"_s).toBool(); // the plugin sounded its copy itself
            const QString imageOrigin = arguments.value(u"origin"_s).toString();
            if (imageOrigin.toUtf8().size() > 96 || imageOrigin.contains(QChar::Null)) {
                done(toolError(u"origin must be at most 96 UTF-8 bytes without NUL"_s));
                return;
            }
            // `words`: the text in the picture, when the plugin has read it
            // already (the screenshot's pre-scan); empty: read, none found.
            std::optional<QString> words;
            if (const QJsonValue given = arguments.value(u"words"_s); given.isString()) {
                if (given.toString().size() > 1'000'000) {
                    done(toolError(u"words must be at most 1,000,000 characters"_s));
                    return;
                }
                words = given.toString();
            }
            QPointer<App> self(this);
            // Record-only handoff that settings will not keep: remove temp files without decoding pixels.
            if (!copy && !m_settings.shouldRecordClipboardImage(false, screenshot, m_clipboardPaused)) {
                std::thread([self, file, project, done = std::move(done)]() mutable {
                    QFile::remove(file);
                    if (!project.isEmpty())
                        QFile::remove(project);
                    QMetaObject::invokeMethod(qApp, [self, done = std::move(done)]() mutable {
                        if (!self)
                            return;
                        done({{{u"kept"_s, false}}});
                    }, Qt::QueuedConnection);
                }).detach();
                return;
            }
            std::thread([self, file, project, copy, screenshot, quiet, imageOrigin, words = std::move(words), done = std::move(done)]() mutable {
                QImage image = readHandedPicture(file);
                QByteArray bytes;
                if (!project.isEmpty()) {
                    QFile in(project);
                    if (in.open(QIODevice::ReadOnly))
                        bytes = in.readAll();
                }
                QFile::remove(file);
                if (!project.isEmpty())
                    QFile::remove(project);
                QMetaObject::invokeMethod(qApp, [self, image = std::move(image), bytes = std::move(bytes), copy, screenshot, quiet, imageOrigin,
                                                    words = std::move(words), done = std::move(done)]() mutable {
                    if (!self)
                        return;
                    if (image.isNull()) {
                        done(toolError(u"Not a picture Win顺 can read"_s));
                        return;
                    }
                    const bool remember = self->m_settings.shouldRecordClipboardImage(copy, screenshot, self->m_clipboardPaused);
                    if (copy)
                        self->m_clipboard->copyImage(image, remember, screenshot, std::move(bytes), imageOrigin, std::move(words), quiet);
                    else if (remember)
                        self->m_clipboard->recordImage(image, std::move(bytes), screenshot, std::move(words));
                    done({{{u"kept"_s, remember}}});
                }, Qt::QueuedConnection);
            }).detach();
        }});
    // A picture of the plugin's own data folder (and its annotations) into
    // the annotation editor, with no clipboard and no history between: the
    // plugin that edits pictures gets `picture` with action "editFor" and
    // answers {"editing": true} (one from before 1.1.66 answers without it);
    // what the user finishes comes back through picture_edit_done below.
    tools.push_back({u"picture_edit"_s, plugin::Permission::Ui,
        [this](const QString& owner, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            QString error;
            const std::optional<pictureedit::Request> asked = pictureedit::plan(arguments, dataDir, &error);
            if (!asked) {
                done(toolError(error));
                return;
            }
            const QString editor = picturePlugin(u"edit"_s);
            if (editor.isEmpty() || editor == owner) {
                done(toolError(u"No plugin that edits pictures is on (the screenshot plugin, winshun.capture)"_s));
                return;
            }
            const QString session = m_pictureEdits.begin({owner, editor, asked->result, asked->resultProject});
            QJsonObject params {{u"action"_s, u"editFor"_s}, {u"file"_s, QDir::toNativeSeparators(asked->file)}, {u"session"_s, session}};
            if (!asked->project.isEmpty())
                params.insert(u"project"_s, QDir::toNativeSeparators(asked->project));
            const auto answer = std::make_shared<std::function<void(mcp::ToolResult)>>(std::move(done));
            // Answered at once, failed, when the plugin is not running.
            m_pluginHost->request(editor, u"picture"_s, params, [this, session, editor, answer](bool ok, const QJsonValue& result) {
                if (ok && result.toObject().value(u"editing"_s).toBool()) {
                    (*answer)({{{u"session"_s, session}}});
                    return;
                }
                m_pictureEdits.take(session, editor);
                (*answer)(toolError(ok ? u"The screenshot plugin is too old to edit a plugin's picture: it needs updating"_s
                                       : u"The screenshot plugin is not ready; try again in a moment"_s));
            }, true);
        }});
    // The editing plugin's half: the edit `session` is over. With `file`
    // (the finished picture as clipboard_add_image takes one, and `project`,
    // both in its own data folder, read and deleted) the result is written
    // where the lender asked; without, the editor was closed and nothing is.
    tools.push_back({u"picture_edit_done"_s, plugin::Permission::Ui,
        [this](const QString& editor, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString file = arguments.value(u"file"_s).toString();
            const QString project = arguments.value(u"project"_s).toString();
            if ((!file.isEmpty() && !insideFolder(file, dataDir)) || (!project.isEmpty() && !insideFolder(project, dataDir))) {
                done(toolError(u"file and project must be files in the plugin's data folder"_s));
                return;
            }
            const std::optional<pictureedit::Session> edit = m_pictureEdits.take(arguments.value(u"session"_s).toString(), editor);
            const QString session = arguments.value(u"session"_s).toString();
            if (!edit || file.isEmpty()) {
                if (!file.isEmpty())
                    QFile::remove(file);
                if (!project.isEmpty())
                    QFile::remove(project);
                if (!edit) {
                    done(toolError(u"No such edit (it is over, or was given to another plugin)"_s));
                    return;
                }
                pictureEdited(session, *edit, {{u"saved"_s, false}});
                done({{{u"saved"_s, false}}});
                return;
            }
            QPointer<App> self(this);
            std::thread([self, session, edit = *edit, file, project, done = std::move(done)]() mutable {
                const QImage image = readHandedPicture(file);
                QByteArray bytes;
                if (!project.isEmpty()) {
                    QFile in(project);
                    if (in.open(QIODevice::ReadOnly))
                        bytes = in.readAll();
                }
                QFile::remove(file);
                if (!project.isEmpty())
                    QFile::remove(project);
                QJsonObject result;
                QString error;
                bool saved = false;
                if (image.isNull())
                    error = u"the editor handed over no picture"_s;
                else
                    saved = pictureedit::savePicture(image, edit.result, &error);
                result.insert(u"saved"_s, saved);
                if (saved) {
                    result.insert(u"file"_s, QDir::toNativeSeparators(edit.result));
                    result.insert(u"width"_s, image.width());
                    result.insert(u"height"_s, image.height());
                    if (!edit.resultProject.isEmpty() && !bytes.isEmpty() && pictureedit::saveBytes(bytes, edit.resultProject, &error))
                        result.insert(u"project"_s, QDir::toNativeSeparators(edit.resultProject));
                }
                if (!error.isEmpty())
                    result.insert(u"error"_s, error);
                QMetaObject::invokeMethod(qApp, [self, session, edit = std::move(edit), result = std::move(result), saved, done = std::move(done)]() mutable {
                    if (!self)
                        return;
                    self->pictureEdited(session, edit, std::move(result));
                    done({{{u"saved"_s, saved}}});
                }, Qt::QueuedConnection);
            }).detach();
        }});
    // Text onto the clipboard (a colour, the words read in a picture), into
    // the history as the clipboard's own copies.
    tools.push_back({u"clipboard_copy"_s, plugin::Permission::ClipboardWrite,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString text = arguments.value(u"text"_s).toString();
            if (text.isEmpty() || text.size() > 1'000'000) {
                done(toolError(u"text must be 1 to 1,000,000 characters"_s));
                return;
            }
            // A formula (GitHub #514): the form its text is in ("word":
            // MathML, put in the formats Word takes as an equation too), and
            // `look`, a PNG of it drawn 3 times its size (base64), what the
            // history shows. Said back as `formula`: an older Win顺 says
            // nothing, and copies the text alone.
            const QString form = arguments.value(u"formula"_s).toString();
            static const QHash<QString, ClipFormula> forms {{u"latex"_s, ClipFormula::Latex},
                {u"markdown"_s, ClipFormula::Markdown}, {u"word"_s, ClipFormula::MathMl}, {u"typst"_s, ClipFormula::Typst}};
            if (form.isEmpty()) {
                m_clipboard->copyText(text, m_settings.clipboard && !m_clipboardPaused);
                done({});
                return;
            }
            if (!forms.contains(form)) {
                done(toolError(u"formula must be latex, markdown, word or typst"_s));
                return;
            }
            QByteArray look = QByteArray::fromBase64(arguments.value(u"look"_s).toString().toLatin1());
            QSize lookSize;
            if (!look.isEmpty() && m_settings.clipboardImages) {
                QBuffer buffer(&look);
                QImageReader reader(&buffer, "png");
                lookSize = reader.size(); // its header alone; at most 4096 pixels a side, as a text's look
                if (look.size() > 8 * 1024 * 1024 || !lookSize.isValid() || lookSize.width() > 4096 || lookSize.height() > 4096)
                    lookSize = {};
            }
            if (lookSize.isEmpty())
                look.clear();
            m_clipboard->copyFormula(text, forms.value(form), look, lookSize, m_settings.clipboard && !m_clipboardPaused);
            done({{{u"formula"_s, true}}});
        }});
    // An entry of the history onto the clipboard again (编辑's copy of a
    // picture left as it was), which moves it to the top.
    tools.push_back({u"clipboard_copy_entry"_s, plugin::Permission::ClipboardWrite,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!m_clipboard->pasteEntry(arguments.value(u"id"_s).toInteger(), nullptr))
                done(toolError(u"No such entry"_s));
            else
                done({});
        }});
    // 识别文字并搜索: the launcher with the words. `toggle` (0.74.0, the
    // gestures' 搜索框, GitHub #605): shown or hidden as the tray icon does
    // it, where the shortcut shows it; the text is not used then. It went by
    // the taskbar button's event before, which puts the launcher over the
    // taskbar with the row of apps opened most, not where its user has it.
    tools.push_back({u"show_launcher"_s, plugin::Permission::Ui,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (arguments.value(u"toggle"_s).toBool()) {
                beginTrigger(TriggerSource::Command, ::GetTickCount64());
                toggleLauncher();
            } else {
                showLauncher(arguments.value(u"text"_s).toString().left(1000));
            }
            done({});
        }});
    // 识别文字并翻译 (GitHub #191): a translate plugin's answer to the
    // text, handed back to the plugin that asked, which shows it itself (the
    // capture's OCR window). The text keeps its line breaks: paragraphs.
    // "state": ok with "text"; service (no service or key set up yet);
    // plugin (none installed, or "off": true, installed but off); failed
    // with "message". Nothing is shown here. Any plugin that says it
    // translates will do (GitHub #340), the official one first: one not set
    // up, or failing, hands over to the next; the first one's answer stands
    // when none could. `setup`: the settings instead, at the card of the
    // one asked first (where it is set up, or switched on), or at the
    // official one's entry in the library when there is none.
    tools.push_back({u"translate_text"_s, plugin::Permission::Ui,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            std::vector<plugin::Catalog::Translator> installed;
            if (m_pluginHost)
                installed = m_pluginHost->catalog().translators();
            const auto on = std::ranges::find_if(installed, [&](const plugin::Catalog::Translator& t) {
                return m_pluginHost->catalog().enabled(t.pluginId);
            });
            if (arguments.value(u"setup"_s).toBool()) {
                if (on != installed.end())
                    showPluginSettings(on->pluginId);
                else if (!installed.empty())
                    showPluginSettings(installed.front().pluginId);
                else
                    showSettings([](QQuickWindow* window) {
                        QMetaObject::invokeMethod(window, "showPluginLibrary", Q_ARG(QVariant, QVariant(u"winshun.translate"_s)));
                    });
                done({});
                return;
            }
            const QString text = arguments.value(u"text"_s).toString().trimmed().left(4000);
            if (text.isEmpty()) {
                done(toolError(u"text is empty"_s));
                return;
            }
            if (!m_pluginHost) {
                done({QJsonObject {{u"state"_s, u"plugin"_s}}});
                return;
            }
            // `dictionary`: what the translator's dictionary says of the text too, for a
            // bubble that shows it under the translation (the gestures' 划词翻译, #731).
            plugin::translateText(
                *m_pluginHost, text, [done](const QJsonObject& answer) { done({answer}); }, arguments.value(u"dictionary"_s).toBool());
        }});
    // 识别文字并网页搜索: Win顺's default web search.
    tools.push_back({u"web_search"_s, plugin::Permission::WinshunOpen,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString text = arguments.value(u"text"_s).toString().simplified().left(1000);
            if (text.isEmpty()) {
                done(toolError(u"text is empty"_s));
                return;
            }
            if (!openWebSearch(text)) {
                if (m_messages)
                    m_messages->showNotification(tr("网页搜索插件未启用"),
                        tr("请在设置 → 插件中安装并启用网页搜索，并添加要搜索的网站。"), [this] { showWebSettings(); });
                done(toolError(tr("网页搜索插件未启用或没有可用的网站，请在设置 → 插件中安装并启用网页搜索")));
            } else
                done({});
        }});
    // Shut down, restart, sleep or hibernate the computer (system:power, 0.41.0;
    // the gestures plugin): `action` is shutdown, restart, sleep or hibernate.
    // A plugin's token has no shutdown privilege, so Win顺 does it, and forces
    // nothing: a program with unsaved work can still hold a shutdown up.
    tools.push_back({u"power"_s, plugin::Permission::SystemPower,
        [](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            power::run(pluginId, arguments, std::move(done));
        }});
    // The words selected in the window in front (selection:read, 0.41.0; the
    // gestures plugin): read by Win顺, as a plugin's job keeps it from other
    // programs' windows; never asked of Chromium or Firefox.
    tools.push_back({u"selected_text"_s, plugin::Permission::SelectionRead,
        [](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            selection::run(arguments, std::move(done));
        }});
    // A command set on a mouse gesture (processes; the gestures plugin 2.8):
    // `line` as the Run box runs it, with the user's normal rights, or as
    // administrator (`admin`, UAC asks); `hidden` with no window; `query`, the
    // text selected, where the line has {query}. `state`: ok, failed, or words
    // (cmd.exe would read some of them as its own, so nothing was run).
    tools.push_back({u"run_line"_s, plugin::Permission::Processes,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString line = arguments.value(u"line"_s).toString().trimmed();
            if (line.isEmpty() || line.size() > 8000) {
                done(toolError(u"line must be 1 to 8000 characters"_s));
                return;
            }
            shell::runCommandLine(line, arguments.value(u"query"_s).toString().left(4000), arguments.value(u"hidden"_s).toBool(),
                arguments.value(u"admin"_s).toBool(), [this, done = std::move(done)](shell::LineResult result) {
                    const QString state = result == shell::LineResult::Started ? u"ok"_s
                        : result == shell::LineResult::WordsRefused         ? u"words"_s
                                                                            : u"failed"_s;
                    QMetaObject::invokeMethod(this, [done, state] { done({QJsonObject {{u"state"_s, state}}}); }, Qt::QueuedConnection);
                });
        }});
    // A function of the screenshot plugin for a mouse gesture (winshun:open;
    // the gestures plugin 2.8): `item` as its `cap` list names it ("start"
    // 开始截图, "last" 贴图, "ocr" 识别屏幕文字), done as Enter on its row.
    // `state`: ok, or missing / off with the settings opened where that is put
    // right.
    tools.push_back({u"screenshot"_s, plugin::Permission::WinshunOpen,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString item = arguments.value(u"item"_s).toString();
            static const QRegularExpression name(u"^[A-Za-z]{1,32}$"_s);
            if (!name.match(item).hasMatch()) {
                done(toolError(u"item must name a screenshot function, like start, last or ocr"_s));
                return;
            }
            const QString id = kScreenshotPlugin.toString();
            if (!m_pluginHost || !m_pluginHost->catalog().find(id)) {
                showSettings([id](QQuickWindow* window) {
                    QMetaObject::invokeMethod(window, "showPluginLibrary", Q_ARG(QVariant, QVariant(id)));
                });
                done({QJsonObject {{u"state"_s, u"missing"_s}}});
            } else if (!m_pluginHost->catalog().enabled(id)) {
                showPluginSettings(id);
                done({QJsonObject {{u"state"_s, u"off"_s}}});
            } else {
                m_launcher->performPluginLink(u"winshun:plugin/%1/capture/%2"_s.arg(id, item));
                done({QJsonObject {{u"state"_s, u"ok"_s}}});
            }
        }});
    // GitHub #225: open_item opens files and folders only, so a link the
    // screenshot plugin read (a QR code) did nothing. Web and mail links,
    // as a plugin row's open allows them, with the user's normal rights.
    tools.push_back({u"open_url"_s, plugin::Permission::WinshunOpen,
        [](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString text = arguments.value(u"url"_s).toString().trimmed();
            const QUrl url(text, QUrl::StrictMode);
            const QString scheme = url.scheme().toLower();
            if (text.size() > 8192 || !url.isValid() || (scheme != u"http" && scheme != u"https" && scheme != u"mailto")
                || (scheme != u"mailto" && url.host().isEmpty())) {
                done(toolError(u"url must be an http, https or mailto link"_s));
                return;
            }
            shell::openUrl(text);
            done({});
        }});
    // 公式识别's model for the screenshot plugin, which may not go on the
    // network: `action` status, install (the OCR package first when it is
    // not there) or cancel; the answer is the model's state then
    // (FormulaModel::state), asked again while it is busy.
    tools.push_back({u"formula_model"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (pluginId != kScreenshotPlugin) {
                done(toolError(u"formula_model is only for winshun.capture"_s));
                return;
            }
            FormulaModel* model = m_ocrPackage->formulaModel();
            const QString action = arguments.value(u"action"_s).toString(u"status"_s);
            if (action == u"install")
                model->download();
            else if (action == u"cancel")
                model->cancel();
            else if (action != u"status") {
                done(toolError(u"action must be status, install or cancel"_s));
                return;
            }
            done({model->state()});
        }});
    tools.push_back({u"show_ocr_setup"_s, plugin::Permission::Ui,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            // {"row": "language"}: the row where another language is picked.
            const bool language = arguments.value(u"row"_s).toString() == u"language";
            showSettings([language](QQuickWindow* window) {
                QMetaObject::invokeMethod(window, "showSetting",
                    Q_ARG(QVariant, window->property("clipboardPage")), Q_ARG(QVariant, QVariant(0)),
                    Q_ARG(QVariant, QVariant(language ? QCoreApplication::translate("OcrLanguageRow", "识别其他语言")
                                                      : QCoreApplication::translate("OcrPackageRow", "增强文字识别"))));
            });
            done({});
        }});
    // The cloud backup plugin (GitHub #276; winshun:backup): a backup of the
    // settings as 导出备份 makes it, into the plugin's data folder ({hash,
    // when, written}; nothing written when it is what the plugin has, `unless`);
    // and the backup in a file there checked and shown on the settings page,
    // as 从备份恢复 shows one, for the user to choose what of it to restore
    // (GitHub #502; Backup::restoreOffered).
    const auto backupTool = [](std::function<void(mcp::ToolResult)> done) {
        return [done = std::move(done)](const QJsonObject& result, const QString& error) {
            done(error.isEmpty() ? mcp::ToolResult {result} : toolError(error));
        };
    };
    tools.push_back({u"backup_export"_s, plugin::Permission::WinshunBackup,
        [this, backupTool](const QString&, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            m_backup->exportTool(dataDir, arguments, backupTool(std::move(done)));
        }});
    tools.push_back({u"backup_restore"_s, plugin::Permission::WinshunBackup,
        [this, backupTool](const QString& pluginId, const QString& dataDir, const QJsonObject& arguments,
            std::function<void(mcp::ToolResult)> done) {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(pluginId) : nullptr;
            const QString from = e && e->manifest ? e->manifest->name.pick(m_language) : pluginId;
            m_backup->restoreTool(dataDir, arguments, from, backupTool(std::move(done)));
        }});
    // 多台电脑同步 through the cloud (the cloud backup plugin 1.3.0): this
    // computer's file for it to upload, and the others' it downloaded
    // (SettingsSync.h).
    tools.push_back({u"sync_export"_s, plugin::Permission::WinshunBackup,
        [this, backupTool](const QString&, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (m_sync)
                m_sync->exportTool(dataDir, arguments, backupTool(std::move(done)));
            else
                done(toolError(u"Win顺 is still starting"_s));
        }});
    tools.push_back({u"sync_merge"_s, plugin::Permission::WinshunBackup,
        [this, backupTool](const QString&, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (m_sync)
                m_sync->mergeTool(dataDir, arguments, backupTool(std::move(done)));
            else
                done(toolError(u"Win顺 is still starting"_s));
        }});
    // UIAccess Band-2 DWM mirror surface for winshun.capture over full-screen
    // Band-8 Store apps (e.g. Media Player): the plugin stays ordinary
    // Medium-IL, while protected WinShunService.exe hosts the Band-2 mirror.
    tools.push_back({u"capture_surface_open"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (pluginId != kScreenshotPlugin) {
                done(toolError(u"capture_surface_open is only for winshun.capture"_s));
                return;
            }
            const DWORD pluginPid = m_pluginHost ? m_pluginHost->state(pluginId).pid : 0;
            bool hwndOk = false;
            const quint64 rawHwnd = arguments.value(u"window"_s).toString().toULongLong(&hwndOk, 10);
            const std::wstring pipe = arguments.value(u"pipe"_s).toString().toStdWString();
            if (!pluginPid || !hwndOk || !rawHwnd || !capsurface::isValidPipeName(pipe, pluginPid)) {
                done(toolError(u"invalid capture surface parameters"_s));
                return;
            }
            if (!m_captureSurface)
                m_captureSurface = std::make_unique<ServiceCaptureSurface>();
            QPointer<App> self(this);
            m_captureSurface->open(pluginPid, reinterpret_cast<HWND>(static_cast<std::uintptr_t>(rawHwnd)), pipe,
                [self, done = std::move(done)](ServiceCaptureSurface::Result result) mutable {
                    QMetaObject::invokeMethod(qApp, [self, done = std::move(done), result = std::move(result)]() mutable {
                        if (!self)
                            return;
                        if (result.ok) {
                            done({QJsonObject {{u"ok"_s, true}, {u"pid"_s, static_cast<qint64>(result.childPid)}}});
                        } else {
                            done({QJsonObject {{u"ok"_s, false}, {u"reason"_s, result.reason},
                                {u"error"_s, static_cast<qint64>(result.error)}}});
                        }
                    }, Qt::QueuedConnection);
                });
        }});
    tools.push_back({u"capture_surface_close"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject&, std::function<void(mcp::ToolResult)> done) {
            if (pluginId != kScreenshotPlugin) {
                done(toolError(u"capture_surface_close is only for winshun.capture"_s));
                return;
            }
            if (m_captureSurface)
                m_captureSurface->close();
            done({QJsonObject {{u"ok"_s, true}}});
        }});
    // Host-rendered native UI windows (`ui_open`, `ui_update`, `ui_close`):
    // plugins in any language get WinShun's real QML controls and all 4 themes
    // with zero GUI SDK dependencies while staying out-of-process.
    tools.push_back({u"ui_open"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!m_pluginUi) {
                done(toolError(u"Host UI is not available"_s));
                return;
            }
            QString error;
            const QJsonObject result = m_pluginUi->openWindow(pluginId, dataDir, arguments, &error);
            done(error.isEmpty() ? mcp::ToolResult {result} : toolError(error));
        }});
    tools.push_back({u"ui_update"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!m_pluginUi) {
                done(toolError(u"Host UI is not available"_s));
                return;
            }
            QString error;
            const QJsonObject result = m_pluginUi->updateWindow(pluginId, dataDir, arguments, &error);
            done(error.isEmpty() ? mcp::ToolResult {result} : toolError(error));
        }});
    tools.push_back({u"ui_close"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!m_pluginUi) {
                done(toolError(u"Host UI is not available"_s));
                return;
            }
            QString error;
            const QJsonObject result = m_pluginUi->closeWindow(pluginId, arguments, &error);
            done(error.isEmpty() ? mcp::ToolResult {result} : toolError(error));
        }});
    m_pluginHost->setAppTools(std::move(tools));
}

// PrtScn taken over by a Win顺 before 0.17, whose value then is kept in
// [Capture] PrintScreenBefore: the screenshot plugin keeps it once the
// settings moved to it (MovedPlugins); until then, and without the plugin,
// it goes back to the Snipping Tool, so the key is not dead.
void App::restorePrintScreen()
{
    if (m_settings.capturePrintScreenBefore.isEmpty() || screenshotPluginOn())
        return;
    std::optional<DWORD> value;
    if (printscreen::decode(m_settings.capturePrintScreenBefore, &value) && !printscreen::write(value)) {
        qWarning() << "PrtScn: could not give it back to the Snipping Tool";
        return; // tried again at the next start
    }
    m_settings.capturePrintScreenBefore.clear();
    m_settings.save();
    if (m_settingsEditor) // its copy must not bring the old value back with its next change
        m_settingsEditor->setSettings(m_settings);
}

ClipboardWatcher::Options App::clipboardOptions() const
{
    return {m_settings.clipboard && !m_clipboardPaused, m_settings.clipboardImages, m_settings.clipboardExcludedApps};
}

// How a reconcile of Explorer's DisabledHotkeys came about (winv::Origin).
static winv::Origin winKeyOrigin(bool initial)
{
    if (!initial)
        return winv::Origin::Toggle;
    return Settings::profile().isEmpty() ? winv::Origin::Startup : winv::Origin::StartupOtherProfile;
}

void App::applyClipboard(bool initial)
{
    // Explorer gives Win+V up (or gets it back) when it next starts. A V we
    // did not put there is not ours to take out (winv::reconcile).
    m_winVRegistryFailed = !winv::reconcile(L'V', m_settings.clipboardWinV, winKeyOrigin(initial));
    m_clipStore->setLimits({m_settings.clipboardMaxItems, m_settings.clipboardMaxDays}, QDateTime::currentMSecsSinceEpoch());
    m_clipStore->setKeepsPlaceOnPaste(m_settings.clipboardKeepPlace);
    m_clipStore->setKeepsDuplicates(m_settings.clipboardDuplicates);
    m_clipboard->items()->setMarksPasted(m_settings.clipboardKeepPlace);
    const bool reopening = m_settings.clipboard && !m_clipStore->isOpen();
    if (reopening && !m_clipStore->open(QDateTime::currentMSecsSinceEpoch()))
        qWarning() << "Clipboard history: cannot be kept";
    m_clipboard->setState(m_settings.clipboard, m_clipboardPaused, m_clipboardShortcut);
    m_clipWatcher->setOptions(clipboardOptions());
    m_missingFiles->setMode(m_settings.clipboard
            ? MissingFiles::modeOf(m_settings.clipboardMissingFiles) : MissingFiles::Mode::Keep);
    if (reopening && m_clipStore->isOpen())
        m_clipboard->resumeHistory();
    if (!m_settings.clipboard) {
        // A drag can still be inside OLE's nested loop. Retire the view and
        // history once it returns, without invalidating the drag's source.
        if (m_clipboard->dragging()) {
            QTimer::singleShot(100ms, this, [this] {
                if (!m_settings.clipboard)
                    applyClipboard();
            });
        } else {
            m_clipboard->setPinned(false);
            hideClipboard(false);
            m_clipPrewarming = false;
            m_clipReveal.cancel();
            m_clipboard->setWindow(nullptr);
            m_clipDisplay.reset();
            m_clipDisplayWanted = false;
            delete m_clipWindow.data();
            updateCompanions();
            m_clipFrame.reset();
            m_clipPlacement.reset();
            m_textCaret.reset();
            m_clipboard->suspendHistory();
            // An explicit import keeps its store until its last batch lands.
            if (!m_clipImport)
                m_clipStore->close();
            m_qml->trimComponentCache();
            m_idleTrim->poke();
        }
    }
    m_clipboard->historyChanged();
    if (m_settingsEditor)
        m_settingsEditor->setClipboardCount(m_clipStore->isOpen() ? static_cast<int>(m_clipStore->clips().size()) : -1);
    applyClipboardHotkeys();
}

void App::applyClipboardHotkeys()
{
    m_messages->unregisterHotkey(kWinVHotkeyId);
    m_messages->unregisterHotkey(kClipboardHotkeyId);
    // The digits first: one that is the clipboard's hotkey now is let go of
    // before that is registered (and all of them while one is recorded).
    applyQuickPasteHotkeys();
    applyEntryHotkeys(); // after the digits, which they must not be
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const bool winV = m_settings.clipboardWinV && m_messages->registerHotkey(kWinVHotkeyId, u"Win+V"_s);
    QString state = u"off"_s;
    if (m_settings.clipboardWinV) {
        state = winV ? u"on"_s : m_winVRegistryFailed ? u"failed"_s : u"waiting"_s; // waiting: Explorer still has it
    } else if (winv::releasedByExplorer(L'V')) {
        // A V that is not ours: Win+V is dead until it goes. Failed: taking it
        // out (还给 Windows, or ours as the switch went off) was not written.
        state = m_winVRegistryFailed ? u"failed"_s : u"blocked"_s;
    } else if (m_messages->registerHotkey(kWinVHotkeyId, u"Win+V"_s)) {
        m_messages->unregisterHotkey(kWinVHotkeyId); // nobody has it: Explorer takes it back when it restarts
        state = u"releasing"_s;
    }
    const QString hotkey = m_settings.clipboardHotkey.trimmed();
    QString hotkeyError;
    const bool custom = !hotkey.isEmpty() && m_messages->registerHotkey(kClipboardHotkeyId, hotkey);
    if (!hotkey.isEmpty() && !custom) {
        UINT modifiers = 0;
        UINT vk = 0;
        hotkeyError = MessageWindow::parseHotkey(hotkey, &modifiers, &vk)
            ? hotkeyTakenMessage(hotkey)
            : tr("无法识别“%1”，请重新设置。").arg(hotkey);
    }
    m_winVState = state;
    noteApplyProblem(u"Clipboard/Hotkey"_s, hotkeyError);
    m_clipboardShortcut = winV ? u"Win+V"_s : custom ? hotkey : QString();
    m_clipboard->setState(m_settings.clipboard, m_clipboardPaused, m_clipboardShortcut);
    if (m_settingsEditor) {
        m_settingsEditor->setWinVState(state, winv::canRestartExplorer());
        m_settingsEditor->setClipboardHotkeyError(hotkeyError);
    }
    if (!settingsShown() && !hotkeyError.isEmpty() && !m_aiApplying) {
        m_messages->showNotification(tr("快捷键不可用"), hotkeyError);
    }
}

void App::applyQuickPasteHotkeys()
{
    if (!m_messages)
        return;
    // Only what changes is let go of or registered: one unregistered for a
    // moment, even to be registered again at once, lets that chord through
    // to the program in front (a browser's Ctrl+4 goes to its fourth tab,
    // GitHub #195). One still held is let go of only once it is up (at most
    // kDrainCapMs): its auto-repeats would be a fresh press there (#175).
    const QString& keys = m_settings.clipboardQuickPaste;
    const bool recording = recordingHotkey();
    const bool wanted = !recording && m_settings.clipboard && (keys == u"ctrl" || keys == u"alt");
    const QString modifier = keys == u"ctrl" ? u"Ctrl"_s : u"Alt"_s;
    const bool suspended = quickPasteSuspended();
    m_quickPasteSuspended = suspended;
    const unsigned own = wanted ? ownNumberDigits(keys) : 0;
    const bool sameChord = m_quickPasteChord == keys;
    const auto down = [](int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; };
    const int heldModifier = m_quickPasteChord == u"alt" ? VK_MENU : VK_CONTROL;
    const bool waitedEnough = m_quickPasteHeldSince.isValid()
        && m_quickPasteHeldSince.elapsed() >= static_cast<qint64>(hotkeysteps::kDrainCapMs);
    // Those registered: kept, held on to, or let go of.
    unsigned held = 0;
    m_quickPasteKeys = 0;
    for (int n = 1; n <= 9; ++n) {
        const unsigned bit = 1u << n;
        if (!(m_quickPasteRegistered & bit))
            continue;
        if (wanted && !(own & bit) && sameChord && !suspended) { // as it is
            m_quickPasteKeys |= bit;
        } else if (!waitedEnough && down(heldModifier) && down('0' + n)) {
            held |= bit; // pastes nothing, until let go
        } else {
            m_messages->unregisterHotkey(kQuickPasteHotkeyId + n);
            m_quickPasteRegistered &= ~bit;
        }
    }
    // The rest: registered, or found taken. Another chord only once the old
    // one's digits are all let go of.
    QStringList unavailable;
    for (int n = 1; wanted && (sameChord || !held) && n <= 9; ++n) {
        const unsigned bit = 1u << n;
        if (m_quickPasteRegistered & bit)
            continue;
        const QString chord = modifier + u'+' + QString::number(n);
        if ((own & bit) || !m_messages->registerHotkey(kQuickPasteHotkeyId + n, chord)) {
            unavailable.append(chord);
        } else if (suspended) {
            m_messages->unregisterHotkey(kQuickPasteHotkeyId + n); // free: the window in front has them
        } else {
            m_quickPasteRegistered |= bit;
            m_quickPasteKeys |= bit;
        }
    }
    if (!m_quickPasteRegistered)
        m_quickPasteChord.clear();
    else if (sameChord || !held)
        m_quickPasteChord = keys;
    if (!held) {
        m_quickPasteHeldSince.invalidate();
    } else if (!std::exchange(m_quickPasteRetrying, true)) {
        if (!m_quickPasteHeldSince.isValid())
            m_quickPasteHeldSince.start();
        QTimer::singleShot(std::chrono::milliseconds(hotkeysteps::kPollMs), this, [this] {
            m_quickPasteRetrying = false;
            applyQuickPasteHotkeys();
        });
    }
    // For a report (GitHub #195): a window of ours active with another
    // program in front (no longer suspending), the clipboard active with its
    // window hidden, a digit held on to. Written as it begins and ends.
    const QWindow* focus = QGuiApplication::focusWindow();
    DWORD pid = 0;
    ::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
    const bool foregroundOurs = pid == ::GetCurrentProcessId();
    const bool staleActive = m_clipboard->active() && !(m_clipWindow && m_clipWindow->isVisible());
    const bool odd = held || (focus && !foregroundOurs) || staleActive;
    const QString state = u"%1 %2 %3 %4"_s.arg(m_quickPasteKeys).arg(held).arg(suspended).arg(odd);
    if ((odd || m_quickPasteOdd) && state != std::exchange(m_quickPasteLogged, state)) {
        m_quickPasteOdd = odd;
        diagnostics::record(u"clipboard-quick-paste-keys"_s,
            {{u"keys"_s, static_cast<qint64>(m_quickPasteKeys)}, {u"held"_s, static_cast<qint64>(held)},
             {u"suspended"_s, suspended}, {u"chord"_s, keys}, {u"recording"_s, recording},
             {u"focus"_s, focus ? QString::fromLatin1(focus->metaObject()->className()) + u' ' + focus->objectName() : QString()},
             {u"clipboardActive"_s, m_clipboard->active()}, {u"clipboardShown"_s, !staleActive},
             {u"foregroundOurs"_s, foregroundOurs}});
    }
    const QString error = unavailable.isEmpty() ? QString()
        : tr("%1 已被其他快捷键占用，这几条无法直接粘贴；其余数字仍可用。可更换组合键，或调整冲突的快捷键。")
              .arg(unavailable.join(tr("、")));
    noteApplyProblem(u"Clipboard/QuickPaste"_s, error);
    if (m_settingsEditor) {
        m_settingsEditor->setClipboardQuickPasteError(error);
        if (QGuiApplication::focusWindow())
            m_settingsEditor->refreshNumberKeys();
    }
}

namespace {

// An entry as the settings name it beside its shortcut: its note, else its
// first line (dots for one kept from view); what it is, under that.
std::pair<QString, QString> entryLabel(const Clip& clip)
{
    const auto shortened = [](QString text) {
        text = text.trimmed().section(u'\n', 0, 0).trimmed();
        return text.size() > 30 ? text.left(30) + u'…' : text; // one line in the settings' row
    };
    QString what;
    switch (clip.kind) {
    case ClipKind::Image:
        what = App::tr("图片 %1 × %2").arg(clip.width).arg(clip.height);
        break;
    case ClipKind::Files: {
        const QStringList files = clip.files();
        what = files.size() == 1 ? App::tr("文件") : App::tr("%Ln 个文件", nullptr, static_cast<int>(files.size()));
        break;
    }
    case ClipKind::Link:
        what = App::tr("链接");
        break;
    case ClipKind::Path:
        what = App::tr("路径");
        break;
    default:
        what = App::tr("文字 · %Ln 字", nullptr, static_cast<int>(std::min<qint64>(clip.textLength, std::numeric_limits<int>::max())));
        break;
    }
    QString title;
    if (!clip.note.isEmpty())
        title = clip.note;
    else if (clip.masked)
        title = u"\u2022\u2022\u2022\u2022\u2022\u2022"_s;
    else if (clip.kind == ClipKind::Files)
        title = QFileInfo(clip.files().value(0)).fileName();
    else if (clip.kind == ClipKind::Image && clip.searchText().trimmed().isEmpty())
        title = App::tr("图片");
    else
        title = shortened(clip.kind == ClipKind::Image ? clip.searchText() : clip.text);
    return {title.isEmpty() ? what : title, what};
}

} // namespace

void App::applyEntryHotkeys()
{
    if (!m_messages || !m_clipStore || !m_clipboard)
        return;
    const bool recording = recordingHotkey();
    // Wanted: every entry's keys, while the history is on and none recorded.
    std::vector<std::pair<qint64, QString>> wanted;
    if (!recording && m_settings.clipboard && m_clipStore->isOpen())
        wanted = m_clipboard->entryHotkeys();
    const auto wants = [&](qint64 clip) {
        return std::ranges::find(wanted, clip, &std::pair<qint64, QString>::first);
    };
    // Let go of those gone or changed; the rest stay registered as they are.
    std::erase_if(m_entryHotkeys, [&](const EntryHotkey& h) {
        const auto w = wants(h.clip);
        if (w != wanted.end() && w->second == h.keys)
            return false;
        m_messages->unregisterHotkey(h.id);
        return true;
    });
    if (recording) // the keys being pressed must reach the settings window; told again once done
        return;
    // Win顺's own shortcuts, a plugin command's among them: an entry's keys are never one of them.
    QStringList own = m_settings.globalHotkeys();
    for (const Settings::CommandHotkey& h : std::as_const(m_commandHotkeys))
        own.append(h.keys);
    if (m_settings.clipboardQuickPaste == u"ctrl" || m_settings.clipboardQuickPaste == u"alt") {
        const QString modifier = m_settings.clipboardQuickPaste == u"ctrl" ? u"Ctrl"_s : u"Alt"_s;
        for (int n = 1; n <= 9; ++n)
            own.append(modifier + u'+' + QString::number(n));
    }
    QHash<qint64, QString> errors;
    for (const auto& [clip, keys] : wanted) {
        if (std::ranges::find(m_entryHotkeys, clip, &EntryHotkey::clip) != m_entryHotkeys.end())
            continue;
        if (own.contains(keys, Qt::CaseInsensitive)) {
            errors.insert(clip, tr("%1 已是 Win顺 自己的快捷键，请换一个。").arg(keys));
            continue;
        }
        int id = kEntryHotkeyId;
        while (id < kEntryHotkeyId + kEntryHotkeys && std::ranges::find(m_entryHotkeys, id, &EntryHotkey::id) != m_entryHotkeys.end())
            ++id;
        if (id == kEntryHotkeyId + kEntryHotkeys) {
            errors.insert(clip, tr("最多 %1 条内容可以设快捷键，这一条没有生效。").arg(kEntryHotkeys));
            continue;
        }
        if (!m_messages->registerHotkey(id, keys)) {
            UINT modifiers = 0;
            UINT vk = 0;
            errors.insert(clip, MessageWindow::parseHotkey(keys, &modifiers, &vk)
                    ? hotkeyTakenMessage(keys)
                    : tr("无法识别“%1”，请重新设置。").arg(keys));
            continue;
        }
        m_entryHotkeys.push_back({id, clip, keys});
    }
    // Told once: what did not work before is not news.
    QStringList fresh;
    for (auto it = errors.cbegin(); it != errors.cend(); ++it) {
        if (m_entryHotkeyErrors.value(it.key()) != it.value())
            fresh.append(it.value());
    }
    m_entryHotkeyErrors = std::move(errors);
    QStringList all;
    for (const QString& error : std::as_const(m_entryHotkeyErrors))
        all.append(error);
    all.sort();
    noteApplyProblem(u"Clipboard/EntryHotkeys"_s, all.join(u' '));
    if (m_settingsEditor)
        m_settingsEditor->setClipboardEntryHotkeys(entryHotkeyRows());
    if (!settingsShown() && !fresh.isEmpty() && !m_aiApplying)
        m_messages->showNotification(tr("剪贴板条目的快捷键不可用"), fresh.join(u'\n'));
}

void App::applyPluginHotkeysSuspended()
{
    if (!m_pluginKeyRelay)
        return;
    const bool recording = recordingHotkey();
    const auto failed = m_pluginKeyRelay->setSuspended(recording);
    for (const auto& [owner, errors] : failed) {
        if (owner != kCommandKeysOwner && owner != kFavoriteKeysOwner)
            setPluginHotkeyErrors(owner, errors);
    }
}

void App::applyCommandHotkeys()
{
    if (!m_pluginHost || !m_pluginKeyRelay)
        return;
    const plugin::Catalog& catalog = m_pluginHost->catalog();
    const bool recording = recordingHotkey();
    const auto normalizedKeys = [](const Settings::CommandHotkey& h) { return hotkeys::normalized(h.keys); };
    QHash<QString, QString> errors;
    QList<Settings::CommandHotkey> wanted;
    QStringList titles; // of `wanted`: what each is called on its card
    // None while a shortcut is recorded: the keys being pressed must reach the settings window.
    if (!recording) {
        // Win顺's own shortcuts: a command's keys are never one of them.
        QStringList own;
        for (const QString& keys : m_settings.globalHotkeys())
            own.append(hotkeys::normalized(keys));
        if (m_settings.clipboard && (m_settings.clipboardQuickPaste == u"ctrl" || m_settings.clipboardQuickPaste == u"alt")) {
            for (int n = 1; n <= 9; ++n)
                own.append(hotkeys::normalized(m_settings.clipboardQuickPaste + u'+' + QString::number(n)));
        }
        for (const Settings::CommandHotkey& h : m_settings.commandHotkeys()) {
            // Of a plugin not installed (yet) or not running, or a command a
            // newer version dropped: kept in the settings, nothing to
            // register and nothing to say.
            const plugin::Entry* entry = catalog.find(h.plugin);
            if (!entry || !entry->manifest || !catalog.enabled(h.plugin))
                continue;
            const auto command = std::ranges::find(entry->manifest->commands, h.command, &plugin::Command::id);
            if (command == entry->manifest->commands.end())
                continue;
            const QString row = h.plugin + u'/' + h.command;
            const QString keys = normalizedKeys(h);
            // The plugin keeps these very keys for this command itself: one
            // shortcut, not two asking Windows for the same keys.
            if (const auto kept = m_pluginCommandKeys.constFind(h.plugin);
                    kept != m_pluginCommandKeys.cend() && !keys.isEmpty() && hotkeys::normalized(kept->value(h.command)) == keys)
                continue;
            const qsizetype holder = std::ranges::find(wanted, keys, normalizedKeys) - wanted.begin();
            if (command->shortcutRuns.isEmpty() && catalog.keywordsOf(h.plugin, h.command).isEmpty())
                errors.insert(row, tr("这个命令现在没有可用的关键字，快捷键打不开它，请先设好关键字。"));
            else if (own.contains(keys))
                errors.insert(row, tr("%1 已是 Win顺 自己的快捷键，请换一个。").arg(h.keys));
            else if (m_clipStore && m_clipStore->isOpen() && m_clipStore->hotkeyEntry(h.keys) != 0)
                errors.insert(row, tr("%1 已用于剪贴板里的一条内容，请换一个。").arg(h.keys));
            else if (holder < wanted.size())
                errors.insert(row, tr("%1 已用于“%2”，请换一个。").arg(h.keys, titles.at(holder)));
            else if (std::ranges::any_of(m_favoriteHotkeys, [&](const FavoriteHotkey& f) { return hotkeys::normalized(f.keys) == keys; }))
                errors.insert(row, tr("%1 已用于收藏夹里的一项，请换一个。").arg(h.keys));
            else if (wanted.size() == kCommandHotkeys)
                errors.insert(row, tr("最多 %1 个命令可以设快捷键，这一个没有生效。").arg(kCommandHotkeys));
            else {
                const QString title = command->title.pick(m_language);
                titles.append(title.isEmpty() ? entry->manifest->name.pick(m_language) : title);
                wanted.append(h);
            }
        }
    }
    QStringList keys;
    for (const Settings::CommandHotkey& h : std::as_const(wanted))
        keys.append(h.keys);
    // Only what changed is let go of or registered (PluginHotkeys::replace).
    const QJsonObject failed = m_pluginKeyRelay->replace(kCommandKeysOwner, keys);
    wanted.removeIf([&](const Settings::CommandHotkey& h) {
        const auto code = failed.constFind(h.keys);
        if (code == failed.constEnd())
            return false;
        errors.insert(h.plugin + u'/' + h.command, code->toInt() == int(ERROR_INVALID_PARAMETER)
                ? tr("无法识别“%1”，请重新设置。").arg(h.keys)
                : hotkeyTakenMessage(h.keys));
        return true;
    });
    m_commandHotkeys = std::move(wanted);
    if (recording)
        return; // let go of for the recording: what was said of them stands
    updateScreenshotPlugin(); // the screenshot's shortcuts the settings name
    // Told once: what did not work before is not news.
    QStringList fresh;
    QStringList all;
    for (auto it = errors.cbegin(); it != errors.cend(); ++it) {
        if (m_commandHotkeyErrors.value(it.key()) != it.value())
            fresh.append(it.value());
        all.append(it.value());
    }
    all.sort();
    m_commandHotkeyErrors = std::move(errors);
    noteApplyProblem(u"Plugins/CommandHotkeys"_s, all.join(u' '));
    if (m_settingsEditor)
        m_settingsEditor->plugins()->setCommandHotkeyErrors(m_commandHotkeyErrors);
    if (!settingsShown() && !fresh.isEmpty() && !m_aiApplying)
        m_messages->showNotification(tr("插件命令的快捷键不可用"), fresh.join(u'\n'));
}

bool App::recordingHotkey() const
{
    return (m_settingsEditor && m_settingsEditor->recordingHotkey()) || (m_launcher && m_launcher->recordingHotkey());
}

void App::applyRecordingHotkey()
{
    applyHotkey();
    applyClipboardHotkeys();
    applyTaskbarHotkeys();
    applyFolderMenuHotkey();
    applyPastePlainHotkey();
    applyPluginHotkeysSuspended();
    applyCommandHotkeys();
    applyFavoriteHotkeys(); // last: a favorite's keys are not a command's
}

void App::applyFavoriteHotkeys()
{
    // Not while the app is still being made (the plugins are set up before
    // its message window is): it is asked again once they are read.
    if (!m_pluginKeyRelay || !m_favorites || !m_messages)
        return;
    const bool recording = recordingHotkey();
    QHash<QString, QString> errors;
    QList<FavoriteHotkey> wanted;
    QStringList names; // of `wanted`
    // None while a shortcut is recorded: the keys being pressed must reach the settings window.
    if (!recording) {
        QStringList own;
        for (const QString& keys : m_settings.globalHotkeys())
            own.append(hotkeys::normalized(keys));
        if (m_settings.clipboard && (m_settings.clipboardQuickPaste == u"ctrl" || m_settings.clipboardQuickPaste == u"alt")) {
            for (int n = 1; n <= 9; ++n)
                own.append(hotkeys::normalized(m_settings.clipboardQuickPaste + u'+' + QString::number(n)));
        }
        for (const Favorite& f : m_favorites->items()) {
            if (f.hotkey.isEmpty() || f.pressesKeys())
                continue;
            const QString row = f.path.toCaseFolded();
            const QString keys = hotkeys::normalized(f.hotkey);
            const qsizetype holder
                = std::ranges::find(wanted, keys, [](const FavoriteHotkey& h) { return hotkeys::normalized(h.keys); }) - wanted.begin();
            if (keys.isEmpty())
                errors.insert(row, tr("无法识别“%1”，请重新设置。").arg(f.hotkey));
            else if (own.contains(keys))
                errors.insert(row, tr("%1 已是 Win顺 自己的快捷键，请换一个。").arg(f.hotkey));
            else if (m_clipStore && m_clipStore->isOpen() && m_clipStore->hotkeyEntry(f.hotkey) != 0)
                errors.insert(row, tr("%1 已用于剪贴板里的一条内容，请换一个。").arg(f.hotkey));
            else if (std::ranges::any_of(m_commandHotkeys, [&](const Settings::CommandHotkey& h) { return hotkeys::normalized(h.keys) == keys; }))
                errors.insert(row, tr("%1 已用于一个插件命令，请换一个。").arg(f.hotkey));
            else if (holder < wanted.size())
                errors.insert(row, tr("%1 已用于“%2”，请换一个。").arg(f.hotkey, names.at(holder)));
            else if (wanted.size() == kFavoriteHotkeys)
                errors.insert(row, tr("最多 %1 个收藏可以设快捷键，这一个没有生效。").arg(kFavoriteHotkeys));
            else {
                names.append(f.name);
                wanted.append({f.path, f.hotkey});
            }
        }
    }
    QStringList keys;
    for (const FavoriteHotkey& h : std::as_const(wanted))
        keys.append(h.keys);
    // Only what changed is let go of or registered (PluginHotkeys::replace).
    const QJsonObject failed = m_pluginKeyRelay->replace(kFavoriteKeysOwner, keys);
    wanted.removeIf([&](const FavoriteHotkey& h) {
        const auto code = failed.constFind(h.keys);
        if (code == failed.constEnd())
            return false;
        errors.insert(h.path.toCaseFolded(), code->toInt() == int(ERROR_INVALID_PARAMETER)
                ? tr("无法识别“%1”，请重新设置。").arg(h.keys)
                : hotkeyTakenMessage(h.keys));
        return true;
    });
    m_favoriteHotkeys = std::move(wanted);
    if (recording)
        return; // let go of for the recording: what was said of them stands
    // Told once: what did not work before is not news.
    QStringList fresh;
    QStringList all;
    for (auto it = errors.cbegin(); it != errors.cend(); ++it) {
        if (m_favoriteHotkeyErrors.value(it.key()) != it.value())
            fresh.append(it.value());
        all.append(it.value());
    }
    all.sort();
    m_favoriteHotkeyErrors = std::move(errors);
    noteApplyProblem(u"Favorites/Hotkeys"_s, all.join(u' '));
    if (m_settingsEditor)
        m_settingsEditor->favorites()->setHotkeyErrors(m_favoriteHotkeyErrors);
    // Recorded over a result's row, the box itself says why (savingHotkey).
    if (!settingsShown() && !fresh.isEmpty() && !m_aiApplying && !(m_launcher && m_launcher->savingHotkey()))
        m_messages->showNotification(tr("收藏的快捷键不可用"), fresh.join(u'\n'));
}

void App::openPluginFavorite(const QString& path)
{
    const qsizetype at = m_favorites ? m_favorites->indexOf(path) : -1;
    if (at < 0 || !m_launcher)
        return;
    SearchResults rows {pluginFavoriteRow(m_favorites->items()[at])};
    m_launcher->fillPluginFavorites(rows);
    // A command kept: the launcher with its keyword typed, as its row's Enter.
    if (const QString words = m_launcher->performPluginFavorite(rows.first()); !words.isEmpty()) {
        m_launcher->setScope(Launcher::All);
        showLauncher(words);
    }
}

void App::favoriteHotkey(const QString& keys)
{
    const auto pressed = std::ranges::find(m_favoriteHotkeys, keys, &FavoriteHotkey::keys);
    const qsizetype index = pressed == m_favoriteHotkeys.end() || !m_favorites ? -1 : m_favorites->indexOf(pressed->path);
    if (index < 0 || !m_launcher || !m_window)
        return; // gone since it was registered: the next apply lets its keys go
    const Favorite favorite = m_favorites->items()[index]; // a copy: opening it may change the list
    const std::uint64_t at = ::GetTickCount64();
    beginTrigger(TriggerSource::Hotkey, at);
    if (favorite.kind != Favorite::Kind::Folder) {
        if (m_triggers)
            m_triggers->decided("favorite");
        if (favorite.kind == Favorite::Kind::Plugin)
            openPluginFavorite(favorite.path);
        else
            m_launcher->openFavoriteAway(favorite.path);
        return;
    }
    const QString typed = navigation::browseQuery(favorite.path);
    // Pressed again with the box still in that folder: it closes what it
    // opened, as the launcher's own shortcut does. Not a press made before
    // the window was there to be seen (seenBy, GitHub #111).
    if (launcherShown() && !clipboardInCharge() && m_window->isActive()
        && m_launcher->query().startsWith(typed, Qt::CaseInsensitive) && seenBy(m_launcherRevealedAt, at)) {
        hideLauncher();
        if (m_triggers)
            m_triggers->decided("hide");
        return;
    }
    if (clipboardInCharge())
        hideClipboard();
    if (m_triggers)
        m_triggers->decided("favorite", TriggerWindow::Launcher);
    m_launcher->browseNewest(favorite.path);
    showLauncher(typed);
    if (!m_launcherReveal.pending())
        openingSeen(TriggerWindow::Launcher);
}

void App::setPluginHotkeyErrors(const QString& owner, const QJsonObject& errors)
{
    const QString prefix = owner + u'/';
    m_settingHotkeyErrors.removeIf([&](QHash<QString, QString>::iterator it) { return it.key().startsWith(prefix); });
    for (auto it = errors.constBegin(); it != errors.constEnd(); ++it) {
        const QString key = hotkeys::normalized(it.key());
        m_settingHotkeyErrors.insert(prefix + (key.isEmpty() ? it.key().trimmed() : key), it->toInt() == int(ERROR_INVALID_PARAMETER)
                ? tr("无法识别“%1”，请重新设置。").arg(it.key())
                : hotkeyTakenMessage(it.key()));
    }
    if (m_settingsEditor)
        m_settingsEditor->plugins()->setSettingHotkeyErrors(m_settingHotkeyErrors);
}

QString App::hotkeyHolder(const QString& keys) const
{
    if (const int id = m_messages ? m_messages->hotkeyHolder(keys) : 0) {
        if (id == kHotkeyId)
            return tr("“呼出搜索框”");
        if (id == kPanelHotkeyId)
            return tr("“搜索面板”");
        if (id == kSettingsHotkeyId)
            return tr("“打开设置”");
        if (id == kDropPieHotkeyId)
            return tr("“收藏圆盘”");
        if (id == kWinVHotkeyId || id == kClipboardHotkeyId)
            return tr("“剪贴板”");
        if (id == kFolderMenuHotkeyId)
            return tr("“文件夹菜单”");
        if (id == kPastePlainHotkeyId)
            return tr("“粘贴为纯文本”");
        if (id > kQuickPasteHotkeyId && id <= kQuickPasteHotkeyId + 9)
            return tr("剪贴板的数字粘贴");
        if (id >= kEntryHotkeyId && id < kEntryHotkeyId + kEntryHotkeys)
            return tr("剪贴板里的一条内容");
        return tr("Win顺 的另一项功能");
    }
    const QString owner = m_pluginKeyRelay ? m_pluginKeyRelay->holder(keys) : QString();
    if (owner.isEmpty() || !m_pluginHost)
        return {};
    const QString normal = hotkeys::normalized(keys);
    if (owner == kFavoriteKeysOwner) {
        for (const FavoriteHotkey& h : m_favoriteHotkeys) {
            if (const qsizetype at = m_favorites ? m_favorites->indexOf(h.path) : -1; at >= 0 && hotkeys::normalized(h.keys) == normal)
                return tr("收藏“%1”").arg(m_favorites->items()[at].name);
        }
        return tr("Win顺 的另一项功能");
    }
    // A command's name: a shortcut of its own, or one its plugin keeps.
    const auto commandNamed = [&](const QString& id, const QString& commandId) {
        const plugin::Entry* entry = m_pluginHost->catalog().find(id);
        if (!entry || !entry->manifest)
            return QString();
        const auto command = std::ranges::find(entry->manifest->commands, commandId, &plugin::Command::id);
        if (command == entry->manifest->commands.end())
            return QString();
        const QString title = command->title.pick(m_language);
        return u"“%1”"_s.arg(title.isEmpty() ? entry->manifest->name.pick(m_language) : title);
    };
    if (owner == kCommandKeysOwner) {
        for (const Settings::CommandHotkey& h : m_commandHotkeys) {
            if (hotkeys::normalized(h.keys) == normal)
                return commandNamed(h.plugin, h.command);
        }
        return tr("Win顺 的另一项功能");
    }
    if (const auto kept = m_pluginCommandKeys.constFind(owner); kept != m_pluginCommandKeys.cend()) {
        for (auto it = kept->cbegin(); it != kept->cend(); ++it) {
            if (hotkeys::normalized(it.value()) == normal)
                return commandNamed(owner, it.key());
        }
    }
    const plugin::Entry* entry = m_pluginHost->catalog().find(owner);
    return entry && entry->manifest ? tr("插件“%1”").arg(entry->manifest->name.pick(m_language)) : QString();
}

QString App::hotkeyTakenMessage(const QString& keys) const
{
    const QString who = hotkeyHolder(keys);
    return who.isEmpty() ? tr("“%1” 已被其他程序或系统占用，请换一个。").arg(keys)
                         : tr("“%1” 已用于%2，请换一个。").arg(keys, who);
}

void App::setPluginCommandKeys(const QString& id, const QHash<QString, QString>& commands)
{
    const auto had = m_pluginCommandKeys.constFind(id);
    if (had == m_pluginCommandKeys.cend() ? commands.isEmpty() : *had == commands)
        return;
    if (commands.isEmpty())
        m_pluginCommandKeys.remove(id);
    else
        m_pluginCommandKeys.insert(id, commands);
    // A copy of those keys recorded on the plugin's card says nothing more,
    // and kept, would be a second shortcut once the plugin's own is changed.
    bool dropped = false;
    for (PluginConfig& config : m_settings.plugins) {
        if (config.id != id)
            continue;
        dropped = config.hotkeys.removeIf([&](const std::pair<QString, QString>& h) {
            const QString own = hotkeys::normalized(commands.value(h.first));
            return !own.isEmpty() && own == hotkeys::normalized(h.second);
        }) > 0 || dropped;
    }
    if (dropped) {
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    }
    if (m_settingsEditor)
        m_settingsEditor->plugins()->setOwnShortcuts(m_pluginCommandKeys);
    applyCommandHotkeys();
}

void App::commandHotkey(const QString& keys)
{
    const auto pressed = std::ranges::find(m_commandHotkeys, keys, &Settings::CommandHotkey::keys);
    if (pressed == m_commandHotkeys.end() || !m_pluginHost || !m_launcher || !m_window)
        return;
    // A command that says what its shortcut runs (the screenshot's 开始截图):
    // that, at once, as Enter on its row, no search box in between (#647).
    if (const QString item = shortcutRuns(m_pluginHost->catalog(), pressed->plugin, pressed->command); !item.isEmpty()) {
        const QString link = u"winshun:plugin/%1/%2/%3"_s.arg(pressed->plugin, pressed->command, item);
        beginTrigger(TriggerSource::Hotkey, ::GetTickCount64());
        if (m_triggers)
            m_triggers->decided("command");
        m_launcher->performPluginLink(link);
        return;
    }
    const QString keyword = m_pluginHost->catalog().keywordsOf(pressed->plugin, pressed->command).value(0);
    if (keyword.isEmpty())
        return; // gone since it was registered: the next apply says so
    const QString typed = keyword + u' ';
    const std::uint64_t at = ::GetTickCount64();
    beginTrigger(TriggerSource::Hotkey, at);
    // Pressed again with its keyword still typed: it closes what it opened,
    // as the launcher's own shortcut does. Not a press made before the
    // window was there to be seen (seenBy, GitHub #111).
    if (launcherShown() && !clipboardInCharge() && m_window->isActive()
        && m_launcher->query().startsWith(typed, Qt::CaseInsensitive) && seenBy(m_launcherRevealedAt, at)) {
        hideLauncher();
        if (m_triggers)
            m_triggers->decided("hide");
        return;
    }
    // Translate's and the like: the words selected in the program in front
    // come along (GitHub #725). Read before the search box takes the front.
    const plugin::Command* command = commandOf(m_pluginHost->catalog(), pressed->plugin, pressed->command);
    DWORD front = 0;
    ::GetWindowThreadProcessId(::GetForegroundWindow(), &front);
    if (command && command->shortcutTakesSelection && front != ::GetCurrentProcessId()) {
        // With nothing selected, and in a program slow to answer Ctrl+C, the
        // box opens first; words that come later go into it if it still
        // stands as opened.
        const auto open = [self = QPointer<App>(this), typed, asked = ++m_selectionAsk,
                              opened = std::make_shared<bool>(false)](const QString& words) {
            if (!self || asked != self->m_selectionAsk) // a later press reads for itself
                return;
            if (!std::exchange(*opened, true)) {
                self->openCommand(typed, words);
            } else if (!words.isEmpty() && self->m_launcher->query() == typed
                && (self->launcherShown() || self->m_launcherReveal.pending())) {
                self->m_launcher->setQuery(typed + words);
                self->selectWords(typed, words);
            }
        };
        selection::run({{u"copy"_s, true}},
            [open](const mcp::ToolResult& result) { open(result.structured.value(u"text"_s).toString().simplified()); },
            [open] { open({}); });
        return;
    }
    openCommand(typed, {});
}

void App::openCommand(const QString& typed, const QString& words)
{
    if (!m_launcher || !m_window)
        return;
    if (clipboardInCharge())
        hideClipboard();
    if (m_triggers)
        m_triggers->decided("command", TriggerWindow::Launcher);
    showLauncher(typed + words);
    if (!words.isEmpty())
        selectWords(typed, words);
    if (!m_launcherReveal.pending())
        openingSeen(TriggerWindow::Launcher);
}

// The words that came with a command's shortcut selected, so that typing
// replaces them: backwards, and from the start, so that a long text does not
// scroll the keyword out of sight.
void App::selectWords(const QString& typed, const QString& words)
{
    emit m_launcher->selectionRequested(0, 0);
    emit m_launcher->selectionRequested(static_cast<int>(typed.size() + words.size()), static_cast<int>(typed.size()));
}

QVariantList App::entryHotkeyRows() const
{
    QVariantList rows;
    if (!m_clipStore || !m_clipStore->isOpen())
        return rows;
    std::vector<const Clip*> listed;
    for (const Clip& c : m_clipStore->clips()) {
        if (!c.hotkey.isEmpty() || c.id == m_entryHotkeyPending)
            listed.push_back(&c);
    }
    // In the order they were first copied: rows that stay put as entries are pasted.
    std::ranges::sort(listed, {}, &Clip::id);
    for (const Clip* c : listed) {
        const auto [title, detail] = entryLabel(*c);
        const QString error = m_entryHotkeyRefused.first == c->id ? m_entryHotkeyRefused.second
                                                                   : m_entryHotkeyErrors.value(c->id);
        rows.append(QVariantMap {{u"id"_s, c->id}, {u"title"_s, title}, {u"detail"_s, detail},
            {u"hotkey"_s, c->hotkey}, {u"error"_s, error}});
    }
    return rows;
}

void App::showEntryHotkeySettings(qint64 id)
{
    const Clip* clip = m_clipStore->isOpen() ? m_clipStore->clip(id) : nullptr;
    if (!clip)
        return;
    m_entryHotkeyPending = clip->hotkey.isEmpty() ? id : 0;
    m_entryHotkeyRefused = {};
    if (m_settingsEditor)
        m_settingsEditor->setClipboardEntryHotkeys(entryHotkeyRows());
    showSettings([id](QQuickWindow* window) {
        QMetaObject::invokeMethod(window, "showClipboardEntryHotkey", Q_ARG(QVariant, QVariant(id)));
    });
}

void App::setEntryHotkey(qint64 id, const QString& hotkey)
{
    const QString keys = hotkey.trimmed();
    const Clip* clip = m_clipStore->isOpen() ? m_clipStore->clip(id) : nullptr;
    if (!clip)
        return;
    m_entryHotkeyRefused = {};
    // Keys another entry has, or one of Win顺's own: refused, and said why beside it.
    if (const qint64 other = m_clipStore->hotkeyEntry(keys); other != 0 && other != id) {
        m_entryHotkeyRefused = {id, tr("%1 已用于“%2”，请换一个，或先去掉那一条的快捷键。")
                                        .arg(keys, entryLabel(*m_clipStore->clip(other)).first)};
    } else if (!keys.isEmpty()
        && (m_settings.globalHotkeys().contains(keys, Qt::CaseInsensitive)
            || std::ranges::any_of(m_commandHotkeys, [&](const Settings::CommandHotkey& h) {
                   return hotkeys::normalized(h.keys) == hotkeys::normalized(keys);
               })
            || std::ranges::any_of(m_favoriteHotkeys, [&](const FavoriteHotkey& f) {
                   return hotkeys::normalized(f.keys) == hotkeys::normalized(keys);
               }))) {
        m_entryHotkeyRefused = {id, tr("%1 已是 Win顺 自己的快捷键，请换一个。").arg(keys)};
    } else {
        if (keys.isEmpty() && m_entryHotkeyPending == id)
            m_entryHotkeyPending = 0;
        if (!keys.isEmpty())
            m_entryHotkeyPending = 0; // listed for its keys now
        m_clipStore->setHotkey(id, keys);
        m_clipboard->historyChanged(); // its row, its group (固定), and applyEntryHotkeys
    }
    if (m_settingsEditor)
        m_settingsEditor->setClipboardEntryHotkeys(entryHotkeyRows());
}

bool App::quickPasteSuspended() const
{
    if (m_clipboard->active())
        return true; // over the program in front too: its rows have the digits (KeyRouter)
    if (!QGuiApplication::focusWindow())
        return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
    return pid == ::GetCurrentProcessId();
}

void App::applyTaskbar(bool initial)
{
    // As Win+V (applyClipboard): Explorer gives Win+S up, or takes it back,
    // when it next starts.
    m_winSRegistryFailed = !winv::reconcile(L'S', m_settings.taskbarWinS, winKeyOrigin(initial));
    applyTaskbarHotkeys();

    applyTypeToSearch();
    applySearchBox();
}

void App::previewForProgram(HWND owner, const QString& path)
{
    m_externalPreview = true;
    applyQuickLook();
    m_quickLook->previewFile(owner, path);
}

void App::holdPreviewKeys(unsigned keys)
{
    if (!m_messages)
        return;
    const struct {
        int id;
        unsigned when;
        UINT modifiers;
        UINT vk;
    } holds[] {
        {kPreviewHotkeyId, QuickLook::HoldEscape, 0, VK_ESCAPE},
        {kPreviewHotkeyId + 1, QuickLook::HoldFileKeys, 0, VK_DELETE},
        {kPreviewHotkeyId + 2, QuickLook::HoldFileKeys, 0, VK_F2},
        {kPreviewHotkeyId + 3, QuickLook::HoldCopy, MOD_CONTROL, 'C'},
    };
    // RegisterHotKey itself, not plainkeys: those are relayed past programs
    // run as administrator, and listening for that starts anew at each change.
    for (const auto& hold : holds) {
        ::UnregisterHotKey(m_messages->hwnd(), hold.id);
        if (keys & hold.when)
            ::RegisterHotKey(m_messages->hwnd(), hold.id, hold.modifiers | MOD_NOREPEAT, hold.vk);
    }
}

// 空格预览 (GitHub #637): there while the setting is on, or once another
// program has asked for a preview. Its window is made the first time it is
// wanted.
void App::applyQuickLook()
{
    if (!m_settings.spacePreview && !m_externalPreview) {
        if (m_quickLook) {
            m_quickLook->close();
            delete m_quickLook->preview()->window(); // before what it shows goes
            m_quickLook.reset();
            m_quickLookFrame.reset();
        }
        return;
    }
    if (m_quickLook) {
        m_quickLook->setSkipped(m_settings.spacePreviewFolders, m_settings.spacePreviewSkipTypes);
        return;
    }
    m_quickLook = std::make_unique<QuickLook>(statePath());
    m_quickLook->setSkipped(m_settings.spacePreviewFolders, m_settings.spacePreviewSkipTypes);
    FilePreview* preview = m_quickLook->preview();
    preview->setWindowFactory([this] { return createQuickLookWindow(); });
    preview->setDark(isDarkMode());
    preview->setTextExtensions(m_settings.contentExtensions);
    connect(m_quickLook.get(), &QuickLook::stateChanged, this, &App::tellTypingPreview);
    connect(m_quickLook.get(), &QuickLook::heldKeysChanged, this, &App::holdPreviewKeys);
    connect(m_quickLook.get(), &QuickLook::openRequested, this, [](const QString& path) { shell::open(path); });
    // Queued: turning it off deletes the object that asks.
    connect(m_quickLook.get(), &QuickLook::turnOffRequested, this, &App::turnOffSpacePreview, Qt::QueuedConnection);
}

void App::tellTypingPreview()
{
    // Another program's preview is not the hook's: its keys are hotkeys.
    const QuickLook* look = m_quickLook && !m_quickLook->external() ? m_quickLook.get() : nullptr;
    if (m_typing)
        m_typing->setPreview(look && look->isShowing(), look && look->hasTextPicked(), look && look->holdsFile());
}

// 关掉空格预览, pressed under a preview.
void App::turnOffSpacePreview()
{
    m_settings.spacePreview = false;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
    if (m_backup)
        m_backup->soon();
    applyTypeToSearch();
    if (m_messages && m_messages->trayVisible())
        m_messages->showNotification(tr("空格预览已关掉"), tr("想要时在 设置 › 系统整合 › 文件管理器 里重新打开。"));
}

void App::applyTypeToSearch()
{
    applyQuickLook();
    const TypeToSearch::Surfaces wanted {.startMenu = m_settings.taskbarStartTyping,
        .explorer = m_settings.explorerTyping,
        .opus = m_settings.opusTyping,
        .oneCommander = m_settings.oneCommanderTyping,
        .arke = m_settings.arkeTyping,
        .desktop = m_settings.desktopTyping,
        .pasteFile = m_settings.pasteFileEnabled && m_settings.pasteFileCtrlV,
        .preview = m_settings.spacePreview,
        .dialog = m_settings.dialogBar && m_settings.dialogTyping};
    if (m_typing && m_typing->surfaces() == wanted)
        return;
    m_typing.reset();
    if (wanted == TypeToSearch::Surfaces {})
        return;
    // Called on its thread: hop to the GUI thread.
    TypeToSearch::Callbacks callbacks;
    callbacks.typed = [this] { QMetaObject::invokeMethod(this, &App::startMenuTyped, Qt::QueuedConnection); };
    callbacks.typedInStart = [this](TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(this, [this, request] { startTyped(request); }, Qt::QueuedConnection);
    };
    callbacks.typedInExplorer = [this](HWND root, HWND tab, unsigned vk, TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(
            this,
            [this, root, tab, vk, request] {
                qInfo().noquote() << u"Explorer typing: key 0x%1 in window 0x%2"_s.arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(reinterpret_cast<quintptr>(root), 0, 16);
                folderTyped(root, tab, TypingIn::Explorer, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.typedInOpus = [this](HWND root, HWND tab, unsigned vk, TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(
            this,
            [this, root, tab, vk, request] {
                qInfo().noquote() << u"Opus typing: key 0x%1 in window 0x%2, tab 0x%3"_s
                                         .arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(reinterpret_cast<quintptr>(root), 0, 16)
                                         .arg(reinterpret_cast<quintptr>(tab), 0, 16);
                folderTyped(root, tab, TypingIn::Opus, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.typedInPane = [this](TypeToSearch::Pane pane, HWND root, unsigned vk, TypeToSearch::RequestId request) {
        const auto in = pane == TypeToSearch::Pane::Arke ? TypingIn::Arke : TypingIn::OneCommander;
        QMetaObject::invokeMethod(
            this,
            [this, root, in, vk, request] {
                qInfo().noquote() << u"%1 typing: key 0x%2 in window 0x%3"_s.arg(typingManager(in))
                                         .arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(reinterpret_cast<quintptr>(root), 0, 16);
                folderTyped(root, root, in, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.typedOnDesktop = [this](HWND desktop, HWND focus, bool attached, unsigned vk, TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(
            this,
            [this, desktop, focus, attached, vk, request] {
                qInfo().noquote() << u"Desktop typing: key 0x%1%2"_s.arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(attached ? u" (desktop-attached)"_s : QString());
                desktopTyped(desktop, focus, attached, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.typedInDialog = [this](HWND dialog, unsigned vk, TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(
            this,
            [this, dialog, vk, request] {
                qInfo().noquote() << u"Dialog typing: key 0x%1 in window 0x%2"_s.arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(reinterpret_cast<quintptr>(dialog), 0, 16);
                dialogTyped(dialog, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.pastedInto = [this](HWND view) {
        QMetaObject::invokeMethod(this, [this, view] { pasteAsFile(view); }, Qt::QueuedConnection);
    };
    callbacks.preview = [this](spacepreview::Act act, HWND root, HWND tab, unsigned vk) {
        QMetaObject::invokeMethod(this, [this, act, root, tab, vk] {
            if (m_quickLook)
                m_quickLook->key(act, root, tab, vk);
        }, Qt::QueuedConnection);
    };
    // The keys held for a launcher whose keys are routed to it (GitHub
    // #203): into it as the router's would go, ahead of those, which come
    // after them from the router's thread. Gone meanwhile: to no one.
    callbacks.handedOver = [this](std::vector<KeyRouter::Key> keys) {
        QMetaObject::invokeMethod(this, [this, keys = std::move(keys)] {
            for (const KeyRouter::Key& key : keys)
                launcherRoutedKey(key);
        }, Qt::QueuedConnection);
    };
    m_typing = std::make_unique<TypeToSearch>(wanted, std::move(callbacks));
    m_typing->setRouted(TypeToSearch::Router::Launcher, launcherRouted());
    m_typing->setRouted(TypeToSearch::Router::Clipboard, m_keyRouter != nullptr);
    m_typing->setRouted(TypeToSearch::Router::FolderMenu, m_folderMenu && m_folderMenu->isOpen());
    tellTypingDialog();
    tellTypingPreview();
}

// Typed in the file list of the dialog the bar is under (TypeToSearch, GitHub
// #686): into the bar, the keys following once it has the keyboard.
void App::dialogTyped(HWND dialog, std::uint64_t request)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    const bool started = m_dialogBar && m_settings.dialogTyping && ::GetForegroundWindow() == dialog
        && m_dialogBar->startTyping(dialog, [this, request](bool ready) {
               if (!m_typing || !m_typing->pending(request))
                   return;
               if (ready)
                   m_typing->deliver();
               else
                   m_typing->giveBack(request);
           });
    if (!started) {
        qInfo() << "Dialog typing: the search bar cannot take it; the keys go back to the dialog";
        m_typing->giveBack(request);
    }
}

// The hook: the dialog whose file list takes typing now.
void App::tellTypingDialog()
{
    if (m_typing)
        m_typing->setDialog(m_dialogBar ? m_dialogBar->typingDialog() : nullptr);
}

void App::pasteAsFile(HWND view)
{
    const std::wstring stub =
        QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + u"/WinShunSearch.exe"_s).toStdWString();
    // The window as a number (main.cpp's --paste-file-in); what it says, it takes from Windows.
    const std::wstring args = L"--paste-file-in " + std::to_wstring(reinterpret_cast<std::uintptr_t>(view));
    if (!shell::startUnelevated(stub, args).valid())
        qWarning() << "Paste as file: WinShunSearch.exe did not start, error" << ::GetLastError();
}

// For the settings page: empty while the box is on the taskbar.
static QString searchBoxHiddenName(taskbar::SearchBox::Hidden why)
{
    static const char* const names[] = {"", "pending", "notaskbar", "unreadable", "offscreen", "vertical", "noroom"};
    return QString::fromLatin1(names[static_cast<int>(why)]);
}

static QString searchBoxFormName(std::optional<taskbar::Form> form)
{
    if (!form)
        return {};
    static const char* const names[] = {"box", "label", "icon"};
    return QString::fromLatin1(names[static_cast<int>(*form)]);
}

void App::applySearchBox()
{
    const bool wanted = m_settings.taskbarSearchBox && taskbar::SearchBox::supported();
    if (wanted && !m_searchBox) {
        // Called on the box's thread: over to the GUI thread.
        taskbar::SearchBox::Callbacks callbacks;
        callbacks.pressed = [this](const taskbar::SearchBox::Press& press) {
            QMetaObject::invokeMethod(this, [this, press] { searchBoxPressed(press); }, Qt::QueuedConnection);
        };
        callbacks.dragged = [this](int anchor, int at) {
            QMetaObject::invokeMethod(this, [this, anchor, at] {
                if (m_launcher->inTaskbarBox())
                    emit m_launcher->selectionRequested(anchor, at);
            }, Qt::QueuedConnection);
        };
        callbacks.shownChanged = [this](taskbar::SearchBox::Hidden why) {
            QMetaObject::invokeMethod(this, [this, why] { setSearchBoxShown(why); }, Qt::QueuedConnection);
        };
        callbacks.caretMoved = [this] {
            QMetaObject::invokeMethod(this, [this] {
                if (m_launcher->inTaskbarBox())
                    QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle);
            }, Qt::QueuedConnection);
        };
        callbacks.formChanged = [this](std::optional<taskbar::Form> form) {
            QMetaObject::invokeMethod(this, [this, form] { setSearchBoxForm(form); }, Qt::QueuedConnection);
        };
        callbacks.classicChanged = [this](bool classic) {
            QMetaObject::invokeMethod(this, [this, classic] { setClassicTaskbar(classic); }, Qt::QueuedConnection);
        };
        m_searchBox = std::make_unique<taskbar::SearchBox>(std::move(callbacks), taskbar::SearchBox::Look {});
        // Until the box has measured it (classicChanged).
        m_classicTaskbar = taskbar::classicTaskList(::FindWindowW(L"Shell_TrayWnd", nullptr)) != nullptr;
        if (m_settingsEditor)
            m_settingsEditor->setClassicTaskbar(m_classicTaskbar);
        setSearchBoxShown(taskbar::SearchBox::Hidden::Pending);
        setSearchBoxForm(std::nullopt);
        updateSearchBoxLook();
    } else if (!wanted && m_searchBox) {
        if (m_launcher->inTaskbarBox())
            hideLauncher();
        m_searchBox.reset();
        setSearchBoxShown(taskbar::SearchBox::Hidden::Pending);
        setSearchBoxForm(std::nullopt);
    }
}

void App::setClassicTaskbar(bool classic)
{
    if (m_classicTaskbar == classic)
        return;
    m_classicTaskbar = classic;
    if (m_settingsEditor)
        m_settingsEditor->setClassicTaskbar(classic);
}

void App::setSearchBoxShown(taskbar::SearchBox::Hidden why)
{
    using Hidden = taskbar::SearchBox::Hidden;
    if (!m_searchBox)
        why = Hidden::Pending; // a late word from a box gone since
    const bool shown = why == Hidden::None;
    m_searchBoxShown = shown;
    m_searchBoxHidden = why;
    if (m_settingsEditor)
        m_settingsEditor->setSearchBoxShown(searchBoxHiddenName(why));
    if (!shown && m_launcher->inTaskbarBox())
        hideLauncher(); // what is typed there would be out of sight
}

void App::setSearchBoxForm(std::optional<taskbar::Form> form)
{
    if (!m_searchBox)
        form.reset(); // a late word from a box gone since
    m_searchBoxForm = form;
    if (m_settingsEditor)
        m_settingsEditor->setSearchBoxForm(searchBoxFormName(form));
    const bool wide = form == taskbar::Form::Box;
    // Narrowed under what is being typed (the taskbar filled up): on in the
    // launcher's own field, the box looking open. Not back the other way
    // while it is open, under the user's hands.
    if (wide || !m_searchBox || !m_launcher->inTaskbarBox() || m_launcherClosing)
        return;
    m_launcher->setInTaskbarBox(false);
    m_searchBox->setText({.active = true});
    updateSearchBoxLook();
}

void App::updateSearchBoxLook()
{
    if (!m_searchBox)
        return;
    const QColor accent = SystemTheme::accentColor();
    taskbar::SearchBox::Look look;
    look.name = tr("Win顺 搜索").toStdWString();
    // One short line, typing there or not: the launcher's tabs say what it
    // searches (the scope's words here changed with it, a fade each time).
    look.placeholder = tr("想搜索什么…").toStdWString();
    look.label = tr("搜索").toStdWString();
    look.accent = RGB(accent.red(), accent.green(), accent.blue());
    // A 界面风格 that marks its search field in colours of its own (a caret
    // colour: brand, tactile) marks the box so too, its caret and selection;
    // otherwise (fluent) the box keeps the accent at the taskbar's light or
    // dark alpha, as Windows' own box.
    const QColor caret = SystemTheme::nativeColor("caret", Qt::transparent);
    look.caret = caret.rgba();
    look.selection = caret.alpha() ? SystemTheme::nativeColor("textSelection", Qt::transparent).rgba() : 0;
    // Its fill, edge and corner as the style's search field, where it has its own (brand, tactile).
    look.fill = SystemTheme::nativeColor("searchBoxFill", Qt::transparent).rgba();
    look.edge = SystemTheme::nativeColor("searchBoxEdge", Qt::transparent).rgba();
    look.radius = SystemTheme::nativeReal("searchBoxRadius", -1);
    look.styleDark = SystemTheme::nativeLook().value(u"dark"_s).toBool();
    look.monoIcon = m_settings.taskbarIcon == u"mono";
    look.roundedCorners = win::roundedCorners();
    using Style = taskbar::SearchBox::Style;
    look.style = m_settings.taskbarSearchBoxStyle == u"icon" ? Style::Icon
        : m_settings.taskbarSearchBoxStyle == u"label"       ? Style::Label
                                                             : Style::Box;
    look.side = m_settings.taskbarSearchBoxSide == u"tray" ? taskbar::Side::Tray : taskbar::Side::Auto;
    m_searchBox->setLook(std::move(look));
}

void App::searchBoxPressed(const taskbar::SearchBox::Press& press)
{
    if (!m_window || !m_searchBox)
        return;
    // Pinned, a window of its own (not over the box, see showLauncher): the
    // box opens and closes it as double Ctrl does. In front a moment ago
    // (the press took the focus from it): hidden; else to the front.
    if (m_launcher->pinned() && launcherShown() && !m_launcherOverBox) {
        const bool wasInFront = m_window->isActive()
            || (m_pinnedLostToBox.isValid() && m_pinnedLostToBox.elapsed() < 500);
        m_pinnedLostToBox.invalidate();
        if (wasInFront)
            hideLauncher();
        else
            showLauncherInBox();
        return;
    }
    if (!launcherShown() || !m_launcherOverBox) {
        showLauncherInBox();
        return;
    }
    if (!m_launcher->inTaskbarBox()) { // its label or icon alone: a button, pressed again
        hideLauncher();
        return;
    }
    // Open over it already: the press took the keyboard (see m_boxPressGrace).
    // Back to the launcher, the caret where the box was pressed.
    m_boxPressGrace.stop();
    if (win::bringToFront(m_window) == win::Front::Refused)
        watchStrandedLauncher();
    m_window->requestActivate();
    if (press.at)
        emit m_launcher->caretRequested(*press.at, press.word);
}

void App::showLauncherInBox()
{
    const std::optional<RECT> box = m_searchBox ? m_searchBox->rect() : std::nullopt;
    if (!box) {
        showLauncher({}, taskbar::locate(false));
        return;
    }
    showLauncher({}, taskbar::locateAt({(box->left + box->right) / 2, box->top}), true);
}

void App::mirrorField(
    const QString& text, int cursor, int selectionStart, int selectionEnd, const QString& composition)
{
    m_fieldShown.active = true;
    m_fieldShown.text = text.toStdWString();
    m_fieldShown.cursor = cursor;
    m_fieldShown.selectionStart = selectionStart;
    m_fieldShown.selectionEnd = selectionEnd;
    m_fieldShown.composition = composition.toStdWString();
    if (m_searchBox && m_launcher->inTaskbarBox() && !m_launcherClosing) // closing: the box is idle already
        m_searchBox->setText(m_fieldShown);
}

std::optional<QRectF> App::boxCaretInField() const
{
    const std::optional<RECT> caret = m_searchBox ? m_searchBox->caret() : std::nullopt;
    if (!caret || !m_window || !m_searchField)
        return std::nullopt;
    // Physical pixels on the screen to the window's logical ones, then the field's.
    POINT origin {};
    ::ClientToScreen(reinterpret_cast<HWND>(m_window->winId()), &origin);
    const qreal scale = m_window->devicePixelRatio();
    const QPointF inWindow((caret->left - origin.x) / scale, (caret->top - origin.y) / scale);
    return QRectF(m_searchField->mapFromScene(inWindow), QSizeF(1, (caret->bottom - caret->top) / scale));
}

void App::startMenuTyped()
{
    // Over the taskbar, where the Start menu was (showing it closes the
    // Start menu, see win::bringToFront), over Win顺's box if it is there;
    // the keys follow once it is ready for them.
    beginHandoff(u"start"_s);
    if (m_searchBoxShown)
        showLauncherInBox();
    else
        showLauncher({}, taskbar::locate(false));
    deliverTyping(); // pinned and up already: it may be now
}

// Typed in the Start menu: the launcher, unless a text box of the menu's own
// has the keyboard (a pinned folder's or a tile group's name being changed),
// which keeps its keys. Asked off the GUI thread: the menu's answer may wait.
void App::startTyped(std::uint64_t request)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    m_typingWorker->post([this, request] {
        const DWORD process = folderview::startMenuTextFocus();
        // Not the program's behind, should UI Automation still name its box.
        const bool own = process && foreground::isSearchHost(foreground::programOfProcess(process));
        QMetaObject::invokeMethod(
            this,
            [this, request, own] {
                if (!m_typing || !m_typing->pending(request))
                    return;
                if (own) {
                    qInfo() << "Start typing: a text box of the Start menu's has the keyboard; the keys go back to it";
                    m_typing->giveBack(request, true);
                    return;
                }
                startMenuTyped();
            },
            Qt::QueuedConnection);
    });
}

void App::beginHandoff(const QString& surface)
{
    if (m_deliverTyping)
        m_handoff.outcome = u"replaced"_s; // asked for again before the keys went
    endHandoff(); // the last one's, should its watch still be on
    m_deliverTyping = true;
    m_handoff = {.surface = surface, .asked = std::chrono::steady_clock::now()};
}

void App::deliverTyping()
{
    using Clock = std::chrono::steady_clock;
    using std::chrono::milliseconds;
    if (!m_deliverTyping)
        return;
    if (!m_typing || !m_window) { // gone meanwhile: nothing left to wait for
        m_typingCap.stop();
        m_deliverTyping = false;
        m_handoff.outcome = u"gone"_s;
        endHandoff();
        return;
    }
    // Ready as a user's typing would find it (searchtyping::handoff): active,
    // its field Qt's focus object (the one with the window's input method
    // context), its first frame on the screen. In front too, which the hook
    // waits for as it types (GitHub #66).
    const Clock::time_point now = Clock::now();
    const HWND window = reinterpret_cast<HWND>(m_window->winId());
    const QObject* focus = QGuiApplication::focusObject();
    const searchtyping::LauncherState state {
        .active = m_window->isActive(),
        .fieldFocused = focus && (focus == m_searchField || focus->objectName() == u"panelSearchField"),
        // Drawn and kept from view for the rows of these very keys (TypedRows): as revealed.
        .revealed = m_window->isVisible() && !m_launcherReveal.pending() && !m_prewarming.load()
            && (!isCloaked(window) || m_typedRows == TypedRows::Awaited),
        .preparing = m_launcherOpening,
        .routed = launcherRouted(),
    };
    const auto note = [now](Clock::time_point& at, bool came) {
        if (came && at == Clock::time_point {})
            at = now;
    };
    note(m_handoff.active, state.active);
    note(m_handoff.focused, state.active && state.fieldFocused);
    note(m_handoff.revealed, state.revealed);
    note(m_handoff.routed, state.routed);
    // Since it took typing: active, or (refused the front) its keys routed to it.
    const Clock::time_point took = state.routed ? m_handoff.routed : m_handoff.active;
    const bool wasActive = took != Clock::time_point {};
    std::optional<unsigned> sinceActive;
    if (wasActive)
        sinceActive = static_cast<unsigned>(std::chrono::duration_cast<milliseconds>(now - took).count());
    const searchtyping::Handoff handoff = searchtyping::handoff(state, sinceActive);
    if (handoff == searchtyping::Handoff::Wait) {
        // Never active: the hook's hold has dropped the keys by then.
        const Clock::time_point until
            = wasActive ? took + milliseconds(searchtyping::kHandoffCapMs)
                        : m_handoff.asked + milliseconds(searchtyping::kWaitForLauncherMs);
        if (!wasActive && now >= until) {
            m_deliverTyping = false;
            m_handoff.outcome = u"never-active"_s;
            endHandoff();
            return;
        }
        m_typingCap.start(std::max(1, static_cast<int>(std::chrono::ceil<milliseconds>(until - now).count())));
        return;
    }
    m_typingCap.stop();
    m_deliverTyping = false;
    m_handoff.delivered = now;
    m_handoff.outcome = state.routed ? u"routed"_s : handoff == searchtyping::Handoff::Deliver ? u"ready"_s : u"cap"_s;
    QStringList missing;
    if (!state.active)
        missing << u"active"_s;
    if (!state.fieldFocused)
        missing << u"focused"_s;
    if (!state.revealed)
        missing << u"revealed"_s;
    m_handoff.missing = missing.join(u',');
    m_handoff.inFront = ::GetForegroundWindow() == window;
    // Routed, the keys go as the layout of the window in front types them.
    m_handoff.layout = static_cast<quint32>(reinterpret_cast<quintptr>(::GetKeyboardLayout(
        state.routed ? ::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr) : 0)));
    if (state.routed) {
        // Refused the front, its keys come through its router: the keys held
        // go to it as they are, never typed again (refused too, GitHub #203).
        // No input method composes them, nor the ones after (KeyRouter).
        m_typing->handOver();
    } else {
        applyLettersOnOpen(/*forceRecheck=*/true); // ahead of the keys, including any async TSF reset during reveal wait
        m_typing->deliver();
    }
    m_keysWatch->start(window);
    m_handoffWatch.start();
}

void App::endHandoff()
{
    using Clock = std::chrono::steady_clock;
    m_handoffWatch.stop();
    const LauncherKeysWatch::Seen seen = m_keysWatch ? m_keysWatch->stop() : LauncherKeysWatch::Seen {};
    if (m_handoff.surface.isEmpty())
        return;
    // From the first key of the hold (the hook's), unless that is a later
    // hold's already; -1: did not come.
    const TypeToSearch::Timing timing = m_typing ? m_typing->timing() : TypeToSearch::Timing {};
    const bool sameHold = timing.firstKey != Clock::time_point {} && timing.firstKey <= m_handoff.asked;
    const Clock::time_point from = sameHold ? timing.firstKey : m_handoff.asked;
    const auto ms = [from](Clock::time_point at) {
        return at == Clock::time_point {} ? -1
                                          : static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(at - from).count());
    };
    const InputMethodInfo inputMethod = activeInputMethod(); // TSF's, off the keys' way (a moment after)
    const quint32 layout = m_handoff.layout ? m_handoff.layout : static_cast<quint32>(inputMethod.layout);
    QJsonObject details {
        {u"surface"_s, m_handoff.surface},
        {u"outcome"_s, m_handoff.outcome},
        {u"missing"_s, m_handoff.missing},
        {u"inFront"_s, m_handoff.inFront},
        {u"presses"_s, sameHold && timing.sent != Clock::time_point {} ? timing.presses : -1},
        {u"hkl"_s, u"0x%1"_s.arg(layout, 8, 16, u'0')},
        {u"tip"_s, QString::fromStdWString(inputMethod.service)},
        {u"tipName"_s, QString::fromStdWString(inputMethod.name)},
        {u"askedMs"_s, ms(m_handoff.asked)},
        {u"activeMs"_s, ms(m_handoff.active)},
        {u"focusedMs"_s, ms(m_handoff.focused)},
        {u"revealedMs"_s, ms(m_handoff.revealed)},
        {u"routedMs"_s, ms(m_handoff.routed)},
        {u"deliveredMs"_s, ms(m_handoff.delivered)},
        {u"sentMs"_s, ms(sameHold ? timing.sent : Clock::time_point {})},
        {u"keyMs"_s, ms(seen.key)},
        {u"imeTook"_s, seen.imeTook},
        {u"keyDowns"_s, seen.keys},
        {u"compositionMs"_s, ms(seen.composition)},
        {u"candidatesMs"_s, ms(seen.candidates)},
        {u"preeditMs"_s, ms(seen.preedit)},
        {u"textMs"_s, ms(seen.text)},
        {u"drawnMs"_s, ms(seen.drawn)},
    };
    if (!m_handoff.placed.isEmpty())
        details.insert(u"placed"_s, m_handoff.placed);
    if (!m_handoff.front.isEmpty())
        details.insert(u"front"_s, m_handoff.front);
    m_handoff = {};
    diagnostics::record(u"typing-handoff"_s, details);
}

void App::armLettersOnOpen()
{
    m_lettersSettleTimer.stop();
    m_lettersGuardStep = 0;
    m_lettersGuardRetries = 0;
    if (!m_settings.englishOnOpen) {
        m_lettersPending = false;
        m_lettersGuard = false;
        return;
    }
    win::prepareTextInput();
    m_lettersPending = true;
    m_lettersGuard = true;
    const auto schedule = win::lettersSettleSchedule(m_lettersFirstActivation);
    if (!schedule.empty())
        m_lettersSettleTimer.start(schedule.front());
}

void App::disarmLettersGuard()
{
    m_lettersGuard = false;
    m_lettersSettleTimer.stop();
}

void App::lettersOnOpen()
{
    applyLettersOnOpen(false);
}

void App::recheckLettersOnOpen()
{
    applyLettersOnOpen(true);
}

void App::advanceLettersGuard()
{
    if (!m_lettersGuard)
        return;
    applyLettersOnOpen(true);
    if (!m_lettersGuard)
        return;
    const auto schedule = win::lettersSettleSchedule(m_lettersFirstActivation);
    ++m_lettersGuardStep;
    if (static_cast<std::size_t>(m_lettersGuardStep) < schedule.size()) {
        m_lettersSettleTimer.start(schedule[static_cast<std::size_t>(m_lettersGuardStep)]);
    } else {
        m_lettersFirstActivation = false;
        disarmLettersGuard();
    }
}

// Once an opening, when its field (the box's or the panel's) has the focus:
// Qt has given the window its input method context by then. A brief settle
// guard also catches cold-boot async TSF initialization pushing Chinese back
// before any user key arrives; any fresh key press (including Shift) disarms
// the guard immediately so switching back to Chinese in the box is never
// undone. Only Win顺's own context (this thread's): the program it came from
// keeps its input method as it was.
void App::applyLettersOnOpen(bool forceRecheck)
{
    if ((!m_lettersPending && (!forceRecheck || !m_lettersGuard)) || !m_window || !m_window->isActive())
        return;
    const QObject* focus = QGuiApplication::focusObject();
    if (!focus || (focus != m_searchField && focus->objectName() != u"panelSearchField"))
        return;
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (!m_lettersPending) {
        if (m_lettersGuardRetries >= win::kMaxLettersGuardRetries || !win::inputModeNeedsLetters(hwnd))
            return;
    }
    QScopedValueRollback switching(m_switchingLetters, true);
    const win::LettersSwitch done = win::switchToLetters(hwnd);
    if (!done.context)
        return; // none yet: when it has one
    const bool wasPending = std::exchange(m_lettersPending, false);
    if (!wasPending)
        ++m_lettersGuardRetries;
    m_lettersSwitch = win::mergeLettersSwitch(m_lettersSwitch, done);
    if (!done.changed)
        return;
    qInfo().noquote() << u"Input method to English on opening%1: open %2 -> %3, conversion 0x%4 -> 0x%5"_s
                             .arg(wasPending ? QString() : u" (settle guard)"_s)
                             .arg(int(done.before.open))
                             .arg(int(done.after.open))
                             .arg(done.before.conversion, 0, 16)
                             .arg(done.after.conversion, 0, 16);
}

void App::restoreLauncherInputMode()
{
    if (!m_lettersPending)
        m_lettersFirstActivation = false;
    m_lettersPending = false;
    disarmLettersGuard();
    win::restoreInputMode(std::exchange(m_lettersSwitch, {}));
}

// Any thread with COM: the folder 360文件夹's tab shows (folderview::Hit::hosted).
std::optional<QString> App::hostedPlace(HWND frame, HWND control) const
{
    QElapsedTimer clock;
    clock.start();
    const hostedexplorer::Shown shown = hostedexplorer::shown(frame, control);
    const std::shared_ptr<FileIndex> index = m_index ? m_index->index() : nullptr;
    const std::optional<QString> place = hostedexplorer::place(shown, index.get());
    qInfo().noquote() << u"360文件夹: %1 names listed, folder %2, %3 ms"_s.arg(shown.names.size())
                             .arg(place ? (place->isEmpty() ? u"(the whole PC)"_s : u"known"_s) : u"not told"_s)
                             .arg(clock.elapsed());
    return place;
}

QString App::typingManager(TypingIn in)
{
    switch (in) {
    case TypingIn::Explorer: return u"explorer"_s;
    case TypingIn::Opus: return u"dopus"_s;
    case TypingIn::OneCommander: return u"onecommander"_s;
    case TypingIn::Arke: return u"arke"_s;
    }
    Q_UNREACHABLE();
}

void App::folderTyped(HWND root, HWND tab, TypingIn in, std::uint64_t request)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    // Explorer's COM, Opus's DOpusRT query and UI Automation in OneCommander or Arke
    // can wait on the file manager: on a worker of its own, never the GUI
    // thread. The hook holds keys meanwhile.
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    m_typingWorker->post([this, root, tab, in, request] {
        QElapsedTimer clock;
        clock.start();
        // Opus's tab without a folder on disk (This PC, a library, FTP): known
        // all the same, and searched as the whole PC (GitHub #82); so is
        // OneCommander's pane. Arke requires a real folder and a matching list.
        // 360文件夹's tab: told by what it shows
        // (hostedexplorer::place).
        std::optional<std::wstring> place;
        RECT list {};
        bool notFileList = false;
        if (in == TypingIn::OneCommander || in == TypingIn::Arke) {
            // What has its keyboard first: typed in its sidebar or on a
            // toolbar, the keys are its (and the next ones, TypeToSearch).
            const auto typing = in == TypingIn::Arke ? filemanager::arkeTyping(root) : filemanager::oneCommanderTyping(root);
            if (typing) {
                place = typing->folder;
                list = typing->list;
            } else {
                notFileList = true;
            }
        } else if (in == TypingIn::Opus) {
            place = filemanager::opusPlace(tab);
        } else if (folderview::classifyWindow(root).hosted) {
            if (const std::optional<QString> hosted = hostedPlace(root, tab))
                place = hosted->toStdWString();
        } else {
            place = filemanager::explorerPlace(tab);
        }
        const QString folder = QString::fromStdWString(place.value_or({}));
        const bool known = place.has_value(); // with no folder: This PC and the like, the whole PC is searched (#82, #329)
        qInfo().noquote() << typingManager(in) << "typing:"
                          << (notFileList ? u"not in a file list, %1 ms"_s.arg(clock.elapsed())
                                          : u"folder \"%1\"%2 %3 ms"_s.arg(folder, known ? QString() : u" (none)"_s).arg(clock.elapsed()));
        QMetaObject::invokeMethod(
            this,
            [this, root, tab, in, request, known, folder, list, notFileList] {
                typingFolderKnown(root, tab, in, request, known, folder, list, notFileList);
            },
            Qt::QueuedConnection);
    });
}

// Typed on the desktop (GitHub #314): the launcher as its hotkey opens it,
// nothing before the words, which follow once it is ready for them. On the
// native shell desktop (`!attached`) this runs with zero delay; on a third-party
// window anchored to the desktop layer (`attached`: desktop organizer canvas or
// fence), UIA is checked off the GUI thread first so typing inside a rename
// field, search box or desktop sticky note gets its keys back.
void App::desktopTyped(HWND desktop, HWND focus, bool attached, std::uint64_t request)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    if (!m_settings.desktopTyping || !m_window || ::GetForegroundWindow() != desktop) {
        qInfo() << "Desktop typing: the desktop is no longer in front; the keys go back to it";
        m_typing->giveBack(request);
        return;
    }
    if (!attached) {
        beginHandoff(u"desktop"_s);
        showLauncher();
        deliverTyping(); // pinned and up already: it may be now
        return;
    }
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    m_typingWorker->post([this, desktop, focus, request] {
        QElapsedTimer clock;
        clock.start();
        const bool allowed = folderview::desktopFocusAllowsTyping(desktop, focus);
        qInfo().noquote() << u"Desktop typing (attached): %1 %2 ms"_s
                                 .arg(allowed ? u"allowed"_s : u"text/menu focused, giving back"_s)
                                 .arg(clock.elapsed());
        QMetaObject::invokeMethod(
            this,
            [this, desktop, request, allowed] {
                if (!m_typing || !m_typing->pending(request))
                    return;
                if (!allowed || !m_settings.desktopTyping || !m_window || ::GetForegroundWindow() != desktop) {
                    m_typing->giveBack(request, !allowed);
                    return;
                }
                beginHandoff(u"desktop"_s);
                showLauncher();
                deliverTyping();
            },
            Qt::QueuedConnection);
    });
}

void App::typingFolderKnown(HWND root, HWND tab, TypingIn in, std::uint64_t request, bool known, const QString& folder,
    const RECT& list, bool notFileList)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    // Neither a folder on disk nor a place to search the whole PC from (the
    // Recycle Bin, a search's results, the Control Panel): the keys were
    // Explorer's after all, which jumps by them as it would have. This PC,
    // Home and Quick access (and in Opus any tab without a folder) are
    // `known` with no folder: the whole PC is searched (GitHub #82, #329).
    const auto explorerTab = [root]() -> HWND {
        GUITHREADINFO focus {sizeof focus};
        const bool items = ::GetGUIThreadInfo(::GetWindowThreadProcessId(root, nullptr), &focus)
            && searchtyping::focusOf(static_cast<unsigned>(focus.flags), true) == searchtyping::Focus::ItemsView;
        return items ? folderview::classify(focus.hwndFocus, {}).tab : nullptr;
    };
    // The single-HWND managers were checked just now by folderTyped.
    const bool pane = in == TypingIn::OneCommander || in == TypingIn::Arke;
    const bool sameFocus = ::GetForegroundWindow() == root
        && (pane ? root : in == TypingIn::Opus ? folderview::opusTypingView(root) : explorerTab()) == tab;
    const bool on = in == TypingIn::Arke ? m_settings.arkeTyping
        : in == TypingIn::OneCommander ? m_settings.oneCommanderTyping
        : in == TypingIn::Opus                   ? m_settings.opusTyping
                                                 : m_settings.explorerTyping;
    if (!known || !on || !m_window || !sameFocus) {
        qInfo() << "Folder typing: no folder or focus changed; give back to the original view only";
        m_typing->giveBack(request, notFileList);
        return;
    }
    // The folder typed, the words to come after it (as Explorer's "search
    // here", GitHub #20); on the monitor of that window, which need not be
    // the mouse's. The keys follow once the launcher is ready for them.
    beginHandoff(in == TypingIn::Opus ? u"opus"_s : typingManager(in));
    showFolderSearch(root, tab, in, folder, list);
    deliverTyping(); // pinned and up already: it may be now
}

void App::showFolderSearch(HWND root, HWND tab, TypingIn in, const QString& folder, const RECT& paneList)
{
    const bool opus = in == TypingIn::Opus;
    // Typed in Opus, the box sits in the corner of its file list (as Listary's
    // does) rather than over it, and may search the whole PC (GitHub #82).
    // No folder there (This PC and the like): the whole PC too.
    const bool everywhere = folder.isEmpty() || (opus && m_settings.opusTypingScope == u"all");
    const QString prefix = everywhere ? QString() : folder.endsWith(u'\\') ? folder + u' ' : folder + u"\\ "_s;
    // On the monitor of the list typed in (a lister over two may have the other on the other).
    // Folder typing uses a compact panel in the file list's bottom-right
    // corner, even when there is space beside the window (GitHub #234).
    // OneCommander or Arke: the file list typed in, as UI Automation told it (none:
    // the window had the focus itself, the box goes beside the window).
    const RECT list = in == TypingIn::Explorer ? folderview::explorerTypingCorner(root, tab) : paneList;
    // Pinned and up, or the panel: where it is (showLauncher).
    const QString kept = m_launcher->pinned() && launcherShown() ? u"pinned"_s : m_launcher->panel() ? u"panel"_s : QString();
    m_launcher->awaitTyping(prefix); // the key typed follows: nothing listed before it
    showLauncher(prefix, {}, false, screenOf(::MonitorFromWindow(opus ? tab : root, MONITOR_DEFAULTTONEAREST)), opus ? tab : root, opus,
        list);
    // Opened anew: not to be seen until the rows of the key typed are in it
    // (revealLauncher), so it comes up once, as tall as it will be. Seen
    // empty first, it grew a moment later, and a window without Mica
    // (Windows 10) showed black where it had grown until its next frame
    // (GitHub #234).
    m_typedRows = m_launcherReveal.pending() ? TypedRows::FirstFrame : TypedRows::No;
    m_typedRowsClock.start();
    qInfo() << "Folder typing: the box is" << (m_typedRows == TypedRows::No ? "up already" : "kept from view for the key's rows");
    m_typingOrigin = {root, tab, in, folder}; // after showLauncher, which clears it
    // For the journal's typing-handoff: how it was placed, the window typed
    // in, its file list and the work area (screen pixels), the box where Qt
    // put it (its pixels on that screen). No titles, no folders.
    const auto rectOf = [](const RECT& r) {
        return QJsonArray {int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top)};
    };
    QJsonObject placed {{u"by"_s, !kept.isEmpty()   ? kept
                                 : !m_placement->avoiding() ? u"home"_s
                                 : m_placement->avoidingInside() ? u"list"_s
                                                                 : u"beside"_s}};
    RECT bounds {};
    if (::GetWindowRect(root, &bounds))
        placed.insert(u"window"_s, rectOf(bounds));
    if (!opus && !::IsRectEmpty(&list))
        placed.insert(u"list"_s, rectOf(list));
    MONITORINFO monitor {sizeof monitor};
    if (::GetMonitorInfoW(::MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST), &monitor))
        placed.insert(u"work"_s, rectOf(monitor.rcWork));
    if (m_window) {
        const QRect box = m_window->geometry();
        placed.insert(u"box"_s, QJsonArray {box.x(), box.y(), box.width(), box.height()});
        placed.insert(u"scale"_s, m_window->devicePixelRatio());
    }
    m_handoff.placed = placed;
    // What is found in that folder first, then elsewhere (or there alone, as
    // set: Launcher::setFolderTypingOnly), as Listary lists it (GitHub #110).
    // After showLauncher too, which forgets the folder typed in before.
    m_launcher->setTypingFolder(prefix);
    followTypingSelection();
}

void App::resolveRunContextFolder()
{
    if (!m_launcher || !launcherShown())
        return;
    const HWND window = m_runContextWindow;
    const HWND root = window && ::IsWindow(window) ? folderview::frameOf(window) : nullptr;
    if (!root)
        return;
    const folderview::Hit hit = folderview::classifyWindow(root);
    if (hit.surface == folderview::Surface::Desktop) {
        const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
        if (!desktop.isEmpty())
            m_launcher->setContextFolder(QDir::toNativeSeparators(desktop));
        return;
    }
    const bool explorer = hit.surface == folderview::Surface::Explorer;
    const std::optional<filemanager::Kind> manager = explorer ? std::nullopt : filemanager::kindOf(root);
    // Custom is never a window's kind (kindOf). Pulse is read on the worker: its
    // session may be waited for, a few seconds right after going somewhere.
    if (!explorer && !manager)
        return;
    const std::uint64_t ask = ++m_contextFolderAsk;
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    m_typingWorker->post([this, hit, explorer, root, ask] {
        const QString folder = explorer
            ? (hit.hosted ? hostedPlace(hit.root, hit.tab).value_or(QString())
                          : QString::fromStdWString(filemanager::explorerFolder(hit.tab)))
            : QString::fromStdWString(filemanager::frontFolder(root));
        if (folder.isEmpty())
            return;
        QMetaObject::invokeMethod(
            this,
            [this, ask, folder] {
                if (ask == m_contextFolderAsk && m_launcher && launcherShown())
                    m_launcher->setContextFolder(folder);
            },
            Qt::QueuedConnection);
    });
}

void App::cancelTypingSelection()
{
    m_typingSelectionTimer.stop();
    m_typingSelection.request_stop();
    m_typingSelection = std::stop_source {};
}

void App::followTypingSelection()
{
    cancelTypingSelection();
    if (m_typingOrigin.tab && m_typingOrigin.in == TypingIn::Explorer)
        m_typingSelectionTimer.start();
}

void App::placeSelectionMark(const std::optional<RECT>& bounds)
{
    // Above the window typed in as a whole: Clover's, which holds Explorer's in a tab.
    const HWND over = m_typingOrigin.root && ::IsWindow(m_typingOrigin.root) ? ::GetAncestor(m_typingOrigin.root, GA_ROOT) : nullptr;
    if (!over || !m_typingOrigin.tab || m_typingOrigin.in != TypingIn::Explorer || !launcherShown()
        || !m_settings.explorerTypingFrame) {
        hideSelectionMark();
        return;
    }
    if (!m_selectionMark)
        m_selectionMark = std::make_unique<win::SelectionMark>();
    // Scrolled out of sight: hidden until it is back (the timer goes on).
    if (bounds)
        m_selectionMark->show(*bounds, over);
    else
        m_selectionMark->hide();
    if (!m_selectionMarkTimer.isActive())
        m_selectionMarkTimer.start();
}

void App::followSelectionMark()
{
    const TypingOrigin origin = m_typingOrigin;
    if (!origin.tab || origin.in != TypingIn::Explorer || !launcherShown() || !m_typingWorker
        || !m_settings.explorerTypingFrame) {
        hideSelectionMark();
        return;
    }
    // Not while a menu of the launcher's is open, nor twice at once.
    if (m_selectionMarkAsked || !m_window || ::GetForegroundWindow() != reinterpret_cast<HWND>(m_window->winId()))
        return;
    m_selectionMarkAsked = true;
    m_typingWorker->post([this, origin, stop = m_typingSelection.get_token()] {
        const auto bounds = stop.stop_requested() ? std::nullopt : folderview::explorerSelectedItem(origin.root, origin.tab);
        QMetaObject::invokeMethod(this, [this, stop, bounds] {
            m_selectionMarkAsked = false;
            if (!stop.stop_requested() && m_selectionMarkTimer.isActive())
                placeSelectionMark(bounds);
        }, Qt::QueuedConnection);
    });
}

void App::hideSelectionMark()
{
    m_selectionMarkTimer.stop();
    if (m_selectionMark)
        m_selectionMark->hide();
}

bool App::revealInTypingTab(const QString& path)
{
    // Opus, OneCommander and Arke keep the originating pane. Explorer follows the
    // chosen manager. A drive has nothing above it to select it in.
    const QFileInfo info(path);
    if ((m_typingOrigin.in == TypingIn::Explorer && shell::fileManager() != filemanager::Kind::Explorer) || info.isRoot())
        return false;
    return openInTypingTab(QDir::toNativeSeparators(info.absolutePath()), QDir::toNativeSeparators(path));
}

bool App::openInTypingTab(const QString& folder, const QString& select)
{
    cancelTypingSelection();
    hideSelectionMark();
    const TypingOrigin from = std::exchange(m_typingOrigin, {});
    if (!from.tab)
        return false;
    const HWND root = ::IsWindow(from.tab) ? folderview::frameOf(from.tab) : nullptr;
    if (!root || root != from.root) {
        qWarning() << "Folder typing: the tab typed in is gone; the folder opens in a new window";
        return false;
    }
    // Back to the front first (allowed: the launcher is in front), as Esc
    // does; the tab goes there on the worker that asks the file manager its folder,
    // which waits until it shows it: a key typed at once, asked behind it,
    // searches the new folder.
    ::SetForegroundWindow(root);
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    if (from.in == TypingIn::OneCommander || from.in == TypingIn::Arke) {
        // Its active pane, the one typed in (its focus moved nowhere since:
        // the launcher had it). A file is selected in its folder.
        m_typingWorker->post([from, path = QDir::toNativeSeparators(folder), select] {
            // OneCommander's own interface selects a file in its folder but goes INTO a folder
            // it is given: for a folder to show, the folder above is what it can be told.
            const QString target = select.isEmpty() || QFileInfo(select).isDir() ? path : select;
            const bool opened = from.in == TypingIn::Arke
                ? filemanager::goToInArkeWindow(from.root, path.toStdWString(), select.toStdWString())
                : filemanager::goToInOneCommanderWindow(from.root, target.toStdWString());
            if (!opened) {
                qWarning() << typingManager(from.in) << "typing: cannot navigate the original pane";
                if (select.isEmpty())
                    shell::open(path);
                else
                    shell::reveal(select);
            }
        });
        return true;
    }
    if (from.in == TypingIn::Opus) {
        m_typingWorker->post([from, path = QDir::toNativeSeparators(folder), select] {
            if (!filemanager::goToInOpusView(from.root, from.tab, path.toStdWString(), select.toStdWString())) {
                qWarning()
                    << "Opus typing: cannot navigate the original view; open through the chosen file manager";
                if (select.isEmpty())
                    shell::open(path);
                else
                    shell::reveal(select);
            }
        });
        return true;
    }
    m_typingWorker->post([tab = from.tab, path = QDir::toNativeSeparators(folder), select] {
        QElapsedTimer clock;
        clock.start();
        if (filemanager::goToKeepingFocus(tab, path.toStdWString(), select.toStdWString())) {
            qInfo().noquote() << u"Explorer typing: the tab went to \"%1\", %2 ms"_s.arg(path).arg(clock.elapsed());
            return;
        }
        qWarning() << "Explorer typing: the tab is not among the shell's windows; a new window instead";
        if (select.isEmpty())
            shell::open(path);
        else
            shell::reveal(select);
    });
    return true;
}

void App::applyTaskbarHotkeys()
{
    m_messages->unregisterHotkey(kWinSHotkeyId);
    m_messages->unregisterHotkey(kScreenClipHotkeyId);
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const bool winS = m_settings.taskbarWinS && m_messages->registerHotkey(kWinSHotkeyId, u"Win+S"_s);
    QString state = u"off"_s;
    if (m_settings.taskbarWinS) {
        state = winS ? u"on"_s : m_winSRegistryFailed ? u"failed"_s : u"waiting"_s; // waiting: Explorer still has it
    } else if (winv::releasedByExplorer(L'S')) {
        // An S that is not ours: Win+S and Win+Shift+S are dead until it goes.
        // Failed: taking it out (还给 Windows, or ours) was not written.
        state = m_winSRegistryFailed ? u"failed"_s : u"blocked"_s;
    } else if (m_messages->registerHotkey(kWinSHotkeyId, u"Win+S"_s)) {
        m_messages->unregisterHotkey(kWinSHotkeyId); // nobody has it: Explorer takes it back when it restarts
        state = u"releasing"_s;
    }
    // Explorer let go of every Win+S key, the screen capture's too: started
    // from here while Win+S is ours. Not while it goes back (releasing):
    // held as the new Explorer starts, it would be gone for good, Explorer
    // registers its keys once.
    // A plugin's shortcut (the screenshot's), if it is that very chord, wins.
    const QString screenClip = hotkeys::normalized(u"Win+Shift+S"_s);
    const bool pluginHas = std::ranges::any_of(m_pluginHotkeys, [&](const auto& entry) {
        return std::ranges::any_of(entry.second, [&](const QString& key) { return hotkeys::normalized(key) == screenClip; });
    });
    if (winS && !pluginHas)
        m_messages->registerHotkey(kScreenClipHotkeyId, u"Win+Shift+S"_s);
    m_winSState = state;
    if (m_settingsEditor)
        m_settingsEditor->setWinSState(state, winv::canRestartExplorer());
}

void App::toggleAtTaskbar(bool clicked)
{
    if (launcherShown() && m_window->isActive()) {
        hideLauncher();
        return;
    }
    // Clicking the button took the keyboard from the launcher, which went
    // away for it: that click closes the launcher, it does not open it
    // again. The button's program starts on the release, 0.1–0.3 s later.
    if (clicked && m_launcherHidden.isValid() && m_launcherHidden.elapsed() < 500)
        return;
    if (!clicked && m_searchBoxShown) // Win+S: into Win顺's box, as Windows' own goes into its box
        showLauncherInBox();
    else
        showLauncher({}, taskbar::locate(clicked));
}

void App::startScreenClip()
{
    // Not started from here, where it would run elevated: the taskbar
    // button's program starts it with the user's rights, as Explorer does.
    const QString button = QCoreApplication::applicationDirPath() + u"/WinShunSearch.exe"_s;
    if (QFileInfo::exists(button))
        shell::run(u'"' + QDir::toNativeSeparators(button) + u"\" --screenclip"_s);
    else
        shell::openUrl(u"ms-screenclip:///?source=HotKey"_s);
}

void App::clipCaptured(const ClipCapture& capture)
{
    if (!m_settings.clipboard || m_clipboardPaused)
        return; // turned off since the watcher read it
    m_clipStore->add(capture, QDateTime::currentMSecsSinceEpoch());
    m_clipboard->historyChanged();
    if (m_settingsEditor)
        m_settingsEditor->setClipboardCount(static_cast<int>(m_clipStore->clips().size()));
    if (!capture.initial) // what was there already as the watching began is no copy
        soundCopy();
}

void App::soundCopy()
{
    if (m_settings.clipboardCopySound && m_settings.clipboard && !m_clipboardPaused && m_copySound.due(CopySound::userIdle()))
        CopySound::play();
}

void App::restartExplorer()
{
    if (m_restartingExplorer)
        return;
    m_restartingExplorer = true;
    releaseWinChordsForExplorer();
    // Seconds of waiting for Explorer to end and to start again: not on the
    // GUI thread.
    if (m_explorerRestart.joinable())
        m_explorerRestart.join(); // the last one, over already
    m_explorerRestart = std::jthread([self = QPointer<App>(this)] {
        const bool back = winv::restartExplorer();
        QMetaObject::invokeMethod(qApp, [self, back] {
            if (self)
                self->explorerRestarted(back);
        }, Qt::QueuedConnection);
    });
}

void App::releaseWinChordsForExplorer()
{
    const std::pair<int, QString> ours[] = {
        {kHotkeyId, m_settings.hotkey},
        {kPanelHotkeyId, m_settings.panelHotkey},
        {kSettingsHotkeyId, m_settings.settingsHotkey},
        {kDropPieHotkeyId, m_settings.dropPieHotkey},
        {kFolderMenuHotkeyId, m_settings.folderMenuHotkey},
        {kClipboardHotkeyId, m_settings.clipboardHotkey},
        {kPastePlainHotkeyId, m_settings.pastePlainHotkey},
        {kWinVHotkeyId, u"Win+V"_s},
        {kWinSHotkeyId, u"Win+S"_s},
        {kScreenClipHotkeyId, u"Win+Shift+S"_s},
    };
    for (const auto& [id, chord] : ours) {
        UINT modifiers = 0;
        UINT vk = 0;
        if (!MessageWindow::parseHotkey(chord.trimmed(), &modifiers, &vk) || !(modifiers & MOD_WIN) || (vk != 'S' && vk != 'V'))
            continue;
        // A letter in DisabledHotkeys is one Explorer leaves alone.
        if (!winv::releasedByExplorer(static_cast<wchar_t>(vk)))
            m_messages->unregisterHotkey(id);
    }
}

void App::giveBackWinKey(const QString& letter)
{
    const wchar_t key = letter == u"V" ? L'V' : letter == u"S" ? L'S' : L'\0';
    if (key == L'\0')
        return;
    const bool ok = winv::giveBack(key);
    if (key == L'V') {
        m_winVRegistryFailed = !ok;
        applyClipboardHotkeys();
    } else {
        m_winSRegistryFailed = !ok;
        applyTaskbarHotkeys();
    }
    if (ok && winv::canRestartExplorer())
        restartExplorer();
}

void App::applyWinKeyedHotkeys()
{
    applyHotkey();
    applyFolderMenuHotkey();
    applyPastePlainHotkey();
}

void App::explorerRestarted(bool back)
{
    m_restartingExplorer = false;
    if (!back && winv::canRestartExplorer()) {
        m_messages->showNotification(tr("没能重启资源管理器"), tr("注销后重新登录 Windows 也能生效。"));
    } else if (!back) {
        m_messages->showNotification(tr("资源管理器没有重新启动"),
            tr("按 Ctrl+Shift+Esc 打开任务管理器，选“运行新任务”，输入 explorer 启动它；注销后重新登录也行。"));
    }
    // Win+V and Win+S are free once the old Explorer is gone; the new one
    // also says when it is up (shellRestarted).
    applyClipboardHotkeys();
    applyTaskbarHotkeys();
    if (!back)
        applyWinKeyedHotkeys(); // no new Explorer to race
}

void App::setClipboardPaused(bool paused)
{
    m_clipboardPaused = paused;
    m_clipWatcher->setOptions(clipboardOptions());
    m_clipboard->setState(m_settings.clipboard, m_clipboardPaused, m_clipboardShortcut);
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
// finds every object still there), and it is all given back: at once with the
// window open (IdleTrim::freed), with the next giving back when it is closed.
void App::settingsPagesWentAway(bool open)
{
    QTimer::singleShot(1s, this, [this, open] {
        if (m_settingsWindow && !open)
            releaseGraphics(m_settingsWindow); // nothing if it was opened again meanwhile
        if (m_settingsQml) {
            m_settingsQml->collectGarbage();
            if (!open)
                m_settingsQml->trimComponentCache();
        }
        if (!m_idleTrim)
            return;
        if (open)
            m_idleTrim->freed();
        else
            m_idleTrim->poke();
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
        connect(editor, &SettingsEditor::restartRequested, this, [this] { restart({u"--settings"_s}); });
        connect(editor, &SettingsEditor::historyClearRequested, this, [this, editor] {
            m_launcher->clearHistory();
            if (m_dialogBar)
                m_dialogBar->historyCleared();
            editor->setHistoryCount(0);
        });
        editor->setLauncherWidthSet(m_placement->customWidth());
        connect(editor, &SettingsEditor::launcherWidthResetRequested, this, [this, editor] {
            m_placement->resetWidth();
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
        connect(editor, &SettingsEditor::diagnosticsExportRequested, this, [this] {
            if (m_diagnosticsExporting) {
                m_settingsEditor->finishDiagnosticsExport(tr("诊断包正在生成，完成后会打开文件夹"));
                return;
            }
            const auto log = diagnostics::current();
            if (!log) {
                m_settingsEditor->finishDiagnosticsExport(tr("诊断记录尚未初始化，请重新启动 Win顺 后重试"));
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
            if (m_clipWatcher)
                context[u"clipboard"_s] = m_clipWatcher->diagnosticStatus();
            // "Win顺 uses a lot of memory" (GitHub #459): what holds the memory
            // from going back, here; where it is, on the export thread below.
            if (m_idleTrim)
                context[u"idle_trim"_s] = m_idleTrim->status();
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
                    {u"plugin_refused"_s, QJsonArray::fromStringList(refused)}, {u"win_s"_s, m_winSState},
                    {u"win_v"_s, m_winVState}, {u"explorer_without_s"_s, winv::releasedByExplorer(L'S')},
                    {u"explorer_without_v"_s, winv::releasedByExplorer(L'V')},
                    // PrintScreenKeyForSnippingEnabled: anything but 0 is the Snipping Tool's.
                    {u"print_screen_snipping"_s, printscreen::encode(printscreen::read())}};
            }
            const QString dataFolder = Settings::dataDir();
            const QString serviceFolder = QDir(QString::fromStdWString(win32::expandEnvironment(L"%ProgramData%")))
                                              .filePath(u"WinShun"_s);
            m_diagnosticsExporting = true;
            m_diagnosticsExport = std::jthread([this, log, context = std::move(context), index, dataFolder, serviceFolder,
                                                   launcherPages = m_launcherPages, clipPages = m_clipPages, barPages = m_barPages]() mutable {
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
                const auto exported = diagnostics::exportArchive(*log, dataFolder, serviceFolder, std::move(context));
                QMetaObject::invokeMethod(this, [this, exported] {
                    m_diagnosticsExporting = false;
                    if (m_settingsEditor)
                        m_settingsEditor->finishDiagnosticsExport(exported.error);
                    if (exported.error.isEmpty())
                        shell::open(QFileInfo(exported.path).absolutePath());
                }, Qt::QueuedConnection);
            });
        });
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
        applyHotkey(); // shows whether the current hotkey works
        applyClipboardHotkeys(); // ... and where Win+V stands
        applyTaskbarHotkeys(); // ... and Win+S
        applyFolderMenuHotkey(); // ... and the folder menu's
        applyPastePlainHotkey(); // ... and 粘贴为纯文本's
        editor->setSearchBoxShown(searchBoxHiddenName(m_searchBoxHidden));
        editor->setSearchBoxForm(searchBoxFormName(m_searchBoxForm));
        editor->setClassicTaskbar(m_classicTaskbar);

        prepareBackdrop(window); // once: the format is the window's for good
        window->create();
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
                m_settingsUnload.start(); // not opened again soon: its pages go (SettingsWindow.unloadPages)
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
        m_settingsWindow->show();
        return;
    }
    if (opening) {
        // As it will look once in front, from its first frame (SettingsWindow.arriving).
        m_settingsWindow->setProperty("arriving", true);
        win::expectActivation(m_settingsWindow);
        win::setCloaked(m_settingsWindow, true); // until that frame
    }
    m_settingsWindow->show();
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

// 〔现在就归还〕: this process and Win顺's own under it, busy or not (what the
// background reads next comes back by itself). Off the GUI thread: ~10 ms per
// 100 MB, a little more with several processes.
void App::giveMemoryBack()
{
    if (m_settingsWindow && m_settingsWindow->isVisible())
        QMetaObject::invokeMethod(m_settingsWindow, "trimUnusedPagesNow");
    ThumbnailProvider::trimCache(2LL * 1024 * 1024);
    ClipThumbnailProvider::trimCache(2LL * 1024 * 1024);
    PhosphorGlyph::clearMaskCache();
    QPixmapCache::clear();
    win::trimD3d11Device(m_window);
    win::trimD3d11Device(m_clipWindow);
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
    // Give deleteLater() from unloaded settings pages a turn before trimming working sets.
    QTimer::singleShot(200ms, this, [this] {
        if (m_settingsQml)
            m_settingsQml->collectGarbage();
        std::thread([self = QPointer<App>(this)] {
            const qint64 megabytes = memory::trimAll();
            QMetaObject::invokeMethod(qApp, [self, megabytes] {
                if (!self)
                    return;
                self->m_idleTrim->noteTrim(megabytes);
                self->m_health->refreshMemory();
            }, Qt::QueuedConnection);
        }).detach();
    });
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
            const std::wstring_view host = unc::host(path.toStdWString());
            for (const ShareIndexer::Status& s : m_index->shares().statuses()) {
                if (s.state == ShareIndexer::State::Problem && unc::host(s.path).size() == host.size()
                    && ::_wcsnicmp(unc::host(s.path).data(), host.data(), host.size()) == 0)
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

void App::applyFolderMenu()
{
    // On with File Explorer and the desktop both off too: Directory Opus may
    // ask for it (requested()). And with the double click off, for its
    // hotkey (GitHub #25).
    const bool on = m_settings.folderMenu != u"off" || !m_settings.folderMenuHotkey.trimmed().isEmpty();
    if (!on && m_folderMenu) {
        m_serviceKeyListener.reset();
        m_keyListener.reset(); // it tells the menu double clicks: gone first
        m_keyListenerMode = 0;
        delete m_folderMenuWindow;
        m_folderMenu.reset();
    } else if (on && !m_folderMenu) {
        auto menu = std::make_unique<FolderMenu>(m_history.get(), m_favorites.get());
        menu->setCatalogs(m_apps.get(), m_places.get());
        FolderMenu* rawMenu = menu.get();
        menu->setWindowFactory([this, rawMenu]() -> QWindow* {
            if (m_folderMenuWindow)
                return m_folderMenuWindow;
            if (!m_qml)
                return nullptr;
            QQmlComponent component(m_qml.get(), u"WinShun"_s, u"FolderMenuWindow"_s);
            QObject* object = component.createWithInitialProperties({{u"folderMenu"_s, QVariant::fromValue(rawMenu)}});
            auto* window = qobject_cast<QQuickWindow*>(object);
            if (!window) {
                qWarning().noquote() << component.errorString();
                delete object;
                return nullptr;
            }
            m_folderMenuWindow = window;
            win::attachIdleGraphics(window, 3s, 60s, [this] {
                if (m_qml)
                    m_qml->collectGarbage();
                if (m_idleTrim)
                    m_idleTrim->poke();
            });
            return window;
        });
        menu->setBlocked([this] { return clipboardInCharge(); }); // its keys over File Explorer
        menu->setDialogGo([this](HWND dialog, const QString& folder) { // the hotkey over a file dialog
            if (!m_dialogJump)
                return false;
            m_dialogJump->go(dialog, folder.toStdWString(), filedialog::Destination::Folder);
            return true;
        });
        menu->setHostedFolder([this](HWND frame, HWND control) { return hostedPlace(frame, control).value_or(QString()); });
        menu->setDialogOf([this](HWND window) -> HWND { // ... over the bar beside one: that dialog
            if (!m_dialogJump || !m_dialogJump->dialog() || !m_dialogJump->isCompanion(window))
                return nullptr;
            return m_dialogJump->dialog();
        });
        connect(menu.get(), &FolderMenu::openChanged, this, [this](bool open) {
            if (m_keyListener)
                m_keyListener->setMenuOpen(open);
            if (m_typing) // a letter typed in it is its own, not a search of the folder under it
                m_typing->setRouted(TypeToSearch::Router::FolderMenu, open);
        });
        connect(menu.get(), &FolderMenu::searchRequested, this, [this](const QString& folder) {
            showLauncher(folder.endsWith(u'\\') ? folder + u' ' : folder + u"\\ "_s);
        });
        connect(menu.get(), &FolderMenu::settingsRequested, this, [this] { showSettings(); });
        // Its own 菜单设置…: what it lists and how (favorites directly or in a submenu) is right there.
        connect(menu.get(), &FolderMenu::menuSettingsRequested, this, [this] { showSettingsFor(u"Launcher/FolderMenu"_s); });
        connect(menu.get(), &FolderMenu::pluginSettingsRequested, this, &App::showPluginSettings);
        connect(menu.get(), &FolderMenu::settingsPlaceRequested, this,
            [this](const QString& command) { showSettingsAt(winshunuri::parse(command)); });
        connect(menu.get(), &FolderMenu::notice, this, [this](const QString& text) {
            m_messages->showNotification(tr("文件夹菜单"), text);
        });
        connect(menu.get(), &FolderMenu::keysRequested, this, [this](const QString& command, const QString& name, quintptr window) {
            pressFavoriteKeys(command, name, reinterpret_cast<HWND>(window));
        });
        connect(menu.get(), &FolderMenu::pluginFavoriteRequested, this, &App::openPluginFavorite);
        connect(menu.get(), &FolderMenu::webPageRequested, this, [this](const QString& url) { m_launcher->openWebPage(url); });
        connect(menu.get(), &FolderMenu::appsExpandedRequested, this, [this](bool expanded) {
            if (std::exchange(m_settings.folderMenuAppsExpanded, expanded) == expanded)
                return;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        });
        m_folderMenu = std::move(menu);
    }
    if (m_folderMenu) {
        m_folderMenu->setOptions(m_settings.folderMenu == u"auto", m_settings.folderMenuExplorer, m_settings.folderMenuDesktop,
            m_settings.folderMenuArke);
        m_folderMenu->setGroups(m_settings.folderMenuFavorites, m_settings.folderMenuRecent, m_settings.folderMenuWindows);
        m_folderMenu->setFavoriteKinds({m_settings.folderMenuFavoriteFolders, m_settings.folderMenuFavoriteFiles,
            m_settings.folderMenuFavoriteApps, m_settings.folderMenuFavoritePlaces, m_settings.folderMenuFavoriteCommands});
        m_folderMenu->setAppsExpanded(m_settings.folderMenuAppsExpanded);
        m_folderMenu->setInlineCounts(m_settings.folderMenuFavoritesInline, m_settings.folderMenuRecentInline, m_settings.folderMenuWindowsInline);
        m_folderMenu->setItems(m_settings.folderMenuItemSearch, m_settings.folderMenuItemCopyPath, m_settings.folderMenuItemCmd, m_settings.folderMenuItemPowerShell,
            m_settings.folderMenuItemFavorite, m_settings.folderMenuItemSettings);
        m_folderMenu->setListFiles(m_settings.folderMenuFiles);
        m_folderMenu->setRecordHistory(m_settings.recordHistory);
    }
}

// The pie's key held by another program's hotkey: told the first time only,
// ever; the diagnostics keep it (drop_pie, GitHub #150).
bool App::keyTakenFirstTime()
{
    // No tray icon: nothing would show (MessageWindow), so not told yet.
    if (m_settings.dropPieKeyTakenTold || !m_messages || !m_messages->trayVisible())
        return false;
    m_settings.dropPieKeyTakenTold = true;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    return true;
}

// 拖放圆盘: on unless switched off, and never while Win顺 runs as
// administrator, where drops from the user's programs cannot reach it (UIPI).
void App::applyDropPie()
{
    if (m_settings.dropPie && integrity::processElevated()) {
        if (!m_dropPieHelper) {
            auto notify = [this](const QString& title, const QString& text, std::function<void()> retry) {
                if (m_messages) m_messages->showNotification(title, text, std::move(retry));
            };
            m_dropPieHelper = std::make_unique<DropPieHelper>(m_favorites.get(), std::move(notify));
            m_dropPieHelper->setKeyTakenGate([this] { return keyTakenFirstTime(); });
        }
        m_dropPieHelper->update(m_settings);
    } else {
        m_dropPieHelper.reset();
    }
    const bool on = m_settings.dropPie && !integrity::processElevated();
    if (!on && m_dropPie && m_dropPie->inDrop()) {
        // Switched off from inside its drop (a dialog's loop): once it returns.
        QTimer::singleShot(100ms, this, &App::applyDropPie);
        return;
    }
    if (!on && m_dropPie) {
        m_serviceKeyListener.reset();
        m_keyListener.reset(); // it summons the pie: gone first
        m_keyListenerMode = 0;
        delete m_dropPieWindow;
        m_dropPie.reset();
    } else if (on && !m_dropPie) {
        if (!m_fileOperations)
            m_fileOperations = std::make_unique<piedrop::FileOperations>();
        // From any thread (a file operation's): shown on this one, if the
        // app is still there.
        auto notify = [this](const QString& title, const QString& text) {
            QMetaObject::invokeMethod(this, [this, title, text] {
                if (m_messages)
                    m_messages->showNotification(title, text);
            }, Qt::QueuedConnection);
        };
        auto pie = std::make_unique<DropPie>(m_favorites.get(), m_places.get(), m_fileOperations.get(), notify);
        QQmlComponent component(m_qml.get(), u"WinShun"_s, u"DropPieWindow"_s);
        QObject* object = component.createWithInitialProperties({{u"dropPie"_s, QVariant::fromValue(pie.get())}});
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << component.errorString();
            delete object;
            return;
        }
        pie->setWindow(window);
        // Tab and Shift+Tab turn its pages, held by the key listener only
        // while it shows more than one (the listener is made anew at times:
        // looked for when asked).
        connect(pie.get(), &DropPie::pageKeysWanted, this, [this](bool on) {
            if (m_keyListener)
                m_keyListener->holdDragPages(on);
        });
        m_dropPieWindow = window;
        m_dropPie = std::move(pie);
        win::attachIdleGraphics(window, 3s, 60s, [this] {
            if (m_qml)
                m_qml->collectGarbage();
            if (m_idleTrim)
                m_idleTrim->poke();
        });
    }
}

namespace {
// The bar's word for an elevated dialog it can only copy for (#104). The
// service navigates for the copy of Win顺 it was installed with or from
// (installed, or a portable copy that installed it), so installing it helps
// any copy without one; one installed by another copy keeps it for that one.
QString copyOnlyHint(ServiceDialogNav::Reach reach)
{
    using Reach = ServiceDialogNav::Reach;
    return reach == Reach::OtherCopy ? u"other"_s : reach == Reach::NoService ? u"service"_s : QString();
}
} // namespace

void App::applyDialogs()
{
    if (m_settings.dialogBar && !m_dialogBar) {
        if (!m_dialogEngine)
            m_dialogEngine = std::make_unique<SearchEngine>(m_index.get(), m_apps.get(), m_places.get());
        m_dialogBar = std::make_unique<DialogBar>(m_dialogEngine.get(), m_history.get(),
            m_favorites.get(), [this](HWND dialog, std::wstring path, filedialog::Destination destination) {
                // An elevated dialog goes through the service helper (to the
                // folder, a file's name in the box, never Open: #353); a failure
                // falls back to copying the path. A normal one is driven directly.
                if (integrity::higherThanOurs(dialog)) {
                    const std::size_t slash = path.find_last_of(L'\\');
                    const bool file = destination != filedialog::Destination::Folder && slash != std::wstring::npos;
                    std::wstring folder = file ? path.substr(0, slash == 2 ? 3 : slash) : path;
                    const bool reveal = destination == filedialog::Destination::FileLocation;
                    const QString copyPath = QString::fromStdWString(reveal ? folder : path);
                    if (!(m_serviceNav && m_serviceNav->available())) {
                        // A copy-only bar copies by itself; this one still
                        // thought the service could (not told yet that it
                        // went): copy here, never nothing at all.
                        if (m_dialogBar)
                            m_dialogBar->copyPathFallback(dialog, copyPath);
                        return;
                    }
                    std::wstring name = file && !reveal ? path.substr(slash + 1) : std::wstring();
                    m_serviceNav->navigate(dialog, std::move(folder), std::move(name), [this, dialog, copyPath](bool ok) {
                        if (ok)
                            return;
                        QMetaObject::invokeMethod(this, [this, dialog, copyPath] {
                            if (m_dialogBar)
                                m_dialogBar->copyPathFallback(dialog, copyPath);
                        }, Qt::QueuedConnection);
                    });
                    return;
                }
                if (m_dialogJump)
                    m_dialogJump->go(dialog, std::move(path), destination);
            });
        m_dialogBar->setStateFile(Settings::dataDir() + u"\\state.ini"_s);
        connect(m_dialogBar.get(), &DialogBar::excludeAppRequested, this, &App::excludeFromDialogBar);
        connect(m_dialogBar.get(), &DialogBar::typingDialogChanged, this, &App::tellTypingDialog);
        connect(m_dialogBar.get(), &DialogBar::hoverRequested, this, [this](bool on) {
            if (std::exchange(m_settings.dialogBarHover, on) == on)
                return;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        });
        connect(m_dialogBar.get(), &DialogBar::folderOnlyRequested, this, [this](bool on) {
            if (std::exchange(m_settings.dialogBarFolderOnly, on) == on)
                return;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        });
        connect(m_dialogBar.get(), &DialogBar::suggestionsRequested, this, [this](bool on) {
            if (std::exchange(m_settings.dialogBarSuggestions, on) == on)
                return;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        });
        connect(m_dialogBar.get(), &DialogBar::settingsRequested, this, [this] { showSettings(); });
        connect(m_dialogBar.get(), &DialogBar::uiSizeStepRequested, this, [this](int delta) { stepUiSize(delta, true); });
        connect(m_dialogBar.get(), &DialogBar::autoJumpAnswered, this, &App::answerAutoJump);
        connect(m_dialogBar.get(), &DialogBar::historyRecorded, this, [this] {
            if (m_launcher)
                m_launcher->markHistoryDirty();
            if (m_settingsEditor && m_history && m_launcher)
                m_settingsEditor->setHistoryCount(
                    static_cast<int>(m_history->items().size()) + m_launcher->queryHistoryCount());
        });
    } else if (!m_settings.dialogBar && m_dialogBar) {
        delete m_barWindow;
        m_dialogBar.reset();
        tellTypingDialog();
        updateCompanions();
    }
    if (m_dialogBar) {
        m_dialogBar->setRecordHistory(m_settings.recordHistory);
        m_dialogBar->setFuzzyMode(m_settings.fuzzyMode);
        m_dialogBar->setApps(m_apps.get());
        m_dialogBar->setExcludedFiles(m_settings.excludedTypes, m_settings.excludedFileNames);
        m_dialogBar->setKinds(m_settings.namedFileTypes(), m_settings.folderKeyword, m_settings.quickFilters);
        m_dialogBar->setExcludedApps(m_settings.dialogBarExcludedApps);
        m_dialogBar->setPlace(m_settings.dialogBarPlace);
        m_dialogBar->setScope(m_settings.dialogBarFolderOnly, m_settings.dialogBarFolderFirst);
        m_dialogBar->setSuggestOnFocus(m_settings.dialogBarSuggestions);
        m_dialogBar->setHover(m_settings.dialogBarHover);
        m_dialogBar->setSuggestionSources({m_settings.dialogBarSuggestOpen, m_settings.dialogBarSuggestClipboard,
            m_settings.dialogBarSuggestFavorites, m_settings.dialogBarSuggestRecent});
        m_dialogBar->setResultOptions(m_settings.showModified, m_settings.thumbnails, m_settings.numberKeys);
        m_dialogBar->setSearchLogo(m_settings.searchLogo);
        m_dialogBar->setNumberHints(m_settings.numberHints);
        m_dialogBar->setLetterJump(m_settings.letterJump, m_settings.letterJumpKey, m_settings.letterJumpKeys);
        m_dialogBar->setLetterJumpOnOpen(m_settings.letterJumpDialogBarOnOpen);
        m_dialogBar->setLetterJumpOnOpenDelayMs(m_settings.letterJumpOnOpenDelayMs);
        m_dialogBar->results()->setShowModifiedTime(m_settings.showModifiedTime);
        m_dialogBar->setAskAutoJump(!m_settings.dialogAutoJump && !m_settings.dialogAutoJumpAsked);
        m_dialogBar->setCopyOnlyHint(copyOnlyHint(m_serviceNav ? m_serviceNav->reach() : ServiceDialogNav::Reach::NoService));
        m_dialogBar->setElevatedNavAvailable(m_serviceNav && m_serviceNav->available());
    }

    const bool followDialogs = m_settings.dialogJump || m_settings.dialogBar || m_settings.dialogAutoJump;
    if (followDialogs && !m_serviceNav) {
        // The background pipe client that asks the service to navigate elevated
        // dialogs (#104); it tells us when that ability appears or goes.
        m_serviceNav = std::make_unique<ServiceDialogNav>([this](ServiceDialogNav::Reach reach) { // worker thread
            QMetaObject::invokeMethod(this, [this, reach] {
                if (m_dialogBar) {
                    m_dialogBar->setCopyOnlyHint(copyOnlyHint(reach));
                    m_dialogBar->setElevatedNavAvailable(reach == ServiceDialogNav::Reach::Available);
                }
                if (m_dialogJump)
                    m_dialogJump->refreshElevated();
            }, Qt::QueuedConnection);
        });
    }
    if (followDialogs)
        dialogRules(); // before the first look at the window in front
    if (followDialogs && !m_dialogJump) {
        DialogJump::Callbacks callbacks;
        callbacks.setHotkey = [this](bool on) {
            if (on)
                return m_messages->registerHotkey(kDialogJumpHotkeyId, u"Ctrl+G"_s);
            m_messages->unregisterHotkey(kDialogJumpHotkeyId);
            return true;
        };
        callbacks.dialogChanged = [this](HWND dialog) {
            // An elevated dialog just came up: re-probe so the bar knows at
            // once whether it can jump or must fall back to copy.
            if (dialog && m_serviceNav && integrity::higherThanOurs(dialog)) {
                m_serviceNav->refresh();
                // Once that answer has come: a word if nothing can take it anywhere (GitHub #216).
                QTimer::singleShot(1500ms, this, [this, dialog] { adminDialogFront(dialog); });
            }
            if (dialog && filedialog::isTessoaPicker(dialog))
                tessoaPickerFront(dialog);
            if (m_dialogBar && (!dialog || m_barWindow || createBarWindow())) {
                if (dialog)
                    barComing();
                m_dialogBar->setDialog(dialog);
            }
        };
        callbacks.dialogMoved = [this] {
            if (m_dialogBar)
                m_dialogBar->dialogMoved();
        };
        callbacks.dialogRestacked = [this] {
            if (m_dialogBar)
                m_dialogBar->dialogRestacked();
        };
        callbacks.dialogDragged = [this](bool dragged) {
            if (m_dialogBar)
                m_dialogBar->dialogDragged(dragged);
        };
        callbacks.keptOut = [this](HWND dialog) {
            return m_settings.dialogBarExcludedApps.contains(foreground::programOf(dialog), Qt::CaseInsensitive);
        };
        callbacks.autoJumped = [this](HWND dialog, std::wstring from) { // on DialogJump's thread
            QMetaObject::invokeMethod(this, [this, dialog, from = QString::fromStdWString(from)] {
                if (m_dialogBar)
                    m_dialogBar->setOrigin(dialog, from);
            }, Qt::QueuedConnection);
        };
        callbacks.elevatedNavAvailable = [this] { return m_serviceNav && m_serviceNav->available(); };
        callbacks.navigateElevated = [this](HWND dialog, std::wstring folder) { // may be the worker thread
            if (m_serviceNav)
                m_serviceNav->navigate(dialog, std::move(folder), {}, {});
        };
        m_dialogJump = std::make_unique<DialogJump>(std::move(callbacks));
        updateCompanions();
    } else if (!followDialogs) {
        m_dialogJump.reset();
        m_serviceNav.reset();
    }
    if (m_dialogJump) {
        m_dialogJump->setHotkeyEnabled(m_settings.dialogJump);
        m_dialogJump->setAutoJump(m_settings.dialogAutoJump, m_settings.dialogAutoJumpWhen != u"back");
    }
    // Turned on with a file dialog in front: under it at once.
    if (m_dialogBar && !m_barWindow && m_dialogJump && m_dialogJump->dialog() && createBarWindow())
        m_dialogBar->setDialog(m_dialogJump->dialog());
}

void App::answerAutoJump(const QString& when)
{
    m_settings.dialogAutoJumpAsked = true;
    m_settings.dialogAutoJump = when == u"open" || when == u"back";
    if (m_settings.dialogAutoJump)
        m_settings.dialogAutoJumpWhen = when;
    m_settings.save();
    applySettings(false);
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
}

void App::excludeFromDialogBar(const QString& app)
{
    if (app.isEmpty() || m_settings.dialogBarExcludedApps.contains(app, Qt::CaseInsensitive))
        return;
    m_settings.dialogBarExcludedApps.append(app);
    m_settings.save();
    applySettings(false);
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
}

bool App::createBarWindow()
{
    QQmlComponent component(m_qml.get(), u"WinShun"_s, u"DialogBarWindow"_s);
    QObject* object = component.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(m_dialogBar.get())}});
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << component.errorString();
        delete object;
        return false;
    }
    // Its list opens and changes length with the rows: on Windows 10 every
    // such resize flashed black for a frame, as the box typed open in a
    // folder did (GitHub #234), until the window had alpha as well.
    prepareBackdrop(window);
    window->create();
    styleWindow(window);
    win::setDarkFrame(window, isDarkMode());
    window->installEventFilter(this); // the Menu key, pasting into the box
    // Gone back to from the clipboard (returnToField): into the box as
    // soon as the bar is up again with its dialog, once it is done showing.
    connect(window, &QWindow::visibleChanged, this, [this](bool visible) {
        if (!visible || std::exchange(m_barFocusDeadline, {}).hasExpired())
            return;
        QMetaObject::invokeMethod(this, [this] {
            if (m_barWindow && m_barWindow->isVisible() && !m_barWindow->isActive()) {
                win::bringToFront(m_barWindow);
                m_barWindow->requestActivate();
            }
        }, Qt::QueuedConnection);
    });
    connect(window, &QWindow::activeChanged, this, &App::updateNumberKeys);
    m_barWindow = window;
    m_dialogBar->setWindow(window);
    win::attachIdleGraphics(window, 3s, 60s, [this] {
        if (m_qml)
            m_qml->collectGarbage();
        if (m_idleTrim)
            m_idleTrim->poke();
    });
    // Made for DialogJump's first look at the window in front, before it is
    // there: then applyDialogs() does this.
    updateCompanions();
    return true;
}

void App::updateNumberKeys()
{
    updateNumberKeyHook();
    const unsigned own = ownNumberDigits(m_settings.numberKeys);
    m_launcher->setNumberKeysLeft(own);
    if (m_dialogBar)
        m_dialogBar->setNumberKeysLeft(own);
}

// The window in front decides: the launcher's and the bar's number keys, or
// the clipboard's when it took the focus (over a program that keeps it, its
// KeyRouter takes them). Asked again each time, as programs start and end:
// no hook while no other program holds one of the digits.
void App::updateNumberKeyHook()
{
    const QWindow* front = QGuiApplication::focusWindow();
    const QString keys = !front ? QString()
        : front == m_window || (front == m_barWindow && m_dialogBar) ? m_settings.numberKeys
        : front == m_clipWindow && m_settings.clipboard        ? m_settings.clipboardNumberKeys
                                                                : QString();
    const auto modifier = keys == u"alt" ? numberkeys::Modifier::Alt : numberkeys::Modifier::Ctrl;
    const unsigned digits
        = keys == u"ctrl" || keys == u"alt" ? numberkeys::heldMask(modifier) & ~ownNumberDigits(keys) : 0u;
    // One Windows refused (no hook) is tried again.
    if (m_numberKeyHook && m_numberKeyHook->isActive() && m_numberKeyHook->modifier() == modifier
        && m_numberKeyHook->digits() == digits)
        return;
    if (m_numberKeyHook && m_numberKeyHook->isActive()) {
        // A digit it took still down (Ctrl+1 opened a row and hid the
        // launcher) stays its own until let go: alone, its repeats would be
        // the other program's hotkey. One still draining before it: gone.
        m_numberKeyHook->drain();
        m_drainingNumberKeyHook = std::move(m_numberKeyHook);
        m_drainingNumberKeyRun = m_numberKeyRun;
        QTimer::singleShot(2s, this, [this, run = m_drainingNumberKeyRun] {
            if (m_drainingNumberKeyRun == run)
                m_drainingNumberKeyHook.reset(); // a key held that long is the program's again
        });
    }
    m_numberKeyHook.reset(); // one Windows refused
    if (!digits)
        return;
    const std::uint64_t run = ++m_numberKeyRun;
    m_numberKeyHook = std::make_unique<numberkeys::Hook>(modifier, digits,
        [this](const numberkeys::Hook::Key& key) {
            QMetaObject::invokeMethod(this, [this, key] { numberKeyHooked(key); }, Qt::QueuedConnection);
        },
        [this, run] {
            QMetaObject::invokeMethod(this, [this, run] {
                if (m_drainingNumberKeyRun == run)
                    m_drainingNumberKeyHook.reset();
            }, Qt::QueuedConnection);
        });
}

// As the window's own key, to the item with the focus in it.
void App::numberKeyHooked(const numberkeys::Hook::Key& key)
{
    QWindow* window = QGuiApplication::focusWindow();
    if (!m_numberKeyHook || !window)
        return;
    QKeyEvent event(key.press ? QEvent::KeyPress : QEvent::KeyRelease, Qt::Key_0 + key.digit, key.modifiers,
                    key.scanCode, key.vk, 0, QString(), key.autoRepeat);
    QCoreApplication::sendEvent(window, &event);
}

unsigned App::ownNumberDigits(const QString& keys) const
{
    if (keys != u"ctrl" && keys != u"alt")
        return 0;
    QStringList own = m_settings.globalHotkeys();
    for (const auto& [plugin, shortcuts] : m_pluginHotkeys) // the screenshot's, say
        own << shortcuts;
    const QString modifier = keys == u"ctrl" ? u"Ctrl"_s : u"Alt"_s;
    unsigned digits = 0;
    for (int n = 1; n <= 9; ++n) {
        UINT modifiers = 0, vk = 0;
        MessageWindow::parseHotkey(modifier + u'+' + QString::number(n), &modifiers, &vk);
        const bool mine = std::ranges::any_of(own, [&](const QString& shortcut) {
            UINT otherModifiers = 0, otherVk = 0;
            return MessageWindow::parseHotkey(shortcut, &otherModifiers, &otherVk) && modifiers == otherModifiers
                && vk == otherVk;
        });
        if (mine)
            digits |= 1u << n;
    }
    return digits;
}

DialogRuleStore& App::dialogRules()
{
    if (!m_dialogRules) {
        m_dialogRules = std::make_unique<DialogRuleStore>(Settings::dataDir());
        connect(m_dialogRules.get(), &DialogRuleStore::status, this, [this](const QString& text, bool done) {
            if (m_settingsEditor)
                m_settingsEditor->setDialogRuleStatus(text, !done);
        });
        // A window just learned is usually the one in front: taken now, not
        // when it next comes to the front.
        connect(m_dialogRules.get(), &DialogRuleStore::changed, this, [this] {
            if (m_dialogJump)
                m_dialogJump->lookAgain();
        });
    }
    return *m_dialogRules;
}

void App::updateCompanions()
{
    if (!m_dialogJump)
        return;
    std::vector<HWND> windows;
    for (QWindow* window : {static_cast<QWindow*>(m_barWindow), static_cast<QWindow*>(m_clipWindow)}) {
        if (window)
            windows.push_back(reinterpret_cast<HWND>(window->winId()));
    }
    m_dialogJump->setCompanions(std::move(windows));
}

void App::updateDoubleTapActions()
{
    if (!m_settingsEditor)
        return;
    QVariantList actions;
    for (const auto& [id, keys] : m_pluginTapActions) {
        const plugin::Entry* plugin = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
        const QString name = plugin && plugin->manifest ? plugin->manifest->name.pick(m_language) : id;
        for (const QString& key : keys)
            actions.append(QVariantMap {{u"value"_s, doubletap::encode(id, key)},
                {u"text"_s, name + u" · "_s + key}});
    }
    m_settingsEditor->setDoubleTapPluginActions(actions);
}

bool App::invokePluginAction(QStringView encoded)
{
    const auto action = doubletap::decode(encoded);
    if (action.plugin.isEmpty())
        return false;
    const auto found = m_pluginTapActions.find(action.plugin);
    return m_pluginHost && found != m_pluginTapActions.end() && found->second.contains(action.key)
        && m_pluginHost->notify(action.plugin, u"hotkey"_s, {{u"key"_s, action.key}}, true);
}

void App::runTrayAction(const QString& action, std::uint64_t pressedAt)
{
    if (action == trayaction::kNone)
        return;
    if (action == trayaction::kLauncher) {
        beginTrigger(TriggerSource::Tray, pressedAt);
        toggleLauncher(false, pressedAt);
        return;
    }
    if (action == trayaction::kPanel) {
        beginTrigger(TriggerSource::Tray, pressedAt);
        panelHotkey(pressedAt);
        return;
    }
    if (action == trayaction::kClipboard) {
        beginTrigger(TriggerSource::Tray, pressedAt);
        toggleClipboard(pressedAt);
        return;
    }
    if (action == trayaction::kSettings) {
        showSettings();
        return;
    }
    if (action == trayaction::kScreenshots) {
        const QString keyword = screenshotKeyword();
        if (keyword.isEmpty()) {
            m_messages->showNotification(tr("截图历史暂不可用"),
                tr("请启用截图插件，并在“剪贴板”中确认截图历史关键词。"));
            return;
        }
        m_launcher->setScope(Launcher::All);
        showLauncher(keyword + u' ');
        return;
    }
    if (action == trayaction::kPauseClipboard) {
        if (!m_settings.clipboard) {
            m_messages->showNotification(tr("剪贴板历史未开启"),
                tr("可在“剪贴板”设置中开启记录剪贴板历史。"));
            return;
        }
        setClipboardPaused(!m_clipboardPaused);
        m_messages->showNotification(
            m_clipboardPaused ? tr("已暂停记录剪贴板") : tr("已恢复记录剪贴板"),
            m_clipboardPaused ? tr("再次点击托盘图标或从托盘菜单可恢复记录。")
                              : tr("复制的内容会重新记入剪贴板历史。"));
        return;
    }
    if (!invokePluginAction(action)) {
        m_messages->showNotification(tr("托盘图标动作暂不可用"),
            tr("请启用对应插件，并在“系统整合 › 任务栏”中重新选择托盘点击操作。"));
    }
}

void App::onDoubleCtrl(const KeyListener::Tap& tap)
{
    const std::uint64_t now = ::GetTickCount64();
    const std::uint64_t pressedAt = tickTime(tap.time, now);
    // Which listener told of it, and when: late by the listener, or by this
    // thread (queue_ms), GitHub #111.
    beginTrigger(TriggerSource::DoubleTap, pressedAt,
        TriggerJournal::Told {tap.from == KeyListener::Tap::From::Helper  ? "helper"
                : tap.from == KeyListener::Tap::From::OwnBackup ? "own-backup"
                                                                : "own",
            static_cast<std::int64_t>(static_cast<std::int32_t>(tap.toldAt - tap.time)), tap.queuedMs, tap.keys});
    ForegroundFacts facts = foreground::facts();
    // Hidden by Windows as the user typed ("hide pointer while typing"),
    // not by a game: the mouse is not taken (GitHub #111).
    if (facts.cursorHidden && m_pointerWatch)
        facts.cursorHiddenByTyping = m_pointerWatch->hiddenByTyping();
    const IgnoreReason reason = doubleCtrlIgnoreReason(facts,
        {m_settings.doubleCtrlPauseInGames, m_settings.doubleCtrlPauseInFullScreen, m_settings.doubleCtrlExcludedApps});
    if (reason == IgnoreReason::None) {
        if (tapkey::matches(m_settings.clipboardTapKey(), tap.key) || m_settings.doubleTapAction == u"clipboard") {
            toggleClipboard(tickTime(tap.firstPress.value_or(tap.time), now));
            return;
        }
        if (m_settings.doubleTapAction != u"launcher") {
            m_triggers->decided("plugin-action");
            if (!invokePluginAction(m_settings.doubleTapAction)) {
                m_messages->showNotification(tr("双击动作暂不可用"),
                    tr("请启用对应插件，并在“快捷键”的双击设置中重新选择动作。"));
            }
            return;
        }
        // Pressed again or not by where it began (seenBy): a double tap made
        // again just before the launcher came, as nothing had, ends after it,
        // and judged by its release it closed what had just come (GitHub
        // #111). By its release when its first press is not known (an older
        // UIAccess listener's word).
        toggleLauncher(true, tickTime(tap.firstPress.value_or(tap.time), now));
        return;
    }
    // Nothing shown over a game. The log says why, for "double Ctrl does nothing".
    static const char* const why[] {"", "it is in the list", "it is full screen", "it is in exclusive full screen",
        "it has taken the mouse (cursor hidden by it, and confined, captured or full screen)"};
    static const char* const names[] {"", "listed", "full-screen", "exclusive-full-screen", "mouse-taken"};
    m_triggers->ignored(names[static_cast<int>(reason)],
        static_cast<std::uint8_t>((facts.coversMonitor ? TriggerJournal::kCovers : 0)
            | (facts.exclusiveFullScreen ? TriggerJournal::kExclusive : 0)
            | (facts.cursorHidden ? TriggerJournal::kHidden : 0) | (facts.cursorConfined ? TriggerJournal::kConfined : 0)
            | (facts.cursorCaptured ? TriggerJournal::kCaptured : 0)
            | (facts.cursorHiddenByTyping ? TriggerJournal::kTyping : 0)));
    const QString key = facts.program + u' ' + QString::number(static_cast<int>(reason));
    if (!m_doubleCtrlIgnoredLogged.contains(key)) {
        m_doubleCtrlIgnoredLogged.append(key);
        qWarning().noquote() << "Double Ctrl ignored over" << facts.program << "as"
                             << why[static_cast<int>(reason)];
    }
}

void App::toggleLauncher(bool byShortcut, std::optional<std::uint64_t> pressedAt)
{
    const std::uint64_t at = pressedAt.value_or(::GetTickCount64());
    const auto decided = [this](const char* action, std::optional<TriggerWindow> coming = std::nullopt) {
        if (m_triggers)
            m_triggers->decided(action, coming);
    };
    // The clipboard in front: back into the box it came from, or over to searching.
    if (clipboardInCharge()) {
        // Pressed before it was there to be seen (GitHub #111): it stays.
        if (!seenBy(m_clipRevealedAt, at)) {
            decided("clipboard-stays");
            return;
        }
        if (m_clipboard->field()) {
            m_clipboard->dismiss();
            decided("clipboard-back");
            return;
        }
        hideClipboard();
    }
    // In front of a file dialog: into its search bar, and back.
    if (m_dialogBar && m_dialogBar->isShown()) {
        m_dialogBar->toggleFocus();
        decided("dialog-bar");
        return;
    }
    // Pressed again (ShortcutAgain): the box becomes the panel, as with Ctrl+E.
    // The tray and the command line say "toggle" and keep closing it. Not a
    // press made before it was there to be seen (seenBy): one that waited
    // behind a slow opening, or was made again because nothing came, closed
    // the launcher the first had just opened (GitHub #111).
    switch (shortcutAction(launcherShown(), m_window->isActive(), m_launcher->panel(),
        byShortcut && m_settings.shortcutAgain == u"panel", seenBy(m_launcherRevealedAt, at))) {
    case ShortcutAction::Hide:
        hideLauncher();
        decided("hide");
        break;
    case ShortcutAction::ExpandPanel:
        setPanel(true);
        decided("panel");
        break;
    case ShortcutAction::Raise:
        // Coming, or up already: to the front as it is, neither placed again nor closed.
        toFront(m_window);
        if (refuseFrontForTest() == RefuseFront::No)
            m_window->requestActivate();
        decided("raise");
        break;
    case ShortcutAction::Show:
        decided("show", TriggerWindow::Launcher);
        showLauncher();
        if (!m_launcherReveal.pending()) // up already (behind a window, sliding out): seen now
            openingSeen(TriggerWindow::Launcher);
        break;
    }
}

void App::toggleClipboard(std::optional<std::uint64_t> pressedAt)
{
    // Again in front: back to the field it was opened from, or hidden. Pinned
    // and up, it closes too, its keys here or not: after a paste they are the
    // program's again, so Esc goes there, and the key that opened it is the
    // one left to close it (GitHub #550). Not by a press made before it was
    // there to be seen (seenBy, GitHub #111): it comes, and stays.
    const bool pinnedUp = m_clipboard->pinned() && m_clipWindow && m_clipWindow->isVisible() && !m_clipPrewarming.load();
    if ((clipboardInCharge() || pinnedUp) && seenBy(m_clipRevealedAt, pressedAt.value_or(::GetTickCount64()))) {
        // Told apart from the panel going by itself ("clipboard-hidden" says "asked" for both, GitHub #452).
        diagnostics::record(u"clipboard-shortcut-again"_s,
            {{u"shown_ms"_s, static_cast<qint64>(::GetTickCount64() - m_clipOver.at)}, {u"focus_taken"_s, m_clipOver.focusTaken},
                {u"pinned"_s, pinnedUp}, {u"routed"_s, static_cast<bool>(m_keyRouter)}});
        if (pinnedUp)
            m_clipboard->close(); // as Esc
        else
            m_clipboard->dismiss();
        if (m_triggers)
            m_triggers->decided("clipboard-back");
        return;
    }
    if (m_triggers) // in front and still coming: it comes, as it is
        m_triggers->decided(clipboardInCharge() ? "raise" : "show", TriggerWindow::Clipboard);
    showClipboard();
    if (m_clipWindow && !m_clipReveal.pending()) // up already
        openingSeen(TriggerWindow::Clipboard);
}

void App::beginTrigger(TriggerSource source, std::uint64_t pressedAt, std::optional<TriggerJournal::Told> told)
{
    if (!m_triggers)
        m_triggers = std::make_unique<TriggerJournal>();
    TriggerJournal::Context context;
    context.helper = m_keyListener && m_keyListener->serviceActive();
    // Emptied since a window was last seen (not just since the launcher's
    // last warming: IdleTrim::trimmed()).
    const qint64 trimmedAt = m_idleTrim ? m_idleTrim->lastTrim().atMs : 0;
    context.trimmed = trimmedAt > std::ranges::max(m_openingSeenMs);
    context.rawInput = rawInputState();
    context.told = told;
    // What the window needs to come up (HotPages) stayed when the rest was
    // given back; read back while this opening starts all the same (GitHub
    // #265): taken by Windows while memory was short, it is on the disk;
    // still in memory, that costs next to nothing. This window's first
    // opening since the memory was given back tells what else it uses, once
    // it is seen.
    const bool clipboard = source == TriggerSource::ClipboardHotkey || source == TriggerSource::WinV;
    const TriggerWindow window = clipboard ? TriggerWindow::Clipboard : TriggerWindow::Launcher;
    const std::size_t idx = static_cast<std::size_t>(window);
    const std::uint64_t lastActive = m_lastActivityMs[idx];
    const std::uint64_t idleMs = lastActive > 0 && pressedAt >= lastActive ? pressedAt - lastActive : 0;
    context.idleSec = lastActive > 0 ? static_cast<std::int64_t>(idleMs / 1000) : -1;
    const std::shared_ptr<HotPages>& pages = clipboard ? m_clipPages : m_launcherPages;
    const std::size_t hotBytes = pages ? pages->bytes() : 0;
    if (pages)
        context.hotMb = static_cast<int>(hotBytes >> 20);
    // Not on immediate warm reopens unless IdleTrim ran, the window sat idle
    // >= 15 s, or Windows silently trimmed the working set below the kept pages.
    bool shouldPrefetch = context.trimmed || idleMs >= 15'000;
    if (!shouldPrefetch && hotBytes > 0) {
        PROCESS_MEMORY_COUNTERS counters {};
        counters.cb = sizeof counters;
        shouldPrefetch = !::GetProcessMemoryInfo(::GetCurrentProcess(), &counters, sizeof counters)
            || counters.WorkingSetSize < hotBytes;
    }
    // The launcher: then what its first search reads of the file index too
    // (FileIndex::prefetchSearch), as the window comes. Given back with the
    // rest, or taken by Windows while it was short of memory, it came from
    // the disk a page at a time as the search went through it: 4.4 s on a
    // busy computer (GitHub #471).
    const std::shared_ptr<FileIndex> index = !clipboard && shouldPrefetch && m_index ? m_index->index() : nullptr;
    // And, while Windows is short of memory, what the use needs after that
    // (m_usePages): it stayed, unless Windows took it all the same.
    const PageSet use = !clipboard && shouldPrefetch && m_usePages && m_idleTrim && m_idleTrim->shortOfMemory()
        ? m_usePages->pages() : PageSet();
    if (shouldPrefetch) {
        // And Windows asked how many pages this process has read from the
        // disk so far, for the journal: what a slow opening waited for.
        context.hardFaultsAtPress = std::make_shared<std::atomic<std::int64_t>>(-1);
        std::thread([kept = hotBytes > 0 ? pages->pages() : PageSet(), use, index, hard = context.hardFaultsAtPress] {
            hard->store(memory::hardFaults());
            kept.prefetch();
            if (index) {
                const auto lock = index->longReadLock();
                index->prefetchSearch();
            }
            use.prefetch();
        }).detach();
    }
    m_recordPages = trimmedAt > m_openingSeenMs[idx] ? pages : nullptr;
    if (!clipboard)
        m_recordUse = m_recordPages != nullptr;
    m_triggers->begin(source, pressedAt, context);
}

void App::openingSeen(TriggerWindow window, bool deferWarmup, bool timedOut)
{
    if (m_triggers)
        m_triggers->seen(window, timedOut);
    m_openingSeenMs[static_cast<std::size_t>(window)] = QDateTime::currentMSecsSinceEpoch(); // IdleTrim::LastTrim's clock
    m_lastActivityMs[static_cast<std::size_t>(window)] = ::GetTickCount64();
    if (!deferWarmup)
        finishOpeningWarmup(window);
}

void App::finishDeferredLauncherRefresh()
{
    const bool shares = std::exchange(m_deferredSharesLook, false);
    if (!launcherShown())
        return;
    if (shares && m_index)
        m_index->shares().lookedAt(); // a WebDAV server stopped meanwhile shows as offline (GitHub #114)
    if (m_launcher)
        m_launcher->finishShownRefresh();
}

void App::finishOpeningWarmup(TriggerWindow window)
{
    // The file index's pages back, before the first search needs them
    // (IdleTrim, FileIndex::warm). Once the opening slide has finished, not
    // while the window comes in: tens of thousands of page faults on another
    // thread competed with the window's reveal and opening animation. Also
    // warm after 5+ min idle in case Windows aged out pages on its own.
    const bool isLauncher = window == TriggerWindow::Launcher;
    const bool longIdle = isLauncher && std::exchange(m_launcherWasLongIdle, false);
    const bool shouldWarm = isLauncher && m_index && m_index->index()
        && ((m_idleTrim && m_idleTrim->takeTrimmed()) || longIdle);
    // Its first opening since the memory was given back: what is in memory
    // now and was not kept came back for it, or for what ran meanwhile
    // (HotPages tells them apart). Snapshot BEFORE running deferred refreshes
    // or index warming so search buffers do not bloat HotPages.
    const std::shared_ptr<HotPages>& own = window == TriggerWindow::Clipboard ? m_clipPages : m_launcherPages;
    if (m_recordPages && m_recordPages == own) {
        QPointer<App> self(this);
        std::thread([self, isLauncher, shouldWarm, pages = std::exchange(m_recordPages, nullptr),
                        launcher = m_launcherPages, clipboard = m_clipPages, bar = m_barPages, use = m_usePages,
                        index = m_index ? m_index->index() : nullptr] {
            const PageSet resident = PageSet::resident();
            if (isLauncher && self)
                QMetaObject::invokeMethod(self, &App::finishDeferredLauncherRefresh, Qt::QueuedConnection);
            pages->pruneUncommitted();
            // Not what stayed for the use after the opening (m_usePages, while
            // Windows is short of memory): in memory now, it would pass for
            // what the opening brought back, and stay at all times from then on.
            pages->learn(notKeptYet(resident, {launcher.get(), clipboard.get(), bar.get(), use.get()}, index));
            if (shouldWarm && index) {
                const auto lock = index->longReadLock();
                index->warm();
            }
        }).detach();
        return;
    }
    if (isLauncher)
        finishDeferredLauncherRefresh();
    if (shouldWarm && m_index && m_index->index()) {
        std::thread([index = m_index->index()] {
            const auto lock = index->longReadLock();
            index->warm();
        }).detach();
    }
}

// A double tap that came to nothing (KeyListener::Note): in the journal, a
// few an hour (JournalBudget). The key by name; nothing typed.
void App::journalTapNote(const KeyListener::Note& note)
{
    if (!m_tapNotes.take(true, ::GetTickCount64()))
        return;
    const bool alt = note.key == VK_LMENU || note.key == VK_RMENU;
    const bool shift = note.key == VK_LSHIFT || note.key == VK_RSHIFT;
    const bool right = note.key == VK_RCONTROL || note.key == VK_RMENU || note.key == VK_RSHIFT;
    QJsonObject details {
        {u"key"_s, QString::fromLatin1(alt ? "alt" : shift ? "shift" : "ctrl")},
        {u"side"_s, QString::fromLatin1(right ? "right" : "left")},
        {u"ms"_s, static_cast<qint64>(note.ms)},
    };
    if (note.kind == KeyListener::Note::Kind::NearMiss) {
        details.insert(u"reason"_s, QString::fromLatin1(DoubleTapDetector::name(note.miss)));
        if (note.by != DoubleTapDetector::Cause::None) // what spoiled it, never which key
            details.insert(u"by"_s, QString::fromLatin1(DoubleTapDetector::name(note.by)));
    } else
        details.insert(u"reason"_s, note.kind == KeyListener::Note::Kind::Late ? u"late"_s
                : note.kind == KeyListener::Note::Kind::Switched               ? u"window-switched"_s
                                                                               : u"set-aside"_s);
    if (m_tapNotes.skipped() > 0)
        details.insert(u"skipped"_s, m_tapNotes.skipped());
    diagnostics::record(note.kind == KeyListener::Note::Kind::NearMiss ? u"double-tap-near-miss"_s
                                                                       : u"double-tap-dropped"_s,
        details);
}

win::Front App::toFront(QWindow* window)
{
    QElapsedTimer timer;
    timer.start();
    win::Front front = win::Front::Refused;
    if (const RefuseFront refuse = window == m_window ? refuseFrontForTest() : RefuseFront::No; refuse == RefuseFront::No) {
        front = win::bringToFront(window, window == m_clipWindow ? win::ShellFlyout::Preserve : win::ShellFlyout::Dismiss);
    } else if (const HWND hwnd = reinterpret_cast<HWND>(window->winId()); ::GetForegroundWindow() == hwnd) {
        front = win::Front::Already; // clicked into meanwhile: Windows let it
    } else {
        // Shown, not in front; with "active", the active window of this
        // thread all the same, as a refused SetForegroundWindow leaves it.
        if (!::IsWindowVisible(hwnd))
            ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        if (refuse == RefuseFront::ActiveHere)
            ::SetActiveWindow(hwnd);
        qWarning() << "Could not bring the window to the front (WINSHUN_TEST_REFUSE_FRONT)";
    }
    const double frontMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
    if (m_triggers && m_triggers->open())
        m_triggers->front(front, frontMs);
    // For keys typed in the Start menu or a folder, with what was closed for
    // it: that is where their wait for the launcher goes when it is long.
    if (window == m_window && !m_handoff.surface.isEmpty() && frontMs >= m_handoff.front.value(u"ms"_s).toDouble()) {
        static constexpr const char* kHow[] {"already", "direct", "input", "refused"};
        const win::FrontWork work = win::lastFrontWork();
        m_handoff.front = {{u"how"_s, QString::fromLatin1(kHow[static_cast<int>(front)])},
            {u"ms"_s, std::round(frontMs * 10) / 10},
            {u"flyoutEscs"_s, work.flyoutEscs},
            {u"flyoutMs"_s, work.flyoutMs}};
        if (!work.view.isEmpty()) {
            m_handoff.front.insert(u"view"_s, work.view);
            m_handoff.front.insert(u"viewMs"_s, work.viewMs);
        }
    }
    if (front == win::Front::Refused)
        recordFrontRefused(window);
    if (window == m_window && front == win::Front::Refused) {
        watchStrandedLauncher();
        startLauncherRouting(); // GitHub #203: its keys through a hook of its own meanwhile
    } else if (window == m_window) {
        stopLauncherRouting(); // in front: its keys are its own again
    }
    return front;
}

App::RefuseFront App::refuseFrontForTest()
{
    static const RefuseFront refuse = [] {
        const QByteArray value = qgetenv("WINSHUN_TEST_REFUSE_FRONT");
        return value.isEmpty() || value == "0" ? RefuseFront::No
            : value == "active"                ? RefuseFront::ActiveHere
                                               : RefuseFront::Never;
    }();
    return refuse;
}

// GitHub #203 (Windows 10, Explorer in front): the hotkey's grant, the empty
// input and the keys typed again were all refused there, and the log said
// only that. The rights of the program in front and Win顺's own (UIPI: a
// higher one there drops what Win顺 sends, SendInput telling nothing), a
// menu or move of its on (GUITHREADINFO's flags), its window hung, the
// foreground lock and how long since the last input; whether Win顺 may set
// the foreground now; and one more input that does nothing, sent now, with
// SendInput's word on it (the error cleared first) and whether it gave that
// right. No keys, titles, folders or file names.
void App::recordFrontRefused(QWindow* window)
{
    if (!m_frontRefusals.take(true, ::GetTickCount64()))
        return;
    const HWND front = ::GetForegroundWindow();
    DWORD pid = 0;
    const DWORD thread = front ? ::GetWindowThreadProcessId(front, &pid) : 0;
    wchar_t className[256] {};
    if (front)
        ::GetClassNameW(front, className, static_cast<int>(std::size(className)));
    GUITHREADINFO info {sizeof info};
    const bool infoRead = thread && ::GetGUIThreadInfo(thread, &info);
    DWORD lockTimeout = 0;
    const bool lockRead = ::SystemParametersInfoW(SPI_GETFOREGROUNDLOCKTIMEOUT, 0, &lockTimeout, 0);
    LASTINPUTINFO last {sizeof last};
    const bool lastRead = ::GetLastInputInfo(&last);
    const DWORD now = ::GetTickCount();
    const HWND hwnd = window ? reinterpret_cast<HWND>(window->winId()) : nullptr;
    ::SetLastError(0);
    const bool may = ::AllowSetForegroundWindow(::GetCurrentProcessId());
    const DWORD mayError = may ? 0 : ::GetLastError();
    INPUT nothing {};
    nothing.type = INPUT_MOUSE;
    nothing.mi.dwExtraInfo = kOwnInput;
    ::SetLastError(0);
    const UINT inserted = ::SendInput(1, &nothing, sizeof nothing);
    const DWORD insertError = ::GetLastError();
    const bool mayAfter = ::AllowSetForegroundWindow(::GetCurrentProcessId());
    QJsonObject details {
        {u"window"_s, window == m_window ? u"launcher"_s : window == m_clipWindow ? u"clipboard"_s : u"other"_s},
        {u"front_class"_s, QString::fromWCharArray(className)},
        {u"front_program"_s, front ? foreground::programOf(front) : QString()},
        {u"front_rights"_s, pid ? diagnostics::rightsOf(pid) : QJsonObject()},
        {u"own_rights"_s, diagnostics::rightsOf(0)},
        {u"front_hung"_s, front && ::IsHungAppWindow(front)},
        {u"front_flags"_s, infoRead ? u"0x%1"_s.arg(info.flags, 0, 16) : u"unknown"_s},
        {u"active_here"_s, hwnd && ::GetActiveWindow() == hwnd}, // refused, but the active window of its thread
        {u"lock_timeout_ms"_s, lockRead ? static_cast<qint64>(lockTimeout) : -1},
        {u"idle_ms"_s, lastRead ? static_cast<qint64>(now - last.dwTime) : -1},
        {u"may_set_front"_s, may},
        {u"may_set_front_error"_s, static_cast<qint64>(mayError)},
        {u"nothing_inserted"_s, static_cast<qint64>(inserted)},
        {u"nothing_error"_s, static_cast<qint64>(insertError)},
        {u"may_set_front_after"_s, mayAfter},
    };
    if (m_frontRefusals.skipped() > 0)
        details.insert(u"skipped"_s, m_frontRefusals.skipped());
    diagnostics::record(u"front-refused"_s, details);
}

void App::watchStrandedLauncher()
{
    // A button held now (the press on the box that asked for it) is not a
    // press elsewhere: only one that comes after.
    m_strandedPress = (::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) | ::GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
    m_strandedWatch.start();
}

void App::checkStrandedLauncher()
{
    // A refused activation may leave Qt active only in this thread, or may
    // never activate it at all (#140). Both need dismissal on an outside
    // click: a window that was never active gets no activeChanged(false).
    const HWND hwnd = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    if (!hwnd || !m_window->isVisible() || m_launcherClosing || ::GetForegroundWindow() == hwnd) {
        m_strandedWatch.stop();
        return;
    }
    const bool down = (::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) | ::GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
    if (!down || m_strandedPress) {
        m_strandedPress = down;
        return;
    }
    m_strandedPress = true;
    // A press on a window of ours (the launcher, Win顺's box on the taskbar,
    // a menu of ours) is for that window; anywhere else (the rest of the
    // taskbar, which is in front already: no change of the front to hear
    // of) is a click elsewhere.
    POINT at {};
    ::GetCursorPos(&at);
    DWORD pid = 0;
    ::GetWindowThreadProcessId(::WindowFromPoint(at), &pid);
    if (pid == ::GetCurrentProcessId())
        return;
    m_strandedWatch.stop();
    qWarning().noquote() << "Launcher: not in front (Windows refused), a press elsewhere: as if it lost the focus";
    stopLauncherRouting(); // its router tells of the press too, unless Windows dropped its hook
    launcherLostFront();
    updateNumberKeys();
}

// Double tap works only while the keyboard's Raw Input comes to the
// listener's window (KeyListener): ok, none (gone; it is set aside on
// purpose while TypeToSearch holds keys, or a shortcut is recorded), other
// (another window of ours took it), unknown (Windows could not say).
const char* App::rawInputState() const
{
    if (!m_keyListener || !m_settings.anyDoubleTap())
        return "off";
    const KeyboardRawInput raw = keyboardRawInput();
    if (raw.error)
        return "unknown";
    if (!raw.registration)
        return "none";
    return raw.registration->hwndTarget == m_keyListener->window() ? "ok" : "other";
}

void App::watchCopies()
{
    if (m_messages)
        m_messages->watchClipboard(m_settings.clipboardFillSeconds > 0);
    if (m_settings.clipboardFillSeconds <= 0)
        m_copiedAt.invalidate();
}

// The clipboard changed (MessageWindow, while the setting is on). Another
// program's copy counts: what Win顺 puts there itself (a path copied from a
// row, an entry pasted from the history) is not asked about.
void App::copyNoticed()
{
    DWORD process = 0;
    if (const HWND owner = ::GetClipboardOwner())
        ::GetWindowThreadProcessId(owner, &process);
    if (process == ::GetCurrentProcessId())
        m_copiedAt.invalidate();
    else
        m_copiedAt.start();
}

// The words to open the search box with: one line copied within the
// setting's seconds, once (the next opening is empty again).
QString App::copiedJustNow()
{
    if (!m_copiedAt.isValid())
        return {};
    const bool fresh = m_copiedAt.elapsed() <= m_settings.clipboardFillSeconds * 1000ll;
    m_copiedAt.invalidate();
    return fresh ? searchFillOf(QGuiApplication::clipboard()->text()) : QString();
}

void App::showLauncher(const QString& asked, const std::optional<taskbar::Spot>& spot, bool inBox, QScreen* on, HWND avoid,
    bool inside, const RECT& orInto, bool asPanel)
{
    if (!m_window)
        return;
    m_pendingSettings.reset();
    reconcileScreenScale("launcher");
    // Opened for nothing in particular just after a copy (GitHub #171): the
    // copy is what is searched, selected so that typing replaces it.
    const bool mayFill = asked.isEmpty() && !avoid && !asPanel && !(m_launcher->pinned() && launcherShown());
    const QString query = mayFill ? copiedJustNow() : asked;
    const bool filled = asked.isEmpty() && !query.isEmpty();
    // show()/activation and forceActiveFocus() emit signals synchronously.
    // They may call deliverTyping before handleShown selects the old words
    // or caretRequested places the caret; replay then loses the first key.
    // The typing callers deliver again after this preparation has finished.
    QScopedValueRollback opening(m_launcherOpening, true);
    m_typedRows = TypedRows::No; // showFolderSearch sets it after
    m_typedRowsCap.stop();
    m_namesRevealWait.stop();
    m_deferredSharesLook = false;
    {
        const std::uint64_t nowTick = ::GetTickCount64();
        const std::uint64_t lastLauncher = m_lastActivityMs[static_cast<std::size_t>(TriggerWindow::Launcher)];
        m_launcherWasLongIdle = lastLauncher > 0 && nowTick >= lastLauncher && (nowTick - lastLauncher) >= 300'000;
    }
    m_launcher->setFolderSearch(avoid && (inside || !::IsRectEmpty(&orInto)));
    cancelTypingSelection();
    hideSelectionMark();
    m_typingOrigin = {}; // opened anew: set again by typingFolderKnown when that is why
    if (!query.isEmpty())
        m_launcher->setTypingFolder({}); // a path given ("search here") is searched alone, as typed (GitHub #110)
    hideClipboard(false); // from under its search box: searching again
    // Each time it is asked for, pinned and up already too: English once its
    // field has the focus (lettersOnOpen). A click into it is not asked for.
    armLettersOnOpen();
    m_boxPressGrace.stop();
    m_launcherShown.start();
    m_launcherShownHandle = reinterpret_cast<HWND>(m_window->winId());
    m_frontTakenBack = 0;
    m_pinnedStacking.inFront();
    applyLauncherPin(); // left not topmost by a pin of before, perhaps
    m_idleTrim->used();
    const HWND front = ::GetForegroundWindow();
    DWORD frontPid = 0;
    if (front)
        ::GetWindowThreadProcessId(front, &frontPid);
    const bool externalFront = front && frontPid != ::GetCurrentProcessId();
    if (!launcherShown()) { // what a screenshot of the history pastes into (jt, Enter)
        if (front != reinterpret_cast<HWND>(m_window->winId()))
            m_launcherTarget = front;
        m_runContextWindow = externalFront ? front : nullptr;
        ++m_contextFolderAsk;
        m_launcher->resetContextFolder();
    } else if (externalFront) {
        m_runContextWindow = front;
        ++m_contextFolderAsk;
        m_launcher->resetContextFolder();
    } else if (!query.isEmpty()) {
        ++m_contextFolderAsk;
        m_launcher->resetContextFolder();
    }
    if (m_launcher->pinned() && launcherShown()) {
        m_index->shares().lookedAt(); // a WebDAV server stopped meanwhile shows as offline (GitHub #114)
        if (asPanel)
            setPanel(true, true);
        // Pinned and up already, without the focus (or under another topmost
        // window): to the front where it stands, the words as they are. Not
        // placed again: that would take a window dragged aside back to its
        // spot, or the field into the taskbar's box.
        if (!query.isEmpty())
            m_launcher->setQuery(query);
        toFront(m_window);
        if (refuseFrontForTest() == RefuseFront::No)
            m_window->requestActivate();
        // Asked for with words or as the panel: shown anew. Else only back
        // in front, its list as it was left (Launcher::handleBroughtForward).
        if (query.isEmpty() && !asPanel)
            m_launcher->handleBroughtForward();
        else
            m_launcher->handleShown();
        QMetaObject::invokeMethod(m_window, "presentNumberHints");
        if (!query.isEmpty())
            emit m_launcher->caretRequested(static_cast<int>(query.size()), false);
        if (m_triggers)
            m_triggers->showDone();
        lettersOnOpen(); // active and focused already, nothing else to come
        return;
    }
    const bool wasClosing = std::exchange(m_launcherClosing, false); // back from on its way out
    m_launcher->setClosing(false);
    // Opened anew (not back from on its way out, not up already): as at its
    // first opening, if so set. Still hidden or cloaked until the rows for
    // it are drawn, so the old words and rows are never seen.
    if (m_settings.clearOnOpen && !wasClosing && (!m_window->isVisible() || m_prewarming.load()))
        m_launcher->startOver();
    // Nor there to be seen until then, however it went last (seenBy, GitHub #111).
    if (!m_window->isVisible() || m_prewarming.load())
        m_launcherRevealedAt.reset();
    const bool wasInBox = m_launcher->inTaskbarBox();
    // Pinned, it stays while the user works elsewhere: a window of its own,
    // with its own field, the box idle (see launcherPinnedChanged).
    m_launcherOverBox = inBox && m_searchBox && !m_launcher->pinned();
    // A narrow taskbar box has its input inside the popup, but still keeps
    // the taskbar's full start page. The preference itself stays unchanged.
    m_launcher->setPureSearch(m_settings.pureSearch && !m_launcherOverBox);
    m_launcher->setInTaskbarBox(m_launcherOverBox && m_searchBox->wide());
    updateSearchBoxLook();
    if (m_searchBox && !m_launcher->inTaskbarBox()) // opened elsewhere: the box is idle; over it, it looks open
        m_searchBox->setText({.active = m_launcherOverBox});
    else if (m_searchBox && wasClosing && wasInBox) // the field has not changed, nor said so again
        m_searchBox->setText(m_fieldShown);
    if (asPanel)
        setPanel(true, true); // lay out the full panel before its first visible frame
    if (m_launcher->panel()) {
        // Up as the panel (asked for again while it is): as it is.
    } else if (spot) {
        m_placement->attachTaskbar(*spot);
    } else {
        // On the monitor asked for, else the one under the mouse; where the
        // user last put it (see Placement).
        QScreen* screen = on ? on : QGuiApplication::screenAt(QCursor::pos());
        screen = screen ? screen : QGuiApplication::primaryScreen();
        RECT bounds {};
        const auto native = [](const RECT& r) { return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top); };
        if (avoid && ::GetWindowRect(avoid, &bounds)) {
            // Over an Opus file list: its lister's other lists and client
            // area are where it may reach when the list is too small for it.
            // Into Explorer's (orInto): within its window's client area.
            const bool orIntoList = !::IsRectEmpty(&orInto);
            const HWND root = inside || orIntoList ? ::GetAncestor(avoid, GA_ROOT) : nullptr;
            RECT client {};
            const bool framed = root && ::GetClientRect(root, &client)
                && ::ClientToScreen(root, reinterpret_cast<POINT*>(&client.left))
                && ::ClientToScreen(root, reinterpret_cast<POINT*>(&client.right));
            m_placement->avoidNative(orIntoList ? native(orInto) : native(bounds), screen, inside || orIntoList,
                inside && !orIntoList ? native(folderview::opusFileLists(root)) : QRect(), framed ? native(client) : QRect(), {},
                orIntoList);
        } else
            m_placement->placeOn(screen);
    }
    if (!query.isEmpty())
        m_launcher->setQuery(query);

    const bool prewarming = m_prewarming.exchange(false); // up already, cloaked
    if (wasClosing) {
        // Back from where it got to on its way out.
        if (!m_window->isActive()) {
            m_window->setProperty("arriving", true);
            win::expectActivation(m_window);
        }
        m_placement->slideIn();
    } else if (!m_window->isVisible() || prewarming) {
        // Shown cloaked: Windows would first put up the window as it looked
        // when it was hidden (old selection, old rows), then our repaint.
        // Revealed once a frame with the refreshed results is drawn.
        // Draw as active from the first frame (Main.arriving) so Mica does not
        // fade in over 250 ms after activation.
        m_window->setProperty("arriving", true);
        win::expectActivation(m_window);
        win::setCloaked(m_window, true);
        ++m_revealArmSeq;
        m_launcherReveal.begin();
    }
    m_window->show();
    toFront(m_window);
    m_launcherFrontTick = ::GetTickCount(); // input after this is not its own empty one (logLauncherLostFront)
    if (refuseFrontForTest() == RefuseFront::No)
        m_window->requestActivate();
    const bool cloakedReveal = m_launcherReveal.pending();
    if (cloakedReveal)
        m_deferredSharesLook = true;
    else
        m_index->shares().lookedAt();
    m_launcher->handleShown(cloakedReveal); // selects all that is typed; defers cold background refresh while cloaked
    if (!cloakedReveal)
        QMetaObject::invokeMethod(m_window, "presentNumberHints");
    if (!query.isEmpty() && !filled) // typed for the user (a folder, --query): words go after it
        emit m_launcher->caretRequested(static_cast<int>(query.size()), false);
    if (m_triggers)
        m_triggers->showDone();
    if (m_launcherReveal.pending()) {
        if (!m_launcher->waitingForNames())
            armReveal(); // rows already on screen, or 内容 refreshes in the background
        else
            m_namesRevealWait.start(); // cap how long we stay cloaked waiting for a cold search
    }
    lettersOnOpen(); // back from on its way out: it may have kept its focus
}

void App::showClipboard()
{
    m_pendingSettings.reset();
    if (!m_clipWindow && !createClipWindow())
        return;
    reconcileScreenScale("clipboard");
    m_idleTrim->used(); // it never takes the focus, which would tell IdleTrim
    // Digits that are Win顺's own shortcuts stay so (KeyRouter passes them
    // on): their rows show the chord struck through.
    m_clipboard->setNumberKeysLeft(ownNumberDigits(m_settings.clipboardNumberKeys));
    if (m_keyRouter) // up already, over the program that keeps the focus
        return;
    if (m_clipboard->pinned() && m_clipWindow->isVisible() && !m_clipPrewarming.load()) {
        engageClipboard(); // where it is, over whatever is in front now
        return;
    }
    const bool prewarming = m_clipPrewarming.exchange(false); // up already, cloaked
    bool keepFocus = false; // where it is, with the program it pastes into
    if (!m_clipWindow->isVisible() || prewarming) {
        m_clipWindow->setProperty("controllerEventsEnabled", true);
        m_clipWindow->setProperty("shellWidth", 0);
        m_clipDisplayWanted = false;
        m_clipRevealedAt.reset(); // there to be seen from its first frame on, however it went last (seenBy)
        // It pastes into what had the keyboard before it: a text field of
        // Win顺's own (read before the window takes the focus from it), or
        // else the window in front.
        QQuickItem* field = focusedField();
        m_clipboard->setField(field, field && field->window() == m_settingsWindow ? tr("输入框") : tr("搜索框"));
        // Task View (Win+Tab) in front: nothing of ours shows over it, and
        // there is nothing in it to paste into. Closed first, as Esc would;
        // the window it leaves in front is the one pasted into.
        const HWND foreground = win::closeShellView(::GetForegroundWindow());
        // What it opens over, for "clipboard-hidden": a game in exclusive full
        // screen leaves it for any window shown, and what its leaving does to
        // the front is told from the package (GitHub #452).
        const ForegroundFacts over = foreground::facts();
        m_clipOver = {.at = ::GetTickCount64(), .fullScreen = over.coversMonitor, .exclusive = over.exclusiveFullScreen};
        m_clipboard->setTarget(foreground);
        // As it opens, whatever closed it last (a close of Qt's own): pinned only when set so (打开时钉住).
        m_clipboard->setPinned(m_settings.clipboardKeepPinned);
        m_clipboard->setActive(true); // under the launcher's search box, it folds its rows away (Main.qml)
        m_clipboard->handleShown(); // the list alone again: its width as it opens
        const bool byCaret = m_settings.clipboardOpenAt == u"caret";
        const char* placedBy = "field"; // for the journal
        if (field && byCaret) {
            // Dropping down under the field's box (the launcher's search bar,
            // the bar by a file dialog, a box in the settings window).
            const QQuickItem* box = field->parentItem() ? field->parentItem() : field;
            m_clipPlacement->attach(QRectF(box->mapToGlobal(QPointF(0, 0)), box->size()).toAlignedRect());
        } else {
            // By the text caret in the program it pastes into, as Windows'
            // own clipboard opens; else by the mouse pointer, its top left
            // corner at the pointer's tip, as a menu. Or where its user last
            // put it (GitHub #376), on the monitor with the mouse as the
            // launcher: always the same place, the same size.
            const HWND target = paste::usableTarget(foreground);
            // A game in exclusive full screen has no caret to wait for.
            const bool overGame = panelTakesFocus(over);
            const std::optional<QRect> caret
                = target && byCaret && !overGame ? m_textCaret->find(target, kCaretWait) : std::nullopt;
            if (m_settings.clipboardOpenAt == u"last") {
                QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
                m_clipPlacement->placeOn(screen ? screen : QGuiApplication::primaryScreen());
                placedBy = "last";
            } else if (caret) {
                m_clipPlacement->attachNative(*caret);
                placedBy = "caret";
            } else {
                m_clipPlacement->attach(QRect(QCursor::pos(), QSize(1, 0)));
                placedBy = "pointer";
            }
            // As Windows' own: that program stays in front, whatever closes
            // without the focus stays open there (VS Code's command palette,
            // a browser's suggestions), the caret stays where the paste goes.
            // Search/Start must keep their input field too (#179). They can
            // cover ordinary topmost windows, so put the clipboard beside
            // the flyout instead of dismissing it to get the foreground.
            //
            // The caret was waited for: another window may be in front by
            // now (one that was only passing as the hotkey came). The keys
            // are routed from the one there now, and the paste goes to it;
            // over the earlier one the window would take no key at all
            // (GitHub #86).
            const HWND front = ::GetForegroundWindow();
            const HWND routed = front == foreground ? target : paste::usableTarget(front);
            if (front != foreground)
                m_clipboard->setTarget(front);
            const bool shellFlyout = win::isShellFlyout(front);
            m_clipDisplayWanted = shellFlyout && m_clipDisplay && m_clipDisplay->ready();
            // Over a game in exclusive full screen it takes the focus instead:
            // nothing shows over that screen, and Windows 10 leaves the game
            // there for a window that asks for nothing, the panel up unseen
            // with the game's keys (GitHub #452). Taking the focus brings the
            // game out of full screen, on every Windows alike; a paste or Esc
            // gives it the front back (Clipboard::dismiss).
            m_clipOver.focusTaken = overGame && routed && front == foreground;
            keepFocus = !m_clipOver.focusTaken && routed && (startKeyRouting(routed) || shellFlyout);
            if (m_clipOver.focusTaken)
                m_clipboard->setTargetLeft(true);
            if (shellFlyout && !m_clipDisplayWanted)
                avoidClipboardShellFlyout(front);
        }
        m_clipboard->handlePlaced(); // the preview, if left open: as wide as there is room for here
        // For "it opens in the wrong place": by the pointer where the caret
        // was asked for means that program told of none.
        diagnostics::record(u"clipboard-placed"_s,
            {{u"asked"_s, m_settings.clipboardOpenAt}, {u"by"_s, QLatin1StringView(placedBy)}, {u"over"_s, over.program}});
        // Draw as active from the first frame (ClipboardWindow.arriving) so Mica
        // does not fade in over 250 ms after activation.
        if (!keepFocus)
            m_clipWindow->setProperty("arriving", true);
        win::expectActivation(m_clipWindow);
        // Cloaked until its first frame: Windows would first put up the
        // window as it looked when it was hidden, then our repaint.
        win::setCloaked(m_clipWindow, true);
        m_clipReveal.begin();
        if (m_triggers)
            m_triggers->armed(TriggerWindow::Clipboard);
        m_clipReveal.arm();
    }
    if (keepFocus) {
        m_clipFrame->setNoActivate(true);
        m_clipWindow->setProperty("_q_showWithoutActivating", true);
        m_clipWindow->show();
        m_clipWindow->setProperty("_q_showWithoutActivating", QVariant());
        const HWND panel = reinterpret_cast<HWND>(m_clipWindow->winId());
        // STARTF_USESHOWWINDOW/SW_HIDE can override Qt's first show while
        // Qt already reports visible. Recover without activating the target.
        if (!::IsWindowVisible(panel))
            ::ShowWindow(panel, SW_SHOWNOACTIVATE);
        // On top of the other topmost windows, as an activated one would be.
        ::SetWindowPos(panel, HWND_TOPMOST, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (m_triggers)
            m_triggers->showDone();
        return;
    }
    m_clipWindow->show();
    const bool inFront = toFront(m_clipWindow) != win::Front::Refused;
    m_clipWindow->requestActivate();
    if (m_triggers)
        m_triggers->showDone();
    if (!m_clipOver.focusTaken)
        return;
    // In front, the game is asked off the screen: left to itself, a game may
    // keep the screen for seconds after losing the focus, the panel up behind
    // it unseen and its user pressing the shortcut again, which closes it
    // (GitHub #452). Minimized without a word to the game's thread waited for
    // (a game that is busy), and without activating anything: the panel keeps
    // the front. Esc or a paste brings the game back (Clipboard::dismiss).
    const HWND game = m_clipboard->target();
    const bool asked = inFront && game && !::IsIconic(game) && ::ShowWindowAsync(game, SW_SHOWMINNOACTIVE);
    diagnostics::record(u"clipboard-over-exclusive"_s, {{u"front"_s, inFront}, {u"minimize_asked"_s, asked}});
    // Refused the front: the game keeps its screen and its keys, and the
    // panel would stay up where nobody sees it.
    if (!inFront)
        hideClipboard(true, "front-refused");
}

bool App::takeClipboardFrontBack()
{
    // Gone already: Esc or a paste brought the game back (Clipboard::dismiss).
    if (!m_clipOver.focusTaken || !m_clipWindow || !m_clipWindow->isVisible() || m_clipPrewarming.load())
        return false;
    const HWND frontWindow = ::GetForegroundWindow();
    // Qt can deliver the queued deactivation after the native window recovered.
    if (frontWindow == reinterpret_cast<HWND>(m_clipWindow->winId()))
        return true;
    const HWND target = m_clipboard->target();
    const auto held = [](int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; };
    const FrontTaker taker = foreground::takerOf(frontWindow, target);
    LASTINPUTINFO last {sizeof last};
    const bool openingInputOnly = ::GetLastInputInfo(&last)
        && static_cast<std::int32_t>(last.dwTime - static_cast<DWORD>(m_clipOver.at))
            <= static_cast<std::int32_t>(kClipboardHotkeyReleaseMs);
    const bool shellFlyout = taker == FrontTaker::Other && win::isShellFlyout(frontWindow);
    const auto heldInput = static_cast<HeldInput>(
        (held(VK_LBUTTON) || held(VK_RBUTTON) || held(VK_MBUTTON) ? kHeldMouse : 0) | (held(VK_MENU) ? kHeldAlt : 0)
        | (held(VK_LWIN) || held(VK_RWIN) ? kHeldWin : 0));
    // The shortcut that opens it, as its settings name it ("Win+Alt+V").
    const auto openingShortcut = static_cast<HeldInput>(
        (m_clipboardShortcut.contains(u"Alt"_s, Qt::CaseInsensitive) ? kHeldAlt : 0)
        | (m_clipboardShortcut.contains(u"Win"_s, Qt::CaseInsensitive) ? kHeldWin : 0));
    const PanelFocusLoss loss {.focusTaken = true,
        .targetMinimized = target && ::IsIconic(target),
        .taker = taker,
        .inputHeld = heldSaysElsewhere(heldInput, openingShortcut),
        .openingInputOnly = openingInputOnly,
        .shownMs = ::GetTickCount64() - m_clipOver.at,
        .takenBack = m_clipOver.takenBack};
    if (shellFlyout || !panelTakesFrontBack(loss)) {
        diagnostics::record(u"clipboard-game-focus-loss"_s,
            {{u"taker"_s, QString::fromLatin1(frontTakerName(loss.taker))}, {u"shown_ms"_s, static_cast<qint64>(loss.shownMs)},
                {u"target_minimized"_s, loss.targetMinimized}, {u"input_held"_s, loss.inputHeld},
                {u"held"_s, QString::fromLatin1(heldInputName(heldInput))},
                {u"opening_input_only"_s, loss.openingInputOnly}, {u"shell_flyout"_s, shellFlyout},
                {u"taken_back"_s, loss.takenBack}});
        return false;
    }
    ++m_clipOver.takenBack;
    const bool front = toFront(m_clipWindow) != win::Front::Refused;
    diagnostics::record(u"clipboard-kept"_s,
        {{u"from"_s, u"inactive"_s}, {u"taker"_s, QString::fromLatin1(frontTakerName(loss.taker))},
            {u"shown_ms"_s, static_cast<qint64>(loss.shownMs)}, {u"over_exclusive"_s, m_clipOver.exclusive},
            {u"front"_s, front}});
    if (!front)
        return false; // refused: up where nobody sees it, with no keys
    m_clipWindow->requestActivate();
    return true;
}

bool App::clipboardInCharge() const
{
    return m_clipWindow && m_clipWindow->isVisible() && !m_clipPrewarming.load()
        && (m_clipWindow->isActive() || m_keyRouter || (m_clipDisplay && m_clipDisplay->active()
            && ::GetForegroundWindow() == m_clipDisplay->handle()));
}

void App::avoidClipboardShellFlyout(HWND foreground)
{
    const QRect rect = win::shellFlyoutBounds(foreground);
    if (rect.isEmpty())
        return;
    const HMONITOR monitor = ::MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
    QScreen* screen = screenOf(monitor);
    MONITORINFO info {sizeof info};
    if (screen && ::GetMonitorInfoW(monitor, &info)) {
        const qreal scale = screen->devicePixelRatio();
        const int vertical = std::max(rect.top() - info.rcWork.top, info.rcWork.bottom - rect.y() - rect.height());
        if (vertical < m_clipWindow->minimumHeight() * scale + 12 * scale) {
            const int beside = std::max(rect.left() - info.rcWork.left, info.rcWork.right - rect.x() - rect.width());
            m_clipWindow->setProperty("shellWidth", std::max(240, int(std::floor(beside / scale)) - 12));
        }
    }
    m_clipPlacement->avoidNative(rect, screen);
}

bool App::startKeyRouting(HWND target)
{
    // An elevated program while Win顺 is not: Windows keeps the keys typed
    // there from the hook (UIPI). The clipboard takes the focus instead.
    if (integrity::higherThanOurs(target)) {
        diagnostics::record(u"clipboard-key-routing-skipped"_s, {{u"reason"_s, u"higher-integrity"_s}});
        return false;
    }
    const std::uint64_t run = ++m_keyRouterRun;
    // From the router's thread, in order; a key still on its way when the
    // routing has ended goes nowhere.
    const auto post = [this, run](auto call) {
        QMetaObject::invokeMethod(this, [this, run, call = std::move(call)] {
            if (m_keyRouter && m_keyRouterRun == run)
                call();
        }, Qt::QueuedConnection);
    };
    KeyRouter::Callbacks callbacks;
    callbacks.key = [this, post](const KeyRouter::Key& key) { post([this, key] { routedKey(key); }); };
    callbacks.clickedAway = [this, post](HWND hit) { // as a menu; not a click on a copied file's preview (a document's handler)
        post([this, hit] {
            if (!m_clipboard->filePreview()->owns(hit))
                hideClipboard(true, "clicked-away");
        });
    };
    callbacks.foregroundChanged = [this, post](HWND window) { post([this, window] { routedForeground(window); }); };
    callbacks.shiftTapped = [this, post] { post([this] { clipboardShiftTapped(); }); };
    callbacks.drained = [this] {
        QMetaObject::invokeMethod(this, [this] { reapDrainingRouters(); }, Qt::QueuedConnection);
    };
    const Qt::KeyboardModifier numberKeys = m_settings.clipboardNumberKeys == u"ctrl" ? Qt::ControlModifier
        : m_settings.clipboardNumberKeys == u"off"                                    ? Qt::NoModifier
                                                                                      : Qt::AltModifier;
    std::vector<KeyRouter::Chord> clipChords;
    for (const clipkeys::ActionInfo& a : clipkeys::kActions) {
        if (const auto vk = ClipboardKeys::toVirtualKey(m_settings.clipboardKeys.key(a.action)))
            clipChords.push_back(KeyRouter::Chord {vk->vk, vk->qtModifiers});
    }
    auto router = std::make_unique<KeyRouter>(
        target, m_clipDisplayWanted ? m_clipDisplay->handle() : reinterpret_cast<HWND>(m_clipWindow->winId()),
        std::move(callbacks), numberKeys, ownNumberDigits(m_settings.clipboardNumberKeys),
        KeyRouter::Policy::Clipboard, std::move(clipChords));
    diagnostics::record(u"clipboard-key-routing-start"_s,
        {{u"session"_s, static_cast<qint64>(run)}, {u"router"_s, router->diagnosticStatus()}});
    if (!router->isActive()) {
        qWarning() << "Clipboard: keyboard routing is unavailable";
        return false;
    }
    if (m_keyRouter)
        stopKeyRouting();
    m_keyRouter = std::move(router);
    m_keyRouterTarget = target;
    routeHoldDigits(); // the hold began with the hotkey's press, before this
    if (m_typing)
        m_typing->setRouted(TypeToSearch::Router::Clipboard, true); // its keys, typed over a folder too (GitHub #385)
    m_clipboard->setKeysRouted(true);
    return true;
}

void App::stopKeyRouting()
{
    // Its own window in front (activated), hidden, given up: the hook would
    // hear nothing more (docs/pitfalls.md), or nothing would be pasted into.
    if (m_hold || m_browseHotkey)
        endClipboardHold("unrouted");
    if (m_keyRouter) {
        // No key is taken any more; the releases of those it took still are
        // its own, for a moment. The router sheds mouse/foreground hooks and
        // exits on its own thread before callbacks.drained asks to reap it,
        // so the GUI thread (and the paste timer right after) never stalls.
        m_keyRouter->drain();
        diagnostics::record(u"clipboard-key-routing-stop"_s,
            {{u"session"_s, static_cast<qint64>(m_keyRouterRun)}, {u"router"_s, m_keyRouter->diagnosticStatus()}});
        m_drainingRouters.push_back(std::move(m_keyRouter));
        reapDrainingRouters();
        if (m_typing)
            m_typing->setRouted(TypeToSearch::Router::Clipboard, false);
    }
    m_keyRouterTarget = nullptr;
    if (!m_clipboard->keysRouted())
        return;
    m_clipFrame->setNoActivate(false);
    m_clipboard->setKeysRouted(false);
}

void App::reapDrainingRouters()
{
    const auto reap = [](std::vector<std::unique_ptr<KeyRouter>>& routers) {
        std::erase_if(routers, [](const std::unique_ptr<KeyRouter>& router) {
            return !router || router->isFinished();
        });
    };
    reap(m_drainingRouters);
    reap(m_launcherRouting.draining);
}

// What the window's own focus would do with the key: to the item that has
// the focus in it (not the active focus, the window has none), then up its
// parents until one takes it.
void App::routedKey(const KeyRouter::Key& key)
{
    if (!m_clipWindow || !m_clipWindow->isVisible())
        return;
    if (key.press && (key.vk == VK_APPS || (key.vk == VK_F10 && key.modifiers == Qt::ShiftModifier))) {
        emit m_clipboard->contextMenuKeyPressed(); // as the window's ContextMenu event (eventFilter)
        return;
    }
    if (key.press && key.vk == VK_F4 && key.modifiers.testFlag(Qt::AltModifier)) {
        m_clipboard->close(); // pinned or not; it closes, not the program behind
        return;
    }
    if (m_clipDisplay && m_clipDisplay->active()) {
        m_clipDisplay->key(key);
        return;
    }
    QQuickItem* item = m_clipWindow->contentItem();
    while (item->isFocusScope() && item->scopedFocusItem() && item->scopedFocusItem()->isEnabled())
        item = item->scopedFocusItem();
    QKeyEvent event(key.press ? QEvent::KeyPress : QEvent::KeyRelease, key.key, key.modifiers, key.scanCode, key.vk, 0,
                    key.text, key.autoRepeat);
    if (key.press && event.matches(QKeySequence::Paste) && textfield::pasteOneLine(item))
        return; // as eventFilter does for the window's own keys
    for (; item; item = item->parentItem()) {
        event.setAccepted(true);
        QCoreApplication::sendEvent(item, &event);
        if (event.isAccepted())
            break;
    }
}

void App::routedForeground(HWND window)
{
    // The target's reactivation (paste::reactivate): it has the front back.
    if (window == m_keyRouterTarget || paste::isStandIn(window))
        return;
    // Activated after all: from now on as any window with the focus, which
    // goes when it loses it. Only if it still is: the event may be old.
    const HWND clip = m_clipWindow ? reinterpret_cast<HWND>(m_clipWindow->winId()) : nullptr;
    const HWND display = m_clipDisplay && m_clipDisplay->active() ? m_clipDisplay->handle() : nullptr;
    if ((clip && window == clip) || (display && window == display)) {
        if (::GetForegroundWindow() == window)
            stopKeyRouting();
        return;
    }
    // A copied file's preview took it (a document's handler clicked, Word as
    // it starts): the program the keys come from, and a paste goes to, has
    // it back.
    if (m_clipboard->filePreview()->owns(window)) {
        if (m_keyRouterTarget && ::GetForegroundWindow() == window)
            ::SetForegroundWindow(m_keyRouterTarget);
        return;
    }
    // The game it opened over left full screen for it and minimized itself:
    // the front moved by the panel's own doing. It stays, with the focus (no
    // program left to route the keys from), and pastes into the game, which
    // comes back for it (paste::activate). GitHub #452.
    const PanelFrontMove move {.overFullScreen = m_clipOver.fullScreen || m_clipOver.exclusive,
        .targetMinimized = m_keyRouterTarget && ::IsIconic(m_keyRouterTarget),
        .keyPressed = m_keyRouter->keyPresses() > 0,
        .shownMs = ::GetTickCount64() - m_clipOver.at};
    if (leftFullScreenForPanel(move)) {
        stopKeyRouting();
        const bool front = toFront(m_clipWindow) != win::Front::Refused;
        diagnostics::record(u"clipboard-kept"_s,
            {{u"shown_ms"_s, static_cast<qint64>(move.shownMs)}, {u"over_exclusive"_s, m_clipOver.exclusive},
                {u"front"_s, front}});
        if (front) {
            m_clipWindow->requestActivate();
            m_clipboard->setTargetLeft(true); // Esc brings the game back
            return;
        }
        // Refused the front: neither routed nor active, it would stay up
        // with no way to its keys.
    }
    hideClipboard(true, "routed-front-moved"); // another program in front: as a menu
}

bool App::startLauncherRouting()
{
    const HWND front = ::GetForegroundWindow();
    const HWND target = front ? ::GetAncestor(front, GA_ROOT) : nullptr;
    if (launcherRouted() && m_launcherRouting.target == target)
        return true; // there already (asked for again)
    stopLauncherRouting();
    DWORD pid = 0;
    if (target)
        ::GetWindowThreadProcessId(target, &pid);
    // Nothing in front, or a window of Win顺's: nothing to route from. The
    // Start menu (its keys wait for the launcher, which it gives way to) and
    // the shell's other flyouts keep their own ways.
    //
    // The taskbar is a window as any other here (GitHub #299; it was left
    // out, a press on Win顺's box "coming back with that press"). The Start
    // menu, typed in and closed for the launcher, hands the front back to
    // the window before it, and with everything minimized, or the taskbar
    // clicked last, that is the taskbar. Over it Windows refuses a Win顺 run
    // as administrator the front from then on (after an input sent, after
    // Alt, with the lock taken off: all refused, measured 2026-11-12): the
    // launcher went as for a click elsewhere 230 ms after it came, the
    // letters with it, and shown again by a press on the box it took none.
    // This is only come to once the front was refused; in front after all,
    // the routing ends by itself (launcherRoutedForeground).
    if (!m_window || !target || pid == ::GetCurrentProcessId() || win::isShellFlyout(target))
        return false;
    // An elevated program while Win顺 is not: Windows keeps the keys typed
    // there from the hook (UIPI).
    if (integrity::higherThanOurs(target)) {
        diagnostics::record(u"launcher-key-routing-skipped"_s, {{u"reason"_s, u"higher-integrity"_s}});
        return false;
    }
    const std::uint64_t run = ++m_launcherRouting.run;
    // From the router's thread, in order; a key still on its way when the
    // routing has ended goes nowhere.
    const auto post = [this, run](auto call) {
        QMetaObject::invokeMethod(this, [this, run, call = std::move(call)] {
            if (m_launcherRouting.router && m_launcherRouting.run == run)
                call();
        }, Qt::QueuedConnection);
    };
    KeyRouter::Callbacks callbacks;
    callbacks.key = [this, post](const KeyRouter::Key& key) { post([this, key] { launcherRoutedKey(key); }); };
    callbacks.clickedAway = [this, post](HWND) { post([this] { launcherClickedAway(); }); };
    callbacks.foregroundChanged = [this, post](HWND) { post([this] { launcherRoutedForeground(); }); };
    callbacks.drained = [this] {
        QMetaObject::invokeMethod(this, [this] { reapDrainingRouters(); }, Qt::QueuedConnection);
    };
    const Qt::KeyboardModifier numberKeys = m_settings.numberKeys == u"ctrl" ? Qt::ControlModifier
        : m_settings.numberKeys == u"alt"                                     ? Qt::AltModifier
                                                                              : Qt::NoModifier;
    auto router = std::make_unique<KeyRouter>(target, reinterpret_cast<HWND>(m_window->winId()), std::move(callbacks),
        numberKeys, ownNumberDigits(m_settings.numberKeys));
    const QString program = foreground::programOf(target);
    diagnostics::record(u"launcher-key-routing-start"_s,
        {{u"session"_s, static_cast<qint64>(run)}, {u"front_program"_s, program},
            {u"router"_s, router->diagnosticStatus()}});
    if (!router->isActive()) {
        qWarning() << "Launcher: keyboard routing is unavailable";
        return false;
    }
    m_launcherRouting.router = std::move(router);
    m_launcherRouting.target = target;
    if (m_typing)
        m_typing->setRouted(TypeToSearch::Router::Launcher, true);
    m_launcher->setKeysRouted(true);
    qWarning().noquote() << "Launcher: refused the front, its keys routed to it while" << program << "keeps the focus";
    return true;
}

void App::stopLauncherRouting()
{
    if (m_typing)
        m_typing->setRouted(TypeToSearch::Router::Launcher, false);
    m_launcherRouting.target = nullptr;
    if (!m_launcherRouting.router)
        return;
    // No key is taken any more; the releases of those it took still are its
    // own, for a moment.
    m_launcherRouting.router->drain();
    diagnostics::record(u"launcher-key-routing-stop"_s,
        {{u"session"_s, static_cast<qint64>(m_launcherRouting.run)},
            {u"router"_s, m_launcherRouting.router->diagnosticStatus()}});
    m_launcherRouting.draining.push_back(std::move(m_launcherRouting.router));
    reapDrainingRouters();
    m_launcher->setKeysRouted(false);
}

// A key routed to the launcher, or held for it and handed over: as the
// clipboard's (routedKey), to the item that has the focus in it (the window
// has no active focus, or only in this thread), then up its parents until
// one takes it.
void App::launcherRoutedKey(const KeyRouter::Key& key)
{
    if (!m_window || !m_window->isVisible() || m_launcherClosing)
        return;
    if (key.press && key.vk == VK_F4 && key.modifiers.testFlag(Qt::AltModifier)) {
        hideLauncher(); // closes it, not the program behind
        return;
    }
    if (key.press && (key.vk == VK_APPS || (key.vk == VK_F10 && key.modifiers == Qt::ShiftModifier))) {
        // As the window's ContextMenu event (eventFilter): Shift+Menu asks for the shell's menu.
        if (!m_launcher->systemMenuBusy())
            emit m_launcher->contextMenuKeyPressed(key.vk == VK_APPS && key.modifiers.testFlag(Qt::ShiftModifier));
        return;
    }
    QQuickItem* item = m_window->contentItem();
    while (item->isFocusScope() && item->scopedFocusItem() && item->scopedFocusItem()->isEnabled())
        item = item->scopedFocusItem();
    QKeyEvent event(key.press ? QEvent::KeyPress : QEvent::KeyRelease, key.key, key.modifiers, key.scanCode, key.vk, 0,
                    key.text, key.autoRepeat);
    if (key.press && event.matches(QKeySequence::Paste) && textfield::pasteOneLine(item))
        return; // as eventFilter does for the window's own keys
    for (; item; item = item->parentItem()) {
        event.setAccepted(true);
        QCoreApplication::sendEvent(item, &event);
        if (event.isAccepted())
            break;
    }
}

// Another window came to the front while the launcher's keys were routed to
// it (its router's event; looked at as of now, the event may be old).
void App::launcherRoutedForeground()
{
    const HWND front = ::GetForegroundWindow();
    const HWND root = front ? ::GetAncestor(front, GA_ROOT) : nullptr;
    // That window still (told again after the refusal), or none for a moment,
    // or its reactivation's stand-in (paste::reactivate, a copy made over it).
    if (!root || root == m_launcherRouting.target || paste::isStandIn(root))
        return;
    stopLauncherRouting();
    // In front itself after all (a click on it): as any window with the
    // focus from now on. Anything else: as when it loses the focus.
    if (m_window && root != reinterpret_cast<HWND>(m_window->winId()))
        launcherLostFront();
}

// A button pressed outside Win顺's windows while the launcher's keys were
// routed to it: the window it went to had the front all along, no change of
// the front tells of it. As when the launcher loses the focus: it goes,
// unless pinned (it stays, the keys that window's again).
void App::launcherClickedAway()
{
    stopLauncherRouting();
    launcherLostFront();
}

namespace {

// A hotkey's modifiers as the footer names them, in its own order: "Ctrl+Shift".
QString holdKeysOf(const QString& shortcut)
{
    QStringList keys;
    for (const QString& part : shortcut.split(u'+', Qt::SkipEmptyParts)) {
        const QString key = part.trimmed().toLower();
        if (key == u"ctrl" || key == u"control")
            keys << u"Ctrl"_s;
        else if (key == u"alt")
            keys << u"Alt"_s;
        else if (key == u"shift")
            keys << u"Shift"_s;
        else if (key == u"win" || key == u"meta")
            keys << u"Win"_s;
    }
    return keys.join(u'+');
}

} // namespace

void App::armClipboardHold(int hotkey, std::uint64_t pressedAt)
{
    m_browseHotkey = 0;
    if (m_hold || m_holdWatch)
        endClipboardHold("again");
    if (!m_settings.clipboardHoldToStep || (m_clipWindow && m_clipWindow->isVisible() && !m_clipPrewarming.load()))
        return; // off, or the window up already: a press as ever
    const QString shortcut = hotkey == kWinVHotkeyId ? u"Win+V"_s : m_settings.clipboardHotkey.trimmed();
    UINT modifiers = 0;
    UINT vk = 0;
    if (!MessageWindow::parseHotkey(shortcut, &modifiers, &vk) || !(modifiers & hotkeysteps::kModifiers))
        return; // nothing to hold
    // Over a program that keeps the keyboard, as showClipboard routes its
    // keys: else the window takes the keyboard, and the hook hears nothing.
    const HWND foreground = ::GetForegroundWindow();
    const HWND target = paste::usableTarget(foreground);
    // Whether the keys stayed down since the press: only so soon after it.
    const std::uint64_t now = ::GetTickCount64();
    const std::uint64_t late = now > pressedAt ? now - pressedAt : 0;
    if (late > hotkeysteps::kArmWithinMs) {
        diagnostics::record(u"clipboard-hold-skipped"_s, {{u"reason"_s, u"late"_s}, {u"ms"_s, static_cast<qint64>(late)}});
        return;
    }
    // An administrator's program, pasted into through the index service, or
    // a field of Win顺's own, which takes the paste as a click gives it
    // (GitHub #539): the window takes the keyboard there, and watches the
    // keys itself.
    const bool elevated = target && integrity::higherThanOurs(target) && m_settings.clipboardPasteElevated;
    const bool ownField = !target && focusedField();
    if (elevated || ownField) {
        m_hold.emplace(pressedAt);
        m_ownWatch.emplace(modifiers, vk, clipboardNumberMask());
        m_holdIntoField = ownField;
        m_holdPressedAt = pressedAt;
        m_holdHotkey = hotkey;
        m_holdModifiers = modifiers & hotkeysteps::kModifiers;
        m_holdVk = vk;
        m_holdLate = late;
        m_clipboard->beginSteps(holdKeysOf(shortcut));
        m_holdTimer.start();
        return;
    }
    if (!target || integrity::higherThanOurs(target)) {
        m_browseHotkey = hotkey;
        m_browseModifiers = modifiers & hotkeysteps::kModifiers;
        m_browseVk = vk;
        m_holdTimer.start();
        return;
    }
    const std::uint64_t run = ++m_holdRun;
    HoldWatch::Callbacks callbacks;
    callbacks.note = [this, run](hotkeysteps::Note note, std::uint32_t time) {
        if (m_holdWatch && m_holdRun == run)
            clipboardHoldNote(note, tickTime(time, ::GetTickCount64()));
    };
    callbacks.drained = [this, run] { // the watch's thread
        QMetaObject::invokeMethod(this, [this, run] {
            if (m_drainingWatchRun == run)
                m_drainingWatch.reset();
        }, Qt::QueuedConnection);
    };
    auto watch = std::make_unique<HoldWatch>(
        modifiers & hotkeysteps::kModifiers, vk, clipboardNumberMask(), std::move(callbacks));
    if (!watch->isActive()) { // let go already, or no hook
        diagnostics::record(u"clipboard-hold-skipped"_s,
            {{u"reason"_s, QString::fromLatin1(watch->inactiveReason())},
             {u"error"_s, static_cast<qint64>(watch->setupError())}, {u"ms"_s, static_cast<qint64>(late)}});
        return;
    }
    m_holdWatch = std::move(watch);
    m_hold.emplace(pressedAt);
    m_holdHotkey = hotkey;
    m_holdModifiers = modifiers & hotkeysteps::kModifiers;
    m_holdVk = vk;
    m_holdLate = late;
    m_clipboard->beginSteps(holdKeysOf(shortcut));
    m_holdTimer.start();
    routeHoldDigits();
}

void App::routeHoldDigits()
{
    if (!m_keyRouter)
        return;
    Qt::KeyboardModifiers held;
    if (m_hold && m_holdWatch) {
        held.setFlag(Qt::ControlModifier, m_holdModifiers & hotkeysteps::kCtrl);
        held.setFlag(Qt::AltModifier, m_holdModifiers & hotkeysteps::kAlt);
        held.setFlag(Qt::ShiftModifier, m_holdModifiers & hotkeysteps::kShift);
        held.setFlag(Qt::MetaModifier, m_holdModifiers & hotkeysteps::kWin);
    }
    m_keyRouter->setHoldModifiers(held);
}

bool App::clipboardStepPress(int hotkey)
{
    if (m_browseHotkey) {
        if (hotkey == m_browseHotkey && clipboardInCharge()) {
            emit m_clipboard->browseStepRequested();
            return true;
        }
        m_browseHotkey = 0;
    }
    if (!m_hold || hotkey != m_holdHotkey)
        return false;
    if (m_ownWatch) // no hook to tell of it first
        m_hold->note(m_ownWatch->pressed(), ::GetTickCount64());
    if (m_hold->press() == hotkeysteps::Hold::Press::Normal) {
        endClipboardHold("pressed-again"); // part of it let go first: closes, or raises, as ever
        return false;
    }
    m_clipboard->step();
    return true;
}

void App::clipboardHoldNote(hotkeysteps::Note note, std::uint64_t at)
{
    if (!m_hold)
        return;
    using Outcome = hotkeysteps::Hold::Outcome;
    switch (m_hold->note(note, at)) {
    case Outcome::None:
        return;
    case Outcome::Paste: { // as Enter on that row: the window goes, the paste keys to the program, past the hook
        const bool own = m_ownWatch.has_value() && !m_holdIntoField; // a field's window takes the front back itself
        const bool pasted = m_clipboard->finishSteps(m_holdWatch ? m_holdWatch->guardPaste() : nullptr);
        endClipboardHold(pasted ? "paste" : "gone");
        // Let go before Windows let the window to the front: it has no
        // focus to lose when the program gets the paste, and would stay up.
        if (own && pasted)
            hideClipboard();
        return;
    }
    case Outcome::Cancel: // nothing pasted; the window stays, on that row, until Esc again
        m_clipboard->endSteps();
        return;
    case Outcome::Close: // nothing was waiting to be pasted: Esc as ever
        endClipboardHold("escape");
        m_clipboard->close();
        return;
    case Outcome::End:
        endClipboardHold(note == hotkeysteps::Note::Other ? "other-key"
                : m_hold->cancelled()                      ? "cancelled"
                                                           : "browse");
        return;
    }
}

void App::checkClipboardHold()
{
    if (!m_hold && !m_browseHotkey) {
        m_holdTimer.stop();
        return;
    }
    const auto down = [](int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; };
    unsigned held = 0;
    if (down(VK_CONTROL))
        held |= hotkeysteps::kCtrl;
    if (down(VK_MENU))
        held |= hotkeysteps::kAlt;
    if (down(VK_SHIFT))
        held |= hotkeysteps::kShift;
    if (down(VK_LWIN) || down(VK_RWIN))
        held |= hotkeysteps::kWin;
    const bool keyDown = down(static_cast<int>(m_holdVk));
    const unsigned modifiers = held & m_holdModifiers;
    if (m_browseHotkey) {
        if ((held & m_browseModifiers) != m_browseModifiers || !clipboardInCharge()) {
            m_browseHotkey = 0;
            m_holdTimer.stop();
        }
        return;
    }
    using Held = hotkeysteps::Hold::Held;
    using Poll = hotkeysteps::Hold::Poll;
    if (m_ownWatch) {
        const std::uint64_t now = ::GetTickCount64();
        // The keys can be read once the window is in front, not while the
        // administrator's program still is. Never in front: another window
        // took it, nothing is held for this one.
        if (!clipboardInCharge()) {
            if (now > m_holdPressedAt + hotkeysteps::kDrainCapMs)
                endClipboardHold("no-keyboard");
            return;
        }
        const hotkeysteps::OwnWatch::Answer answer = m_ownWatch->keys(held, keyDown);
        const std::uint64_t at = m_ownWatch->seen() ? now : m_holdPressedAt;
        for (const hotkeysteps::Note note : {answer.note, answer.then}) {
            if (note != hotkeysteps::Note::None)
                clipboardHoldNote(note, at);
            if (!m_hold)
                return;
        }
        if (modifiers == m_holdModifiers && m_hold->poll(Held::Whole, now) == Poll::Hint)
            m_clipboard->holdFirst();
        return;
    }
    // Whole: the modifiers, its key tapped or held (#199: Win held, V let go).
    switch (m_hold->poll(modifiers == m_holdModifiers ? Held::Whole
                         : keyDown || modifiers      ? Held::Part
                                                     : Held::None,
        ::GetTickCount64())) {
    case Poll::None:
        return;
    case Poll::Hint: // letting go pastes the first entry, and the footer says so from now on
        m_clipboard->holdFirst();
        return;
    case Poll::Silent: // Windows dropped the hook (too slow once, the secure desktop): nothing pasted
        endClipboardHold("no-word");
        return;
    }
}

unsigned App::clipboardNumberMask() const
{
    const QString& keys = m_settings.clipboardNumberKeys;
    return keys == u"ctrl" ? hotkeysteps::kCtrl : keys == u"alt" ? hotkeysteps::kAlt : 0u;
}

void App::endClipboardHold(const char* why)
{
    m_browseHotkey = 0;
    m_holdIntoField = false;
    m_holdClickFrom.reset();
    m_holdTimer.stop();
    if (m_hold) {
        diagnostics::record(u"clipboard-hold-end"_s,
            {{u"why"_s, QString::fromLatin1(why)}, {u"steps"_s, m_hold->steps()},
             {u"heldMs"_s, static_cast<qint64>(m_hold->heldFor(::GetTickCount64()))},
             {u"lateMs"_s, static_cast<qint64>(m_holdLate)}});
        m_hold.reset();
    }
    m_ownWatch.reset();
    m_clipboard->endSteps();
    if (m_holdWatch) {
        // The keys as ever from here on; an Esc it took stays its own until
        // let go. Not destroyed here: this may be its window's message.
        m_holdWatch->drain();
        m_drainingWatch = std::move(m_holdWatch); // one still draining before it: gone
        m_drainingWatchRun = m_holdRun;
        QTimer::singleShot(std::chrono::milliseconds(hotkeysteps::kDrainCapMs), this,
            [this, run = m_drainingWatchRun] { capDrainingWatch(run); });
    }
    routeHoldDigits(); // a digit with those modifiers is the program's again
}

void App::capDrainingWatch(std::uint64_t run)
{
    if (m_drainingWatchRun != run || !m_drainingWatch)
        return;
    // Not while the paste keys go past it: a modifier put back halfway could
    // be left as the hand no longer has it.
    if (m_drainingWatch->pastePassing()) {
        QTimer::singleShot(std::chrono::milliseconds(50), this, [this, run] { capDrainingWatch(run); });
        return;
    }
    m_drainingWatch.reset(); // an Esc held that long is the program's again; a paste that long in coming goes unwatched
}

void App::clipboardShiftTapped()
{
    // The layout typed with: the program's in front, as KeyRouter types the
    // keys with it. Not a Chinese one: a Shift alone means nothing to it.
    // Taking the focus for the input method would close what closes without
    // it there (VS Code's quick open), and the paste would go nowhere.
    // Shift chosen for 字母直达 (GitHub #357): the tap is for the letters.
    if (m_settings.letterJump && m_settings.letterJumpKey == u"shift")
        return;
    const HKL layout = ::GetKeyboardLayout(::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr));
    if (win::isChineseLayout(layout))
        emit m_clipboard->pinyinHintRequested();
}

void App::activateClipboard()
{
    if (!m_clipWindow || (!m_keyRouter && !m_clipboard->pinned()))
        return;
    if (m_clipDisplay && m_clipDisplay->active()) {
        m_clipDisplay->activate();
        return; // routedForeground retires routing once the peer owns focus
    }
    if (!m_keyRouter) // pinned, the keys elsewhere: it takes no focus until told
        m_clipFrame->setNoActivate(false);
    // Active first, then no longer drawn as active without being so: the
    // backdrop does not flicker. Keys pressed in between are its own already.
    win::bringToFront(m_clipWindow, win::ShellFlyout::Preserve);
    // Refused (bringToFront says so in the log; it knows at once, the window
    // is this thread's): the keys go on coming through the router. Stopped,
    // they would go back to the program, the window left neither routed nor
    // active.
    if (m_keyRouter && ::GetForegroundWindow() != reinterpret_cast<HWND>(m_clipWindow->winId()))
        return;
    m_clipWindow->requestActivate();
    stopKeyRouting();
}

void App::releaseClipboard(bool giveFocus)
{
    const bool hadFocus = m_clipWindow->isActive() || (m_clipDisplay && m_clipDisplay->active()
        && ::GetForegroundWindow() == m_clipDisplay->handle());
    stopKeyRouting();
    m_clipFrame->setNoActivate(true); // clicks paste into the program in front, which keeps the focus
    if (m_clipDisplay && m_clipDisplay->active()) m_clipDisplay->passive();
    if (giveFocus && hadFocus) {
        if (const HWND target = paste::usableTarget(m_clipboard->target()))
            paste::activate(target);
    }
}

void App::engageClipboard()
{
    if (!m_clipWindow || !m_clipWindow->isVisible())
        return;
    if (m_keyRouter) {
        if (paste::isForeground(m_keyRouterTarget)) {
            diagnostics::record(u"clipboard-key-routing-refresh"_s,
                {{u"session"_s, static_cast<qint64>(m_keyRouterRun)}, {u"router"_s, m_keyRouter->diagnosticStatus()}});
            m_keyRouter->refresh(); // a search-field click, still without taking the focus
            return;
        }
        stopKeyRouting(); // a stale foreground notification left it over a different window
    }
    // As when it opens over a program: that one keeps the focus, the keys
    // come here. Its own window in front (nothing else to paste into): it
    // takes the focus, and pastes where it did last.
    const HWND foreground = ::GetForegroundWindow();
    if (const HWND target = paste::usableTarget(foreground)) {
        m_clipWindow->setProperty("shellWidth", 0);
        m_clipboard->setTarget(target);
        const bool shellFlyout = win::isShellFlyout(foreground);
        if (startKeyRouting(target) || shellFlyout) {
            if (shellFlyout)
                avoidClipboardShellFlyout(foreground);
            m_clipFrame->setNoActivate(true);
            ::SetWindowPos(reinterpret_cast<HWND>(m_clipWindow->winId()), HWND_TOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            return;
        }
    }
    m_clipFrame->setNoActivate(false);
    toFront(m_clipWindow);
    m_clipWindow->requestActivate();
}

void App::clipboardPinnedChanged()
{
    if (!m_clipWindow || !m_clipWindow->isVisible() || !m_clipboard->active() || m_clipPrewarming.load()
        || m_clipboard->closing()) // unpinned to go: no keys taken back for a moment
        return;
    // Pinned: it stays up, and the keys stay where they are. Typing goes on
    // searching it, as in one opened pinned (打开时钉住), until a paste or a
    // click elsewhere turns to the program (Clipboard::dismiss, hideClipboard).
    // Given back at the pin itself, the search went dead the moment the
    // window was told to stay (website feedback d1704914).
    if (!m_clipboard->pinned())
        engageClipboard(); // a menu again: clicking elsewhere hides it
}

void App::uncloakClipboard()
{
    if (!m_clipWindow)
        return;
    if (m_clipDisplayWanted && m_clipDisplay && m_clipDisplay->ready()) {
        m_clipWindow->setProperty("controllerEventsEnabled", false);
        if (m_clipDisplay->show()) {
            // The peer owns this opening; a fallback must not rearm input it may have cancelled.
            QMetaObject::invokeMethod(m_clipWindow, "cancelNumberHints");
            m_clipboard->setSeen(false); // this process's window stays cloaked: no file shown over it
            m_clipRevealedAt = ::GetTickCount64();
            openingSeen(TriggerWindow::Clipboard, false, m_clipReveal.timedOut());
            return; // the ordinary-process scene stays cloaked behind the peer
        }
    }
    if (std::exchange(m_clipDisplayWanted, false)) {
        m_clipWindow->setProperty("controllerEventsEnabled", true);
        emit m_clipboard->queryChanged();
        emit m_clipboard->placed();
        const HWND target = m_clipboard->target();
        stopKeyRouting();
        if (win::isShellFlyout(target)) avoidClipboardShellFlyout(target);
        const bool keepFocus = startKeyRouting(target) || win::isShellFlyout(target);
        m_clipFrame->setNoActivate(keepFocus);
    }
    // In as the launcher comes (弹出动画): faded in, a little from the box or
    // the caret it drops from (GitHub #377). Before the cloak goes, as there.
    if (m_clipWindow->isVisible() && !m_clipPrewarming.load()) {
        m_clipPlacement->slideIn([this] {
            if (m_clipRevealedAt)
                finishOpeningWarmup(TriggerWindow::Clipboard);
        });
    }
    win::setCloaked(m_clipWindow, false);
    if (m_clipWindow->isVisible() && !m_clipPrewarming.load()) {
        m_clipRevealedAt = ::GetTickCount64(); // there to be seen from now on (seenBy)
        m_clipboard->setSeen(true); // a copied file beside the list, a document's handler over it
        QMetaObject::invokeMethod(m_clipWindow, "presentNumberHints");
        openingSeen(TriggerWindow::Clipboard, m_clipPlacement->sliding(), m_clipReveal.timedOut());
    }
}

void App::clipboardFrontMoved()
{
    if (!m_clipFrontLent)
        return;
    const HWND front = ::GetForegroundWindow();
    if (!m_clipWindow || !m_clipWindow->isVisible() || m_keyRouter || front == reinterpret_cast<HWND>(m_clipWindow->winId())) {
        m_clipFrontLent = false; // gone, or in front again
        return;
    }
    if (!front || m_clipboard->filePreview()->owns(front))
        return; // none for a moment, or still the preview's
    m_clipFrontLent = false;
    hideClipboard(true, "lent-front-moved");
}

void App::hideClipboard(bool launcherToo, const char* why)
{
    if (m_clipboard->dragging())
        return;
    if (m_clipboard->pinned() && m_clipWindow && m_clipWindow->isVisible() && !m_clipPrewarming.load()) {
        releaseClipboard(false); // clicked elsewhere, another program in front, the launcher opened
        return;
    }
    if (m_keyRouter)
        m_keyRouter->drain(); // first: the keys go to the program from here on
    if (!m_clipWindow || !m_clipWindow->isVisible() || m_clipPrewarming.load()) {
        stopKeyRouting();
        return;
    }
    const bool underLauncher = clipboardUnderLauncher();
    // Why it went and over what it had opened (GitHub #452: "it shows, then
    // hides by itself"). No titles, no programs.
    const HWND target = m_clipboard->target();
    const bool targetMinimized = target && ::IsIconic(target);
    diagnostics::record(u"clipboard-hidden"_s,
        {{u"why"_s, QString::fromLatin1(why)},
            {u"shown_ms"_s, static_cast<qint64>(::GetTickCount64() - m_clipOver.at)},
            {u"routed"_s, static_cast<bool>(m_keyRouter)},
            {u"active"_s, m_clipWindow->isActive()},
            {u"over_full_screen"_s, m_clipOver.fullScreen},
            {u"over_exclusive"_s, m_clipOver.exclusive},
            {u"focus_taken"_s, m_clipOver.focusTaken},
            {u"target_minimized"_s, targetMinimized},
            {u"target_gone"_s, target && !::IsWindow(target)},
            // What kind of window has the front now: the game's, the shell's
            // (see FrontTaker).
            {u"front_taker"_s, QString::fromLatin1(frontTakerName(foreground::takerOf(::GetForegroundWindow(), target)))}});
    if (m_clipDisplay) m_clipDisplay->hide();
    m_clipDisplayWanted = false;
    // Out as the launcher goes (弹出动画): a picture of it fades where it was
    // (GitHub #377); the window itself goes at once, so the focus, the keys
    // and a paste go on as ever. Not when it was never seen, nor behind the
    // display (cloaked: fadeOutCopy shows nothing). Nor over a game that left
    // full screen for it (minimized itself, or lost the focus to it): that one
    // comes back next (a paste, Esc), and the picture would be over it as it
    // takes full screen again (GitHub #452).
    const bool overLeftFullScreen
        = m_clipOver.focusTaken || (targetMinimized && (m_clipOver.fullScreen || m_clipOver.exclusive));
    if (m_clipRevealedAt && m_settings.openAnimation && Placement::animationsOn() && !overLeftFullScreen) {
        const quint64 fadeSeq = ++m_clipFadeSeq;
        QPointer<App> self(this);
        if (win::fadeOutCopy(m_clipWindow, 120ms, [self, fadeSeq] {
                if (!self || fadeSeq != self->m_clipFadeSeq)
                    return;
                self->m_clipClosing = false;
                if (self->m_pendingSettings && !self->m_launcherClosing && !self->launcherShown()
                    && !(self->m_clipWindow && self->m_clipWindow->isVisible())) {
                    QMetaObject::invokeMethod(self, [self] {
                        if (!self)
                            return;
                        if (auto at = std::exchange(self->m_pendingSettings, {});
                            at && !self->m_launcherClosing && !self->m_clipClosing && !self->launcherShown()
                            && !(self->m_clipWindow && self->m_clipWindow->isVisible()))
                            self->showSettingsNow(*at);
                    }, Qt::QueuedConnection);
                }
            })) {
            m_clipClosing = true;
        }
    }
    m_clipWindow->hide();
    m_lastActivityMs[static_cast<std::size_t>(TriggerWindow::Clipboard)] = ::GetTickCount64();
    m_clipPlacement->settleSlide(); // caught coming in: at its place, its opacity whole
    m_clipRevealedAt.reset(); // only here: pinned, it stays up when it lets go of the keys
    stopKeyRouting(); // hidden first: no inactive backdrop on the way out
    m_clipReveal.cancel();
    win::setCloaked(m_clipWindow, false);
    m_clipFrontLent = false;
    m_clipboard->setActive(false); // the launcher's rows come back
    m_clipboard->handleHidden();
    // Gone without going back to the search box (pasted elsewhere, clicked
    // away): the launcher goes too.
    if (launcherToo && underLauncher && m_window && !m_window->isActive() && !m_launcher->pinned())
        hideLauncher();
}

bool App::clipboardUnderLauncher() const
{
    const QQuickItem* field = m_clipboard->field();
    return m_clipboard->active() && field && field->window() == m_window;
}

// The first frame a window draws sets up the graphics device, shaders and
// glyphs: drawn ahead, as for the launcher (see prewarmLauncher).
void App::prewarmClipboard()
{
    if (!m_settings.clipboard || (m_clipWindow && m_clipWindow->isVisible()))
        return;
    if (!m_clipWindow && !createClipWindow())
        return;
    m_clipPlacement->placeOn(QGuiApplication::primaryScreen()); // drawn at that scale
    m_clipPrewarming = true;
    win::setCloaked(m_clipWindow, true);
    m_clipWindow->setProperty("_q_showWithoutActivating", true);
    m_clipWindow->show();
    m_clipWindow->setProperty("_q_showWithoutActivating", QVariant());
    QTimer::singleShot(2s, this, &App::finishClipPrewarm); // should no frame come
}

void App::finishClipPrewarm()
{
    if (!m_clipPrewarming.exchange(false))
        return;
    m_clipWindow->hide();
    win::setCloaked(m_clipWindow, false);
    // Menus use PopupReveal (cloaked until first frame), so avoid creating an
    // extra idle D3D11 device + VRAM for Clipboard's ContextMenu at boot.
}

QQuickItem* App::focusedField() const
{
    auto* window = qobject_cast<QQuickWindow*>(QGuiApplication::focusWindow());
    if (!window || window == m_clipWindow || reinterpret_cast<HWND>(window->winId()) != ::GetForegroundWindow())
        return nullptr; // the clipboard's own search box included
    QQuickItem* item = window->activeFocusItem();
    return textfield::takesTyping(item) ? item : nullptr;
}

// The field's window comes to the front again, which hides the clipboard as
// any window would (see createClipWindow); the field gets the keyboard back
// with it (Clipboard waits for that). The launcher under it stays.
void App::returnToField(QQuickItem* field)
{
    QQuickWindow* window = field->window();
    if (!window)
        return;
    // The dialog bar shows only while its dialog (or a window of ours) is in
    // front: should it be gone, the dialog first, then the bar as soon as it
    // is up again (see createBarWindow).
    if (window == m_barWindow && m_dialogBar && !m_barWindow->isVisible()) {
        m_barFocusDeadline.setRemainingTime(1s);
        m_dialogBar->back();
        return;
    }
    win::bringToFront(window);
    window->requestActivate();
}

void App::armReveal()
{
    m_namesRevealWait.stop();
    // Let Qt.callLater handlers (Main.qml's settleRows) finish sizing the
    // window before FrameReveal accepts the next rendered frame.
    const quint64 seq = ++m_revealArmSeq;
    QMetaObject::invokeMethod(this, [this, seq] {
        if (seq == m_revealArmSeq && m_launcherReveal.pending()) {
            if (m_triggers)
                m_triggers->armed(TriggerWindow::Launcher);
            m_launcherReveal.arm();
        }
    }, Qt::QueuedConnection);
}

// The rows of the words typed in a file manager are in the box, which was
// kept from view for them (TypedRows): seen with its next frame, at the
// height they give it.
void App::typedRowsShown()
{
    // Whether its first frame has been drawn or not (the keys go into it
    // kHandoffCapMs after it is active all the same): a frame from now on,
    // which has the rows and the height they give it. With longer for that
    // frame than an opening gets: revealed before it, the window showed its
    // empty first frame in the size of the rows.
    qInfo().noquote() << u"Folder typing: the key's rows are in after %1 ms, seen with the frame after next"_s.arg(m_typedRowsClock.elapsed());
    m_typedRows = TypedRows::Settling;
    m_typedRowsCap.stop();
    ++m_revealArmSeq;
    m_launcherReveal.begin(kTypedRowsFrame);
    armReveal();
}

void App::revealLauncher()
{
    if (!m_window)
        return;
    m_namesRevealWait.stop();
    if (m_typedRows != TypedRows::No)
        qInfo().noquote() << u"Folder typing: a frame after %1 ms, state %2"_s.arg(m_typedRowsClock.elapsed()).arg(int(m_typedRows));
    if (m_typedRows == TypedRows::FirstFrame && launcherShown()) { // the rows are not in yet (typedRowsShown)
        // Drawn, and ready for the keys typed: they go into it now, and it
        // is seen with their rows (typedRowsShown), or after kTypedRowsCap.
        m_typedRows = TypedRows::Awaited;
        m_typedRowsCap.start();
        deliverTyping();
        return;
    }
    if (m_typedRows == TypedRows::Settling && launcherShown()) {
        m_typedRows = TypedRows::No;
        ++m_revealArmSeq;
        m_launcherReveal.begin(kTypedRowsFrame);
        armReveal();
        return;
    }
    m_typedRows = TypedRows::No;
    m_typedRowsCap.stop();
    // Slide in before revealing, unless it was hidden before its first frame.
    if (m_window->isVisible()) {
        m_placement->slideIn([this] {
            if (m_launcherRevealedAt)
                finishOpeningWarmup(TriggerWindow::Launcher);
        });
    }
    win::setCloaked(m_window, false);
    if (launcherShown()) {
        m_launcherRevealedAt = ::GetTickCount64(); // there to be seen from now on (seenBy)
        QMetaObject::invokeMethod(m_window, "presentNumberHints");
        openingSeen(TriggerWindow::Launcher, m_placement->sliding(), m_launcherReveal.timedOut());
    }
    deliverTyping(); // asked for by typing elsewhere: the keys, if they waited for its first frame
}

bool App::launcherShown() const
{
    return m_window && m_window->isVisible() && !m_launcherClosing && !m_prewarming.load();
}

// The first frame a window draws sets up the graphics device, shaders and
// glyphs. Drawn once ahead, cloaked and without taking the focus, so the first
// open is as quick as later ones (which reuse all that: it is kept while the
// window is hidden).
void App::prewarmLauncher()
{
    win::prepareTextInput(); // also for the tray menu, which takes the focus
    if (!m_window || m_window->isVisible())
        return;
    m_prewarming = true;
    win::setCloaked(m_window, true);
    m_window->setProperty("_q_showWithoutActivating", true);
    m_window->show();
    m_window->setProperty("_q_showWithoutActivating", QVariant());
    QTimer::singleShot(2s, this, &App::finishPrewarm); // should no frame come
}

void App::finishPrewarm()
{
    if (!m_prewarming.exchange(false))
        return;
    m_window->hide();
    win::setCloaked(m_window, false);
    // Menus use PopupReveal (cloaked until first frame), so avoid creating an
    // extra idle D3D11 device + VRAM for Launcher's ContextMenu at boot.
}

// The launcher lost the front just after it was asked for, and goes: said
// in the log, with what took it and whether any input came since it was
// put in front (a click or a key elsewhere: the user's doing; none: the
// other program's, a window of its own up or the front taken back with an
// empty SendInput, which counts as input too). Before, it just went, with
// no word anywhere, and a double Ctrl seemed to do nothing (GitHub #111).
// Twenty a run at most.
void App::launcherLostFront()
{
    // Clicking elsewhere or switching apps dismisses the launcher, like a
    // menu; the clipboard under its search box goes with it (see there).
    // Not a press on Win顺's box on the taskbar: that brings it back. Nor
    // the press that just brought it back: Qt may hear of the taskbar
    // taking the focus for it only after that (it slid back up while on
    // its way out). Those leave no window in front (or the taskbar, the
    // pointer on the box), nor does the Start menu closing as it opens
    // over it; another window in front (a click on it, on the desktop,
    // on the rest of the taskbar) dismisses it at once, however soon
    // after it opened.
    if (!m_window || !m_window->isVisible() || m_launcherClosing || clipboardUnderLauncher())
        return;
    // Its keys routed to it, the window it was refused over still in front
    // (GitHub #203): nothing was lost. Qt can say so all the same (active
    // only in Win顺), and Windows 10 tells of that window coming to the front
    // again after the refusal. A press elsewhere is the router's to tell.
    if (launcherRouted() && ::GetAncestor(::GetForegroundWindow(), GA_ROOT) == m_launcherRouting.target)
        return;
    if (m_launcher->contentPane()->modalOperation() || m_launcher->contentPane()->ownsForeground())
        return;
    // The preview (Alt+P) took the focus for a moment: a handler's
    // window of ours (handed back at once), or QuickLook's or Seer's
    // (which hand it back themselves). The launcher stays.
    if (m_preview->ownsForeground()) {
        if (m_preview->foregroundIsOurs())
            QMetaObject::invokeMethod(this, [this] {
                if (m_window && m_window->isVisible() && !m_window->isActive())
                    win::bringToFront(m_window);
            }, Qt::QueuedConnection);
        return;
    }
    // A window nobody can see has the front: not a click elsewhere, not a
    // switch to another program. A plugin's process, started as its keyword
    // was typed, whose toolkit activated the window it made hidden (Tk does:
    // GitHub #242). The launcher stays and takes the front back, after this
    // thread has heard all of the change; should that window have shown
    // itself by then, or Windows refuse, it is lost as to any other.
    // Told of one loss twice (Qt's activeChanged, the foreground hook): once.
    constexpr int kTakenBackMost = 3;
    if (m_takingFrontBack)
        return;
    if (win::hiddenWindowInFront() && m_frontTakenBack < kTakenBackMost) {
        ++m_frontTakenBack;
        m_takingFrontBack = true;
        qInfo() << "Launcher: a hidden window of another program took the front; taking it back";
        QMetaObject::invokeMethod(this, [this] {
            m_takingFrontBack = false;
            if (!m_window || !m_window->isVisible() || ::GetForegroundWindow() == reinterpret_cast<HWND>(m_window->winId()))
                return; // gone meanwhile, or in front again by itself
            if (!win::hiddenWindowInFront()) {
                launcherLostFront(); // a window to be seen by now, or another's: the user's doing after all
                return;
            }
            if (win::bringToFront(m_window, win::ShellFlyout::Preserve) == win::Front::Refused) {
                m_frontTakenBack = kTakenBackMost;
                launcherLostFront();
            }
        }, Qt::QueuedConnection);
        return;
    }
    // A command of the shell's menu that keeps the launcher (删除,
    // say) runs, or just did: its dialogs, owned by a hidden window
    // of ours, take the focus and hand it back (Launcher::
    // runSystemMenu); another program's window ends that.
    if (m_launcher->systemCommandRunning()) {
        DWORD pid = 0;
        ::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
        if (pid == ::GetCurrentProcessId())
            return;
        m_launcher->systemCommandDone();
    }
    if (m_launcher->pinned()) { // stays up until Esc: over every window, or among them (PinnedStacking)
        if (m_pinnedStacking.lostFront(PinnedStacking::Clock::now()))
            applyLauncherPin(); // not to what it opened: a click elsewhere
        cancelTypingSelection();
        hideSelectionMark();
        m_typingOrigin = {}; // used elsewhere now: a folder opened later is not for that tab
        m_boxPressGrace.stop();
        // A press on Win顺's box took the focus: that press hides it
        // (searchBoxPressed), as double Ctrl would.
        if (m_searchBox && m_searchBox->underPointer())
            m_pinnedLostToBox.start();
        else
            m_pinnedLostToBox.invalidate();
        return;
    }
    const bool justShown = m_launcherShown.isValid() && m_launcherShown.elapsed() < 500;
    const bool onBox = m_searchBox && m_searchBox->underPointer();
    const HWND front = ::GetForegroundWindow();
    const bool elsewhere = front && front != reinterpret_cast<HWND>(m_window->winId())
        && !(onBox && taskbar::isTaskbar(front)) && !win::isShellFlyout(front);
    if (m_searchBox && m_launcherOverBox && !elsewhere && (justShown || onBox))
        m_boxPressGrace.start();
    else {
        logLauncherLostFront(front);
        hideLauncher();
    }
}

void CALLBACK App::foregroundChanged(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD)
{
    // After what this thread is told of the change (WM_ACTIVATE, Qt's
    // activeChanged): a launcher that heard of it is no longer active here.
    if (!g_launcherApp)
        return;
    QMetaObject::invokeMethod(g_launcherApp, [window] {
        App* app = g_launcherApp;
        if (app)
            app->adminTapFront(window);
        if (app)
            app->clipboardFrontMoved();
        if (app && app->m_quickLook && app->m_quickLook->external())
            app->m_quickLook->holdKeys();
        // Another program's window in front while Qt still has one of ours
        // active (no focusWindowChanged comes): the digits are its again.
        if (app && app->quickPasteSuspended() != app->m_quickPasteSuspended)
            app->applyQuickPasteHotkeys();
        if (!app || !app->m_window || !app->m_window->isVisible() || !app->m_window->isActive())
            return;
        DWORD pid = 0;
        const HWND front = ::GetForegroundWindow();
        if (!front || (::GetWindowThreadProcessId(front, &pid), pid == ::GetCurrentProcessId()))
            return;
        if (app->launcherRouted() && ::GetAncestor(front, GA_ROOT) == app->m_launcherRouting.target)
            return; // the window it was refused over, its keys routed to it (GitHub #203): nothing lost
        if (!app->m_launcher->pinned())
            qWarning().noquote() << "Launcher: active only in Win顺, another program's window in front: as if it lost the focus";
        app->launcherLostFront();
        app->updateNumberKeys();
    }, Qt::QueuedConnection);
}

// ---- double tap over a program run as administrator (AdminTapHint) ------------

namespace {

// The program's own name for itself ("注册表编辑器", "微信"): its file
// description, else its file name without ".exe".
QString programTitle(HWND window, const std::shared_ptr<const AppList>& apps)
{
    DWORD pid = 0;
    ::GetWindowThreadProcessId(window, &pid);
    const win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.valid())
        return {};
    wchar_t path[MAX_PATH] {};
    DWORD size = MAX_PATH;
    if (!::QueryFullProcessImageNameW(process.get(), 0, path, &size))
        return {};
    QString title;
    DWORD ignored = 0;
    if (const DWORD bytes = ::GetFileVersionInfoSizeW(path, &ignored); bytes > 0) {
        std::vector<char> info(bytes);
        struct Translation {
            WORD language;
            WORD codePage;
        };
        Translation* translations = nullptr;
        UINT length = 0;
        if (::GetFileVersionInfoW(path, 0, bytes, info.data())
            && ::VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &length)
            && length >= sizeof(Translation)) {
            wchar_t key[64];
            ::swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", translations[0].language,
                translations[0].codePage);
            wchar_t* description = nullptr;
            if (::VerQueryValueW(info.data(), key, reinterpret_cast<void**>(&description), &length) && length > 1)
                title = programLabel(QString::fromWCharArray(description).trimmed(), [&] {
                    return apps ? startMenuNameOf(*apps, QString::fromWCharArray(path, static_cast<int>(size))) : QString();
                });
        }
    }
    return title.isEmpty() ? QFileInfo(QString::fromWCharArray(path, static_cast<int>(size))).completeBaseName() : title;
}

} // namespace

// The service's UIAccess listener for the double tap's key; an old one (from
// before double Alt or Shift); a service that runs and has not answered yet;
// one stopped or disabled; none. An elevated Win顺 hears every key itself.
admintap::Listener App::tapListener() const
{
    using admintap::Listener;
    if (integrity::processElevated() || (m_keyListener && m_keyListener->serviceTells()))
        return Listener::Hears;
    if (m_keyListener && m_keyListener->serviceActive())
        return Listener::Old;
    const ntfs::ServiceState state = ntfs::ServiceVolumeAccess::state();
    return state == ntfs::ServiceState::NotInstalled ? Listener::None
        : state == ntfs::ServiceState::Disabled || state == ntfs::ServiceState::Stopped ? Listener::Off
                                                                                        : Listener::Connecting;
}

// Windows gives the keys typed over an administrator's window to no program
// with normal rights: without the index service's listener a double tap does
// nothing there and says nothing (GitHub #695). The settings say why.
void App::refreshDoubleTapNote()
{
    if (!m_settingsEditor)
        return;
    using admintap::Listener;
    const bool settled = m_keyListenerMade.isValid() && m_keyListenerMade.elapsed() >= kAdminTapSettleMs;
    const Listener listener = m_keyListener && m_settings.anyDoubleTap() ? tapListener() : Listener::Hears;
    if (!admintap::unheardThere(listener, settled)) {
        m_settingsEditor->setDoubleTapNote({});
        return;
    }
    QString why;
    if (listener == Listener::None) {
        why = !userIsAdministrator() ? tr("这个账户装不了索引服务（需要管理员权限）。")
            : !QFile::exists(QCoreApplication::applicationDirPath() + u"/WinShunService.exe"_s)
            ? tr("这份 Win顺 是“只为我安装”的，不带索引服务。")
            : tr("还没装索引服务，装上就好。");
    } else {
        why = listener == Listener::Off ? tr("索引服务没有在运行（可能被优化或安全软件停用了）。")
            : listener == Listener::Old ? tr("索引服务的版本太旧。")
                                        : tr("索引服务在运行，但没有接上按键监听。可以在“常规 › 诊断日志”导出诊断日志发给作者。");
    }
    m_settingsEditor->setDoubleTapNote(
        tr("任务管理器、注册表编辑器这类管理员窗口在前面时，Windows 不让普通程序听到按键：%1组合键在那些窗口里照常能用。").arg(why));
}

// Any window came to the front: one of a program run as administrator is
// looked at once it has stayed there a moment (adminTapCheck). Nothing to
// look at when there is nothing to say: no double tap, Win顺 elevated (it
// hears every key), or said already.
void App::adminTapFront(HWND window)
{
    if (!m_settings.anyDoubleTap() || m_adminTapShownThisRun || integrity::processElevated()
        || m_settings.adminTapHinted.size() >= admintap::kMostPrograms) {
        m_adminTapDwell.stop();
        return;
    }
    m_adminTapWindow = window;
    m_adminTapDwell.start();
}

void App::adminTapCheck()
{
    using namespace admintap;
    const HWND front = ::GetForegroundWindow();
    if (!front || front != m_adminTapWindow || !m_keyListener)
        return;
    Facts f;
    f.level = integrity::levelOf(front);
    if (f.level != kAdministratorLevel)
        return; // the usual case: not even logged
    f.elevated = integrity::elevated(front);
    f.doubleTap = m_settings.anyDoubleTap() && m_keyListener->isActive();
    f.listener = tapListener();
    f.settled = m_keyListenerMade.isValid() && m_keyListenerMade.elapsed() >= kAdminTapSettleMs;
    f.trayShown = m_messages && m_messages->trayVisible();
    f.program = foreground::programOf(front);
    f.ignoredThere = doubleCtrlIgnoreReason(foreground::facts(),
                         {m_settings.doubleCtrlPauseInGames, m_settings.doubleCtrlPauseInFullScreen,
                             m_settings.doubleCtrlExcludedApps})
        != IgnoreReason::None;
    f.shownThisRun = m_adminTapShownThisRun;
    f.shown = m_settings.adminTapHinted;
    const Verdict verdict = decide(f);
    // Both a portable copy and an all-users installed copy with WinShunService.exe
    // beside it offer to install the service from the row under 索引方式; only a
    // portable copy's own service offers an in-place update from there.
    // Looked for once a run (it does not come or go under a running copy):
    // this is on the GUI thread, every time an administrator's window takes
    // the front, and a disk once took 39 s to answer.
    static const bool shipped = QFile::exists(QCoreApplication::applicationDirPath() + u"/WinShunService.exe"_s);
    const bool canInstall = userIsAdministrator() && shipped
        && (f.listener != Listener::Old || !Settings::portableFolder().isEmpty());
    const Advice advice = advise(m_settings.doubleCtrl && m_settings.doubleTapAction == u"launcher" && m_hotkeyOverAdmin,
        fixFor(f.listener, canInstall));
    // Each program and verdict once a run, in the log and the journal.
    if (const QString seen = f.program.toLower() + u' ' + QLatin1StringView(name(verdict)); !m_adminTapLogged.contains(seen)) {
        m_adminTapLogged.push_back(seen);
        diagnostics::record(u"admin-tap-hint"_s,
            {{u"program"_s, f.program}, {u"verdict"_s, QLatin1StringView(name(verdict))},
                {u"listener"_s, QLatin1StringView(name(f.listener))}, {u"fix"_s, QLatin1StringView(name(advice.fix))},
                {u"hotkey"_s, advice.hotkey}});
        const QString line = u"Double tap over %1 (run as administrator): %2; service listener %3, fix %4, hotkey %5"_s.arg(
            f.program, QLatin1StringView(name(verdict)), QLatin1StringView(name(f.listener)),
            QLatin1StringView(name(advice.fix)), advice.hotkey ? m_settings.hotkey.trimmed() : u"none"_s);
        if (verdict == Verdict::Show)
            qWarning().noquote() << line;
        else
            qInfo().noquote() << line;
    }
    if (verdict != Verdict::Show)
        return;
    m_adminTapShownThisRun = true;
    m_settings.adminTapHinted = remember(m_settings.adminTapHinted, f.program);
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    m_backup->soon();

    const QString tap = doubleCtrlName();
    const QString hotkey = m_settings.hotkey.trimmed();
    QString text;
    if (advice.hotkey) {
        text = advice.fix == Fix::Install
            ? tr("它在最前面时，Win顺 收不到%1，可以改按 %2。点这里去装上索引服务，%1 就也能用了。").arg(tap, hotkey)
            : advice.fix == Fix::Update
            ? tr("它在最前面时，Win顺 收不到%1，可以改按 %2。点这里去更新索引服务，%1 就也能用了。").arg(tap, hotkey)
            : tr("它在最前面时，Win顺 收不到%1，请改按 %2。").arg(tap, hotkey);
    } else {
        text = advice.fix == Fix::Install
            ? tr("它在最前面时，Win顺 收不到%1。点这里去装上索引服务就好；也可以在设置里加一个快捷键。").arg(tap)
            : advice.fix == Fix::Update
            ? tr("它在最前面时，Win顺 收不到%1。点这里去更新索引服务就好；也可以在设置里加一个快捷键。").arg(tap)
            : tr("它在最前面时，Win顺 收不到%1。点这里设一个快捷键（比如 Alt+Space），在它前面也能用。").arg(tap);
    }
    std::function<void()> onClick;
    if (advice.click == Click::Service) {
        // The row with the install button, under 索引方式.
        onClick = [this] {
            showSettings([this](QQuickWindow* window) {
                refreshIndexAccess(); // a window made just now knows nothing yet of this copy (portable: that row shown)
                QMetaObject::invokeMethod(window, "showPlace", Q_ARG(QVariant, QVariant(u"indexService"_s)));
            });
        };
    }
    else if (advice.click == Click::Hotkey)
        onClick = [this] { showSettingsFor(u"Launcher/Hotkey"_s); };
    QString who = programTitle(front, m_apps->apps());
    if (who.isEmpty())
        who = f.program;
    m_messages->showNotification(tr("“%1”以管理员身份运行").arg(shortTitle(who)), text, std::move(onClick));
}

// A file dialog of a program run as administrator, in front a moment: when
// nothing can take it anywhere (no service for this copy), said once per
// program, a few at most, one a run (AdminDialogHint.h, GitHub #216). The
// bar's own line says so too, but only with it on and only under it.
void App::adminDialogFront(HWND dialog)
{
    using namespace admindialog;
    if (!dialog || !::IsWindow(dialog) || !::IsWindowVisible(dialog) || !integrity::higherThanOurs(dialog)
        || !m_dialogJump || m_dialogJump->dialog() != dialog)
        return;
    Facts f;
    f.following = m_settings.dialogJump || m_settings.dialogBar || m_settings.dialogAutoJump;
    const ServiceDialogNav::Reach reach = m_serviceNav ? m_serviceNav->reach() : ServiceDialogNav::Reach::NoService;
    f.reach = reach == ServiceDialogNav::Reach::Available ? Reach::Service
        : reach == ServiceDialogNav::Reach::OtherCopy     ? Reach::OtherCopy
                                                          : Reach::NoService;
    f.serviceInstalled = ntfs::ServiceVolumeAccess::state() != ntfs::ServiceState::NotInstalled;
    // Any copy with WinShunService.exe beside it (portable or all-users install)
    // offers the install button under 索引方式 on an administrator's account.
    f.canInstall = userIsAdministrator()
        && QFile::exists(QCoreApplication::applicationDirPath() + u"/WinShunService.exe"_s);
    f.administrator = userIsAdministrator();
    f.program = foreground::programOf(dialog);
    f.shownThisRun = m_adminDialogShownThisRun;
    f.trayShown = m_messages && m_messages->trayVisible();
    f.shown = m_settings.adminDialogHinted;
    const Verdict verdict = decide(f);
    const Fix fix = fixFor(f);
    if (const QString seen = f.program.toLower() + u' ' + QLatin1StringView(name(verdict)); !m_adminDialogLogged.contains(seen)) {
        m_adminDialogLogged.push_back(seen);
        diagnostics::record(u"admin-dialog-hint"_s,
            {{u"program"_s, f.program}, {u"verdict"_s, QLatin1StringView(name(verdict))},
                {u"fix"_s, QLatin1StringView(name(fix))}});
        const QString line = u"File dialog of %1 (run as administrator): %2, fix %3"_s.arg(
            f.program, QLatin1StringView(name(verdict)), QLatin1StringView(name(fix)));
        if (verdict == Verdict::Show)
            qWarning().noquote() << line;
        else
            qInfo().noquote() << line;
    }
    if (verdict != Verdict::Show)
        return;
    m_adminDialogShownThisRun = true;
    m_settings.adminDialogHinted = remember(m_settings.adminDialogHinted, f.program);
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    m_backup->soon();

    QString text;
    std::function<void()> onClick;
    if (fix == Fix::Install) {
        text = tr("它的对话框 Win顺 转不过去，只能复制路径。点这里装上索引服务（只要一次管理员权限），就能直接转过去；以管理员身份运行 Win顺 也行。");
        onClick = [this] { // the row with the install button, under 索引方式
            showSettings([this](QQuickWindow* window) {
                refreshIndexAccess(); // a window made just now knows nothing yet of this copy (portable: that row shown)
                QMetaObject::invokeMethod(window, "showPlace", Q_ARG(QVariant, QVariant(u"indexService"_s)));
            });
        };
    } else if (fix == Fix::OtherCopy) {
        text = tr("它的对话框 Win顺 转不过去，只能复制路径：这台电脑的索引服务属于另一份 Win顺。以管理员身份运行这一份 Win顺 就能转过去。");
    } else {
        text = tr("它的对话框 Win顺 转不过去，只能复制路径。以管理员身份运行 Win顺 就能转过去。");
    }
    QString who = programTitle(dialog, m_apps->apps());
    if (who.isEmpty())
        who = f.program;
    m_messages->showNotification(tr("“%1”以管理员身份运行").arg(admintap::shortTitle(who)), text, std::move(onClick));
}

// Tessoa's own Open or Save window, shown in place of Windows' for a program
// (filedialog::isTessoaPicker): nothing can take it to a folder, so Ctrl+G and
// going by itself do nothing there, and the bar under it only copies paths and
// says why. In the log and the journal once a program a run. Told once ever
// in a notification when it matters (Ctrl+G or going by itself is on) and the
// bar is not there to say so, after a moment in front, if the tray icon is
// there to show it.
void App::tessoaPickerFront(HWND dialog)
{
    const HWND owner = ::GetWindow(dialog, GW_OWNER);
    const QString program = owner ? foreground::programOf(owner) : QString(); // "Weixin.exe"
    const bool following = m_settings.dialogJump || m_settings.dialogAutoJump;
    const auto barSays = [this, dialog] {
        return m_settings.dialogBar
            && !m_settings.dialogBarExcludedApps.contains(foreground::programOf(dialog), Qt::CaseInsensitive);
    };
    if (const QString seen = program.toLower(); !m_tessoaPickerLogged.contains(seen)) {
        m_tessoaPickerLogged.push_back(seen);
        const bool bar = barSays();
        diagnostics::record(u"tessoa-picker"_s, {{u"program"_s, program}, {u"following"_s, following}, {u"bar"_s, bar}});
        const QString line = u"File dialog of %1: Tessoa's own window (Tessoa takes over Open and Save). It cannot be "
                             u"taken to a folder: no Ctrl+G, no going by itself; %2"_s.arg(
                                 program.isEmpty() ? u"a program"_s : program,
                                 bar ? u"the bar under it copies paths"_s : u"no bar under it (off for it)"_s);
        if (following) // what was asked for does not happen: in the log as it is by default
            qWarning().noquote() << line;
        else
            qInfo().noquote() << line;
    }
    if (!following || m_settings.tessoaPickerHinted || barSays())
        return;
    QTimer::singleShot(1000ms, this, [this, dialog, program] {
        if (m_settings.tessoaPickerHinted || !m_messages || !m_dialogJump || m_dialogJump->dialog() != dialog
            || !::IsWindowVisible(dialog))
            return;
        // No tray icon, nowhere to show it: the warning above is the record,
        // and it is not counted as told (asked again with the next one).
        if (!m_messages->trayVisible())
            return;
        m_settings.tessoaPickerHinted = true;
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
        m_backup->soon();
        // Short: a Windows notification shows about four lines of it.
        const QString text = program.isEmpty()
            ? tr("点 Tessoa 窗口里的“改用系统窗口”，就能转过去。")
            : tr("点 Tessoa 窗口里的“改用系统窗口”，或在 Tessoa 设置的安装页把 %1 加入“不接管的程序”，就能转过去。")
                  .arg(program);
        m_messages->showNotification(tr("Tessoa 的窗口不能自动跳转"), text);
    });
}

// A Rustyfiles window was asked what it shows (for Ctrl+G, the bar's
// suggestions, the folder menu) and its state pipe is off (GitHub #549): its
// folders are left out. In the log and the journal once a run; told once ever
// in a notification, if the tray icon is there to show it (else asked again
// with the next one).
void App::rustyfilesStateOff()
{
    if (!std::exchange(m_rustyfilesOffLogged, true)) {
        diagnostics::record(u"rustyfiles-state-off"_s);
        qInfo().noquote() << u"Rustyfiles: what its windows show cannot be read while its Settings > Advanced > "
                             u"\"Let scripts read the open folders\" is off"_s;
    }
    if (m_settings.rustyfilesStateHinted || !m_messages || !m_messages->trayVisible())
        return;
    m_settings.rustyfilesStateHinted = true;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    m_backup->soon();
    m_messages->showNotification(tr("读取 Rustyfiles 打开的文件夹"),
        tr("在 Rustyfiles 的“设置 › 高级”里打开“Let scripts read the open folders”，Ctrl+G 和对话框的建议就能用上它打开的文件夹。"));
}

void App::logLauncherLostFront(HWND front)
{
    static constexpr qint64 kJustShownMs = 1500;
    // Opened by typing in a folder window, it is said whenever it goes: with
    // File Explorer's preview pane open it went by itself now and then, well
    // after it came (GitHub #566). A click elsewhere has a button down as
    // the front changes; a window that took the front itself has none, and
    // the last key may be long ago.
    const HWND typedIn = m_typingOrigin.root && ::IsWindow(m_typingOrigin.root) ? ::GetAncestor(m_typingOrigin.root, GA_ROOT) : nullptr;
    if (!m_launcherShown.isValid() || (!typedIn && m_launcherShown.elapsed() > kJustShownMs) || m_launcherLostFrontLogged >= 20)
        return;
    ++m_launcherLostFrontLogged;
    LASTINPUTINFO last {sizeof last};
    const bool known = ::GetLastInputInfo(&last);
    const bool input = !known || static_cast<std::int32_t>(last.dwTime - m_launcherFrontTick) > 0;
    QString what = u"no window"_s;
    if (front) {
        wchar_t className[256] {};
        ::GetClassNameW(front, className, static_cast<int>(std::size(className)));
        what = QString::fromWCharArray(className) + u" (" + foreground::programOf(front) + u')';
    }
    QString typed;
    if (typedIn) {
        const bool button = (::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) | ::GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
        typed = u"- typed in a folder window, %1, mouse button %2, last input %3 ms ago "_s
                    .arg(front && ::GetAncestor(front, GA_ROOT) == typedIn ? u"which took the front"_s : u"another took the front"_s,
                        button ? u"down"_s : u"up"_s)
                    .arg(known ? static_cast<qint64>(::GetTickCount() - last.dwTime) : qint64(-1));
    }
    qWarning().noquote() << "Launcher: lost the front" << m_launcherShown.elapsed() << "ms after it was asked for, to"
                         << what << (input ? "- input since" : "- no input since") << typed << "- it goes";
    // What its own window was at that moment: a launcher that comes and has
    // the front taken back at once, again and again (website feedback
    // 913dc470, after the displays changed five times in a minute: "it comes
    // but nothing answers the mouse"), is there to be seen or is not, on a
    // screen or off them all, under the pointer that clicked or not. The log
    // line above says none of it.
    const auto hwnd = reinterpret_cast<HWND>(m_window->winId());
    RECT rect {};
    ::GetWindowRect(hwnd, &rect);
    POINT pointer {};
    ::GetCursorPos(&pointer);
    DWORD cloaked = 0;
    ::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    wchar_t under[128] {};
    ::GetClassNameW(::GetAncestor(::WindowFromPoint(pointer), GA_ROOT), under, 128);
    const bool button = (::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) | ::GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
    diagnostics::record(u"launcher-lost-front"_s,
        {{u"after_ms"_s, m_launcherShown.elapsed()},
            {u"to"_s, what},
            {u"input_since"_s, input},
            {u"button_down"_s, button},
            {u"window_visible"_s, ::IsWindowVisible(hwnd) != FALSE},
            {u"window_enabled"_s, ::IsWindowEnabled(hwnd) != FALSE},
            {u"window_minimized"_s, ::IsIconic(hwnd) != FALSE},
            {u"window_cloaked"_s, static_cast<int>(cloaked)},
            {u"window_on_a_screen"_s, ::MonitorFromRect(&rect, MONITOR_DEFAULTTONULL) != nullptr},
            {u"window_size"_s, u"%1x%2"_s.arg(rect.right - rect.left).arg(rect.bottom - rect.top)},
            {u"handle_as_shown"_s, hwnd == m_launcherShownHandle},
            {u"qt_visible"_s, m_window->isVisible()},
            {u"qt_exposed"_s, m_window->isExposed()},
            {u"pointer_in_window"_s, ::PtInRect(&rect, pointer) != FALSE},
            {u"window_under_pointer"_s, QString::fromWCharArray(under)},
            {u"screens"_s, static_cast<int>(QGuiApplication::screens().size())}});
}

void App::hideLauncher()
{
    ++m_contextFolderAsk;
    m_runContextWindow = nullptr;
    if (m_launcher)
        m_launcher->resetContextFolder();
    cancelTypingSelection();
    hideSelectionMark();
    m_typingOrigin = {}; // whatever opened it, that opening is over
    stopLauncherRouting(); // the keys are the window's in front again
    if (!m_window || !m_window->isVisible() || m_launcherClosing)
        return;
    learnLauncherUse();
    if (m_launcher->systemMenuOpen())
        ::EndMenu(); // the shell's menu over it (Shift+right-click) goes with it: double Ctrl, say
    m_launcherHidden.start();
    m_boxPressGrace.stop();
    m_namesRevealWait.stop();
    m_deferredSharesLook = false;
    restoreLauncherInputMode(); // while it may still have the focus (an input method shared by all programs follows)
    if (std::exchange(m_deliverTyping, false)) {
        // Going before the keys typed for it went (they wait for it to be
        // ready, deliverTyping): once it was active, the hook has them as it
        // did before that wait, asking for the launcher again from the Start
        // menu (GitHub #66). Not ready: they go once it says it is again,
        // shown anew, never into it as it is now (GitHub #103). Never active,
        // its hold gives up on them.
        m_typingCap.stop();
        const bool wasActive = m_handoff.active != std::chrono::steady_clock::time_point {};
        m_handoff.outcome = wasActive ? u"hidden"_s : u"hidden-before-active"_s;
        if (wasActive && m_typing) {
            m_handoff.delivered = std::chrono::steady_clock::now();
            m_typing->deliver(false);
        }
    }
    endHandoff();
    m_launcher->closePreview(); // at once, not after the slide
    if (clipboardUnderLauncher())
        hideClipboard(false);
    // Pinned and minimized (GitHub #418), closed from its taskbar button: back
    // to its size and place unseen and not made active, then hidden. Hidden
    // minimized, it would come back so, and be placed where it is not.
    if (const HWND hwnd = reinterpret_cast<HWND>(m_window->winId()); ::IsIconic(hwnd)) {
        win::setCloaked(m_window, true); // dropped as it is hidden
        ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        finishHidingLauncher();
        return;
    }
    // Slid out, unless it was never seen (still waiting for its first frame).
    if (m_launcherReveal.pending() || m_prewarming.load() || m_typedRows == TypedRows::Awaited) {
        finishHidingLauncher();
        return;
    }
    m_launcherClosing = true;
    m_launcher->setClosing(true);
    // The box idle at once; the launcher keeps its look (in the box: no
    // field) until it is gone.
    if (m_searchBox && m_launcherOverBox) {
        m_searchBox->setText({}); // the placeholder again
        updateSearchBoxLook();
    }
    m_placement->slideOut([this] {
        if (m_launcherClosing)
            finishHidingLauncher();
    });
}

// The launcher goes, having been used for the first time since the memory
// was given back: what is in memory now and was not kept came back for this
// use (or for what ran meanwhile; HotPages tells them apart over two such
// uses). Less what its opening needs, which m_launcherPages has, and the
// file index, which is kept by its blocks.
void App::learnLauncherUse()
{
    if (!std::exchange(m_recordUse, false) || !m_launcher || m_launcher->query().isEmpty())
        return; // nothing typed: the opening alone
    std::thread([pages = m_usePages, launcher = m_launcherPages, clipboard = m_clipPages, bar = m_barPages,
                    index = m_index ? m_index->index() : nullptr] {
        const PageSet resident = PageSet::resident();
        pages->pruneUncommitted();
        pages->learn(notKeptYet(resident, {launcher.get(), clipboard.get(), bar.get(), pages.get()}, index));
    }).detach();
}

// A file dialog came to the front, and the bar is about to come under it:
// nothing was pressed for it, so this is its "press". What it needs to come
// up is read back ahead, as for the launcher and the clipboard (beginTrigger):
// stayed when the rest was given back, unless Windows took it all the same.
void App::barComing()
{
    if (!m_barWindow || !m_barPages || (m_dialogBar && m_dialogBar->isShown()))
        return;
    const std::uint64_t now = ::GetTickCount64();
    const std::uint64_t idleMs = m_barShownTick ? now - m_barShownTick : 0;
    m_barShownTick = now;
    const qint64 trimmedAt = m_idleTrim ? m_idleTrim->lastTrim().atMs : 0;
    const bool trimmed = trimmedAt > m_barSeenMs;
    if (m_idleTrim)
        m_idleTrim->used(); // it may come without ever taking the focus, which would tell IdleTrim
    if ((trimmed || idleMs >= 15'000) && m_barPages->bytes() > 0)
        std::thread([kept = m_barPages->pages()] { kept.prefetch(); }).detach();
    // Its first frame from now on tells what else it uses (barSeen).
    if (!std::exchange(m_recordBar, trimmed) && trimmed) {
        connect(m_barWindow, &QQuickWindow::frameSwapped, this, &App::barSeen,
            static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::SingleShotConnection));
    }
    if (!trimmed)
        m_barSeenMs = QDateTime::currentMSecsSinceEpoch();
}

// The bar drew the frame it was shown for, the first time since the memory
// was given back: what is in memory now and no window keeps yet came back
// for it (or for what ran meanwhile; HotPages tells them apart over two).
void App::barSeen()
{
    m_barSeenMs = QDateTime::currentMSecsSinceEpoch();
    if (!std::exchange(m_recordBar, false))
        return;
    std::thread([pages = m_barPages, launcher = m_launcherPages, clipboard = m_clipPages, use = m_usePages,
                    index = m_index ? m_index->index() : nullptr] {
        const PageSet resident = PageSet::resident();
        pages->pruneUncommitted();
        pages->learn(notKeptYet(resident, {launcher.get(), clipboard.get(), pages.get(), use.get()}, index));
    }).detach();
}

void App::finishHidingLauncher()
{
    // Gone, no longer on its way out: what comes next is a new opening. Not
    // earlier (hideLauncher): brought back while it slid out, it was seen
    // all along, and a press after that closes it.
    m_launcherRevealedAt.reset();
    m_launcherClosing = false;
    m_launcher->setClosing(false);
    m_launcherOverBox = false;
    if (m_launcher->inTaskbarBox()) {
        m_launcher->setInTaskbarBox(false);
        if (m_searchBox) {
            m_searchBox->setText({});
            updateSearchBoxLook();
        }
    }
    if (!m_window || !m_window->isVisible())
        return;
    m_window->hide();
    m_lastActivityMs[static_cast<std::size_t>(TriggerWindow::Launcher)] = ::GetTickCount64();
    ++m_revealArmSeq;
    m_namesRevealWait.stop();
    m_deferredSharesLook = false;
    m_launcherReveal.cancel();
    m_typedRows = TypedRows::No;
    m_typedRowsCap.stop();
    win::setCloaked(m_window, false); // hidden before its first frame: drop the cloak
    m_launcher->handleHidden();
    if (m_launcher->panel())
        setPanel(false); // the next opening is the box (hidden: nothing to see of it)
    if (m_pendingSettings && !m_clipClosing) {
        // Queued so Placement::slideOut() finishes resetting the hidden
        // launcher's opacity before Settings opens.
        QMetaObject::invokeMethod(this, [this] {
            if (auto at = std::exchange(m_pendingSettings, {});
                at && !m_launcherClosing && !m_clipClosing && !launcherShown())
                showSettingsNow(*at);
        }, Qt::QueuedConnection);
    }
}

void App::showSearchPanel()
{
    showLauncher({}, {}, false, nullptr, nullptr, false, {}, true);
}

// The panel's own hotkey (GitHub #206). Pressed again with the panel up and
// in front, it closes it, as the launcher's does (GitHub #330: it stayed,
// only Esc closed it); with the small box up it makes that the panel; behind
// another window it comes forward. A press made before it was there to be
// seen leaves it (seenBy, GitHub #111).
void App::panelHotkey(std::optional<std::uint64_t> pressedAt)
{
    const std::uint64_t at = pressedAt.value_or(::GetTickCount64());
    const bool up = launcherShown() && m_window && !clipboardInCharge();
    if (up && shortcutAction(true, m_window->isActive(), m_launcher->panel(), true, seenBy(m_launcherRevealedAt, at)) == ShortcutAction::Hide) {
        hideLauncher();
        if (m_triggers)
            m_triggers->decided("hide");
        return;
    }
    if (m_triggers)
        m_triggers->decided("panel", TriggerWindow::Launcher);
    showSearchPanel();
    if (!m_launcherReveal.pending())
        openingSeen(TriggerWindow::Launcher);
}

void App::settingsHotkey()
{
    if (m_settingsWindow && m_settingsWindow->isVisible()
        && !(m_settingsWindow->windowState() & Qt::WindowMinimized)
        && m_settingsWindow->isActive()) {
        m_settingsWindow->close();
        return;
    }
    showSettings();
}

void App::togglePanel()
{
    if (m_window && m_window->isVisible() && !m_launcherClosing)
        setPanel(!m_launcher->panel());
}

void App::applyLauncherPin()
{
    if (!m_window || !m_window->handle())
        return;
    win::setTaskbarWindow(m_window, m_launcher->pinned() && !m_prewarming.load());
    win::setOnTop(m_window, m_pinnedStacking.onTop(m_launcher->pinned(), m_settings.pinnedOnTop));
    if (m_preview)
        m_preview->restack(); // with it: beside it still, and covered when it is
}

// Pinned, it stays as something is opened from it. What was opened is what
// the user asked to see: the launcher (and its preview) stands back among the
// other windows for it, kept over them or not, and is over them again once
// it is in front itself (PinnedStacking).
void App::launcherOpenedSomething()
{
    if (!launcherShown() || !m_launcher->pinned())
        return;
    m_pinnedStacking.opened(PinnedStacking::Clock::now());
    applyLauncherPin();
}

void App::launcherPinnedChanged()
{
    applyLauncherPin();
    // Over the box, its field drawn there: pinned, the window is one of its
    // own (it stays while the user works elsewhere, and can be dragged
    // away), so the field comes back into it and the box goes idle. Where it
    // stands, it stays; the next press on the box brings it to the front.
    if (!m_launcher->pinned() || !launcherShown() || !m_launcherOverBox)
        return;
    if (m_launcher->inTaskbarBox())
        m_launcher->setInTaskbarBox(false);
    if (m_searchBox) {
        m_searchBox->setText({});
        updateSearchBoxLook();
    }
    m_launcherOverBox = false;
    m_launcher->setPureSearch(m_settings.pureSearch);
}

void App::setPanel(bool on, bool opening)
{
    if (!m_window || on == m_launcher->panel())
        return;
    const auto armPanelUncloak = [this] {
        auto connection = std::make_shared<QMetaObject::Connection>();
        const auto uncloak = [this, connection] {
            QObject::disconnect(*connection);
            if (m_window && !m_launcherReveal.pending() && !m_prewarming.load())
                win::setCloaked(m_window, false);
        };
        *connection = connect(m_frame.get(), &WindowFrame::frameShown, this, uncloak);
        QTimer::singleShot(250ms, this, uncloak); // should no frame come
        m_frame->afterNextFrame();
    };
    if (on) {
        if (!opening && (!m_window->isVisible() || m_launcherClosing || m_launcherReveal.pending() || m_prewarming.load()))
            return;
        // Over Win顺's box on the taskbar: the field comes back into the
        // window, the box goes idle (the panel is a window of its own).
        if (m_launcher->inTaskbarBox())
            m_launcher->setInTaskbarBox(false);
        if (m_searchBox && m_launcherOverBox) {
            m_searchBox->setText({});
            updateSearchBoxLook();
        }
        m_launcherOverBox = false;
        // Expanding an already-visible box into the larger panel: cloak across
        // the native resize until the first panel frame is composed by DWM,
        // avoiding a stretched/blank intermediate frame.
        const bool seen = !opening && m_window->isVisible() && !m_launcherClosing && !m_launcherReveal.pending()
            && !m_prewarming.load();
        if (seen)
            win::setCloaked(m_window, true);
        m_launcher->setPanel(true); // Main.qml lets go of the window's size and lays the panel out
        applySearchShadow(); // the standard one before adding WS_THICKFRAME so style flags settle in one direction
        m_frame->setResizable(true);
        m_placement->enterPanel(m_window->screen()); // one move and resize: the panel's size at its spot
        if (seen)
            armPanelUncloak();
        return;
    }
    // Back to the box. A window made smaller shows its last frame cut until
    // it draws the next (pitfalls: the type strip): cloaked meanwhile, and
    // seen again once a frame of the box is on the screen.
    const std::optional<taskbar::Spot> spot = m_placement->taskbarSpot();
    const bool seen = m_window->isVisible() && !m_launcherClosing && !m_launcherReveal.pending() && !m_prewarming.load();
    if (seen)
        win::setCloaked(m_window, true);
    m_placement->leavePanel();
    m_frame->setResizable(false);
    m_launcher->setPanel(false); // Main.qml: the box's size again, before it is placed
    applySearchShadow();
    if (spot)
        m_placement->attachTaskbar(*spot);
    else
        m_placement->placeOn(m_window->screen() ? m_window->screen() : QGuiApplication::primaryScreen());
    if (seen)
        armPanelUncloak();
}

void App::showTrayMenu()
{
    // The click that asked for the menu was the last input (tick count, ms).
    LASTINPUTINFO input {sizeof input};
    ::GetLastInputInfo(&input);
    const DWORD asked = ::GetTickCount();
    const bool ready = m_index->state() == IndexService::State::Ready;
    // What is going on, in the words the settings' 运行状况 card uses (loading
    // is not building: the snapshot is read, nothing is built).
    const QStringList doing = m_background->lines(2);
    const QString info = !doing.isEmpty() ? doing.first()
        : ready ? tr("已索引 %Ln 项", nullptr, static_cast<int>(m_index->itemCount()))
                : tr("正在加载索引…");
    const QString show = tr("打开 Win顺");
    std::vector<shell::MenuItem> items {
        {ShowCommand, m_settings.doubleCtrl && m_settings.doubleTapAction == u"launcher" ? show + u'\t' + doubleCtrlName() : show, false, true, true},
        {ClipboardCommand, m_clipboardShortcut.isEmpty() ? tr("剪贴板历史") : tr("剪贴板历史") + u'\t' + m_clipboardShortcut},
        {PauseClipboardCommand, tr("暂停记录剪贴板"), m_clipboardPaused, m_settings.clipboard},
        shell::MenuItem::separator(),
        {IndexInfo, info, false, false},
        {RebuildCommand, tr("重建索引")},
        shell::MenuItem::separator(),
        {AutostartCommand, tr("开机自动启动"), autostart::isEnabled()},
        {GuideCommand, tr("功能一览…")},
        {SettingsCommand, tr("设置…")},
        {CheckUpdateCommand, tr("检查更新…") + u'\t' + QCoreApplication::applicationVersion()},
        shell::MenuItem::separator(),
        {RestartCommand, tr("重新启动")},
        {QuitCommand, tr("退出")},
    };
    // A second job (content being read while the snapshot is saved, say).
    if (doing.size() > 1) {
        const auto at = std::ranges::find_if(items, [](const shell::MenuItem& i) { return i.id == IndexInfo; });
        items.insert(at + 1, {ContentInfo, doing.at(1), false, false});
    }
    // The index service not reached (GitHub #21): said here, the reason in the settings.
    if (m_serviceWanted && m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None) {
        const auto at = std::ranges::find_if(items, [](const shell::MenuItem& i) { return i.id == IndexInfo; });
        QString text = tr("索引服务未连接，正在遍历文件夹");
        if (m_serviceState == ntfs::ServiceState::NotInstalled)
            text = m_foldersInEffect ? tr("没有索引服务，只索引选中的文件夹") : tr("没有索引服务，正在遍历文件夹");
        else if (m_serviceState == ntfs::ServiceState::Disabled)
            text = m_foldersInEffect ? tr("索引服务已停用，只索引选中的文件夹") : tr("索引服务已停用，正在遍历文件夹");
        else if (m_serviceState == ntfs::ServiceState::Starting)
            text = tr("正在等索引服务启动…");
        else if (m_foldersInEffect)
            text = tr("索引服务未连接，只索引选中的文件夹");
        items.insert(at + 1, {AccessInfo, text, false, false});
    }
    // The content index being built (a big round, not the few files written
    // lately), or paused: 暂停 / 继续 from here too, for a laptop running hot.
    if (m_settings.contentSearch && m_settings.contentIndex) {
        const ContentIndexer::Status content = m_index->contentIndexer()->status();
        if (m_settings.contentIndexPaused || (content.reading && content.total >= activity::kBigRound)) {
            const auto at = std::ranges::find_if(items, [](const shell::MenuItem& i) { return i.id == RebuildCommand; });
            items.insert(at, {PauseContentIndexCommand, tr("暂停建立内容索引"), m_settings.contentIndexPaused});
        }
    }
    // The plugins' submenus (trayMenu: the screenshot's), under the
    // clipboard's: what each said as the icon was pressed (prefetchTrayMenus).
    std::vector<std::pair<QString, QString>> pluginChoices; // PluginMenuCommand + i: the plugin, its entry
    if (m_pluginHost) {
        auto at = std::ranges::find_if(items, [](const shell::MenuItem& i) { return i.id == PauseClipboardCommand; });
        for (const auto& [id, entries] : m_trayMenus) {
            const plugin::Entry* entry = m_pluginHost->catalog().find(id);
            if (!entry || !m_pluginHost->catalog().enabled(id) || entries.isEmpty())
                continue;
            // {id, title, checked, enabled, children} or {} for a line; two levels at most.
            const auto convert = [&](const QJsonArray& array, auto& self, int depth) -> std::vector<shell::MenuItem> {
                std::vector<shell::MenuItem> out;
                for (const QJsonValue& v : array) {
                    const QJsonObject o = v.toObject();
                    const QString title = o.value(u"title"_s).toString();
                    if (title.isEmpty()) {
                        // Not first, and not two together. By its words: a submenu's entry has no id either.
                        if (!out.empty() && !out.back().text.isEmpty())
                            out.push_back(shell::MenuItem::separator());
                        continue;
                    }
                    shell::MenuItem item {0, title, o.value(u"checked"_s).toBool(), o.value(u"enabled"_s).toBool(true)};
                    if (o.value(u"children"_s).isArray() && depth < 2) {
                        item.children = self(o.value(u"children"_s).toArray(), self, depth + 1);
                    } else {
                        item.id = PluginMenuCommand + static_cast<int>(pluginChoices.size());
                        pluginChoices.emplace_back(id, o.value(u"id"_s).toString());
                    }
                    out.push_back(std::move(item));
                }
                return out;
            };
            shell::MenuItem menu {0, entry->manifest->trayMenu.pick(m_language)};
            menu.children = convert(entries, convert, 1);
            if (menu.text.isEmpty() || menu.children.empty())
                continue;
            at = items.insert(at + 1, std::move(menu));
        }
    }
    // Win顺 keeps the computer awake: said at the top, and a click ends it. Not there when it is off.
    if (const SwitchState awake = m_switches ? m_switches->state(u"keep-awake") : SwitchState {};
        awake.on == SwitchState::Value::On) {
        items.insert(items.begin(),
            {{KeepAwakeCommand,
                 awake.until.isValid() ? tr("保持唤醒（到 %1）").arg(awake.until.time().toString(u"HH:mm"_s)) : tr("保持唤醒"),
                 true},
                shell::MenuItem::separator()});
    }
    if (m_pluginUpdates && m_pluginUpdates->count() > 0) // under the line for Win顺's own update, if there is one
        items.insert(items.begin(), {{PluginUpdatesCommand, tr("%n 个插件有新版本…", "", m_pluginUpdates->count())}, shell::MenuItem::separator()});
    if (m_updater->badge()) // at the top, where it is seen
        items.insert(items.begin(),
            {{UpdateCommand, tr("Win顺 %1 可以更新了…").arg(m_updater->availableVersion())}, shell::MenuItem::separator()});
    POINT pos {};
    ::GetCursorPos(&pos);
    const DWORD built = ::GetTickCount();
    // A slow menu leaves a line in the log: which part it waited on.
    for (auto& item : items) {
        char16_t glyph = 0;
        switch (item.id) {
        case ShowCommand: glyph = 0xE721; break;
        case ClipboardCommand: glyph = 0xE77F; break;
        case PauseClipboardCommand: case PauseContentIndexCommand: glyph = 0xE769; break;
        case IndexInfo: glyph = 0xE968; break;
        case ContentInfo: glyph = 0xE8A5; break;
        case AccessInfo: glyph = 0xE7BA; break;
        case RebuildCommand: glyph = 0xE895; break;
        case AutostartCommand: glyph = 0xE7E8; break;
        case GuideCommand: glyph = 0xEA80; break;
        case SettingsCommand: glyph = 0xE713; break;
        case CheckUpdateCommand: case UpdateCommand: case PluginUpdatesCommand: glyph = 0xE896; break;
        case KeepAwakeCommand: glyph = 0xE823; break;
        case RestartCommand: glyph = 0xE72C; break;
        case QuitCommand: glyph = 0xE8BB; break;
        default: if (!item.children.empty()) glyph = 0xEA86; break;
        }
        if (glyph)
            item.glyph = QString(QChar(glyph));
        item.secondary = item.id == IndexInfo || item.id == ContentInfo || item.id == AccessInfo;
    }
    QObject* theme = m_qml->singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
    const int chosen = traymenu::popup(m_messages->hwnd(), items, pos, theme, [&](HWND, HMENU) {
        const DWORD shown = ::GetTickCount();
        if (shown - input.dwTime >= kSlowMenuMs)
            qWarning().nospace() << "Tray menu shown " << shown - input.dwTime << " ms after the click: "
                                 << asked - input.dwTime << " ms until it was asked for, " << built - asked
                                 << " ms to build, " << shown - built << " ms for Windows to show it";
    });
    if (chosen != QuitCommand && chosen != RestartCommand)
        readAutostart(); // changed outside WinShun? Ready for the next time
    if (chosen >= PluginMenuCommand && chosen - PluginMenuCommand < static_cast<int>(pluginChoices.size())) {
        const auto& [plugin, entry] = pluginChoices[chosen - PluginMenuCommand];
        m_pluginHost->notify(plugin, u"menu"_s, {{u"id"_s, entry}}, true);
    }
    prefetchTrayMenus(); // what changed meanwhile, for a menu opened by the keyboard
    switch (chosen) {
    case ShowCommand:
        showLauncher();
        break;
    case ClipboardCommand:
        showClipboard();
        break;
    case PauseClipboardCommand:
        setClipboardPaused(!m_clipboardPaused);
        break;
    case PauseContentIndexCommand:
        setContentIndexPaused(!m_settings.contentIndexPaused);
        break;
    case RebuildCommand:
        m_index->rebuild();
        m_background->rebuildRequested();
        m_apps->refresh(true); // the apps too: what people mean by it (#207)
        m_messages->showNotification(tr("正在重建索引"), tr("可以照常搜索，完成后结果会自动更新。"));
        break;
    case AutostartCommand:
        setAutostart(!autostart::isEnabled());
        break;
    case GuideCommand:
        showSettingsAt(winshunuri::parse(u"winshun:settings/guide"_s));
        break;
    case SettingsCommand:
        showSettings();
        break;
    case KeepAwakeCommand:
        if (m_switches)
            (void)m_switches->apply(u"keep-awake", SwitchIntent {SwitchIntent::Kind::Off, 0});
        break;
    case UpdateCommand:
        showUpdate();
        break;
    case PluginUpdatesCommand:
        showPluginUpdates();
        break;
    case CheckUpdateCommand:
        // A version already known is shown at once; otherwise the dialog says "checking".
        if (!m_updater->available())
            m_updater->check(true);
        showUpdate();
        break;
    case RestartCommand:
        restart({u"--background"_s});
        break;
    case QuitCommand:
        QCoreApplication::exit(0);
        break;
    default:
        break;
    }
}

void App::restart(const QStringList& arguments, Elevation elevation)
{
    m_restartArguments = arguments;
    m_restartElevation = elevation;
    // From the settings: they open again where they were.
    if (arguments.contains(u"--settings"_s) && !arguments.contains(u"--settings-at"_s) && m_settingsWindow
        && m_settingsWindow->isVisible()) {
        QVariant place;
        if (QMetaObject::invokeMethod(m_settingsWindow, "place", Q_RETURN_ARG(QVariant, place)) && place.isValid())
            *m_restartArguments << u"--settings-at"_s << place.toString();
    }
    QCoreApplication::exit(0);
}

// Started by an in-app update's helper while 管理员直读 is set (main.cpp,
// GitHub #274), or after an update started by a copy run as administrator
// (#363: raised by hand for plugins that need it): restarted as
// administrator, as a manual start would have been, once the helper is done
// (it has seen this copy come up and cleared the old files away) and nothing
// of ours is open under the user's hands; someone still at work in Win顺 a
// minute later is asked instead (#400: they had waited unaware, and raised
// it by hand). UAC asks; declined, Win顺 comes back with normal rights
// (startAgain). Once: the mark is cleared.
void App::elevateOnceUpdated()
{
    auto* timer = new QTimer(this);
    timer->setInterval(1s);
    auto wait = std::make_shared<update::ElevationWait>();
    wait->started = update::ElevationWait::Clock::now();
    connect(timer, &QTimer::timeout, this, [this, timer, wait] {
        const bool helper = update::helperRunning();
        // Still wanted: the mode may have been changed meanwhile.
        const bool direct = m_settings.indexAccess == u"direct";
        const bool raised = update::elevatedBeforeUpdate(Settings::dataDir());
        const bool wanted = (direct || raised) && userIsAdministrator() && !integrity::processElevated();
        QStringList open;
        if (launcherShown())
            open << u"launcher"_s;
        if (m_settingsWindow && m_settingsWindow->isVisible())
            open << u"settings"_s;
        if (m_clipWindow && m_clipWindow->isVisible())
            open << u"clipboard"_s;
        const bool waitedBefore = wait->windowSeen.has_value();
        const auto now = update::ElevationWait::Clock::now();
        const update::ElevationStep step = wait->next(now, helper, wanted, !open.isEmpty());
        if (!waitedBefore && wait->windowSeen) {
            diagnostics::record(u"elevation-after-update-waiting"_s, {{u"windows"_s, open.join(u',')}});
            qWarning().noquote() << "Update: back as administrator once these are put away:" << open.join(u", ");
        }
        if (step == update::ElevationStep::Wait)
            return;
        timer->deleteLater();
        update::rememberElevation(Settings::dataDir(), false);
        const auto waited = wait->helperEnded ? std::chrono::duration_cast<std::chrono::seconds>(now - *wait->helperEnded)
                                              : std::chrono::seconds(0);
        diagnostics::record(u"elevation-after-update"_s,
            {{u"restart"_s, step == update::ElevationStep::Restart}, {u"asked"_s, step == update::ElevationStep::Ask},
                {u"waited_s"_s, static_cast<qint64>(waited.count())}, {u"helper_still_running"_s, helper},
                {u"direct_read"_s, direct}, {u"elevated_before_update"_s, raised}});
        qWarning() << "Update: back as administrator after the update:" << static_cast<int>(step) << "(direct read"
                   << direct << ", elevated before" << raised << ", waited" << waited.count() << "s )";
        if (step == update::ElevationStep::Restart)
            restart({u"--background"_s}, Elevation::Elevated);
        else if (step == update::ElevationStep::Ask)
            askToElevateAfterUpdate();
    });
    timer->start();
}

// The windows were still in use a minute after the update: one click from
// the notification, which also says why the plugins' cards show normal rights.
void App::askToElevateAfterUpdate()
{
    if (!m_messages)
        return;
    m_messages->showNotification(tr("Win顺 已更新"),
        tr("更新前它以管理员身份运行，现在是普通权限。点这里以管理员身份重新启动，Windows 会请你确认一次。"), [this] {
            const bool settingsOpen = m_settingsWindow && m_settingsWindow->isVisible();
            // The settings open again where they were (restart).
            restart({settingsOpen ? u"--settings"_s : u"--background"_s}, Elevation::Elevated);
        });
}

// ---- 索引方式: how the volumes are read (GitHub #21) --------------------------

void App::applyAutostartLevel()
{
    const std::optional<bool> task = autostart::taskElevated();
    // A portable copy upgraded in place: its task from before 0.8.0 runs it
    // elevated at login, while a double click runs it with normal rights now
    // (the manifest's asInvoker), with another way to the volumes and other
    // folders seen. The old way is kept, as the mode, said so in the
    // settings; another mode chosen rewrites the task. An installed copy's
    // task is rewritten by the installer (--take-autostart).
    if (task == true && m_settings.indexAccess == u"auto" && !Settings::portableFolder().isEmpty()) {
        m_settings.indexAccess = u"direct"_s;
        m_settings.save();
        m_accessTakenFromTask = true; // worded in refreshIndexAccess, once the language is applied
    }
    autostart::setElevated(m_settings.indexAccess == u"direct" && userIsAdministrator());
    reconcileAutostart(task);
}

void App::reconcileAutostart(const std::optional<bool>& task)
{
    const bool want = autostart::elevated();
    if (!task || *task == want)
        return;
    // Only an elevated process may: a task that runs elevated is refused to
    // one with normal rights even to make it run with those (or to delete
    // it; measured 2026-10-14, pitfalls), and one may not raise a task
    // either. The elevated copy does it as it starts: at login, by the very
    // task, or restarted as administrator from the settings.
    if (!integrity::processElevated())
        return;
    qWarning("WinShun: the autostart task now starts Win顺 %s", want ? "as administrator" : "with normal rights");
    autostart::setEnabled(true);
}

void App::setAutostart(bool on)
{
    autostart::setEnabled(on);
    // Windows refuses a process with normal rights to remove a task that
    // starts Win顺 elevated (管理员直读; GitHub #67: the switch would not
    // move): removed as administrator then, UAC asks.
    if (!on && autostart::isEnabled() && !integrity::processElevated()) {
        autostart::removeAsAdministrator([this](bool ran) {
            QMetaObject::invokeMethod(
                this,
                [this, ran] {
                    showAutostart();
                    if (autostart::isEnabled()) {
                        m_messages->showNotification(tr("开机自启没有关闭"),
                            ran ? tr("Windows 没有让 Win顺 删除它。")
                                : tr("它是以管理员身份设置的，关闭时要在 Windows 的提示里点“是”。"));
                    }
                },
                Qt::QueuedConnection);
        });
    }
    showAutostart(); // what it is now, written or not
}

void App::readAutostart()
{
    autostart::refresh([this] { QMetaObject::invokeMethod(this, [this] { showAutostart(); }, Qt::QueuedConnection); });
}

void App::showAutostart()
{
    if (m_settingsEditor)
        m_settingsEditor->refreshAutostart();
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
}

QString App::serviceProblem(ntfs::ServiceState state) const
{
    // What is indexed meanwhile (GitHub #52): the chosen folders, or every disk, walked.
    const bool folders = m_foldersInEffect;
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
    state.elevated = integrity::processElevated();
    state.administrator = userIsAdministrator();
    state.portable = !Settings::portableFolder().isEmpty();
    state.serviceInstalled = scmState != ntfs::ServiceState::NotInstalled && scmState != ntfs::ServiceState::Unknown;
    state.serviceShipped = QFile::exists(QCoreApplication::applicationDirPath() + u"/WinShunService.exe"_s);
    state.serviceState = QString::fromLatin1(ntfs::ServiceVolumeAccess::stateName(scmState));
    state.serviceInstallable = state.administrator;
    // An older portable copy may have registered the service from a
    // user-writable folder, where a non-administrator could replace it and run
    // as SYSTEM (a local privilege escalation). The settings offer to repair it
    // (reinstall, which now copies into a protected folder).
    state.serviceUnsafeLocation = state.serviceInstalled && ntfs::ServiceVolumeAccess::registeredInUnsafeLocation();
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
        m_serviceMessage = tr("Win顺 旁边没有 WinShunService.exe");
        refreshIndexAccess();
        return;
    }
    enum class ServiceAction { Install, Update, Repair, Enable, Start, Uninstall };
    ServiceAction action = ServiceAction::Uninstall;
    if (install) {
        const ntfs::ServiceState scmState = ntfs::ServiceVolumeAccess::state();
        const bool installed = scmState != ntfs::ServiceState::NotInstalled && scmState != ntfs::ServiceState::Unknown;
        const bool unsafe = installed && ntfs::ServiceVolumeAccess::registeredInUnsafeLocation();
        const bool unreachable = installed && scmState == ntfs::ServiceState::Running
            && m_serviceWanted && m_index && m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None
            && !m_serviceWhy.isEmpty();
        if (unsafe || unreachable)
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

// ---- AI 助手: the MCP server --------------------------------------------------

namespace {

// Each call the AI clients make, in %LOCALAPPDATA%\WinShun\mcp.log (over
// 1 MB it becomes mcp.old.log and a new one starts).
void logMcpCall(const QString& line)
{
    const QString path = Settings::dataDir() + u"\\mcp.log"_s;
    if (QFile::exists(path) && QFile(path).size() > (1 << 20)) {
        const QString old = Settings::dataDir() + u"\\mcp.old.log"_s;
        QFile::remove(old);
        QFile::rename(path, old);
    }
    QFile file(path);
    if (file.open(QIODevice::Append | QIODevice::Text))
        file.write(line.toUtf8() + '\n');
}

QString clipKindName(ClipKind kind)
{
    switch (kind) {
    case ClipKind::Link:
        return u"link"_s;
    case ClipKind::Path:
        return u"path"_s;
    case ClipKind::Files:
        return u"files"_s;
    case ClipKind::Image:
        return u"image"_s;
    case ClipKind::Text:
        break;
    }
    return u"text"_s;
}

} // namespace

mcp::Policy App::mcpPolicy() const
{
    mcp::Policy policy;
    policy.allowOpen = m_settings.mcpAllowOpen;
    policy.allowClipboard = m_settings.mcpClipboard;
    policy.clipboardHistory = m_settings.clipboard; // without a history there is nothing to read
    policy.allowScreenshot = m_settings.mcpScreenshot;
    policy.settingsMode = m_settings.mcpSettings == u"auto" ? mcp::SettingsMode::Auto
        : m_settings.mcpSettings == u"off"                  ? mcp::SettingsMode::Off
                                                            : mcp::SettingsMode::Ask;
    policy.captureEnabled = screenshotPluginOn();
    policy.excludedPaths = m_settings.mcpExcludedPaths;
    policy.content = m_settings.contentSearch;
    policy.contentExtensions = m_settings.contentExtensions;
    policy.contentSizeLimits = m_settings.contentSizeLimits();
    policy.contentDocuments = m_settings.contentDocuments;
    policy.contentInLowPriority = m_settings.contentInLowPriority;
    policy.excludedTypes = m_settings.excludedTypes;
    policy.excludedFileNames = m_settings.excludedFileNames;
    policy.kindOrder = m_settings.resultKindOrder();
    return policy;
}

// What the tool hosts need from the app: the AI's (applyMcp) and the
// plugins' (pluginTools) alike, each on an engine of its own.
mcp::Services App::toolServices() const
{
    mcp::Services services;
    services.index = m_index.get();
    services.version = QStringLiteral(WINSHUN_VERSION);
    services.history = [this] { return m_history->items(); };
    services.open = [](const QString& path, std::function<void(bool)> done) { shell::open(path, false, std::move(done)); };
    services.reveal = [](const QString& path, std::function<void(bool)> done) {
        shell::reveal(path);
        done(true);
    };
    services.clipboard = [this](const mcp::ClipQuery& query) {
        std::vector<mcp::ClipSummary> out;
        ClipFilter filter;
        filter.query = query.query;
        for (const int row : m_clipStore->find(filter)) {
            const Clip& c = m_clipStore->clips()[static_cast<std::size_t>(row)];
            const QString kind = clipKindName(c.kind);
            if (query.kind != u"all" && kind != query.kind)
                continue;
            if (std::ssize(out) >= query.limit)
                break;
            mcp::ClipSummary summary;
            summary.id = c.id;
            summary.kind = kind;
            summary.text = c.text.left(query.maxChars);
            summary.chars = c.textLength;
            summary.created = c.created;
            summary.used = c.used;
            summary.source = c.source;
            if (const ClipGroup* group = c.group != 0 ? m_clipStore->group(c.group) : nullptr)
                summary.group = group->name;
            summary.pinned = c.group == ClipStore::kPinned;
            summary.width = c.width;
            summary.height = c.height;
            out.push_back(std::move(summary));
        }
        return out;
    };
    services.clipboardText = [this](qint64 id) -> std::optional<QString> {
        if (!m_clipStore->clip(id))
            return std::nullopt;
        return m_clipStore->payload(id).text;
    };
    services.screenshots = [this](const QString& query, int limit) {
        std::vector<mcp::ScreenshotSummary> out;
        if (!m_clipStore || !m_clipStore->isOpen())
            return out;
        ClipFilter filter;
        filter.screenshots = true;
        filter.query = query;
        for (const int row : m_clipStore->find(filter)) {
            if (std::ssize(out) >= limit)
                break;
            const Clip& c = m_clipStore->clips()[static_cast<std::size_t>(row)];
            out.push_back({c.id, c.created, c.width, c.height, c.ocr,
                m_clipStore->imagePending(c.id) ? QString() : m_clipStore->imagePath(c.id)});
        }
        return out;
    };
    services.log = [](const QString& line) { logMcpCall(line); };
    return services;
}

void App::confirmScreenshot(const mcp::ScreenshotRequest& request, std::function<void(mcp::ScreenshotTaken)> done)
{
    if (m_screenshotAsk) {
        done({u"Another screenshot request is waiting for the user's answer; try again later."_s});
        return;
    }
    // 1 is the primary monitor (Qt lists it first), then the others.
    const QList<QScreen*> screens = QGuiApplication::screens();
    QScreen* screen = nullptr;
    if (request.monitor == 0)
        screen = QGuiApplication::screenAt(QCursor::pos());
    else if (request.monitor <= screens.size())
        screen = screens[request.monitor - 1];
    if (!screen && request.monitor == 0)
        screen = QGuiApplication::primaryScreen();
    const auto* native = screen ? screen->nativeInterface<QNativeInterface::QWindowsScreen>() : nullptr;
    if (!screen || !native) {
        done({u"There is no monitor %1: this PC has %2."_s.arg(request.monitor).arg(screens.size())});
        return;
    }
    const int number = static_cast<int>(screens.indexOf(screen)) + 1;
    // Its pixels as Windows has them: logical size × scale rounds (1707 × 1.5 = 2561).
    MONITORINFO info {.cbSize = sizeof(MONITORINFO)};
    ::GetMonitorInfoW(static_cast<HMONITOR>(native->handle()), &info);
    const QSize pixels(info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top);
    const bool primary = screen == QGuiApplication::primaryScreen();
    auto ask = std::make_unique<ScreenshotAsk>();
    ask->done = std::move(done);
    ask->monitor = native->handle();
    ask->label = u"monitor %1 (%2x%3%4)"_s.arg(number).arg(pixels.width()).arg(pixels.height()).arg(primary ? u", primary"_s : QString());
    const QString words = tr("显示器 %1（%2 × %3%4）").arg(number).arg(pixels.width()).arg(pixels.height())
        .arg(primary ? tr("，主显示器") : QString());

    ask->frame = std::make_unique<WindowFrame>(false);
    QQmlComponent component(m_qml.get(), u"WinShun"_s, u"ScreenshotConfirm"_s);
    QObject* object = component.createWithInitialProperties({
        {u"frame"_s, QVariant::fromValue(ask->frame.get())},
        {u"client"_s, request.client.trimmed().isEmpty() ? tr("一个 AI 客户端") : request.client.trimmed()},
        {u"monitor"_s, words},
    });
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << "take_screenshot: no confirmation window:" << component.errorString();
        delete object;
        ask->done({u"Win顺 could not ask the user, so no screenshot was taken."_s});
        return;
    }
    prepareBackdrop(window);
    window->create();
    styleWindow(window, SystemTheme::backdropAvailable());
    win::setDarkFrame(window, isDarkMode());
    ask->frame->setWindow(window);
    const int signal = object->metaObject()->indexOfSignal("answered(int)");
    const int slot = metaObject()->indexOfMethod("screenshotAnswered(int)");
    if (signal >= 0 && slot >= 0)
        QObject::connect(object, object->metaObject()->method(signal), this, metaObject()->method(slot));
    window->setScreen(screen);
    // In the middle of the work area, again when its wrapped text settles
    // its height (after the first layout, the window grew downwards).
    const auto centre = [window, screen = QPointer<QScreen>(screen)] {
        if (!screen)
            return;
        const QRect area = screen->availableGeometry();
        window->setPosition(area.center() - QPoint(window->width() / 2, window->height() / 2));
    };
    centre();
    connect(window, &QWindow::heightChanged, window, centre);
    ask->window = window;
    m_screenshotAsk = std::move(ask);
    window->show();
    window->raise();
    win::bringToFront(window);
    window->requestActivate();
    qInfo().noquote() << "take_screenshot: asking the user for" << m_screenshotAsk->label << "for" << request.client;
}

void App::screenshotAnswered(int how)
{
    std::unique_ptr<ScreenshotAsk> ask = std::move(m_screenshotAsk);
    if (!ask)
        return;
    // Gone after the signal that told it returned; its frame after it.
    if (ask->window) {
        // No fade-out: the grab below must not catch the dialog on its way out.
        win::disableTransitions(ask->window);
        ask->window->hide();
        ask->window->deleteLater();
    }
    ask->frame.release()->deleteLater();
    qInfo().noquote() << "take_screenshot:" << (how == 1 ? "allowed" : how == 0 ? "refused" : "no answer in time");
    if (how != 1) {
        ask->done({how == 0 ? u"The user refused the screenshot."_s
                            : u"The user did not answer within 30 seconds, so no screenshot was taken."_s});
        return;
    }
    const QString folder = QDir::tempPath() + u"/WinShun/mcp"_s;
    std::thread([monitor = ask->monitor, label = ask->label, done = std::move(ask->done), folder] {
        // The hidden dialog is off the screen once the desktop has composed twice.
        ::DwmFlush();
        ::DwmFlush();
        capture::Grabber grabber;
        QString report;
        const std::vector<capture::Grabber::Shot> shots = grabber.grab(&report);
        const auto shot = std::ranges::find_if(shots, [&](const capture::Grabber::Shot& s) { return s.monitor == monitor; });
        if (shot == shots.end() || shot->image.isNull()) {
            done({u"The monitor could not be captured (it may have been unplugged)."_s});
            return;
        }
        QDir().mkpath(folder);
        const QString path = folder + u"/screenshot-"_s
            + QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmmss-zzz"_s) + u".png"_s;
        if (!shot->image.save(path, "PNG")) {
            done({u"The screenshot could not be written to the temporary folder."_s});
            return;
        }
        done({{}, path, shot->image.width(), shot->image.height(), label});
    }).detach();
}

void App::applyMcp()
{
    if (!m_settings.mcp) {
        closeSettingsConfirm(); // a card for a call that goes with the host
        m_aiBridge.reset();
        m_mcpServer.reset();
        m_mcpHost.reset();
        m_mcpEngine.reset();
        m_mcpContentEngine.reset();
        refreshMcpStatus();
        return;
    }
    if (!m_mcpServer) {
        // Its own engine: an engine runs only its newest request, so one
        // shared with the launcher would drop the launcher's searches. And
        // one more for content searches (seconds), which a name search
        // (milliseconds) would otherwise wait behind: an AI agent runs
        // several ws commands at once. Made now: an idle engine is a dozen or
        // so sleeping threads (its worker and pool), no work for the CPU.
        m_mcpEngine = std::make_unique<SearchEngine>(m_index.get(), m_apps.get(), m_places.get());
        m_mcpContentEngine = std::make_unique<SearchEngine>(m_index.get());
        mcp::Services services = toolServices();
        services.engine = m_mcpEngine.get();
        services.contentEngine = m_mcpContentEngine.get();
        // The AI's alone: plugins never take pictures of the screen.
        services.takeScreenshot = [this](const mcp::ScreenshotRequest& request, std::function<void(mcp::ScreenshotTaken)> done) {
            confirmScreenshot(request, std::move(done));
        };
        // Likewise the AI's alone: the settings tools.
        services.getSettings = [this](const mcp::SettingsQuery& query) { return describeAiSettings(query); };
        services.planSettings = [this](const QJsonArray& changes) { return planAiSettings(changes); };
        services.confirmSettings = [this](const mcp::SettingsAsk& ask, std::function<void(mcp::SettingsAnswer, bool)> done) {
            confirmSettingsChange(ask, std::move(done));
        };
        services.cancelSettings = [this] { closeSettingsConfirm(); };
        services.applySettings = [this](const mcp::SettingsApply& apply, std::function<void(mcp::ToolResult)> done) {
            applyAiSettings(apply, std::move(done));
        };
        services.openSettings = [this](const QString& key, const QString& section) { return openAiSettings(key, section); };
        // ws plugin, the command line's alone.
        services.plugins = [this](const QString& tool, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (m_pluginCommands)
                m_pluginCommands->run(tool, arguments, std::move(done));
            else
                done({{}, true, u"Win顺's plugins are not available."_s});
        };
        m_mcpHost = std::make_unique<mcp::ToolHost>(std::move(services));
        m_mcpHost->setPolicy(mcpPolicy());
        m_mcpServer = std::make_unique<mcp::McpServer>(m_mcpHost.get(), QStringLiteral(WINSHUN_VERSION));
        connect(m_mcpServer.get(), &mcp::McpServer::sessionsChanged, this, &App::refreshMcpStatus);
        // ws calls: not one status line per call (an agent runs several a second),
        // and none at all while no settings window is there to show it.
        connect(m_mcpServer.get(), &mcp::McpServer::cliCalled, this, [this] {
            if (settingsShown() && !m_cliTallyTimer.isActive()) // hidden: read as it opens (refreshMcpStatus)
                m_cliTallyTimer.start();
        });
        connect(m_mcpHost.get(), &mcp::ToolHost::toolsChanged, this, &App::writeMcpToolsCache);
        DWORD error = 0;
        if (!m_mcpServer->listen(m_mcpPipe.isEmpty() ? pipe::defaultName() : m_mcpPipe.toStdWString(), &error))
            qWarning("MCP: cannot serve on the pipe (error %lu)", error);
        writeMcpToolsCache();
    } else {
        m_mcpHost->setPolicy(mcpPolicy());
    }
    applyAiBridge();
    refreshMcpStatus();
}

void App::applyAiBridge()
{
    if (!m_mcpHost || !m_pluginHost)
        return;
    if (!m_aiBridge)
        m_aiBridge = std::make_unique<plugin::AiBridge>(m_pluginHost.get(), m_mcpHost.get());
    plugin::AiBridge::Options options;
    options.enabled = m_settings.mcpPlugins;
    options.actions = m_settings.mcpPluginActions;
    for (const PluginConfig& c : m_settings.plugins) {
        if (!c.ai)
            options.excluded.insert(c.id);
    }
    m_aiBridge->setOptions(options);
}

// The plugins' tools: not the AI's host (its switch is the AI's, and its
// engine would make the two cancel each other), one of their own, made
// when a plugin first asks (plugin::Tools, the plugin design §6.3).
plugin::Tools& App::pluginTools()
{
    if (!m_pluginTools) {
        m_pluginTools = std::make_unique<plugin::Tools>(toolServices(), m_apps.get(), m_places.get());
        m_pluginTools->setPolicy(mcpPolicy());
    }
    return *m_pluginTools;
}

// ---- 插件: the plugin host ------------------------------------------------------

void App::createPluginHost()
{
    const QString dataDir = Settings::dataDir();
    const QString appDir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
    plugin::Host::Options options;
    options.userPluginDir = dataDir + u"\\plugins"_s;
    if (QFileInfo::exists(appDir + u"\\plugins"_s))
        options.bundledPluginDir = appDir + u"\\plugins"_s;
    options.maxResident = m_settings.pluginMaxResident; // the user's cap on resident plugins, 0 for none (GitHub #252)
    options.logPath = dataDir + u"\\plugins.log"_s;
    options.runnerExe = appDir + u"\\WinShunPluginHost.exe"_s;
    options.appDir = appDir;
    options.locale = m_language;
    options.theme = isDarkMode() ? u"dark"_s : u"light"_s;
    options.version = QStringLiteral(WINSHUN_VERSION);
    options.appearance = pluginLook();
    // A launcher sliding out still appears in a screenshot (launcherShown
    // already says false). A shortcut with no launcher needs no such wait.
    options.launcherVisible = [this] { return m_window && m_window->isVisible() && !m_prewarming.load(); };
    // What an earlier run kept aside for a plugin that was running, and what an
    // interrupted swap left: before the host can start anything.
    const QList<plugin::updates::Applied> applied
        = PluginUpdates::prepare(dataDir, options.userPluginDir, QStringLiteral(WINSHUN_VERSION), [this](const QString& id) {
              const PluginConfig* c = m_settings.plugin(id);
              return std::pair<bool, QStringList>(c && c->enabled, c ? c->confirmed : QStringList());
          });
    m_pluginsUpdatedAtStart = static_cast<int>(
        std::ranges::count_if(applied, [](const plugin::updates::Applied& a) { return !a.dropped && a.error.isEmpty(); }));
    m_pluginHost = std::make_unique<plugin::Host>(options);
    m_pluginKeyRelay = std::make_unique<PluginHotkeys>([this](const QString& owner, const QString& key) {
        if (owner == kCommandKeysOwner)
            commandHotkey(key);
        else if (owner == kFavoriteKeysOwner)
            favoriteHotkey(key);
        else
            m_pluginHost->notify(owner, u"hotkey"_s, {{u"key"_s, key}}, true);
    });
    {
        PluginUpdates::Options updateOptions;
        updateOptions.dataDir = dataDir;
        updateOptions.userDir = options.userPluginDir;
        updateOptions.bundledDir = options.bundledPluginDir;
        updateOptions.source = PluginUpdates::defaultSource();
        m_pluginUpdates = std::make_unique<PluginUpdates>(m_pluginHost.get(), updateOptions);
        m_pluginUpdates->setBusy([this] { return m_pluginRecoveryBusy || (m_updater && !m_updater->installStage().isEmpty()); });
        m_pluginUpdates->setPolicy(m_settings.pluginDeveloperMode, m_settings.plugins);
        m_pluginUpdates->setAutomatic(m_settings.pluginAutoUpdate);
        // A newer version that asks for permissions the user has not agreed to,
        // of a plugin that is on: told once per version, not over the settings
        // window (it shows them there).
        connect(m_pluginUpdates.get(), &PluginUpdates::consentNeeded, this, [this](const QStringList& ids) {
            if (m_settingsWindow && m_settingsWindow->isVisible())
                return;
            QString title = tr("%n 个插件的新版本要你同意新权限", "", static_cast<int>(ids.size()));
            if (ids.size() == 1) {
                const plugin::Entry* e = m_pluginHost->catalog().find(ids.front());
                title = tr("“%1” 的新版本要你同意新权限").arg(e && e->manifest ? e->manifest->name.pick(m_language) : ids.front());
            }
            m_messages->showNotification(title, tr("点这里查看并更新"), [self = QPointer(this)] {
                if (self)
                    self->showPluginUpdates();
            });
        });
    }
    {
        PluginCommands::Environment environment;
        environment.host = m_pluginHost.get();
        environment.updates = m_pluginUpdates.get();
        environment.locale = [this] { return m_language; };
        environment.configs = [this] { return m_settings.plugins; };
        environment.setSwitch = [this](const QString& id, bool on) { setPluginSwitch(id, on); };
        environment.askEnable = [this](const QString& id) {
            PluginSettings* page = pluginPage(id);
            if (page)
                page->setEnabled(id, true);
            return page != nullptr;
        };
        environment.askRemove = [this](const QString& id) {
            PluginSettings* page = pluginPage(id);
            if (page)
                page->uninstall(id);
            return page != nullptr;
        };
        environment.installFromLibrary = [this](const QString& id, std::function<void(PluginInstalled)> done) {
            // The library's tab at this plugin: its download and its questions show there.
            auto reply = std::make_shared<std::function<void(PluginInstalled)>>(std::move(done));
            showSettings([this, id, reply](QQuickWindow* window) {
                QMetaObject::invokeMethod(window, "showPluginLibrary", Q_ARG(QVariant, QVariant(id)));
                if (auto callback = std::exchange(*reply, {})) {
                    if (m_settingsEditor)
                        m_settingsEditor->plugins()->gallery()->installFor(id, std::move(callback));
                    else
                        callback({PluginInstalled::Step::Failed, id, {}, tr("打不开 Win顺 的设置窗口")});
                }
            });
            if (!m_pendingSettings && !m_settingsEditor) {
                if (auto callback = std::exchange(*reply, {}))
                    callback({PluginInstalled::Step::Failed, id, {}, tr("打不开 Win顺 的设置窗口")});
            }
        };
        environment.librarySource = PluginUpdates::defaultSource();
        environment.web = m_pluginUpdates->web();
        environment.keptList = dataDir + u"\\plugin-index.json"_s;
        m_pluginCommands = std::make_unique<PluginCommands>(std::move(environment));
    }
    connect(&m_pluginHost->catalog(), &plugin::Catalog::changed, this, &App::pluginsChanged);
    {
        PluginUiManager::Options uiOpts;
        // Taken when a window opens: createWindow makes the engine, after this.
        uiOpts.engine = [this] { return m_qml.get(); };
        uiOpts.stateFile = statePath();
        uiOpts.sendEvent = [this](const QString& id, const QJsonObject& event) {
            if (m_pluginHost)
                m_pluginHost->notify(id, u"ui/event"_s, event);
        };
        uiOpts.onUserInteraction = [this](const QString& id) {
            if (m_pluginHost)
                m_pluginHost->noteUserTrigger(id);
        };
        uiOpts.mayActivateForeground = [this](const QString& id) {
            if (!m_pluginHost)
                return false;
            return m_pluginHost->userRecentlyTriggered(id);
        };
        uiOpts.pluginDisplayName = [this](const QString& id) {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
            return e && e->manifest ? e->manifest->name.pick(m_language) : id;
        };
        uiOpts.pluginDefaultIcon = [this](const QString& id) -> QString {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
            if (!e || !e->manifest || e->manifest->icon.isEmpty())
                return {};
            const plugin::ui::Context ctx {e->dir, {}};
            if (isDarkMode()) {
                const QFileInfo fi(e->manifest->icon);
                const QString darkRel = (fi.path() == u"." ? QString() : fi.path() + u'/')
                    + fi.completeBaseName() + u".dark."_s + fi.suffix();
                if (const QString darkUrl = plugin::ui::resolveSafeImage(darkRel, ctx); !darkUrl.isEmpty())
                    return darkUrl;
            }
            return plugin::ui::resolveSafeImage(e->manifest->icon, ctx);
        };
        uiOpts.pluginIsOfficial = [this](const QString& id) {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
            return (e && e->source == plugin::Entry::Source::Bundled) || id.startsWith(u"winshun."_s);
        };
        uiOpts.pluginDir = [this](const QString& id) {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
            return e ? e->dir : QString();
        };
        uiOpts.isDarkMode = [this] { return isDarkMode(); };
        uiOpts.openUrl = [](const QString& url) { shell::openUrl(url); };
        uiOpts.copyText = [](const QString& text) { shell::copyText(text); };
        m_pluginUi = std::make_unique<PluginUiManager>(std::move(uiOpts), this);
        m_pluginHost->setHasHostWindow([this](const QString& id) {
            return m_pluginUi && m_pluginUi->hasVisibleWindow(id);
        });
    }
    connect(m_pluginHost.get(), &plugin::Host::stateChanged, this, [this](const QString& id) {
        if (!m_pluginHost->catalog().enabled(id)) {
            m_pluginKeyRelay->remove(id);
            setPluginHotkeyErrors(id, {});
            if (m_pluginUi)
                m_pluginUi->closePluginWindows(id);
        }
        // A deferred install completed later from the regular plugin page.
        if (!m_onboarding && id == u"winshun.capture" && m_settings.onboardingCapturePending
            && m_pluginHost->catalog().enabled(id)
            && m_pluginHost->state(id).status == plugin::Host::State::Status::Running) {
            m_settings.onboardingCapturePending = false;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        }
    });
    setUpAppTools();
    // The shortcuts a plugin registers itself (the screenshot's): Win+Shift+S
    // and the global digits are left to it (applyTaskbarHotkeys, applyQuickPasteHotkeys).
    connect(m_pluginHost.get(), &plugin::Host::hotkeysChanged, this, [this](const QString& id, const QStringList& keys,
                const QHash<QString, QString>& commands) {
        // Before the plugin's register_hotkeys, next in its messages: a card's
        // copy of its own keys is let go of first.
        setPluginCommandKeys(id, commands);
        const auto had = m_pluginHotkeys.find(id);
        if (had == m_pluginHotkeys.end() ? keys.isEmpty() : had->second == keys)
            return;
        if (keys.isEmpty())
            m_pluginHotkeys.erase(id);
        else
            m_pluginHotkeys[id] = keys;
        updateDoubleTapActions();
        updateScreenshotPlugin();
        applyTaskbarHotkeys();
        applyQuickPasteHotkeys();
    });
    connect(m_pluginHost.get(), &plugin::Host::processExited, this, [this](const QString& id) {
        m_pluginKeyRelay->remove(id);
        setPluginHotkeyErrors(id, {});
        m_pluginTapActions.erase(id);
        if (m_pluginUi)
            m_pluginUi->closePluginWindows(id);
        if (id == kScreenshotPlugin && m_captureSurface)
            m_captureSurface->close();
        updateDoubleTapActions();
        m_trayMenus.erase(id);
        // The editor went with a lent picture open: its owner stops waiting.
        for (const auto& [session, edit] : m_pictureEdits.takeOf(id)) {
            if (edit.owner != id)
                pictureEdited(session, edit, {{u"saved"_s, false}});
        }
    });
    connect(m_pluginHost.get(), &plugin::Host::disabledAfterCrashes, this, [this](const QString& id) {
        const plugin::Entry* e = m_pluginHost->catalog().find(id);
        const QString name = e && e->manifest ? e->manifest->name.pick(m_language) : id;
        const plugin::Host::State state = m_pluginHost->state(id);
        m_messages->showNotification(tr("插件已停用"), state.startFailed
                ? tr("“%1” 启动不了，已停用：%2").arg(name, state.error)
                : tr("“%1” 连续崩溃，已停用。详见 plugins.log。").arg(name));
    });
    connect(m_pluginHost.get(), &plugin::Host::reloaded, this, [this](const QString& id) {
        const plugin::Entry* e = m_pluginHost->catalog().find(id);
        m_launcher->flash(tr("已重新加载 %1").arg(e && e->manifest ? e->manifest->name.pick(m_language) : id));
    });
    // A plugin's system notification (winshun/notify with "toast"; the host
    // held it to the "notifications" permission and to its pace, put its
    // name first and kept of its click only its own list, a local file or
    // folder and a copy it may make: ToastPolicy). A click does those as an
    // action's effects (Launcher::applyEffects: the open policy holds); its
    // own list shows the launcher with it, the keyboard on what came in on
    // top (openedFromToast). Nothing once the plugin is off. Win顺's own
    // notifications win over it (MessageWindow: it waits while one is up).
    connect(m_pluginHost.get(), &plugin::Host::toastRequested, this,
        [this](const QString& id, const QString& title, const QString& text, const plugin::Effects& click, bool silent) {
            std::function<void()> onClick;
            if (!click.isEmpty()) {
                onClick = [this, id, click] {
                    if (!m_pluginHost || !m_pluginHost->catalog().enabled(id))
                        return;
                    plugin::Effects effects;
                    QString query;
                    for (const plugin::Effect& e : click) {
                        if (e.kind == plugin::Effect::Kind::SetQuery)
                            query = e.text;
                        else if (e.kind != plugin::Effect::Kind::Hide && e.kind != plugin::Effect::Kind::Keep
                            && e.kind != plugin::Effect::Kind::Replace)
                            effects.push_back(e);
                    }
                    if (!query.isEmpty()) {
                        m_launcher->openedFromToast(id);
                        showLauncher(query);
                    }
                    m_launcher->applyPluginEffects(id, effects);
                };
            }
            m_messages->showNotification(title, text, std::move(onClick), id, silent);
        });
    // A button on its card that shows its list (云备份's 查看备份): the
    // launcher with those words, over the settings window it was clicked in.
    connect(m_pluginHost.get(), &plugin::Host::statusQuery, this, [this](const QString& id, const QString& text) {
        if (m_pluginHost && m_pluginHost->catalog().enabled(id))
            showLauncher(text);
    });
    // 翻译's 打开本地模型: the other card, in the settings window it was
    // clicked in (the library's entry when that plugin is not installed).
    connect(m_pluginHost.get(), &plugin::Host::statusCard, this, [this](const QString&, const QString& card) { showPluginSettings(card); });
    // 本地模型's 复制接口地址: put on the clipboard as a row's Copy is.
    connect(m_pluginHost.get(), &plugin::Host::statusCopy, this, [](const QString&, const QString& text) { shell::copyText(text); });
    // Its winshun/tool calls: the plugins' own tools, made when first asked.
    plugin::ToolBridge bridge;
    bridge.call = [this](std::uint64_t callId, const QString& client, const QString& tool, const QJsonObject& arguments,
                      std::function<void(mcp::ToolResult)> done) { pluginTools().host().call(callId, client, tool, arguments, std::move(done)); };
    bridge.cancel = [this](std::uint64_t callId) {
        if (m_pluginTools)
            m_pluginTools->host().cancel(callId);
    };
    bridge.known = [this](const QString& tool) { return pluginTools().host().known(tool); };
    m_pluginHost->setToolBridge(std::move(bridge));
    pluginsChanged();
    m_pluginHost->catalog().setWatching(true); // a folder put into plugins\ is a plugin at once
    m_launcher->setPluginHost(m_pluginHost.get());
    // Host starts enabled eager plugins once their configuration has settled.
    // Restore moved features asynchronously too, without a ten-second gap.
    QTimer::singleShot(0, this, &App::installMovedPlugins);
    // On the way out: shutdown requests, two seconds, then the job ends them.
    // Not the two seconds when Windows ends the session (Qt says aboutToQuit
    // then too): they are the seconds the index needs to be saved.
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (m_pluginUi)
            m_pluginUi->closeAll();
        if (m_pluginHost)
            m_pluginHost->shutdown(::GetSystemMetrics(SM_SHUTTINGDOWN) == 0);
    });
}

// The screenshot of a Win顺 before 0.17, on: the plugin winshun.capture,
// turned on with its settings (MovedPlugins.h), fetched with the others.
void App::moveCapture()
{
    if (!m_settings.captureEnabled || m_settings.plugin(moved::kCapture))
        return;
    if (!moved::moveCaptureSettings(Settings::filePath(), m_pluginHost->options().dataRoot)) {
        qWarning() << "Screenshot: its settings not moved to the plugin; tried again at the next start";
        return;
    }
    PluginConfig config;
    config.id = moved::kCapture.toString();
    config.enabled = true;
    config.confirmed = moved::capturePermissions();
    m_settings.plugins.push_back(std::move(config));
    m_settings.captureEnabled = false; // gone from the file: not moved twice
    // Keep the host's recovery record until the plugin is available: an
    // offline upgrade must still give PrtScn back to Windows.
    m_settings.save();
    qInfo() << "Screenshot: its settings moved to the plugin" << moved::kCapture;
}

// 局域网传输, 按意思找 and the screenshot came with 0.16.0 and are in the
// plugin library now (GitHub #138, MovedPlugins.h): one the user had on is
// fetched from it, then started with their existing settings.
void App::setPluginRecoveryState(const QString& message, bool busy)
{
    m_pluginRecoveryMessage = message;
    m_pluginRecoveryBusy = busy;
    if (m_settingsEditor)
        m_settingsEditor->plugins()->setRecoveryState(message, busy);
}

void App::installMovedPlugins()
{
    if (!m_pluginHost || m_pluginRecoveryBusy)
        return;
    const QStringList ids = moved::missing(m_pluginHost->catalog(), m_settings.plugins);
    if (ids.isEmpty()) {
        setPluginRecoveryState({});
        return;
    }
    QStringList names;
    for (const QString& id : ids)
        names.push_back(moved::name(id));
    setPluginRecoveryState(tr("正在从插件库恢复 %1。原来的设置和数据会保留。").arg(names.join(u"、"_s)), true);
    qInfo().noquote() << "Plugins moved to the library, installing:" << ids.join(u", "_s);
    QStringList claimed; // not changed from the background meanwhile
    if (m_pluginUpdates) {
        for (const QString& id : ids) {
            if (m_pluginUpdates->claim(id))
                claimed.push_back(id);
        }
    }
    moved::install(ids, m_pluginHost->options().userPluginDir, m_language, [self = QPointer(this), claimed](const QList<moved::Outcome>& outcomes) {
        if (!self)
            return;
        if (self->m_pluginUpdates) {
            for (const QString& id : claimed)
                self->m_pluginUpdates->release(id);
        }
        if (!self->m_pluginHost)
            return;
        QStringList installed;
        QStringList failed;
        for (const moved::Outcome& o : outcomes) {
            if (o.error.isEmpty()) {
                installed.push_back(o.name);
                continue;
            }
            qWarning().noquote() << "Plugin moved to the library, not installed:" << o.id << o.error;
            failed.push_back(tr("%1：%2").arg(o.name, o.offline ? tr("网络连接失败") : o.error));
        }
        if (!installed.isEmpty()) {
            self->m_pluginHost->catalog().scan();
            self->applyPlugins(); // its settings
            self->m_pluginHost->preload();
            if (failed.isEmpty())
                self->m_messages->showNotification(tr("插件已从插件库装好"),
                    tr("%1 不再随 Win顺 自带，已经从插件库为你装上，设置照旧。").arg(installed.join(u"、"_s)));
        }
        self->setPluginRecoveryState(failed.isEmpty() ? QString()
            : tr("以下功能尚未恢复：%1。原来的设置和数据仍在，可以重试或从本地安装插件包。").arg(failed.join(u"；"_s)));
        if (!failed.isEmpty())
            self->m_messages->showNotification(tr("部分功能尚未恢复"), self->m_pluginRecoveryMessage, [self] {
                if (!self)
                    return;
                self->showSettings([](QQuickWindow* window) {
                    QMetaObject::invokeMethod(window, "showPage",
                        Q_ARG(QVariant, window->property("pluginsPage")), Q_ARG(QVariant, QVariant(0)));
                });
            });
    });
}

void App::applySwitches()
{
    if (!m_pluginHost || !m_launcher)
        return;
    if (m_places) // 关机 and the like come with the plugin (GitHub #477)
        m_places->setPowerCommands(SwitchPlugin::powerCommands(*m_pluginHost));
    if (m_switches) // the plugin's 音量每次调整 (GitHub #593)
        m_switches->setLevelStep(SwitchPlugin::levelStep(*m_pluginHost));
    const QString provider = SwitchPlugin::provider(m_pluginHost->catalog());
    if ((m_switchPlugin && m_switchPlugin->id() == provider) || (!m_switchPlugin && provider.isEmpty()))
        return;
    m_launcher->setSwitches(nullptr, statePath());
    m_switches.reset();
    m_switchPlugin.reset();
    if (!provider.isEmpty()) {
        m_switchPlugin = std::make_unique<SwitchPlugin>(m_pluginHost.get(), provider);
        m_switches = std::make_unique<Switches>(m_switchPlugin->remote());
        m_switches->setLevelStep(SwitchPlugin::levelStep(*m_pluginHost));
        m_launcher->setSwitches(m_switches.get(), statePath());
        connect(m_switchPlugin.get(), &SwitchPlugin::changed, m_switches.get(), [this](const QString& id) {
            if (id.isEmpty())
                m_switches->refresh();
            else
                m_switches->refresh(id);
        });
        connect(m_switches.get(), &Switches::changed, this, [this](const QString& id) {
            if (id == u"keep-awake" && m_messages)
                m_messages->setTrayTooltip(trayTooltip());
        });
    }
    if (m_messages)
        m_messages->setTrayTooltip(trayTooltip());
}

// Win顺's own places (SystemCatalog::setOwnPlaces, GitHub #389, #390, #601): its
// settings, their pages and options, and each plugin's, found in the search box, remembered and kept
// among the favorites (with a keyword: a word of one's own for them) as any
// place is; in Win顺's language, so again when that changes or plugins come
// and go.
void App::applyOwnPlaces()
{
    if (!m_places)
        return;
    const QString logo = QCoreApplication::applicationFilePath();
    PlaceList own {settingsPlace(tr("Win顺 设置"), logo)};
    // Its pages and options (GitHub #601), found as a plugin's settings are: with a word for settings.
    std::ranges::move(aisettings::settingsPlaces(tr("Win顺 设置"), logo), std::back_inserter(own));
    static const std::vector<plugin::Entry> kNone;
    for (const plugin::Entry& e : m_pluginHost ? m_pluginHost->catalog().entries() : kNone) {
        if (!e.usable())
            continue;
        const QString name = e.manifest->name.pick(m_language);
        PlaceInfo place;
        place.name = tr("%1 设置").arg(name.isEmpty() ? e.id : name);
        place.key = u"winshun/settings/plugin/"_s + e.id;
        place.command = kPluginSettingsCommand.toString() + e.id;
        place.kind = AppKind::Tool;
        place.icon = logo;
        // Found only with a word for settings (SearchEngine), so those may be keywords. The id's
        // last part only ("capture"): "winshun" begins every official one's, and would list them all.
        place.ownKeywords = {e.id.section(u'.', -1), e.manifest->name.zh, e.manifest->name.en, u"设置"_s, u"配置"_s,
            u"settings"_s, u"config"_s};
        place.ownKeywords.removeAll(QString());
        place.ownKeywords.removeDuplicates();
        own.push_back(std::move(place));
    }
    m_places->setOwnPlaces(std::move(own));
}

void App::pluginsChanged()
{
    applyOwnPlaces();
    applySwitches();
    applyWebSearch();
    QHash<QString, QString> folders;
    for (const plugin::Entry& e : m_pluginHost->catalog().entries())
        folders.insert(e.id, e.dir);
    FileIconProvider::setPluginFolders(std::move(folders));
    pluginPicturesChanged(); // one installed or taken away
    applyCommandHotkeys(); // its commands' shortcuts with it
    applyFavoriteHotkeys(); // after them: a favorite's keys are not a command's
    const bool update = localSendNeedsUpdate(m_pluginHost->catalog());
    if (m_clipboard)
        m_clipboard->setLanSendAvailable(m_pluginHost->catalog().enabled(u"winshun.localsend"_s) && !update, update);
    shellmenu::applyLanSend(m_pluginHost->catalog().enabled(u"winshun.localsend"_s) && !update);
    applyScreenshots();
    if (!m_pluginRecoveryBusy && moved::missing(m_pluginHost->catalog(), m_settings.plugins).isEmpty())
        setPluginRecoveryState({});
}

void App::setPluginSwitch(const QString& id, bool on)
{
    PluginConfig& config = m_settings.pluginConfig(id);
    if (config.enabled == on)
        return;
    config.enabled = on;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy, and the card's switch
    applyPlugins();
    m_backup->soon();
}

PluginSettings* App::pluginPage(const QString& id)
{
    showPluginSettings(id);
    return m_settingsEditor ? m_settingsEditor->plugins() : nullptr;
}

void App::applyPlugins()
{
    if (!m_pluginHost)
        return;
    m_pluginHost->setDeveloperMode(m_settings.pluginDeveloperMode);
    m_pluginHost->setMaxResident(m_settings.pluginMaxResident);
    if (m_pluginUpdates)
        m_pluginUpdates->setPolicy(m_settings.pluginDeveloperMode, m_settings.plugins);
    if (m_pluginTools)
        m_pluginTools->setPolicy(mcpPolicy());
    plugin::Catalog& catalog = m_pluginHost->catalog();
    QSet<QString> enabled;
    QHash<QString, QStringList> confirmed;
    for (const PluginConfig& c : m_settings.plugins) {
        if (c.enabled)
            enabled.insert(c.id);
        confirmed.insert(c.id, c.confirmed);
    }
    // What the user said yes to, before the switches: a plugin of theirs
    // whose newer version asks for more waits for their OK from the moment
    // it is on (Catalog::setConfirmed; the bundled ones are trusted).
    // Allowed ones that had been switched off after repeated crashes start
    // fresh, as when switched off and on (Host::setEnabled forgets them).
    for (const QString& id : catalog.setConfirmed(std::move(confirmed))) {
        if (enabled.contains(id))
            m_pluginHost->setEnabled(id, true);
    }
    // Through the host where the switch changes (it forgets a plugin's
    // crashes when it is turned on again), the catalog otherwise. The
    // switch, not enabled(): one waiting for the user's OK is still on.
    for (const plugin::Entry& e : catalog.entries()) {
        if (catalog.switchedOn(e.id) != enabled.contains(e.id))
            m_pluginHost->setEnabled(e.id, enabled.contains(e.id));
    }
    catalog.setEnabled(enabled); // the ones not installed yet count too
    m_pluginHost->setKeywordOverrides(PluginSettings::keywordOverrides(m_settings.plugins));
    applyWebSearch();
    m_pluginHost->setFavoriteKeywords(favoriteKeywords(*m_favorites)); // so do the favorites
    applyScreenshots(); // and the screenshot history's (Win顺's own)
    // Each plugin's settings: the INI's values by the manifest's types, the
    // passwords from the Credential Manager (never in the INI).
    for (const plugin::Entry& e : catalog.entries()) {
        if (!e.manifest || e.manifest->settings.isEmpty())
            continue;
        const PluginConfig* c = m_settings.plugin(e.id);
        m_pluginHost->setPluginSettings(e.id, plugin::secrets::settingsOf(e.id, *e.manifest, c ? c->settings : QList<std::pair<QString, QString>>()));
    }
    applyAiBridge(); // the cards' "给 AI 用" switches
    pluginPicturesChanged(); // 贴到屏幕 and 编辑 come and go with the screenshot plugin's switch
    applySwitches();
    const bool update = localSendNeedsUpdate(catalog);
    m_clipboard->setLanSendAvailable(catalog.enabled(u"winshun.localsend"_s) && !update, update);
    shellmenu::applyLanSend(catalog.enabled(u"winshun.localsend"_s) && !update);
    applyScreenshots(); // and 截图历史
    restorePrintScreen();
    applyCommandHotkeys(); // the keywords in place: what the shortcuts type
    // The favorites' too: read at the start, before the rest of the app was there to register them and say why not.
    applyFavoriteHotkeys();
}

void App::refreshMcpStatus()
{
    if (!m_settingsEditor)
        return;
    QString status;
    if (m_mcpServer && m_mcpServer->listening()) {
        QStringList names;
        for (const mcp::McpServer::SessionInfo& s : m_mcpServer->sessions()) {
            if (s.client.isEmpty())
                continue;
            const QString name = s.calls > 0 ? tr("%1（%2 次调用）").arg(s.client).arg(s.calls) : s.client;
            if (!names.contains(name))
                names.push_back(name);
        }
        status = names.isEmpty() ? tr("还没有 AI 客户端连接；连上以后显示在这里") : tr("已连接：%1").arg(names.join(u"、"_s));
    } else if (m_settings.mcp) {
        status = tr("没能建立连接通道，详见 WinShun.log");
    }
    m_settingsEditor->setMcpStatus(status);
    refreshCliTally();
}

void App::refreshCliTally()
{
    if (!m_settingsEditor)
        return;
    // The command line ws: its runs last a few milliseconds each and are not
    // listed as sessions; counted, with the last one's time (a clock time: it
    // does not go stale on the screen as "3 分钟前" would) and tool. Shown in
    // the 命令行 section, a row of its own: as a second line of the switch's
    // row it pushed that section down with the first run, from under the mouse.
    QString text;
    if (m_mcpServer && m_mcpServer->listening()) {
        const mcp::McpServer::CliTally& tally = m_mcpServer->cliTally();
        if (tally.calls > 0) {
            const QLocale locale;
            const QString when = tally.lastCall.date() == QDate::currentDate() ? locale.toString(tally.lastCall.time(), QLocale::ShortFormat)
                                                                              : locale.toString(tally.lastCall, QLocale::ShortFormat);
            text = tr("%1 次调用，最近 %2（%3）").arg(tally.calls).arg(when, tally.lastTool);
        }
    }
    m_settingsEditor->setCliTally(text);
}

void App::writeMcpToolsCache()
{
    if (!m_mcpHost)
        return;
    QFile file(Settings::dataDir() + u"\\mcp-tools.json"_s);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(m_mcpHost->tools()).toJson(QJsonDocument::Compact));
}

// ---- AI 助手: the settings tools (AiSettings) -----------------------------------------

aisettings::State App::aiState() const
{
    return {m_settings, autostart::isEnabled()};
}

// What only the app can tell the catalog.
aisettings::Env App::aiEnv() const
{
    aisettings::Env env;
    env.hotkeyValid = [](const QString& hotkey) {
        UINT modifiers = 0;
        UINT vk = 0;
        return MessageWindow::parseHotkey(hotkey, &modifiers, &vk);
    };
    env.isAdministrator = [] { return userIsAdministrator(); };
    env.isElevated = [] { return integrity::processElevated(); };
    env.fileManagerAvailable = [](const QString& manager) {
        for (const auto& [kind, name] : filemanager::kSettingNames) {
            if (manager == QLatin1StringView(name))
                return filemanager::installed(kind);
        }
        return false;
    };
    env.keywordOwner = [this](const QString& keyword) -> QString {
        if (!m_favorites)
            return {};
        const qsizetype i = typedFavoriteKeyword(m_favorites->items(), keyword);
        return i < 0 ? QString() : m_favorites->items()[i].name;
    };
    env.screenshotHistory = [this] { return screenshotPluginOn(); };
    return env;
}

// Only what is known already (no probing): cheap enough for the GUI thread.
QJsonObject App::aiFacts() const
{
    QJsonObject facts {{u"windows"_s, QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11 ? u"11"_s : u"10"_s},
        {u"ui_language"_s, m_language}, {u"windows_clipboard_history_on"_s, Settings::windowsClipboardHistory()},
        {u"running_as_administrator"_s, integrity::processElevated()}, {u"account_is_administrator"_s, userIsAdministrator()},
        {u"low_memory"_s, Settings::lowMemory()}, {u"monitors"_s, static_cast<int>(QGuiApplication::screens().size())},
        {u"taskbar_search_box_supported"_s, taskbar::SearchBox::supported()}};
    MEMORYSTATUSEX memory {sizeof memory};
    if (::GlobalMemoryStatusEx(&memory))
        facts.insert(u"memory_gb"_s, static_cast<int>(std::llround(static_cast<double>(memory.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0))));
    if (const QScreen* screen = QGuiApplication::primaryScreen())
        facts.insert(u"primary_monitor_scale_percent"_s, static_cast<int>(std::lround(screen->devicePixelRatio() * 100)));
    QJsonArray managers;
    for (const auto& [kind, name] : filemanager::kSettingNames) {
        if (kind == filemanager::Kind::Custom ? !m_settings.fileManagerOpenCommand.isEmpty() : filemanager::installed(kind))
            managers.push_back(QString::fromLatin1(name));
    }
    facts.insert(u"file_managers"_s, managers);
    if (const auto previewer = extpreview::running())
        facts.insert(u"previewer_running"_s, *previewer == extpreview::Engine::QuickLook ? u"QuickLook"_s : u"Seer"_s);
    return facts;
}

mcp::ToolResult App::describeAiSettings(const mcp::SettingsQuery& query) const
{
    aisettings::Query q;
    q.sections = query.sections;
    q.keys = query.keys;
    q.words = query.words;
    q.changedOnly = query.changedOnly;
    QJsonObject out = aisettings::describe(aiState(), q);
    if (query.facts)
        out.insert(u"facts"_s, aiFacts());
    return {out};
}

mcp::SettingsPlan App::planAiSettings(const QJsonArray& changes) const
{
    const aisettings::Plan plan = aisettings::makePlan(aiState(), changes, aiEnv());
    mcp::SettingsPlan out;
    out.problems = plan.problems;
    for (const aisettings::Item& item : plan.items)
        out.items.push_back({item.entry->key, item.changed, item.askAlways, item.newValue, aisettings::itemJson(item)});
    return out;
}

void App::noteApplyProblem(const QString& key, const QString& problem)
{
    if (problem.isEmpty())
        m_applyProblems.remove(key);
    else
        m_applyProblems.insert(key, problem);
}

App::AiApplyReport App::applyAiState(const aisettings::State& wanted,
    const std::vector<std::pair<const aisettings::Entry*, QJsonValue>>& rollback, bool alwaysAllow)
{
    AiApplyReport report;
    m_applyProblems.clear();
    m_aiApplying = true; // what goes wrong is told in the answer, not in a balloon
    const auto finished = qScopeGuard([this] { m_aiApplying = false; });

    // The recipe of every change App makes to the settings itself: save, take
    // it as the editor would have (settingsEdited), show it in the window.
    const bool autostartBefore = autostart::isEnabled();
    Settings next = wanted.settings;
    if (alwaysAllow)
        next.mcpSettings = u"auto"_s; // the user ticked "from now on" on the card
    next.save();
    settingsEdited(next);
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
    if (wanted.autostart != autostartBefore) {
        autostart::setEnabled(wanted.autostart); // no UAC for an assistant's change: told below if it did not take
        showAutostart();
    }

    // What did not take is put back: a shortcut another program holds, a
    // Windows setting that could not be written.
    aisettings::State fixed {m_settings, wanted.autostart};
    bool putBack = false;
    for (const auto& [entry, before] : rollback) {
        const QString& key = entry->key;
        AiFailure failure;
        if (entry->type == aisettings::Type::Hotkey && !m_applyProblems.value(key).isEmpty()) {
            failure.why = u"Another program or Windows already uses that shortcut, so the setting stays %1."_s.arg(
                before.toString().isEmpty() ? u"empty"_s : u'"' + before.toString() + u'"');
            failure.shown = tr("被其他程序占用，未修改");
        } else if (key == u"Clipboard/WinV" && m_winVRegistryFailed) { // either way: taking it, or giving it back
            failure.why = m_settings.clipboardWinV
                ? u"Windows would not let Win顺 have Win+V (its registry setting could not be written)."_s
                : u"WinShun could not give Win+V back to Windows (its registry setting could not be written), so the setting stays on."_s;
            failure.shown = m_settings.clipboardWinV ? tr("Windows 不让 Win顺 用 Win+V，未修改") : tr("没能把 Win+V 还给 Windows，未修改");
        } else if (key == u"Taskbar/WinS" && m_winSRegistryFailed) {
            failure.why = m_settings.taskbarWinS
                ? u"Windows would not let Win顺 have Win+S (its registry setting could not be written)."_s
                : u"WinShun could not give Win+S back to Windows (its registry setting could not be written), so the setting stays on."_s;
            failure.shown = m_settings.taskbarWinS ? tr("Windows 不让 Win顺 用 Win+S，未修改") : tr("没能把 Win+S 还给 Windows，未修改");
        } else if (key == u"Launcher/Autostart" && autostart::isEnabled() != wanted.autostart) {
            failure.why = u"Windows did not take the change (the task in the Task Scheduler could not be %1), so autostart stays as it was."_s.arg(
                wanted.autostart ? u"made"_s : u"removed"_s);
            failure.shown = tr("Windows 没有接受，未修改");
            fixed.autostart = autostart::isEnabled(); // what it really is
        }
        if (!failure.why.isEmpty()) {
            report.failed.insert(key, failure);
            if (key != u"Launcher/Autostart") { // that one is no line of the settings file: `fixed` has it already
                aisettings::restore(*entry, fixed, before);
                putBack = true;
            }
            continue;
        }
        if (entry->effect == aisettings::Effect::ExplorerRestart) {
            const QString& state = key == u"Clipboard/WinV" ? m_winVState : m_winSState;
            if (state == u"waiting" || state == u"releasing") {
                report.explorerRestart = true;
                report.notes.insert(key, u"Takes effect once File Explorer restarts: Win顺 offers a button for it, or the user can sign out and in."_s);
            } else if (state == u"blocked") {
                report.notes.insert(key, u"The switch is off, but a registry setting Win顺 did not make (DisabledHotkeys) keeps Windows from using that shortcut. Win顺 leaves it alone; the settings page has a button that gives it back to Windows."_s);
            }
        } else if (entry->effect == aisettings::Effect::AppRestart) {
            report.notes.insert(key, u"Takes effect after Win顺 restarts."_s);
        } else if (entry->type == aisettings::Type::Hotkey && recordingHotkey()) {
            report.notes.insert(key, u"A shortcut is being recorded just now: this one is registered when that ends."_s);
        }
        if (key == u"Clipboard/QuickPaste" && !m_applyProblems.value(key).isEmpty())
            report.notes.insert(key, m_applyProblems.value(key)); // partial registration: name the unavailable digits
    }
    if (putBack) {
        fixed.settings.save();
        settingsEdited(fixed.settings);
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
        // The old shortcut is registered again just now: it may not come back
        // either (the other program took it in between).
        for (auto it = report.failed.begin(); it != report.failed.end(); ++it) {
            if (!m_applyProblems.value(it.key()).isEmpty())
                it->why += u" The earlier value could not be registered again either, so nothing holds that shortcut until Win顺 restarts or it is set again."_s;
        }
    }
    return report;
}

// Plans again against the settings as they are now: the card may have waited
// a minute, and the user may have used the settings window meanwhile. Only
// what the user was shown (apply.approved) is made: a change that comes to
// something else now, or to more, is refused whole.
void App::applyAiSettings(const mcp::SettingsApply& apply, std::function<void(mcp::ToolResult)> done)
{
    const QString mode = m_settings.mcpSettings;
    if (mode == u"off") { // switched off while the card waited
        done({{}, true, u"The user no longer allows AI to change settings. Nothing was changed."_s});
        return;
    }
    const aisettings::Plan plan = aisettings::makePlan(aiState(), apply.changes, aiEnv());
    if (!plan.problems.isEmpty()) {
        done({{}, true, u"Nothing was changed: the settings changed in the meantime and these no longer fit:\n- "_s + plan.problems.join(u"\n- "_s)});
        return;
    }
    std::vector<std::pair<const aisettings::Entry*, QJsonValue>> rollback;
    std::vector<const aisettings::Item*> made;
    for (const aisettings::Item& item : plan.items) {
        if (!item.changed)
            continue;
        rollback.emplace_back(item.entry, item.oldValue);
        made.push_back(&item);
    }
    const bool asApproved = made.size() == apply.approved.size()
        && std::ranges::all_of(made, [&](const aisettings::Item* item) {
               return std::ranges::any_of(apply.approved, [&](const mcp::ApprovedChange& a) {
                   return a.key.compare(item->entry->key, Qt::CaseInsensitive) == 0 && a.value == item->newValue;
               });
           });
    if (!asApproved) {
        done({{}, true, u"The settings changed while this was waiting, so it would no longer do what the user was shown. Nothing was changed; ask again."_s});
        return;
    }
    // Nothing was asked: the mode must still be auto, and nothing may ask always now.
    if (!apply.asked && (mode != u"auto" || plan.askAlways())) {
        done({{}, true, u"This change needs the user's approval now (the settings changed meanwhile). Nothing was changed; ask again."_s});
        return;
    }
    // "From now on" counts for a batch with nothing that asks always (the host checked as well).
    const bool always = apply.alwaysAllow && !plan.askAlways() && mode == u"ask";
    const AiApplyReport report = applyAiState(plan.result, rollback, always);

    QJsonArray results;
    QJsonArray batchItems;
    QJsonArray batchFailed;
    QStringList failures;
    QStringList failureNotes;
    for (const aisettings::Item* item : made) {
        const QString& key = item->entry->key;
        const bool failed = report.failed.contains(key);
        const QString note = failed ? report.failed.value(key).why : report.notes.value(key);
        QJsonObject result {{u"key"_s, key}, {u"title"_s, item->entry->titleText()}, {u"old"_s, item->oldValue},
            {u"new"_s, failed ? item->oldValue : item->newValue}, {u"effect"_s, QString::fromLatin1(aisettings::effectName(item->entry->effect))},
            {u"applied"_s, !failed}};
        if (!note.isEmpty())
            result.insert(u"note"_s, note);
        results.push_back(result);
        if (failed) {
            failures.push_back(u"%1: %2"_s.arg(key, note));
            const QString shown = report.failed.value(key).shown;
            failureNotes.push_back(u"%1：%2"_s.arg(item->entry->titleText(), shown));
            batchFailed.push_back(QJsonObject {{u"key"_s, key}, {u"title"_s, item->entry->titleText()}, {u"reason"_s, shown}});
            continue;
        }
        QJsonObject shown = aisettings::itemJson(*item);
        if (!note.isEmpty())
            shown.insert(u"note"_s, note);
        batchItems.push_back(shown);
    }
    qInfo().noquote() << "change_settings:" << apply.client << "changed" << batchItems.size() << "setting(s)"
                      << (failures.isEmpty() ? QString() : u"; not applied: "_s + failures.join(u"; "_s));
    if (batchItems.isEmpty()) {
        m_messages->showNotification(tr("AI 请求的修改没有生效"), failureNotes.join(u'\n'));
        done({{}, true, u"None of the changes took effect:\n- "_s + failures.join(u"\n- "_s)});
        return;
    }
    SettingsBatch batch;
    batch.id = ++m_settingsBatchIds;
    batch.client = apply.client;
    batch.reason = apply.reason;
    batch.items = batchItems;
    batch.failed = batchFailed;
    batch.explorerRestart = report.explorerRestart;
    m_settingsBatch = std::move(batch);
    showSettingsChangedNotice(*m_settingsBatch);

    QJsonObject out {{u"changed"_s, static_cast<int>(batchItems.size())}, {u"not_applied"_s, static_cast<int>(batchFailed.size())},
        {u"settings"_s, results}, {u"explorer_restart_needed"_s, report.explorerRestart},
        {u"undo_hint"_s, u"To undo, call change_settings again with each setting's old value. The user was told and can also press 撤销 on the notice for a few seconds."_s}};
    if (!failures.isEmpty())
        out.insert(u"warning"_s, u"Some changes did not take and stay as they were (see each setting's applied and note)."_s);
    if (always)
        out.insert(u"note"_s, u"From now on Win顺 changes settings for AI without asking each time; the user is told after each change and can undo it."_s);
    done({out});
}

QVariantMap App::SettingsBatch::toVariant() const
{
    return {{u"id"_s, id}, {u"client"_s, client}, {u"reason"_s, reason}, {u"count"_s, static_cast<int>(items.size())},
        {u"explorerRestart"_s, explorerRestart}, {u"items"_s, items.toVariantList()}, {u"failed"_s, failed.toVariantList()}};
}

// Puts back what the batch changed, where it still is what AI set (what the
// user changed since stays), through the same path as the change.
QVariantMap App::undoSettingsBatch(quint64 batchId)
{
    if (!m_settingsBatch || m_settingsBatch->id != batchId || m_settingsBatch->undone)
        return {{u"ok"_s, false}, {u"text"_s, tr("这次修改已经不能撤销了")}};
    aisettings::State state = aiState();
    std::vector<std::pair<const aisettings::Entry*, QJsonValue>> rollback;
    int kept = 0;
    for (const QJsonValue& value : m_settingsBatch->items) {
        const QJsonObject item = value.toObject();
        const aisettings::Entry* entry = aisettings::find(item.value(u"key"_s).toString());
        if (!entry)
            continue;
        const QJsonValue current = aisettings::valueOf(*entry, state);
        if (current != item.value(u"new"_s)) {
            ++kept; // changed again since: not ours to undo
            continue;
        }
        aisettings::restore(*entry, state, item.value(u"old"_s));
        rollback.emplace_back(entry, current);
    }
    if (rollback.empty())
        return {{u"ok"_s, false}, {u"text"_s, tr("这些设置之后又被改过，没有撤销")}};
    const AiApplyReport report = applyAiState(state, rollback, false);
    m_settingsBatch->undone = true;
    qInfo().noquote() << "change_settings: undone," << rollback.size() - report.failed.size() << "setting(s) back," << kept << "left as they are";
    QString text = tr("已撤销");
    if (kept > 0)
        text += tr("；有 %1 项之后又被改过，保持现状").arg(kept);
    if (!report.failed.isEmpty())
        text += tr("；有 %1 项没能改回去").arg(report.failed.size());
    return {{u"ok"_s, true}, {u"text"_s, text}, {u"explorerRestart"_s, report.explorerRestart}};
}

// open_settings, and the notice's 打开设置: the window at the setting's page and
// tab, its row found by its title (SettingsWindow.qml's showSetting).
mcp::ToolResult App::openAiSettings(const QString& key, const QString& section)
{
    QString page; // its id; none: the window as it is
    int tab = -1;
    QString rowTitle;
    QString where;
    if (!key.isEmpty()) {
        const aisettings::Entry* entry = aisettings::find(key);
        if (!entry || !aisettings::visible(*entry))
            return {{}, true, u"Unknown setting '%1'; keys come from get_settings."_s.arg(key)};
        const aisettings::Section* of = aisettings::sectionOf(entry->section);
        where = of ? u"%1 › %2"_s.arg(of->titleText(), entry->titleText()) : entry->titleText();
        if (entry->section == u"web") { // the web plugin's card on the 插件 page, not a row the search finds
            showWebSettings();
            if (!m_settingsWindow)
                return {{}, true, u"The settings window could not be opened."_s};
            return {{{u"opened"_s, true}, {u"where"_s, where}}};
        }
        page = of ? of->page : QString();
        tab = entry->tab;
        rowTitle = entry->rowTitleText();
    } else {
        const aisettings::Section* of = aisettings::sectionOf(section);
        if (!of) {
            QStringList ids;
            for (const aisettings::Section& s : aisettings::sections())
                ids.push_back(s.id);
            return {{}, true, u"Unknown section '%1'; one of: %2."_s.arg(section, ids.join(u", "_s))};
        }
        page = of->page;
        where = of->titleText();
        // A section that is one tab of its page (系统整合 › 任务栏, 搜索范围 › 文件内容)
        // opens on that tab; one spread over several, on the tab the page was left on.
        std::optional<int> shared;
        for (const aisettings::Entry& entry : aisettings::catalog()) {
            if (entry.section.compare(of->id, Qt::CaseInsensitive) != 0)
                continue;
            if (!shared) {
                shared = entry.tab;
            } else if (*shared != entry.tab) {
                shared = -1;
                break;
            }
        }
        tab = shared.value_or(-1);
    }
    showSettings([page, tab, rowTitle](QQuickWindow* window) {
        QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, page), Q_ARG(QVariant, tab), Q_ARG(QVariant, rowTitle));
    });
    if (!m_settingsWindow && !m_pendingSettings)
        return {{}, true, u"The settings window could not be opened."_s};
    return {{{u"opened"_s, true}, {u"where"_s, where}}};
}

void App::showSettingsFor(const QString& key)
{
    openAiSettings(key, {});
}

// ---- the screens: the confirmation card and the notice ---------------------------------

// The screen with the mouse, or the main one.
static QScreen* screenWithMouse()
{
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    return screen ? screen : QGuiApplication::primaryScreen();
}

// SettingsConfirm.qml, made as ScreenshotConfirm is (frame, backdrop, style),
// in the middle of the work area of the screen with the mouse. One at a time:
// a second request is told so at once.
void App::confirmSettingsChange(const mcp::SettingsAsk& ask, std::function<void(mcp::SettingsAnswer answer, bool always)> done)
{
    if (m_settingsAsk) {
        done(mcp::SettingsAnswer::Busy, false);
        return;
    }
    auto slot = std::make_unique<SettingsAskSlot>();
    slot->done = std::move(done);
    slot->frame = std::make_unique<WindowFrame>(false);
    QQmlComponent component(m_qml.get(), u"WinShun"_s, u"SettingsConfirm"_s);
    QObject* object = component.createWithInitialProperties({
        {u"frame"_s, QVariant::fromValue(slot->frame.get())},
        {u"client"_s, ask.client.trimmed().isEmpty() ? tr("一个 AI 客户端") : ask.client.trimmed()},
        {u"reason"_s, ask.reason.trimmed()},
        {u"items"_s, ask.items.toVariantList()},
        {u"askAlways"_s, ask.askAlways},
    });
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << "change_settings: no confirmation window:" << component.errorString();
        delete object;
        slot->done(mcp::SettingsAnswer::Unavailable, false);
        return;
    }
    prepareBackdrop(window);
    window->create();
    styleWindow(window, SystemTheme::backdropAvailable());
    win::setDarkFrame(window, isDarkMode());
    slot->frame->setWindow(window);
    const int signal = object->metaObject()->indexOfSignal("answered(int,bool)");
    const int answered = metaObject()->indexOfMethod("settingsAnswered(int,bool)");
    if (signal >= 0 && answered >= 0)
        QObject::connect(object, object->metaObject()->method(signal), this, metaObject()->method(answered));
    QScreen* screen = screenWithMouse();
    window->setScreen(screen);
    // In the middle of the work area; again when the wrapped text settles its height.
    const auto centre = [window, screen = QPointer<QScreen>(screen)] {
        if (!screen)
            return;
        const QRect area = screen->availableGeometry();
        window->setPosition(area.center() - QPoint(window->width() / 2, window->height() / 2));
    };
    centre();
    connect(window, &QWindow::heightChanged, window, centre);
    slot->window = window;
    m_settingsAsk = std::move(slot);
    window->show();
    window->raise();
    win::bringToFront(window);
    window->requestActivate();
    qInfo().noquote() << "change_settings: asking the user for" << ask.items.size() << "change(s) for" << ask.client;
}

void App::closeSettingsConfirm()
{
    std::unique_ptr<SettingsAskSlot> ask = std::move(m_settingsAsk);
    if (!ask)
        return;
    if (ask->window) {
        ask->window->hide();
        ask->window->deleteLater();
    }
    if (ask->frame)
        ask->frame.release()->deleteLater();
}

void App::settingsAnswered(int answer, bool always)
{
    std::unique_ptr<SettingsAskSlot> ask = std::move(m_settingsAsk);
    if (!ask)
        return;
    // Gone after the signal that told it returned; its frame after it.
    if (ask->window) {
        ask->window->hide();
        ask->window->deleteLater();
    }
    if (ask->frame)
        ask->frame.release()->deleteLater();
    // The card's own numbers (SettingsConfirm.qml): 1 allowed, 0 refused, anything else no answer in time.
    const mcp::SettingsAnswer how = answer == 1 ? mcp::SettingsAnswer::Allowed
        : answer == 0                           ? mcp::SettingsAnswer::Refused
                                                : mcp::SettingsAnswer::Timeout;
    qInfo().noquote() << "change_settings:"
                      << (how == mcp::SettingsAnswer::Allowed ? "allowed" : how == mcp::SettingsAnswer::Refused ? "refused" : "no answer in time");
    if (ask->done)
        ask->done(how, always);
}

void App::showPointerNote(const QString& words)
{
    if (!m_pointerNote) {
        QQmlComponent component(m_qml.get(), u"WinShun"_s, u"PointerNote"_s);
        QObject* object = component.create();
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << component.errorString();
            delete object;
            return;
        }
        window->create();
        styleWindow(window);
        m_pointerNote = window;
    }
    QQuickWindow* window = m_pointerNote;
    win::setDarkFrame(window, isDarkMode());
    QMetaObject::invokeMethod(window, "present", Q_ARG(QString, words));
    // Below and right of the pointer, on the other side of it at a screen's edge.
    QScreen* screen = screenWithMouse();
    const QRect area = screen->availableGeometry();
    const QPoint at = QCursor::pos();
    constexpr int kAway = 16;
    const int x = at.x() + kAway + window->width() <= area.right() ? at.x() + kAway : at.x() - kAway - window->width();
    const int y = at.y() + kAway + window->height() <= area.bottom() ? at.y() + kAway : at.y() - kAway - window->height();
    window->setScreen(screen);
    window->setPosition(x, y);
    window->setProperty("_q_showWithoutActivating", true);
    window->show();
    window->setProperty("_q_showWithoutActivating", QVariant());
    ::SetWindowPos(reinterpret_cast<HWND>(window->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// SettingsNotice.qml: the batch said in the corner of the work area (of the
// screen with the mouse), with 撤销. Made the first time and kept; a newer
// batch replaces what it shows. It never takes the focus from the AI client
// that is in front: the window does not accept it (Qt::WindowDoesNotAcceptFocus),
// no click activates it (WS_EX_NOACTIVATE, WM_MOUSEACTIVATE in WindowFrame),
// and it is shown without activating (Qt's _q_showWithoutActivating, then a
// SWP_NOACTIVATE move to the top, as the clipboard window is).
void App::showSettingsChangedNotice(const SettingsBatch& batch)
{
    if (!m_noticeWindow) {
        m_noticeFrame = std::make_unique<WindowFrame>(false);
        QQmlComponent component(m_qml.get(), u"WinShun"_s, u"SettingsNotice"_s);
        QObject* object = component.createWithInitialProperties({
            {u"frame"_s, QVariant::fromValue(m_noticeFrame.get())},
            {u"host"_s, QVariant::fromValue<QObject*>(this)},
        });
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << "change_settings: no notice window:" << component.errorString();
            delete object;
            m_noticeFrame.reset();
            m_messages->showNotification(tr("设置已被 AI 修改"), tr("可以在设置里改回来。"));
            return;
        }
        prepareBackdrop(window);
        window->create();
        styleWindow(window, SystemTheme::backdropAvailable());
        win::setDarkFrame(window, isDarkMode());
        m_noticeFrame->setWindow(window);
        m_noticeFrame->setNoActivate(true);
        m_noticeWindow = window;
        win::attachIdleGraphics(window, 3s, 60s, [this] {
            if (m_qml)
                m_qml->collectGarbage();
            if (m_idleTrim)
                m_idleTrim->poke();
        });
        // Its corner, kept as it grows (the list, the answer after 撤销).
        const auto place = [window] {
            if (!window->screen())
                return;
            constexpr int margin = 16; // logical pixels from the work area's edges
            const QRect area = window->screen()->availableGeometry();
            window->setPosition(area.x() + area.width() - window->width() - margin, area.y() + area.height() - window->height() - margin);
        };
        connect(window, &QWindow::heightChanged, window, place);
        connect(window, &QWindow::widthChanged, window, place);
    }
    QQuickWindow* window = m_noticeWindow;
    QScreen* screen = screenWithMouse();
    if (window->isVisible() && window->screen() != screen)
        window->hide();
    window->setScreen(screen);
    QMetaObject::invokeMethod(window, "present", Q_ARG(QVariant, batch.toVariant()));
    window->setProperty("_q_showWithoutActivating", true);
    window->show();
    window->setProperty("_q_showWithoutActivating", QVariant());
    ::SetWindowPos(reinterpret_cast<HWND>(window->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

} // namespace ws
