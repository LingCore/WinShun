#pragma once

#include <QStringList>

#include <functional>

class QDir;
namespace ws {
class App;
struct Settings;
}

namespace ws::preview {
// --probe-runtime <folder> --activation-paste-check <window>: the clipboard
// opened by its own hotkey over <window> (a program that reads the clipboard
// only as it comes to the front, Photoshop, in front and holding a picture it
// read as it came) and Enter pressed on the picture in its history (GitHub
// #432). What went in is for the harness to read off the program
// (tests/live/photoshop-paste). See the .cpp.
inline constexpr auto kActivationPasteProbeChord = u"Ctrl+Alt+Shift+F21";
bool activationPasteChordFree();
// Before the App starts: the one picture in this probe's history, `width` wide
// (--picture-width, 240 by default), 2/3 as high.
bool seedActivationPastePicture(const QString& clipboardFolder, int width);
bool checkActivationPaste(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --dialog-live-check --file-dialog-window <hwnd>
// --file-dialog-pid <pid> --dialog-files <dir>: the bar under a real Open
// dialog by real keys: its three 搜索的范围 (GitHub #507), and 打开即直达
// by double Ctrl (GitHub #508), a letter and Esc. See the .cpp.
bool seedDialogLive(Settings& settings, const QString& dataDir, const QStringList& args); // before the App starts
bool checkDialogLive(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --drop-pie-live-check --explorer-window <hwnd>
// --drag-file <path> --pie-folders <a;b> [--press-at <x>,<y>]: a file dragged
// for real in File Explorer (or Directory Opus), the key under Esc, let go on
// 收藏 (GitHub #505); then held still with the key, to take it out. See the .cpp.
bool seedDropPieLive(const QString& dataDir, const QStringList& args); // before the App starts
bool checkDropPieLive(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --field-focus-check: the clipboard opened by its
// own hotkey over a text box of another process (no focus taken, the keys
// routed), its search field clicked for real: the window takes the focus,
// Chinese typed as an input method gives it lands in the search, and Enter
// still pastes into the box. The clipboard's chord as for
// --activation-paste-check. See the .cpp.
bool seedFieldFocus(const QString& clipboardFolder); // before the App starts: the two entries of its history
bool checkFieldFocus(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --full-screen-game-check <window>: the clipboard
// opened by its own hotkey over <window>, a game in Direct3D's exclusive full
// screen (GitHub #452): it takes the focus, stays as the game leaves full
// screen, and Esc or Enter give the game the front back. The clipboard's
// chord and history as for --field-focus-check. See the .cpp.
bool checkFullScreenGame(App& app, const QStringList& args, const QDir& output);
}
