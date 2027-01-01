#pragma once

// Renders settings pages to PNG files without showing anything, for checking
// their layout in both themes and scalings without touching the Win顺 that
// is running. Modes:
//
//   WinShun.exe --preview-plugins <file.png> [--dark] [--scale 1.5] [--dialog] [--page ai]
//     The 插件 page on its own (PluginsPreview.qml) over made-up plugins
//     (PluginSettings::loadPreview), or the AI 助手 page.
//     --homepage-check checks the library entries' 主页 (GitHub #248): there
//     for an address of the web, not for none or for anything else; the host
//     its tip names; faint until the pointer is on it (put there, not pressed).
//     --pointer-at <x>,<y> puts the pointer there before the picture is taken.
//     --keyword-check types a command's keywords into its card (GitHub #282)
//     over a real catalog with one plugin that starts nothing: several words,
//     a quote, the plugin's own again, none, 默认; the box, the note under
//     it, the INI and the index are read each time; also a command's own
//     shortcut (GitHub #466) and a shortcut setting's (#518): why Windows
//     would not give it, in red under its recorder.
//     --host-normal: Win顺 with the user's rights, so a card asking for an administrator's says what it
//     needs. --menu card|<name>: a menu of the page opened before the picture.
//     --free exercises the 插件库 只看免费 chip against paid/freemium entries;
//     --paid-dialog opens the paid / closed-source first-install confirmation dialog.
//     --slider-check does the same for numbers with a range (GitHub #359):
//     keys on the sliders (the focus kept, a held key saved once), the boxes
//     typed into, a drag, a value the plugin sends, a box with a minimum only;
//     the box, the slider, the INI and what the plugin is told each time.
//
//   WinShun.exe --preview-settings <folder> [--dark] [--scale 1.5] [--tree]
//     [--corners round|square] [--page 1]: one appearance for a selected page.
//     --chinese-names checks the name matching switch at minimum window size.
//     [--web-form] [--compact]: exercise adding/editing web shortcuts, focus,
//     validation and scrolling at 920x720 or the minimum 760x420 window.
//     Add --renderer d3d11 for the GPU path (default: software).
//     --combo-popup checks the action and font menus' corners, control gap,
//     inner padding and delegate width, and captures both open menus.
//     --style-picker checks all four styles, keyboard/pointer selection,
//     persistence, and the minimum/default/wide settings layouts.
//     --glass-controls checks liquid sliders, drag preview versus persistence,
//     keyboard/accessibility, reset, visibility and narrow/default layouts.
//     --composited-frame shows Windows 10's square frame on any OS.
//     --seasonal <auto|off|christmas|spring> [--seasonal-full] enables seasonal
//     decorations (and optionally the full warm holiday UI theme) in previews.
//     --glass [--glass-levels 透明程度,卡片清晰度] (any preview that writes a
//     folder): the windows see-through as a user has them, each picture laid
//     over a made-up desktop, so whatever hides it shows as solid.
//     What a page has to show: --clipboard-disabled, --share-excluded (a share within an excluded
//     folder), --no-entry-hotkeys, --no-cli-tally, --cli-message (ws.exe missing, after 启用),
//     --command-form and --keys-form (a command of the user's being written, its keys recorded).
//     --wsl-folders checks WSL folder identity and renders stopped/running
//     cards; --english and --compact cover translation and minimum size.
//     --file-type-drag and --row-action-drag: at 760x420, where the page scrolls, a file
//     type dragged two places down by its grip, a key of 结果行按钮 two places on with the
//     hand wandering down 14 px; each must land there and the page not move.
//     The whole settings window (the real SettingsWindow.qml over a real
//     SettingsEditor, WindowFrame and Updater on a temporary profile): every
//     page and every tab of it as <folder>\pNN-tT.png, the window as tall
//     as the page needs, then the settings search driven with a few words
//     (search-<word>.png, and where Enter would go, checked against the
//     page it should be). The log is <folder>\preview.log.
//
//   WinShun.exe --preview-results <folder> [--dark] [--scale 1.5] [--size compact|standard|roomy]
//     The real result model and rows over made-up folders, with D3D11 native
//     text. --latin-names, --numbered-names, --kana-names or --chinese-names [--width N] checks name highlights.
//     Hint modes and local Qt modifier events. --rows-source <folder>
//     compares a saved ResultRow.qml and IconNumber.qml from before an edit;
//     --picked shoots rows 2 and 5 picked (the highlight of rows not current).
//     --drop-pie-check checks the ordinary-user helper's real OLE registration,
//     favorite refresh and shutdown on a temporary profile, with no file drag.
//     --drop-pie-hit [--renderer software|d3d11] [--unrevealed] shows the
//     real pie window at the middle of the primary screen for under a second
//     (never active, no input sent, not while a mouse button is held: exit 5)
//     and asks WindowFromPoint whether every point over it is its own (GitHub
//     #150); --unrevealed as it waits for a drag, nothing of it drawn. Exit 0
//     all of them, 4 some not, 6 not measured (hidden meanwhile, or not the
//     renderer asked for). drop-pie-hit.json has the counts. No file drag.
//     --scope-memory checks that the scope the user chose (a tab, Tab, a
//     chip) is kept in state.ini and comes back in a new Launcher set up as
//     App sets it up, and that a prefix typed or the scope set from inside
//     is not kept (GitHub #263); scope-memory.json lists what failed.
//     --search-navigation also checks the production result menus in the
//     search box and panel: arrows, Ctrl+O, caret/selection, IME, and Enter.
//     --plugin-suggest checks content-matched command suggestions
//     (commands[].suggest) in production Main.qml/Launcher/plugin::Host across
//     locales, themes and widths (--narrow / --width), saving plugin-suggest.png.
//     --preview-reveal checks that reopening a hidden PreviewWindow (e.g.
//     desktop space preview -> Arke previewFile) stays cloaked until a fresh
//     frame swaps, uncloaks on close or timeout, and never flashes stale frames.
//     --search-workload checks automatic vs explicit content searches over
//     real temporary OOXML/text files, records app/extractor CPU time, and
//     checks the continuation in the box, panel and gallery without busy waits.
//     --content-pane checks all five detail tabs with real text/spreadsheet
//     fixtures, selection races, filtering, report scopes and native preview.
//     Add --content-memory to check release and reopening of 200,000 lines
//     and record private commit in content-memory.json instead.
//     --spreadsheet-preview switches a workbook from its normal preview to
//     copyable cells, changes sheets and returns to the original view.
//     It also checks automatic cell display after a missing WPS handler.
//     --foreground-memory measures private bytes, working sets, object counts,
//     search and panel-opening times using Main.qml and 2,000 fixture names.
//     --require-lazy-panel also checks deferred creation and reuse;
//     --preload-panel makes the panel ahead, hidden, as the app does. Windows
//     stay offscreen and inactive; no global input or working-set trimming.
//
//   WinShun.exe --preview-ai-cards <folder> [--dark] [--scale 1.5]
//     The screens for AI changing settings (SettingsConfirm.qml, SettingsNotice.qml)
//     over made-up changes: confirm.png, confirm-always.png, notice.png, notice-undone.png.
//
//   The screen capture's previews are the plugin's (WinShunCapture.exe,
//   src/capture-plugin/CapturePreview.h).
//
//   WinShun.exe --probe-runtime <folder> [--with-clipboard]
//     [--runtime-plugins <folder>] [--settle-ms 3000] [--renderer d3d11]
//     --ws-plugin-check <ws.exe> runs the real ws.exe against this App on a
//     pipe of the probe's own (ws plugin, GitHub #251): a folder installed,
//     the permission dialog on the first enable, the library's install and
//     its question about an unreviewed package, the removal's question.
//     --live [--style …] [--dark] keeps it running on the real desktop at the
//     screen's own scale, beside the user's Win顺, with a few made-up clips,
//     taking commands from <folder>\cmd.txt until <folder>\stop exists
//     (runLive in PreviewRuntime.cpp): a real-window audit without stopping theirs.
//     With --live, --normal-animations keeps the usual fade-out time so a
//     script launched from the search box can check which window has focus.
//     A separate production startup probe: real App::start, temporary profile,
//     process-local HKCU redirection, no global shortcuts/service/shell setup.
//     --scope-restore-check <all|files|content> [--clear-on-open] writes that
//     scope into the profile's state.ini first and checks the started App's
//     launcher is in it (in 全部 with 每次打开时清空搜索 on): runtime.json's
//     scope_restore (GitHub #263).
//     Optional clipboard recording reads but never changes the clipboard;
//     --onboarding-probe fresh|later|apply|legacy|capture|decline|offline|incompatible|retry
//     checks first-run gating and choices in the real guide. Capture cases use
//     WINSHUN_PLUGIN_INDEX local fixtures; approval still uses PluginDialog.
//     runtime.json exports resource and lifecycle checks. Plugin fixtures are
//     copied to the profile, enabled there, and stopped on exit. The reusable
//     tests/live/plugin-recovery/verify-plugin-recovery.ps1 drives recovery and permission cases,
//     including native hotkey readiness, with local packages and test data.
//     --folder-typing opens a test-owned Explorer window over temporary files,
//     exercises the real App/QML search, avoidance and focus-preserving selection,
//     checks same-count result replacements, cancellation and nested results,
//     the box in the file list's corner once that window is too large to keep
//     clear of (GitHub #203), and closes only that fixture.
//     --file-dialog-window <HWND> --file-dialog-pid <PID>
//     --file-dialog-sample <fixture.blend> --file-dialog-state <observer.json>
//     Opt-in real dialog-bar search/selection test against an isolated Blender
//     fixture. Saves dialog-with-search.png and requires independent UI state.
//
// In the static previews, nothing of the user's is read or written (a temporary profile), and
// nothing that reaches the running Win顺 is started: no persistent hotkeys, hooks,
// clipboard listener, taskbar box, pipe server or tray icon. The
// environment the rendering needs (the scale factor, the software renderer)
// is set before QGuiApplication by prepare(); run() does the rest once the
// application exists. The exit code is the number of QML warnings, so that
// a check script can tell.

#include <QStringList>

QT_BEGIN_NAMESPACE
class QQuickWindow;
QT_END_NAMESPACE

namespace ws::preview {

// What QML moves takes a quarter of its time; its Timers too while something moves.
void hurryAnimations();

// One turn of the event loop: what is waiting or, when nothing is, the next event, for at most `ms`. Waiting by
// processEvents alone asks without a pause and keeps a whole core at it, of which the previews run side by side.
void turnEvents(int ms);

// Runs the event loop for ms, or until nothing is left that could change by then: nothing moves, no timer falls due,
// the other threads and the programs started rest. For something from outside, wait for what it brings.
void pump(int ms);

// Windows never asks a window off the screen to draw itself, and for one that was not asked Qt makes a Direct3D device
// and loads every picture again for each grab. Told that it was asked, the window keeps its own.
void keepRendering(QQuickWindow* window);

// For a probe with a Placement: it brings its window onto the screen, where
// somebody is working. From this on the process' windows are there for Windows
// and for the program, cloaked: not seen, and the pointer passes through them.
void keepWindowsUnseen();

inline constexpr auto kPluginsFlag = u"--preview-plugins";
inline constexpr auto kSettingsFlag = u"--preview-settings";
inline constexpr auto kResultsFlag = u"--preview-results";
inline constexpr auto kAiCardsFlag = u"--preview-ai-cards";
inline constexpr auto kPluginUiFlag = u"--preview-plugin-ui";
inline constexpr auto kRuntimeFlag = u"--probe-runtime";
inline constexpr int kNotInThisProgram = 64; // the exit code of the program users get (NoProbes.cpp)

inline bool wanted(const QStringList& args) // one of them is among the arguments
{
    return args.contains(kPluginsFlag) || args.contains(kSettingsFlag) || args.contains(kResultsFlag)
        || args.contains(kAiCardsFlag) || args.contains(kPluginUiFlag) || args.contains(kRuntimeFlag);
}
void prepare(const QStringList& args); // before QGuiApplication
void note(const QString& line); // a line into the log, from the start on
int run(const QStringList& args); // after it; the exit code

} // namespace ws::preview
