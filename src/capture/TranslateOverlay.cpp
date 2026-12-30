#include "TranslateOverlay.h"

#include "Geometry.h"

#include <QFontMetrics>
#include <QLineF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace ws::capture {

namespace {

struct Line {
    QRectF box;
    double height = 0;
    QString text;
    bool level = true;
};

struct Open {
    TextBlock block;
    Line last;
    double left = 0;
    double right = 0;
    double heights = 0;
    bool centred = false;
};

// Two pieces on the same horizontal row split by OCR (e.g. a bold span or
// inline badge next to normal text): close horizontally and overlapping vertically.
bool sameRowInline(const Line& a, const Line& b)
{
    if (!a.level || !b.level)
        return false;
    const double h = std::max(a.height, b.height);
    if (std::abs(a.height - b.height) > 0.25 * h)
        return false;
    const double top = std::max(a.box.top(), b.box.top());
    const double bottom = std::min(a.box.bottom(), b.box.bottom());
    const double minH = std::min(a.box.height(), b.box.height());
    if (minH <= 0 || (bottom - top) < 0.65 * minH)
        return false;
    const double gap = b.box.left() - a.box.right();
    return gap >= -0.35 * h && gap <= 0.9 * h;
}

bool goesOn(const Open& open, const Line& next, double& newLeft, bool& nowCentred)
{
    newLeft = open.left;
    nowCentred = open.centred;
    const Line& last = open.last;
    if (!last.level || !next.level)
        return false;
    const double h = std::max(last.height, next.height);
    if (std::abs(last.height - next.height) > 0.25 * h)
        return false;
    const double gap = next.box.top() - last.box.bottom(); // the reader's boxes are padded: under 0 between close lines
    if (gap < -0.35 * h || gap > 0.9 * h)
        return false;
    if (!ocrGoesOn(last.text, next.text))
        return false;

    const double leftDiff = next.box.left() - open.left;
    // Standard left-aligned paragraph (allows narrower cards/dialogs down to 4.5*h).
    if (std::abs(leftDiff) <= 0.8 * h) {
        if (last.box.width() < 4.5 * h || last.box.right() < std::max(open.right, next.box.right()) - 2.5 * h)
            return false; // a short label, or a line that ended before the edge: the paragraph's last
        nowCentred = false;
        return true;
    }
    // First-line indent: line 1 started 0.8..3.0h to the right of line 2, same right edge.
    if (open.block.lines == 1 && leftDiff < -0.8 * h && leftDiff >= -3.0 * h) {
        if (last.box.width() >= 4.0 * h && std::abs(last.box.right() - next.box.right()) <= 2.0 * h) {
            newLeft = next.box.left();
            nowCentred = false;
            return true;
        }
    }
    // Centred multi-line text (subtitles, dialogs, headings): centres align closely, tight vertical gap.
    if (gap <= 0.7 * h && last.box.width() >= 4.0 * h && next.box.width() >= 2.0 * h
        && std::abs(last.box.center().x() - next.box.center().x()) <= 0.65 * h
        && next.box.width() <= last.box.width() + 2.0 * h) {
        newLeft = std::min(open.left, next.box.left());
        nowCentred = true;
        return true;
    }
    return false;
}

int distance(QRgb a, QRgb b)
{
    return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) + std::abs(qBlue(a) - qBlue(b));
}

// Horizontal room to the right of `box`, up to the next horizontally overlapping
// block or the picture edge. When `checkPaper` is true (solid cover mode), stops
// as soon as pixels stop matching `paper`.
int roomToTheRight(const QImage& image, const QRect& box, QRgb paper, const QList<TextBlock>& blocks, qsizetype self,
    bool checkPaper)
{
    int limit = image.width() - 2;
    for (qsizetype i = 0; i < blocks.size(); ++i) {
        const QRect& other = blocks[i].box;
        if (i != self && other.left() > box.right() && other.top() <= box.bottom() && other.bottom() >= box.top())
            limit = std::min(limit, other.left() - 6);
    }
    if (!checkPaper)
        return std::max(0, limit - box.right());
    int x = box.right() + 1;
    for (; x <= limit; ++x) {
        bool clear = true;
        for (int y = box.top(); y <= box.bottom() && clear; y += 2)
            clear = distance(image.pixel(x, y), paper) < 30;
        if (!clear)
            break;
    }
    return std::max(0, x - 1 - box.right() - 2);
}

// Vertical room below `area`, up to the next block that overlaps horizontally
// or the picture's bottom edge.
int roomBelow(const QImage& image, const QRect& area, QRgb paper, const QList<TextBlock>& blocks, qsizetype self,
    bool checkPaper)
{
    int limit = image.height() - 2;
    for (qsizetype i = 0; i < blocks.size(); ++i) {
        const QRect& other = blocks[i].box;
        if (i != self && other.top() > area.bottom() && other.left() <= area.right() && other.right() >= area.left())
            limit = std::min(limit, other.top() - 6);
    }
    if (!checkPaper)
        return std::max(0, limit - area.bottom());
    int y = area.bottom() + 1;
    for (; y <= limit; ++y) {
        bool clear = true;
        for (int x = area.left(); x <= area.right() && clear; x += 2)
            clear = distance(image.pixel(x, y), paper) < 30;
        if (!clear)
            break;
    }
    return std::max(0, y - 1 - area.bottom() - 2);
}

// Pre-computes a tiny 1/6-scale blurred patch (~1 KB per block) so painting a
// frosted card at any zoom needs zero per-frame source copies or double-scales.
QImage frostedBlurPatch(const QImage& source, const QRect& srcRect)
{
    const QRect clamped = srcRect.intersected(source.rect());
    if (clamped.isEmpty())
        return {};
    const QSize small(std::max(2, clamped.width() / 6), std::max(2, clamped.height() / 6));
    return source.copy(clamped).scaled(small, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

} // namespace

QList<TranslationBatch> translationBatches(const QList<TextBlock>& blocks)
{
    constexpr qsizetype budget = 2400; // leave headroom below the translator's 3000 character limit
    QList<TranslationBatch> batches;
    for (qsizetype i = 0; i < blocks.size(); ++i) {
        const QString& text = blocks[i].text;
        if (batches.isEmpty() || batches.last().text.size() + 1 + text.size() > budget)
            batches.append(TranslationBatch {i, 0, {}});
        TranslationBatch& batch = batches.last();
        if (batch.count > 0)
            batch.text += u'\n';
        batch.text += text;
        ++batch.count;
    }
    return batches;
}

QList<TranslationBatch> TranslationBatch::retry(const QList<TextBlock>& blocks) const
{
    if (retried || count <= 1)
        return {};
    QList<TranslationBatch> smaller;
    const qsizetype step = (count + 3) / 4;
    for (qsizetype i = first; i < first + count; i += step) {
        TranslationBatch part {i, std::min(step, first + count - i), {}, true};
        for (qsizetype j = i; j < i + part.count; ++j) {
            if (j > i)
                part.text += u'\n';
            part.text += blocks[j].text;
        }
        smaller.append(std::move(part));
    }
    return smaller;
}

QList<TextBlock> ocrBlocks(const QList<RedactLine>& read)
{
    QList<Line> raw;
    for (const RedactLine& l : read) {
        const QString text = l.text.simplified();
        if (l.quad.size() != 4 || text.isEmpty())
            continue;
        const QPointF along = l.quad[1] - l.quad[0];
        const double height = (QLineF(l.quad[0], l.quad[3]).length() + QLineF(l.quad[1], l.quad[2]).length()) / 2;
        raw.append({l.quad.boundingRect(), height, text, std::abs(along.y()) <= std::abs(along.x()) * 0.05}); // 3 degrees
    }
    std::ranges::stable_sort(raw, [](const Line& a, const Line& b) {
        return a.box.top() != b.box.top() ? a.box.top() < b.box.top() : a.box.left() < b.box.left();
    });

    // Join adjacent inline pieces on the same row before vertical paragraph grouping.
    QList<Line> lines;
    for (const Line& piece : std::as_const(raw)) {
        Line* row = nullptr;
        for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
            if (piece.box.top() - it->box.bottom() > piece.height)
                break;
            if (sameRowInline(*it, piece)) {
                row = &*it;
                break;
            }
        }
        if (row) {
            ocrGlue(row->text, piece.text);
            row->box |= piece.box;
            row->height = (row->height + piece.height) * 0.5;
        } else {
            lines.append(piece);
        }
    }

    std::vector<Open> open;
    for (const Line& line : std::as_const(lines)) {
        Open* into = nullptr;
        double nextLeft = 0;
        bool nextCentred = false;
        for (auto it = open.rbegin(); it != open.rend() && !into; ++it) {
            if (goesOn(*it, line, nextLeft, nextCentred))
                into = &*it;
        }
        if (!into) {
            Open o;
            o.block.box = line.box.toAlignedRect();
            o.block.text = line.text;
            o.block.lines = 1;
            o.block.level = line.level;
            o.left = line.box.left();
            o.right = line.box.right();
            o.heights = line.height;
            o.last = line;
            open.push_back(std::move(o));
            continue;
        }
        ocrGlue(into->block.text, line.text);
        into->block.box |= line.box.toAlignedRect();
        ++into->block.lines;
        into->left = nextLeft;
        into->right = std::max(into->right, line.box.right());
        into->heights += line.height;
        into->centred = nextCentred;
        into->last = line;
    }
    QList<TextBlock> blocks;
    for (Open& o : open) {
        o.block.lineHeight = o.heights / o.block.lines;
        blocks.append(std::move(o.block));
    }
    return blocks;
}

BackdropInfo analyzeBackdrop(const QImage& image, const QRect& asked)
{
    BackdropInfo info;
    const QRect box = asked.intersected(image.rect());
    if (box.isEmpty()) {
        info.colors = {Qt::white, Qt::black};
        return info;
    }
    // The paper: the middle value, channel by channel, of the pixels round the box, two outside it.
    const QRect ring = box.adjusted(-2, -2, 2, 2).intersected(image.rect());
    std::array<std::vector<int>, 3> channels;
    std::vector<QRgb> ringPixels;
    const auto take = [&](int x, int y) {
        const QRgb c = image.pixel(x, y);
        ringPixels.push_back(c);
        channels[0].push_back(qRed(c));
        channels[1].push_back(qGreen(c));
        channels[2].push_back(qBlue(c));
    };
    for (int x = ring.left(); x <= ring.right(); ++x) {
        take(x, ring.top());
        take(x, ring.bottom());
    }
    for (int y = ring.top() + 1; y < ring.bottom(); ++y) {
        take(ring.left(), y);
        take(ring.right(), y);
    }
    std::array<int, 3> middle {};
    for (int i = 0; i < 3; ++i) {
        auto& values = channels[static_cast<std::size_t>(i)];
        std::ranges::nth_element(values, values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2));
        middle[static_cast<std::size_t>(i)] = values[values.size() / 2];
    }
    const QRgb paper = qRgb(middle[0], middle[1], middle[2]);

    // Check how uniform the ring is: photos, gradients, comics and video frames
    // have high variance around the text box -> render a sleek frosted card instead
    // of a hard flat patch.
    std::size_t varied = 0;
    qint64 lumaSum = 0;
    for (const QRgb c : ringPixels) {
        if (distance(c, paper) > 36)
            ++varied;
        lumaSum += qGray(c);
    }
    info.complex = !ringPixels.empty() && static_cast<double>(varied) / static_cast<double>(ringPixels.size()) > 0.22;
    info.dark = !ringPixels.empty() && (lumaSum / static_cast<qint64>(ringPixels.size())) < 140;

    // The ink: the pixels in the box farthest from the paper (the strokes'
    // cores; their smoothed edges are in between), averaged.
    const int step = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(box.width()) * box.height() / 20000.0)));
    int farthest = 0;
    for (int y = box.top(); y <= box.bottom(); y += step) {
        for (int x = box.left(); x <= box.right(); x += step)
            farthest = std::max(farthest, distance(image.pixel(x, y), paper));
    }
    if (farthest < 60) {
        info.colors = {QColor(paper), qGray(paper) >= 128 ? QColor(Qt::black) : QColor(Qt::white)};
        return info;
    }
    qint64 red = 0, green = 0, blue = 0, count = 0;
    for (int y = box.top(); y <= box.bottom(); y += step) {
        for (int x = box.left(); x <= box.right(); x += step) {
            const QRgb c = image.pixel(x, y);
            if (distance(c, paper) * 10 >= farthest * 8) {
                red += qRed(c);
                green += qGreen(c);
                blue += qBlue(c);
                ++count;
            }
        }
    }
    info.colors = {QColor(paper),
        QColor(static_cast<int>(red / count), static_cast<int>(green / count), static_cast<int>(blue / count))};
    return info;
}

BlockColors blockColors(const QImage& image, const QRect& asked)
{
    return analyzeBackdrop(image, asked).colors;
}

double strokeWeight(const QImage& image, const QRect& asked, const BlockColors& colors, double lineHeight)
{
    const QRect box = asked.intersected(image.rect());
    const QRgb paper = colors.paper.rgb();
    const int far = distance(colors.ink.rgb(), paper);
    if (box.isEmpty() || far < 60 || lineHeight <= 0)
        return 0;
    // A run's length with its smoothed ends counted for what they cover: a
    // stroke of one and a half pixels is not one of one or of two.
    std::vector<double> runs;
    const int step = std::max(1, box.height() / 48);
    for (int y = box.top(); y <= box.bottom(); y += step) {
        double run = 0;
        for (int x = box.left(); x <= box.right() + 1; ++x) {
            const double cover = x <= box.right() ? std::min(1.0, distance(image.pixel(x, y), paper) / static_cast<double>(far)) : 0;
            if (cover >= 0.2) {
                run += cover;
            } else if (run > 0) {
                runs.push_back(run);
                run = 0;
            }
        }
    }
    if (runs.size() < 12)
        return 0;
    std::ranges::nth_element(runs, runs.begin() + static_cast<std::ptrdiff_t>(runs.size() / 2));
    return runs[runs.size() / 2] / lineHeight;
}

bool boldWords(const QImage& image, const QRect& box, const BlockColors& colors, double lineHeight)
{
    const bool light = qGray(colors.ink.rgb()) > qGray(colors.paper.rgb());
    return strokeWeight(image, box, colors, lineHeight) >= (light ? kBoldStrokeLight : kBoldStroke);
}

Margins blockMargins(const QImage& image, const QRect& asked, const QColor& ground)
{
    const QRect box = asked.intersected(image.rect());
    if (box.isEmpty())
        return {};
    const QRgb paper = ground.rgb();
    Margins m {image.width(), image.width()};
    bool leftEnds = true;
    bool rightEnds = true;
    for (const int y : {box.top() + box.height() / 4, box.center().y(), box.bottom() - box.height() / 4}) {
        int x = box.left() - 1;
        while (x >= 0 && distance(image.pixel(x, y), paper) < 30)
            --x;
        leftEnds = leftEnds && x >= 0;
        m.left = std::min(m.left, box.left() - 1 - x);
        x = box.right() + 1;
        while (x < image.width() && distance(image.pixel(x, y), paper) < 30)
            ++x;
        rightEnds = rightEnds && x < image.width();
        m.right = std::min(m.right, x - box.right() - 1);
    }
    if (!leftEnds)
        m.left = -1;
    if (!rightEnds)
        m.right = -1;
    return m;
}

bool TranslatedLayout::hasPending() const
{
    return std::ranges::any_of(blocks, [](const TranslatedBlock& b) { return b.pending; });
}

QString TranslatedLayout::allTranslatedText() const
{
    QStringList out;
    for (const TranslatedBlock& b : blocks) {
        if (!b.pending && !b.translated.isEmpty())
            out.append(b.translated);
    }
    return out.join(u'\n');
}

QList<RedactLine> TranslatedLayout::selectableLines() const
{
    QList<RedactLine> out;
    for (const TranslatedBlock& b : blocks) {
        if (b.pending || b.translated.isEmpty() || b.drawArea.isEmpty())
            continue;
        QFont font(fontFamily);
        font.setPixelSize(std::max(8, b.fontPx));
        font.setBold(b.bold);
        QTextLayout layout(b.translated, font);
        QTextOption option;
        option.setAlignment(static_cast<Qt::Alignment>(b.flags & (Qt::AlignHorizontal_Mask | Qt::AlignVertical_Mask)));
        option.setWrapMode(b.wraps ? QTextOption::WrapAtWordBoundaryOrAnywhere : QTextOption::NoWrap);
        layout.setTextOption(option);
        layout.beginLayout();
        double y = 0;
        while (true) {
            QTextLine tl = layout.createLine();
            if (!tl.isValid())
                break;
            tl.setLineWidth(std::max(1, b.drawArea.width()));
            tl.setPosition(QPointF(0, y));
            y += tl.height();
        }
        layout.endLayout();

        const double totalH = std::max(1.0, y);
        const double offsetY = (b.flags & Qt::AlignVCenter) ? std::max(0.0, (b.drawArea.height() - totalH) * 0.5) : 0.0;
        for (int i = 0; i < layout.lineCount(); ++i) {
            const QTextLine tl = layout.lineAt(i);
            const auto raw = QStringView(b.translated).mid(tl.textStart(), tl.textLength());
            const auto lineText = raw.trimmed();
            if (lineText.isEmpty())
                continue;
            const int start = tl.textStart() + static_cast<int>(lineText.data() - raw.data());
            const QRectF nat = tl.naturalTextRect();
            const double left = b.drawArea.left() + nat.left();
            const double top = b.drawArea.top() + offsetY + tl.y();
            const double width = std::max(1.0, nat.width());
            const double height = std::max(1.0, tl.height());
            RedactLine rl;
            rl.text = lineText.toString();
            rl.quad = QPolygonF({
                QPointF(left, top),
                QPointF(left + width, top),
                QPointF(left + width, top + height),
                QPointF(left, top + height),
            });
            // RedactLine uses a UTF-16 index and a relative centre, even for
            // centred and wrapped lines. Keep each shaped cluster together.
            rl.chars.reserve(lineText.size());
            const int end = start + static_cast<int>(lineText.size());
            for (int pos = start; pos < end;) {
                const int next = std::clamp(layout.nextCursorPosition(pos), pos + 1, end);
                const double middle = (tl.cursorToX(pos) + tl.cursorToX(next)) * 0.5;
                const float along = static_cast<float>(std::clamp((middle - nat.left()) / width, 0.0, 1.0));
                while (pos < next) {
                    rl.chars.append({pos - start, along});
                    ++pos;
                }
            }
            out.append(std::move(rl));
        }
    }
    return out;
}

int TranslatedLayout::blockAt(QPointF imagePoint) const
{
    for (int i = 0; i < blocks.size(); ++i) {
        if (blocks[i].cover.united(blocks[i].drawArea).contains(imagePoint.toPoint()))
            return i;
    }
    return -1;
}

TranslatedLayout buildPendingLayout(const QImage& source, const QList<TextBlock>& blocks, const QFont& family)
{
    QStringList empty(blocks.size());
    QList<bool> pending(blocks.size(), true);
    return buildTranslatedLayout(source, blocks, empty, family, pending);
}

TranslatedLayout buildTranslatedLayout(const QImage& source, const QList<TextBlock>& blocks,
    const QStringList& translations, const QFont& family, const QList<bool>& pending)
{
    TranslatedLayout layout;
    if (source.isNull() || blocks.size() != translations.size())
        return layout;
    const QImage from = source.format() == QImage::Format_RGB32 ? source : source.convertToFormat(QImage::Format_RGB32);
    layout.imageSize = from.size();
    layout.fontFamily = family.family();

    for (qsizetype i = 0; i < blocks.size(); ++i) {
        const TextBlock& block = blocks[i];
        const bool isPending = i < pending.size() && pending[i];
        const QString text = translations[i].simplified();
        const QRect box = block.box.intersected(from.rect());
        if (!block.level || box.isEmpty())
            continue;
        if (!isPending && (text.isEmpty() || text == block.text))
            continue;

        // The reader's box can stop short of descenders (g, y) and anti-aliased edges: pad slightly.
        const int moreY = std::clamp(static_cast<int>(std::lround(block.lineHeight * 0.15)), 2, 6);
        const QRect baseCover = box.adjusted(-2, -moreY, 2, moreY).intersected(from.rect());
        const BackdropInfo backdrop = analyzeBackdrop(from, baseCover);

        TranslatedBlock tb;
        tb.box = box;
        tb.original = block.text;
        tb.translated = text;
        tb.lineHeight = block.lineHeight;
        tb.frosted = backdrop.complex;
        tb.darkCard = backdrop.dark;
        tb.pending = isPending;
        tb.bold = boldWords(from, box, backdrop.colors, block.lineHeight);
        tb.wraps = block.lines > 1 || box.height() > 2.2 * block.lineHeight;

        if (tb.frosted) {
            const int padX = std::clamp(static_cast<int>(std::lround(block.lineHeight * 0.25)), 4, 10);
            const int padY = std::clamp(static_cast<int>(std::lround(block.lineHeight * 0.14)), 2, 6);
            tb.cover = box.adjusted(-padX, -padY, padX, padY).intersected(from.rect());
            tb.paper = tb.darkCard ? QColor(18, 21, 28, 228) : QColor(248, 250, 252, 236);
            tb.ink = tb.darkCard ? QColor(246, 248, 252) : QColor(20, 22, 26);
        } else {
            tb.cover = baseCover;
            tb.paper = backdrop.colors.paper;
            tb.ink = backdrop.colors.ink;
            // Ensure readable contrast even if ink sampling was washed out.
            if (std::abs(qGray(tb.ink.rgb()) - qGray(tb.paper.rgb())) < 55)
                tb.ink = qGray(tb.paper.rgb()) >= 128 ? QColor(20, 22, 26) : QColor(246, 248, 252);
        }

        if (isPending && text.isEmpty()) {
            tb.drawArea = box;
            tb.fontPx = std::max(9, static_cast<int>(std::lround(block.lineHeight * 0.78)));
            layout.blocks.append(std::move(tb));
            continue;
        }

        const int most = std::max(9, static_cast<int>(std::lround(block.lineHeight * 0.78)));
        const int least = std::max(9, static_cast<int>(std::lround(most * 0.6)));
        QFont font = family;
        font.setBold(tb.bold);
        QRect area = box;
        const Margins margins = (tb.wraps || tb.frosted) ? Margins() : blockMargins(from, baseCover, backdrop.colors.paper);
        int flags = (margins.centred() ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignVCenter;
        if (tb.wraps)
            flags |= Qt::TextWordWrap;

        const auto fits = [&](int size, const QRect& candidate, int candidateFlags) {
            font.setPixelSize(size);
            const QFontMetrics metrics(font);
            if (candidateFlags & Qt::TextWordWrap)
                return metrics.boundingRect(QRect(0, 0, candidate.width(), 100000), candidateFlags, text).height()
                    <= candidate.height() + 2;
            return metrics.horizontalAdvance(text) <= candidate.width();
        };

        int size = most;
        while (size > least && !fits(size, area, flags))
            --size;

        if (!fits(size, area, flags) && !(flags & Qt::TextWordWrap)) {
            // One line, too long even small: expand into free space (both sides for centred buttons,
            // rightwards otherwise). On frosted cards we can expand up to the nearest neighbor block,
            // then trim tightly to the actual text width so the card never trails empty space.
            if (margins.centred()) {
                const int grow = std::max(0, std::min(margins.left, margins.right) - 6);
                area.adjust(-grow, 0, grow, 0);
            } else {
                const int extra = roomToTheRight(from, box, backdrop.colors.paper.rgb(), blocks, i, !tb.frosted);
                area.setWidth(area.width() + extra);
            }
            size = most;
            while (size > least && !fits(size, area, flags))
                --size;
            if (!margins.centred() && fits(size, area, flags)) {
                font.setPixelSize(size);
                const int neededW = QFontMetrics(font).horizontalAdvance(text) + 4;
                area.setWidth(std::clamp(neededW, box.width(), area.width()));
            }

            // Still too long for one line: if there is clear space below, allow wrapping cleanly.
            if (!fits(size, area, flags)) {
                const int below = roomBelow(from, area, backdrop.colors.paper.rgb(), blocks, i, !tb.frosted);
                const int maxGrow = std::min(below, std::max(static_cast<int>(std::lround(block.lineHeight * 1.4)), 24));
                if (maxGrow >= static_cast<int>(std::lround(least * 0.9))) {
                    QRect taller = area.adjusted(0, 0, 0, maxGrow);
                    const int wrapFlags = (flags | Qt::TextWordWrap);
                    int wrapSize = most;
                    while (wrapSize > least && !fits(wrapSize, taller, wrapFlags))
                        --wrapSize;
                    if (fits(wrapSize, taller, wrapFlags)) {
                        area = taller;
                        flags = wrapFlags;
                        size = wrapSize;
                        tb.wraps = true;
                    }
                }
            }
        } else if (!fits(size, area, flags) && (flags & Qt::TextWordWrap)) {
            // Multi-line overflow: gently expand down into clear room below (up to ~1.5 lines) before clipping.
            const int below = roomBelow(from, area, backdrop.colors.paper.rgb(), blocks, i, !tb.frosted);
            const int maxGrow = std::min(below, std::max(static_cast<int>(std::lround(block.lineHeight * 1.5)), 28));
            if (maxGrow > 4) {
                font.setPixelSize(size);
                const int needed = QFontMetrics(font).boundingRect(QRect(0, 0, area.width(), 100000), flags, text).height()
                    - area.height();
                const int grow = std::clamp(needed + 2, 0, maxGrow);
                area.adjust(0, 0, 0, grow);
                size = most;
                while (size > least && !fits(size, area, flags))
                    --size;
            }
        }

        // Keep cover covering the expanded text area (for frosted cards with padding; for solid only if expanded).
        if (tb.frosted) {
            const int padX = std::clamp(static_cast<int>(std::lround(block.lineHeight * 0.25)), 4, 10);
            const int padY = std::clamp(static_cast<int>(std::lround(block.lineHeight * 0.14)), 2, 6);
            tb.cover = tb.cover.united(area.adjusted(-padX, -padY, padX, padY)).intersected(from.rect());
            tb.blurred = frostedBlurPatch(from, tb.cover);
        } else {
            tb.cover = tb.cover.united(area.adjusted(-1, -1, 1, 1)).intersected(from.rect());
        }

        tb.drawArea = area;
        tb.fontPx = size;
        tb.flags = flags;
        tb.truncated = !fits(size, area, flags);
        font.setPixelSize(size);
        tb.display = (flags & Qt::TextWordWrap) ? text : QFontMetrics(font).elidedText(text, Qt::ElideRight, area.width());
        layout.blocks.append(std::move(tb));
    }
    return layout;
}

void paintTranslatedLayout(QPainter& painter, const QImage& source, const TranslatedLayout& layout, double zoom,
    QPointF origin, const QRectF& clipRect, int hoveredBlock, const QColor& accent, double shimmerPhase)
{
    if (layout.isEmpty() || zoom <= 0)
        return;
    painter.save();
    if (!clipRect.isEmpty())
        painter.setClipRect(clipRect);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const auto toDst = [&](const QRect& r) {
        return QRectF(origin.x() + r.left() * zoom, origin.y() + r.top() * zoom, r.width() * zoom, r.height() * zoom);
    };

    // Pass 1: all backdrops first so adjacent covers never wipe a neighbor's text.
    for (int i = 0; i < layout.blocks.size(); ++i) {
        const TranslatedBlock& b = layout.blocks[i];
        const QRectF dstCover = toDst(b.cover);
        if (!clipRect.isEmpty() && !dstCover.intersects(clipRect))
            continue;

        if (b.pending && b.translated.isEmpty()) {
            // Subtle frosted skeleton pill with a soft shimmer sweep while translating.
            const qreal radius = std::clamp(b.lineHeight * 0.25 * zoom, 3.0, 9.0);
            const QColor base = b.darkCard ? QColor(30, 34, 44, 175) : QColor(242, 245, 250, 195);
            const QColor stripe = b.darkCard ? QColor(255, 255, 255, 42) : QColor(255, 255, 255, 130);
            const QColor border = b.darkCard ? QColor(255, 255, 255, 36) : QColor(0, 0, 0, 26);
            QPainterPath path;
            path.addRoundedRect(dstCover, radius, radius);
            painter.fillPath(path, base);
            const double phase = shimmerPhase - std::floor(shimmerPhase);
            const double cx = dstCover.left() + (phase * 1.6 - 0.3) * dstCover.width();
            const double band = std::max(24.0 * zoom, dstCover.width() * 0.35);
            QLinearGradient grad(cx - band, dstCover.top(), cx + band, dstCover.bottom());
            grad.setColorAt(0.0, Qt::transparent);
            grad.setColorAt(0.5, stripe);
            grad.setColorAt(1.0, Qt::transparent);
            painter.fillPath(path, grad);
            painter.setPen(QPen(border, std::max(1.0, zoom * 0.8)));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
            continue;
        }

        if (b.frosted) {
            const qreal radius = std::clamp(b.lineHeight * 0.28 * zoom, 4.0, 10.0);
            QPainterPath path;
            path.addRoundedRect(dstCover, radius, radius);
            painter.save();
            painter.setClipPath(path, Qt::IntersectClip);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            if (!b.blurred.isNull()) {
                painter.drawImage(dstCover, b.blurred);
            } else if (!source.isNull()) {
                const QImage blurred = frostedBlurPatch(source, b.cover);
                if (!blurred.isNull())
                    painter.drawImage(dstCover, blurred);
            }
            painter.fillPath(path, b.paper);
            painter.restore();
            const QColor rim = b.darkCard ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 24);
            painter.setPen(QPen(rim, std::max(1.0, zoom * 0.85)));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
        } else {
            painter.setPen(Qt::NoPen);
            painter.setBrush(b.paper);
            painter.drawRect(dstCover);
        }
    }

    // Pass 2: crisp vector text (scaled cleanly to `fontPx * zoom`) + hover highlight.
    QFont baseFont(layout.fontFamily);
    for (int i = 0; i < layout.blocks.size(); ++i) {
        const TranslatedBlock& b = layout.blocks[i];
        if (b.pending && b.translated.isEmpty())
            continue;
        const QRectF dstArea = toDst(b.drawArea);
        const QRectF dstCover = toDst(b.cover);
        if (!clipRect.isEmpty() && !dstCover.intersects(clipRect) && !dstArea.intersects(clipRect))
            continue;

        if (i == hoveredBlock) {
            const qreal radius = std::clamp(b.lineHeight * 0.24 * zoom, 3.0, 8.0);
            QColor glow = accent.isValid() ? accent : QColor(0x0F, 0x6C, 0xBD);
            QColor fill = glow;
            fill.setAlpha(22);
            glow.setAlpha(140);
            painter.setBrush(fill);
            painter.setPen(QPen(glow, std::max(1.0, 1.25 * zoom)));
            painter.drawRoundedRect(dstCover.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
        }

        QFont font = baseFont;
        font.setBold(b.bold);
        const int scaledPx = std::max(6, static_cast<int>(std::lround(b.fontPx * zoom)));
        font.setPixelSize(scaledPx);
        painter.save();
        painter.setClipRect(dstArea, Qt::IntersectClip);
        painter.setFont(font);
        painter.setPen(b.ink);
        const QString textToDraw = (b.flags & Qt::TextWordWrap)
            ? b.translated
            : QFontMetrics(font).elidedText(b.translated, Qt::ElideRight, static_cast<int>(std::ceil(dstArea.width())));
        painter.drawText(dstArea, b.flags, textToDraw);
        painter.restore();
    }
    painter.restore();
}

QImage renderTranslatedLayout(const QImage& source, const TranslatedLayout& layout)
{
    if (source.isNull())
        return {};
    QImage out = source.convertToFormat(QImage::Format_RGB32);
    if (layout.isEmpty())
        return out;
    QPainter painter(&out);
    paintTranslatedLayout(painter, out, layout, 1.0, QPointF(0, 0), QRectF(out.rect()));
    return out;
}

QImage translatedPicture(const QImage& source, const QList<TextBlock>& blocks, const QStringList& translations, const QFont& family)
{
    if (source.isNull() || blocks.size() != translations.size())
        return {};
    const TranslatedLayout layout = buildTranslatedLayout(source, blocks, translations, family);
    return renderTranslatedLayout(source, layout);
}

} // namespace ws::capture
