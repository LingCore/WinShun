#include "EditView.h"

#include <QList>

#include <algorithm>
#include <cmath>

namespace ws::capture::editview {

double clampZoom(double zoom)
{
    if (!std::isfinite(zoom))
        return 1.0;
    return std::clamp(zoom, kMinZoom, kMaxZoom);
}

double fitZoom(QSize image, QSize viewport)
{
    if (image.isEmpty() || viewport.isEmpty())
        return 1.0;
    const double across = double(viewport.width()) / image.width();
    const double down = double(viewport.height()) / image.height();
    double zoom = std::min({1.0, across, down});
    if (zoom < kLeastFit)
        zoom = std::min(1.0, std::max(across, down));
    return clampZoom(zoom);
}

QSize shownSize(QSize image, double zoom)
{
    return QSize(std::max(1, int(std::lround(image.width() * zoom))), std::max(1, int(std::lround(image.height() * zoom))));
}

namespace {

int clampAxis(int origin, int shown, int viewport)
{
    if (shown <= viewport)
        return (viewport - shown) / 2;
    return std::clamp(origin, viewport - shown, 0);
}

} // namespace

QPoint clampOrigin(QPoint origin, QSize shown, QSize viewport)
{
    return QPoint(clampAxis(origin.x(), shown.width(), viewport.width()),
        clampAxis(origin.y(), shown.height(), viewport.height()));
}

QPoint imagePixelAt(QPoint at, QPoint origin, double zoom)
{
    if (zoom <= 0)
        zoom = 1.0;
    return QPoint(int(std::floor((at.x() - origin.x()) / zoom)), int(std::floor((at.y() - origin.y()) / zoom)));
}

QRectF visibleImage(QPoint origin, double zoom, QSize viewport)
{
    if (zoom <= 0)
        zoom = 1.0;
    return QRectF(-origin.x() / zoom, -origin.y() / zoom, viewport.width() / zoom, viewport.height() / zoom);
}

QRect tileRange(const QRectF& visible, QSize image, int tile, int ring)
{
    if (image.isEmpty() || tile <= 0)
        return {};
    const QRectF inside = visible & QRectF(QPointF(0, 0), QSizeF(image));
    if (inside.isEmpty())
        return {};
    const int columns = (image.width() + tile - 1) / tile;
    const int rows = (image.height() + tile - 1) / tile;
    // The tile holding the last visible pixel: a view ending exactly on a
    // tile's edge does not need the next one.
    const int left = int(std::floor(inside.left() / tile));
    const int top = int(std::floor(inside.top() / tile));
    const int right = int(std::ceil(inside.right() / tile)) - 1;
    const int bottom = int(std::ceil(inside.bottom() / tile)) - 1;
    const int c0 = std::max(0, left - ring);
    const int r0 = std::max(0, top - ring);
    const int c1 = std::min(columns - 1, std::max(left, right) + ring);
    const int r1 = std::min(rows - 1, std::max(top, bottom) + ring);
    return QRect(QPoint(c0, r0), QPoint(c1, r1));
}

QList<int> nearestTiles(const QRect& range, int columns, int tile, QPointF centre, int limit)
{
    QList<int> out;
    if (range.isEmpty() || columns <= 0 || limit <= 0)
        return out;
    struct Entry {
        double distance;
        int index;
    };
    QList<Entry> all;
    all.reserve(range.width() * range.height());
    for (int row = range.top(); row <= range.bottom(); ++row) {
        for (int column = range.left(); column <= range.right(); ++column) {
            const QPointF middle((column + 0.5) * tile, (row + 0.5) * tile);
            const QPointF d = middle - centre;
            all.append({d.x() * d.x() + d.y() * d.y(), row * columns + column});
        }
    }
    std::sort(all.begin(), all.end(), [](const Entry& a, const Entry& b) {
        return a.distance < b.distance || (a.distance == b.distance && a.index < b.index);
    });
    const int n = std::min<int>(limit, int(all.size()));
    out.reserve(n);
    for (int i = 0; i < n; ++i)
        out.append(all[i].index);
    return out;
}

int deviceLength(double logical, double bufferScale)
{
    return int(std::lround(logical * bufferScale));
}

ExitPlan planDone(Origin origin, bool modified, bool originalThere)
{
    switch (origin) {
    case Origin::History:
    case Origin::Line:
        return {modified || !originalThere ? Exit::NewEntry : Exit::TouchOriginal, false};
    case Origin::Pin:
        if (!originalThere)
            return {Exit::NewEntry, false};
        return modified ? ExitPlan {Exit::ReplacePin, true} : ExitPlan {Exit::Close, false};
    case Origin::Owner:
        return {Exit::HandBack, false};
    case Origin::Fresh:
        break;
    }
    return {Exit::NewEntry, false};
}

WindowPlace placeForPin(const QRect& picture, QPoint imageInWindow, QSize window, const QRect& work)
{
    WindowPlace place;
    place.topLeft = picture.topLeft() - imageInWindow;
    const int maxX = std::max(work.left(), work.left() + work.width() - window.width());
    const int maxY = std::max(work.top(), work.top() + work.height() - window.height());
    const QPoint moved(std::clamp(place.topLeft.x(), work.left(), maxX), std::clamp(place.topLeft.y(), work.top(), maxY));
    place.exact = moved == place.topLeft;
    place.topLeft = moved;
    return place;
}

int pinInset(double dpr)
{
    return std::max(1, int(std::lround(dpr)));
}

namespace {

// The fewest logical px that are a whole number of device px at `dpr`: 1, 2
// or 4 at Windows' scales (steps of 25 %); 1 at any other.
int logicalStep(double dpr)
{
    for (int step = 1; step <= 4; ++step) {
        const double device = step * dpr;
        if (std::abs(device - std::round(device)) < 1e-6)
            return step;
    }
    return 1;
}

int roundUpTo(int value, int step)
{
    return (value + step - 1) / step * step;
}

// The logical px that hold `device` px.
int logicalFor(int device, double dpr)
{
    return int(std::ceil(device / dpr - 1e-9));
}

} // namespace

PinBarPlace placePinBar(const QRect& canvasWindow, QSize barSize, int gapDevice, const QRect& work)
{
    PinBarPlace out;
    const int workBottom = work.top() + work.height();
    const int maxBarX = std::max(work.left(), work.left() + work.width() - barSize.width());
    const int barX = std::clamp(canvasWindow.left() + (canvasWindow.width() - barSize.width()) / 2, work.left(), maxBarX);
    const int aboveY = canvasWindow.top() - gapDevice - barSize.height();
    const int belowY = canvasWindow.top() + canvasWindow.height() + gapDevice;
    int barY = aboveY;
    if (aboveY >= work.top()) {
        out.below = false;
        out.inside = false;
    } else if (belowY + barSize.height() <= workBottom) {
        barY = belowY;
        out.below = true;
        out.inside = false;
    } else {
        barY = std::clamp(work.top() + gapDevice, work.top(), std::max(work.top(), workBottom - barSize.height()));
        out.below = true;
        out.inside = true;
    }
    out.topLeft = QPoint(barX, barY);
    return out;
}

PinLayout pinLayout(const QRect& canvas, double dpr, int band, int chrome, int gap, const QRect& work)
{
    if (dpr <= 0)
        dpr = 1.0;
    const int inset = pinInset(dpr);
    const int step = logicalStep(dpr);
    // Neither window exceeds the work area: a larger canvas scrolls inside.
    const int maxWidth = std::max(step, int(std::floor(work.width() / dpr + 1e-9)) / step * step);
    const int maxHeight = std::max(step, int(std::floor(work.height() / dpr + 1e-9)) / step * step);
    PinLayout layout;
    layout.window = QSize(
        std::min(maxWidth, roundUpTo(logicalFor(canvas.width() + 2 * inset, dpr), step)),
        std::min(maxHeight, roundUpTo(logicalFor(canvas.height() + 2 * inset, dpr), step)));
    layout.barWindow = QSize(
        std::min(maxWidth, roundUpTo(std::max(1, chrome), step)),
        std::min(maxHeight, roundUpTo(std::max(1, band), step)));
    const QSize canvasWinSize(int(std::lround(layout.window.width() * dpr)), int(std::lround(layout.window.height() * dpr)));
    const QSize barSize(int(std::lround(layout.barWindow.width() * dpr)), int(std::lround(layout.barWindow.height() * dpr)));
    const QRect view = pinViewport(canvasWinSize, canvas.size(), inset);
    const WindowPlace canvasPlace = placeForPin(canvas, view.topLeft(), canvasWinSize, work.adjusted(-inset, -inset, inset, inset));
    const PinBarPlace barPlace = placePinBar(QRect(canvasPlace.topLeft, canvasWinSize), barSize, int(std::lround(gap * dpr)), work);
    layout.barTopLeft = barPlace.topLeft;
    layout.below = barPlace.below;
    layout.inside = barPlace.inside;
    return layout;
}

QRect pinViewport(QSize window, QSize shown, int inset)
{
    const int availW = std::max(0, window.width() - 2 * inset);
    const int availH = std::max(0, window.height() - 2 * inset);
    const int width = std::clamp(shown.width(), 0, availW);
    const int height = std::clamp(shown.height(), 0, availH);
    return QRect(inset + (availW - width) / 2, inset + (availH - height) / 2, width, height);
}

} // namespace ws::capture::editview
