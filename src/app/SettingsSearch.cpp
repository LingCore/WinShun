#include "SettingsSearch.h"

#include <QJSValue>
#include <QMetaObject>
#include <QQuickItem>

#include <algorithm>
#include <functional>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

QStringList stringsOf(const QVariant& value)
{
    QStringList strings;
    for (const QVariant& item : value.toList()) {
        const QString s = item.toString();
        if (!s.isEmpty())
            strings.append(s);
    }
    return strings;
}

settingsmatch::Fields fieldsOf(const QVariantMap& words)
{
    settingsmatch::Fields f;
    f.title = words.value(u"title"_s).toString();
    f.description = words.value(u"description"_s).toString();
    f.tip = words.value(u"tip"_s).toString();
    f.keywords = stringsOf(words.value(u"keywords"_s));
    f.options = stringsOf(words.value(u"options"_s));
    f.context = stringsOf(words.value(u"context"_s));
    f.values = stringsOf(words.value(u"values"_s));
    f.inner = stringsOf(words.value(u"inner"_s));
    return f;
}

} // namespace

SettingsSearch::SettingsSearch(QObject* parent)
    : QObject(parent)
    , m_colorName(m_color.name())
{
}

void SettingsSearch::setQuery(const QString& query)
{
    if (query == m_now.text)
        return;
    const bool wasActive = active();
    if (query == m_next.text)
        m_now = std::exchange(m_next, {}); // looked up already, for the pages it needs
    else
        m_now = {query, settingsmatch::parse(query), {}};
    ++m_revision;
    // Batch every row's report() triggered synchronously by revisionChanged /
    // activeChanged into a single recount() + countsChanged() emission instead
    // of O(N^2) per-row cascades across all sections and sidebar badges.
    m_batching = true;
    emit queryChanged();
    emit revisionChanged();
    if (active() != wasActive)
        emit activeChanged();
    m_batching = false;
    recount(); // the pages not made count without a report
    emit queryApplied(wasActive);
}

void SettingsSearch::setHighlightColor(const QColor& color)
{
    if (color == m_color)
        return;
    m_color = color;
    m_colorName = m_color.name();
    ++m_revision;
    emit highlightColorChanged();
    emit revisionChanged();
}

void SettingsSearch::setCurrent(QObject* row)
{
    if (row == m_current)
        return;
    m_current = row;
    emit currentChanged();
}

QVariant SettingsSearch::prepare(const QVariantMap& fields) const
{
    return QVariant::fromValue(fieldsOf(fields));
}

QVariant SettingsSearch::match(int revision, const QVariantMap& fields) const
{
    return matchPrepared(revision, prepare(fields));
}

QVariant SettingsSearch::matchPrepared(int /*revision*/, const QVariant& prepared) const
{
    const auto* fields = get_if<settingsmatch::Fields>(&prepared);
    if (!fields || m_now.parsed.isEmpty())
        return {};
    const auto& f = *fields;
    const settingsmatch::Match found = settingsmatch::match(m_now.parsed, f);
    if (found.score < 0)
        return {};
    QStringList values;
    values.reserve(found.values.size());
    for (const int i : found.values)
        values.append(f.values.value(i));
    QStringList inner;
    inner.reserve(found.inner.size());
    for (const int i : found.inner)
        inner.append(f.inner.value(i));
    const bool tipMatched = !found.tip.isEmpty();
    const QString shownDesc = settingsmatch::highlight(f.description, found.description, m_colorName);
    const QString shownTip = tipMatched ? settingsmatch::highlight(f.tip, found.tip, m_colorName) : QString();
    const QString description = shownTip.isEmpty() ? shownDesc
                              : shownDesc.isEmpty() ? shownTip
                              : shownDesc + u" · "_s + shownTip;
    return QVariantMap {
        {u"score"_s, found.score},
        {u"title"_s, settingsmatch::highlight(f.title, found.title, m_colorName)},
        {u"description"_s, description},
        {u"tipMatched"_s, tipMatched},
        {u"values"_s, values},
        {u"inner"_s, inner},
    };
}

void SettingsSearch::report(QObject* row, QObject* section, int page, int score)
{
    if (!row)
        return;
    if (!m_watched.contains(row)) {
        m_watched.insert(row);
        // Rows go away with their window or unloaded page, without a word.
        connect(row, &QObject::destroyed, this, [this, row] {
            m_watched.remove(row);
            if (m_shown.remove(row))
                scheduleRecount();
        });
    }
    if (score < 0) {
        if (!m_shown.remove(row))
            return;
    } else {
        auto it = m_shown.find(row);
        if (it == m_shown.end())
            m_shown.insert(row, {section, page, score});
        else if (it->section == section && it->page == page && it->score == score)
            return;
        else
            *it = {section, page, score};
    }
    // A page being made while the search is on: counted once it is there (setMade).
    if (page < 0)
        scheduleRecount();
    else if (!m_batching && answers(page))
        recount();
}

void SettingsSearch::scheduleRecount()
{
    if (m_batching || m_recountQueued)
        return;
    m_recountQueued = true;
    QMetaObject::invokeMethod(this, [this] {
        m_recountQueued = false;
        recount();
    }, Qt::QueuedConnection);
}

int SettingsSearch::sectionCount(QObject* section) const
{
    return m_sectionCounts.value(section);
}

QVariantList SettingsSearch::results() const
{
    QVariantList list;
    for (auto it = m_shown.cbegin(); it != m_shown.cend(); ++it) {
        if (answers(it->page))
            list.append(QVariantMap {{u"row"_s, QVariant::fromValue(it.key())}, {u"score"_s, it->score}});
    }
    return list;
}

void SettingsSearch::learn(int page, QQuickItem* made, const QVariantList& more)
{
    Page read;
    QHash<QObject*, qsizetype> places;
    QList<QVariantList> unlocks;
    const auto add = [&](const QVariantMap& words) {
        read.options.append({fieldsOf(words), words.value(u"shown"_s, true).toBool(), words.value(u"maxScore"_s, -1).toInt(), {}});
        unlocks.append(words.value(u"unlocks"_s).toList());
    };
    QHash<const QMetaObject*, bool> isRow; // one look per type
    const std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
        const QMetaObject* type = item->metaObject();
        auto known = isRow.constFind(type);
        if (known == isRow.cend())
            known = isRow.insert(type, type->indexOfMethod("words()") >= 0);
        if (*known) {
            QVariant words;
            QMetaObject::invokeMethod(item, "words", qReturnArg(words));
            if (words.metaType() == QMetaType::fromType<QJSValue>())
                words = words.value<QJSValue>().toVariant();
            if (const QVariantMap map = words.toMap(); !map.isEmpty()) {
                places.insert(item, read.options.size());
                add(map);
            }
            return;
        }
        const QList<QQuickItem*> children = item->childItems();
        for (QQuickItem* child : children)
            walk(child);
    };
    if (made)
        walk(made);
    for (const QVariant& words : more)
        add(words.toMap());
    for (qsizetype i = 0; i < unlocks.size(); ++i) {
        for (const QVariant& other : std::as_const(unlocks[i])) {
            if (const auto place = places.constFind(other.value<QObject*>()); place != places.cend())
                read.options[i].unlocks.append(*place);
        }
    }
    const bool fresh = !m_learned.contains(page);
    m_learned.insert(page, std::move(read));
    lookAgain(page);
    if (fresh)
        emit knownChanged();
}

void SettingsSearch::forget(int page)
{
    if (!m_learned.remove(page))
        return;
    lookAgain(page);
    emit knownChanged();
}

void SettingsSearch::forgetAll()
{
    if (m_learned.isEmpty())
        return;
    m_learned.clear();
    m_now.hits.clear();
    m_next = {};
    scheduleRecount();
    emit knownChanged();
}

void SettingsSearch::doubt()
{
    for (auto it = m_learned.begin(); it != m_learned.end(); ++it) {
        if (!it->doubted) {
            it->doubted = true;
            m_next.hits.remove(it.key()); // not of m_now: what is on show stays as it is
        }
    }
}

void SettingsSearch::setMade(int page, bool made)
{
    if (made == m_made.contains(page))
        return;
    if (made)
        m_made.insert(page);
    else
        m_made.remove(page);
    if (active())
        recount();
}

int SettingsSearch::toMake(const QString& query, int rows)
{
    Lookup& lookup = lookupOf(query);
    if (lookup.parsed.isEmpty())
        return -1;
    int seen = 0;
    int best = -1;
    int bestPage = -1;
    for (auto it = m_learned.cbegin(); it != m_learned.cend(); ++it) {
        const Hits hits = hitsOn(it.key(), lookup);
        if (seen < rows && (hits.count > 0 || hits.perhaps) && !m_made.contains(it.key()))
            return it.key();
        seen += hits.count;
        if (hits.best > best) {
            best = hits.best;
            bestPage = it.key();
        }
    }
    return m_made.contains(bestPage) ? -1 : bestPage;
}

bool SettingsSearch::wanted(int page, const QString& query, int rows)
{
    Lookup& lookup = lookupOf(query);
    if (lookup.parsed.isEmpty())
        return false;
    int seen = 0;
    for (auto it = m_learned.cbegin(); it != m_learned.cend() && it.key() < page; ++it)
        seen += hitsOn(it.key(), lookup).count;
    return seen < rows && m_learned.contains(page) && hitsOn(page, lookup).count > 0;
}

SettingsSearch::Lookup& SettingsSearch::lookupOf(const QString& query)
{
    if (query == m_now.text)
        return m_now;
    if (query != m_next.text)
        m_next = {query, settingsmatch::parse(query), {}};
    return m_next;
}

const SettingsSearch::Hits& SettingsSearch::hitsOn(int page, Lookup& lookup) const
{
    if (const auto known = lookup.hits.constFind(page); known != lookup.hits.cend())
        return *known;
    const Page& read = *m_learned.constFind(page);
    QList<int> scores;
    scores.reserve(read.options.size());
    for (const Option& option : read.options)
        scores.append(settingsmatch::match(lookup.parsed, option.fields).score);
    Hits hits;
    for (qsizetype i = 0; i < scores.size(); ++i) { // as SettingRow.score
        const Option& option = read.options[i];
        if (!option.shown) {
            hits.perhaps = hits.perhaps || (read.doubted && scores[i] >= 0);
            continue;
        }
        int score = scores[i];
        if (score < 0 && std::ranges::any_of(option.unlocks, [&](qsizetype other) { return scores[other] >= 0 && !read.options[other].shown; }))
            score = 1;
        if (score < 0)
            continue;
        if (option.maxScore > 0)
            score = std::min(option.maxScore, std::max(1, score / 10));
        ++hits.count;
        hits.best = std::max(hits.best, score);
    }
    return *lookup.hits.insert(page, hits);
}

void SettingsSearch::lookAgain(int page)
{
    m_now.hits.remove(page);
    m_next.hits.remove(page);
    if (active() && !m_made.contains(page))
        scheduleRecount();
}

void SettingsSearch::recount()
{
    QList<int> counts;
    const auto countOn = [&counts](int page, int more) {
        if (counts.size() <= page)
            counts.resize(page + 1);
        counts[page] += more;
    };
    QHash<QObject*, int> sectionCounts;
    int total = 0;
    int waiting = -1;
    for (auto it = m_shown.begin(); it != m_shown.end(); ++it) {
        // Reported while its page was being made: its section did not know its page yet.
        if (it->page < 0 && it->section)
            it->page = it->section->property("page").toInt();
        if (!answers(it->page))
            continue;
        ++total;
        if (it->page < 0)
            continue;
        countOn(it->page, 1);
        if (it->section)
            ++sectionCounts[it->section.data()];
    }
    if (active()) {
        for (auto it = m_learned.cbegin(); it != m_learned.cend(); ++it) {
            if (m_made.contains(it.key()))
                continue;
            const Hits& hits = hitsOn(it.key(), m_now);
            if (waiting < 0 && (hits.count > 0 || hits.perhaps))
                waiting = it.key();
            if (hits.count == 0)
                continue;
            total += hits.count;
            countOn(it.key(), hits.count);
        }
    }
    if (counts == m_counts && sectionCounts == m_sectionCounts && total == m_total && waiting == m_waiting)
        return;
    m_counts = counts;
    m_sectionCounts = sectionCounts;
    m_total = total;
    m_waiting = waiting;
    emit countsChanged();
}

} // namespace ws

#include "moc_SettingsSearch.cpp"
