#pragma once

#include <QStringList>

#include <functional>

class QDir;
namespace ws {
class App;
struct Settings;
}

namespace ws::preview {
// --probe-runtime <folder> --paste-plain-check: 粘贴为纯文本's global hotkey
// pressed for real over a rich text box of another process (GitHub #408). See the .cpp.
inline constexpr auto kPastePlainProbeChord = u"Ctrl+Alt+Shift+F22";
// Before the App starts: the chord is nobody's yet (else the check would prove nothing).
bool pastePlainChordFree();
bool checkPastePlain(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --activation-paste-check <window>: the clipboard
// opened by its own hotkey over <window> (a program that reads the clipboard
// only as it comes to the front, Photoshop, in front and holding a picture it
// read as it came) and Enter pressed on the picture in its history (GitHub
// #432). What went in is for the harness to read off the program
// (docs/validation/issue432-photoshop-paste). See the .cpp.
inline constexpr auto kActivationPasteProbeChord = u"Ctrl+Alt+Shift+F21";
bool activationPasteChordFree();
// Before the App starts: the one picture in this probe's history, `width` wide
// (--picture-width, 240 by default), 2/3 as high.
bool seedActivationPastePicture(const QString& clipboardFolder, int width);
bool checkActivationPaste(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --entry-hotkey-check: an entry's own shortcut
// (Clip::hotkey) pressed for real over a text box of another process, with
// 保留重复项 on. See the .cpp.
inline constexpr auto kEntryHotkeyProbeChord = u"Ctrl+Alt+Shift+F20";
bool entryHotkeyChordFree();
// Before the App starts: the entry with the chord, and a newer one after it
// (what Ctrl+V or the first quick paste key would paste instead).
bool seedEntryHotkey(const QString& clipboardFolder);
bool checkEntryHotkey(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --command-hotkey-check: a plugin command's own
// shortcut (PluginConfig::hotkeys, GitHub #466) pressed for real: the
// launcher with the command's keyword typed, and away again. See the .cpp.
inline constexpr auto kCommandHotkeyProbeChord = u"Ctrl+Alt+Shift+F19";
bool commandHotkeyChordFree();
// Before the App starts: a plugin that starts nothing in the probe's
// profile, its commands' shortcuts in `settings`.
bool seedCommandHotkey(Settings& settings);
bool checkCommandHotkey(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --runtime-plugins <a folder holding winshun.capture>
// --capture-card-key-check: the screenshot's shortcut is one thing, kept by
// the plugin; the same keys recorded on its card too are not a conflict, and
// a real one names who has the keys. No key is sent, no window shown.
bool checkCaptureCardKey(App& app, const QDir& output);

// --probe-runtime <folder> --favorite-hotkey-check: a favorite's own
// shortcut that works anywhere (Favorite::hotkey, GitHub #619) pressed for
// real: the launcher in that folder, the newest file first, and away again.
// See the .cpp.
inline constexpr auto kFavoriteHotkeyProbeChord = u"Ctrl+Alt+Shift+F15";
bool favoriteHotkeyChordFree();
// Before the App starts: the favorites (favorites.json in `dataDir`) and the
// folder they are of, in the probe's output folder.
bool seedFavoriteHotkey(const QString& dataDir, const QDir& output);
bool checkFavoriteHotkey(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --favorite-keys-check: a favorite's shortcut
// (收藏夹 › 添加快捷键) pressed by its keyword: Enter in the launcher opened
// over a window of another process, which gets the keys. See the .cpp.
inline constexpr auto kFavoriteKeysProbeChord = u"Ctrl+Alt+Shift+F17";
bool favoriteKeysChordFree();
bool seedFavoriteKeys(const QString& dataDir); // before the App starts: the one favorite, the shortcut
bool checkFavoriteKeys(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --favorite-tiles-check: 30 favorites as icons
// in the launcher, with 3, 10 and 1 lines of them shown at once
// (Settings::favoriteTileLines). See the .cpp.
bool seedFavoriteTiles(Settings& settings, const QString& dataDir, const QDir& output); // before the App starts
bool checkFavoriteTiles(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --live-keys-check: by real keys, 打开即直达 in
// the launcher (a letter, then Esc), a favorite shortcut from the folder
// menu into File Explorer, and one refused over an administrator's window.
// The favorite's chord Ctrl+Alt+Shift+F17 and the menu's F16. See the .cpp.
bool liveKeysChordsFree();
bool seedLiveKeys(Settings& settings, const QString& dataDir); // before the App starts
bool checkLiveKeys(App& app, const QStringList& args, const QDir& output);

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

// For a probe that needs files on the real clipboard (a folder's 粘贴): the
// clipboard as it is saved, `files` put on it as Explorer copies them and
// marked so that no history records them (Windows' own, Win顺's that runs),
// `during` run, and the clipboard put back as it was. False when it could
// not be saved, set or put back.
bool withFilesOnClipboard(const QStringList& files, const std::function<void()>& during);

// --probe-runtime <folder> --field-focus-check: the clipboard opened by its
// own hotkey over a text box of another process (no focus taken, the keys
// routed), its search field clicked for real: the window takes the focus,
// Chinese typed as an input method gives it lands in the search, and Enter
// still pastes into the box. The clipboard's chord as for
// --activation-paste-check. See the .cpp.
bool seedFieldFocus(const QString& clipboardFolder); // before the App starts: the two entries of its history
bool checkFieldFocus(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --pinned-esc-check: 打开时钉住 on, the clipboard
// opened by its own hotkey over a text box of another process: Esc pressed
// for real closes it; the chord again only gives the keys back. The chord and
// history as for --field-focus-check. See the .cpp.
bool checkPinnedEscLive(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --pin-typing-check: the clipboard opened by its own
// hotkey over a text box of another process and pinned by Ctrl+T pressed for
// real: a letter typed next is still its search; after its keys are given
// back, a real click on its search field takes them again. The chord and
// history as for --field-focus-check. See the .cpp.
bool checkPinTyping(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --full-screen-game-check <window>: the clipboard
// opened by its own hotkey over <window>, a game in Direct3D's exclusive full
// screen (GitHub #452): it takes the focus, stays as the game leaves full
// screen, and Esc or Enter give the game the front back. The clipboard's
// chord and history as for --field-focus-check. See the .cpp.
bool checkFullScreenGame(App& app, const QStringList& args, const QDir& output);

// --probe-runtime <folder> --duplicates-check [--keep-place]: 保留重复项 on
// the real clipboard: copies as a program makes them, one after another,
// twice at once, and after a paste from the history (with 粘贴后保持位置 on
// for --keep-place). The history seeded and the chord as for
// --entry-hotkey-check. See the .cpp.
bool checkDuplicates(App& app, const QStringList& args, const QDir& output);
}
