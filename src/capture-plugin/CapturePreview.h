#pragma once

// The screen capture's previews, for checking it without Win顺 or the
// plugin host (they were WinShun.exe's before the screenshot became a
// plugin, GitHub #138). WinShunCapture.exe with one of the flags and
// --app-dir <Win顺's folder> (or WS_APP_DIR) runs one and exits:
//
//   WinShunCapture.exe --preview-capture-tools <folder> [--scale 1.5] [--dark] [--renderer d3d11]
//     The real annotation model, canvas, handles and style panel over a
//     synthetic document. --toolbar-drag: the capture toolbar's grip
//     dragged over a made-up screen (--interactive: on the screen, for a
//     real mouse). --shift-aside: the toolbar and the size box out of the way
//     of an element to add with Shift (GitHub #776).
//     --code-button <QR image> [--narrow]: hover and click the code mark with and without Ctrl.
//     --frame: the window outline, a drag and the selection on a narrow screen.
//     --corners: the radius slider with the toolbar above and below the selection.
//     --brush: real overlay mouse routing, stabilized traces and pixel equality
//     with the export compositor; --interactive accepts the real mouse instead.
//     --brush-performance: visible 12-second, up-to-500-Hz stroke; records
//     actual presentation intervals, process CPU and memory. --busy seeds
//     50 rectangles and five cached mosaic redactions before the stroke.
//     --opacity 50: a stroke half see-through (GitHub #793).
//     --arrow-performance: the same for a curved arrow drawn.
//     --key-hints: the shortcut hints in the real overlay over a made-up desktop (keyhints-*.png):
//     the rows per state, see-through near the pointer, 不再显示 / 一直显示 / ?, moving and hiding.
//     --overlay-pixels (#510, on the screen for a few seconds): the real overlays over monitors
//     of random pixels, a selection on each in turn, read back off the screen; each must show
//     its frozen picture pixel for pixel up to its last column and row, and an overlay made a
//     pixel larger must not cover the monitor next to it. Each monitor's own scale unless --scale.
//     --redact (#520, #521): on the first selection, a redaction of every kind (马赛克, 模糊,
//     纯色, 抹平) as a box and as a brush stroke, drawn with the overlay's own mouse handling:
//     just pressed, the selection must be the frozen picture still (but for the press, the
//     magnifier and the toolbar); drawn, the screen must be what the capture copies
//     (composed()) in the selection and the dimmed frozen picture around it, the toolbar's
//     two rows aside.
//     --overlay-latency [--rounds 5] (on the screen for some 40 seconds): how long the hotkey
//     takes to the overlay, by what was kept since the last capture, and what that holds.
//     --task-view (on the screen for a few seconds: opens Task View twice with Win+Tab): the
//     hotkey over Task View, Ctrl held as Ctrl+1 holds it. Task View must be in the picture,
//     closed by Esc only once Ctrl is up, and the overlay in front; a window brought to the front
//     over it likewise (win::bringToFront: the launcher, the clipboard). --frames: the screen
//     every 60 ms (frame-*.jpg; they show the user's windows, never into the repository).
//     --long-panel [--english|--russian]: the long screenshot's action strip off the screen,
//     every hint in turn (long-panel-*.png); none may be cut short in its two lines, nor
//     beside 截到这里 (long-panel-cut*.png), which leaves the strip its size.
//     --collage [--english|--russian] --app-dir <dir>: the 拼图 window (#802) off the screen,
//     empty, with three pictures down and across, each background, a notice, at its narrowest
//     and too long to make (collage-*.png); its footer's words whole and its buttons inside it.
//     --pin-marks [--traditional|--english|--russian] [--dark]: selected text on a small pin,
//     its menu, the three mark commands and the text-pick hint (pin.png, menu.png, marks.png, pick.png).
//     --pin-history [--english|--russian] [--dark] [--style ...] --app-dir <dir>: the 历史贴图
//     window (#868) off the screen across populated, narrowest, notice, empty and disabled states
//     (pin-history-*.png); checks header/footer layout with zero truncation or overlap.
//   --preview-capture-settings <folder> [--english] [--dark] [--scale 1.5]
//     Real settings QML at minimum width; checks the full-screen toggle,
//     binding and persistence in a temporary profile. Registers no hotkeys.
//     --pin-image scrolls the real pin shortcut row into view and checks its bounds.
//     --pin-actions checks the pin double-click choice and shows its editable shortcuts.
//
//   WinShunCapture.exe --preview-recording <folder> --renderer d3d11 [--scale 1.5] --auto
//     A real Capture -> selection -> Recorder -> WGC -> MP4 run over a
//     window of its own. --gif, --small-file, --high-quality, --ultra-quality,
//     --fps 15|30|60, --clicks, --no-cursor, --no-countdown, --skip-countdown,
//     --system-audio, --english.
//     --ui-only: options, keyboard, short viewport and screen-edge checks.
//     --full-screen records the whole screen, --screen-index <n> (0) on another one; --compact-width <px>:
//     the panel that narrow.
//
//   WinShunCapture.exe --preview-long-capture <folder> --renderer d3d11 [--scale 1.5]
//     [--up|--both|--auto|--interactive] [--copy|--save|--save-as [--dialog-cancelled]|--pin|--cancel] [--by-key] [--edge] [--fill] [--black-in-frames] [--bitblt] [--square] [--idle] [--again] [--reselect] [--cut] [--page <png>] [--english] [--dark]
//     Generated scrolling content through the real Capture/LongCapture WGC
//     path. Checks complete output, fixed bars, immediate finish and cleanup.
//     Interactive mode accepts real wheel input; Enter finishes, Esc cancels.
//     --save-as: 另存为… under the real pointer (it takes the mouse for a moment) while the taskbar
//     has the keys; the picker must come up in front, and is answered with saved-as.png
//     (--dialog-cancelled: with Cancel, and the picture must open for editing instead).
//     --by-key: Ctrl+S instead of the button; with --save-as no save folder is chosen and it must
//     ask, with --save one is and it must save straight into it (#194, as in the capture).
//     --idle: what a capture keeps for the next one is given back while this
//     long capture runs; --again: also between one before it and this one.
//     --reselect (GitHub #794): first over too narrow an area, then 改选区: the capture back with
//     that area, nothing of the strip in its picture (reselect.png), its edge dragged, started again.
//     --cut: scrolled too far and back, 截到这里 under the real pointer (it takes the mouse for a
//     moment): its words and the preview's shade (cut-*.png, cut-interface.png the whole of it), then
//     the picture ends there (--up: starts). --page <png>: a real page instead of the generated one
//     (the posters), the region's width at this scale; its top 40 logical px stay as the header.
//     --fill: the selection as tall as the screen, the panel inside it at
//     its top (GitHub #519); the page must come out whole all the same, also
//     with --black-in-frames (our left-out windows drawn black in pictures,
//     as on the reporter's Windows). --bitblt: frames by BitBlt.
//     --square: the 直角 setting (as Windows 10): the panel and the preview
//     have no shadow there and, beside the region, are not left out of the
//     pictures others take (GitHub #581: black boxes over remote control).
//     --sideways [--wheel-turns]: the page a quarter turned, scrolled left and right (by the
//     up-and-down wheel too). --preview-over: the preview opened by hand over the region.
//     --mouse-in (with --auto): the pointer over the region, so that SendInput's wheel is tried.
//     --region x,y,w,h: the real long capture over another program's window
//     there (by hand, or --auto); result.png and diagnostics.txt only.
//     --preceding-capture first copies a regular capture locally, checking that
//     a following long copy cannot inherit its clipboard identity. No system clipboard writes.
//
// --preview-ocr <folder> checks the missing-component panel and installation signal.
//     --selection checks the copy button at both ends of a multiline selection in the text and translation.
// --preview-formula <folder> [--components <dir>]: 公式识别's window in its states,
// and with the model a real reading, each copy format and an edit that cannot be drawn.
//
// Nothing of the user's is read or written, and no hotkey, hook or
// clipboard listener is set up. The log is <folder>\preview.log. The exit
// code is the number of QML warnings (4: a picture not saved or a check
// failed), so that a check script can tell.

#include <QEvent>
#include <QStringList>
#include <QtGui/qtguiglobal.h>

#include <functional>

class QDir;
class QWindow;
class QQuickItem;
class QQuickWindow;

QT_BEGIN_NAMESPACE
// QtGui's own, exported for QTest (qtestmouse.h): mouse input through
// QGuiApplication, as the system's comes, with a press position and its
// grabs. A DragHandler inside a MouseArea needs it: a QMouseEvent sent to
// the window has no press position, and the handler loses the drag to the area.
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow* window, const QPointF& local, const QPointF& global, Qt::MouseButtons state,
    Qt::MouseButton button, QEvent::Type type, Qt::KeyboardModifiers mods, int timestamp);
QT_END_NAMESPACE

namespace ws::captureplugin {
class CaptureSettings;
}

namespace ws::captureplugin::preview {

bool wanted(const QStringList& args); // one of the preview flags is among them
void prepare(const QStringList& args); // before QGuiApplication
void note(const QString& line); // a line into the log, from the start on
int run(const QStringList& args); // after it; the exit code
int runLongCapture(const QStringList& args); // generated scroll fixture through real WGC (LongCapturePreview.cpp)
int runOverlayPixels(const QStringList& args); // the overlay's picture read back off the screen (OverlayPixelsPreview.cpp)
int runLine(const QStringList& args); // 晾衣绳 on the real screen, read back (LinePreview.cpp)
int runOverlayLatency(const QStringList& args); // how fast the overlay comes, by what was kept since the last capture (OverlayLatencyPreview.cpp)
int runStartSearch(const QStringList& args); // the hotkey, and a window of ours, over Start with words in its search box (TaskViewPreview.cpp)
int runTaskView(const QStringList& args); // the hotkey over Task View, a window of ours brought over it (TaskViewPreview.cpp)
int runPresenter(const QStringList& args); // the presenter's white and black boards off the screen (PresenterPreview.cpp)
int runCollage(const QStringList& args); // the 拼图 window off the screen (CollagePreview.cpp)
int runPinHistory(const QStringList& args); // the 历史贴图 window off the screen (PinHistoryPreview.cpp)
int runOcr(const QStringList& args); // OcrPanel and OcrBubble off the screen (OcrPreview.cpp)
int runToolbarPopups(const QStringList& args, const QDir& out);
double quantileOf(const QList<double>& sorted, double p);
void pump(int ms);
void settle(QQuickWindow* window, int passes = 4);
bool checkWheelScroll(QQuickItem* view);
void pressThumbnail(QQuickItem* view, int dragDistance = 0);
void showOffScreen(QQuickWindow* window);
bool saveGrab(QQuickWindow* window, const QString& path);
QQuickItem* visualItem(QQuickItem* root, const QString& name);
int finish(QQuickWindow* window, bool saved);
// A part of --preview-capture-settings (WinShiftSPreview.cpp): whether what a shortcut's row says of Win+Shift+S is right.
bool checkWinShiftS(QQuickWindow* window, CaptureSettings& editor, const std::function<void()>& settle,
    const std::function<bool(const QString& name)>& save);

} // namespace ws::captureplugin::preview
