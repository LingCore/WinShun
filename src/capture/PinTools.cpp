#include "PinTools.h"

#include "Geometry.h"

#include <QColor>
#include <QPainter>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace ws::capture {

QImage turnedImage(const QImage& image, bool clockwise)
{
    if (image.isNull())
        return image;
    QTransform turn;
    turn.rotate(clockwise ? 90 : -90); // Qt turns a quarter exactly
    return image.transformed(turn, Qt::FastTransformation);
}

QImage flippedImage(const QImage& image, bool horizontal)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    return image.flipped(horizontal ? Qt::Horizontal : Qt::Vertical);
#else
    return image.mirrored(horizontal, !horizontal);
#endif
}

QImage pinPixels(const QImage& image)
{
    if (image.isNull())
        return image;
    if (!image.hasAlphaChannel())
        return image.convertToFormat(QImage::Format_RGB32);
    QImage pixels = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (pixels.isNull())
        return pixels;
    bool clear = false; // a place that lets what is under it show
    bool drawn = false; // a place with something in it
    for (int y = 0; y < pixels.height() && !(clear && drawn); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(pixels.constScanLine(y));
        for (int x = 0; x < pixels.width(); ++x) {
            const int alpha = qAlpha(row[x]);
            clear = clear || alpha < 255;
            drawn = drawn || alpha > 0;
        }
    }
    return clear && drawn ? pixels : image.convertToFormat(QImage::Format_RGB32);
}

QImage pinOnPage(const QImage& image)
{
    if (image.isNull() || !image.hasAlphaChannel())
        return image;
    const QImage pixels = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    // How light what is drawn is, by its coverage; a grid of samples is enough.
    const int step = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(pixels.width()) * pixels.height() / 65536.0)));
    quint64 light = 0;
    quint64 coverage = 0;
    for (int y = 0; y < pixels.height(); y += step) {
        const auto* row = reinterpret_cast<const QRgb*>(pixels.constScanLine(y));
        for (int x = 0; x < pixels.width(); x += step) {
            light += static_cast<quint64>(qGray(row[x])); // premultiplied: already weighted by its alpha
            coverage += static_cast<quint64>(qAlpha(row[x]));
        }
    }
    const bool lightInk = coverage > 0 && light * 255 / coverage > 160;
    QImage page(pixels.size(), QImage::Format_RGB32);
    page.fill(lightInk ? QColor(0x20, 0x20, 0x20) : QColor(Qt::white));
    QPainter painter(&page);
    painter.drawImage(0, 0, pixels);
    return page;
}

QImage pinOnChecker(const QImage& image, int cell)
{
    if (image.isNull() || !image.hasAlphaChannel())
        return image;
    cell = std::max(1, cell);
    QImage board(image.size(), QImage::Format_RGB32);
    board.fill(Qt::white);
    QPainter painter(&board);
    const QColor grey(0xD0, 0xD0, 0xD0);
    for (int y = 0; y < board.height(); y += cell) {
        for (int x = ((y / cell) % 2) * cell; x < board.width(); x += 2 * cell)
            painter.fillRect(x, y, cell, cell, grey);
    }
    painter.drawImage(0, 0, image);
    return board;
}

QPoint recenteredOrigin(const QRect& before, QSize after)
{
    return QPoint(before.x() + (before.width() - after.width()) / 2, before.y() + (before.height() - after.height()) / 2);
}

PinDoubleClick pinDoubleClickFromName(const QString& name)
{
    if (name == u"close")
        return PinDoubleClick::Close;
    if (name == u"collapse")
        return PinDoubleClick::Collapse;
    if (name == u"none")
        return PinDoubleClick::None;
    return PinDoubleClick::Reset;
}

QSize tileThumbSize(QSize image, double dpr, int box)
{
    if (image.isEmpty())
        return QSize(1, 1);
    const double limit = std::max(1.0, std::round(box * dpr));
    const double scale = std::min({1.0, limit / image.width(), limit / image.height()});
    return QSize(std::max(1, static_cast<int>(std::lround(image.width() * scale))),
        std::max(1, static_cast<int>(std::lround(image.height() * scale))));
}

QSize edgeTabSize(double dpr)
{
    return QSize(static_cast<int>(std::lround(112 * dpr)), static_cast<int>(std::lround(28 * dpr)));
}

QRect tileRect(QPoint wanted, QSize size, const QRect& work)
{
    return moveInto(QRect(wanted, size), work);
}

QRect edgeTabRect(int centerX, QSize size, const QRect& work, const std::vector<QRect>& taken, int gap)
{
    const int lowest = work.left();
    const int highest = std::max(lowest, work.right() + 1 - size.width());
    const int wanted = std::clamp(centerX - size.width() / 2, lowest, highest);
    const auto at = [&](int x) { return QRect(QPoint(x, work.top()), size); };
    // How far right the tabs in the way of a tab at `x` reach; -1 for none.
    const auto blocked = [&](int x) {
        int reach = -1;
        for (const QRect& t : taken) {
            if (t.adjusted(-gap, 0, gap, 0).intersects(at(x)))
                reach = std::max(reach, t.right() + 1 + gap);
        }
        return reach;
    };
    for (int x = wanted; x <= highest;) {
        const int next = blocked(x);
        if (next < 0)
            return at(x);
        x = next;
    }
    // No room right of the wish: from the left end.
    for (int x = lowest; x < wanted;) {
        const int next = blocked(x);
        if (next < 0)
            return at(x);
        x = next;
    }
    return at(wanted);
}

QPoint expandedOrigin(QPoint savedOrigin, QPoint tileAtCollapse, QPoint tileNow)
{
    return savedOrigin + (tileNow - tileAtCollapse);
}

Corner cornerAt(const QRect& picture, QPoint p, int reach)
{
    if (picture.isEmpty())
        return Corner::None;
    const int r = std::max(1, std::min({reach, picture.width() / 3, picture.height() / 3}));
    const auto close = [r, p](int x, int y) { return std::abs(p.x() - x) <= r && std::abs(p.y() - y) <= r; };
    const int right = picture.right() + 1; // the corner points are the outer edges' ends
    const int bottom = picture.bottom() + 1;
    if (close(picture.left(), picture.top()))
        return Corner::TopLeft;
    if (close(right, picture.top()))
        return Corner::TopRight;
    if (close(picture.left(), bottom))
        return Corner::BottomLeft;
    if (close(right, bottom))
        return Corner::BottomRight;
    return Corner::None;
}

Corner entryCorner(const QRect& picture, QPoint p)
{
    if (picture.isEmpty())
        return Corner::None;
    const bool left = 2 * (p.x() - picture.left()) < picture.width();
    const bool top = 2 * (p.y() - picture.top()) < picture.height();
    if (top)
        return left ? Corner::TopLeft : Corner::TopRight;
    return left ? Corner::BottomLeft : Corner::BottomRight;
}

QRect closeButtonRect(const QRect& picture, Corner corner, double dpr)
{
    if (corner == Corner::None || picture.isEmpty())
        return {};
    const int size = static_cast<int>(std::lround(24 * dpr));
    const int inset = static_cast<int>(std::lround(8 * dpr));
    if (picture.width() < 3 * size || picture.height() < 3 * size)
        return {};
    const bool left = corner == Corner::TopLeft || corner == Corner::BottomLeft;
    const bool top = corner == Corner::TopLeft || corner == Corner::TopRight;
    const int x = left ? picture.left() + inset : picture.left() + picture.width() - inset - size;
    const int y = top ? picture.top() + inset : picture.top() + picture.height() - inset - size;
    return {x, y, size, size};
}

QRect menuButtonRect(const QRect& picture, Corner corner, double dpr)
{
    const QRect close = closeButtonRect(picture, corner, dpr);
    if (close.isEmpty() || picture.width() < 5 * close.width())
        return {};
    const int step = close.width() + static_cast<int>(std::lround(4 * dpr));
    const bool left = corner == Corner::TopLeft || corner == Corner::BottomLeft;
    return close.translated(left ? step : -step, 0);
}

Resized resizeFromCorner(Corner corner, const QRect& start, QSize image, QPoint cursor, double minZoom, double maxZoom)
{
    Resized out {start.topLeft(), 1.0};
    if (image.isEmpty() || corner == Corner::None)
        return out;
    const int right = start.right() + 1;
    const int bottom = start.bottom() + 1;
    // The corner that stays, and which way the picture grows from it.
    const bool keepLeft = corner == Corner::TopRight || corner == Corner::BottomRight;
    const bool keepTop = corner == Corner::BottomLeft || corner == Corner::BottomRight;
    const int anchorX = keepLeft ? start.left() : right;
    const int anchorY = keepTop ? start.top() : bottom;
    const double dx = keepLeft ? cursor.x() - anchorX : anchorX - cursor.x();
    const double dy = keepTop ? cursor.y() - anchorY : anchorY - cursor.y();
    const double zoom = std::clamp(std::max(dx / image.width(), dy / image.height()), minZoom, maxZoom);
    const QSize size = zoomedSize(image, zoom);
    out.zoom = zoom;
    out.origin = QPoint(keepLeft ? anchorX : anchorX - size.width(), keepTop ? anchorY : anchorY - size.height());
    return out;
}

QRect resizeViewportFromCorner(Corner corner, const QRect& start, QSize content, QPoint cursor, QSize minView, QSize maxView)
{
    if (corner == Corner::None || start.isEmpty() || content.isEmpty())
        return start;
    const int right = start.right() + 1;
    const int bottom = start.bottom() + 1;
    const bool keepLeft = corner == Corner::TopRight || corner == Corner::BottomRight;
    const bool keepTop = corner == Corner::BottomLeft || corner == Corner::BottomRight;
    const int anchorX = keepLeft ? start.left() : right;
    const int anchorY = keepTop ? start.top() : bottom;
    const int rawW = keepLeft ? cursor.x() - anchorX : anchorX - cursor.x();
    const int rawH = keepTop ? cursor.y() - anchorY : anchorY - cursor.y();
    const int highW = maxView.width() > 0 ? std::min(content.width(), maxView.width()) : content.width();
    const int highH = maxView.height() > 0 ? std::min(content.height(), maxView.height()) : content.height();
    const int lowW = std::min(highW, std::max(1, minView.width()));
    const int lowH = std::min(highH, std::max(1, minView.height()));
    const int w = std::clamp(rawW, lowW, std::max(lowW, highW));
    const int h = std::clamp(rawH, lowH, std::max(lowH, highH));
    return QRect(keepLeft ? anchorX : anchorX - w, keepTop ? anchorY : anchorY - h, w, h);
}

QSize pinViewportSize(QSize content, QSize limit)
{
    if (content.isEmpty())
        return QSize(1, 1);
    if (limit.isEmpty())
        return content;
    return QSize(std::max(1, std::min(content.width(), limit.width())),
        std::max(1, std::min(content.height(), limit.height())));
}

QPoint pinMaxScroll(QSize content, QSize viewport)
{
    return QPoint(std::max(0, content.width() - viewport.width()), std::max(0, content.height() - viewport.height()));
}

QPoint clampPinScroll(QPoint scroll, QSize content, QSize viewport)
{
    const QPoint most = pinMaxScroll(content, viewport);
    return QPoint(std::clamp(scroll.x(), 0, most.x()), std::clamp(scroll.y(), 0, most.y()));
}

PinScrollState zoomPinAbout(const PinScrollState& current, QSize image, double newZoom, QPoint cursor, QSize limit,
    const QRect& work)
{
    PinScrollState out = current;
    if (current.zoom <= 0 || newZoom <= 0 || image.isEmpty())
        return out;
    const QSize oldContent = zoomedSize(image, current.zoom);
    const QSize newContent = zoomedSize(image, newZoom);
    const QSize newView = pinViewportSize(newContent, limit);
    const QPoint maxNewScroll = pinMaxScroll(newContent, newView);
    const double px = (cursor.x() + 0.5 - current.origin.x() + current.scroll.x()) / current.zoom;
    const double py = (cursor.y() + 0.5 - current.origin.y() + current.scroll.y()) / current.zoom;
    const int idealX = static_cast<int>(std::lround(cursor.x() + 0.5 - px * newZoom));
    const int idealY = static_cast<int>(std::lround(cursor.y() + 0.5 - py * newZoom));
    const auto resolveAxis = [](int oldOrigin, int oldContentLen, int newViewLen, int limitLen,
                                 int maxScrollLen, int ideal, int workStart, int workLen) -> std::pair<int, int> {
        if (maxScrollLen == 0)
            return {ideal, 0};
        const bool wasCapped = limitLen > 0 && oldContentLen > limitLen;
        int origin = oldOrigin;
        if (!wasCapped) {
            const int high = std::max(workStart, workStart + workLen - newViewLen);
            origin = workLen > 0 ? std::clamp(ideal, workStart, high) : ideal;
        }
        const int scroll = std::clamp(origin - ideal, 0, maxScrollLen);
        return {origin, scroll};
    };
    const auto [ox, sx] = resolveAxis(current.origin.x(), oldContent.width(), newView.width(), limit.width(),
        maxNewScroll.x(), idealX, work.left(), work.width());
    const auto [oy, sy] = resolveAxis(current.origin.y(), oldContent.height(), newView.height(), limit.height(),
        maxNewScroll.y(), idealY, work.top(), work.height());
    out.origin = QPoint(ox, oy);
    out.scroll = QPoint(sx, sy);
    out.zoom = newZoom;
    return out;
}

std::vector<PinScrollbar> pinScrollbars(const QRect& picture, QSize content, QPoint scroll, double dpr)
{
    std::vector<PinScrollbar> out;
    if (picture.isEmpty() || content.isEmpty())
        return out;
    const bool hasV = content.height() > picture.height();
    const bool hasH = content.width() > picture.width();
    if (!hasV && !hasH)
        return out;
    const int barW = std::max(4, static_cast<int>(std::lround(5 * dpr)));
    const int inset = std::max(3, static_cast<int>(std::lround(4 * dpr)));
    const int hitW = std::max(12, static_cast<int>(std::lround(14 * dpr)));
    const int endPad = std::max(12, static_cast<int>(std::lround(14 * dpr)));
    const int cornerClear = hasV && hasH ? inset + barW + std::max(4, static_cast<int>(std::lround(4 * dpr))) : endPad;
    const int minThumb = std::max(24, static_cast<int>(std::lround(28 * dpr)));

    if (hasV) {
        const int top = picture.top() + endPad;
        const int bottom = picture.top() + picture.height() - std::max(endPad, cornerClear);
        const int trackLen = bottom - top;
        if (trackLen >= minThumb && picture.width() >= hitW + inset) {
            const int maxY = content.height() - picture.height();
            const int thumbLen = std::clamp(static_cast<int>(std::lround(double(trackLen) * picture.height() / content.height())),
                minThumb, trackLen);
            const int y = top + (maxY > 0 ? static_cast<int>(std::lround(double(trackLen - thumbLen) * std::clamp(scroll.y(), 0, maxY) / maxY)) : 0);
            const int x = picture.left() + picture.width() - inset - barW;
            const int hitX = picture.left() + picture.width() - hitW;
            out.push_back({QRect(x, top, barW, trackLen), QRect(x, y, barW, thumbLen), QRect(hitX, top, hitW, trackLen), false});
        }
    }
    if (hasH) {
        const int left = picture.left() + endPad;
        const int right = picture.left() + picture.width() - std::max(endPad, cornerClear);
        const int trackLen = right - left;
        if (trackLen >= minThumb && picture.height() >= hitW + inset) {
            const int maxX = content.width() - picture.width();
            const int thumbLen = std::clamp(static_cast<int>(std::lround(double(trackLen) * picture.width() / content.width())),
                minThumb, trackLen);
            const int x = left + (maxX > 0 ? static_cast<int>(std::lround(double(trackLen - thumbLen) * std::clamp(scroll.x(), 0, maxX) / maxX)) : 0);
            const int y = picture.top() + picture.height() - inset - barW;
            const int hitY = picture.top() + picture.height() - hitW;
            out.push_back({QRect(left, y, trackLen, barW), QRect(x, y, thumbLen, barW), QRect(left, hitY, trackLen, hitW), true});
        }
    }
    return out;
}

int pinScrollForThumb(const PinScrollbar& bar, int pointerCoord, int maxScroll, int grabOffset)
{
    const int trackStart = bar.horizontal ? bar.track.left() : bar.track.top();
    const int span = bar.horizontal ? bar.track.width() - bar.thumb.width() : bar.track.height() - bar.thumb.height();
    if (span <= 0 || maxScroll <= 0)
        return 0;
    const int pos = pointerCoord - grabOffset - trackStart;
    return std::clamp(static_cast<int>(std::lround(double(pos) * maxScroll / span)), 0, maxScroll);
}

namespace {

struct OrderedLine {
    const RedactLine* line = nullptr;
    QRectF box;
    int row = 0;
};

struct VisualRow {
    int first = 0;
    int count = 0;
    double top = 0;
    double bottom = 0;
    double centerY() const { return (top + bottom) * 0.5; }
    double height() const { return bottom - top; }
};

struct OrderedLayout {
    std::vector<OrderedLine> items;
    std::vector<VisualRow> rows;
};

OrderedLayout orderLines(const QList<RedactLine>& lines)
{
    struct Raw {
        const RedactLine* line = nullptr;
        QRectF box;
        double centerY = 0;
        double height = 0;
    };
    std::vector<Raw> raw;
    raw.reserve(static_cast<std::size_t>(lines.size()));
    for (const RedactLine& line : lines) {
        if (line.text.isEmpty() || line.quad.size() < 4)
            continue;
        const QRectF box = line.quad.boundingRect();
        if (box.width() <= 0 || box.height() <= 0)
            continue;
        raw.push_back({&line, box, box.center().y(), box.height()});
    }
    std::ranges::stable_sort(raw, [](const Raw& a, const Raw& b) { return a.centerY < b.centerY; });
    std::vector<std::vector<Raw>> grouped;
    for (Raw& r : raw) {
        if (!grouped.empty()) {
            const Raw& head = grouped.back().front();
            if (std::abs(r.centerY - head.centerY) < 0.5 * std::min(r.height, head.height)) {
                grouped.back().push_back(r);
                continue;
            }
        }
        grouped.emplace_back();
        grouped.back().push_back(r);
    }
    OrderedLayout layout;
    layout.items.reserve(raw.size());
    layout.rows.reserve(grouped.size());
    for (int rowIndex = 0; rowIndex < static_cast<int>(grouped.size()); ++rowIndex) {
        std::vector<Raw>& group = grouped[static_cast<std::size_t>(rowIndex)];
        std::ranges::stable_sort(group, [](const Raw& a, const Raw& b) { return a.box.left() < b.box.left(); });
        VisualRow row;
        row.first = static_cast<int>(layout.items.size());
        row.count = static_cast<int>(group.size());
        row.top = group.front().box.top();
        row.bottom = group.front().box.bottom();
        for (const Raw& r : group) {
            row.top = std::min(row.top, r.box.top());
            row.bottom = std::max(row.bottom, r.box.bottom());
            layout.items.push_back({r.line, r.box, rowIndex});
        }
        layout.rows.push_back(row);
    }
    return layout;
}

std::optional<PickedLine> sliceLine(const RedactLine& line, const QRectF& box, double x0, double x1)
{
    const double left = std::min(x0, x1);
    const double right = std::max(x0, x1);
    const double t0 = (left - box.left()) / box.width();
    const double t1 = (right - box.left()) / box.width();
    if (t1 <= 0.0 || t0 >= 1.0)
        return std::nullopt;
    if ((t0 <= 0.02 && t1 >= 0.98) || line.chars.isEmpty())
        return PickedLine {box, line.text};
    int first = -1;
    int last = -1;
    double leftT = 1.0;
    double rightT = 0.0;
    for (const auto& [index, t] : line.chars) {
        if (t < t0 || t > t1 || index < 0 || index >= line.text.size())
            continue;
        first = first < 0 ? index : std::min(first, index);
        last = std::max(last, index);
        leftT = std::min<double>(leftT, t);
        rightT = std::max<double>(rightT, t);
    }
    if (first < 0)
        return std::nullopt;
    if (last + 1 < line.text.size() && line.text[last].isHighSurrogate() && line.text[last + 1].isLowSurrogate())
        ++last;
    const double half = 0.5 / static_cast<double>(std::max<qsizetype>(1, line.text.size()));
    const double l = std::max(0.0, leftT - half);
    const double r = std::min(1.0, rightT + half);
    return PickedLine {QRectF(box.left() + l * box.width(), box.top(), (r - l) * box.width(), box.height()),
        line.text.mid(first, last - first + 1)};
}

double squaredDistToRect(const QRectF& rect, QPointF point)
{
    const double dx = point.x() < rect.left() ? rect.left() - point.x() : point.x() > rect.right() ? point.x() - rect.right() : 0.0;
    const double dy = point.y() < rect.top() ? rect.top() - point.y() : point.y() > rect.bottom() ? point.y() - rect.bottom() : 0.0;
    return dx * dx + dy * dy;
}

int hitIndex(const OrderedLayout& layout, QPointF point, double padding)
{
    const double pad = std::max(0.0, padding);
    int best = -1;
    double bestScore = 0.0;
    for (int i = 0; i < static_cast<int>(layout.items.size()); ++i) {
        const QRectF& box = layout.items[static_cast<std::size_t>(i)].box;
        if (!box.adjusted(-pad, -pad, pad, pad).contains(point))
            continue;
        const double dist = squaredDistToRect(box, point);
        const double centerDist = std::hypot(point.x() - box.center().x(), point.y() - box.center().y());
        const double score = dist * 1000.0 + centerDist;
        if (best < 0 || score < bestScore) {
            best = i;
            bestScore = score;
        }
    }
    return best;
}

} // namespace

QList<PickedLine> allPickedLines(const QList<RedactLine>& lines)
{
    const OrderedLayout layout = orderLines(lines);
    QList<PickedLine> picked;
    picked.reserve(static_cast<qsizetype>(layout.items.size()));
    for (const OrderedLine& item : layout.items)
        picked.append({item.box, item.line->text});
    return picked;
}

bool hasTextAt(const QList<RedactLine>& lines, QPointF point, double padding)
{
    const double pad = std::max(0.0, padding);
    for (const RedactLine& line : lines) {
        if (line.text.isEmpty() || line.quad.size() < 4)
            continue;
        const QRectF box = line.quad.boundingRect();
        if (box.width() > 0 && box.height() > 0 && box.adjusted(-pad, -pad, pad, pad).contains(point))
            return true;
    }
    return false;
}

std::optional<PickedLine> pickedLineAt(const QList<RedactLine>& lines, QPointF point, double padding)
{
    const OrderedLayout layout = orderLines(lines);
    const int idx = hitIndex(layout, point, padding);
    if (idx < 0)
        return std::nullopt;
    const OrderedLine& item = layout.items[static_cast<std::size_t>(idx)];
    return PickedLine {item.box, item.line->text};
}

QList<PickedLine> pickedLines(const QList<RedactLine>& lines, const QRectF& selection)
{
    const QRectF sel = selection.normalized();
    const OrderedLayout layout = orderLines(lines);
    QList<PickedLine> picked;
    for (const OrderedLine& item : layout.items) {
        // Touched through a good part of its height, and along its length at all.
        const double top = std::max(item.box.top(), sel.top());
        const double bottom = std::min(item.box.bottom(), sel.bottom());
        if (bottom - top < item.box.height() * 0.4 || std::min(item.box.right(), sel.right()) <= std::max(item.box.left(), sel.left()))
            continue;
        if (auto part = sliceLine(*item.line, item.box, sel.left(), sel.right()))
            picked.append(std::move(*part));
    }
    return picked;
}

QList<PickedLine> pickedLinesFlow(const QList<RedactLine>& lines, QPointF from, QPointF to)
{
    const OrderedLayout layout = orderLines(lines);
    if (layout.items.empty())
        return {};
    const auto nearestItem = [&](QPointF p) {
        if (const int hit = hitIndex(layout, p, 2.0); hit >= 0)
            return hit;
        int best = 0;
        double bestDist = squaredDistToRect(layout.items[0].box, p);
        for (int i = 1; i < static_cast<int>(layout.items.size()); ++i) {
            const double d = squaredDistToRect(layout.items[static_cast<std::size_t>(i)].box, p);
            if (d < bestDist) {
                bestDist = d;
                best = i;
            }
        }
        return best;
    };
    const int anchorIdx = nearestItem(from);
    const int anchorRow = layout.items[static_cast<std::size_t>(anchorIdx)].row;
    const double anchorX = from.x();

    // Locate the active endpoint by row first, then horizontally on that row.
    // Slight vertical drift within one row height above the first or below the
    // last row still tracks `to.x()` so horizontal drags on a single line stay
    // steady; dragging clearly past the top/bottom takes to the very start/end.
    int activeIdx = anchorIdx;
    double activeX = to.x();
    const VisualRow& firstRow = layout.rows.front();
    const VisualRow& lastRow = layout.rows.back();
    if (to.y() < firstRow.top - firstRow.height()) {
        activeIdx = 0;
        activeX = layout.items.front().box.left();
    } else if (to.y() > lastRow.bottom + lastRow.height()) {
        activeIdx = static_cast<int>(layout.items.size()) - 1;
        activeX = layout.items.back().box.right();
    } else {
        int rowIdx = 0;
        double bestY = 1e18;
        for (int r = 0; r < static_cast<int>(layout.rows.size()); ++r) {
            const VisualRow& row = layout.rows[static_cast<std::size_t>(r)];
            const double dy = to.y() < row.top ? row.top - to.y() : to.y() > row.bottom ? to.y() - row.bottom : 0.0;
            const double tie = std::abs(to.y() - row.centerY()) * 1e-4;
            if (dy + tie < bestY) {
                bestY = dy + tie;
                rowIdx = r;
            }
        }
        const VisualRow& row = layout.rows[static_cast<std::size_t>(rowIdx)];
        const bool forward = rowIdx > anchorRow || (rowIdx == anchorRow && to.x() >= from.x());
        bool resolved = false;
        for (int i = row.first; i < row.first + row.count; ++i) {
            const QRectF& box = layout.items[static_cast<std::size_t>(i)].box;
            if (to.x() >= box.left() && to.x() <= box.right()) {
                activeIdx = i;
                activeX = to.x();
                resolved = true;
                break;
            }
        }
        if (!resolved) {
            const int lastInRow = row.first + row.count - 1;
            if (to.x() < layout.items[static_cast<std::size_t>(row.first)].box.left()) {
                activeIdx = row.first;
                activeX = layout.items[static_cast<std::size_t>(row.first)].box.left();
            } else if (to.x() > layout.items[static_cast<std::size_t>(lastInRow)].box.right()) {
                activeIdx = lastInRow;
                activeX = layout.items[static_cast<std::size_t>(lastInRow)].box.right();
            } else {
                // In a horizontal gap between two pieces on the same row.
                int leftPiece = row.first;
                for (int i = row.first; i < lastInRow; ++i) {
                    if (to.x() > layout.items[static_cast<std::size_t>(i)].box.right())
                        leftPiece = i;
                }
                if (forward) {
                    activeIdx = leftPiece;
                    activeX = layout.items[static_cast<std::size_t>(leftPiece)].box.right();
                } else {
                    activeIdx = leftPiece + 1;
                    activeX = layout.items[static_cast<std::size_t>(leftPiece + 1)].box.left();
                }
            }
        }
    }

    int startIdx = anchorIdx;
    double startX = anchorX;
    int endIdx = activeIdx;
    double endX = activeX;
    if (startIdx > endIdx || (startIdx == endIdx && startX > endX)) {
        std::swap(startIdx, endIdx);
        std::swap(startX, endX);
    }

    QList<PickedLine> picked;
    if (startIdx == endIdx) {
        const OrderedLine& item = layout.items[static_cast<std::size_t>(startIdx)];
        if (auto part = sliceLine(*item.line, item.box, startX, endX))
            picked.append(std::move(*part));
        return picked;
    }

    const OrderedLine& firstItem = layout.items[static_cast<std::size_t>(startIdx)];
    const OrderedLine& lastItem = layout.items[static_cast<std::size_t>(endIdx)];
    const bool multiRow = firstItem.row != lastItem.row;
    const double spanLeft = std::min({firstItem.box.left(), lastItem.box.left(), from.x(), to.x()});
    const double spanRight = std::max({firstItem.box.right(), lastItem.box.right(), from.x(), to.x()});

    for (int i = startIdx; i <= endIdx; ++i) {
        const OrderedLine& item = layout.items[static_cast<std::size_t>(i)];
        if (i == startIdx) {
            if (auto part = sliceLine(*item.line, item.box, startX, item.box.right()))
                picked.append(std::move(*part));
        } else if (i == endIdx) {
            if (auto part = sliceLine(*item.line, item.box, item.box.left(), endX))
                picked.append(std::move(*part));
        } else {
            if (multiRow && (item.box.right() <= spanLeft || item.box.left() >= spanRight))
                continue; // another column outside the drag's horizontal span
            picked.append({item.box, item.line->text});
        }
    }
    return picked;
}

QString pickedText(const QList<PickedLine>& picked)
{
    QString out;
    double lastY = 0;
    double lastHeight = 0;
    bool any = false;
    for (const PickedLine& p : picked) {
        if (any) {
            const bool sameRow = std::abs(p.box.center().y() - lastY) < 0.5 * std::min(p.box.height(), lastHeight);
            out += sameRow ? u" " : u"\n";
        }
        out += p.text;
        lastY = p.box.center().y();
        lastHeight = p.box.height();
        any = true;
    }
    return out;
}

} // namespace ws::capture
