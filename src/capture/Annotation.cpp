#include "Annotation.h"

#include <QFont>
#include <QFontMetricsF>
#include <QLineF>
#include <QPainterPathStroker>
#include <QRawFont>
#include <QStringList>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <list>
#include <numbers>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::capture::annot {

namespace {

bool same(QPointF a, QPointF b)
{
    // QPointF's operator== is fuzzy; geometry here wants the exact values.
    return a.x() == b.x() && a.y() == b.y();
}

// A hollow arrow's outline, inside its edge.
qreal outlineWidth(int width)
{
    return std::max(1.0, width / 5.0);
}

// The triangle with each side moved `by` inwards: shrunk about the centre of
// its inscribed circle; empty when that circle is no larger.
QPolygonF insetTriangle(const QPolygonF& t, qreal by)
{
    if (t.size() != 3)
        return {};
    const qreal a = QLineF(t[1], t[2]).length();
    const qreal b = QLineF(t[2], t[0]).length();
    const qreal c = QLineF(t[0], t[1]).length();
    const qreal perimeter = a + b + c;
    const qreal area = std::abs((t[1].x() - t[0].x()) * (t[2].y() - t[0].y()) - (t[2].x() - t[0].x()) * (t[1].y() - t[0].y())) / 2;
    if (perimeter <= 0)
        return {};
    const qreal radius = 2 * area / perimeter;
    if (radius <= by)
        return {};
    const QPointF centre = (t[0] * a + t[1] * b + t[2] * c) / perimeter;
    const qreal k = (radius - by) / radius;
    return {centre + (t[0] - centre) * k, centre + (t[1] - centre) * k, centre + (t[2] - centre) * k};
}

QPainterPath outlineArrow(const QPainterPath& filled, int width)
{
    // Merge the head and shaft edges, then keep the inner half of the stroke
    // so the arrow tip and the outside bounds stay in place.
    const QPainterPath silhouette = filled.simplified();
    QPainterPathStroker outline;
    outline.setWidth(2 * outlineWidth(width));
    outline.setJoinStyle(Qt::RoundJoin);
    return silhouette.intersected(outline.createStroke(silhouette));
}

} // namespace

// Whether `q` is in the arrow's shape or within `tolerance` of its edge.
bool nearArrowPath(const Item& item, qreal dpr, QPointF q, qreal tolerance);

namespace {

// Perceived brightness, 0..255000.
int brightness(QRgb c)
{
    return 299 * qRed(c) + 587 * qGreen(c) + 114 * qBlue(c);
}

// Yellow (#FDD835) and white are light, orange (#FB8C00) is not.
constexpr int kLight = 178500; // 0.7 of white
constexpr int kWhitish = 229500; // 0.9 of white

qreal snap64(qreal v)
{
    return std::floor(v * 64 + 0.5) / 64;
}

qreal signedArea(const QPolygonF& polygon)
{
    qreal sum = 0;
    for (qsizetype i = 0; i < polygon.size(); ++i) {
        const QPointF a = polygon[i];
        const QPointF b = polygon[(i + 1) % polygon.size()];
        sum += a.x() * b.y() - b.x() * a.y();
    }
    return sum / 2;
}

void orient(QPolygonF& polygon)
{
    if (signedArea(polygon) < 0)
        std::reverse(polygon.begin(), polygon.end());
}

qreal distanceToSegment(QPointF p, QPointF a, QPointF b)
{
    const QPointF ab = b - a;
    const qreal length2 = QPointF::dotProduct(ab, ab);
    qreal t = length2 > 0 ? QPointF::dotProduct(p - a, ab) / length2 : 0;
    t = std::clamp(t, 0.0, 1.0);
    const QPointF q = a + ab * t;
    return std::hypot(p.x() - q.x(), p.y() - q.y());
}

qreal distanceToPolyline(QPointF p, const QList<QPointF>& points)
{
    if (points.isEmpty())
        return std::numeric_limits<qreal>::infinity();
    if (points.size() == 1)
        return std::hypot(p.x() - points[0].x(), p.y() - points[0].y());
    qreal best = std::numeric_limits<qreal>::infinity();
    for (qsizetype i = 0; i + 1 < points.size(); ++i)
        best = std::min(best, distanceToSegment(p, points[i], points[i + 1]));
    return best;
}

// `to` turned around `from` to the nearest multiple of 15 degrees; the offset
// is rounded to whole pixels so that a pixel centre stays a pixel centre, and
// 0 and 90 degrees come out exactly level or upright.

int startOf(const Document& doc, quint32 series)
{
    for (const Series& s : doc.series) {
        if (s.id == series)
            return s.start;
    }
    return 1;
}

// textMetrics()' memory: plain values keyed by size, weight and text.
struct MetricsMemo {
    static constexpr std::size_t kSize = 256;
    std::list<std::pair<QString, TextMetrics>> order; // most recent first
    QHash<QString, std::list<std::pair<QString, TextMetrics>>::iterator> index;
};
thread_local MetricsMemo t_memo;

bool nearBox(QPointF p, const QRectF& box, int width, qreal tolerance, bool filled)
{
    if (!box.adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(p))
        return false;
    if (filled)
        return true;
    const qreal in = width + tolerance;
    const QRectF inner = box.adjusted(in, in, -in, -in);
    return !(inner.isValid() && inner.contains(p));
}

bool nearEllipse(QPointF p, const QRectF& box, int width, qreal tolerance, bool filled)
{
    const qreal a = box.width() / 2;
    const qreal b = box.height() / 2;
    if (a <= 0 || b <= 0)
        return false;
    const qreal dx = p.x() - box.center().x();
    const qreal dy = p.y() - box.center().y();
    const auto inside = [&](qreal ra, qreal rb) { return dx * dx / (ra * ra) + dy * dy / (rb * rb) <= 1; };
    if (!inside(a + tolerance, b + tolerance))
        return false;
    if (filled)
        return true;
    const qreal ia = a - width - tolerance;
    const qreal ib = b - width - tolerance;
    return ia <= 0 || ib <= 0 || !inside(ia, ib);
}

bool hits(const Item& item, QPointF q, qreal tolerance, qreal dpr, int number, NumberFormat format)
{
    const int w = std::max(1, item.style.width);
    switch (item.kind) {
    case Kind::Rect:
        return nearBox(q, QRectF(itemBox(item)), w, tolerance, item.style.fill != Fill::None);
    case Kind::Ellipse:
        return nearEllipse(q, QRectF(itemBox(item)), w, tolerance, item.style.fill != Fill::None);
    case Kind::Redact:
        if (item.style.shape == RedactShape::Brush)
            return distanceToPolyline(q, item.points) <= w / 2.0 + tolerance;
        return QRectF(itemBox(item)).contains(q);
    case Kind::Spotlight:
        if (isLasso(item))
            return lassoPath(item).contains(q) || distanceToPolyline(q, item.points) <= tolerance;
        if (item.style.spotlightShape == SpotlightShape::Ellipse)
            return nearEllipse(q, QRectF(itemBox(item)), 1, tolerance, true);
        return QRectF(itemBox(item)).adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(q);
    case Kind::Arrow: {
        if (item.style.hollowArrow || item.style.taperedArrow || item.style.lineMode == LineMode::Bezier
            || item.style.lineMode == LineMode::Spline || isPolylineArrow(item))
            return nearArrowPath(item, dpr, q, tolerance);
        const ArrowShape shape = arrowShape(item, dpr);
        if (shape.head.isEmpty())
            return false;
        if (shape.head.containsPoint(q, Qt::OddEvenFill) || shape.back.containsPoint(q, Qt::OddEvenFill))
            return true;
        const QList<QPointF> points = alignedPoints(item);
        return distanceToSegment(q, points[0], points[1]) <= w / 2.0 + tolerance;
    }
    case Kind::Line:
        for (const QPolygonF& points : linePath(item).toSubpathPolygons()) {
            if (distanceToPolyline(q, points) <= w / 2.0 + tolerance)
                return true;
        }
        for (const QLineF& bar : endBars(item, dpr)) {
            if (distanceToSegment(q, bar.p1(), bar.p2()) <= w / 2.0 + tolerance)
                return true;
        }
        return false;
    case Kind::Pen:
    case Kind::Marker:
        if (item.kind == Kind::Marker && item.style.markerMode == MarkerMode::Rectangle)
            return QRectF(itemBox(item)).adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(q);
        return distanceToPolyline(q, alignedPoints(item)) <= w / 2.0 + tolerance;
    case Kind::Text: {
        if (item.text.isEmpty())
            return false;
        if (isTiled(item))
            return tileGrid(item).onWords(q, tolerance);
        // The outline is part of the text; tolerance covers the selection border around it too.
        const qreal reach = textStrokeWidth(item) + tolerance;
        return QRectF(textGeometry(item).box).adjusted(-reach, -reach, reach, reach).contains(q);
    }
    case Kind::Number: {
        const NumberGeometry g = numberGeometry(item, number, dpr, format);
        if (g.disc.contains(q) || (!g.wordsBox.isEmpty() && QRectF(g.wordsBox).contains(q)))
            return true;
        const std::optional<Item> leader = numberLeader(item, g);
        return leader && nearArrowPath(*leader, dpr, q, tolerance);
    }
    }
    return false;
}

} // namespace

QPointF snapAngle(QPointF from, QPointF to)
{
    const QPointF d = to - from;
    const qreal length = std::hypot(d.x(), d.y());
    if (length == 0)
        return from;
    constexpr qreal step = std::numbers::pi / 12;
    const qreal angle = std::round(std::atan2(d.y(), d.x()) / step) * step;
    return from + QPointF(std::round(length * std::cos(angle)), std::round(length * std::sin(angle)));
}

bool isBox(Kind kind)
{
    return kind == Kind::Rect || kind == Kind::Ellipse || kind == Kind::Redact || kind == Kind::Spotlight;
}

bool isLine(Kind kind)
{
    return kind == Kind::Arrow || kind == Kind::Line;
}

bool isStroke(Kind kind)
{
    return kind == Kind::Pen || kind == Kind::Marker;
}

bool isBoxItem(const Item& item)
{
    return (isBox(item.kind) && !isBrush(item) && !isLasso(item))
        || (item.kind == Kind::Marker && item.style.markerMode == MarkerMode::Rectangle);
}

bool isPolylineArrow(const Item& item)
{
    return item.kind == Kind::Arrow && item.style.lineMode == LineMode::Polyline && item.points.size() > 2;
}

bool isLineItem(const Item& item)
{
    return isLine(item.kind) || (item.kind == Kind::Marker && item.style.markerMode == MarkerMode::Line);
}

QString lineModeName(LineMode mode)
{
    switch (mode) {
    case LineMode::Straight: return QStringLiteral("straight");
    case LineMode::Polyline: return QStringLiteral("polyline");
    case LineMode::Bezier: return QStringLiteral("bezier");
    case LineMode::Spline: return QStringLiteral("spline");
    }
    return {};
}

std::optional<LineMode> lineModeFromName(QStringView name)
{
    for (LineMode mode : {LineMode::Straight, LineMode::Polyline, LineMode::Bezier, LineMode::Spline}) {
        if (name == lineModeName(mode))
            return mode;
    }
    return std::nullopt;
}

QString lineStyleName(LineStyle style)
{
    switch (style) {
    case LineStyle::Solid: return QStringLiteral("solid");
    case LineStyle::Dashed: return QStringLiteral("dashed");
    case LineStyle::Dotted: return QStringLiteral("dotted");
    }
    return {};
}

std::optional<LineStyle> lineStyleFromName(QStringView name)
{
    for (LineStyle style : {LineStyle::Solid, LineStyle::Dashed, LineStyle::Dotted}) {
        if (name == lineStyleName(style))
            return style;
    }
    return std::nullopt;
}

void applyLineStyle(QPainterPathStroker& stroker, LineStyle style)
{
    if (style == LineStyle::Dashed) {
        stroker.setCapStyle(Qt::FlatCap);
        stroker.setDashPattern(QList<qreal>{3.0, 2.0});
    } else if (style == LineStyle::Dotted) {
        stroker.setCapStyle(Qt::RoundCap);
        stroker.setDashPattern(QList<qreal>{0.001, 2.2});
    }
}

QString markerModeName(MarkerMode mode)
{
    switch (mode) {
    case MarkerMode::Freehand: return QStringLiteral("freehand");
    case MarkerMode::Line: return QStringLiteral("line");
    case MarkerMode::Rectangle: return QStringLiteral("rectangle");
    }
    return {};
}

std::optional<MarkerMode> markerModeFromName(QStringView name)
{
    for (MarkerMode mode : {MarkerMode::Freehand, MarkerMode::Line, MarkerMode::Rectangle}) {
        if (name == markerModeName(mode))
            return mode;
    }
    return std::nullopt;
}

QString spotlightShapeName(SpotlightShape shape)
{
    switch (shape) {
    case SpotlightShape::Rect: return QStringLiteral("rect");
    case SpotlightShape::Ellipse: return QStringLiteral("ellipse");
    case SpotlightShape::Freehand: return QStringLiteral("freehand");
    }
    return {};
}

std::optional<SpotlightShape> spotlightShapeFromName(QStringView name)
{
    for (SpotlightShape shape : {SpotlightShape::Rect, SpotlightShape::Ellipse, SpotlightShape::Freehand}) {
        if (name == spotlightShapeName(shape))
            return shape;
    }
    return std::nullopt;
}

bool isBrush(const Item& item)
{
    return item.kind == Kind::Redact && item.style.shape == RedactShape::Brush;
}

bool blursPicture(const Item& item)
{
    return item.kind == Kind::Redact && item.ofPicture && item.style.redact == RedactMode::Blur;
}

bool isLasso(const Item& item)
{
    return item.kind == Kind::Spotlight && item.style.spotlightShape == SpotlightShape::Freehand;
}

QPainterPath lassoPath(const Item& item)
{
    QPainterPath path;
    if (!isLasso(item) || item.points.size() < 3)
        return path;
    path.setFillRule(Qt::WindingFill); // an outline that crosses itself lights all it goes round
    path.addPolygon(QPolygonF(item.points));
    path.closeSubpath();
    return path;
}

bool isStrokeItem(const Item& item)
{
    return item.kind == Kind::Pen || (item.kind == Kind::Marker && item.style.markerMode == MarkerMode::Freehand) || isBrush(item)
        || isLasso(item);
}

QString kindName(Kind kind)
{
    switch (kind) {
    case Kind::Rect:
        return u"rect"_s;
    case Kind::Ellipse:
        return u"ellipse"_s;
    case Kind::Arrow:
        return u"arrow"_s;
    case Kind::Line:
        return u"line"_s;
    case Kind::Pen:
        return u"pen"_s;
    case Kind::Marker:
        return u"marker"_s;
    case Kind::Text:
        return u"text"_s;
    case Kind::Number:
        return u"number"_s;
    case Kind::Redact:
        return u"redact"_s;
    case Kind::Spotlight:
        return u"spotlight"_s;
    }
    return {};
}

std::optional<Kind> kindFromName(QStringView name)
{
    for (int i = 0; i < kKindCount; ++i) {
        if (name == kindName(Kind(i)))
            return Kind(i);
    }
    return std::nullopt;
}

QString fillName(Fill fill)
{
    switch (fill) {
    case Fill::None:
        return u"none"_s;
    case Fill::Soft:
        return u"soft"_s;
    case Fill::Solid:
        return u"solid"_s;
    }
    return {};
}

std::optional<Fill> fillFromName(QStringView name)
{
    for (Fill f : {Fill::None, Fill::Soft, Fill::Solid}) {
        if (name == fillName(f))
            return f;
    }
    return std::nullopt;
}

QString redactModeName(RedactMode mode)
{
    switch (mode) {
    case RedactMode::Mosaic:
        return u"mosaic"_s;
    case RedactMode::Blur:
        return u"blur"_s;
    case RedactMode::Solid:
        return u"solid"_s;
    case RedactMode::Smooth:
        return u"smooth"_s;
    }
    return {};
}

std::optional<RedactMode> redactModeFromName(QStringView name)
{
    for (RedactMode m : {RedactMode::Mosaic, RedactMode::Blur, RedactMode::Solid, RedactMode::Smooth}) {
        if (name == redactModeName(m))
            return m;
    }
    return std::nullopt;
}

QString redactShapeName(RedactShape shape)
{
    return shape == RedactShape::Brush ? u"brush"_s : u"box"_s;
}

std::optional<RedactShape> redactShapeFromName(QStringView name)
{
    if (name == u"box")
        return RedactShape::Box;
    if (name == u"brush")
        return RedactShape::Brush;
    return std::nullopt;
}

QString numberFormatName(NumberFormat format)
{
    switch (format) {
    case NumberFormat::Arabic:
        return u"arabic"_s;
    case NumberFormat::UpperLetters:
        return u"upper"_s;
    case NumberFormat::LowerLetters:
        return u"lower"_s;
    case NumberFormat::Roman:
        return u"roman"_s;
    case NumberFormat::Circled:
        return u"circled"_s;
    }
    return u"arabic"_s;
}

std::optional<NumberFormat> numberFormatFromName(QStringView name)
{
    for (int i = 0; i < kNumberFormatCount; ++i) {
        const NumberFormat f = NumberFormat(i);
        if (name == numberFormatName(f))
            return f;
    }
    return std::nullopt;
}

QString formatNumber(int number, NumberFormat format)
{
    if (number < 1 || format == NumberFormat::Arabic || format == NumberFormat::Circled)
        return QString::number(number);
    if (format == NumberFormat::Roman) {
        if (number > 3999)
            return QString::number(number);
        static constexpr struct {
            int value;
            const char* text;
        } steps[] = {{1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"}, {90, "XC"}, {50, "L"}, {40, "XL"},
            {10, "X"}, {9, "IX"}, {5, "V"}, {4, "IV"}, {1, "I"}};
        QString out;
        for (const auto& step : steps) {
            while (number >= step.value) {
                out += QLatin1StringView(step.text);
                number -= step.value;
            }
        }
        return out;
    }
    // Letters count like a spreadsheet's columns: Z, then AA, AB ...
    const QChar first = format == NumberFormat::UpperLetters ? u'A' : u'a';
    QString out;
    while (number > 0) {
        --number;
        out.prepend(QChar(first.unicode() + number % 26));
        number /= 26;
    }
    return out;
}

std::optional<QRgb> parseColor(QStringView text)
{
    if (text.size() != 7 || text[0] != u'#')
        return std::nullopt;
    bool ok = false;
    const uint value = text.mid(1).toUInt(&ok, 16);
    if (!ok)
        return std::nullopt;
    return QRgb(value | 0xff000000u);
}

int redactionEnd(const Document& doc)
{
    int end = 0;
    while (end < doc.items.size() && doc.items[end].kind == Kind::Redact)
        ++end;
    return end;
}

int spotlightEnd(const Document& doc)
{
    int end = redactionEnd(doc);
    while (end < doc.items.size() && doc.items[end].kind == Kind::Spotlight)
        ++end;
    return end;
}

int insertionIndex(const Document& doc, Kind kind, int at)
{
    const int rEnd = redactionEnd(doc);
    const int sEnd = spotlightEnd(doc);
    const int low = kind == Kind::Redact ? 0 : kind == Kind::Spotlight ? rEnd : sEnd;
    const int high = kind == Kind::Redact ? rEnd : kind == Kind::Spotlight ? sEnd : int(doc.items.size());
    return at < 0 ? high : std::clamp(at, low, high);
}

int indexOf(const Document& doc, quint32 id)
{
    for (qsizetype i = 0; i < doc.items.size(); ++i) {
        if (doc.items[i].id == id)
            return int(i);
    }
    return -1;
}

const Item* findItem(const Document& doc, quint32 id)
{
    const int i = indexOf(doc, id);
    return i < 0 ? nullptr : &doc.items[i];
}

QPoint pixelAt(QPointF p)
{
    return QPoint(qFloor(p.x()), qFloor(p.y()));
}

QPointF pixelCentre(QPointF p)
{
    return QPointF(qFloor(p.x()) + 0.5, qFloor(p.y()) + 0.5);
}

QRect pixelBox(QPoint a, QPoint b)
{
    return QRect(QPoint(std::min(a.x(), b.x()), std::min(a.y(), b.y())), QPoint(std::max(a.x(), b.x()), std::max(a.y(), b.y())));
}

QRect itemBox(const Item& item)
{
    if (isBrush(item)) {
        QRect box;
        for (const QPointF& p : item.points)
            box |= QRect(pixelAt(p), QSize(1, 1));
        // Every pixel the stroke covers is within the radius of a point.
        const int m = (std::max(1, item.style.width) + 1) / 2;
        return box.isNull() ? box : box.adjusted(-m, -m, m, m);
    }
    if (isLasso(item)) {
        QRect box; // the pixels its outline goes through
        for (const QPointF& p : item.points)
            box |= QRect(pixelAt(p), QSize(1, 1));
        return box;
    }
    if (item.points.size() < 2)
        return {};
    const QPointF a = item.points[0];
    const QPointF b = item.points[1];
    const int x0 = qRound(std::min(a.x(), b.x()));
    const int x1 = qRound(std::max(a.x(), b.x()));
    const int y0 = qRound(std::min(a.y(), b.y()));
    const int y1 = qRound(std::max(a.y(), b.y()));
    return QRect(x0, y0, x1 - x0, y1 - y0);
}

namespace {

// Marks the stroke's segments from point `from` on into `mask` (over `box`,
// the item's box); `from` 0 for all of it.
void markBrushCoverage(QImage& mask, const QRect& box, const Item& item, qsizetype from)
{
    const qreal r = std::max(1, item.style.width) / 2.0;
    const qreal r2 = r * r;
    const int m = (std::max(1, item.style.width) + 1) / 2;
    // Each segment sets the pixels whose centre is within r of it; whole
    // numbers and halves make the test the same on every computer. A row only
    // looks at the pixels across from the part of the segment within r of
    // it, a pixel more each side (a long slanted segment's bounding box is
    // mostly far from it).
    const auto mark = [&](QPointF a, QPointF b) {
        // pixelBox(), not QRect(a, b).normalized(): that takes a pixel off each
        // side it swaps, and a stroke drawn leftward or upward left the edge
        // pixels of its round ends showing.
        const QRect part = pixelBox(pixelAt(a), pixelAt(b)).adjusted(-m, -m, m, m) & box;
        const QPointF ab = b - a;
        const qreal reach = r + 1;
        for (int y = part.top(); y <= part.bottom(); ++y) {
            const qreal cy = y + 0.5;
            qreal t0 = 0;
            qreal t1 = 1;
            if (ab.y() == 0) {
                if (std::abs(cy - a.y()) > reach)
                    continue;
            } else {
                t0 = (cy - reach - a.y()) / ab.y();
                t1 = (cy + reach - a.y()) / ab.y();
                if (t0 > t1)
                    std::swap(t0, t1);
                t0 = std::max<qreal>(t0, 0);
                t1 = std::min<qreal>(t1, 1);
                if (t0 > t1)
                    continue;
            }
            const qreal xa = a.x() + ab.x() * t0;
            const qreal xb = a.x() + ab.x() * t1;
            const int from = std::max(part.left(), int(std::floor(std::min(xa, xb) - reach - 0.5)));
            const int to = std::min(part.right(), int(std::ceil(std::max(xa, xb) + reach - 0.5)));
            uchar* line = mask.scanLine(y - box.top());
            for (int x = from; x <= to; ++x) {
                const QPointF c(x + 0.5, cy);
                const qreal d = distanceToSegment(c, a, b);
                if (d * d <= r2)
                    line[x - box.left()] = 255;
            }
        }
    };
    if (item.points.size() == 1)
        mark(item.points[0], item.points[0]);
    for (qsizetype i = from; i + 1 < item.points.size(); ++i)
        mark(item.points[i], item.points[i + 1]);
}

// The last stroke's coverage: a patch is made right after the redactions'
// mask, and both need the stroke being drawn (the newest, so the mask's last).
// While it is drawn its points only grow: the coverage of the points it had is
// kept and only the new segments are marked (the box only grows, and holds
// every segment's pixels, so nothing marked before was cut off).
struct CoverageMemo {
    QList<QPointF> points;
    int width = 0;
    QRect box;
    QImage mask;
};
thread_local CoverageMemo t_coverage;

} // namespace

QImage brushCoverage(const Item& item)
{
    if (!isBrush(item))
        return {};
    CoverageMemo& memo = t_coverage;
    bool hit = !memo.mask.isNull() && memo.width == item.style.width && memo.points.size() == item.points.size();
    for (qsizetype i = 0; hit && i < item.points.size(); ++i)
        hit = same(memo.points[i], item.points[i]);
    if (hit)
        return memo.mask;
    const QRect box = itemBox(item);
    QImage mask(box.size(), QImage::Format_Grayscale8);
    if (mask.isNull())
        return mask;
    mask.fill(0);
    // How many of the kept points start this stroke: their segments are marked already.
    qsizetype kept = 0;
    if (!memo.mask.isNull() && memo.width == item.style.width && memo.points.size() >= 2
        && memo.points.size() < item.points.size() && box.contains(memo.box)) {
        kept = memo.points.size();
        for (qsizetype i = 0; kept > 0 && i < memo.points.size(); ++i) {
            if (!same(memo.points[i], item.points[i]))
                kept = 0;
        }
    }
    if (kept > 0) {
        const QPoint at = memo.box.topLeft() - box.topLeft();
        for (int y = 0; y < memo.box.height(); ++y)
            std::memcpy(mask.scanLine(at.y() + y) + at.x(), memo.mask.constScanLine(y), std::size_t(memo.box.width()));
        markBrushCoverage(mask, box, item, kept - 1);
    } else {
        markBrushCoverage(mask, box, item, 0);
    }
    memo.mask = mask;
    memo.points = item.points;
    memo.width = item.style.width;
    memo.box = box;
    return mask;
}

QList<Item> redactionShapes(const Document& doc)
{
    QList<Item> items;
    for (const Item& item : doc.items) {
        if (item.kind != Kind::Redact)
            continue;
        Item& shape = items.emplaceBack();
        shape.kind = Kind::Redact;
        shape.points = item.points;
        shape.style.shape = item.style.shape;
        if (isBrush(item))
            shape.style.width = item.style.width;
        if (blursPicture(item)) {
            shape.ofPicture = true;
            shape.style.redact = RedactMode::Blur;
        }
    }
    return items;
}

QList<QRect> redactionBoxes(const Document& doc)
{
    QList<QRect> boxes;
    for (const Item& item : doc.items) {
        if (item.kind == Kind::Redact)
            boxes.append(itemBox(item));
    }
    return boxes;
}

QList<QPointF> boxPoints(const QRect& box)
{
    return {QPointF(box.x(), box.y()), QPointF(box.x() + box.width(), box.y() + box.height())};
}

Item translated(const Item& item, QPoint delta)
{
    Item out = item;
    for (QPointF& p : out.points)
        p += QPointF(delta);
    return out;
}

QList<QPointF> alignedPoints(const Item& item)
{
    QList<QPointF> points = item.points;
    if (points.size() < 2 || std::max(1, item.style.width) % 2 != 0)
        return points;
    bool level = true;
    bool upright = true;
    for (const QPointF& p : points) {
        level = level && p.y() == points[0].y();
        upright = upright && p.x() == points[0].x();
    }
    if (level && upright)
        return points; // a dot
    if (level) {
        for (QPointF& p : points)
            p.ry() -= 0.5;
    } else if (upright) {
        for (QPointF& p : points)
            p.rx() -= 0.5;
    } else if (isLine(item.kind) && item.style.lineMode == LineMode::Polyline) {
        // A polyline turns corners: half a pixel both ways puts each of its
        // level and upright segments between two pixels, the slanted ones no worse.
        for (QPointF& p : points)
            p -= QPointF(0.5, 0.5);
    }
    return points;
}

qreal arrowHeadLength(int width, qreal dpr)
{
    return std::max(4.0 * std::max(1, width), 12.0 * dpr);
}

ArrowShape arrowShape(const Item& item, qreal dpr)
{
    ArrowShape shape;
    const QList<QPointF> points = alignedPoints(item);
    if (points.size() < 2)
        return shape;
    const QPointF s = points[0];
    const QPointF e = points[1];
    const QPointF v = e - s;
    const qreal length = std::hypot(v.x(), v.y());
    if (length <= 0)
        return shape;
    const QPointF u = v / length;
    const QPointF n(-u.y(), u.x());
    const int w = std::max(1, item.style.width);
    const bool twoHeads = item.style.doubleArrow;
    const qreal head = std::min(arrowHeadLength(w, dpr), twoHeads ? length / 2 : length);
    const qreal half = 0.45 * head;
    const QPointF root = e - u * head;
    shape.head = QPolygonF{e, root + n * half, root - n * half};
    if (twoHeads) {
        const QPointF backRoot = s + u * head;
        shape.back = QPolygonF{s, backRoot + n * half, backRoot - n * half};
        orient(shape.back);
    }
    if (length > (twoHeads ? 2 * head : head)) {
        // The tail reaches half a pixel back, to the edge of the pixel it
        // starts on, so that a level arrow's tail is a crisp pixel edge too.
        // The shaft ends halfway into the head: no seam at the head's root.
        const QPointF tail = twoHeads ? s + u * (head / 2) : s - u * 0.5;
        const QPointF end = e - u * (head / 2);
        const qreal r = w / 2.0;
        shape.shaft = QPolygonF{tail + n * r, end + n * r, end - n * r, tail - n * r};
        orient(shape.shaft);
    }
    orient(shape.head);
    return shape;
}

namespace {

struct CubicSegment {
    QPointF p0;
    QPointF c1;
    QPointF c2;
    QPointF p1;
};

// Centripetal Catmull-Rom (alpha = 0.5) through `rawPoints` converted to exact
// cubic Bezier segments: passes through every node with C1 continuity and zero
// loops or cusps. Adjacent duplicate nodes are skipped.
QList<CubicSegment> splineSegments(const QList<QPointF>& rawPoints, bool closed)
{
    QList<QPointF> pts;
    pts.reserve(rawPoints.size());
    for (const QPointF& p : rawPoints) {
        if (pts.isEmpty() || !same(pts.last(), p))
            pts.append(p);
    }
    if (closed && pts.size() >= 2 && same(pts.first(), pts.last()))
        pts.removeLast();
    const qsizetype n = pts.size();
    if (n < 2)
        return {};
    if (n == 2) {
        const QPointF p0 = pts[0], p1 = pts[1];
        return {CubicSegment {p0, p0 + (p1 - p0) / 3.0, p0 + (p1 - p0) * (2.0 / 3.0), p1}};
    }
    const bool loop = closed && n >= 3;
    const qsizetype segCount = loop ? n : n - 1;
    QList<CubicSegment> segs;
    segs.reserve(segCount);
    const auto knot = [](QPointF a, QPointF b) {
        return std::max<qreal>(std::sqrt(std::hypot(b.x() - a.x(), b.y() - a.y())), 1e-4);
    };
    for (qsizetype i = 0; i < segCount; ++i) {
        const QPointF q1 = pts[i];
        const QPointF q2 = pts[(i + 1) % n];
        const QPointF q0 = loop ? pts[(i + n - 1) % n] : (i > 0 ? pts[i - 1] : q1 * 2.0 - q2);
        const QPointF q3 = loop ? pts[(i + 2) % n] : (i + 2 < n ? pts[i + 2] : q2 * 2.0 - q1);
        const qreal d1 = knot(q0, q1);
        const qreal d2 = knot(q1, q2);
        const qreal d3 = knot(q2, q3);
        const qreal d1sq = d1 * d1, d2sq = d2 * d2, d3sq = d3 * d3;
        const QPointF c1 = (q2 * d1sq - q0 * d2sq + q1 * (2.0 * d1sq + 3.0 * d1 * d2 + d2sq)) / (3.0 * d1 * (d1 + d2));
        const QPointF c2 = (q1 * d3sq - q3 * d2sq + q2 * (2.0 * d3sq + 3.0 * d3 * d2 + d2sq)) / (3.0 * d3 * (d3 + d2));
        segs.append(CubicSegment {q1, c1, c2, q2});
    }
    return segs;
}

// Where an open line or arrow starts and ends, and the ways it leaves the one
// and arrives at the other, as unit vectors.
struct LineEnds {
    QPointF start;
    QPointF end;
    QPointF leaving;
    QPointF arriving;
};

// None for a line of no length.
std::optional<LineEnds> lineEnds(const Item& item)
{
    const bool spline = item.style.lineMode == LineMode::Spline;
    const QList<QPointF> points = spline ? item.points : alignedPoints(item);
    if (points.size() < 2)
        return std::nullopt;
    const bool curve = item.style.lineMode == LineMode::Bezier && points.size() == 4;
    LineEnds ends {.start = points[0], .end = curve ? points[1] : points.last()};
    // The first of these that has a length (a curve's control point may lie on its end).
    const auto direction = [](std::initializer_list<QPointF> candidates) {
        for (const QPointF& v : candidates) {
            if (const qreal length = std::hypot(v.x(), v.y()); !qFuzzyIsNull(length))
                return v / length;
        }
        return QPointF();
    };
    if (spline) {
        const QList<CubicSegment> segs = splineSegments(points, false);
        if (segs.isEmpty())
            return std::nullopt;
        const CubicSegment& first = segs.first();
        const CubicSegment& last = segs.last();
        ends.leaving = direction({first.c1 - first.p0, first.c2 - first.p0, first.p1 - first.p0});
        ends.arriving = direction({last.p1 - last.c2, last.p1 - last.c1, last.p1 - last.p0});
    } else if (curve) {
        ends.leaving = direction({points[2] - ends.start, points[3] - ends.start, ends.end - ends.start});
        ends.arriving = direction({ends.end - points[3], ends.end - points[2], ends.end - ends.start});
    } else {
        for (qsizetype i = 1; i < points.size() && ends.leaving.isNull(); ++i)
            ends.leaving = direction({points[i] - ends.start});
        for (qsizetype i = points.size() - 2; i >= 0 && ends.arriving.isNull(); --i)
            ends.arriving = direction({ends.end - points[i]});
    }
    if (ends.leaving.isNull() || ends.arriving.isNull())
        return std::nullopt;
    return ends;
}

// The first `length` of an open line (linePath()), the curve it stops in split there with de Casteljau.
QPainterPath upTo(const QPainterPath& line, qreal length)
{
    if (line.isEmpty())
        return {};
    QPointF from = line.elementAt(0);
    QPainterPath part(from);
    for (int i = 1; i < line.elementCount() && length > 0;) {
        if (line.elementAt(i).isCurveTo()) {
            const QPointF c1 = line.elementAt(i), c2 = line.elementAt(i + 1), to = line.elementAt(i + 2);
            QPainterPath piece(from);
            piece.cubicTo(c1, c2, to);
            const qreal span = piece.length();
            if (span > length) {
                const qreal t = piece.percentAtLength(length);
                const auto mix = [t](QPointF a, QPointF b) { return a + (b - a) * t; };
                const QPointF a = mix(from, c1), b = mix(c1, c2), c = mix(c2, to);
                const QPointF d = mix(a, b), e = mix(b, c);
                part.cubicTo(a, d, mix(d, e));
            } else if (span > 0) {
                part.cubicTo(c1, c2, to);
            }
            length -= span;
            from = to;
            i += 3;
        } else {
            const QPointF to = line.elementAt(i);
            const QPointF step = to - from;
            const qreal span = std::hypot(step.x(), step.y());
            if (span > 0)
                part.lineTo(span <= length ? to : from + step * (length / span));
            length -= span;
            from = to;
            ++i;
        }
    }
    return part;
}

} // namespace

QPainterPath linePath(const Item& item)
{
    QPainterPath path;
    if (isLine(item.kind) && item.style.lineMode == LineMode::Spline) {
        const QList<CubicSegment> segs = splineSegments(item.points, item.closed);
        if (segs.isEmpty())
            return path;
        path.moveTo(segs.first().p0);
        for (const CubicSegment& s : segs)
            path.cubicTo(s.c1, s.c2, s.p1);
        if (item.closed && segs.size() >= 3)
            path.closeSubpath();
        return path;
    }
    const QList<QPointF> points = alignedPoints(item);
    if (points.size() < 2)
        return path;
    path.moveTo(points[0]);
    if (isLine(item.kind) && item.style.lineMode == LineMode::Bezier && points.size() == 4) {
        path.cubicTo(points[2], points[3], points[1]);
    } else {
        for (qsizetype i = 1; i < points.size(); ++i)
            path.lineTo(points[i]);
        if (item.closed)
            path.closeSubpath();
    }
    return path;
}

QList<QLineF> endBars(const Item& item, qreal dpr)
{
    if (item.kind != Kind::Line || !item.style.endBars || item.closed)
        return {};
    const std::optional<LineEnds> ends = lineEnds(item);
    if (!ends)
        return {};
    const int w = std::max(1, item.style.width);
    const qreal half = arrowHeadLength(w, dpr) / 2;
    const auto bar = [&](QPointF at, QPointF along) {
        if (w % 2 == 0) { // its long edges on pixel edges, as alignedPoints() does for the line
            if (along.y() == 0)
                at.setX(std::floor(at.x()));
            else if (along.x() == 0)
                at.setY(std::floor(at.y()));
        }
        const QPointF across(-along.y() * half, along.x() * half);
        return QLineF(at - across, at + across);
    };
    return {bar(ends->start, ends->leaving), bar(ends->end, ends->arriving)};
}

QPainterPath lineShape(const Item& item, qreal dpr)
{
    const QList<QLineF> bars = endBars(item, dpr);
    QPainterPathStroker stroker;
    stroker.setWidth(std::max(1, item.style.width));
    stroker.setJoinStyle(Qt::RoundJoin);
    // Under a bar the line ends square: a round end would show past the bar
    // where the bar moved half a pixel to lie between two pixels.
    stroker.setCapStyle(bars.isEmpty() ? Qt::RoundCap : Qt::FlatCap);
    applyLineStyle(stroker, item.style.lineStyle);
    QPainterPath shape = stroker.createStroke(linePath(item));
    if (!bars.isEmpty()) {
        QPainterPathStroker barStroker;
        barStroker.setWidth(std::max(1, item.style.width));
        barStroker.setJoinStyle(Qt::RoundJoin);
        barStroker.setCapStyle(Qt::RoundCap);
        for (const QLineF& bar : bars) {
            QPainterPath centre(bar.p1());
            centre.lineTo(bar.p2());
            shape = shape.united(barStroker.createStroke(centre));
        }
    }
    return shape;
}

namespace {

QPainterPath buildTaperedArrowPath(const Item& item, qreal dpr)
{
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    const bool curve = item.style.lineMode == LineMode::Bezier && item.points.size() == 4;
    const bool spline = item.style.lineMode == LineMode::Spline && item.points.size() > 2;
    const bool bent = isPolylineArrow(item);
    const int w = std::max(1, item.style.width);
    const qreal headTarget = arrowHeadLength(w, dpr) * 1.15;

    if (!curve && !spline && !bent) {
        if (item.points.size() < 2)
            return path;
        const QPointF s = item.points[0];
        const QPointF e = item.points[1];
        const QPointF v = e - s;
        const qreal length = std::hypot(v.x(), v.y());
        if (length <= 0)
            return path;
        const QPointF u = v / length;
        const QPointF n(-u.y(), u.x());
        const qreal head = std::min(headTarget, length);
        const qreal wingHalf = 0.48 * head;
        const qreal neckBack = 0.68 * head;
        const qreal neckHalf = std::min(wingHalf * 0.45, std::max(0.55 * w, 0.16 * head));
        const QPointF wingBase = e - u * head;
        const QPointF neck = e - u * neckBack;
        QPolygonF poly {
            e,
            wingBase + n * wingHalf,
            neck + n * neckHalf,
            s,
            neck - n * neckHalf,
            wingBase - n * wingHalf,
        };
        orient(poly);
        path.addPolygon(poly);
        path.closeSubpath();
        return item.style.hollowArrow ? outlineArrow(path, w) : path;
    }

    QList<QPointF> samples;
    QList<qreal> distances;
    QPointF start;
    QPointF end;
    QPointF tangent;

    if (spline) {
        const QList<CubicSegment> segs = splineSegments(item.points, false);
        if (segs.isEmpty())
            return path;
        start = segs.first().p0;
        end = segs.last().p1;
        tangent = end - segs.last().c2;
        if (qFuzzyIsNull(std::hypot(tangent.x(), tangent.y())))
            tangent = end - segs.last().c1;
        if (qFuzzyIsNull(std::hypot(tangent.x(), tangent.y())))
            tangent = end - segs.last().p0;
        const int perSeg = std::clamp(int(72 / std::max<qsizetype>(1, segs.size())), 12, 32);
        samples.reserve(int(segs.size()) * perSeg + 1);
        distances.reserve(int(segs.size()) * perSeg + 1);
        qreal total = 0;
        samples.append(start);
        distances.append(0);
        for (const CubicSegment& s : segs) {
            for (int i = 1; i <= perSeg; ++i) {
                const qreal t = qreal(i) / perSeg;
                const qreal mt = 1.0 - t;
                const QPointF pt = s.p0 * (mt * mt * mt) + s.c1 * (3.0 * mt * mt * t) + s.c2 * (3.0 * mt * t * t) + s.p1 * (t * t * t);
                total += std::hypot(pt.x() - samples.back().x(), pt.y() - samples.back().y());
                samples.append(pt);
                distances.append(total);
            }
        }
    } else if (curve) {
        start = item.points[0];
        end = item.points[1];
        const QPointF c1 = item.points[2];
        const QPointF c2 = item.points[3];
        tangent = end - c2;
        if (qFuzzyIsNull(std::hypot(tangent.x(), tangent.y())))
            tangent = end - c1;
        if (qFuzzyIsNull(std::hypot(tangent.x(), tangent.y())))
            tangent = end - start;
        constexpr int kSteps = 64;
        samples.reserve(kSteps + 1);
        distances.reserve(kSteps + 1);
        qreal total = 0;
        for (int i = 0; i <= kSteps; ++i) {
            const qreal t = qreal(i) / kSteps;
            const qreal mt = 1.0 - t;
            const QPointF pt = start * (mt * mt * mt) + c1 * (3.0 * mt * mt * t) + c2 * (3.0 * mt * t * t) + end * (t * t * t);
            if (i > 0)
                total += std::hypot(pt.x() - samples.back().x(), pt.y() - samples.back().y());
            samples.append(pt);
            distances.append(total);
        }
    } else {
        const QList<QPointF>& vertices = item.points;
        if (vertices.size() < 2)
            return path;
        start = vertices.first();
        end = vertices.last();
        samples.reserve(vertices.size());
        distances.reserve(vertices.size());
        qreal total = 0;
        samples.append(vertices[0]);
        distances.append(0);
        for (qsizetype i = 1; i < vertices.size(); ++i) {
            const QPointF step = vertices[i] - samples.back();
            const qreal span = std::hypot(step.x(), step.y());
            if (span <= 0)
                continue;
            total += span;
            samples.append(vertices[i]);
            distances.append(total);
            tangent = step;
        }
    }

    if (samples.size() < 2)
        return path;
    const qreal length = distances.back();
    const qreal magnitude = std::hypot(tangent.x(), tangent.y());
    if (length <= 0 || magnitude <= 0)
        return path;
    const QPointF unit = tangent / magnitude;
    const QPointF normal(-unit.y(), unit.x());
    const qreal head = std::min(headTarget, length);
    const qreal wingHalf = 0.48 * head;
    const qreal neckBack = 0.68 * head;
    const qreal neckHalf = std::min(wingHalf * 0.45, std::max(0.55 * w, 0.16 * head));
    const QPointF wingBase = end - unit * head;
    const QPointF neck = end - unit * neckBack;
    QPolygonF dart {end, wingBase + normal * wingHalf, neck, wingBase - normal * wingHalf};
    orient(dart);
    path.addPolygon(dart);
    path.closeSubpath();

    if (length > neckBack) {
        const qreal neckLen = std::max<qreal>(1.0, length - neckBack);
        const qreal shaftEnd = length - 0.55 * head;
        QList<QPointF> pts;
        QList<qreal> dists;
        pts.reserve(samples.size() + 1);
        dists.reserve(samples.size() + 1);
        pts.append(samples[0]);
        dists.append(0);
        for (qsizetype i = 1; i < samples.size(); ++i) {
            if (distances[i] <= shaftEnd) {
                pts.append(samples[i]);
                dists.append(distances[i]);
            } else {
                const qreal seg = distances[i] - distances[i - 1];
                if (seg > 0 && shaftEnd > distances[i - 1]) {
                    const qreal frac = (shaftEnd - distances[i - 1]) / seg;
                    pts.append(samples[i - 1] + (samples[i] - samples[i - 1]) * frac);
                    dists.append(shaftEnd);
                }
                break;
            }
        }
        if (pts.size() >= 2) {
            QList<QPointF> left;
            QList<QPointF> right;
            left.reserve(pts.size());
            right.reserve(pts.size());
            const auto segNormal = [](QPointF a, QPointF b) -> QPointF {
                const QPointF d = b - a;
                const qreal len = std::hypot(d.x(), d.y());
                return len > 0 ? QPointF(-d.y() / len, d.x() / len) : QPointF();
            };
            for (qsizetype i = 1; i < pts.size(); ++i) {
                const qreal r = neckHalf * std::min<qreal>(1.0, dists[i] / neckLen);
                QPointF offset;
                if (curve || spline) {
                    const QPointF d = (i + 1 < pts.size() ? pts[i + 1] : pts[i]) - pts[i - 1];
                    const qreal len = std::hypot(d.x(), d.y());
                    const QPointF n = len > 0 ? QPointF(-d.y() / len, d.x() / len) : normal;
                    offset = n * r;
                } else {
                    const QPointF nIn = segNormal(pts[i - 1], pts[i]);
                    if (i + 1 < pts.size()) {
                        const QPointF nOut = segNormal(pts[i], pts[i + 1]);
                        const QPointF bis = nIn + nOut;
                        const qreal bLen = std::hypot(bis.x(), bis.y());
                        if (bLen > 1e-4) {
                            const QPointF bUnit = bis / bLen;
                            const qreal denom = std::max<qreal>(0.5, bUnit.x() * nIn.x() + bUnit.y() * nIn.y());
                            offset = bUnit * (r / denom);
                        } else {
                            offset = nIn * r;
                        }
                    } else {
                        offset = nIn * r;
                    }
                }
                left.append(pts[i] + offset);
                right.append(pts[i] - offset);
            }
            QPolygonF shaftPoly;
            shaftPoly.reserve(1 + left.size() + right.size());
            shaftPoly.append(pts[0]);
            for (const QPointF& p : left)
                shaftPoly.append(p);
            for (qsizetype i = right.size() - 1; i >= 0; --i)
                shaftPoly.append(right[i]);
            orient(shaftPoly);
            QPainterPath shaftPath;
            shaftPath.setFillRule(Qt::WindingFill);
            shaftPath.addPolygon(shaftPoly);
            shaftPath.closeSubpath();
            path = path.united(shaftPath);
        }
    }
    return item.style.hollowArrow ? outlineArrow(path, w) : path;
}

QPainterPath buildArrowPath(const Item& item, qreal dpr)
{
    if (item.style.taperedArrow)
        return buildTaperedArrowPath(item, dpr);
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    const bool curve = item.style.lineMode == LineMode::Bezier && item.points.size() == 4;
    const bool spline = item.style.lineMode == LineMode::Spline && item.points.size() > 2;
    const bool bent = isPolylineArrow(item);
    const bool dashed = item.style.lineStyle != LineStyle::Solid;
    if (!curve && !spline && !bent && !dashed) {
        const ArrowShape shape = arrowShape(item, dpr);
        for (const QPolygonF& part : {shape.head, shape.back, shape.shaft}) {
            if (!part.isEmpty()) {
                path.addPolygon(part);
                path.closeSubpath();
            }
        }
        return item.style.hollowArrow ? outlineArrow(path, item.style.width) : path;
    }
    const QPainterPath centre = linePath(item);
    const qreal length = centre.length();
    if (length <= 0)
        return path;
    const std::optional<LineEnds> ends = lineEnds(item);
    if (!ends)
        return path;
    const bool twoHeads = item.style.doubleArrow;
    const qreal head = std::min(arrowHeadLength(item.style.width, dpr), twoHeads ? length / 2 : length);
    const auto tipAt = [head](QPointF at, QPointF pointing) {
        const QPointF normal(-pointing.y(), pointing.x());
        const QPointF root = at - pointing * head;
        return QPolygonF {at, root + normal * (head * 0.45), root - normal * (head * 0.45)};
    };
    QList<QPolygonF> tips {tipAt(ends->end, ends->arriving)};
    if (twoHeads)
        tips.append(tipAt(ends->start, -ends->leaving));
    for (const QPolygonF& tip : std::as_const(tips)) {
        path.addPolygon(tip);
        path.closeSubpath();
    }
    QPainterPath shaft;
    const auto stroked = [&shaft, &item](qreal width, bool useDash) {
        QPainterPathStroker stroker;
        stroker.setWidth(width);
        stroker.setCapStyle(Qt::RoundCap);
        stroker.setJoinStyle(Qt::RoundJoin);
        if (useDash)
            applyLineStyle(stroker, item.style.lineStyle);
        return stroker.createStroke(shaft);
    };
    if (length > (twoHeads ? 2 * head : head)) { // the shaft ends inside the head, and starts inside the other
        shaft = upTo(centre, length - head * 0.55);
        if (twoHeads)
            shaft = upTo(shaft.toReversed(), shaft.length() - head * 0.55).toReversed();
        path = path.united(stroked(std::max(1, item.style.width), true));
    }
    if (!item.style.hollowArrow)
        return path;
    // Hollow: the arrow less its inside, the part farther than the outline's
    // width from its edge: the head shrunk about the centre of its inscribed
    // circle and (for solid shafts) the shaft stroked thinner.
    const qreal ring = outlineWidth(item.style.width);
    QPainterPath inside;
    inside.setFillRule(Qt::WindingFill);
    for (const QPolygonF& tip : std::as_const(tips)) {
        if (const QPolygonF in = insetTriangle(tip, ring); !in.isEmpty()) {
            inside.addPolygon(in);
            inside.closeSubpath();
        }
    }
    if (!dashed && !shaft.isEmpty() && item.style.width - 2 * ring > 0)
        inside = inside.united(stroked(item.style.width - 2 * ring, false));
    return inside.isEmpty() ? path : path.subtracted(inside);
}

// arrowPath()'s memory. A curved or hollow arrow takes boolean path operations
// (0.2 ms a curve, several ms a hollow curve) and every frame asks for the
// bounds of every item, every hover for its hit test: each shape is worked out
// once. Kept relative to the pixel of the first point, as the recipe draws it,
// so an arrow moved by whole pixels is the same entry. Two generations: a
// drag makes a shape a mouse move, so a full generation becomes the old one,
// and an entry asked for again moves back; what nothing asks for goes with it.
struct ArrowMemo {
    struct Entry {
        QList<QPointF> points; // relative to the anchor
        int width = 0;
        bool hollow = false;
        bool tapered = false;
        bool twoHeads = false;
        LineMode mode = LineMode::Straight;
        LineStyle lineStyle = LineStyle::Solid;
        qreal dpr = 0;
        QPainterPath path;
        QList<QPolygonF> outline; // the path flattened, for hit tests; made when first asked
        bool outlined = false;
    };
    static constexpr qsizetype kGeneration = 128;
    QHash<size_t, Entry> current;
    QHash<size_t, Entry> previous;
    qint64 built = 0;
};
thread_local ArrowMemo t_arrows;

bool sameStyle(const ArrowMemo::Entry& e, const Item& local, qreal dpr)
{
    if (e.width != local.style.width || e.hollow != local.style.hollowArrow || e.tapered != local.style.taperedArrow
        || e.twoHeads != local.style.doubleArrow || e.mode != local.style.lineMode
        || e.lineStyle != local.style.lineStyle || e.dpr != dpr
        || e.points.size() != local.points.size())
        return false;
    for (qsizetype i = 0; i < e.points.size(); ++i) {
        if (!same(e.points[i], local.points[i]))
            return false;
    }
    return true;
}

// The memo's entry for the arrow, relative to `anchor` (the pixel of its first point).
ArrowMemo::Entry& arrowEntry(const Item& item, qreal dpr, QPoint& anchor)
{
    anchor = item.points.isEmpty() ? QPoint() : pixelAt(item.points[0]);
    Item local = item;
    for (QPointF& p : local.points)
        p -= QPointF(anchor);
    size_t h = qHashMulti(0, local.style.width, local.style.hollowArrow, local.style.taperedArrow, local.style.doubleArrow,
        int(local.style.lineMode), int(local.style.lineStyle), dpr);
    for (const QPointF& p : std::as_const(local.points))
        h = qHashMulti(h, p.x(), p.y());
    ArrowMemo& memo = t_arrows;
    if (const auto it = memo.current.find(h); it != memo.current.end() && sameStyle(*it, local, dpr))
        return *it;
    ArrowMemo::Entry entry;
    if (const auto it = memo.previous.find(h); it != memo.previous.end() && sameStyle(*it, local, dpr)) {
        entry = std::move(*it);
        memo.previous.erase(it);
    } else {
        entry.points = local.points;
        entry.width = local.style.width;
        entry.hollow = local.style.hollowArrow;
        entry.tapered = local.style.taperedArrow;
        entry.twoHeads = local.style.doubleArrow;
        entry.mode = local.style.lineMode;
        entry.lineStyle = local.style.lineStyle;
        entry.dpr = dpr;
        entry.path = buildArrowPath(local, dpr);
        ++memo.built;
    }
    if (memo.current.size() >= ArrowMemo::kGeneration) {
        memo.previous = std::move(memo.current);
        memo.current.clear();
    }
    return *memo.current.insert(h, std::move(entry));
}

} // namespace

QPainterPath arrowPath(const Item& item, qreal dpr)
{
    QPoint anchor;
    const ArrowMemo::Entry& entry = arrowEntry(item, dpr, anchor);
    return anchor.isNull() ? entry.path : entry.path.translated(QPointF(anchor));
}

qint64 arrowShapesBuilt()
{
    return t_arrows.built;
}

bool nearArrowPath(const Item& item, qreal dpr, QPointF q, qreal tolerance)
{
    QPoint anchor;
    ArrowMemo::Entry& entry = arrowEntry(item, dpr, anchor);
    const QPointF local = q - QPointF(anchor);
    if (!entry.path.controlPointRect().adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(local))
        return false;
    if (entry.path.contains(local))
        return true;
    if (tolerance <= 0)
        return false;
    if (!entry.outlined) {
        entry.outline = entry.path.toSubpathPolygons();
        entry.outlined = true;
    }
    for (const QPolygonF& polygon : std::as_const(entry.outline)) {
        QList<QPointF> ring(polygon.cbegin(), polygon.cend());
        if (!ring.isEmpty())
            ring.append(ring.first());
        if (distanceToPolyline(local, ring) <= tolerance)
            return true;
    }
    return false;
}

QPainterPath strokeCentreline(const QList<QPointF>& points)
{
    QPainterPath path;
    if (points.isEmpty())
        return path;
    path.moveTo(points[0]);
    if (points.size() == 2) {
        path.lineTo(points[1]);
        return path;
    }
    for (qsizetype i = 1; i + 1 < points.size(); ++i)
        path.quadTo(points[i], (points[i] + points[i + 1]) / 2);
    if (points.size() > 1)
        path.lineTo(points.last());
    return path;
}

StrokeSampler::StrokeSampler(QPointF start, qreal radius, qreal spacing)
    : m_filtered(start)
    , m_radius(std::max<qreal>(0, radius))
    , m_spacing(std::max<qreal>(0.01, spacing))
    , m_untilNext(m_spacing)
{
}

void StrokeSampler::append(QList<QPointF>& points, QPointF tip)
{
    if (points.isEmpty()) {
        points.append(tip);
        m_filtered = tip;
        m_untilNext = m_spacing;
        m_tail = 0;
        return;
    }
    if (same(points.last(), tip))
        return;
    // Subpixel filter state advances on EVERY event, even when no new
    // control is emitted. Selecting raw events by distance alone aliases
    // their noise, and rounding each update reintroduces a staircase.
    Q_ASSERT(points.size() > m_tail);
    for (int i = 0; i < m_tail; ++i)
        points.removeLast();
    m_tail = 0;
    const QPointF delta = tip - m_filtered;
    const qreal distance = std::hypot(delta.x(), delta.y());
    if (distance > m_radius) {
        const QPointF next = tip - delta * (m_radius / distance);
        const QPointF step = next - m_filtered;
        qreal length = std::hypot(step.x(), step.y());
        if (length > 0) {
            const QPointF direction = step / length;
            QPointF cursor = m_filtered;
            while (length >= m_untilNext) {
                cursor += direction * m_untilNext;
                points.append(cursor);
                length -= m_untilNext;
                m_untilNext = m_spacing;
            }
            m_untilNext -= length;
        }
        m_filtered = next;
    }
    for (const QPointF p : {m_filtered, tip}) {
        if (!same(points.last(), p)) {
            points.append(p);
            ++m_tail;
        }
    }
}

QList<QPointF> simplifyStroke(const QList<QPointF>& points, qreal tolerance)
{
    const qsizetype n = points.size();
    if (n < 3)
        return points;
    std::vector<bool> keep(std::size_t(n), false);
    keep.front() = true;
    keep.back() = true;
    // A stack instead of recursion: a long stroke has thousands of points.
    std::vector<std::pair<qsizetype, qsizetype>> spans{{0, n - 1}};
    while (!spans.empty()) {
        const auto [a, b] = spans.back();
        spans.pop_back();
        qreal worst = -1;
        qsizetype at = -1;
        for (qsizetype i = a + 1; i < b; ++i) {
            const qreal d = distanceToSegment(points[i], points[a], points[b]);
            if (d > worst) {
                worst = d;
                at = i;
            }
        }
        if (at >= 0 && worst > tolerance) {
            keep[std::size_t(at)] = true;
            spans.emplace_back(a, at);
            spans.emplace_back(at, b);
        }
    }
    QList<QPointF> out;
    for (qsizetype i = 0; i < n; ++i) {
        if (keep[std::size_t(i)])
            out.append(points[i]);
    }
    return out;
}

QFont annotationFont(int pixelSize, bool bold)
{
    // The name is the system's UI font of Chinese Windows, there on every
    // Windows 10 and 11; Qt falls back to another one if it is missing. The
    // bundled UI font (Alibaba PuHuiTi) is not used: a project must draw the
    // same in a unit test and on another computer, without WinShun's files.
    QFont font(u"Microsoft YaHei UI"_s);
    font.setPixelSize(std::max(1, pixelSize));
    font.setWeight(bold ? QFont::Bold : QFont::Normal);
    font.setStyleStrategy(QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
    // As the UI (main.cpp): full hinting would also move glyphs sideways.
    font.setHintingPreference(QFont::PreferVerticalHinting);
    return font;
}

TextLayout layoutText(const QString& text, int pixelSize, bool bold)
{
    TextLayout out;
    TextMetrics& m = out.metrics;
    const QFont font = annotationFont(pixelSize, bold);
    const QFontMetricsF metrics(font);
    m.ascent = qCeil(metrics.ascent());
    const int descent = qCeil(metrics.descent());
    m.pitch = std::max(1, qRound(metrics.lineSpacing()));
    m.capHeight = metrics.capHeight();
    const QStringList lines = text.split(u'\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        QString line = lines[i];
        line.remove(u'\r');
        if (line.isEmpty())
            continue;
        QTextLayout layout(line, font);
        QTextOption option;
        option.setWrapMode(QTextOption::NoWrap);
        layout.setTextOption(option);
        layout.beginLayout();
        QTextLine textLine = layout.createLine();
        if (textLine.isValid()) {
            textLine.setLineWidth(1e6);
            textLine.setPosition(QPointF(0, 0));
        }
        layout.endLayout();
        if (!textLine.isValid())
            continue;
        m.width = std::max({m.width, textLine.naturalTextWidth(), textLine.horizontalAdvance()});
        // QTextLayout puts the baseline at the line's own ascent, which a
        // fallback font (emoji) can make taller; every line's baseline is
        // put on a whole pixel instead. Glyph positions stay multiples of
        // 1/64 px, which the raster engine takes exactly, so a text moved by
        // whole pixels draws exactly the same pixels moved.
        const qreal shift = (m.ascent + qreal(i) * m.pitch) - textLine.ascent();
        const QList<QGlyphRun> runs = layout.glyphRuns();
        for (QGlyphRun run : runs) {
            QList<QPointF> positions = run.positions();
            const QList<quint32> glyphs = run.glyphIndexes();
            const QRawFont raw = run.rawFont();
            for (qsizetype j = 0; j < positions.size(); ++j) {
                positions[j] = QPointF(snap64(positions[j].x()), snap64(positions[j].y() + shift));
                if (j < glyphs.size())
                    m.ink |= raw.boundingRect(glyphs[j]).translated(positions[j]);
            }
            run.setPositions(positions);
            out.runs.append(run);
        }
    }
    m.size = QSize(qCeil(m.width), m.ascent + descent + int(lines.size() - 1) * m.pitch);
    return out;
}

TextMetrics textMetrics(const QString& text, int pixelSize, bool bold)
{
    QString key = QString::number(pixelSize);
    key += bold ? u'b' : u'n';
    key += text;
    MetricsMemo& memo = t_memo;
    const auto found = memo.index.constFind(key);
    if (found != memo.index.constEnd()) {
        memo.order.splice(memo.order.begin(), memo.order, *found);
        return memo.order.front().second;
    }
    const TextMetrics m = layoutText(text, pixelSize, bold).metrics;
    memo.order.emplace_front(key, m);
    memo.index.insert(key, memo.order.begin());
    if (memo.order.size() > MetricsMemo::kSize) {
        memo.index.remove(memo.order.back().first);
        memo.order.pop_back();
    }
    return m;
}

void clearTextMetrics()
{
    t_memo.order.clear();
    t_memo.index.clear();
    // The shapes kept for hit tests and bounds go with the session too.
    t_arrows.current.clear();
    t_arrows.previous.clear();
    t_coverage = {};
}

QRgb inkOn(QRgb fill)
{
    return brightness(fill) >= kLight ? qRgb(0x21, 0x21, 0x21) : qRgb(0xFF, 0xFF, 0xFF);
}

QRgb numberOutlineColor()
{
    return qRgba(0x21, 0x21, 0x21, 77);
}

int textStrokeWidth(const Item& item)
{
    if (item.kind != Kind::Text || item.style.boxed)
        return 0;
    return std::clamp(item.style.textStroke, 0, kMaxTextStroke);
}

QRgb textStrokeColorOf(const Item& item)
{
    if (item.style.textStrokeColor != 0)
        return item.style.textStrokeColor | 0xff000000u;
    return inkOn(item.style.color);
}

TextGeometry textGeometry(const Item& item)
{
    TextGeometry g;
    if (item.points.isEmpty())
        return g;
    const int f = std::max(1, item.style.fontPx);
    const TextMetrics m = textMetrics(item.text, f, item.style.bold);
    const QPoint topLeft = pixelAt(item.points[0]);
    g.content = QRect(topLeft, m.size);
    g.box = g.content;
    if (item.style.boxed) {
        const int pad = qRound(0.3 * f);
        g.box = g.content.adjusted(-pad, -pad, pad, pad);
        g.radius = 0.25 * f;
    }
    g.ink = m.ink.translated(QPointF(topLeft));
    if (const int stroke = textStrokeWidth(item); stroke > 0 && !g.ink.isEmpty())
        g.ink.adjust(-stroke, -stroke, stroke, stroke);
    return g;
}

QRgb numberWordsColor(const Item& item)
{
    return brightness(item.style.color) >= kWhitish ? qRgb(0x21, 0x21, 0x21) : item.style.color | 0xff000000u;
}

bool isTiled(const Item& item)
{
    return item.kind == Kind::Text && item.style.tiled;
}

QPointF TileGrid::turned(QPointF p) const
{
    const qreal a = qDegreesToRadians(angle);
    const QPointF d = p - QPointF(centre);
    return {d.x() * std::cos(a) - d.y() * std::sin(a), d.x() * std::sin(a) + d.y() * std::cos(a)};
}

int TileGrid::rowAt(qreal across) const
{
    return qRound(across / stepY);
}

int TileGrid::columnAt(qreal along, int row) const
{
    return qRound(along / stepX - (row % 2 != 0 ? 0.5 : 0.0));
}

QPoint TileGrid::at(int column, int row) const
{
    const qreal a = qDegreesToRadians(angle);
    const qreal along = (column + (row % 2 != 0 ? 0.5 : 0.0)) * stepX;
    const qreal across = row * stepY;
    return centre + QPoint(qFloor(along * std::cos(a) + across * std::sin(a) + 0.5), qFloor(across * std::cos(a) - along * std::sin(a) + 0.5));
}

QPoint TileGrid::copyAt(QPointF p) const
{
    const QPointF t = turned(p);
    const int row = rowAt(t.y());
    return at(columnAt(t.x(), row), row);
}

QList<QPoint> TileGrid::copiesIn(const QRectF& area) const
{
    // The rows and columns the turned area reaches, one more all round for the rounding.
    const QPointF corners[] = {turned(area.topLeft()), turned(area.topRight()), turned(area.bottomLeft()), turned(area.bottomRight())};
    const auto [left, right] = std::minmax({corners[0].x(), corners[1].x(), corners[2].x(), corners[3].x()});
    const auto [top, bottom] = std::minmax({corners[0].y(), corners[1].y(), corners[2].y(), corners[3].y()});
    QList<QPoint> list;
    for (int row = rowAt(top) - 1; row <= rowAt(bottom) + 1; ++row) {
        for (int column = columnAt(left, row) - 1; column <= columnAt(right, row) + 1; ++column) {
            const QPoint middle = at(column, row);
            if (area.contains(QPointF(middle)))
                list.append(middle);
        }
    }
    return list;
}

bool TileGrid::onWords(QPointF p, qreal tolerance) const
{
    const QPointF t = turned(p);
    const int row = rowAt(t.y());
    const int column = columnAt(t.x(), row);
    const qreal along = t.x() - (column + (row % 2 != 0 ? 0.5 : 0.0)) * stepX;
    const qreal across = t.y() - row * stepY;
    return std::abs(along) <= word.width() / 2.0 + tolerance && std::abs(across) <= word.height() / 2.0 + tolerance;
}

QRectF TileGrid::frame(QPoint middle) const
{
    const qreal a = qDegreesToRadians(angle);
    const qreal c = std::abs(std::cos(a));
    const qreal s = std::abs(std::sin(a));
    const qreal w = word.width() * c + word.height() * s;
    const qreal h = word.width() * s + word.height() * c;
    return QRectF(QRectF(middle.x() - w / 2, middle.y() - h / 2, w, h).toAlignedRect());
}

TileGrid tileGrid(const Item& item)
{
    TileGrid g;
    if (item.points.isEmpty())
        return g;
    g.word = textMetrics(item.text, std::max(1, item.style.fontPx), item.style.bold).size;
    g.centre = pixelAt(item.points[0]) + QPoint(g.word.width() / 2, g.word.height() / 2);
    g.angle = std::clamp(item.style.tileAngle, -90, 90);
    // Never closer than this, whatever a file says: millions of dots would take minutes.
    constexpr qreal kLeast = 8;
    g.stepX = std::max(kLeast, qreal(g.word.width()) + std::max(0, item.style.tileGap));
    g.stepY = std::max(kLeast, qreal(g.word.height()) + std::max(0, item.style.tileGap));
    return g;
}

NumberGeometry numberGeometry(const Item& item, int number, qreal dpr, NumberFormat format)
{
    NumberGeometry g;
    if (item.points.isEmpty())
        return g;
    const int f = std::max(1, item.style.fontPx);
    // Odd sizes around a pixel centre put the disc's box on pixel edges.
    int d = qRound(1.5 * f);
    if (d % 2 == 0)
        ++d;
    g.label = formatNumber(number, format);
    const TextMetrics m = textMetrics(g.label, f, true);
    int width = d;
    if (g.label.size() > 1) {
        width = std::max(d, qCeil(m.width + 0.6 * d));
        if (width % 2 == 0)
            ++width;
    }
    const QPointF c = pixelCentre(item.points[0]);
    g.disc = QRectF(c.x() - width / 2.0, c.y() - d / 2.0, width, d);
    // Digits stand on the baseline and are about the capitals' height.
    const int x = qFloor(c.x() - m.width / 2 + 0.5);
    const int baseline = qFloor(c.y() + m.capHeight / 2 + 0.5);
    g.origin = QPoint(x, baseline - m.ascent);
    g.ink = m.ink.translated(QPointF(g.origin));
    if (format == NumberFormat::Circled)
        g.ring = std::max(2.0, std::round(f / 9.0)); // a hollow disc: no dark outline needed, the digits carry the colour
    else if (brightness(item.style.color) >= kWhitish)
        g.outline = std::max(1, qRound(dpr));
    // The words: to the right, their first baseline on the digits'. Not where
    // its arrow goes off that way (within about 35° of level): above the disc
    // then, or below it when the arrow goes up.
    const TextMetrics words = textMetrics(item.text, f, false);
    const int gap = std::max(3, qRound(0.35 * f));
    g.wordsOrigin = QPoint(qCeil(g.disc.right()) + gap, baseline - words.ascent);
    if (item.points.size() > 1) {
        const QPointF way = item.points[1] - c;
        if (way.x() > g.disc.width() / 2 && std::abs(way.y()) < 0.7 * way.x()) {
            g.wordsOrigin = QPoint(qFloor(g.disc.left()),
                way.y() >= 0 ? qFloor(g.disc.top()) - gap - words.size.height() : qCeil(g.disc.bottom()) + gap);
        }
    }
    if (!item.text.trimmed().isEmpty()) {
        g.wordsBox = QRect(g.wordsOrigin, words.size);
        g.wordsInk = words.ink.translated(QPointF(g.wordsOrigin));
    }
    return g;
}

std::optional<Item> numberLeader(const Item& item, const NumberGeometry& g)
{
    if (item.kind != Kind::Number || item.points.size() < 2 || g.disc.isEmpty() || g.disc.contains(item.points[1]))
        return std::nullopt;
    const QPointF centre = g.disc.center();
    const QPointF way = item.points[1] - centre;
    const qreal length = std::hypot(way.x(), way.y());
    if (length < 1)
        return std::nullopt;
    // From the disc's edge on the way there (the disc is a pill: an ellipse
    // is near enough), a pixel inside it so that no gap shows; a ring is not
    // crossed by it.
    const qreal a = g.disc.width() / 2;
    const qreal b = g.disc.height() / 2;
    const QPointF unit = way / length;
    const qreal edge = 1 / std::sqrt(unit.x() * unit.x() / (a * a) + unit.y() * unit.y() / (b * b));
    Item leader;
    leader.kind = Kind::Arrow;
    leader.style.color = item.style.color;
    leader.style.width = std::clamp(qRound(item.style.fontPx * 0.22), 2, 16);
    leader.points = {centre + unit * std::max(0.0, edge - 1), item.points[1]};
    // Shorter than twice its width it is a blob on the disc's edge, not an
    // arrow: a click that moved a little puts down a number alone.
    if (length < edge + 2 * leader.style.width)
        return std::nullopt;
    return leader;
}

// Past any picture's edges on all sides; whole numbers a QRect holds.
constexpr QRectF kEverywhere(-1048576, -1048576, 2097152, 2097152);

QRectF bounds(const Item& item, qreal dpr, int number, NumberFormat format)
{
    const int w = std::max(1, item.style.width);
    switch (item.kind) {
    case Kind::Rect:
    case Kind::Ellipse:
    case Kind::Redact:
    case Kind::Spotlight:
        return QRectF(itemBox(item));
    case Kind::Arrow: {
        const QRectF r = arrowPath(item, dpr).boundingRect();
        return r.isNull() ? QRectF() : r.adjusted(-1, -1, 1, 1);
    }
    case Kind::Line:
    case Kind::Pen:
    case Kind::Marker: {
        if (item.kind == Kind::Marker && item.style.markerMode == MarkerMode::Rectangle)
            return QRectF(itemBox(item));
        const QList<QPointF> points = alignedPoints(item);
        if (points.isEmpty())
            return {};
        if (item.kind == Kind::Line && (points.size() < 2 || same(points[0], points[1])))
            return {}; // a line of no length draws nothing
        // Round caps and joins reach half the width past the points; the
        // smoothed curve stays inside the polyline's hull.
        const qreal m = w / 2.0 + 1;
        QRectF area = item.kind == Kind::Line ? linePath(item).boundingRect() : QPolygonF(points).boundingRect();
        for (const QLineF& bar : endBars(item, dpr))
            area |= QRectF(bar.p1(), bar.p2()).normalized();
        return area.adjusted(-m, -m, m, m);
    }
    case Kind::Text: {
        if (item.points.isEmpty() || item.text.isEmpty())
            return {};
        if (isTiled(item))
            return kEverywhere;
        const TextGeometry g = textGeometry(item);
        QRectF r = QRectF(g.box) | QRectF(g.content);
        if (!g.ink.isEmpty())
            r |= g.ink.adjusted(-2, -2, 2, 2);
        return r.adjusted(-1, -1, 1, 1);
    }
    case Kind::Number: {
        if (item.points.isEmpty())
            return {};
        const NumberGeometry g = numberGeometry(item, number, dpr, format);
        QRectF r = g.disc;
        if (const std::optional<Item> leader = numberLeader(item, g))
            r |= arrowPath(*leader, dpr).boundingRect();
        if (!g.ink.isEmpty())
            r |= g.ink.adjusted(-2, -2, 2, 2);
        if (!g.wordsBox.isEmpty()) {
            r |= QRectF(g.wordsBox);
            if (!g.wordsInk.isEmpty())
                r |= g.wordsInk.adjusted(-2, -2, 2, 2);
        }
        return r.adjusted(-1, -1, 1, 1);
    }
    }
    return {};
}

QRectF bounds(const Document& doc, const Item& item)
{
    if (isTiled(item) && !item.text.isEmpty())
        return QRectF(QPointF(0, 0), QSizeF(doc.canvas));
    const int number = item.kind == Kind::Number ? numbers(doc).value(item.id, 1) : 1;
    return bounds(item, doc.dpr, number, formatOf(doc, item.series));
}

std::optional<quint32> hitTest(const Document& doc, QPointF p, qreal tolerance)
{
    const QPointF q = pixelCentre(p);
    std::optional<QHash<quint32, int>> shown;
    for (qsizetype i = doc.items.size() - 1; i >= 0; --i) {
        const Item& item = doc.items[i];
        int number = 1;
        if (item.kind == Kind::Number) {
            if (!shown)
                shown = numbers(doc);
            number = shown->value(item.id, 1);
        }
        if (!isTiled(item) && hits(item, q, tolerance, doc.dpr, number, formatOf(doc, item.series)))
            return item.id;
    }
    for (qsizetype i = doc.items.size() - 1; i >= 0; --i) {
        const Item& item = doc.items[i];
        if (isTiled(item) && hits(item, q, tolerance, doc.dpr, 1, NumberFormat::Arabic))
            return item.id;
    }
    return std::nullopt;
}

QList<QPointF> handles(const Item& item)
{
    if (isBoxItem(item)) {
        const QRect box = itemBox(item);
        const qreal x0 = box.x();
        const qreal y0 = box.y();
        const qreal x1 = box.x() + box.width();
        const qreal y1 = box.y() + box.height();
        const qreal xm = (x0 + x1) / 2;
        const qreal ym = (y0 + y1) / 2;
        return {{x0, y0}, {xm, y0}, {x1, y0}, {x1, ym}, {x1, y1}, {xm, y1}, {x0, y1}, {x0, ym}};
    }
    if (isLineItem(item) && item.points.size() >= 2)
        return item.points;
    if (item.kind == Kind::Number && item.points.size() >= 2)
        return {item.points[1]}; // what it points at
    return {};
}

Item reshaped(const Item& item, int handle, QPointF to, bool constrain)
{
    Item out = item;
    const QPoint pixel = pixelAt(to);
    if (isBoxItem(item)) {
        if (handle < int(BoxHandle::TopLeft) || handle > int(BoxHandle::Left))
            return out;
        const QRect box = itemBox(item);
        // The first and last pixel column and row the box covers.
        const int left = box.x();
        const int right = box.x() + std::max(0, box.width() - 1);
        const int top = box.y();
        const int bottom = box.y() + std::max(0, box.height() - 1);
        const auto h = BoxHandle(handle);
        const bool movesLeft = h == BoxHandle::TopLeft || h == BoxHandle::Left || h == BoxHandle::BottomLeft;
        const bool movesRight = h == BoxHandle::TopRight || h == BoxHandle::Right || h == BoxHandle::BottomRight;
        const bool movesTop = h == BoxHandle::TopLeft || h == BoxHandle::Top || h == BoxHandle::TopRight;
        const bool movesBottom = h == BoxHandle::BottomLeft || h == BoxHandle::Bottom || h == BoxHandle::BottomRight;
        const bool movesX = movesLeft || movesRight;
        const bool movesY = movesTop || movesBottom;
        const int anchorX = movesLeft ? right : left;
        const int anchorY = movesTop ? bottom : top;
        int x = pixel.x();
        int y = pixel.y();
        if (constrain && movesX && movesY) {
            const int dx = x - anchorX;
            const int dy = y - anchorY;
            const int side = std::max(std::abs(dx), std::abs(dy));
            const int sx = dx != 0 ? (dx > 0 ? 1 : -1) : (movesRight ? 1 : -1);
            const int sy = dy != 0 ? (dy > 0 ? 1 : -1) : (movesBottom ? 1 : -1);
            x = anchorX + sx * side;
            y = anchorY + sy * side;
        }
        const int x0 = movesX ? std::min(anchorX, x) : left;
        const int x1 = movesX ? std::max(anchorX, x) : right;
        const int y0 = movesY ? std::min(anchorY, y) : top;
        const int y1 = movesY ? std::max(anchorY, y) : bottom;
        out.points = boxPoints(QRect(QPoint(x0, y0), QPoint(x1, y1)));
        return out;
    }
    if (isLineItem(item)) {
        if (item.points.size() < 2 || handle < 0 || handle >= item.points.size())
            return out;
        QPointF p = pixelCentre(to);
        if (constrain)
            p = snapAngle(item.points[handle == 0 ? 1 : handle - 1], p);
        if (isLine(item.kind) && item.style.lineMode == LineMode::Bezier && item.points.size() == 4 && handle < 2)
            out.points[handle + 2] += p - out.points[handle];
        out.points[handle] = p;
        return out;
    }
    if (item.kind == Kind::Number) {
        if (handle == 0 && item.points.size() >= 2)
            out.points[1] = constrain ? snapAngle(item.points[0], pixelCentre(to)) : pixelCentre(to);
        return out;
    }
    if (isStrokeItem(item) && handle == int(LineHandle::End)) {
        const QPointF p = pixelCentre(to);
        if (out.points.isEmpty()) {
            out.points = {p};
        } else if (constrain) {
            out.points = {out.points.first(), snapAngle(out.points.first(), p)};
        } else if (!same(out.points.last(), p)) {
            out.points.append(p);
        }
        return out;
    }
    return out;
}

NumberFormat formatOf(const Document& doc, quint32 series)
{
    for (const Series& s : doc.series) {
        if (s.id == series)
            return s.format;
    }
    return NumberFormat::Arabic;
}

QHash<quint32, int> numbers(const Document& doc)
{
    QList<const Item*> list;
    for (const Item& item : doc.items) {
        if (item.kind == Kind::Number)
            list.append(&item);
    }
    std::stable_sort(list.begin(), list.end(), [](const Item* a, const Item* b) {
        return a->series != b->series ? a->series < b->series : a->seq < b->seq;
    });
    QHash<quint32, int> out;
    out.reserve(list.size());
    int next = 1;
    for (qsizetype i = 0; i < list.size(); ++i) {
        const Item* item = list[i];
        if (i == 0 || item->series != list[i - 1]->series)
            next = startOf(doc, item->series);
        if (item->pinned)
            next = *item->pinned;
        out.insert(item->id, next);
        ++next;
    }
    return out;
}

}
