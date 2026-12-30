#pragma once

#include "CaptureKeys.h"
#include "LineWeight.h"
#include "ScrollAutoEngine.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <windows.h>

#include <array>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

class QQmlEngine;
class QQuickWindow;

namespace ws::capture {

class Grabber;

// The long screenshot: the region
// chosen in the overlay, captured while what is in it scrolls, the frames
// stitched into one tall (or wide) picture that goes to the editing window.
//
// While it runs the overlay is gone and the program under the region keeps
// the focus, the wheel and the keyboard. Ours on the screen: a selection
// border in Theme.accent, kept inside the monitor at its edges, and a
// persistent action strip (LongCapturePanel.qml), with an optional preview
// window beside it. These never take focus. The border lies outside the region
// and stays in screenshots; the strip and the preview are left out of the
// frames (WDA_EXCLUDEFROMCAPTURE) while it runs and they cover the region,
// and hidden after it they keep that setting (updateExclusion). Not trusted
// alone (on a reporter's Windows the strip came out black, GitHub #519):
// the strip shows only once the first frame is in, sits inside the region
// only at its top (scrolling down, the stitch keeps the first frame's rows
// there), and goes before the last frames, at 编辑 or 复制 and at auto-scroll's end. Esc,
// Enter, Ctrl+C and the capture Save/Pin keys are global hotkeys for as long as
// it runs (cancel, finish, copy, save, pin), always given back; the capture
// hotkey finishes too (Capture::trigger).
//
// The work is on a thread of its own (COM's multithreaded apartment, for UI
// Automation): frames (ScrollGrabber), the scrolling (ScrollInput,
// ScrollAutoEngine), the stitching (ScrollStitcher), what happened
// (ScrollDiagnostics). Auto-scrolling runs a continuous closed-loop stream
// of rhythmic scroll ticks while draining and stitching frames as they arrive
// (adapting cadence to speed mode, measured displacement and backpressure),
// ending cleanly at the page's end or the limit. Scrolling by hand stitches
// every frame that changed. Nothing of it exists before the first long
// screenshot; the big buffers go at the end.
// For us: WINSHUN_SCROLL_DUMP=<folder> keeps every frame stitched and what came
// of it in a folder a run (wsbench --scroll-replay).
class LongCapture : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Capture makes it")

    Q_PROPERTY(Status status READ status NOTIFY changed FINAL)
    Q_PROPERTY(int pictureHeight READ pictureHeight NOTIFY changed FINAL)
    Q_PROPERTY(bool autoScroll READ autoScroll WRITE setAutoScroll NOTIFY changed FINAL)
    Q_PROPERTY(bool canAutoScroll READ canAutoScroll NOTIFY changed FINAL)
    Q_PROPERTY(Speed autoScrollSpeed READ autoScrollSpeed WRITE setAutoScrollSpeed NOTIFY changed FINAL)
    // Sideways (feedback 2026-11-16): the panel's 横向, or seen in how it was
    // scrolled; pictureHeight is then the picture's width.
    Q_PROPERTY(bool horizontal READ horizontal WRITE setHorizontal NOTIFY changed FINAL)
    Q_PROPERTY(QString hint READ hint NOTIFY changed FINAL)
    Q_PROPERTY(bool partial READ partial NOTIFY changed FINAL)
    Q_PROPERTY(QImage preview READ preview NOTIFY previewChanged FINAL)
    Q_PROPERTY(bool hasPreview READ hasPreview NOTIFY previewChanged FINAL)
    Q_PROPERTY(QSize previewSize READ previewSize NOTIFY previewChanged FINAL) // device px
    Q_PROPERTY(QSize previewBox READ previewBox NOTIFY changed FINAL) // logical px: portrait for vertical, landscape for horizontal
    // 截到这里: the rows it takes off (0: none, it is not offered), and where
    // they are in the preview (device px).
    Q_PROPERTY(int pastView READ pastView NOTIFY changed FINAL)
    Q_PROPERTY(QRect cutShade READ cutShade NOTIFY changed FINAL)

public:
    enum class Status {
        Waiting, // the first frame only
        Stitching,
        Behind, // revisiting content already captured
        Lost, // no overlap with the last frame stitched
        Full, // at the limit
    };
    Q_ENUM(Status)

    enum class Speed {
        Slow = 0,
        Normal = 1,
        Fast = 2,
    };
    Q_ENUM(Speed)

    // SaveAs: the run ends first, then the picker asks where; cancelled, the
    // picture opens in the editing window instead of being lost.
    enum class Output { Edit, Copy, Save, Pin, SaveAs };
    Q_ENUM(Output)

    struct Hooks {
        std::function<void(const QImage&, Output, QPoint)> done;
        std::function<void()> ended; // over and the memory let go of
        std::function<void(const QRect&)> reselect; // 改选区, after ended(): the region, physical pixels, virtual desktop
        std::function<void(const QString&)> failed;
        std::function<void()> graphicsReleased;
    };

    LongCapture(QQmlEngine* engine, Hooks hooks, QObject* parent = nullptr);
    ~LongCapture() override;

    // `region`: physical pixels, virtual desktop, on `monitor` (at `dpr`).
    // `grabber` gives its frames and is kept until it is over: the capture
    // lets go of its own after a while of none (GitHub #791), which may come
    // while this runs or between two of them.
    void start(const QRect& region, HMONITOR monitor, double dpr, std::shared_ptr<Grabber> grabber);
    void setKeys(const CaptureKeys& keys);
    // The save key as in the capture (#194): a save folder chosen, straight
    // into it (保存); none, it asks where (另存为…). The buttons are both there.
    void setSaveDirect(bool on) { m_saveDirect = on; }
    void setLineWeight(LineWeight weight) { m_lineWeight = weight; } // the next run's
    bool running() const { return m_run != nullptr; }

    Status status() const { return m_status; }
    int pictureHeight() const { return m_height; }
    bool autoScroll() const { return m_autoScroll; }
    void setAutoScroll(bool on);
    bool canAutoScroll() const { return m_canAuto; }
    Speed autoScrollSpeed() const { return m_speed; }
    void setAutoScrollSpeed(Speed speed);
    Q_INVOKABLE void cycleAutoScrollSpeed();
    bool horizontal() const { return m_horizontal; }
    // Turned while it runs: what was stitched goes, it starts again from what is in the region now.
    void setHorizontal(bool on);
    QString hint() const;
    bool partial() const { return m_partial; }
    QImage preview() const { return m_preview; }
    bool hasPreview() const { return !m_preview.isNull(); }
    QSize previewSize() const { return m_preview.size(); }
    QSize previewBox() const;
    int pastView() const { return m_past; }
    QRect cutShade() const { return m_cutShade; }

    // 截到这里: scrolled too far and back, the end grown last goes back to what
    // the region shows now (ScrollStitcher::cutAtView). Offered while it
    // shows what was captured already (Status::Behind).
    Q_INVOKABLE void cutHere();
    Q_INVOKABLE void finish(); // 编辑 (it opens in the editing window), Enter, the capture hotkey
    Q_INVOKABLE void exportTo(Output output); // the toolbar's copy, save, save as and pin
    Q_INVOKABLE void cancel(); // 取消, Esc
    // 改选区 (GitHub #794): over with nothing kept, and the region goes back
    // to the capture to be changed. Widened half way, what had scrolled by
    // would lack the new part, so it starts again from there.
    Q_INVOKABLE void reselect();
    QString diagnostics() const; // what happened so far, as the diagnostics log gets it at the end

    // What the panel says under the picture (engine → GUI).
    enum class Hint { None, Auto, Manual, MouseOutside, Elevated, NothingWorks, Reconnect, NoFrames, AtLimit };
    Q_ENUM(Hint)
    // `elevated`: we run as administrator too. The panel has two lines for it (--long-panel checks every one).
    static QString hintText(Hint hint, bool horizontal, bool elevated);
    // Position the hidden controls before a run (also exercised by --long-panel).
    QQuickWindow* placePanel(const QRect& region, HMONITOR monitor);

    static constexpr int kPreviewWidth = 260; // vertical mode logical px
    static constexpr int kPreviewHeight = 340;
    static constexpr int kPreviewWideWidth = 340; // horizontal mode logical px
    static constexpr int kPreviewWideHeight = 220;

signals:
    void changed();
    void previewChanged();

private:
    struct Run;
    struct Update;
    class Border;

    void engine(Run& run);
    void apply(const Update& update);
    void ended(const QImage& picture, const QString& how);
    void wrapUp();
    void dumpPanel();
    QQuickWindow* panel();
    void showPanel(); // once the first frame is in (start)
    void updateExclusion();
    void hotkeys(bool on);
    void hotkeyPressed(int id);

    struct RegisteredHotkey {
        int id = 0;
        LongCaptureKeyAction action = LongCaptureKeyAction::Cancel;
    };

    QQmlEngine* m_engine;
    Hooks m_hooks;
    CaptureKeys m_keys;
    bool m_saveDirect = false;
    LineWeight m_lineWeight = LineWeight::Thin;
    std::unique_ptr<Run> m_run;
    std::jthread m_thread;
    std::unique_ptr<Border> m_border;
    QPointer<QQuickWindow> m_panel;
    QPointer<QQuickWindow> m_previewWindow;
    int m_panelShadow = 0; // the two windows' shadow's reach, logical px (panelShadowReach)
    std::vector<RegisteredHotkey> m_registeredHotkeys;
    bool m_hotkeys = false;

    Status m_status = Status::Waiting;
    int m_height = 0;
    bool m_autoScroll = false;
    bool m_autoScrollChosen = false; // the switch as the user left it: the engine's "lost, by hand" is one run's
    bool m_canAuto = true;
    Speed m_speed = Speed::Normal;
    bool m_horizontal = false;
    bool m_horizontalChosen = false; // the panel's, for the next run; a turn the engine saw is that run's
    Hint m_hint = Hint::None;
    bool m_partial = false;
    int m_past = 0;
    QRect m_cutShade;
    QImage m_preview;
    QTimer m_panelTimer; // fallback timer to reveal panel after kPanelLateMs; stopped on cancel/wrapUp
};

} // namespace ws::capture
