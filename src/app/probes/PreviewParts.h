#pragma once

// What the previews' files (Preview*.cpp) share. What each mode does is in Preview.h.

#include "Preview.h"
#include "Clipboard.h"
#include "FilePreview.h"
#include "IndexService.h"
#include "Launcher.h"
#include "Placement.h"
#include "SystemCatalog.h"

#include <QDir>
#include <QEvent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTimer>
#include <QTranslator>

#include <functional>

QT_BEGIN_NAMESPACE

// QtGui's own, exported for QTest (qtestmouse.h): mouse input through
// QGuiApplication, as the system's comes.
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow* window, const QPointF& local, const QPointF& global, Qt::MouseButtons state,
    Qt::MouseButton button, QEvent::Type type, Qt::KeyboardModifiers mods, int timestamp);

QT_END_NAMESPACE

namespace ws::preview {

inline int g_warnings = 0;
inline bool g_edges = false; // --edges (or --tree): every grab also writes <png>.edges.txt

inline QString g_logPath; // the run is elevated, its console cannot be read

void say(const QString& line);

// Programs a preview makes up (paths this PC does not have): the icon
// provider says in the log that Windows has no picture for them, as it would
// of a real program gone since. Those lines are wanted, not counted.
inline QStringList g_madeUpPrograms;

QString valueAfter(const QStringList& args, QStringView flag, const QString& fallback = {});

void pump(int ms);

// The left button pressed, moved with or let go at `at` (in the window), as
// the system's mouse comes: through QGuiApplication, which gives the point
// its press position and keeps its grabs. A QMouseEvent sent to the window
// has no press position, so a DragHandler takes the press itself for a drag
// already made from (0, 0) and loses it to the MouseArea under it.
void systemMouse(QWindow* window, QEvent::Type type, QPointF at);

// A window off the screen gets no resize or expose from Windows, so its
// content item would stay 0x0 (and every `parent.width` with it): sized
// here, more than once, as the height follows the width through the
// wrapping. Items are laid out (polished) only for a frame, and a frame
// comes only with a grab here: a grab per pass, thrown away, until the
// height the page asks for is the window's.
void settle(QQuickWindow* window, int passes = 4);

// The items with their places and sizes, for finding what is laid out
// wrong: "<png>.tree.txt".
void writeTree(QQuickWindow* window, const QString& path);

// Every visible Rectangle with an edge that is not on a whole device pixel
// (what a 1 px line, a border or a child inset by a border looks like at 150 %),
// in device pixels: "<png>.edges.txt". Thin ones (a separator) and ones with a
// border or a radius are the ones that show.
void writeEdges(QQuickWindow* window, const QString& path);

// `crop` (logical pixels, none: all of it): the device pixels it covers,
// outwards. A window bigger than what it draws (the drop pie's covers the work
// area) is cut down to that.
QRect cropPixels(QQuickWindow* window, const QRectF& crop);

bool saveGrab(QQuickWindow* window, const QString& path, const QRectF& crop = {});

// Should anything hang (a renderer waiting for a frame that never comes),
// the log says so and the process ends.
void armWatchdog(QTimer& watchdog, int seconds);

// Off the screen, never activated: the software renderer draws what is
// shown, and the grab takes the frame.
void showOffScreen(QQuickWindow* window);

int finish(QQuickWindow* window, bool saved, QObject* controller = nullptr);

// ---- --preview-plugins ------------------------------------------------------------------

// --text-check (GitHub PR #693): the words on a plugin's own page are all
// there. A tile may cut them short, for a click opens the page; on the page
// nothing may be: what the plugin does, a command's name, a setting's title,
// and what the running plugin says of itself (winshun/status).
bool checkPluginTexts(QQuickWindow* window, const QString& pluginId, const QString& description, const QString& out);

int runPlugins(const QStringList& args);

// An id of SettingsWindow.qml's own (flick, searchBox, settingsSearch …).
QObject* named(QQuickWindow* window, const char* id);

// Repeater delegates belong to their model as QObjects; follow visual parents.
QQuickItem* visualNamed(QQuickItem* root, const QString& name);

constexpr int kSettingsPages = 10; // the slots counted: all but healthSlot

// The GUI thread's longest stretch without running its event loop while `until`
// is false (at most `ms`): what a frame, a hover or a key waits for at worst.
qint64 longestBlock(int ms, const std::function<bool()>& until, qint64* took = nullptr);

QString previewLanguage(const QStringList& args);

void applyPreviewLanguage(QTranslator& translator, const QStringList& args);

int runSettings(const QStringList& args);

// GitHub #186: the preview window by the real launcher on the real screen
// (GetWindowRect, physical): beside it while there is room (a launcher in
// the middle of the screen), and with no room, never over the names.
void checkPreviewPlacement(Launcher& launcher, QQuickWindow* window, FilePreview& preview, const QDir* output = nullptr);

void checkSearchMenuKeys(Launcher& launcher, SystemCatalog& places, QQuickWindow* window, FilePreview& preview, const QDir& output);

// GitHub #361 through the production Main.qml, with local Qt key events, in
// the box and in the panel: Tab on a folder the list put under the keyboard
// switches the scope (#81); on one the arrows chose it steps in, and on into
// the folders there; Ctrl+Backspace comes back the same way, the folder
// chosen again; then to the words and the scope searched. A part of a name
// typed completes; a path typed goes up a level; with the caret elsewhere
// Ctrl+Backspace edits; regex mode never steps in; → still opens the folder's
// menu. Folders of its own on disk, indexed, and one that is not.
void checkFolderSteps(Launcher& launcher, IndexService& index, QQuickWindow* window, const QDir& output);

void checkDialogSearchKeys(IndexService& index, QQmlEngine* engine, const QDir& output);

// The first item of that name that is shown (the launcher has a footer in its
// box and another in its panel).
QQuickItem* shownNamed(QQuickItem* root, const QString& name);

// #185 and #174: the shortcut panels (one click opens them, a click elsewhere
// or on the button closes them, the last row asks for the settings) and the
// clipboard's own sizes. Production QML; the clicks go to the window as
// events, nothing is injected globally.
bool checkShortcutPanels(QQmlEngine* engine, const QDir& output);

// --search-caret (GitHub #501): the search box's caret is seen in every 界面风格,
// light and dark, in the empty box and after words, and a click in the box
// puts it there. The caret counts as seen when a column of device pixels where
// it stands changes for at least half its height between the window grabbed
// with it and without it (the field's own caret blinks: a few grabs).
bool checkSearchCaret(QQmlEngine* engine, const QDir& output);

// #505: an app's name in Win顺, typed over its row: 设置别名 in the menu of
// an app's row and of a program file's (not of other files), F2 on an app's
// row; the box takes 40 characters and says what an empty one does; Enter
// asks for the name and the row shows it, Esc and the app's own name ask for
// nothing.
bool checkAppAlias(QQmlEngine* engine, const QDir& output);

// 设置全局快捷键 from a result's row (--preview-plugins <dir> --row-hotkey,
// GitHub #678): the box over the row records, keeps the row as a favorite,
// refuses keys another has (or Windows would not give), Esc leaves all as it
// was, Backspace takes the keys away. The row of apps' menu has it too:
// --home-apps checks that, its row showing only on the taskbar.
bool checkRowHotkey(QQmlEngine* engine, const QDir& output);

// A command typed in 文件, 文件夹, a kind of file or 应用 (a user in the chat,
// 2026-11-30: "fy" translated in 全部 only, not with the 文件夹 or 文件 chip
// on): 全部 runs it, and the scope left comes back once it is gone from the
// box. The keyword alone is a name there still (GitHub #193), and the scope
// kept for the next start is the user's own. The real Main.qml, typed into.
bool checkKeywordScope(QQmlEngine* engine, const QDir& output);

bool checkSearchFavoritesMenu(QQuickWindow* window, Launcher& launcher, const QTemporaryDir& temporary,
    const QDir& output);

enum class SearchHeaderProbe { Logo, Favorites };

// Actual native hit testing/messages and production QML, isolated from the
// user's profile. No global mouse or keyboard input is injected.
bool checkSearchHeader(QQmlEngine* engine, const QDir& output, SearchHeaderProbe probe = SearchHeaderProbe::Logo);

// The production window, real temporary images, and local Qt input events;
// no global shortcuts, external file opening, or user's profile involved.
void checkFileGallery(Launcher& launcher, IndexService& index, SystemCatalog& places, QQmlEngine* engine, const QDir& output);

// --drop-pie-hit [--renderer software|d3d11]: where Windows takes the pie's
// window to be (GitHub #150). The pie is see-through round its chips, and a
// drag reaches it only where WindowFromPoint finds it: a layered window (what
// the software renderer makes of one with an alpha channel) is not found
// where its pixels are fully transparent. Shown at the middle of the primary
// screen for a moment, never active, no input sent; drop-pie-hit.json says
// whether it is layered and how many of the points over its rectangle are
// its own. Another window above it there would count as a miss too: the two
// renderers are to be compared under the same conditions.
int checkDropPieHit(const QDir& output, const QStringList& args);

void checkDropPieHelper(const QDir& output);

// --scope-memory: the scope the user chose comes back at the next start
// (GitHub #263). The real Launcher over an empty index and a state.ini of
// this run; a "start" is a new Launcher given what App gives it, in App's
// order (the state file, the kinds and the options, the strip's choice, then
// restoreScope). What only passes through a scope must not be kept: a prefix
// typed, the scope set from inside (as a plugin's row or a hint sets it).
bool checkScopeMemory(QQuickWindow* window, const QDir& output);

bool checkSwitchProvider(QQuickWindow* window, const QDir& output);

void checkLauncherFilters(QQuickWindow* window, QQmlEngine* qmlEngine, const QDir& output, bool gallery,
    bool previewOnly = false, bool* folderScopePassed = nullptr);

bool checkClipboardSizing(QQuickWindow* window, Clipboard& clipboard, Placement& placement,
    ClipStore& store, QQuickItem* page, const QDir& output);

enum class ClipboardCheck { All, Sizing };

bool checkClipboardInteractions(QQmlEngine* engine, const QDir& output, ClipboardCheck mode = ClipboardCheck::All);

// --clipboard-file (GitHub #324): one copied text file, in the preview
// beside the clipboard's list, shows as the search's preview shows it (its
// lines, FilePreview) in place of the list of files; another row's entry
// closes it, coming back shows it again, the window put away closes it. The
// hover's light preview keeps the file's start (Clipboard.preview). A
// temporary history and file; the native clipboard untouched.
bool checkClipboardFilePreview(QQmlEngine* engine, const QDir& output);

// --clipboard-hold-pick (GitHub #539): the clipboard's hotkey held (Clipboard::
// beginSteps, as App begins it on the opening press), a row chosen by its
// number key or the mouse is picked, not pasted; letting go (finishSteps)
// pastes it, or the rows Ctrl+click picked, as Enter would. Without the hold
// the number key pastes at once, as ever; a paste of its own while held ends
// the hold. A temporary history; what each paste would write is caught
// before the native clipboard (PasteWriteProbe).
bool checkClipboardHoldPick(QQmlEngine* engine, const QDir& output);

// --clipboard-pinned-esc: a pinned clipboard (Ctrl+T, or 打开时钉住) closes on
// Esc as an unpinned one does, after Esc has first dropped the picked rows;
// a paste (Clipboard::dismiss) only gives the keys back and leaves it up,
// pinned (its hotkey closes it, App::toggleClipboard).
// A temporary history; nothing is pasted.
bool checkClipboardPinnedEsc(QQmlEngine* engine, const QDir&);

// --clipboard-clear: the footer's 清空 key, after the count (website feedback
// 1a9469e2: a history grown messy could only be emptied in the settings). A
// click takes every entry in no group, whatever tab is up, and leaves 固定
// and the groups; Ctrl+Z brings them back; with nothing to clear, or a
// message on the line, the key is not there. A temporary history; nothing
// is copied or pasted.
bool checkClipboardClear(QQmlEngine* engine, const QDir& output);

// --list-row-names: what a screen reader (UI Automation, through
// QAccessible) is told of the clipboard's rows and the launcher's results.
// Each row a list item named by its words, plain (a clipboard entry's note
// first, one kept from view by its note alone: ClipModel::SpokenRole),
// described by where it is from; each list named. The row the keyboard is
// on is said aloud (announceCurrent) only while its window has the
// keyboard; pressing a clipboard row pastes it. The announcements are
// caught here, never passed to the system; a temporary history, the
// native clipboard untouched.
bool checkListRowNames(QQmlEngine* engine, const QDir& output);

// --clipboard-picture-view (GitHub #414): a copied picture's words folded
// under their heading until asked for (remembered); a click on the picture,
// or Space with nothing typed, shows it large beside the window
// (ClipPictureViewer), zoomed by the wheel; ↑ ↓ to a row without a picture,
// Esc, the window put away close it. One copied picture file too, through
// its file preview's pixels. A temporary history; the native clipboard untouched.
bool checkClipboardPictureView(QQmlEngine* engine, const QDir& output);

// --content-kinds (GitHub #447): 内容 narrowed to kinds of file with 文件's
// chips (the panel's 筛选): it stays 内容 and reads only those kinds, nor
// counts other kinds of text as passed over; the placeholder and its strip
// name them, the strip's chip takes one off, 文件's own kind is untouched,
// and the choice outlives a trip to 文件. Real files read by the production
// launcher and search workers, Main.qml shown.
bool checkContentKinds(QQmlEngine* qml, const QDir& output);

// --drop-pie-sources: files let go on a chip through the window's own drop
// target, as OLE calls it (no real drag, no input). A source that does not
// drop asynchronously has its files only until Drop returns: a mail program or
// an archiver keeping them in a folder of its own deletes them then (Foxmail's
// attachments: "没能复制到…系统找不到指定的文件"), so they must be in the
// folder already. One that does (File Explorer) is copied to afterwards.
bool checkDropPieSources(QQmlEngine* engine, const QDir& output);

bool checkDropPieFavorite(QQmlEngine* engine, const QDir& output);

// --style-windows: the small windows of every 界面风格 (themes/README.md),
// each as the app makes it, off the screen: a menu dropped from a button and
// a field with its caret (style-controls), the screenshot question
// (style-confirm), the first-run setup (style-onboarding), a row's name tip
// (style-nametip), the folder menu (style-foldermenu) and the drop pie
// (style-droppie), the pointer on an entry or sector in each.
bool checkStyleWindows(QQmlEngine* engine, const QDir& output);

int runResults(const QStringList& args);

// The AI settings screens (SettingsConfirm.qml, SettingsNotice.qml) over
// made-up changes: the card asking, once with the "from now on" box and once
// without it (a security setting in the batch, a long explanation, a long list),
// the notice after a change, and after 撤销.
int runAiCards(const QStringList& args);

// A JavaScript expression in SettingsWindow.qml's own scope (its ids, functions).
QVariant evaluateIn(QQuickWindow* window, const QString& expression);

int runRuntime(const QStringList& args);

} // namespace ws::preview
