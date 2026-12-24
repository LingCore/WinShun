#pragma once

#include <QImage>
#include <QList>
#include <QPoint>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <optional>
#include <vector>

namespace ws::capture::line {

// 晾衣绳: the screenshots just taken hang on a line that comes down from the
// top of the screen when the pointer rests at its edge (off the middle, once
// it goes on to the hanger that shows there), and goes back up when it leaves. A click copies one, a drag down off the line
// takes its file into another program, a drag along the line puts it in
// another place among the others, a double click opens it for editing. The parts here
// need no window: where the pictures hang (the geometry), when the line
// comes down and goes back (EdgeWatch, AwayWatch), and what hangs (Store,
// with its files). The window is the plugin's (LineHost, LineWindow).

// ---- the geometry, logical px ---------------------------------------------------

inline constexpr int kThumbWidth = 152; // a picture on the line is no larger
inline constexpr int kThumbHeight = 104;
inline constexpr int kThumbFloorWidth = 56; // a tiny picture's card is no smaller: something to take hold of
inline constexpr int kThumbFloorHeight = 40;
inline constexpr int kInset = 4; // the card's frame round the picture, at its widest (see Fit)
inline constexpr int kPitch = 184; // from one card's middle to the next, when there is room
inline constexpr int kSideMargin = 48; // the outermost cards' edges are no nearer the screen's
inline constexpr int kRopeTop = 10; // the rope at the screen's edges, below the top
inline constexpr int kCardBelowRope = 8; // the card's top under the rope, at its lowest (see Fit)
inline constexpr int kBelowCards = 44; // the shadow, and 已复制 under a card
inline constexpr int kThumbFile = 3; // the kept thumbnail's pixels per logical px: sharp up to 300%

// How the line looks ([Capture] LineStyle). 玻璃丝: a clear thread, a small
// flat clip, the pictures bare. 麻绳木夹: twine, a wooden clothes peg, a
// white border round each picture like a print's. What differs in where
// things are is here; how they are painted is the window's.
enum class Style { Glass, Twine };
struct Fit {
    int inset; // the card's frame round the picture
    int below; // the card's top under the rope
    int clipAbove; // how much of the clip is above the rope
    int clipWidth;
    int clipHeight; // 麻绳木夹: over the card's frame, it and its shadow short of the picture; 玻璃丝: a little over the picture
};
constexpr Fit fit(Style style)
{
    return style == Style::Glass ? Fit {0, 3, 5, 6, 14} : Fit {kInset, kCardBelowRope, 9, 12, 20};
}

// How far the rope hangs at its middle on a screen this wide.
double sag(double width);
// The rope's height at x: a parabola from edge to edge.
double ropeY(double x, double width);
// The window's height on a screen this wide: the lowest card, its shadow, 已复制.
int panelHeight(double width);
// The window's size on a monitor of this many pixels at this scale: as wide
// as the monitor and panelHeight tall, less or more the few pixels that make
// both a whole number of logical px. Qt draws a window in a buffer of its
// logical size times the scale; a window a pixel off that is stretched
// to fit and everything in it is soft (GitHub #510).
QSize windowPixels(QSize monitor, double scale);
// The cards' middles, left to right. Closer together than kPitch when they
// would not fit; never past the margins. `near`: the row about there, as
// far as the margins let it; none: about the screen's middle.
QList<double> centres(int count, double width, std::optional<double> near = std::nullopt);
// The card at `taken` was taken down while the line is down: where the
// others hang now. They keep to the places there were, and the next one
// comes to where the taken one hung, under the pointer that took it (the
// one before it when it was the last): one after another can be taken
// down without the row moving to the middle each time.
QList<double> centresWithout(const QList<double>& centres, int taken);
// A picture's size on the line in device pixels: fitted into the thumbnail
// box at this scale, never enlarged.
QSize thumbPixels(QSize picture, double dpr);
// Its card: the picture at that size (a tiny one's is no smaller than the
// floor) and the frame round it. Whole device pixels at this scale.
QSizeF cardSize(QSize picture, double dpr, Style style = Style::Twine);
// Where the card with its middle at `centre` hangs, in the window.
QRectF cardRect(double centre, double width, QSizeF card, Style style = Style::Twine);
// The thumbnail kept beside a picture's file: fitted into the box at kThumbFile.
QImage thumbnail(const QImage& picture);

// The picture at its own size while the pointer rests on its card (GitHub
// #596): where it goes on the screen, in physical pixels. A pixel of it is a
// pixel of the screen, as where it was taken; one larger than the room under
// its card (to the monitor's other three edges, less a margin) is fitted
// into that. Under the card and its caption, its middle under the card's,
// kept on the monitor. Null when it would be hardly larger than the card
// shows it already, or there is no room.
inline constexpr int kZoomBelowCard = 38; // under the card: its caption is between
inline constexpr int kZoomMargin = 20; // from the monitor's edges, the frame included
inline constexpr double kZoomWorth = 1.25; // times what the card shows, at least
QRect zoomRect(QSize picture, const QRect& card, const QRect& monitor, double scale);

// ---- when it comes down -----------------------------------------------------------

// The pointer rests at the screen's top edge. At the middle the line comes
// down; elsewhere a hanger shows first (HangerWatch). Not when it only passes (a tab or a title bar is being aimed at),
// not with a button down (something is being dragged there), and not after
// a click at the edge until the pointer has left it. With a key to hold
// ([Capture] LineKey), only while that key is down: the rest is counted
// from when both the key and the pointer are there, whichever came first.
class EdgeWatch {
public:
    static constexpr qint64 kRestMs = 250;
    struct Sample {
        QPoint pos; // physical
        bool button = false; // any mouse button down
        qint64 ms = 0;
        QRect band; // where resting counts on the monitor the pointer is on; null: nowhere now
        int still = 6; // how far the pointer may wander while it rests, physical px
        bool key = true; // the key that has to be held is down, or none has to be
        qint64 rest = kRestMs; // how long it has to rest here
    };
    static constexpr qint64 kSideRestMs = 350; // for the hanger: a close button aimed at is clicked before

    // True once: the pointer has rested long enough.
    bool feed(const Sample& sample);
    void reset();
    bool resting() const { return m_since >= 0; }

private:
    qint64 m_since = -1;
    QPoint m_anchor;
    bool m_clicked = false;
};

// The key held for the edge to bring the line down ([Capture] LineKey).
// Not Alt or Win: letting go of those opens a menu. Not a mouse button: one
// held while the pointer moves is a drag.
enum class Key { None, Ctrl, Shift };

// The band for EdgeWatch on a monitor: the middle third of its top edge.
// `open`: another monitor lies above, so the pointer does not stop at the
// edge and the band is a few pixels deep instead of the edge itself.
QRect restBand(const QRect& monitor, double scale, bool open);
// The same all along the edge, corners and all.
QRect edgeBand(const QRect& monitor, double scale, bool open);

// Off the middle of the edge are a maximized window's close button and a
// browser's tabs, and a line coming down there would be in the way of what
// is aimed at. So the pointer resting there brings only a small hanger,
// under the title bar, and the line comes down once the pointer goes on
// down to it. The mouse goes through it; left alone it goes away.
inline constexpr int kHangerSize = 40; // logical px
inline constexpr int kHangerTop = 48; // its top under the screen's: a title bar, a browser's row of tabs
inline constexpr int kHangerMargin = 8; // from the monitor's sides
// Where it goes for a pointer at `from`: under it (physical, on the screen).
QRect hangerRect(QPoint from, const QRect& monitor, double scale);

class HangerWatch {
public:
    static constexpr qint64 kOnMs = 120; // on it this long: one passing over it, from a tab to the page, is not
    static constexpr qint64 kAwayMs = 200;
    static constexpr qint64 kShownMs = 2500; // the pointer stays at the edge and wants nothing of it
    enum class Now { Stay, Down, Gone };

    // It shows at `hanger` for the pointer at `from`.
    void show(QPoint from, const QRect& hanger, const QRect& monitor, double scale, qint64 ms);
    // Down, Gone: it is over, and showing() no more.
    Now feed(QPoint pos, bool button, qint64 ms);
    bool showing() const { return !m_way.isNull(); }
    void reset() { m_way = {}; }

private:
    QRect m_target; // where the pointer is on it: a little round it, and the strip between it and the monitor's side
    QRect m_way; // from the edge down to it; null: it does not show
    qint64 m_shownAt = 0;
    qint64 m_onSince = -1;
    qint64 m_awaySince = -1;
};

// The line is down: it goes back once the pointer has been away from it for
// a moment, unless something holds it (a drag, a menu, a new picture being shown).
// The moment only forgives a slip past the cards' edge: the pointer that left
// on purpose should see the line go at once.
class AwayWatch {
public:
    static constexpr qint64 kAwayMs = 120;

    // Not before `untilMs`, wherever the pointer is.
    void holdUntil(qint64 untilMs) { m_holdUntil = std::max(m_holdUntil, untilMs); }
    // True once: time to go back up.
    bool feed(bool inside, bool busy, qint64 ms);
    void reset();

private:
    qint64 m_since = -1;
    qint64 m_holdUntil = 0;
};

// Where the pointer is "at the line" for AwayWatch: by the cards (physical,
// on the screen), this near them, and anywhere above them up to the top of
// the monitor. Nothing hangs: where the hint is.
inline constexpr int kReach = 28; // logical px
QRect reachZone(const std::vector<QRect>& cards, const QRect& monitor, double scale);

// The edge brought the line down with the pointer at `from`, which may be
// well aside of what hangs: the band is a third of the screen, one picture a
// tenth of it. `zone` (reachZone) widened to there and kReach past it: the
// pointer resting where it called the line, and every place on its way to
// the cards, is at the line. Without it the line went back up at once and
// came down again, for as long as the pointer rested there (GitHub #620).
QRect approachZone(QPoint from, const QRect& zone, double scale);

// The pointer is at the line, though not by what hangs now: a card was
// taken down under it and the cards left hang elsewhere (taken() with
// reachZone as it was), or the edge brought the line down from aside of
// them (taken() with approachZone). It still counts while it stays in that
// place, until it comes to the cards or leaves the place.
class TakenWatch {
public:
    void taken(const QRect& place) { m_was = place; }
    // Whether the pointer is at the line, `zone` being reachZone() now.
    bool at(QPoint pointer, const QRect& zone);
    void reset() { m_was = {}; }

private:
    QRect m_was;
};

// ---- a card held and moved --------------------------------------------------------

// A card held with the button down and moved, as a tab of a browser is:
// along the rope it changes places with the others, pulled down off the rope
// its file goes with the pointer into another program. Down from the first
// (the way to a chat or a folder, which are below) is out at once; along,
// it is out once the pointer is this far under where it took hold.
enum class Pull { None, Along, Out };
inline constexpr int kPullStart = 6; // logical px: less is a click with a trembling hand
inline constexpr int kPullOut = 48;
// `cards`: how many hang (one alone has no other place). `along`: it is
// being moved along the rope already.
Pull pull(QPoint pressed, QPoint now, double scale, int cards, bool along);
// The place among `centres` that a card held with its middle at x takes: the nearest.
int slotAt(const QList<double>& centres, double x);

// ---- what hangs -------------------------------------------------------------------

struct Item {
    quint64 id = 0;
    QString file; // the picture, a PNG with a name fit to hand to another program
    QString thumb; // its thumbnail
    QString project; // its annotations to edit again; empty: none
    QSize size; // the picture's pixels
    qint64 createdMs = 0;
    bool kept = false; // 固定: a new picture does not push it off
};

// Staged targets for replacing an existing card's picture in place: `file` is
// the card's existing PNG path (written atomically via QSaveFile), while
// `thumb` (and `project` when non-empty) are fresh filenames so readers never
// contend on the old files and LineWindow immediately invalidates its cache.
struct Replacement {
    quint64 id = 0;
    QString file;
    QString thumb;
    QString project;
    QSize size;
};

// The pictures on the line and their files, in one folder of the plugin's
// data, in the order they hang: a new one at the right, one that is kept
// (固定) put after the others kept, at the left, and any of them where the
// user moved it to (move()). What gives way to a new picture is the oldest
// that is not kept, wherever it hangs. The list is kept in index.json there; a file the list does not name
// is never touched, and only plain files directly in the folder are deleted.
class Store {
public:
    static constexpr int kMaxKept = 12;

    explicit Store(QString folder);

    const QString& folder() const { return m_folder; }
    // What index.json names, less what is no longer there. False: another
    // program holds it (HeldFile.h), and the line can be neither shown nor
    // changed; to be asked again.
    bool load();
    // Left to right.
    const QList<Item>& items() const { return m_items; }
    int count() const { return int(m_items.size()); }
    const Item* find(quint64 id) const;

    // A new picture's item with the names of its files, which the caller
    // writes (off the GUI thread) before add(). Nothing is on the line yet.
    Item reserve(QSize size, bool project, qint64 nowMs);
    // On the line. Returns what it pushed off (their files are gone).
    QList<Item> add(const Item& item);
    // A reserved item that was not added after all: its files, if written.
    void discard(const Item& item);
    // Stages fresh thumbnail/project filenames for an in-place update of `id`.
    // Nullopt when `id` is not on the line or `size` is empty.
    std::optional<Replacement> prepareReplace(quint64 id, QSize size, bool project);
    // Commits a staged replacement, keeping id, order, kept state and creation
    // time, and removes the obsolete thumbnail/project files. False when `id`
    // disappeared meanwhile.
    bool applyReplace(const Replacement& replacement);
    // Cleans up staged thumbnail/project files after a failed or raced replace,
    // never touching the card's existing PNG or active files.
    void discardReplace(const Replacement& replacement);
    bool remove(quint64 id);
    // False: not there, or too many are kept already.
    bool setKept(quint64 id, bool kept);
    // To the place `index` from the left (0: the first). False: not there, or there already.
    bool move(quint64 id, int index);
    // How many hang besides the kept ones. Returns what no longer fits.
    QList<Item> setLimit(int limit);
    int limit() const { return m_limit; }
    // All of them, or all but the kept ones.
    void clear(bool keptToo);

private:
    QList<Item> prune();
    void removeFiles(const Item& item) const;
    bool removeOwn(const QString& path) const;
    void save() const;

    QString m_folder;
    bool m_held = false; // see load()
    QList<Item> m_items; // left to right
    QStringList m_reserved; // the pictures being written: their names are taken
    quint64 m_next = 1;
    int m_limit = 12;
};

} // namespace ws::capture::line
