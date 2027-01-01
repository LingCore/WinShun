#include "Elide.h"

#include <QFontMetricsF>
#include <QGuiApplication>

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::elide {

namespace {

// Some fallback fonts draw a separate dotted circle for a combining
// dakuten. Measure and paint the same composed syllable. Only compose
// these pairs: normalizing a whole name could change unrelated symbols.
QString displayKana(const QString& raw, Ranges& ranges)
{
    if (!raw.contains(u'\u3099') && !raw.contains(u'\u309a'))
        return raw;
    QString shown;
    shown.reserve(raw.size());
    std::vector<qsizetype> positions;
    positions.reserve(raw.size());
    for (qsizetype i = 0; i < raw.size(); ++i) {
        if (i > 0 && (raw[i] == u'\u3099' || raw[i] == u'\u309a')) {
            const auto pair = raw.mid(i - 1, 2).normalized(QString::NormalizationForm_C);
            if (pair.size() == 1) {
                shown.back() = pair.front();
                positions.push_back(shown.size() - 1);
                continue;
            }
        }
        positions.push_back(shown.size());
        shown.append(raw[i]);
    }
    for (auto& [start, length] : ranges) {
        if (start < 0 || start >= raw.size() || length <= 0)
            continue;
        const auto last = start + std::min(length, raw.size() - start) - 1;
        start = positions[start];
        length = positions[last] - start + 1;
    }
    return shown;
}

void appendHtmlEscaped(QString& out, QStringView text)
{
    qsizetype run = 0;
    const qsizetype n = text.size();
    for (qsizetype i = 0; i < n; ++i) {
        QStringView entity;
        switch (text[i].unicode()) {
        case u'<': entity = u"&lt;"; break;
        case u'>': entity = u"&gt;"; break;
        case u'&': entity = u"&amp;"; break;
        case u'"': entity = u"&quot;"; break;
        default: continue;
        }
        if (i > run)
            out.append(text.sliced(run, i - run));
        out.append(entity);
        run = i + 1;
    }
    if (run < n)
        out.append(text.sliced(run));
}

// Pure-data per-font glyph advance cache (holds no QFont/QFontMetricsF
// statically so shutdown order with ~QGuiApplication is always safe, and uses
// zero thread_local storage).
struct FontAdvanceEntry {
    static constexpr std::size_t kBmpSlots = 512; // power of two
    struct BmpSlot {
        char16_t ch = 0;
        double advance = 0;
    };

    QString key;
    double dpr = 0;
    double ellipsis = -1;
    std::array<std::uint8_t, 128> asciiReady {};
    std::array<double, 128> ascii {};
    std::array<BmpSlot, kBmpSlots> bmp {};
    std::uint64_t lastUse = 0;

    void reset(QString fontKey, double scale, std::uint64_t stamp)
    {
        key = std::move(fontKey);
        dpr = scale;
        ellipsis = -1;
        asciiReady.fill(0);
        bmp.fill({});
        lastUse = stamp;
    }

    double advanceFor(QChar ch, std::optional<QFontMetricsF>& metrics, const QFont& font)
    {
        const char16_t u = ch.unicode();
        if (u < 128) {
            if (!asciiReady[u]) {
                if (!metrics)
                    metrics.emplace(font);
                ascii[u] = metrics->horizontalAdvance(ch);
                asciiReady[u] = 1;
            }
            return ascii[u];
        }
        const std::size_t slot = static_cast<std::size_t>((std::uint32_t {u} * 2654435761u) >> 23) & (kBmpSlots - 1);
        BmpSlot& entry = bmp[slot];
        if (entry.ch != u) {
            if (!metrics)
                metrics.emplace(font);
            entry.advance = metrics->horizontalAdvance(ch);
            entry.ch = u;
        }
        return entry.advance;
    }

    double ellipsisWidth(std::optional<QFontMetricsF>& metrics, const QFont& font)
    {
        if (ellipsis < 0) {
            if (!metrics)
                metrics.emplace(font);
            ellipsis = metrics->horizontalAdvance(u"…"_s);
        }
        return ellipsis;
    }
};

struct FontAdvanceCache {
    static constexpr std::size_t kEntries = 8;
    std::mutex mutex;
    std::array<FontAdvanceEntry, kEntries> entries;
    std::uint64_t clock = 0;

    FontAdvanceEntry& acquireLocked(const QFont& font, double dpr)
    {
        const QString key = font.key();
        const std::uint64_t stamp = ++clock;
        std::size_t victim = 0;
        std::uint64_t oldest = entries[0].lastUse;
        for (std::size_t i = 0; i < kEntries; ++i) {
            if (entries[i].lastUse != 0 && entries[i].dpr == dpr && entries[i].key == key) {
                entries[i].lastUse = stamp;
                return entries[i];
            }
            if (entries[i].lastUse < oldest) {
                oldest = entries[i].lastUse;
                victim = i;
            }
        }
        entries[victim].reset(key, dpr, stamp);
        return entries[victim];
    }

    void clear()
    {
        const std::lock_guard lock(mutex);
        for (FontAdvanceEntry& e : entries) {
            e.key.clear();
            e.dpr = 0;
            e.lastUse = 0;
        }
        clock = 0;
    }
};

FontAdvanceCache& metricsCache()
{
    static FontAdvanceCache cache;
    return cache;
}

} // namespace

void clearMetricsCache()
{
    metricsCache().clear();
}

static QString renderHighlighted(const QString& text, Ranges ranges, const QColor& color, bool bold)
{
    if (text.isEmpty())
        return {};
    if (ranges.isEmpty()) {
        QString html;
        html.reserve(text.size() + 16);
        appendHtmlEscaped(html, text);
        return html;
    }
    if (ranges.size() > 1)
        std::sort(ranges.begin(), ranges.end());
    QString html;
    html.reserve(text.size() + ranges.size() * 36 + 16);
    QString open;
    open.reserve(28);
    open.append(u"<font color=\"");
    open.append(color.name());
    open.append(bold ? u"\"><b>" : u"\">");
    const QStringView close = bold ? QStringView(u"</b></font>") : QStringView(u"</font>");
    const QStringView view(text);
    qsizetype pos = 0;
    for (const auto& [start, length] : std::as_const(ranges)) {
        if (start < pos || length <= 0 || start >= text.size())
            continue; // overlapping ranges: keep the first
        const qsizetype clamped = std::min(length, text.size() - start);
        if (start > pos)
            appendHtmlEscaped(html, view.sliced(pos, start - pos));
        html.append(open);
        appendHtmlEscaped(html, view.sliced(start, clamped));
        html.append(close);
        pos = start + clamped;
    }
    if (pos < text.size())
        appendHtmlEscaped(html, view.sliced(pos));
    return html;
}

QString highlighted(const QString& raw, Ranges ranges, const QColor& color, bool bold)
{
    const auto text = displayKana(raw, ranges);
    return renderHighlighted(text, std::move(ranges), color, bold);
}

QString shortenedHtml(const QString& raw, Ranges ranges, qreal width, const QFont& font, const QColor& color, bool bold)
{
    const auto text = displayKana(raw, ranges);
    if (text.isEmpty())
        return {};
    if (ranges.size() > 1)
        std::sort(ranges.begin(), ranges.end());
    const qreal room = width - 2; // what the advances leave out (kerning, rounding)
    if (room <= 0 && !ranges.isEmpty())
        return renderHighlighted(text, std::move(ranges), color, bold);

    const qsizetype n = text.size();
    constexpr qsizetype kStackCap = 256;
    qreal stackBefore[kStackCap];
    std::vector<qreal> heapBefore;
    qreal* before = stackBefore;
    if (n + 1 > kStackCap) {
        heapBefore.resize(static_cast<std::size_t>(n) + 1);
        before = heapBefore.data();
    }
    before[0] = 0;

    // Each character's advance, the highlighted ones bold; a surrogate pair's on its first half.
    const bool needStrong = !ranges.isEmpty() && (bold != font.bold());
    const double dpr = qGuiApp ? qGuiApp->devicePixelRatio() : 1.0;
    qreal ellipsis = 0;
    bool fitsAll = false;
    {
        FontAdvanceCache& cache = metricsCache();
        const std::lock_guard lock(cache.mutex);
        FontAdvanceEntry& plainEntry = cache.acquireLocked(font, dpr);
        std::optional<QFontMetricsF> plainMetrics;
        std::optional<QFont> matchedFont;
        FontAdvanceEntry* strongEntry = &plainEntry;
        std::optional<QFontMetricsF> strongMetrics;
        if (needStrong) {
            matchedFont.emplace(font);
            matchedFont->setBold(bold);
            strongEntry = &cache.acquireLocked(*matchedFont, dpr);
        }
        const QChar* const chars = text.constData();
        const qsizetype rangeCount = ranges.size();
        for (qsizetype i = 0, r = 0; i < n; ++i) {
            while (r < rangeCount && ranges[r].first + ranges[r].second <= i)
                ++r;
            const bool strongHere = needStrong && r < rangeCount && ranges[r].first <= i;
            qreal advance = 0;
            if (chars[i].isHighSurrogate() && i + 1 < n) {
                if (strongHere) {
                    if (!strongMetrics)
                        strongMetrics.emplace(*matchedFont);
                    advance = strongMetrics->horizontalAdvance(text.mid(i, 2));
                } else {
                    if (!plainMetrics)
                        plainMetrics.emplace(font);
                    advance = plainMetrics->horizontalAdvance(text.mid(i, 2));
                }
            } else if (!chars[i].isLowSurrogate()) {
                advance = strongHere ? strongEntry->advanceFor(chars[i], strongMetrics, *matchedFont)
                                     : plainEntry.advanceFor(chars[i], plainMetrics, font);
            }
            before[i + 1] = before[i] + advance;
        }
        fitsAll = before[n] <= room;
        if (!fitsAll)
            ellipsis = plainEntry.ellipsisWidth(plainMetrics, font);
    }
    const auto widthOf = [&](qsizetype from, qsizetype to) { return before[to] - before[from]; };
    if (fitsAll)
        return renderHighlighted(text, std::move(ranges), color, bold);

    // Shortened in its middle, keeping as much of its end as of its start
    // (the end of a file's name says which one: "…第三版.docx", "…(2).pdf").
    // In a path, the end starts where a folder's name does, if one is near.
    const auto starts = [&](qsizetype i) { return text[i] == u'\\'; };
    const auto shortened = [&](qsizetype from, qsizetype to, qreal fit) {
        if (widthOf(from, to) <= fit)
            return text.mid(from, to - from);
        const qreal left = fit - ellipsis;
        // The end: about half, from the start of a folder's name a little
        // before it, or else just after it.
        qsizetype tail = to;
        while (tail > from && widthOf(tail - 1, to) <= left / 2)
            --tail;
        qsizetype back = tail;
        while (back > from && !starts(back) && widthOf(back - 1, to) <= left * 2 / 3)
            --back;
        if (back < tail && starts(back)) {
            tail = back;
        } else {
            qsizetype on = tail;
            while (on < to && !starts(on))
                ++on;
            if (on < to)
                tail = on;
        }
        // The start: the rest, to the end of a folder's name in it.
        qsizetype head = from;
        while (head < tail && widthOf(from, head + 1) + widthOf(tail, to) <= left)
            ++head;
        if (head < tail) {
            qsizetype cut = head;
            while (cut > from && text[cut - 1] != u'\\')
                --cut;
            if (cut > from)
                head = cut;
        }
        if (head > from && text[head - 1].isHighSurrogate())
            --head;
        if (tail < to && text[tail].isLowSurrogate())
            ++tail;
        return text.mid(from, head - from) + u"…"_s + text.mid(tail, to - tail);
    };
    if (ranges.isEmpty())
        return renderHighlighted(shortened(0, n, room), {}, color, bold);

    // Each side of the ranges shortened in its middle: the start of the
    // text and what is just before them; just after them and the end.
    const qsizetype coreFrom = ranges.front().first;
    qsizetype coreTo = coreFrom;
    for (qsizetype i = 0; i < ranges.size(); ++i) {
        const auto [start, length] = ranges.at(i);
        const auto end = std::max(coreTo, start + length);
        // Several hits may be too far apart to show together. Keep the
        // first complete ones instead of letting Text cut the first word.
        if (i > 0 && widthOf(coreFrom, end) > room) {
            ranges.resize(i);
            break;
        }
        coreTo = end;
    }
    const qreal spare = room - widthOf(coreFrom, coreTo);
    if (spare < 0)
        return renderHighlighted(text, std::move(ranges), color, bold); // the Text elides it
    const qreal leftWidth = widthOf(0, coreFrom);
    const qreal rightWidth = widthOf(coreTo, n);
    // Each shortened side needs at least an ellipsis. If both won't
    // fit, asking Text to elide again can cut the match itself (１０ → １).
    if (spare < std::min(leftWidth, ellipsis) + std::min(rightWidth, ellipsis)) {
        QString shown = text.mid(coreFrom, coreTo - coreFrom);
        if (spare >= ellipsis)
            shown += u'…';
        for (auto& range : ranges)
            range.first -= coreFrom;
        return renderHighlighted(shown, std::move(ranges), color, bold);
    }
    qreal leftRoom = spare / 2;
    qreal rightRoom = spare / 2;
    if (leftWidth < leftRoom) {
        rightRoom += leftRoom - leftWidth;
        leftRoom = leftWidth;
    } else if (rightWidth < rightRoom) {
        leftRoom += rightRoom - rightWidth;
        rightRoom = rightWidth;
    }
    const QString leftPart = shortened(0, coreFrom, leftRoom);
    const QString shown = leftPart + text.mid(coreFrom, coreTo - coreFrom) + shortened(coreTo, n, rightRoom);
    for (auto& range : ranges)
        range.first += leftPart.size() - coreFrom;
    return renderHighlighted(shown, std::move(ranges), color, bold);
}

} // namespace ws::elide
