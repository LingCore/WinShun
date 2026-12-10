#pragma once

#include <QStringList>

class QDir;

namespace ws {
class App;

namespace preview {

// --probe-runtime <folder> --launcher-settings-check [--renderer d3d11]:
// opens the settings window from the search box's logo button and records the
// search box's fade-out (steps, gaps, activation/backdrop changes, hover tip,
// and overlap with the settings window).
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

} // namespace preview
} // namespace ws
