#include "Geometry.h"
#include "FileNameTemplate.h"

#include <algorithm>
#include <cmath>
#include <tuple>

using namespace Qt::StringLiterals;

namespace ws::capture {

double bufferScale(int logicalSize, double dpr)
{
    if (logicalSize <= 0 || dpr <= 0)
        return dpr > 0 ? dpr : 1.0;
    return std::round(logicalSize * dpr) / logicalSize;
}

double toLogical(double physical, int logicalSize, double dpr)
{
    return physical / bufferScale(logicalSize, dpr);
}

namespace {

// Qt's rounding both ways (QSize / qreal and QSize * qreal round to nearest):
// the smallest buffer length at least `physical` that the native length of
// the same value gives again.
int wholeBufferLength(int physical, double dpr)
{
    if (physical <= 0 || dpr <= 0)
        return physical;
    int logical = static_cast<int>(std::lround(physical / dpr));
    if (std::lround(logical * dpr) < physical)
        ++logical; // 2400 px at 175 %: 1371 logical is only 2399
    return static_cast<int>(std::lround(logical * dpr));
}

} // namespace

QSize wholeBufferSize(QSize physical, double dpr)
{
    return {wholeBufferLength(physical.width(), dpr), wholeBufferLength(physical.height(), dpr)};
}

int toPhysical(double logical, double dpr)
{
    // Qt's logical position is the native one divided by the DPR: the
    // product is a whole number up to rounding errors.
    return static_cast<int>(std::floor(logical * dpr + 0.5));
}

QRect spanRect(QPoint a, QPoint b)
{
    const int left = std::min(a.x(), b.x());
    const int top = std::min(a.y(), b.y());
    const int right = std::max(a.x(), b.x());
    const int bottom = std::max(a.y(), b.y());
    return QRect(left, top, right - left + 1, bottom - top + 1);
}

QRect moveInto(QRect r, const QRect& bounds)
{
    r.setWidth(std::min(r.width(), bounds.width()));
    r.setHeight(std::min(r.height(), bounds.height()));
    r.moveLeft(std::clamp(r.left(), bounds.left(), bounds.left() + bounds.width() - r.width()));
    r.moveTop(std::clamp(r.top(), bounds.top(), bounds.top() + bounds.height() - r.height()));
    return r;
}

Handle handleAt(const QRect& selection, QPoint p, int reach)
{
    if (selection.isEmpty())
        return Handle::None;
    // Edges as the lines between pixels: left of the first column, right of
    // the last one.
    const int left = selection.left();
    const int right = selection.left() + selection.width();
    const int top = selection.top();
    const int bottom = selection.top() + selection.height();
    // A pixel is "at" an edge line when the line is within reach of its centre.
    const double x = p.x() + 0.5;
    const double y = p.y() + 0.5;
    const bool inX = x >= left - reach && x <= right + reach;
    const bool inY = y >= top - reach && y <= bottom + reach;
    if (!inX || !inY)
        return Handle::None;
    const bool nearLeft = std::abs(x - left) <= reach;
    const bool nearRight = std::abs(x - right) <= reach;
    const bool nearTop = std::abs(y - top) <= reach;
    const bool nearBottom = std::abs(y - bottom) <= reach;
    // A tiny selection: the nearer edge wins.
    const bool l = nearLeft && (!nearRight || std::abs(x - left) <= std::abs(x - right));
    const bool r = nearRight && !l;
    const bool t = nearTop && (!nearBottom || std::abs(y - top) <= std::abs(y - bottom));
    const bool b = nearBottom && !t;
    if (l && t)
        return Handle::TopLeft;
    if (r && t)
        return Handle::TopRight;
    if (l && b)
        return Handle::BottomLeft;
    if (r && b)
        return Handle::BottomRight;
    if (l)
        return Handle::Left;
    if (r)
        return Handle::Right;
    if (t)
        return Handle::Top;
    if (b)
        return Handle::Bottom;
    return selection.contains(p) ? Handle::Move : Handle::None;
}

Handle handleTowards(const QRect& selection, QPoint p)
{
    const bool left = p.x() < selection.left();
    const bool right = p.x() >= selection.left() + selection.width();
    const bool above = p.y() < selection.top();
    const bool below = p.y() >= selection.top() + selection.height();
    if (above)
        return left ? Handle::TopLeft : right ? Handle::TopRight : Handle::Top;
    if (below)
        return left ? Handle::BottomLeft : right ? Handle::BottomRight : Handle::Bottom;
    return left ? Handle::Left : right ? Handle::Right : Handle::None;
}

QRect dragHandle(const QRect& start, Handle handle, QPoint delta, const QRect& bounds)
{
    if (handle == Handle::None)
        return start;
    if (handle == Handle::Move)
        return moveInto(start.translated(delta), bounds);
    // Edge lines (exclusive right and bottom), each kept on the screen.
    const int minX = bounds.left();
    const int maxX = bounds.left() + bounds.width();
    const int minY = bounds.top();
    const int maxY = bounds.top() + bounds.height();
    int left = start.left();
    int right = start.left() + start.width();
    int top = start.top();
    int bottom = start.top() + start.height();
    const bool movesLeft = handle == Handle::Left || handle == Handle::TopLeft || handle == Handle::BottomLeft;
    const bool movesRight = handle == Handle::Right || handle == Handle::TopRight || handle == Handle::BottomRight;
    const bool movesTop = handle == Handle::Top || handle == Handle::TopLeft || handle == Handle::TopRight;
    const bool movesBottom = handle == Handle::Bottom || handle == Handle::BottomLeft || handle == Handle::BottomRight;
    if (movesLeft)
        left = std::clamp(left + delta.x(), minX, maxX);
    if (movesRight)
        right = std::clamp(right + delta.x(), minX, maxX);
    if (movesTop)
        top = std::clamp(top + delta.y(), minY, maxY);
    if (movesBottom)
        bottom = std::clamp(bottom + delta.y(), minY, maxY);
    if (left > right)
        std::swap(left, right);
    if (top > bottom)
        std::swap(top, bottom);
    // At least one pixel, grown away from the screen's edge.
    if (right == left) {
        if (right < maxX)
            ++right;
        else
            --left;
    }
    if (bottom == top) {
        if (bottom < maxY)
            ++bottom;
        else
            --top;
    }
    return QRect(left, top, right - left, bottom - top);
}

QRect nudge(const QRect& r, int dx, int dy, bool resize, const QRect& bounds)
{
    if (r.isEmpty())
        return r;
    if (!resize)
        return moveInto(r.translated(dx, dy), bounds);
    const int maxRight = bounds.left() + bounds.width();
    const int maxBottom = bounds.top() + bounds.height();
    const int right = std::clamp(r.left() + r.width() + dx, r.left() + 1, maxRight);
    const int bottom = std::clamp(r.top() + r.height() + dy, r.top() + 1, maxBottom);
    return QRect(r.left(), r.top(), right - r.left(), bottom - r.top());
}

// ---- a selection of a size typed in or chosen ---------------------------------

namespace {

int scaled(int length, int from, int to)
{
    return std::max(1, static_cast<int>(std::llround(static_cast<double>(length) * to / from)));
}

bool movesLeft(Handle h) { return h == Handle::Left || h == Handle::TopLeft || h == Handle::BottomLeft; }
bool movesRight(Handle h) { return h == Handle::Right || h == Handle::TopRight || h == Handle::BottomRight; }
bool movesTop(Handle h) { return h == Handle::Top || h == Handle::TopLeft || h == Handle::TopRight; }
bool movesBottom(Handle h) { return h == Handle::Bottom || h == Handle::BottomLeft || h == Handle::BottomRight; }

// A rectangle of `size` with a corner on the lines x and y (between pixels),
// lying right of and below them, or left of and above (`towards...` false).
QRect fromCorner(int x, int y, QSize size, bool towardsRight, bool towardsBottom)
{
    return QRect(towardsRight ? x : x - size.width(), towardsBottom ? y : y - size.height(), size.width(), size.height());
}

// The shape's side that makes the larger rectangle leads.
Qt::Orientation widerLead(QSize size, QSize ratio)
{
    return static_cast<qint64>(size.width()) * ratio.height() >= static_cast<qint64>(size.height()) * ratio.width()
        ? Qt::Horizontal : Qt::Vertical;
}

} // namespace

QSize ratioSize(QSize size, QSize ratio, Qt::Orientation lead, QSize most)
{
    most = most.expandedTo(QSize(1, 1));
    if (ratio.isEmpty())
        return size.expandedTo(QSize(1, 1)).boundedTo(most);
    int width = std::max(1, size.width());
    int height = std::max(1, size.height());
    if (lead == Qt::Horizontal)
        height = scaled(width, ratio.width(), ratio.height());
    else
        width = scaled(height, ratio.height(), ratio.width());
    if (width > most.width()) {
        width = most.width();
        height = scaled(width, ratio.width(), ratio.height());
    }
    if (height > most.height()) {
        height = most.height();
        width = std::min(most.width(), scaled(height, ratio.height(), ratio.width()));
    }
    return QSize(width, height);
}

QRect resized(const QRect& r, QSize size, const QRect& bounds)
{
    return moveInto(QRect(r.topLeft(), size.expandedTo(QSize(1, 1))), bounds);
}

QRect sizedAround(QPoint centre, QSize size, const QRect& bounds)
{
    size = size.expandedTo(QSize(1, 1));
    return moveInto(QRect(centre.x() - size.width() / 2, centre.y() - size.height() / 2, size.width(), size.height()), bounds);
}

QRect keepRatio(const QRect& dragged, const QRect& start, Handle handle, QSize ratio, const QRect& bounds)
{
    if (ratio.isEmpty() || handle == Handle::None || handle == Handle::Move)
        return dragged;
    const int maxX = bounds.left() + bounds.width();
    const int maxY = bounds.top() + bounds.height();
    const bool across = movesLeft(handle) || movesRight(handle);
    const bool down = movesTop(handle) || movesBottom(handle);
    // The edge lines that stay, and the side of them the selection is on now
    // (the other one once the drag passed them).
    const int fixedX = movesLeft(handle) ? start.left() + start.width() : start.left();
    const int fixedY = movesTop(handle) ? start.top() + start.height() : start.top();
    const bool towardsRight = dragged.left() >= fixedX;
    const bool towardsBottom = dragged.top() >= fixedY;
    const int roomX = towardsRight ? maxX - fixedX : fixedX - bounds.left();
    const int roomY = towardsBottom ? maxY - fixedY : fixedY - bounds.top();
    if (across && down) {
        const QSize size = ratioSize(dragged.size(), ratio, widerLead(dragged.size(), ratio), QSize(roomX, roomY));
        return fromCorner(fixedX, fixedY, size, towardsRight, towardsBottom);
    }
    if (across) {
        const QSize size = ratioSize(dragged.size(), ratio, Qt::Horizontal, QSize(roomX, bounds.height()));
        const int top = start.top() + (start.height() - size.height()) / 2;
        return moveInto(QRect(towardsRight ? fixedX : fixedX - size.width(), top, size.width(), size.height()), bounds);
    }
    const QSize size = ratioSize(dragged.size(), ratio, Qt::Vertical, QSize(bounds.width(), roomY));
    const int left = start.left() + (start.width() - size.width()) / 2;
    return moveInto(QRect(left, towardsBottom ? fixedY : fixedY - size.height(), size.width(), size.height()), bounds);
}

QRect grownTo(const QRect& selection, QPoint p, QSize ratio, const QRect& bounds)
{
    const Handle handle = handleTowards(selection, p);
    if (handle == Handle::None)
        return selection;
    // Edge lines: the left and top ones go to the pixel, the right and bottom ones past it.
    const QPoint delta(movesLeft(handle) ? p.x() - selection.left() : p.x() + 1 - (selection.left() + selection.width()),
        movesTop(handle) ? p.y() - selection.top() : p.y() + 1 - (selection.top() + selection.height()));
    return keepRatio(dragHandle(selection, handle, delta, bounds), selection, handle, ratio, bounds);
}

QRect spanRatio(QPoint from, QPoint to, QSize ratio, const QRect& bounds)
{
    const QRect span = spanRect(from, to);
    if (ratio.isEmpty())
        return span;
    // `from` is a pixel in the selection: the corner is the line on its far side.
    const bool towardsRight = to.x() >= from.x();
    const bool towardsBottom = to.y() >= from.y();
    const int x = towardsRight ? from.x() : from.x() + 1;
    const int y = towardsBottom ? from.y() : from.y() + 1;
    const QSize room(towardsRight ? bounds.left() + bounds.width() - x : x - bounds.left(),
        towardsBottom ? bounds.top() + bounds.height() - y : y - bounds.top());
    return fromCorner(x, y, ratioSize(span.size(), ratio, widerLead(span.size(), ratio), room), towardsRight, towardsBottom);
}

QRect nudgeRatio(const QRect& r, int dx, int dy, QSize ratio, const QRect& bounds)
{
    if (r.isEmpty() || ratio.isEmpty() || (dx == 0 && dy == 0))
        return nudge(r, dx, dy, true, bounds);
    const QSize room(bounds.left() + bounds.width() - r.left(), bounds.top() + bounds.height() - r.top());
    const QSize asked(r.width() + dx, r.height() + dy);
    return QRect(r.topLeft(), ratioSize(asked, ratio, dx != 0 ? Qt::Horizontal : Qt::Vertical, room));
}

QRect expandRect(const QRect& r, int delta, QSize ratio, const QRect& bounds)
{
    if (r.isEmpty() || delta == 0 || bounds.isEmpty())
        return r;
    if (!ratio.isEmpty()) {
        const QSize asked(std::max(1, r.width() + 2 * delta), std::max(1, r.height() + 2 * delta));
        const Qt::Orientation lead = ratio.width() >= ratio.height() ? Qt::Horizontal : Qt::Vertical;
        const QSize size = ratioSize(asked, ratio, lead, bounds.size());
        const int left = r.left() + (r.width() - size.width()) / 2;
        const int top = r.top() + (r.height() - size.height()) / 2;
        return moveInto(QRect(left, top, size.width(), size.height()), bounds);
    }
    const int minX = bounds.left();
    const int maxX = bounds.left() + bounds.width();
    const int minY = bounds.top();
    const int maxY = bounds.top() + bounds.height();
    int left = r.left();
    int right = r.left() + r.width();
    int top = r.top();
    int bottom = r.top() + r.height();
    if (delta > 0) {
        // Each edge stops at the screen edge on its own without shifting the element inside.
        left = std::max(minX, left - delta);
        right = std::min(maxX, right + delta);
        top = std::max(minY, top - delta);
        bottom = std::min(maxY, bottom + delta);
    } else {
        const int newW = std::max(1, r.width() + 2 * delta);
        const int newH = std::max(1, r.height() + 2 * delta);
        left = std::clamp(r.left() + (r.width() - newW) / 2, minX, maxX - 1);
        right = std::min(maxX, left + newW);
        top = std::clamp(r.top() + (r.height() - newH) / 2, minY, maxY - 1);
        bottom = std::min(maxY, top + newH);
    }
    return QRect(left, top, right - left, bottom - top);
}

QRect dragHandleSymmetric(const QRect& start, Handle handle, QPoint delta, QSize ratio, const QRect& bounds)
{
    if (handle == Handle::None || handle == Handle::Move)
        return dragHandle(start, handle, delta, bounds);
    const int minX = bounds.left();
    const int maxX = bounds.left() + bounds.width();
    const int minY = bounds.top();
    const int maxY = bounds.top() + bounds.height();
    int left = start.left();
    int right = start.left() + start.width();
    int top = start.top();
    int bottom = start.top() + start.height();
    const bool across = movesLeft(handle) || movesRight(handle);
    const bool down = movesTop(handle) || movesBottom(handle);
    if (across) {
        const int outX = movesRight(handle) ? delta.x() : -delta.x();
        left = std::clamp(left - outX, minX, maxX);
        right = std::clamp(right + outX, minX, maxX);
        if (left > right)
            std::swap(left, right);
        if (right == left) {
            if (right < maxX)
                ++right;
            else
                --left;
        }
    }
    if (down) {
        const int outY = movesBottom(handle) ? delta.y() : -delta.y();
        top = std::clamp(top - outY, minY, maxY);
        bottom = std::clamp(bottom + outY, minY, maxY);
        if (top > bottom)
            std::swap(top, bottom);
        if (bottom == top) {
            if (bottom < maxY)
                ++bottom;
            else
                --top;
        }
    }
    const QRect rect(left, top, right - left, bottom - top);
    if (ratio.isEmpty())
        return rect;
    const Qt::Orientation lead = across && down ? widerLead(rect.size(), ratio)
        : across                                ? Qt::Horizontal
                                                : Qt::Vertical;
    const QSize size = ratioSize(rect.size(), ratio, lead, bounds.size());
    const int cxLeft = start.left() + (start.width() - size.width()) / 2;
    const int cyTop = start.top() + (start.height() - size.height()) / 2;
    return moveInto(QRect(cxLeft, cyTop, size.width(), size.height()), bounds);
}

int cursorFor(Handle handle)
{
    switch (handle) {
    case Handle::Move:
        return Qt::SizeAllCursor;
    case Handle::Left:
    case Handle::Right:
        return Qt::SizeHorCursor;
    case Handle::Top:
    case Handle::Bottom:
        return Qt::SizeVerCursor;
    case Handle::TopLeft:
    case Handle::BottomRight:
        return Qt::SizeFDiagCursor;
    case Handle::TopRight:
    case Handle::BottomLeft:
        return Qt::SizeBDiagCursor;
    case Handle::None:
        break;
    }
    return Qt::CrossCursor;
}

namespace {

int clampStart(int start, int length, int lower, int upperExclusive)
{
    return std::max(lower, std::min(start, upperExclusive - length));
}

} // namespace

ToolbarPlace placeToolbar(const QRect& selection, QSize bar, const QRect& screen, int gap)
{
    ToolbarPlace place;
    const int screenRight = screen.left() + screen.width();
    const int screenBottom = screen.top() + screen.height();
    const int selRight = selection.left() + selection.width();
    const int selBottom = selection.top() + selection.height();
    const int x = clampStart(selRight - bar.width(), bar.width(), screen.left(), screenRight);
    int y = selBottom + gap;
    if (y + bar.height() <= screenBottom) {
        place.where = ToolbarPlace::Below;
    } else if (selection.top() - gap - bar.height() >= screen.top()) {
        place.where = ToolbarPlace::Above;
        y = selection.top() - gap - bar.height();
    } else {
        place.where = ToolbarPlace::Inside;
        y = clampStart(selBottom - gap - bar.height(), bar.height(), screen.top(), screenBottom);
    }
    place.topLeft = QPoint(x, y);
    return place;
}

QRect subtractTaskbar(const QRect& screen, const QRect& bar)
{
    const QRect hit = screen.intersected(bar);
    if (screen.isEmpty() || hit.isEmpty() || hit == screen)
        return screen;
    QRect free = screen;
    if (hit.width() >= hit.height()) {
        if (hit.bottom() == screen.bottom() && hit.top() > screen.top())
            free = QRect(screen.left(), screen.top(), screen.width(), hit.top() - screen.top());
        else if (hit.top() == screen.top() && hit.bottom() < screen.bottom())
            free = QRect(screen.left(), hit.bottom() + 1, screen.width(), screen.bottom() - hit.bottom());
    } else {
        if (hit.left() == screen.left() && hit.right() < screen.right())
            free = QRect(hit.right() + 1, screen.top(), screen.right() - hit.right(), screen.height());
        else if (hit.right() == screen.right() && hit.left() > screen.left())
            free = QRect(screen.left(), screen.top(), hit.left() - screen.left(), screen.height());
    }
    return free.width() >= 100 && free.height() >= 100 ? free : screen;
}

QPoint placeLongCapturePanel(const QRect& selection, QSize panel, const QRect& screen, int gap)
{
    ToolbarPlace place = placeToolbar(selection, panel, screen, gap);
    if (place.where == ToolbarPlace::Inside)
        place.topLeft.setY(clampStart(selection.top() + gap, panel.height(), screen.top(), screen.top() + screen.height()));
    return place.topLeft;
}

std::array<QRect, 4> longCaptureBorder(const QRect& selection, const QRect& screen, int thickness)
{
    if (selection.isEmpty() || screen.isEmpty())
        return {};
    const int t = std::max(1, thickness);
    const QRect outer = selection.adjusted(-t, -t, t, t).intersected(screen);
    return {QRect(outer.left(), outer.top(), outer.width(), t),
        QRect(outer.left(), outer.bottom() + 1 - t, outer.width(), t),
        QRect(outer.left(), outer.top() + t, t, outer.height() - 2 * t),
        QRect(outer.right() + 1 - t, outer.top() + t, t, outer.height() - 2 * t)};
}

QPoint placeSizeLabel(const QRect& selection, QSize label, const QRect& screen, int gap, const QRect& avoid)
{
    const int screenRight = screen.left() + screen.width();
    const int screenBottom = screen.top() + screen.height();
    const int selRight = selection.left() + selection.width();
    const int selBottom = selection.top() + selection.height();
    const int x = clampStart(selection.left(), label.width(), screen.left(), screenRight);
    const int y = clampStart(selection.top(), label.height(), screen.top(), screenBottom);
    // Outside the selection, nearest its top left corner first.
    const QPoint outside[] {
        {x, selection.top() - gap - label.height()}, // above
        {x, selBottom + gap}, // below
        {selection.left() - gap - label.width(), y}, // on its left
        {selRight + gap, y}, // on its right
    };
    for (const QPoint& at : outside) {
        const QRect box(at, label);
        if (screen.contains(box) && !box.intersects(selection) && !box.intersects(avoid))
            return at;
    }
    return QPoint(x, clampStart(selection.top() + gap, label.height(), screen.top(), screenBottom));
}

QPoint placeMagnifier(QPoint cursor, QSize box, const QRect& screen, int offset)
{
    const int screenRight = screen.left() + screen.width();
    const int screenBottom = screen.top() + screen.height();
    int x = cursor.x() + 1 + offset;
    if (x + box.width() > screenRight)
        x = cursor.x() - offset - box.width();
    int y = cursor.y() + 1 + offset;
    if (y + box.height() > screenBottom)
        y = cursor.y() - offset - box.height();
    return QPoint(clampStart(x, box.width(), screen.left(), screenRight),
        clampStart(y, box.height(), screen.top(), screenBottom));
}

std::vector<QRect> hitChain(const std::vector<QRect>& windows, const std::function<std::vector<QRect>(std::size_t)>& children,
    QPoint p, const QRect& screen)
{
    std::vector<QRect> chain;
    if (!screen.contains(p))
        return chain;
    const auto add = [&chain](const QRect& r) {
        if (!r.isEmpty() && (chain.empty() || chain.back() != r))
            chain.push_back(r);
    };
    for (std::size_t i = 0; i < windows.size(); ++i) {
        const QRect window = windows[i].intersected(screen);
        if (!window.contains(p))
            continue;
        std::vector<QRect> inside;
        if (children) {
            for (const QRect& c : children(i)) {
                const QRect cut = c.intersected(window);
                if (cut.contains(p) && cut != window)
                    inside.push_back(cut);
            }
        }
        std::ranges::stable_sort(inside, [](const QRect& a, const QRect& b) {
            return qint64(a.width()) * a.height() < qint64(b.width()) * b.height();
        });
        for (const QRect& c : inside)
            add(c);
        add(window);
        break; // the topmost window there hides the rest
    }
    add(screen);
    return chain;
}

QString screenshotFileName(const QDateTime& when, const std::function<bool(const QString&)>& taken,
    const QString& nameFormat, QSize imageSize, const QString& sourceApp)
{
    return uniqueScreenshotFileName(nameFormat, {when, imageSize, sourceApp}, taken);
}

QString colorHex(QRgb color)
{
    return u"#%1%2%3"_s.arg(qRed(color), 2, 16, QChar(u'0'))
        .arg(qGreen(color), 2, 16, QChar(u'0'))
        .arg(qBlue(color), 2, 16, QChar(u'0'))
        .toUpper();
}

// ---- pins ---------------------------------------------------------------------

const std::vector<double>& zoomSteps()
{
    // A notch never grows or shrinks the picture by much more than a tenth
    // (#164: 200% to 300% in one notch felt like a jump). In percent: 5 up to
    // 60, 10 up to 300, 20 up to 600, 50 up to 800 - every whole multiple
    // (3x … 8x: each pixel a crisp square) and 100% are on the way. Built
    // from whole percents, so 100% is exactly 1.0.
    static const std::vector<double> steps = [] {
        std::vector<double> all;
        int percent = 10;
        while (percent <= 800) {
            all.push_back(percent / 100.0);
            percent += percent < 60 ? 5 : percent < 300 ? 10 : percent < 600 ? 20 : 50;
        }
        return all;
    }();
    return steps;
}

double nextZoom(double zoom, int steps, double maxZoom, double minZoom)
{
    const std::vector<double>& all = zoomSteps();
    constexpr double eps = 1e-6;
    double z = zoom;
    for (; steps > 0; --steps) {
        const auto up = std::ranges::find_if(all, [z](double s) { return s > z + eps; });
        if (up == all.end() || *up > maxZoom + eps)
            break;
        z = *up;
    }
    for (; steps < 0; ++steps) {
        const auto down = std::ranges::find_if(all.rbegin(), all.rend(), [z](double s) { return s < z - eps; });
        if (down == all.rend()) {
            if (minZoom > 0 && minZoom < z - eps)
                z = minZoom; // fitted below the smallest step: one notch reaches it
            break;
        }
        z = *down;
    }
    return z;
}

double maxZoom(QSize image, qint64 budgetPixels)
{
    const double area = std::max<qint64>(1, qint64(image.width()) * image.height());
    return std::clamp(std::sqrt(static_cast<double>(budgetPixels) / area), 1.0, 8.0);
}

QSize zoomedSize(QSize image, double zoom)
{
    if (std::abs(zoom - 1.0) < 1e-9)
        return image;
    return QSize(std::max(1, static_cast<int>(std::lround(image.width() * zoom))),
        std::max(1, static_cast<int>(std::lround(image.height() * zoom))));
}

double fitZoom(QSize image, QSize room)
{
    if (image.isEmpty() || room.isEmpty())
        return 1.0;
    const double roomWidth = room.width() * 0.9;
    const double roomHeight = room.height() * 0.9;
    return std::clamp((std::min)({1.0, roomWidth / image.width(), roomHeight / image.height()}), 0.01, 1.0);
}

QSize pinRoomSize(QSize room)
{
    if (room.isEmpty())
        return {};
    return QSize(std::max(1, static_cast<int>(std::lround(room.width() * 0.9))),
        std::max(1, static_cast<int>(std::lround(room.height() * 0.9))));
}

bool isLongPicture(QSize image, QSize room)
{
    if (image.isEmpty() || room.isEmpty())
        return false;
    const double across = (std::min)(1.0, room.width() * 0.9 / image.width());
    const double down = (std::min)(1.0, room.height() * 0.9 / image.height());
    const double whole = (std::min)(across, down);
    const double shortSide = (std::max)(across, down);
    return whole < 0.5 && shortSide >= whole * 2.0;
}

double pinInitialZoom(QSize image, QSize room)
{
    if (image.isEmpty() || room.isEmpty())
        return 1.0;
    if (isLongPicture(image, room)) {
        const double across = (std::min)(1.0, room.width() * 0.9 / image.width());
        const double down = (std::min)(1.0, room.height() * 0.9 / image.height());
        return std::clamp((std::max)(across, down), 0.01, 1.0);
    }
    return fitZoom(image, room);
}

QPoint zoomAbout(QPoint origin, QPoint cursor, double oldZoom, double newZoom)
{
    if (oldZoom <= 0 || newZoom <= 0)
        return origin;
    // The picture's point under the cursor, in its own pixels (the cursor is
    // at the middle of a screen pixel).
    const double px = (cursor.x() + 0.5 - origin.x()) / oldZoom;
    const double py = (cursor.y() + 0.5 - origin.y()) / oldZoom;
    return QPoint(static_cast<int>(std::lround(cursor.x() + 0.5 - px * newZoom)),
        static_cast<int>(std::lround(cursor.y() + 0.5 - py * newZoom)));
}

QPoint fitOrigin(QPoint origin, QSize image, double zoom, QPoint anchor, const QRect& work)
{
    QPoint at = zoomAbout(origin, anchor, 1.0, zoom);
    const QSize shown = zoomedSize(image, zoom);
    at.setX(std::clamp(at.x(), work.left(), (std::max)(work.left(), work.right() + 1 - shown.width())));
    at.setY(std::clamp(at.y(), work.top(), (std::max)(work.top(), work.bottom() + 1 - shown.height())));
    return at;
}

double nextOpacity(double opacity, int steps)
{
    const long tenths = std::lround(opacity * 10) + steps;
    return std::clamp(tenths, 1L, 10L) / 10.0;
}

bool pinLetsMouseThrough(bool clickThrough, bool ctrlDown, bool cursorOver, bool busy)
{
    return clickThrough && !busy && !(ctrlDown && cursorOver);
}

namespace {

struct OuterCorners {
    double tl = 0;
    double tr = 0;
    double bl = 0;
    double br = 0;
};

OuterCorners clampOuterCorners(const PinFrame& frame, int width, int height, const PinFrame::Corners& corners)
{
    const double maxOuter = std::min(width - 2 * frame.shadow, height - 2 * frame.shadow) * 0.5;
    const auto radius = [&](double r) { return r > 0.0 ? std::min(r + frame.border, maxOuter) : 0.0; };
    return {radius(corners.tl), radius(corners.tr), radius(corners.bl), radius(corners.br)};
}

// Signed distance from pixel centre (px, py) to the rounded outer border box
// [shadow, width - shadow] x [shadow, height - shadow]: positive outside, negative inside.
double outerBorderDistance(double px, double py, int shadow, int width, int height, const OuterCorners& o)
{
    const double left = shadow;
    const double top = shadow;
    const double right = width - shadow;
    const double bottom = height - shadow;
    if (o.tl > 0.0 && px < left + o.tl && py < top + o.tl)
        return std::hypot(left + o.tl - px, top + o.tl - py) - o.tl;
    if (o.tr > 0.0 && px > right - o.tr && py < top + o.tr)
        return std::hypot(px - (right - o.tr), top + o.tr - py) - o.tr;
    if (o.bl > 0.0 && px < left + o.bl && py > bottom - o.bl)
        return std::hypot(left + o.bl - px, py - (bottom - o.bl)) - o.bl;
    if (o.br > 0.0 && px > right - o.br && py > bottom - o.br)
        return std::hypot(px - (right - o.br), py - (bottom - o.br)) - o.br;
    const double dx = std::max(left - px, px - right);
    const double dy = std::max(top - py, py - bottom);
    if (dx > 0.0 || dy > 0.0)
        return std::hypot(std::max(0.0, dx), std::max(0.0, dy));
    return std::max(dx, dy);
}

} // namespace

void PinFrame::paintShadow(QImage& canvas, const Corners& corners) const
{
    const int width = canvas.width();
    const int height = canvas.height();
    if (shadow < 1 || width <= 2 * shadow || height <= 2 * shadow)
        return;

    constexpr double kShade = 150 / 255.0;
    constexpr double kGlow = 190 / 255.0;
    const double glowReach = shadow * 5 / 8.0;

    if (!corners.any()) {
        // Coverage of a straight edge blurred over `reach` pixels either way.
        // Multiplying the horizontal and vertical coverage makes each corner fade
        // on both axes.
        const auto coverage = [this](int extent, double reach) {
            const auto edge = [this, reach](int coordinate) {
                const double t = std::clamp((coordinate + 0.5 - shadow + reach) / (2 * reach), 0.0, 1.0);
                return t * t * (3.0 - 2.0 * t);
            };
            std::vector<double> along(extent);
            for (int pos = 0; pos < extent; ++pos)
                along[pos] = edge(pos) - edge(pos - (extent - 2 * shadow));
            return along;
        };
        // Black is nothing on a dark page (GitHub #821): a narrower glow lies over
        // it. What is behind is not asked: over white the shadow shows, over black
        // the glow, over a middle grey a light rim and the shadow outside it.
        const std::vector<double> shadeX = coverage(width, shadow);
        const std::vector<double> shadeY = coverage(height, shadow);
        const std::vector<double> glowX = coverage(width, glowReach);
        const std::vector<double> glowY = coverage(height, glowReach);
        for (int y = 0; y < height; ++y) {
            auto* row = reinterpret_cast<QRgb*>(canvas.scanLine(y));
            const auto paint = [&](int from, int to) {
                for (int x = from; x < to; ++x) {
                    const double shade = kShade * shadeX[x] * shadeY[y];
                    const double glow = kGlow * glowX[x] * glowY[y];
                    const int light = qRound(255 * glow);
                    row[x] = qRgba(light, light, light, qRound(255 * (glow + shade * (1 - glow))));
                }
            };
            if (y < shadow || y >= height - shadow) {
                paint(0, width);
            } else {
                paint(0, shadow);
                paint(width - shadow, width);
            }
        }
        return;
    }

    const OuterCorners o = clampOuterCorners(*this, width, height, corners);
    const int topBand = shadow + static_cast<int>(std::ceil(std::max(o.tl, o.tr)));
    const int botBand = shadow + static_cast<int>(std::ceil(std::max(o.bl, o.br)));
    const int tlX = shadow + static_cast<int>(std::ceil(o.tl));
    const int trX = shadow + static_cast<int>(std::ceil(o.tr));
    const int blX = shadow + static_cast<int>(std::ceil(o.bl));
    const int brX = shadow + static_cast<int>(std::ceil(o.br));
    const auto smooth = [](double dist, double reach) {
        const double t = std::clamp((reach - dist) / (2.0 * reach), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    };
    for (int y = 0; y < height; ++y) {
        auto* row = reinterpret_cast<QRgb*>(canvas.scanLine(y));
        const double py = y + 0.5;
        const auto paint = [&](int from, int to) {
            from = std::clamp(from, 0, width);
            to = std::clamp(to, from, width);
            for (int x = from; x < to; ++x) {
                const double d = outerBorderDistance(x + 0.5, py, shadow, width, height, o);
                if (d <= -0.5 || d >= shadow)
                    continue;
                const double shade = kShade * smooth(d, shadow);
                const double glow = kGlow * smooth(d, glowReach);
                const int light = qRound(255.0 * glow);
                row[x] = qRgba(light, light, light, qRound(255.0 * (glow + shade * (1.0 - glow))));
            }
        };
        if (y < shadow || y >= height - shadow) {
            paint(0, width);
        } else {
            const int leftTo = (y < topBand ? tlX : shadow);
            const int rightFrom = width - (y < topBand ? trX : shadow);
            const int leftToBot = (y >= height - botBand ? blX : shadow);
            const int rightFromBot = width - (y >= height - botBand ? brX : shadow);
            const int leftEnd = std::max(leftTo, leftToBot);
            const int rightStart = std::min(rightFrom, rightFromBot);
            if (leftEnd >= rightStart) {
                paint(0, width);
            } else {
                paint(0, leftEnd);
                paint(rightStart, width);
            }
        }
    }
}

void PinFrame::paintBorder(QImage& canvas, const Corners& corners, const QColor& color) const
{
    const int width = canvas.width();
    const int height = canvas.height();
    if (border < 1 || width <= 2 * shadow || height <= 2 * shadow)
        return;

    const OuterCorners o = clampOuterCorners(*this, width, height, corners);
    const int br = color.red();
    const int bg = color.green();
    const int bb = color.blue();
    const QRgb opaque = qRgba(br, bg, bb, 255);
    const int topBand = shadow + static_cast<int>(std::ceil(std::max(o.tl, o.tr))) + 1;
    const int botBand = shadow + static_cast<int>(std::ceil(std::max(o.bl, o.br))) + 1;
    const int tlX = shadow + static_cast<int>(std::ceil(o.tl)) + 1;
    const int trX = shadow + static_cast<int>(std::ceil(o.tr)) + 1;
    const int blX = shadow + static_cast<int>(std::ceil(o.bl)) + 1;
    const int brX = shadow + static_cast<int>(std::ceil(o.br)) + 1;

    for (int y = shadow; y < height - shadow; ++y) {
        auto* row = reinterpret_cast<QRgb*>(canvas.scanLine(y));
        const double py = y + 0.5;
        const auto paint = [&](int from, int to) {
            from = std::clamp(from, shadow, width - shadow);
            to = std::clamp(to, from, width - shadow);
            for (int x = from; x < to; ++x) {
                const double d = outerBorderDistance(x + 0.5, py, shadow, width, height, o);
                if (d <= -border - 0.5 || d >= 0.5)
                    continue;
                const double cov = std::clamp(0.5 - d, 0.0, 1.0);
                if (cov >= 1.0) {
                    row[x] = opaque;
                } else if (cov > 0.0) {
                    const int sa = qRound(255.0 * cov);
                    const int inv = 255 - sa;
                    const QRgb dst = row[x];
                    const int r = (br * sa + qRed(dst) * inv + 127) / 255;
                    const int g = (bg * sa + qGreen(dst) * inv + 127) / 255;
                    const int b = (bb * sa + qBlue(dst) * inv + 127) / 255;
                    const int a = sa + (qAlpha(dst) * inv + 127) / 255;
                    row[x] = qRgba(std::min(255, r), std::min(255, g), std::min(255, b), std::min(255, a));
                }
            }
        };
        if (y < shadow + border || y >= height - shadow - border) {
            paint(shadow, width - shadow);
        } else {
            const int leftEnd = std::max({shadow + border, y < topBand ? tlX : shadow + border, y >= height - botBand ? blX : shadow + border});
            const int rightStart = std::min({width - shadow - border,
                y < topBand ? width - trX : width - shadow - border,
                y >= height - botBand ? width - brX : width - shadow - border});
            if (leftEnd >= rightStart) {
                paint(shadow, width - shadow);
            } else {
                paint(shadow, leftEnd);
                paint(rightStart, width - shadow);
            }
        }
    }
}

PinFrame pinFrame(double dpr, bool framed)
{
    if (!framed)
        return {.border = 0, .shadow = 0};
    if (dpr <= 0)
        dpr = 1;
    PinFrame frame;
    frame.border = std::max(1, static_cast<int>(std::lround(dpr)));
    frame.shadow = std::max(2, static_cast<int>(std::lround(8 * dpr)));
    return frame;
}

QRect pinWindowRect(const QRect& picture, const PinFrame& frame)
{
    const int m = frame.margin();
    return picture.adjusted(-m, -m, m, m);
}

// ---- OCR ------------------------------------------------------------------------

double ocrUpscale(QSize image, double dpr, int maxWidth)
{
    if (image.isEmpty() || dpr >= 1.5)
        return 1.0;
    const double scale = std::min(2.0, static_cast<double>(maxWidth) / image.width());
    return scale >= 1.25 ? scale : 1.0;
}

QString ocrOneLine(const QString& text, int most)
{
    return text.simplified().left(most); // simplified(): trimmed, each run of whitespace one space
}

namespace {

// Two columns wide in a fixed-pitch font: CJK characters and their punctuation, kana, Hangul, full-width forms.
bool wideChar(QChar c)
{
    const char16_t u = c.unicode();
    return (u >= 0x1100 && u <= 0x115F) || (u >= 0x2E80 && u <= 0xA4CF) || (u >= 0xAC00 && u <= 0xD7A3) || (u >= 0xF900 && u <= 0xFAFF)
        || (u >= 0xFE30 && u <= 0xFE4F) || (u >= 0xFF00 && u <= 0xFF60) || (u >= 0xFFE0 && u <= 0xFFE6);
}

int columnsOf(const QString& line)
{
    int columns = 0;
    for (const QChar c : line)
        columns += wideChar(c) ? 2 : 1;
    return columns;
}

bool endsSentence(const QString& line)
{
    // . ! ? : ; and the full-width ones, the ideographic full stop, the ellipsis
    static constexpr char16_t ends[] {u'.', u'!', u'?', u':', u';', 0x3002, 0xFF01, 0xFF1F, 0xFF1A, 0xFF1B, 0x2026};
    return std::ranges::find(ends, line.back().unicode()) != std::end(ends);
}

bool startsListItem(const QString& line)
{
    // - * and the bullets, the dashes; "1." "2)" "3、"
    static constexpr char16_t marks[] {u'-', u'*', 0x2022, 0x00B7, 0x25CF, 0x25CB, 0x25A0, 0x25AA, 0x2013, 0x2014};
    if (std::ranges::find(marks, line.front().unicode()) != std::end(marks))
        return true;
    qsizetype digits = 0;
    while (digits < line.size() && digits < 3 && line[digits].isDigit())
        ++digits;
    return digits > 0 && digits < line.size() && (line[digits] == u'.' || line[digits] == u')' || line[digits].unicode() == 0x3001);
}

} // namespace

bool ocrGoesOn(const QString& line, const QString& next)
{
    return !endsSentence(line) && !startsListItem(next);
}

void ocrGlue(QString& text, const QString& next)
{
    if (text.back() == u'-' && text.size() > 1 && text[text.size() - 2].isLetter() && next.front().isLower())
        text.chop(1); // "trans-" + "lation"
    else if (!(wideChar(text.back()) && wideChar(next.front())))
        text += u' ';
    text += next;
}

QString ocrMergeLines(const QString& text)
{
    QString out;
    QString prevLine;
    bool pendingBlank = false;
    for (const QString& raw : text.split(u'\n')) {
        const QString line = raw.simplified();
        if (line.isEmpty()) {
            if (!out.isEmpty())
                pendingBlank = true;
            prevLine.clear();
            continue;
        }
        if (out.isEmpty()) {
            out = line;
        } else if (pendingBlank) {
            out += u"\n\n"_s + line;
            pendingBlank = false;
        } else if (!prevLine.isEmpty() && ocrGoesOn(prevLine, line)) {
            ocrGlue(out, line);
        } else {
            out += u'\n' + line;
        }
        prevLine = line;
    }
    return out;
}

QString ocrParagraphs(const QString& text, int most)
{
    QStringList lines;
    int widest = 0;
    for (const QString& raw : text.split(u'\n')) {
        lines.append(raw.simplified());
        widest = std::max(widest, columnsOf(lines.last()));
    }
    const int full = std::max(kRunningColumns, widest * 4 / 5);
    QString out;
    bool goesOn = false; // the line before goes on in this one
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString& line = lines[i];
        if (line.isEmpty()) {
            goesOn = false;
            continue;
        }
        if (out.isEmpty())
            out = line;
        else if (goesOn)
            ocrGlue(out, line);
        else
            out += u'\n' + line;
        goesOn = columnsOf(line) >= full && i + 1 < lines.size() && !lines[i + 1].isEmpty() && ocrGoesOn(line, lines[i + 1]);
    }
    return out.left(most).trimmed();
}

QPoint placeBeside(const QRect& anchor, QSize box, const QRect& area, int gap)
{
    const int areaRight = area.left() + area.width();
    const int areaBottom = area.top() + area.height();
    const int anchorRight = anchor.left() + anchor.width();
    const int anchorBottom = anchor.top() + anchor.height();
    const int x = clampStart(anchor.left(), box.width(), area.left(), areaRight);
    const int y = clampStart(anchor.top(), box.height(), area.top(), areaBottom);
    if (anchorRight + gap + box.width() <= areaRight)
        return QPoint(anchorRight + gap, y);
    if (anchor.left() - gap - box.width() >= area.left())
        return QPoint(anchor.left() - gap - box.width(), y);
    if (anchorBottom + gap + box.height() <= areaBottom)
        return QPoint(x, anchorBottom + gap);
    if (anchor.top() - gap - box.height() >= area.top())
        return QPoint(x, anchor.top() - gap - box.height());
    return QPoint(clampStart(area.left() + (area.width() - box.width()) / 2, box.width(), area.left(), areaRight),
        clampStart(area.top() + (area.height() - box.height()) / 2, box.height(), area.top(), areaBottom));
}

QPoint placeOver(const QRect& anchor, QSize box, QPoint corner, const QRect& area)
{
    return QPoint(clampStart(anchor.left() - corner.x(), box.width(), area.left(), area.left() + area.width()),
        clampStart(anchor.top() - corner.y(), box.height(), area.top(), area.top() + area.height()));
}

// ---- the Start menu ---------------------------------------------------------------

namespace {

// The longest run of indices whose count reaches `need`, gaps of up to
// `gap` bridged (the strip of desktop between the Start menu and its
// phone panel). {-1, -1} when none does.
std::pair<int, int> longestRun(const std::vector<int>& counts, double need, int gap)
{
    std::pair<int, int> best {-1, -1};
    int start = -1;
    int last = -1;
    for (int i = 0; i < static_cast<int>(counts.size()); ++i) {
        if (counts[i] < need || counts[i] == 0)
            continue;
        if (start < 0 || i - last > gap)
            start = i;
        last = i;
        if (best.first < 0 || last - start > best.second - best.first)
            best = {start, last};
    }
    return best;
}

} // namespace

QRect changedRegion(const QImage& before, const QImage& after, const QRect& area, int threshold, double density)
{
    if (before.size() != after.size() || before.format() != QImage::Format_RGB32 || after.format() != QImage::Format_RGB32)
        return {};
    const QRect box = area.intersected(before.rect());
    if (box.isEmpty())
        return {};
    const auto changed = [threshold](QRgb a, QRgb b) {
        return std::abs(qRed(a) - qRed(b)) > threshold || std::abs(qGreen(a) - qGreen(b)) > threshold
            || std::abs(qBlue(a) - qBlue(b)) > threshold;
    };
    const auto pixel = [](const QImage& image, int x, int y) {
        return reinterpret_cast<const QRgb*>(image.constScanLine(y))[x];
    };
    const int w = box.width();
    const int h = box.height();
    std::vector<unsigned char> mask(static_cast<std::size_t>(w) * h);
    for (int y = 0; y < h; ++y) {
        const auto* a = reinterpret_cast<const QRgb*>(before.constScanLine(box.top() + y)) + box.left();
        const auto* b = reinterpret_cast<const QRgb*>(after.constScanLine(box.top() + y)) + box.left();
        for (int x = 0; x < w; ++x)
            mask[static_cast<std::size_t>(y) * w + x] = changed(a[x], b[x]);
    }
    constexpr int kGap = 32;
    const auto columns = [&](int y0, int y1) {
        std::vector<int> counts(w, 0);
        for (int y = y0; y <= y1; ++y)
            for (int x = 0; x < w; ++x)
                counts[x] += mask[static_cast<std::size_t>(y) * w + x];
        return counts;
    };
    const auto rows = [&](int x0, int x1) {
        std::vector<int> counts(h, 0);
        for (int y = 0; y < h; ++y)
            for (int x = x0; x <= x1; ++x)
                counts[y] += mask[static_cast<std::size_t>(y) * w + x];
        return counts;
    };
    // Columns first, against the busiest one (a small flyout changes few
    // pixels of a column); then the rows in those columns; then the
    // columns again in those rows.
    std::vector<int> cols = columns(0, h - 1);
    const int busiest = *std::ranges::max_element(cols);
    if (busiest < 16)
        return {};
    auto [x0, x1] = longestRun(cols, density * busiest, kGap);
    auto [y0, y1] = longestRun(rows(x0, x1), density * (x1 - x0 + 1), kGap);
    if (y0 < 0)
        return {};
    std::tie(x0, x1) = longestRun(columns(y0, y1), density * (y1 - y0 + 1), kGap);
    if (x0 < 0)
        return {};
    // A flyout's shadow falls round it and darkens what is there a little:
    // lines where every changed pixel only got darker, by little, are
    // shadow and come off the edges (measured on the 25H2 Start menu: the
    // edges land on its 2 px border).
    constexpr int kShade = 48;
    const auto shadowy = [&](bool column, int at, int from, int to) {
        int changes = 0;
        int other = 0;
        for (int i = from; i <= to; ++i) {
            const int x = box.left() + (column ? at : i);
            const int y = box.top() + (column ? i : at);
            const QRgb a = pixel(before, x, y);
            const QRgb b = pixel(after, x, y);
            if (!changed(a, b))
                continue;
            ++changes;
            // Darker with the flyout than without it.
            const int dr = qRed(a) - qRed(b), dg = qGreen(a) - qGreen(b), db = qBlue(a) - qBlue(b);
            const bool darker = dr <= 0 && dg <= 0 && db <= 0 && std::min({dr, dg, db}) >= -kShade;
            if (!darker)
                ++other;
        }
        return changes == 0 || other <= (to - from + 1) * 3 / 100;
    };
    while (x0 < x1 && shadowy(true, x0, y0, y1))
        ++x0;
    while (x1 > x0 && shadowy(true, x1, y0, y1))
        --x1;
    while (y0 < y1 && shadowy(false, y0, x0, x1))
        ++y0;
    while (y1 > y0 && shadowy(false, y1, x0, x1))
        --y1;
    return QRect(box.left() + x0, box.top() + y0, x1 - x0 + 1, y1 - y0 + 1);
}

} // namespace ws::capture
