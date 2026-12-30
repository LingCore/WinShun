#pragma once

#include "SmartRedact.h"

#include <QColor>
#include <QFont>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <cstdlib>

class QPainter;

// Screenshot translation in place (GitHub #191): from the lines the reader
// found to the blocks a translator gets (a paragraph the screen wrapped is one
// block, a label or a list item one each), and from their translations to a
// structured layout that renders crisp vector text at any zoom — seamless
// colour matching on flat UI grounds, automatic frosted-glass rounded cards on
// photos, gradients, comics and games — plus exact selectable text lines so
// PinWindow never has to re-OCR its own translation.
namespace ws::capture {

struct TextBlock {
    QRect box; // image px: the lines' boxes together
    QString text; // the lines as one, wrapped words together again (Geometry: ocrGlue)
    double lineHeight = 0; // of one line's box, the mean
    int lines = 0;
    bool level = true; // false: a turned line, on its own, not drawn over
    friend bool operator==(const TextBlock&, const TextBlock&) = default;
};

// The lines as blocks, top to bottom. Adjacent inline pieces on the same row
// are joined first; a line then continues into the next when heights match,
// alignment holds (left edge, first-line indent, or centred multi-line), the
// line reached its right edge, and the words do not say otherwise (ocrGoesOn).
// Columns side by side are kept apart.
QList<TextBlock> ocrBlocks(const QList<RedactLine>& lines);

// A contiguous range in OCR order. On a line count mismatch, retry in
// smaller groups once, with a fixed upper bound on extra service calls.
struct TranslationBatch {
    qsizetype first = 0;
    qsizetype count = 0;
    QString text;
    bool retried = false;
    QList<TranslationBatch> retry(const QList<TextBlock>& blocks) const;
};
QList<TranslationBatch> translationBatches(const QList<TextBlock>& blocks);

// The ground under a block's words and the colour of the words themselves.
struct BlockColors {
    QColor paper;
    QColor ink;
};
BlockColors blockColors(const QImage& image, const QRect& box);

// Full backdrop analysis: whether the area around the words is a flat UI
// surface (seamless solid cover) or a complex/textured background such as a
// photo, gradient, video or comic (frosted-glass card with high-contrast text).
struct BackdropInfo {
    BlockColors colors;
    bool complex = false;
    bool dark = false;
};
BackdropInfo analyzeBackdrop(const QImage& image, const QRect& box);

// How thick the words' strokes are for their size: the middle one of the runs
// of ink along the rows of the box (their smoothed ends counted for what they
// cover), over the line's height. Measured on Segoe UI and Microsoft YaHei UI
// from 14 to 48 px: regular 0.053 to 0.064, bold 0.100 to 0.126; kBoldStroke
// is nearer the bold, for a font heavier than those to stay regular (CJK in a
// font that has none, made bold by the fallback, measures 0.08 and stays
// regular too). 0 when too little stands out to tell.
double strokeWeight(const QImage& image, const QRect& box, const BlockColors& colors, double lineHeight);
inline constexpr double kBoldStroke = 0.085;
// Light words on a dark ground bloom: a browser's regular white on a blue
// button or a dark bar measured 0.077 to 0.080 on a real screen (its dark
// regular 0.061, its bold heading 0.146), so they are bold from here.
inline constexpr double kBoldStrokeLight = 0.105;
// The words in the box are bold, by strokeWeight and the mark for their kind.
bool boldWords(const QImage& image, const QRect& box, const BlockColors& colors, double lineHeight);

// The ground free of anything else left and right of the box, on its middle
// rows, in px: up to what is not the paper's colour (a button's edge, an
// icon). -1 for a side where the ground runs to the picture's edge.
struct Margins {
    int left = -1;
    int right = -1;
    // The words sit in the middle of something: both sides end, about as far away.
    bool centred() const { return left >= 4 && right >= 4 && std::abs(left - right) <= std::max(3, std::max(left, right) / 8); }
};
Margins blockMargins(const QImage& image, const QRect& box, const QColor& paper);

// One translated (or pending) block laid out in image coordinates.
struct TranslatedBlock {
    QRect box; // original OCR box (image px)
    QRect cover; // backdrop cover / frosted card rect (image px)
    QRect drawArea; // text layout rect (image px)
    QString original; // source OCR text
    QString translated; // full translated text, or a provisional prefix while pending
    QString display; // text actually painted (may be elided when single-line overflows)
    QColor paper; // solid cover colour or frosted glass tint
    QColor ink; // text colour
    double lineHeight = 0;
    int fontPx = 12; // font pixel size at 1x image scale
    int flags = 0; // Qt alignment + optional Qt::TextWordWrap
    bool frosted = false; // true: blurred translucent rounded card over complex background
    bool darkCard = false; // for frosted cards: dark glass vs light glass
    bool bold = false;
    bool wraps = false;
    bool truncated = false; // true when elided or vertically clipped (hover tooltip shows all)
    bool pending = false; // previews paint but cannot be selected as finished translations
    QImage blurred; // tiny 1/6-scale pre-blurred patch for frosted cards (~1 KB; 0 per-frame copy/scale)
    friend bool operator==(const TranslatedBlock&, const TranslatedBlock&) = default;
};

// Complete vector layout of an in-place translated picture.
struct TranslatedLayout {
    QSize imageSize;
    QString fontFamily;
    QList<TranslatedBlock> blocks;

    bool isEmpty() const { return blocks.isEmpty(); }
    bool hasPending() const;
    QString allTranslatedText() const;
    // Exact selectable lines built directly from the laid-out translated text
    // so PinWindow supports instant drag-to-select without re-running OCR.
    QList<RedactLine> selectableLines() const;
    // Index of the block under `imagePoint` (image px), or -1.
    int blockAt(QPointF imagePoint) const;
};

// Skeleton layout right after OCR finishes (all level blocks marked pending).
TranslatedLayout buildPendingLayout(const QImage& source, const QList<TextBlock>& blocks, const QFont& family);

// Builds the structured layout for `blocks` and `translations`. When `pending`
// is provided, pending blocks show a skeleton until their first preview.
TranslatedLayout buildTranslatedLayout(const QImage& source, const QList<TextBlock>& blocks,
    const QStringList& translations, const QFont& family, const QList<bool>& pending = {});

// Paints `layout` over `source` (already drawn onto `painter` at `origin` with
// scale `zoom`) using crisp vector text at `fontPx * zoom`. `clipRect` is in
// painter coordinates; `hoveredBlock` highlights that block subtly;
// `shimmerPhase` in [0, 1] animates pending skeleton blocks.
void paintTranslatedLayout(QPainter& painter, const QImage& source, const TranslatedLayout& layout, double zoom,
    QPointF origin, const QRectF& clipRect, int hoveredBlock = -1, const QColor& accent = QColor(0x0F, 0x6C, 0xBD),
    double shimmerPhase = 0.0);

// Renders `layout` over `source` at 1x into a standalone RGB32 image (for copy,
// save, PinKeep persistence, and tests).
QImage renderTranslatedLayout(const QImage& source, const TranslatedLayout& layout);

// `image` with each block's words covered and `translations[i]` set in their
// place in `font`'s family. Convenience wrapper over buildTranslatedLayout +
// renderTranslatedLayout. Fewer or more translations than blocks: null image.
QImage translatedPicture(const QImage& image, const QList<TextBlock>& blocks, const QStringList& translations, const QFont& font);

} // namespace ws::capture
