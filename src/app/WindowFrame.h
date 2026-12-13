#pragma once

#include <QList>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>
#include <QtGui/qwindowdefs.h>
#include <QtQml/qqmlregistration.h>

#include <atomic>

class QWindow;

namespace ws {

// Lets Windows treat parts of a frameless window as its title bar, the way
// Windows' own custom title bars work (WinUI's caption regions, Electron's
// drag regions): QML names the items that drag the window and the controls
// inside them; hit testing (WM_NCHITTEST) answers HTCAPTION over the former.
// Dragging, snapping, double-click and the window menu are then the system's,
// and the window's own mouse handling never sees those presses.
//
// With `ownFrame` the window also gets back a system frame whose whole area is
// client area (WM_NCCALCSIZE) and draws its title bar itself (TitleBar.qml):
// shadow and rounded corners, resizing at the edges, minimise and maximise
// animations, and Snap Layouts over the maximise button.
//
// The messages are handled in a subclass of the window procedure, ahead of
// Qt: Qt passes mouse messages to native event filters only before they are
// dispatched, without a way to answer them, and the move loop's not at all
// (QTBUG-67095).
class WindowFrame : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    // Where the pointer is over a drag area (window coordinates), or (-1, -1):
    // QML gets no hover events there.
    Q_PROPERTY(QPointF pointer READ pointer NOTIFY pointerChanged FINAL)
    // The maximise button belongs to Windows (Snap Layouts): QML learns
    // from here how to draw it.
    Q_PROPERTY(bool maximizeHovered READ maximizeHovered NOTIFY maximizeButtonChanged FINAL)
    Q_PROPERTY(bool maximizePressed READ maximizePressed NOTIFY maximizeButtonChanged FINAL)
    Q_PROPERTY(QString icon READ icon CONSTANT FINAL) // the program's, for a title bar
    // Opt-in browser-style Back / Forward via mouse side buttons (client or title bar)
    // and Windows browser app commands (precision touchpad gestures, media keys).
    Q_PROPERTY(bool browserNavigation READ browserNavigation WRITE setBrowserNavigation NOTIFY browserNavigationChanged FINAL)

public:
    explicit WindowFrame(bool ownFrame, QObject* parent = nullptr);
    ~WindowFrame() override;

    void setWindow(QWindow* window); // created, not shown yet
    void setCaptionGestures(bool doubleClick, bool middleClick)
    {
        m_captionDoubleClick = doubleClick;
        m_captionMiddleClick = middleClick;
        m_captionMiddlePressed = false;
    }

    // Pressing here drags the window; a double click emits doubleClicked().
    Q_INVOKABLE void addDragArea(QQuickItem* item);
    // A visible grip may occupy the native resize border; only its own
    // rectangle moves the window there. Other edges continue to resize.
    Q_INVOKABLE void addDragHandle(QQuickItem* item) { if (item) m_dragHandles.append(item); }
    // Inside a drag area, still the window's own (buttons, text fields).
    Q_INVOKABLE void addControl(QQuickItem* item);
    // The native sizing border in logical pixels; controls beside it keep
    // their hit areas inside this inset, including at fractional scale.
    Q_INVOKABLE qreal resizeMargin(qreal devicePixelRatio) const;
    Q_INVOKABLE QRect availableArea(QQuickItem* item) const;
    // Laid over the window while it is shown (an open menu: DropMenu.qml, the
    // editor's key list): the window's own, ahead of everything here (drag
    // areas, the maximise button, resizing edges), so a press on it is its
    // own, not a drag of the window. Kept once, however often it is added;
    // hidden, it counts for nothing.
    Q_INVOKABLE void addPopup(QQuickItem* item);
    // Inside a drag area, dragged it moves the window as the rest does;
    // clicked (let go before the system's drag distance) it emits
    // handleClicked(button) (the launcher's logo). Not a
    // control: QML hears of the pointer over it from `pointer` alone.
    Q_INVOKABLE void addHandle(QQuickItem* item);
    // With ownFrame: hit-tested as the maximise button (Snap Layouts).
    Q_INVOKABLE void setMaximizeButton(QQuickItem* item) { m_maximizeButton = item; }
    // frameShown() once the scene as it is now is on the screen: the first
    // frame synchronised after this call has been swapped (a QQuickWindow's
    // only). Before a native resize that would otherwise show the last frame
    // cut (Main.qml, the strip closing).
    Q_INVOKABLE void afterNextFrame();

    // Shown over another program that keeps the focus (the clipboard, see
    // KeyRouter): a click does not activate the window either, and its frame
    // counts as active all the same, for the Mica backdrop.
    void setNoActivate(bool on);
    // A frameless window that can be resized at its edges meanwhile (the
    // launcher as the search panel): the system's sizing frame, all of it
    // client area as with ownFrame, so nothing looks different.
    void setResizable(bool on);
    bool resizable() const { return m_resizable; }
    // With ownFrame, a window of one size (the first-run setup): its edges
    // do not size it and nothing maximises it (a double click on the title
    // bar, Win+Up, the window menu).
    void setFixedSize(bool on);
    // Its left and right edges widen it (the launcher): there, but over a
    // control, hit testing answers HTLEFT / HTRIGHT, so the pointer is the
    // system's sizing arrow; a press emits sideGrabbed (the caller follows
    // the mouse from there, Placement::beginSizing), a double click
    // sideDoubleClicked. No sizing frame (WS_THICKFRAME): with one, Windows
    // would snap the window when it is dragged by its header to a screen's
    // edge. Not while it is resizable (the panel's edges are the system's).
    void setSideSizing(bool on) { m_sideSizing = on; }

    QPointF pointer() const { return m_pointer; }
    bool maximizeHovered() const { return m_maximizeHovered; }
    bool maximizePressed() const { return m_maximizePressed; }
    QString icon() const { return s_icon; }
    bool browserNavigation() const { return m_browserNavigation; }
    void setBrowserNavigation(bool on);
    // The program's icon as an image URL, set once before any title bar is
    // made: WinShun's from its file icon provider, the screen capture plugin's
    // from its own (no file icons there).
    static void setIcon(const QString& url) { s_icon = url; }

signals:
    void pointerChanged();
    void maximizeButtonChanged();
    void browserNavigationChanged();
    void navigateBack();
    void navigateForward();
    void doubleClicked(); // on a drag area
    void captionMiddleClicked();
    void handleClicked(Qt::MouseButton button); // see addHandle
    void frameShown(); // see afterNextFrame
    void sideGrabbed(bool left); // see setSideSizing
    void sideDoubleClicked();

private:
    static inline QString s_icon;
    struct Hook; // the window procedure subclass
    friend struct Hook;

    // Qt made the window a new native one (the old handle took the subclass
    // with it): hooked again, or nothing here would drag the window until
    // the program is started again.
    bool eventFilter(QObject* watched, QEvent* event) override;
    void attach(); // the subclass and the styles, on the handle the window has now

    int hitTest(int screenX, int screenY) const; // HT* code
    bool sidesOnly() const { return m_sideSizing && !m_resizable && !m_ownFrame; } // see setSideSizing
    bool onHandle(int screenX, int screenY) const; // a handle under that point (see addHandle)
    QPointF toWindow(int screenX, int screenY) const; // logical pixels
    void setPointer(QPointF pointer);
    void setMaximizeState(bool hovered, bool pressed);
    void trackLeave();

    const bool m_ownFrame;
    QPointer<QWindow> m_window;
    WId m_hwnd = 0;
    QList<QPointer<QQuickItem>> m_dragAreas;
    QList<QPointer<QQuickItem>> m_dragHandles;
    QList<QPointer<QQuickItem>> m_controls;
    QList<QPointer<QQuickItem>> m_popups;
    QList<QPointer<QQuickItem>> m_handles;
    QPointer<QQuickItem> m_maximizeButton;
    QPointF m_pointer {-1, -1};
    bool m_trackingLeave = false;
    bool m_maximizeHovered = false;
    bool m_maximizePressed = false;
    bool m_noActivate = false;
    bool m_resizable = false;
    bool m_fixedSize = false;
    bool m_captionDoubleClick = false;
    bool m_captionMiddleClick = false;
    bool m_captionMiddlePressed = false;
    QPoint m_captionMiddlePress;
    bool m_sideSizing = false;
    bool m_browserNavigation = false;
    int m_xButtonDown = 0;
    Qt::MouseButton m_handleButton = Qt::NoButton;
    QPoint m_handlePress;
    // afterNextFrame, set on the render thread: armed, then synchronised.
    std::atomic<bool> m_frameArmed = false;
    std::atomic<bool> m_frameSynced = false;
};

} // namespace ws
