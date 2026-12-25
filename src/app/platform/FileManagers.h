#pragma once

#include <windows.h>

#include "PathText.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The file managers Win顺 works with: File Explorer, Total Commander,
// Directory Opus, XYplorer, Pulse, OneCommander, Arke, Tessoa and Rustyfiles. They are asked which
// folders their windows show (for Open and Save dialogs: Ctrl+G, the bar
// beside them, going there by themselves), and told to open a folder or to
// show where an item is (Settings::fileManager, through shell::open and shell::reveal).
// Any other one (Kind::Custom) only opens folders and shows items, by
// command lines of the user's own (setCustomCommands): it cannot be asked.
//
// Total Commander answers window messages (WM_USER+50) at once. Directory
// Opus answers through its dopusrt.exe, started with the user's normal
// rights: started elevated, as Win顺 is, it waits for an answer that never
// comes (docs/pitfalls.md). XYplorer runs a script sent by WM_COPYDATA and
// answers by WM_COPYDATA to a window of ours, while the message is still
// being sent (GitHub #23). Pulse cannot be asked (GitHub #41): its session
// file says what its windows show (pathtext::pulseWindows), saved a few
// seconds late, which the title of a lone window gives away. OneCommander
// exposes CurrentPathGet/CurrentPathSet through UI Automation's ValuePattern.
// Its other open tabs come from session panes only when the live tab counts,
// selection and current path identify that saved window unambiguously.
// Tessoa reports the exact window's active folder and (API 2) its tabs
// over a read-only pipe. Its command line opens folders and selects items.
// Arke (GitHub #542) answers JSON requests by WM_COPYDATA, as XYplorer does,
// to a window of ours: what all its windows show, and showing a folder in
// one of them with items selected (its docs/integration.md, version 1).
// Rustyfiles (GitHub #549) tells what all its windows show through a pipe its
// user turns on (rustyfiles::state).
namespace ws::filemanager {

enum class Kind {
    Explorer,
    TotalCommander,
    DirectoryOpus,
    XYplorer,
    Pulse,
    OneCommander,
    Custom,
    Tessoa,
    Arke,
    Rustyfiles,
};

// The names Settings::fileManager knows them by.
inline constexpr std::pair<Kind, const char*> kSettingNames[] {
    {Kind::Explorer, "explorer"},
    {Kind::TotalCommander, "totalcmd"},
    {Kind::DirectoryOpus, "dopus"},
    {Kind::XYplorer, "xyplorer"},
    {Kind::Pulse, "pulse"},
    {Kind::OneCommander, "onecommander"},
    {Kind::Arke, "arke"},
    {Kind::Rustyfiles, "rustyfiles"},
    {Kind::Tessoa, "tessoa"},
    {Kind::Custom, "custom"},
};

// Where the program of a file manager seen running is kept (state.ini's
// [FileManagers]; read now): a portable copy of a file manager
// leaves nothing in the registry, and is then known while it is closed too,
// as long as its file is there. Empty: nothing kept.
void setProgramMemory(const QString& stateFile);

// The command lines for Kind::Custom (Settings::fileManagerOpenCommand and
// fileManagerRevealCommand; pathtext::customCommand says how they are read).
// No reveal command: an item's folder is opened instead.
void setCustomCommands(const QString& open, const QString& reveal);
// The program such a command line names, found as Windows finds it (on the
// PATH when it has no folder); empty when there is none.
QString customProgram(const QString& commandLine);

// Called (on the thread that asked) each time a Rustyfiles window is asked
// and its state pipe is off: what it shows cannot be read until its user
// turns on its Settings › Advanced › "Let scripts read the open folders".
void setRustyfilesOff(std::function<void()> told);

// Which one's main window this is (a top-level window); nullopt for any other.
std::optional<Kind> kindOf(HWND window);

struct Folder {
    std::wstring path;
    Kind shownIn;
    bool manualOnly = false; // a suggestion, never a destination to switch to automatically
};

// The File Explorer window of the tab Clover shows in `frame`, its own
// top-level window; null for any other window, and when it holds none.
HWND cloverShownTab(HWND frame);

// A file manager's window came to the front (DialogJump tells, while file
// dialogs are followed): the one used last, whose folder in front
// openFolders() tells first. Any thread.
void noteUsed(HWND window);
HWND usedLast(); // that window (it may be gone since): for probes and diagnostics

// The folders their windows show: each window's folder in front (the tab on
// top, the panel or pane with the focus), front to back, then the others
// (tabs behind, the other panel). First of all the folder in front in the
// window used last (noteUsed) when that one was put away since: minimized
// it is behind every other window, and in the notification area it is not
// among them (GitHub #561). Folders on disk only: no Home, This PC,
// searches, FTP sites or archives. Needs COM; asks the other programs
// (Directory Opus only while one of its windows is open: asking starts it),
// and may wait for Pulse to save what it shows (3.5 s at most), so not on
// the GUI thread.
std::vector<Folder> openFolders();

// The folder on disk an Explorer window (its frame, CabinetWClass) names in
// its address bar; empty for one that names none (This PC, a search) and on
// Windows 11, whose address bar is no such window. Windows' own copy of the
// text is read: no question to Explorer, so a busy one answers too.
// openFolders() takes it for a window the shell's list does not tell of.
std::wstring explorerAddressFolder(HWND frame);

// An Explorer tab by its window (ShellTabWindowClass: one per tab, Windows
// 10 has one; the top-level window should it have none): the folder on disk
// it shows (empty for Home, This PC, a search and the like), and taking it
// to another folder there, as going there in it would (its Back button
// comes back). Need COM.
// False when the tab is not among the shell's windows (they can miss one).
std::wstring explorerFolder(HWND tab);
// For typing there to search (GitHub #329): the folder on disk, or empty
// where the whole PC is the place to search (This PC, Home, Quick access:
// searchtyping::wholePcPlace); nothing for any other tab without a folder,
// and when the tab is not found.
std::optional<std::wstring> explorerPlace(HWND tab);
// Select a direct child in that same active tab, without navigating or
// taking keyboard focus. `current` is rechecked after blocking COM calls.
bool selectInExplorer(HWND tab, const std::wstring& folder, const std::wstring& path,
    const std::function<bool()>& current);
// "Open file location" where an Explorer tab shows `folder` already: that tab
// comes on top of its window (the one a window has on top is preferred, then
// the window nearest the front), `items` (paths in the folder) are selected in
// it and the window comes to the front. Windows' own SHOpenFolderAndSelectItems
// selects in a tab behind another without showing it, or opens one more window
// (GitHub #437). False when no tab shows the folder, or it could not be done:
// Windows' own way is then the one to take. Needs COM, waits on Explorer.
bool revealInExplorerTab(const std::wstring& folder, const std::vector<std::wstring>& items);
// The exact Opus file-display tab; not whichever pane became active since
// its first key. Uses the existing bounded, unelevated dopusrt query.
// opusPlace: the folder on disk it shows; empty where it shows none (This
// PC, a library, a collection, FTP, inside an archive: GitHub #82); nothing
// when Opus did not answer or the window is no Opus file display.
std::optional<std::wstring> opusPlace(HWND tab);
// What that file display has selected (空格预览 there); nothing when Opus did
// not answer. Starts dopusrt.exe (some 30 ms): not on the GUI thread.
std::optional<QList<pathtext::OpusItem>> opusSelection(HWND tab);
// Folder and screen bounds of the focused file list on single-HWND managers.
// nullopt leaves typing with the manager. OneCommander also accepts focus on
// the window itself (empty bounds) and This PC (empty folder).
struct PaneTyping {
    std::wstring folder;
    RECT list {};
};
std::optional<PaneTyping> oneCommanderTyping(HWND window);
// That window's active pane goes to `path`: a folder, or a file selected in its folder.
bool goToInOneCommanderWindow(HWND window, const std::wstring& path);
// Privacy-safe outcome for arkeTyping() when it declines typing (GitHub #856).
// `elsewhere` is true only when UIA confirmed focus is on another Arke control
// (rename Edit, sidebar, menu, toolbar, search box...), not on transient cold-
// UIA or IPC misses.
struct ArkeTypingOutcome {
    bool elsewhere = false;
    const char* why = "";
    long controlType = 0;
    int attempts = 0;
    bool folderKnown = false;
    bool labelEmpty = false;
};
std::optional<PaneTyping> arkeTyping(HWND window, ArkeTypingOutcome* outcome = nullptr);
bool goToInArkeWindow(HWND window, const std::wstring& folder, const std::wstring& select);
// What the active pane of that Arke window has selected (空格预览 there
// follows it); nothing when Arke did not answer. Not on the GUI thread.
std::optional<QStringList> arkeSelection(HWND window);
// What its user set in Arke (%APPDATA%\Arke\settings.json, the portable
// one's too); empty when there is none.
QJsonObject arkeSettings();
// Arke runs its command `id` ("open_settings"; its docs/integration.md lists
// them by the "commands" request) in the window used last, coming to the
// front; started first when it is not running. False when it is not
// installed or would not.
bool runInArke(const char* id);
std::wstring opusFolder(HWND tab); // empty for both of those
// `select`: a file or folder in `folder`, selected there alone (not with
// what that tab had selected before).
bool goToInOpusView(HWND root, HWND tab, const std::wstring& folder, const std::wstring& select = {});
bool goTo(HWND tab, const std::wstring& folder);
// goTo, for a tab whose window was just handed the front with the keyboard
// on its files (the launcher opened by typing there, GitHub #39): first
// waits until it is in front with that focus again (half a second at most),
// then, once there, until the tab shows the folder (two seconds at most), so
// that the folder asked for next is the new one; the new folder's files get
// the keyboard. Waits on Explorer: not on the GUI thread. `select`: an item
// of the folder to select there (Ctrl+Enter, GitHub #60), once the view has
// it; the folder shown already is not navigated to again.
bool goToKeepingFocus(HWND tab, const std::wstring& folder, const std::wstring& select = {});

// The program that takes the commands: TOTALCMD64.EXE (TOTALCMD.EXE),
// dopusrt.exe, XYplorer.exe, pulse.exe, OneCommander.exe, arke.exe,
// rustyfiles.exe, tessoa.exe, the custom open
// command's; empty when it is not installed. A running copy (including a
// portable one) is preferred to the installed copy. Explorer: always empty.
std::wstring program(Kind kind);
bool installed(Kind kind); // Explorer and Custom always: Custom is to be set up

// With the user's normal rights, in a new tab (Directory Opus, XYplorer and
// Pulse: the tab that shows it already, if any; Pulse may open a new window
// instead, as it chooses for any folder from outside), starting the program
// if it does not run. False when it is not installed or did not start. Not
// for Explorer: that is shell::open's and shell::reveal's own.
bool openFolder(Kind kind, const std::wstring& folder);
// Directory Opus's lister used last, in its tab in front, goes to `folder`
// (its Back button comes back), as the folder menu's double click there
// asks. False when Opus is not installed.
bool goToInOpus(const std::wstring& folder);
// The folder shown in front in `window`, one of theirs (kindOf): the tab on
// top in File Explorer and Directory Opus, the panel with the focus in Total
// Commander, the tab with the focus in XYplorer, the pane with the focus in
// the tab on top in Pulse, OneCommander, Arke, Tessoa or Rustyfiles (whose answer
// names its window with the keyboard only: of several, another one has
// nothing). Empty for a virtual location
// (Home, This PC, an archive), or another program's window. Needs COM, asks the
// programs: not on the GUI thread. For the folder menu's hotkey (GitHub #25).
std::wstring frontFolder(HWND window);
// The window of that program used last goes to `folder` where its user
// looks: Directory Opus's tab in front (goToInOpus), Total Commander's
// panel with the focus (its current tab), XYplorer's and Pulse's tab
// showing it already or a new one (openFolder; Pulse may take a new window
// for it), OneCommander's, Arke's and Tessoa's current pane. Not for Explorer (goTo takes its tab)
// or Custom (openFolder).
// False when it is not installed.
bool goToInFront(Kind kind, const std::wstring& folder);
// Navigates the originating file manager window `root` (and Explorer `tab`)
// to `folder` in place, optionally selecting `select` (full path to a file or
// subfolder inside `folder`) when the manager supports in-tab navigation.
// Pulse and Rustyfiles have no in-tab switch and open/reveal by their own
// rules. False when the window is gone, unsupported (e.g. Tessoa API 1,
// XYplorer Free) or the manager is not installed. Worker thread only.
bool goToInWindow(Kind kind, HWND root, HWND tab, const std::wstring& folder, const std::wstring& select = {});
// Directory Opus's Preferences window.
bool openOpusPreferences();
// Directory Opus's settings file (prefs.oxc); empty when there is none.
std::wstring opusPrefsFile();
bool opusRunning(); // with or without a window open
// Changes Directory Opus's settings file: `edit` gets what it holds and
// gives what it is to hold (nullopt: leave it). Opus reads the file only
// when it starts, and writes it when its Preferences are confirmed: one
// that runs is closed first and started again after (its windows come
// back, to the front: waited for, 3 s at most; one that ran in the tray
// only stays so). Takes seconds: not on the GUI thread.
enum class PrefsEdit {
    Done,
    OpusStayed, // Opus would not close (it asked about a copy still going, say)
    Failed, // the file could not be read or written
};
PrefsEdit editOpusPrefs(const std::function<std::optional<QByteArray>(const QByteArray&)>& edit);
// Each item's folder, with the item selected, in sight (in Total Commander,
// which has one cursor, and in Pulse, the first item of each folder; Pulse
// selects files only: a folder's folder opens as it is). Total Commander
// opens a new tab unless the panel with the focus shows that folder already;
// Directory Opus a tab it shows that folder in, where what was selected
// before is not selected any more. OneCommander selects one file per folder
// through its public interface; folders' parents are opened without
// selection (the public setter navigates into a folder).
bool reveal(Kind kind, const std::vector<std::wstring>& paths);

} // namespace ws::filemanager
