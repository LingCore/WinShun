#include "AnnotationModel.h"
#include <QLineF>

#include "Align.h"
#include "Geometry.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QFont>
#include <QHash>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegion>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <numbers>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws::capture {

namespace {

using annot::Kind;

// What [ and ] and a notch of the wheel step through, logical px (3.5): the
// next of these above or below the value now, whatever the panel's presets.
// Every value in the small range, then every 2nd or 4th (#164: the wheel is
// meant to feel continuous, not a few presets).
struct Band {
    int from;
    int step;
};
std::vector<int> ladder(std::initializer_list<Band> bands, int last)
{
    std::vector<int> values;
    for (auto it = bands.begin(); it != bands.end(); ++it) {
        const int to = std::next(it) == bands.end() ? last : std::next(it)->from;
        for (int v = it->from; v < to; v += it->step)
            values.push_back(v);
    }
    values.push_back(last);
    return values;
}
const std::vector<int> kWidthSteps = ladder({{1, 1}, {16, 2}, {32, 4}}, 64);
const std::vector<int> kSizeSteps = ladder({{10, 1}, {40, 2}, {80, 4}}, 120);
const std::vector<int> kCellSteps = ladder({{3, 1}, {16, 2}, {32, 4}}, 64);
const std::vector<int> kSpotlightOpacitySteps {20, 30, 40, 50, 60, 70, 80, 90, 100};
constexpr int kMaxLogical = 500; // as StyleMemory keeps them
constexpr int kMaxNumber = 99999;
// A touchpad sends the wheel in small pieces: a notch is 120 of them, and
// one notch in 60 ms at most, or a flick runs through every size (3.5). A
// mouse wheel sends whole notches, each of them a step at once.
constexpr int kNotch = 120;
constexpr qint64 kNotchMs = 60;
constexpr int kMaxNotches = 8; // steps one event may take (a free-spinning wheel)
constexpr int kEraserSize = 20; // the eraser's tip across, logical px

bool usesWidth(Kind kind)
{
    return kind == Kind::Rect || kind == Kind::Ellipse || kind == Kind::Arrow || kind == Kind::Line || kind == Kind::Pen
        || kind == Kind::Marker;
}

bool usesOpacity(Kind kind)
{
    return annot::isLine(kind) || kind == Kind::Pen;
}

bool usesFill(Kind kind)
{
    return kind == Kind::Rect || kind == Kind::Ellipse;
}

bool usesLineStyle(Kind kind)
{
    return kind == Kind::Rect || kind == Kind::Ellipse || kind == Kind::Arrow || kind == Kind::Line;
}

bool usesSize(Kind kind)
{
    return kind == Kind::Text || kind == Kind::Number;
}

int stepped(const std::vector<int>& steps, int value, int direction)
{
    if (direction > 0) {
        for (int step : steps) {
            if (step > value)
                return step;
        }
        return value;
    }
    for (auto it = steps.rbegin(); it != steps.rend(); ++it) {
        if (*it < value)
            return *it;
    }
    return value;
}

int steppedBy(const std::vector<int>& steps, int value, int direction, int count)
{
    for (; count > 0; --count)
        value = stepped(steps, value, direction);
    return value;
}

QVariantList variantList(const QList<int>& values)
{
    QVariantList list;
    for (int v : values)
        list.append(v);
    return list;
}

// TextEdit's plain text, as layoutText() splits it: '\n' between lines.
QString plainText(QString text)
{
    text.replace(QChar::ParagraphSeparator, u'\n');
    text.replace(QChar::LineSeparator, u'\n');
    text.remove(u'\r');
    return text;
}

QPoint clampInto(QPoint p, const QRect& room)
{
    if (room.isEmpty())
        return p;
    return QPoint(std::clamp(p.x(), room.left(), room.right()), std::clamp(p.y(), room.top(), room.bottom()));
}

// Clamps a whole-pixel translation `delta` of `item` so it does not push any
// part of it further outside `bounds` (and never shrinks or jumps an item that
// already overhangs an edge).
QPoint clampedItemStep(const annot::Item& item, QPoint delta, const QRect& bounds)
{
    if (delta.isNull() || bounds.isEmpty())
        return delta;
    int minX = 0, maxX = 0, minY = 0, maxY = 0;
    if (annot::isBoxItem(item)) {
        const QRect box = annot::itemBox(item);
        if (box.isEmpty())
            return {};
        minX = box.left();
        maxX = box.right();
        minY = box.top();
        maxY = box.bottom();
    } else {
        if (item.points.isEmpty())
            return {};
        minX = minY = std::numeric_limits<int>::max();
        maxX = maxY = std::numeric_limits<int>::min();
        for (const QPointF& pt : item.points) {
            const QPoint px = annot::pixelAt(pt);
            minX = std::min(minX, px.x());
            maxX = std::max(maxX, px.x());
            minY = std::min(minY, px.y());
            maxY = std::max(maxY, px.y());
        }
    }
    const int loX = std::min(0, bounds.left() - minX);
    const int hiX = std::max(0, bounds.right() - maxX);
    const int loY = std::min(0, bounds.top() - minY);
    const int hiY = std::max(0, bounds.bottom() - maxY);
    return QPoint(std::clamp(delta.x(), loX, hiX), std::clamp(delta.y(), loY, hiY));
}

int logicalValue(const QVariant& value)
{
    const double v = value.toDouble();
    if (!std::isfinite(v))
        return 1;
    return static_cast<int>(std::lround(std::clamp(v, 1.0, double(kMaxLogical))));
}

// Applies the panel's `change` (logical px) to `style`, whose sizes are px
// at `scale`: the document's scale for an object, 1 for a tool's memory,
// which StyleMemory keeps in logical px. Only the fields `kind` uses are
// taken, so an arrow never gets a fill it does not draw. True when any was.
bool applyPanel(const QVariantMap& change, Kind kind, annot::Style& style, qreal scale, const annot::StyleMemory& preferences)
{
    bool any = false;
    for (auto it = change.cbegin(); it != change.cend(); ++it) {
        const QString& key = it.key();
        const QVariant& value = it.value();
        if (key == u"color") {
            if (const std::optional<QRgb> color = annot::parseColor(value.toString())) {
                style.color = *color;
                any = true;
            }
        } else if (key == u"width" && (usesWidth(kind) || kind == Kind::Redact)) {
            style.width = annot::toImagePx(logicalValue(value), scale);
            any = true;
        } else if ((key == u"opacity" && usesOpacity(kind)) || (key == u"fillOpacity" && usesFill(kind))) {
            const double v = value.toDouble();
            if (std::isfinite(v)) {
                (key == u"opacity" ? style.opacity : style.fillOpacity) = static_cast<int>(std::lround(std::clamp(v, 10.0, 100.0)));
                any = true;
            }
        } else if (key == u"fill" && usesFill(kind)) {
            if (const std::optional<annot::Fill> fill = annot::fillFromName(value.toString())) {
                style.fill = *fill;
                any = true;
            }
        } else if (key == u"size" && usesSize(kind)) {
            style.fontPx = annot::toImagePx(logicalValue(value), scale);
            any = true;
        } else if (key == u"bold" && kind == Kind::Text) {
            style.bold = value.toBool();
            any = true;
        } else if (key == u"boxed" && kind == Kind::Text) {
            style.boxed = value.toBool();
            any = true;
        } else if (key == u"stroke" && kind == Kind::Text) {
            // 0: none; else the outline's width, logical px
            const double v = value.toDouble();
            style.textStroke = std::isfinite(v) && v >= 0.5 ? annot::toImagePx(logicalValue(value), scale) : 0;
            style.textStroke = std::min(style.textStroke, annot::kMaxTextStroke);
            any = true;
        } else if (key == u"strokeColor" && kind == Kind::Text) {
            // "#RRGGBB", or anything else (auto) for the colour opposite the text's
            const std::optional<QRgb> color = annot::parseColor(value.toString());
            style.textStrokeColor = color ? (*color | 0xff000000u) : 0;
            any = true;
        } else if (key == u"tileOpacity" && style.tiled) {
            style.tileOpacity = std::clamp(value.toInt(), 10, 100);
            any = true;
        } else if (key == u"tileAngle" && style.tiled) {
            style.tileAngle = std::clamp(value.toInt(), -90, 90);
            any = true;
        } else if (key == u"tileGap" && style.tiled) {
            style.tileGap = annot::toImagePx(std::clamp(value.toInt(), annot::kMinTileGap, annot::kMaxTileGap), scale);
            any = true;
        } else if (key == u"mode" && kind == Kind::Redact) {
            if (const std::optional<annot::RedactMode> mode = annot::redactModeFromName(value.toString())) {
                // The selected object and the remembered tool can start in
                // different modes. Only restore a size on an actual switch.
                if (*mode != style.redact && !change.contains(u"cell"_s)
                    && (*mode == annot::RedactMode::Mosaic || *mode == annot::RedactMode::Blur))
                    style.cell = annot::toImagePx(preferences.tool(kind).redactionSize(*mode), scale);
                style.redact = *mode;
                any = true;
            }
        } else if (key == u"cell" && kind == Kind::Redact) {
            style.cell = annot::toImagePx(logicalValue(value), scale);
            any = true;
        } else if (key == u"lineMode" && annot::isLine(kind)) {
            if (const auto mode = annot::lineModeFromName(value.toString()); mode) {
                style.lineMode = *mode;
                any = true;
            }
        } else if (key == u"lineStyle" && usesLineStyle(kind)) {
            if (const auto ls = annot::lineStyleFromName(value.toString()); ls) {
                style.lineStyle = *ls;
                any = true;
            }
        } else if (key == u"cornerRadius" && (kind == Kind::Rect || kind == Kind::Marker)) {
            const double v = value.toDouble();
            if (std::isfinite(v)) {
                const int logical = std::clamp(int(std::lround(v)), 0, 64);
                style.cornerRadius = logical > 0 ? std::min(annot::kMaxCornerRadius, annot::toImagePx(logical, scale)) : 0;
                any = true;
            }
        } else if (key == u"hollowArrow" && kind == Kind::Arrow) {
            style.hollowArrow = value.toBool();
            any = true;
        } else if (key == u"taperedArrow" && kind == Kind::Arrow) {
            style.taperedArrow = value.toBool();
            style.doubleArrow = style.doubleArrow && !style.taperedArrow; // its tail is its point: one or the other
            any = true;
        } else if (key == u"doubleArrow" && kind == Kind::Arrow) {
            style.doubleArrow = value.toBool();
            style.taperedArrow = style.taperedArrow && !style.doubleArrow;
            any = true;
        } else if (key == u"endBars" && kind == Kind::Line) {
            style.endBars = value.toBool();
            any = true;
        } else if (key == u"markerMode" && kind == Kind::Marker) {
            if (const auto mode = annot::markerModeFromName(value.toString())) {
                style.markerMode = *mode;
                any = true;
            }
        } else if (key == u"markerOpacity" && kind == Kind::Marker) {
            const double v = value.toDouble();
            if (std::isfinite(v)) {
                style.markerOpacity = static_cast<int>(std::lround(std::clamp(v, 10.0, 100.0)));
                any = true;
            }
        } else if (key == u"shape" && kind == Kind::Redact) {
            if (const std::optional<annot::RedactShape> shape = annot::redactShapeFromName(value.toString())) {
                style.shape = *shape;
                any = true;
            }
        } else if (key == u"spotlightShape" && kind == Kind::Spotlight) {
            if (const std::optional<annot::SpotlightShape> shape = annot::spotlightShapeFromName(value.toString())) {
                style.spotlightShape = *shape;
                any = true;
            }
        } else if (key == u"spotlightOpacity" && kind == Kind::Spotlight) {
            const double v = value.toDouble();
            if (std::isfinite(v)) {
                style.spotlightOpacity = static_cast<int>(std::lround(std::clamp(v, 10.0, 100.0)));
                any = true;
            }
        }
    }
    return any;
}

// The resize cursor of a box handle (BoxHandle's order), or of a line's end
// by the line's direction.
int handleCursor(const annot::Item& item, int handle)
{
    if (annot::isLineItem(item) && item.points.size() > 2)
        return Qt::SizeAllCursor;
    if (annot::isLineItem(item) && item.points.size() >= 2) {
        const QPointF v = item.points[1] - item.points[0];
        const qreal angle = std::fmod(std::atan2(v.y(), v.x()) * 180 / std::numbers::pi + 180, 180);
        if (angle < 22.5 || angle >= 157.5)
            return Qt::SizeHorCursor;
        if (angle < 67.5)
            return Qt::SizeFDiagCursor; // y grows downwards: down and right is "\"
        if (angle < 112.5)
            return Qt::SizeVerCursor;
        return Qt::SizeBDiagCursor;
    }
    switch (annot::BoxHandle(handle)) {
    case annot::BoxHandle::TopLeft:
    case annot::BoxHandle::BottomRight:
        return Qt::SizeFDiagCursor;
    case annot::BoxHandle::TopRight:
    case annot::BoxHandle::BottomLeft:
        return Qt::SizeBDiagCursor;
    case annot::BoxHandle::Top:
    case annot::BoxHandle::Bottom:
        return Qt::SizeVerCursor;
    case annot::BoxHandle::Left:
    case annot::BoxHandle::Right:
        return Qt::SizeHorCursor;
    }
    return Qt::SizeAllCursor;
}

// The pixel a handle stands for: the box's pixel at that corner or edge, a
// line's end. Reshaping takes it plus the mouse's travel, so grabbing a
// handle a pixel off its edge does not make the box jump by that pixel.
QPoint handlePixel(const annot::Item& item, int handle)
{
    if (annot::isLineItem(item))
        return annot::pixelAt(item.points.value(handle));
    if (item.kind == Kind::Number)
        return annot::pixelAt(item.points.value(1)); // its one handle: what it points at
    const QRect box = annot::itemBox(item);
    const auto h = annot::BoxHandle(handle);
    const bool left = h == annot::BoxHandle::TopLeft || h == annot::BoxHandle::Left || h == annot::BoxHandle::BottomLeft;
    const bool top = h == annot::BoxHandle::TopLeft || h == annot::BoxHandle::Top || h == annot::BoxHandle::TopRight;
    return QPoint(left ? box.x() : box.x() + std::max(0, box.width() - 1),
        top ? box.y() : box.y() + std::max(0, box.height() - 1));
}

// Shift's square from `anchor` (the press) towards `to`, as large as fits
// in `room`: the side is cut where the room ends, rather than letting the
// square leave the selection.
QPoint fitSquare(QPoint anchor, QPoint to, const QRect& room)
{
    const int dx = to.x() - anchor.x();
    const int dy = to.y() - anchor.y();
    const int sx = dx >= 0 ? 1 : -1; // as reshaped() turns a square that has not moved
    const int sy = dy >= 0 ? 1 : -1;
    int side = std::max(std::abs(dx), std::abs(dy));
    if (!room.isEmpty()) {
        side = std::min(side, sx > 0 ? room.right() - anchor.x() : anchor.x() - room.left());
        side = std::min(side, sy > 0 ? room.bottom() - anchor.y() : anchor.y() - room.top());
    }
    side = std::max(0, side);
    return anchor + QPoint(sx * side, sy * side);
}

// Shift's line turned to a 15 degree step around its first point may end
// outside `room`, where clamping the end would bend it: it is shortened
// along its direction instead, until it ends on a pixel inside. `start` is
// the item reshaped() made `made` from.
annot::Item fitLine(const annot::Item& start, annot::Item made, const QRect& room)
{
    if (room.isEmpty() || made.points.size() < 2 || room.contains(annot::pixelAt(made.points.last())))
        return made;
    const QPointF a = made.points.first();
    const QPointF v = made.points.last() - a;
    const qreal length = std::hypot(v.x(), v.y());
    if (length <= 0)
        return made;
    // The largest share of the line whose end is a pixel centre inside.
    const qreal left = room.left() + 0.5;
    const qreal right = room.right() + 0.5;
    const qreal top = room.top() + 0.5;
    const qreal bottom = room.bottom() + 0.5;
    qreal t = 1;
    if (v.x() > 0)
        t = std::min(t, (right - a.x()) / v.x());
    else if (v.x() < 0)
        t = std::min(t, (left - a.x()) / v.x());
    if (v.y() > 0)
        t = std::min(t, (bottom - a.y()) / v.y());
    else if (v.y() < 0)
        t = std::min(t, (top - a.y()) / v.y());
    t = std::max<qreal>(0, t);
    // Turning it to the step again rounds to whole pixels, which can reach
    // a pixel past the edge: a pixel shorter each time.
    for (int i = 0; i < 8; ++i) {
        const annot::Item fitted = annot::reshaped(start, int(annot::LineHandle::End), a + v * t, true);
        if (fitted.points.size() >= 2 && room.contains(annot::pixelAt(fitted.points.last())))
            return fitted;
        t = std::max<qreal>(0, t - 1 / length);
    }
    made.points.last() = annot::pixelCentre(QPointF(clampInto(annot::pixelAt(made.points.last()), room)));
    return made;
}

// A growing stroke may replace its filtered guide and live tip as well as
// append uniformly spaced anchors.
// The midpoint curves before the common prefix's last two points stay the
// same, so only the changed tails and the width around them need repainting.
// None when more may have changed: a
// stroke still level or upright is drawn half a pixel off its points until
// it bends (alignedPoints), and Shift makes it a line again.
std::optional<QRectF> strokeGrowth(const annot::Item& before, const annot::Item& after)
{
    if (before.points.size() < 3 || after.points.size() < 3 || after.style != before.style)
        return std::nullopt;
    const auto mismatch = std::mismatch(before.points.cbegin(), before.points.cend(), after.points.cbegin(), after.points.cend());
    const qsizetype common = std::distance(before.points.cbegin(), mismatch.first);
    if (common < 2)
        return std::nullopt;
    const auto axial = [](const QList<QPointF>& points) {
        bool level = true, upright = true;
        for (const QPointF& p : points) {
            level = level && p.y() == points[0].y();
            upright = upright && p.x() == points[0].x();
        }
        return level || upright;
    };
    if (axial(before.points) || axial(after.points))
        return std::nullopt;
    qreal x0 = before.points[common - 2].x(), x1 = x0;
    qreal y0 = before.points[common - 2].y(), y1 = y0;
    for (const auto* points : {&before.points, &after.points}) {
        for (qsizetype i = common - 2; i < points->size(); ++i) {
            x0 = std::min(x0, (*points)[i].x());
            x1 = std::max(x1, (*points)[i].x());
            y0 = std::min(y0, (*points)[i].y());
            y1 = std::max(y1, (*points)[i].y());
        }
    }
    // Round caps and joins reach half the width past the points (bounds()),
    // and a pixel more for the antialiased edge.
    const qreal m = std::max(1, before.style.width) / 2.0 + 2;
    return QRectF(QPointF(x0, y0), QPointF(x1, y1)).adjusted(-m, -m, m, m);
}

} // namespace

struct AnnotationModel::Private {
    QElapsedTimer clock;

    // The gesture under way (3.7): its command, made at the press, reverted,
    // changed and applied again at every move; in the document only while
    // `applied`.
    std::unique_ptr<annot::Command> command;
    bool applied = false;
    bool dragging = false; // moved past the drag start since the press
    QList<QPointF> pathNodes; // fixed vertices; the last point in the draft follows the mouse
    annot::StrokeSampler strokeSampler;
    QPoint pressAt;
    QPoint last;
    QPoint erasedTo; // Erase: how far along the way the tip has been looked under
    Qt::KeyboardModifiers modifiers;
    // Space held during a drag: the gesture carries its item/box instead of stretching it.
    bool spaceHeld = false;
    bool spaceMoved = false;
    QPoint spaceAt;
    annot::Item before; // Draw: the item as the press made it; Reshape: the item before
    int handle = -1; // Reshape: of the item (BoxHandle, LineHandle); Crop: a Handle of Geometry.h
    QPoint own; // Reshape: the pixel the handle stands for (handlePixel)
    // A Number just put down: in the document, not yet a step of the stack
    // while its words are typed, so that putting it down and typing them
    // are one undo step (commitWords()).
    std::unique_ptr<annot::AddItems> placing;
    bool reopenWords = false; // Move: the number pressed was the only one selected already
    quint32 clickMade = 0; // what the last click with a tool put down (a dot, a number); a double click takes it back
    // Words being typed were ended by the last press (endedTyping), by the
    // one before it (afterTyping): that click was not "only a click", and a
    // double click made of it finishes nothing (GitHub #574).
    bool endedTyping = false;
    bool afterTyping = false;
    QList<quint32> moveIds; // Move: what moves together
    int editToken = 0; // monotonic per live text edit session
    QPoint editOrigin; // MoveEditing: editing.at as the press found it
    QPoint editPointer {-1, -1}; // pointer inside the live TextEdit, independent of canvas MouseArea exit order
    QRect cropStart; // Crop: the crop as the press found it
    QList<quint32> marqueeBase; // Marquee: the selected ones before it (Shift keeps them)
    QRect marqueeBox; // Marquee: the pixels spanned from the press to the mouse
    QList<QRect> alignTo; // Draw, Move, Reshape: the boxes it may hold to; none: it does not
    QList<QRect> alignAlike; // those of its own kind: it may be as large as one of them
    QRect alignBox; // Move: the box round what moves, as the press found it
    QList<align::Guide> guides; // what it holds to now

    int wheelSum = 0;
    bool notched = false;
    qint64 lastNotch = 0;

    // Smart redaction (4.1): the scan of the selection's text and what it found.
    struct Smart {
        SmartHooks hooks;
        QTimer* timer = nullptr;
        int ticket = 0; // the scan whose result is wanted
        bool scanning = false;
        bool ready = false; // `lines` are the text of `rect`
        bool apply = false; // asked for by the button before the scan was done: hide what it finds at once
        bool told = false; // the "may have missed some" word has been said
        QRect rect; // the pixels scanned, image px
        QList<RedactLine> lines; // in `rect`'s pixels
        QImage gray; // the picture scanned, for the boxes' edges
        std::optional<QList<RedactHit>> all; // every place the rules found, in the document's pixels; made when asked for
        std::optional<QList<RedactHit>> hits; // those not hidden yet; made again when the redactions change
        QPoint pointer {-1, -1}; // where the hosts last said the pointer is (pointerAt)
        bool lineTold = false; // "a click on text hides it" has been said
    } smart;

    // What the change signals were last sent for: sync() sends each one when
    // its value is no longer this.
    struct Shown {
        int tool = -1;
        bool erasing = false;
        bool canUndo = false;
        bool canRedo = false;
        QString undoLabel;
        QString redoLabel;
        int itemCount = 0;
        bool panelVisible = false;
        QVariantMap panel;
        QVariantList selection;
        QVariantMap editing;
        QVariantMap numberEdit;
        bool gestureActive = false;
        QRectF gestureBounds;
        bool editor = false;
        QRect crop;
        QRectF marquee;
        QVariantList guides;
        bool picking = false;
        int selectedCount = 0;
        int smartFound = -1;
        bool smartBusy = false;
        QRectF textTarget;
        bool textTargetHidden = false;
    } shown;
};

AnnotationModel::AnnotationModel(QObject* parent)
    : QObject(parent)
    , m_compositor(std::make_unique<annot::Compositor>())
    , d(std::make_unique<Private>())
{
    d->clock.start();
    d->shown.panel = panel();
    d->smart.timer = new QTimer(this);
    d->smart.timer->setSingleShot(true);
    d->smart.timer->setInterval(300);
    connect(d->smart.timer, &QTimer::timeout, this, [this] { smartStart(false); });
}

AnnotationModel::~AnnotationModel() = default;

// ---- the capture's side ----------------------------------------------------

void AnnotationModel::begin(const QImage& base, qreal dpr, const annot::StyleMemory& styles)
{
    reset();
    m_base = base;
    m_document.canvas = base.size();
    m_document.dpr = dpr > 0 ? dpr : 1.0;
    m_styles = styles;
    m_stylesChanged = false;
    m_document.series.first().format = m_styles.numberFormat(); // the first group writes numbers as last time
    emit changed(QRectF()); // a new picture: all of it
    sync();
}

void AnnotationModel::begin(const annot::Project& project, qreal deviceDpr, const annot::StyleMemory& styles)
{
    reset();
    m_editor = true;
    m_base = project.base;
    m_document = project.doc;
    m_document.canvas = m_base.size();
    const QRect canvas(QPoint(0, 0), m_document.canvas);
    QRect crop = m_document.crop & canvas;
    if (crop.isEmpty())
        crop = canvas;
    m_document.crop = crop;
    if (!(m_document.dpr > 0))
        m_document.dpr = deviceDpr > 0 ? deviceDpr : 1.0;
    m_loaded = m_document;
    m_basePng = project.basePng;
    m_styles = styles;
    m_stylesChanged = false;
    emit changed(QRectF()); // a new picture: all of it
    sync();
    smartSchedule();
}

void AnnotationModel::begin(const QImage& base, const annot::Document& doc, const annot::StyleMemory& styles)
{
    begin(base, doc.dpr, styles);
    m_document = doc;
    m_document.canvas = base.size();
    m_document.crop &= QRect(QPoint(0, 0), m_document.canvas);
    emit changed(QRectF());
    sync();
}

void AnnotationModel::setView(qreal devicePerLogical, qreal zoom)
{
    m_devicePerLogical = devicePerLogical > 0 ? devicePerLogical : 0;
    m_zoom = zoom > 0 ? zoom : 1;
    if (m_editing && !m_editing->words && d->smart.pointer.x() >= 0
        && editingBorderHot() != d->shown.editing.value(u"borderHot"_s).toBool())
        sync();
}

bool AnnotationModel::modified() const
{
    if (!active())
        return false;
    return committed() != m_loaded;
}

void AnnotationModel::discardChanges()
{
    if (!m_editor || !active())
        return;
    commitPending();
    if (m_gesture != Gesture::None)
        cancelGesture();
    if (m_document == m_loaded)
        return;
    m_picked.clear();
    m_numberEdit.reset();
    m_picking = false;
    push(std::make_unique<annot::ReplaceDocument>(m_document, m_loaded));
    sync();
}

void AnnotationModel::end()
{
    reset();
    smartInvalidate();
    m_base = QImage();
    emit changed(QRectF()); // the canvas lets go of its tiles
    sync();
}

void AnnotationModel::replaceBase(const QImage& base, const QRect& area)
{
    if (m_base.isNull() || base.size() != m_base.size())
        return;
    m_base = base;
    m_compositor->clear();
    const QRect dirty = area.isEmpty() ? QRect() : (area.adjusted(-64, -64, 64, 64) & m_base.rect());
    emit changed(dirty.isEmpty() ? QRectF() : QRectF(dirty));
}

void AnnotationModel::reset()
{
    d->command.reset();
    d->placing.reset();
    d->applied = false;
    d->dragging = false;
    d->spaceHeld = false;
    d->spaceMoved = false;
    d->pathNodes.clear();
    d->wheelSum = 0;
    d->notched = false;
    m_gesture = Gesture::None;
    m_document = annot::Document {};
    m_stack.clear();
    m_compositor->clear();
    m_tool = -1;
    m_erasing = false;
    m_picked.clear();
    m_editing.reset();
    d->editPointer = QPoint(-1, -1);
    m_numberEdit.reset();
    m_editor = false;
    m_loaded = annot::Document {};
    m_basePng.clear();
    m_picking = false;
    m_devicePerLogical = 0;
    m_zoom = 1;
    d->moveIds.clear();
    d->marqueeBase.clear();
    d->marqueeBox = QRect();
    d->alignTo.clear();
    d->guides.clear();
}

void AnnotationModel::setSelection(const QRect& selection)
{
    if (selection == m_document.crop)
        return;
    m_document.crop = selection;
    // Redactions take their colours from inside the selection (3.10), so
    // every one is made again. A spotlight's veil and a watermark end where the
    // selection does.
    annot::Change change;
    change.redactions = true;
    for (const QRect& box : annot::redactionBoxes(m_document))
        change.dirty |= QRectF(box);
    if (std::any_of(m_document.items.cbegin(), m_document.items.cend(),
            [](const annot::Item& item) { return item.kind == Kind::Spotlight || annot::isTiled(item); }))
        change.dirty = QRectF(QPointF(0, 0), QSizeF(m_document.canvas));
    touched(change);
    sync();
    smartSchedule();
}

QRect AnnotationModel::sampleBounds() const
{
    // The editor's redactions read all of the picture, whatever the crop (3.10).
    if (m_editor || m_document.crop.isEmpty())
        return QRect(QPoint(0, 0), m_document.canvas);
    return m_document.crop;
}

std::optional<quint32> AnnotationModel::skipped() const
{
    if (m_editing && m_editing->id != 0 && !m_editing->words)
        return m_editing->id;
    return std::nullopt;
}

std::optional<quint32> AnnotationModel::draft() const
{
    if (m_gesture != Gesture::Draw || !d->command || !d->applied)
        return std::nullopt;
    const auto* add = static_cast<const annot::AddItems*>(d->command.get());
    if (add->items.isEmpty() || !annot::isBrush(add->items[0]))
        return std::nullopt;
    return add->items[0].id;
}

std::optional<quint32> AnnotationModel::drawing() const
{
    if (m_gesture != Gesture::Draw || !d->command || !d->applied)
        return std::nullopt;
    const auto* add = static_cast<const annot::AddItems*>(d->command.get());
    if (add->items.isEmpty())
        return std::nullopt;
    return add->items[0].id;
}

std::optional<quint32> AnnotationModel::unworded() const
{
    if (m_editing && m_editing->words)
        return m_editing->id;
    return std::nullopt;
}

QImage AnnotationModel::composed()
{
    commitPending();
    if (m_base.isNull() || (!m_editor && m_document.items.isEmpty()))
        return {};
    return m_compositor->exportImage(m_document, m_base, sampleBounds());
}

annot::Project AnnotationModel::project() const
{
    const annot::Document doc = committed();
    if (m_base.isNull())
        return {};
    // The editor keeps the whole picture, and the crop in the document, so
    // what was cropped away can be brought back.
    if (m_editor)
        return annot::Project {doc, m_base, m_basePng};
    if (doc.items.isEmpty())
        return {};
    return annot::projectFromOverlay(doc, m_base, doc.crop);
}

// The document as committing the text under way would leave it, without
// committing it (project() is const).
annot::Document AnnotationModel::committed() const
{
    annot::Document doc = m_document;
    if (pathActive()) {
        const int index = annot::indexOf(doc, d->before.id);
        if (index >= 0) {
            if (d->pathNodes.size() < 2)
                doc.items.removeAt(index);
            else
                doc.items[index].points = d->pathNodes;
        }
    }
    if (m_editing) {
        if (const std::unique_ptr<annot::Command> command = textCommand(doc, m_editing->text))
            command->apply(doc);
    }
    return doc;
}

// ---- state for QML ---------------------------------------------------------

void AnnotationModel::setTool(int tool)
{
    if (tool < -1 || tool >= int(annot::tools().size()) || (tool == m_tool && !m_erasing))
        return;
    finishPath();
    if (m_gesture != Gesture::None)
        cancelGesture();
    commitPending();
    m_erasing = false;
    m_numberEdit.reset();
    // An object of another kind is let go of: the panel then shows the new
    // tool's style, which is what the next drawing gets.
    m_picking = false;
    if (tool >= 0) {
        const Kind kind = annot::tools()[tool].kind;
        m_picked.removeIf([this, kind](quint32 id) {
            const annot::Item* item = find(id);
            return !item || item->kind != kind;
        });
    }
    m_tool = tool;
    d->wheelSum = 0;
    // The redaction tool hides a line of text at a click (GitHub #129): the
    // text is read for it now, if the scan did not start on its own.
    if (toolKind() == Kind::Redact && !d->smart.ready && !d->smart.scanning)
        smartStart(false);
    sync();
}

// The eraser is no tool (it draws nothing, has no style of its own): the
// tool is put down for it, and any tool taken up puts it away (setTool).
void AnnotationModel::setErasing(bool on)
{
    if (on == m_erasing || (on && !active()))
        return;
    finishPath();
    if (m_gesture != Gesture::None)
        cancelGesture();
    commitPending();
    m_numberEdit.reset();
    m_picking = false;
    m_picked.clear();
    if (on)
        m_tool = -1;
    m_erasing = on;
    d->wheelSum = 0;
    sync();
}

void AnnotationModel::clearAll()
{
    if (!active() || m_gesture != Gesture::None)
        return;
    finishPath();
    commitPending();
    m_numberEdit.reset();
    m_picked.clear();
    QList<quint32> ids;
    for (const annot::Item& item : std::as_const(m_document.items))
        ids.append(item.id);
    if (!ids.isEmpty())
        push(std::make_unique<annot::RemoveItems>(ids));
    sync();
}

QVariantList AnnotationModel::toolList() const
{
    QVariantList list;
    for (const annot::ToolInfo& t : annot::tools()) {
        // No letter while the user's own key has it (#455): the digit chooses the tool.
        const bool taken = m_keys.captureTakesLetter(t.letter.toUpper().unicode());
        list.append(QVariantMap {{u"kind"_s, int(t.kind)}, {u"name"_s, annot::toolName(t.kind)},
            {u"letter"_s, taken ? QString() : QString(t.letter)}, {u"digit"_s, t.digit}, {u"glyph"_s, t.glyph}});
    }
    return list;
}

QString AnnotationModel::fontFamily() const
{
    return annot::annotationFont(18, false).family();
}

bool AnnotationModel::canUndo() const
{
    return pathActive() || m_stack.canUndo();
}

bool AnnotationModel::canRedo() const
{
    return m_stack.canRedo();
}

QString AnnotationModel::undoLabel() const
{
    return pathActive() ? tr("撤回节点") : m_stack.undoLabel();
}

QString AnnotationModel::redoLabel() const
{
    return m_stack.redoLabel();
}

bool AnnotationModel::panelVisible() const
{
    return active() && (m_tool >= 0 || m_erasing || !m_picked.isEmpty() || m_editing.has_value());
}

QVariantMap AnnotationModel::panel() const
{
    QVariantMap m;
    QVariantList colors;
    for (QRgb c : annot::palette())
        colors.append(colorHex(c));
    m[u"colors"_s] = colors;
    const std::optional<Target> target = styleTarget();
    if (!target) {
        m[u"kind"_s] = -1;
        m[u"selected"_s] = false;
        m[u"canRaise"_s] = false;
        m[u"canLower"_s] = false;
        if (m_erasing) { // the eraser's row: 清除全部 alone
            m[u"erasing"_s] = true;
            m[u"canClear"_s] = !m_document.items.isEmpty();
        }
        return m;
    }
    const Kind kind = target->kind;
    const bool mixed = target->mixed;
    // An object's sizes through the document's scale; a tool's as it
    // remembers them, which are logical already.
    annot::StyleMemory::Tool t = m_styles.tool(kind);
    if (!target->ids.isEmpty() || target->typing) {
        const annot::Style s = targetStyle(*target);
        const qreal dpr = this->dpr();
        t.color = s.color;
        t.width = annot::toLogicalPx(s.width, dpr);
        t.opacity = s.opacity;
        t.fill = s.fill;
        t.fillOpacity = s.fillOpacity;
        t.lineStyle = s.lineStyle;
        t.cornerRadius = s.cornerRadius > 0 ? std::min(64, annot::toLogicalPx(s.cornerRadius, dpr)) : 0;
        t.hollowArrow = s.hollowArrow;
        t.taperedArrow = s.taperedArrow;
        t.doubleArrow = s.doubleArrow;
        t.endBars = s.endBars;
        t.markerOpacity = s.markerOpacity;
        t.size = annot::toLogicalPx(s.fontPx, dpr);
        t.bold = s.bold;
        t.boxed = s.boxed;
        t.stroke = s.textStroke > 0 ? annot::toLogicalPx(s.textStroke, dpr) : 0;
        t.strokeColor = s.textStrokeColor;
        t.mode = s.redact;
        t.shape = s.shape;
        if (s.shape == annot::RedactShape::Brush)
            t.width = annot::toLogicalPx(s.width, dpr);
        t.spotlightShape = s.spotlightShape;
        t.spotlightOpacity = s.spotlightOpacity;
    } else if (kind == Kind::Spotlight) {
        // When the Spotlight tool is active and spotlights already exist,
        // reflect the live veil's colour and opacity on the panel.
        for (const annot::Item& item : m_document.items) {
            if (item.kind == Kind::Spotlight) {
                t.color = item.style.color;
                t.spotlightOpacity = item.style.spotlightOpacity;
            }
        }
    }
    // Objects of different kinds share the colour and the layer buttons only.
    m[u"kind"_s] = mixed ? -1 : int(kind);
    m[u"name"_s] = target->ids.size() > 1 ? tr("%1 个对象").arg(target->ids.size()) : annot::toolName(kind);
    m[u"color"_s] = colorHex(t.color);
    m[u"many"_s] = target->ids.size() > 1;
    if (mixed) {
        m[u"selected"_s] = true;
        m[u"canRaise"_s] = false;
        m[u"canLower"_s] = false;
        return m;
    }
    if (kind == Kind::Spotlight) {
        QStringList spotlightPalette;
        for (QRgb c : annot::spotlightColors())
            spotlightPalette.append(colorHex(c));
        m[u"colors"_s] = spotlightPalette;
        m[u"spotlightShape"_s] = annot::spotlightShapeName(t.spotlightShape);
        m[u"spotlightOpacity"_s] = t.spotlightOpacity;
        m[u"spotlightOpacities"_s] = variantList(annot::spotlightOpacities());
    }
    const annot::MarkerMode markerMode = target->ids.isEmpty() ? t.markerMode : targetStyle(*target).markerMode;
    if (usesWidth(kind) && !(kind == Kind::Marker && markerMode == annot::MarkerMode::Rectangle)) {
        m[u"width"_s] = t.width;
        m[u"widths"_s] = variantList(annot::sizePresets(kind));
    }
    if (annot::isLine(kind))
        m[u"lineMode"_s] = annot::lineModeName(t.lineMode == annot::LineMode::Spline ? annot::LineMode::Bezier : t.lineMode);
    if (usesLineStyle(kind) && !(kind == Kind::Arrow && t.taperedArrow))
        m[u"lineStyle"_s] = annot::lineStyleName(t.lineStyle);
    if (kind == Kind::Rect || (kind == Kind::Marker && markerMode == annot::MarkerMode::Rectangle)) {
        m[u"cornerRadius"_s] = t.cornerRadius;
        m[u"cornerRadii"_s] = variantList(annot::cornerRadiusPresets());
    }
    if (kind == Kind::Arrow) {
        m[u"hollowArrow"_s] = t.hollowArrow;
        m[u"taperedArrow"_s] = t.taperedArrow;
        m[u"doubleArrow"_s] = t.doubleArrow;
    }
    if (kind == Kind::Line)
        m[u"endBars"_s] = t.endBars;
    if (kind == Kind::Marker) {
        m[u"markerMode"_s] = annot::markerModeName(t.markerMode);
        m[u"markerOpacity"_s] = t.markerOpacity;
        m[u"markerOpacities"_s] = variantList(annot::markerOpacities());
    }
    if (usesOpacity(kind)) {
        m[u"opacity"_s] = t.opacity;
        m[u"opacities"_s] = variantList(annot::opacityPresets());
    }
    if (usesFill(kind)) {
        m[u"fill"_s] = annot::fillName(t.fill);
        m[u"fillOpacity"_s] = t.fillOpacity;
        m[u"fillOpacities"_s] = variantList(annot::fillOpacityPresets());
    }
    if (usesSize(kind)) {
        m[u"size"_s] = t.size;
        m[u"sizes"_s] = variantList(annot::sizePresets(kind));
    }
    const bool ofText = !target->ids.isEmpty() || target->typing;
    if (const annot::Style s = kind == Kind::Text && ofText ? targetStyle(*target) : annot::Style {}; s.tiled) {
        m[u"bold"_s] = t.bold;
        m[u"tiled"_s] = true;
        m[u"tileOpacity"_s] = s.tileOpacity;
        m[u"tileOpacities"_s] = variantList(annot::tileOpacityPresets());
        m[u"tileAngle"_s] = s.tileAngle;
        m[u"tileAngles"_s] = variantList(annot::tileAnglePresets());
        m[u"tileGap"_s] = annot::toLogicalPx(s.tileGap, dpr());
        m[u"tileGaps"_s] = variantList(annot::tileGapPresets());
    } else if (kind == Kind::Text) {
        m[u"tiled"_s] = false;
        m[u"bold"_s] = t.bold;
        m[u"boxed"_s] = t.boxed;
        // The outline: its width (0: none), the presets, and the colour it is
        // drawn in (automatic: the opposite of the text's) with whether that is automatic.
        m[u"stroke"_s] = t.stroke;
        m[u"strokes"_s] = variantList(annot::strokePresets());
        m[u"strokeAuto"_s] = t.strokeColor == 0;
        m[u"strokeColor"_s] = colorHex(t.strokeColor != 0 ? t.strokeColor : annot::inkOn(t.color));
    }
    if (kind == Kind::Redact) {
        m[u"mode"_s] = annot::redactModeName(t.mode);
        m[u"shape"_s] = annot::redactShapeName(t.shape);
        if (t.mode == annot::RedactMode::Mosaic || t.mode == annot::RedactMode::Blur)
            m[u"cell"_s] = target->ids.isEmpty() ? t.redactionSize(t.mode) : annot::toLogicalPx(targetStyle(*target).cell, dpr());
        if (t.shape == annot::RedactShape::Brush) {
            m[u"width"_s] = t.width;
            m[u"widths"_s] = variantList(annot::brushWidths());
        }
    }
    if (kind == Kind::Number) {
        int start = 1;
        for (const annot::Series& s : m_document.series) {
            if (s.id == m_document.currentSeries)
                start = s.start;
        }
        m[u"start"_s] = start;
        quint32 series = m_document.currentSeries;
        if (const annot::Item* item = find(target->id()))
            series = item->series;
        m[u"format"_s] = annot::numberFormatName(annot::formatOf(m_document, series));
    }
    m[u"selected"_s] = !target->ids.isEmpty();
    const bool layered = target->ids.size() == 1 && !m_editing;
    m[u"canRaise"_s] = layered && canReorder(1);
    m[u"canLower"_s] = layered && canReorder(-1);
    return m;
}

QVariantList AnnotationModel::selection() const
{
    if (m_editing)
        return {}; // the text box stands for it
    QVariantList list;
    const bool one = m_picked.size() == 1;
    for (const quint32 id : m_picked) {
        const annot::Item* item = find(id);
        if (!item)
            continue;
        const QRectF outline = frameOf(*item);
        // Handles reshape one object; several are moved, restyled, deleted together.
        const QList<QPointF> points = one ? annot::handles(*item) : QList<QPointF>();
        QVariantList handles;
        const bool bezierCurve = annot::isLine(item->kind) && item->style.lineMode == annot::LineMode::Bezier;
        const bool splineCurve = annot::isLine(item->kind) && item->style.lineMode == annot::LineMode::Spline;
        for (qsizetype i = 0; i < points.size(); ++i) {
            const bool isControl = (bezierCurve && i >= 2)
                || (splineCurve && (item->closed || (i > 0 && i + 1 < points.size())));
            handles.append(QVariantMap {{u"x"_s, points[i].x()}, {u"y"_s, points[i].y()}, {u"index"_s, int(i)},
                {u"control"_s, isControl}});
        }
        list.append(QVariantMap {{u"id"_s, int(item->id)}, {u"kind"_s, int(item->kind)}, {u"x"_s, outline.x()},
            {u"y"_s, outline.y()}, {u"width"_s, outline.width()}, {u"height"_s, outline.height()},
            {u"box"_s, annot::isBoxItem(*item)}, {u"curve"_s, bezierCurve},
            {u"handles"_s, handles}});
    }
    return list;
}

QVariantMap AnnotationModel::editing() const
{
    if (!m_editing)
        return {};
    if (m_editing->words) {
        const annot::Item* item = find(m_editing->id);
        if (!item)
            return {};
        const int f = std::max(1, item->style.fontPx);
        const annot::TextMetrics metrics = annot::textMetrics(QString(), f, false);
        const QPoint at = geometryOf(*item).wordsOrigin;
        const QString color = colorHex(annot::numberWordsColor(*item));
        return QVariantMap {{u"id"_s, int(m_editing->id)}, {u"token"_s, m_editing->token}, {u"x"_s, at.x()},
            {u"y"_s, at.y()}, {u"fontPx"_s, f}, {u"bold"_s, false}, {u"boxed"_s, false}, {u"color"_s, color},
            {u"fill"_s, color}, {u"text"_s, m_editing->text}, {u"pad"_s, 0}, {u"radius"_s, 0},
            {u"pitch"_s, metrics.pitch}, {u"ascent"_s, metrics.ascent}, {u"clickX"_s, m_editing->click.x()},
            {u"clickY"_s, m_editing->click.y()}, {u"number"_s, true}};
    }
    const annot::Style style = editingStyle();
    const int f = std::max(1, style.fontPx);
    // Ascent and pitch are the font's, whatever the words.
    const annot::TextMetrics metrics = annot::textMetrics(QString(), f, style.bold);
    const int pad = style.boxed ? qRound(0.3 * f) : 0; // as textGeometry() pads the box
    const qreal radius = style.boxed ? 0.25 * f : 0;
    // The outline the words get when committed (image px; 0 when none or boxed): the edit box draws it under the glyphs.
    annot::Item outlined;
    outlined.kind = Kind::Text;
    outlined.style = style;
    const int stroke = annot::textStrokeWidth(outlined);
    const QString strokeColor = colorHex(annot::textStrokeColorOf(outlined));
    return QVariantMap {{u"id"_s, int(m_editing->id)}, {u"token"_s, m_editing->token}, {u"x"_s, m_editing->at.x()},
        {u"y"_s, m_editing->at.y()}, {u"fontPx"_s, f}, {u"bold"_s, style.bold}, {u"boxed"_s, style.boxed},
        {u"color"_s, colorHex(style.boxed ? annot::inkOn(style.color) : style.color)},
        {u"fill"_s, colorHex(style.color)}, {u"text"_s, m_editing->text}, {u"pad"_s, pad}, {u"radius"_s, radius},
        {u"pitch"_s, metrics.pitch}, {u"ascent"_s, metrics.ascent}, {u"clickX"_s, m_editing->click.x()},
        {u"clickY"_s, m_editing->click.y()}, {u"stroke"_s, stroke}, {u"strokeColor"_s, strokeColor},
        {u"borderHot"_s, editingBorderHot()}};
}

QVariantMap AnnotationModel::numberEdit() const
{
    const annot::Item* item = find(m_numberEdit);
    if (!item || item->kind != Kind::Number || item->points.isEmpty())
        return {};
    return QVariantMap {{u"id"_s, int(item->id)}, {u"x"_s, item->points[0].x()}, {u"y"_s, item->points[0].y()},
        {u"value"_s, item->pinned ? *item->pinned : -1},
        {u"shown"_s, annot::numbers(m_document).value(item->id, 1)}};
}

QRectF AnnotationModel::gestureBounds() const
{
    // Cropping and selecting in the editor are far from any toolbar.
    if (m_gesture == Gesture::None || m_gesture == Gesture::Crop || m_gesture == Gesture::Marquee)
        return {};
    if (m_gesture == Gesture::MoveEditing) {
        const QRectF r(editingFrameRect());
        if (r.isEmpty())
            return {};
        const qreal m = 16 * dpr();
        return r.adjusted(-m, -m, m, m);
    }
    if (!d->command)
        return {};
    QRectF r;
    if (m_gesture == Gesture::Draw) {
        // Not in the document until it moved: measured on the command's copy.
        const auto* add = static_cast<const annot::AddItems*>(d->command.get());
        if (!add->items.isEmpty()) {
            const annot::Item& item = add->items[0];
            r = d->applied ? frameOf(item) : annot::bounds(item, dpr());
        }
    } else if (m_gesture == Gesture::Move) {
        for (const quint32 id : d->moveIds) {
            if (const annot::Item* item = find(id))
                r |= frameOf(*item);
        }
    } else if (const annot::Item* item = find(d->before.id)) {
        r = frameOf(*item);
    }
    if (r.isEmpty())
        r = QRectF(QPointF(d->last), QSizeF(1, 1));
    const qreal m = 16 * dpr();
    return r.adjusted(-m, -m, m, m);
}

QVariantList AnnotationModel::guides() const
{
    QVariantList list;
    for (const align::Guide& guide : std::as_const(d->guides)) {
        const bool upright = guide.from.x() == guide.to.x();
        list.append(QVariantMap {{u"x"_s, guide.from.x()}, {u"y"_s, guide.from.y()},
            {u"length"_s, upright ? guide.to.y() - guide.from.y() : guide.to.x() - guide.from.x()}, {u"upright"_s, upright},
            {u"size"_s, guide.kind != align::Guide::Kind::Edge}});
    }
    return list;
}

QRectF AnnotationModel::marquee() const
{
    return m_gesture == Gesture::Marquee && d->dragging ? QRectF(d->marqueeBox) : QRectF();
}

// ---- helpers ---------------------------------------------------------------

qint64 AnnotationModel::now() const
{
    return d->clock.elapsed();
}

qreal AnnotationModel::factor() const
{
    const qreal device = m_devicePerLogical > 0 ? m_devicePerLogical : dpr();
    return device / std::max<qreal>(0.01, m_zoom);
}

QRect AnnotationModel::room() const
{
    return m_editor ? QRect(QPoint(0, 0), m_document.canvas) : m_document.crop;
}

std::optional<quint32> AnnotationModel::single() const
{
    return m_picked.size() == 1 ? std::optional<quint32>(m_picked.first()) : std::nullopt;
}

qreal AnnotationModel::tolerance() const
{
    return 4 * factor(); // 3.2: lines count within half their width and 4 logical px
}

int AnnotationModel::reach() const
{
    return std::max(1, static_cast<int>(std::lround(6 * factor()))); // as CaptureSession reaches the selection's handles
}

int AnnotationModel::dragStart() const
{
    // Whole image pixels are the least a mouse position can differ by.
    return std::max(m_zoom > 1 ? 1 : 2, static_cast<int>(std::lround(3 * factor()))); // as CaptureSession starts a drag
}

int AnnotationModel::alignReach() const
{
    return std::max(1, static_cast<int>(std::lround(5 * factor()))); // logical px on the screen, at any zoom
}

std::optional<QRect> AnnotationModel::alignBox(const annot::Item& item) const
{
    std::optional<QRect> box;
    if (item.kind == Kind::Number)
        box = geometryOf(item).disc.toAlignedRect();
    else if (item.kind == Kind::Text && !annot::isTiled(item))
        box = annot::textGeometry(item).box;
    else if (item.kind != Kind::Redact && annot::isBoxItem(item))
        box = annot::itemBox(item);
    return box && !box->isEmpty() ? box : std::nullopt;
}

void AnnotationModel::alignFrom(const QList<annot::Item>& moving)
{
    d->alignTo.clear();
    d->alignAlike.clear();
    d->alignBox = QRect();
    if (moving.isEmpty())
        return;
    QSet<quint32> own;
    for (const annot::Item& item : moving) {
        const std::optional<QRect> box = alignBox(item);
        if (!box)
            return;
        own.insert(item.id);
        d->alignBox |= *box;
    }
    for (const annot::Item& item : std::as_const(m_document.items)) {
        if (own.contains(item.id))
            continue;
        if (const std::optional<QRect> box = alignBox(item)) {
            d->alignTo.append(*box);
            if (item.kind == moving.first().kind)
                d->alignAlike.append(*box);
        }
    }
}

bool AnnotationModel::aligns() const
{
    return !d->alignTo.isEmpty() && !(d->modifiers & Qt::AltModifier);
}

QPoint AnnotationModel::clampToSelection(QPoint p) const
{
    return clampInto(p, room());
}

std::optional<Kind> AnnotationModel::toolKind() const
{
    if (m_tool < 0 || m_tool >= int(annot::tools().size()))
        return std::nullopt;
    return annot::tools()[m_tool].kind;
}

const annot::Item* AnnotationModel::find(std::optional<quint32> id) const
{
    return id ? annot::findItem(m_document, *id) : nullptr;
}

std::optional<quint32> AnnotationModel::itemAt(QPoint p) const
{
    const std::optional<quint32> hit = annot::hitTest(m_document, QPointF(p), tolerance());
    // A watermark is there in the selection only, and comes after everything else.
    if (const annot::Item* item = find(hit); item && annot::isTiled(*item) && !sampleBounds().contains(p))
        return std::nullopt;
    return hit;
}

std::optional<quint32> AnnotationModel::drawnAt(QPoint p) const
{
    const std::optional<quint32> hit = itemAt(p);
    const annot::Item* item = find(hit);
    return item && !annot::isTiled(*item) ? hit : std::nullopt;
}

QPoint AnnotationModel::shownCopy(const annot::Item& item) const
{
    const annot::TileGrid grid = annot::tileGrid(item);
    const QRect seen = sampleBounds();
    return seen.contains(grid.centre) ? grid.centre : grid.copyAt(QRectF(seen).center());
}

QRectF AnnotationModel::frameOf(const annot::Item& item) const
{
    return annot::isTiled(item) ? annot::tileGrid(item).frame(shownCopy(item)) : annot::bounds(m_document, item);
}

// The selected object under `p`, even where others lie over it (3.6, 4.1):
// tested alone, a Number keeping the number it shows (its disc's width).
bool AnnotationModel::onSelected(QPoint p) const
{
    if (m_picked.isEmpty() || m_editing)
        return false;
    const QHash<quint32, int> shown = annot::numbers(m_document);
    for (const quint32 id : m_picked) {
        const annot::Item* item = find(id);
        if (!item || (annot::isTiled(*item) && !sampleBounds().contains(p)))
            continue;
        annot::Document probe;
        probe.canvas = m_document.canvas;
        probe.dpr = m_document.dpr;
        probe.items = {*item};
        if (item->kind == Kind::Number)
            probe.items[0].pinned = shown.value(item->id, 1);
        if (annot::hitTest(probe, QPointF(p), tolerance()) == item->id)
            return true;
    }
    return false;
}

int AnnotationModel::handleAt(QPoint p) const
{
    const annot::Item* item = find(single());
    if (!item || m_editing)
        return -1;
    const QList<QPointF> points = annot::handles(*item);
    const QPointF at = annot::pixelCentre(QPointF(p));
    const qreal reach = this->reach();
    int best = -1;
    qreal nearest = 0;
    for (qsizetype i = 0; i < points.size(); ++i) {
        const qreal distance = std::hypot(points[i].x() - at.x(), points[i].y() - at.y());
        if (distance <= reach && (best < 0 || distance < nearest)) {
            best = int(i);
            nearest = distance;
        }
    }
    return best;
}

// A handle of the editor's crop under `p`. With a tool on, a press inside
// the crop draws, and one on an object takes the object: the handles are
// reached from outside the crop then.
int AnnotationModel::cropHandleAt(QPoint p) const
{
    if (!m_editor || m_gesture != Gesture::None || m_editing || m_document.crop.isEmpty())
        return 0;
    const QRect crop = m_document.crop;
    if (crop.contains(p) && (m_tool >= 0 || m_erasing || drawnAt(p)))
        return 0;
    const Handle h = ws::capture::handleAt(crop, p, reach());
    // A corner's marks run along its two sides (EditCropFrame): the corner all the way.
    const int arm = static_cast<int>(std::lround(18 * factor()));
    const auto end = [arm](int at, int from, int length) { // -1: by the first edge, 1: by the last, 0: between
        const int near = std::min(arm, length / 4);
        return at < from + near ? -1 : at >= from + length - near ? 1 : 0;
    };
    const int x = end(p.x(), crop.x(), crop.width());
    const int y = end(p.y(), crop.y(), crop.height());
    switch (h) {
    case Handle::None:
    case Handle::Move:
        return 0;
    case Handle::Left:
        return int(y < 0 ? Handle::TopLeft : y > 0 ? Handle::BottomLeft : h);
    case Handle::Right:
        return int(y < 0 ? Handle::TopRight : y > 0 ? Handle::BottomRight : h);
    case Handle::Top:
        return int(x < 0 ? Handle::TopLeft : x > 0 ? Handle::TopRight : h);
    case Handle::Bottom:
        return int(x < 0 ? Handle::BottomLeft : x > 0 ? Handle::BottomRight : h);
    default:
        return int(h);
    }
}

QRgb AnnotationModel::colorAt(QPoint p) const
{
    QImage out;
    m_compositor->render(m_document, m_base, sampleBounds(), QRect(p, QSize(1, 1)), &out, skipped());
    return out.isNull() ? qRgb(0, 0, 0) : (out.pixel(0, 0) | 0xff000000u);
}

bool AnnotationModel::onHandle(QPoint p) const
{
    return active() && m_gesture == Gesture::None
        && (editingBorderAt(p) || handleAt(p) >= 0 || cropHandleAt(p) != 0);
}

std::optional<AnnotationModel::Target> AnnotationModel::styleTarget() const
{
    if (!active())
        return std::nullopt;
    Target target;
    if (m_editing) {
        if (m_editing->words && find(m_editing->id)) {
            target.kind = Kind::Number;
            target.ids = {m_editing->id};
            return target;
        }
        target.kind = Kind::Text;
        if (m_editing->id != 0 && find(m_editing->id))
            target.ids = {m_editing->id};
        else
            target.typing = true;
        return target;
    }
    for (const quint32 id : m_picked) {
        const annot::Item* item = find(id);
        if (!item)
            continue;
        if (target.ids.isEmpty())
            target.kind = item->kind;
        else if (item->kind != target.kind)
            target.mixed = true;
        target.ids.append(id);
    }
    if (!target.ids.isEmpty())
        return target;
    if (const std::optional<Kind> kind = toolKind()) {
        target.kind = *kind;
        return target;
    }
    return std::nullopt;
}

annot::Style AnnotationModel::targetStyle(const Target& target) const
{
    if (const annot::Item* item = find(target.id()))
        return item->style;
    if (target.typing && m_editing)
        return m_editing->style;
    return m_styles.forTool(target.kind, dpr());
}

annot::Style AnnotationModel::editingStyle() const
{
    if (!m_editing)
        return {};
    if (const annot::Item* item = find(m_editing->id ? std::optional<quint32>(m_editing->id) : std::nullopt))
        return item->style;
    return m_editing->style;
}

// The text's own typing area (image px): inside it, clicks place the caret;
// outside it (within editingGrabRect), drags reposition the live text box.
QRect AnnotationModel::editingContentRect() const
{
    if (!m_editing)
        return {};
    if (m_editing->words) {
        const annot::Item* item = find(m_editing->id);
        if (!item)
            return {};
        const int f = std::max(1, item->style.fontPx);
        QRect box(geometryOf(*item).wordsOrigin, annot::textMetrics(m_editing->text, f, false).size);
        box.setWidth(std::max(box.width(), std::max(1, f / 2)));
        box.setHeight(std::max(box.height(), 1));
        return box;
    }
    const annot::Style style = editingStyle();
    const int f = std::max(1, style.fontPx);
    const int minW = std::max(1, f / 2);
    QSize size = m_editing->measured;
    if (size.isEmpty())
        size = annot::textMetrics(m_editing->text, f, style.bold).size;
    return QRect(m_editing->at, QSize(std::max(size.width(), minW), std::max(size.height(), 1)));
}

// The visible edit frame around a live Text box (image px): outside the text
// (and its outline or boxed pill), sized in screen pixels via factor().
QRect AnnotationModel::editingFrameRect() const
{
    if (!m_editing)
        return {};
    const QRect content = editingContentRect();
    if (m_editing->words)
        return content;
    const annot::Style style = editingStyle();
    const int f = std::max(1, style.fontPx);
    annot::Item probe;
    probe.kind = Kind::Text;
    probe.style = style;
    const int pad = style.boxed ? qRound(0.3 * f) : annot::textStrokeWidth(probe);
    const int frameMargin = std::max(2, int(std::lround((style.boxed ? 4 : 6) * factor())));
    const int expand = pad + frameMargin;
    return content.adjusted(-expand, -expand, expand, expand);
}

// Outer reach of the live Text box's draggable border ring (image px).
QRect AnnotationModel::editingGrabRect() const
{
    if (!m_editing)
        return {};
    const QRect frame = editingFrameRect();
    if (m_editing->words)
        return frame;
    const int r = reach();
    return frame.adjusted(-r, -r, r, r);
}

bool AnnotationModel::editingBorderAt(QPoint p) const
{
    if (!m_editing || m_editing->words)
        return false;
    return editingGrabRect().contains(p) && !editingContentRect().contains(p);
}

bool AnnotationModel::editingBorderHot() const
{
    if (!m_editing || m_editing->words)
        return false;
    if (m_gesture == Gesture::MoveEditing)
        return true;
    const QPoint p = pointer();
    return p.x() >= 0 && editingBorderAt(p);
}

// The step that committing `text` is (3.8): a new text with words is added,
// a new one without is nothing; an old one without words is removed, a
// changed or moved one updated in one step, an unchanged one nothing.
std::unique_ptr<annot::Command> AnnotationModel::textCommand(const annot::Document& doc, const QString& text) const
{
    if (!m_editing)
        return nullptr;
    if (m_editing->words) { // a Number's words: empty is none, not a removed item
        const annot::Item* number = annot::findItem(doc, m_editing->id);
        if (!number || text.trimmed() == number->text)
            return nullptr;
        return std::make_unique<annot::Retext>(doc, number->id, text.trimmed());
    }
    const bool words = !text.trimmed().isEmpty();
    if (m_editing->id == 0) {
        if (!words)
            return nullptr;
        annot::Item item;
        item.id = doc.nextId;
        item.seq = doc.nextSeq;
        item.kind = Kind::Text;
        item.points = {QPointF(m_editing->at)};
        item.style = m_editing->style;
        item.text = text;
        if (annot::isTiled(item)) { // round the middle of the picture, wherever it was typed
            const QSize size = annot::textMetrics(text, std::max(1, item.style.fontPx), item.style.bold).size;
            item.points = {QPointF(room().center() - QPoint(size.width() / 2, size.height() / 2))};
        }
        return std::make_unique<annot::AddItems>(QList<annot::Item> {item});
    }
    const annot::Item* item = annot::findItem(doc, m_editing->id);
    if (!item)
        return nullptr;
    if (!words)
        return std::make_unique<annot::RemoveItems>(QList<quint32> {item->id});
    const QPoint delta = m_editing->at - annot::pixelAt(item->points.value(0));
    const bool moved = !delta.isNull();
    const bool retyped = text != item->text;
    if (!moved && !retyped)
        return nullptr;
    if (!moved)
        return std::make_unique<annot::Retext>(doc, item->id, text);
    auto move = std::make_unique<annot::MoveItems>(QList<quint32> {item->id}, delta);
    move->merge = false;
    if (!retyped)
        return move;
    std::vector<std::unique_ptr<annot::Command>> steps;
    steps.push_back(std::make_unique<annot::Retext>(doc, item->id, text));
    steps.push_back(std::move(move));
    return std::make_unique<annot::Batch>(std::move(steps));
}

void AnnotationModel::push(std::unique_ptr<annot::Command> command)
{
    // A number just put down, its words not finished: it is a step before whatever comes now
    // (a restyle from the panel), so that undo takes them back in order.
    if (d->placing)
        m_stack.pushApplied(std::move(d->placing), now());
    touched(m_stack.push(std::move(command), m_document, now()));
}

// Every change the document went through: the compositor drops what it
// kept of the items, the canvas draws the tiles again. An empty region is
// nothing to draw (the canvas reads an empty one as all of it).
void AnnotationModel::touched(const annot::Change& change)
{
    m_compositor->invalidate(change);
    if (change.redactions)
        d->smart.hits.reset(); // what is still to hide changes with what is hidden
    if (change.crop && m_editor)
        smartSchedule();
    for (const QRectF& area : change.areas()) {
        if (!area.isEmpty())
            emit changed(area);
    }
}

// After undo and redo: what was selected or renumbered may be gone.
void AnnotationModel::keepValid()
{
    m_picked.removeIf([this](quint32 id) { return !find(id); });
    if (m_numberEdit && !find(m_numberEdit))
        m_numberEdit.reset();
}

void AnnotationModel::sync()
{
    Private::Shown& s = d->shown;
    if (m_tool != s.tool || m_erasing != s.erasing) {
        s.tool = m_tool;
        s.erasing = m_erasing;
        emit toolChanged();
    }
    const bool undo = canUndo();
    const bool redo = canRedo();
    const QString undoText = undoLabel();
    const QString redoText = redoLabel();
    if (undo != s.canUndo || redo != s.canRedo || undoText != s.undoLabel || redoText != s.redoLabel) {
        s.canUndo = undo;
        s.canRedo = redo;
        s.undoLabel = undoText;
        s.redoLabel = redoText;
        emit historyChanged();
    }
    if (itemCount() != s.itemCount) {
        s.itemCount = itemCount();
        emit itemsChanged();
    }
    const bool visible = panelVisible();
    QVariantMap panelNow = panel();
    if (visible != s.panelVisible || panelNow != s.panel) {
        s.panelVisible = visible;
        s.panel = std::move(panelNow);
        emit panelChanged();
    }
    QVariantList selectionNow = selection();
    if (selectionNow != s.selection) {
        s.selection = std::move(selectionNow);
        emit selectionChanged();
    }
    QVariantMap editingNow = editing();
    if (editingNow != s.editing) {
        s.editing = std::move(editingNow);
        emit editingChanged();
    }
    QVariantMap numberNow = numberEdit();
    if (numberNow != s.numberEdit) {
        s.numberEdit = std::move(numberNow);
        emit numberEditChanged();
    }
    const bool gesture = gestureActive();
    const QRectF gestureRect = gestureBounds();
    if (gesture != s.gestureActive || gestureRect != s.gestureBounds) {
        s.gestureActive = gesture;
        s.gestureBounds = gestureRect;
        emit gestureChanged();
    }
    if (m_editor != s.editor) {
        s.editor = m_editor;
        emit editorChanged();
    }
    if (m_document.crop != s.crop) {
        s.crop = m_document.crop;
        emit cropChanged();
    }
    const QRectF box = marquee();
    if (box != s.marquee) {
        s.marquee = box;
        emit marqueeChanged();
    }
    QVariantList guidesNow = guides();
    if (guidesNow != s.guides) {
        s.guides = std::move(guidesNow);
        emit guidesChanged();
    }
    if (m_picking != s.picking) {
        s.picking = m_picking;
        emit pickingChanged();
    }
    s.selectedCount = static_cast<int>(m_picked.size());
    const int found = smartFound();
    const bool busy = smartBusy();
    if (found != s.smartFound || busy != s.smartBusy) {
        s.smartFound = found;
        s.smartBusy = busy;
        emit smartChanged();
    }
    const QRectF target = textTarget();
    const bool targetHidden = textTargetHidden();
    if (target != s.textTarget || targetHidden != s.textTargetHidden) {
        s.textTarget = target;
        s.textTargetHidden = targetHidden;
        emit textTargetChanged();
    }
}

// ---- the mouse -------------------------------------------------------------

bool AnnotationModel::pressFirst(QPoint p, Qt::KeyboardModifiers modifiers)
{
    if (!active())
        return false;
    d->afterTyping = std::exchange(d->endedTyping, false);
    if (pathActive()) {
        const QPoint at = clampToSelection(p);
        // A line closes into a shape on its first vertex; an arrow has a head to put somewhere.
        if (d->before.kind == Kind::Line && d->pathNodes.size() >= 3
            && QLineF(QPointF(at), d->pathNodes.first()).length() <= reach()) {
            finishPath(true);
            return true;
        }
        const QPoint joined = clampToSelection(lineEndNear(at, d->before.id, modifiers));
        QPointF vertex = annot::pixelCentre(joined);
        if (modifiers & Qt::ShiftModifier && joined == at)
            vertex = annot::snapAngle(d->pathNodes.last(), vertex);
        vertex = annot::pixelCentre(clampToSelection(annot::pixelAt(vertex)));
        const bool tooClose = d->before.style.lineMode == annot::LineMode::Spline
            ? QLineF(vertex, d->pathNodes.last()).length() < dragStart()
            : vertex == d->pathNodes.last();
        if (!tooClose)
            d->pathNodes.append(vertex);
        d->last = annot::pixelAt(vertex);
        d->modifiers = modifiers;
        updateGesture();
        sync();
        return true;
    }
    if (m_gesture != Gesture::None)
        finishGesture(); // a release that never came
    m_numberEdit.reset();
    if (m_picking) {
        // The eyedropper: the pixel as drawn, annotations included.
        m_picking = false;
        if (QRect(QPoint(0, 0), m_document.canvas).contains(p))
            setPanel(QVariantMap {{u"color"_s, colorHex(colorAt(p))}});
        sync();
        return true;
    }
    if (m_editing) {
        if (editingBorderAt(p)) {
            startMoveEditing(p, modifiers);
            sync();
            return true;
        }
        // The text box takes the presses inside it; one outside its frame
        // commits the text (3.6, step 1).
        if (editingContentRect().contains(p)) {
            sync();
            return true;
        }
        const bool words = m_editing->words;
        const bool tiled = editingStyle().tiled; // the click shows the watermark: nobody types over it at once
        d->endedTyping = !m_editing->text.trimmed().isEmpty();
        commitPending();
        sync();
        if (m_editing)
            return true;
        // A Number's words end with the press, which goes on to put the next
        // number down (or whatever it was for): one click a number. With the
        // text tool likewise, where it can type: one click, and the next text
        // begins there (or the text under it opens), not a click to end this
        // one and another to begin (GitHub #574). Under any other tool, and
        // with none, the press only ended the text.
        return !words && (tiled || !(toolKind() == Kind::Text && room().contains(p)));
    }
    const int handle = handleAt(p);
    if (handle >= 0) {
        startReshape(handle, p, modifiers);
        sync();
        return true;
    }
    if (const int crop = cropHandleAt(p); crop != 0) {
        startCrop(crop, p);
        sync();
        return true;
    }
    sync();
    return false;
}

bool AnnotationModel::pressSecond(QPoint p, Qt::KeyboardModifiers modifiers)
{
    if (!active())
        return false;
    if (m_gesture != Gesture::None)
        finishGesture();
    m_numberEdit.reset();
    if (m_editing) { // pressFirst() takes these; for a caller that skipped it
        commitPending();
        sync();
        return true;
    }
    d->reopenWords = false;
    // Shift beside the selection, nothing drawn there: the session outlines
    // the element under it and adds that, whatever is taken up (GitHub #776).
    if (!m_editor && (modifiers & Qt::ShiftModifier) && !room().contains(p) && !itemAt(p) && !onSelected(p)) {
        m_picked.clear();
        sync();
        return false;
    }
    if (m_erasing) {
        startErase(p);
        sync();
        return true;
    }
    if (const std::optional<Kind> kind = toolKind()) {
        // 3.6, step 4: the selected objects move, a text is edited, a number
        // picked up; anything else inside the selection is drawn on.
        if (onSelected(p)) {
            d->reopenWords = m_picked.size() == 1;
            startMove(m_picked, p, modifiers);
            sync();
            return true;
        }
        // A text under the text tool, a number under the number tool: picked
        // up, so a drag moves it; a click on the text opens it for typing
        // (at the release, finishGesture()).
        const annot::Item* under = find(drawnAt(p));
        if (under && under->kind == *kind && (*kind == Kind::Text || *kind == Kind::Number)) {
            d->reopenWords = m_picked == QList<quint32> {under->id};
            m_picked = {under->id};
            startMove(m_picked, p, modifiers);
            sync();
            return true;
        }
        m_picked.clear();
        if (!room().contains(p)) {
            emit notice(m_editor ? tr("只能在图片里画") : tr("只能在选区里画"));
            sync();
            return true;
        }
        if (*kind == Kind::Text)
            beginNewText(p);
        else
            startDraw(*kind, p, modifiers);
        sync();
        return true;
    }
    // 3.6, step 5: without a tool an object is picked up; Shift adds it to
    // the selected ones, or takes it from them; a press elsewhere lets them
    // go and, in the overlay, leaves the press to the session; in the editor
    // it starts a box that selects what it touches.
    const bool shift = modifiers & Qt::ShiftModifier;
    if (const std::optional<quint32> hit = itemAt(p)) {
        if (shift) {
            if (!m_picked.removeOne(*hit))
                m_picked.append(*hit);
            sync();
            return true; // taken; nothing to drag
        }
        if (!m_picked.contains(*hit))
            m_picked = {*hit};
        startMove(m_picked, p, modifiers);
        sync();
        return true;
    }
    if (m_editor) {
        startMarquee(p, modifiers);
        sync();
        return true;
    }
    if (!m_picked.isEmpty()) {
        m_picked.clear();
        sync();
    }
    return false;
}

qreal AnnotationModel::eraserRadius() const
{
    return kEraserSize * factor() / 2; // as wide on the screen at any zoom
}

void AnnotationModel::startErase(QPoint p)
{
    m_picked.clear();
    d->command.reset();
    d->applied = false;
    d->dragging = false;
    d->pressAt = d->last = d->erasedTo = p;
    m_gesture = Gesture::Erase;
    eraseTo(p);
}

// Looked under at steps no longer than the tip's radius, so a quick drag jumps
// over nothing. All that one drag takes is one removal (one undo step, and Esc
// mid-drag puts all of it back): made again, with the new ones, as it grows.
void AnnotationModel::eraseTo(QPoint p)
{
    const qreal radius = eraserRadius();
    const QPointF from(d->erasedTo);
    const QPointF way = QPointF(p) - from;
    d->erasedTo = p;
    const int steps = std::max(1, static_cast<int>(std::ceil(std::hypot(way.x(), way.y()) / radius)));
    annot::Document left = m_document; // what is still there
    // A watermark is under half of what the eraser goes over: only a click on it takes it (finishGesture()).
    left.items.removeIf([](const annot::Item& item) { return annot::isTiled(item); });
    QList<quint32> hit;
    for (int i = 1; i <= steps; ++i) {
        const QPointF at = from + way * (qreal(i) / steps);
        while (const std::optional<quint32> id = annot::hitTest(left, at, radius)) {
            hit.append(*id);
            left.items.removeIf([&](const annot::Item& item) { return item.id == *id; });
        }
    }
    if (hit.isEmpty())
        return;
    annot::Change change;
    if (d->command) {
        hit = static_cast<const annot::RemoveItems*>(d->command.get())->ids + hit;
        change = d->command->revert(m_document);
    }
    d->command = std::make_unique<annot::RemoveItems>(hit);
    change.merge(d->command->apply(m_document));
    d->applied = true;
    touched(change);
}

void AnnotationModel::startDraw(Kind kind, QPoint p, Qt::KeyboardModifiers modifiers)
{
    // A line may begin on another one's end as well (Ctrl).
    const QPoint at = clampToSelection(annot::isLine(kind) ? lineEndNear(clampToSelection(p), 0, modifiers) : p);
    annot::Item item;
    item.id = m_document.nextId;
    item.seq = m_document.nextSeq;
    item.kind = kind;
    item.style = m_styles.forTool(kind, dpr());
    switch (kind) {
    case Kind::Rect:
    case Kind::Ellipse:
    case Kind::Redact:
    case Kind::Spotlight:
        if (kind == Kind::Redact) {
            item.seed = QRandomGenerator::global()->generate64();
            item.ofPicture = true; // whatever its mode is now, Blur chosen later is a real one
            if (!annot::isBrush(item))
                item.style.width = annot::Style {}.width; // the tool's width is the brush's
        }
        if (kind == Kind::Spotlight) {
            // Keep a new cutout's veil aligned with any spotlight already on the canvas.
            for (const annot::Item& existing : m_document.items) {
                if (existing.kind == Kind::Spotlight) {
                    item.style.color = existing.style.color;
                    item.style.spotlightOpacity = existing.style.spotlightOpacity;
                }
            }
        }
        if (annot::isBrush(item) || annot::isLasso(item)) {
            item.points = {annot::pixelCentre(QPointF(at))};
            break;
        }
        item.points = annot::boxPoints(annot::pixelBox(at, at));
        break;
    case Kind::Arrow:
    case Kind::Line:
        item.points = {annot::pixelCentre(QPointF(at)), annot::pixelCentre(QPointF(at))};
        break;
    case Kind::Pen:
    case Kind::Marker:
        if (kind == Kind::Marker && item.style.markerMode == annot::MarkerMode::Rectangle)
            item.points = annot::boxPoints(annot::pixelBox(at, at));
        else if (kind == Kind::Marker && item.style.markerMode == annot::MarkerMode::Line)
            item.points = {annot::pixelCentre(at), annot::pixelCentre(at)};
        else
            item.points = {annot::pixelCentre(QPointF(at))};
        break;
    case Kind::Number:
        item.points = {annot::pixelCentre(QPointF(at))};
        item.series = m_document.currentSeries;
        break;
    case Kind::Text:
        return; // beginNewText()
    }
    if (annot::isStrokeItem(item) && !annot::isBrush(item))
        d->strokeSampler = annot::StrokeSampler(item.points.first(), 4 * factor(), 4 * factor());
    d->before = item;
    alignFrom({item});
    d->command = std::make_unique<annot::AddItems>(QList<annot::Item> {item});
    d->applied = false;
    d->dragging = false;
    d->pressAt = at;
    d->last = at;
    d->modifiers = modifiers;
    m_gesture = Gesture::Draw;
    if (annot::isLine(kind) && item.style.lineMode == annot::LineMode::Polyline) {
        d->pathNodes = {item.points.first()};
        touched(d->command->apply(m_document));
        d->applied = true;
        m_picked = {item.id};
        emit notice(kind == Kind::Arrow ? tr("单击添加节点 · 双击/回车结束，箭头在最后一点 · 退格撤回 · Esc 取消")
                                        : tr("单击添加节点 · 点击起点闭合 · 双击/回车结束 · 退格撤回 · Esc 取消"));
    }
    if (kind == Kind::Number) {
        // One click puts a number down (3.9); a drag then carries it.
        touched(d->command->apply(m_document));
        d->applied = true;
    }
}

void AnnotationModel::startMove(const QList<quint32>& ids, QPoint p, Qt::KeyboardModifiers modifiers)
{
    const annot::Item* item = ids.isEmpty() ? nullptr : find(ids.first());
    if (!item)
        return;
    auto move = std::make_unique<annot::MoveItems>(ids, QPoint());
    move->merge = false; // a drag is a step of its own
    d->before = *item;
    d->moveIds = ids;
    QList<annot::Item> moving;
    for (const quint32 id : ids) {
        if (const annot::Item* one = find(id))
            moving.append(*one);
    }
    alignFrom(moving);
    d->command = std::move(move);
    d->applied = true; // moved by nothing: the document is as it would be
    d->dragging = false;
    d->pressAt = p;
    d->last = p;
    d->modifiers = modifiers;
    m_gesture = Gesture::Move;
}

void AnnotationModel::startMoveEditing(QPoint p, Qt::KeyboardModifiers modifiers)
{
    if (!m_editing || m_editing->words)
        return;
    d->command.reset();
    d->applied = false;
    d->dragging = false;
    d->editOrigin = m_editing->at;
    d->pressAt = p;
    d->last = p;
    d->modifiers = modifiers;
    m_gesture = Gesture::MoveEditing;
}

void AnnotationModel::startCrop(int handle, QPoint p)
{
    auto crop = std::make_unique<annot::SetCrop>(m_document, m_document.crop);
    d->cropStart = m_document.crop;
    d->handle = handle;
    d->command = std::move(crop);
    d->applied = true; // cropped to itself
    d->dragging = false;
    d->pressAt = p;
    d->last = p;
    d->modifiers = {};
    m_gesture = Gesture::Crop;
}

// A box dragged over the empty picture selects the objects it touches; with
// Shift they join the ones selected already.
void AnnotationModel::startMarquee(QPoint p, Qt::KeyboardModifiers modifiers)
{
    const bool shift = modifiers & Qt::ShiftModifier;
    d->marqueeBase = shift ? m_picked : QList<quint32>();
    if (!shift)
        m_picked.clear();
    d->marqueeBox = QRect(p, QSize(1, 1));
    d->command.reset();
    d->applied = false;
    d->dragging = false;
    d->pressAt = p;
    d->last = p;
    d->modifiers = modifiers;
    m_gesture = Gesture::Marquee;
}

void AnnotationModel::startReshape(int handle, QPoint p, Qt::KeyboardModifiers modifiers)
{
    const annot::Item* item = find(single());
    if (!item)
        return;
    auto reshape = std::make_unique<annot::Reshape>(item->id, *item, *item);
    reshape->merge = false;
    d->before = *item;
    alignFrom(annot::isBoxItem(*item) ? QList<annot::Item> {*item} : QList<annot::Item>());
    d->handle = handle;
    d->own = handlePixel(*item, handle);
    d->command = std::move(reshape);
    d->applied = true; // reshaped to itself
    d->dragging = false;
    d->pressAt = p;
    d->last = p;
    d->modifiers = modifiers;
    m_gesture = Gesture::Reshape;
}

QPoint AnnotationModel::lineEndNear(QPoint p, quint32 except, Qt::KeyboardModifiers modifiers) const
{
    if (!(modifiers & Qt::ControlModifier))
        return p;
    const QPointF from = annot::pixelCentre(QPointF(p));
    qreal best = 10 * factor(); // logical px on the screen, at any zoom
    QPoint found = p;
    for (const annot::Item& item : m_document.items) {
        if (!annot::isLine(item.kind) || item.id == except)
            continue;
        // A curve's two points after its ends shape it: nothing joins there.
        const qsizetype ends = item.style.lineMode == annot::LineMode::Bezier ? std::min<qsizetype>(2, item.points.size()) : item.points.size();
        for (qsizetype i = 0; i < ends; ++i) {
            const qreal distance = QLineF(from, item.points[i]).length();
            if (distance <= best) {
                best = distance;
                found = annot::pixelAt(item.points[i]);
            }
        }
    }
    return found;
}

annot::Item AnnotationModel::shapeTo(QPoint p, bool constrain)
{
    const QRect room = this->room();
    QPoint to = clampToSelection(p);
    const annot::Item& start = d->before;
    if (annot::isLine(start.kind)) {
        // Onto another line's end (Ctrl): that point exactly, whatever Shift would make of the angle.
        const QPoint joined = clampToSelection(lineEndNear(to, start.id, d->modifiers));
        constrain = constrain && joined == to;
        to = joined;
    }
    if (annot::isBoxItem(start)) {
        // The press's pixel and the one under the mouse, both inside (3.4):
        // the box as reshaped() spans it from its 1 x 1 start.
        if (constrain || !aligns())
            return annot::reshaped(start, int(annot::BoxHandle::BottomRight),
                QPointF(constrain ? fitSquare(d->pressAt, to, room) : to), constrain);
        align::Spanned held = align::spanned({d->pressAt, to}, {.alike = d->alignAlike}, d->alignTo, alignReach(), room);
        d->guides = std::move(held.guides);
        return annot::reshaped(annot::translated(start, held.span.anchor - d->pressAt), int(annot::BoxHandle::BottomRight),
            QPointF(held.span.to), false);
    }
    if (annot::isLineItem(start)) {
        annot::Item made = annot::reshaped(start, int(annot::LineHandle::End), QPointF(to), constrain);
        if (annot::isLine(start.kind) && start.style.lineMode == annot::LineMode::Bezier) {
            const QPointF delta = made.points[1] - made.points[0];
            const QPointF bend(-delta.y() / 4, delta.x() / 4);
            made.points.append(annot::pixelCentre(clampToSelection(annot::pixelAt(made.points[0] + delta / 3 + bend))));
            made.points.append(annot::pixelCentre(clampToSelection(annot::pixelAt(made.points[0] + delta * (2.0 / 3) + bend))));
        }
        return constrain ? fitLine(start, made, room) : made;
    }
    annot::Item made = start;
    // A Number stays where it was put down and, dragged, points at where the
    // mouse is with an arrow drawn out of it (annot::numberLeader(); GitHub
    // #639); Shift turns that in steps of 15°, as an arrow's.
    const QPointF from = start.points.value(0);
    QPointF tip = annot::pixelCentre(QPointF(to));
    if (constrain)
        tip = annot::pixelCentre(clampToSelection(annot::pixelAt(annot::snapAngle(from, tip))));
    made.points = {from, tip};
    return made;
}

annot::Item AnnotationModel::strokeTo(const annot::Item& stroke, QPoint p, bool constrain)
{
    const QPoint to = clampToSelection(p);
    if (annot::isLasso(stroke))
        constrain = false; // an outline round an area: Shift has no straight line to make of it
    if (!constrain && !annot::isBrush(stroke)) {
        annot::Item made = stroke;
        // Logical screen distances, also when zooming in the editor.
        d->strokeSampler.append(made.points, annot::pixelCentre(to));
        return made;
    }
    annot::Item made = annot::reshaped(stroke, int(annot::LineHandle::End), QPointF(to), constrain);
    if (constrain) {
        made = fitLine(stroke, made, room());
        if (!annot::isBrush(stroke))
            d->strokeSampler = annot::StrokeSampler(made.points.last(), 4 * factor(), 4 * factor());
    }
    return made;
}

void AnnotationModel::move(QPoint p, Qt::KeyboardModifiers modifiers)
{
    if (m_gesture == Gesture::None
        || (!d->command && m_gesture != Gesture::Marquee && m_gesture != Gesture::MoveEditing && m_gesture != Gesture::Erase))
        return;
    if (d->spaceHeld && canCarryGesture()) {
        carryGesture(p - d->spaceAt);
        d->spaceAt = p;
        d->last = p;
        d->modifiers = modifiers;
        sync();
        return;
    }
    d->last = p;
    d->modifiers = modifiers;
    if (!d->dragging && (p - d->pressAt).manhattanLength() >= dragStart())
        d->dragging = true;
    updateGesture();
    sync();
}

bool AnnotationModel::canCarryGesture() const
{
    if (!active() || m_editing)
        return false;
    switch (m_gesture) {
    case Gesture::Draw:
        return d->command && !pathActive() && !annot::isStrokeItem(d->before);
    case Gesture::Reshape:
    case Gesture::Marquee:
        return true;
    case Gesture::Crop:
        return d->handle != int(Handle::Move);
    case Gesture::Move:
    case Gesture::MoveEditing:
    case Gesture::Erase:
    case Gesture::None:
        return false;
    }
    return false;
}

bool AnnotationModel::spaceHeld() const
{
    return d->spaceHeld && canCarryGesture();
}

bool AnnotationModel::setSpaceHeld(bool held)
{
    if (held) {
        if (!canCarryGesture())
            return false;
        if (!d->spaceHeld) {
            d->spaceHeld = true;
            d->spaceAt = d->last;
        }
        return true;
    }
    if (!std::exchange(d->spaceHeld, false))
        return false;
    if (m_gesture != Gesture::None) {
        updateGesture();
        sync();
    }
    return true;
}

void AnnotationModel::carryGesture(QPoint delta)
{
    if (delta.isNull())
        return;
    d->guides.clear();
    switch (m_gesture) {
    case Gesture::Draw: {
        auto* add = static_cast<annot::AddItems*>(d->command.get());
        if (!add || add->items.isEmpty())
            return;
        const QRect room = this->room();
        if (d->applied) {
            const QPoint step = clampedItemStep(add->items[0], delta, room);
            if (step.isNull())
                return;
            d->pressAt += step;
            d->before = annot::translated(d->before, step);
            annot::Change change = add->revert(m_document);
            add->items[0] = annot::translated(add->items[0], step);
            change.merge(add->apply(m_document));
            touched(change);
            d->spaceMoved = true;
        } else {
            const QPoint nextPress = clampInto(d->pressAt + delta, room);
            const QPoint step = nextPress - d->pressAt;
            if (step.isNull())
                return;
            d->pressAt = nextPress;
            d->before = annot::translated(d->before, step);
            add->items[0] = annot::translated(add->items[0], step);
            d->spaceMoved = true;
        }
        break;
    }
    case Gesture::Reshape: {
        auto* reshape = static_cast<annot::Reshape*>(d->command.get());
        if (!reshape)
            return;
        const QRect canvas(QPoint(0, 0), m_document.canvas);
        const QPoint step = clampedItemStep(reshape->after, delta, canvas);
        if (step.isNull())
            return;
        d->dragging = true;
        d->pressAt += step;
        d->own += step;
        d->before = annot::translated(d->before, step);
        annot::Change change = reshape->revert(m_document);
        reshape->after = annot::translated(reshape->after, step);
        change.merge(reshape->apply(m_document));
        touched(change);
        d->spaceMoved = true;
        break;
    }
    case Gesture::Crop: {
        auto* crop = static_cast<annot::SetCrop*>(d->command.get());
        if (!crop)
            return;
        const QRect canvas(QPoint(0, 0), m_document.canvas);
        const QRect moved = dragHandle(m_document.crop, Handle::Move, delta, canvas);
        const QPoint step = moved.topLeft() - m_document.crop.topLeft();
        if (step.isNull())
            return;
        d->dragging = true;
        d->pressAt += step;
        d->cropStart.translate(step);
        annot::Change change = crop->revert(m_document);
        crop->after = moved;
        change.merge(crop->apply(m_document));
        touched(change);
        d->spaceMoved = true;
        break;
    }
    case Gesture::Marquee: {
        const QRect canvas(QPoint(0, 0), m_document.canvas);
        const QRect moved = dragHandle(d->marqueeBox, Handle::Move, delta, canvas);
        const QPoint step = moved.topLeft() - d->marqueeBox.topLeft();
        if (step.isNull())
            return;
        d->pressAt += step;
        d->marqueeBox = moved;
        QList<quint32> picked = d->marqueeBase;
        if (d->dragging) {
            for (const annot::Item& item : std::as_const(m_document.items)) {
                if (!picked.contains(item.id) && !annot::isTiled(item) && annot::bounds(m_document, item).intersects(QRectF(d->marqueeBox)))
                    picked.append(item.id);
            }
        }
        m_picked = picked;
        d->spaceMoved = true;
        break;
    }
    case Gesture::Move:
    case Gesture::MoveEditing:
    case Gesture::Erase:
    case Gesture::None:
        break;
    }
}

// The gesture's command brought to where the mouse is: reverted, changed
// and applied again, the old place and the new one drawn again (3.7).
void AnnotationModel::updateGesture()
{
    if (m_gesture == Gesture::Erase) {
        eraseTo(d->last);
        return;
    }
    if (!d->command && m_gesture != Gesture::Marquee && m_gesture != Gesture::MoveEditing)
        return;
    const bool constrain = d->modifiers & Qt::ShiftModifier;
    d->guides.clear();
    switch (m_gesture) {
    case Gesture::Draw: {
        auto* add = static_cast<annot::AddItems*>(d->command.get());
        if (add->items.isEmpty())
            return;
        const annot::Item& current = add->items[0];
        // A stroke keeps every point from the press on; a shape is made
        // again from the press, once the mouse went past the drag start.
        annot::Item next = current;
        if (pathActive()) {
            next.points = d->pathNodes;
            const QPoint joined = clampToSelection(lineEndNear(clampToSelection(d->last), current.id, d->modifiers));
            QPointF preview = annot::pixelCentre(joined);
            if (constrain && joined == clampToSelection(d->last))
                preview = annot::pixelCentre(clampToSelection(annot::pixelAt(annot::snapAngle(next.points.last(), preview))));
            if (next.points.size() == 1 || preview != next.points.last())
                next.points.append(preview);
        } else if (annot::isStrokeItem(current))
            next = strokeTo(current, d->last, constrain);
        else if (d->dragging)
            next = shapeTo(d->last, constrain);
        const bool show = pathActive() || d->dragging || current.kind == Kind::Number;
        if (next == current && show == d->applied)
            return;
        std::optional<QRectF> grown;
        if (d->applied && show && annot::isStroke(current.kind)) // a brush moves every redaction (its change says so)
            grown = strokeGrowth(current, next);
        annot::Change change;
        if (d->applied)
            change = add->revert(m_document);
        add->items[0] = std::move(next);
        d->applied = show;
        if (show)
            change.merge(add->apply(m_document));
        if (grown) {
            change.dirty = *grown; // the stroke's recipe still goes (change.ids)
            change.parts.clear();
        }
        touched(change);
        break;
    }
    case Gesture::Crop: {
        if (!d->dragging)
            return;
        auto* crop = static_cast<annot::SetCrop*>(d->command.get());
        const QRect canvas(QPoint(0, 0), m_document.canvas);
        const QRect to = dragHandle(d->cropStart, Handle(d->handle), d->last - d->pressAt, canvas);
        if (to == crop->after)
            return;
        annot::Change change = crop->revert(m_document);
        crop->after = to;
        change.merge(crop->apply(m_document));
        touched(change);
        break;
    }
    case Gesture::Marquee: {
        const QRect box = spanRect(d->pressAt, d->last);
        d->marqueeBox = box;
        QList<quint32> picked = d->marqueeBase;
        if (d->dragging) {
            for (const annot::Item& item : std::as_const(m_document.items)) {
                if (!picked.contains(item.id) && !annot::isTiled(item) && annot::bounds(m_document, item).intersects(QRectF(box)))
                    picked.append(item.id);
            }
        }
        m_picked = picked;
        break;
    }
    case Gesture::Move: {
        if (!d->dragging)
            return;
        auto* move = static_cast<annot::MoveItems*>(d->command.get());
        QPoint delta = d->last - d->pressAt;
        if (aligns()) {
            align::Moved held = align::moved(d->alignBox.translated(delta), d->alignTo, alignReach());
            delta += held.by;
            d->guides = std::move(held.guides);
        }
        if (delta == move->delta)
            return;
        annot::Change change = move->revert(m_document);
        move->delta = delta;
        change.merge(move->apply(m_document));
        touched(change);
        break;
    }
    case Gesture::MoveEditing: {
        if (!d->dragging || !m_editing)
            return;
        m_editing->at = d->editOrigin + (d->last - d->pressAt);
        break;
    }
    case Gesture::Reshape: {
        if (!d->dragging)
            return;
        auto* reshape = static_cast<annot::Reshape*>(d->command.get());
        const QRect canvas(QPoint(0, 0), m_document.canvas);
        QPoint to = clampInto(d->own + (d->last - d->pressAt), canvas);
        bool angled = constrain;
        // A line's end or corner dragged onto another line's (Ctrl); not a curve's control point.
        if (annot::isLine(d->before.kind) && (d->before.style.lineMode != annot::LineMode::Bezier || d->handle < 2)) {
            const QPoint joined = clampInto(lineEndNear(to, d->before.id, d->modifiers), canvas);
            angled = angled && joined == to;
            to = joined;
        }
        if (!constrain && aligns()) {
            const QRect box = annot::itemBox(d->before);
            const auto h = annot::BoxHandle(d->handle);
            using enum annot::BoxHandle;
            align::Spanning spanning {.anchor = false, .box = box, .alike = d->alignAlike};
            spanning.x = h != Top && h != Bottom;
            spanning.y = h != Left && h != Right;
            const bool left = h == TopLeft || h == Left || h == BottomLeft;
            const bool top = h == TopLeft || h == Top || h == TopRight;
            const QPoint anchor(left ? box.right() : box.left(), top ? box.bottom() : box.top());
            align::Spanned held = align::spanned({anchor, to}, spanning, d->alignTo, alignReach(), canvas);
            to = held.span.to;
            d->guides = std::move(held.guides);
        }
        annot::Item after = annot::reshaped(d->before, d->handle, QPointF(to), angled);
        if (after == reshape->after)
            return;
        annot::Change change = reshape->revert(m_document);
        reshape->after = std::move(after);
        change.merge(reshape->apply(m_document));
        touched(change);
        break;
    }
    case Gesture::Erase: // eraseTo(), above
    case Gesture::None:
        break;
    }
}

void AnnotationModel::release(QPoint p)
{
    if (pathActive())
        return;
    if (m_gesture == Gesture::None)
        return;
    if (p != d->last) {
        if (d->spaceHeld && canCarryGesture()) {
            carryGesture(p - d->spaceAt);
            d->spaceAt = p;
            d->last = p;
        } else {
            d->last = p;
            if (!d->dragging && (p - d->pressAt).manhattanLength() >= dragStart())
                d->dragging = true;
            updateGesture();
        }
    }
    // A click on empty space with 曲线 (LineMode::Bezier) enters click-by-click
    // smooth spline mode (#785); a drag still draws a single cubic Bezier.
    if (m_gesture == Gesture::Draw && d->command && !d->applied && !d->dragging
        && annot::isLine(d->before.kind) && d->before.style.lineMode == annot::LineMode::Bezier
        && !drawnAt(d->pressAt)) {
        auto* add = static_cast<annot::AddItems*>(d->command.get());
        add->items[0].style.lineMode = annot::LineMode::Spline;
        d->before.style.lineMode = annot::LineMode::Spline;
        d->pathNodes = {add->items[0].points.first()};
        touched(add->apply(m_document));
        d->applied = true;
        m_picked = {add->items[0].id};
        emit notice(d->before.kind == Kind::Arrow
            ? tr("单击添加节点 · 双击/回车结束，箭头在最后一点 · 退格撤回 · Esc 取消")
            : tr("单击添加节点 · 点击起点闭合 · 双击/回车结束 · 退格撤回 · Esc 取消"));
        sync();
        return;
    }
    finishGesture();
    sync();
}

bool AnnotationModel::pathActive() const
{
    return !d->pathNodes.isEmpty();
}

bool AnnotationModel::finishPath(bool closed)
{
    if (!pathActive())
        return false;
    if (d->pathNodes.size() < 2) {
        cancelGesture();
        return true;
    }
    auto* add = static_cast<annot::AddItems*>(d->command.get());
    annot::Change change;
    if (d->applied)
        change = add->revert(m_document);
    add->items[0].points = d->pathNodes;
    add->items[0].closed = closed && d->pathNodes.size() >= 3;
    change.merge(add->apply(m_document));
    d->applied = true;
    touched(change);
    finishGesture();
    sync();
    return true;
}

void AnnotationModel::finishGesture()
{
    d->pathNodes.clear();
    d->guides.clear();
    const bool wasSpaceHeld = std::exchange(d->spaceHeld, false);
    const bool wasSpaceMoved = std::exchange(d->spaceMoved, false);
    std::unique_ptr<annot::Command> command = std::move(d->command);
    const Gesture gesture = std::exchange(m_gesture, Gesture::None);
    bool applied = std::exchange(d->applied, false);
    // A shape spans from the press to the release, both inside the
    // selection: a drag along its edge, out of it, made nothing wider.
    // When released while Space is still held (possibly after hitting an edge),
    // measure the shape itself so a real box/line is not discarded.
    const QPoint end = gesture == Gesture::Draw ? clampToSelection(d->last) : d->last;
    bool shortDrag = (end - d->pressAt).manhattanLength() < dragStart();
    if (wasSpaceHeld && gesture == Gesture::Draw && command && applied) {
        const auto* add = static_cast<const annot::AddItems*>(command.get());
        if (!add->items.isEmpty()) {
            const annot::Item& item = add->items[0];
            if (annot::isBoxItem(item)) {
                const QRect box = annot::itemBox(item);
                shortDrag = (box.width() - 1) + (box.height() - 1) < dragStart();
            } else if (annot::isLineItem(item) && item.points.size() >= 2) {
                shortDrag = (annot::pixelAt(item.points[1]) - annot::pixelAt(item.points[0])).manhattanLength() < dragStart();
            }
        }
    }
    if (gesture == Gesture::Draw)
        d->clickMade = 0;
    // A click with the pen or the freehand marker, never dragged: a dot of
    // its width where it was pressed (GitHub #461). Not the few points a
    // shaking hand left under the drag start.
    if (gesture == Gesture::Draw && command && !applied && shortDrag && annot::isStrokeItem(d->before)
        && !annot::isBrush(d->before) && !annot::isLasso(d->before)) {
        auto* add = static_cast<annot::AddItems*>(command.get());
        add->items[0].points = {d->before.points.first()};
        touched(add->apply(m_document));
        applied = true;
    }
    d->dragging = false;
    if (gesture == Gesture::Marquee)
        d->marqueeBox = QRect(); // the objects it touched stay selected
    if (gesture == Gesture::Erase && !command && shortDrag) {
        if (const std::optional<quint32> mark = itemAt(d->pressAt)) // nothing else is there: a watermark
            push(std::make_unique<annot::RemoveItems>(QList<quint32> {*mark}));
        return;
    }
    // The redaction tool clicked, not dragged, on a line of the text that
    // was read: the line is hidden, or shown again (GitHub #129).
    // A hand slips a few pixels in a click: on a line that is a click still,
    // not a speck of a box that then takes the next clicks (GitHub #499).
    const QPoint slipped = end - d->pressAt;
    const bool lineClick = !wasSpaceMoved
        && (shortDrag || std::max(std::abs(slipped.x()), std::abs(slipped.y())) <= 2 * dragStart());
    if (gesture == Gesture::Draw && command && lineClick && d->before.kind == Kind::Redact) {
        if (const std::optional<QRect> line = textLineAt(d->pressAt)) {
            if (applied)
                touched(command->revert(m_document));
            toggleTextLine(*line);
            return;
        }
    }
    // A click that drew nothing, on a shape drawn earlier: that one is
    // picked, the tool staying, to be sized, moved or deleted (GitHub #719).
    const auto pickUnder = [this] {
        if (const std::optional<quint32> hit = drawnAt(d->pressAt))
            m_picked = {*hit};
    };
    if (!command || !applied) {
        if (command && gesture == Gesture::Draw && shortDrag)
            pickUnder();
        return; // nothing was drawn: a click
    }
    switch (gesture) {
    case Gesture::Draw: {
        auto* add = static_cast<annot::AddItems*>(command.get());
        if (add->items.isEmpty())
            return;
        annot::Item& item = add->items[0];
        // A shape is its press and its release: those closer than a drag
        // are a click, not a shape (a stroke shows its path instead).
        const bool multiNode = annot::isLine(item.kind)
            && (item.style.lineMode == annot::LineMode::Polyline || item.style.lineMode == annot::LineMode::Spline);
        bool nothing = item.kind != Kind::Number && !annot::isStrokeItem(item) && !multiNode && shortDrag;
        if (annot::isLine(item.kind))
            nothing = nothing || item.points.value(0) == item.points.value(1);
        // An outline that goes round nothing (a click, a stroke there and back) lights nothing.
        if (annot::isLasso(item))
            nothing = shortDrag || annot::lassoPath(item).boundingRect().isEmpty();
        if (nothing) {
            touched(add->revert(m_document));
            if (shortDrag)
                pickUnder();
            return;
        }
        // A drag that ended on the number, or barely off it, drew no arrow:
        // a number alone, which has no end to drag.
        const bool noArrow = item.kind == Kind::Number && item.points.size() > 1 && !annot::numberLeader(item, geometryOf(item));
        if (annot::isBrush(item) || annot::isLasso(item) || noArrow) {
            const QList<QPointF> simple = noArrow ? item.points.first(1) : annot::simplifyStroke(item.points);
            if (simple != item.points) {
                annot::Change change = add->revert(m_document);
                item.points = simple;
                change.merge(add->apply(m_document));
                touched(change);
            }
        }
        const quint32 id = item.id;
        if (shortDrag && (item.kind == Kind::Number || item.points.size() == 1))
            d->clickMade = id;
        if (annot::isBrush(item)) {
            // Drawn as a mosaic meanwhile (draft()): the real kind is made once now.
            annot::Change redraw;
            redraw.ids = {id};
            redraw.redactions = true;
            redraw.dirty = QRectF(annot::itemBox(item));
            touched(redraw);
        }
        if (item.kind == Kind::Number) {
            // Typing goes on into its words; the step joins the stack when
            // they end, so the number and its words are one undo step.
            if (d->placing)
                m_stack.pushApplied(std::move(d->placing), now());
            d->placing.reset(static_cast<annot::AddItems*>(command.release()));
            m_picked = {id};
            beginWordsEdit(*find(id), QPoint(-1, -1));
            break;
        }
        m_stack.pushApplied(std::move(command), now());
        m_picked = {id}; // the tool stays; what it drew can be adjusted at once (3.6)
        break;
    }
    case Gesture::Move: {
        if (!static_cast<annot::MoveItems*>(command.get())->delta.isNull()) {
            m_stack.pushApplied(std::move(command), now());
            break;
        }
        // A click, not a drag: with the text tool on a text, it is typed in
        // (3.8), the caret where the press was.
        if (toolKind() == Kind::Text) {
            if (const annot::Item* item = find(d->before.id); item && item->kind == Kind::Text)
                beginEdit(*item, d->pressAt);
        } else if (toolKind() == Kind::Number) {
            // A click on a number selects it (keys act on it); a click on its words, or
            // a second click on it, opens its words.
            if (const annot::Item* item = find(d->before.id);
                item && item->kind == Kind::Number && (d->reopenWords || onWords(*item, d->pressAt)))
                beginWordsEdit(*item, onWords(*item, d->pressAt) ? d->pressAt : QPoint(-1, -1));
        }
        break;
    }
    case Gesture::Reshape: {
        const auto* reshape = static_cast<annot::Reshape*>(command.get());
        if (reshape->after == reshape->before)
            return;
        m_stack.pushApplied(std::move(command), now());
        break;
    }
    case Gesture::Crop: {
        const auto* crop = static_cast<annot::SetCrop*>(command.get());
        if (crop->after == crop->before)
            return;
        m_stack.pushApplied(std::move(command), now());
        break;
    }
    case Gesture::Erase:
        m_stack.pushApplied(std::move(command), now());
        break;
    case Gesture::Marquee:
    case Gesture::MoveEditing:
    case Gesture::None:
        break;
    }
}

void AnnotationModel::cancelGesture()
{
    d->pathNodes.clear();
    d->guides.clear();
    d->spaceHeld = false;
    d->spaceMoved = false;
    if (m_gesture == Gesture::None)
        return;
    std::unique_ptr<annot::Command> command = std::move(d->command);
    if (m_gesture == Gesture::Marquee) {
        m_picked = d->marqueeBase;
        d->marqueeBox = QRect();
    } else if (m_gesture == Gesture::MoveEditing && m_editing) {
        m_editing->at = d->editOrigin;
    }
    m_gesture = Gesture::None;
    if (command && d->applied)
        touched(command->revert(m_document));
    d->applied = false;
    d->dragging = false;
    keepValid();
    sync();
}

int AnnotationModel::cursorAt(QPoint p) const
{
    if (!active())
        return -1;
    if (d->spaceHeld && canCarryGesture())
        return Qt::SizeAllCursor;
    switch (m_gesture) {
    case Gesture::Move:
    case Gesture::MoveEditing:
        return Qt::SizeAllCursor;
    case Gesture::Reshape:
        return handleCursor(d->before, d->handle);
    case Gesture::Crop:
        return cursorFor(Handle(d->handle));
    case Gesture::Marquee:
    case Gesture::Draw:
    case Gesture::Erase:
        return Qt::CrossCursor;
    case Gesture::None:
        break;
    }
    if (m_picking)
        return Qt::CrossCursor;
    if (m_editing) {
        if (m_editing->words) {
            if (editingContentRect().contains(p))
                return Qt::IBeamCursor;
        } else {
            if (editingBorderAt(p))
                return Qt::SizeAllCursor;
            if (editingContentRect().contains(p))
                return Qt::IBeamCursor;
            return room().contains(p) && toolKind() == Kind::Text ? Qt::IBeamCursor : -1;
        }
    }
    if (const int handle = handleAt(p); handle >= 0)
        return handleCursor(*find(single()), handle);
    if (const int crop = cropHandleAt(p); crop != 0)
        return cursorFor(Handle(crop));
    if (m_erasing)
        return room().contains(p) || itemAt(p) ? Qt::CrossCursor : -1;
    if (const std::optional<Kind> kind = toolKind()) {
        if (onSelected(p))
            return Qt::SizeAllCursor;
        if (const annot::Item* under = find(drawnAt(p))) {
            if ((*kind == Kind::Text && under->kind == Kind::Text)
                || (*kind == Kind::Number && under->kind == Kind::Number))
                return Qt::SizeAllCursor;
        }
        if (room().contains(p))
            return *kind == Kind::Text ? Qt::IBeamCursor : Qt::CrossCursor;
        return -1;
    }
    return itemAt(p) ? Qt::SizeAllCursor : -1;
}

AnnotationModel::BrushTip AnnotationModel::brushTipAt(QPoint p) const
{
    if (m_picking || m_gesture == Gesture::Marquee || cursorAt(p) != Qt::CrossCursor)
        return {};
    if (m_erasing) // a faint disc, what it takes away under it
        return {std::max(1, qRound(2 * eraserRadius() / dpr())), qRgba(255, 255, 255, 96)};
    const std::optional<Kind> kind = toolKind();
    if (!kind)
        return {};
    const annot::StyleMemory::Tool& tool = m_styles.tool(*kind);
    switch (*kind) {
    case Kind::Pen:
        return {tool.width, QColor::fromRgb(tool.color).rgba()};
    case Kind::Marker:
        if (tool.markerMode != annot::MarkerMode::Freehand)
            break;
        return {tool.width, qRgba(qRed(tool.color), qGreen(tool.color), qBlue(tool.color), 128)};
    case Kind::Redact:
        if (tool.shape != annot::RedactShape::Brush)
            break;
        return {tool.width, qRgba(128, 128, 128, 128)};
    default:
        break;
    }
    return {};
}

bool AnnotationModel::doubleClick(QPoint p, bool finishes)
{
    if (finishPath())
        return true;
    if (!active())
        return false;
    if (m_erasing) // two quick clicks of the eraser are two clicks: nothing is copied or opened
        return true;
    // The capture's double click finishes it with a tool on too (no stepping
    // out of the tool first). Its first click was only a click: what that put
    // down is taken back, an empty text box, a dot of the pen, a number.
    const bool through = finishes && m_tool >= 0;
    // Its first click ended words being typed, to type the next ones here or
    // just to be done with them: the capture is not finished under a hand
    // that clicked twice, and what that click began (an empty text box, the
    // next number) stays (GitHub #574).
    if (std::exchange(d->afterTyping, false) && finishes)
        return true;
    if (m_editing) {
        if (!through || m_editing->words || m_editing->id != 0 || !m_editing->text.isEmpty())
            return true; // the text box's own (a word selected)
        commitPending(); // nothing typed: nothing is left
    }
    if (through && d->clickMade != 0 && itemAt(p) == d->clickMade) {
        m_numberEdit.reset();
        undo();
    }
    d->clickMade = 0;
    // The double click that copies the picture means the picture, watermark and all.
    const auto under = [&] { return find(finishes ? drawnAt(p) : itemAt(p)); };
    const annot::Item* item = under();
    if (item && (item->kind == Kind::Text || item->kind == Kind::Number)) {
        // The second press began a gesture that the double click replaces.
        if (m_gesture != Gesture::None)
            cancelGesture();
        item = under();
        if (!item)
            return true;
        if (item->kind == Kind::Text) {
            beginEdit(*item, p);
        } else if (onWords(*item, p)) {
            beginWordsEdit(*item, p);
        } else {
            m_picked = {item->id};
            m_numberEdit = item->id;
        }
        sync();
        return true;
    }
    // A double click copies only on the bare picture (3.6): on an object it
    // is the model's and does nothing, and so it is with a tool on where the
    // caller's double click finishes nothing (the editor, the presenter).
    return item != nullptr || (m_tool >= 0 && !finishes);
}

bool AnnotationModel::wheel(int angleDelta, qint64 nowMs)
{
    if (m_erasing)
        return true; // one size: the wheel does nothing else under the eraser either
    if (!styleTarget())
        return false;
    if (angleDelta == 0 || m_gesture != Gesture::None)
        return true;
    if (d->wheelSum != 0 && (angleDelta > 0) != (d->wheelSum > 0))
        d->wheelSum = 0; // turned the other way: start again
    d->wheelSum += angleDelta;
    if (std::abs(d->wheelSum) < kNotch)
        return true;
    const int direction = d->wheelSum > 0 ? 1 : -1;
    // Whole notches (a mouse): a step each, no waiting. Pieces that add up to
    // one (a touchpad): one step, and not again within kNotchMs.
    const bool whole = angleDelta % kNotch == 0;
    const int count = whole ? std::min(std::abs(d->wheelSum) / kNotch, kMaxNotches) : 1;
    d->wheelSum = 0;
    if (!whole && d->notched && nowMs - d->lastNotch < kNotchMs)
        return true;
    d->notched = true;
    d->lastNotch = nowMs;
    stepSize(direction, count);
    return true;
}

// ---- keys ------------------------------------------------------------------

bool AnnotationModel::key(int key, Qt::KeyboardModifiers modifiers)
{
    if (!active() || m_editing)
        return false; // the text box has the keys
    const Qt::KeyboardModifiers mods = modifiers & ~Qt::KeypadModifier;
    const bool ctrl = mods & Qt::ControlModifier;
    const bool shift = mods & Qt::ShiftModifier;
    const bool other = mods & (Qt::AltModifier | Qt::MetaModifier);
    if (pathActive() && !other) {
        if (!ctrl && (key == Qt::Key_Return || key == Qt::Key_Enter)) {
            finishPath();
            return true;
        }
        if ((!ctrl && (key == Qt::Key_Backspace || key == Qt::Key_Delete)) || (ctrl && key == Qt::Key_Z && !shift)) {
            undo();
            return true;
        }
    }
    if (m_gesture != Gesture::None && (key == Qt::Key_Shift || key == Qt::Key_Alt)) {
        // Pressed while the mouse holds still: the square or the 15 degree
        // step (Shift), or the box let go of what it held to (Alt), shows at
        // once, not at the next move (held back while Space carries).
        d->modifiers |= key == Qt::Key_Alt ? Qt::AltModifier : Qt::ShiftModifier;
        if (!d->spaceHeld) {
            updateGesture();
            sync();
        }
        return key == Qt::Key_Alt; // Windows' key for a window's menu otherwise
    }
    if (!ctrl && !other && key == Qt::Key_Space && setSpaceHeld(true))
        return true;

    if (!ctrl && !other && shift && key == Qt::Key_B) {
        smartRedact(); // Shift+B: not the tool, whose key is B alone
        return true;
    }

    enum class Action { None, Tool, Erase, Undo, Redo, Delete, Nudge, Smaller, Bigger, Lower, Raise, Pick, SelectAll, Duplicate };
    Action action = Action::None;
    int toolIndex = -1;
    QPoint delta;
    bool toEnd = false;
    if (!ctrl && !other) {
        // A tool's letter or digit, alone or with Shift (3.5); never with
        // Ctrl (Ctrl + digit is PixPin's).
        for (qsizetype i = 0; i < annot::tools().size() && action == Action::None; ++i) {
            const annot::ToolInfo& t = annot::tools()[i];
            const bool digit = t.digit >= 1 && t.digit <= 9 && key == Qt::Key_0 + t.digit;
            // The letter is the user's own key's when given to one (#455): the digit stays.
            if ((key == int(t.letter.toUpper().unicode()) && !m_keys.captureTakesLetter(key)) || digit) {
                action = Action::Tool;
                toolIndex = int(i);
            }
        }
        if (action == Action::None) {
            const int step = shift ? 10 : 1;
            switch (key) {
            case Qt::Key_I:
                action = Action::Pick;
                break;
            case Qt::Key_X: // the eraser, as a tool's letter (#455: the user's own key keeps it)
                action = m_keys.captureTakesLetter(key) ? Action::None : Action::Erase;
                break;
            case Qt::Key_Delete:
            case Qt::Key_Backspace:
                action = Action::Delete;
                break;
            case Qt::Key_Left:
                action = Action::Nudge;
                delta = QPoint(-step, 0);
                break;
            case Qt::Key_Right:
                action = Action::Nudge;
                delta = QPoint(step, 0);
                break;
            case Qt::Key_Up:
                action = Action::Nudge;
                delta = QPoint(0, -step);
                break;
            case Qt::Key_Down:
                action = Action::Nudge;
                delta = QPoint(0, step);
                break;
            case Qt::Key_BracketLeft:
                action = shift ? Action::None : Action::Smaller;
                break;
            case Qt::Key_BracketRight:
                action = shift ? Action::None : Action::Bigger;
                break;
            default:
                break;
            }
        }
    } else if (ctrl && !other) {
        switch (key) {
        case Qt::Key_A:
            action = shift ? Action::None : Action::SelectAll;
            break;
        case Qt::Key_D:
            action = shift ? Action::None : Action::Duplicate;
            break;
        case Qt::Key_Z:
            action = shift ? Action::Redo : Action::Undo;
            break;
        case Qt::Key_Y:
            action = shift ? Action::None : Action::Redo;
            break;
        // Ctrl+Shift+[ comes as { on most layouts.
        case Qt::Key_BracketLeft:
        case Qt::Key_BraceLeft:
            action = Action::Lower;
            toEnd = shift || key == Qt::Key_BraceLeft;
            break;
        case Qt::Key_BracketRight:
        case Qt::Key_BraceRight:
            action = Action::Raise;
            toEnd = shift || key == Qt::Key_BraceRight;
            break;
        default:
            break;
        }
    }
    if (action == Action::None)
        return false;
    if (m_gesture != Gesture::None)
        return true; // while the button is held these wait; they would tear the gesture

    switch (action) {
    case Action::Tool:
        setTool(m_tool == toolIndex ? -1 : toolIndex); // the key that opened a tool closes it
        return true;
    case Action::Erase:
        setErasing(!m_erasing);
        return true;
    case Action::Undo:
        undo();
        return true;
    case Action::Redo:
        redo();
        return true;
    case Action::Delete:
        if (m_picked.isEmpty())
            return false;
        deleteSelection();
        return true;
    case Action::Nudge:
        if (m_picked.isEmpty())
            return false; // the session nudges the selection instead
        nudge(delta);
        return true;
    case Action::Pick:
        if (!styleTarget())
            return false;
        pickColor(!m_picking);
        return true;
    case Action::SelectAll:
        if (m_document.items.isEmpty())
            return false;
        selectAll();
        return true;
    case Action::Duplicate:
        if (m_picked.isEmpty())
            return false;
        duplicateSelection();
        return true;
    case Action::Smaller:
    case Action::Bigger:
        if (!styleTarget())
            return false;
        stepSize(action == Action::Bigger ? 1 : -1);
        return true;
    case Action::Lower:
    case Action::Raise:
        if (!single())
            return false;
        reorder(action == Action::Raise ? 1 : -1, toEnd);
        return true;
    case Action::None:
        break;
    }
    return false;
}

void AnnotationModel::nudge(QPoint delta)
{
    if (m_picked.isEmpty())
        return;
    auto move = std::make_unique<annot::MoveItems>(m_picked, delta);
    move->merge = true; // a run of presses is one step (3.7)
    push(std::move(move));
    sync();
}

bool AnnotationModel::escape(bool exitTool)
{
    if (!active())
        return false;
    if (m_numberEdit) {
        m_numberEdit.reset();
        sync();
        return true;
    }
    if (m_gesture != Gesture::None) {
        cancelGesture();
        return true;
    }
    if (m_editing) {
        commitPending();
        return true;
    }
    if (m_picking) {
        pickColor(false);
        return true;
    }
    // Step back cleanly to neutral selection mode before handing Esc to the
    // host (which parks/discards edits or closes the editor, GitHub #415).
    if (exitTool && (m_tool >= 0 || m_erasing)) {
        m_picked.clear();
        setTool(-1);
        return true;
    }
    if (!m_picked.isEmpty()) {
        m_picked.clear();
        sync();
        return true;
    }
    return false;
}

void AnnotationModel::commitPending()
{
    finishPath();
    if (m_editing)
        commitText(m_editing->text);
}

// ---- from QML --------------------------------------------------------------

void AnnotationModel::beginNewText(QPoint p)
{
    Editing editing;
    editing.token = ++d->editToken;
    editing.at = clampToSelection(p);
    editing.style = m_styles.forTool(Kind::Text, dpr());
    m_editing = editing;
    m_picked.clear();
    m_numberEdit.reset();
}

void AnnotationModel::beginEdit(const annot::Item& item, QPoint p)
{
    Editing editing;
    editing.id = item.id;
    editing.token = ++d->editToken;
    editing.at = annot::pixelAt(item.points.value(0));
    editing.text = item.text;
    editing.click = p - editing.at;
    if (annot::isTiled(item)) { // typed upright, where a copy can be seen; the press says nothing about the caret
        editing.at += shownCopy(item) - annot::tileGrid(item).centre;
        editing.click = QPoint(-1, -1);
    }
    editing.style = item.style;
    m_editing = editing;
    m_picked.clear();
    m_numberEdit.reset();
    emit changed(annot::bounds(m_document, item)); // the canvas leaves it out now
}

annot::NumberGeometry AnnotationModel::geometryOf(const annot::Item& item) const
{
    const int number = annot::numbers(m_document).value(item.id, 1);
    return annot::numberGeometry(item, number, dpr(), annot::formatOf(m_document, item.series));
}

bool AnnotationModel::onWords(const annot::Item& item, QPoint p) const
{
    if (item.kind != Kind::Number)
        return false;
    const annot::NumberGeometry g = geometryOf(item);
    const QPointF q = annot::pixelCentre(QPointF(p));
    return !g.wordsBox.isEmpty() && QRectF(g.wordsBox).contains(q) && !g.disc.contains(q);
}

void AnnotationModel::beginWordsEdit(const annot::Item& item, QPoint click)
{
    Editing editing;
    editing.id = item.id;
    editing.token = ++d->editToken;
    editing.words = true;
    editing.at = geometryOf(item).wordsOrigin;
    editing.text = item.text;
    editing.click = click.x() < 0 ? QPoint(-1, -1) : click - editing.at;
    editing.style = item.style;
    m_editing = editing;
    m_picked.clear();
    m_numberEdit.reset();
    emit changed(annot::bounds(m_document, item)); // the canvas leaves its words out now
}

void AnnotationModel::setEditingText(const QString& text)
{
    if (!m_editing)
        return;
    m_editing->text = plainText(text);
    // The box shows these words already: editing.text follows them without
    // a signal, so the box is not set again under the caret.
    d->shown.editing[u"text"_s] = m_editing->text;
}

void AnnotationModel::setEditingContentSize(int width, int height)
{
    if (!m_editing || m_editing->words)
        return;
    const QSize next = width > 0 && height > 0 ? QSize(width, height) : QSize();
    if (m_editing->measured == next)
        return;
    m_editing->measured = next;
    if (d->smart.pointer.x() >= 0 && editingBorderHot() != d->shown.editing.value(u"borderHot"_s).toBool())
        sync();
}

void AnnotationModel::commitText(const QString& typed)
{
    if (!m_editing)
        return;
    if (m_gesture == Gesture::MoveEditing) {
        m_gesture = Gesture::None;
        d->dragging = false;
    }
    if (d->editPointer.x() >= 0)
        d->smart.pointer = std::exchange(d->editPointer, QPoint(-1, -1));
    const QString text = plainText(typed);
    if (m_editing->words) {
        commitWords(text);
        return;
    }
    const quint32 old = m_editing->id;
    QRectF area;
    if (const annot::Item* item = find(old ? std::optional<quint32>(old) : std::nullopt))
        area = annot::bounds(m_document, *item); // drawn again: it was left out
    std::unique_ptr<annot::Command> command = textCommand(m_document, text);
    quint32 id = old;
    if (command && old == 0)
        id = static_cast<annot::AddItems*>(command.get())->items[0].id;
    m_editing.reset();
    if (command) {
        annot::Change change = m_stack.push(std::move(command), m_document, now());
        change.dirty |= area;
        touched(change);
    } else if (!area.isEmpty()) {
        emit changed(area);
    }
    m_picked.clear();
    if (id != 0 && find(id)) {
        m_picked = {id};
        if (annot::isTiled(*find(id)))
            rememberWatermark(*find(id));
    }
    sync();
}

// The end of a Number's words: no words, or the words unchanged, change
// nothing; the number just put down joins the stack with its words, one step.
void AnnotationModel::commitWords(const QString& typed)
{
    const quint32 id = m_editing->id;
    const QString words = typed.trimmed();
    const annot::Item* item = find(id);
    QRectF area;
    if (item)
        area = annot::bounds(m_document, *item); // drawn again: it was left without its words
    m_editing.reset();
    std::unique_ptr<annot::AddItems> placing;
    if (d->placing && !d->placing->items.isEmpty() && d->placing->items[0].id == id)
        placing = std::move(d->placing);
    if (item && words != item->text) {
        if (placing) {
            annot::Retext retext(m_document, id, words);
            annot::Change change = retext.apply(m_document);
            change.dirty |= area;
            placing->items[0].text = words; // done again, it comes back with them
            touched(change);
        } else {
            push(std::make_unique<annot::Retext>(m_document, id, words));
        }
    } else if (!area.isEmpty()) {
        emit changed(area);
    }
    if (placing)
        m_stack.pushApplied(std::move(placing), now());
    m_picked.clear();
    if (find(id))
        m_picked = {id};
    sync();
}

void AnnotationModel::rememberWatermark(const annot::Item& item)
{
    const annot::StyleMemory before = m_styles;
    m_styles.rememberWatermark(item.style, dpr());
    m_styles.setWatermarkWords(item.text);
    m_stylesChanged = m_stylesChanged || !(m_styles == before);
}

void AnnotationModel::setTiled(bool on)
{
    if (m_editing && m_editing->id == 0 && m_editing->text.trimmed().isEmpty() && !(on && !m_styles.watermark().words.isEmpty())) {
        m_editing->style = on ? m_styles.watermarkStyle(dpr()) : m_styles.forTool(Kind::Text, dpr());
        sync();
        return;
    }
    // Words half typed are finished first, so that the picture shows what the switch did.
    const bool typed = m_editing && !m_editing->text.trimmed().isEmpty();
    commitPending();
    if (typed && m_picked.isEmpty())
        return;
    if (m_picked.isEmpty()) {
        const auto there = std::find_if(m_document.items.crbegin(), m_document.items.crend(), annot::isTiled);
        if (!on) {
            // nothing to turn off
        } else if (there != m_document.items.crend()) {
            m_picked = {there->id};
        } else if (const QString& words = m_styles.watermark().words; !words.isEmpty()) {
            annot::Item item;
            item.id = m_document.nextId;
            item.seq = m_document.nextSeq;
            item.kind = Kind::Text;
            item.style = m_styles.watermarkStyle(dpr());
            item.text = words;
            const QSize size = annot::textMetrics(words, item.style.fontPx, item.style.bold).size;
            item.points = {QPointF(room().center() - QPoint(size.width() / 2, size.height() / 2))};
            push(std::make_unique<annot::AddItems>(QList<annot::Item> {item}));
            m_picked = {item.id};
        } else {
            beginNewText(room().center());
            m_editing->style = m_styles.watermarkStyle(dpr());
        }
        sync();
        return;
    }
    QList<quint32> ids;
    QList<annot::Style> styles;
    std::vector<std::unique_ptr<annot::Command>> steps;
    const annot::Style mark = m_styles.watermarkStyle(dpr());
    for (const quint32 id : std::as_const(m_picked)) {
        const annot::Item* item = find(id);
        if (!item || item->kind != Kind::Text || item->style.tiled == on)
            continue;
        annot::Style style = item->style; // the words keep their colour and size
        const annot::Style& from = on ? mark : annot::Style {};
        style.tiled = on;
        style.tileOpacity = from.tileOpacity;
        style.tileAngle = from.tileAngle;
        style.tileGap = from.tileGap;
        ids.append(id);
        styles.append(style);
        // One text again: where it can be seen.
        if (const QPoint delta = on ? QPoint() : shownCopy(*item) - annot::tileGrid(*item).centre; !delta.isNull())
            steps.push_back(std::make_unique<annot::MoveItems>(QList<quint32> {id}, delta));
    }
    if (ids.isEmpty())
        return;
    auto restyle = std::make_unique<annot::Restyle>(m_document, ids, styles);
    restyle->merge = false; // a step of its own, not one with the slider moves after it
    restyle->label = QCoreApplication::translate("Annotation", "水印");
    if (steps.empty()) {
        push(std::move(restyle));
    } else {
        steps.insert(steps.begin(), std::move(restyle));
        push(std::make_unique<annot::Batch>(std::move(steps)));
    }
    if (on)
        rememberWatermark(*find(ids.first()));
    sync();
}

void AnnotationModel::setPanel(const QVariantMap& change)
{
    finishPath();
    const std::optional<Target> target = styleTarget();
    if (!target || change.isEmpty())
        return;
    if (change.contains(u"tiled"_s)) {
        if (target->kind == Kind::Text && !target->mixed)
            setTiled(change.value(u"tiled"_s).toBool());
        return;
    }
    bool watermark = false; // the change is one of a watermark's, remembered apart from the text tool's
    // How the series writes its numbers: the document's, and the tool's
    // memory, which the next capture starts with.
    if (change.contains(u"format"_s) && target->kind == Kind::Number && !target->mixed) {
        if (const std::optional<annot::NumberFormat> format = annot::numberFormatFromName(change.value(u"format"_s).toString())) {
            quint32 series = m_document.currentSeries;
            if (const annot::Item* item = find(target->id()))
                series = item->series;
            if (annot::formatOf(m_document, series) != *format)
                push(annot::SetSeries::setFormat(m_document, series, *format));
            if (m_styles.numberFormat() != *format) {
                m_styles.setNumberFormat(*format);
                m_stylesChanged = true;
            }
        }
    }
    // The objects (or the text being typed), in image px. The shape is for
    // the next redaction only: a box does not turn into a stroke.
    QVariantMap forObjects = change;
    forObjects.remove(u"shape"_s);
    forObjects.remove(u"lineMode"_s);
    forObjects.remove(u"markerMode"_s);
    QList<Kind> kinds;
    const bool spotlightVeilChange = target->kind == Kind::Spotlight && !target->mixed
        && (forObjects.contains(u"color"_s) || forObjects.contains(u"spotlightOpacity"_s));
    if (!target->ids.isEmpty() || spotlightVeilChange) {
        QList<quint32> ids;
        QList<annot::Style> styles;
        if (!target->ids.isEmpty()) {
            for (const quint32 id : target->ids) {
                const annot::Item* item = find(id);
                if (!item)
                    continue;
                if (annot::isTiled(*item))
                    watermark = true;
                else if (!kinds.contains(item->kind))
                    kinds.append(item->kind);
                annot::Style style = item->style;
                // A box and an outline drawn by hand keep their points differently: neither turns into the other.
                const bool lasso = annot::isLasso(*item);
                if (applyPanel(forObjects, item->kind, style, dpr(), m_styles) && annot::isLasso({.kind = item->kind, .style = style}) != lasso)
                    style.spotlightShape = item->style.spotlightShape;
                if (style != item->style) {
                    ids.append(id);
                    styles.append(style);
                }
            }
        }
        // Spotlight cutouts share one veil: changing colour or opacity updates
        // every spotlight in the document atomically (including when the tool
        // is active with nothing selected).
        if (spotlightVeilChange) {
            QVariantMap veilOnly;
            if (forObjects.contains(u"color"_s))
                veilOnly[u"color"_s] = forObjects.value(u"color"_s);
            if (forObjects.contains(u"spotlightOpacity"_s))
                veilOnly[u"spotlightOpacity"_s] = forObjects.value(u"spotlightOpacity"_s);
            for (const annot::Item& item : m_document.items) {
                if (item.kind != Kind::Spotlight || ids.contains(item.id))
                    continue;
                annot::Style style = item.style;
                if (applyPanel(veilOnly, Kind::Spotlight, style, dpr(), m_styles) && style != item.style) {
                    ids.append(item.id);
                    styles.append(style);
                }
            }
        }
        if (!ids.isEmpty())
            push(std::make_unique<annot::Restyle>(m_document, ids, styles));
    } else if (target->typing && m_editing) {
        applyPanel(change, Kind::Text, m_editing->style, dpr(), m_styles);
        watermark = m_editing->style.tiled;
    }
    if (kinds.isEmpty() && !watermark)
        kinds.append(target->kind);
    if (watermark) {
        annot::Style memory = m_styles.watermarkStyle(1.0);
        if (applyPanel(change, Kind::Text, memory, 1.0, m_styles)) {
            const annot::StyleMemory before = m_styles;
            m_styles.rememberWatermark(memory, 1.0);
            m_stylesChanged = m_stylesChanged || !(m_styles == before);
        }
    }
    // A change made on the panel is a preference: the tool remembers it
    // (3.5), the fields changed only, in logical px (StyleMemory at scale
    // 1 keeps them exactly).
    for (const Kind kind : std::as_const(kinds)) {
        annot::Style memory = m_styles.forTool(kind, 1.0);
        if (kind == Kind::Redact && !target->ids.isEmpty() && change.contains(u"cell"_s))
            memory.redact = targetStyle(*target).redact;
        if (applyPanel(change, kind, memory, 1.0, m_styles)) {
            const annot::StyleMemory before = m_styles;
            m_styles.remember(kind, memory, 1.0);
            if (!(m_styles == before))
                m_stylesChanged = true;
        }
    }
    if (change.contains(u"lineMode"_s) || change.contains(u"markerMode"_s))
        m_picked.clear();
    sync();
}

// [ and ], a notch of the wheel: the target's width, size, cell or spotlight
// opacity one step on, as a panel change, so an object and the tool's memory
// both take it.
void AnnotationModel::stepSize(int direction, int count)
{
    const std::optional<Target> target = styleTarget();
    if (!target)
        return;
    const Kind kind = target->kind;
    const bool remembered = target->ids.isEmpty() && !target->typing;
    const annot::StyleMemory::Tool& memory = m_styles.tool(kind);
    const annot::Style style = targetStyle(*target);
    const qreal dpr = this->dpr();
    QString field;
    int value = 0;
    int next = 0;
    if (kind == Kind::Marker && (remembered ? memory.markerMode : style.markerMode) == annot::MarkerMode::Rectangle) {
        field = u"markerOpacity"_s;
        value = remembered ? memory.markerOpacity : style.markerOpacity;
        next = steppedBy(kSpotlightOpacitySteps, value, direction, count);
    } else if (usesWidth(kind)) {
        field = u"width"_s;
        value = remembered ? memory.width : annot::toLogicalPx(style.width, dpr);
        next = steppedBy(kWidthSteps, value, direction, count);
    } else if (usesSize(kind)) {
        field = u"size"_s;
        value = remembered ? memory.size : annot::toLogicalPx(style.fontPx, dpr);
        next = steppedBy(kSizeSteps, value, direction, count);
    } else if (kind == Kind::Redact && (remembered ? memory.shape : style.shape) == annot::RedactShape::Brush) {
        field = u"width"_s;
        value = remembered ? memory.width : annot::toLogicalPx(style.width, dpr);
        next = steppedBy(kWidthSteps, value, direction, count);
    } else if (kind == Kind::Redact) {
        field = u"cell"_s;
        if (style.redact != annot::RedactMode::Mosaic && style.redact != annot::RedactMode::Blur)
            return;
        value = remembered ? memory.redactionSize(memory.mode) : annot::toLogicalPx(style.cell, dpr);
        next = steppedBy(kCellSteps, value, direction, count);
    } else if (kind == Kind::Spotlight) {
        field = u"spotlightOpacity"_s;
        value = remembered ? memory.spotlightOpacity : style.spotlightOpacity;
        if (remembered) {
            for (const annot::Item& item : m_document.items) {
                if (item.kind == Kind::Spotlight)
                    value = item.style.spotlightOpacity;
            }
        }
        next = steppedBy(kSpotlightOpacitySteps, value, direction, count);
    }
    if (field.isEmpty() || next == value)
        return;
    setPanel(QVariantMap {{field, next}});
}

void AnnotationModel::undo()
{
    if (!active())
        return;
    if (pathActive()) {
        if (d->pathNodes.size() > 1) {
            d->pathNodes.removeLast();
            d->last = annot::pixelAt(d->pathNodes.last());
            updateGesture();
            sync();
        } else {
            cancelGesture();
        }
        return;
    }
    if (m_gesture != Gesture::None) {
        cancelGesture(); // mid-drag, a step back is that drag
        return;
    }
    commitPending();
    if (m_stack.canUndo()) {
        touched(m_stack.undo(m_document));
        keepValid();
    }
    sync();
}

void AnnotationModel::redo()
{
    if (!active())
        return;
    if (m_gesture != Gesture::None) {
        cancelGesture();
        return;
    }
    commitPending();
    if (m_stack.canRedo()) {
        touched(m_stack.redo(m_document));
        keepValid();
    }
    sync();
}

void AnnotationModel::deleteSelection()
{
    if (!active() || m_gesture != Gesture::None)
        return;
    commitPending();
    if (m_picked.isEmpty()) {
        sync();
        return;
    }
    const QList<quint32> ids = std::exchange(m_picked, {});
    if (m_numberEdit && ids.contains(*m_numberEdit))
        m_numberEdit.reset();
    push(std::make_unique<annot::RemoveItems>(ids));
    sync();
}

void AnnotationModel::raise(bool toTop)
{
    reorder(1, toTop);
}

void AnnotationModel::lower(bool toBottom)
{
    reorder(-1, toBottom);
}

// One layer up or down, or to the end, inside the object's own segment
// (redactions stay below spotlights, spotlights stay below regular annotations).
bool AnnotationModel::canReorder(int direction) const
{
    const annot::Item* item = find(single());
    if (!item || item->kind == Kind::Spotlight)
        return false;
    const int i = annot::indexOf(m_document, item->id);
    const int rEnd = annot::redactionEnd(m_document);
    const int sEnd = annot::spotlightEnd(m_document);
    const int low = item->kind == Kind::Redact ? 0 : sEnd;
    const int high = item->kind == Kind::Redact ? rEnd : int(m_document.items.size());
    return direction > 0 ? i < high - 1 : i > low;
}

void AnnotationModel::reorder(int direction, bool toEnd)
{
    if (!active() || m_gesture != Gesture::None)
        return;
    commitPending();
    if (!canReorder(direction)) {
        sync();
        return;
    }
    const annot::Item* item = find(single());
    const int i = annot::indexOf(m_document, item->id);
    // Reorder's index is in the list without the item: one past the next
    // one up, the one below, or the segment's end (insertionIndex keeps it
    // inside the segment).
    const int low = item->kind == Kind::Redact ? 0 : annot::spotlightEnd(m_document);
    const int to = direction > 0 ? (toEnd ? -1 : i + 1) : (toEnd ? low : i - 1);
    push(std::make_unique<annot::Reorder>(item->id, to));
    sync();
}

void AnnotationModel::resetStyle()
{
    const std::optional<Target> target = styleTarget();
    if (!active() || !target)
        return;
    static const annot::StyleMemory defaults;
    QList<Kind> kinds;
    bool watermark = false;
    const bool resetSpotlightVeil = target->kind == Kind::Spotlight && !target->mixed;
    if (!target->ids.isEmpty() || resetSpotlightVeil) {
        QList<quint32> ids;
        QList<annot::Style> styles;
        for (const quint32 id : target->ids) {
            const annot::Item* item = find(id);
            if (!item)
                continue;
            const bool tiled = annot::isTiled(*item);
            if (tiled)
                watermark = true;
            else if (!kinds.contains(item->kind))
                kinds.append(item->kind);
            annot::Style style = tiled ? defaults.watermarkStyle(dpr()) : defaults.forTool(item->kind, dpr());
            style.lineMode = item->style.lineMode;
            style.markerMode = item->style.markerMode;
            if (annot::isLasso(*item))
                style.spotlightShape = item->style.spotlightShape; // its points are an outline, not a box
            if (style != item->style) {
                ids.append(id);
                styles.append(style);
            }
        }
        if (resetSpotlightVeil) {
            const annot::Style defSpot = defaults.forTool(Kind::Spotlight, dpr());
            for (const annot::Item& item : m_document.items) {
                if (item.kind != Kind::Spotlight || ids.contains(item.id))
                    continue;
                annot::Style style = item.style;
                style.color = defSpot.color;
                style.spotlightOpacity = defSpot.spotlightOpacity;
                if (style != item.style) {
                    ids.append(item.id);
                    styles.append(style);
                }
            }
        }
        if (!ids.isEmpty())
            push(std::make_unique<annot::Restyle>(m_document, ids, styles));
    } else if (target->typing && m_editing) {
        watermark = m_editing->style.tiled;
        m_editing->style = watermark ? defaults.watermarkStyle(dpr()) : defaults.forTool(Kind::Text, dpr());
    }
    if (kinds.isEmpty() && !watermark)
        kinds.append(target->kind);
    if (watermark) {
        const annot::StyleMemory before = m_styles;
        m_styles.resetWatermark();
        m_stylesChanged = m_stylesChanged || !(m_styles == before);
    }
    for (const Kind kind : std::as_const(kinds)) {
        if (m_styles.tool(kind) == annot::StyleMemory::defaults(kind))
            continue;
        m_styles.reset(kind);
        m_stylesChanged = true;
    }
    sync();
}

void AnnotationModel::pickColor(bool on)
{
    if (!active() || on == m_picking)
        return;
    if (on && (m_gesture != Gesture::None || !styleTarget()))
        return;
    m_picking = on;
    sync();
}

void AnnotationModel::selectAll()
{
    if (!active() || m_gesture != Gesture::None)
        return;
    commitPending();
    m_picked.clear();
    for (const annot::Item& item : std::as_const(m_document.items))
        m_picked.append(item.id);
    sync();
}

// Copies of the selected objects, a little down and to the right of them
// (12 logical px), on top; the copies are selected. A number's copy counts
// on from the others, a redaction's draws its noise of its own.
void AnnotationModel::duplicateSelection()
{
    if (!active() || m_gesture != Gesture::None)
        return;
    commitPending();
    if (m_picked.isEmpty())
        return;
    const int offset = std::max(4, annot::toImagePx(12, dpr()));
    quint32 id = m_document.nextId;
    quint32 seq = m_document.nextSeq;
    QList<annot::Item> copies;
    for (const annot::Item& item : std::as_const(m_document.items)) { // in layer order
        if (!m_picked.contains(item.id))
            continue;
        annot::Item copy = annot::translated(item, QPoint(offset, offset));
        copy.id = id++;
        copy.seq = seq++;
        copy.pinned.reset();
        if (copy.kind == Kind::Redact)
            copy.seed = QRandomGenerator::global()->generate64();
        copies.append(copy);
    }
    if (copies.isEmpty())
        return;
    QList<quint32> ids;
    for (const annot::Item& copy : std::as_const(copies))
        ids.append(copy.id);
    auto add = std::make_unique<annot::AddItems>(copies);
    add->label = tr("复制");
    push(std::move(add));
    m_picked = ids;
    sync();
}

void AnnotationModel::newSeries()
{
    if (!active())
        return;
    commitPending();
    m_picked.clear(); // the panel is for the new group now, not for the number just put down in the old one
    push(annot::SetSeries::newSeries(m_document));
    sync();
}

void AnnotationModel::setStart(int start)
{
    if (!active())
        return;
    start = std::clamp(start, 0, kMaxNumber);
    for (const annot::Series& s : m_document.series) {
        if (s.id == m_document.currentSeries && s.start == start)
            return;
    }
    push(annot::SetSeries::setStart(m_document, m_document.currentSeries, start));
    sync();
}

void AnnotationModel::setNumber(int id, const QVariant& value)
{
    const annot::Item* item = find(id > 0 ? std::optional<quint32>(quint32(id)) : std::nullopt);
    if (!item || item->kind != Kind::Number)
        return;
    // Empty (or a negative number, as numberEdit's -1): counted again.
    std::optional<int> pinned;
    if (value.isValid() && !value.isNull()) {
        if (value.metaType().id() == QMetaType::QString) {
            const QString text = value.toString().trimmed();
            if (!text.isEmpty()) {
                bool ok = false;
                const int n = text.toInt(&ok);
                if (!ok)
                    return; // not a number: nothing changes
                pinned = n;
            }
        } else {
            bool ok = false;
            const double n = value.toDouble(&ok);
            if (!ok || !std::isfinite(n))
                return;
            pinned = static_cast<int>(std::lround(std::clamp(n, -1.0, double(kMaxNumber))));
        }
    }
    if (pinned && *pinned < 0)
        pinned.reset();
    if (pinned)
        pinned = std::min(*pinned, kMaxNumber);
    m_numberEdit.reset();
    if (pinned != item->pinned)
        push(std::make_unique<annot::Renumber>(m_document, item->id, pinned));
    sync();
}

void AnnotationModel::closeNumberEdit()
{
    m_numberEdit.reset();
    sync();
}

// ---- smart redaction (4.1) -------------------------------------------------

void AnnotationModel::setSmartHooks(SmartHooks hooks)
{
    d->smart.hooks = std::move(hooks);
}

std::optional<QList<RedactLine>> AnnotationModel::prescannedLines(const QRect& rect) const
{
    if (!d->smart.ready || d->smart.rect != rect || !m_document.items.isEmpty() || m_editing.has_value())
        return std::nullopt;
    return d->smart.lines;
}

// The selection (the crop, in the editor) changed: whatever was read is of
// something else now. Read again once it has held still for 300 ms, if the
// settings let the scan start on its own.
void AnnotationModel::smartSchedule()
{
    smartInvalidate();
    Private::Smart& s = d->smart;
    // On its own if the settings let it; for the redaction tool in any case (its click on a line).
    if (!active() || !s.hooks.scan || (s.hooks.prescan && !s.hooks.prescan() && toolKind() != Kind::Redact))
        return;
    s.timer->start();
}

void AnnotationModel::smartInvalidate()
{
    Private::Smart& s = d->smart;
    s.timer->stop();
    if (s.scanning && s.hooks.cancel)
        s.hooks.cancel();
    ++s.ticket; // a result still on its way is for nothing now
    s.scanning = false;
    s.ready = false;
    s.apply = false;
    s.lines.clear();
    s.gray = QImage();
    s.all.reset();
    s.hits.reset();
    s.rect = QRect();
}

void AnnotationModel::smartStart(bool apply)
{
    Private::Smart& s = d->smart;
    if (!active() || !s.hooks.scan || s.scanning)
        return;
    const QRect canvas(QPoint(0, 0), m_document.canvas);
    const QRect rect = (m_document.crop.isEmpty() ? canvas : m_document.crop) & canvas;
    if (rect.isEmpty())
        return;
    s.rect = rect;
    s.scanning = true;
    s.apply = apply;
    const int ticket = s.ticket;
    QPointer<AnnotationModel> self(this);
    s.hooks.scan(m_base, rect, dpr(), [self, ticket](RedactScan scan) {
        if (self)
            self->smartScanned(ticket, std::move(scan));
    });
    sync();
}

void AnnotationModel::smartScanned(int ticket, RedactScan scan)
{
    Private::Smart& s = d->smart;
    if (ticket != s.ticket)
        return;
    s.scanning = false;
    s.ready = true;
    s.lines = std::move(scan.lines);
    s.gray = std::move(scan.gray);
    s.all.reset();
    s.hits.reset();
    const bool apply = std::exchange(s.apply, false);
    qInfo().noquote() << u"Screen capture: smart redaction found %1 places in %2 lines"_s.arg(smartHits().size()).arg(s.lines.size());
    if (apply)
        smartRedact();
    else if (toolKind() == Kind::Redact && !s.lines.isEmpty() && !std::exchange(s.lineTold, true))
        emit notice(tr("点一下文字就能打码，再点一下取消"));
    sync();
}

const QList<RedactHit>& AnnotationModel::smartHits() const
{
    static const QList<RedactHit> none;
    Private::Smart& s = d->smart;
    if (!s.ready)
        return none;
    if (!s.all) {
        // The rules run once per scan; what is hidden since is taken off below.
        const RedactRules rules = s.hooks.rules ? s.hooks.rules() : RedactRules();
        QList<RedactHit> found;
        for (RedactHit& hit : findSensitive(s.lines, rules, {}, s.gray)) {
            hit.box = hit.box.translated(s.rect.topLeft()) & s.rect;
            if (!hit.box.isEmpty())
                found.append(hit);
        }
        s.all = std::move(found);
    }
    if (!s.hits) {
        QRegion boxes;
        QRegion brushBounds;
        for (const auto& item : std::as_const(m_document.items)) {
            if (item.kind == Kind::Redact)
                (annot::isBrush(item) ? brushBounds : boxes) += annot::itemBox(item);
        }
        // Even one visible digit matters. A brush's bounds can rule out full
        // coverage but cannot prove it: check the same pixels that export uses.
        const auto hidden = [&](const QRect& box) {
            const QRegion open = QRegion(box).subtracted(boxes);
            if (open.isEmpty())
                return true;
            if (!open.subtracted(brushBounds).isEmpty())
                return false;
            const QImage mask = annot::coverageMask(m_document, box);
            if (mask.isNull())
                return false;
            for (int y = 0; y < mask.height(); ++y) {
                if (std::memchr(mask.constScanLine(y), 0, std::size_t(mask.width())))
                    return false;
            }
            return true;
        };
        QList<RedactHit> left;
        for (const RedactHit& hit : *s.all) {
            if (!hidden(hit.box))
                left.append(hit);
        }
        s.hits = std::move(left);
    }
    return *s.hits;
}

int AnnotationModel::smartFound() const
{
    const int n = int(smartHits().size());
    return n > 0 ? n : -1;
}

bool AnnotationModel::smartBusy() const
{
    return d->smart.scanning && d->smart.apply;
}

void AnnotationModel::smartRedact()
{
    if (!active())
        return;
    commitPending();
    Private::Smart& s = d->smart;
    if (!s.ready) {
        // Not read yet (the scan is off, or still under way): read now, and hide when done.
        if (s.scanning) {
            s.apply = true;
        } else {
            smartStart(true);
            if (!s.scanning) {
                emit notice(tr("没找到要打码的内容"));
                return;
            }
        }
        emit notice(tr("正在识别文字…"));
        sync();
        return;
    }
    const QList<RedactHit> hits = smartHits();
    if (hits.isEmpty()) {
        emit notice(tr("没找到要打码的内容"));
        return;
    }
    // In the tool's remembered style, as a box: a brush has no place on a line of text.
    annot::Style style = m_styles.forTool(Kind::Redact, dpr());
    style.shape = annot::RedactShape::Box;
    style.width = annot::Style {}.width;
    QList<annot::Item> items;
    for (const RedactHit& hit : hits) {
        annot::Item item;
        item.kind = Kind::Redact;
        item.style = style;
        // At least a third of the box's height a cell, so that big letters do not show through.
        item.style.cell = std::max(style.cell, int(std::lround(0.3 * hit.box.height())));
        item.seed = QRandomGenerator::global()->generate64();
        item.points = annot::boxPoints(hit.box);
        items.append(item);
    }
    QElapsedTimer clock;
    clock.start();
    auto add = std::make_unique<annot::AddItems>(items);
    add->label = QCoreApplication::translate("Annotation", "智能打码");
    m_picked.clear();
    push(std::move(add));
    QString word = tr("已打码 %1 处 · Ctrl+Z 撤销").arg(hits.size());
    if (!s.told) {
        s.told = true;
        word += tr(" · 自动找的可能有漏，发出去前再看一眼");
    }
    emit notice(word);
    qInfo().noquote() << u"Screen capture: smart redaction hid %1 places (%2 ms to put them on)"_s.arg(hits.size()).arg(clock.elapsed());
    sync();
}

// ---- a click on a line of text (GitHub #129) ---------------------------------

void AnnotationModel::pointerAt(QPoint p)
{
    if (d->smart.pointer == p)
        return;
    const bool wasBorder = d->shown.editing.value(u"borderHot"_s).toBool();
    d->smart.pointer = p;
    if (toolKind() == Kind::Redact) {
        sync();
        return;
    }
    if (m_editing && !m_editing->words && editingBorderHot() != wasBorder)
        sync();
}

void AnnotationModel::setEditingPointer(QPoint p)
{
    if (d->editPointer == p)
        return;
    const bool wasBorder = d->shown.editing.value(u"borderHot"_s).toBool();
    d->editPointer = p;
    if (m_editing && !m_editing->words && editingBorderHot() != wasBorder)
        sync();
}

QPoint AnnotationModel::pointer() const
{
    return m_editing && d->editPointer.x() >= 0 ? d->editPointer : d->smart.pointer;
}

// The box that hides the line of read text at `p`: the line and a margin
// about its letters, inside what was scanned. None: no text there, or none read.
std::optional<QRect> AnnotationModel::textLineAt(QPoint p) const
{
    const Private::Smart& s = d->smart;
    if (!s.ready || !s.rect.contains(p))
        return std::nullopt;
    const QPointF at = QPointF(p - s.rect.topLeft()) + QPointF(0.5, 0.5);
    for (const RedactLine& line : s.lines) {
        if (!line.quad.containsPoint(at, Qt::OddEvenFill))
            continue;
        const QRect box = lineRedactionBox(line).translated(s.rect.topLeft()) & s.rect;
        if (!box.isEmpty())
            return box;
    }
    return std::nullopt;
}

// The redaction a click on that line made (its box is the line's still): the next click takes it away.
const annot::Item* AnnotationModel::textLineRedaction(const QRect& box) const
{
    for (const annot::Item& item : m_document.items) {
        if (item.kind == Kind::Redact && !annot::isBrush(item) && annot::itemBox(item) == box)
            return &item;
    }
    return nullptr;
}

// What a click on the line in `box` hides it with: the tool's remembered
// style, as a box (as 智能打码 puts them).
annot::Style AnnotationModel::textLineStyle(const QRect& box) const
{
    annot::Style style = m_styles.forTool(Kind::Redact, dpr());
    style.shape = annot::RedactShape::Box;
    style.width = annot::Style {}.width;
    style.cell = std::max(style.cell, int(std::lround(0.3 * box.height())));
    return style;
}

void AnnotationModel::toggleTextLine(const QRect& box)
{
    m_picked.clear();
    const annot::Style style = textLineStyle(box);
    if (const annot::Item* there = textLineRedaction(box)) {
        // Hidden with another style than the one chosen now: the click is for
        // the new style, not to show the line again (GitHub #499).
        if (there->style != style) {
            auto restyle = std::make_unique<annot::Restyle>(m_document, QList<quint32> {there->id}, QList<annot::Style> {style});
            restyle->merge = false;
            push(std::move(restyle));
            return;
        }
        auto remove = std::make_unique<annot::RemoveItems>(QList<quint32> {there->id});
        remove->label = QCoreApplication::translate("Annotation", "取消打码");
        push(std::move(remove));
        return;
    }
    annot::Item item;
    item.kind = Kind::Redact;
    item.style = style;
    item.seed = QRandomGenerator::global()->generate64();
    item.points = annot::boxPoints(box);
    auto add = std::make_unique<annot::AddItems>(QList<annot::Item> {item});
    add->label = QCoreApplication::translate("Annotation", "文字打码");
    push(std::move(add));
}

QRectF AnnotationModel::textTarget() const
{
    const QPoint p = d->smart.pointer;
    if (!active() || toolKind() != Kind::Redact || m_gesture != Gesture::None || m_editing || m_picking || p.x() < 0
        || onHandle(p) || onSelected(p))
        return {};
    const std::optional<QRect> line = textLineAt(p);
    return line ? QRectF(*line) : QRectF();
}

bool AnnotationModel::textTargetHidden() const
{
    const QRectF target = textTarget();
    if (target.isEmpty())
        return false;
    // Only when the next click shows it again (toggleTextLine()).
    const annot::Item* there = textLineRedaction(target.toRect());
    return there && there->style == textLineStyle(target.toRect());
}

} // namespace ws::capture

#include "moc_AnnotationModel.cpp"
