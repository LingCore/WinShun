#pragma once

#include <QColor>
#include <QRect>

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <functional>

class QWindow;

struct ITfThreadMgr;

namespace ws::win {

// Windows 11 look for a frameless window: rounded corners and the standard
// DWM shadow and system-managed border, in both square and rounded modes.
// Windows 10 has square corners with the same DWM shadow, and WindowEdge.qml
// draws the border. Windows 11 outlines follow the actual native corners,
// including desktop customization. With `backdrop`, the Mica material fills
// the window behind its content (see backdropSupported). The dark mode is
// separate, see setDarkFrame.
void styleFramelessWindow(QWindow* window, bool backdrop = false);

// None: an opaque look's. From a window growing until its next frame DWM
// shows the material in the new part: grey Mica on a warm window. With none it
// shows nothing there, as if the window had not grown yet (a colour painted
// under it came a frame too late, measured).
enum class BackdropMaterial { None, Mica, Acrylic };
// Updates existing backdrop windows as well as windows created afterwards.
// Opaque menus and windows never opt into a backdrop here.
void setBackdropMaterial(BackdropMaterial material);
// Visual activation only; never changes the foreground window or input focus.
// Liquid Acrylic keeps its material while inactive; Mica follows activation.
bool backdropFrameActive(HWND window, bool active);

// For a motion that sizes a window, at each step: the time (ms, of a clock
// that only goes on) of the screen's next frame, to work the size out for; and,
// just before the window is given it, a wait until DWM has composed the frame
// before that. Sized and drawn right after, both are in the next one; at any
// other time DWM often composes after the one and before the other, the new
// edge around the old picture. GUI thread. No wait while the steps take longer
// than the screen's frames, or where DWM is not composing.
double nextFrameTime();
void waitForComposition();

// Whether DWM rounds the corners (Windows 11), see styleFramelessWindow.
bool nativeWindowCorners();
// Developer preview only, before making any windows. Shows the Windows 10
// frame without changing the user's OS or saved preferences.
void useCompositedFramesForPreview();

// The appearance preference. Windows 10 keeps the windows' own corners
// square (see styleFramelessWindow); the controls inside still follow it.
bool roundedCorners();

// Returns whether the preference changed; also updates existing styled HWNDs.
bool setRoundedCorners(bool on);
// Native preview pages use smaller corners. Remember the choice for live updates.
void setWindowCorners(HWND window, bool smallCorners = false);

// A styled window's shadow (GitHub #412, the search box's). DWM shadows a
// window by its kind, with no size or depth to ask for (measured on Windows 11):
// Standard, with a caption (styleFramelessWindow's), the full shadow and
// border; Light, a popup's: rounded, about half as deep and wide, the border
// kept, and on a square popup (Windows 10's, the 直角 setting) none at all;
// None, a popup made square: no shadow, no border (WindowEdge.qml draws it).
// Windows rounds only what it shadows, so None is square. A window with a
// sizing frame (WS_THICKFRAME) has the full shadow whatever is set here. The
// backdrop is the same on all three. Any time after styleFramelessWindow,
// which keeps it.
enum class WindowShadow { Standard, Light, None };
void setWindowShadow(QWindow* window, WindowShadow shadow);
// Whether DWM draws a window's border with this shadow, its corners as they are now.
bool nativeBorder(WindowShadow shadow);

// Dark mode for the frame and its backdrop (DWMWA_USE_IMMERSIVE_DARK_MODE);
// Mica follows it at once. Qt sets it too, a few milliseconds after a theme
// change and after every change of the application palette (an accent
// colour, the scheme the same), and for a frameless window always to light
// (qwindowswindow.cpp: shouldApplyDarkFrame). Set it once Qt is done (see
// App::guardDarkFrames): set both ways within one composed frame, DWM keeps
// Mica in the old tint.
void setDarkFrame(QWindow* window, bool dark);
bool isDarkFrame(QWindow* window);
// From now on, as the window is shown and before its first frame, its dark
// mode back to the colour scheme's if Qt has set it light meanwhile. Shown
// without the focus (the clipboard, over the program it pastes into), it
// gets no WM_NCACTIVATE (see WindowFrame) to set it back, and opened white
// over a dark theme (GitHub #120).
void keepDarkFrameOnShow(QWindow* window);

// Whether Windows can draw Mica behind a window, the material of long-lived
// windows such as its own Settings: Windows 11 22H2 or later
// (DWMWA_SYSTEMBACKDROP_TYPE). It shows where the window's own pixels are
// transparent, so the window needs an alpha channel, and DWM must see the
// frame activate (WM_NCACTIVATE, see WindowFrame); its tint follows
// setDarkFrame. Inactive Mica falls back to grey and should be covered.
// Acrylic keeps visual frame activation (backdropFrameActive), while actual
// focus is unchanged. System material/power policies still control rendering.
bool backdropSupported();

// Whether Windows draws materials at all: transparency effects on (Settings >
// Personalization > Colors) and no high contrast theme.
bool materialsEnabled();
// Energy saver (battery saver) is on: Windows may then draw its materials as
// plain colours, with the settings above left as they are (GitHub #690).
bool energySaverOn();

// Cloaking keeps a shown window off the screen (DWM does not compose it)
// while it still gets focus and draws as usual.
void setCloaked(QWindow* window, bool cloaked);

// A window of its own to the shell (GitHub #418, the launcher pinned): a
// button on the taskbar, in Alt+Tab, minimized by that button and Win+D as
// any other, and back from them. Off: as Qt made it from its flags (a
// Qt::Tool window: none of that). Kept while hidden, shown again, and across
// native handle recreation; turning it on also applies the app icon so tool
// windows (whose Qt window class has no icon) never show the generic shell
// fallback.
void setTaskbarWindow(QWindow* window, bool on);

// Over every other window (the topmost ones among themselves), or among the
// rest: where it is in front until another window is. Neither activates it.
void setOnTop(QWindow* window, bool on);
bool isOnTop(QWindow* window);

// A companion of `by` (its preview): among the same windows as `by` (over
// every other, or not: it follows), just under it or just over it. `by`
// hidden or none: over every other window. Not activated.
void stackBy(QWindow* window, QWindow* by, bool over);

// Gives a window the executable's IDI_ICON1 for ICON_BIG and ICON_SMALL at
// the window's current DPI, refreshed across DPI changes and native handle
// recreation. Leaves windows with an explicit QWindow::icon() untouched, and
// does nothing in executables without an IDI_ICON1 resource.
void setAppIcon(QWindow* window);

// No DWM fade as the window is shown or hidden: hidden, it is off the screen
// in the next composition, not some 200 ms later (a capture must not catch it).
// Not for a window that can be maximized or snapped: sized so with them off,
// DWM leaves it without its backdrop, black where it is see-through, until it
// is hidden and shown again, and turning them back on once it is on show does
// not help (#301; measured on Windows 11 26200, reported on 26300). Such a
// window is shown cloaked until its first frame instead (setCloaked).
void disableTransitions(QWindow* window);
// What `window` looks like on the screen now, its shadow too, faded out over
// `duration` in a window of its own that takes no input and is never active,
// gone after that; as Windows fades its menus out (a picture of them). The
// window itself may go at once: its focus, its keys and whatever comes next
// are as they would be without this. False, and nothing shown, when it is
// not on the screen (hidden, minimized, cloaked) or the screen can't be read.
bool fadeOutCopy(QWindow* window, std::chrono::milliseconds duration, std::function<void()> done = {});
// A window (hidden or not) put on the monitor that has `logicalPoint` (Qt's
// coordinates), where it is not on it yet: only moved, at the size it has,
// so that a change of scale reaches Qt as WM_DPICHANGED does for a window
// dragged across.
void moveToMonitorOf(QWindow* window, const QPoint& logicalPoint);
// Shown as it is, or up already: a maximized one stays so, a minimized one
// comes back to what it was. For windows with a maximise button, instead of
// QWindow::show(): that is showNormal(), which ends a maximized state.
void showInItsState(QWindow* window);
// A window about to be shown and put in front: its frame is active for DWM
// already, so its backdrop is there with the first frame. Left to the
// activation that follows, Windows fades the backdrop in over a quarter of
// a second (measured on the settings window: docs/pitfalls.md).
void expectActivation(QWindow* window);

// Windows' Start menu, search, notification center or quick settings: they
// stay above every other window while open.
bool isShellFlyout(HWND window);
// Explorer's own views over the desktop: Task View (Win+Tab), the Alt+Tab
// switcher, Snap Assist. They are in a band of the Z order above the
// desktop's (Task View: 5, measured on Windows 11), where no desktop
// program's window comes, topmost or not, nor takes the foreground from
// them; Esc closes them. The taskbar and Explorer's folder windows are in
// the desktop's band, and are none.
bool isShellView(HWND window);
// Closes such a view in front as the user would, with Esc, once the keys
// held now are up (a shortcut's Ctrl, Alt, Shift or Win: Ctrl+Esc opens the
// Start menu, Alt+Esc sends a window back), and waits for it to give up the
// foreground (Task View: some 390 ms). Blocks the calling thread meanwhile.
// Returns the window in front then: the one the view leaves in front, or the
// view itself if it stayed. Any other window is returned as it is.
HWND closeShellView(HWND foreground);
// Includes visible companion windows, even from another Shell host (Start's
// Phone Link sidebar). Uses window regions for full-monitor transparent hosts.
// Physical screen pixels; empty for non-flyouts.
QRect shellFlyoutBounds(HWND window);

// Another program's window is in front and cannot be seen: no click and no
// switch of the user's put it there. A process just started may take the
// front with a window it has not shown (Tk activates the first one it makes,
// a withdrawn one too: GitHub #242).
bool hiddenWindowInFront();

// How bringToFront went: in front already; directly; after an input that
// does nothing (Windows lets the process that sent the latest input set the
// foreground); or refused (an administrator's window or a hung one's ghost
// in front, their input out of reach, UIPI).
enum class Front : std::uint8_t { Already, Direct, Input, Refused };
enum class ShellFlyout { Dismiss, Preserve };

// Shows or restores a requested window, then brings it to the foreground
// even when another app owns the focus. Windows normally refuses this to
// background processes (focus stealing protection), but a hotkey press is
// an explicit user request. Never waits for the program in front, however
// busy it is, and knows at once whether it worked (GitHub #111).
// Preserve suppresses the synthetic Escape used for Shell flyouts. Callers
// that must keep the old field open should normally show without activation;
// an explicit foreground activation may still dismiss a system popup itself.
Front bringToFront(QWindow* window, ShellFlyout flyout = ShellFlyout::Dismiss);

// What the last bringToFront had to close on its way and how long it waited
// for that, for the journal: a launcher that comes late after a key typed in
// the Start menu is told from the package (which of the two, how long, and
// what the view was). The GUI thread's.
struct FrontWork {
    int flyoutEscs = 0; // Esc pressed into a shell flyout (the Start menu, search)
    int flyoutMs = 0; // ... and waited for it to give up the foreground
    QString view; // a view of Explorer's closed (closeShellView): its class, program and band; none: empty
    int viewMs = 0; // waited for its keys to come up and for it to go
};
FrontWork lastFrontWork();

// Makes native popup menus (tray, context menu) follow the dark theme.
void setMenuTheme(bool dark);

// Loads the input method (TSF text services) into the calling thread ahead of
// time. Windows does that when the thread first gets the focus, which made
// the first tray menu about 14 ms slower (a Chinese IME brings a dozen DLLs).
// Nothing shows; call it on the GUI thread.
void prepareTextInput();
// Returns the GUI thread's active TSF thread manager and client id (creating
// and activating it on first call, as prepareTextInput does).
bool textInputThread(::ITfThreadMgr** manager, DWORD* client);

// Whether a keyboard layout (GetKeyboardLayout) is for Chinese: Simplified
// or Traditional, whichever input method.
bool isChineseLayout(HKL layout);

} // namespace ws::win
