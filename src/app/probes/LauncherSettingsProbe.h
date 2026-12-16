#pragma once

#include <QStringList>

class QDir;

namespace ws {
class App;

namespace preview {

// --probe-runtime <folder> --panel-fill-check: the search panel left filling
// the screen (F11) fills it again however it is opened next, and one F11
// puts it back at its own size (GitHub #560).
bool checkPanelFill(App& app, const QStringList& args, const QDir& output);
// --probe-runtime <folder> --drag-refresh-check --idle-open-index <files>
// --renderer d3d11 (<files>: a folder of the caller's with a file named
// dragprobe…, which is what it searches for): a result's
// row dragged with the real mouse, and the rows replaced while the drag's
// own loop runs. The row is deleted under the drag it started; the program
// goes on (it ended there: "destroyed while one of its QML signal handlers
// is in progress", three times in website feedback d2e51511's log). Let go
// over the launcher itself: nothing is dropped anywhere.
bool checkDragRefresh(App& app, const QStringList& args, const QDir& output);

} // namespace preview
} // namespace ws
