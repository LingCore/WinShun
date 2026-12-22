#pragma once

#include "Clothesline.h"
#include "LineZoom.h"

#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>
#include <QTimer>

#include <windows.h>

#include <functional>
#include <optional>
#include <vector>

class QPainter;

namespace ws::captureplugin {

// 晾衣绳's window: one native layered window along the top of a monitor,
// drawn by QPainter and handed to Windows whole (UpdateLayeredWindow), as
// the pins are. Not a Qt Quick window: each of those has a graphics device
// of its own, and on this machine's driver the line's cost 70 MB the first
// time it came down, 68 of which never went back (measured 2026-12-06,
// LinePreview). This one holds its picture (3 MB for 2560 x 303) while it is
// on the screen and nothing after.
//
// It never takes the focus (WS_EX_NOACTIVATE) and is there only while the
// line is down. The rope, the cards hanging from it, a card's drop and swing
// as it arrives, its nudge when copied: all drawn here, a frame at a time
// while something moves and not at all while nothing does. What the mouse
// does on a card goes back through Hooks.
class LineWindow : public QObject {
    Q_OBJECT

public:
    struct Look {
        QColor card; // the frame round a picture, a caption's fill
        QColor edge;
        QColor text;
        QColor subtext;
        QColor accent; // the clip of a kept picture
        QColor danger; // 取下 under the pointer
        QColor success; // 已复制's tick
        QString font;
        double chipRadius = 4; // logical px
        int textSize = 12; // logical px
    };
    struct Card {
        quint64 id = 0;
        QSize picture; // its pixels
        QString thumb; // the kept thumbnail's file
        QString when; // "14:32"
        bool kept = false;
    };
    struct Hooks {
        std::function<void(quint64)> click;
        std::function<void(quint64)> doubleClick;
        std::function<void(quint64)> menu;
        std::function<void(quint64)> close;
        std::function<QString(quint64)> file; // what a drag carries
        std::function<void(quint64, int index)> move; // dragged along the rope to another place
        std::function<void(bool)> dragging;
        std::function<Look()> look;
        std::function<void()> hidden; // slid up and off the screen
        std::function<void()> frame; // a frame handed to Windows (the preview counts them)
    };

    explicit LineWindow(Hooks hooks, QObject* parent = nullptr);
    ~LineWindow() override;

    // Along the top of this monitor (physical), at its scale; its refresh rate sets the frames' beat.
    void place(const QRect& monitor, double scale, double refreshRate);
    // What hangs, left to right. `fresh`: just hung, it drops and swings.
    void setCards(const QList<Card>& cards, quint64 fresh = 0);
    void setLeaving(quint64 id); // it fades; setCards without it follows
    // Down (shown, sliding in) or up (sliding out, then hidden).
    void setRevealed(bool revealed);
    void hideNow();
    // Where along the screen the row hangs, from its left edge (physical): near
    // the pointer that called it from a side. None: about the middle.
    void setNear(std::optional<int> x);
    // Whether it takes the mouse: only while the pointer is on a card.
    void setInput(bool on);
    void sayCopied(quint64 id);
    // The pointer resting on a card shows its picture at its own size under
    // it (LineZoom, GitHub #596; [Capture] LineZoom).
    void setZoom(bool on);
    // How it looks, and with that where the cards hang: 玻璃丝 or 麻绳木夹.
    void setStyle(capture::line::Style style);
    capture::line::Style style() const { return m_style; }
    const LineZoom& zoom() const { return m_zoom; } // for the preview's checks
    static constexpr int kZoomRestMs = 350; // resting this long on a card
    static constexpr int kZoomNextMs = 120; // from one card's larger picture to the next's

    HWND handle() const { return m_hwnd; }
    bool visible() const;
    QRect rect() const { return m_rect; } // physical, on the screen
    // The cards where they hang at rest, with their clips (physical, on the screen).
    std::vector<QRect> cardRects() const;
    // A frame while something moves: every 8 ms, or the screen's own beat when that is slower.
    static int frameMs(double refreshRate);
    // A Phosphor icon, its box `box`.
    static void drawIcon(QPainter& painter, const QString& name, const QRectF& box, const QColor& color);

private:
    struct Hung {
        Card card;
        QImage thumb; // at the device pixels it shows
        QSize asked; // the size asked for (being read)
        double x = 0; // its middle now, logical
        double fromX = 0;
        qint64 movedAt = -1;
        qint64 arrivedAt = -1; // dropping and swinging since
        qint64 nudgedAt = -1;
        qint64 leftAt = -1; // fading since
        qint64 copiedUntil = -1;
    };
    struct Pose {
        double drop = 0; // logical px above its place
        double swing = 0; // degrees about the clip
        double opacity = 1;
    };

    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM w, LPARAM l);
    LRESULT handle(UINT message, WPARAM w, LPARAM l);
    bool ensureWindow();
    bool ensureSurface();
    void releaseSurface();
    void layout(bool animate);
    void askThumbs();
    void step(); // the timer's: a frame, and whether another is needed
    bool moving(qint64 now) const;
    void schedule();
    void render(qint64 now);
    void present();
    Pose pose(const Hung& hung, qint64 now) const;
    double slide(qint64 now) const; // 0 up, 1 down
    QRect cardPixels(const Hung& hung, double x) const; // in the window, at rest
    QRect closePixels(const QRect& card) const;
    int cardAt(QPoint at) const; // index, -1
    const QImage& shadow(QSize card, bool lifted);
    void drawRope(QPainter& painter, double width) const;
    void drawClip(QPainter& painter, const QRect& card, bool kept) const;
    void pointerMoved(QPoint at, bool leftDown);
    void hoverAt(QPoint at);
    void zoomLater(); // the hover changed: the larger picture goes, the next comes if the pointer rests
    void zoomNow();
    void dragOut(quint64 id);
    // A card moved along the rope by the pointer, the others making room
    // (line::Pull): from the first move to the button's release, or to its
    // being pulled down off the rope, which hands its file to a drag instead.
    void sortStart(QPoint at);
    void sortTo(QPoint at);
    int sortEnd(bool keep); // where the card is now; -1: none was held
    QList<double> places() const; // the cards' middles at rest, left to right
    double shownX(const Hung& hung, qint64 now) const; // its middle as drawn now

    Hooks m_hooks;
    HWND m_hwnd = nullptr;
    HDC m_dc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HGDIOBJ m_oldBitmap = nullptr;
    QImage m_canvas; // on the DIB's bits
    QRect m_rect; // the window, physical
    double m_scale = 1.0;
    Look m_look;
    std::vector<Hung> m_cards;
    QList<double> m_places; // the cards' middles after one was taken down, while the line stays down; empty: about the middle, or m_near
    std::optional<int> m_near; // setNear
    QHash<quint64, QImage> m_shadows;
    QElapsedTimer m_clock;
    QTimer m_timer;
    QTimer m_later; // a caption's end
    int m_frameMs = 8;
    bool m_revealed = false;
    qint64 m_slidAt = -1;
    double m_slidFrom = 0;
    bool m_input = false;
    int m_hover = -1;
    bool m_hoverClose = false;
    bool m_tracking = false;
    int m_pressed = -1;
    bool m_pressedClose = false;
    QPoint m_pressedAt;
    bool m_dragging = false;
    bool m_sorting = false; // the pressed card goes with the pointer along the rope
    double m_sortX = 0; // its middle now, logical
    double m_sortGrab = 0; // the pointer from its middle where it took hold
    std::vector<quint64> m_sortBefore; // the row before, should it not be kept
    QRect m_monitor; // physical: the room for a larger picture
    LineZoom m_zoom;
    QTimer m_zoomRest;
    bool m_zoomOn = true;
    capture::line::Style m_style = capture::line::Style::Glass;
};

} // namespace ws::captureplugin
