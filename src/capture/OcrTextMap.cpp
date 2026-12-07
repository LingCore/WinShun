#include "OcrTextMap.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace ws::capture {

namespace {

// Where each character of a line ends and the next begins, 0 to 1 along the
// line: halfway between the middles the reader gave. A character without a
// middle (the reader gave none, the second half of a pair) is spread evenly
// between its neighbours.
QList<double> edgesOf(const RedactLine& line)
{
    const int count = static_cast<int>(line.text.size());
    QList<double> middle(count, -1.0);
    for (const auto& [index, along] : line.chars) {
        if (index >= 0 && index < count && along >= 0)
            middle[index] = std::clamp<double>(along, 0.0, 1.0);
    }
    // Those the reader placed stand left to right; one out of order is not believed.
    double last = 0;
    for (double& m : middle) {
        if (m < 0)
            continue;
        if (m < last)
            m = -1;
        else
            last = m;
    }
    // A pair is one character: both halves end where the pair ends.
    QList<int> starts; // the first unit of each character
    for (int i = 0; i < count; ++i) {
        if (i == 0 || !(line.text[i].isLowSurrogate() && line.text[i - 1].isHighSurrogate()))
            starts.append(i);
    }
    const int characters = static_cast<int>(starts.size());
    QList<double> at(characters); // each character's middle
    for (int c = 0; c < characters; ++c)
        at[c] = middle[starts[c]];
    // Between two that are known, and from the line's ends (half a character
    // out), evenly.
    int known = -1; // the last known one before c
    double knownAt = 0;
    for (int c = 0; c <= characters; ++c) {
        if (c < characters && at[c] < 0)
            continue;
        const double from = known < 0 ? 0.0 : knownAt;
        const double to = c < characters ? at[c] : 1.0;
        const double fromIndex = known < 0 ? -0.5 : known;
        const double toIndex = c < characters ? c : characters - 0.5;
        for (int k = known + 1; k < c; ++k)
            at[k] = from + (to - from) * (k - fromIndex) / (toIndex - fromIndex);
        if (c < characters) {
            known = c;
            knownAt = at[c];
        }
    }
    QList<double> characterEdges(characters + 1);
    characterEdges[0] = 0.0;
    characterEdges[characters] = 1.0;
    for (int c = 1; c < characters; ++c)
        characterEdges[c] = (at[c - 1] + at[c]) / 2;
    QList<double> edges(count + 1);
    for (int c = 0; c < characters; ++c) {
        const int end = c + 1 < characters ? starts[c + 1] : count;
        for (int i = starts[c]; i < end; ++i)
            edges[i] = characterEdges[c]; // inside a pair: no place between its halves
    }
    edges[count] = 1.0;
    return edges;
}

bool blank(QChar c)
{
    return c.isSpace();
}

} // namespace

OcrTextMap::OcrTextMap(const QString& words, const QList<Run>& runs)
    : m_now(words)
    , m_origin(words.size())
{
    std::iota(m_origin.begin(), m_origin.end(), 0);
    int row = 0;
    int breaksSeen = 0; // up to where the line breaks are counted
    for (const Run& run : runs) {
        const int size = static_cast<int>(run.line.text.size());
        const QRectF box = run.line.quad.boundingRect();
        if (size == 0 || run.at < 0 || run.at + size > words.size() || box.width() <= 0 || box.height() <= 0)
            continue;
        if (!m_runs.isEmpty() && run.at < m_runs.last().to)
            continue; // not in the words' order: it has no place
        for (; breaksSeen < run.at; ++breaksSeen) {
            if (words[breaksSeen] == u'\n')
                ++row;
        }
        Placed placed;
        placed.box = box;
        placed.from = run.at;
        placed.to = run.at + size;
        placed.row = row;
        placed.upright = run.line.chars.isEmpty();
        if (!placed.upright)
            placed.edges = edgesOf(run.line);
        if (m_rows.isEmpty() || m_runs.last().row != row)
            m_rows.append({box.top(), box.bottom(), static_cast<int>(m_runs.size()), 0});
        Row& on = m_rows.last();
        on.top = std::min(on.top, box.top());
        on.bottom = std::max(on.bottom, box.bottom());
        ++on.count;
        m_runs.append(std::move(placed));
    }
}

QRectF OcrTextMap::Placed::glyph(int index) const
{
    if (upright)
        return box;
    const int i = index - from;
    double left = edges[i];
    double right = edges[i + 1];
    for (int k = i + 1; right <= left && k + 1 < edges.size(); ++k)
        right = edges[k + 1]; // the first half of a pair: to the pair's end
    for (int k = i; right <= left && k > 0; --k)
        left = edges[k - 1];
    return QRectF(box.left() + left * box.width(), box.top(), (right - left) * box.width(), box.height());
}

int OcrTextMap::runAt(int index) const
{
    const auto it = std::ranges::upper_bound(m_runs, index, {}, &Placed::from);
    if (it == m_runs.begin())
        return -1;
    const auto run = it - 1;
    return index < run->to ? static_cast<int>(run - m_runs.begin()) : -1;
}

void OcrTextMap::edited(const QString& now)
{
    if (now == m_now)
        return;
    const qsizetype before = m_now.size();
    const qsizetype after = now.size();
    qsizetype head = 0;
    while (head < before && head < after && m_now[head] == now[head])
        ++head;
    qsizetype tail = 0;
    while (tail < before - head && tail < after - head && m_now[before - 1 - tail] == now[after - 1 - tail])
        ++tail;
    QList<int> origin;
    origin.reserve(after);
    origin.append(m_origin.first(head));
    // In between: the same characters with other spaces and line breaks keep
    // their places; anything else is new.
    QList<int> between;
    between.reserve(after - head - tail);
    qsizetype i = head;
    qsizetype j = head;
    bool same = true;
    while (same && (i < before - tail || j < after - tail)) {
        if (i < before - tail && j < after - tail && m_now[i] == now[j]) {
            between.append(m_origin[i]);
            ++i;
            ++j;
        } else if (i < before - tail && blank(m_now[i])) {
            ++i;
        } else if (j < after - tail && blank(now[j])) {
            between.append(-1);
            ++j;
        } else {
            same = false;
        }
    }
    if (!same)
        between = QList<int>(after - head - tail, -1);
    origin.append(between);
    origin.append(m_origin.last(tail));
    m_now = now;
    m_origin = std::move(origin);
}

QList<QRectF> OcrTextMap::boxes(int from, int to) const
{
    QList<QRectF> boxes;
    from = std::max(from, 0);
    to = std::min(to, static_cast<int>(m_origin.size()));
    int run = -1; // the run of the box being put together
    int last = -1; // and the last character in it, as read
    QRectF box;
    const auto close = [&] {
        if (run >= 0 && box.width() > 0)
            boxes.append(box);
        run = -1;
        box = {};
    };
    for (int i = from; i < to; ++i) {
        const int read = m_origin[i];
        const int in = read < 0 ? -1 : runAt(read);
        if (in < 0)
            continue; // typed since, or a space between two lines' words
        if (in != run || read != last + 1) { // another line, or words taken out in between
            close();
            run = in;
        }
        last = read;
        box = box.isNull() ? m_runs[in].glyph(read) : box.united(m_runs[in].glyph(read));
    }
    close();
    return boxes;
}

int OcrTextMap::nowBefore(int read) const
{
    const auto it = std::ranges::find_if(m_origin, [read](int origin) { return origin >= read; });
    return static_cast<int>(it - m_origin.begin());
}

int OcrTextMap::nowAfter(int read) const
{
    for (int i = static_cast<int>(m_origin.size()) - 1; i >= 0; --i) {
        if (m_origin[i] >= 0 && m_origin[i] < read)
            return i + 1;
    }
    return 0;
}

int OcrTextMap::positionAt(QPointF point) const
{
    if (m_runs.isEmpty())
        return -1;
    // The line: the one the point is on, else the nearest above or below.
    const Row* row = nullptr;
    double nearest = 0;
    for (const Row& r : m_rows) {
        const double away = point.y() < r.top ? r.top - point.y() : point.y() > r.bottom ? point.y() - r.bottom : 0.0;
        // On two lines at once (they overlap a little): the one whose middle is nearer.
        const double score = away + std::abs(point.y() - (r.top + r.bottom) / 2) * 1e-4;
        if (!row || score < nearest) {
            row = &r;
            nearest = score;
        }
    }
    // On it: the part the point is in, else the nearest one's nearer end.
    const Placed* run = nullptr;
    double beside = 0;
    for (int k = row->first; k < row->first + row->count; ++k) {
        const Placed& p = m_runs[k];
        const double away = point.x() < p.box.left() ? p.box.left() - point.x()
            : point.x() > p.box.right() ? point.x() - p.box.right() : 0.0;
        if (!run || away < beside) {
            run = &p;
            beside = away;
        }
    }
    const int count = run->to - run->from;
    int before = count; // the character the place is before; count: after the last
    if (run->upright) {
        if (point.y() < run->box.center().y())
            before = 0;
    } else {
        const double along = (point.x() - run->box.left()) / run->box.width();
        for (int i = 0; i < count; ++i) {
            if (along < (run->edges[i] + run->edges[i + 1]) / 2) {
                before = i;
                break;
            }
        }
        // Not between the halves of a pair.
        while (before > 0 && before < count && run->edges[before] == run->edges[before - 1] && run->edges[before + 1] > run->edges[before])
            --before;
    }
    return before < count ? nowBefore(run->from + before) : nowAfter(run->to);
}

bool OcrTextMap::textAt(QPointF point, double padding) const
{
    const double pad = std::max(0.0, padding);
    return std::ranges::any_of(m_runs, [&](const Placed& p) { return p.box.adjusted(-pad, -pad, pad, pad).contains(point); });
}

} // namespace ws::capture
