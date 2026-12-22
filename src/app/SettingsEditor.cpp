#include "SettingsEditor.h"
#include "DoubleTapAction.h"
#include "TrayAction.h"
#include "UiFont.h"
#include "UiSize.h"
#include "SystemTheme.h"

#include "HealthMonitor.h"
#include "PreviewShortcut.h"
#include "platform/OcrFiles.h"
#include "platform/FormulaModel.h"
#include "platform/OcrPackage.h"

#include "ClipBackupFiles.h"
#include "ClipImport.h"
#include "CopyQFiles.h"
#include "CliSetup.h"
#include "ScoopInstall.h"
#include "CommandLine.h"
#include "Crawler.h"
#include "FavoritesSettings.h"
#include "UserAppsSettings.h"
#include "FileIconProvider.h"
#include "IndexFolder.h"
#include "McpClients.h"
#include "PathText.h"
#include "ProxyAddress.h"
#include "PluginSettings.h"
#include "Query.h"
#include "ShareLister.h"
#include "ShareReach.h"
#include "SvgIcon.h"
#include "SystemCatalog.h"
#include "WebDav.h"
#include "WebShortcut.h"
#include "Win32Util.h"
#include "platform/FileManagers.h"
#include "platform/NumberKeys.h"
#include "platform/Shell.h"
#include "platform/ShortcutCapture.h"
#include "platform/SiteIcons.h"
#include "platform/TaskbarSearch.h"
#include "platform/TaskbarSearchBox.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QFont>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QQmlEngine>
#include <QQmlIncubator>
#include <QRegularExpression>
#include <QProcess>
#include <QScreen>
#include <QThreadPool>
#include <QTimer>
#include <QSaveFile>
#include <QSet>
#include <QStyleHints>
#include <QUrl>
#include <QVariantMap>
#include <QWinEventNotifier>

#include <objbase.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <thread>

using namespace Qt::StringLiterals;

namespace ws {

namespace {
// "exe, .lnk *.url" into a list of extensions; whether any were new.
bool addExtensions(QStringList& list, const QString& text)
{
    bool added = false;
    for (const QString& ext : Settings::fileExtensions(text)) {
        if (list.contains(ext))
            continue;
        list.append(ext);
        added = true;
    }
    return added;
}

QString displayPath(const QString& path)
{
    return QString::fromStdWString(win32::expandEnvironment(QDir::toNativeSeparators(path.trimmed()).toStdWString()));
}

bool hasEnvVar(QStringView text) { return Settings::hasEnvVar(text); }
QString rawDisplayPath(const QString& path) { return Settings::cleanFolderPath(path); }
QString resolvedEnvPath(const QString& path) { return Settings::resolvedEnvPath(path); }
std::wstring excludedCompareKey(const QString& path) { return Settings::excludedCompareKey(path); }

bool containsIgnoreCase(const QStringList& list, const QString& value)
{
    return list.contains(value, Qt::CaseInsensitive);
}

// Adds a program file to `list` ("KeePass", "keepass.exe", or a whole path
// pasted in); false when there is none or it is there already.
bool addProgram(QStringList& list, const QString& name)
{
    const QString app = Settings::programFileName(name);
    if (app.isEmpty() || containsIgnoreCase(list, app))
        return false;
    list.append(app);
    return true;
}

// Off the UI thread: whether the server `host` answers, before its shares
// are listed (NetShareEnum waits long for one that is not there). The probe,
// and for SMB Windows too, as File Explorer gets there (its IPC$; GitHub
// #116: the probe can be wrong where Windows gets there).
bool serverAnswers(const std::wstring& host)
{
    share::ReachSteps steps;
    steps.probe = [host] { return share::reachable(host, std::chrono::milliseconds(1500), true); };
    if (!webdav::parseHost(host)) // WebDAV answers for itself
        steps.windows = [ipc = L"\\\\" + host + L"\\IPC$"] { return share::askWindows(ipc); };
    if (share::reach(std::move(steps), std::chrono::seconds(5)) != share::Reach::Unreachable)
        return true;
    // One that speaks only SMB 1, which Windows no longer does: there all the
    // same, and listing its shares says why not (the probe's answer, kept).
    return !webdav::parseHost(host) && share::probe(host) == share::Answer::Smb1Only;
}

} // namespace

// Changed outside Win顺 (the user pins the button, hides Windows' search in
// the Settings app): refresh the taskbar controls and status at once.
struct SettingsEditor::TaskbarWatch {
    QFileSystemWatcher pinned; // a shortcut there per program pinned to the taskbar
    win32::UniqueKey searchKey; // SearchboxTaskbarMode's
    win32::UniqueHandle searchChanged;
    std::unique_ptr<QWinEventNotifier> notifier;

    bool arm() // once per change
    {
        return searchKey.get() && searchChanged.valid()
            && ::RegNotifyChangeKeyValue(searchKey.get(), FALSE, REG_NOTIFY_CHANGE_LAST_SET, searchChanged.get(), TRUE)
            == ERROR_SUCCESS;
    }
};

void SettingsEditor::useOcrPackage(OcrPackage* package)
{
    if (m_ocrPackage == package)
        return;
    if (m_ocrPackage) {
        disconnect(m_ocrPackage, nullptr, this, nullptr);
        disconnect(m_ocrPackage->preciseModel(), nullptr, this, nullptr);
        disconnect(m_ocrPackage->formulaModel(), nullptr, this, nullptr);
    }
    if (m_ocrPackage && m_ocrPackage->parent() == this)
        delete m_ocrPackage;
    m_ocrPackage = package;
    connect(package, &OcrPackage::localRequested, this, [this] {
        const QString file = shell::pickFile(nullptr, OcrPackage::tr("选择增强识别包"), {{OcrPackage::tr("增强识别包"), u"*.zip"_s}});
        if (!file.isEmpty())
            m_ocrPackage->installFile(file);
    });
    connect(package->preciseModel(), &OcrModel::localRequested, this, [this] {
        const QString file = shell::pickFile(nullptr, OcrModel::tr("选择高精度模型文件 %1").arg(QString(ocr::kPreciseModel)),
            {{OcrModel::tr("识别模型"), u"*.onnx"_s}});
        if (!file.isEmpty())
            m_ocrPackage->preciseModel()->installFile(file);
    });
    connect(package->preciseModel(), &OcrModel::ownRequested, this, [this] {
        const QString file = shell::pickFile(nullptr, OcrModel::tr("选择自己的识别模型（PP-OCR 的 rec 模型，ONNX）"),
            {{OcrModel::tr("识别模型"), u"*.onnx"_s}});
        if (!file.isEmpty())
            m_ocrPackage->preciseModel()->useOwnFile(file);
    });
    // The model's files fetched by hand, in one folder: one of them picked.
    connect(package->formulaModel(), &FormulaModel::localRequested, this, [this] {
        const QString file = shell::pickFile(nullptr, FormulaModel::tr("选择公式识别模型的文件（三个文件放在同一个文件夹里）"),
            {{FormulaModel::tr("公式识别模型"), u"encoder_model.onnx;decoder_model.onnx;tokenizer.json"_s}});
        if (!file.isEmpty())
            m_ocrPackage->formulaModel()->installFolder(QFileInfo(file).absolutePath());
    });
}

SettingsEditor::SettingsEditor(const Settings& settings, const QString& runningRenderer, QObject* parent)
    : QObject(parent)
    , m_settings(settings)
    , m_runningRenderer(runningRenderer)
    , m_knownShares(unc::knownShares())
    , m_knownWsl(wsl::distributions())
    , m_knownFolders(Settings::knownFolders())
    , m_foldersAnnounced(settings.indexFolders)
    , m_sharesAnnounced(settings.shares)
    , m_selectedDrivesAnnounced(settings.selectedDrives)
    , m_includeRemovableAnnounced(settings.includeRemovableDrives)
    , m_clipboardKeysAnnounced(clipboardKeysDepsOf(settings))
    , m_doubleCtrlAnnounced(settings.doubleCtrl)
    , m_doubleTapKeyAnnounced(settings.doubleTapKey)
    , m_doubleCtrlKeyAnnounced(settings.doubleCtrlKey)
    , m_clipboardDoubleTapAnnounced(settings.clipboardDoubleTap)
    , m_taskbarWatch(std::make_unique<TaskbarWatch>())
    , m_plugins(new PluginSettings(this, this))
    , m_favorites(new FavoritesSettings(this, this))
    , m_userApps(new UserAppsSettings(this, this))
    , m_cli(new CliSetup(this, this))
{
    m_autostart = autostart::lastRead().value_or(false); // App::readAutostart reads the task as the window opens
    ocr::setComponentsRoot(Settings::dataDir() + u"/components"_s);
    useOcrPackage(new OcrPackage(this));
    connect(this, &SettingsEditor::clipboardEntryHotkeysChanged, this, &SettingsEditor::clipboardKeysChanged);
    connect(this, &SettingsEditor::screenshotPluginChanged, this, &SettingsEditor::clipboardKeysChanged);
    connect(siteicons::notifier(), &siteicons::Notifier::fetched, this, [this] {
        ++m_siteIconsArrived;
        emit siteIconArrived();
    });
    TaskbarWatch& watch = *m_taskbarWatch;
    const QString pinned = qEnvironmentVariable("APPDATA") + u"/Microsoft/Internet Explorer/Quick Launch/User Pinned/TaskBar"_s;
    if (QFileInfo(pinned).isDir())
        watch.pinned.addPath(pinned);
    // Not while the window is hidden (kept for the next opening, which reads it again).
    const auto shown = [this] { return !m_window || m_window->isVisible(); };
    connect(&watch.pinned, &QFileSystemWatcher::directoryChanged, this, [this, shown] {
        if (shown())
            refreshTaskbarState();
    });
    ::RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Search", 0, KEY_NOTIFY,
        watch.searchKey.out());
    watch.searchChanged = win32::UniqueHandle(::CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (watch.arm()) {
        watch.notifier = std::make_unique<QWinEventNotifier>(watch.searchChanged.get());
        connect(watch.notifier.get(), &QWinEventNotifier::activated, this, [this, shown] {
            m_taskbarWatch->arm();
            if (shown())
                refreshTaskbarState();
        });
    }
    m_windowsTaskbarSearchInSettings = taskbar::windowsSearchInSettings();
    m_searchBoxCanChooseSide = taskbar::isWindows11() || taskbar::classicIconsCentred();
}

SettingsEditor::~SettingsEditor() = default; // here, where ShortcutCapture and TaskbarWatch are complete

SettingsEditor::ClipboardKeysDeps SettingsEditor::clipboardKeysDepsOf(const Settings& settings)
{
    return {
        settings.clipboardKeys,
        settings.clipboardNumberKeys,
        settings.clipboardQuickPaste,
        settings.hotkey,
        settings.panelHotkey,
        settings.settingsHotkey,
        settings.clipboardHotkey,
        settings.folderMenuHotkey,
        settings.pastePlainHotkey,
        settings.dropPieHotkey,
        settings.commandHotkeys(),
    };
}

void SettingsEditor::commit()
{
    m_settings.save();
    emit changed();
    emit edited(m_settings);
    noteDerivedChanges();
}

void SettingsEditor::noteDerivedChanges()
{
    // The cards and the folders offered follow the list (added, removed, restored).
    if (m_settings.indexFolders != m_foldersAnnounced || m_settings.shares != m_sharesAnnounced) {
        m_foldersAnnounced = m_settings.indexFolders;
        m_sharesAnnounced = m_settings.shares; // a known folder on a server is offered until it is a share
        emit foldersChanged();
    }
    // Drive chips only depend on selectedDrives and includeRemovableDrives (plus hardware/index state).
    // Avoiding unconditional changed() -> drivesChanged() prevents Win32 storage IOCTLs on every slider tick.
    if (m_settings.selectedDrives != m_selectedDrivesAnnounced
        || m_settings.includeRemovableDrives != m_includeRemovableAnnounced) {
        m_selectedDrivesAnnounced = m_settings.selectedDrives;
        m_includeRemovableAnnounced = m_settings.includeRemovableDrives;
        emit drivesChanged();
    }
    const ClipboardKeysDeps clipDeps = clipboardKeysDepsOf(m_settings);
    if (clipDeps != m_clipboardKeysAnnounced) {
        m_clipboardKeysAnnounced = clipDeps;
        emit clipboardKeysChanged();
    }
    if (m_settings.doubleCtrl != m_doubleCtrlAnnounced
        || m_settings.doubleTapKey != m_doubleTapKeyAnnounced
        || m_settings.doubleCtrlKey != m_doubleCtrlKeyAnnounced
        || m_settings.clipboardDoubleTap != m_clipboardDoubleTapAnnounced) {
        m_doubleCtrlAnnounced = m_settings.doubleCtrl;
        m_doubleTapKeyAnnounced = m_settings.doubleTapKey;
        m_doubleCtrlKeyAnnounced = m_settings.doubleCtrlKey;
        m_clipboardDoubleTapAnnounced = m_settings.clipboardDoubleTap;
        emit doubleCtrlClashChanged();
    }
}

void SettingsEditor::setSettings(const Settings& settings)
{
    if (settings == m_settings)
        return;
    const bool keys = settings.numberKeys != m_settings.numberKeys || settings.hotkey != m_settings.hotkey
        || settings.panelHotkey != m_settings.panelHotkey
        || settings.settingsHotkey != m_settings.settingsHotkey
        || settings.clipboardNumberKeys != m_settings.clipboardNumberKeys
        || settings.clipboardHotkey != m_settings.clipboardHotkey
        || settings.folderMenuHotkey != m_settings.folderMenuHotkey
        || settings.pastePlainHotkey != m_settings.pastePlainHotkey
        || settings.dropPieHotkey != m_settings.dropPieHotkey;
    // The shares' cards say whether their contents are read, too (GitHub #114).
    const bool shares = settings.shares != m_settings.shares || settings.contentSearch != m_settings.contentSearch
        || settings.networkScanScheduled != m_settings.networkScanScheduled
        || settings.networkScanFrom != m_settings.networkScanFrom
        || settings.networkScanUntil != m_settings.networkScanUntil;
    const bool drives = settings.selectedDrives != m_settings.selectedDrives;
    m_settings = settings;
    m_previewHotkeyError.clear();
    m_openHotkeyError.clear();
    m_fileActionError.clear();
    emit changed();
    emit doubleTapActionsChanged();
    emit trayActionsChanged();
    if (shares)
        emit sharesChanged();
    if (drives)
        emit foldersChanged(); // drive selection is also shown on each folder's card
    noteDerivedChanges();
    if (keys)
        refreshNumberKeys();
}

void SettingsEditor::setKindOrder(int order)
{
    static const QStringList kNames {u"files"_s, u"folders"_s, u"mixed"_s}; // KindOrder's values
    if (order < 0 || order >= kNames.size() || kNames[order] == m_settings.kindOrder)
        return;
    m_settings.kindOrder = kNames[order];
    commit();
}

void SettingsEditor::setPreferredTypes(const QString& text)
{
    const QStringList types = Settings::fileExtensions(text);
    if (types == m_settings.preferredTypes)
        return;
    m_settings.preferredTypes = types;
    commit();
}

void SettingsEditor::resetPreferredTypes()
{
    setPreferredTypes(Settings::defaultPreferredTypes().join(u' '));
}

QString SettingsEditor::addPreferredFolder()
{
    const QString folder = Settings::cleanFolderPath(pickFolder(tr("选择优先显示的文件夹")));
    if (folder.isEmpty())
        return {};
    for (const QString& existing : m_settings.preferredFolders) {
        const QString known = pathtext::pathFromText(existing);
        if (pathtext::samePath(known, pathtext::pathFromText(folder)))
            return tr("已经添加过了");
        if (pathtext::inChosenFolders({known}, folder))
            return tr("它在已经添加的 %1 里面，不用再加").arg(existing);
    }
    m_settings.preferredFolders.append(folder);
    commit();
    return {};
}

void SettingsEditor::removePreferredFolder(int index)
{
    if (index < 0 || index >= m_settings.preferredFolders.size())
        return;
    m_settings.preferredFolders.removeAt(index);
    commit();
}

void SettingsEditor::setIdlePreferredFolders(const QStringList& folders)
{
    if (folders == m_idlePreferredFolders)
        return;
    m_idlePreferredFolders = folders;
    emit idlePreferredFoldersChanged();
}

void SettingsEditor::setShowModified(bool on)
{
    if (m_settings.showModified == on)
        return;
    m_settings.showModified = on;
    commit();
}

void SettingsEditor::setShowModifiedTime(bool on)
{
    if (m_settings.showModifiedTime == on)
        return;
    m_settings.showModifiedTime = on;
    commit();
}

void SettingsEditor::setShowFileSize(bool on)
{
    if (m_settings.showFileSize == on)
        return;
    m_settings.showFileSize = on;
    commit();
}

void SettingsEditor::setLiveRefresh(bool on)
{
    if (m_settings.liveRefresh == on)
        return;
    m_settings.liveRefresh = on;
    commit();
}

void SettingsEditor::setTypeCounts(bool on)
{
    if (m_settings.typeCounts == on)
        return;
    m_settings.typeCounts = on;
    commit();
}

void SettingsEditor::setTypeKeywordSpace(bool on)
{
    if (m_settings.typeKeywordSpace == on)
        return;
    m_settings.typeKeywordSpace = on;
    commit();
}

void SettingsEditor::setDoubleClickToOpen(bool on)
{
    if (m_settings.doubleClickToOpen == on)
        return;
    m_settings.doubleClickToOpen = on;
    commit();
}

void SettingsEditor::setDefaultSystemMenu(bool on)
{
    if (m_settings.defaultSystemMenu == on)
        return;
    m_settings.defaultSystemMenu = on;
    commit();
}

void SettingsEditor::setClickPreviews(bool on)
{
    if (m_settings.clickPreviews == on)
        return;
    m_settings.clickPreviews = on;
    commit();
}

void SettingsEditor::setTabEntersFavoriteFolder(bool on)
{
    if (m_settings.tabEntersFavoriteFolder == on)
        return;
    m_settings.tabEntersFavoriteFolder = on;
    commit();
}

void SettingsEditor::setSearchApps(bool on)
{
    if (m_settings.searchApps == on)
        return;
    m_settings.searchApps = on;
    commit();
}

void SettingsEditor::setSearchWindows(bool on)
{
    if (m_settings.searchWindows == on)
        return;
    m_settings.searchWindows = on;
    commit();
}

void SettingsEditor::setSearchSystem(bool on)
{
    if (m_settings.searchSystem == on)
        return;
    m_settings.searchSystem = on;
    commit();
}

void SettingsEditor::setRegexMode(bool on)
{
    if (m_settings.regexMode == on)
        return;
    m_settings.regexMode = on;
    commit();
}

void SettingsEditor::setFuzzyMode(const QString& mode)
{
    const QString clean = fuzzyModeName(fuzzyModeFromName(mode));
    if (m_settings.fuzzyMode == clean)
        return;
    m_settings.fuzzyMode = clean;
    commit();
}

void SettingsEditor::setThumbnails(bool on)
{
    if (m_settings.thumbnails == on)
        return;
    m_settings.thumbnails = on;
    commit();
}

void SettingsEditor::setRowActions(const QStringList& order)
{
    const QStringList normal = rowactions::normalized(order);
    if (m_settings.rowActions == normal)
        return;
    m_settings.rowActions = normal;
    commit();
}

void SettingsEditor::toggleRowAction(const QString& id)
{
    const QString known = rowactions::known(id);
    if (known.isEmpty())
        return;
    QStringList order = m_settings.rowActions;
    if (!order.removeOne(known))
        order.append(known); // shown again: at the end, where there is room for it
    setRowActions(order);
}

void SettingsEditor::moveRowAction(const QString& id, int by)
{
    QStringList order = m_settings.rowActions;
    const qsizetype from = order.indexOf(rowactions::known(id));
    const qsizetype to = from + by;
    if (from < 0 || to < 0 || to >= order.size())
        return;
    order.move(from, to);
    setRowActions(order);
}

QStringList SettingsEditor::rowActionChoices() const
{
    QStringList all = m_settings.rowActions; // those shown, in their order; then the rest
    for (const QStringView id : rowactions::kKnown) {
        if (!all.contains(id))
            all.append(id.toString());
    }
    return all;
}

void SettingsEditor::setWebSuggestions(bool on)
{
    if (m_settings.webSuggestions == on)
        return;
    m_settings.webSuggestions = on;
    commit();
}

void SettingsEditor::setWebFallback(bool on)
{
    if (m_settings.webFallback == on)
        return;
    m_settings.webFallback = on;
    commit();
}

void SettingsEditor::setWebBrowser(const QString& program)
{
    const QString native = QDir::toNativeSeparators(program.trimmed());
    if (m_settings.webBrowser == native)
        return;
    m_settings.webBrowser = native;
    commit();
}

QVariantList SettingsEditor::webBrowsers() const
{
    static const std::vector<shell::InstalledBrowser> installed = shell::installedBrowsers();
    QVariantList choices{QVariantMap{{u"text"_s, tr("默认浏览器")}, {u"value"_s, QString()}}};
    bool listed = m_settings.webBrowser.isEmpty();
    for (const auto& browser : installed) {
        choices.append(QVariantMap{{u"text"_s, browser.name}, {u"value"_s, browser.program}});
        listed = listed || browser.program.compare(m_settings.webBrowser, Qt::CaseInsensitive) == 0;
    }
    if (!listed)
        choices.append(QVariantMap{{u"text"_s, QFileInfo(m_settings.webBrowser).completeBaseName()}, {u"value"_s, m_settings.webBrowser}});
    return choices;
}

bool SettingsEditor::chooseWebBrowser()
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString path = shell::pickFile(owner, tr("选择浏览器"), {{tr("程序"), u"*.exe"_s}});
    if (path.isEmpty())
        return false;
    setWebBrowser(path);
    return true;
}

void SettingsEditor::setSort(const QString& sort)
{
    if (m_settings.sort == sort || !isSortName(sort))
        return;
    m_settings.sort = sort;
    commit();
}

void SettingsEditor::setStartList(const QString& list)
{
    if (m_settings.startList == list || (list != u"opened" && list != u"modified" && list != u"none"))
        return;
    m_settings.startList = list;
    commit();
}

void SettingsEditor::setRecentItems(int count)
{
    count = std::clamp(count, 1, 200);
    if (m_settings.recentItems == count)
        return;
    m_settings.recentItems = count;
    commit();
}

void SettingsEditor::setHomeApps(const QString& apps)
{
    if (m_settings.homeApps == apps || (apps != u"frequent" && apps != u"favorites" && apps != u"none"))
        return;
    m_settings.homeApps = apps;
    commit();
}

void SettingsEditor::restoreHomeApps()
{
    if (m_settings.homeAppsHidden.isEmpty())
        return;
    m_settings.homeAppsHidden.clear();
    commit();
}

void SettingsEditor::setMaxRows(int rows)
{
    rows = std::clamp(rows, 4, 20);
    if (m_settings.maxRows == rows)
        return;
    m_settings.maxRows = rows;
    commit();
}

void SettingsEditor::setFavoritesOnStart(bool on)
{
    if (m_settings.favoritesOnStart == on)
        return;
    m_settings.favoritesOnStart = on;
    commit();
}

void SettingsEditor::setFavoriteTiles(bool on)
{
    if (m_settings.favoriteTiles == on)
        return;
    m_settings.favoriteTiles = on;
    commit();
}

void SettingsEditor::setFavoriteTileLines(int lines)
{
    lines = std::clamp(lines, 1, 10);
    if (m_settings.favoriteTileLines == lines)
        return;
    m_settings.favoriteTileLines = lines;
    commit();
}

void SettingsEditor::setClearOnOpen(bool on)
{
    if (m_settings.clearOnOpen == on)
        return;
    m_settings.clearOnOpen = on;
    commit();
}

void SettingsEditor::setOpenMode(const QString& mode)
{
    const QString clean = mode.trimmed().toLower();
    if (clean != u"box" && clean != u"panel" && clean != u"fullscreen")
        return;
    if (m_settings.openMode == clean)
        return;
    m_settings.openMode = clean;
    commit();
}

void SettingsEditor::setAutoPanelForContent(bool on)
{
    if (m_settings.autoPanelForContent == on)
        return;
    m_settings.autoPanelForContent = on;
    commit();
}

void SettingsEditor::setPinnedOnTop(bool on)
{
    if (m_settings.pinnedOnTop == on)
        return;
    m_settings.pinnedOnTop = on;
    commit();
}

void SettingsEditor::setKeepPinned(bool on)
{
    if (m_settings.keepPinned == on)
        return;
    m_settings.keepPinned = on;
    commit();
}

void SettingsEditor::setPinnedCloses(bool on)
{
    if (m_settings.pinnedCloses == on)
        return;
    m_settings.pinnedCloses = on;
    commit();
}

void SettingsEditor::setReopenWhereLeft(bool on)
{
    if (m_settings.reopenWhereLeft == on)
        return;
    m_settings.reopenWhereLeft = on;
    commit();
}

void SettingsEditor::setClipboardFillSeconds(int seconds)
{
    if (m_settings.clipboardFillSeconds == seconds || seconds < 0 || seconds > 60)
        return;
    m_settings.clipboardFillSeconds = seconds;
    commit();
}

void SettingsEditor::setEnglishOnOpen(bool on)
{
    if (m_settings.englishOnOpen == on)
        return;
    m_settings.englishOnOpen = on;
    commit();
}

void SettingsEditor::setNumberKeys(const QString& keys)
{
    if (m_settings.numberKeys == keys || (keys != u"ctrl" && keys != u"alt" && keys != u"off"))
        return;
    m_settings.numberKeys = keys;
    commit();
    refreshNumberKeys();
}

void SettingsEditor::setLetterJump(bool on)
{
    if (m_settings.letterJump == on)
        return;
    m_settings.letterJump = on;
    commit();
}

void SettingsEditor::setLetterJumpLauncherOnOpen(bool on)
{
    if (m_settings.letterJumpLauncherOnOpen == on)
        return;
    m_settings.letterJumpLauncherOnOpen = on;
    commit();
}

void SettingsEditor::setLetterJumpDialogBarOnOpen(bool on)
{
    if (m_settings.letterJumpDialogBarOnOpen == on)
        return;
    m_settings.letterJumpDialogBarOnOpen = on;
    commit();
}

void SettingsEditor::setLetterJumpClipboardOnOpen(bool on)
{
    if (m_settings.letterJumpClipboardOnOpen == on)
        return;
    m_settings.letterJumpClipboardOnOpen = on;
    commit();
}

void SettingsEditor::setLetterJumpOnOpenDelayMs(int delayMs)
{
    if (m_settings.letterJumpOnOpenDelayMs == delayMs || delayMs < 0 || delayMs > 5000)
        return;
    m_settings.letterJumpOnOpenDelayMs = delayMs;
    commit();
}

void SettingsEditor::setLetterJumpKey(const QString& key)
{
    if (m_settings.letterJumpKey == key || (key != u"auto" && key != u"ctrl" && key != u"alt" && key != u"shift"))
        return;
    m_settings.letterJumpKey = key;
    commit();
}

void SettingsEditor::setLetterJumpKeys(const QString& keys)
{
    const QString normalized = Settings::normalizedJumpKeys(keys);
    if (m_settings.letterJumpKeys == normalized) {
        emit changed(); // the box shows what was taken, not what was typed
        return;
    }
    m_settings.letterJumpKeys = normalized;
    commit();
}

void SettingsEditor::setNumberHints(const QString& hints)
{
    if (m_settings.numberHints == hints || (hints != u"held" && hints != u"always" && hints != u"off"))
        return;
    m_settings.numberHints = hints;
    commit();
}

void SettingsEditor::setShortcutHelp(bool on)
{
    if (m_settings.shortcutHelp == on)
        return;
    m_settings.shortcutHelp = on;
    commit();
}

void SettingsEditor::setFooterHints(bool on)
{
    if (m_settings.footerHints == on)
        return;
    m_settings.footerHints = on;
    commit();
}

void SettingsEditor::setScopeButton(bool on)
{
    if (m_settings.scopeButton == on)
        return;
    m_settings.scopeButton = on;
    commit();
}

void SettingsEditor::setOpenAnimation(bool on)
{
    if (m_settings.openAnimation == on)
        return;
    m_settings.openAnimation = on;
    commit();
}

void SettingsEditor::setSearchShadow(const QString& shadow)
{
    if (m_settings.searchShadow == shadow || (shadow != u"standard" && shadow != u"light" && shadow != u"none"))
        return;
    m_settings.searchShadow = shadow;
    commit();
}

void SettingsEditor::setRememberWindowSize(bool on)
{
    if (m_settings.rememberWindowSize == on)
        return;
    m_settings.rememberWindowSize = on;
    commit();
}

void SettingsEditor::setSettingsEdgeScroll(const QString& mode)
{
    const QString normalized = mode.trimmed().toLower();
    if (!Settings::isSettingsEdgeScrollMode(normalized) || m_settings.settingsEdgeScroll == normalized)
        return;
    m_settings.settingsEdgeScroll = normalized;
    commit();
}

void SettingsEditor::setDonateOnGleaningPage(bool on)
{
    if (m_settings.donateOnGleaningPage == on)
        return;
    m_settings.donateOnGleaningPage = on;
    commit();
}

void SettingsEditor::markGleaningSeen(const QStringList& ids)
{
    bool added = false;
    for (const QString& id : ids) {
        if (!id.isEmpty() && !m_settings.gleaningSeenWorks.contains(id)) {
            m_settings.gleaningSeenWorks.append(id);
            added = true;
        }
    }
    if (added)
        commit();
}

void SettingsEditor::setHoverTips(bool on)
{
    if (m_settings.hoverTips == on)
        return;
    m_settings.hoverTips = on;
    commit();
}

namespace {
bool updateHoverTipKind(Settings& settings, bool Settings::* field, bool on)
{
    if (settings.*field == on)
        return false;
    const int enabledCount = int(settings.hoverTipsInterface) + int(settings.hoverTipsActions) + int(settings.hoverTipsPaths);
    if (!on && enabledCount <= 1)
        return false; // at least one category stays on while hoverTips is enabled
    settings.*field = on;
    return true;
}
} // namespace

void SettingsEditor::setHoverTipsInterface(bool on)
{
    if (updateHoverTipKind(m_settings, &Settings::hoverTipsInterface, on))
        commit();
}

void SettingsEditor::setHoverTipsActions(bool on)
{
    if (updateHoverTipKind(m_settings, &Settings::hoverTipsActions, on))
        commit();
}

void SettingsEditor::setHoverTipsPaths(bool on)
{
    if (updateHoverTipKind(m_settings, &Settings::hoverTipsPaths, on))
        commit();
}

void SettingsEditor::setPureSearch(bool on)
{
    if (m_settings.pureSearch == on)
        return;
    m_settings.pureSearch = on;
    commit();
}

void SettingsEditor::setPanelListsAll(bool on)
{
    if (m_settings.panelListsAll == on)
        return;
    m_settings.panelListsAll = on;
    commit();
}

void SettingsEditor::setPreviewWith(const QString& with)
{
    if (m_settings.previewWith == with || (with != u"auto" && with != u"builtin"))
        return;
    m_settings.previewWith = with;
    commit();
}

void SettingsEditor::setPreviewHotkey(const QString& shortcut)
{
    const QString value = shortcut.trimmed().isEmpty() ? QString() : previewkeys::normalized(shortcut);
    QString error;
    if (!shortcut.trimmed().isEmpty() && value.isEmpty())
        error = tr("这个快捷键用于输入或其他操作，请换一个");
    if (previewkeys::usedGlobally(value, m_settings.globalHotkeys()))
        error = tr("这个快捷键已用于全局操作，请换一个");
    if (error.isEmpty() && !value.isEmpty() && value == m_settings.openHotkey)
        error = tr("这个快捷键已用来打开结果，请换一个");
    if (m_settings.fileHotkeyTaken(value))
        error = tr("这个快捷键已用于其他文件操作，请换一个");
    m_previewHotkeyError = error;
    if (!error.isEmpty() || value == m_settings.previewHotkey) {
        emit changed();
        return;
    }
    m_settings.previewHotkey = value;
    commit();
}

void SettingsEditor::setOpenHotkey(const QString& shortcut)
{
    const QString typed = shortcut.trimmed();
    const QString value = previewkeys::normalizedOpen(typed);
    QString error;
    if (!typed.isEmpty() && value.isEmpty()) {
        error = previewkeys::normalized(typed) == u"Space" ? tr("空格要用来分开几个词，请换一个")
                                                           : tr("这个快捷键用于输入或其他操作，请换一个");
    } else if (previewkeys::usedGlobally(value, m_settings.globalHotkeys())) {
        error = tr("这个快捷键已用于全局操作，请换一个");
    } else if (!value.isEmpty() && value == m_settings.previewHotkey) {
        error = tr("这个快捷键已用于预览，请换一个");
    }
    if (m_settings.fileHotkeyTaken(value))
        error = tr("这个快捷键已用于其他文件操作，请换一个");
    m_openHotkeyError = error;
    if (!error.isEmpty() || value == m_settings.openHotkey) {
        emit changed();
        return;
    }
    m_settings.openHotkey = value;
    commit();
}

QVariantList SettingsEditor::resultPrograms() const
{
    QVariantList result;
    for (const auto& program : m_settings.resultPrograms)
        result.append(QVariantMap {{u"name"_s, QFileInfo(program.path).completeBaseName()},
            {u"path"_s, program.path}, {u"hotkey"_s, program.hotkey}});
    return result;
}

void SettingsEditor::addResultProgram()
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString path = QDir::toNativeSeparators(shell::pickFile(owner, tr("选择程序"), {{tr("程序"), u"*.exe"_s}}));
    if (path.isEmpty())
        return;
    if (!path.endsWith(u".exe", Qt::CaseInsensitive)) {
        m_fileActionError = tr("请选择 .exe 程序");
        emit changed();
        return;
    }
    for (const auto& program : std::as_const(m_settings.resultPrograms)) {
        if (path.compare(program.path, Qt::CaseInsensitive) == 0) {
            m_fileActionError = tr("这个程序已添加");
            emit changed();
            return;
        }
    }
    m_fileActionError.clear();
    m_settings.resultPrograms.append({path, {}});
    commit();
}

void SettingsEditor::removeResultProgram(int index)
{
    if (index < 0 || index >= m_settings.resultPrograms.size())
        return;
    m_fileActionError.clear();
    m_settings.resultPrograms.removeAt(index);
    commit();
}

void SettingsEditor::setFileActionKey(int index, const QString& shortcut)
{
    if (index < -1 || index >= m_settings.resultPrograms.size())
        return;
    const QString value = previewkeys::normalizedOpen(shortcut);
    m_fileActionError.clear();
    if (!shortcut.isEmpty() && value.isEmpty())
        m_fileActionError = tr("这个快捷键用于输入或其他操作，请换一个");
    else if (previewkeys::usedGlobally(value, m_settings.globalHotkeys()))
        m_fileActionError = tr("这个快捷键已用于全局操作，请换一个");
    else if (!value.isEmpty() && (value == m_settings.openHotkey || value == m_settings.previewHotkey
                 || m_settings.fileHotkeyTaken(value, index)))
        m_fileActionError = tr("这个快捷键已用于其他文件操作，请换一个");
    QString& key = index < 0 ? m_settings.terminalHotkey : m_settings.resultPrograms[index].hotkey;
    if (!m_fileActionError.isEmpty() || value == key) {
        emit changed();
        return;
    }
    key = value;
    commit();
}

void SettingsEditor::setPreviewFollowsPointer(bool on)
{
    if (m_settings.previewFollowsPointer == on)
        return;
    m_settings.previewFollowsPointer = on;
    commit();
}

void SettingsEditor::setPreviewRestore(bool on)
{
    if (m_settings.previewRestore == on)
        return;
    m_settings.previewRestore = on;
    commit();
}

QString SettingsEditor::previewHotkeyError() const
{
    if (previewkeys::usedGlobally(m_settings.previewHotkey, m_settings.globalHotkeys()))
        return tr("这个快捷键已用于全局操作，请换一个");
    return m_previewHotkeyError;
}

void SettingsEditor::setClipboardNumberKeys(const QString& keys)
{
    if (m_settings.clipboardNumberKeys == keys || (keys != u"ctrl" && keys != u"alt" && keys != u"off"))
        return;
    m_settings.clipboardNumberKeys = keys;
    commit();
    refreshNumberKeys();
}

void SettingsEditor::setClipboardQuickPaste(const QString& keys)
{
    if (m_settings.clipboardQuickPaste == keys || (keys != u"ctrl" && keys != u"alt" && keys != u"off"))
        return;
    m_settings.clipboardQuickPaste = keys;
    commit();
}

void SettingsEditor::setClipboardQuickPasteError(const QString& error)
{
    if (m_clipboardQuickPasteError == error)
        return;
    m_clipboardQuickPasteError = error;
    emit hotkeyErrorChanged();
}

namespace {

// What the user should know of the number keys `keys` ("ctrl", "alt"):
// those another program holds as global hotkeys, which are Win顺's while its
// window is in front (numberkeys::Hook, KeyRouter), and those that are one
// of Win顺's own shortcuts, which stay that (their rows show the chord
// struck through).
QString describeNumberKeys(const QString& keys, const Settings& settings)
{
    if (keys != u"ctrl" && keys != u"alt")
        return {};
    const QString modifier = keys == u"alt" ? u"Alt"_s : u"Ctrl"_s;
    const auto chord = [&](int n) { return modifier + u'+' + QString::number(n); };
    QStringList own;
    QStringList others;
    const std::vector<int> held
        = numberkeys::heldAsHotkeys(keys == u"alt" ? numberkeys::Modifier::Alt : numberkeys::Modifier::Ctrl);
    for (int n = 1; n <= 9; ++n) {
        const QString c = chord(n);
        const bool mine = settings.globalHotkeys().contains(c, Qt::CaseInsensitive);
        if (mine)
            own.append(c);
        else if (std::find(held.begin(), held.end(), n) != held.end())
            others.append(c);
    }
    QStringList parts;
    if (!others.isEmpty())
        parts.append(SettingsEditor::tr("%1 也是别的程序的快捷键：Win顺 的窗口在前面时按它选这里的行，其余时候仍归那个程序。")
                         .arg(others.join(SettingsEditor::tr("、"))));
    if (!own.isEmpty())
        parts.append(SettingsEditor::tr("%1 是你给 Win顺 设的快捷键，按它仍是打开或关闭窗口，对应的行不标序号。")
                         .arg(own.join(SettingsEditor::tr("、"))));
    return parts.join(u' ');
}

} // namespace

void SettingsEditor::refreshNumberKeys()
{
    const QString launcher = describeNumberKeys(m_settings.numberKeys, m_settings);
    const QString clipboard = describeNumberKeys(m_settings.clipboardNumberKeys, m_settings);
    if (launcher == m_numberKeysNote && clipboard == m_clipboardNumberKeysNote)
        return;
    m_numberKeysNote = launcher;
    m_clipboardNumberKeysNote = clipboard;
    emit numberKeysNoteChanged();
}

void SettingsEditor::setDoubleCtrl(bool on)
{
    if (m_settings.doubleCtrl == on)
        return;
    m_settings.doubleCtrl = on;
    commit();
    refreshDoubleCtrlClash();
}

void SettingsEditor::setDoubleTapKey(const QString& key)
{
    if (m_settings.doubleTapKey == key || (key != u"ctrl" && key != u"alt" && key != u"shift"))
        return;
    m_settings.doubleTapKey = key;
    commit();
    refreshDoubleCtrlClash();
}

void SettingsEditor::setClipboardDoubleTap(const QString& key)
{
    if (m_settings.clipboardDoubleTap == key || (!key.isEmpty() && !tapkey::valid(key)))
        return;
    m_settings.clipboardDoubleTap = key;
    commit();
    if (tapkey::family(key) == u"ctrl")
        refreshDoubleCtrlClash();
}

QString SettingsEditor::tapKeyName(const QString& key)
{
    const QStringView pair = tapkey::family(key);
    if (pair.isEmpty()) {
        return key == u"capslock"     ? u"Caps Lock"_s
            : key == u"insert"        ? u"Insert"_s
            : key == u"scrolllock"    ? u"Scroll Lock"_s
                                      : key.toUpper(); // F8; empty stays empty
    }
    const QString cap = pair == u"ctrl" ? u"Ctrl"_s : pair == u"alt" ? u"Alt"_s : u"Shift"_s;
    const char16_t side = tapkey::side(key);
    return side == u'l' ? tr("左 %1").arg(cap) : side == u'r' ? tr("右 %1").arg(cap) : cap;
}

QString SettingsEditor::recordClipboardDoubleTap(int key, int scanCode)
{
    if (key == Qt::Key_Meta)
        return tr("单按 Win 键会打开开始菜单，换一个");
    const QString tapped = tapkey::fromPress(key, static_cast<std::uint32_t>(scanCode));
    if (tapped.isEmpty())
        return tr("这个键按下去会打字或移动光标，换一个");
    const QString name = tapKeyName(tapped);
    if (m_settings.doubleCtrl && tapkey::overlaps(tapped, m_settings.doubleTapKey, m_settings.doubleCtrlKey)) {
        return m_settings.doubleCtrlKey == u"both"
            ? tr("双击 %1 已经在“快捷键”里用掉了（左右都算，那里可以改成只认一边）").arg(name)
            : tr("双击 %1 已经在“快捷键”里用掉了，换一个").arg(name);
    }
    // A shortcut of its own (a screenshot's F1) never reaches the double tap.
    // Win顺's are let go while a key is recorded; other programs' (and the
    // plugins') are seen by trying to take it.
    if (const std::uint32_t vk = tapkey::virtualKey(tapped)) {
        bool taken = m_settings.globalHotkeys().contains(name, Qt::CaseInsensitive);
        constexpr int kTry = 0x5754;
        if (!taken && ::RegisterHotKey(nullptr, kTry, MOD_NOREPEAT, vk))
            ::UnregisterHotKey(nullptr, kTry);
        else if (!taken)
            taken = ::GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
        if (taken)
            return tr("%1 已经是别处的快捷键，双击会没反应，换一个").arg(name);
    }
    setClipboardDoubleTap(tapped);
    return {};
}

QVariantList SettingsEditor::doubleTapActions() const
{
    QVariantList actions {
        QVariantMap {{u"value"_s, u"launcher"_s}, {u"text"_s, tr("搜索框")}},
        QVariantMap {{u"value"_s, u"clipboard"_s}, {u"text"_s, tr("剪贴板")}}};
    actions.append(m_doubleTapPluginActions);
    if (std::ranges::none_of(actions, [this](const QVariant& action) {
            return action.toMap().value(u"value"_s).toString() == m_settings.doubleTapAction;
        })) {
        const auto plugin = doubletap::decode(m_settings.doubleTapAction);
        actions.append(QVariantMap {{u"value"_s, m_settings.doubleTapAction},
            {u"text"_s, tr("暂不可用：%1 · %2").arg(plugin.plugin, plugin.key)}});
    }
    return actions;
}

void SettingsEditor::setDoubleTapPluginActions(const QVariantList& actions)
{
    if (m_doubleTapPluginActions == actions)
        return;
    m_doubleTapPluginActions = actions;
    emit doubleTapActionsChanged();
    emit trayActionsChanged();
}

void SettingsEditor::setDoubleTapAction(const QString& action)
{
    if (action == m_settings.doubleTapAction || !doubletap::valid(action))
        return;
    const QVariantList available = doubleTapActions();
    if (std::ranges::none_of(available, [&](const QVariant& item) {
            return item.toMap().value(u"value"_s).toString() == action;
        }))
        return;
    m_settings.doubleTapAction = action;
    commit();
    emit doubleTapActionsChanged();
}

void SettingsEditor::setDoubleCtrlKey(const QString& key)
{
    if (m_settings.doubleCtrlKey == key || (key != u"both" && key != u"left" && key != u"right"))
        return;
    m_settings.doubleCtrlKey = key;
    commit();
    refreshDoubleCtrlClash();
}

namespace {

// The Ctrl that PowerToys' Find My Mouse is turned on to come with by a
// double tap ("left", "right"), from its settings files; empty for none
// (off, shaking the mouse, a shortcut). PowerToys' activation_method:
// 0 left Ctrl twice, 1 right Ctrl twice (FindMyMouse.h).
QString findMyMouseCtrl()
{
    const QString folder = qEnvironmentVariable("LOCALAPPDATA") + u"/Microsoft/PowerToys"_s;
    const auto read = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    };
    if (!read(folder + u"/settings.json"_s)[u"enabled"_s].toObject()[u"FindMyMouse"_s].toBool())
        return {};
    const QJsonValue method
        = read(folder + u"/FindMyMouse/settings.json"_s)[u"properties"_s].toObject()[u"activation_method"_s].toObject()[u"value"_s];
    if (!method.isDouble())
        return {};
    switch (method.toInt()) {
    case 0:
        return u"left"_s;
    case 1:
        return u"right"_s;
    default:
        return {};
    }
}

// Whether a Pulse that runs now has its quick search come on a double Ctrl,
// by its preferences (pathtext::pulseDoubleCtrl). PulseHostWindow is there as
// long as it runs, in the notification area too.
bool pulseTakesDoubleCtrl()
{
    if (!::FindWindowW(L"PulseHostWindow", nullptr))
        return false;
    QFile file(qEnvironmentVariable("LOCALAPPDATA") + u"/Pulse/app.json"_s);
    return file.open(QIODevice::ReadOnly) && pathtext::pulseDoubleCtrl(file.readAll());
}

} // namespace

QString SettingsEditor::clipboardDoubleTapProblem() const
{
    const QString key = m_settings.clipboardDoubleTap;
    if (key.isEmpty())
        return {};
    if (m_settings.clipboardTapKey().isEmpty())
        return tr("现在不起作用：这个键已经在“快捷键”里用掉了，换一个");
    // PowerToys' Find My Mouse comes on a double tap of one of the Ctrls.
    if (tapkey::family(key) == u"ctrl") {
        const char16_t side = tapkey::side(key);
        if (!m_powerToysCtrl.isEmpty() && (side == 0 || (side == u'l') == (m_powerToysCtrl == u"left")))
            return tr("PowerToys 的“查找鼠标”也是双击这个键，两边会一起出来");
        if (m_pulseCtrl)
            return tr("Pulse 的全局搜索也是双击 Ctrl，两边会一起出来");
    }
    return {};
}

void SettingsEditor::applyDoubleCtrlClash(const QString& powerToysCtrl, bool pulseCtrl)
{
    const bool rawChanged = powerToysCtrl != m_powerToysCtrl || pulseCtrl != m_pulseCtrl;
    m_powerToysCtrl = powerToysCtrl;
    m_pulseCtrl = pulseCtrl;
    QString clash;
    if (m_settings.doubleCtrl && m_settings.doubleTapKey == u"ctrl") {
        clash = m_powerToysCtrl;
        if (m_settings.doubleCtrlKey != u"both" && m_settings.doubleCtrlKey != clash)
            clash.clear();
    }
    const bool pulse = m_settings.doubleCtrl && m_settings.doubleTapKey == u"ctrl" && m_pulseCtrl;
    if (!rawChanged && clash == m_doubleCtrlClash && pulse == m_pulseCtrlClash)
        return;
    m_doubleCtrlClash = clash;
    m_pulseCtrlClash = pulse;
    emit doubleCtrlClashChanged();
}

void SettingsEditor::refreshDoubleCtrlClash()
{
    const bool needCheck = (m_settings.doubleCtrl && m_settings.doubleTapKey == u"ctrl")
        || tapkey::family(m_settings.clipboardDoubleTap) == u"ctrl";
    applyDoubleCtrlClash(needCheck ? findMyMouseCtrl() : QString(), needCheck && pulseTakesDoubleCtrl());
}

void SettingsEditor::setDoubleCtrlPauseInGames(bool on)
{
    if (m_settings.doubleCtrlPauseInGames == on)
        return;
    m_settings.doubleCtrlPauseInGames = on;
    commit();
}

void SettingsEditor::setDoubleCtrlPauseInFullScreen(bool on)
{
    if (m_settings.doubleCtrlPauseInFullScreen == on)
        return;
    m_settings.doubleCtrlPauseInFullScreen = on;
    commit();
}

bool SettingsEditor::addDoubleCtrlExcludedApp(const QString& name)
{
    if (!addProgram(m_settings.doubleCtrlExcludedApps, name))
        return false;
    commit();
    return true;
}

void SettingsEditor::removeDoubleCtrlExcludedApp(int index)
{
    if (index < 0 || index >= m_settings.doubleCtrlExcludedApps.size())
        return;
    m_settings.doubleCtrlExcludedApps.removeAt(index);
    commit();
}

void SettingsEditor::setHotkey(const QString& hotkey)
{
    const QString value = hotkey.trimmed();
    if (m_settings.hotkey == value)
        return;
    m_settings.hotkey = value;
    commit();
}

void SettingsEditor::setPanelHotkey(const QString& hotkey)
{
    const QString value = hotkey.trimmed();
    if (m_settings.panelHotkey == value)
        return;
    m_settings.panelHotkey = value;
    commit();
}

void SettingsEditor::setPanelHotkeyError(const QString& error)
{
    if (m_panelHotkeyError == error)
        return;
    m_panelHotkeyError = error;
    emit hotkeyErrorChanged();
}

void SettingsEditor::setSettingsHotkey(const QString& hotkey)
{
    const QString value = hotkey.trimmed();
    if (m_settings.settingsHotkey == value)
        return;
    m_settings.settingsHotkey = value;
    commit();
}

void SettingsEditor::setSettingsHotkeyError(const QString& error)
{
    if (m_settingsHotkeyError == error)
        return;
    m_settingsHotkeyError = error;
    emit hotkeyErrorChanged();
}

void SettingsEditor::setPluginBuiltinsExpanded(bool expanded)
{
    if (m_settings.pluginBuiltinsExpanded == expanded)
        return;
    m_settings.pluginBuiltinsExpanded = expanded;
    commit();
}

void SettingsEditor::setMergeFileScope(bool merged)
{
    if (m_settings.mergeFileScope == merged) return;
    m_settings.mergeFileScope = merged;
    commit();
}

void SettingsEditor::setAppsTab(bool on)
{
    if (m_settings.appsTab == on) return;
    m_settings.appsTab = on;
    commit();
}

void SettingsEditor::setQueryHistoryKeys(const QString& keys)
{
    if (m_settings.queryHistoryKeys == keys || (keys != u"ctrl" && keys != u"alt" && keys != u"off")) return;
    m_settings.queryHistoryKeys = keys;
    commit();
}

void SettingsEditor::setQueryHistoryHover(bool on)
{
    if (m_settings.queryHistoryHover == on)
        return;
    m_settings.queryHistoryHover = on;
    commit();
}

void SettingsEditor::setLogoRightClick(const QString& action)
{
    if (m_settings.logoRightClick == action
        || (action != u"menu" && action != u"top" && action != u"center" && action != u"restore")) return;
    m_settings.logoRightClick = action;
    commit();
}

void SettingsEditor::setSearchLogo(bool on)
{
    if (m_settings.searchLogo == on)
        return;
    m_settings.searchLogo = on;
    commit();
}

void SettingsEditor::setShortcutAgain(const QString& what)
{
    if (m_settings.shortcutAgain == what || (what != u"close" && what != u"panel"))
        return;
    m_settings.shortcutAgain = what;
    commit();
}

void SettingsEditor::setHotkeyError(const QString& error)
{
    if (m_hotkeyError == error)
        return;
    m_hotkeyError = error;
    emit hotkeyErrorChanged();
}

void SettingsEditor::setRecordingHotkey(bool recording)
{
    if (m_recordingHotkey == recording)
        return;
    m_recordingHotkey = recording;
    m_capture.reset();
    // The recorder gets its keys from the keyboard itself, ahead of Qt,
    // Windows and other programs (see ShortcutCapture), as ordinary key events.
    if (recording)
        m_capture = captureForWindow(m_window, [editor = QPointer(this)] { return editor && editor->m_recordingHotkey; });
    emit recordingHotkeyChanged();
}

void SettingsEditor::setAutostart(bool on)
{
    emit autostartRequested(on); // App writes it: removing it may take UAC (GitHub #67)
}

void SettingsEditor::refreshAutostart()
{
    // Called once the task was read (App::readAutostart) or written: isEnabled()
    // answers from what that read. Told even when unchanged: the switch, moved
    // by a click Windows refused, goes back.
    m_autostart = autostart::isEnabled();
    emit autostartChanged();
}

void SettingsEditor::setIncludeRemovableDrives(bool on)
{
    if (m_settings.includeRemovableDrives == on)
        return;
    m_settings.includeRemovableDrives = on;
    commit();
}

void SettingsEditor::setSearchOwnData(bool on)
{
    if (m_settings.searchOwnData == on)
        return;
    m_settings.searchOwnData = on;
    commit();
}

void SettingsEditor::setRescanOnStartup(bool on)
{
    if (m_settings.rescanOnStartup == on)
        return;
    m_settings.rescanOnStartup = on;
    commit();
}

void SettingsEditor::setIndexAccess(const QString& mode)
{
    if (mode == m_settings.indexAccess || (mode != u"auto" && mode != u"service" && mode != u"direct" && mode != u"walk"))
        return;
    if (mode == u"direct" && !m_indexAccessState.administrator)
        return; // not offered: the row leaves it out
    m_settings.indexAccess = mode;
    commit(); // the app restarts Win顺 with other rights, or switches in place (App::applyIndexAccess)
}

void SettingsEditor::setIndexAccessState(const IndexAccessState& state)
{
    emit drivesChanged();
    if (m_indexAccessState == state)
        return;
    const bool scope = state.foldersInEffect != m_indexAccessState.foldersInEffect;
    m_indexAccessState = state;
    emit indexAccessStateChanged();
    if (scope)
        emit foldersChanged(); // the cards say where each stands only while the folders are what is indexed
}

QStringList SettingsEditor::excludedPaths() const
{
    QStringList paths;
    for (const QString& p : m_settings.excludedPaths)
        paths.append(rawDisplayPath(p));
    return paths;
}

void SettingsEditor::setContentMaxSizeMB(int kind, double mb)
{
    if (kind < 0 || kind >= static_cast<int>(ContentSizeLimits::kKinds) || !std::isfinite(mb))
        return;
    mb = roundedSizeMB(mb);
    double& limit = m_settings.contentMaxSizeMB[static_cast<std::size_t>(kind)];
    if (limit == mb)
        return;
    limit = mb;
    commit();
}

QStringList SettingsEditor::contentKindExtensions() const
{
    constexpr qsizetype kShown = 10;
    std::array<QStringList, ContentSizeLimits::kKinds> kinds;
    for (const QString& ext : m_settings.contentExtensions)
        kinds[ContentSizeLimits::kindOf(ext.toStdString())].append(u'.' + ext);
    QStringList out;
    for (const QStringList& list : kinds)
        out.append(list.size() > kShown ? tr("%1 等").arg(list.first(kShown).join(u' ')) : list.join(u' '));
    return out;
}

void SettingsEditor::setContentSearch(bool on)
{
    if (m_settings.contentSearch == on)
        return;
    m_settings.contentSearch = on;
    m_settings.settle(); // the content index cleared with it: its 暂停 too
    commit();
    emit sharesChanged(); // their cards say whether their contents are read (GitHub #114)
}

void SettingsEditor::setContentIndex(bool on)
{
    if (m_settings.contentIndex == on)
        return;
    m_settings.contentIndex = on;
    m_settings.settle(); // off: cleared, and read at once when on again
    commit();
}

void SettingsEditor::setContentIndexPaused(bool paused)
{
    if (m_settings.contentIndexPaused == paused)
        return;
    m_settings.contentIndexPaused = paused;
    commit();
}

void SettingsEditor::setContentIndexWhenIdle(bool on)
{
    if (m_settings.contentIndexWhenIdle == on)
        return;
    m_settings.contentIndexWhenIdle = on;
    commit();
}

void SettingsEditor::setContentInLowPriority(bool on)
{
    if (m_settings.contentInLowPriority == on)
        return;
    m_settings.contentInLowPriority = on;
    commit();
}

QString SettingsEditor::addContentFolder()
{
    const QString folder = pickFolder(tr("选择内容搜索文件夹"));
    if (folder.isEmpty())
        return {};
    const std::wstring path = Settings::indexFolderPath(folder);
    if (path.empty())
        return tr("请选择本地文件夹。网络共享可在「网络与 WSL」中设置。");
    for (const QString& existing : m_settings.contentFolders) {
        if (win32::equalsIgnoreCase(Settings::indexFolderPath(existing), path))
            return tr("已经添加过了");
    }
    m_settings.contentFolders.append(Settings::cleanFolderPath(folder));
    commit();
    return {};
}

void SettingsEditor::removeContentFolder(int index)
{
    if (index < 0 || index >= m_settings.contentFolders.size())
        return;
    m_settings.contentFolders.removeAt(index);
    commit();
}

void SettingsEditor::setContentDocuments(bool on)
{
    if (m_settings.contentDocuments == on)
        return;
    m_settings.contentDocuments = on;
    commit();
}

void SettingsEditor::setMonitor(HealthMonitor* monitor)
{
    if (m_monitor == monitor)
        return;
    m_monitor = monitor;
    emit monitorChanged();
}

void SettingsEditor::setContentIndexStatus(const QString& status, const QString& tone, double progress)
{
    if (m_contentIndexStatus == status && m_contentIndexTone == tone && m_contentIndexProgress == progress)
        return;
    m_contentIndexStatus = status;
    m_contentIndexTone = tone;
    m_contentIndexProgress = progress;
    emit contentIndexStatusChanged();
}

void SettingsEditor::setProxyMode(const QString& mode)
{
    if (m_settings.proxyMode == mode || (mode != u"system" && mode != u"none" && mode != u"manual"))
        return;
    m_settings.proxyMode = mode;
    commit();
}

void SettingsEditor::setProxyAddress(const QString& address)
{
    const QString text = address.trimmed();
    if (m_settings.proxyAddress == text)
        return;
    m_settings.proxyAddress = text;
    commit();
}

QString SettingsEditor::proxyProblem(const QString& address) const
{
    switch (proxy::parse(address).problem) {
    case proxy::Problem::None:
        return {};
    case proxy::Problem::Empty:
        return tr("还没填代理地址，例如 127.0.0.1:7890。填好之前先跟随系统");
    case proxy::Problem::NoPort:
        return tr("地址后面要写端口，例如 127.0.0.1:7890");
    case proxy::Problem::BadAddress:
        return tr("地址格式不对，应该像 127.0.0.1:7890");
    case proxy::Problem::BadPort:
        return tr("端口应该是 1 到 65535 之间的数字");
    case proxy::Problem::Socks:
        return tr("暂时不支持 SOCKS 代理。代理软件通常同一个端口也支持 HTTP，填那个端口就行");
    case proxy::Problem::OtherScheme:
        return tr("只支持 HTTP 代理，开头写 http:// 或者不写");
    case proxy::Problem::Credentials:
        return tr("暂时不支持带用户名和密码的代理");
    }
    return {};
}

void SettingsEditor::setRenderer(const QString& renderer)
{
    if (m_settings.renderer == renderer)
        return;
    m_settings.renderer = renderer;
    commit();
}

void SettingsEditor::setTheme(const QString& theme)
{
    if (m_settings.theme == theme)
        return;
    m_settings.theme = theme;
    commit();
}

void SettingsEditor::setLanguage(const QString& language)
{
    if (m_settings.language == language)
        return;
    m_settings.language = language;
    commit();
}

void SettingsEditor::setTransparency(const QString& transparency)
{
    if (m_settings.transparency == transparency)
        return;
    m_settings.transparency = transparency;
    commit();
}

void SettingsEditor::setGlassTransparency(int value)
{
    value = std::clamp(value, 0, 100);
    if (m_settings.glassTransparency == value) return;
    m_settings.glassTransparency = value;
    commit();
}

void SettingsEditor::setGlassClarity(int value)
{
    value = std::clamp(value, 0, 100);
    if (m_settings.glassClarity == value) return;
    m_settings.glassClarity = value;
    commit();
}

void SettingsEditor::previewGlassAppearance(int transparency, int clarity)
{
    SystemTheme::setGlassAppearance(transparency, clarity);
}

void SettingsEditor::resetGlassAppearance()
{
    const Settings defaults = Settings::defaults();
    m_settings.glassTransparency = defaults.glassTransparency;
    m_settings.glassClarity = defaults.glassClarity;
    SystemTheme::setGlassAppearance(m_settings.glassTransparency, m_settings.glassClarity);
    commit();
}

void SettingsEditor::setTaskbarIcon(const QString& style)
{
    if (m_settings.taskbarIcon == style)
        return;
    m_settings.taskbarIcon = style;
    commit();
}

void SettingsEditor::setUiSize(const QString& size)
{
    if (m_settings.uiSize == size || !uisize::isValid(size))
        return;
    m_settings.uiSize = size;
    commit();
}

QVariantMap SettingsEditor::stepUiSize(int delta)
{
    const uisize::StepResult next = uisize::step(uisize::parse(m_settings.uiSize), delta);
    const QString sizeName = uisize::name(next.size).toString();
    if (next.changed) {
        m_settings.uiSize = sizeName;
        commit();
    }
    return {
        {u"size"_s, sizeName},
        {u"level"_s, uisize::index(next.size)},
        {u"count"_s, uisize::kCount},
        {u"changed"_s, next.changed},
        {u"atLimit"_s, next.atLimit},
        {u"message"_s, uisize::feedback(next, delta)}
    };
}

QStringList SettingsEditor::uiFonts() const { return uifont::families(); }
bool SettingsEditor::uiFontAvailable() const { return uifont::available(m_settings.uiFont); }
QString SettingsEditor::uiFontPreview() const { return uifont::resolvedFamily(m_settings.uiFont); }
bool SettingsEditor::fontRestartRequired() const
{
    return uiFontPreview().compare(QGuiApplication::font().family(), Qt::CaseInsensitive) != 0;
}

void SettingsEditor::setUiFont(const QString& family)
{
    const QString trimmed = family.trimmed();
    if (m_settings.uiFont == trimmed || !uifont::available(trimmed))
        return;
    m_settings.uiFont = uifont::listedFamily(trimmed); // as the list has it: the picker shows it chosen
    commit();
}

void SettingsEditor::setCorners(const QString& corners)
{
    if (m_settings.corners == corners || (corners != u"round" && corners != u"square"))
        return;
    m_settings.corners = corners;
    commit();
}

void SettingsEditor::setUiStyle(const QString& style)
{
    if (m_settings.uiStyle == style || (style != u"fluent" && style != u"brand" && style != u"tactile" && style != u"liquid"))
        return;
    m_settings.uiStyle = style;
    commit();
}

void SettingsEditor::setSeasonalTheme(const QString& mode)
{
    const QString normalized = mode == u"off" ? u"off"_s : u"auto"_s;
    if (m_settings.seasonalTheme == normalized)
        return;
    m_settings.seasonalTheme = normalized;
    commit();
}

void SettingsEditor::setSeasonalFullTheme(bool on)
{
    if (m_settings.seasonalFullTheme == on)
        return;
    m_settings.seasonalFullTheme = on;
    commit();
}

void SettingsEditor::setRecordHistory(bool on)
{
    if (m_settings.recordHistory == on)
        return;
    m_settings.recordHistory = on;
    commit();
}

void SettingsEditor::setRememberAdmin(bool on)
{
    if (m_settings.rememberAdmin == on)
        return;
    m_settings.rememberAdmin = on;
    commit();
}

void SettingsEditor::setDialogBar(bool on)
{
    if (m_settings.dialogBar == on)
        return;
    m_settings.dialogBar = on;
    commit();
}

void SettingsEditor::setDialogBarPlace(const QString& place)
{
    if (m_settings.dialogBarPlace == place)
        return;
    m_settings.dialogBarPlace = place;
    commit();
}

QString SettingsEditor::dialogBarScope() const
{
    if (m_settings.dialogBarFolderOnly)
        return u"only"_s;
    return m_settings.dialogBarFolderFirst ? u"first"_s : u"all"_s;
}

void SettingsEditor::setDialogBarScope(const QString& scope)
{
    if (scope != u"all" && scope != u"first" && scope != u"only")
        return;
    if (scope == dialogBarScope())
        return;
    m_settings.dialogBarFolderOnly = scope == u"only";
    if (!m_settings.dialogBarFolderOnly)
        m_settings.dialogBarFolderFirst = scope == u"first";
    commit();
}

void SettingsEditor::setDialogBarSuggestions(bool on)
{
    if (m_settings.dialogBarSuggestions == on)
        return;
    m_settings.dialogBarSuggestions = on;
    commit();
}

void SettingsEditor::setDialogBarSuggestOpen(bool on)
{
    if (m_settings.dialogBarSuggestOpen == on)
        return;
    m_settings.dialogBarSuggestOpen = on;
    commit();
}

void SettingsEditor::setDialogBarSuggestClipboard(bool on)
{
    if (m_settings.dialogBarSuggestClipboard == on)
        return;
    m_settings.dialogBarSuggestClipboard = on;
    commit();
}

void SettingsEditor::setDialogBarSuggestFavorites(bool on)
{
    if (m_settings.dialogBarSuggestFavorites == on)
        return;
    m_settings.dialogBarSuggestFavorites = on;
    commit();
}

void SettingsEditor::setDialogBarSuggestRecent(bool on)
{
    if (m_settings.dialogBarSuggestRecent == on)
        return;
    m_settings.dialogBarSuggestRecent = on;
    commit();
}

void SettingsEditor::setDialogBarHover(bool on)
{
    if (m_settings.dialogBarHover == on)
        return;
    m_settings.dialogBarHover = on;
    commit();
}

void SettingsEditor::setDialogTyping(bool on)
{
    if (m_settings.dialogTyping == on)
        return;
    m_settings.dialogTyping = on;
    commit();
}

void SettingsEditor::setDialogJump(bool on)
{
    if (m_settings.dialogJump == on)
        return;
    m_settings.dialogJump = on;
    commit();
}

void SettingsEditor::setFileManager(const QString& manager)
{
    if (m_settings.fileManager == manager)
        return;
    m_settings.fileManager = manager;
    commit();
}

void SettingsEditor::setFileManagerOpenCommand(const QString& command)
{
    const QString value = command.trimmed();
    if (m_settings.fileManagerOpenCommand == value)
        return;
    m_settings.fileManagerOpenCommand = value;
    commit();
}

void SettingsEditor::setFileManagerRevealCommand(const QString& command)
{
    const QString value = command.trimmed();
    if (m_settings.fileManagerRevealCommand == value)
        return;
    m_settings.fileManagerRevealCommand = value;
    commit();
}

QString SettingsEditor::fileManagerProblem() const
{
    if (m_settings.fileManager != u"custom")
        return {};
    const QString open = m_settings.fileManagerOpenCommand;
    const QString reveal = m_settings.fileManagerRevealCommand;
    if (open.isEmpty())
        return tr("还没填打开文件夹的命令，先用资源管理器");
    if (filemanager::customProgram(open).isEmpty())
        return tr("找不到打开文件夹的程序：%1").arg(pathtext::customCommand(open, {}).program);
    if (!reveal.isEmpty() && filemanager::customProgram(reveal).isEmpty())
        return tr("找不到打开所在位置的程序：%1").arg(pathtext::customCommand(reveal, {}).program);
    return {};
}

QString SettingsEditor::pickFileManagerProgram()
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString path = shell::pickFile(owner, tr("选择文件管理器的程序"),
        {{tr("程序"), u"*.exe"_s}, {tr("所有文件"), u"*.*"_s}});
    if (path.isEmpty())
        return {};
    return pathtext::commandArgument(QDir::toNativeSeparators(path)) + u" {path}"_s;
}

void SettingsEditor::applyFileManagers(const QStringList& managers)
{
    if (managers == m_fileManagers)
        return;
    m_fileManagers = managers;
    emit fileManagersChanged();
}

void SettingsEditor::refreshFileManagers()
{
    QStringList managers;
    for (const auto& [kind, name] : filemanager::kSettingNames) {
        if (filemanager::installed(kind))
            managers.append(QString::fromLatin1(name));
    }
    applyFileManagers(managers);
}

namespace {

// Arke's 空格键用的预览程序 naming this copy: its {file} is the item Space was
// pressed on.
QString arkePreviewProgram()
{
    return QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + u"/WinShunSearch.exe"_s);
}

} // namespace

void SettingsEditor::applyArkePreview(bool connected)
{
    if (std::exchange(m_arkePreviewConnected, connected) != connected)
        emit arkePreviewChanged();
}

void SettingsEditor::refreshArkePreview()
{
    const QString set = m_fileManagers.contains(u"arke"_s)
        ? filemanager::arkeSettings().value(u"external_preview").toString()
        : QString();
    applyArkePreview(pathtext::arkePreviewMatches(set, arkePreviewProgram()));
}

QString SettingsEditor::connectArkePreview()
{
    const QString command = u'"' + arkePreviewProgram() + u"\" --preview {file}"_s;
    shell::copyText(command);
    const auto* clipboard = QGuiApplication::clipboard();
    if (!clipboard->ownsClipboard() || clipboard->text() != command)
        return tr("没能复制命令，请重试");
    if (!filemanager::runInArke("open_settings"))
        return tr("命令已复制，请手动打开 Arke 设置，在“集成”里粘贴到“空格键用的预览程序”");
    return {};
}

void SettingsEditor::hurryIncubation(QObject* window, bool on)
{
    if (!on) {
        if (m_incubationHurry)
            m_incubationHurry->stop();
        return;
    }
    m_incubationWindow = window;
    if (!m_incubationHurry) {
        m_incubationHurry = new QTimer(this);
        m_incubationHurry->setInterval(0); // when the event loop has nothing else to do
        connect(m_incubationHurry, &QTimer::timeout, this, [this] {
            QQmlEngine* engine = m_incubationWindow ? qmlEngine(m_incubationWindow) : nullptr;
            QQmlIncubationController* controller = engine ? engine->incubationController() : nullptr;
            if (!controller || controller->incubatingObjectCount() == 0) {
                m_incubationHurry->stop();
                return;
            }
            // Scale incubation slice to the display refresh rate so hovering or searching
            // does not blow through a 144Hz (6.9ms) or 240Hz (4.16ms) frame budget.
            int budgetMs = 6;
            if (const auto* win = qobject_cast<QWindow*>(m_incubationWindow)) {
                if (const QScreen* screen = win->screen()) {
                    const qreal hz = screen->refreshRate();
                    if (hz >= 140.0)
                        budgetMs = 3;
                    else if (hz >= 90.0)
                        budgetMs = 4;
                }
            }
            controller->incubateFor(budgetMs);
        });
    }
    m_incubationHurry->start();
}

QString SettingsEditor::opusFolderMenuCommand(bool middle) const
{
    // {sourcepath}: the folder shown; for This PC, a collection or an FTP
    // site no folder of the disk, and the menu has nothing for "here" (as the
    // hotkey's there). Not {sourcepath$}, as before (GitHub #416): with that
    // Opus ran nothing there. |noterm: "D:" for a drive, not "D:\", whose \"
    // would read as a quote.
    const QString stub = scoop::stablePath(QCoreApplication::applicationDirPath() + u"/WinShunSearch.exe"_s); // Scoop: via "current"
    return u"\"%1\" %2 \"{sourcepath|noterm}\""_s.arg(stub, middle ? u"--folder-menu-middle"_s : u"--folder-menu"_s);
}

void SettingsEditor::openOpusPreferences() const
{
    filemanager::openOpusPreferences();
}

namespace {

// Win顺's command for Directory Opus (either click's): of this copy, or of another one.
bool isFolderMenuCommand(const QString& command)
{
    return command.contains(u"WinShunSearch.exe\" --folder-menu"_s, Qt::CaseInsensitive);
}

using pathtext::OpusClick;

} // namespace

namespace {

struct OpusProbeResult {
    QString state;
    QString taken;
    bool running = false;
};

OpusProbeResult probeOpusFolderMenu(const QString& leftCmd, const QString& middleCmd)
{
    OpusProbeResult out {u"manual"_s, {}, false};
    if (const std::wstring file = filemanager::opusPrefsFile(); !file.empty()) {
        QFile prefs(QString::fromStdWString(file));
        const QByteArray text = prefs.open(QIODevice::ReadOnly) ? prefs.readAll() : QByteArray();
        const pathtext::OpusBlankClick click = pathtext::opusBlankClick(text);
        if (!click.hasPlace) {
            out.state = u"manual"_s;
        } else if (click.enabled && isFolderMenuCommand(click.command)) {
            const pathtext::OpusBlankClick middle = pathtext::opusBlankClick(text, OpusClick::Middle);
            const bool current = click.command.compare(leftCmd, Qt::CaseInsensitive) == 0
                && middle.enabled && middle.command.compare(middleCmd, Qt::CaseInsensitive) == 0
                && pathtext::opusSingleMiddleClick(text);
            out.state = current ? u"on"_s : u"stale"_s;
        } else if (click.enabled && !click.command.trimmed().isEmpty()) {
            out.state = u"taken"_s;
            out.taken = click.command;
        } else {
            out.state = u"off"_s;
        }
    }
    out.running = filemanager::opusRunning();
    return out;
}

} // namespace

void SettingsEditor::applyOpusFolderMenu(const QString& state, const QString& taken, bool running)
{
    if (m_opusFolderMenu == u"busy")
        return;
    if (state == m_opusFolderMenu && taken == m_opusFolderMenuTaken && running == m_opusRunning)
        return;
    if (!m_opusFolderMenu.isEmpty() && state != m_opusFolderMenu)
        m_opusFolderMenuProblem.clear(); // changed since (in Opus, say): the problem was the last try's
    m_opusFolderMenu = state;
    m_opusFolderMenuTaken = taken;
    m_opusRunning = running;
    emit opusFolderMenuChanged();
}

void SettingsEditor::refreshOpusFolderMenu()
{
    if (m_opusFolderMenu == u"busy")
        return;
    const OpusProbeResult res = probeOpusFolderMenu(opusFolderMenuCommand(), opusFolderMenuCommand(true));
    applyOpusFolderMenu(res.state, res.taken, res.running);
}

void SettingsEditor::setOpusFolderMenu(bool on)
{
    if (m_opusFolderMenu == u"busy")
        return;
    m_opusFolderMenu = u"busy"_s;
    m_opusFolderMenuProblem.clear();
    emit opusFolderMenuChanged();
    // What Opus had for each click before Win顺 put its own there: kept
    // while Win顺's are there, back as they go.
    struct Before {
        QString leftDouble;
        QString middle;
        bool singleMiddle = false;
    };
    const std::array<QString, 2> commands {opusFolderMenuCommand(), opusFolderMenuCommand(true)};
    const QString backup = QDir(Settings::dataDir()).filePath(u"opus-prefs.oxc.bak"_s);
    std::thread([guard = QPointer(this), on, commands, backup,
                    before = Before {m_settings.folderMenuOpusBefore, m_settings.folderMenuOpusMiddleBefore,
                        m_settings.folderMenuOpusSingleMiddleBefore}]() mutable {
        bool understood = true;
        const bool restarts = filemanager::opusRunning();
        const filemanager::PrefsEdit result = filemanager::editOpusPrefs(
            [&](const QByteArray& prefs) -> std::optional<QByteArray> {
                QByteArray changed = prefs;
                bool middleWasOurs = false;
                for (const OpusClick click : {OpusClick::LeftDouble, OpusClick::Middle}) {
                    const bool middle = click == OpusClick::Middle;
                    QString& was = middle ? before.middle : before.leftDouble;
                    const pathtext::OpusBlankClick now = pathtext::opusBlankClick(changed, click);
                    const bool ours = isFolderMenuCommand(now.command);
                    if (middle)
                        middleWasOurs = ours;
                    if (!on && !ours)
                        continue; // the user's own by now: it stays
                    if (on && !ours)
                        was = QString::fromUtf8(now.element);
                    changed = pathtext::withOpusBlankClick(changed,
                        on ? pathtext::opusBlankClickEvent(commands[middle], click) : was.toUtf8(), click); // "": taken away
                    if (changed.isEmpty())
                        break;
                }
                if (!changed.isEmpty() && on) {
                    if (!middleWasOurs)
                        before.singleMiddle = pathtext::opusSingleMiddleClick(prefs);
                    changed = pathtext::withOpusSingleMiddleClick(changed, true);
                } else if (!changed.isEmpty() && middleWasOurs) {
                    changed = pathtext::withOpusSingleMiddleClick(changed, before.singleMiddle);
                }
                if (changed.isEmpty()) {
                    understood = false;
                    return std::nullopt;
                }
                if (changed == prefs)
                    return std::nullopt; // as it is to be already
                if (!QFile::exists(backup)) { // the file as it was before Win顺 first changed it
                    QSaveFile copy(backup);
                    if (copy.open(QIODevice::WriteOnly) && copy.write(prefs) == prefs.size())
                        copy.commit();
                }
                return changed;
            });
        QMetaObject::invokeMethod(qApp, [guard, on, result, understood, restarts, before] {
            if (!guard)
                return;
            guard->m_opusFolderMenu.clear(); // no longer busy
            if (result == filemanager::PrefsEdit::OpusStayed)
                guard->m_opusFolderMenuProblem = tr("Opus 没有关闭（也许有复制之类的任务还在进行），稍后再试");
            else if (result == filemanager::PrefsEdit::Failed)
                guard->m_opusFolderMenuProblem = tr("改不了 Opus 的设置文件，请照下面的步骤在 Opus 里设一次");
            else if (!understood)
                guard->m_opusFolderMenuProblem = tr("认不出 Opus 的设置文件，请照下面的步骤在 Opus 里设一次");
            if (result == filemanager::PrefsEdit::Done && understood) {
                Settings& s = guard->m_settings;
                const Before kept = on ? before : Before {};
                if (s.folderMenuOpusBefore != kept.leftDouble || s.folderMenuOpusMiddleBefore != kept.middle
                    || s.folderMenuOpusSingleMiddleBefore != kept.singleMiddle) {
                    s.folderMenuOpusBefore = kept.leftDouble;
                    s.folderMenuOpusMiddleBefore = kept.middle;
                    s.folderMenuOpusSingleMiddleBefore = kept.singleMiddle;
                    guard->commit();
                }
            }
            guard->refreshOpusFolderMenu();
            emit guard->opusFolderMenuChanged(); // the problem, though the state may be as it was
            if (restarts && result != filemanager::PrefsEdit::OpusStayed)
                emit guard->opusRestarted();
        });
    }).detach();
}

void SettingsEditor::setDialogAutoJump(bool on)
{
    if (m_settings.dialogAutoJump == on)
        return;
    m_settings.dialogAutoJump = on;
    m_settings.dialogAutoJumpAsked = true; // chosen here: not asked under the bar
    commit();
}

void SettingsEditor::setDialogAutoJumpWhen(const QString& when)
{
    if (m_settings.dialogAutoJumpWhen == when || (when != u"open" && when != u"back"))
        return;
    m_settings.dialogAutoJumpWhen = when;
    commit();
}

void SettingsEditor::removeDialogBarExcludedApp(int index)
{
    if (index < 0 || index >= m_settings.dialogBarExcludedApps.size())
        return;
    m_settings.dialogBarExcludedApps.removeAt(index);
    commit();
}

void SettingsEditor::setHistoryCount(int count)
{
    if (m_historyCount == count)
        return;
    m_historyCount = count;
    emit historyCountChanged();
}

void SettingsEditor::setLauncherWidthSet(bool set)
{
    if (m_launcherWidthSet == set)
        return;
    m_launcherWidthSet = set;
    emit launcherWidthSetChanged();
}

void SettingsEditor::setExplorerMenu(bool on)
{
    if (m_settings.explorerMenu == on)
        return;
    m_settings.explorerMenu = on;
    commit();
}

void SettingsEditor::setExplorerPinPicture(bool on)
{
    if (m_settings.explorerPinPicture == on)
        return;
    m_settings.explorerPinPicture = on;
    commit();
}

void SettingsEditor::setExplorerHangPicture(bool on)
{
    if (m_settings.explorerHangPicture == on)
        return;
    m_settings.explorerHangPicture = on;
    commit();
}

void SettingsEditor::setUriProtocol(bool on)
{
    if (m_settings.uriProtocol == on)
        return;
    m_settings.uriProtocol = on;
    commit();
}

void SettingsEditor::setExplorerTyping(bool on)
{
    if (m_settings.explorerTyping == on)
        return;
    m_settings.explorerTyping = on;
    commit();
}

void SettingsEditor::setExplorerTypingFrame(bool on)
{
    if (m_settings.explorerTypingFrame == on)
        return;
    m_settings.explorerTypingFrame = on;
    commit();
}

void SettingsEditor::setDesktopTyping(bool on)
{
    if (m_settings.desktopTyping == on)
        return;
    m_settings.desktopTyping = on;
    commit();
}

void SettingsEditor::setSpacePreview(bool on)
{
    if (m_settings.spacePreview == on)
        return;
    m_settings.spacePreview = on;
    commit();
}

void SettingsEditor::setSpacePreviewFolders(bool on)
{
    if (m_settings.spacePreviewFolders == on)
        return;
    m_settings.spacePreviewFolders = on;
    commit();
}

bool SettingsEditor::addSpacePreviewSkipTypes(const QString& text)
{
    if (!addExtensions(m_settings.spacePreviewSkipTypes, text))
        return false;
    commit();
    return true;
}

void SettingsEditor::removeSpacePreviewSkipType(int index)
{
    if (index < 0 || index >= m_settings.spacePreviewSkipTypes.size())
        return;
    m_settings.spacePreviewSkipTypes.removeAt(index);
    commit();
}

void SettingsEditor::setOpusTyping(bool on)
{
    if (m_settings.opusTyping == on)
        return;
    m_settings.opusTyping = on;
    commit();
}

void SettingsEditor::setOneCommanderTyping(bool on)
{
    if (m_settings.oneCommanderTyping == on)
        return;
    m_settings.oneCommanderTyping = on;
    commit();
}

void SettingsEditor::setArkeTyping(bool on)
{
    if (m_settings.arkeTyping == on)
        return;
    m_settings.arkeTyping = on;
    commit();
}

void SettingsEditor::setEverythingCompat(bool on)
{
    if (m_settings.everythingCompat == on)
        return;
    m_settings.everythingCompat = on;
    commit();
}

void SettingsEditor::setOpusTypingScope(const QString& scope)
{
    if (m_settings.opusTypingScope == scope || (scope != u"folder" && scope != u"all"))
        return;
    m_settings.opusTypingScope = scope;
    commit();
}

void SettingsEditor::setFolderTyping(const QString& how)
{
    if (m_settings.folderTyping == how || (how != u"first" && how != u"only" && how != u"level"))
        return;
    m_settings.folderTyping = how;
    commit();
}

void SettingsEditor::setFolderMenu(bool on)
{
    if (folderMenu() == on)
        return;
    m_settings.folderMenu = on ? QStringLiteral("auto") : QStringLiteral("off"); // "on" only by hand, in the file
    commit();
}

void SettingsEditor::setFolderMenuExplorer(bool on)
{
    if (m_settings.folderMenuExplorer == on || (!on && !m_settings.folderMenuDesktop && !arkePlace()))
        return; // the last one on stays on (#196)
    m_settings.folderMenuExplorer = on;
    commit();
}

void SettingsEditor::setFolderMenuDouble(bool on)
{
    if (m_settings.folderMenuDouble == on || (!on && !m_settings.folderMenuMiddle))
        return; // the last one on stays on (#196)
    m_settings.folderMenuDouble = on;
    commit();
}

void SettingsEditor::setFolderMenuMiddle(bool on)
{
    if (m_settings.folderMenuMiddle == on || (!on && !m_settings.folderMenuDouble))
        return; // the last one on stays on (#196)
    m_settings.folderMenuMiddle = on;
    commit();
}

void SettingsEditor::setFolderMenuDesktop(bool on)
{
    if (m_settings.folderMenuDesktop == on || (!on && !m_settings.folderMenuExplorer && !arkePlace()))
        return; // the last one on stays on (#196)
    m_settings.folderMenuDesktop = on;
    commit();
}

void SettingsEditor::setFolderMenuArke(bool on)
{
    if (m_settings.folderMenuArke == on || (!on && !m_settings.folderMenuExplorer && !m_settings.folderMenuDesktop))
        return; // the last one on stays on (#196)
    m_settings.folderMenuArke = on;
    commit();
}

bool SettingsEditor::arkePlace() const
{
    return m_settings.folderMenuArke && m_fileManagers.contains(u"arke"_s);
}

// The menu lists at least one group (GitHub #51): the last one on stays on,
// and its switch, which only follows `checked`, stays where it is.
void SettingsEditor::setFolderMenuFavorites(bool on)
{
    if (m_settings.folderMenuFavorites == on || (!on && !m_settings.folderMenuRecent && !m_settings.folderMenuWindows))
        return;
    m_settings.folderMenuFavorites = on;
    commit();
}

void SettingsEditor::setDropPie(bool on)
{
    if (m_settings.dropPie == on)
        return;
    m_settings.dropPie = on;
    commit();
}

void SettingsEditor::setDropPieHotkey(const QString& hotkey)
{
    const QString value = hotkey.trimmed();
    if (m_settings.dropPieHotkey == value)
        return;
    m_settings.dropPieHotkey = value;
    commit();
}

void SettingsEditor::setDropPieHotkeyError(const QString& error)
{
    if (m_dropPieHotkeyError == error)
        return;
    m_dropPieHotkeyError = error;
    emit hotkeyErrorChanged();
}

void SettingsEditor::setFolderMenuRecent(bool on)
{
    if (m_settings.folderMenuRecent == on || (!on && !m_settings.folderMenuFavorites && !m_settings.folderMenuWindows))
        return;
    m_settings.folderMenuRecent = on;
    commit();
}

void SettingsEditor::setFolderMenuWindows(bool on)
{
    if (m_settings.folderMenuWindows == on || (!on && !m_settings.folderMenuFavorites && !m_settings.folderMenuRecent))
        return;
    m_settings.folderMenuWindows = on;
    commit();
}

namespace {
bool updateFavoriteKind(Settings& settings, bool Settings::* field, bool on)
{
    if (settings.*field == on)
        return false;
    const int enabledCount = int(settings.folderMenuFavoriteFolders) + int(settings.folderMenuFavoriteFiles)
        + int(settings.folderMenuFavoriteApps) + int(settings.folderMenuFavoritePlaces)
        + int(settings.folderMenuFavoriteCommands);
    if (!on && enabledCount <= 1)
        return false; // at least one kind stays on
    settings.*field = on;
    return true;
}
} // namespace

void SettingsEditor::setFolderMenuFavoriteFolders(bool on)
{
    if (updateFavoriteKind(m_settings, &Settings::folderMenuFavoriteFolders, on))
        commit();
}

void SettingsEditor::setFolderMenuFavoriteFiles(bool on)
{
    if (updateFavoriteKind(m_settings, &Settings::folderMenuFavoriteFiles, on))
        commit();
}

void SettingsEditor::setFolderMenuFavoriteApps(bool on)
{
    if (updateFavoriteKind(m_settings, &Settings::folderMenuFavoriteApps, on))
        commit();
}

void SettingsEditor::setFolderMenuFavoritePlaces(bool on)
{
    if (updateFavoriteKind(m_settings, &Settings::folderMenuFavoritePlaces, on))
        commit();
}

void SettingsEditor::setFolderMenuFavoriteCommands(bool on)
{
    if (updateFavoriteKind(m_settings, &Settings::folderMenuFavoriteCommands, on))
        commit();
}

void SettingsEditor::setFolderMenuFavoritesInline(int count)
{
    count = Settings::clampFolderMenuInline(count);
    if (m_settings.folderMenuFavoritesInline == count)
        return;
    m_settings.folderMenuFavoritesInline = count;
    commit();
}

void SettingsEditor::setFolderMenuRecentInline(int count)
{
    count = Settings::clampFolderMenuInline(count);
    if (m_settings.folderMenuRecentInline == count)
        return;
    m_settings.folderMenuRecentInline = count;
    commit();
}

void SettingsEditor::setFolderMenuWindowsInline(int count)
{
    count = Settings::clampFolderMenuInline(count);
    if (m_settings.folderMenuWindowsInline == count)
        return;
    m_settings.folderMenuWindowsInline = count;
    commit();
}

void SettingsEditor::setFolderMenuItemSearch(bool on)
{
    if (m_settings.folderMenuItemSearch == on)
        return;
    m_settings.folderMenuItemSearch = on;
    commit();
}

void SettingsEditor::setFolderMenuItemCopyPath(bool on)
{
    if (m_settings.folderMenuItemCopyPath == on)
        return;
    m_settings.folderMenuItemCopyPath = on;
    commit();
}

void SettingsEditor::setFolderMenuItemCmd(bool on)
{
    if (m_settings.folderMenuItemCmd == on)
        return;
    m_settings.folderMenuItemCmd = on;
    commit();
}

void SettingsEditor::setFolderMenuItemPowerShell(bool on)
{
    if (m_settings.folderMenuItemPowerShell == on)
        return;
    m_settings.folderMenuItemPowerShell = on;
    commit();
}

void SettingsEditor::setFolderMenuItemFavorite(bool on)
{
    if (m_settings.folderMenuItemFavorite == on)
        return;
    m_settings.folderMenuItemFavorite = on;
    commit();
}

void SettingsEditor::setFolderMenuItemSettings(bool on)
{
    if (m_settings.folderMenuItemSettings == on)
        return;
    m_settings.folderMenuItemSettings = on;
    commit();
}

void SettingsEditor::setFolderMenuFiles(bool on)
{
    if (m_settings.folderMenuFiles == on)
        return;
    m_settings.folderMenuFiles = on;
    commit();
}

void SettingsEditor::setFolderMenuHotkey(const QString& hotkey)
{
    const QString value = hotkey.trimmed();
    if (m_settings.folderMenuHotkey == value)
        return;
    m_settings.folderMenuHotkey = value;
    commit(); // the app registers it and says whether that worked (setFolderMenuHotkeyError)
}

void SettingsEditor::setFolderMenuHotkeyError(const QString& error)
{
    if (m_folderMenuHotkeyError == error)
        return;
    m_folderMenuHotkeyError = error;
    emit hotkeyErrorChanged();
}

void SettingsEditor::setPastePlainHotkey(const QString& hotkey)
{
    const QString value = hotkey.trimmed();
    if (m_settings.pastePlainHotkey == value)
        return;
    m_settings.pastePlainHotkey = value;
    commit(); // the app registers it and says whether that worked (setPastePlainHotkeyError)
}

void SettingsEditor::setPastePlainHotkeyError(const QString& error)
{
    if (m_pastePlainHotkeyError == error)
        return;
    m_pastePlainHotkeyError = error;
    emit hotkeyErrorChanged();
}

void SettingsEditor::setPasteFileEnabled(bool on)
{
    if (m_settings.pasteFileEnabled == on)
        return;
    m_settings.pasteFileEnabled = on;
    commit(); // the app adds or takes away the menu's verb and Ctrl+V (App::applyPasteFile)
}

// One of the two ways to it stays on (Settings::load does the same).
void SettingsEditor::setPasteFileCtrlV(bool on)
{
    if (m_settings.pasteFileCtrlV == on || (!on && !m_settings.pasteFileMenu))
        return;
    m_settings.pasteFileCtrlV = on;
    commit();
}

void SettingsEditor::setPasteFileMenu(bool on)
{
    if (m_settings.pasteFileMenu == on || (!on && !m_settings.pasteFileCtrlV))
        return;
    m_settings.pasteFileMenu = on;
    commit();
}

QString SettingsEditor::saveCaptureKeyword(const QString& keyword)
{
    const QString word = keyword.trimmed();
    if (word.isEmpty())
        return tr("请填写关键词");
    if (!isValidWebKeyword(word))
        return tr("关键词里不能有空格或引号");
    const KeywordClaim claim = keywordClaim(word, m_settings.webShortcutsInUse(), -1, {},
        [this](const QString& keyword) { return m_favorites->keywordOwner(keyword); });
    if (claim.by == KeywordClaim::By::WebShortcut)
        return tr("关键词“%1”已经给了网页搜索“%2”").arg(word, claim.owner);
    if (claim.by == KeywordClaim::By::Favorite)
        return tr("关键词“%1”已经给了收藏“%2”").arg(word, claim.owner);
    if (m_settings.captureKeyword == word)
        return {};
    m_settings.captureKeyword = word;
    commit(); // the launcher and the plugins' keywords (App::applyScreenshots)
    return {};
}

void SettingsEditor::setScreenshotPlugin(bool installed, bool on, const QStringList& hotkeys)
{
    if (m_screenshotInstalled == installed && m_screenshotHistory == on && m_screenshotHotkeys == hotkeys)
        return;
    const bool historyChanged = m_screenshotHistory != on;
    m_screenshotInstalled = installed;
    m_screenshotHistory = on;
    m_screenshotHotkeys = hotkeys;
    emit screenshotPluginChanged();
    if (historyChanged)
        emit trayActionsChanged();
}

QString SettingsEditor::captureKeywordTaken(const QString& keyword) const
{
    if (!m_screenshotHistory || m_settings.captureKeyword.compare(keyword.trimmed(), Qt::CaseInsensitive) != 0)
        return {};
    return tr("关键词“%1”已经给了截图历史（剪贴板页上可以改）").arg(m_settings.captureKeyword);
}

void SettingsEditor::setAutoUpdate(bool on)
{
    if (m_settings.autoUpdate == on)
        return;
    m_settings.autoUpdate = on;
    commit();
}

void SettingsEditor::setUpdateNotify(bool on)
{
    if (m_settings.updateNotify == on)
        return;
    m_settings.updateNotify = on;
    commit();
}

void SettingsEditor::setPluginAutoUpdate(bool on)
{
    if (m_settings.pluginAutoUpdate == on)
        return;
    m_settings.pluginAutoUpdate = on;
    commit();
}

void SettingsEditor::setUsageReport(bool on)
{
    if (m_settings.usageReport == on)
        return;
    m_settings.usageReport = on;
    commit();
}

void SettingsEditor::setSettingsSync(bool on)
{
    if (m_settings.settingsSync == on)
        return;
    m_settings.settingsSync = on;
    commit();
}

void SettingsEditor::setSettingsSyncFavorites(bool on)
{
    if (m_settings.settingsSyncFavorites == on)
        return;
    m_settings.settingsSyncFavorites = on;
    commit();
}

void SettingsEditor::setClipboard(bool on)
{
    if (m_settings.clipboard == on)
        return;
    m_settings.clipboard = on;
    commit();
}

void SettingsEditor::setClipboardWinV(bool on)
{
    if (m_settings.clipboardWinV == on)
        return;
    m_settings.clipboardWinV = on;
    commit();
}

void SettingsEditor::setWinVState(const QString& state, bool canRestartExplorer)
{
    if (m_winVState == state && m_canRestartExplorer == canRestartExplorer)
        return;
    m_winVState = state;
    m_canRestartExplorer = canRestartExplorer;
    emit winVStateChanged();
}

void SettingsEditor::setTaskbarWinS(bool on)
{
    if (m_settings.taskbarWinS == on)
        return;
    m_settings.taskbarWinS = on;
    commit();
}

void SettingsEditor::setTaskbarStartTyping(bool on)
{
    if (m_settings.taskbarStartTyping == on)
        return;
    m_settings.taskbarStartTyping = on;
    commit();
}

void SettingsEditor::setTaskbarSearchBox(bool on)
{
    if (m_settings.taskbarSearchBox == on)
        return;
    m_settings.taskbarSearchBox = on;
    commit();
}

void SettingsEditor::setTaskbarSearchBoxStyle(const QString& style)
{
    if (m_settings.taskbarSearchBoxStyle == style || (style != u"box" && style != u"label" && style != u"icon"))
        return;
    m_settings.taskbarSearchBoxStyle = style;
    commit();
}

void SettingsEditor::setTaskbarSearchBoxSide(const QString& side)
{
    if (m_settings.taskbarSearchBoxSide == side || (side != u"auto" && side != u"tray"))
        return;
    m_settings.taskbarSearchBoxSide = side;
    commit();
}

QVariantList SettingsEditor::trayActionsFor(const QString& current) const
{
    QVariantList actions {
        QVariantMap {{u"value"_s, trayaction::kLauncher.toString()}, {u"text"_s, tr("打开搜索框")}},
        QVariantMap {{u"value"_s, trayaction::kPanel.toString()}, {u"text"_s, tr("打开完整搜索面板")}},
        QVariantMap {{u"value"_s, trayaction::kClipboard.toString()}, {u"text"_s, tr("打开剪贴板")}},
        QVariantMap {{u"value"_s, trayaction::kSettings.toString()}, {u"text"_s, tr("打开设置")}},
    };
    if (m_screenshotHistory)
        actions.append(QVariantMap {{u"value"_s, trayaction::kScreenshots.toString()}, {u"text"_s, tr("打开截图历史")}});
    actions.append(QVariantMap {{u"value"_s, trayaction::kPauseClipboard.toString()}, {u"text"_s, tr("暂停 / 恢复记录剪贴板")}});
    actions.append(m_doubleTapPluginActions);
    actions.append(QVariantMap {{u"value"_s, trayaction::kNone.toString()}, {u"text"_s, tr("无操作")}});
    if (std::ranges::none_of(actions, [&](const QVariant& item) {
            return item.toMap().value(u"value"_s).toString() == current;
        })) {
        if (current == trayaction::kScreenshots) {
            actions.append(QVariantMap {{u"value"_s, current}, {u"text"_s, tr("暂不可用：打开截图历史")}});
        } else {
            const auto plugin = doubletap::decode(current);
            actions.append(QVariantMap {{u"value"_s, current},
                {u"text"_s, tr("暂不可用：%1 · %2").arg(plugin.plugin, plugin.key)}});
        }
    }
    return actions;
}

QVariantList SettingsEditor::trayLeftActions() const
{
    return trayActionsFor(m_settings.trayLeftAction);
}

QVariantList SettingsEditor::trayMiddleActions() const
{
    return trayActionsFor(m_settings.trayMiddleAction);
}

void SettingsEditor::setTrayLeftAction(const QString& action)
{
    if (action == m_settings.trayLeftAction || !trayaction::valid(action))
        return;
    const QVariantList available = trayLeftActions();
    if (std::ranges::none_of(available, [&](const QVariant& item) {
            return item.toMap().value(u"value"_s).toString() == action;
        }))
        return;
    m_settings.trayLeftAction = action;
    commit();
    emit trayActionsChanged();
}

void SettingsEditor::setTrayMiddleAction(const QString& action)
{
    if (action == m_settings.trayMiddleAction || !trayaction::valid(action))
        return;
    const QVariantList available = trayMiddleActions();
    if (std::ranges::none_of(available, [&](const QVariant& item) {
            return item.toMap().value(u"value"_s).toString() == action;
        }))
        return;
    m_settings.trayMiddleAction = action;
    commit();
    emit trayActionsChanged();
}

bool SettingsEditor::searchBoxSupported() const
{
    return taskbar::SearchBox::supported();
}

void SettingsEditor::setSearchBoxShown(const QString& hidden)
{
    if (m_searchBoxHidden == hidden)
        return;
    m_searchBoxHidden = hidden;
    emit searchBoxShownChanged();
}

void SettingsEditor::setSearchBoxForm(const QString& form)
{
    if (m_searchBoxForm == form)
        return;
    m_searchBoxForm = form;
    emit searchBoxFormChanged();
}

void SettingsEditor::setClassicTaskbar(bool classic)
{
    if (m_classicTaskbar == classic)
        return;
    m_classicTaskbar = classic;
    refreshTaskbarState(); // Windows' search, as that taskbar has it
}

void SettingsEditor::setWinSState(const QString& state, bool canRestartExplorer)
{
    if (m_canRestartExplorer != canRestartExplorer) {
        m_canRestartExplorer = canRestartExplorer;
        emit winVStateChanged(); // canRestartExplorer's
    }
    if (m_winSState == state)
        return;
    m_winSState = state;
    emit winSStateChanged();
}

namespace {

std::wstring taskbarButton()
{
    return QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + u"/WinShunSearch.exe").toStdWString();
}

} // namespace

void SettingsEditor::applyTaskbarState(bool pinned, bool shown, bool inSettings, bool canChooseSide)
{
    if (pinned == m_taskbarButtonPinned && shown == m_windowsSearchShown
        && inSettings == m_windowsTaskbarSearchInSettings && canChooseSide == m_searchBoxCanChooseSide)
        return;
    m_taskbarButtonPinned = pinned;
    m_windowsSearchShown = shown;
    m_windowsTaskbarSearchInSettings = inSettings;
    m_searchBoxCanChooseSide = canChooseSide;
    emit taskbarStateChanged();
}

void SettingsEditor::refreshTaskbarState()
{
    applyTaskbarState(taskbar::buttonPinned(taskbarButton()), taskbar::windowsSearchShown(),
        taskbar::windowsSearchInSettings(), taskbar::isWindows11() || taskbar::classicIconsCentred());
}

bool SettingsEditor::pinTaskbarButton()
{
    const std::wstring button = taskbarButton();
    if (!QFileInfo::exists(QString::fromStdWString(button)))
        return false;
    // Windows asks only for a program in the Start menu: the installer's
    // shortcut, else one made now.
    const std::wstring shortcut = taskbar::buttonShortcut(button, tr("Win顺 搜索").toStdWString());
    if (shortcut.empty())
        return false;
    // Through Explorer, with the user's rights: that program goes on the
    // taskbar, so it asks for itself (and Win顺, elevated, could not).
    shell::run(u'"' + QString::fromStdWString(button) + u"\" --pin \""_s + QString::fromStdWString(shortcut) + u'"');
    return true;
}

bool SettingsEditor::showTaskbarButton()
{
    const std::wstring button = taskbarButton();
    if (!QFileInfo::exists(QString::fromStdWString(button)))
        return false;
    const std::wstring shortcut = taskbar::buttonShortcut(button, tr("Win顺 搜索").toStdWString());
    if (shortcut.empty())
        return false;
    shell::revealInExplorer(QString::fromStdWString(shortcut)); // its menu pins it
    return true;
}

void SettingsEditor::setClipboardHotkey(const QString& hotkey)
{
    if (m_settings.clipboardHotkey == hotkey)
        return;
    m_settings.clipboardHotkey = hotkey;
    commit();
}

void SettingsEditor::setClipboardHotkeyError(const QString& error)
{
    if (m_clipboardHotkeyError == error)
        return;
    m_clipboardHotkeyError = error;
    emit hotkeyErrorChanged();
}

void SettingsEditor::setClipboardMaxItems(int items)
{
    if (m_settings.clipboardMaxItems == items || items < 0 || (items > 0 && items < 10))
        return;
    m_settings.clipboardMaxItems = items;
    commit();
}

void SettingsEditor::setClipboardMaxDays(int days)
{
    if (days < 0)
        return;
    days = std::clamp(days, 0, 3650);
    if (m_settings.clipboardMaxDays == days)
        return;
    m_settings.clipboardMaxDays = days;
    commit();
}

void SettingsEditor::setClipboardMissingFiles(const QString& mode)
{
    if (m_settings.clipboardMissingFiles == mode || (mode != u"keep" && mode != u"hide" && mode != u"clean"))
        return;
    m_settings.clipboardMissingFiles = mode;
    commit();
}

void SettingsEditor::setClipboardClickAction(const QString& action)
{
    if (m_settings.clipboardClickAction == action
        || (action != u"none" && action != u"select" && action != u"copy" && action != u"paste"))
        return;
    m_settings.clipboardClickAction = action;
    commit();
}

void SettingsEditor::setClipboardPlainByDefault(bool on)
{
    if (m_settings.clipboardPlainByDefault == on)
        return;
    m_settings.clipboardPlainByDefault = on;
    commit();
}

void SettingsEditor::setClipboardTypeTextPaste(bool on)
{
    if (m_settings.clipboardTypeTextPaste == on)
        return;
    m_settings.clipboardTypeTextPaste = on;
    commit();
}

void SettingsEditor::setClipboardKeepPinned(bool on)
{
    if (m_settings.clipboardKeepPinned == on)
        return;
    m_settings.clipboardKeepPinned = on;
    commit();
}

void SettingsEditor::setClipboardKeepPlace(bool on)
{
    if (m_settings.clipboardKeepPlace == on)
        return;
    m_settings.clipboardKeepPlace = on;
    commit();
}

void SettingsEditor::setClipboardDuplicates(bool on)
{
    if (m_settings.clipboardDuplicates == on)
        return;
    m_settings.clipboardDuplicates = on;
    commit();
}

void SettingsEditor::setClipboardPreviewRestore(bool on)
{
    if (m_settings.clipboardPreviewRestore == on)
        return;
    m_settings.clipboardPreviewRestore = on;
    commit();
}

void SettingsEditor::setClipboardLinkTitles(bool on)
{
    if (m_settings.clipboardLinkTitles == on)
        return;
    m_settings.clipboardLinkTitles = on;
    commit();
}

void SettingsEditor::setClipboardMaskSecrets(bool on)
{
    if (m_settings.clipboardMaskSecrets == on)
        return;
    m_settings.clipboardMaskSecrets = on;
    commit();
}

void SettingsEditor::setClipboardOpenTab(const QString& key)
{
    const bool offered = std::ranges::any_of(m_clipboardOpenTabs, [&key](const QVariant& tab) {
        return tab.toMap().value(u"value"_s).toString() == key;
    });
    if (m_settings.clipboardOpenTab == key || !offered)
        return;
    m_settings.clipboardOpenTab = key;
    commit();
}

void SettingsEditor::setClipboardEntryHotkeys(const QVariantList& rows)
{
    if (m_clipboardEntryHotkeys == rows)
        return;
    m_clipboardEntryHotkeys = rows;
    emit clipboardEntryHotkeysChanged();
}

QVariantMap SettingsEditor::clipboardKeys() const
{
    const ClipboardKeys& keys = m_settings.clipboardKeys;
    const ClipboardKeys defaults;
    QVariantMap map;
    for (const clipkeys::ActionInfo& a : clipkeys::kActions) {
        map.insert(QString::fromLatin1(a.id), QVariantMap {
            {u"text"_s, keys.text(a.action)},
            {u"changed"_s, keys.key(a.action) != a.key},
            {u"defaultText"_s, defaults.text(a.action)},
            {u"conflict"_s, keys.has(a.action) ? clipboardKeyConflict(keys.key(a.action), false) : QString()},
        });
    }
    return map;
}

QString SettingsEditor::setClipboardKey(const QString& id, int key, int modifiers, int)
{
    const clipkeys::ActionInfo* a = clipkeys::byId(id);
    if (!a || key == 0 || key == Qt::Key_unknown || clipkeys::isModifierKey(key))
        return {};
    if (modifiers & Qt::KeypadModifier)
        return tr("请使用主键盘区的按键");
    const auto mods = Qt::KeyboardModifiers(modifiers)
        & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
    const QKeyCombination candidate = ClipboardKeys::normalized(QKeyCombination(mods, Qt::Key(key)));
    if (const auto why = m_settings.clipboardKeys.problem(a->action, candidate, m_settings.clipboardNumberKeys))
        return *why;
    if (const QString why = clipboardKeyConflict(candidate, true); !why.isEmpty())
        return why;
    if (m_settings.clipboardKeys.key(a->action) == candidate)
        return {};
    m_settings.clipboardKeys.set(a->action, candidate);
    commit();
    return {};
}

void SettingsEditor::clearClipboardKey(const QString& id)
{
    const clipkeys::ActionInfo* a = clipkeys::byId(id);
    if (!a || !m_settings.clipboardKeys.has(a->action))
        return;
    m_settings.clipboardKeys.set(a->action, {});
    commit();
}

void SettingsEditor::resetClipboardKey(const QString& id)
{
    const clipkeys::ActionInfo* a = clipkeys::byId(id);
    if (!a)
        return;
    const QKeyCombination fallback = m_settings.clipboardKeys.problem(a->action, a->key, m_settings.clipboardNumberKeys)
        ? QKeyCombination() : a->key;
    if (m_settings.clipboardKeys.key(a->action) == fallback)
        return;
    m_settings.clipboardKeys.set(a->action, fallback);
    commit();
}

void SettingsEditor::resetAllClipboardKeys()
{
    const ClipboardKeys defaults;
    if (m_settings.clipboardKeys == defaults)
        return;
    m_settings.clipboardKeys = defaults;
    commit();
}

QString SettingsEditor::clipboardKeyConflict(QKeyCombination key, bool askSystem) const
{
    key = ClipboardKeys::normalized(key);
    if (key.key() == Qt::Key_unknown)
        return {};
    if (const auto numberClash = ClipboardKeys::numberKeyConflict(key, m_settings.clipboardNumberKeys))
        return *numberClash;
    const Qt::KeyboardModifiers mods = key.keyboardModifiers();
    const bool ctrl = mods.testFlag(Qt::ControlModifier);
    const bool alt = mods.testFlag(Qt::AltModifier);
    const bool shift = mods.testFlag(Qt::ShiftModifier);
    if (key.key() >= Qt::Key_1 && key.key() <= Qt::Key_9 && !shift) {
        if ((m_settings.clipboardQuickPaste == u"ctrl" && ctrl && !alt)
            || (m_settings.clipboardQuickPaste == u"alt" && alt && !ctrl))
            return tr("和“不打开面板直接粘贴”的全局快捷键相同，按下时会先被它用掉");
    }
    const QString normal = hotkeys::normalized(ClipboardKeys::format(key));
    if (!normal.isEmpty()) {
        const std::pair<QString, QString> own[] {
            {m_settings.hotkey, tr("打开搜索框")},
            {m_settings.panelHotkey, tr("直接打开完整搜索面板")},
            {m_settings.settingsHotkey, tr("打开 Win顺 设置")},
            {m_settings.clipboardHotkey, tr("打开剪贴板")},
            {m_settings.folderMenuHotkey, tr("弹出文件夹快捷菜单")},
            {m_settings.pastePlainHotkey, tr("粘贴为纯文本")},
            {m_settings.dropPieHotkey, tr("对选中的文件弹出收藏圆盘")},
        };
        for (const auto& [hotkey, name] : own) {
            if (!hotkey.isEmpty() && hotkeys::normalized(hotkey) == normal)
                return tr("和“%1”的快捷键相同，按下时会先被它用掉").arg(name);
        }
        for (const QVariant& entry : m_clipboardEntryHotkeys) {
            const QVariantMap row = entry.toMap();
            const QString hk = row.value(u"hotkey"_s).toString();
            if (!hk.isEmpty() && hotkeys::normalized(hk) == normal)
                return tr("和剪贴板单条内容的快捷键相同，按下时会先被它用掉");
        }
    }
    // A key without Ctrl or Alt is the open panel's before any global hotkey
    // hears it (KeyRouter::heldAsHotkey), so a plugin's or another program's
    // takes only one with them first. F3 both here and as the screenshot
    // plugin's 贴图 works: the row while the panel is open, else the plugin.
    if (!ctrl && !alt)
        return {};
    if (!normal.isEmpty()) {
        for (const Settings::CommandHotkey& cmd : m_settings.commandHotkeys()) {
            if (!cmd.keys.isEmpty() && hotkeys::normalized(cmd.keys) == normal)
                return tr("和插件的全局快捷键相同，按下时会先被它用掉");
        }
        for (const QString& hk : m_screenshotHotkeys) {
            if (!hk.isEmpty() && hotkeys::normalized(hk) == normal)
                return tr("和截图插件的全局快捷键相同，按下时会先被它用掉");
        }
    }
    if (askSystem && m_hotkeyProbe) {
        if (const auto vk = ClipboardKeys::toVirtualKey(key); vk && !m_hotkeyProbe(vk->modifiers, vk->vk))
            return tr("其他程序或 Win顺 已把它设为全局快捷键，按下时这里收不到");
    }
    return {};
}

void SettingsEditor::setClipboardOpenTabs(const QVariantList& tabs)
{
    if (m_clipboardOpenTabs == tabs)
        return;
    m_clipboardOpenTabs = tabs;
    emit clipboardOpenTabsChanged();
}

void SettingsEditor::setClipboardUiSize(const QString& size)
{
    if (m_settings.clipboardUiSize == size || (size != u"follow" && !uisize::isValid(size)))
        return;
    m_settings.clipboardUiSize = size;
    commit();
}

void SettingsEditor::setClipboardPictureSize(const QString& size)
{
    if (m_settings.clipboardPictureSize == size || (size != u"small" && size != u"standard" && size != u"large"))
        return;
    m_settings.clipboardPictureSize = size;
    commit();
}

void SettingsEditor::setClipboardPasteElevated(bool on)
{
    if (m_settings.clipboardPasteElevated == on)
        return;
    m_settings.clipboardPasteElevated = on;
    commit();
}

void SettingsEditor::setTerminal(const QString& id)
{
    if (m_settings.terminal == id || id.isEmpty())
        return;
    m_settings.terminal = id;
    commit();
}

void SettingsEditor::setTerminalCommand(const QString& command)
{
    if (m_settings.terminalCommand == command.trimmed())
        return;
    m_settings.terminalCommand = command.trimmed();
    commit();
}

QVariantList SettingsEditor::terminals() const
{
    QVariantList list;
    bool chosenListed = false;
    for (const shell::TerminalChoice& t : shell::installedTerminals()) {
        list.append(QVariantMap {{u"value"_s, t.id}, {u"text"_s, t.name}});
        chosenListed = chosenListed || t.id == m_settings.terminal;
    }
    if (!chosenListed) // uninstalled since: said so, the command prompt opening meanwhile
        list.insert(list.size() - 1, QVariantMap {{u"value"_s, m_settings.terminal},
            {u"text"_s, tr("%1（没找到，现在开命令提示符）").arg(m_settings.terminal)}});
    return list;
}

void SettingsEditor::setClipboardOpenAt(const QString& at)
{
    if (m_settings.clipboardOpenAt == at || (at != u"caret" && at != u"pointer" && at != u"last"))
        return;
    m_settings.clipboardOpenAt = at;
    commit();
}

void SettingsEditor::setClipboardPauseInFullScreen(bool on)
{
    if (m_settings.clipboardPauseInFullScreen == on)
        return;
    m_settings.clipboardPauseInFullScreen = on;
    commit();
}

void SettingsEditor::setClipboardFlipAbove(bool on)
{
    if (m_settings.clipboardFlipAbove == on)
        return;
    m_settings.clipboardFlipAbove = on;
    commit();
}

void SettingsEditor::setClipboardHoldToStep(bool on)
{
    if (m_settings.clipboardHoldToStep == on)
        return;
    m_settings.clipboardHoldToStep = on;
    commit();
}

void SettingsEditor::setClipboardSearchBoxSide(const QString& side)
{
    if (m_settings.clipboardSearchBoxSide == side || (side != u"near" && side != u"far"))
        return;
    m_settings.clipboardSearchBoxSide = side;
    commit();
}

void SettingsEditor::setClipboardSearchBox(bool on)
{
    if (m_settings.clipboardSearchBox == on)
        return;
    m_settings.clipboardSearchBox = on;
    commit();
}

void SettingsEditor::setClipboardSimple(bool on)
{
    if (m_settings.clipboardSimple == on)
        return;
    m_settings.clipboardSimple = on;
    commit();
}

void SettingsEditor::setClipboardHoverPreview(bool on)
{
    if (m_settings.clipboardHoverPreview == on)
        return;
    m_settings.clipboardHoverPreview = on;
    commit();
}

void SettingsEditor::setClipboardRowButtons(bool on)
{
    if (m_settings.clipboardRowButtons == on)
        return;
    m_settings.clipboardRowButtons = on;
    commit();
}

void SettingsEditor::setClipboardImages(bool on)
{
    if (m_settings.clipboardImages == on)
        return;
    m_settings.clipboardImages = on;
    commit();
}

void SettingsEditor::setClipboardPrivateWindows(bool on)
{
    if (m_settings.clipboardPrivateWindows == on)
        return;
    m_settings.clipboardPrivateWindows = on;
    commit();
}

void SettingsEditor::setClipboardCopySound(bool on)
{
    if (m_settings.clipboardCopySound == on)
        return;
    m_settings.clipboardCopySound = on;
    commit();
    if (on)
        emit copySoundRequested();
}

void SettingsEditor::setClipboardScreenshots(const QString& mode)
{
    if (m_settings.clipboardScreenshots == mode || (mode != u"all" && mode != u"copied" && mode != u"off"))
        return;
    m_settings.clipboardScreenshots = mode;
    commit();
}

void SettingsEditor::setClipboardCount(int count)
{
    if (m_clipboardCount == count)
        return;
    m_clipboardCount = count;
    emit clipboardCountChanged();
}

QString SettingsEditor::pickClipboardImportFile()
{
    if (m_clipboardImporting)
        return {};
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString path = shell::pickFile(owner, tr("导入剪贴板历史"),
        {{tr("支持的文件"), u"*.cpq;*.db;*.txt;*.csv"_s}, {tr("CopyQ 导出的文件"), u"*.cpq"_s}, {tr("Ditto 数据库"), u"*.db"_s},
            {tr("文本"), u"*.txt"_s}, {tr("表格"), u"*.csv"_s}, {tr("所有文件"), u"*.*"_s}});
    return QDir::toNativeSeparators(path);
}

bool SettingsEditor::clipboardImportAsksSplit(const QString& path) const
{
    return clipimport::sourceOf(path) == clipimport::Source::Text;
}

QString SettingsEditor::dittoDatabase() const
{
    const QString appData = qEnvironmentVariable("APPDATA");
    if (appData.isEmpty())
        return {};
    const QString path = appData + u"/Ditto/Ditto.db"_s;
    return QFileInfo::exists(path) ? QDir::toNativeSeparators(path) : QString();
}

QString SettingsEditor::copyqData() const
{
    return copyq::dataFolder();
}

void SettingsEditor::importClipboard(const QString& path, int split)
{
    if (m_clipboardImporting || path.isEmpty())
        return;
    m_clipboardImporting = true;
    m_clipboardImportMessage = tr("正在读取…");
    emit clipboardImportChanged();
    emit clipboardImportRequested(path, split);
}

void SettingsEditor::setClipboardImportProgress(int done, int total)
{
    if (!m_clipboardImporting)
        return;
    m_clipboardImportMessage = tr("正在导入… %1 / %2").arg(done).arg(total);
    emit clipboardImportChanged();
}

void SettingsEditor::setClipboardImportDone(const clipimport::Report& report, const QString& group)
{
    using clipimport::Error;
    m_clipboardImporting = false;
    if (report.error != Error::None) {
        QString why;
        switch (report.error) {
        case Error::Missing:
            why = tr("找不到这个文件");
            break;
        case Error::TooLarge:
            why = tr("文件太大了（超过 1 GB）");
            break;
        case Error::NotDitto:
            why = tr("这不是 Ditto 的数据库，或者数据库有密码、已损坏");
            break;
        case Error::CannotCopy:
            why = tr("复制不了 Ditto 的数据库（磁盘空间不够，或被占用）");
            break;
        case Error::NotCopyQ:
            why = tr("读不出 CopyQ 的内容，文件可能已损坏");
            break;
        case Error::CopyQPassword:
            why = tr("这个导出文件设了密码；在 CopyQ 里不勾选加密，重新导出一份");
            break;
        case Error::NoHistory:
            why = tr("剪贴板历史没有打开");
            break;
        case Error::Busy:
            why = tr("上一个导入还没做完");
            break;
        default:
            why = tr("读不了这个文件");
            break;
        }
        m_clipboardImportMessage = tr("导入失败：%1").arg(why);
    } else {
        QStringList parts;
        parts.append(report.cancelled ? tr("已取消，已导入 %n 条", "", report.added) : tr("已导入 %n 条", "", report.added));
        if (report.duplicates > 0)
            parts.append(tr("跳过 %n 条重复", "", report.duplicates));
        if (report.skipped > 0)
            parts.append(tr("%n 条用不了（空的、太大或格式不支持）", "", report.skipped));
        if (report.failed > 0)
            parts.append(tr("%n 条没存上", "", report.failed));
        m_clipboardImportMessage = parts.join(tr("，"));
        if (report.added > 0)
            m_clipboardImportMessage += report.ownGroupUsed && !group.isEmpty()
                ? tr("。放在分组“%1”里，不会被自动删除").arg(group)
                : tr("。放在分组里，不会被自动删除");
        if (!report.encrypted.isEmpty())
            m_clipboardImportMessage += tr("。加密的内容没导入：%1").arg(report.encrypted.join(tr("、")));
        if (!report.unread.isEmpty())
            m_clipboardImportMessage += tr("。这些分组没读全：%1").arg(report.unread.join(tr("、")));
        if (report.stale)
            m_clipboardImportMessage += tr("。CopyQ 开着，最近几分钟的内容可能没带过来：退出 CopyQ 后再导一次，不会重复");
    }
    emit clipboardImportChanged();
}

void SettingsEditor::backUpClipboard()
{
    if (m_clipboardBackupBusy || m_clipboardImporting)
        return;
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString path = shell::pickSaveFile(owner, tr("备份剪贴板历史"),
        clipbackup::fileName(QDateTime::currentDateTime()), tr("Win顺 剪贴板备份"), u"zip"_s);
    if (path.isEmpty())
        return;
    m_clipboardBackupBusy = true;
    m_clipboardBackupMessage = tr("正在备份…");
    emit clipboardBackupChanged();
    emit clipboardBackupRequested(path);
}

QString SettingsEditor::pickClipboardBackup()
{
    if (m_clipboardBackupBusy || m_clipboardImporting)
        return {};
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    return QDir::toNativeSeparators(shell::pickFile(owner, tr("选择要还原的剪贴板备份"),
        {{tr("Win顺 剪贴板备份"), u"*.zip"_s}, {tr("所有文件"), u"*.*"_s}}));
}

void SettingsEditor::restoreClipboard(const QString& path)
{
    if (m_clipboardBackupBusy || m_clipboardImporting || path.isEmpty())
        return;
    m_clipboardBackupBusy = true;
    m_clipboardBackupMessage = tr("正在检查备份…");
    emit clipboardBackupChanged();
    emit clipboardRestoreRequested(path);
}

void SettingsEditor::setClipboardBackupDone(const QString& message, bool stays)
{
    m_clipboardBackupBusy = false;
    m_clipboardBackupStays = stays;
    m_clipboardBackupMessage = message;
    emit clipboardBackupChanged();
}

bool SettingsEditor::addClipboardExcludedApp(const QString& name)
{
    if (!addProgram(m_settings.clipboardExcludedApps, name))
        return false;
    commit();
    return true;
}

void SettingsEditor::removeClipboardExcludedApp(int index)
{
    if (index < 0 || index >= m_settings.clipboardExcludedApps.size())
        return;
    m_settings.clipboardExcludedApps.removeAt(index);
    commit();
}

bool SettingsEditor::addClipboardShiftInsertApp(const QString& name)
{
    if (!addProgram(m_settings.clipboardShiftInsertApps, name))
        return false;
    commit();
    return true;
}

void SettingsEditor::removeClipboardShiftInsertApp(int index)
{
    if (index < 0 || index >= m_settings.clipboardShiftInsertApps.size())
        return;
    m_settings.clipboardShiftInsertApps.removeAt(index);
    commit();
}

QVariantList SettingsEditor::webShortcuts() const
{
    QVariantList list;
    for (const WebShortcut& shortcut : m_settings.webShortcuts) {
        list.append(QVariantMap {
            {u"keyword"_s, shortcut.keyword},
            {u"name"_s, shortcut.name},
            {u"url"_s, shortcut.url},
            {u"home"_s, shortcut.home},
            {u"searches"_s, shortcut.searches()},
            {u"shownUrl"_s, displayWebUrl(shortcut.url)},
            {u"shownHome"_s, displayWebUrl(shortcut.homeUrl())},
            {u"homeUrl"_s, shortcut.homeUrl()},
            {u"icon"_s, shortcut.icon},
            {u"iconRef"_s, shortcut.iconRef()},
            {u"suggest"_s, shortcut.suggest},
        });
    }
    return list;
}

QVariantList SettingsEditor::fileTypes() const
{
    QVariantList list;
    for (const FileType& type : m_settings.namedFileTypes())
        list.append(QVariantMap {{u"name"_s, type.name}, {u"extensions"_s, type.extensions}, {u"keyword"_s, type.keyword},
            {u"folder"_s, type.folder}});
    return list;
}

QString SettingsEditor::setFileTypeKeyword(int index, const QString& text)
{
    if (index < -1 || index >= m_settings.fileTypes.size())
        return tr("类型已不存在");
    const auto keyword = normalizedTypeKeyword(text);
    if (!keyword)
        return tr("前缀最多 32 个字符，只能包含文字、数字、下划线和连字符");
    if (!keyword->isEmpty()) {
        if (index != -1 && *keyword == m_settings.folderKeyword)
            return tr("这个前缀已用于文件夹");
        for (qsizetype i = 0; i < m_settings.fileTypes.size(); ++i) {
            if (i != index && *keyword == m_settings.fileTypes[i].keyword)
                return tr("已有类型使用这个前缀");
        }
        if (std::ranges::any_of(m_settings.quickFilters, [&](const QuickFilter& f) { return f.keyword == *keyword; }))
            return tr("已有快捷筛选使用这个前缀");
    }
    QString& value = index == -1 ? m_settings.folderKeyword : m_settings.fileTypes[index].keyword;
    if (value != *keyword) {
        value = *keyword;
        commit();
    }
    return {};
}

QString SettingsEditor::setFileTypeFolder(int index, const QString& text)
{
    if (index < 0 || index >= m_settings.fileTypes.size())
        return tr("类型已不存在");
    const QString folder = pathtext::pathFromText(text);
    if (!text.trimmed().isEmpty() && folder.isEmpty())
        return tr("填写完整的文件夹路径，例如 H:\\__work__，留空则不限范围");
    if (m_settings.fileTypes[index].folder != folder) {
        m_settings.fileTypes[index].folder = folder;
        commit();
    }
    return {};
}

QString SettingsEditor::chooseFileTypeFolder(int index)
{
    if (index < 0 || index >= m_settings.fileTypes.size())
        return tr("类型已不存在");
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString folder = shell::pickFolder(owner, tr("选择这个文件类型的搜索范围（包含子文件夹）"));
    return folder.isEmpty() ? QString() : setFileTypeFolder(index, folder);
}

QString SettingsEditor::addFileType(const QString& name, const QString& extensions)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return tr("给类型起个名字");
    const FileTypes named = m_settings.namedFileTypes();
    if (std::ranges::any_of(named, [&](const FileType& t) { return t.name.compare(trimmed, Qt::CaseInsensitive) == 0; }))
        return tr("已有这个类型");
    const QStringList exts = Settings::fileTypeExtensions(extensions);
    if (exts.isEmpty())
        return tr("填上扩展名，例如 md, log");
    m_settings.fileTypes.append({trimmed, exts, {}});
    commit();
    return {};
}

QString SettingsEditor::renameFileType(int index, const QString& name)
{
    if (index < 0 || index >= m_settings.fileTypes.size())
        return {};
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return tr("给类型起个名字");
    const FileTypes named = m_settings.namedFileTypes();
    if (named[index].name == trimmed)
        return {};
    for (qsizetype i = 0; i < named.size(); ++i) {
        if (i != index && named[i].name.compare(trimmed, Qt::CaseInsensitive) == 0)
            return tr("已有这个类型");
    }
    m_settings.fileTypes[index].name = trimmed;
    commit();
    return {};
}

QString SettingsEditor::setFileTypeExtensions(int index, const QString& text)
{
    if (index < 0 || index >= m_settings.fileTypes.size())
        return {};
    const QStringList exts = Settings::fileTypeExtensions(text);
    if (exts.isEmpty())
        return tr("填上扩展名，例如 md, log");
    if (exts != m_settings.fileTypes[index].extensions) {
        m_settings.fileTypes[index].extensions = exts;
        commit();
    }
    return {};
}

void SettingsEditor::removeFileType(int index)
{
    if (index < 0 || index >= m_settings.fileTypes.size())
        return;
    m_settings.fileTypes.removeAt(index);
    if (index < m_settings.folderChipAt) // 文件夹 stays after the same kind
        --m_settings.folderChipAt;
    commit();
}

void SettingsEditor::moveStripChip(int from, int to)
{
    if (m_settings.moveStripChip(from, to))
        commit();
}

QVariantList SettingsEditor::quickFilters() const
{
    QVariantList filters;
    for (const QuickFilter& f : m_settings.quickFilters)
        filters.append(QVariantMap {{u"name"_s, f.name}, {u"query"_s, f.query}, {u"keyword"_s, f.keyword}, {u"sort"_s, f.sort},
            {u"problem"_s, Settings::quickFilterProblem(f.query)}});
    return filters;
}

QString SettingsEditor::addQuickFilter(const QString& name, const QString& query)
{
    const QString named = name.simplified();
    if (named.isEmpty())
        return tr("给筛选起个名字");
    if (std::ranges::any_of(m_settings.quickFilters, [&](const QuickFilter& f) { return f.name.compare(named, Qt::CaseInsensitive) == 0; }))
        return tr("已有这个名字");
    const QString text = query.trimmed();
    if (const QString problem = Settings::quickFilterProblem(text); !problem.isEmpty())
        return problem;
    m_settings.quickFilters.append({named, text, {}, {}});
    commit();
    return {};
}

QString SettingsEditor::renameQuickFilter(int index, const QString& name)
{
    if (index < 0 || index >= m_settings.quickFilters.size())
        return {};
    const QString named = name.simplified();
    if (named.isEmpty())
        return tr("给筛选起个名字");
    if (m_settings.quickFilters[index].name == named)
        return {};
    for (qsizetype i = 0; i < m_settings.quickFilters.size(); ++i) {
        if (i != index && m_settings.quickFilters[i].name.compare(named, Qt::CaseInsensitive) == 0)
            return tr("已有这个名字");
    }
    m_settings.quickFilters[index].name = named;
    commit();
    return {};
}

QString SettingsEditor::setQuickFilterQuery(int index, const QString& query)
{
    if (index < 0 || index >= m_settings.quickFilters.size())
        return {};
    const QString text = query.trimmed();
    if (const QString problem = Settings::quickFilterProblem(text); !problem.isEmpty())
        return problem;
    if (m_settings.quickFilters[index].query != text) {
        m_settings.quickFilters[index].query = text;
        commit();
    }
    return {};
}

QString SettingsEditor::setQuickFilterKeyword(int index, const QString& text)
{
    if (index < 0 || index >= m_settings.quickFilters.size())
        return {};
    const auto keyword = normalizedTypeKeyword(text);
    if (!keyword)
        return tr("前缀最多 32 个字符，只能包含文字、数字、下划线和连字符");
    if (!keyword->isEmpty()) {
        if (*keyword == m_settings.folderKeyword)
            return tr("这个前缀已用于文件夹");
        if (std::ranges::any_of(m_settings.fileTypes, [&](const FileType& t) { return t.keyword == *keyword; }))
            return tr("已有类型使用这个前缀");
        for (qsizetype i = 0; i < m_settings.quickFilters.size(); ++i) {
            if (i != index && m_settings.quickFilters[i].keyword == *keyword)
                return tr("已有快捷筛选使用这个前缀");
        }
    }
    if (m_settings.quickFilters[index].keyword != *keyword) {
        m_settings.quickFilters[index].keyword = *keyword;
        commit();
    }
    return {};
}

void SettingsEditor::showPluginPage(const QString& pluginId)
{
    if (m_window)
        QMetaObject::invokeMethod(m_window, "showPluginPage", Q_ARG(QVariant, QVariant(pluginId)));
}

void SettingsEditor::setQuickFilterSort(int index, const QString& sort)
{
    if (index < 0 || index >= m_settings.quickFilters.size() || (!sort.isEmpty() && !isSortName(sort)))
        return;
    if (m_settings.quickFilters[index].sort != sort) {
        m_settings.quickFilters[index].sort = sort;
        commit();
    }
}

void SettingsEditor::removeQuickFilter(int index)
{
    if (index < 0 || index >= m_settings.quickFilters.size())
        return;
    m_settings.quickFilters.removeAt(index);
    commit();
}

void SettingsEditor::moveQuickFilter(int index, int delta)
{
    const qsizetype to = index + delta;
    if (index < 0 || index >= m_settings.quickFilters.size() || to < 0 || to >= m_settings.quickFilters.size())
        return;
    m_settings.quickFilters.move(index, to);
    commit();
}

void SettingsEditor::resetFileTypes()
{
    m_settings.fileTypes = Settings::defaultFileTypes();
    m_settings.folderKeyword = Settings{}.folderKeyword;
    m_settings.folderChipAt = Settings{}.folderChipAt;
    commit();
}

QString SettingsEditor::webIconUrl(const QString& homeUrl, bool dark) const
{
    return FileIconProvider::webIconUrl(homeUrl, dark);
}

namespace {

// The pictures no shortcut uses any more go; `picked` is one a form still has.
void pruneWebIcons(const WebShortcuts& shortcuts, const QString& picked)
{
    QStringList inUse {picked};
    for (const WebShortcut& shortcut : shortcuts)
        inUse.append(shortcut.icon);
    siteicons::pruneCustom(inUse);
}

constexpr qsizetype kMaxWebFile = 16 << 20; // a file of shortcuts, icons and all

} // namespace

QString SettingsEditor::knownSuggestUrl(const QString& url) const
{
    return ws::knownSuggestUrl(normalizeWebUrl(url));
}

QString SettingsEditor::saveWebShortcut(int index, const QString& keyword, const QString& name, const QString& url,
    const QString& home, const QString& icon, const QString& suggest)
{
    WebShortcuts& shortcuts = m_settings.webShortcuts;
    if (index >= shortcuts.size())
        return tr("这一项已经不在了"); // the file was changed meanwhile

    WebShortcut shortcut;
    shortcut.keyword = keyword.trimmed();
    if (shortcut.keyword.isEmpty())
        return tr("请填写关键词");
    if (!isValidWebKeyword(shortcut.keyword))
        return tr("关键词里不能有空格或引号");
    const KeywordClaim claim = keywordClaim(shortcut.keyword, shortcuts, index,
        m_screenshotHistory ? m_settings.captureKeyword : QString(),
        [this](const QString& keyword) { return m_favorites->keywordOwner(keyword); });
    if (claim.by == KeywordClaim::By::WebShortcut)
        return tr("关键词“%1”已经给了“%2”").arg(shortcut.keyword, claim.owner);
    if (claim.by == KeywordClaim::By::Favorite)
        return tr("关键词“%1”已经给了收藏“%2”").arg(shortcut.keyword, claim.owner);
    if (claim.by == KeywordClaim::By::Capture)
        return captureKeywordTaken(shortcut.keyword);
    shortcut.url = normalizeWebUrl(url);
    if (shortcut.url.isEmpty())
        return url.trimmed().isEmpty() ? tr("请填写网址") : tr("打不开这个网址：它应当以 https:// 开头");
    shortcut.home = normalizeWebUrl(home);
    if (shortcut.home.isEmpty() && !home.trimmed().isEmpty())
        return tr("打不开主页的网址：它应当以 https:// 开头");
    shortcut.suggest = normalizeSuggestUrl(suggest);
    if (shortcut.suggest.isEmpty() && !suggest.trimmed().isEmpty())
        return tr("搜索建议的接口地址应当以 https:// 开头，要搜的文字用 %s 代替");
    if (!shortcut.suggest.isEmpty() && !shortcut.searches())
        return tr("这个网址里没有 %s，不能搜索，也就没有搜索建议");
    if (isValidCustomIconName(icon))
        shortcut.icon = icon;
    shortcut.name = name.trimmed();
    if (shortcut.name.isEmpty()) // the site's name ("github.com"); for an app's link, the keyword
        shortcut.name = defaultWebShortcutName(shortcut);

    m_pickedWebIcon.clear(); // saved with it, or let go
    if (index < 0)
        shortcuts.append(shortcut);
    else if (shortcuts[index] != shortcut)
        shortcuts[index] = shortcut;
    else
        return {};
    commit();
    pruneWebIcons(shortcuts, m_pickedWebIcon);
    return {};
}

void SettingsEditor::removeWebShortcut(int index)
{
    if (index < 0 || index >= m_settings.webShortcuts.size())
        return;
    m_settings.webShortcuts.removeAt(index);
    commit();
    pruneWebIcons(m_settings.webShortcuts, m_pickedWebIcon);
}

void SettingsEditor::moveWebShortcutFirst(int index)
{
    if (index <= 0 || index >= m_settings.webShortcuts.size())
        return;
    m_settings.webShortcuts.move(index, 0);
    commit();
}

void SettingsEditor::openWebShortcut(int index)
{
    if (index >= 0 && index < m_settings.webShortcuts.size())
        shell::openUrl(m_settings.webShortcuts[index].homeUrl());
}

// SVG code (pasted, or a .svg picked) drawn and kept, or why not.
QVariantMap SettingsEditor::keepSvgIcon(QByteArrayView svg)
{
    svgicon::Problem problem = svgicon::Problem::None;
    const QImage image = svgicon::render(svg, 256, &problem);
    QString error;
    switch (problem) {
    case svgicon::Problem::None:
        break;
    case svgicon::Problem::TooLarge:
        error = tr("SVG 太大了：图标的 SVG 代码请在 %1 KB 以内").arg(svgicon::kMaxBytes / 1024);
        break;
    case svgicon::Problem::NotSvg:
        error = tr("读不出这段 SVG：请复制完整的 <svg …>…</svg> 代码");
        break;
    case svgicon::Problem::External:
        error = tr("这段 SVG 引用了外部的文件或网址，Win顺 不会去读：请用只含图形本身的 SVG");
        break;
    case svgicon::Problem::Empty:
        error = tr("这段 SVG 画出来是空的：它没有大小（viewBox），或者没有可见的图形");
        break;
    }
    if (!error.isEmpty())
        return {{u"error"_s, error}};
    const QString icon = siteicons::keepCustomImage(image);
    if (icon.isEmpty())
        return {{u"error"_s, tr("保存不了这个图标")}};
    siteicons::keepCustomSvg(icon, svg); // shown again when the shortcut is edited
    m_pickedWebIcon = icon;
    return {{u"icon"_s, icon}, {u"iconRef"_s, u"custom:"_s + icon}, {u"svg"_s, QString::fromUtf8(svg)}};
}

QVariantMap SettingsEditor::pickWebIcon()
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString path = shell::pickFile(owner, tr("选择图标"),
        {{tr("图片（PNG、ICO、SVG）"), u"*.png;*.ico;*.svg"_s}, {tr("所有文件"), u"*.*"_s}});
    if (path.isEmpty())
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {{u"error"_s, tr("读不了这个文件")}};
    if (file.size() > 1 << 20)
        return {{u"error"_s, tr("图片太大了：请用 1 MB 以内的 PNG")}};
    const QByteArray bytes = file.readAll();
    if (svgicon::looksLikeSvg(bytes))
        return keepSvgIcon(bytes);
    const QString icon = siteicons::keepCustom(bytes);
    if (icon.isEmpty())
        return {{u"error"_s, tr("用不了这张图片：请用 PNG、ICO 或 SVG，至少 16×16")}};
    m_pickedWebIcon = icon;
    return {{u"icon"_s, icon}, {u"iconRef"_s, u"custom:"_s + icon}};
}

QString SettingsEditor::webIconClipboardText() const
{
    const QString text = QGuiApplication::clipboard()->text().trimmed();
    if (text.size() > svgicon::kMaxBytes)
        return {};
    const QByteArray svg = text.toUtf8();
    return svg.size() <= svgicon::kMaxBytes && svgicon::looksLikeSvg(svg) && text.contains(u"<svg"_s, Qt::CaseInsensitive)
        ? text : QString();
}

QVariantMap SettingsEditor::webIconFromSvg(const QString& text)
{
    return keepSvgIcon(text.trimmed().toUtf8());
}

QString SettingsEditor::webIconSvg(const QString& icon) const
{
    return siteicons::customSvg(icon);
}

QString SettingsEditor::importWebShortcuts()
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString path = shell::pickFile(owner, tr("导入网页搜索"),
        {{tr("网页搜索（JSON）"), u"*.json"_s}, {tr("所有文件"), u"*.*"_s}});
    if (path.isEmpty())
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return tr("读不了这个文件");
    if (file.size() > kMaxWebFile)
        return tr("这个文件太大了，不像是导出的网页搜索");
    bool newer = false;
    const std::optional<WebShortcutFile> read = readWebShortcutsFile(file.readAll(), &newer);
    if (!read)
        return newer ? tr("这个文件是更新版本的 Win顺 导出的，请先更新 Win顺") : tr("这不是 Win顺 导出的网页搜索文件");

    WebShortcuts imported;
    int badIcons = 0;
    for (const WebShortcutFileEntry& entry : read->entries) {
        WebShortcut shortcut = entry.shortcut;
        if (!entry.iconData.isEmpty()) {
            shortcut.icon = siteicons::keepCustom(entry.iconData);
            badIcons += shortcut.icon.isEmpty();
        }
        // One already here keeps the picture its user gave it, when the file has none.
        if (shortcut.icon.isEmpty()) {
            for (const WebShortcut& own : m_settings.webShortcuts) {
                if (own.keyword.compare(shortcut.keyword, Qt::CaseInsensitive) == 0)
                    shortcut.icon = own.icon;
            }
        }
        imported.append(shortcut);
    }
    const WebMerge merge = mergeWebShortcuts(m_settings.webShortcuts, imported);
    if (merge.added + merge.updated > 0)
        commit();
    pruneWebIcons(m_settings.webShortcuts, m_pickedWebIcon);

    if (imported.isEmpty() && read->skipped == 0)
        return tr("文件里没有网页搜索");
    QStringList parts;
    parts.append(tr("新增 %n 个", "", merge.added));
    if (merge.updated > 0)
        parts.append(tr("更新 %n 个", "", merge.updated));
    if (merge.unchanged > 0)
        parts.append(tr("%n 个本来就有", "", merge.unchanged));
    if (read->skipped > 0)
        parts.append(tr("%n 个用不了，跳过了", "", read->skipped));
    if (badIcons > 0)
        parts.append(tr("%n 个图标读不了，用网站自己的", "", badIcons));
    // Taken all the same (a web shortcut's keyword comes first), but not unsaid.
    const int favoriteKeywords = static_cast<int>(std::ranges::count_if(
        imported, [this](const WebShortcut& s) { return !m_favorites->keywordOwner(s.keyword).isEmpty(); }));
    if (favoriteKeywords > 0)
        parts.append(tr("%n 个和收藏的关键词重复，输入时先打开网页", "", favoriteKeywords));
    return tr("已导入：") + parts.join(tr("，"));
}

QString SettingsEditor::exportWebShortcuts()
{
    const WebShortcuts& shortcuts = m_settings.webShortcuts;
    if (shortcuts.isEmpty())
        return tr("还没有网页搜索可以导出");
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString path = shell::pickSaveFile(owner, tr("导出网页搜索"), tr("Win顺 网页搜索.json"),
        tr("网页搜索（JSON）"), u"json"_s);
    if (path.isEmpty())
        return {};
    const QByteArray json = writeWebShortcutsFile(shortcuts, [](const QString& icon) { return siteicons::customPng(icon); });
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(json) != json.size() || !file.commit())
        return tr("写不了这个文件：%1").arg(QDir::toNativeSeparators(path));
    return tr("已导出 %n 个到 %1", "", static_cast<int>(shortcuts.size())).arg(QDir::toNativeSeparators(path));
}

namespace {

// "刚刚", "10 分钟前", "昨天 18:02", "10月3日": when a share or a chosen folder
// was last read in full (seconds since 1970).
QString sinceText(qint64 time)
{
    const QDateTime then = QDateTime::fromSecsSinceEpoch(time);
    const qint64 minutes = std::max<qint64>(0, then.secsTo(QDateTime::currentDateTime()) / 60);
    if (minutes < 1)
        return SettingsEditor::tr("刚刚");
    if (minutes < 60)
        return SettingsEditor::tr("%n 分钟前", "", static_cast<int>(minutes));
    const QDate day = then.date();
    const QDate today = QDate::currentDate();
    const QString clock = then.toString(u"HH:mm"_s);
    if (day == today)
        return SettingsEditor::tr("今天 %1").arg(clock);
    if (day == today.addDays(-1))
        return SettingsEditor::tr("昨天 %1").arg(clock);
    return SettingsEditor::tr("%1月%2日").arg(day.month()).arg(day.day());
}

// `pattern` ("%1核对过") with sinceText(time): a number and the Chinese after
// it apart, as everywhere in the UI ("10 分钟前", "3 项"): "今天 14:52 核对过",
// and still "刚刚核对过", "10月3日核对过".
QString withTime(const QString& pattern, qint64 time)
{
    const QString when = sinceText(time);
    const qsizetype at = pattern.indexOf(u"%1"_s);
    QString text = pattern.arg(when);
    const qsizetype end = at + when.size();
    if (at >= 0 && !when.isEmpty() && when.back().isDigit() && end < text.size()
        && text[end].script() == QChar::Script_Han)
        text.insert(end, u' ');
    return text;
}

QString itemsText(std::size_t items)
{
    return SettingsEditor::tr("%L1 项").arg(static_cast<qulonglong>(items));
}

// Why a share cannot be read, said for the user, with what to do about it.
QString problemText(const ShareIndexer::Status& s)
{
    using P = share::Problem;
    const QString host = QString::fromStdWString(webdav::displayHost(unc::host(s.path))); // "nas:5006"
    const QString distro = QString::fromStdWString(std::wstring(unc::wslDistribution(s.path)));
    // WebDAV goes through Windows' WebClient service: with it disabled, no address opens.
    if (webdav::isWebDavPath(s.path) && webdav::clientDisabled())
        return SettingsEditor::tr("Windows 的 WebClient 服务被禁用了，WebDAV 网址都打不开：请在“服务”里把它的启动类型改回“手动”");
    switch (s.problem) {
    case P::None:
    case P::Offline:
        if (!distro.isEmpty())
            return SettingsEditor::tr("暂时无法访问 %1 中的这个文件夹，稍后自动重试；可先在资源管理器中检查路径").arg(distro);
        return SettingsEditor::tr("离线：连不上 %1（已关机、不在同一网络，或 VPN 没连）").arg(host);
    case P::Dropped:
        return SettingsEditor::tr("连接中断了，稍后自动重试");
    case P::NotFound:
        if (!distro.isEmpty())
            return SettingsEditor::tr("找不到这个 WSL 文件夹，请检查路径是否已改名或删除");
        return SettingsEditor::tr("找不到这个共享文件夹：%1 在线，但上面没有它（改名或删除了？）").arg(host);
    case P::NeedsSignIn:
        if (webdav::httpSignInBlocked(s.path))
            return SettingsEditor::httpSignInText(false);
        return SettingsEditor::tr("需要登录：Windows 还没有 %1 的用户名和密码").arg(host);
    case P::GuestBlocked:
        return SettingsEditor::tr(
            "%1 只允许来宾（不用密码）访问，Windows 默认不允许这样连接。请在 %1 上建一个带密码的账户，再点“登录”；"
            "或者请管理员在组策略里启用“不安全的来宾登录”（会降低安全性）")
            .arg(host);
    case P::Signing:
        return SettingsEditor::tr("%1 不支持 Windows 要求的 SMB 签名，多见于老 NAS：请升级它的固件，或请管理员调整签名设置").arg(host);
    case P::Smb1Only:
        return SettingsEditor::tr("%1 只支持老旧的 SMB1，Windows 不再用它连接：请在 %1 上启用 SMB 2 或 SMB 3").arg(host);
    case P::Denied:
        if (!distro.isEmpty())
            return SettingsEditor::tr("没有权限读取这个 WSL 文件夹，请选择当前 Linux 用户有权限的文件夹");
        return SettingsEditor::tr("没有权限读取这个文件夹：换一个有权限的账户登录试试");
    case P::Other:
        switch (share::davRefusal(s.path, s.problem, s.error)) {
        case share::DavRefusal::MaybeSignIn:
            return SettingsEditor::tr("可能需要登录：%1 不让 Windows 读取，点“登录”输入用户名和密码试试").arg(host);
        case share::DavRefusal::Forbidden:
            return SettingsEditor::tr("服务器不让这个账号看这个文件夹");
        case share::DavRefusal::ServerError:
            return SettingsEditor::tr("服务器出错了，稍后自动重试");
        case share::DavRefusal::None:
            break;
        }
        break;
    case P::WslStopped:
        return SettingsEditor::tr("%1 未运行；启动后会自动继续索引").arg(distro);
    case P::WslNotRegistered:
        return SettingsEditor::tr("找不到 WSL 发行版 %1，请检查是否已卸载或改名").arg(distro);
    case P::WslUnavailable:
        return SettingsEditor::tr("暂时无法读取 WSL 状态，稍后自动重试；也可在终端检查 WSL 是否正常");
    }
    return SettingsEditor::tr("出错了（错误 %1），稍后自动重试").arg(s.error);
}

// How far a share's files' contents are read (GitHub #114), for its card.
// `share`: the share's own status; null: not known yet.
QString contentText(const remotecontent::ShareContent::Progress& p, const ShareIndexer::Status* share)
{
    using State = ShareIndexer::State;
    if (share && share->state == State::Paused)
        return SettingsEditor::tr("等待扫描时段，已读取的内容照常能搜到");
    const bool online = share && share->state == State::Online;
    if (!p.known)
        return online ? SettingsEditor::tr("马上开始读取文件内容") : SettingsEditor::tr("连上后读取文件内容");
    if (p.metered)
        return SettingsEditor::tr("按流量计费的网络：暂停读取文件内容，文件名照常更新");
    if (p.files == 0)
        return SettingsEditor::tr("没有要读取内容的文件");
    const QLocale locale;
    const QString counts = u"%1/%2"_s.arg(locale.toString(static_cast<qulonglong>(p.current)),
        locale.toString(static_cast<qulonglong>(p.files)));
    if (share && share->state == State::Problem) // away: what was read answers searches meanwhile
        return SettingsEditor::tr("连不上：搜索时用上次读取的内容（%1）").arg(counts);
    if (p.reading)
        return SettingsEditor::tr("正在读取文件内容 %1").arg(counts);
    if (p.current >= p.files)
        return SettingsEditor::tr("已读取全部 %Ln 个文件的内容", nullptr,
            static_cast<int>(std::min<std::size_t>(p.files, std::numeric_limits<int>::max())));
    if (p.error != 0)
        return SettingsEditor::tr("已读取 %1 个文件的内容；读取时服务器没有响应，稍后再试").arg(counts);
    if (p.held)
        return SettingsEditor::tr("已读取 %1 个文件的内容，电脑空闲时继续").arg(counts);
    return SettingsEditor::tr("已读取 %1 个文件的内容").arg(counts);
}

// A share's title on its card: the name it was given, else the folder as
// users know it: "Ubuntu · /home" for WSL, the web address for WebDAV
// ("http://nas:5244/dav", GitHub #114; the card's second line has the path
// Windows opens), else its path.
QString shareTitle(const NetworkShare& share)
{
    if (!share.name.isEmpty())
        return share.name;
    const std::wstring path = share.path.toStdWString();
    if (const auto distro = unc::wslDistribution(path); !distro.empty()) {
        QString folder = QString::fromStdWString(path.substr(static_cast<std::size_t>(distro.data() - path.data()) + distro.size()));
        folder.replace(u'\\', u'/');
        return QString::fromStdWString(std::wstring(distro)) + u" · "_s + (folder.isEmpty() ? u"/"_s : folder);
    }
    if (const std::wstring url = webdav::urlOf(path); !url.empty())
        return QString::fromStdWString(url);
    return share.path;
}

} // namespace

QString formatScanTime(int minute)
{
    return QTime(0, 0).addSecs(std::clamp(minute, 0, 1439) * 60).toString(u"HH:mm"_s);
}

QVariantList SettingsEditor::shares() const
{
    using State = ShareIndexer::State;
    const QString globalFrom = formatScanTime(m_settings.networkScanFrom);
    const QString globalUntil = formatScanTime(m_settings.networkScanUntil);
    QVariantList list;
    for (const NetworkShare& share : m_settings.shares) {
        const std::wstring path = share.path.toStdWString();
        const auto distro = unc::wslDistribution(path);
        const bool isWsl = !distro.empty();
        const bool isServer = unc::isServer(path);
        const ShareScan effectiveScan = m_settings.effectiveShareScan(share);
        const auto it = std::ranges::find_if(m_shareStatuses, [&](const ShareIndexer::Status& s) {
            return unc::equal(s.path, path);
        });
        QString tone = u"idle"_s;
        QString status = tr("稍后开始索引");
        bool signIn = false;
        bool busy = false;
        if (it != m_shareStatuses.end()) {
            const ShareIndexer::Status& s = *it;
            const QString verified = s.lastVerified ? withTime(tr("%1核对过"), s.lastVerified) : QString();
            const QString connecting = isWsl
                ? tr("正在检查 %1…").arg(QString::fromStdWString(std::wstring(distro)))
                : tr("正在连接 %1…").arg(QString::fromStdWString(webdav::displayHost(unc::host(path))));
            switch (s.state) {
            case State::Paused:
                status = tr("等待扫描时段（每天 %1–%2）").arg(
                    formatScanTime(effectiveScan.fromMinute),
                    formatScanTime(effectiveScan.untilMinute));
                if (s.items > 0)
                    status += u'\n' + tr("已收录的 %1照常能搜到").arg(itemsText(s.items));
                break;
            case State::Waiting:
                if (s.lastVerified)
                    status = QStringList {itemsText(s.items), verified, tr("稍后连接")}.join(u" · "_s);
                break;
            case State::Building:
                tone = u"busy"_s;
                busy = true;
                status = tr("正在建立索引… 已收录 %1").arg(itemsText(s.items));
                break;
            case State::Verifying:
                tone = u"busy"_s;
                busy = true;
                status = tr("正在核对… · %1").arg(itemsText(s.items));
                break;
            case State::Online: {
                tone = u"ok"_s;
                QStringList parts {tr("在线")};
                QStringList secondLine;
                if (isServer) {
                    if (s.shareCount > 0) {
                        parts.append(tr("%n 个共享", "", static_cast<int>(std::min<std::size_t>(s.shareCount, std::numeric_limits<int>::max()))));
                        parts.append(itemsText(s.items));
                        secondLine.append(verified);
                        if (s.watching)
                            secondLine.append(tr("实时跟踪变化"));
                    } else {
                        parts.append(tr("暂无共享文件夹"));
                        parts.append(verified);
                    }
                } else {
                    parts.append(itemsText(s.items));
                    parts.append(verified);
                    if (isWsl)
                        parts.append(tr("自动核对变化"));
                    else if (s.watching)
                        parts.append(tr("实时跟踪变化"));
                }
                parts.removeAll(QString());
                secondLine.removeAll(QString());
                status = parts.join(u" · "_s);
                if (!secondLine.isEmpty())
                    status += u'\n' + secondLine.join(u" · "_s);
                // A line of its own, as a folder's 没有实时更新: at the usual
                // width, the end of one long line went alone onto the next.
                if (!isWsl && !s.watching && (!isServer || s.shareCount > 0)) {
                    const int hours = m_settings.networkVerifyHoursUnwatched; // 0: on start (and when asked) alone
                    status += u'\n'
                        + (hours <= 0   ? tr("服务器不会通知变化，只在启动时核对")
                              : hours == 1 ? tr("服务器不会通知变化，每小时核对一次")
                                           : tr("服务器不会通知变化，每 %n 小时核对一次", "", hours));
                }
                break;
            }
            case State::Problem: {
                const bool away = s.problem == share::Problem::Offline || s.problem == share::Problem::Dropped
                    || s.problem == share::Problem::WslStopped || s.problem == share::Problem::WslUnavailable;
                tone = away ? u"idle"_s : u"error"_s;
                // Also a WebDAV root that perhaps wants signing in, or turns this
                // account away (another may do).
                const share::DavRefusal refusal = share::davRefusal(s.path, s.problem, s.error);
                signIn = !isWsl && (s.problem == share::Problem::NeedsSignIn || s.problem == share::Problem::GuestBlocked
                    || s.problem == share::Problem::Denied || refusal == share::DavRefusal::MaybeSignIn
                    || refusal == share::DavRefusal::Forbidden);
                status = s.checking ? connecting : problemText(s);
                QStringList details;
                if (s.items > 0) {
                    details.append(tr("已收录的 %1照常能搜到").arg(itemsText(s.items)));
                    if (s.lastVerified)
                        details.append(verified);
                }
                if (!details.isEmpty())
                    status += u"\n"_s + details.join(u" · "_s);
                // GitHub #116: it is tried again by itself, and says so. A line
                // of its own: at the usual width, ending the line above it
                // left its last character alone on a line.
                if (s.lastAttempt && !s.checking && s.problem != share::Problem::WslStopped)
                    status += u"\n"_s + withTime(tr("%1又试过"), s.lastAttempt);
                break;
            }
            case State::Suspect:
                tone = u"warn"_s;
                status = tr("这次核对少了 %1（原有 %2），先不删除：可能是服务器的磁盘还没准备好。半小时后再核对一次；"
                            "确实删掉了，就点“按现在的内容更新”")
                             .arg(itemsText(s.missing), itemsText(s.items));
                break;
            }
            // Asked to check (立即核对): shown at once, the button off, until
            // a pass starts or the server failed to answer (GitHub #116).
            if (s.checking) {
                tone = u"busy"_s;
                busy = true;
                if (s.state == State::Waiting || s.state == State::Online || s.state == State::Suspect)
                    status = s.lastVerified ? tr("正在核对… · %1").arg(itemsText(s.items)) : connecting;
            }
        }
        const bool starting = m_wslStarting.contains(share.path);
        if (starting) {
            tone = u"busy"_s;
            busy = true;
            status = tr("正在启动 %1…").arg(QString::fromStdWString(std::wstring(distro)));
        } else if (const auto error = m_wslStartProblems.constFind(share.path); error != m_wslStartProblems.cend()) {
            tone = u"error"_s;
            status = error.value();
        }
        // Left out by 排除目录 (the drive mapped to it excluded, say): it is
        // not read, and the card says why nothing of it is found.
        const bool excluded = m_settings.excludesShare(share.path);
        if (excluded) {
            tone = u"idle"_s;
            busy = false;
            signIn = false;
            // Two lines: at the usual width one line ended with its last word alone on the next.
            status = tr("在“排除目录”里，不搜索") + u'\n' + tr("要搜索它，先到“文件夹”页把它移出排除目录");
        }
        QString contentStatus = tr("打开后，电脑空闲时读取文件内容；离线时也能搜到");
        if (share.content && !m_settings.contentSearch) {
            contentStatus = tr("内容搜索已关闭，不读取文件内容");
        } else if (share.content) {
            const auto c = std::ranges::find_if(m_shareContentStatuses,
                [&](const remotecontent::Indexer::Status& s) { return unc::equal(s.path, path); });
            contentStatus = contentText(c != m_shareContentStatuses.end() ? c->progress : remotecontent::ShareContent::Progress {},
                it != m_shareStatuses.end() ? &*it : nullptr);
        }
        const QString scanMode = !share.customScanSchedule ? u"global"_s : share.scan.scheduled ? u"custom"_s : u"always"_s;
        list.append(QVariantMap {
            {u"path"_s, share.path},
            {u"name"_s, shareTitle(share)},
            {u"wsl"_s, isWsl},
            {u"server"_s, isServer},
            {u"startable"_s, isWsl && !starting && !excluded && it != m_shareStatuses.end()
                && (it->problem == share::Problem::WslStopped || m_wslStartProblems.contains(share.path))},
            {u"tone"_s, tone},
            {u"status"_s, status},
            {u"signIn"_s, signIn},
            {u"excluded"_s, excluded},
            {u"suspect"_s, !excluded && it != m_shareStatuses.end() && it->state == State::Suspect},
            {u"busy"_s, busy},
            {u"content"_s, share.content},
            {u"contentStatus"_s, contentStatus},
            {u"scanMode"_s, scanMode},
            {u"scanScheduled"_s, effectiveScan.scheduled},
            {u"scanFrom"_s, formatScanTime(share.scan.fromMinute)},
            {u"scanUntil"_s, formatScanTime(share.scan.untilMinute)},
            {u"scanDepth"_s, share.scan.maxDepth},
            {u"globalScanScheduled"_s, m_settings.networkScanScheduled},
            {u"globalScanFrom"_s, globalFrom},
            {u"globalScanUntil"_s, globalUntil},
        });
    }
    return list;
}

QVariantList SettingsEditor::knownShares() const
{
    QVariantList list;
    for (const unc::Known& known : m_knownShares) {
        const QString path = QString::fromStdWString(known.path);
        if (std::ranges::any_of(m_settings.shares, [&](const NetworkShare& s) {
                const std::wstring existing = s.path.toStdWString();
                return unc::contains(existing, known.path) || webdav::rootHolds(existing, known.path);
            }))
            continue;
        list.append(QVariantMap {{u"path"_s, path}, {u"drive"_s, QString::fromStdWString(known.drive)}});
    }
    return list;
}

QString SettingsEditor::networkScanFrom() const
{
    return formatScanTime(m_settings.networkScanFrom);
}

QString SettingsEditor::networkScanUntil() const
{
    return formatScanTime(m_settings.networkScanUntil);
}

int SettingsEditor::customShareScheduleCount() const
{
    return static_cast<int>(std::ranges::count_if(m_settings.shares, &NetworkShare::customScanSchedule));
}

void SettingsEditor::setNetworkScanSchedule(bool scheduled, const QString& from, const QString& until)
{
    const QTime start = QTime::fromString(from, u"HH:mm"_s);
    const QTime end = QTime::fromString(until, u"HH:mm"_s);
    if (!start.isValid() || !end.isValid())
        return;
    const int fromMinute = start.hour() * 60 + start.minute();
    const int untilMinute = end.hour() * 60 + end.minute();
    if (m_settings.networkScanScheduled == scheduled && m_settings.networkScanFrom == fromMinute
        && m_settings.networkScanUntil == untilMinute)
        return;
    m_settings.networkScanScheduled = scheduled;
    m_settings.networkScanFrom = fromMinute;
    m_settings.networkScanUntil = untilMinute;
    commit();
    emit sharesChanged();
}

void SettingsEditor::resetAllShareSchedules()
{
    bool any = false;
    for (NetworkShare& share : m_settings.shares) {
        if (share.customScanSchedule) {
            share.customScanSchedule = false;
            share.scan.scheduled = false;
            any = true;
        }
    }
    if (!any)
        return;
    commit();
    emit sharesChanged();
}

bool SettingsEditor::shareCovered(const QString& text) const
{
    const QString path = Settings::sharePath(text);
    if (path.isEmpty())
        return false;
    const std::wstring wanted = path.toStdWString();
    return std::ranges::any_of(m_settings.shares, [&](const NetworkShare& share) {
        const std::wstring existing = share.path.toStdWString();
        return unc::contains(existing, wanted) || webdav::rootHolds(existing, wanted);
    });
}

QVariantList SettingsEditor::wslFolders() const
{
    QVariantList list;
    for (const auto& distro : m_knownWsl) {
        const std::wstring path = L"\\\\wsl.localhost\\" + distro.name + (distro.rootUser ? L"\\root" : L"\\home");
        if (std::ranges::any_of(m_settings.shares, [&](const NetworkShare& s) {
                return unc::contains(s.path.toStdWString(), path);
            }))
            continue;
        list.append(QVariantMap {
            {u"path"_s, QString::fromStdWString(path)},
            {u"name"_s, QString::fromStdWString(distro.name) + (distro.rootUser ? u" · /root"_s : u" · /home"_s)},
        });
    }
    return list;
}

bool SettingsEditor::isWslPath(const QString& text) const
{
    return unc::isWslHost(unc::host(QDir::toNativeSeparators(text.trimmed()).toStdWString()));
}

void SettingsEditor::startWslShare(int index)
{
    if (index < 0 || index >= m_settings.shares.size())
        return;
    const QString path = m_settings.shares[index].path;
    const std::wstring wide = path.toStdWString();
    const auto arguments = wsl::startArguments(wide, wsl::State::Stopped);
    if (arguments.isEmpty() || m_wslStarting.contains(path))
        return;
    m_wslStarting.append(path);
    m_wslStartProblems.remove(path);
    emit sharesChanged();
    // Only this explicit user action starts WSL. No shell or interpolated command.
    auto* process = new QProcess(this);
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags |= CREATE_NO_WINDOW;
    });
    auto* timeout = new QTimer(process);
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, process, &QProcess::kill);
    const auto finish = [this, process, timeout, path](bool success) {
        if (!m_wslStarting.removeOne(path))
            return;
        timeout->stop();
        if (success)
            emit shareVerifyRequested(path);
        else
            m_wslStartProblems.insert(path, tr("没能启动 WSL，请先在终端启动这个发行版，再点“立即核对”"));
        emit sharesChanged();
        process->deleteLater();
    };
    connect(process, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit && code == 0);
    });
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(false);
    });
    process->start(wsl::executable(), arguments);
    timeout->start(30'000);
}

void SettingsEditor::setShareStatuses(std::vector<ShareIndexer::Status> statuses)
{
    // The words of each are what counts ("10 分钟前" moves on by itself).
    const QVariantList before = shares();
    for (const auto& status : statuses) {
        if (status.state == ShareIndexer::State::Online || status.state == ShareIndexer::State::Building
            || status.state == ShareIndexer::State::Verifying)
            m_wslStartProblems.remove(QString::fromStdWString(status.path));
    }
    m_shareStatuses = std::move(statuses);
    if (shares() != before)
        emit sharesChanged();
}

void SettingsEditor::setShareContentStatuses(std::vector<remotecontent::Indexer::Status> statuses)
{
    if (statuses == m_shareContentStatuses)
        return;
    const QVariantList before = shares();
    m_shareContentStatuses = std::move(statuses);
    if (shares() != before)
        emit sharesChanged();
}

void SettingsEditor::setShareContent(int index, bool on)
{
    if (index < 0 || index >= m_settings.shares.size() || m_settings.shares[index].content == on)
        return;
    m_settings.shares[index].content = on;
    commit();
    emit sharesChanged();
}

void SettingsEditor::setShareScan(int index, bool scheduled, const QString& from, const QString& until, int depth)
{
    setShareScanMode(index, scheduled ? u"custom"_s : u"always"_s, from, until, depth);
}

void SettingsEditor::setShareScanMode(int index, const QString& mode, const QString& from, const QString& until, int depth)
{
    if (index < 0 || index >= m_settings.shares.size() || depth < 0 || depth > 1024)
        return;
    if (mode != u"global" && mode != u"always" && mode != u"custom")
        return;
    const QTime start = QTime::fromString(from, u"HH:mm"_s);
    const QTime end = QTime::fromString(until, u"HH:mm"_s);
    if (!start.isValid() || !end.isValid())
        return;
    const bool custom = mode != u"global";
    const ShareScan scan {mode == u"custom", start.hour() * 60 + start.minute(), end.hour() * 60 + end.minute(), depth};
    if (m_settings.shares[index].scan == scan && m_settings.shares[index].customScanSchedule == custom)
        return;
    m_settings.shares[index].scan = scan;
    m_settings.shares[index].customScanSchedule = custom;
    commit();
    emit sharesChanged();
}

QString SettingsEditor::serverOf(const QString& text) const
{
    QString t = text.trimmed();
    if (t.size() >= 2 && t.startsWith(u'"') && t.endsWith(u'"'))
        t = t.mid(1, t.size() - 2).trimmed();
    t = QDir::toNativeSeparators(t);
    if (!t.startsWith(u"\\\\"_s))
        return {};
    t = t.mid(2);
    while (t.endsWith(u'\\'))
        t.chop(1);
    if (t.isEmpty() || t.contains(u'\\') || t.startsWith(u'?') || t.startsWith(u'.') || t.contains(u'@'))
        return {};
    return t;
}

QString SettingsEditor::addShare(const QString& text)
{
    const QString path = Settings::sharePath(text);
    if (path.isEmpty()) {
        const QString t = text.trimmed();
        if (t.startsWith(u'/') && !t.startsWith(u"//"_s))
            return tr("请使用带发行版名的 WSL 路径，例如 %1；可以从资源管理器复制文件夹路径")
                .arg(u"\\\\wsl.localhost\\"_s
                    + (m_knownWsl.empty() ? u"Ubuntu"_s : QString::fromStdWString(m_knownWsl.front().name)) + u"\\home"_s);
        if (t.size() >= 2 && t[1] == u':')
            return tr("%1 不是映射的网络驱动器").arg(t.left(2).toUpper());
        if (const QString host = serverOf(t); !host.isEmpty()) {
            if (unc::isWslHost(host.toStdWString()))
                return tr("还要写上 WSL 发行版和目录名，例如 %1")
                    .arg(u"\\\\wsl.localhost\\"_s
                        + (m_knownWsl.empty() ? u"Ubuntu"_s : QString::fromStdWString(m_knownWsl.front().name)) + u"\\home"_s);
            return tr("服务器地址格式不正确，请检查名称或 IP，例如 \\\\192.168.1.10");
        }
        if (t.contains(u"://"_s)) {
            switch (webdav::urlProblem(t.toStdWString())) {
            case webdav::UrlProblem::Scheme:
                return tr("WebDAV 网址要以 http:// 或 https:// 开头，例如 https://192.168.1.10:5006/资料");
            case webdav::UrlProblem::Ipv6: // WebClient's UNC form takes none
                return tr("WebDAV 网址不能用 IPv6 地址，请改用服务器的名字或 IPv4 地址");
            case webdav::UrlProblem::None:
            case webdav::UrlProblem::Address:
                break;
            }
            return tr("这个 WebDAV 网址不对，请检查服务器名和端口，例如 https://192.168.1.10:5006/资料");
        }
        return tr("请输入服务器、共享路径或 WebDAV 网址，例如 \\\\192.168.1.10、\\\\192.168.1.10\\资料、https://192.168.1.10:5006/资料");
    }
    // Both canonical (sharePath): a WebDAV server's root holds its folders,
    // which are written without it (webdav::rootHolds).
    const std::wstring wanted = path.toStdWString();
    const auto holds = [](const std::wstring& outer, const std::wstring& inner) {
        return unc::contains(outer, inner) || webdav::rootHolds(outer, inner);
    };
    for (const NetworkShare& share : m_settings.shares) {
        if (unc::equal(share.path.toStdWString(), wanted))
            return tr("已经添加过了");
        if (holds(share.path.toStdWString(), wanted))
            return tr("它在已添加的 %1 里面，已经能搜到").arg(shareTitle(share));
    }
    // A share holding one already added takes its place: no item twice. Its
    // files' contents are searched if those of one it replaces were (the
    // texts read go: the content index keeps them by the files' entries,
    // which go with the replaced share's root).
    bool content = false;
    m_settings.shares.removeIf([&](const NetworkShare& share) {
        const bool inner = holds(wanted, share.path.toStdWString());
        content = content || (inner && share.content);
        return inner;
    });
    m_settings.shares.append({path, {}, content});
    commit();
    emit sharesChanged();
    return {};
}

QString SettingsEditor::httpSignInText(bool failed)
{
    // Before signing in: a server that takes another way than plain text
    // (rare on a NAS) still lets one in, so the 登录 button stays.
    return failed ? tr("登录不上：Windows 默认只在 https 地址上发送密码，请改用 https 地址")
                  : tr("需要登录，但 Windows 默认只在 https 地址上发送密码，这个 http 地址多半登录不上：请改用 https 地址");
}

void SettingsEditor::removeShare(int index)
{
    if (index < 0 || index >= m_settings.shares.size())
        return;
    m_settings.shares.removeAt(index);
    commit();
    emit sharesChanged();
}

void SettingsEditor::verifyShare(int index)
{
    if (index >= 0 && index < m_settings.shares.size()) {
        m_wslStartProblems.remove(m_settings.shares[index].path);
        emit shareVerifyRequested(m_settings.shares[index].path);
        emit sharesChanged();
    }
}

void SettingsEditor::signInToShare(int index)
{
    if (index >= 0 && index < m_settings.shares.size())
        emit signInRequested(m_settings.shares[index].path);
}

void SettingsEditor::acceptShareMissing(int index)
{
    if (index >= 0 && index < m_settings.shares.size())
        emit shareAcceptRequested(m_settings.shares[index].path);
}

// ---- 索引哪些地方 (GitHub #52) ---------------------------------------------------

namespace {

// "3 秒", "2 分钟": how long a folder's last walk took.
QString tookText(std::chrono::milliseconds took)
{
    const qint64 seconds = took.count() / 1000;
    if (seconds < 1)
        return SettingsEditor::tr("不到 1 秒");
    if (seconds < 60)
        return SettingsEditor::tr("%n 秒", "", static_cast<int>(seconds));
    if (seconds < 3600)
        return SettingsEditor::tr("%n 分钟", "", static_cast<int>(seconds / 60));
    return SettingsEditor::tr("%n 小时", "", static_cast<int>(seconds / 3600));
}

// `path` is `folder` or lies inside it, as IndexService writes them ("D:"
// is that whole drive).
bool folderHolds(std::wstring_view folder, std::wstring_view path)
{
    return path.size() >= folder.size() && win32::equalsIgnoreCase(path.substr(0, folder.size()), folder)
        && (path.size() == folder.size() || path[folder.size()] == L'\\');
}

// A path typed or chosen, or a file:/// URL dropped: native separators, quotes
// stripped, no backslash at the end but a drive's ("D:\"), preserving %VAR%.
QString folderText(const QString& text)
{
    return rawDisplayPath(text);
}

// A known folder's path as IndexService writes it, without reading the disk
// (Windows gives them in full): "D:\" -> "D:".
std::wstring knownKey(const QString& path)
{
    std::wstring key = path.toStdWString();
    while (key.size() > 2 && key.back() == L'\\')
        key.pop_back();
    return key;
}

} // namespace

const std::vector<std::wstring>& SettingsEditor::folderKeys() const
{
    if (m_folderKeysOf != m_settings.indexFolders || m_folderKeys.size() != static_cast<std::size_t>(m_settings.indexFolders.size())) {
        m_folderKeys.clear();
        for (const QString& folder : m_settings.indexFolders)
            m_folderKeys.push_back(Settings::indexFolderPath(folder));
        m_folderKeysOf = m_settings.indexFolders;
    }
    return m_folderKeys;
}

void SettingsEditor::setIndexScope(const QString& scope)
{
    if (scope == m_settings.indexScope || (scope != u"auto" && scope != u"drives" && scope != u"folders"))
        return;
    m_settings.indexScope = scope;
    commit(); // the app prunes the index to the folders, or reads the disks whole again (IndexService::setScope)
}

QVariantList SettingsEditor::drives() const
{
    QVariantList list;
    QSet<QString> present;
    const DWORD mask = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i)))
            continue;
        const QString root = QString(QChar(char16_t(u'A' + i))) + u':';
        const UINT type = ::GetDriveTypeW((root + u'\\').toStdWString().c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
            continue;
        present.insert(root);
        // External hard disks say DRIVE_FIXED: the switch is about them too (GitHub #266).
        const bool eligible = m_settings.includeRemovableDrives || !isExternalVolume(root.toStdWString());
        list.append(QVariantMap{{u"root"_s, root}, {u"selected"_s, allDrives() ? eligible : m_settings.selectedDrives->contains(root)},
            {u"enabled"_s, eligible}, {u"status"_s, eligible ? QString() : tr("先打开“包括 U 盘和移动硬盘”")}});
    }
    if (m_settings.selectedDrives) {
        for (const QString& root : *m_settings.selectedDrives) {
            if (!present.contains(root))
                list.append(QVariantMap{{u"root"_s, root}, {u"selected"_s, true}, {u"enabled"_s, true}, {u"status"_s, tr("未连接，选择会保留")}});
        }
    }
    return list;
}

void SettingsEditor::setAllDrives(bool all)
{
    if (all == allDrives())
        return;
    if (all) {
        m_settings.selectedDrives.reset();
    } else {
        QStringList selected;
        for (const QVariant& value : drives()) {
            const QVariantMap drive = value.toMap();
            if (drive.value(u"enabled"_s).toBool())
                selected.append(drive.value(u"root"_s).toString());
        }
        m_settings.selectedDrives = selected;
    }
    commit();
    emit foldersChanged();
}

void SettingsEditor::setDriveSelected(const QString& givenRoot, bool selected)
{
    const QString root = givenRoot.trimmed().toUpper();
    if (allDrives() || root.size() != 2 || root[0] < u'A' || root[0] > u'Z' || root[1] != u':')
        return;
    QStringList& chosen = *m_settings.selectedDrives;
    if (chosen.contains(root) == selected)
        return;
    if (selected)
        chosen.append(root);
    else
        chosen.removeAll(root);
    commit();
    emit foldersChanged();
}

void SettingsEditor::setFolderVerifyHours(int hours)
{
    hours = std::clamp(hours, 0, 24 * 7);
    if (hours == m_settings.folderVerifyHours)
        return;
    m_settings.folderVerifyHours = hours;
    commit();
}

void SettingsEditor::setFollowIndexedLinks(bool on)
{
    if (on == m_settings.followIndexedLinks)
        return;
    m_settings.followIndexedLinks = on;
    commit();
}

QVariantList SettingsEditor::folders() const
{
    using State = IndexService::FolderStatus::State;
    const std::vector<std::wstring>& keys = folderKeys();
    const auto statusOf = [this](std::wstring_view key) {
        return std::ranges::find_if(
            m_folderStatuses, [&](const IndexService::FolderStatus& s) { return win32::equalsIgnoreCase(s.path, key); });
    };
    const OwnFolders own = m_settings.unindexedFolders();
    QVariantList list;
    for (qsizetype i = 0; i < m_settings.indexFolders.size(); ++i) {
        const QString path = rawDisplayPath(m_settings.indexFolders[i]);
        const QString expanded = displayPath(m_settings.indexFolders[i]);
        const QString resolved = resolvedEnvPath(m_settings.indexFolders[i]);
        const QString namedFrom = !resolved.isEmpty() ? resolved : path;
        const std::wstring& key = keys[static_cast<std::size_t>(i)];
        // 桌面, 文档 …: as Windows calls its own folders; else the folder's name.
        QString name = namedFrom.size() > 3 ? QDir(QDir::fromNativeSeparators(namedFrom)).dirName() : namedFrom;
        if (name.isEmpty())
            name = path;
        if (const auto known = std::ranges::find_if(
                m_knownFolders, [&](const Settings::KnownFolder& k) { return k.path.compare(expanded, Qt::CaseInsensitive) == 0; });
            known != m_knownFolders.end())
            name = known->name;
        QString tone = u"idle"_s;
        QString status;
        bool busy = false;
        bool verifiable = false;
        const bool linked = hasDirectoryLink(key);
        const bool network = key.empty() && (Settings::isNetworkPath(path) || Settings::isNetworkPath(expanded));
        if (key.empty()) {
            tone = u"warn"_s;
            status = network          ? tr("这是网络或 WSL 位置，请在“网络与 WSL”里添加")
                : hasEnvVar(path)     ? tr("环境变量未展开为完整路径，暂时不会索引")
                                      : tr("不是完整的文件夹路径，不会索引");
        } else if (own.holds(key)) { // added by hand: said, not taken for indexed with the drive
            tone = u"warn"_s;
            status = tr("Win顺 自己的文件夹，不会索引；在搜索框里输入它的路径可以临时搜");
        } else if (m_settings.selectedDrives && !m_settings.selectedDrives->contains(QString::fromStdWString(key.substr(0, 2)))) {
            tone = u"warn"_s;
            status = tr("所在的磁盘未勾选，不会索引");
        } else if (m_indexAccessState.foldersInEffect || linked || statusOf(key) != m_folderStatuses.end()) {
            if (const auto it = statusOf(key); it == m_folderStatuses.end()) {
                // Inside another one: that one has it.
                const auto outer = std::ranges::find_if(m_folderStatuses, [&](const IndexService::FolderStatus& s) {
                    return !win32::equalsIgnoreCase(s.path, key) && folderHolds(s.path, key);
                });
                status = outer != m_folderStatuses.end() ? tr("已经包含在 %1 里").arg(QString::fromStdWString(outer->path))
                                                         : tr("稍后开始索引");
            } else {
                const IndexService::FolderStatus& s = *it;
                const QString walked
                    = s.lastVerified ? tr("上次核对 %1（用时 %2）").arg(sinceText(s.lastVerified), tookText(s.took)) : QString();
                verifiable = true;
                switch (s.state) {
                case State::Waiting:
                    status = s.lastVerified ? QStringList {itemsText(s.items), walked}.join(u" · "_s) : tr("稍后开始索引");
                    break;
                case State::Verifying:
                    tone = u"busy"_s;
                    busy = true;
                    status = s.lastVerified ? tr("正在核对… · %1").arg(itemsText(s.items)) : tr("正在建立索引…");
                    break;
                case State::Ready: {
                    tone = u"ok"_s;
                    QStringList parts {itemsText(s.items), walked};
                    if (s.failed > 0)
                        parts.push_back(tr("其中 %n 个文件夹读不了", "", static_cast<int>(s.failed)));
                    status = parts.join(u" · "_s);
                    break;
                }
                case State::NotFound:
                    tone = u"error"_s;
                    status = tr("找不到这个文件夹");
                    break;
                case State::Unreadable:
                    tone = u"error"_s;
                    status = tr("读不了（没有权限）");
                    break;
                case State::Excluded:
                    tone = u"warn"_s;
                    verifiable = false;
                    status = tr("在“不搜索的文件夹”里，不会索引");
                    break;
                case State::Offline:
                    verifiable = false;
                    status = tr("所在的磁盘现在不在，接上后再索引");
                    break;
                case State::WholeDrive:
                    tone = u"ok"_s;
                    verifiable = false;
                    status = tr("整个磁盘都索引");
                    break;
                }
                if (!s.watching && (s.state == State::Ready || s.state == State::Waiting))
                    status += u'\n' + tr("没有实时更新：改动等下次核对时补上");
            }
        } else {
            tone = u"ok"_s;
            status = tr("已包含在整盘索引中，无需重复扫描");
        }
        list.append(QVariantMap {
            {u"path"_s, path},
            {u"resolved"_s, resolved},
            {u"name"_s, name},
            {u"tone"_s, tone},
            {u"status"_s, status},
            {u"busy"_s, busy},
            {u"verifiable"_s, verifiable && !busy},
            {u"network"_s, network},
            {u"linked"_s, linked},
            {u"signIn"_s, false},
            {u"suspect"_s, false},
        });
    }
    return list;
}

QVariantList SettingsEditor::commonFolders() const
{
    const std::vector<std::wstring>& keys = folderKeys();
    QVariantList list;
    for (const Settings::KnownFolder& k : m_knownFolders) {
        if (k.network) {
            // On a server: offered for 网络共享, unless a share added has it.
            const QString share = Settings::sharePath(k.path);
            if (share.isEmpty() || std::ranges::any_of(m_settings.shares, [&](const NetworkShare& s) {
                    return unc::contains(s.path.toStdWString(), share.toStdWString())
                        || webdav::rootHolds(s.path.toStdWString(), share.toStdWString());
                }))
                continue;
        } else if (const std::wstring key = knownKey(k.path);
            std::ranges::any_of(keys, [&](const std::wstring& chosen) { return !chosen.empty() && folderHolds(chosen, key); })) {
            continue; // chosen, or in one that is
        }
        list.append(QVariantMap {{u"name"_s, k.name}, {u"path"_s, k.path}, {u"network"_s, k.network}});
    }
    return list;
}

void SettingsEditor::setFolderStatuses(std::vector<IndexService::FolderStatus> statuses)
{
    // The words of each are what counts ("10 分钟前" moves on by itself).
    const QVariantList before = folders();
    m_folderStatuses = std::move(statuses);
    if (folders() != before)
        emit foldersChanged();
}

void SettingsEditor::retranslateFolders()
{
    m_knownFolders = Settings::knownFolders(); // 桌面 or Desktop: translated as they are read
    emit foldersChanged();
    emit doubleTapActionsChanged();
    emit trayActionsChanged();
}

QString SettingsEditor::addFolder(const QString& text)
{
    bool added = false;
    const QString problem = addFolderTo(m_settings, text, added);
    if (added)
        commit();
    return problem;
}

QString SettingsEditor::addFolderTo(Settings& settings, const QString& text, bool& added)
{
    added = false;
    const QString folder = folderText(text);
    if (folder.isEmpty())
        return {};
    const QString expanded = displayPath(folder);
    if (Settings::isNetworkPath(folder) || Settings::isNetworkPath(expanded))
        return tr("这是网络或 WSL 位置，请在“网络与 WSL”里添加");
    const std::wstring key = Settings::indexFolderPath(folder);
    if (key.empty()) {
        return hasEnvVar(folder) ? tr("环境变量未展开为完整的文件夹路径，请检查变量名")
                                 : tr("请输入完整的文件夹路径，例如 D:\\Work 或 %USERPROFILE%\\Documents");
    }
    if (const QFileInfo info(expanded); !info.isDir())
        return info.exists() ? tr("只能添加文件夹") : tr("找不到这个文件夹");
    std::vector<std::wstring> keys;
    for (const QString& chosen : settings.indexFolders)
        keys.push_back(Settings::indexFolderPath(chosen));
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i].empty())
            continue;
        if (win32::equalsIgnoreCase(keys[i], key))
            return tr("已经添加过了");
        if (folderHolds(keys[i], key) && !hasDirectoryLink(key, keys[i]))
            return tr("已经包含在 %1 里").arg(rawDisplayPath(settings.indexFolders[static_cast<qsizetype>(i)]));
    }
    // One that holds folders added takes their place: none twice.
    QStringList kept;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i].empty() || !folderHolds(key, keys[i]) || hasDirectoryLink(keys[i], key))
            kept.push_back(settings.indexFolders[static_cast<qsizetype>(i)]);
    }
    kept.push_back(folder);
    settings.indexFolders = kept;
    settings.indexFoldersChosen = true; // set now, as the file will have it (Settings::load)
    added = true;
    return {};
}

void SettingsEditor::removeFolder(int index)
{
    if (index < 0 || index >= m_settings.indexFolders.size())
        return;
    m_settings.indexFolders.removeAt(index);
    m_settings.indexFoldersChosen = true; // set now, as the file will have it (Settings::load)
    commit();
}

void SettingsEditor::verifyFolder(int index)
{
    if (index < 0 || index >= m_settings.indexFolders.size())
        return;
    const std::wstring& key = folderKeys()[static_cast<std::size_t>(index)];
    const auto it = std::ranges::find_if(
        m_folderStatuses, [&](const IndexService::FolderStatus& s) { return !key.empty() && win32::equalsIgnoreCase(s.path, key); });
    if (it != m_folderStatuses.end())
        emit folderVerifyRequested(QString::fromStdWString(it->path));
}

bool SettingsEditor::isNetworkFolder(const QString& text) const
{
    const QString folder = folderText(text);
    return Settings::isNetworkPath(folder) || Settings::isNetworkPath(displayPath(folder));
}

QString SettingsEditor::localPath(const QString& text) const
{
    return folderText(text);
}

QString SettingsEditor::pickFolder(const QString& title)
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    return shell::pickFolder(owner, title);
}

QString SettingsEditor::resolveEnvPath(const QString& text) const
{
    return resolvedEnvPath(text);
}

void SettingsEditor::listServerShares(const QString& server)
{
    const QString host = serverOf(u"\\\\"_s + server);
    if (host.isEmpty())
        return;
    // NetShareEnum waits long for a server that is not there: first a quick look.
    std::thread([guard = QPointer(this), host] {
        QStringList found;
        QString problem;
        bool signIn = false;
        if (unc::isWslHost(host.toStdWString())) {
            for (const auto& d : wsl::distributions())
                found.append(QString::fromStdWString(d.name));
            if (found.isEmpty())
                problem = tr("这台电脑还没有安装 WSL 发行版");
        } else if (!serverAnswers(host.toStdWString())) {
            problem = tr("连不上 %1（已关机、不在同一网络，或 VPN 没连）")
                          .arg(QString::fromStdWString(webdav::displayHost(host.toStdWString())));
        } else if (webdav::parseHost(host.toStdWString())) {
            // WebDAV has no list of shares (NetShareEnum is SMB's): the folder's own address, then.
            problem = tr("WebDAV 服务器列不出共享的文件夹，请直接粘贴文件夹的网址（http:// 或 https:// 开头）");
        } else {
            unsigned long error = 0;
            for (const std::wstring& name : share::listShares(host.toStdWString(), &error))
                found.append(QString::fromStdWString(name));
            if (found.isEmpty()) {
                const share::Problem p = share::classify(error, true);
                signIn = p == share::Problem::NeedsSignIn || p == share::Problem::Denied
                    || p == share::Problem::GuestBlocked;
                if (p == share::Problem::GuestBlocked || p == share::Problem::Signing || p == share::Problem::Smb1Only)
                    problem = problemText({.path = L"\\\\" + host.toStdWString(), .problem = p, .error = error});
                else
                    problem = signIn ? tr("%1 要先登录才能列出共享").arg(host)
                        : error  ? tr("%1 没有列出共享（错误 %2）；可以直接输入共享的路径").arg(host).arg(error)
                                 : tr("%1 上没有共享文件夹").arg(host);
            }
        }
        QMetaObject::invokeMethod(qApp, [guard, host, found, problem, signIn] {
            if (guard)
                emit guard->serverSharesListed(host, found, problem, signIn);
        });
    }).detach();
}

void SettingsEditor::signInToServer(const QString& server)
{
    const QString host = serverOf(u"\\\\"_s + server);
    if (!host.isEmpty())
        emit signInRequested(u"\\\\"_s + host);
}

void SettingsEditor::setSignedIn(const QString& path, const QString& problem)
{
    emit signedIn(path, problem);
}

bool SettingsEditor::isDefault() const
{
    Settings defaults = Settings::defaults();
    defaults.backupFolder = m_settings.backupFolder; // kept by restoreDefaults()
    defaults.settingsSync = m_settings.settingsSync; // no change of a preference; restoreDefaults() turns it off
    defaults.settingsSyncFavorites = m_settings.settingsSyncFavorites; // this computer's, kept
    // The known folders taken for good (Settings::chooseDefaultIndexFolders) are still the defaults.
    defaults.indexFoldersChosen = m_settings.indexFoldersChosen;
    return m_settings == defaults;
}

void SettingsEditor::addExcludedFolder()
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString folder = shell::pickFolder(owner, tr("选择不需要搜索的文件夹"));
    if (!folder.isEmpty())
        addExcludedPath(folder);
}

QString SettingsEditor::addExcludedPath(const QString& text)
{
    bool added = false;
    const QString problem = addExcludedPathTo(m_settings, text, added);
    if (added)
        commit();
    return problem;
}

QString SettingsEditor::addExcludedPathTo(Settings& settings, const QString& text, bool& added)
{
    added = false;
    const QString folder = folderText(text);
    if (folder.isEmpty())
        return {};
    const bool env = hasEnvVar(folder);
    const QString expanded = rawDisplayPath(displayPath(folder));
    const auto isAbsolutePath = [](const QString& p) {
        if (p.size() >= 2 && p[1] == u':' && p[0].isLetter() && (p.size() == 2 || p[2] == u'\\'))
            return true;
        if (p.startsWith(u"\\\\"_s) && p.size() > 2 && p[2] != u'\\')
            return true;
        return false;
    };
    if (!env && !isAbsolutePath(expanded)) {
        if (!folder.contains(u'\\') && !folder.contains(u':'))
            return tr("请输入完整路径或环境变量路径；按文件夹名跳过请到“名称和类型”里添加");
        return tr("请输入完整的文件夹路径，例如 D:\\Cache 或 %TEMP%");
    }
    const bool candidateResolved = !hasEnvVar(expanded);
    const std::wstring candidateKey = candidateResolved ? excludedCompareKey(folder) : std::wstring();
    for (const QString& existing : settings.excludedPaths) {
        if (rawDisplayPath(existing).compare(folder, Qt::CaseInsensitive) == 0)
            return tr("已经添加过了");
        if (candidateResolved) {
            const QString existingExpanded = rawDisplayPath(displayPath(existing));
            if (!hasEnvVar(existingExpanded) && win32::equalsIgnoreCase(excludedCompareKey(existing), candidateKey))
                return tr("已经添加过了");
        }
    }
    settings.excludedPaths.append(folder);
    added = true;
    return {};
}

bool SettingsEditor::removeExcludedPathFrom(Settings& settings, const QString& text)
{
    const QString folder = folderText(text);
    for (qsizetype i = 0; i < settings.excludedPaths.size(); ++i) {
        if (rawDisplayPath(settings.excludedPaths[i]).compare(folder, Qt::CaseInsensitive) == 0) {
            settings.excludedPaths.removeAt(i);
            return true;
        }
    }
    return false;
}

bool SettingsEditor::removeExcludedFolder(const QString& text)
{
    if (!removeExcludedPathFrom(m_settings, text))
        return false;
    commit();
    return true;
}

void SettingsEditor::removeExcludedPath(int index)
{
    if (index < 0 || index >= m_settings.excludedPaths.size())
        return;
    m_settings.excludedPaths.removeAt(index);
    commit();
}

bool SettingsEditor::addExcludedName(const QString& name)
{
    const QString value = Settings::excludedFolderName(name);
    if (value.isEmpty() || containsIgnoreCase(m_settings.excludedNames, value))
        return false;
    m_settings.excludedNames.append(value);
    commit();
    return true;
}

void SettingsEditor::removeExcludedName(int index)
{
    if (index < 0 || index >= m_settings.excludedNames.size())
        return;
    m_settings.excludedNames.removeAt(index);
    commit();
}

bool SettingsEditor::addExcludedTypes(const QString& text)
{
    if (!addExtensions(m_settings.excludedTypes, text))
        return false;
    commit();
    return true;
}

void SettingsEditor::removeExcludedType(int index)
{
    if (index < 0 || index >= m_settings.excludedTypes.size())
        return;
    m_settings.excludedTypes.removeAt(index);
    commit();
}

bool SettingsEditor::addExcludedFileNames(const QString& text)
{
    bool added = false;
    for (const QString& pattern : Settings::fileNamePatterns(text)) {
        if (m_settings.excludedFileNames.contains(pattern, Qt::CaseInsensitive))
            continue;
        m_settings.excludedFileNames.append(pattern);
        added = true;
    }
    if (added)
        commit();
    return added;
}

void SettingsEditor::removeExcludedFileName(int index)
{
    if (index < 0 || index >= m_settings.excludedFileNames.size())
        return;
    m_settings.excludedFileNames.removeAt(index);
    commit();
}

bool SettingsEditor::addContentExtensions(const QString& text)
{
    bool added = false;
    for (const QString& ext : Settings::contentExtensionList(text)) {
        if (containsIgnoreCase(m_settings.contentExtensions, ext))
            continue;
        m_settings.contentExtensions.append(ext);
        added = true;
    }
    if (added)
        commit();
    return added;
}

void SettingsEditor::removeContentExtension(int index)
{
    if (index < 0 || index >= m_settings.contentExtensions.size())
        return;
    m_settings.contentExtensions.removeAt(index);
    commit();
}

void SettingsEditor::restoreDefaults()
{
    if (isDefault())
        return;
    // Backups go on: the settings before this are in them.
    const QString backupFolder = m_settings.backupFolder;
    const bool syncFavorites = m_settings.settingsSyncFavorites; // this computer's, for when sync is on again
    const bool sharesChangedToo = !m_settings.shares.isEmpty() || m_settings.networkScanScheduled != Settings::defaults().networkScanScheduled
        || m_settings.networkScanFrom != Settings::defaults().networkScanFrom
        || m_settings.networkScanUntil != Settings::defaults().networkScanUntil;
    m_settings = Settings::defaults();
    m_settings.backupFolder = backupFolder;
    m_settings.settingsSyncFavorites = syncFavorites;
    commit();
    if (sharesChangedToo)
        emit sharesChanged();
}

void SettingsEditor::openDataFolder()
{
    shell::open(Settings::dataDir());
}

void SettingsEditor::cleanUpAndQuit()
{
    // A process of its own: it asks this one to quit first, so that nothing
    // is written again behind it.
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), {u"--uninstall-cleanup"_s, u"--show-result"_s}))
        qWarning() << "Cleanup: could not start";
}

void SettingsEditor::exportDiagnostics()
{
    if (m_diagnosticsBusy)
        return;
    m_diagnosticsBusy = true;
    m_diagnosticsStatus.clear();
    emit diagnosticsChanged();
    emit diagnosticsExportRequested();
}

void SettingsEditor::finishDiagnosticsExport(const QString& error)
{
    m_diagnosticsBusy = false;
    m_diagnosticsStatus = error.isEmpty() ? tr("诊断包已生成，把 WinShun-diagnostics.zip 发给开发者即可") : error;
    emit diagnosticsChanged();
}

void SettingsEditor::learnDialogRule()
{
    if (!m_dialogRuleLearning)
        emit dialogRuleLearnRequested();
}

void SettingsEditor::openDialogRules()
{
    emit dialogRulesFileRequested();
}

void SettingsEditor::setDialogRuleStatus(const QString& text, bool learning)
{
    if (m_dialogRuleStatus == text && m_dialogRuleLearning == learning)
        return;
    m_dialogRuleStatus = text;
    m_dialogRuleLearning = learning;
    emit dialogRuleStatusChanged();
}

bool SettingsEditor::chooseBackupFolder()
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString folder = shell::pickFolder(owner, tr("选择备份文件夹（可以选同步盘里的文件夹）"));
    if (!folder.isEmpty() && folder != m_settings.backupFolder) {
        m_settings.backupFolder = folder;
        commit();
    }
    return !m_settings.backupFolder.isEmpty();
}

void SettingsEditor::setBackupKeep(int keep)
{
    if (m_settings.backupKeep == keep || (keep != 3 && keep != 5 && keep != 10))
        return;
    m_settings.backupKeep = keep;
    commit();
}

void SettingsEditor::stopBackups()
{
    if (m_settings.backupFolder.isEmpty())
        return;
    m_settings.backupFolder.clear();
    commit();
}

void SettingsEditor::setIndexFolderState(const IndexFolderState& state)
{
    if (m_indexFolderState == state)
        return;
    m_indexFolderState = state;
    emit indexFolderChanged();
}

void SettingsEditor::chooseIndexFolder()
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString picked = shell::pickFolder(owner, tr("选择存放索引的文件夹"));
    if (picked.isEmpty())
        return;
    // An empty folder, or one with the index in it, is used as it is. In any
    // other the files get a WinShun folder of their own: they never mix with
    // other files, and leaving it out of searches hides nothing else.
    const QString folder = QDir::cleanPath(QDir::fromNativeSeparators(picked));
    const auto same = [&](const QString& other) {
        return folder.compare(QDir::fromNativeSeparators(other), Qt::CaseInsensitive) == 0;
    };
    const bool asItIs
        = same(Settings::dataDir()) || same(m_indexFolderState.folder) || indexfolder::onlyIndexFiles(folder);
    setIndexFolder(asItIs ? folder : QDir(folder).filePath(u"WinShun"_s));
}

void SettingsEditor::setIndexFolder(const QString& folder)
{
    // The default place is kept as nothing: it follows %LOCALAPPDATA%.
    QString value = QDir::cleanPath(QDir::fromNativeSeparators(folder.trimmed()));
    if (value.compare(QDir::fromNativeSeparators(Settings::dataDir()), Qt::CaseInsensitive) == 0)
        value.clear();
    if (m_settings.indexFolder == value)
        return;
    m_settings.indexFolder = value;
    commit();
}

void SettingsEditor::openIndexFolder()
{
    shell::open(m_indexFolderState.folder);
}

void SettingsEditor::openUrl(const QString& url)
{
    shell::openUrl(url);
}

void SettingsEditor::copyText(const QString& text)
{
    shell::copyText(text);
}

void SettingsEditor::refreshOnReturn()
{
    refreshTaskbarState();
    refreshFileManagers();
    refreshArkePreview(); // back from pasting it there
    refreshNumberKeys();
    refreshDoubleCtrlClash();
    refreshOpusFolderMenu();
    m_cli->refresh(); // the PATH changed in a terminal or another program
}

void SettingsEditor::refreshOnReturnAsync(bool full, bool knownPlaces)
{
    if (m_returnRefreshInFlight) {
        m_returnRefreshPending = true;
        m_returnRefreshPendingFull = m_returnRefreshPendingFull || full;
        m_returnRefreshPendingKnownPlaces = m_returnRefreshPendingKnownPlaces || knownPlaces;
        return;
    }
    m_returnRefreshInFlight = true;
    const std::wstring button = taskbarButton();
    const QString arkeProg = arkePreviewProgram();
    const bool needDoubleCtrl = (m_settings.doubleCtrl && m_settings.doubleTapKey == u"ctrl")
        || tapkey::family(m_settings.clipboardDoubleTap) == u"ctrl";
    const bool checkOpus = m_opusFolderMenu != u"busy";
    const QString opusLeft = checkOpus ? opusFolderMenuCommand() : QString();
    const QString opusMiddle = checkOpus ? opusFolderMenuCommand(true) : QString();

    struct ReturnSnapshot {
        bool taskbarPinned = false;
        bool windowsSearchShown = true;
        bool windowsSearchInSettings = true;
        bool searchBoxCanChooseSide = true;
        QStringList fileManagers;
        bool arkePreviewConnected = false;
        bool hasDoubleCtrl = false;
        QString powerToysCtrl;
        bool pulseCtrl = false;
        bool hasOpus = false;
        OpusProbeResult opus;
        bool hasMcp = false;
        QVariantList mcpClients;
        QString mcpRelayPath;
        bool hasSkill = false;
        QString skillFile;
        bool skillThere = false;
        bool hasKnownPlaces = false;
        std::vector<unc::Known> knownShares;
        std::vector<wsl::Distribution> knownWsl;
        std::vector<Settings::KnownFolder> knownFolders;
    };

    QThreadPool::globalInstance()->start([guard = QPointer<SettingsEditor>(this), full, knownPlaces, button, arkeProg,
                                             needDoubleCtrl, checkOpus, opusLeft, opusMiddle] {
        ReturnSnapshot snap;
        {
            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            snap.taskbarPinned = taskbar::buttonPinned(button);
            if (SUCCEEDED(com))
                ::CoUninitialize();
        }
        snap.windowsSearchShown = taskbar::windowsSearchShown();
        snap.windowsSearchInSettings = taskbar::windowsSearchInSettings();
        snap.searchBoxCanChooseSide = taskbar::isWindows11() || taskbar::classicIconsCentred();

        for (const auto& [kind, name] : filemanager::kSettingNames) {
            if (filemanager::installed(kind))
                snap.fileManagers.append(QString::fromLatin1(name));
        }
        if (snap.fileManagers.contains(u"arke"_s)) {
            const QString set = filemanager::arkeSettings().value(u"external_preview").toString();
            snap.arkePreviewConnected = pathtext::arkePreviewMatches(set, arkeProg);
        }
        snap.hasDoubleCtrl = true;
        if (needDoubleCtrl) {
            snap.powerToysCtrl = findMyMouseCtrl();
            snap.pulseCtrl = pulseTakesDoubleCtrl();
        }
        if (checkOpus) {
            snap.hasOpus = true;
            snap.opus = probeOpusFolderMenu(opusLeft, opusMiddle);
        }
        if (full) {
            snap.hasMcp = true;
            snap.mcpClients = mcpclients::toVariant(mcpclients::detect());
            snap.mcpRelayPath = mcpclients::relayPath();
        } else {
            snap.hasSkill = true;
            snap.skillFile = mcpclients::skillPath();
            snap.skillThere = QFileInfo::exists(snap.skillFile);
        }
        if (knownPlaces) {
            snap.hasKnownPlaces = true;
            snap.knownShares = unc::knownShares();
            snap.knownWsl = wsl::distributions();
            snap.knownFolders = Settings::knownFolders();
        }

        if (QCoreApplication* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(app, [guard, snap = std::move(snap)]() mutable {
                if (!guard)
                    return;
                guard->m_returnRefreshInFlight = false;
                guard->applyTaskbarState(snap.taskbarPinned, snap.windowsSearchShown,
                    snap.windowsSearchInSettings, snap.searchBoxCanChooseSide);
                guard->applyFileManagers(snap.fileManagers);
                guard->applyArkePreview(snap.arkePreviewConnected);
                if (snap.hasDoubleCtrl)
                    guard->applyDoubleCtrlClash(snap.powerToysCtrl, snap.pulseCtrl);
                if (snap.hasOpus)
                    guard->applyOpusFolderMenu(snap.opus.state, snap.opus.taken, snap.opus.running);
                if (snap.hasMcp)
                    guard->applyMcpClients(std::move(snap.mcpClients), std::move(snap.mcpRelayPath));
                else if (snap.hasSkill)
                    guard->applySkillState(snap.skillFile, snap.skillThere);
                if (snap.hasKnownPlaces) {
                    guard->applyKnownPlaces(std::move(snap.knownShares), std::move(snap.knownWsl),
                        std::move(snap.knownFolders));
                }
                if (std::exchange(guard->m_returnRefreshPending, false)) {
                    const bool nextFull = std::exchange(guard->m_returnRefreshPendingFull, false);
                    const bool nextPlaces = std::exchange(guard->m_returnRefreshPendingKnownPlaces, false);
                    guard->refreshOnReturnAsync(nextFull, nextPlaces);
                }
            }, Qt::QueuedConnection);
        }
    });
}

void SettingsEditor::windowActivated()
{
    if (m_opening)
        return; // finishOpening() reads it all, after the first frame
    if (m_lastReturnRefresh.isValid() && m_lastReturnRefresh.elapsed() < 2000)
        return; // rapid focus bounces (tooltips, popups, Alt-Tab) skip redundant probes
    m_lastReturnRefresh.restart();
    refreshNumberKeys();
    m_cli->refresh();
    refreshOnReturnAsync(false, false);
}

void SettingsEditor::finishOpening()
{
    m_opening = false;
    m_lastReturnRefresh.restart();
    const bool refreshPlaces = !std::exchange(m_knownPlacesFresh, false);
    refreshNumberKeys();
    m_cli->refresh();
    refreshOnReturnAsync(true, refreshPlaces);
}

void SettingsEditor::applyKnownPlaces(std::vector<unc::Known> shares, std::vector<wsl::Distribution> wsl,
    std::vector<Settings::KnownFolder> folders)
{
    const QVariantList prevShares = knownShares();
    const QVariantList prevDistros = wslFolders();
    const QVariantList prevCommon = commonFolders();
    m_knownShares = std::move(shares);
    m_knownWsl = std::move(wsl);
    m_knownFolders = std::move(folders);
    if (knownShares() != prevShares || wslFolders() != prevDistros)
        emit sharesChanged();
    if (commonFolders() != prevCommon)
        emit foldersChanged();
}

void SettingsEditor::refreshKnownPlaces()
{
    applyKnownPlaces(unc::knownShares(), wsl::distributions(), Settings::knownFolders());
}

void SettingsEditor::forgetMessages()
{
    if (!m_diagnosticsBusy && !m_diagnosticsStatus.isEmpty()) {
        m_diagnosticsStatus.clear();
        emit diagnosticsChanged();
    }
    if (!m_clipboardImporting && !m_clipboardImportMessage.isEmpty()) {
        m_clipboardImportMessage.clear();
        emit clipboardImportChanged();
    }
    if (m_clipboardBackupStays) {
        m_clipboardBackupStays = false; // seen this once
    } else if (!m_clipboardBackupBusy && !m_clipboardBackupMessage.isEmpty()) {
        m_clipboardBackupMessage.clear();
        emit clipboardBackupChanged();
    }
    if (!m_mcpSkillBusy)
        setMcpMessage({});
    m_plugins->clearMessage();
    m_favorites->clearMessage();
    m_cli->clearMessage();
}

} // namespace ws

#include "moc_SettingsEditor.cpp"
