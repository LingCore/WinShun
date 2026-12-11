#include "PictureElements.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QObject>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <numeric>
#include <thread>

namespace ws::capture {

namespace {

// ---- where neighbouring pixels differ -----------------------------------------

// The least one channel must differ by to be an edge. Frozen pictures are
// exact, so this can be low: a code block's grey on white differs by 7.
constexpr int kContrast = 6;
constexpr uchar kLeft = 1; // differs from the pixel on its left: an upright edge on that side
constexpr uchar kTop = 2; // differs from the pixel above: a level edge on that side

bool differs(QRgb a, QRgb b)
{
    if (((a ^ b) & 0x00FFFFFF) == 0)
        return false; // most neighbours are the same
    return std::abs(qRed(a) - qRed(b)) >= kContrast || std::abs(qGreen(a) - qGreen(b)) >= kContrast
        || std::abs(qBlue(a) - qBlue(b)) >= kContrast;
}

struct Edges {
    int width = 0;
    int height = 0;
    std::vector<uchar> flags;

    const uchar* row(int y) const { return flags.data() + static_cast<std::size_t>(y) * width; }
    bool has(int x, int y, uchar flag) const { return x >= 0 && x < width && y >= 0 && y < height && (row(y)[x] & flag); }
};

Edges edgesOf(const QImage& picture, const QRect& area)
{
    Edges e;
    e.width = area.width();
    e.height = area.height();
    e.flags.assign(static_cast<std::size_t>(e.width) * e.height, 0);
    const QRgb* above = nullptr;
    for (int y = 0; y < e.height; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(picture.constScanLine(area.y() + y)) + area.x();
        uchar* out = e.flags.data() + static_cast<std::size_t>(y) * e.width;
        for (int x = 0; x < e.width; ++x) {
            uchar f = 0;
            if (x > 0 && differs(line[x], line[x - 1]))
                f |= kLeft;
            if (above && differs(line[x], above[x]))
                f |= kTop;
            out[x] = f;
        }
        above = line;
    }
    return e;
}

// ---- shapes: edges that hang together -----------------------------------------

// The bounding boxes of the connected edge pixels (8 neighbours), run by run.
// A box is the outline's outer side: a filled rectangle comes out exactly.
std::vector<QRect> connectedBoxes(const Edges& e)
{
    struct Box {
        int parent, left, top, right, bottom; // right and bottom excluded
    };
    struct Run {
        int from, to, box;
    };
    std::vector<Box> boxes;
    std::vector<Run> above, here;
    const auto root = [&boxes](int i) {
        while (boxes[i].parent != i)
            i = boxes[i].parent = boxes[boxes[i].parent].parent;
        return i;
    };
    for (int y = 0; y < e.height; ++y) {
        const uchar* row = e.row(y);
        here.clear();
        std::size_t first = 0; // of the runs above, the first that may still touch
        for (int x = 0; x < e.width;) {
            if (!row[x]) {
                ++x;
                continue;
            }
            const int from = x;
            bool upright = false;
            for (; x < e.width && row[x]; ++x)
                upright |= (row[x] & kLeft) != 0;
            // An upright edge alone ends where it is (it lies on the pixel's
            // left side), a level one takes the pixel's width; the same downwards.
            const int right = row[x - 1] == kLeft ? x - 1 : x;
            const int bottom = upright ? y + 1 : y;
            int mine = -1;
            while (first < above.size() && above[first].to < from)
                ++first;
            for (std::size_t i = first; i < above.size() && above[i].from <= x; ++i) {
                const int other = root(above[i].box);
                if (mine < 0) {
                    mine = other;
                } else if (other != mine) {
                    Box& a = boxes[mine];
                    const Box& b = boxes[other];
                    a.left = std::min(a.left, b.left);
                    a.top = std::min(a.top, b.top);
                    a.right = std::max(a.right, b.right);
                    a.bottom = std::max(a.bottom, b.bottom);
                    boxes[other].parent = mine;
                }
            }
            if (mine < 0) {
                mine = static_cast<int>(boxes.size());
                boxes.push_back({mine, from, y, right, bottom});
            } else {
                Box& a = boxes[mine];
                a.left = std::min(a.left, from);
                a.right = std::max(a.right, right);
                a.bottom = std::max(a.bottom, bottom);
            }
            here.push_back({from, x, mine});
        }
        above.swap(here);
    }
    std::vector<QRect> out;
    for (int i = 0; i < static_cast<int>(boxes.size()); ++i) {
        const Box& b = boxes[i];
        if (b.parent == i && (b.right - b.left > 1 || b.bottom - b.top > 1))
            out.emplace_back(b.left, b.top, std::max(1, b.right - b.left), std::max(1, b.bottom - b.top));
    }
    return out;
}

// Whether edges run along `r`'s four sides, as around a filled or bordered
// box: most of the top and bottom, and enough of the (shorter, often rounded)
// left and right. A letter or an icon's outline does not.
bool isFramed(const Edges& e, const QRect& r)
{
    const auto level = [&](int y) {
        int n = 0;
        for (int x = r.left(); x <= r.right(); ++x)
            n += e.has(x, y, kTop) || e.has(x, y + 1, kTop) || e.has(x, y - 1, kTop);
        return n * 10 >= r.width() * 7;
    };
    const auto upright = [&](int x) {
        int n = 0;
        for (int y = r.top(); y <= r.bottom(); ++y)
            n += e.has(x, y, kLeft) || e.has(x + 1, y, kLeft) || e.has(x - 1, y, kLeft);
        return n * 10 >= r.height() * 4;
    };
    return level(r.top()) && level(r.top() + r.height()) && upright(r.left()) && upright(r.left() + r.width());
}

// ---- text: small shapes in a row, rows under each other -----------------------

class Groups {
public:
    explicit Groups(std::size_t n)
        : m_parent(n)
    {
        std::iota(m_parent.begin(), m_parent.end(), 0);
    }
    int find(int i)
    {
        while (m_parent[i] != i)
            i = m_parent[i] = m_parent[m_parent[i]];
        return i;
    }
    void join(int a, int b) { m_parent[find(a)] = find(b); }

private:
    std::vector<int> m_parent;
};

// The bounds of the items grouped where `together(a, b)`; only pairs within
// `reachX` to the side and `reachY` above or below are asked about. `items`
// get sorted.
template<typename Together>
std::vector<QRect> clusters(std::vector<QRect>& items, int reachX, int reachY, Together together)
{
    std::ranges::sort(items, {}, [](const QRect& r) { return r.top(); });
    Groups groups(items.size());
    std::vector<std::size_t> open; // items above that may still reach
    for (std::size_t i = 0; i < items.size(); ++i) {
        const QRect& r = items[i];
        std::erase_if(open, [&](std::size_t j) { return items[j].bottom() + reachY < r.top(); });
        for (const std::size_t j : open) {
            const QRect& o = items[j];
            if (o.left() - reachX <= r.right() && r.left() - reachX <= o.right() && together(o, r))
                groups.join(static_cast<int>(i), static_cast<int>(j));
        }
        open.push_back(i);
    }
    std::vector<QRect> out;
    std::vector<int> slot(items.size(), -1);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const int g = groups.find(static_cast<int>(i));
        if (slot[g] < 0) {
            slot[g] = static_cast<int>(out.size());
            out.push_back(items[i]);
        } else {
            out[slot[g]] |= items[i];
        }
    }
    return out;
}

// ---- straight edges -----------------------------------------------------------

// Whether a run of edges along a row or column is a line and not a patch of a
// busy picture: on one side of it at least, two pixels off, it is mostly even.
template<typename Edge>
bool standsOut(int from, int to, Edge edgeBeside)
{
    int before = 0, after = 0;
    for (int i = from; i < to; ++i) {
        before += edgeBeside(i, -1);
        after += edgeBeside(i, 1);
    }
    return std::min(before, after) * 4 < to - from;
}

} // namespace

int PictureElements::px(int logical) const
{
    return static_cast<int>(std::lround(logical * m_dpr));
}

PictureElements PictureElements::read(const QImage& picture, const QRect& area, double dpr)
{
    PictureElements found;
    found.m_dpr = dpr > 0 ? dpr : 1;
    found.m_area = area.intersected(picture.rect());
    if (found.m_area.width() < 8 || found.m_area.height() < 8)
        return found;
    const Edges e = edgesOf(picture.depth() == 32 ? picture : picture.convertToFormat(QImage::Format_RGB32), found.m_area);
    const auto px = [&found](int logical) { return found.px(logical); };

    // Shapes, and the small ones (letters, words, bare icons) to make text of.
    std::vector<QRect> ink;
    for (const QRect& r : connectedBoxes(e)) {
        const int w = r.width(), h = r.height();
        if ((h < px(4) && w > px(24)) || (w < px(4) && h > px(24)))
            continue; // a rule: a straight edge below
        if (w >= px(24) && h >= px(18) && isFramed(e, r)) {
            found.m_shapes.push_back(r); // a button, a bubble, an avatar: its own thing
            continue;
        }
        if (h <= px(36) && w <= px(240))
            ink.push_back(r);
        else if (w >= px(16) && h >= px(16))
            found.m_shapes.push_back(r);
    }

    // Letters into lines: level with each other, no more than their height
    // apart (a full-width Chinese comma leaves that much).
    std::vector<QRect> rows = clusters(ink, px(16), 0, [&](const QRect& a, const QRect& b) {
        const int shared = std::min(a.bottom(), b.bottom()) - std::max(a.top(), b.top()) + 1;
        if (shared * 2 < std::min(a.height(), b.height()))
            return false;
        const int gap = std::max(a.left(), b.left()) - std::min(a.right(), b.right()) - 1;
        return gap <= std::clamp(std::max(a.height(), b.height()), px(5), px(16));
    });
    std::erase_if(rows, [&](const QRect& r) { return r.height() < px(6) || r.width() < px(6); });
    // Lines into blocks: close under each other, starting or lying together.
    for (const QRect& block : clusters(rows, 0, px(12), [&](const QRect& a, const QRect& b) {
             const int low = std::min(a.height(), b.height()), high = std::max(a.height(), b.height());
             if (high > low * 2)
                 return false;
             const int gap = std::max(a.top(), b.top()) - std::min(a.bottom(), b.bottom()) - 1;
             if (gap > std::min(high * 3 / 4, px(11)))
                 return false;
             const int shared = std::min(a.right(), b.right()) - std::max(a.left(), b.left()) + 1;
             return shared * 3 >= std::min(a.width(), b.width()) || std::abs(a.left() - b.left()) <= px(4);
         })) {
        if (block.width() >= px(16) && block.height() >= px(10))
            found.m_texts.push_back(block);
    }

    // Straight edges, long enough to be a side of something.
    const int shortestAcross = px(24), shortestDown = px(14);
    const auto addAcross = [&](int y, int from, int to) {
        if (to - from >= shortestAcross
            && standsOut(from, to, [&](int x, int side) { return e.has(x, y + side * 2, kTop); }))
            found.m_across.push_back({y, from, to});
    };
    for (int y = 1; y < e.height; ++y) {
        const uchar* row = e.row(y);
        int from = -1, last = -1;
        for (int x = 0; x < e.width; ++x) {
            if (!(row[x] & kTop))
                continue;
            if (from >= 0 && x - last > 2) {
                addAcross(y, from, last + 1);
                from = -1;
            }
            if (from < 0)
                from = x;
            last = x;
        }
        if (from >= 0)
            addAcross(y, from, last + 1);
    }
    const auto addDown = [&](int x, int from, int to) {
        if (to - from >= shortestDown
            && standsOut(from, to, [&](int y, int side) { return e.has(x + side * 2, y, kLeft); }))
            found.m_down.push_back({x, from, to});
    };
    std::vector<int> from(e.width, -1), last(e.width, -1);
    for (int y = 0; y < e.height; ++y) {
        const uchar* row = e.row(y);
        for (int x = 1; x < e.width; ++x) {
            if (!(row[x] & kLeft))
                continue;
            if (from[x] >= 0 && y - last[x] > 2) {
                addDown(x, from[x], last[x] + 1);
                from[x] = -1;
            }
            if (from[x] < 0)
                from[x] = y;
            last[x] = y;
        }
    }
    for (int x = 1; x < e.width; ++x) {
        if (from[x] >= 0)
            addDown(x, from[x], last[x] + 1);
    }
    // The area's own sides close an area too.
    found.m_across.push_back({0, 0, e.width});
    found.m_across.push_back({e.height, 0, e.width});
    found.m_down.push_back({0, 0, e.height});
    found.m_down.push_back({e.width, 0, e.height});
    std::ranges::stable_sort(found.m_across, {}, &Line::at);
    std::ranges::stable_sort(found.m_down, {}, &Line::at);
    return found;
}

// The areas around `p` with a straight edge on each side: for every pair of
// upright edges left and right of it, the nearest and the farthest level
// edges above and below that span them.
std::vector<QRect> PictureElements::linedAround(QPoint p) const
{
    const int corner = px(12); // a side may stop this short of a rounded corner
    constexpr std::size_t kSides = 48; // upright edges tried each way, nearest first
    std::vector<const Line*> left, right, above, below;
    for (const Line& l : m_down) {
        if (l.from - corner <= p.y() && p.y() < l.to + corner)
            (l.at <= p.x() ? left : right).push_back(&l);
    }
    std::ranges::reverse(left);
    for (const Line& l : m_across) {
        if (l.from - corner <= p.x() && p.x() < l.to + corner)
            (l.at <= p.y() ? above : below).push_back(&l);
    }
    std::ranges::reverse(above);
    left.resize(std::min(left.size(), kSides));
    right.resize(std::min(right.size(), kSides));

    std::vector<QRect> out;
    for (const Line* a : left) {
        for (const Line* b : right) {
            const int x0 = a->at, x1 = b->at;
            if (x1 - x0 < px(24))
                continue;
            const int slackX = std::min(corner, (x1 - x0) / 4);
            const auto spans = [&](const Line* l) { return l->from <= x0 + slackX && l->to >= x1 - slackX; };
            const auto closes = [&](const Line* top, const Line* bottom) {
                const int height = bottom->at - top->at;
                if (height < px(16))
                    return false;
                const int slackY = std::min(corner, height / 4);
                const auto reaches = [&](const Line* side) {
                    return side->from <= top->at + slackY && side->to >= bottom->at - slackY;
                };
                return reaches(a) && reaches(b);
            };
            // Nearest first; a level edge past an upright one's end is no side of it.
            const int highest = std::max(a->from, b->from) - corner;
            const int lowest = std::min(a->to, b->to) + corner;
            const Line* top = nullptr;
            const Line* farTop = nullptr;
            for (const Line* l : above) {
                if (l->at < highest)
                    break;
                if (spans(l)) {
                    if (!top)
                        top = l;
                    farTop = l;
                }
            }
            const Line* bottom = nullptr;
            const Line* farBottom = nullptr;
            for (const Line* l : below) {
                if (l->at > lowest)
                    break;
                if (spans(l)) {
                    if (!bottom)
                        bottom = l;
                    farBottom = l;
                }
            }
            if (top && bottom && closes(top, bottom))
                out.emplace_back(x0, top->at, x1 - x0, bottom->at - top->at);
            if (farTop && farBottom && (farTop != top || farBottom != bottom) && closes(farTop, farBottom))
                out.emplace_back(x0, farTop->at, x1 - x0, farBottom->at - farTop->at);
        }
    }
    return out;
}

namespace {

qint64 areaOf(const QRect& r)
{
    return qint64(r.width()) * r.height();
}

// The same thing seen twice: every side within `slack`.
bool nearly(const QRect& a, const QRect& b, int slack)
{
    return std::abs(a.left() - b.left()) <= slack && std::abs(a.top() - b.top()) <= slack
        && std::abs(a.right() - b.right()) <= slack && std::abs(a.bottom() - b.bottom()) <= slack;
}

bool holds(const QRect& outer, const QRect& inner, int slack)
{
    return outer.adjusted(-slack, -slack, slack, slack).contains(inner);
}

} // namespace

std::vector<QRect> PictureElements::at(QPoint p) const
{
    std::vector<QRect> out;
    if (!m_area.contains(p))
        return out;
    const QPoint q = p - m_area.topLeft();
    const QRect whole(QPoint(0, 0), m_area.size());
    const int slack = px(3);
    const auto worth = [&](const QRect& r) {
        return r.contains(q) && r.width() >= px(16) && r.height() >= px(10) && !nearly(r, whole, slack);
    };

    std::vector<QRect> candidates;
    for (const QRect& r : m_shapes) {
        if (worth(r))
            candidates.push_back(r);
    }
    const std::size_t shapes = candidates.size();
    // A field with a key cap in it, a button with a divider: the part of a
    // control to one side of an edge inside it is nothing.
    const auto slicesControl = [&](const QRect& r) {
        return std::any_of(candidates.begin(), candidates.begin() + shapes, [&](const QRect& box) {
            return box.height() <= px(48) && holds(box, r, slack) && !nearly(box, r, slack)
                && std::abs(box.top() - r.top()) <= slack && std::abs(box.bottom() - r.bottom()) <= slack;
        });
    };
    for (const QRect& r : linedAround(q)) {
        if (worth(r) && !slicesControl(r))
            candidates.push_back(r);
    }
    const std::size_t drawn = candidates.size();
    // Words in a box not much bigger than they are (a button, a bubble, a
    // field) are not a pick of their own: the box is what was meant.
    for (const QRect& t : m_texts) {
        if (!worth(t))
            continue;
        const bool boxed = std::any_of(candidates.begin(), candidates.begin() + drawn, [&](const QRect& box) {
            return holds(box, t, slack) && box.height() <= px(96) && areaOf(box) <= areaOf(t) * 8;
        });
        const bool snug = std::any_of(candidates.begin(), candidates.begin() + drawn, [&](const QRect& box) {
            return holds(box, t, slack) && areaOf(box) <= areaOf(t) * 4;
        });
        if (!boxed && !snug)
            candidates.push_back(t);
    }
    std::ranges::stable_sort(candidates, {}, areaOf);

    for (const QRect& r : candidates) {
        if (!out.empty()) {
            const QRect& inner = out.back();
            if (nearly(r, inner, slack)) {
                out.back() = r; // a border's two sides: the outer one
                continue;
            }
            if (!holds(r, inner, slack) || areaOf(r) * 10 < areaOf(inner) * 11)
                continue; // lies across the pick before, or hardly bigger
        }
        out.push_back(r);
    }
    for (QRect& r : out)
        r.translate(m_area.topLeft());
    return out;
}

std::vector<QRect> withElements(std::vector<QRect> chain, const std::vector<QRect>& elements, double dpr)
{
    if (chain.empty() || elements.empty())
        return chain;
    const QRect smallest = chain.front();
    const auto px = [dpr](int logical) { return static_cast<int>(std::lround(logical * dpr)); };
    if (smallest.height() <= px(48) || (smallest.width() <= px(240) && smallest.height() <= px(96)))
        return chain;
    const int slack = px(5);
    std::vector<QRect> inside;
    for (const QRect& r : elements) {
        const QRect cut = r.intersected(smallest);
        if (!cut.isEmpty() && holds(smallest, r, slack) && !nearly(r, smallest, slack))
            inside.push_back(cut);
    }
    chain.insert(chain.begin(), inside.begin(), inside.end());
    return chain;
}

// ---- in the background --------------------------------------------------------

struct ElementReader::Shared {
    // For the reading threads, behind the mutex.
    std::mutex mutex;
    QPointer<QObject> context;
    // For the context's thread alone.
    struct Entry {
        qint64 picture = 0; // QImage::cacheKey
        QRect area;
        std::shared_ptr<const PictureElements> elements; // null while being read
    };
    std::vector<Entry> entries;
    std::function<void()> ready;
};

ElementReader::ElementReader(QObject* context, std::function<void()> ready)
    : m_shared(std::make_shared<Shared>())
{
    m_shared->context = context;
    m_shared->ready = std::move(ready);
}

ElementReader::~ElementReader()
{
    std::lock_guard lock(m_shared->mutex);
    m_shared->context = nullptr; // a thread still reading posts nothing
    m_shared->ready = nullptr;
}

std::vector<QRect> ElementReader::at(const QImage& picture, const QRect& area, double dpr, QPoint p)
{
    if (picture.isNull() || area.isEmpty())
        return {};
    const qint64 key = picture.cacheKey();
    for (const Shared::Entry& entry : m_shared->entries) {
        if (entry.picture == key && entry.area == area)
            return entry.elements ? entry.elements->at(p) : std::vector<QRect> {};
    }
    m_shared->entries.push_back({key, area, nullptr});
    std::thread([shared = m_shared, picture, area, dpr, key] {
        QElapsedTimer clock;
        clock.start();
        auto elements = std::make_shared<const PictureElements>(PictureElements::read(picture, area, dpr));
        const qint64 ms = clock.elapsed();
        std::lock_guard lock(shared->mutex);
        if (QObject* context = shared->context.data()) {
            QMetaObject::invokeMethod(context, [shared, elements, key, area, ms] {
                for (Shared::Entry& entry : shared->entries) {
                    if (entry.picture != key || entry.area != area)
                        continue;
                    entry.elements = elements;
                    qInfo().noquote() << QStringLiteral("Screen capture: elements read from a %1x%2 area in %3 ms")
                                             .arg(area.width())
                                             .arg(area.height())
                                             .arg(ms);
                    if (shared->ready)
                        shared->ready();
                    return;
                }
            }, Qt::QueuedConnection);
        }
    }).detach();
    return {};
}

void ElementReader::forget()
{
    m_shared->entries.clear();
}

} // namespace ws::capture
