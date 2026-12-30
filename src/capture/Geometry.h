#pragma once

#include "LineWeight.h"

#include <QColor>
#include <QDateTime>
#include <QImage>
#include <QPoint>
#include <QRect>
#include <QRgb>
#include <QSize>
#include <QString>

#include <functional>
#include <array>
#include <vector>

// The computations of the screen capture that need no window, no screen and
// no Windows API: how Qt really scales a window, the selection and its
// handles, where the toolbar, the size label and the magnifier go, which
// window or control is under the mouse, the file name. Everything here is in
// physical pixels unless a name says otherwise. Rectangles are QRect: x, y, width, height, the right and bottom pixels
// included (right() = x + width - 1).
namespace ws::capture {

// Qt keeps a window's size in whole logical pixels and its buffer is that
// size times the device pixel ratio, rounded: at 150% a 2560 px monitor is
// 1707 logical, a buffer of 2561 px, and the scene is stretched onto it at
// 2561 / 1707, not 1.5. A frozen picture shown "physical / DPR" lands one
// pixel off at the right and bottom (stage 0, capture-probe-qt). This is the
// scale Qt uses: buffer pixels per logical pixel.
double bufferScale(int logicalSize, double dpr);
// The logical length that covers `physical` buffer pixels of such a window.
double toLogical(double physical, int logicalSize, double dpr);
// The native size of a window over `physical` pixels whose buffer is exactly
// its size: Qt takes the native size to whole logical pixels and the buffer
// back from them (2560 px at 150 %: 1707 logical, a buffer of 2561). The
// overlay presents by copy, which stretches a buffer of another size onto
// the window, and the frozen picture with it (GitHub #510). Never smaller
// than `physical` and less than a logical pixel larger (one pixel at 150 %);
// the pixels past `physical` are for a window region to cut off.
QSize wholeBufferSize(QSize physical, double dpr);
// The pixel under a mouse position Qt gave in logical units: Qt divided the
// native position by the window's DPR, so multiplying gives it back.
int toPhysical(double logical, double dpr);

// The rectangle spanned by two pixels, both inside it.
QRect spanRect(QPoint a, QPoint b);
// `r` moved (not resized) into `bounds`; shrunk to fit when larger.
QRect moveInto(QRect r, const QRect& bounds);

// What a press on or near the selection takes hold of.
enum class Handle { None, Move, Left, Top, Right, Bottom, TopLeft, TopRight, BottomLeft, BottomRight };
// The handle within `reach` pixels of `p` (corners before edges), Move inside
// the selection, None elsewhere.
Handle handleAt(const QRect& selection, QPoint p, int reach);
// The selection `start` with `handle` dragged by `delta`, kept in `bounds`.
// Edges dragged past the opposite edge swap with it; never under 1x1.
QRect dragHandle(const QRect& start, Handle handle, QPoint delta, const QRect& bounds);
// The handle that a click at `p` outside the selection takes hold of: the
// corner or edge on its side (above and to the left: TopLeft; only above:
// Top). None for a point in the selection.
Handle handleTowards(const QRect& selection, QPoint p);
// The arrow keys: the selection moves one pixel (dx, dy in -1..1); with
// `resize` (Shift) its right edge moves by dx and its bottom edge by dy
// instead, never under 1x1. Kept in `bounds`.
QRect nudge(const QRect& r, int dx, int dy, bool resize, const QRect& bounds);
// All four edges of `r` grown out by `delta` pixels (or brought in when
// negative), kept in `bounds` and never under 1x1 (#763). With `ratio` locked,
// the shape is kept around `r`'s middle; without one, each side expands or
// shrinks evenly and stops at `bounds` on its own.
QRect expandRect(const QRect& r, int delta, QSize ratio, const QRect& bounds);
// `start` with `handle` dragged by `delta` symmetrically about `start`'s
// middle (Alt + handle drag, #763): an edge moves both sides along its axis,
// a corner moves all four; with `ratio` set, the shape is kept around the
// middle. Kept in `bounds`, never under 1x1.
QRect dragHandleSymmetric(const QRect& start, Handle handle, QPoint delta, QSize ratio, const QRect& bounds);

// ---- a selection of a size typed in or chosen (GitHub #308) -----------------

// The size nearest `size` with the shape `ratio` (width : height): the side
// along `lead` is kept and the other follows it; both shrink together where
// that passes `most`. Never under 1x1. `size` itself when `ratio` is empty.
QSize ratioSize(QSize size, QSize ratio, Qt::Orientation lead, QSize most);
// `r` given `size`: its top left stays where there is room, else it moves in
// from the edge of `bounds`; no larger than `bounds`, never under 1x1.
QRect resized(const QRect& r, QSize size, const QRect& bounds);
// A selection of `size` with `centre` in its middle, kept in `bounds`.
QRect sizedAround(QPoint centre, QSize size, const QRect& bounds);
// What dragHandle gave (`dragged`, from `start` by `handle`), made the shape
// `ratio`: a corner keeps the one opposite it and the side dragged further
// leads; an edge leads and the other side grows evenly about its middle.
// Kept in `bounds`. `dragged` itself for Move, None and an empty ratio.
QRect keepRatio(const QRect& dragged, const QRect& start, Handle handle, QSize ratio, const QRect& bounds);
// The selection grown out to take in the pixel `p` beside it (a click outside
// it): the edges on that side move there, as if handleTowards() had been
// dragged, the shape `ratio` kept when there is one. Unchanged for a point in it.
QRect grownTo(const QRect& selection, QPoint p, QSize ratio, const QRect& bounds);
// A selection drawn from `from` to `to` (as spanRect) of the shape `ratio`:
// `from` is a corner of it and it lies towards `to`. Kept in `bounds`.
QRect spanRatio(QPoint from, QPoint to, QSize ratio, const QRect& bounds);
// The arrow keys with Shift (nudge's resize) on a selection of the shape
// `ratio`: the side asked for changes a pixel and the other follows.
QRect nudgeRatio(const QRect& r, int dx, int dy, QSize ratio, const QRect& bounds);

// The cursor shape (Qt::CursorShape) for a handle.
int cursorFor(Handle handle);

// The toolbar's place: under the selection, its right edges aligned; above
// it where there is no room below; inside its bottom when neither fits.
// Always in `screen`.
struct ToolbarPlace {
    enum Where { Below, Above, Inside };
    QPoint topLeft;
    Where where = Below;
};
ToolbarPlace placeToolbar(const QRect& selection, QSize bar, const QRect& screen, int gap);
// The part of `screen` left free by a taskbar `bar` docked along one of its
// edges (both in the screen's own coordinates). Fallback when a taskbar window
// stays above the capture overlay (GitHub #834); returns `screen` otherwise.
QRect subtractTaskbar(const QRect& screen, const QRect& bar);
// The long screenshot's panel: as the toolbar, but inside the selection's
// top when neither below nor above fits (a selection that fills the
// screen). There it covers the window's own bars and what is captured
// already as the page scrolls down, never the lines coming in; and the
// stitch takes the top quarter of the frame from the first frame only,
// taken before the panel shows (GitHub #519).
QPoint placeLongCapturePanel(const QRect& selection, QSize panel, const QRect& screen, int gap);
// Long capture's four click-through strips: outside the selection where
// there is room, inside the screen edge when the selection touches it.
std::array<QRect, 4> longCaptureBorder(const QRect& selection, const QRect& screen, int thickness);
// The size label: over the selection's top left corner. Where the screen's
// edge or `avoid` (the toolbar) is in the way it stays outside the
// selection, so that what is picked there can still be drawn on (GitHub
// #540): under that corner, else beside it on the left, else on the right.
// Inside the selection's top only when none of those has room (a selection
// that fills the screen).
QPoint placeSizeLabel(const QRect& selection, QSize label, const QRect& screen, int gap, const QRect& avoid = {});
// The magnifier: right of and below the cursor, flipped to the other side
// where the screen ends.
QPoint placeMagnifier(QPoint cursor, QSize box, const QRect& screen, int offset);

// What can be picked under the mouse, smallest first: the controls (child
// windows) of the topmost window there that contain the point, by size,
// then that window, then the whole screen. `windows` are the top-level
// windows from the top of the Z order down; `children(i)` lists window i's
// child windows (asked for only when the point is in window i). All rects
// in the screen's own coordinates; each is cut to the screen, and one equal
// to the previous is left out.
std::vector<QRect> hitChain(const std::vector<QRect>& windows, const std::function<std::vector<QRect>(std::size_t)>& children,
    QPoint p, const QRect& screen);

// "WinShun_20261019_143005.png" (or expanded from `nameFormat`, #778), or with
// _1, _2 … while `taken` says the name is in use.
QString screenshotFileName(const QDateTime& when, const std::function<bool(const QString&)>& taken,
    const QString& nameFormat = {}, QSize imageSize = {}, const QString& sourceApp = {});
// "#1E90FF"
QString colorHex(QRgb color);

// ---- pins (PinWindow): a picture left on the screen ---------------------------

// The zoom steps the wheel and +/- go through (1.0 among them, so 100% is
// always reached exactly): 5% apart up to 60%, 10% to 300%, 20% to 600%, 50%
// to 800% - a notch never changes the size by much over a tenth, and every
// whole multiple (3x, 4x, 5x, 6x, 8x) is a step.
const std::vector<double>& zoomSteps();
// The step `steps` notches from `zoom` (positive: larger), no further than
// `maxZoom`; at the bottom, `minZoom` when a pin is shown fitted under the
// smallest step. A zoom between two steps goes to the next one that way.
double nextZoom(double zoom, int steps, double maxZoom = 8.0, double minZoom = 0.0);
// How far a picture of `image` pixels may be zoomed without its window
// passing `budgetPixels` (a 2560x1600 pin at 800% would be 1 GB of window):
// at most 8, never under 1.
double maxZoom(QSize image, qint64 budgetPixels);
// The picture's size on the screen at `zoom`: exactly `image` at 1.0, never
// under 1x1.
QSize zoomedSize(QSize image, double zoom);
// The zoom that shows all of `image` within 90% of `room`, never above 1.
// A picture larger than the screen keeps its own pixels and is shown smaller:
// scaling its pixels down instead loses the detail a zoom would show.
double fitZoom(QSize image, QSize room);
// 90% of `room`, at least 1x1: the viewport cap of a fitted pin.
QSize pinRoomSize(QSize room);
// Whether fitting all of `image` into `room` would shrink it below half size
// while its shorter side fits at least twice as large (a vertical or
// horizontal long screenshot). Such a picture opens readable at its shorter
// side's fit inside a scrollable viewport instead of a thin unreadable strip.
bool isLongPicture(QSize image, QSize room);
// The starting zoom of a fitted pin: short-side fit for a long picture,
// whole-image fitZoom for everything else.
double pinInitialZoom(QSize image, QSize room);
// Where a picture of `image` pixels with its top left at `origin` goes when
// it is shown at `zoom` instead of 100%: its pixel at `anchor` stays there
// (zoomAbout), then it moves in from any edge of `work` it hangs over.
QPoint fitOrigin(QPoint origin, QSize image, double zoom, QPoint anchor, const QRect& work);
// Where the picture's top left goes when its zoom changes from `oldZoom` to
// `newZoom` with the cursor at `cursor` (all physical, virtual desktop): the
// picture's pixel under the cursor stays under it. Whole pixels.
QPoint zoomAbout(QPoint origin, QPoint cursor, double oldZoom, double newZoom);
// The opacity `steps` tenths from `opacity`, from 0.1 to 1.
double nextOpacity(double opacity, int steps);

// What surrounds a pin's picture, in physical pixels at a monitor's DPI
// scale: a 1 logical pixel border and a soft shadow of 8 logical pixels with
// a light glow in its inner part, so that it shows on dark and on light.
// Its window is the picture with both around it; the picture keeps its
// physical size on every monitor, only these follow the DPI. Not `framed`
// (边框和阴影 turned off for a pin): neither, the window is the picture.
struct PinFrame {
    struct Corners {
        double tl = 0;
        double tr = 0;
        double bl = 0;
        double br = 0;
        bool any() const { return tl > 0 || tr > 0 || bl > 0 || br > 0; }
    };

    int border = 1;
    int shadow = 8;
    int margin() const { return border + shadow; }
    void paintShadow(QImage& canvas, const Corners& corners = {}) const; // outside the bordered picture, into its premultiplied DIB
    void paintBorder(QImage& canvas, const Corners& corners, const QColor& color) const; // rounded border ring over the shadow
};
PinFrame pinFrame(double dpr, bool framed = true);
// Whether a pin lets the mouse through (WS_EX_TRANSPARENT) right now. A pin
// set to 鼠标穿透 takes the mouse back while Ctrl is held with the cursor over
// it (#59: the tray was the only way back), and keeps it while it is being
// dragged or its menu is up (`busy`), whatever Ctrl does meanwhile.
bool pinLetsMouseThrough(bool clickThrough, bool ctrlDown, bool cursorOver, bool busy);
// The pin's window for a picture shown at `picture` (physical, virtual desktop).
QRect pinWindowRect(const QRect& picture, const PinFrame& frame);

// ---- recognising text (OCR) ------------------------------------------------

// How much larger to make a picture before reading it: text captured at
// 100% or 125% is small for the text finder (a simulated 100% capture read
// "Ctrl" as "Ctr1" and found stray glyphs; twice the size read it as at
// 150%). Up to 2x, no wider than `maxWidth` (PaddleOcr shrinks wider ones
// back); 1 when that gains under a quarter.
double ocrUpscale(QSize image, double dpr, int maxWidth = 2000);
// The words read as one line for a search box or a web search: runs of
// whitespace (the line breaks) become one space, trimmed, cut at `most`
// characters; empty when there are no words.
QString ocrOneLine(const QString& text, int most = 256);
// The words read as paragraphs for a translator (GitHub #191). The reader
// gives a line per line on the screen, and a sentence cut in two there is
// translated as two halves. A line of running text that reached the right
// edge (four fifths of the widest line and kRunningColumns columns at least,
// a CJK character two) and does not end its sentence goes on in the next one,
// unless that one starts a list item: with a space between, none between two
// CJK characters, and a word hyphenated at the break whole again. The other
// line breaks stay, empty lines go; cut at `most` characters.
QString ocrParagraphs(const QString& text, int most);
// What the words say about it (both lines trimmed, not empty): false when
// `line` ends its sentence or `next` starts a list item.
bool ocrGoesOn(const QString& line, const QString& next);
// `next` on the end of `text`, as one sentence: a space between, none between
// two CJK characters, a word hyphenated at the break whole again.
void ocrGlue(QString& text, const QString& next);
// 合并换行: every line that goes on (ocrGoesOn) joined to the next (ocrGlue),
// whatever its width; an empty line still parts two paragraphs.
QString ocrMergeLines(const QString& text);
inline constexpr int kRunningColumns = 24;

// A window of `box` beside `anchor`: right of it, else left, else under,
// else over, else inside the area's middle; always in `area`.
QPoint placeBeside(const QRect& anchor, QSize box, const QRect& area, int gap);
// A window of `box` with its point `corner` on `anchor`'s top left corner; always in `area`.
QPoint placeOver(const QRect& anchor, QSize box, QPoint corner, const QRect& area);

// ---- the Start menu (it is not among the windows EnumWindows lists) ---------

// Where a flyout was: the part of `area` where `before` (with it) differs
// from `after` (the same monitor once it closed; same size, Format_RGB32,
// `area` in their pixels). The longest runs of columns and rows in which at
// least `density` of the pixels changed by more than `threshold` in some
// channel, without the shadow round it. Null when nothing changed that much.
QRect changedRegion(const QImage& before, const QImage& after, const QRect& area, int threshold, double density);

} // namespace ws::capture
