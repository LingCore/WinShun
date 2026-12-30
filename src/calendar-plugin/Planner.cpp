#include "Planner.h"
#include "DiagnosticLog.h"
#include "HeldFile.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::calendar {
namespace {
QString iso(QDate d)
{
    return d.toString(Qt::ISODate);
}
QDate dateOf(const QString& text, bool allowBoundary2101 = false)
{
    const QString trimmed = text.trimmed();
    QDate d = QDate::fromString(trimmed, Qt::ISODate);
    if (!d.isValid() || iso(d) != trimmed) {
        static const QRegularExpression flex(uR"(^(\d{4})[-/.](\d{1,2})[-/.](\d{1,2})$)"_s);
        const auto m = flex.match(trimmed);
        if (!m.hasMatch())
            return {};
        d = QDate(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt());
    }
    const int maxYear = allowBoundary2101 ? 2101 : 2100;
    return d.isValid() && d.year() >= 1901 && d.year() <= maxYear ? d : QDate();
}

QTime timeOf(const QString& text)
{
    const QString trimmed = text.trimmed();
    if (auto t = QTime::fromString(trimmed, u"HH:mm"_s); t.isValid() && trimmed.size() == 5)
        return t;
    static const QRegularExpression flex(uR"(^(\d{1,2}):(\d{1,2})$)"_s);
    const auto m = flex.match(trimmed);
    if (!m.hasMatch())
        return {};
    const int h = m.captured(1).toInt(), min = m.captured(2).toInt();
    return h >= 0 && h <= 23 && min >= 0 && min <= 59 ? QTime(h, min) : QTime();
}

QString moonName(Moon m, bool full)
{
    if (!m.year)
        return {};
    if (QLocale().language() != QLocale::Chinese)
        return (m.leap ? u"*"_s : QString()) + QString::number(m.month) + u'/' + QString::number(m.day);
    const auto months = Planner::tr("正二三四五六七八九十冬腊");
    const auto digits = u"一二三四五六七八九十"_s;
    const QString name = (m.leap ? Planner::tr("闰") : QString()) + months.at(m.month - 1) + u'月';
    const auto day = m.day == 20 ? u"二十"_s
        : m.day == 30            ? u"三十"_s
                                 : QString(u"初十廿"_s.at((m.day - 1) / 10)) + digits.at((m.day - 1) % 10);
    return full ? name + day : m.day == 1 ? name : day;
}

QStringList festivals(QDate d)
{
    QStringList names;
    const Moon m = lunar(d);
    if (!m.leap) {
        switch (100 * m.month + m.day) {
        case 101:
            names << Planner::tr("春节");
            break;
        case 115:
            names << Planner::tr("元宵");
            break;
        case 505:
            names << Planner::tr("端午");
            break;
        case 707:
            names << Planner::tr("七夕");
            break;
        case 815:
            names << Planner::tr("中秋");
            break;
        case 909:
            names << Planner::tr("重阳");
            break;
        }
    }
    if (m.month == 12 && lunar(d.addDays(1)).month == 1)
        names << Planner::tr("除夕");
    switch (d.month() * 100 + d.day()) {
    case 101:
        names << Planner::tr("元旦");
        break;
    case 501:
        names << Planner::tr("劳动节");
        break;
    case 1001:
        names << Planner::tr("国庆");
        break;
    }
    if (int i = term(d); i >= 0) {
        const auto name = Planner::tr("小寒|大寒|立春|雨水|惊蛰|春分|清明|谷雨|立夏|小满|芒种|夏至|小暑|大暑|立秋|处暑|白露|秋分|"
                                      "寒露|霜降|立冬|小雪|大雪|冬至")
                              .section(u'|', i, i);
        if (!names.contains(name))
            names << name;
    }
    return names;
}

QString festival(QDate d)
{
    const auto all = festivals(d);
    return all.isEmpty() ? QString() : all.first();
}

QJsonObject encode(const Event& e)
{
    return {{u"title"_s, e.title}, {u"date"_s, iso(e.date)}, {u"kind"_s, e.kind}, {u"moon"_s, e.moon},
        {u"lead"_s, e.lead}, {u"time"_s, e.time.toString(u"HH:mm"_s)}, {u"sent"_s, iso(e.sent)}};
}

Event decode(const QJsonObject& o)
{
    return {o.value(u"title").toString().trimmed(), dateOf(o.value(u"date").toString()), o.value(u"kind").toInt(-1),
        o.value(u"moon").toBool(), o.value(u"lead").toInt(-2), timeOf(o.value(u"time").toString()),
        QDate::fromString(o.value(u"sent").toString(), Qt::ISODate)};
}

bool valid(const Event& e)
{
    return !e.title.isEmpty() && e.title.size() <= 100 && e.date.isValid() && e.time.isValid() && e.kind >= 0
        && e.kind <= Anniversary && (e.lead == -1 || e.lead == 0 || e.lead == 1 || e.lead == 3 || e.lead == 7);
}

bool validClock(const QJsonObject& o)
{
    if (!o.value(u"enabled").isBool() || o.value(u"font").toInt(-1) < 0 || o.value(u"font").toInt(-1) > 2
        || o.value(u"tone").toInt(-1) < 0 || o.value(u"tone").toInt(-1) > 2)
        return false;
    const bool enabled = o.value(u"enabled").toBool();
    const auto top = o.value(u"top").toString().trimmed();
    const auto bottom = o.value(u"bottom").toString();
    if (top.size() > 32 || bottom.size() > 32)
        return false;
    if (!enabled)
        return true;
    if (top.isEmpty())
        return false;
    const auto sample = QDateTime::currentDateTime();
    return Planner::clockText(sample, top).size() < 96 && Planner::clockText(sample, bottom).size() < 96;
}
} // namespace

Planner::Planner(const QString& folder)
    : path(folder.isEmpty() ? QString() : QDir(folder).filePath(u"calendar.json"_s))
    , settings {
          {u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s}, {u"font"_s, 0}, {u"tone"_s, 0}}
{
    reload();
}

bool Planner::failed(const char* stage, int code)
{
    if (error.isEmpty()) {
        qWarning("calendar: %s (%d)", stage, code);
        diagnostics::record(u"calendar-data"_s, {{u"stage"_s, QString::fromLatin1(stage)}, {u"code"_s, code}});
        error = tr("日历数据读写异常，请检查文件占用和权限。%1 (%2) · 请导出 WinShun-diagnostics.zip")
                    .arg(QString::fromLatin1(stage))
                    .arg(code);
        emit problem();
    }
    return false;
}

void Planner::reload()
{
    if (loaded || path.isEmpty())
        return;
    if (fileHeld(path.toStdWString(), std::chrono::milliseconds(0)))
        return void(failed("read", int(GetLastError())));
    QFile file(path);
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly))
            return void(failed("open", file.error()));
        auto obj = QJsonDocument::fromJson(file.readAll()).object();
        if (obj.value(u"version").toInt() != 1 || !obj.value(u"events").isArray()
            || !validClock(obj.value(u"clock").toObject()))
            return void(failed("format", 1));
        QList<Event> rows;
        for (const auto& item : obj.value(u"events").toArray()) {
            auto e = decode(item.toObject());
            if (!valid(e))
                return void(failed("event", 1));
            rows.append(e);
        }
        events = rows;
        settings = obj.value(u"clock").toObject();
    }
    loaded = true;
    error.clear();
    emit problem();
    emit changed();
    emit clockChanged();
}

bool Planner::store(const QList<Event>& rows, const QJsonObject& prefs)
{
    if (!loaded || fileHeld(path.toStdWString(), std::chrono::milliseconds(0)))
        return failed("access", int(GetLastError()));
    const QString parentDir = QFileInfo(path).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir))
        return failed("mkdir", 1);
    QJsonArray list;
    for (const Event& e : rows)
        list.append(encode(e));
    const auto bytes
        = QJsonDocument(QJsonObject {{u"version"_s, 1}, {u"clock"_s, prefs}, {u"events"_s, list}}).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return failed("write", file.error());
    dirty = false;
    if (!error.isEmpty()) {
        error.clear();
        emit problem();
    }
    return true;
}

bool Planner::configure(const QJsonObject& values)
{
    const auto lines = values.value(u"top").toString() + values.value(u"bottom").toString();
    if (!validClock(values) || lines.contains(u'\n') || lines.contains(u'\r') || !store(events, values))
        return false;
    settings = values;
    emit clockChanged();
    return true;
}

bool Planner::save(int index, const QJsonObject& values)
{
    auto e = decode(values);
    if (!valid(e) || index < -1 || index >= events.size())
        return false;
    e.sent = {};
    auto rows = events;
    if (index < 0)
        rows.append(e);
    else {
        const auto& old = events[index];
        if (old.date == e.date && old.kind == e.kind && old.moon == e.moon && old.lead == e.lead && old.time == e.time)
            e.sent = old.sent;
        rows[index] = e;
    }
    if (!store(rows, settings))
        return false;
    events = rows;
    const auto next = e.next(today);
    select(iso(next.isValid() ? next : e.date));
    tick(QDateTime::currentDateTime());
    return true;
}

bool Planner::remove(int index)
{
    if (index < 0 || index >= events.size())
        return false;
    auto rows = events;
    rows.removeAt(index);
    if (!store(rows, settings))
        return false;
    events = rows;
    emit changed();
    return true;
}

void Planner::tick(QDateTime now)
{
    reload();
    if (today != now.date()) {
        if (selected == today)
            selected = now.date();
        today = now.date();
        emit changed();
    }
    // The host keeps only the newest pending toast. Send the entire group
    // in one, including when waking up with several overdue alerts.
    QStringList due;
    for (auto& e : events) {
        if (auto d = e.due(today, now.time()); d.isValid()) {
            e.sent = d;
            dirty = true;
            due << (d == today ? tr("今天") : iso(d)) + u"  "_s + e.title;
        }
    }
    if (!due.isEmpty())
        emit remind(tr("日历提醒 · %1").arg(due.size()), due.join(u'\n'));
    if (dirty)
        store(events, settings);
}

void Planner::select(const QString& iso)
{
    const auto d = iso.isEmpty() ? today : dateOf(iso);
    if (d.isValid() && d != selected) {
        selected = d;
        emit changed();
    }
}

void Planner::move(int months, int days)
{
    select(iso(selected.addMonths(months).addDays(days)));
}

QString Planner::describe(const QString& text) const
{
    auto d = dateOf(text, true);
    if (!d.isValid())
        return {};
    auto parts = QStringList {QLocale().toString(d, u"ddd"_s), tr("农历 %1").arg(moonName(lunar(d), true))};
    for (const auto& name : festivals(d))
        parts << name;
    if (shift(d) == Off || shift(d) == Work)
        parts << (shift(d) == Off ? tr("放假") : tr("补班"));
    return parts.join(u" · "_s);
}

QString Planner::format(const QString& pattern) const
{
    return clockText(QDateTime::currentDateTime(), pattern);
}

QString Planner::clockText(const QDateTime& now, const QString& pattern)
{
    const QString token = u"{lunar}"_s;
    if (!pattern.contains(token))
        return QLocale().toString(now, pattern);
    // Replace {lunar} (and quoted '{lunar}') outside Qt's format parser so
    // surrounding single quotes never leak as literal apostrophes.
    const QString lunarText = moonName(lunar(now.date()), true);
    QString result;
    const QLocale loc;
    qsizetype pos = 0;
    while (pos < pattern.size()) {
        const qsizetype hit = pattern.indexOf(token, pos);
        if (hit < 0) {
            result += loc.toString(now, pattern.mid(pos));
            break;
        }
        const bool quoted = hit > pos && pattern.at(hit - 1) == u'\'' && hit + token.size() < pattern.size()
            && pattern.at(hit + token.size()) == u'\'';
        const qsizetype segEnd = quoted ? hit - 1 : hit;
        if (segEnd > pos)
            result += loc.toString(now, pattern.mid(pos, segEnd - pos));
        result += lunarText;
        pos = hit + token.size() + (quoted ? 1 : 0);
    }
    return result;
}

QVariantMap Planner::month() const
{
    const QDate first(selected.year(), selected.month(), 1);
    const auto start = first.addDays(1 - first.dayOfWeek());
    QSet<QDate> marks;
    for (const auto& e : events)
        marks.insert(e.next(start));
    QVariantList days;
    QStringList week;
    for (int i = 1; i <= 7; ++i)
        week << QLocale().dayName(
            i, QLocale().language() == QLocale::Chinese ? QLocale::NarrowFormat : QLocale::ShortFormat);
    const int weeks = (first.dayOfWeek() - 1 + first.daysInMonth() + 6) / 7;
    for (int i = 0; i < weeks * 7; ++i) {
        QDate d = start.addDays(i);
        const QString name = festival(d);
        days.append(QVariantMap {{u"iso"_s, iso(d)}, {u"day"_s, d.day()}, {u"current"_s, d.month() == first.month()},
            {u"today"_s, d == today}, {u"chosen"_s, d == selected}, {u"special"_s, !name.isEmpty()},
            {u"caption"_s, name.isEmpty() ? moonName(lunar(d), false) : name}, {u"mark"_s, marks.contains(d)},
            {u"shift"_s, int(shift(d))}});
    }
    return {{u"days"_s, days}, {u"weeks"_s, weeks}, {u"week"_s, week}, {u"selected"_s, iso(selected)},
        {u"today"_s, iso(today)},
        {u"title"_s,
            QLocale().language() == QLocale::Chinese
                ? QLocale().toString(first, u"yyyy年M月"_s)
                : QLocale().standaloneMonthName(first.month()) + u' ' + QString::number(first.year())},
        {u"label"_s, describe(iso(selected))}, {u"known"_s, shift(first) != Unknown}};
}

QVariantList Planner::agenda() const
{
    QVariantList result;
    for (int i = 0; i < events.size(); ++i) {
        const auto& e = events[i];
        const bool here = e.next(selected) == selected;
        auto d = here ? selected : e.next(today);
        if (!d.isValid())
            d = e.date;
        auto row = encode(e).toVariantMap();
        row.insert(u"idx"_s, i);
        row.insert(u"here"_s, here);
        row.insert(u"next"_s, iso(d));
        row.insert(u"days"_s, today.daysTo(d));
        result.append(row);
    }
    std::stable_sort(result.begin(), result.end(), [](const QVariant& a, const QVariant& b) {
        auto rank = [](const QVariantMap& r) {
            const int n = r.value(u"days"_s).toInt();
            return std::tuple(!r.value(u"here"_s).toBool(), n < 0, qAbs(n));
        };
        return rank(a.toMap()) < rank(b.toMap());
    });
    return result;
}
} // namespace ws::calendar
