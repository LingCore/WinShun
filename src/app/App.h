#pragma once

#include "PictureEdits.h"
#include "AiSettings.h"
#include "FrameReveal.h"
#include "PinnedStacking.h"
#include "Settings.h"
#include "TriggerJournal.h"
#include "Win32Util.h"
#include "CopySound.h"
#include "platform/ClipboardWatcher.h"
#include "platform/CopilotKey.h"
#include "platform/HoldWatch.h"
#include "platform/HotPages.h"
#include "platform/InputMode.h"
#include "platform/KeyListener.h"
#include "platform/KeyRouter.h"
#include "platform/NumberKeys.h"
#include "platform/TaskbarSearch.h"
#include "platform/TaskbarSearchBox.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QTimer>
#include <QTranslator>
#include <QVariantMap>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

class QImage;
class QQmlApplicationEngine;
class QQmlEngine;
class QQuickItem;
class QQuickWindow;
class QScreen;
class QWinEventNotifier;

namespace ws {

namespace preview { struct DoubleTapActionsProbe; struct IdleOpenProbe; struct ForegroundUseProbe; struct ClipboardAnimationProbe; struct SearchShadowProbe; struct LauncherSettingsProbe; struct EntryHotkeyProbe; struct CommandHotkeyProbe; }

namespace admintap { enum class Listener : std::uint8_t; }
namespace filemanager { enum class Kind; }

namespace piedrop {
class FileOperations;
}

class AppCatalog;
class ClipImportJob;
class ClipStore;
class Clipboard;
class ClipboardDisplay;
class PluginUiManager;
class ServiceCaptureSurface;
class OcrPackage;
class PluginCommands;
class PluginSettings;
class ComWorker;
class DialogBar;
class DialogJump;
class DialogMemory;
class DialogRuleStore;
class Favorites;
class FilePreview;
class QuickLook;
class DropPie;
class DropPieHelper;
class FolderMenu;
class KeyPresser;
class SystemCatalog;
class History;
class IndexService;
class IdleTrim;
class UiStallWatch;
class CpuBusyWatch;
class KeyListener;
class PointerWatch;
class ServiceDialogNav;
class ServiceKeyListener;
class TriggerJournal;
enum class TriggerSource : std::uint8_t;
namespace win {
enum class Front : std::uint8_t;
class SelectionMark;
}
class Launcher;
class MessageWindow;
class PluginHotkeys;
class MissingFiles;
class NetworkNotifier;
class Onboarding;
class Placement;
class SavedWindowSize;
class SearchEngine;
class SettingsEditor;
class Switches;
class SwitchPlugin;
class TypeToSearch;
class EverythingServer;
class LauncherKeysWatch;
class Updater;
class BackgroundStatus;
class HealthMonitor;
class PluginUpdates;
class Backup;
class SettingsSync;
class VolumeNotifier;
class WindowFrame;
namespace win {
class TextCaret;
}
namespace mcp {
class McpServer;
class ToolHost;
struct Policy;
struct Services;
struct ScreenshotRequest;
struct ScreenshotTaken;
enum class SettingsAnswer : int;
struct ToolResult;
struct SettingsQuery;
struct SettingsPlan;
struct SettingsApply;
struct SettingsAsk;
}
namespace ntfs {
class ServiceVolumeAccess;
enum class ServiceState;
}
namespace winshunuri {
struct Request;
}
namespace plugin {
class AiBridge;
class Host;
class Tools;
}

// Wires the pieces together and owns their lifetimes: settings, index,
// search engine, the QML window, tray icon and global hotkeys.
class App : public QObject {
    Q_OBJECT
    friend struct preview::DoubleTapActionsProbe;
    friend struct preview::IdleOpenProbe;
    friend struct preview::ForegroundUseProbe;
    friend struct preview::ClipboardAnimationProbe;
    friend struct preview::SearchShadowProbe;
    friend struct preview::LauncherSettingsProbe;
    friend struct preview::EntryHotkeyProbe;
    friend struct preview::CommandHotkeyProbe;

public:
    struct StartOptions {
        bool background = false; // start in the tray without showing the window
        // Started by Setup while its last page is up (--setup-page): the
        // welcome guide, if it is still to come, waits for Finish to ask for it.
        bool setupPage = false;
        QString query;
        bool settings = false; // open the settings window
        QString settingsAt; // there (SettingsWindow.showPlace), after a restart from the settings
        bool clipboardDisplayProbe = false; // isolated runtime QA only; never claims UIAccess
        // Isolated runtime QA only: the settings window shown without being
        // activated or brought to the front (no input of any kind is sent).
        bool settingsProbe = false;
        // Isolated runtime QA only: the pipe AI clients and ws are served on,
        // in place of the user's (which their own Win顺 may be serving).
        QString mcpPipe;
        // 管理员直读 wants administrator rights, put off while an in-app
        // update's helper waits for this copy (main.cpp, GitHub #274).
        bool elevateAfterUpdate = false;
    };
    // How the settings window last opened (written to the diagnostics journal
    // as "settings-open", read by the runtime probe): made or shown again,
    // and the milliseconds from showSettings() to its first frame.
    struct SettingsOpening {
        int count = 0;
        bool reused = false;
        qint64 firstFrameMs = -1; // -1 until drawn
    };
    const SettingsOpening& settingsOpening() const { return m_settingsOpening; }
    // How long after the settings window was closed its pages are put away
    // (half a minute); shorter for a probe that looks at it.
    void setSettingsUnloadAfter(int ms)
    {
        m_settingsUnloadMs = ms;
        m_settingsUnload.setInterval(ms);
    }

    App();
    ~App() override;

    bool start(const StartOptions& options);
    void handleCommand(const QString& command); // from a second instance
    // A winshun:// link (GitHub #358, core/WinShunUri.h): the search box with its words typed, or the
    // settings. Nothing is opened or run: the link is from a web page, a note or a script.
    void openLink(const QString& link);

    // byShortcut: the custom key or the double tap (ShortcutAgain);
    // pressedAt: when, on the 64-bit tick clock (now if not known): a press
    // made before the window was there to be seen does not close it (seenBy,
    // GitHub #111).
    void toggleLauncher(bool byShortcut = false, std::optional<std::uint64_t> pressedAt = std::nullopt);
    void toggleClipboard(std::optional<std::uint64_t> pressedAt = std::nullopt); // the clipboard window (Win+V)
    // With `spot`, over the taskbar, as Windows' own search (taskbar::);
    // `inBox`: over Win顺's box there, its field drawn in the box when the
    // box is wide enough for it.
    // `on`: the screen to open on (typed in an Explorer window there), else
    // the one under the mouse. `avoid`: the window typed in, which it opens
    // beside; `inside`: in its bottom right corner instead (Placement::avoidNative).
    // `orInto` (screen pixels): where it goes instead when it cannot keep
    // clear of `avoid`, in that corner within `avoid`'s client area: File
    // Explorer's file list (folderview::explorerFileList, GitHub #203).
    void showLauncher(const QString& query = {}, const std::optional<taskbar::Spot>& spot = {}, bool inBox = false,
        QScreen* on = nullptr, HWND avoid = nullptr, bool inside = false, const RECT& orInto = {}, bool asPanel = false);
    void showSearchPanel();
    void panelHotkey(std::optional<std::uint64_t> pressedAt);
    void settingsHotkey();
    // Where folder typing came from (TypeToSearch): File Explorer (its
    // tab), Directory Opus (its file display) or OneCommander / Arke (its window;
    // `list`: its file list on the screen, empty when not known).
    enum class TypingIn { Explorer, Opus, OneCommander, Arke };
    static QString typingManager(TypingIn in);
    void showFolderSearch(HWND root, HWND tab, TypingIn in, const QString& folder, const RECT& list = {});
    void hideLauncher();
    // The launcher as the search panel (Launcher::panel): the window sized
    // for it (Placement::enterPanel) and resizable, or back as the box at
    // its spot (or over the taskbar it came from). Opening anew is always
    // the box: the panel is a mode its user asks for. Hidden as the panel,
    // it goes back quietly.
    void setPanel(bool on, bool opening = false, QScreen* target = nullptr);
    void togglePanel();
    void expandOnAgain(); // the footer's 启用: the shortcut pressed again expands, kept in the settings
    // Launcher::pinned changed. Pinned over Win顺's box on the taskbar, the
    // field comes back into the window and the box goes idle (as for the
    // panel): the window stays where it stands, a window of its own now.
    void launcherPinnedChanged();
    // Pinned, a window of its own (GitHub #418): on the taskbar and in
    // Alt+Tab, minimized and back as any other (win::setTaskbarWindow), and
    // topmost only with Settings::pinnedOnTop, and not while it stands back
    // for what was just opened from it (PinnedStacking). Else over every
    // window (its WindowStaysOnTopHint), and none of the rest.
    void applyLauncherPin();
    void launcherOpenedSomething(); // pinned: see PinnedStacking
    // --dump <file> from another copy (tests): the launcher's state and rows as JSON.
    void dumpLauncher(const QString& file) const;
    void showClipboard();
    // `at`: where it opens (its showPage, showPlace …), called before it is shown:
    // the page wanted is the one made for the first frame, not the first page too.
    void showSettings(const std::function<void(QQuickWindow*)>& at = {});
    void showUpdate(); // the settings window with the update dialog
    // Set by "重新启动" in the tray menu or the settings window: the command
    // line for the new copy, which main() starts once this one has let go,
    // and what it runs with: as this one, as administrator (UAC asks once:
    // the 管理员直读 mode chosen, GitHub #21), or with the user's normal
    // rights (that mode left while running elevated).
    enum class Elevation { Same, Elevated, Unelevated };
    std::optional<QStringList> restartArguments() const { return m_restartArguments; }
    QString pluginMoveTarget() const { return m_pluginMoveTarget; }
    QString runningLanguage() const { return m_language; }
    Elevation restartElevation() const { return m_restartElevation; }

    // Called from SettingsNotice.qml, so public: QML leaves out private
    // Q_INVOKABLE methods (a connect by index, as for the cards' answers,
    // does not).
    // The notice's 撤销: puts back what the batch changed, where it is still
    // what AI set; {ok, text} (text: what to tell the user).
    Q_INVOKABLE QVariantMap undoSettingsBatch(quint64 batchId);
    // Its 打开设置: the settings window at that setting (a key).
    Q_INVOKABLE void showSettingsFor(const QString& key);
    Q_INVOKABLE void restartExplorer(); // so that Win+V and Win+S change hands now

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool startRuntime(const StartOptions& options, bool firstRun, bool clipboardIsNew, bool fromOnboarding = false);
    void showSettingsNow(const std::function<void(QQuickWindow*)>& at = {});
    void unloadClosedSettings();
    bool settingsShown() const; // the settings window on show (it is kept, hidden, once made)
    void settingsFirstFrame(int opening); // after the first frame of an opening: what waited for it
    // The settings window put pages away: once their objects are gone, what
    // they held goes back.
    void settingsPagesWentAway();
    bool showOnboarding(const StartOptions& options);
    void revealOnboarding(); // the guide's window up and in front
    void finishOnboarding(const StartOptions& options);
    bool createWindow();
    bool createClipWindow();
    QQuickWindow* createPreviewWindow(); // FilePreview's, the first time it is wanted
    QQuickWindow* createQuickLookWindow(); // 空格预览's, likewise
    QQuickWindow* createDialogPreviewWindow(); // DialogBar's preview, likewise (GitHub #836)
    void exportDiagnostics(std::function<void(const QString& error)> done = {});
    QQuickWindow* makePreviewWindow(
        FilePreview& preview, QuickLook* quickLook, std::unique_ptr<WindowFrame>& frame, const QString& sizeGroup);
    bool openWebSearch(const QString& query); // false when the optional provider is unavailable
    void openBrowserUrl(const QString& url);
    const WebShortcuts& activeWebShortcuts() const;
    void applyWebSearch();
    // The screenshot and recording are a plugin of the plugin library
    // (winshun.capture, GitHub #138). What such a plugin, with windows of
    // its own, does with Win顺's: a submenu of the tray menu (trayMenu,
    // asked for as the tray icon is pressed, so the menu waits for nothing),
    // 贴到屏幕 and 编辑 on pictures (`pictures`), a 设置 button on its card
    // (settingsWindow), Win顺's look (appearance).
    void updateScreenshotPlugin();
    void updateCloudBackupPlugin();
    bool screenshotPluginOn() const; // installed, on and allowed: the screenshot history works
    // The plugin on and running that does `verb` ("pin", "edit") with
    // pictures; empty: none, and the entries are not offered.
    QString picturePlugin(const QString& verb) const;
    QString translatorKeyword() const;
    void pluginPicturesChanged(); // which of them are on offer: to the launcher and the clipboard
    // A lent picture's edit is over: its owner hears `pictureEdited` (`saved` false: nothing was written).
    void pictureEdited(const QString& session, const pictureedit::Session& edit, QJsonObject result);
    // 贴到屏幕 / 编辑: an entry of the clipboard history (`clipId`; its
    // picture's file and project) or a picture file (`clipId` 0); `slot`:
    // its place among several pinned at once.
    void pictureAction(const QString& verb, qint64 clipId, const QString& path, bool screenshot, int slot = 0);
    void prefetchTrayMenus();
    void prefetchTrayMenu(const QString& id);
    QJsonObject pluginLook() const; // the look plugin::Host::setAppearance passes on
    void setUpAppTools(); // plugin::Host::setAppTools: what the screenshot plugin asks of Win顺
    // PrtScn taken over by a Win顺 before 0.17 ([Capture] PrintScreenBefore),
    // the screenshot plugin not here to keep it: given back to the Snipping Tool.
    void restorePrintScreen();
    // The screenshot history's keyword as it works now (jt): none without
    // the screenshot plugin, nor when a web search or a favorite has the word.
    QString screenshotKeyword() const;
    void applyScreenshots(); // the keyword to the launcher and the plugins' catalog
    // take_screenshot (MCP): the user is asked on the screen
    // (ScreenshotConfirm.qml); only 允许 takes the picture, on a thread of
    // its own, into a PNG in the temporary folder (never the clipboard).
    void confirmScreenshot(const mcp::ScreenshotRequest& request, std::function<void(mcp::ScreenshotTaken)> done);
    Q_INVOKABLE void screenshotAnswered(int how); // the window's answered(): 1 allowed, 0 refused, -1 no answer
    void onDoubleCtrl(const KeyListener::Tap& tap); // toggleLauncher(), unless a game is played (GameGuard)
    // A press that opens or closes a window of ours reached the GUI thread
    // (the diagnostics journal's "trigger", TriggerJournal); a double tap's
    // also says which listener told of it, and when.
    void beginTrigger(TriggerSource source, std::uint64_t pressedAt, std::optional<TriggerJournal::Told> told = {});
    void openingSeen(TriggerWindow window, bool deferWarmup = false, bool timedOut = false); // m_triggers->seen; warmup runs now or after slideIn
    void finishOpeningWarmup(TriggerWindow window); // IdleTrim index warm + HotPages learning, deferred past slideIn
    void finishDeferredLauncherRefresh(); // deferred catalog/search/share refreshes after reveal
    void journalTapNote(const KeyListener::Note& note);
    // win::bringToFront for a window a press asked for: how, and how long, to the journal.
    win::Front toFront(QWindow* window);
    // Refused: what Windows weighed, as the journal's "front-refused"
    // (GitHub #203). Its own empty input, sent once more, says whether
    // SendInput is what fails.
    void recordFrontRefused(QWindow* window);
    diagnostics::JournalBudget m_frontRefusals;
    const char* rawInputState() const; // the keyboard's Raw Input registration, for the journal
    // `launcherToo`: and the launcher, when the clipboard was under its
    // search box and the keyboard went elsewhere.
    // `why`: for the diagnostics ("clipboard-hidden"), in a word.
    void hideClipboard(bool launcherToo = true, const char* why = "asked");
    // What the clipboard opened over, and when (GetTickCount64): told with
    // why it went (GitHub #452).
    struct ClipOver {
        std::uint64_t at = 0;
        bool fullScreen = false; // a window covering its monitor in front
        bool exclusive = false; // Direct3D's own full screen
        bool focusTaken = false; // so it opened with the focus, the game out of full screen for it
        int takenBack = 0; // the front taken back since (takeClipboardFrontBack, routedForeground)
    };
    ClipOver m_clipOver;
    // It lost the front over a game that left full screen for it, not by its
    // user's doing (panelTakesFrontBack): takes it back. GitHub #452.
    bool takeClipboardFrontBack();
    bool clipboardUnderLauncher() const; // opened from the launcher's search box
    bool clipboardInCharge() const; // shown, the keys its own or through KeyRouter
    // Over another program the clipboard leaves it the focus, its keys come
    // through KeyRouter: from its showing until it goes or takes the focus
    // after all (activateClipboard).
    bool startKeyRouting(HWND target);
    void avoidClipboardShellFlyout(HWND foreground);
    void stopKeyRouting();
    void reapDrainingRouters();
    void routedKey(const KeyRouter::Key& key);
    void routedForeground(HWND window);
    // A copied file's preview beside the clipboard's list took the front (a
    // document's handler clicked, Word as it starts) and the clipboard
    // stayed: another window in front after that, it goes as it would have.
    void clipboardFrontMoved();
    bool m_clipFrontLent = false;
    // Windows refused the launcher the front over another program's window
    // (GitHub #203: every time over Explorer, on one Windows 10), and the
    // keys typed again too: that window keeps the focus, the launcher takes
    // its keys through a KeyRouter of its own, as the clipboard does, from
    // the refusal until it goes, comes to the front after all (a click on
    // it) or another window does; a press elsewhere is as when it loses the
    // focus. The keys TypeToSearch held for it are handed over to it
    // (deliverTyping). Not over the taskbar, the Start menu or another
    // flyout of the shell (they keep their own ways), nor over a program of
    // higher rights (its keys never reach the hook).
    bool startLauncherRouting();
    void stopLauncherRouting();
    bool launcherRouted() const noexcept { return m_launcherRouting.router != nullptr; }
    void launcherRoutedKey(const KeyRouter::Key& key);
    void launcherRoutedForeground();
    void launcherClickedAway();
    // A developer's switch (WINSHUN_TEST_REFUSE_FRONT): the launcher refused
    // the front as on that Windows 10, to try the above where Windows lets
    // it there. "1": never active; "active": the active window of its thread
    // in the background, as a refused SetForegroundWindow leaves it.
    enum class RefuseFront { No, Never, ActiveHere };
    static RefuseFront refuseFrontForTest();
    // The clipboard's hotkey held after it opened the window (GitHub #107,
    // Settings::clipboardHoldToStep, hotkeysteps): its key again moves to an
    // older row, letting go pastes it. Watched (HoldWatch) from the opening
    // press, if it came over a program that keeps the keyboard, until the
    // whole hotkey is let go or something else ends it.
    void armClipboardHold(int hotkey, std::uint64_t pressedAt);
    bool clipboardStepPress(int hotkey); // its WM_HOTKEY: a step (done here), or a press as ever
    void clipboardHoldNote(hotkeysteps::Note note, std::uint64_t at);
    void checkClipboardHold(); // m_holdTimer: the hint a second in; the hook gone quiet
    void endClipboardHold(const char* why); // nothing pasted (any more); the window as it is
    unsigned clipboardNumberMask() const; // the number keys' modifier, as hotkeysteps::numberChord takes it
    // The router takes a digit pressed with the held hotkey's modifiers for
    // the window too, while the hook watches the hold; not otherwise
    // (KeyRouter::setHoldModifiers, GitHub #539).
    void routeHoldDigits();
    void capDrainingWatch(std::uint64_t run); // its drain not over in time (kDrainCapMs)
    // A Shift pressed alone meanwhile (KeyRouter::Callbacks::shiftTapped),
    // meant for a Chinese input method, which none of the routed keys reach:
    // under a Chinese layout the page says that pinyin finds Chinese
    // (Clipboard::pinyinHintRequested). The window keeps off the focus all
    // the same (GitHub #42).
    void clipboardShiftTapped();
    // Taking the focus after all: to type a group's name (with the input
    // method), to hand over to another program.
    void activateClipboard();
    // Pinned (Clipboard::pinned): what would hide the window gives the keys
    // back instead, to the program it pastes into if `giveFocus` and the
    // window has the focus; engaging takes them again, routed from the
    // program in front, which it then pastes into.
    void releaseClipboard(bool giveFocus);
    void engageClipboard();
    void clipboardPinnedChanged();
    void uncloakClipboard(); // its first frame is up
    void prewarmClipboard();
    void finishClipPrewarm();
    QQuickItem* focusedField() const; // a text field of Win顺's own with the keyboard
    void returnToField(QQuickItem* field); // from the clipboard (Clipboard::fieldRequested)
    void updateCompanions(); // our windows that go with a file dialog (DialogJump)
    // Ctrl+1… on the launcher, the dialog bar and the clipboard: which
    // digits are Win顺's own shortcuts (ownNumberDigits), and as one of them
    // comes to the front, the hook that takes the digits other programs hold
    // (numberkeys::Hook, GitHub #175).
    void updateNumberKeys();
    void updateNumberKeyHook();
    void numberKeyHooked(const numberkeys::Hook::Key& key);
    // 1 << n for each digit n whose chord with the number keys `keys`
    // ("ctrl", "alt") is one of Win顺's own shortcuts: the launcher's, the
    // clipboard's, the folder menu's, a plugin's. They stay shortcuts in
    // Win顺's windows too, and those rows show the chord struck through.
    unsigned ownNumberDigits(const QString& keys) const;
    void applySettings(bool initial);
    void stepUiSize(int delta, bool fromDialogBar = false);
    void stepClipboardUiSize(int delta);
    void offerClipboardSpot(); // the clipboard window dragged: keep it there next time?
    void keepClipboardSpot();    void applyKeyListener(bool force = false);
    // GitHub #243: Win顺's plain hotkeys (F1, PrintScreen alone) as the
    // service's UIAccess listener tells of them over an administrator's
    // window, and when which they are changes.
    void onPlainHotkey(std::uint32_t vk, bool sent);
    void plainHotkeysChanged();
    bool m_plainHotkeysPending = false; // plainHotkeysChanged queued
    ClipboardWatcher::Options clipboardOptions() const;
    void applyClipboard(bool initial = false); // the [Clipboard] settings
    void applyClipboardHotkeys(); // Win+V and the other shortcut; where Win+V stands, for the settings
    void applyQuickPasteHotkeys(); // global digits, suspended while Win顺 has the keys
    // Whether Win顺 has the keys: the clipboard up, or a window of its own in
    // front. Qt's focus window alone is not that (a refused activation leaves
    // one active in the background, the browser in front: #195).
    bool quickPasteSuspended() const;
    // The entries' own shortcuts (Clip::hotkey): registered, those that
    // changed only; let go of while the settings record a shortcut. Why one
    // does not work goes beside it in the settings, and to a notification
    // when that is new and the settings are not up.
    void applyEntryHotkeys();
    // The shortcuts of plugins' commands (Settings::commandHotkeys, GitHub
    // #466): registered through m_pluginKeyRelay, those that can be (the
    // plugin on, its command with a keyword in use, the keys nobody
    // else's); why the others do not work goes to the plugin's card
    // (PluginSettings::setCommandHotkeyErrors). commandHotkey: one was
    // pressed: the launcher with the command's keyword typed, the words to
    // go after it; pressed again with that still there, it closes.
    void applyPluginHotkeysSuspended();
    void applyCommandHotkeys();
    void commandHotkey(const QString& keys);
    // The search box with a command's keyword (`typed`) and, after it and
    // selected, the words read for it (Command::shortcutTakesSelection).
    void openCommand(const QString& typed, const QString& words);
    void selectWords(const QString& typed, const QString& words);
    // The favorites' own shortcuts (Favorite::hotkey, GitHub #619), through
    // the same registrar: those whose keys are nobody else's (Win顺's own, an
    // entry's, a command's, a favorite's before it); why the others do not
    // work goes under the favorite in the settings
    // (FavoritesSettings::setHotkeyErrors), and to a notification when that
    // is new and the settings are not up. favoriteHotkey: one was pressed. A
    // folder: the launcher in it, the newest first; pressed again with the
    // box still in it, it closes. Anything else: opened as Enter on its row.
    void applyFavoriteHotkeys();
    // A shortcut being recorded, in the settings or over a result's row: Win顺
    // lets go of its own meanwhile (applyRecordingHotkey, when that changes).
    bool recordingHotkey() const;
    void applyRecordingHotkey();
    void favoriteHotkey(const QString& keys);
    void openPluginFavorite(const QString& path); // as Enter on its row, the launcher shown for one that types words
    // The settings' list of them (SettingsEditor::clipboardEntryHotkeys):
    // [{id, title, detail, hotkey, error}], the one 设置快捷键 is for first
    // listed too while it has no keys yet.
    QVariantList entryHotkeyRows() const;
    // 设置快捷键 on an entry (Clipboard::hotkeyRequested): the settings at
    // its row, recording.
    void showEntryHotkeySettings(qint64 id);
    // Keys recorded for an entry in the settings; empty takes them away.
    void setEntryHotkey(qint64 id, const QString& hotkey);
    void clipCaptured(const ClipCapture& capture);
    void soundCopy(); // 复制提示音, a copy just taken (CopySound)
    void applyTaskbar(bool initial = false); // the [Taskbar] settings: Win+S, typing in the Start menu
    void applyTaskbarHotkeys(); // Win+S and Win+Shift+S; where Win+S stands, for the settings
    // The taskbar button was clicked (`clicked`), or Win+S pressed: the
    // launcher over the taskbar, or away again.
    void toggleAtTaskbar(bool clicked);
    void openWindowsSearch(); // Win+S while it is ours only because Win+Shift+S is (Settings::winShiftS)
    // GitHub #820, for the screenshot plugin's settings (its tool win_shift_s): who has Win+Shift+S now,
    // "windows", "busy" (Explorer restarting), "waiting" (for it to), "taken" (with Win+S, which opens
    // Win顺), "lent" (for the plugin alone); taken for it, "failed" when the registry refuses; and back.
    QString winShiftSState() const;
    QString takeWinShiftS();
    void giveBackWinShiftS();
    void startScreenClip(); // Win+Shift+S, which Explorer gives up with Win+S
    void applyTypeToSearch(); // typing in the Start menu, in Explorer, Ctrl+V there (TypeToSearch), as the settings say
    void applyQuickLook(); // 空格预览, as the settings say (applyTypeToSearch)
    void dropQuickLook();
    void renewFolderWatch(); // Explorer started again: what waits beside its windows, made anew
    void tellTypingPreview(); // the hook: whether 空格预览 is up
    void turnOffSpacePreview(); // asked under a preview
    // Another program's preview (WinShunSearch.exe --preview, GitHub #669):
    // 空格预览's window, there with its setting off too once asked for.
    void previewForProgram(HWND owner, const QString& path);
    void holdPreviewKeys(unsigned keys); // QuickLook::HeldKeys, as hotkeys; none: let go
    void startMenuTyped(); // typed in the Start menu (TypeToSearch): the launcher over the taskbar
    void startTyped(std::uint64_t request); // ... asked first: not for a text box of the menu's own
    // Ctrl+V taken in the Explorer tab or on the desktop `view` (TypeToSearch):
    // WinShunSearch.exe pastes the clipboard there as a file.
    void pasteAsFile(HWND view);
    // Typed in the Explorer window `root` (TypeToSearch): its `tab`'s folder
    // is asked for on a worker, then the launcher opens in that folder, on
    // that window's screen, and the keys follow; with no folder there, the
    // keys go back to Explorer.
    std::optional<QString> hostedPlace(HWND frame, HWND control) const; // 360文件夹's tab: hostedexplorer::place
    void folderTyped(HWND root, HWND tab, TypingIn in, std::uint64_t request);
    void desktopTyped(HWND desktop, HWND focus, bool attached, std::uint64_t request); // typed on the desktop (native or desktop-attached organizer)
    // Typed in the file list of the Open or Save dialog `dialog` the search
    // bar is under (GitHub #686): the keys follow into the bar.
    void dialogTyped(HWND dialog, std::uint64_t request);
    void tellTypingDialog(); // the hook: which dialog that is now (DialogBar::typingDialog)
    // notFileList: typed in OneCommander or Arke elsewhere than a file list (TypeToSearch::giveBack)
    void typingFolderKnown(HWND root, HWND tab, TypingIn in, std::uint64_t request, bool known, const QString& folder,
        const RECT& list = {}, bool notFileList = false);
    void resolveRunContextFolder(); // active folder of m_runContextWindow for ">" run lines (GitHub #626)
    void followTypingSelection();
    void cancelTypingSelection();
    // The file selected in Explorer, framed (GitHub #548): placed by the
    // answer of m_typingWorker, kept there while the launcher is up.
    void placeSelectionMark(const std::optional<RECT>& bounds);
    void followSelectionMark();
    void hideSelectionMark();
    // A folder opened in the launcher (Launcher::setFolderOpener): up from
    // typing in an Explorer tab, that tab goes there and its window comes
    // back to the front, so typing goes on in the new folder (GitHub #39).
    // False otherwise, or with the tab gone: a new window, as from anywhere.
    // `select`: an item in it to select there (Ctrl+Enter, revealInTypingTab).
    bool openInTypingTab(const QString& folder, const QString& select = {});
    // Ctrl+Enter on a file or folder (Launcher::setRevealer): its folder in
    // that tab, the item selected (GitHub #60). False with another file
    // manager set, for a drive, or as openInTypingTab: the usual way.
    bool revealInTypingTab(const QString& path);
    // Win顺's own search box on the taskbar ([Taskbar] SearchBox, taskbar::SearchBox).
    void applySearchBox();
    void setSearchBoxShown(taskbar::SearchBox::Hidden why); // it is on the taskbar (None), or why not
    void setSearchBoxForm(std::optional<taskbar::Form> form); // actual rendered form (none while hidden)
    void setClassicTaskbar(bool classic); // SearchBox::Callbacks::classicChanged
    void updateSearchBoxLook(); // placeholder, accent
    void searchBoxPressed(const taskbar::SearchBox::Press& press);
    void showLauncherInBox(); // the launcher over the box (or, without one shown, over the taskbar)
    // What the launcher's field has, drawn in the box while it is open over it.
    void mirrorField(const QString& text, int cursor, int selectionStart, int selectionEnd, const QString& composition);
    std::optional<QRectF> boxCaretInField() const; // the box's caret, in the field's coordinates
    // Asked for by typing there (startMenuTyped, typingFolderKnown): the
    // keys typed go to it once it is ready for them (searchtyping::handoff,
    // GitHub #103). Looked at again as each part of that comes (activeChanged,
    // the focus object, revealLauncher) and at the cap.
    void deliverTyping();
    // The launcher just opened, its field focused: the input method into its
    // English mode (Settings::englishOnOpen), once an opening, with a brief
    // post-open guard that catches cold-boot async TSF resets until the first
    // user key press; put back as it was on hiding unless the user changed it
    // meanwhile (GitHub #201).
    void armLettersOnOpen();
    void disarmLettersGuard();
    void lettersOnOpen();
    void applyLettersOnOpen(bool forceRecheck);
    void recheckLettersOnOpen();
    void advanceLettersGuard();
    void restoreLauncherInputMode();
    void beginHandoff(const QString& surface); // typed in "start", "explorer", "opus", "onecommander" or "desktop": the launcher comes for the keys
    void endHandoff(); // its diagnostics recorded (one entry each, times alone), its watch over
    void explorerRestarted(bool back); // `back`: the taskbar is
    // Explorer registers its keys once, as it starts: ours with a Win+<letter>
    // that is going back to it are let go of before it does, and registered
    // again by the apply functions once it is up.
    void releaseWinChordsForExplorer();
    void applyWinKeyedHotkeys(); // the launcher's and the folder menu's, either of which may be a Win+S or Win+V
    void giveBackWinKey(const QString& letter); // "S" or "V": out of DisabledHotkeys, whoever put it there
    void setClipboardPaused(bool paused);
    void setContentIndexPaused(bool paused); // the tray menu's 暂停建立内容索引, as the settings' 暂停 / 继续
    void showClipboardSettings(); // the settings window on its 剪贴板 page
    void showShortcutSettings(); // ... on its overview of all shortcuts (the shortcut panels' last row)
    void showWebSettings(); // ... on its 网页搜索 page (a web row's menu)
    void showQuickFilterSettings(const QString& draft); // ... at the quick filters (the + of the panel's chips), `draft` as a new one's query
    void showFileTypeSettings(); // ... on its 结果列表 page, at the file types (the + of the launcher's strip)
    void showUserAppsSettings(); // ... on its 搜索范围 › 便携软件与别名 page (the apps strip's settings button)
    void showFavoriteSettings(const QString& path); // ... on its 收藏夹 page, at that favorite (a row's menu)
    void showPluginUpdates(); // 设置 › 插件库, only the ones with a newer version
    // Text or files to the LAN transfer plugin's device list; its card in the settings while it is not ready.
    // `fromHistory`: chosen in the clipboard history (the plugin says so), else files chosen in Explorer.
    void lanSend(const QString& text, const QStringList& files, bool fromHistory);
    // Explorer's Win顺 命令 › on a file or a folder (GitHub #61): written from the favorites,
    // and one of its commands run with the path chosen.
    void applyMenuCommands();
    void runMenuCommand(const QString& id, const QString& path);
    // A favorite shortcut ("winshun:keys/…", Favorite::pressesKeys) chosen in
    // the launcher or the folder menu: pressed in `target` (KeyPresser).
    void pressFavoriteKeys(const QString& command, const QString& name, HWND target);
    void pinText(const QString& text); // copied words on the screen, by the screenshot plugin (GitHub #388)
    void hangPicture(const QString& file); // Explorer's 挂到晾衣绳 on a picture file, by the same plugin
    void showPluginSettings(const QString& pluginId); // ... on that plugin's card ("winshun:settings")
    // ... where a winshun://settings link says, or a place of Win顺's own (GitHub #601): a plugin's
    // card, an option's row, a page; none of them, the window as it is.
    void showSettingsAt(const winshunuri::Request& request);
    void tryFeature(const QString& what); // 功能一览's 试一下 (SettingsEditor::tryFeature)
    void applyHotkey();
    void recheckHotkeys(const QString& when, bool recordAlways); // registered again after a sleep (GitHub #736)
    void dropPieForSelection(); // the drop pie's own shortcut
    void applyDialogs(); // jump shortcut, search bar and automatic navigation
    void updateDialogHotkey();
    void dropDialogBar();
    void applyFolderMenu(); // the menu on a double click in File Explorer (GitHub #22)
    void applyFolderMenuHotkey(); // ... and on its hotkey, anywhere (GitHub #25)
    void applyPastePlainHotkey(); // 粘贴为纯文本 anywhere (GitHub #408)
    void applyDropPie(); // the favorite folders round the pointer, on the key under Esc with a file held
    void folderMenuHotkey(); // the hotkey was pressed: the menu, the launcher out of the way first
    void excludeFromDialogBar(const QString& app); // "not in this program" from the bar's menu
    void answerAutoJump(const QString& when); // asked under the bar: "open", "back" or "" (DialogBar::autoJumpAnswered)
    bool createBarWindow();
    void reloadSettings();
    void settingsEdited(const Settings& settings);
    void showTrayMenu();
    void restart(const QStringList& arguments, Elevation elevation = Elevation::Same);
    void elevateOnceUpdated(); // StartOptions::elevateAfterUpdate
    void askToElevateAfterUpdate(); // ... when Win顺 was still in use a minute after it (GitHub #400)
    // 索引方式 (Settings::indexAccess, GitHub #21): where the volumes are
    // read from, the index service looked for again while it is wanted and
    // not there, the autostart task's run level kept with the mode.
    void applyAutostartLevel(); // at start: the task's run level follows the mode (and an old elevated task sets the mode, portable)
    // Rewrites the task (`task`: whether it runs Win顺 elevated, as read)
    // when that is not the mode's level, where this process may.
    void reconcileAutostart(const std::optional<bool>& task);
    void setAutostart(bool on); // the settings' switch and the tray menu's item
    void readAutostart(); // the task read again in the background, then shown
    void showAutostart(); // in the settings window, as it is now
    void applyIndexAccess(); // the setting changed: restart with other rights, or switch in place
    void startServiceRetry(); // every 2 s for 30 s after start, then every 5 min
    void probeService(); // on a thread of its own; serviceProbed() on the GUI thread
    void serviceProbed(std::shared_ptr<ntfs::ServiceVolumeAccess> service, bool reached, ntfs::ServiceState state);
    void refreshIndexAccess(); // shown in the settings window
    QString serviceProblem(ntfs::ServiceState state) const; // why the index service is not in use and what happens instead, a sentence for the user
    void installIndexService(bool install); // WinShunService.exe --install / --uninstall, elevated
    // A portable copy's own service older than it (ServiceUpdate.h, GitHub
    // #243): offered in the settings row, and said once a version.
    bool serviceUpdateDue() const;
    void serviceUpdateHint();
    void noGraphicsDriverHint(); // no graphics driver on this PC: said once ever
    // 索引哪些地方 (Settings::indexScope, GitHub #52): only the chosen folders,
    // as the settings and the service have it, when the volumes are walked
    // (`walked`: no way to their MFT and journals, NoVolumeAccess).
    bool foldersInEffect(bool walked) const;
    // The way to the volumes changed: the index takes the chosen folders, or
    // whole disks, as foldersInEffect says now; `told`: the user is told
    // when that changes (the service came or went), not for their own settings.
    // Nothing else when it stays as it was: the service is looked at every
    // few minutes, and the folders' paths are looked up on the disk.
    void applyIndexScope(bool told);
    // Only the chosen folders indexed now: a list never set is taken for good
    // (Settings::chooseDefaultIndexFolders), and saved.
    void takeDefaultIndexFolders();
    void refreshFolderStatuses(); // the chosen folders' cards in the settings window
    void refreshIdleFolders(); // which of the folders chosen in 结果列表 the index does not hold
    // The launcher's notes about what lies outside the chosen folders (GitHub
    // #52): whether only they are indexed, which, and whether the note was closed.
    void tellLauncherFolders();
    void addFolderFromLauncher(const QString& path); // its "加入索引": as the settings add one
    // Its 不再搜索此文件夹 and the note's 撤销 / 改成上一级: the excluded folders as
    // the settings change them (`replacing` taken out first).
    void excludeFolderFromLauncher(const QString& folder, const QString& replacing);
    void restoreFolderFromLauncher(const QString& folder);
    void applyTheme();
    void guardDarkFrames(); // the frames' dark mode back once Qt has set it light (theme or palette change)
    void applyAppearance(); // the chosen theme and language
    void applySearchShadow(); // 搜索框阴影 on the launcher (GitHub #412)
    QString trayTooltip() const;
    bool trayBadge() const; // a newer Win顺, or plugin versions waiting for the user
    void refreshTrayBadge(); // the tray icon's dot and its tooltip
    QString doubleCtrlName() const;
    void updateDoubleTapActions();
    bool invokePluginAction(QStringView encoded, std::uint64_t pressedAt);
    bool notifyPluginHotkey(const QString& owner, const QString& key, std::uint64_t pressedAt);
    void runTrayAction(const QString& action, std::uint64_t pressedAt);
    void armReveal();
    void typedRowsShown();
    void revealLauncher(); // slides in (Placement::slideIn) unless it went away meanwhile
    void finishHidingLauncher(); // slid out (Placement::slideOut), or at once
    bool launcherShown() const; // up, and not on its way out
    void prewarmLauncher();
    void finishPrewarm();
    void refreshContentIndexStatus(); // shown in the settings window
    void giveMemoryBack(); // the 运行状况 page's 〔现在就归还〕
    void refreshShareStatuses(); // network shares: in the settings window, and told once read
    void signInToServer(const QString& path, unsigned long error = 0, const QString& user = {});
    // 索引位置: the index files go where [Index] Folder says, moved in the
    // background; when that fails, the setting goes back to where they are.
    QString startIndexFolder(); // where the index starts out
    void applyIndexFolder();
    QString indexFolderProblem(const QString& folder) const; // why the index cannot go there; empty if it can
    void indexMoved(int error);
    void indexMoveFailed(const QString& attempted, const QString& problem); // `attempted`: the setting
    void refreshIndexFolder(bool measure = false); // shown in the settings window; `measure`: its size too
    // AI 助手: the MCP server (src/mcp) on its pipe while [Mcp] Enabled, its
    // tools gated and shaped by the settings (mcpPolicy); what is connected
    // is shown in the settings window.
    void applyMcp();
    mcp::Policy mcpPolicy() const;
    void refreshMcpStatus(); // and the ws tally below
    void refreshCliTally(); // m_cliTallyTimer's: ws runs many a minute
    void writeMcpToolsCache(); // the tools, for the relay to list while Win顺 is not running
    // The plugins' commands as the AI's tools (plugin::AiBridge): what the
    // [Mcp] Plugins switches and the cards' "给 AI 用" say, applied from
    // applyMcp and applyPlugins alike.
    void applyAiBridge();
    // 插件: the plugin host (src/plugin), told what the [Plugin.<id>]
    // sections and [WebSearch] say; its plugins answer in the launcher.
    void createPluginHost();
    void applyPlugins();
    void applySwitches();
    void moveCapture();
    void installMovedPlugins(); // the ones that came with 0.16.0, from the library (GitHub #138)
    void setPluginRecoveryState(const QString& message, bool busy = false);
    void applyOwnPlaces(); // Win顺's settings and each plugin's as places (GitHub #389, #390)
    void pluginsChanged(); // the catalog's entries: the icon provider's folders
    // ws plugin (PluginCommands): what it has the app do. The switch of a
    // plugin that needs no answer from the user; the 插件 page in front of
    // the user with the plugin's switch turned on there, or its 卸载
    // clicked (false: no settings window); the library's install on that page.
    void setPluginSwitch(const QString& id, bool on);
    PluginSettings* pluginPage(const QString& id);
    // Win顺's tools for the plugins' winshun/tool (plugin::Tools): made
    // with the first call, whatever the AI switch says.
    plugin::Tools& pluginTools();
    mcp::Services toolServices() const; // what the tool hosts (the AI's, the plugins') need from the app

    // ---- AI 助手: get_settings, change_settings, open_settings (AiSettings) ----
    // What the AI's tool host asks of the app; all on the GUI thread. The
    // host asks the user (confirmSettingsChange) unless the mode is auto
    // and nothing asks always, then has applyAiSettings make the changes
    // from a queued invocation of its own and answers with what it says.
    aisettings::State aiState() const; // the settings, and autostart
    aisettings::Env aiEnv() const;
    QJsonObject aiFacts() const; // what Win顺 knows of this PC that bears on the settings
    mcp::ToolResult describeAiSettings(const mcp::SettingsQuery& query) const;
    mcp::SettingsPlan planAiSettings(const QJsonArray& changes) const;
    void applyAiSettings(const mcp::SettingsApply& apply, std::function<void(mcp::ToolResult)> done);
    mcp::ToolResult openAiSettings(const QString& key, const QString& section);

    // What came of making a state real: what did not take (and was put
    // back), and what the user still has to know, by the settings' keys.
    struct AiFailure {
        QString why; // English, for the model
        QString shown; // Chinese, for the notice: short
    };
    struct AiApplyReport {
        QHash<QString, AiFailure> failed; // by key
        QHash<QString, QString> notes; // key -> what else, in English
        bool explorerRestart = false; // File Explorer has to restart for some of it to show
    };
    // Saves `wanted`, hands it to settingsEdited (so that hotkeys are
    // registered, Win+V taken, and so on) and the autostart task; a shortcut
    // or a Windows setting that did not take is put back to `rollback`'s
    // value for it (a pair per key that changes). `alwaysAllow` also
    // sets [Mcp] Settings to auto.
    AiApplyReport applyAiState(const aisettings::State& wanted,
        const std::vector<std::pair<const aisettings::Entry*, QJsonValue>>& rollback, bool alwaysAllow);
    // The last batch AI changed, for the notice and its 撤销 (undoSettingsBatch).
    struct SettingsBatch {
        quint64 id = 0;
        QString client; // as it named itself; empty: not known
        QString reason; // its own words
        QJsonArray items; // what took: aisettings::itemJson of each, with `note` where there is one
        QJsonArray failed; // what did not and was put back: {key, title, reason} of each
        bool explorerRestart = false; // File Explorer has to restart for some of it to show
        bool undone = false;

        // For QML: {id, client, reason, count, explorerRestart, items: [{key, title, old_text, new_text, diff_text, is_list, effect, note…}]}
        QVariantMap toVariant() const;
    };
    // ---- the seams of the screens (the confirmation card, the notice) ----
    // The card that asks the user to allow what an AI client wants to
    // change: `ask.client`, `ask.reason` (the AI's words, to be shown as
    // such), `ask.items` (QJsonArray::toVariantList() is QML's: title,
    // old_text, new_text, diff_text, is_list, ask_always, effect) and
    // `ask.askAlways` (no "from now on" box). `done(answer, always)` once, with
    // mcp::SettingsAnswer (allowed, refused, no answer in 60 s, could not be
    // shown) and whether the box was ticked; it is not called after
    // closeSettingsConfirm(). The card is m_settingsAsk, one at a time;
    // its QML signal answered(int, bool) goes to settingsAnswered.
    void confirmSettingsChange(const mcp::SettingsAsk& ask, std::function<void(mcp::SettingsAnswer answer, bool always)> done);
    void closeSettingsConfirm(); // the call was given up (notifications/cancelled): the card goes, no answer
    Q_INVOKABLE void settingsAnswered(int answer, bool always);
    // The small notice shown after a change was made, in either mode (batch.toVariant()).
    void showSettingsChangedNotice(const SettingsBatch& batch);
    void showPointerNote(const QString& words); // PointerNote.qml, by the pointer for a moment
    // Hotkeys, Win+V, PrtScn: what the last apply of a setting reported, by
    // the setting's key, for the answer to change_settings.
    void noteApplyProblem(const QString& key, const QString& problem);

    // The drop pie's copies and moves: first, so it goes last, waiting for
    // one under way (never cut off halfway); the pie itself may go any time.
    std::unique_ptr<piedrop::FileOperations> m_fileOperations;
    Settings m_settings;
    std::unique_ptr<History> m_history;
    std::unique_ptr<Favorites> m_favorites; // the launcher's and the dialog bar's
    std::unique_ptr<IndexService> m_index;
    // The index service (GitHub #21): wanted by the mode, so looked for
    // while not in use; the probe's thread goes before the index does.
    bool m_serviceWanted = false;
    QString m_serviceWhy; // why the last look found it unusable (English, from the pipe client)
    QString m_serviceVersionSeen; // "0.22.0": the service's version at the last look that reached it
    bool m_serviceUpdateHintShown = false; // said this run (ServiceUpdate.h)
    ntfs::ServiceState m_serviceState {}; // what the SCM said at the last look (Unknown at first)
    QTimer m_serviceRetry;
    QElapsedTimer m_serviceRetrySince; // the 30 s of frequent tries after start
    std::atomic<bool> m_serviceProbing {false};
    std::jthread m_serviceProbe;
    bool m_accessTakenFromTask = false; // the mode was taken over from an old elevated task: said in the settings
    bool m_foldersInEffect = false; // only the chosen folders are indexed (foldersInEffect), as last applied
    QString m_serviceMessage; // ... and how installing or uninstalling the service went
    bool m_serviceBusy = false; // WinShunService.exe --install / --uninstall running
    QString m_indexDir; // where the index files are, '/' separated
    QString m_indexFolder; // the [Index] Folder setting m_indexDir stands for
    QString m_indexMoveFolder; // ... and the one being moved to
    QString m_indexMoveDir;
    bool m_indexMoveMadeDir = false; // the move made that folder: it goes again if the move fails
    int m_indexMoveProgress = 0;
    QString m_indexFolderProblem; // shown in the settings window until the next move
    std::uint64_t m_indexBytes = 0; // of the files in m_indexDir, as last measured
    bool m_indexOnHardDisk = false; // likewise
    std::unique_ptr<AppCatalog> m_apps; // before the engine, which reads it
    std::unique_ptr<SystemCatalog> m_places; // likewise
    std::unique_ptr<SearchEngine> m_engine;
    // The dialog bar's own: an engine runs only its newest request, so one
    // shared with the launcher would drop the launcher's (and its rows would
    // wait for results that never come).
    std::unique_ptr<SearchEngine> m_dialogEngine;
    // The MCP server's own engines (names, and content apart so that a name
    // search never waits behind one), host and server (applyMcp); in this
    // order, so the server goes first and the engines before the index.
    std::unique_ptr<SearchEngine> m_mcpEngine;
    std::unique_ptr<SearchEngine> m_mcpContentEngine;
    std::unique_ptr<mcp::ToolHost> m_mcpHost;
    std::unique_ptr<mcp::McpServer> m_mcpServer;
    std::unique_ptr<plugin::AiBridge> m_aiBridge; // with the server: the plugins' commands among its tools
    std::unique_ptr<plugin::Tools> m_pluginTools; // before the host, whose bridge calls it
    std::unique_ptr<PluginHotkeys> m_pluginKeyRelay; // outlives the host's exit notifications
    std::unique_ptr<plugin::Host> m_pluginHost; // before the launcher, which asks it
    std::unique_ptr<OcrPackage> m_ocrPackage;
    // The system switches' states; likewise.
    std::unique_ptr<SwitchPlugin> m_switchPlugin;
    std::unique_ptr<Switches> m_switches;
    std::unique_ptr<Launcher> m_launcher;
    std::unique_ptr<ClipStore> m_clipStore; // the clipboard history
    std::unique_ptr<Clipboard> m_clipboard; // its window's view-model
    CopySound m_copySound;
    std::unique_ptr<ClipImportJob> m_clipImport; // an import of Ditto's, a text or a CSV file, while one runs
    std::unique_ptr<MissingFiles> m_missingFiles; // its entries of files that are gone (GitHub #54)
    std::unique_ptr<FilePreview> m_preview; // Alt+P on a result
    std::unique_ptr<WindowFrame> m_previewFrame;
    std::unique_ptr<QuickLook> m_quickLook; // Space on a file in Explorer; while the setting is on, or once
    std::unique_ptr<WindowFrame> m_quickLookFrame; // another program has asked for a preview (m_externalPreview)
    bool m_externalPreview = false;
    // Destroyed before the two above: its thread calls back into the app, and
    // the page waits on its writes.
    std::unique_ptr<ClipboardWatcher> m_clipWatcher;
    bool m_clipboardPaused = false; // from the tray menu, until Win顺 restarts
    bool m_winVRegistryFailed = false;
    bool m_winSRegistryFailed = false;
    bool m_restartingExplorer = false;
    // restartExplorer's waiting, waited for on exit: quitting between ending
    // Explorer and starting it again would leave no taskbar.
    std::jthread m_explorerRestart;
    win32::UniqueHandle m_taskbarEvent; // set by the taskbar button (WinShunSearch.exe)
    std::unique_ptr<QWinEventNotifier> m_taskbarNotifier; // waits on it; goes first
    QElapsedTimer m_launcherHidden; // since the launcher last went away
    qint64 m_launcherClosedEpochMs = 0; // wall-clock ms when hideLauncher() ran (counts sleep/hibernate, GitHub #874)
    QElapsedTimer m_launcherShown; // since it was last asked for
    // The front taken back from a window nobody can see (launcherLostFront),
    // this many times since it was asked for: one that insists gets it.
    int m_frontTakenBack = 0;
    bool m_takingFrontBack = false; // asked, not yet done (queued)
    // It lost the front right after it came: said in the log (GitHub #111).
    // The tick it was brought to the front: input after that is not its
    // own empty one (bringToFront).
    void logLauncherLostFront(HWND front);
    // It is no longer in front (Qt's activeChanged, or foregroundChanged):
    // hidden, unless what took the front is one that keeps it.
    void launcherLostFront();
    // Another window came to the front (EVENT_SYSTEM_FOREGROUND): for a
    // launcher Windows refused to bring to the front, see the constructor.
    static void CALLBACK foregroundChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    HWINEVENTHOOK m_launcherFrontHook = nullptr;
    // A program run as administrator came to the front, Win顺 not: Windows
    // gives a double tap there to no Raw Input of ours. Told once per
    // program, in a notification (AdminTapHint), after it has stayed in
    // front a moment (kAdminTapDwell), so that Alt+Tab past it says nothing.
    void adminTapFront(HWND window);
    void adminDialogFront(HWND dialog); // a file dialog of a program run as administrator came up (GitHub #216)
    void tessoaPickerFront(HWND dialog); // Tessoa's own Open or Save window came up (filedialog::isTessoaPicker)
    void rustyfilesStateOff(); // Rustyfiles was asked, its state pipe off (filemanager::setRustyfilesOff)
    bool m_rustyfilesOffLogged = false; // this run
    void adminTapCheck();
    // Who hears a double tap over an administrator's window now.
    admintap::Listener tapListener() const;
    // The line under the double tap in the settings (SettingsEditor::doubleTapNote).
    void refreshDoubleTapNote();
    QTimer m_adminTapDwell;
    HWND m_adminTapWindow = nullptr; // what came to the front last
    bool m_adminTapShownThisRun = false;
    bool m_adminDialogShownThisRun = false;
    QStringList m_adminDialogLogged; // "program verdict", as m_adminTapLogged
    QStringList m_tessoaPickerLogged; // the programs whose Tessoa window was logged this run, lower case
    QStringList m_adminTapLogged; // "program verdict": each in the log and the journal once a run
    QElapsedTimer m_keyListenerMade; // the service's listener answers within this of the key listener's start
    std::unique_ptr<CopilotKey> m_copilotKey;
    bool m_hotkeyOverAdmin = false; // the hotkey is registered and has a modifier: it comes over administrator windows too
    // Refused the front (whether Qt became active or not): a press elsewhere
    // on the window already in front raises no event. Watch while that lasts
    // so an unactivated launcher can still be dismissed (#140).
    void watchStrandedLauncher();
    void checkStrandedLauncher();
    QTimer m_strandedWatch;
    bool m_strandedPress = false; // a button down, seen already
    std::uint32_t m_launcherFrontTick = 0;
    int m_launcherLostFrontLogged = 0;
    HWND m_launcherShownHandle = nullptr; // its native window when last asked for: the same one still? (logLauncherLostFront)
    // When the launcher, and the clipboard, last came on the screen
    // (revealLauncher, uncloakClipboard; GetTickCount64), until hidden: a
    // press of their key before that moment did not see them (seenBy).
    std::optional<std::uint64_t> m_launcherRevealedAt;
    std::optional<std::uint64_t> m_clipRevealedAt;
    std::unique_ptr<TriggerJournal> m_triggers; // what each press came to, for the diagnostics journal
    diagnostics::JournalBudget m_tapNotes; // double taps that came to nothing (journalTapNote)
    diagnostics::JournalBudget m_pluginHotkeyNotes;
    // Whether a hidden pointer was Windows' doing on a key press (GameGuard;
    // with double tap and its pause in games).
    std::unique_ptr<PointerWatch> m_pointerWatch;
    bool m_launcherClosing = false; // sliding out (hideLauncher)
    bool m_clipClosing = false; // fading out via win::fadeOutCopy (hideClipboard)
    quint64 m_clipFadeSeq = 0;
    quint64 m_revealArmSeq = 0; // invalidates queued armReveal() across begin/cancel
    // Settings requested while the launcher or clipboard fades out (showSettings):
    // opened once the fade finishes, cleared if either window reopens.
    std::optional<std::function<void(QQuickWindow*)>> m_pendingSettings;
    bool m_launcherOpening = false; // query/focus/caret still being prepared; no typing replay yet (#140)
    bool m_lettersPending = false; // opened with englishOnOpen, its field not yet switched (lettersOnOpen)
    bool m_lettersGuard = false; // post-open guard catching cold-boot async TSF resets until first user key
    bool m_lettersFirstActivation = true; // true until the launcher's first activation after startup settles
    bool m_switchingLetters = false; // re-entrancy guard while switchToLetters writes IMM32/TSF
    int m_lettersGuardStep = 0;
    int m_lettersGuardRetries = 0;
    QTimer m_lettersSettleTimer;
    std::unique_ptr<win::InputModeWatch> m_inputModeWatch;
    // 打开时填入刚复制的文字 (Settings::clipboardFillSeconds): since another
    // program last put something on the clipboard; watched only while the
    // setting is on, invalid once the copy was taken (or before any).
    QElapsedTimer m_copiedAt;
    void watchCopies();
    void copyNoticed();
    QString copiedJustNow();
    win::LettersSwitch m_lettersSwitch; // what that did, to put back on hiding
    std::unique_ptr<ComWorker> m_typingWorker; // queries a file display's folder (folderTyped); before m_typing
    std::unique_ptr<TypeToSearch> m_typing; // while StartMenuTyping, ExplorerTyping, OpusTyping, DesktopTyping or PasteFile is on
    std::unique_ptr<EverythingServer> m_everything; // while EverythingCompat is on; after m_index, which it asks
    // The launcher is up from typing in a file manager window, or from an
    // explicit shortcut / double-tap with Settings::openInOriginTab enabled:
    // Esc goes back to the window, a folder opened or single item revealed goes
    // to that window's tab (openInTypingTab). Cleared by any other opening
    // (showLauncher), by hiding the launcher, and when a pinned one loses focus.
    struct TypingOrigin {
        HWND root = nullptr;
        HWND tab = nullptr;
        TypingIn in = TypingIn::Explorer;
        QString folder;
        // Set when captured from an explicit shortcut / double-tap invocation
        // rather than folder type-to-search.
        std::optional<filemanager::Kind> shortcutManager;
        DWORD pid = 0;
    };
    TypingOrigin m_typingOrigin;
    QSet<QString> m_arkeTypingSkipped; // privacy-safe diagnostic reasons recorded once per run (#856)
    QTimer m_typingSelectionTimer;
    std::stop_source m_typingSelection;
    std::unique_ptr<win::SelectionMark> m_selectionMark;
    QTimer m_selectionMarkTimer; // looks again while shown: scrolled, moved, resized
    bool m_selectionMarkAsked = false; // ... and that answer is still to come
    std::unique_ptr<taskbar::SearchBox> m_searchBox; // while [Taskbar] SearchBox is on (Windows 11)
    bool m_searchBoxShown = false; // ... and it is on the taskbar
    taskbar::SearchBox::Hidden m_searchBoxHidden = taskbar::SearchBox::Hidden::Pending; // ... or why not
    std::optional<taskbar::Form> m_searchBoxForm; // ... actual rendered form (box | label | icon)
    bool m_classicTaskbar = false; // ... measured on Windows 10's taskbar (StartAllBack, ExplorerPatcher)
    // The launcher is open over the box: typing in it when the box is wide
    // (Launcher::inTaskbarBox), else with its own field, the box looking open.
    bool m_launcherOverBox = false;
    // A press on the box takes the keyboard from the launcher over it (Windows
    // does that for whatever is clicked on the taskbar): it comes back with
    // the press (searchBoxPressed), else it goes once this runs out.
    QTimer m_boxPressGrace;
    // Pinned (Launcher::pinned), it lost the focus to a press on the box:
    // that press closes it (searchBoxPressed). Since when.
    QElapsedTimer m_pinnedLostToBox;
    PinnedStacking m_pinnedStacking; // pinned: standing back for what it just opened, or not
    bool m_keptPinned = false; // Settings::keepPinned as last applied (applySettings)
    std::optional<Settings> m_appliedSettings; // last settings snapshot applied by applySettings()
    bool m_appliedPluginHost = false; // whether m_pluginHost existed during the last applySettings()
    bool m_applyingPlugins = false; // coalesces Catalog::changed while applyPlugins() updates switches in batch
    bool m_pluginsChangedDuringApply = false;
    QPointer<QQuickItem> m_searchField; // the launcher's (SearchBar.qml): the input method asks it where the caret is
    taskbar::SearchBox::Text m_fieldShown; // what it last reported (mirrorField), for the box
    bool m_deliverTyping = false; // the launcher was asked for by typing in the Start menu or in Explorer
    QTimer m_typingCap; // ... the keys go all the same when this runs out (searchtyping::kHandoffCapMs)
    // The box a key typed in a file manager opens (showFolderSearch) is not
    // seen until that key's rows are in it: drawn once (FirstFrame), then the
    // keys go into it while it stays cloaked (Awaited) until their rows are
    // shown or kTypedRowsCap is over (GitHub #234). The cap is for keys that
    // type nothing and searches that take long, not for a slow PC: on
    // Windows 10 in a VM the rows of one letter came 300 ms after the first
    // frame, and at 250 the box was seen empty just before them.
    // Settling: the rows are in; one frame is let go by, which may still be
    // drawn in the window's old size (Qt hears of the new one after it), and
    // the next is the one seen. Shown with the first, the window stood there
    // unpainted in its new size for a frame.
    enum class TypedRows { No, FirstFrame, Awaited, Settling };
    static constexpr std::chrono::milliseconds kTypedRowsCap {700};
    static constexpr std::chrono::milliseconds kTypedRowsFrame {300}; // for the frame with the rows, once they are in
    TypedRows m_typedRows = TypedRows::No;
    QTimer m_typedRowsCap;
    QElapsedTimer m_typedRowsClock; // since the box was asked for: for the log
    // The handoff of those keys, for its diagnostics (endHandoff): when each
    // part came, from App's side; the hook's and the window's are added then.
    struct TypingHandoff {
        QString surface; // "start", "explorer", "opus", "onecommander", "desktop"; empty: none
        // routed: its keys routed to it, refused the front (GitHub #203)
        std::chrono::steady_clock::time_point asked, active, focused, revealed, delivered, routed;
        QString outcome; // ready, cap, routed, hidden, hidden-before-active, never-active, replaced
        QString missing; // what was not ready when they went (cap)
        bool inFront = false; // the launcher was the window in front when they went
        quint32 layout = 0; // the keyboard layout (HKL) then
        // Typed in a folder: where the box went by that window (GitHub #203:
        // "at the top left of the screen"). Rectangles only.
        QJsonObject placed;
        // Bringing the launcher to the front for them (toFront): how, how
        // long, and what was closed on the way, the Start menu with Esc or a
        // view of Explorer's (win::FrontWork). The longest of the hold.
        QJsonObject front;
    };
    TypingHandoff m_handoff;
    std::unique_ptr<LauncherKeysWatch> m_keysWatch; // the launcher's window, a moment after the keys went
    QTimer m_handoffWatch; // ... that moment
    QString m_clipboardShortcut; // what opens the clipboard: "Win+V", another shortcut, or nothing
    std::unique_ptr<MessageWindow> m_messages;
    std::unique_ptr<Updater> m_updater;
    std::unique_ptr<PluginUpdates> m_pluginUpdates; // after m_updater; goes before the plugin host
    std::unique_ptr<PluginCommands> m_pluginCommands; // ws plugin; goes before the updates and the host
    std::unique_ptr<PluginUiManager> m_pluginUi; // host-rendered plugin windows; closes before m_qml/m_pluginHost
    std::unique_ptr<Backup> m_backup; // of the settings, into a folder chosen
    std::unique_ptr<SettingsSync> m_sync; // 多台电脑同步; after m_backup, whose settings page it tells
    bool m_clipRestoreTold = false; // a clipboard backup put in place at start: said in the settings once
    std::unique_ptr<VolumeNotifier> m_volumeNotifier; // after m_messages, whose window it uses
    std::unique_ptr<NetworkNotifier> m_network; // after m_index, whose shares it tells
    std::unique_ptr<IdleTrim> m_idleTrim; // gives the memory back while nothing is in use
    std::unique_ptr<UiStallWatch> m_uiStall; // writes down what this thread was doing when it stopped answering
    std::unique_ptr<CpuBusyWatch> m_cpuBusy; // and which threads kept the processor busy for half a minute
    // GitHub #265, memory short: the pages an opening needs are read back ahead.
    std::shared_ptr<HotPages> m_launcherPages;
    std::shared_ptr<HotPages> m_clipPages;
    // The bar under a file dialog: no press asks for it, it comes with the
    // dialog (barComing), and waited 3.8 s for its pages after a night
    // (GitHub #564). Learnt at its first frame since the memory was given
    // back (barSeen), as the two above at their openings.
    std::shared_ptr<HotPages> m_barPages;
    bool m_recordBar = false; // this showing of the bar is the first since the memory was given back
    qint64 m_barSeenMs = 0; // when it last drew a frame it was shown for; ms since 1970, as IdleTrim::LastTrim
    std::uint64_t m_barShownTick = 0; // GetTickCount64() when it last came
    void barComing();
    void barSeen();
    // What a use of the launcher needs past its opening: the search typed,
    // its rows and their icons, what is opened from them. Learnt as the
    // launcher goes, the first time since the memory was given back
    // (learnLauncherUse), and kept only while Windows is short of memory
    // (IdleTrim::Keep::ShortOfMemory): with room it is back by soft faults,
    // and kept at all times it would be the memory at rest (GitHub #459).
    std::shared_ptr<HotPages> m_usePages;
    bool m_recordUse = false; // this use of the launcher is the first since the memory was given back
    void learnLauncherUse();
    // How much of them stays when the memory is given back (HotPages::kept);
    // another amount only for a probe (--idle-open-kept). Any thread.
    std::atomic<std::size_t> m_keptMost {HotPages::keptBytes()};
    std::shared_ptr<HotPages> m_recordPages; // of the opening under way, told what it used once it is seen
    std::array<qint64, 2> m_openingSeenMs {}; // by TriggerWindow, when each was last seen; ms since 1970, as IdleTrim::LastTrim
    std::array<std::uint64_t, 2> m_lastActivityMs {}; // by TriggerWindow, GetTickCount64() when last shown or hidden
    bool m_launcherWasLongIdle = false; // idle >= 5 min before this opening: warm FileIndex after reveal
    bool m_deferredSharesLook = false; // shares().lookedAt() deferred past reveal
    QTimer m_namesRevealWait; // caps waiting for Launcher::namesShown before arming reveal
    std::unique_ptr<BackgroundStatus> m_background; // what runs in the background, in words (after m_index, m_updater)
    std::unique_ptr<HealthMonitor> m_health; // the 运行状况 page's readings (after m_background, m_idleTrim)
    std::vector<std::wstring> m_sharesBuilding; // being read for the first time: told when done
    // 双击键's excluded programs, for the listener's thread (keepLoneAltFrom); before m_keyListener.
    std::mutex m_tapExceptionsMutex;
    QStringList m_tapExceptions;
    std::unique_ptr<KeyListener> m_keyListener; // double Ctrl, double clicks for the folder menu
    std::unique_ptr<ServiceKeyListener> m_serviceKeyListener; // destroyed before its target KeyListener
    int m_keyListenerMode = 0; // 1 double Ctrl, 2 double clicks, 4 drop pie, 16 plain hotkeys relayed; -1 shutting down
    std::unique_ptr<FolderMenu> m_folderMenu; // before the window: its view-model
    QPointer<QQuickWindow> m_folderMenuWindow;
    std::unique_ptr<DropPie> m_dropPie; // before the window: its view-model
    std::unique_ptr<DropPieHelper> m_dropPieHelper;
    QPointer<QQuickWindow> m_dropPieWindow;
    unsigned long m_dropPieKeyRefused = 0; // its key's plain hotkey, refused (GitHub #150)
    bool keyTakenFirstTime(); // whether to tell of that now: once ever (Favorites/DropPieKeyTakenTold)
    QStringList m_doubleCtrlIgnoredLogged; // "program reason", logged once each: a game gets many
    std::unique_ptr<DialogJump> m_dialogJump; // file dialogs: Ctrl+G, the bar; after m_messages, which has the hotkey
    std::unique_ptr<DialogBar> m_dialogBar; // the search bar under file dialogs
    std::unique_ptr<FilePreview> m_dialogPreview; // preview from DialogBar (GitHub #836)
    std::unique_ptr<WindowFrame> m_dialogPreviewFrame;
    // The user's rules for file windows programs draw themselves: made with
    // the dialogs' following, or when the settings page asks for it.
    std::unique_ptr<DialogRuleStore> m_dialogRules;
    DialogRuleStore& dialogRules();
    std::unique_ptr<DialogMemory> m_dialogMemory; // per-program remembered folder for file dialogs
    std::unique_ptr<ServiceDialogNav> m_serviceNav; // navigates elevated dialogs via the service (#104)
    QDeadlineTimer m_barFocusDeadline; // gone back to from the clipboard: until then, it takes the keyboard as it shows
    std::unique_ptr<Placement> m_placement; // where the launcher opens; moving it
    std::unique_ptr<WindowFrame> m_frame; // the launcher's header and footer drag it
    std::unique_ptr<Placement> m_clipPlacement; // likewise for the clipboard window
    std::unique_ptr<WindowFrame> m_clipFrame;
    std::unique_ptr<ClipboardDisplay> m_clipDisplay;
    std::unique_ptr<ServiceCaptureSurface> m_captureSurface;
    bool m_clipDisplayWanted = false;
    bool m_clipDisplayProbe = false;
    std::unique_ptr<win::TextCaret> m_textCaret; // where another program's caret is: the clipboard opens there
    std::unique_ptr<KeyRouter> m_keyRouter; // while the clipboard is over a program that keeps the focus
    std::unique_ptr<numberkeys::Hook> m_numberKeyHook; // while a window of Win顺's with number keys is in front
    std::uint64_t m_numberKeyRun = 0; // which hook a drained note belongs to
    std::unique_ptr<numberkeys::Hook> m_drainingNumberKeyHook; // done, until the digits it took are let go (Hook::drain)
    std::uint64_t m_drainingNumberKeyRun = 0;
    HWND m_keyRouterTarget = nullptr; // that program's window
    std::uint64_t m_keyRouterRun = 0; // which routing its posted keys belong to
    // Draining routers kept until their hook thread has unhooked and exited
    // (KeyRouter::isFinished), so the GUI thread never blocks in join().
    std::vector<std::unique_ptr<KeyRouter>> m_drainingRouters;
    // The launcher's (startLauncherRouting): its router, the window that
    // keeps the focus, which routing posted keys belong to; draining ones
    // kept until their hook thread has exited.
    struct LauncherRouting {
        std::unique_ptr<KeyRouter> router;
        HWND target = nullptr;
        std::uint64_t run = 0;
        std::vector<std::unique_ptr<KeyRouter>> draining;
    };
    LauncherRouting m_launcherRouting;
    // The clipboard's hotkey held (armClipboardHold): the watch, what its
    // notes came to, which hotkey (its id) and keys.
    std::unique_ptr<HoldWatch> m_holdWatch;
    std::uint64_t m_holdRun = 0; // which hold the watch's notes belong to
    std::unique_ptr<HoldWatch> m_drainingWatch; // done, until an Esc it took is let go (HoldWatch::drain)
    std::uint64_t m_drainingWatchRun = 0;
    std::optional<hotkeysteps::Hold> m_hold;
    // No hook where the clipboard has the keyboard itself, over an
    // administrator's program (GitHub #287) or a field of Win顺's own
    // (GitHub #539): what its own window sees.
    std::optional<hotkeysteps::OwnWatch> m_ownWatch;
    bool m_holdIntoField = false; // that field: the paste goes back into it, which hides the window
    std::uint64_t m_holdPressedAt = 0; // the opening press
    int m_holdHotkey = 0;
    unsigned m_holdModifiers = 0; // hotkeysteps::kAlt...
    unsigned m_holdVk = 0;
    // A left click in the window while held: the rows picked (Clipboard::
    // holdPicked) before it, to tell whether it picked one (GitHub #539).
    int m_holdPicks = 0;
    std::optional<int> m_holdClickFrom;
    // Nothing to paste into (Explorer's blank space, the taskbar): browse by
    // repeated hotkey, without a paste on release (GitHub #137).
    int m_browseHotkey = 0;
    unsigned m_browseModifiers = 0;
    unsigned m_browseVk = 0;
    std::uint64_t m_holdLate = 0; // ms from the opening press to the watch, for the journal
    QTimer m_holdTimer;
    FrameReveal m_clipReveal; // shown cloaked until a frame from this opening
    std::atomic<bool> m_clipPrewarming {false}; // shown cloaked for one frame (see prewarmClipboard)
    FrameReveal m_launcherReveal; // armed once the fresh results are ready (showLauncher)
    std::atomic<bool> m_prewarming {false}; // shown cloaked for one frame (see prewarmLauncher)
    std::unique_ptr<QQmlApplicationEngine> m_qml; // destroyed first: QML references the objects above
    std::unique_ptr<Onboarding> m_onboarding;
    std::unique_ptr<WindowFrame> m_onboardingFrame;
    std::unique_ptr<SettingsEditor> m_onboardingEditor;
    std::unique_ptr<QQmlApplicationEngine> m_onboardingQml;
    QPointer<QQuickWindow> m_onboardingWindow;
    // While the guide is up and the runtime (with m_messages) is not: what a
    // second start of Win顺 asks for, Setup's Finish among them, comes here.
    std::unique_ptr<MessageWindow> m_guideMessages;
    // The plugins' tray submenus as they last answered trayMenu (prefetchTrayMenus): plugin id -> entries.
    std::map<QString, QJsonArray> m_trayMenus;
    // picture_edit: the pictures plugins lent to the annotation editor, until it hands each back.
    pictureedit::Sessions m_pictureEdits;
    std::map<QString, QStringList> m_pluginHotkeys; // the shortcuts plugins register themselves (winshun/hotkeys)
    std::map<QString, QStringList> m_pluginTapActions; // register_hotkeys: plugins that accept host notifications
    // plugin -> command -> the shortcut the plugin keeps for it in its own
    // settings (winshun/hotkeys `commands`; "": none set).
    QHash<QString, QHash<QString, QString>> m_pluginCommandKeys;
    void setPluginCommandKeys(const QString& id, const QHash<QString, QString>& commands);
    struct ScreenshotAsk { // take_screenshot waiting for the user's answer: one at a time
        std::function<void(mcp::ScreenshotTaken)> done;
        HMONITOR monitor = nullptr;
        QString label; // the monitor, in English words, for the client
        std::unique_ptr<WindowFrame> frame;
        QPointer<QQuickWindow> window;
    };
    std::unique_ptr<ScreenshotAsk> m_screenshotAsk;
    struct SettingsAskSlot { // change_settings waiting for the user's answer: one at a time
        std::function<void(mcp::SettingsAnswer, bool)> done;
        std::unique_ptr<WindowFrame> frame;
        QPointer<QQuickWindow> window;
    };
    std::unique_ptr<SettingsAskSlot> m_settingsAsk;
    std::unique_ptr<WindowFrame> m_noticeFrame; // the notice after an AI changed settings: made once, kept
    QPointer<QQuickWindow> m_noticeWindow;
    QPointer<QQuickWindow> m_pointerNote; // showPointerNote: made once, kept
    std::optional<SettingsBatch> m_settingsBatch;
    quint64 m_settingsBatchIds = 0;
    QHash<QString, QString> m_applyProblems; // noteApplyProblem
    bool m_aiApplying = false; // an AI's change is being applied: what goes wrong is in its answer, not in a balloon
    QString m_winVState; // as applyClipboardHotkeys last found it: off, on, waiting, releasing, failed, blocked
    unsigned m_quickPasteKeys = 0; // registered digits that paste now, 1 << n
    // Registered as hotkeys (1 << n), for m_quickPasteChord ("ctrl", "alt"):
    // kept as they are from one applyQuickPasteHotkeys to the next, and one
    // still held kept until it is let go (#195).
    unsigned m_quickPasteRegistered = 0;
    bool m_quickPasteSuspended = false; // as last applied
    QString m_quickPasteChord;
    QElapsedTimer m_quickPasteHeldSince; // a digit to let go of still held, since
    bool m_quickPasteRetrying = false; // a look again at a held digit on its way
    bool m_quickPasteOdd = false; // as last written to the diagnostics
    QString m_quickPasteLogged; // likewise, in short
    struct EntryHotkey {
        int id = 0; // the hotkey's (kEntryHotkeyId + n)
        qint64 clip = 0;
        QString keys;
    };
    std::vector<EntryHotkey> m_entryHotkeys; // registered (applyEntryHotkeys)
    QList<Settings::CommandHotkey> m_commandHotkeys; // registered (applyCommandHotkeys)
    QHash<QString, QString> m_commandHotkeyErrors; // "plugin/command" -> why its keys do not work
    int m_selectionAsk = 0; // the selection being read for a command (openCommand)
    struct FavoriteHotkey {
        QString path; // the favorite's
        QString keys;
    };
    QList<FavoriteHotkey> m_favoriteHotkeys; // registered (applyFavoriteHotkeys)
    QHash<QString, QString> m_favoriteHotkeyErrors; // the favorite's path, case folded -> why its keys do not work
    // "plugin/key" (normalized) -> why a key a plugin asked for itself
    // (register_hotkeys) does not work; shown under its setting (GitHub #518).
    QHash<QString, QString> m_settingHotkeyErrors;
    void setPluginHotkeyErrors(const QString& owner, const QJsonObject& errors);
    // What of Win顺's these keys are registered as; empty: nothing of its own.
    QString hotkeyHolder(const QString& keys) const;
    // Why Windows refused them: who has them, when that is Win顺 itself.
    QString listenForCopilot();
    QString hotkeyTakenMessage(const QString& keys) const;
    QHash<qint64, QString> m_entryHotkeyErrors; // an entry -> why its keys do not work
    // Keys refused as they were recorded (another entry's, Win顺's own): the
    // entry and why, shown beside it until the next keys.
    std::pair<qint64, QString> m_entryHotkeyRefused;
    qint64 m_entryHotkeyPending = 0; // 设置快捷键 asked for it: listed with no keys yet
    QString m_winSState; // likewise for Win+S
    // In front when the launcher last opened: where a screenshot of the
    // history (jt, Enter) is pasted, and a favorite shortcut pressed.
    HWND m_launcherTarget = nullptr;
    // Foreground non-WinShun window when the launcher opened/focused: queried
    // lazily on m_typingWorker when the user enters ">" run mode (GitHub #626).
    HWND m_runContextWindow = nullptr;
    // The control that had the keyboard in m_runContextWindow when this
    // search began. It can be the top-level window itself.
    HWND m_launchFocus = nullptr;
    DWORD m_launchPid = 0;
    std::uint64_t m_contextFolderAsk = 0;
    std::unique_ptr<KeyPresser> m_keyPresser; // made the first time one is
    QPointer<QQuickWindow> m_window;
    QPointer<QQuickWindow> m_clipWindow; // the clipboard's; created a moment after the start
    // Dedicated QML engine for SettingsWindow: torn down after m_settingsUnload
    // so closed settings leave ~0 MB of JS heap / compiled QML / D3D11 behind.
    std::unique_ptr<QQmlEngine> m_settingsQml;
    QPointer<QQuickWindow> m_settingsWindow;
    QPointer<QQuickWindow> m_barWindow; // the dialog bar's; created with the first file dialog
    QPointer<SettingsEditor> m_settingsEditor; // owned by m_settingsWindow; there while it is hidden too
    QPointer<SavedWindowSize> m_settingsSize; // likewise: where it opens, and how large (state.ini [Settings])
    SettingsOpening m_settingsOpening;
    QElapsedTimer m_settingsOpenClock; // since the latest showSettings() that showed it
    bool m_settingsProbe = false; // StartOptions::settingsProbe
    QString m_mcpPipe; // StartOptions::mcpPipe; empty: the user's
    QString m_pluginRecoveryMessage;
    bool m_pluginRecoveryBusy = false;
    int m_pluginsUpdatedAtStart = 0; // what PluginUpdates::prepare put in place, for the "updated" notice
    bool m_trayBadge = false; // the dot as last logged (refreshTrayBadge)
    QString m_renderer; // the one in use; changing it takes a restart
    QString m_language; // resolved: zh or en
    QTranslator m_translator; // English; the source strings are Chinese
    QString m_pluginMoveTarget;
    std::optional<QStringList> m_restartArguments;
    Elevation m_restartElevation = Elevation::Same;

    QFileSystemWatcher m_settingsWatcher;
    QTimer m_settingsReload;
    QTimer m_indexOptionsApply; // rebuilding the crawler is costly: batch quick edits
    QTimer m_contentStatusTimer; // while the settings window is open
    QTimer m_settingsUnload; // once it was closed: destroy settings window + engine
    int m_settingsUnloadMs = 30'000;
    QTimer m_idleCacheTrim; // after 60 s inactive: trim cold thumbnail/glyph caches
    QTimer m_cliTallyTimer; // ws runs many a minute: the status line about it is made once in a while
    QTimer m_darkFrameGuard; // see guardDarkFrames
    QElapsedTimer m_darkFrameWatch;
    bool m_darkFrame = false;
    bool m_diagnosticsExporting = false;
    std::jthread m_diagnosticsExport; // joined before the app's objects are destroyed
    std::jthread m_fontListing; // uifont::listEveryFont, a minute after the start
};

} // namespace ws
