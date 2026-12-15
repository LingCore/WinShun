#pragma once

#include <QStringList>

class QDir;

namespace ws {
class App;

namespace preview {

// --probe-runtime <folder> --launcher-settings-check [--renderer d3d11]:
// opens the settings window from the search box's logo button and records the
// search box's fade-out (steps, gaps, activation/backdrop changes, hover tip,
// and overlap with the settings window); then back, by the settings' own logo.
bool checkLauncherToSettings(App& app, const QStringList& args, const QDir& output);
bool checkLauncherOpen(App& app, const QStringList& args, const QDir& output);
// --probe-runtime <folder> --pinned-stacking-check: the launcher pinned
// (Ctrl+T) and kept over the other windows lets what is opened from it in
// front, its preview with it, and is over them again once it is in front
// itself (PinnedStacking). The window "opened" is the probe's own.
bool checkPinnedStacking(App& app, const QStringList& args, const QDir& output);
// --probe-runtime <folder> --panel-fill-check: the search panel left filling
// the screen (F11) fills it again however it is opened next, and one F11
// puts it back at its own size (GitHub #560).
bool checkPanelFill(App& app, const QStringList& args, const QDir& output);
// --probe-runtime <folder> --copy-key-check: whose Ctrl+C is in the search
// box. Called again with its words, all selected for the user to type over,
// it is the row's (website feedback d2e51511: it copied the old words, no
// file); the user's own selection (Ctrl+A, Shift+Left) makes it the box's,
// and so does having no row. Nothing is copied.
bool checkCopyKey(App& app, const QStringList& args, const QDir& output);
// --probe-runtime <folder> --drag-refresh-check --idle-open-index <files>
// --renderer d3d11 (<files>: a folder of the caller's with a file named
// dragprobe…, which is what it searches for): a result's
// row dragged with the real mouse, and the rows replaced while the drag's
// own loop runs. The row is deleted under the drag it started; the program
// goes on (it ended there: "destroyed while one of its QML signal handlers
// is in progress", three times in website feedback d2e51511's log). Let go
// over the launcher itself: nothing is dropped anywhere.
bool checkDragRefresh(App& app, const QStringList& args, const QDir& output);
// --probe-runtime <folder> --paste-folder-check --idle-open-index <files>
// (<files>: a folder of the caller's with a folder named pasteprobe-dest in
// it): a file of the probe's own put on the real clipboard (marked so that
// no history records it, the clipboard put back after), and 粘贴 of the
// folder's row run (website feedback 21191b3a): Windows' own paste puts the
// file in the folder, the launcher stays and says so.
bool checkPasteFolder(App& app, const QStringList& args, const QDir& output);
// --probe-runtime <folder> --select-all-check --idle-open-index <files>
// (<files>: a folder of the caller's with 300 or more files named
// manyprobe…): Ctrl+A's selectAllRows with more results than one page lists
// (website feedback ff46a6f0): the rows listed are picked at once, the
// pages still to come are listed and picked as they come, and a row taken
// off by hand ends it.
bool checkSelectAll(App& app, const QStringList& args, const QDir& output);
// --probe-runtime <folder> --exclude-folder-check --idle-open-index <files>
// (<files>: a folder of the caller's with exclprobe\noisy\exclprobe-a.txt,
// exclprobe\noisy\sub\exclprobe-b.txt and exclprobe\keep\exclprobe-c.txt): 不再搜索
// 此文件夹 on a file's row in the real app. The folder is in the settings, in
// memory and on disk, and its rows go from the list at once; the index drops
// its files (the time it takes is reported) and keeps the other folder's;
// 撤销 takes it out of the settings and the index has the files again; 改成上一级
// and 撤销 through the note, with three changes of the index's rules in a
// row, leave every file in the index.
bool checkExcludeFolder(App& app, const QStringList& args, const QDir& output);

} // namespace preview
} // namespace ws
