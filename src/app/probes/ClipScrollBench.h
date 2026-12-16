#pragma once

#include <QDir>
#include <QStringList>

namespace ws::preview {

// WinShun.exe --preview-results <folder> --clipboard-scroll [--clips 1000]
//   [--size compact|standard|roomy]
// Scrolls the production clipboard list (ClipboardWindow.qml, on the screen,
// without focus) over an isolated history like a long real one, with wheel
// events sent to the window, and writes <folder>\clipscroll.json:
// frame times while moving, missed vsyncs, picture rows shown without their
// thumbnail, and the model's data() cost per row. Nothing touches the user's profile or clipboard.
int runClipScrollBench(const QDir& output, const QStringList& args);

} // namespace ws::preview
