#pragma once

#include <QImage>
#include <QSize>
#include <QString>
#include <QtGlobal>

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <vector>

// The long screenshot's stitching: frames of one region of the screen, taken while what is in it scrolls,
// laid one under the other where they overlap. Plain C++ on pictures, no
// windows, so the tests feed it frames directly.
//
// Only two frames next to each other are compared: how many rows the
// content moved up (dy). Each row is cut into 16 segments; a segment with
// some edge in it is compared by its luminance, within a tolerance, since
// programs draw the same text again a little differently (WinUI never gives
// two equal rows after a scroll; stage 6 probe). Candidate shifts come from
// segments of about the same brightness and texture, each candidate is
// checked segment by segment, and the one where the most of the compared
// segments agree wins (score >= 0.6 and >= 24 agreeing segments; or, when a
// picture faded in where the frames overlap, a clear winner: >= 0.35, >= 160
// segments, twice any other shift). Rows at the top and the bottom that stay
// where they are (sticky bars) and segment columns that stay (side bars)
// take no part; a strip on the right (Options::ignoreRight, an overlay
// scroll bar) neither. Newer frames are drawn over older ones (a picture
// that loaded late is in the result) but for the top sixth of each frame,
// where a bar that sticks only once the page scrolls would be. Upward
// growth protects the bottom sixth of the scrolling content instead.
namespace ws::capture {

class ScrollStitcher {
public:
    enum class State {
        Waiting, // no frame yet, or the first
        Appended, // new rows were added at either end
        Unchanged, // nothing moved
        Behind, // moved inside the part already captured: nothing new
        Lost, // no overlap with the frame before
        Full, // at the limit: nothing more is added
    };
    struct Limits {
        int maxHeight = 1 << 20; // the annotation document's maximum side
        qint64 maxPixels = (qint64(1) << 29) - 1; // a single 32-bit bitmap under 2 GiB
        qint64 memoryPixels = 60'000'000; // above this, back new blocks and the final image with files
    };
    struct Options {
        int ignoreRight = 0; // px on the right left out of the comparing (still in the picture)
        // Content scrolled sideways (feedback 2026-11-16): each frame goes in
        // turned (rows and columns swapped, transposed()) and the result and
        // the preview come out turned back, so the stitching is the same.
        // All the rest speaks of the frames as stitched: "rows" and "height"
        // are columns and width, top and bottom the left and the right, and
        // ignoreRight a strip at the bottom (an overlay scroll bar there).
        bool horizontal = false;
    };
    struct Step {
        State state = State::Waiting;
        int dy = 0; // rows the content moved up since the frame before (negative: down)
        double score = 0; // agreeing / compared segments at dy
        int votes = 0; // agreeing segments at dy
        bool predicted = false; // dy was the caller's guess: nothing fitted
        int top = 0; // the fixed bands known after this step
        int bottom = 0;
        int height = 0; // the result's height after this step
    };

    explicit ScrollStitcher(QSize frame, Limits limits = {}, Options options = {});
    ~ScrollStitcher();

    ScrollStitcher(const ScrollStitcher&) = delete;
    ScrollStitcher& operator=(const ScrollStitcher&) = delete;

    // A region-sized frame (opaque, 32 bits a pixel). `expectDy`: where the
    // caller thinks the content went (what it scrolled by); of shifts that
    // fit equally well (a page that repeats itself) the nearest wins, else
    // the nearest to the last shift. `guess`: when no shift fits, take
    // `expectDy` anyway; the result is then only partly right (partial()).
    Step add(const QImage& frame, std::optional<int> expectDy = std::nullopt, bool guess = false);

    QSize frameSize() const { return m_size; } // as stitched: turned when horizontal
    int height() const; // the result's height now (0 before the first frame)
    int frames() const { return m_frames; }
    bool partial() const { return m_partial; }
    bool full() const { return m_full; }
    int fixedTop() const { return m_top; }
    int fixedBottom() const { return m_bottom; }
    // Stationary sides kept once in the output (top/bottom when sideways).
    int activeFixedLeft() const;
    int activeFixedRight() const;
    // The topmost frame's header + the content + the bottommost frame's
    // footer, Format_RGB32. Either end can grow from the initial viewport.
    QImage result() const;
    // The end most recently extended, scaled to `box`'s width (horizontal: its height).
    QImage preview(QSize box) const;
    // That end is the result's start (grown upwards, or to the left).
    bool previewAtStart() const { return m_previewTop; }
    // 截到这里, for a page scrolled too far and back: the rows of that end
    // past the frame last stitched, what the region shows now. 0 when that
    // frame is at the end, or where it is not known (lost, at the limit).
    int pastView() const;
    // Those rows go: the result ends (or starts) with that frame as it is,
    // its footer (header) included. Scrolled on, it grows again from there.
    // The rows taken off.
    int cutAtView();
    // Gives the memory back (the result was taken); add() starts over.
    void release();
    // Rows at the frame's top that a window of ours stood over after the
    // first frame (the long screenshot's panel inside the region; GitHub
    // #519, where the system drew it black in the frames): while the result
    // starts where the first frame did, those rows are the first frame's.
    // Up to a quarter of the frame; 0, none.
    void setCoveredTop(int rows);

    struct Analysis;

private:
    struct Match;
    struct RowSig {
        std::array<uint8_t, 16> mean {};
        std::array<uint8_t, 16> act {};
    };
    struct RelocHit {
        int offset = 0;
        double score = 0;
        int votes = 0;
    };

    uint32_t* row(int y); // the canvas row, its block made when first needed
    const uint32_t* row(int y) const;
    const uint32_t* canvasRow(int y) const; // row() above m_farFrom, m_far below
    bool write(const QImage& frame, int offset, int from, int to); // false: at the limit
    void writeSigs(const Analysis& frame, int offset, int from, int to);
    Match match(const Analysis& a, const Analysis& b, std::optional<int> expectDy);
    std::optional<RelocHit> relocalize(const Analysis& b) const;
    bool bounced(const Analysis& end, const Analysis& now, int gone, bool top = false) const;
    int limitHeight() const;
    const uint32_t* resultRow(int y) const; // content coordinate, with the original uncovered header
    std::vector<uint32_t> fixedColumnBackground(int leftFix, int rightFix) const;
    void copyResultRow(int y, uint32_t* dst, int leftFix, int rightFix, const std::vector<uint32_t>& bg) const;
    void updateFixedColumns(const Analysis& a, const Analysis& b, int dy, int zoneFrom, int zoneTo);
    QImage strip(QSize box) const; // preview() as stitched

    QSize m_size;
    Limits m_limits;
    Options m_options;
    // Signed content coordinates, so scrolling above the first viewport
    // allocates blocks at the front without moving any captured pixels.
    std::deque<QImage> m_blocks;
    qint64 m_memoryPixels = 0;
    bool m_storageFailed = false;
    int m_firstBlock = 0;
    // Compact per-row segment signatures across the stitched canvas for instant
    // whole-canvas re-localization when fast scrolling loses lock with m_prev.
    std::deque<RowSig> m_sigs;
    int m_sigStart = 0;
    // Keyframe anchor: small continuous scroll steps match directly against
    // m_anchor to prevent cumulative subpixel drift and shrug off transient
    // mid-scroll frame glitches; m_prev always tracks the newest matched frame.
    std::shared_ptr<const Analysis> m_anchor;
    int m_anchorOffset = 0;
    std::shared_ptr<const Analysis> m_prev;
    int m_prevOffset = 0;
    std::shared_ptr<const Analysis> m_nearAnalysis;
    std::shared_ptr<const Analysis> m_farAnalysis;
    int m_nearOffset = 0; // topmost row of the result, possibly negative
    bool m_previewTop = false;
    QImage m_firstTop; // the first frame's top quarter (setCoveredTop)
    int m_coveredTop = 0;
    QImage m_far; // the frame that went farthest: the result's end comes from it
    int m_farOffset = 0;
    int m_farRows = 0; // of m_far's rows, those in the result (fewer at the limit)
    int m_farFrom = 0; // m_far's first row in the result; the canvas has the rows above
    int m_top = 0;
    int m_bottom = 0;
    int m_topCandidate = 0;
    int m_topStable = 0;
    int m_topTravel = 0;
    int m_bottomCandidate = 0;
    int m_bottomStable = 0;
    int m_bottomTravel = 0;
    bool m_bandsKnown = false;
    std::array<char, 16> m_fixedCols {};
    bool m_fixedColsKnown = false;
    // Pixel-exact edge-contiguous bands parallel to the scroll axis that never
    // move (sidebars when scrolling vertically; fixed headers/footers above or
    // below a horizontally scrolling table). Kept intact once from the start
    // viewport and cleanly extended with their background so they never smear.
    int m_fixedLeftPx = 0;
    int m_fixedRightPx = 0;
    int m_fixedLeftCap = -1;
    int m_fixedRightCap = -1;
    int m_fixedLeftTravel = 0;
    int m_fixedRightTravel = 0;
    bool m_fixedRightIgnoredMoved = false;
    int m_velocity = 0; // the last dy that moved
    int m_lost = 0; // frames lost in a row
    int m_frames = 0;
    bool m_partial = false;
    bool m_full = false;
};

QString stateName(ScrollStitcher::State state);
// Rows and columns swapped (32 bits a pixel; others converted to Format_RGB32 first).
QImage transposed(const QImage& image);

} // namespace ws::capture
