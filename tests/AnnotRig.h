#pragma once

// What tst_annotmodel drives AnnotationModel with: a picture of noise, the
// mouse as CaptureSession routes it, a reader that answers when told to, and
// a screen kept up to date by the model's dirty regions alone.
#include "Annotation.h"
#include "AnnotationFormat.h"
#include "AnnotationModel.h"
#include "AnnotationRender.h"
#include "AnnotationStyles.h"

#include <QImage>
#include <QJsonDocument>
#include <QRegion>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <numbers>
#include <optional>

using namespace ws::capture;
using namespace ws::capture::annot;
using namespace Qt::StringLiterals;

namespace ws::capture::annot {

// QCOMPARE shows a document as its doc.json.
char* toString(const Document& doc)
{
    return qstrdup(QJsonDocument(toJson(doc)).toJson(QJsonDocument::Compact).constData());
}

} // namespace ws::capture::annot

namespace {

constexpr QRgb kMagenta = 0xffff00ffu;

// splitmix64: the same picture with every compiler and library.
QImage noiseImage(QSize size, quint64 seed)
{
    quint64 state = seed;
    QImage image(size, QImage::Format_RGB32);
    for (int y = 0; y < size.height(); ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < size.width(); ++x) {
            quint64 z = (state += 0x9E3779B97F4A7C15ull);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            line[x] = 0xff000000u | QRgb((z ^ (z >> 31)) & 0xffffffu);
        }
    }
    return image;
}

void blit(QImage& target, QPoint at, const QImage& piece)
{
    for (int y = 0; y < piece.height(); ++y)
        std::memcpy(target.scanLine(at.y() + y) + at.x() * 4, piece.constScanLine(y), std::size_t(piece.width()) * 4);
}

struct Diff {
    int count = 0; // -1: the sizes or formats differ
    QPoint first;
    QRgb got = 0;
    QRgb want = 0;
};

// Pixels of `got` within `area` against `want` (whole pictures of one size).
Diff compare(const QImage& got, const QImage& want, QRect area = {})
{
    Diff d;
    if (got.size() != want.size() || got.format() != QImage::Format_RGB32 || want.format() != QImage::Format_RGB32) {
        d.count = -1;
        return d;
    }
    if (area.isNull())
        area = got.rect();
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const QRgb* g = reinterpret_cast<const QRgb*>(got.constScanLine(y));
        const QRgb* w = reinterpret_cast<const QRgb*>(want.constScanLine(y));
        for (int x = area.left(); x <= area.right(); ++x) {
            if (g[x] == w[x])
                continue;
            if (d.count == 0) {
                d.first = QPoint(x, y);
                d.got = g[x];
                d.want = w[x];
            }
            ++d.count;
        }
    }
    return d;
}

QByteArray describe(const Diff& d)
{
    return u"%1 pixels differ, the first at (%2, %3): #%4, not #%5"_s.arg(d.count)
        .arg(d.first.x())
        .arg(d.first.y())
        .arg(d.got, 8, 16, QChar(u'0'))
        .arg(d.want, 8, 16, QChar(u'0'))
        .toUtf8();
}

int toolIndex(Kind kind)
{
    const QList<ToolInfo>& list = tools();
    for (qsizetype i = 0; i < list.size(); ++i) {
        if (list[i].kind == kind)
            return int(i);
    }
    return -1;
}

// As CaptureSession routes a press (3.6): the model's first questions, the
// selection's own handles (none here), then the rest.
void press(AnnotationModel& m, QPoint p, Qt::KeyboardModifiers modifiers = {})
{
    if (!m.pressFirst(p, modifiers))
        m.pressSecond(p, modifiers);
}

void drag(AnnotationModel& m, QPoint from, QPoint to, Qt::KeyboardModifiers modifiers = {}, int steps = 6)
{
    press(m, from, modifiers);
    for (int i = 1; i <= steps; ++i)
        m.move(from + (to - from) * i / steps, modifiers);
    m.release(to);
}

// A drag through `points`, one move each.
void stroke(AnnotationModel& m, const QList<QPoint>& points)
{
    press(m, points.first());
    for (qsizetype i = 1; i < points.size(); ++i)
        m.move(points[i], {});
    m.release(points.last());
}

void click(AnnotationModel& m, QPoint p)
{
    press(m, p);
    m.release(p);
}

QList<QPoint> zigzag(QPoint from, int count, QPoint step, QPoint swing)
{
    QList<QPoint> points;
    for (int i = 0; i < count; ++i)
        points.append(from + step * i + (i % 2 ? swing : QPoint()));
    return points;
}

// A pixel on which `id` is the topmost object, as far from its handles as
// the object allows, so a press there picks it up rather than a handle.
QPoint pointOn(const AnnotationModel& m, quint32 id)
{
    const Document& doc = m.document();
    const Item* item = findItem(doc, id);
    if (!item)
        return QPoint(-1, -1);
    const QRect r = bounds(doc, *item).toAlignedRect() & QRect(QPoint(0, 0), doc.canvas);
    const QList<QPointF> marks = handles(*item);
    QPoint best(-1, -1);
    qreal farthest = -1;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        for (int x = r.left(); x <= r.right(); ++x) {
            if (hitTest(doc, QPointF(x, y), 4 * doc.dpr) != id)
                continue;
            qreal nearest = 1e9;
            for (const QPointF& h : marks)
                nearest = std::min(nearest, std::hypot(h.x() - (x + 0.5), h.y() - (y + 0.5)));
            if (nearest > farthest) {
                farthest = nearest;
                best = QPoint(x, y);
            }
        }
    }
    return best;
}

quint32 selectedId(const AnnotationModel& m)
{
    const QVariantList s = m.selection();
    return s.isEmpty() ? 0 : s[0].toMap().value(u"id"_s).toUInt();
}

const Item* lastOf(const AnnotationModel& m, Kind kind)
{
    const Item* found = nullptr;
    for (const Item& item : m.document().items) {
        if (item.kind == kind)
            found = &item;
    }
    return found;
}

QList<int> shownNumbers(const AnnotationModel& m)
{
    const QHash<quint32, int> n = numbers(m.document());
    QList<int> out;
    for (const Item& item : m.document().items) {
        if (item.kind == Kind::Number)
            out.append(n.value(item.id));
    }
    return out;
}

QList<Kind> kinds(const AnnotationModel& m)
{
    QList<Kind> out;
    for (const Item& item : m.document().items)
        out.append(item.kind);
    return out;
}

qreal degrees(const Item& line)
{
    const QPointF v = line.points[1] - line.points[0];
    return std::atan2(-v.y(), v.x()) * 180 / std::numbers::pi;
}

// A capture: a noise picture, its whole area selected unless told.
// A reader that only records what it was asked, and answers when told to.
struct FakeReader {
    int scans = 0;
    int cancels = 0;
    QImage last;
    QImage frozen;
    QRect region;
    std::function<void(QList<RedactLine>)> answer;
    bool prescan = true;
    SmartHooks hooks()
    {
        SmartHooks h;
        h.scan = [this](const QImage& image, const QRect& rect, double, std::function<void(RedactScan)> done) {
            ++scans;
            frozen = image;
            region = rect;
            last = image.copy(rect);
            answer = [done = std::move(done), gray = last.convertToFormat(QImage::Format_Grayscale8)](QList<RedactLine> lines) {
                done(RedactScan {std::move(lines), gray});
            };
        };
        h.cancel = [this] { ++cancels; };
        h.rules = [] { return RedactRules(); };
        h.prescan = [this] { return prescan; };
        return h;
    }
};

// Three phone numbers on three lines, in the scanned picture's own pixels.
QList<RedactLine> phoneLines()
{
    QList<RedactLine> lines;
    for (int i = 0; i < 3; ++i) {
        RedactLine line;
        line.text = u"13812345678"_s;
        const int top = 20 + 40 * i;
        line.quad = QPolygonF({QPointF(10, top), QPointF(120, top), QPointF(120, top + 20), QPointF(10, top + 20)});
        for (int k = 0; k < 11; ++k)
            line.chars.append({k, float((k + 0.5) / 11)});
        lines.append(line);
    }
    return lines;
}

struct Rig {
    explicit Rig(QSize size = QSize(400, 300), qreal dpr = 1.0, QRect selection = {})
        : base(noiseImage(size, 7))
    {
        model.begin(base, dpr, StyleMemory());
        model.setSelection(selection.isNull() ? QRect(QPoint(0, 0), size) : selection);
    }
    QImage base;
    AnnotationModel model;
};

// The editing window's model: a project's whole picture opened, nothing cropped.
struct EditRig {
    explicit EditRig(QSize size = QSize(400, 300), qreal dpr = 1.0)
        : base(noiseImage(size, 9))
    {
        Project project;
        project.base = base;
        project.doc.canvas = size;
        project.doc.crop = QRect(QPoint(0, 0), size);
        project.doc.dpr = dpr;
        model.begin(project, dpr, StyleMemory());
    }
    QImage base;
    AnnotationModel model;
};

// What the canvas does with changed(): a picture brought up to date only
// where the model says something changed. Checked against the whole picture
// drawn afresh by another compositor, which also catches a cache the model
// forgot to drop.
class Screen {
public:
    explicit Screen(AnnotationModel& model)
        : m_model(model)
    {
        m_connection = QObject::connect(&model, &AnnotationModel::changed, [this](const QRectF& dirty) {
            if (dirty.isEmpty())
                m_all = true;
            else
                m_pending += dirty.toAlignedRect();
        });
    }
    ~Screen() { QObject::disconnect(m_connection); }

    Diff check()
    {
        const QRect canvas(QPoint(0, 0), m_model.base().size());
        const std::optional<quint32> skip = m_model.skipped();
        if (m_all || m_image.isNull()) {
            m_model.compositor().render(m_model.document(), m_model.base(), m_model.sampleBounds(), canvas, &m_image,
                skip);
        } else {
            for (const QRect& r : m_pending) {
                const QRect area = r & canvas;
                if (area.isEmpty())
                    continue;
                QImage piece;
                m_model.compositor().render(m_model.document(), m_model.base(), m_model.sampleBounds(), area, &piece,
                    skip);
                blit(m_image, area.topLeft(), piece);
            }
        }
        m_all = false;
        m_pending = QRegion();
        Compositor fresh;
        QImage whole;
        fresh.render(m_model.document(), m_model.base(), m_model.sampleBounds(), canvas, &whole, skip);
        return compare(m_image, whole);
    }

private:
    AnnotationModel& m_model;
    QMetaObject::Connection m_connection;
    QImage m_image;
    QRegion m_pending;
    bool m_all = true;
};

#define CHECK_SCREEN(screen)                                                                                           \
    do {                                                                                                               \
        const Diff diff_ = (screen).check();                                                                           \
        QVERIFY2(diff_.count == 0, describe(diff_).constData());                                                       \
    } while (false)

} // namespace
