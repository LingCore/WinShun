#pragma once

#include "AnnotationFormat.h"
#include "CaptureAutoSave.h"
#include "CaptureDiagnostics.h"
#include "CaptureHistory.h"
#include "CaptureSession.h"
#include "CaptureSurfaceBridge.h"
#include "CaptureTools.h"
#include "CountdownWindow.h"
#include "DisplayPulse.h"
#include "Grabber.h"
#include "GraphicsLoss.h"
#include "HotkeyTiming.h"
#include "LongCapture.h"
#include "PictureElements.h"
#include "PictureSave.h"
#include "PinManager.h"
#include "Recorder.h"
#include "SizePresets.h"
#include "UiaProbe.h"
#include "WindowSnapshot.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QColor>
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <thread>
#include <vector>

class QQmlEngine;
class QQuickWindow;
class QScreen;

namespace ws::capture {

// A picture written off the GUI thread (`thread` joined first: one at a
// time), into `path`, or with none as `prefs` has it: into that folder, named
// for now, as that kind of file; `done(path, error)` back on `context`'s
// thread. The capture's Ctrl+S and the pins' 保存 / 另存为… alike. With
// `hdr` (the picture's pixels as an HDR monitor showed them), a JPEG XR
// beside it, of the same name (GitHub #133).
void saveImage(std::jthread& thread, QObject* context, const QImage& image, const PictureTarget& target,
    std::function<void(const QString& path, const QString& error)> done, const SavePrefs& prefs = {},
    std::shared_ptr<const HdrPixels> hdr = {}, const QString& sourceApp = {});

// Native Save As for a screenshot window. Empty means cancelled.
PictureTarget chooseScreenshotSavePath(QQuickWindow* owner, SaveFormat defaultFormat = SaveFormat::Png,
    const QString& suggestedBaseName = {}, const QString& nameFormat = {}, const QImage& image = {},
    const QString& sourceApp = {});

// The screen capture: the grabber thread and per-monitor overlay windows (CaptureOverlay.qml)
// are made on first use, or ahead of it out of sight (prewarm), then kept
// (hidden) for subsequent captures so repeated hotkeys show in a few
// frames. A capture freezes every monitor, lists the windows, shows the
// overlays and hands the picture taken to the app; then the pictures,
// textures and the window list are let go of at once.
// Destroying it gives back the rest.
class Capture : public QObject {
    Q_OBJECT

public:
    struct CapturedShot {
        QImage image;
        QByteArray project;
        QPoint origin;
        QString captureHistoryId;
        QString clipboardOriginId;
        quint32 clipboardSeq = 0;
        PinWindow* pinned = nullptr; // non-null when already pinned on screen
        std::optional<QList<RedactLine>> read; // prescanned OCR lines, if already scanned
    };

    struct Callbacks {
        // Enter, a double click, the toolbar. `project`: the annotated
        // picture's editable form (empty: it has no annotations). `origin`
        // identifies this regular capture; a long picture passes an empty id.
        // `read`: the lines of text in this very picture, when the redaction's
        // pre-scan has read them (none: not read). Win顺 keeps them as the
        // picture's words instead of reading it a second time (GitHub #467).
        using Read = std::optional<QList<RedactLine>>;
        std::function<void(const QImage&, const QByteArray& project, const QString& origin, const Read& read)> copy;
        // Ctrl+S and F3 also put the picture in the screenshot history,
        // leaving the system clipboard alone.
        std::function<void(const QImage&, const QByteArray& project, const Read& read)> record;
        // F4, 挂到晾衣绳: in the screenshot history as record() puts it, and on
        // the line whether or not the others hang by themselves.
        std::function<void(const QImage&, const QByteArray& project, const Read& read)> hang;
        // Alt+D, 加入拼图 (#802): into the 拼图 window; `where` it was on the
        // screen (physical, virtual desktop). Not in the history: what is made of it is.
        std::function<void(const QImage&, const QRect& where)> collage;
        // Any completed regular capture or restored draft: fed into PinHistory (#446).
        std::function<void(CapturedShot)> captured;
        // What the annotation tools remember ([Capture] AnnotateStyles, JSON):
        // read when a capture starts, written when one ends with a change.
        std::function<QString()> annotateStyles;
        std::function<void(const QString&)> annotateStylesChanged;
        // The annotation tools last in hand ([Capture] LastTool, annot::kindName(),
        // newest first): read when a capture starts, written when one ends with others.
        std::function<QStringList()> lastTools;
        std::function<void(const QStringList&)> lastToolsChanged;
        std::function<void(const QString&)> copyColor; // C: "#RRGGBB"
        std::function<SavePrefs()> savePrefs;
        std::function<void(const QString& path, const QString& error)> saved; // Ctrl+S
        // Auto-save (#853) finished off the GUI thread: empty `error` is silent success;
        // non-empty `error` + `stage` lets the app log diagnostics and notify the user.
        std::function<void(const QString& path, const QString& error, const QString& stage)> autoSaved;
        std::function<void()> ended; // the overlays are gone and the memory let go of
        // 识别文字: the picture, the scale of the monitor it was on, where it
        // is on the screen (physical; the OCR window goes beside it).
        std::function<void(const QImage&, double dpr, const QRect& where)> ocr;
        // 识别文字并复制 / 搜索 / 网页搜索 (the mouse buttons' choices): read, then go
        // on at once with `then` (OcrCopy, OcrSearch or OcrWeb) without the window;
        // OcrTranslate: a pin with them translated in place (reusing `read` when
        // smartPrescan already scanned the selection so OCR takes 0 ms).
        // Also what triggerOcr(OcrPurpose::Translate) (#356) hands over, as its picking ends.
        std::function<void(const QImage&, double dpr, const QRect& where, CaptureSession::Action then, const Read& read)> ocrThen;
        // 公式识别 (Shift+F): the picture and where it is on the screen (physical; the formula window goes beside it).
        std::function<void(const QImage&, const QRect& where)> formula;
        // 识别屏幕文字 (triggerOcr, #198): the region picked, to be read and its
        // words copied; it is in no history and is not the last capture.
        std::function<void(const QImage&, double dpr, const QRect& where)> readText;
        // The screens are about to be frozen: what of the app's own is on
        // them and should not be in the picture goes now.
        std::function<void()> starting;
        // prewarm() is about to make the overlays: what they need first (the UI font).
        std::function<void()> prewarming;
        // The overlays are on the screen (once a capture).
        std::function<void()> shown;
        // The capture could not come over what is in front and has ended:
        // why, in words for the user (the log has it too).
        std::function<void(const QString&)> cannotShow;
        // Leases a protected UIAccess Band-2 DWM mirror surface from Win顺's
        // service so the overlay covers a full-screen Band-8 Store app without
        // exiting full screen. Optional: without it, falls back to Win+Shift+Enter.
        CaptureSurfaceBridge::OpenFn openCaptureSurface;
        CaptureSurfaceBridge::CloseFn closeCaptureSurface;
        // How the annotation reads the selection's text and what it hides
        // (SmartRedact.h): 智能打码 and its pre-scan.
        Recorder::Hooks recording;
        SmartHooks smart;
        // The pins (the app's: they outlive the capture's pictures, and a
        // file can be pinned with the capture off). Made when first asked for.
        std::function<PinManager*()> pins;
        // 长截图: the stitched picture, for the editing window; its frames are
        // about to begin (a notice of ours on the screen goes).
        std::function<void(const QImage&)> longCapture;
        std::function<void()> longStarting;
        // 二维码: the texts of the QR codes read in the selection (empty: none was
        // found) and where the selection was (physical, virtual desktop).
        std::function<void(const QStringList&, const QRect& where)> qr;
        std::function<void(const QString& url, const QRect& where)> openQrLink;
        // The colour format C copies in (hex, rgb, hsl), when Shift alone changes it.
        std::function<void(const QString&)> colorFormatChanged;
        // Tab switched 只检测窗口 (#360): [Capture] WindowsOnly.
        std::function<void(bool)> windowsOnlyChanged;
        // The key hints' 不再显示 (false) or 一直显示 (true): [Capture] KeyHints.
        std::function<void(bool)> keyHintsKept;
        // The size panel's list was added to or taken from: [Capture] SizePresets.
        std::function<void(const QString&)> sizePresetsChanged;
        // A fill that carries white words (the countdown's).
        std::function<QColor()> accent;
        // The countdown's corner, logical px (the 界面风格's menuRadius; 0 in
        // the 直角 setting); empty: 8.
        std::function<qreal()> panelRadius;
        // An overlay window was made (named "capture-overlay-<i>"), before it
        // shows: the app watches its graphics (diagnostics).
        std::function<void(QQuickWindow*, const QString& name)> windowCreated;
        // Full-screen history PNGs finished writing off the GUI thread, or an
        // idle secondary window (long-capture / recording panel) released its
        // graphics resources: memory can be returned to Windows.
        std::function<void()> historyWritten;
        std::function<void()> graphicsReleased;
        // Windows is short of memory: nothing is kept only to be quicker.
        std::function<bool()> memoryShort;
    };

    Capture(QQmlEngine* engine, Callbacks callbacks, QObject* parent = nullptr);
    ~Capture() override;

    void setCopyOnSelect(bool on) { m_session.setCopyOnSelect(on); }
    void setKeepTool(bool on) { m_session.setKeepTool(on); }
    void setGridLines(bool on) { m_session.setGridLines(on); }
    // How thick the frame round the selection is, the long screenshot's and the recording's too ([Capture] LineWeight, #823).
    void setLineWeight(LineWeight weight);
    // Default picture corner radius in pixels for each new capture ([Capture] CornerRadius, #855).
    void setDefaultCornerRadius(int pixels) { m_session.setDefaultCornerRadius(pixels); }
    void setMagnifier(bool on)
    {
        m_session.setMagnifier(on);
        m_magnifierOn = on;
    }
    void setPinOnCopy(bool on) { m_session.setPinOnCopy(on); }
    void setMouseActions(const CaptureSession::MouseActions& actions) { m_session.setMouseActions(actions); }
    void setHiddenButtons(const QStringList& ids) { m_session.setHiddenButtons(ids); }
    // The 晾衣绳 is on: 挂到晾衣绳 is offered (its button, its key, its hint).
    void setLineAvailable(bool on) { m_session.setLineAvailable(on); }
    void setToolbarOrder(const QString& order) { m_session.setToolbarOrder(order); }
    void setButtonFamilies(bool together) { m_session.setButtonFamilies(together); }
    void setToolbarFoldSecondRow(bool folded) { m_session.setToolbarFoldSecondRow(folded); }
    // The shortcut hints in a corner of the capture ([Capture] KeyHints).
    void setKeyHints(bool on) { m_session.setKeyHints(on); }
    void setKeys(const CaptureKeys& keys)
    {
        m_keys = keys;
        m_session.setKeys(keys);
        if (m_long)
            m_long->setKeys(keys);
    } // the pin and save keys (#187, #752)
    // A save folder was chosen: Save goes straight into it, 另存为… asks (#194).
    // The long screenshot's save key alike.
    void setSaveDirect(bool on);
    // Automatically save a background copy to the configured folder when a
    // screenshot is copied, pinned, hung, or a long screenshot finishes (#853).
    void setAutoSave(bool on) { m_autoSave = on; }
    // The mouse cursor drawn into the frozen picture ([Capture] IncludeCursor).
    void setIncludeCursor(bool on) { m_includeCursor = on; }
    // On an HDR monitor, saving writes an HDR file (.jxr) beside the PNG too
    // ([Capture] HdrFile, GitHub #133); copies and pins stay as they are.
    void setHdrFile(bool on) { m_hdrFile = on; }
    // The hover picks the elements inside a window too ([Capture] ControlsUia):
    // UI Automation's controls and what the frozen picture shows.
    void setElementDetection(bool on) { m_detectElements = on; }
    // The hover picks whole windows only, not their controls ([Capture] WindowsOnly, #360).
    void setWindowsOnly(bool on) { m_session.setWindowsOnly(on); }
    // The hover outline's transition rate ([Capture] HoverAnimation, #761).
    void setHoverAnimation(HoverSpeed speed) { m_session.setHoverAnimation(speed); }
    void setColorFormat(ColorFormat format) { m_session.setColorFormat(format); }
    // The sizes and shapes to pick from ([Capture] SizePresets, #308).
    void setSizePresets(const QString& text) { m_session.setSizePresets(parseSizePresets(text)); }
    // 截图历史: each capture taken keeps its monitors' pictures, its selection
    // and annotations in `folder` (the last `count`; 0: none, and those kept
    // go), for , and . in the overlay ([Capture] HistoryCount).
    void setHistory(const QString& folder, int count)
    {
        m_history.setFolder(folder);
        m_history.setLimit(count);
    }
    QString historyFolder() const { return m_history.folder(); }
    QStringList historyIds() const { return m_history.ids(); }
    bool removeHistory(const QString& id) { return m_history.remove(id); }
    void clearHistory() { m_history.clear(); }
    // 延时截图: after 3, 5 or 10 seconds (0: the last one used), a countdown at
    // the corner of the screen and then the capture as the hotkey starts it.
    // The hotkey (or a click on the countdown) cancels it.
    void setDelay(int seconds) { m_delay = normalizedDelay(seconds); }
    int delay() const { return m_delay; }
    void startDelayed(int seconds = 0);
    bool counting() const { return m_countdown != nullptr; }
    void cancelCountdown();
    // The hotkey, PrtScn, the tray menu: a capture, or the end of the one
    // under way (what a key opened, the same key closes; a long screenshot
    // is finished).
    void trigger(HotkeyTiming timing = {});
    // 识别屏幕文字 (#198): the frozen screens with only the shade, the outline
    // and the magnifier; a drag or a click on a window reads its words
    // (Callbacks::readText). Again while it is up: it ends. While a capture,
    // a recording, a countdown or a long screenshot is under way: nothing.
    // Translate (#356, 截图翻译): the same picking, but what is picked goes to
    // Callbacks::ocrThen with OcrTranslate, translated in place, no button
    // pressed. The key of the other purpose while one is up: this one's picking
    // goes on with the other purpose (it is not closed).
    enum class OcrPurpose { Read, Translate, ReadTable };
    void triggerOcr(OcrPurpose purpose = OcrPurpose::Read, HotkeyTiming timing = {});
    // 截图并直接贴图 (#450): drag or click a window to pin immediately with no
    // toolbar. Again while it is up: it ends. While a capture is already open
    // with a selection, pins that selection immediately; with no selection (or in
    // OCR/translate picking), switches to quick pin picking.
    void triggerPin(HotkeyTiming timing = {});
    // 截图并直接复制 (#612): the same picking, what is picked copied and the
    // capture closed, as 选好就复制 does for every capture; for one key beside
    // the capture's own, which goes on to the toolbar. Again, during a
    // capture and during another picking: as triggerPin().
    void triggerCopy(HotkeyTiming timing = {});
    // 录屏 and 长截图 by name (the search box, the tray): the same picking, and
    // the region picked goes straight to the recording bar or starts the long
    // screenshot, as those buttons of the toolbar do.
    void triggerRecord();
    void triggerLong();
    // 截当前窗口, 截当前屏幕: a capture that begins with its selection made,
    // the window in front (as the picture has it) or the monitor the pointer
    // is on, and then does `after` by itself: "copy", "save", "pin", or
    // anything else to stay in the capture, where the selection is adjusted
    // and annotated as any other. Nothing while a capture is up already.
    enum class Whole { None, Window, Screen };
    void triggerWhole(Whole what, const QString& after);
    // The 贴图 hotkey pressed while a capture is open (#469): what its 贴到屏幕
    // key does there, the selection (or the window under the pointer) pinned.
    // False when no capture is open, and the hotkey pins the clipboard as ever.
    bool pinByHotkey();
    bool recordingActive() const { return m_recorder && m_recorder->active(); }
    bool busy() const { return m_state != State::Idle || m_countdown || (m_long && m_long->running()) || recordingActive(); }

    // The overlays made and drawn once out of sight `after` from now, and
    // again whenever the monitors change: the first capture of a run no
    // longer builds them while the screen is frozen (0.63.0: 0.8 s on two
    // monitors, nothing to see meanwhile). Not while a capture or anything
    // else is under way, nor over overlays already made.
    void prewarm(std::chrono::milliseconds after);
    // How long the overlays' graphics devices are kept after the last
    // capture: captures until then show in 0.1 s; after it the devices go too
    // (two monitors, NVIDIA: 65 MB of commit), but for an empty one that keeps
    // the driver loaded, and the next capture makes them again. Startup
    // prewarm without a capture releases much sooner (15 s).
    void setGraphicsKeptFor(std::chrono::milliseconds idle)
    {
        m_graphicsKeptFor = idle;
        m_graphicsKeptCustom = true;
        m_release.setInterval(idle);
    }
    // Windows got short of memory: the empty device (and any warm HDR grabber) goes as well.
    void releaseStandby();

    // 贴上最近一次截图 (the tray menu). When PinHistory is enabled the app
    // already keeps a compressed history and never calls pinLast(), so the
    // uncompressed QImage copy does not need to stay resident here.
    void setKeepLast(bool on);
    bool hasLast() const { return !m_last.isNull(); }
    void pinLast(); // the last capture taken, where it was
    // Transient large pixel buffers currently held by Capture (m_shots, m_last)
    // so HotPages::learn can exclude them instead of pinning screen DIBs.
    std::vector<std::pair<const void*, std::size_t>> transientBlocks() const;
    // The clipboard before this capture's asynchronous copy, plus an identity
    // carried with that copy's pixels when they actually reach the clipboard.
    quint32 lastClipboardSequence() const { return m_lastClipboardSequence; }
    QString lastClipboardId() const { return m_lastClipboardId; }
    // 找回刚放弃的标注: a capture ended with annotations on it (hotkey, Esc)
    // keeps them for kDraftMs or until the next capture; this pins their
    // picture where the capture was, with the project.
    bool hasDraft() const { return m_draft.has_value(); }
    void restoreDraft();
    static constexpr int kDraftMs = 10 * 60 * 1000;
    // Ctrl+S, 保存 on a pin: into the Screenshots folder (or `path`), off the
    // GUI thread; saved() tells how it went.
    void save(const QImage& image, const PictureTarget& target = {}, std::shared_ptr<const HdrPixels> hdr = {});

private:
    void enqueueAutoSave(const QImage& image, std::shared_ptr<const HdrPixels> hdr = {});
    enum class State { Idle, Waiting, Showing, ChoosingSave, Closing };
    struct Overlay {
        QPointer<QScreen> screen;
        // Its monitor's handle as it is now: asked each time, never kept. A
        // monitor that went and came back can have a new one at the same
        // place and size with no signal from Qt, and the old one tells
        // nothing: the screen showed black and every selection came out one
        // pixel (website feedback da227800).
        HMONITOR monitor() const;
        CaptureScreen* model = nullptr;
        QPointer<QQuickWindow> window;
        bool cloaked = false; // shown cloaked until its first frame is drawn
        bool initialized = false; // graphics/swapchain created (at least one frame swapped)
        // The first, hidden show that sets up its graphics: frames still to
        // come, the first with a picture of the monitor (its texture, the
        // swap chain at the monitor's size), the last without it again and
        // the window shrunk (shrinkOverlay).
        int warming = 0;
        int closingFrames = 0; // frames to draw without the picture, shrunk, before hiding
        int taskbarReasserts = 0; // times re-raised above a taskbar that came back topmost (#834)
        bool taskbarAboveLogged = false; // warned once when a taskbar stayed above this overlay
    };

    enum class QuickPurpose { None, ReadText, ReadTable, Translate, Pin, Copy, Record, Long };
    // The picking a purpose is in the session.
    static CaptureSession::QuickMode quickMode(QuickPurpose purpose);
    // What a purpose that takes the region as it is (Pin, Copy, Record, Long)
    // does with it, a selection made in a capture before it too; none for
    // those that read words.
    static std::optional<CaptureSession::Action> pictureAction(QuickPurpose purpose);

    const std::shared_ptr<Grabber>& grabber();
    void buildOverlays(bool warmWithGrab = false);
    void destroyOverlays();
    void screensChanged(); // monitors came, went or changed: everything made again
    void triggerQuick(QuickPurpose purpose, HotkeyTiming timing = {});
    void start(QuickPurpose purpose = QuickPurpose::None, HotkeyTiming timing = {});
    QString quickNotice() const; // what the picking says by the pointer
    void selectAgain(const QRect& region); // 改选区 on a long screenshot: a capture with its region selected
    void show();
    void frameDrawn(QQuickWindow* window);
    void finish(CaptureSession::Action action, int screen, const QRect& rect);
    void hideAll(); // once the frames without the pictures are drawn
    void findFlyout(); // the Start menu closed: where it was in the picture
    void shellViewTick(); // m_shellView closed (Esc, once the shortcut's keys are up): the overlay to the front
    QQuickWindow* overlayForKeys() const; // the one under the pointer, else the first shown
    void fullScreenTick(); // m_fullScreen out of full screen: then show()
    void putBackTick(); // the overlays gone: m_fullScreen back into full screen
    void exitFullScreenTick(); // a Band-1 result (pin/OCR/long/record) needs m_fullScreen out of Band 8
    void stopSurface();
    void onSurfaceReady(const std::vector<HWND>& surfaceHwnds);
    void onSurfaceFailed(const QString& reason, unsigned long error);
    void onSurfaceClosedExternally(capsurface::CloseReason reason);
    Recorder& recorder();
    LongCapture& longCapture(); // made the first time
    void tickCountdown();
    void fireCountdown();
    void captureCursorPatches(); // reversible ~4-16 KB patch per intersecting monitor (#758)
    void setCursorShown(bool on);
    void askUia(std::size_t window, QPoint point); // the hover is in top-level window `window`
    void uiaAnswered(const UiaProbe::Answer& answer);
    // CaptureSession::Windows::elements, from the picture shown on the monitor there.
    std::vector<QRect> elementsAt(const QRect& area, QPoint point);
    // Diagnostics (CaptureDiagnostics.h): a tick every 50 ms while the overlay
    // shows tells how long the GUI thread was held up and whether the pointer
    // over the overlay is hidden; recordCapture() writes the capture's summary.
    void startWatch();
    void afterUp(); // what can wait until the overlays are on the screen
    void warmed(); // every overlay's hidden first show is over
    void prewarmNow(); // prewarm's timer
    void shrinkOverlay(const Overlay& overlay); // cloaked: a few pixels, its swap chain too once it draws
    void trimOverlayGraphics(); // hidden: what the drivers kept of the captures given back
    void releaseOverlayGraphics(); // long unused: the devices too, made again at the next show
    void watchTick();
    void keepOverlaysAboveTaskbar(); // full-screen app lost focus and Shell re-raised the taskbar (#834)
    DisplayPulse::Gaps takePulse(); // since the last tick; the capture's longest kept
    bool isOverlay(HWND root) const;
    bool pointerOverOverlay(POINT at) const;
    void recordCapture(CaptureSession::Action action, const QRect& rect);
    // , and . in the overlay: the capture before or after the one shown (the
    // live screens are the newest), skipping those of another monitor layout.
    void stepHistory(int step);
    void showHistoryShot(const HistoryShot& shot);
    void showLive();
    void restoreLive(); // showLive without a word: the live screens, selection and annotations back
    std::vector<QRect> shownMonitors() const; // the overlays with a picture, physical
    void prefetchHistory(int at); // the shot at `at` read in the background
    void forgetHistory(); // the capture ended: the live screens again next time

    QQmlEngine* m_engine;
    Callbacks m_callbacks;
    std::shared_ptr<Grabber> m_grabber; // let go of by releaseOverlayGraphics; a long capture keeps its own until it ends
    // After the grabber: its thread streams the frames, so it goes first.
    CaptureKeys m_keys;
    std::unique_ptr<LongCapture> m_long;
    struct LongRegion {
        QRect rect; // physical, virtual desktop
        HMONITOR monitor = nullptr;
        double dpr = 1;
    };
    std::unique_ptr<Recorder> m_recorder;
    std::optional<LongRegion> m_recordRegion;
    std::optional<LongRegion> m_longRegion; // chosen; starts once the overlays are hidden
    CaptureSession m_session;
    std::vector<Overlay> m_overlays;
    std::vector<Grabber::Shot> m_shots;
    struct CursorEntry {
        HMONITOR monitor = nullptr;
        CursorPatch patch;
    };
    std::vector<CursorEntry> m_cursorPatches;
    bool m_cursorInShot = false; // current capture's state; starts from m_includeCursor
    WindowSnapshot m_snapshot;
    State m_state = State::Idle;
    HotkeyTiming m_hotkey;
    qint64 m_startedAt = 0; // same tick clock as the host
    QElapsedTimer m_clock; // since preparation finished
    bool m_includeCursor = false;
    bool m_hdrFile = false;
    bool m_autoSave = false;
    bool m_detectElements = true;
    std::unique_ptr<ElementReader> m_elements; // made with the first question of a capture
    std::unique_ptr<UiaProbe> m_uia; // made with the first question of a capture
    UiaGate m_uiaGate;
    int m_uiaLogged = 0;
    std::set<quintptr> m_uiaChromiumSkipped; // windows already logged as skipped
    int m_delay = 5;
    bool m_delayAfter = false; // Ctrl+Shift+D in the overlay: countdown once it is gone
    std::unique_ptr<CountdownWindow> m_countdown;
    bool m_quietStart = false; // start() by the countdown: no key hints by themselves
    QuickPurpose m_quickPurpose = QuickPurpose::None; // this capture is triggerOcr()'s, triggerPin()'s or triggerCopy()'s
    Whole m_whole = Whole::None; // the capture about to start is triggerWhole()'s
    std::optional<CaptureSession::Action> m_wholeAfter; // what it does once its selection is on the screen
    QRect m_again; // the capture about to start is selectAgain()'s: its region
    QString m_openingNotice; // said by the selection once the overlays show
    QElapsedTimer m_countClock;
    QTimer m_countTimer;
    int m_countTotal = 0;
    qint64 m_grabMs = 0;
    qint64 m_listMs = 0;
    qint64 m_flyoutMs = -1;
    qint64 m_flyoutEscMs = 0; // the last Esc into the flyout, and how many so far
    int m_flyoutPresses = 0;
    qint64 m_beginMs = 0; // the session begun
    qint64 m_showMs = 0; // show() back: the windows asked to show
    quint64 m_faultsBefore = 0; // the process's page faults at the hotkey
    qint64 m_upFaults = 0; // of them, until the overlays were up
    QString m_grabReport;
    bool m_reported = false;
    bool m_stretchNoted = false; // an overlay's buffer not its window's size, logged (once a run)
    QElapsedTimer m_warmClock; // since the overlays were made, until their hidden first shows are over
    bool m_legacySwapSet = false; // QT_D3D_NO_FLIP set for the overlays being made
    QTimer m_prewarm; // prewarm(): once the plugin has started, and after the monitors change
    bool m_prewarmWanted = false; // prewarm() was asked for: the monitors changing asks again
    QTimer m_trim; // a moment after the overlays are hidden: trimOverlayGraphics
    QTimer m_release; // setGraphicsKeptFor after the trim: releaseOverlayGraphics
    std::chrono::milliseconds m_graphicsKeptFor {std::chrono::minutes(2)};
    bool m_graphicsKeptCustom = false;
    bool m_capturedOnce = false;
    bool m_builtAtHotkey = false; // this capture made its overlays (none prewarmed): the diagnostics
    bool m_graphicsMade = false; // this capture made the overlays' graphics devices again: the diagnostics
    bool m_driverKept = false; // with the driver still loaded: the diagnostics
    Microsoft::WRL::ComPtr<ID3D11Device> m_standby; // while the overlays have none: releaseOverlayGraphics
    HWND m_flyout = nullptr; // the Start menu or a shell flyout in front at the hotkey, closing
    HMONITOR m_flyoutMonitor = nullptr;
    // Task View (Win+Tab) or its kind in front at the hotkey (win::isShellView):
    // over every window of ours, the overlays' too. In the picture all the
    // same; the overlays come up under it, Esc closes it once the shortcut's
    // keys are up, and then they take the front (shellViewTick).
    HWND m_shellView = nullptr;
    qint64 m_shellViewEscMs = -1; // on m_clock; -1: not sent yet
    qint64 m_shellViewMs = -1; // the hotkey to the overlay in front over it, for the diagnostics
    // A Store app in full screen at the hotkey (a video in the Media Player):
    // normally covered directly by a Band-2 UIAccess DWM mirror surface
    // (m_surface) without changing the player's state; if the service is
    // unavailable, falls back to taking it out of full screen (fullScreenTick)
    // and putting it back once the overlays are gone (putBackTick).
    HWND m_fullScreen = nullptr;
    QString m_sourceApp; // foreground process stem when start() froze the screens, for {app} (#778)
    bool m_usingSurface = false; // mirroring through WinShunService --capture-surface
    bool m_exitFullScreenOnHide = false; // a Band-1 result (pin/OCR/long/record) needs Band 8 exited
    bool m_fullScreenSent = false; // Win+Shift+Enter sent, once the hotkey's keys were up
    bool m_putBack = false; // the capture ended leaving nothing of ours to be seen
    qint64 m_fullScreenMs = -1; // time until surface ready (or app out of full screen)
    QElapsedTimer m_fullScreenClock;
    int m_putBackSent = 0; // switches sent to put it back
    qint64 m_putBackSentMs = 0; // the last, on m_fullScreenClock
    qint64 m_putBackReadyMs = -1; // since when it has had the foreground with the keys up
    std::unique_ptr<CaptureSurfaceBridge> m_surface;
    bool m_keepLast = true;
    QImage m_last; // the last capture taken (copied, saved, pinned, read), for 贴上最近一次截图
    QPoint m_lastOrigin; // where it was, physical
    QByteArray m_lastProject;
    quint32 m_lastClipboardSequence = 0;
    QString m_lastClipboardId;
    struct Draft {
        annot::Project project; // the selection's pixels and the annotations over them
        QPoint origin; // physical, virtual desktop
    };
    std::optional<Draft> m_draft;
    QTimer m_draftTimer;
    CaptureHistory m_history;
    // While the overlay shows: where in the history it is (-1: the live
    // screens, m_shots), the ids then (newest first), the one shown, what
    // the live screens had when left (their windows, selection and
    // annotations), and the next one being read.
    int m_historyAt = -1;
    QStringList m_historyIds;
    QString m_historyShown;
    CaptureSession::Windows m_liveWindows;
    CaptureSession::Kept m_liveKept;
    int m_prefetchAt = -1;
    std::future<std::optional<HistoryShot>> m_prefetch;
    // The time between frames drawn while an annotation gesture is under way,
    // logged at the end of the capture: how smooth drawing was (nanoseconds).
    QElapsedTimer m_frameClock;
    std::vector<qint64> m_gestureFrames;
    std::vector<qint64> m_allGestureFrames;
    bool m_gestureFrameOpen = false;
    // Diagnostics: the watch runs from show() to finish().
    bool m_magnifierOn = true;
    QTimer m_watchTimer;
    QElapsedTimer m_tickClock; // the last tick
    QElapsedTimer m_shownClock; // since show()
    QElapsedTimer m_upClock; // since the overlay was up (invalid: not yet)
    diag::StallWatch m_stalls;
    int m_ticks = 0;
    // The overlays' graphics lost (a reset graphics card, TDR) since show():
    // "graphics_lost" in "capture-stall" and "capture".
    GraphicsLoss m_graphicsLoss;
    // Whether the screen (its vertical blanks) and the desktop (its
    // compositions) went on beating through a stall: "vblank_gap_ms" and
    // "dwm_gap_ms" in "capture-stall", the longest of the capture in "capture".
    DisplayPulse m_pulse;
    DisplayPulse::Gaps m_pulseLongest;
    QJsonObject m_pointerFacts; // read at show()
    QJsonObject m_cursorShown; // the pointer over the overlay, the first time seen
    QJsonObject m_cursorDragging; // and the first time seen while dragging
    int m_wgcShots = 0;
    int m_hdrShots = 0;
    int m_taskbarReasserted = 0; // overlays re-raised above Shell_TrayWnd in this capture (#834)
    qint64 m_prescanMs = -1; // the first scan to finish in this capture
    bool m_scanRunning = false;
    int m_scanTicket = 0;
    QTimer m_flyoutWait;
    QTimer m_shellViewWait;
    QTimer m_fullScreenWait;
    QTimer m_putBackWait;
    QTimer m_exitFullScreenWait;
    QTimer m_hideTimeout;
    QTimer m_rebuild;
    std::jthread m_saver; // last: joined first
    AutoSaveQueue m_autoSaver;
};

} // namespace ws::capture
