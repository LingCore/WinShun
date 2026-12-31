#pragma once

#include "ClipboardKeys.h"
#include "ClipModel.h"
#include "ClipStore.h"
#include "FilePreview.h"
#include "LinkPage.h"
#include "platform/ClipboardWatcher.h"
#include "platform/Paster.h"
#include "platform/TextRecognizer.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

#include <windows.h>

#include <atomic>
#include <functional>
#include <optional>
#include <memory>
#include <thread>
#include <vector>

namespace ws {

class ComWorker;
namespace preview { struct PasteWriteProbe; }

// The view-model of the clipboard window (Win+V, ClipboardWindow.qml): the
// history listed by category or group and searched, a preview of an entry,
// and pasting into the program that was in front before the window.
//
// A paste waits until Shift, Ctrl, Alt and the Windows keys are let go (so
// they do not join the paste keys), puts the entry on the clipboard with all
// the formats it was copied with (or only its text), brings that program
// back and presses its paste keys there.
//
// Over another program the window does not take the focus (keysRouted, see
// KeyRouter): that program stays in front with its text field, and a paste
// only waits for the modifier keys, puts the window away and presses the
// paste keys.
//
// Opened from a text field of Win顺's own (the launcher's search box, the one
// by file dialogs, one in the settings window), the window drops down under
// that field (App) and goes back to it instead, Esc included: the field gets
// its caret and selection back, and a paste types the entry's text in there,
// over the selection.
class Clipboard : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    friend struct preview::PasteWriteProbe; // what a paste would write, the native clipboard untouched
    // The clipboard window is shown (App).
    Q_PROPERTY(bool active READ active NOTIFY activeChanged FINAL)
    Q_PROPERTY(QVariantMap entryLetters READ entryLetters NOTIFY entryHotkeysChanged FINAL)
    // Shown over another program that keeps the focus: the keys come from
    // KeyRouter (App), the search field shows its caret without the focus.
    Q_PROPERTY(bool keysRouted READ keysRouted NOTIFY keysRoutedChanged FINAL)
    Q_PROPERTY(QString syncStatus READ syncStatus NOTIFY syncStatusChanged FINAL)
    Q_PROPERTY(int syncPending READ syncPending NOTIFY syncStatusChanged FINAL)
    Q_PROPERTY(bool syncOnline READ syncOnline NOTIFY syncStatusChanged FINAL)
    // Pinned (the button in its header, issue #8): it stays up, on top of the
    // others, through pastes, clicks elsewhere and other programs coming to
    // the front, and takes no focus: a click on an entry pastes into the
    // program in front, again and again. The keys stay that program's until
    // the hotkey is pressed again or the search field clicked (keysWanted),
    // up to the next paste or the hotkey once more. Esc closes it, as it does
    // unpinned (close()). Not while it pastes into a field of Win顺's own.
    Q_PROPERTY(bool pinned READ pinned WRITE setPinned NOTIFY pinnedChanged FINAL)
    // The preview beside the list (Alt+P, →): as it was left, next time too
    // when previewRestore is on (Settings::clipboardPreviewRestore).
    Q_PROPERTY(bool previewOpen READ previewOpen WRITE setPreviewOpen NOTIFY previewOpenChanged FINAL)
    Q_PROPERTY(bool previewRestore READ previewRestore NOTIFY previewOpenChanged FINAL)
    // Its width as the user dragged it (logical pixels); 0: the default.
    Q_PROPERTY(int previewWidth READ previewWidth WRITE setPreviewWidth NOTIFY previewWidthChanged FINAL)
    // A picture's words (what Windows read in it) shown under it in the
    // preview; folded by default, as the user last left it (GitHub #414).
    Q_PROPERTY(bool pictureWords READ pictureWords WRITE setPictureWords NOTIFY pictureWordsChanged FINAL)
    Q_PROPERTY(int listWidth READ listWidth WRITE setListWidth NOTIFY listWidthChanged FINAL)
    // 0 keeps the automatic height; a user resize remembers logical pixels.
    Q_PROPERTY(int windowHeight READ windowHeight WRITE setWindowHeight NOTIFY windowHeightChanged FINAL)
    // The entries in "固定" listed before the rest, in their own order (the
    // switch at the end of the tabs): what is kept at hand stays at the top,
    // on the same Alt+number. Off: newest first, as Windows lists them.
    Q_PROPERTY(bool pinnedFirst READ pinnedFirst WRITE setPinnedFirst NOTIFY pinnedFirstChanged FINAL)
    Q_PROPERTY(bool recording READ recording NOTIFY stateChanged FINAL) // the history is on (settings)
    Q_PROPERTY(bool paused READ paused NOTIFY stateChanged FINAL) // ... but paused from the tray menu
    Q_PROPERTY(QString shortcut READ shortcut NOTIFY stateChanged FINAL) // what opens it: "Win+V"
    // The modifier that pastes the nth row with a digit: "alt", "ctrl", or ""
    // for none (Settings::clipboardNumberKeys).
    Q_PROPERTY(QString numberKeys READ numberKeys NOTIFY numberKeysChanged FINAL)
    Q_PROPERTY(QString numberHints READ numberHints NOTIFY numberKeysChanged FINAL)
    Q_PROPERTY(bool letterJump READ letterJump NOTIFY numberKeysChanged FINAL) // Settings::letterJump
    Q_PROPERTY(bool letterJumpOnOpen READ letterJumpOnOpen NOTIFY numberKeysChanged FINAL)
    Q_PROPERTY(int letterJumpOnOpenDelayMs READ letterJumpOnOpenDelayMs NOTIFY numberKeysChanged FINAL)
    Q_PROPERTY(QString letterJumpKey READ letterJumpKey NOTIFY numberKeysChanged FINAL) // auto | ctrl | alt | shift
    Q_PROPERTY(QString letterJumpKeys READ letterJumpKeys NOTIFY numberKeysChanged FINAL)
    // Bits 1 << n of the digits n left to one of Win顺's own shortcuts
    // (App::ownNumberDigits): their rows show the chord struck through.
    Q_PROPERTY(int numberKeysLeft READ numberKeysLeft NOTIFY numberKeysChanged FINAL)
    // Customizable window and entry shortcuts inside the clipboard panel (#530):
    // keyed by clipkeys::ActionInfo::id -> {text, key, modifiers}.
    Q_PROPERTY(QVariantMap actionKeys READ actionKeys NOTIFY actionKeysChanged FINAL)
    // What a click on a row does (Settings::clipboardClickAction): "none" only
    // selects it (GitHub #753), a double click pastes; "select" picks and
    // previews it, a double click pastes; "copy" puts it on the clipboard
    // (copyAndGo); "paste" pastes it, as Windows' own history does
    // (forum #137: the PC driven from a phone, where a double click is hard to hit).
    Q_PROPERTY(QString clickAction READ clickAction NOTIFY rowOptionsChanged FINAL)
    // The usual paste (Enter, a click, the number keys) drops the words'
    // formatting and Shift+Enter keeps it; off, the other way round
    // (Settings::clipboardPlainByDefault). Files and pictures go as they are.
    Q_PROPERTY(bool pastePlain READ pastePlain NOTIFY rowOptionsChanged FINAL)
    // The type and row heights the window is drawn in: dense | compact |
    // standard | roomy (Settings::clipboardUiSize, else the interface size).
    Q_PROPERTY(QString uiSize READ uiSize NOTIFY rowOptionsChanged FINAL)
    // Pictures on taller rows, their thumbnails large enough to make out
    // (Settings::clipboardPictureSize: "small", "standard", "large").
    Q_PROPERTY(QString pictureSize READ pictureSize NOTIFY rowOptionsChanged FINAL)
    // Opened over the caret or a search box (Placement.above), the window
    // upside down: the newest entry by it, older ones upwards
    // (Settings::clipboardFlipAbove).
    Q_PROPERTY(bool flipAbove READ flipAbove NOTIFY layoutOptionsChanged FINAL)
    // The search box at the end away from the caret, the entries by it
    // (Settings::clipboardSearchBoxSide "far"); else the search box by it.
    Q_PROPERTY(bool searchFar READ searchFar NOTIFY layoutOptionsChanged FINAL)
    // The search box shown (Settings::clipboardSearchBox); off, typed letters
    // search nothing and the row keeps only its buttons.
    Q_PROPERTY(bool searchBox READ searchBox NOTIFY layoutOptionsChanged FINAL)
    // 简洁样式 (Settings::clipboardSimple), as Windows' own history: a row shows
    // what was copied alone (no sign for words, no source and time, no 截图
    // tag, a picture without its name), the top row no buttons (their keys
    // stay), the footer only while it has something to say.
    Q_PROPERTY(bool simple READ simple NOTIFY layoutOptionsChanged FINAL)
    Q_PROPERTY(bool hoverPreview READ hoverPreview NOTIFY layoutOptionsChanged FINAL)
    Q_PROPERTY(bool rowButtons READ rowButtons NOTIFY layoutOptionsChanged FINAL)
    // The Logo at its search box's left end: as the launcher's (Settings::searchLogo, GitHub #547).
    Q_PROPERTY(bool searchLogo READ searchLogo NOTIFY layoutOptionsChanged FINAL)
    // Its hotkey held after it opened the window (GitHub #107, App,
    // Settings::clipboardHoldToStep): the key pressed again moves to the next
    // older row (stepped), letting go of the hotkey pastes that row as Enter
    // would. holdHint: letting go pastes now (a step made, a row picked, or
    // its modifiers held a second), and the footer says so; holdKeys: what
    // to let go of ("Ctrl"). holding: the hold is on, and a row chosen with
    // its number key or the mouse is picked for it (pickHeld), not pasted.
    Q_PROPERTY(bool holdToStep READ holdToStep NOTIFY holdChanged FINAL)
    Q_PROPERTY(bool holding READ holding NOTIFY holdChanged FINAL)
    Q_PROPERTY(bool holdHint READ holdHint NOTIFY holdChanged FINAL)
    Q_PROPERTY(QString holdKeys READ holdKeys NOTIFY holdChanged FINAL)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged FINAL)
    Q_PROPERTY(int category READ category WRITE setCategory NOTIFY categoryChanged FINAL)
    // Content-type filter ("all", "text", "links", "images", "files") orthogonal
    // to the scope/group tabs (全部, 固定, custom groups).
    Q_PROPERTY(QString typeFilter READ typeFilter WRITE setTypeFilter NOTIFY typeFilterChanged FINAL)
    // [{title, group (id, 0 for 全部), size (entries in a group)}]
    Q_PROPERTY(QVariantList categories READ categories NOTIFY categoriesChanged FINAL)
    // A program being named in the search ("@", "@wx"; GitHub #598): the row
    // of categories gives way to the programs to choose from, sourceChoices:
    // [{name, icon, count, word (what names it alone: "@微信"), chosen (the
    // one the search names in full)}], the one copied from last first, those
    // the letters typed so far fit. Empty while none is being named.
    Q_PROPERTY(bool namingSource READ namingSource NOTIFY sourceChoicesChanged FINAL)
    Q_PROPERTY(QVariantList sourceChoices READ sourceChoices NOTIFY sourceChoicesChanged FINAL)
    Q_PROPERTY(ws::ClipModel* items READ items CONSTANT FINAL)
    Q_PROPERTY(int total READ total NOTIFY listChanged FINAL) // entries in the history
    // Of them, in no group: what 清空 takes. With the groups' sizes, which every change of the history tells of.
    Q_PROPERTY(int clearable READ clearable NOTIFY categoriesChanged FINAL)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged FINAL)
    // statusText is a passing message for now (a paste that could not be made, Ctrl+Z to undo).
    Q_PROPERTY(bool flashing READ flashing NOTIFY statusChanged FINAL)
    Q_PROPERTY(QString separatorName READ separatorName NOTIFY separatorChanged FINAL)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY undoChanged FINAL)
    // Just dragged, while it opens elsewhere next time: the footer offers to
    // keep it there (GitHub #682: 剪贴板打开位置 was not found).
    Q_PROPERTY(bool spotOffered READ spotOffered NOTIFY spotOfferedChanged FINAL)
    // Where Enter pastes, when it is a field of Win顺's own ("搜索框"); empty
    // for the program that was in front.
    Q_PROPERTY(QString fieldName READ fieldName NOTIFY fieldChanged FINAL)
    // The field itself (Main.qml: the launcher folds its rows away while the
    // window is under its search box).
    Q_PROPERTY(QQuickItem* field READ field NOTIFY fieldChanged FINAL)
    // One local file or folder copied, in the preview beside the list: shown
    // as the search's preview shows it (GitHub #324), its pictures under
    // "image://clippreview/". Not in the hover's light preview, nor in the
    // display process (none there: ClipPreview keeps the light look).
    Q_PROPERTY(ws::FilePreview* filePreview READ filePreview CONSTANT FINAL)

public:
    enum Action {
        Paste,
        PasteOther, // Shift+Enter: as plain text, or with its formatting when that is not the usual (pastePlain)
        TypeText, // simulated keyboard typing (KEYEVENTF_UNICODE), for paste-disabled inputs (#624)
        Copy,
        Pin, // in or out of "固定"
        NewGroup, // asks for the name (groupNameRequested), then moves the row there
        LeaveGroup,
        OpenLink,
        Reveal,
        OpenImage,
        PinImage, // pictures (or picture files) on the screen (贴到屏幕): pinRequested; words: pinTextRequested
        EditImage, // the editing window (编辑), one picture or picture file: editRequested
        Remove,
        MoveUp, // in its group's own order (ClipModel::movable)
        MoveDown,
        RenameGroup, // on a category tab
        RemoveGroup,
        RemoveAll, // everything listed (not what is in a group, unless a group's tab)
        SaveFiles, // 保存为文件: a file each, in a folder asked for (saveAsFiles)
        SaveMerged, // the words of all in one file
        SendLan, // this history selection, without replacing the system clipboard
        EditNote, // 备注: a line of the user's own for the entry (noteRequested), found by the search
        Mask, // 遮住内容 / 显示内容: dots in the list and the preview (Clip::masked)
        EditText, // 修改文字: the entry's own words changed in the preview's place (textEditRequested)
        OpenHere, // on a tab: 打开时显示这里, the tab the window opens on (openTabChosen); again: 全部
        HideTab, // on a built-in category tab: put it away from the row of tabs
        SetHotkey, // 设置快捷键: the entry's own shortcut, recorded in the settings (hotkeyRequested)
        RemoveHotkey, // 去掉快捷键
        Compare, // two texts in the user's own compare program (comparetool, GitHub #803)
        OnlySource, // 只看从这个程序复制的: the search names the entry's program ("@微信"; GitHub #598)
        PasteTrimmed, PasteSpaces, PasteTabs, PasteJoined, PasteUpper, PasteLower,
        SendSync,
        TranslateText, // open the search box with the enabled translate plugin's keyword and text
        ShowTab = 500, // on a tab, + the hidden tab's place (hiddenTabKeys): back into the row
        MoveToGroup = 1000, // + the group's id
    };
    Q_ENUM(Action)

    Clipboard(ClipStore* store, ClipboardWatcher* watcher, QObject* parent = nullptr);
    ~Clipboard() override;

    bool active() const { return m_active; }
    void setActive(bool active);
    bool keysRouted() const { return m_keysRouted; }
    void setKeysRouted(bool routed);
    bool recording() const { return m_recording; }
    bool paused() const { return m_paused; }
    void setState(bool recording, bool paused, const QString& shortcut);
    QString shortcut() const { return m_shortcut; }
    QString numberKeys() const { return m_numberKeys; }
    QString numberHints() const { return m_numberHints; }
    void setNumberHints(const QString& hints);
    bool letterJump() const { return m_letterJump; }
    bool letterJumpOnOpen() const { return m_letterJumpOnOpen; }
    void setLetterJumpOnOpen(bool on);
    int letterJumpOnOpenDelayMs() const { return m_letterJumpOnOpenDelayMs; }
    void setLetterJumpOnOpenDelayMs(int delayMs);
    // Settings::letterJump, letterJumpKey, letterJumpKeys (GitHub #357).
    void setLetterJump(bool on, const QString& key, const QString& keys);
    QString letterJumpKey() const { return m_letterJumpKey; }
    QString letterJumpKeys() const { return m_letterJumpKeys; }
    void setNumberKeys(const QString& keys); // "alt", "ctrl" or "off"
    int numberKeysLeft() const { return static_cast<int>(m_numberKeysLeft); }
    void setNumberKeysLeft(unsigned digits);
    QVariantMap actionKeys() const;
    const ClipboardKeys& keys() const { return m_keys; }
    void setActionKeys(const ClipboardKeys& keys);
    QString clickAction() const { return m_clickAction; }
    QString pictureSize() const { return m_pictureSize; }
    QString uiSize() const { return m_uiSize; }
    void setRowOptions(const QString& clickAction, const QString& pictureSize, const QString& uiSize);
    bool pastePlain() const { return m_pastePlain; }
    void setPastePlain(bool plain);
    bool typeTextPaste() const { return m_typeTextPaste; }
    void setTypeTextPaste(bool on);
    // Whether a paste of `clips` is of their words alone: the usual one as
    // `usuallyPlain` says, `other` (Shift) the other one. Only words have a
    // formatting to drop: files and pictures go as they are the usual way,
    // their paths or an equation's words only by Shift.
    static bool pastesPlain(const std::vector<const Clip*>& clips, bool usuallyPlain, bool other);
    bool flipAbove() const { return m_flipAbove; }
    bool searchFar() const { return m_searchFar; }
    bool searchBox() const { return m_searchBox; }
    void setLayoutOptions(bool flipAbove, bool searchFar, bool searchBox = true);
    bool simple() const { return m_simple; }
    void setSimple(bool on);
    bool hoverPreview() const { return m_hoverPreview; }
    bool rowButtons() const { return m_rowButtons; }
    void setListOptions(bool hoverPreview, bool rowButtons);
    bool searchLogo() const { return m_searchLogo; }
    void setSearchLogo(bool on);
    bool holdToStep() const { return m_holdToStep; }
    void setHoldToStep(bool on);
    // Into a program run as administrator, the index service presses the
    // paste keys (GitHub #277); off: the user is told to press them.
    void setPasteElevated(bool on);
    void setShiftInsertApps(const QStringList& apps);
    bool holding() const { return m_holding; }
    bool holdHint() const { return m_holdHint; }
    QString holdKeys() const { return m_holdKeys; }
    // The hold (App), on an entry rather than a row: a copy coming in moves
    // it down, it stays the one. Begun as the window opens, on the first
    // entry once it shows (handleShown); a step; held a second without one
    // (that entry, the hint); let go (pasted as Enter, its keys past `guard`,
    // the hold's hook; false: the entry is gone, nothing pasted); over
    // without a paste (Esc, a click elsewhere, another key; a paste or a
    // drag of its own: holdInterrupted).
    void beginSteps(const QString& keys);
    void step();
    void holdFirst();
    bool finishSteps(std::unique_ptr<paste::Guard> guard = nullptr);
    void endSteps();
    // `row` chosen while held (GitHub #539): its number key (`other`: with
    // Shift, the other way of pasting), a click, Ctrl+click or Shift+click
    // (the rows picked stay picked). Letting go pastes as Enter would: the
    // picked rows if any, else this one (heldClips).
    Q_INVOKABLE void pickHeld(int row, bool other = false);
    // What letting go of the hold pastes now; nothing while it is not on.
    std::vector<const Clip*> heldClips() const;
    // The row of the entry the hold is on; -1 without one (the list empty as it opened).
    Q_INVOKABLE int heldRow() const;
    QString query() const { return m_query; }
    void setQuery(const QString& query);
    int category() const { return m_category; }
    void setCategory(int category);
    QString typeFilter() const;
    Q_INVOKABLE void setTypeFilter(const QString& type);
    QVariantList categories() const;
    bool namingSource() const { return m_namingSource; }
    QVariantList sourceChoices() const { return m_sourceChoices; }
    // The tab the window opens on (Settings::clipboardOpenTab, GitHub #404):
    // "all", "last" (the one it was left on, kept in the history's database)
    // or a tab's key (tabKey). One picked in a tab's menu is set here and
    // told by openTabChosen, for the settings.
    QString openTab() const { return m_openTab; }
    void setOpenTab(const QString& key) { m_openTab = key; }
    // For the settings' list: [{value, text}], 全部 and 上次看的 first, then the other tabs.
    QVariantList openTabChoices() const;
    ClipModel* items() { return &m_model; }
    int total() const { return static_cast<int>(m_store->clips().size()) - m_store->hiddenCount(); }
    QString statusText() const { return m_flash.isEmpty() ? m_status : m_flash; }
    bool flashing() const { return !m_flash.isEmpty(); }
    QString separatorName() const;
    bool canUndo() const { return !m_removed.empty() || m_removedGroup.has_value(); }

    QString syncStatus() const { return m_syncStatus; }
    bool syncOnline() const { return m_syncOnline; }
    int syncPending() const { return m_syncPending; }
    void setSyncStatus(const QString& status, bool online, int pending = 0);
    Q_INVOKABLE void openSync() { emit syncRequested({}, {}); }
    bool pinned() const { return m_pinned; }
    void setPinned(bool pinned);
    // Inside close(): the pin it drops is not to be acted on (App takes no keys back for a window on its way out).
    bool closing() const { return m_closing; }
    bool previewOpen() const { return m_previewOpen; }
    void setPreviewOpen(bool open);
    bool previewRestore() const { return m_previewRestore; }
    void setPreviewRestore(bool on);
    // A link's preview reads its page (Settings::clipboardLinkTitles, GitHub
    // #573): the title and what the page says of itself, kept with the entry
    // (ClipStore::setPage), its row then listed by the title. Asked when the
    // user looks at the link's preview and not when it is copied: an address
    // may be the user's alone, and nothing is asked for that nobody looks at.
    // Off: no page is asked for, and links show their address alone
    // (ClipStore::setLinkTitles, GitHub #804).
    void setLinkTitles(bool on);
    // A key or a token copied is kept from view as it comes in
    // (Settings::clipboardMaskSecrets, GitHub #590; ClipStore::setMaskSecrets).
    void setMaskSecrets(bool on);
    // What reads the page at an address (http or https), on a thread of its
    // own; empty: nothing there to read. Tests give one that asks nobody.
    using PageReader = std::function<linkpage::Page(const QString& address)>;
    void setPageReader(PageReader reader) { m_pageReader = std::move(reader); }
    int previewWidth() const { return m_previewWidth; }
    void setPreviewWidth(int width);
    bool pictureWords() const { return m_pictureWords; }
    void setPictureWords(bool shown);
    int listWidth() const { return m_listWidth; }
    void setListWidth(int width);
    int windowHeight() const { return m_windowHeight; }
    void setWindowHeight(int height);
    bool pinnedFirst() const { return m_pinnedFirst; }
    void setPinnedFirst(bool on);

    void setWindow(QWindow* window) { m_window = window; }
    // The window to paste into: the one in front before the clipboard opened
    // (pinned: before it took the keys; else the one in front as it pastes).
    void setTarget(HWND window)
    {
        m_target = window;
        m_targetLeft = false;
    }
    // That window left full screen for the clipboard (a game in exclusive
    // full screen: the clipboard took the focus over it, or it minimized
    // itself as the clipboard showed, GitHub #452): Esc brings it back, as
    // closing a menu over it would have left it in front.
    void setTargetLeft(bool left) { m_targetLeft = left; }
    HWND target() const { return m_target; }
    // The field of Win顺's own that had the keyboard as the window opened, if
    // any (see the class comment). Taken before the window takes the focus:
    // its selection is gone then.
    void setField(QQuickItem* field, const QString& name);
    QString fieldName() const { return m_field.item ? m_field.name : QString(); }
    QQuickItem* field() const { return m_field.item; }
    FilePreview* filePreview() const { return m_filePreview.get(); }
    // ClipPreview.qml: the area the file goes in (null: gone), the file
    // (Clipboard.preview's filePath; empty: none on this row), the colours.
    Q_INVOKABLE void showFile(QQuickItem* area, const QString& path, bool isDir, bool dark);
    // App: the window is on the screen from this process (not cloaked, not
    // left behind the display process's): only then is a file shown, a
    // document's handler being a window of its own over it.
    void setSeen(bool seen);
    void handleShown();
    void handlePlaced() { emit placed(); } // after handleShown, put where it opens: the preview may widen it now
    void handleHidden();
    void historyChanged(); // the store changed outside this class (copied, limits, cleared)
    void resumeHistory(); // the store was reopened: restore preferences and schedule unread pictures
    void suspendHistory(); // stop OCR work and discard transient rows before closing the store
    void refreshRecognition(); // an enhanced OCR package became available
    void retranslate();

    // On a row; on all of them, when it is one of several picked.
    // `other` (Shift) pastes the other way than the usual (pastesPlain).
    Q_INVOKABLE void paste(int row, bool other);
    Q_INVOKABLE void quickPaste(int row, bool other); // Alt+1 ... Alt+9: that row alone, as shown numbered (ShownRows.qml)
    // Part of an entry, selected in the preview (GitHub #375): pasted where
    // the entry would be, as plain text; the history keeps the entry whole.
    Q_INVOKABLE void pasteText(const QString& text);
    Q_INVOKABLE void copy(int row);
    // A click that copies (clickAction "copy"): as copy(), then the window
    // goes, ready for the Ctrl+V; pinned, it stays and gives the keys back.
    Q_INVOKABLE void copyAndGo(int row);
    // Dragged out as files (clipfiles::plan): pictures as they were copied,
    // words made files, files and folders as they are. The entries stay.
    Q_INVOKABLE void dragOut(int row);
    bool dragging() const { return m_dragging; } // do not hide the window during OLE's modal loop
    // A colour's other notation, as a new entry unless it would not read back
    // as that colour (#AARRGGBB).
    Q_INVOKABLE void copyText(const QString& text, bool remember);
    // ... a formula 公式识别 read (GitHub #514), its text in the form `formula`
    // (Word's, MathML: also in the formats Word takes as an equation); in the
    // history with `look`, a PNG of `lookSize` pixels drawn kClipLookScale
    // times (none: as plain text).
    void copyFormula(const QString& text, ClipFormula formula, const QByteArray& look, QSize lookSize, bool remember);
    // Whether a plugin pins and edits pictures (App::picturePlugin): 贴到屏幕
    // and 编辑 on a picture's menu only then.
    void setPictureVerbs(bool pin, bool edit) { m_pictureVerbs = {pin, edit}; }
    // The most pictures one 贴到屏幕 puts on the screen: the first ones of
    // several copied files or picked entries.
    static constexpr int kPinAtOnce = 10;
    void setLanSendAvailable(bool available, bool update = false) { m_lanSendAvailable = available; m_lanSendUpdate = update; }
    void setTranslateAvailable(bool available) { m_translateAvailable = available; }
    // A picture (a screen capture, a pin) onto the clipboard, the way copyText
    // puts text there: with `remember`, as a new history entry on top, whose
    // words are then read like any copied picture's; `screenshot`: one Win顺's
    // capture took (Clip::screenshot, the screenshot history). The PNG is made
    // off the GUI thread. `project`: the annotated picture's editable form
    // (opaque bytes, empty: none), kept with the history entry.
    // `words`: the text in the picture, read already by whoever hands it over
    // (the screenshot's pre-scan), kept as its words instead of reading it
    // again; none: read here, as any picture. `quiet`: its copy was heard
    // already (the screenshot's shutter), so no 复制提示音 (GitHub #727).
    void copyImage(const QImage& image, bool remember, bool screenshot = false, QByteArray project = {}, QString imageOrigin = {},
        std::optional<QString> words = {}, bool quiet = false);
    // A picture (saved, pinned) as an entry in the history only:
    // the system clipboard is left alone and nothing is announced. Subject to
    // the same recording switch and pause; the same pixels again move that entry to the top.
    void recordImage(const QImage& image, QByteArray project, bool screenshot = true, std::optional<QString> words = {});
    // An entry by its id, from outside the window (the launcher's screenshot
    // history, jt): onto the clipboard and pasted into `target`, the window
    // in front before the launcher, as the window pastes; only copied when
    // that is not a window to paste into. False if there is no such entry.
    bool pasteEntry(qint64 id, HWND target);
    // A global digit: keep the current program in front throughout. Never
    // activates it again if the user changes windows while letting go.
    void pasteDirect(qint64 id, HWND target);
    // An entry's own shortcut pressed (Clip::hotkey, App): with the window
    // up, as its row would paste; else straight into `target`, the program
    // in front, as pasteDirect.
    void pasteByHotkey(qint64 id, HWND target);
    const QVariantMap& entryLetters() const { return m_entryLetters; }
    Q_INVOKABLE void pasteLetter(const QString& letter);
    // The entries that have a global shortcut, [{id, hotkey}] in the
    // history's order; entryHotkeysChanged when that changes.
    const std::vector<std::pair<qint64, QString>>& entryHotkeys() const { return m_entryHotkeys; }
    // 粘贴为纯文本's global hotkey (GitHub #408), as PureText: the text the
    // clipboard holds, its formatting left behind, pasted as pasteDirect
    // pastes; the clipboard keeps the plain text. The history need not be on.
    void pastePlainNow(HWND target);
    // Entries by their ids out of the history, as remove() takes rows: undo()
    // (Ctrl+Z, here or in the launcher) puts them back.
    void removeEntries(const std::vector<qint64>& ids);
    Q_INVOKABLE void togglePin(int row);
    Q_INVOKABLE void remove(int row);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void moveToGroup(int row, qint64 group);
    // A row of a group, in the group's own order, to where row `to` is (a
    // drag, Ctrl+↑/↓); both must be movable and of the same group.
    Q_INVOKABLE bool canMove(int from, int to) const;
    Q_INVOKABLE void moveRow(int from, int to);
    Q_INVOKABLE qint64 addGroup(const QString& name); // 0 if empty or not saved
    Q_INVOKABLE bool enterGroup(qint64 group); // resolve by stable ID, then search only this group
    // One of sourceChoices clicked, by its `word` ("@微信"): the search names
    // that program alone, the other words kept; the one named already is
    // taken out again (GitHub #598).
    Q_INVOKABLE void chooseSource(const QString& word);
    Q_INVOKABLE void renameGroup(qint64 group, const QString& name);
    // The entry's note (GitHub #267): what the user typed after 备注 in its
    // menu; empty takes the note away. `color`: the one picked beside it
    // (GitHub #398, Clip::noteColor), 0 none.
    Q_INVOKABLE void setNote(qint64 id, const QString& note, int color);
    // The entry's words as the user changed them (GitHub #267). True: saved,
    // or the same as before; false with the reason shown (flash): another
    // entry is those words already, or nothing is left of them.
    Q_INVOKABLE bool setText(qint64 id, const QString& text);

    Q_INVOKABLE void toggleSelected(int row);
    Q_INVOKABLE void selectRange(int from, int to, bool add);
    Q_INVOKABLE void clearSelection();
    // Ctrl+A and 全部删除: the listed entries (this tab, this search). What is
    // in a group is left out, unless the tab is a group's. selectAll() returns
    // how many it picked; removeListed() can be undone as any delete.
    Q_INVOKABLE int selectAll();
    void removeListed();
    // The footer's 清空 key, as Windows' own history has one (website feedback
    // 1a9469e2: grown messy, it could only be emptied in the settings): every
    // entry in no group goes, whatever tab or search is up; 固定 and the
    // groups stay. Undone by Ctrl+Z as any delete, so nothing is asked.
    Q_INVOKABLE void clearHistory();
    int clearable() const; // how many clearHistory() would take
    Q_INVOKABLE void cycleCategory(int delta);
    // The tabs' own order and which built-in ones are put away (the state's
    // "tabs"): dragged over another tab, a built-in one hidden or shown
    // again from its menu. 全部 stays first, and cannot be hidden.
    Q_INVOKABLE void moveTab(int from, int to);
    Q_INVOKABLE void cycleSeparator();
    Q_INVOKABLE void close(); // Esc, Alt+F4, its hotkey while pinned: back to the field it came from, or closed, pinned or not
    void dismiss(); // its hotkey again, a paste: as close(), but pinned it stays up and only gives the keys back
    Q_INVOKABLE void wantKeys() { emit keysWanted(); } // the search field clicked: acquire or refresh routing
    // The search field clicked while the keys come from the program in front:
    // typed in from here on, so the window takes the focus after all. Routed
    // keys are letters; an input method composes only where the focus is
    // (Chinese by 双拼 or 五笔, which no pinyin search stands in for). The
    // routing is refreshed first: it goes on if Windows refuses the focus.
    Q_INVOKABLE void wantFocus()
    {
        emit keysWanted();
        emit focusNeeded();
    }
    Q_INVOKABLE void turnOn(); // the history, from the window's button
    Q_INVOKABLE void openShortcutSettings() { emit shortcutSettingsRequested(); } // the shortcut panel's last row
    bool spotOffered() const { return m_spotOffered; }
    void offerSpot(bool offer = true);
    Q_INVOKABLE void keepSpot(); // the footer's button
    // Ctrl++ / Ctrl+- / Ctrl+0: step 剪贴板大小 (+1 larger, -1 smaller, 0 reset to follow).
    Q_INVOKABLE void adjustUiSize(int delta) { emit uiSizeStepRequested(delta); }
    void flash(const QString& message);

    // The preview of a row: {kind, text, more, files, thumbnail, image,
    // width, height, swatch, colors, source, sourceIcon, time, size,
    // formatted, group}.
    Q_INVOKABLE QVariantMap preview(int row) const;

    // Context menus (ContextMenu.qml): of a row, of a category tab, of the type filter.
    Q_INVOKABLE QVariantList menuItems(int row) const;
    Q_INVOKABLE QVariantList categoryMenuItems(int category) const;
    Q_INVOKABLE QVariantList typeFilterMenuItems() const;
    Q_INVOKABLE void trigger(int row, int action);
    Q_INVOKABLE void triggerCategory(int category, int action);
    Q_INVOKABLE void triggerTypeFilter(int action);
    Q_INVOKABLE QRectF screenArea(QPointF globalPos) const;
    Q_INVOKABLE void prepareMenuWindow(QWindow* menu) const;

signals:
    void lanSendRequested(const QString& text, const QStringList& files);
    void lanSendSetupRequested(bool update);
    void shortcutSettingsRequested(); // the settings' overview of all shortcuts
    void spotOfferedChanged();
    void keepSpotRequested(); // App: where it stands is where it opens from now on
    void uiSizeStepRequested(int delta); // Ctrl++ / Ctrl+- / Ctrl+0 (App::stepClipboardUiSize)
    void quickPasteFailed(const QString& message); // no panel to show a failure in: App's notification
    void saveProblem(const QString& message); // saveAsFiles, the panel gone: App's notification
    void numberKeysChanged();
    void actionKeysChanged();
    void rowOptionsChanged();
    void layoutOptionsChanged();
    void holdChanged();
    void stepped(int row); // the hold moved on to this row: the current one now
    void holdPicked(); // pickHeld: letting go pastes (App)
    void holdInterrupted(); // a paste or a drag of its own while held: the hold is over (App)
    void browseStepRequested(); // own-window hotkey: next row, no paste on release
    void activeChanged();
    void keysRoutedChanged();
    void syncStatusChanged();
    void syncRequested(const QString& text, const QStringList& files);
    void pinnedChanged();
    void previewOpenChanged();
    void previewWidthChanged();
    void pictureWordsChanged();
    void listWidthChanged();
    void windowHeightChanged();
    void pinnedFirstChanged();
    void keysWanted(); // a search-field click: acquire or refresh routing (App)
    void keysReleased(); // pinned, the hotkey again: the keys and the focus back to the program (App)
    // A paste's write to the clipboard: the first as it starts, the second
    // once it is there (0: it could not be). What reads the clipboard for a
    // pin waits for the second (App: the screenshot plugin).
    void clipboardWriteStarted();
    void clipboardWritten(qint64 sequence);
    void copied(); // something of Win顺's is on the clipboard to be pasted: a copy, not a paste
    // The window takes the focus after all (App), from the program that kept
    // it: before handing over to another program (a link opened), which may
    // come to the front only from the one in front.
    void focusNeeded();
    void stateChanged();
    void queryChanged();
    void categoryChanged();
    void typeFilterChanged();
    void openTabChosen(const QString& key); // 打开时显示这里 in a tab's menu: into the settings (App)
    void groupSearchRequested();
    void categoriesChanged();
    void sourceChoicesChanged();
    void listChanged(); // rows replaced: select the first
    void statusChanged();
    void separatorChanged();
    void undoChanged();
    void shown();
    void placed();
    void dismissRequested();
    void turnOnRequested();
    void contextMenuKeyPressed(); // Menu key / Shift+F10, while the window is shown
    // A Shift alone under a Chinese layout, the keys routed here (App): meant
    // to switch to Chinese, which takes the focus; pinyin finds Chinese anyway.
    void pinyinHintRequested();
    void groupNameRequested(int row, qint64 group); // a name for a new group (group 0) for the row, or a new one for `group`
    void noteRequested(qint64 id, const QString& note, int color); // a note for the entry, starting from the one it has
    void textEditRequested(qint64 id, const QString& text); // the entry's words to change, starting from what they are
    void hotkeyRequested(qint64 id); // 设置快捷键: its own shortcut to record (App, in the settings)
    void entryHotkeysChanged(); // an entry got or lost a shortcut, or went with one (entryHotkeys)
    void fieldChanged();
    // The field the window goes back to: its own window in front again (App).
    void fieldRequested(QQuickItem* field);
    // 贴到屏幕 and 编辑 on a picture, for the plugin that does them
    // (App::pictureAction; the screenshot plugin): an entry's own (`id`), or
    // a picture file a 文件 entry names (`file`, id 0). `slot`: its place
    // among several pinned at once, each set a little off the one before.
    void pinRequested(qint64 id, const QString& file, int slot);
    void pinTextRequested(const QString& text); // 贴到屏幕 on words (GitHub #388)
    void editRequested(qint64 id, const QString& file);
    void translateTextRequested(const QString& text); // 翻译 on a text entry (when a translate plugin is enabled)

private:
    struct { bool pin = false; bool edit = false; } m_pictureVerbs;
    struct Category {
        ClipFilter::Category kind;
        qint64 group = 0;
    };
    // Where a paste goes: only onto the clipboard (a copy; ClipboardThenGo:
    // and the window goes), into the program that was in front, into a field
    // of Win顺's own, or typed keystroke-by-keystroke.
    enum class Into { Clipboard, ClipboardThenGo, Program, Field, CurrentProgram, TypeProgram };
    void copyRows(int row, Into into);
    // A field of Win顺's own, as it was when the window opened.
    struct Field {
        QPointer<QQuickItem> item;
        QString name;
        int cursor = 0;
        int anchor = 0;
        bool oneLine = true; // a TextInput: line breaks go in as spaces
    };
    std::vector<Category> categoryList() const;
    QString categoryTitle(const Category& category) const;
    std::optional<Category> categoryForKey(const QString& key) const;
    static QString typeKey(ClipFilter::Category kind);
    static std::optional<ClipFilter::Category> typeForKey(QStringView key);
    // A tab as Settings::clipboardOpenTab names it: "all", "pinned", "group:<id>".
    static QString tabKey(const Category& category);
    int tabIndex(const QString& key) const; // -1: no such tab (a group since removed)
    void hideTab(const QString& key);
    void restoreTab(const QString& key);
    QStringList hiddenTabKeys() const { return m_tabHidden; } // the built-in ones put away
    void saveTabs() const;
    bool categoryIsGroup() const; // the tab shown is a group's
    void refresh(bool reset = false);
    void syncEntryHotkeys(); // only when the history or its shortcuts change, not on every search/tab switch
    void refreshSourceChoices(const QString& query); // namingSource and sourceChoices, for these words
    bool sourceNamed(const QString& word) const; // the search names that program in full ("@微信")
    void refreshStatus();
    void failPaste(const QString& message);
    static QString elevatedHint(); // the paste left to the user, into a program run as administrator
    void pasteThroughService(HWND target); // the index service presses the keys there (GitHub #277)
    void cancelOverwrittenPaste(DWORD current);
    void aimAtFrontProgram(); // pinned, clicked: the paste goes to the program in front now
    std::vector<const Clip*> targets(int row) const; // the row, or the picked ones it is one of
    void pasteClips(const std::vector<const Clip*>& clips, bool other, Action action = Paste);
    void typeEntry(int row);
    void startTypeText(QString text, std::vector<qint64> touched); // paste(), once the rows are entries
    // A picture 贴到屏幕 and 编辑 take: an entry's own, or a file it names.
    struct Picture {
        qint64 id = 0; // the entry's, for its own picture
        QString file; // else the picture file
        bool animated = false; // its own picture is: its first frame goes
    };
    // The pictures of the entries, in their order (a 文件 entry's in its
    // own); none unless each is a picture, or files that are all pictures
    // the plugin reads (isPinnablePicture).
    static std::vector<Picture> pictures(const std::vector<const Clip*>& clips);
    // On the screen (pinRequested), at most kPinAtOnce: those whose file is
    // still being written or is gone left out, and said so.
    void pinPictures(std::vector<Picture> pictures);
    void editPicture(const Picture& picture);
    ClipWrite writeFor(
        const std::vector<const Clip*>& clips, bool plainText, QString* problem, HWND target = nullptr) const;
    void startPaste(ClipWrite write, Into into, std::vector<qint64> touched, QString done);
    void beginWrite(); // dispatches m_write to m_watcher immediately
    void encodeImage(const QImage& image, bool remember, bool screenshot, QByteArray project,
        std::shared_ptr<DelayedClipboardPng> delayedPng, std::optional<QString> words = {});
    void writeCopiedImage(const QImage& image, std::shared_ptr<DelayedClipboardPng> delayedPng, bool screenshot,
        std::uint64_t generation, QString imageOrigin, bool quiet, int retries = 0);
    // copyImage's (and recordImage's) history entry, encoded off the GUI thread.
    void storeImage(const QByteArray& png, const QByteArray& hash, QSize size, bool screenshot,
        const QByteArray& project, const std::optional<QString>& words);
    void onWritten(std::optional<DWORD> sequence);
    void reactivateTarget(); // m_pasteWindow, in front all along, if it reads the clipboard only as it comes
    void returnToField(QString text); // `text` typed into it; none: Esc
    void fillField(); // it has the keyboard again (or waited long enough)
    void dropUndo();
    QString separator() const;
    void loadHistoryState();
    // The picture the program did not live through reading last time (the
    // recognizer's guard file): read again after the others, once; the
    // second time given up, as a picture without words.
    void takeCrashedReading();
    // The row (or the picked ones) as files in a folder asked for, starting
    // in the one shown by the file manager it was opened over (else the last
    // one); selected there afterwards.
    void saveAsFiles(int row, bool merged);
    static bool comparable(const std::vector<const Clip*>& clips); // two entries of words, none kept from view
    void compare(int row);
    void sendSelection(int row, bool sync);
    void placeFile(); // showFile's, as things are now

    ClipStore* m_store;
    ClipboardWatcher* m_watcher;
    ClipModel m_model;
    // A copied file's own text for the preview (GitHub #324): its start, read off the GUI thread once
    // for the file as it is now (its size and time); the last few are kept.
    struct FileHead {
        QString path;
        qint64 size = 0;
        qint64 modifiedMs = 0;
        bool ready = false;
        QString text; // none: not a text file, or nothing in it
        bool cut = false; // the file goes on
    };
    const FileHead* fileHead(qint64 clip, const QString& path, qint64 size, qint64 modifiedMs) const; // null: being read, asked again then
    mutable std::vector<FileHead> m_fileHeads;
    // A link's page for the preview (setLinkTitles): asked for once in a run
    // per entry as it is (by its text's hash: changed, it is another
    // address), whether it came or not. True while it is being read: the
    // row's preview is asked for again when it has come (ClipModel::pageRead).
    bool pageReading(const Clip& link) const;
    void pageArrived(qint64 id, const QByteArray& hash, const linkpage::Page& page);
    mutable QHash<qint64, QByteArray> m_pagesAsked;
    mutable QSet<qint64> m_pagesReading;
    PageReader m_pageReader;
    std::unique_ptr<FilePreview> m_filePreview;
    QPointer<QQuickItem> m_fileArea;
    QString m_filePath;
    bool m_fileIsDir = false;
    bool m_fileDark = false;
    bool m_seen = false;
    TextRecognizer m_recognizer; // the words in pictures, for the search
    QTimer m_backlogTimer;
    bool m_refreshRecognition = false;
    // Pictures that came with their words (copyImage's `words`), until their
    // file is saved: kept then, the picture not read again.
    QHash<qint64, QString> m_wordsInHand;
    QSet<qint64> m_rereading; // read by another recognizer before: once all are back, it is noted
    qint64 m_crashedReading = 0; // see takeCrashedReading; 0: none
    QPointer<QWindow> m_window;
    // Pictures dragged out, copied here first (a folder each, by id): kept
    // until the app ends, as the program dropped on may copy them later.
    // Made on the first drag; what a crash left is removed at the start.
    QString m_dragFolder;
    int m_drags = 0; // words dragged out: a folder of their own each time, under the names they make
    bool m_dragging = false;
    bool m_saving = false; // saveAsFiles: from the menu until written
    bool m_sending = false; // preparing this selection, before choosing a device
    QString m_syncStatus;
    bool m_syncOnline = false;
    int m_syncPending = 0;
    bool m_lanSendAvailable = false;
    bool m_lanSendUpdate = false;
    bool m_translateAvailable = false;
    bool m_active = false;
    bool m_keysRouted = false;
    bool m_pinned = false;
    bool m_closing = false;
    bool m_previewOpen = false;
    bool m_previewRestore = false;
    int m_previewWidth = 0;
    bool m_pictureWords = false;
    int m_listWidth = 480;
    int m_windowHeight = 0;
    bool m_pinnedFirst = false;
    bool m_recording = true;
    bool m_paused = false;
    QString m_shortcut;
    QString m_numberKeys = QStringLiteral("alt");
    QString m_numberHints = QStringLiteral("always");
    bool m_letterJump = false;
    bool m_letterJumpOnOpen = false;
    int m_letterJumpOnOpenDelayMs = 0;
    QString m_letterJumpKey = QStringLiteral("auto");
    QString m_letterJumpKeys = QStringLiteral("ASDFGHJKLQWERTYUIOPZXCVBNM");
    unsigned m_numberKeysLeft = 0;
    ClipboardKeys m_keys;
    QString m_clickAction = QStringLiteral("select");
    bool m_pastePlain = false;
    bool m_typeTextPaste = false;
    QString m_pictureSize = QStringLiteral("standard");
    QString m_uiSize = QStringLiteral("standard");
    bool m_flipAbove = true;
    bool m_searchFar = false;
    bool m_searchBox = true;
    bool m_simple = false;
    bool m_hoverPreview = true;
    bool m_rowButtons = true;
    bool m_searchLogo = true;
    bool m_holdToStep = false;
    bool m_pasteElevated = true;
    std::vector<std::wstring> m_shiftInsertApps;
    bool m_holding = false; // beginSteps .. endSteps
    bool m_holdHint = false;
    bool m_spotOffered = false;
    bool m_holdPicked = false; // pickHeld: the rows picked (if any) are what letting go pastes
    bool m_heldOther = false; // picked with Shift: the other way of pasting
    QString m_holdKeys;
    qint64 m_heldId = 0; // the entry the hold is on; 0: none (the list empty as it opened)
    QString m_query;
    bool m_namingSource = false; // namingSource
    QVariantList m_sourceChoices; // sourceChoices, as refresh() last made them
    int m_category = 0;
    QString m_categoryKey = QStringLiteral("all"); // the tab m_category shows, kept when tabs come and go
    ClipFilter::Category m_typeFilter = ClipFilter::Category::All; // orthogonal content-type filter
    QStringList m_tabOrder; // every tab's key in the row's own order; the ones not listed come after
    QStringList m_tabHidden; // the built-in tabs put away (never "all")
    QString m_openTab = QStringLiteral("all");
    QVariantMap m_entryLetters; // letter -> entry id, outside the system hotkey table
    std::vector<std::pair<qint64, QString>> m_entryHotkeys; // entryHotkeys(), as of the last refresh()
    QString m_lastTab; // the tab key it was left on (the database's lastTab), for 上次看的
    QString m_status;
    QString m_flash;
    QTimer m_flashTimer;
    QString m_separator; // newline | space | comma | tab | none
    // For undo: the entries removed last, or the group.
    std::vector<ClipRecord> m_removed;
    std::optional<ClipGroupRecord> m_removedGroup;

    // A paste in progress (see the class comment).
    HWND m_target = nullptr;
    bool m_targetLeft = false; // minimized itself as the clipboard showed (setTargetLeft)
    Field m_field; // the window's, while it shows
    bool m_pasting = false;
    ClipWrite m_write;
    Into m_into = Into::Clipboard;
    QString m_fieldText; // typed into the field once the clipboard has it
    QString m_typeText; // typed keystroke-by-keystroke once the target is in front (#624)
    std::atomic<bool> m_typeCancel {false};
    std::vector<qint64> m_touched; // moved up once pasted (joined pastes; a single one moves up by itself)
    QString m_doneMessage; // a copy without pasting says so
    HWND m_pasteWindow = nullptr;
    std::unique_ptr<paste::Guard> m_nextGuard; // finishSteps', for startPaste
    std::unique_ptr<paste::Guard> m_pasteGuard; // the hook its keys go past (a hold's paste)
    QElapsedTimer m_pasteClock;
    DWORD m_pasteSequence = 0; // identifies the watcher's successful write
    QElapsedTimer m_frontClock; // since the target came to the front
    // The target reads the clipboard only as it comes to the front, and came
    // there for this paste: made to leave it and come back (paste::reactivate),
    // or back from the clipboard window that had it. Its keys wait longer (#432).
    bool m_reactivated = false;
    bool m_holdWrites = false; // probes only (PasteWriteProbe): keep every write off the native clipboard
    const char* m_route = ""; // which way the paste went, for the journal (onWritten)
    QTimer m_keysTimer; // waits for the modifier keys to be let go
    QTimer m_focusTimer; // waits for the target to be in front
    // Going back to a field: it, and the text that goes in.
    Field m_returning;
    QString m_returnText;
    QElapsedTimer m_returnClock;
    QTimer m_returnTimer; // waits for the field to have the keyboard
    bool m_readingPlain = false; // pastePlainNow: waiting on the watcher's background read
    bool m_writeAnnounced = false; // clipboardWriteStarted emitted and not yet paired with clipboardWritten
    std::uint64_t m_imageCopyGen = 0; // latest copyImage generation (drops superseded retries)
    std::unique_ptr<ComWorker> m_filePasteWorker;
    std::unique_ptr<ComWorker> m_typeWorker; // sendTypedText: off the GUI thread (#624)
    std::unique_ptr<ComWorker> m_elevatedPasteWorker; // pasteThroughService: the pipe to the index service
    std::unique_ptr<ComWorker> m_saveWorker; // saveAsFiles: asks the file manager, copies the files
    std::unique_ptr<ComWorker> m_sendWorker; // exports a stable history selection, without copying source folders
    std::unique_ptr<ComWorker> m_imageWorker; // copyImage's PNG queue; last, so joined first without blocking the GUI thread
};

} // namespace ws
