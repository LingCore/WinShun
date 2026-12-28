#pragma once

#include <QStringList>

class QDir;

namespace ws {
class App;

namespace preview {

// --probe-runtime <folder> --drag-refresh-check --idle-open-index <files>
// --renderer d3d11 (<files>: a folder of the caller's with a file named
// dragprobe…, which is what it searches for): a result's
// row dragged with the real mouse, and the rows replaced while the drag's
// own loop runs. The row is deleted under the drag it started; the program
// goes on (it ended there: "destroyed while one of its QML signal handlers
// is in progress", three times in website feedback d2e51511's log). Let go
// over the launcher itself: nothing is dropped anywhere.
bool checkDragRefresh(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --expand-hint-check --renderer d3d11: the real App
// on a profile of its own. A box the tray opened expanded with Ctrl+E says
// nothing; one the shortcut opened says that pressing the shortcut again can
// expand it, with a link that sets it (kept in the settings, and told); then
// the shortcut pressed again expands the box, and once more closes the panel.
// Writes expand-hint.png (the footer with the hint) and expand-hint.json.
bool checkExpandHint(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --panel-fill-check --renderer d3d11: F11, reopen and restore.
bool checkPanelFill(App& app, const QDir& output);

} // namespace preview
} // namespace ws
