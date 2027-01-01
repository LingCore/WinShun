#pragma once

#include "DialogBarVisibility.h"
#include "DialogBarPlacement.h"
#include "DialogBarSuggestions.h"
#include "Favorites.h"
#include "History.h"
#include "PathText.h"
#include "RecentFolders.h"
#include "ResultModel.h"
#include "SearchTypes.h"
#include "UiSize.h"
#include "platform/ComWorker.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"

#include <QKeySequence>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QRectF>
#include <QStringList>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ws {

namespace preview { struct DialogJumpProbe; }

class FilePreview;
class SearchEngine;

// The search bar under an Open or Save dialog of another program, as in
// Listary: the folder shown in the file manager (File Explorer, Total
// Commander, Directory Opus), to go to with a click (or Ctrl+G), and a box
// to search folders and files by name on the whole PC, what lies in the
// dialog's folder first or only that (setScope); picking one takes
// the dialog there (a file in an Open dialog is opened at once, as Enter
// opens it in the launcher; with Ctrl, and in a Save dialog, the dialog goes
// to its folder, its name in the file name box). A click on a row is Enter,
// Ctrl+click is Ctrl+Enter. A path
// typed (or pasted) lists what that folder holds, as a shell completes it:
// Tab goes into the folder of a row, Shift+Tab up one. With nothing typed,
// the list offers the folders open in file managers, a path on the clipboard (a
// file copied in Explorer too), the favorites (Favorites, the launcher's too:
// folders, and files but in a folder picker), and the folders used lately
// (what Windows lists as recent, then what was opened through Win顺; beside a
// dialog that opens files, those files too); or, set so (setSuggestOnFocus),
// nothing until ↓ asks for them. Typing in the dialog's file list goes into
// the box (startTyping, TypeToSearch).
//
// The view-model of DialogBarWindow.qml, and its window's placement: shown by
// the dialog while that is in front (DialogJump tells), without taking the
// focus from it; it follows the dialog around and hides with it. It goes
// under the dialog, or on its left or right (Place); the list shows while the
// bar has the focus (with setHover, while the pointer rests on it too: peek),
// below it, or above where there is more room. As a dialog
// first shows with no room on its side for both, it is made smaller (moved
// where that is not enough; restored first, if it is maximised with no button
// to restore it): the list need not cover it. Its accent border and inline
// app logo distinguish it from the dialog's own boxes.
class DialogBar : public QObject {
    Q_OBJECT
    friend struct preview::DialogJumpProbe;
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged FINAL)
    Q_PROPERTY(ws::ResultModel* results READ results CONSTANT FINAL)
    // Where each row comes from ("资源管理器", "Total Commander", "收藏"…);
    // empty for plain matches.
    Q_PROPERTY(QStringList tags READ tags NOTIFY resultsReplaced FINAL)
    // How many of the first rows are installed apps' programs (GitHub #569):
    // their tag, the app's name, stays on the current row beside its key.
    Q_PROPERTY(int appPrograms READ appPrograms NOTIFY resultsReplaced FINAL)
    // The folder Ctrl+G goes to (its name); empty when no file manager shows
    // one. "explorer": as before there were others than File Explorer.
    Q_PROPERTY(QString explorerName READ explorerName NOTIFY explorerChanged FINAL)
    Q_PROPERTY(QString jumpHotkey READ jumpHotkey NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(QString explorerPath READ explorerPath NOTIFY explorerChanged FINAL)
    Q_PROPERTY(QString explorerSource READ explorerSource NOTIFY explorerChanged FINAL) // which file manager
    // The folder the dialog showed before it went to the file manager's by itself
    // (its name), to go back to; empty when it did not.
    Q_PROPERTY(QString originName READ originName NOTIFY originChanged FINAL)
    Q_PROPERTY(bool foldersOnly READ foldersOnly NOTIFY dialogKindChanged FINAL) // a folder picker
    Q_PROPERTY(bool canOpen READ canOpen NOTIFY dialogKindChanged FINAL) // a dialog that opens files: Enter opens one (#353)
    Q_PROPERTY(bool copyOnly READ copyOnly NOTIFY dialogKindChanged FINAL)
    // Why the dialog is copy-only, for the bar's hint: "tessoa" (older or
    // elevated Tessoa window, or path copied after unsuccessful navigation); or,
    // for an elevated one, "service" (no service runs: installing it lets this
    // copy jump), "other" (the service was installed by another copy of Win顺
    // and keeps the navigator for it), or "" (no reason worth telling, e.g. an
    // older service).
    Q_PROPERTY(QString copyOnlyHint READ copyOnlyHint NOTIFY dialogKindChanged FINAL)
    // An elevated dialog the index service's helper can navigate for us: it
    // jumps (to a folder), but never opens a file and never types a name.
    Q_PROPERTY(bool elevatedJump READ elevatedJump NOTIFY dialogKindChanged FINAL)
    Q_PROPERTY(bool pathCopied READ pathCopied NOTIFY copyStateChanged FINAL)
    Q_PROPERTY(bool nothingFound READ nothingFound NOTIFY resultsReplaced FINAL)
    // Searching only the folder the dialog shows and what lies in it (GitHub
    // #286, Settings::dialogBarFolderOnly): that folder's name; empty while
    // everything is searched (the dialog nowhere on a disk, This PC, a
    // library: just everything).
    Q_PROPERTY(QString scopeName READ scopeName NOTIFY scopeChanged FINAL)
    // Not only that folder: what lies in it first, then everywhere else
    // (Settings::dialogBarFolderFirst); false: the whole PC as anywhere.
    // Where Ctrl+Shift+D goes back to from the folder alone.
    Q_PROPERTY(bool folderFirst READ folderFirst NOTIFY scopeChanged FINAL)
    // The folder whose contents are listed for a path typed; empty while searching.
    Q_PROPERTY(QString browsedFolder READ browsedFolder NOTIFY browsedFolderChanged FINAL)
    Q_PROPERTY(int rows READ rows NOTIFY layoutChanged FINAL) // of the list; 0 while it is closed
    Q_PROPERTY(bool listAbove READ listAbove NOTIFY layoutChanged FINAL)
    // Whether dialogs should go to the file manager's folder by themselves:
    // asked once, on a line under the box, while one shows a folder and the
    // list is closed (setAskAutoJump; answerAutoJump).
    Q_PROPERTY(bool asking READ asking NOTIFY askingChanged FINAL)
    // As 界面大小 says (uisize::Metrics).
    Q_PROPERTY(int barHeight READ barHeight NOTIFY metricsChanged FINAL)
    Q_PROPERTY(int askHeight READ askHeight NOTIFY metricsChanged FINAL)
    Q_PROPERTY(int rowHeight READ rowHeight NOTIFY metricsChanged FINAL)
    Q_PROPERTY(QString statusFlash READ statusFlash NOTIFY statusFlashChanged FINAL)
    // As the launcher's (Launcher::showModified, numberKeys).
    Q_PROPERTY(bool showModified READ showModified NOTIFY resultOptionsChanged FINAL)
    // The Logo at the box's left end: as the launcher's (Settings::searchLogo, GitHub #547).
    Q_PROPERTY(bool searchLogo READ searchLogo NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(QString numberKeys READ numberKeys NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(int numberKeysLeft READ numberKeysLeft NOTIFY resultOptionsChanged FINAL)
    // As the launcher's too: when the numbers show (Launcher::numberHints) and
    // 字母直达 (GitHub #357: the same keys everywhere a list is).
    Q_PROPERTY(QString numberHints READ numberHints NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool letterJump READ letterJump NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool letterJumpOnOpen READ letterJumpOnOpen NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(int letterJumpOnOpenDelayMs READ letterJumpOnOpenDelayMs NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(QString letterJumpKey READ letterJumpKey NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(QString letterJumpKeys READ letterJumpKeys NOTIFY resultOptionsChanged FINAL)
    // Preview shortcut (Settings::previewHotkey, GitHub #836); "" disables the
    // configured shortcut (Space on an empty box and middle-click still work).
    Q_PROPERTY(QString previewHotkey READ previewHotkey NOTIFY resultOptionsChanged FINAL)
    // Focused empty-query view toggled from the toolbar's Favorites / Recent
    // buttons (or Alt+B / Alt+R); resets to AllView on typing or losing focus.
    Q_PROPERTY(QuickView quickView READ quickView NOTIFY quickViewChanged FINAL)
    Q_PROPERTY(bool hasFavorites READ hasFavorites NOTIFY quickViewsChanged FINAL)
    Q_PROPERTY(bool hasRecent READ hasRecent NOTIFY quickViewsChanged FINAL)
    Q_PROPERTY(QVariantList favoriteGroups READ favoriteGroups NOTIFY favoriteGroupsChanged FINAL)
    Q_PROPERTY(QString favoriteGroup READ favoriteGroup WRITE setFavoriteGroup NOTIFY favoriteGroupChanged FINAL)
    // 最近 beside a dialog that opens files: the folders, or the files used
    // lately (GitHub #686). Two pills, none while there is no such file; ""
    // (the folders) or "files". The one chosen is there the next time, as the
    // favorite group is (GitHub #708; setStateFile).
    Q_PROPERTY(QVariantList recentGroups READ recentGroups NOTIFY recentGroupsChanged FINAL)
    Q_PROPERTY(QString recentGroup READ recentGroup WRITE setRecentGroup NOTIFY recentGroupChanged FINAL)
    Q_PROPERTY(int groupStripHeight READ groupStripHeight NOTIFY layoutChanged FINAL)
    // The rows are guesses (SearchResult::approximate: nothing is named as
    // typed, the names sound like it or the letters are there, apart): what the
    // line over the list says, in two parts as the launcher's note is (the
    // answer, 没找到, gets a colour under it; the rest is plain); empty
    // otherwise. noteHeight: that line's room (kNoteHeight while the list
    // shows, else 0), as the group strip's.
    Q_PROPERTY(QString approximateLead READ approximateLead NOTIFY resultsReplaced FINAL)
    Q_PROPERTY(QString approximateNote READ approximateNote NOTIFY resultsReplaced FINAL)
    Q_PROPERTY(int noteHeight READ noteHeight NOTIFY layoutChanged FINAL)
    // Settings::dialogBarHover: the pointer resting on the bar opens its list.
    Q_PROPERTY(bool hover READ hover NOTIFY resultOptionsChanged FINAL)
    // The list is up for the pointer alone, the keyboard still the dialog's (peek()).
    Q_PROPERTY(bool peeking READ peeking NOTIFY peekingChanged FINAL)

public:
    static constexpr int kListChrome = 9; // the divider and the list's margins (logical pixels)
    static constexpr int kGroupStripHeight = 30; // the pills strip: favorite groups, or 最近's folders and files
    static constexpr int kNoteHeight = 30; // the line that says the rows are guesses (approximateNote); never with the strip: that is for nothing typed
    static constexpr int kMaxRows = 5;
    // The heights of the box, a row and the line under the box that asks
    // (asking), in logical pixels: as 界面大小 says. One bar, one size.
    static const uisize::Metrics& metrics() { return s_metrics; }
    static int panelHeight() { return s_metrics.barHeight + kListChrome + kMaxRows * s_metrics.barRow; } // with a full list
    static void setUiSize(const QString& size); // the bar there is placed again

    // The context menus' entries.
    enum Action {
        Go, // the row: there (a file selected in its folder); Ctrl+Enter where Enter opens
        GoAndOpen, // a file in a dialog that opens files: there, and open it (Enter)
        Preview, // look at the row's file without picking it (GitHub #836)
        Enter, // a folder: its path in the box, to list what it holds (Tab)
        CopyPath,
        Pin, // the row into the favorites (first in the list with nothing typed)
        Unpin, // ... out of them
        PinFolder, // a file's row: the folder it is in into the favorites
        PinCurrent, // the bar's menu: the folder the dialog shows
        UnpinCurrent,
        ToggleFolderOnly, // only the folder the dialog shows, or everywhere again (Ctrl+Shift+D)
        HideHere, // not under this dialog again
        HideInApp, // not under this program's dialogs (Settings)
        OpenSettings,
        ToggleSuggestions, // listed as the bar gets the focus with nothing typed, or not (Settings::dialogBarSuggestions)
        RevealFile, // go to the containing folder and keep the user's file name
        ToggleHover, // listed as the pointer rests on the bar, or not (Settings::dialogBarHover)
    };
    Q_ENUM(Action)

    // Empty-query quick view mode (key names unique within DialogBar for QML).
    enum QuickView {
        AllView = static_cast<int>(dialogbar::QuickView::All),
        FavoritesView = static_cast<int>(dialogbar::QuickView::Favorites),
        RecentView = static_cast<int>(dialogbar::QuickView::Recent),
    };
    Q_ENUM(QuickView)

    // Where the bar goes by the dialog. Auto: below while the bar fits there
    // (over the taskbar where the work area ends, #362), its list opening
    // upward; else on the right or left. The dialog is made shorter where
    // none does. A side set: the dialog is made smaller (or moved) for room
    // there.
    using Place = dialogbar::Side;
    using SuggestionSources = dialogbar::SuggestionSources;

    // Takes a dialog to a folder or a file (DialogJump::go).
    using Mover = std::function<void(HWND dialog, std::wstring path, filedialog::Destination destination)>;

    // `favorites`: its user's, kept by the app (it outlives the bar).
    DialogBar(SearchEngine* engine, History* history, Favorites* favorites, Mover mover, QObject* parent = nullptr);
    ~DialogBar() override;

    void setWindow(QQuickWindow* window); // DialogBarWindow.qml, created by the app
    QQuickWindow* window() const { return m_window; }
    void setPreview(FilePreview* preview); // file quick preview (GitHub #836)
    QString previewHotkey() const { return m_previewHotkey; }
    void setPreviewHotkey(const QString& shortcut);
    QString jumpHotkey() const { return m_jumpHotkey; }
    void setJumpHotkey(const QString& shortcut);
    void setPreviewFollowsPointer(bool on) { m_previewFollowsPointer = on; }
    Q_INVOKABLE bool isPreviewKey(int key, int modifiers) const;
    Q_INVOKABLE bool takesSpacePreview(int key, int modifiers, bool queryEmpty, bool selectionMoved) const;
    Q_INVOKABLE bool previewOpen() const;
    Q_INVOKABLE void togglePreview(int row);
    Q_INVOKABLE bool closePreview();
    Q_INVOKABLE void chooseRow(int row);
    Q_INVOKABLE void previewHover(int row);
    Q_INVOKABLE void previewPointerMoved();
    Q_INVOKABLE QRectF previewWindowArea() const;
    Q_INVOKABLE bool copyPreviewSelection();
    Q_INVOKABLE bool previewTakesSelectAll() const;
    Q_INVOKABLE bool selectAllPreviewText();
    Q_INVOKABLE void clearPreviewTextInteracted();
    Q_INVOKABLE bool scrollPreview(int action);
    Q_INVOKABLE bool previewTakesZoom() const;
    Q_INVOKABLE bool zoomPreview(int action);
    // Off: what was opened lately is neither offered nor ranks first.
    void setRecordHistory(bool on);
    void historyCleared(); // Settings cleared History: refresh cached recent folders
    void refreshSuggestions(); // reload open folders, favorites, clipboard and recent in the background
    void setMatchChineseVariants(bool on) { m_matchChineseVariants = on; }
    void setFuzzyMode(const QString& mode) { m_fuzzyMode = fuzzyModeFromName(mode); }
    // The installed apps: beside a dialog that takes programs, an app's name
    // finds its program (dialogbar::appPrograms, GitHub #569).
    void setApps(AppCatalog* apps) { m_apps = apps; }
    void setPreferredFolders(const QStringList& folders) { m_preferredFolders = folders; } // Settings::preferredFolders
    void setExcludedFiles(const QStringList& types, const QStringList& names) // Settings::excludedTypes, excludedFileNames
    {
        m_excludedTypes = types;
        m_excludedFileNames = names;
    }
    // The keywords read as the launcher reads them (GitHub #552): the kinds of
    // file (":doc"), the folders' (":folder") and the quick filters' (":nobin").
    void setKinds(const FileTypes& types, const QString& folderKeyword, const QuickFilters& filters);
    // Settings::typeKeywordSpace (GitHub #599, feedback 557c2fe5): space after
    // a prefix completes it with its colon ("doc" → "doc: ").
    void setTypeKeywordSpace(bool on) { m_typeKeywordSpace = on; }
    Q_INVOKABLE QString keywordSpaceCompletion(const QString& text) const;
    void setExcludedApps(const QStringList& apps); // program files ("notepad.exe") whose dialogs go without
    void setPlace(const QString& name); // Settings::dialogBarPlace: "auto", "below", "left", "right"
    // Settings::dialogBarFolderOnly, Settings::dialogBarFolderFirst.
    void setScope(bool folderOnly, bool folderFirst);
    QString scopeName() const;
    bool folderFirst() const { return m_folderFirst; }
    Q_INVOKABLE void toggleFolderOnly(); // and asks for it to be kept (folderOnlyRequested)
    // Settings::dialogBarSuggestions (GitHub #417). Off: with nothing typed,
    // no list until asked for (askSuggestions).
    void setSuggestOnFocus(bool on);
    // Settings::dialogBarHover (GitHub #686).
    void setHover(bool on);
    // state.ini: where the tabs chosen over the list are kept.
    void setStateFile(const QString& file);
    bool hover() const { return m_hover; }
    bool peeking() const { return m_peek; }
    // The pointer resting on the box (AllView: what the focus would list) or
    // on the Favorites or Recent button, with another window in front: the
    // list, without the focus. Nothing with hover off, or nothing to list.
    Q_INVOKABLE void peek(QuickView view);
    Q_INVOKABLE void unpeek(); // the pointer left: closed again
    // Which sources populate the empty-query suggestion list (GitHub #438).
    // Disabled sources never appear, even on ↓, without affecting search.
    void setSuggestionSources(SuggestionSources sources);
    SuggestionSources suggestionSources() const noexcept { return m_suggestSources; }
    // ↓ with nothing typed and no list: the suggestions after all, until the
    // bar loses the focus. False when they are up already, no source is
    // enabled, or something is typed: ↓ moves in the list.
    Q_INVOKABLE bool askSuggestions();
    void setResultOptions(bool showModified, bool thumbnails, const QString& numberKeys); // Settings: "ctrl", "alt", "off"
    // Settings::numberHints, letterJump, letterJumpKey, letterJumpKeys.
    void setNumberHints(const QString& hints);
    void setLetterJump(bool on, const QString& key, const QString& keys);
    void setAskAutoJump(bool on); // not answered yet (Settings::dialogAutoJumpAsked)
    // Whether the index service can navigate elevated dialogs for us (#104):
    // when it can, an elevated dialog jumps (to the folder, a file's name in
    // its box, never Open: #353) instead of being copy-only. Follows
    // ServiceDialogNav::available.
    void setElevatedNavAvailable(bool on);
    void setCopyOnlyHint(const QString& hint); // copyOnlyHint, from ServiceDialogNav::reach
    // The service was asked to navigate an elevated dialog but could not after
    // all (e.g. a tree path it could not match): copy the path so the user can
    // paste it, as in copy-only mode.
    void copyPathFallback(HWND dialog, const QString& path);
    bool showModified() const { return m_showModified; }
    bool searchLogo() const { return m_searchLogo; }
    void setSearchLogo(bool on);
    QString numberKeys() const { return m_numberKeys; }
    int numberKeysLeft() const { return static_cast<int>(m_numberKeysLeft); }
    void setNumberKeysLeft(unsigned digits);
    QString numberHints() const { return m_numberHints; }
    bool letterJump() const { return m_letterJump; }
    bool letterJumpOnOpen() const { return m_letterJumpOnOpen; }
    void setLetterJumpOnOpen(bool on);
    int letterJumpOnOpenDelayMs() const { return m_letterJumpOnOpenDelayMs; }
    void setLetterJumpOnOpenDelayMs(int delayMs);
    QString letterJumpKey() const { return m_letterJumpKey; }
    QString letterJumpKeys() const { return m_letterJumpKeys; }
    QuickView quickView() const { return static_cast<QuickView>(m_quickView); }
    bool hasFavorites() const { return m_suggestSources.favorites && !m_favoritesThere.isEmpty(); }
    bool hasRecent() const { return m_recordHistory && m_suggestSources.recent && !m_recent.isEmpty(); }
    QVariantList favoriteGroups() const { return m_favoriteGroups; }
    QString favoriteGroup() const { return m_favoriteGroup; }
    void setFavoriteGroup(const QString& groupId);
    QVariantList recentGroups() const;
    QString recentGroup() const { return m_recentGroup; }
    void setRecentGroup(const QString& groupId);
    int groupStripHeight() const { return m_groupStripHeight; }
    int noteHeight() const { return m_noteHeight; }
    QString approximateLead() const;
    QString approximateNote() const;
    // Ctrl+Tab / Ctrl+Shift+Tab: the next (or previous) pill of the strip.
    Q_INVOKABLE void stepGroup(int delta);
    Q_INVOKABLE void toggleQuickView(QuickView view);
    // Ctrl+n (or Alt+n): the nth row shown takes the dialog there
    // (numberPressed), once the rows are those of what was typed.
    Q_INVOKABLE void pressNumber(int number);
    // Enter (`number` 0, `open` for Ctrl+Enter) or a number pressed while the
    // rows are still those of what was typed before: true, and heldKey()
    // brings it back once they are the new ones.
    Q_INVOKABLE bool holdUntilShown(int number, bool open);

    void setDialog(HWND dialog, qint64 awaitMs = 0, bool firstWindow = false); // in front, or nullptr (DialogJump::dialogChanged)
    void dialogMoved();
    // The dialog's thread reordered the top-level windows (DialogJump::dialogRestacked):
    // dialogMoved unless the bar is still right above it, showing.
    void dialogRestacked();
    // Taken by its frame (true): the bar hides till the dialog is let go, as
    // moving it after each step would slow the drag (DialogJump::dialogDragged).
    void dialogDragged(bool dragged);
    // The dialog went to the file manager's folder by itself, from `from` (DialogJump::autoJumped).
    void setOrigin(HWND dialog, const QString& from);
    bool isShown() const; // under a dialog now
    // The dialog whose file list takes typing (TypeToSearch): the one the bar
    // shows under; null for none.
    HWND typingDialog() const { return m_typingDialog; }
    // Typed in its file list (GitHub #686): the bar takes the keyboard, empty,
    // the dialog's folder searched first. ready(true) once the keys can
    // follow, false should they not (refused, or the bar gone). False: not
    // that dialog, or no bar under it; ready() is then not called.
    bool startTyping(HWND dialog, std::function<void(bool ready)> ready);
    // Double Ctrl with the dialog in front: into the box; from the box, back
    // to the dialog.
    void toggleFocus();

    QString query() const { return m_query; }
    void setQuery(const QString& query);
    ResultModel* results() { return &m_results; }
    QStringList tags() const { return m_tags; }
    int appPrograms() const { return m_appPrograms; }
    QString explorerName() const;
    QString explorerPath() const { return m_explorer.isEmpty() ? QString() : m_explorer.constFirst(); }
    QString explorerSource() const;
    QString originName() const;
    bool foldersOnly() const { return m_kind == filedialog::Kind::Folder || m_kind == filedialog::Kind::Browse; }
    bool canOpen() const { return !m_elevated && m_opens; }
    bool copyOnly() const { return m_copyOnly; }
    QString copyOnlyHint() const { return m_tessoa ? QStringLiteral("tessoa") : m_copyOnlyHint; }
    bool elevatedJump() const { return !m_tessoa && m_elevated && m_elevatedNavAvailable; }
    bool pathCopied() const { return m_pathCopied; }
    bool nothingFound() const { return m_nothingFound; }
    QString browsedFolder() const { return m_browsed; }
    int rows() const { return m_rows; }
    bool listAbove() const { return m_listAbove; }
    int barHeight() const { return s_metrics.barHeight; }
    int askHeight() const { return s_metrics.askHeight; }
    bool asking() const { return m_asking && m_askFits; } // shown: where the bar has room for it (place())
    int rowHeight() const { return s_metrics.barRow; }
    QString statusFlash() const { return m_statusFlash; }
    void flash(const QString& message);
    Q_INVOKABLE void adjustUiSize(int delta) { emit uiSizeStepRequested(delta); }

    Q_INVOKABLE void choose(int row, bool open = false); // open: a file, where canOpen; else it goes there
    Q_INVOKABLE void chooseExplorer(); // the folder shown in the file manager (as Ctrl+G)
    Q_INVOKABLE void goBack(); // to the folder the dialog showed before it went by itself
    // The answer to `asking`: "open" (and there now), "back", or "" for no.
    Q_INVOKABLE void answerAutoJump(const QString& when);
    Q_INVOKABLE void back(); // Esc with nothing typed: the dialog has the focus again
    Q_INVOKABLE void enter(int row); // Tab: the row's path in the box ("D:\Projects\"), listing what it holds
    Q_INVOKABLE void up(); // Shift+Tab: the typed path's folder, then the one above

    // The context menu of a row, or of the bar itself (row -1); see ContextMenu.qml.
    Q_INVOKABLE QVariantList menuItems(int row) const;
    Q_INVOKABLE void trigger(int row, int action);
    Q_INVOKABLE QRectF screenArea(QPointF globalPos) const;
    Q_INVOKABLE void prepareMenuWindow(QWindow* menu) const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

signals:
    void metricsChanged();
    void statusFlashChanged();
    void uiSizeStepRequested(int delta); // Ctrl++ / Ctrl+- / Ctrl+0 (App::stepUiSize)
    void queryChanged();
    void explorerChanged();
    void originChanged();
    void dialogKindChanged();
    void copyStateChanged();
    void browsedFolderChanged();
    void resultsReplaced(); // select the first row
    void layoutChanged();
    void excludeAppRequested(const QString& app); // HideInApp
    void scopeChanged();
    void folderOnlyRequested(bool on); // ToggleFolderOnly: into the settings
    void suggestionsRequested(bool on); // ToggleSuggestions: ... too
    void hoverRequested(bool on); // ToggleHover: ... too
    void typingDialogChanged(); // see typingDialog()
    void peekingChanged();
    void settingsRequested();
    void contextMenuKeyPressed(); // Menu key / Shift+F10 (arrive as a context-menu event, not a key)
    void resultOptionsChanged();
    void askingChanged();
    void autoJumpAnswered(const QString& when); // see answerAutoJump()
    void numberPressed(int number); // 1…9, counted from the first row shown
    void heldKey(int number, bool open); // see holdUntilShown()
    // toggleFocus() into the box: the bar's opening for 打开即直达
    // (Settings::letterJumpDialogBarOnOpen); a click into it is not one.
    void enteredByKey();
    void quickViewChanged();
    void quickViewsChanged();
    void favoriteGroupsChanged();
    void favoriteGroupChanged();
    void recentGroupsChanged();
    void recentGroupChanged();
    void historyRecorded(); // a path was added to History through the bar

private:
    static inline uisize::Metrics s_metrics = uisize::metrics(uisize::Size::Standard);
    static inline DialogBar* s_instance = nullptr; // the one there is, to place again
    void showWindow();
    void hideWindow();
    void recordOpeningState(bool replaced);
    void follow(); // shown under the dialog, or hidden while it is not to be seen
    void lookForStrip(); // placed again once another program's strip is by the dialog (m_taken)
    void makeRoom(); // by the dialog, as it first shows: for the bar and the list
    void place();
    int askRoom() const; // under the bar, for the question it may ask (logical pixels)
    void updateAsking();
    void relist(); // for the query: suggestions, a folder's contents or the search's results
    void search();
    dialogbar::KindQuery kinds() const; // what is typed, its keywords read (setKinds)
    void browse(const pathtext::TypedPath& typed); // in the background
    void showSuggestions(bool refresh = false); // nothing typed; `refresh`: the list was already up
    bool suggesting() const { return dialogbar::shouldSuggest(m_suggestSources, m_suggestOnFocus, m_suggestionsAsked, m_quickView); }
    void resetQuickView();
    void setQuickViewShown(dialogbar::QuickView view);
    void armTyping(HWND dialog); // see typingDialog()
    void finishTyping(bool ready); // startTyping's answer
    void clearTyped(); // the box empty, the list closed
    void ensureQuickViewAvailable();
    void rebuildFavoriteGroups();
    void recentChanged(); // m_recent or m_recentFiles did: the pills of 最近
    bool showGroupStrip() const noexcept;
    // The rows to show and the tag of each; `refresh`: keep the selection if nothing changed.
    void setRows(SearchResults rows, QStringList tags, const QStringList& highlights, bool refresh = false,
        const QStringList& fuzzyHighlights = {}, Approximation approximation = Approximation::None);
    void lookAround(); // the file managers' folders, the recent ones and the rest, in the background
    void onResults(quint64 id, const SearchResults& results);
    bool ofFileType(const SearchResult& r) const; // one the Open dialog shows
    void goTo(QString path, filedialog::Destination destination, bool record = true); // a copy: the rows change on the way
    bool canRevealFile() const;
    bool hidden() const; // not under this dialog: HideHere, HideInApp
    void setFavorite(const QString& path, bool isDir, bool on); // into the favorites, or out
    bool previewOwnsForeground() const;
    void followPreview();

    SearchEngine* m_engine;
    History* m_history;
    QPointer<Favorites> m_favorites;
    QPointer<FilePreview> m_preview;
    Mover m_mover;
    ResultModel m_results;
    QStringList m_tags;
    QPointer<QQuickWindow> m_window;
    HWND m_dialog = nullptr;
    QString m_dialogApp; // its program file, "notepad.exe"
    filedialog::Kind m_kind = filedialog::Kind::None;
    bool m_opens = false; // pressing its button opens the file: Ctrl+Enter (filedialog::opensFiles, #353)
    // Search is available, applying the path is manual: older/elevated Tessoa
    // window, or UIPI (an elevated dialog, no service helper).
    bool m_copyOnly = false;
    bool m_tessoa = false; // Tessoa's own window (filedialog::isTessoaPicker)
    QString m_pickerFolder; // live pipe snapshot taken on the worker when the bar gains focus
    QString currentFolder() const;
    bool m_elevated = false; // the dialog is of a higher-integrity (elevated) process
    bool m_elevatedNavAvailable = false; // the service can drive elevated dialogs (#104)
    QString m_copyOnlyHint = QStringLiteral("service"); // as for no service, until App says otherwise
    bool m_pathCopied = false;
    bool m_inFront = false; // m_dialog (or the bar) is in front
    bool m_dragged = false; // m_dialog is being moved or sized by its frame
    bool m_recordHistory = true;
    bool m_matchChineseVariants = false;
    FuzzyMode m_fuzzyMode = FuzzyMode::Fallback;
    QStringList m_preferredFolders;
    AppCatalog* m_apps = nullptr;
    int m_appPrograms = 0; // the first rows are apps' programs, tagged with the apps' names
    int m_foundAppPrograms = 0; // of the rows onResults is handing to setRows
    QStringList m_excludedTypes;
    QStringList m_excludedFileNames;
    FileTypes m_fileTypes; // setKinds
    QString m_folderKeyword;
    QuickFilters m_quickFilters;
    bool m_typeKeywordSpace = false; // setTypeKeywordSpace
    QStringList m_excludedApps;
    HWND m_hiddenUnder = nullptr; // HideHere
    std::vector<HWND> m_roomMade; // the dialogs makeRoom() is done with
    std::optional<RECT> m_movingTo; // the frame makeRoom() asked the dialog for: no bar till it is there
    HWND m_restoring = nullptr; // a maximised dialog makeRoom() restored: no bar till it is
    QTimer m_moveTimeout; // should it not get there (or not be restored)
    Place m_place = Place::Auto;
    bool m_folderOnly = false;
    bool m_folderFirst = false;
    QString m_dialogFolder; // the dialog's folder as last read (empty: This PC, a library); see refreshScope()
    QString m_scopeFolder; // ... while m_folderOnly
    void refreshScope();
    Place m_side = Place::Below; // where the bar is: not Auto
    dialogbar::Taken m_taken; // another program's strip by m_dialog (Pulse's)
    HWND m_originDialog = nullptr;
    QString m_origin; // see originName

    QString m_query;
    quint64 m_requestId = 0;
    bool m_listPending = false; // the rows are not yet those of the query (relist() until setRows())
    std::optional<std::pair<int, bool>> m_held; // holdUntilShown(): number, open
    bool m_showModified = true;
    bool m_searchLogo = true;
    QString m_numberKeys = QStringLiteral("ctrl");
    unsigned m_numberKeysLeft = 0;
    QString m_numberHints = QStringLiteral("always");
    bool m_letterJump = false;
    bool m_letterJumpOnOpen = false;
    int m_letterJumpOnOpenDelayMs = 0;
    QString m_letterJumpKey = QStringLiteral("auto");
    QString m_letterJumpKeys = QStringLiteral("ASDFGHJKLQWERTYUIOPZXCVBNM");
    QString m_previewHotkey = QStringLiteral("Alt+P");
    QString m_jumpHotkey;
    QKeySequence m_previewSequence {QStringLiteral("Alt+P")};
    bool m_previewFollowsPointer = true;
    int m_currentRow = -1;
    bool m_askAutoJump = false;
    bool m_asking = false;
    bool m_askFits = true; // the line that asks has room by the dialog as it is now
    QString m_browsed; // see browsedFolder
    std::atomic<int> m_listings {0}; // the newest browse() wins
    bool m_nothingFound = false;
    QStringList m_explorer; // open in file managers, front first
    QList<filemanager::Kind> m_explorerKinds; // where each is open
    bool m_firstManualOnly = false; // no auto-jump prompt for a background tab
    QStringList m_recent; // folders used lately, newest first
    // ... and, beside a dialog that opens files, the files used lately of the
    // type it shows, newest first.
    QStringList m_recentFiles;
    QString m_recentGroup; // see recentGroup
    // The favorite files and folders still there (on a network: unasked),
    // in their order; the files left out in a folder picker.
    SearchResults m_favoritesThere;
    QStringList m_favoriteGroupIds; // parallel to m_favoritesThere
    QVariantList m_favoriteGroups;
    QString m_stateFile;
    QString m_favoriteChoice; // m_favoriteGroup while the group is listed here
    QString m_favoriteGroup;
    QString m_clipboard; // a file or folder whose path was copied
    bool m_clipboardIsDir = false;
    QStringList m_extensions; // the Open dialog's file type: these first
    std::atomic<int> m_lookups {0}; // the newest lookAround() wins

    HWND m_typingDialog = nullptr; // see typingDialog()
    std::function<void(bool)> m_typingReady; // startTyping's, until the bar has the keyboard
    QTimer m_typingWait; // ... or does not get it
    bool m_typedIn = false; // typed into from the dialog's file list: its folder first
    bool m_hover = false; // see setHover
    bool m_peek = false; // see peek()
    bool m_suggestOnFocus = true; // see setSuggestOnFocus
    SuggestionSources m_suggestSources; // see setSuggestionSources
    bool m_suggestionsAsked = false; // ... and askSuggestions
    dialogbar::QuickView m_quickView = dialogbar::QuickView::All;
    int m_rows = 0;
    int m_groupStripHeight = 0;
    Approximation m_approximation = Approximation::None; // of the rows shown (setRows)
    int m_noteHeight = 0;
    bool m_listAbove = false;
    bool m_listHeld = false; // just made active: no list until a click is through
    bool m_clickSeen = false;
    bool m_releaseQueued = false;
    QTimer m_listHold; // no click came
    QString m_statusFlash;
    QTimer m_flashTimer;
    struct OpenDiag {
        HWND dialog = nullptr;
        std::chrono::steady_clock::time_point attachedAt {};
        qint64 awaitMs = 0;
        qint64 visibleMs = -1;
        QString makeRoom = QStringLiteral("none");
        bool moveTimeout = false;
        bool firstWindow = false;
        bool recorded = false;
    } m_openDiag;
    QTimer m_openCheck;
    DialogBarVisibility m_visibility;
    recentfolders::Reader m_recentReader; // m_worker's only
    // Peeking out from behind the bar, off the dialog. Where place() put the
    // bar (physical pixels): its window, its box, the work area, the dialog.
    // Last: done with their tasks before the members above go. Two: a folder
    // that is slow to list (on a network) holds up no look around.
    ComWorker m_worker;
    ComWorker m_lister;
};

} // namespace ws
