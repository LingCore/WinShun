#pragma once

#include "AnnotationModel.h"
#include "EditView.h"
#include "SavePrefs.h"

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QQuickWindow>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <optional>
#include <atomic>
#include <vector>

class QScreen;

namespace ws::capture {

// The editing window: one
// ordinary Qt Quick window (EditWindow.qml), made the first time and shown
// and hidden after, that holds the annotation model, canvas, toolbar and
// panel of the overlay on a picture opened from the history (jt, the
// clipboard window), from a pin, or on its own. This is its controller: the
// zoom and where the picture lies in the window, the mouse and keys (the
// model gets image pixels), the ways out, and the memory it gives back.
//
// Everything about the window itself (showing it above the others, cloaking
// it while it empties, putting it at an exact physical place) is done by
// the owner through Hooks::Window, so that this needs no native window and
// the tests can drive it with none.
class CaptureEditor : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Made by the app")

    Q_PROPERTY(ws::capture::AnnotationModel* model READ model CONSTANT FINAL)
    Q_PROPERTY(bool open READ isOpen NOTIFY openChanged FINAL)
    Q_PROPERTY(bool fromPin READ fromPin NOTIFY openChanged FINAL)
    Q_PROPERTY(bool fromLine READ fromLine NOTIFY openChanged FINAL)
    // What the first button says: 复制, or on a pin 完成.
    Q_PROPERTY(QString copyText READ copyText NOTIFY openChanged FINAL)
    // Short display name of the original image file when opened from a writable file (#427); empty otherwise.
    Q_PROPERTY(QString sourceFileName READ sourceFileName NOTIFY openChanged FINAL)
    Q_PROPERTY(bool ocrAvailable READ ocrAvailable NOTIFY ocrAvailableChanged FINAL)
    // 挂到晾衣绳 has a button here: the line is on, and the picture is not one lent by a plugin.
    Q_PROPERTY(bool hangable READ hangable NOTIFY hangableChanged FINAL)
    // 加入拼图 has a button here (#802): the picture is not one lent by a plugin.
    Q_PROPERTY(bool collageable READ collageable NOTIFY openChanged FINAL)
    // On a pin the canvas window fits the picture's displayed size (+ inset),
    // and a separate floating bar window (EditPinBar.qml) holds the toolbar
    // and style/status rows above, below, or inside the top of the work area.
    Q_PROPERTY(bool pinMode READ pinMode NOTIFY layoutChanged FINAL)
    Q_PROPERTY(bool toolbarBelow READ toolbarBelow NOTIFY layoutChanged FINAL)
    Q_PROPERTY(bool canvasActive READ canvasActive NOTIFY canvasActiveChanged FINAL)
    Q_PROPERTY(bool barPopupsOpen READ barPopupsOpen WRITE setBarPopupsOpen NOTIFY barPopupsOpenChanged FINAL)
    Q_PROPERTY(bool cropEdgeHovered READ cropEdgeHovered WRITE setCropEdgeHovered NOTIFY cropEdgeHoveredChanged FINAL)
    // The window's layout, logical px: what lies above the picture (the
    // title bar and the toolbar, or the band) and below it (the panel's row,
    // or the band); the toolbar's row and the panel's row.
    Q_PROPERTY(int topHeight READ topHeight NOTIFY layoutChanged FINAL)
    Q_PROPERTY(int toolbarRow READ toolbarRow NOTIFY layoutChanged FINAL)
    Q_PROPERTY(int bottomHeight READ bottomHeight NOTIFY layoutChanged FINAL)
    Q_PROPERTY(int stripHeight READ stripHeight NOTIFY layoutChanged FINAL)
    // The pin's 编辑 key (the key list's words), and whether it is 完成 in a
    // pin's editing window too: not when the editor has a use of its own
    // for it (the default E is the ellipse there, as in a capture).
    Q_PROPERTY(QString pinEditKeyText READ pinEditKeyText NOTIFY keysChanged FINAL)
    Q_PROPERTY(bool pinEditFinishes READ pinEditFinishes NOTIFY keysChanged FINAL)
    // The width the toolbar's and the panel's rows need (logical px), from
    // QML: a pin's window is no narrower.
    Q_PROPERTY(int chromeWidth READ chromeWidth WRITE setChromeWidth NOTIFY chromeWidthChanged FINAL)
    // The picture's part of the window (logical px, on whole device px).
    Q_PROPERTY(QRectF viewRect READ viewRect NOTIFY viewChanged FINAL)
    // The picture in the window: logical px per image px (the zoom, at the
    // window's real buffer scale), one device pixel in logical px, the
    // monitor's scale; where the picture's top left is (window coordinates,
    // on a device pixel) and how large it is; the part in view (image px).
    Q_PROPERTY(qreal scaleX READ scaleX NOTIFY viewChanged FINAL)
    Q_PROPERTY(qreal scaleY READ scaleY NOTIFY viewChanged FINAL)
    Q_PROPERTY(qreal unitX READ unitX NOTIFY viewChanged FINAL)
    Q_PROPERTY(qreal unitY READ unitY NOTIFY viewChanged FINAL)
    Q_PROPERTY(qreal dpr READ dpr NOTIFY viewChanged FINAL)
    Q_PROPERTY(qreal zoom READ zoom NOTIFY viewChanged FINAL)
    Q_PROPERTY(QPointF contentOrigin READ contentOrigin NOTIFY viewChanged FINAL)
    Q_PROPERTY(QSizeF contentSize READ contentSize NOTIFY viewChanged FINAL)
    Q_PROPERTY(QRectF visible READ visible NOTIFY viewChanged FINAL)
    // The whole picture's size (image px): the crop is within it.
    Q_PROPERTY(QSize imageSize READ imageSize NOTIFY viewChanged FINAL)
    // Smaller than it is: shown smoothed; at 100 % and more, pixel for pixel.
    Q_PROPERTY(bool linear READ linear NOTIFY viewChanged FINAL)
    Q_PROPERTY(QString zoomText READ zoomText NOTIFY viewChanged FINAL)
    // What would be exported: the crop's size.
    Q_PROPERTY(QString sizeText READ sizeText NOTIFY sizeTextChanged FINAL)
    Q_PROPERTY(int cursorShape READ cursorShape NOTIFY cursorChanged FINAL)
    // The round tip of the tool under the pointer, screen pixels across at this zoom (0: none),
    // and its colour: the pointer shows it in place of the cross (CapturePointer, GitHub #461).
    Q_PROPERTY(qreal brushSize READ brushSize NOTIFY cursorChanged FINAL)
    Q_PROPERTY(QColor brushColor READ brushColor NOTIFY cursorChanged FINAL)
    // A word for the user (the Esc that gave up the changes); empty when none.
    Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged FINAL)

public:
    // The pin being edited, as the app lends it: the picture it shows and
    // its project, where its picture is on the screen (physical, virtual
    // desktop) and at what zoom; and what to do with it. `alive` says it is
    // still there (it may have been closed meanwhile).
    struct PinTarget {
        QImage image;
        QByteArray project;
        QRect picture;
        double zoom = 1.0;
        QString sourcePath; // original writable file path (#427), if any
        std::function<bool()> alive;
        std::function<void(bool shown)> setShown;
        std::function<void(QPoint topLeft)> moveTo; // moved while edited: its picture there from now on
        std::function<void(const QImage&, const QByteArray& project)> replace;
        std::function<void(const QImage&, const QString& path)> saveSource;
    };

    // A picture another plugin lent for editing (the host's picture_edit):
    // 完成 (Enter, the button, Ctrl+S) hands the composed picture and the
    // project back through `finished`, changed or not, and nothing goes to
    // the clipboard or the history; closed any other way, `closed` says so.
    // One of the two is called, once.
    struct OwnerTarget {
        std::function<void(const QImage&, const QByteArray& project)> finished;
        std::function<void()> closed;
    };

    // A card opened from 晾衣绳: F4 / 挂到晾衣绳 updates that card in place
    // (preserving order, kept state and annotations), while Enter copies to the
    // clipboard without mutating the card on the line.
    struct LineTarget {
        QImage image;
        QByteArray project;
        std::function<bool()> alive;
        std::function<void()> copyOriginal;
        std::function<void(const QImage&, const QByteArray& project, bool changed)> replace;
    };

    struct Hooks {
        // The history entry's project (empty: none), its picture, whether it
        // is still in the history.
        std::function<QByteArray(qint64 id)> project;
        std::function<QImage(qint64 id)> picture;
        std::function<bool(qint64 id)> exists;
        // Enter on a changed picture: a new entry and the clipboard; the same
        // pixels as they were: the original moves to the top.
        std::function<void(const QImage&, const QByteArray& project)> copy;
        std::function<void(qint64 id)> copyOriginal;
        // Ctrl+S, F3 and 完成 on a pin also put the picture in the history.
        std::function<void(const QImage&, const QByteArray& project)> record;
        // F4, 挂到晾衣绳: in the history as record() puts it, and on the line.
        std::function<void(const QImage&, const QByteArray& project)> hang;
        // Alt+D, 加入拼图 (#802): into the 拼图 window, `where` (physical) it was on the screen.
        std::function<void(const QImage&, const QRect& where)> collage;
        std::function<void(const QImage&, const PictureTarget& target)> save;
        // Direct save-back to an image file's original path (#427); falls back to `save` if unset.
        std::function<void(const QImage&, const QString& path)> saveSource;
        std::function<PictureTarget(QQuickWindow*, const QImage& picture)> chooseSavePath; // empty path: keep editing
        // Save as PDF picker (empty path: keep editing); falls back to chooseSavePath if unset.
        std::function<PictureTarget(QQuickWindow*, const QString& baseName, const QImage& picture)> chooseSavePdfPath;
        // F3: a pin of its own, its picture at `origin` (physical).
        std::function<void(const QImage&, const QByteArray& project, QPoint origin)> pin;
        // Optional richer pin callback carrying `sourcePath` (#427); falls back to `pin` if unset.
        std::function<void(const QImage&, const QByteArray& project, QPoint origin, const QString& sourcePath)> pinWithSource;
        std::function<void(const QImage&, double dpr, const QRect& where)> ocr;
        std::function<void(const QImage&, double dpr, const QRect& where)> ocrTable;
        std::function<void(const QImage&, const QRect& where)> formula; // 公式识别
        // 智能打码: how the text is read and what is hidden (SmartRedact.h).
        SmartHooks smart;
        // What the tools remember ([Capture] AnnotateStyles, JSON).
        std::function<QString()> styles;
        std::function<void(const QString&)> stylesChanged;
        // The annotation tools last in hand (newest first, [Capture] LastTool, annot::kindName(), #850).
        std::function<QStringList()> lastTools;
        std::function<void(const QStringList&)> lastToolsChanged;
        // The window is hidden and its memory let go of.
        std::function<void()> closed;
        // The window's own: shown above the rest with the keyboard; cloaked
        // (gone from the screen) or not; its native rectangle (physical); put
        // at a physical place.
        struct Window {
            std::function<void(QQuickWindow*)> show;
            // Shown without taking focus from the canvas window (EditPinBar).
            std::function<void(QQuickWindow*)> showNoActivate;
            std::function<void(QQuickWindow*, bool cloaked)> cloak;
            std::function<QRect(QQuickWindow*)> nativeRect;
            std::function<void(QQuickWindow*, QPoint topLeft)> moveTo;
            std::function<QPoint()> cursor; // physical
            // Called while the window is hidden: on a pin it is a tool window
            // on top of the others like the pin (not in Alt+Tab or the
            // taskbar) and of one size; else an ordinary one again.
            std::function<void(QQuickWindow*, bool pin)> pinMode;
            // A window of its own for a list or a tip too tall for the window
            // (QML's popup windows): shown without taking the focus.
            std::function<void(QWindow*)> prepareMenu;
        } window;
    };

    // How much of the window is not the picture, logical px.
    static constexpr int kTitleHeight = 48;
    static constexpr int kToolbarRow = 52;
    static constexpr int kBottomHeight = 56;
    // On a pin: the floating bar's rows and the gap between canvas and bar.
    static constexpr int kPinToolbarRow = 44;
    static constexpr int kPinStripHeight = 40;
    static constexpr int kPinBarGap = 8;
    static constexpr int kMinWindowWidth = 640;
    static constexpr int kMinWindowHeight = 360;
    // Around a picture that fits, logical px, and the share of the work area a window may take.
    static constexpr int kPadding = 16;
    static constexpr double kWorkShare = 0.92;
    static constexpr int kNoticeMs = 4000;

    explicit CaptureEditor(QObject* parent = nullptr);
    ~CaptureEditor() override;

    void setHooks(Hooks hooks);
    void setOcrAvailable(bool available);
    void setLineAvailable(bool available);
    // Open with the last used annotation tool already in hand ([Capture] KeepTool, #850).
    void setKeepTool(bool on) { m_keepTool = on; }
    // The window EditWindow.qml made; its size, scale and screen are followed.
    void attach(QQuickWindow* window);
    QQuickWindow* window() const { return m_window; }
    // The floating toolbar window EditPinBar.qml made for pin editing.
    void attachPinBar(QQuickWindow* bar);
    QQuickWindow* pinBar() const { return m_pinBar; }

    // ---- opening ----
    // A history entry: its project, else its picture as the base of an empty
    // document. False when there is nothing to open (no such entry, a
    // picture that cannot be read).
    bool openHistory(qint64 clipId);
    // A pin: its project, else its picture.
    bool openPin(PinTarget pin, annot::Project project = {});
    // A picture with nothing behind it (a long capture, a local image file, or a
    // PinHistory entry whose editable annotations can be restored via `projectBytes`).
    // `sourcePath`: original writable image file path (#427), empty when none.
    bool openImage(const QImage& picture, const QString& sourcePath = {}, const QByteArray& projectBytes = {});
    // A lent picture: its project when that can be read, else the picture.
    // False (and `owner` not called) when neither can be opened.
    bool openOwned(const QImage& picture, const QByteArray& project, OwnerTarget owner);
    // A card from 晾衣绳: its project when that can be read, else the picture.
    bool openLine(LineTarget line);
    bool fromOwner() const { return m_open && m_origin == editview::Origin::Owner; }
    bool isOpen() const { return m_open; }
    bool fromPin() const { return m_open && m_origin == editview::Origin::Pin; }
    bool fromLine() const { return m_open && m_origin == editview::Origin::Line; }
    editview::Origin origin() const { return m_origin; }
    qint64 clipId() const { return m_clipId; }
    const QString& sourcePath() const { return m_sourcePath; }
    QString sourceFileName() const;
    // Hides the window and lets go of the picture, the document and the tiles
    // (the changes are given up).
    Q_INVOKABLE void close();

    // ---- the window's measures ----
    // The window's logical size and the monitor's scale (attach() follows them
    // itself; the tests set them). The picture's part of the window is what
    // the title bar, the toolbar and the panel's row leave.
    void setMetrics(QSize windowLogical, qreal dpr);

    // ---- what QML reads ----
    AnnotationModel* model() { return &m_model; }
    const AnnotationModel& model() const { return m_model; }
    QString copyText() const;
    bool ocrAvailable() const { return m_ocrAvailable; }
    bool hangable() const;
    bool collageable() const { return !fromOwner(); }
    bool pinMode() const { return m_pinMode; }
    bool toolbarBelow() const { return m_pinMode && m_toolbarBelow; }
    bool canvasActive() const { return m_window && m_window->isActive(); }
    bool barPopupsOpen() const { return m_barPopupsOpen; }
    void setBarPopupsOpen(bool open);
    Q_INVOKABLE bool dismissBarPopups();
    bool cropEdgeHovered() const { return m_cropEdgeHovered; }
    void setCropEdgeHovered(bool hovered);
    int topHeight() const
    {
        return m_pinMode ? 0 : kTitleHeight + kToolbarRow;
    }
    int toolbarRow() const { return m_pinMode ? kPinToolbarRow : kToolbarRow; }
    int bottomHeight() const
    {
        return m_pinMode ? 0 : kBottomHeight;
    }
    int stripHeight() const { return m_pinMode ? kPinStripHeight : kBottomHeight; }
    int chromeWidth() const { return m_chromeWidth; }
    void setChromeWidth(int width);
    QRectF viewRect() const { return m_viewport; }
    // A list or a tip in a window of its own (HoverTip's `host`, the key list):
    // the work area of the monitor at that point, and the window made ready.
    Q_INVOKABLE QRectF screenArea(QPointF globalPos) const;
    Q_INVOKABLE void prepareMenuWindow(QWindow* menu) const;
    qreal scaleX() const { return m_zoom / m_bufferX; }
    qreal scaleY() const { return m_zoom / m_bufferY; }
    qreal unitX() const { return 1.0 / m_bufferX; }
    qreal unitY() const { return 1.0 / m_bufferY; }
    qreal dpr() const { return m_dpr; }
    qreal zoom() const { return m_zoom; }
    QPointF contentOrigin() const;
    QSizeF contentSize() const;
    QRectF visible() const;
    QSize imageSize() const { return m_model.document().canvas; }
    bool linear() const { return m_zoom < 1.0 - 1e-9; }
    QString zoomText() const;
    QString sizeText() const;
    int cursorShape() const { return m_cursor; }
    qreal brushSize() const { return m_brushSize; }
    QColor brushColor() const { return QColor::fromRgba(m_brushColor); }
    QString notice() const { return m_notice; }
    // The viewport in device px (window coordinates) and the picture's top
    // left in it: what the tests and the placing of the window read.
    QRect viewportDevice() const { return m_viewDev; }
    QPoint originDevice() const { return m_originDev; }
    bool fitted() const { return m_fit; }
    // The picture's top left in the window, device px.
    QPoint imageInWindow() const { return m_viewDev.topLeft() + m_originDev; }

    // ---- input, from QML (window logical coordinates) and the tests ----
    Q_INVOKABLE void mousePressed(qreal x, qreal y, int button, int modifiers);
    Q_INVOKABLE void mouseMoved(qreal x, qreal y, int modifiers);
    Q_INVOKABLE void mouseReleased(qreal x, qreal y, int button);
    Q_INVOKABLE void mouseDoubleClicked(qreal x, qreal y);
    // On a pin: the band taken hold of beside the toolbar moves the window,
    // and the pin with it, whatever becomes of the changes.
    Q_INVOKABLE void bandPressed();
    Q_INVOKABLE void bandDragged();
    Q_INVOKABLE void bandReleased();
    Q_INVOKABLE void mouseLeft();
    Q_INVOKABLE void wheeled(qreal x, qreal y, int angleDeltaY, int angleDeltaX, int modifiers);
    Q_INVOKABLE bool keyPressed(int key, int modifiers);
    // The save and pin keys (#187); the text box asks the model, which gets them too.
    void setKeys(const CaptureKeys& keys)
    {
        m_keys = keys;
        m_model.setKeys(keys);
        emit keysChanged();
    }
    const CaptureKeys& keys() const { return m_keys; }
    QString pinEditKeyText() const { return m_keys.text(KeyAction::PinEdit); }
    // Space too, which the editor also uses held (spaceReleased).
    bool pinEditFinishes() const
    {
        return m_keys.has(KeyAction::PinEdit)
            && (m_keys.key(KeyAction::PinEdit).key() == Qt::Key_Space || !editorTakes(m_keys.key(KeyAction::PinEdit)));
    }
    // Whether the editing window has a use of its own for `key`, whatever
    // the moment: a tool's letter or digit, the model's keys, the fixed ones
    // (fixedKey), Space (panning), Alt+F4, the user's save and pin keys.
    bool editorTakes(QKeyCombination key) const;
    Q_INVOKABLE void spaceHeld(bool held, int modifiers = 0);
    // The space bar let go: a tap, where it is the pin's 编辑 key, is that key
    // again (完成); held on, or dragged with, it was for panning.
    Q_INVOKABLE void spaceReleased();
    // A save folder was chosen ([Capture] SaveFolder): Save goes straight into it (#194).
    void setSaveDirect(bool on) { m_model.setSaveDirect(on); }
    // The toolbar's buttons: a CaptureSession::Action; Save asks for a path
    // unless a save folder was chosen, SavePrevious uses the configured
    // folder without a picker, SaveAs always asks.
    Q_INVOKABLE void act(int action);

    // ---- the zoom ----
    // Zoom to `zoom` about the viewport point `anchor` (device px in the
    // viewport); none: its middle.
    void zoomTo(double zoom, std::optional<QPoint> anchor = std::nullopt);
    void zoomBySteps(int steps, std::optional<QPoint> anchor = std::nullopt);
    // Z: the whole picture, or 100 %.
    Q_INVOKABLE void toggleFit();
    Q_INVOKABLE void fit();
    // The picture moved by device px (kept inside the viewport).
    void scrollBy(QPoint device);

    // The Esc ladder after the model's own steps: on a pin, close it (the
    // pin as it was); else give up the changes, else
    // close. True when it did one.
    bool escape();
    // Enter: copy / 完成. Save, pin and OCR are act()'s.
    void done();

signals:
    void openChanged();
    void ocrAvailableChanged();
    void hangableChanged();
    void layoutChanged();
    void canvasActiveChanged();
    void barPopupsOpenChanged();
    void dismissBarPopupsRequested();
    void cropEdgeHoveredChanged();
    void keysChanged();
    void chromeWidthChanged();
    void viewChanged();
    void sizeTextChanged();
    void cursorChanged();
    void noticeChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    using Origin = editview::Origin;

    bool begin(annot::Project project, Origin origin);
    bool fixedKey(int key, bool ctrl); // Esc, Enter, the zoom, the arrows: not the user's to change
    annot::Project projectOfPicture(const QImage& picture) const;
    void present();
    void settle();
    void relayout();
    void updateScale();
    void showNotice(const QString& text);
    QPoint deviceInViewport(qreal x, qreal y) const;
    QPoint imageAt(QPoint viewportDevice) const;
    void setCursor(int shape, qreal brushSize = 0, QRgb brushColor = 0);
    void hoverAt(QPoint image);
    void refreshCursor();
    QByteArray packProject(bool always = false);
    QRect canvasOnScreen() const;
    void end();
    void hideWindow();
    void finishHide();
    void abortHide();
    // A line in the log (WINSHUN_LOG_INFO) with where the picture is: the live test reads it.
    void logView(const char* reason) const;
    // How smooth scrolling and zooming were: the time between the frames drawn while the view moved.
    void viewMoved();
    void frameDrawn();
    void flushMotion();
    void alignToPin();
    QScreen* targetScreen() const;
    double pinFitZoom() const;
    // On a pin: the window's look switched while it is hidden; the canvas's
    // place on the screen (physical); both windows sized for it, true when
    // either size changed; shown together once settled.
    void setPinMode(bool on);
    QRect pinCanvas() const;
    bool layoutPin();
    void revealFrame();
    void reveal();

    AnnotationModel m_model;
    CaptureKeys m_keys;
    Hooks m_hooks;
    PinTarget m_pin;
    OwnerTarget m_owner;
    LineTarget m_line;
    QPointer<QQuickWindow> m_window;
    QPointer<QQuickWindow> m_pinBar;
    bool m_open = false;
    bool m_choosingSave = false;
    bool m_ocrAvailable = false;
    bool m_lineAvailable = false;
    bool m_keepTool = false;
    QStringList m_lastTools; // newest first, annot::kindName()
    bool m_lastToolsChanged = false;
    bool m_toolQuiet = false; // ignore our own setTool() when opening / closing
    bool m_toolArmed = false; // the tool we put in hand on open, untouched so far
    Origin m_origin = Origin::Fresh;
    qint64 m_clipId = 0;
    QString m_sourcePath; // original writable image file path (#427)
    // The window and the view
    QSize m_windowLogical {1000, 700};
    qreal m_dpr = 1.0;
    qreal m_bufferX = 1.0; // device px per logical px, per axis (Qt's real buffer)
    qreal m_bufferY = 1.0;
    QRectF m_viewport {0, 100, 1000, 544}; // logical, window coordinates (setMetrics)
    QRect m_viewDev;
    // On a pin
    bool m_pinMode = false;
    QPoint m_pinCanvasPos; // physical top-left of the whole canvas during editing
    int m_pinBarWidth = 0; // logical width high-water mark for the floating bar during this session
    std::optional<QPoint> m_bandGrab; // canvas top-left from the cursor while dragging
    QPoint m_bandBarGrab; // floating bar top-left from the cursor while dragging
    bool m_bandMoved = false;
    bool m_toolbarBelow = false;
    bool m_barPopupsOpen = false;
    bool m_cropEdgeHovered = false;
    int m_chromeWidth = 0;
    bool m_revealing = false; // shown cloaked, until laid out and drawn
    int m_revealFrames = 0;
    QTimer m_revealTimeout;
    QMetaObject::Connection m_revealConnection;
    double m_zoom = 1.0;
    bool m_fit = true;
    QPoint m_originDev; // the picture's top left from the viewport's, device px
    // The mouse
    bool m_pressed = false;
    bool m_space = false;
    bool m_spaceUsed = false; // clicked, dragged or scrolled while it was held
    QElapsedTimer m_spaceSince;
    Qt::KeyboardModifiers m_spaceModifiers;
    bool m_panning = false;
    QPoint m_panFrom;
    QPoint m_panOrigin;
    int m_wheelZoom = 0; // wheel not yet a whole notch (touchpads)
    int m_cursor = Qt::ArrowCursor;
    qreal m_brushSize = 0;
    QRgb m_brushColor = 0;
    std::optional<QPoint> m_hoverImage;
    QElapsedTimer m_clock;
    QString m_notice;
    QTimer m_noticeTimer;
    // Closing: the window is drawn empty, then hidden
    int m_closingFrames = 0;
    QTimer m_hideTimeout;
    QMetaObject::Connection m_frameConnection;
    bool m_hiding = false;
    QTimer m_settle;
    QSize m_wantedSize; // what present() sized the window to
    QPoint m_wantedPosition;
    QElapsedTimer m_frameClock;
    QElapsedTimer m_stageClock; // the stages of a frame, for the slow ones' log
    std::atomic<qint64> m_stageBeforeSync {0}, m_stageAfterSync {0}, m_stageBeforeRender {0}, m_stageAfterRender {0},
        m_stageSwapped {0}, m_stagePrevSwapped {0};
    qint64 m_motionUntil = 0; // ms on m_clock: frames up to then are part of the movement
    bool m_frameOpen = false;
    std::vector<qint64> m_frames; // ns between frames
    qint64 m_wheelAt = 0; // m_clock ns of the notch not yet on the screen
    std::vector<qint64> m_latency; // ns from a notch to the frame that shows it
    std::vector<qint64> m_handled; // ns each wheel notch took to handle, the view's bindings included
    QTimer m_motionEnd;
    mutable QSize m_loggedWindow;
    mutable qreal m_loggedDpr = 0;
};

} // namespace ws::capture
