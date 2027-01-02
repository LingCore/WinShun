#pragma once

#include "SearchTypes.h"

#include <QByteArray>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <cstdint>

class QJsonObject;

// Paths in text that other programs show or hand over, or that the user
// types: what was copied, what a file dialog's controls say, a path being
// typed into the search bar under file dialogs (and what it names on disk).
namespace ws::pathtext {

// Identity for stored paths: Windows/SMB ignore case; WSL preserves Linux
// component case while treating its two host aliases as the same source.
QString pathKey(QStringView path);
bool samePath(QStringView a, QStringView b);

// A path copied as text: the first line, maybe in quotes (Explorer's "Copy
// as path"), maybe a file:/// URL or with %VARIABLES%. An absolute path on a
// drive ("C:\…") or a share ("\\server\share\…"), with backslashes and
// without a trailing one (but "C:\"); else empty.
QString pathFromText(const QString& text);

// A path being typed, split where the name being typed starts:
// "D:\Pro" -> {"D:\", "Pro"}, "D:\Projects\" -> {"D:\Projects", ""},
// "D:" -> {"D:\", ""}. Taken as pathFromText() takes text (quotes, file:
// URLs, %VARIABLES%). An empty `folder`: the text is no path, or the name
// has characters no name can have ("D:\*.pdf").
struct TypedPath {
    QString folder;
    QString name;
};
TypedPath splitTyped(const QString& text);

// GitHub #52, with only some folders indexed (`chosen`, as IndexService has
// them: "C:\Users\me\Documents", "D:" for a whole drive): whether `path` is
// one of them or lies inside one. Names compared as Windows does (case aside).
bool inChosenFolders(const QStringList& chosen, const QString& path);
// The folder a path typed or pasted names (splitTyped) when it is on a drive
// by letter and not in `chosen`, with the name typed after it; empty for
// text that is no such path (a share is not walked here: the network has its
// own list), or a folder that is indexed.
TypedPath typedOutside(const QString& text, const QStringList& chosen);

// What the launcher says about the folders chosen when a search ends (#52).
enum class ScopeNote : std::uint8_t {
    None,
    Outside, // the folder typed is not indexed: search it this once, or add it
    Chosen, // few rows found: only the chosen folders are indexed, there may be more elsewhere
};
// `foldersOnly`: only the chosen folders are indexed (never with whole disks);
// `outside`: the folder typed is not among them; `dismissed`: the user closed
// the Chosen note for good; `rows` found against `fewRows`; `typed`: the
// length of what was typed (one letter finds few anywhere).
ScopeNote scopeNote(bool foldersOnly, bool outside, bool dismissed, int rows, int fewRows, qsizetype typed) noexcept;

// A path typed from some folder along the way, not from a drive:
// "tools/screenshots/" -> {{"tools", "screenshots"}, true},
// "src\app\App.cpp" -> {{"src", "app", "App.cpp"}, false}. Empty `names`
// for what is no such path: no separator, an absolute path (splitTyped),
// what no name can be ("*.pdf", "!draft\", "a/ b", "..").
struct RelativePath {
    QStringList names;
    bool folder = false; // ends in a separator: the last name is a folder's
};
RelativePath splitRelative(const QString& text);

// What `typed.folder` holds that `typed.name` matches, as the search box
// matches names (anywhere in the name, by pinyin too; everything when no
// name is typed): exact suffixes first, then folders, by match and in Explorer's
// order (numbers by their value). With no name typed, the folder itself
// comes first. Hidden entries are left out, as Explorer leaves them out; at
// most `max`. Reads the disk: not on the GUI thread.
SearchResults listTyped(const TypedPath& typed, bool foldersOnly, int max);

// The extensions a file dialog's file type names, in lower case: "Text
// files (*.txt;*.log)" -> {"txt", "log"}. Empty when it takes every file
// ("*.*") or names no plain extension.
QStringList filterExtensions(const QString& fileType);

// The folder an address bar's caption names: "Address: C:\Windows" ->
// "C:\Windows". Empty for a place that is no folder on disk ("Address:
// This PC").
QString folderFromAddress(const QString& caption);

// The localized label after the address bar's prefix ("地址: 桌面" -> "桌面",
// "Address: Desktop" -> "Desktop"), trimmed; empty if blank.
QString addressLabel(QStringView caption);

// Whether two paths name the same folder: case and a trailing backslash aside.
bool sameFolder(const QString& a, const QString& b);

// The folder a click on 不再搜索此文件夹 leaves out for a result: a folder's
// own path, a file's folder, with backslashes and none at the end. Empty
// when that is a root, which nobody means by a click on one row: a drive's
// ("D:\"), a share's ("\\nas\docs") or a server's ("\\nas"); and for a path
// that is no absolute path on a drive or share.
QString excludeTarget(const QString& path, bool isDir);
// The folder one level up from `folder`, for 改成上一级; empty when that
// would be a root (as above) or there is no folder above.
QString excludeAbove(const QString& folder);

// Whether `path` lies directly in `folder`, one level down and no deeper
// (the "this level only" search of a folder's window): case, a trailing
// backslash, slashes and a \\?\ long-path prefix aside. `C:\abc` does not hold
// `C:\abcd\x`; a drive's or share's root holds its first level; the folder
// itself is not in it. Empty when either is no absolute path.
bool isDirectChild(const QString& folder, const QString& path);

// The folder a panel of Total Commander shows, from the text over its file
// list: "c:\Windows\*.*" -> "C:\Windows" (the filter after the last
// backslash goes). Empty for what is no folder on a drive or share: an FTP
// site, a plugin's "\\\Uninstaller64\*.*".
QString folderFromTotalCommander(const QString& text);

// A folder tab of Directory Opus, as `dopusrt /info <file>,paths` lists the
// tabs of its windows ("listers").
struct OpusTab {
    QString path; // on a drive or share; tabs on other places are left out
    quintptr lister = 0; // its window
    // 1: the tab in front on the side with the focus; 2: the one in front
    // on the other side (two file displays); 0: a tab behind.
    int state = 0;
    quintptr tab = 0; // the file-display container HWND, parent of the focused file display in a dual lister
    bool active = false; // in the lister used last, where dopusrt's commands go
};
QList<OpusTab> opusTabs(const QByteArray& xml);
// That answer is one (`<results ... result="1">`), whatever it lists: a tab
// that shows no path (This PC) is left out of it (Opus 13.25, GitHub #82).
bool opusAnswered(const QByteArray& xml);

// What a tab of Directory Opus has selected, as `dopusrt /info
// <file>,listsel,<tab>` lists it, in the order shown. `path` is Opus's name
// for it, not always a file on disk (inside a zip, on a phone).
struct OpusItem {
    QString path;
    QString name;
};
QList<OpusItem> opusSelection(const QByteArray& xml);
// Of several selected, the one to preview, for a file manager that does not
// say which has the focus (Opus, Arke): the one added since `before`
// (Shift+↓, Ctrl+click); else `shown` while it is still among them; else the
// first. -1 when nothing is.
qsizetype pickSelected(const QStringList& selected, const QSet<QString>& before, const QString& shown);
qsizetype opusPick(const QList<OpusItem>& selected, const QSet<QString>& before, const QString& shown);

// A folder tab of XYplorer, from what its window answers when asked which
// folders it shows (filemanager::, a script sent by WM_COPYDATA): a first
// line "1" when both panes are shown ("0": one), then a line per pane, the
// active one first, holding its tabs' paths joined by '|', the tab on top
// first, as xyplorerAskScript has them ("C:" for a drive, no backslash at the
// end). What is no folder on a drive or share is left out: This PC, a
// search's results. A tab with a quick search ("C:\?*.bmp") stands for its
// folder. The other pane's tabs count only while it is shown.
struct XYplorerTab {
    QString path;
    int state = 0; // as OpusTab::state
};
QList<XYplorerTab> xyplorerTabs(const QString& reply);

// A folder read from XYplorer's address bar or window title when its scripting
// interface cannot answer (XYplorerFree, elevated XYplorer, or a modal dialog).
// Strips \\?\ prefixes and "?pattern" quick searches; empty for virtual places
// or plain folder names without an absolute path.
QString xyplorerFolderFromAddress(const QString& text);
QString folderFromXYplorerTitle(const QString& title);

// `text` as a string in an XYplorer script: in single quotes, in which
// nothing is resolved (%VARIABLES%, <variables>), one inside doubled.
QString xyplorerQuoted(const QString& text);

// The scripts Win顺 sends a running XYplorer. They use only what versions from
// 12.30 (2013) on know: a function a version lacks opens its "undefined
// function" window on the user's screen (GitHub #740). pathreal(), which turns
// "Documents" into the folder on disk, is asked for from 22.40.0244 on only;
// before that such a tab keeps its name, for the caller to look up.
// Asks for what xyplorerTabs reads, sent to the window `ours` (decimal).
QString xyplorerAskScript(const QString& ours);
// Brings the tab showing `folder` in the active pane to the front, or opens
// one, and selects `names` there (none: nothing). Scripts run in order: the
// list is loaded by the time it is selected in. The tab on top already is left
// as it is: seltab loads it again, which drops its selection and moves its list.
// When `ours` (decimal HWND) is given, appends `copydata <ours>, 'ok', 0;` so
// the caller can verify the script actually ran instead of being ignored (#941).
QString xyplorerGoScript(const QString& folder, const QStringList& names, const QString& ours = {});
// Navigates the active pane's current tab in place to `folder` (preserving
// Back history), then selects `names` (none: nothing) and focuses XYplorer.
// Appends the same `copydata` acknowledgement when `ours` is non-empty.
QString xyplorerCurrentTabScript(const QString& folder, const QStringList& names, const QString& ours = {});

// A script that selects `names` (file names in XYplorer's list) with the
// first one focused, and brings that one into sight. XYplorer's selectitems,
// like its own /select=, selects without scrolling: a file far down a long
// folder stayed out of sight. In a details view (get('view') 0 or 1, one item
// a row) one out of sight is scrolled to the middle of the list (topindex(),
// XYplorer 22.10 on); in the other views, and in older versions, as its keys
// would take it there (sel), which leaves only that one selected: the others
// are selected again. With one name it goes on the command line too, between
// | (/script=|…|): it holds no | then ("or", not "||"; but "&&", not "and",
// which sent by WM_COPYDATA kept the whole script from running).
QString xyplorerSelectScript(const QStringList& names);

// The windows of Pulse (GitHub #41) as its session.json keeps them, the one
// used last first: Pulse has no interface to ask, and draws its windows
// itself (nothing for UI Automation but the title). Each with where it is
// when restored (GetWindowPlacement's rcNormalPosition, as Pulse sees it),
// then its folders: the pane with the focus in the tab in front (state 1),
// that tab's other panes (2), the other tabs' panes (0), as XYplorerTab.
// Paths lose the "\\?\" Pulse keeps them with; its own places (This PC,
// the Recycle Bin, a search: "" and "pulse:…") are left out. A session of
// one window (version 7 and before: no windows[]) is that window.
struct PulseWindow {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    // What the title shows while it is Pulse's only window, as pulseTitle()
    // makes it: the last name of the folder in its front pane ("C:" for a
    // drive). Empty when that pane shows a place of Pulse's own, named in
    // Pulse's language.
    QString frontName;
    QList<XYplorerTab> folders;
};
QList<PulseWindow> pulseWindows(const QByteArray& session);
// The title of Pulse's only window whose front pane shows the folder named
// `name`: "乙 — Pulse". (With more windows, each is called by a name of its
// own: the folder its panes have in common, or the user's.)
QString pulseTitle(const QString& name);
// Whether Pulse's preferences (its app.json) have its global search come on a
// double Ctrl, as it is by default once that search is on: either Ctrl, so
// taking one side only does not keep clear of it.
bool pulseDoubleCtrl(const QByteArray& preferences);

// Arke (GitHub #542) answers requests in JSON, by WM_COPYDATA or its command
// line (its docs/integration.md, version 1: fields are only ever added).
// The windows of its answer to "state", front to back, each with its handle
// and its folders: the active pane of the active tab (state 1), that tab's
// other pane (2), the other tabs' panes (0), as XYplorerTab. Only folders on
// a drive or share: Home, the Recycle Bin, search results and servers
// (kinds other than "folder") are left out.
struct ArkeWindow {
    quintptr window = 0;
    QList<XYplorerTab> folders;
};
QList<ArkeWindow> arkeWindows(const QByteArray& reply);
// The items selected in the active pane of the window `window`, in that
// answer asked with the selection: full paths on a drive or share (none for
// what a server holds).
QStringList arkeSelection(const QByteArray& reply, quintptr window);
// The request for that answer. Without the selected items unless `selection`:
// nothing but the preview needs them, and Arke would take long to list
// thousands.
QByteArray arkeStateRequest(bool selection = false);
// The request that shows `folder` in the window asked, in a new tab or in
// its active pane, with the items named `select` selected there.
QByteArray arkeOpenRequest(const QString& folder, bool newTab, const QStringList& select = {});
// Arke's answer to that says it will ({"v":1,"ok":true}).
bool arkeAccepted(const QByteArray& reply);
// Arke's external_preview runs this copy of WinShunSearch.exe on the selected file.
bool arkePreviewMatches(const QString& command, const QString& program);
// Custom display name configured in Arke's settings.json ("place_names") for
// `folder`, formatted as Arke shows it ("Backup (Z:)" for a drive root, plain
// custom name otherwise); empty when none is configured.
QString arkeCustomPlaceName(const QJsonObject& settings, QStringView folder);
// Whether the accessible name `label` of Arke's focused file list matches
// the active pane's real disk folder `folder` (GitHub #856): raw leaf/root,
// Windows Shell localized display name (Desktop -> 桌面, Users -> 用户,
// desktop.ini), custom place name, drive label ending in "(X:)", or UNC share
// label ("share (server)").
bool arkeListLabelMatches(QStringView label, QStringView folder, QStringView shellDisplayName = {},
    QStringView customPlaceName = {});

// Rustyfiles (GitHub #549, #827) tells what its windows show through a named
// pipe, once its user turns that on (Settings › Advanced › "Let scripts read
// the open folders"), in JSON (version 1: its crates/rf-app/src/state_api.rs).
// Its windows, the active one first (the one with the keyboard, if any; newer
// builds also include each window's decimal "hwnd"), each with its folders:
// the active tab's pane with the focus (state 1), its other pane in dual pane
// (2), the other tabs' panes (0), as XYplorerTab. Only folders ("kind":
// "folder"): Home, the Recycle Bin, a search, a tag and the like are left out.
// Nothing when the answer has no windows (the switch turned off again:
// {"version":1,"enabled":false}) or is no JSON.
struct RustyfilesWindow {
    quintptr window = 0; // native HWND when reported in "hwnd" (0 on older versions)
    bool active = false;
    QList<XYplorerTab> folders;
};
QList<RustyfilesWindow> rustyfilesWindows(const QByteArray& reply);
// That answer says the switch is off (it was on earlier in that run).
bool rustyfilesOff(const QByteArray& reply);

// A command line of the user's own for a file manager Win顺 does not know
// (Settings::fileManagerOpenCommand, fileManagerRevealCommand), to run for
// `path`: the program, in quotes when its path has spaces, then its
// arguments with {path} replaced by the path, quoted as the program's
// arguments are parsed (commandArgument); the path goes last when there is
// no {path}. %VARIABLES% are expanded. An empty program: no command.
struct CustomCommand {
    QString program;
    QString arguments;
};
CustomCommand customCommand(const QString& commandLine, const QString& path);
// `path` as one argument on a command line, as CommandLineToArgv (the C
// runtime, Rust, .NET) reads it: in quotes when it has a space or is empty,
// backslashes before the closing quote doubled ("C:\" would end in \").
QString commandArgument(const QString& path);

// What Directory Opus runs on a click on the blank space of a file display
// ("Preferences › File Displays › Mouse › Background Events", the line
// "Default"), as its prefs.oxc keeps it: <dblclk> … <bg_commands> <event
// command="…" enable="yes" id="0" />. The event's id says which click: 0 a
// left double click, 4 a middle one (measured, Opus 13.25), which a single
// middle click runs too with <bg_commands single_middle_click="yes"> (items
// keep theirs: a middle click still selects one).
enum class OpusClick { LeftDouble = 0, Middle = 4 };
struct OpusBlankClick {
    bool hasPlace = false; // there is a <dblclk> to keep it in
    QByteArray element; // the <event> as written; empty when there is none
    QString command;
    bool enabled = false;
};
OpusBlankClick opusBlankClick(const QByteArray& prefs, OpusClick click = OpusClick::LeftDouble);
// The <event> that runs `command`.
QByteArray opusBlankClickEvent(const QString& command, OpusClick click = OpusClick::LeftDouble);
// `prefs` with that <event> replaced by `element` (an empty one takes it
// away), a <bg_commands> put in for it if need be; every other byte as it
// was. Empty when there is no place for it.
QByteArray withOpusBlankClick(const QByteArray& prefs, const QByteArray& element,
    OpusClick click = OpusClick::LeftDouble);
// <bg_commands single_middle_click>: false where it is not there.
bool opusSingleMiddleClick(const QByteArray& prefs);
// `prefs` with it set so (a <bg_commands> there already); empty when there
// is no <bg_commands>.
QByteArray withOpusSingleMiddleClick(const QByteArray& prefs, bool on);

} // namespace ws::pathtext
