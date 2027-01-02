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
#include <array>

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

QString termName(QDate d)
{
    const int i = term(d);
    if (i < 0)
        return {};
    return Planner::tr("小寒|大寒|立春|雨水|惊蛰|春分|清明|谷雨|立夏|小满|芒种|夏至|小暑|大暑|立秋|处暑|白露|秋分|"
                       "寒露|霜降|立冬|小雪|大雪|冬至")
        .section(u'|', i, i);
}

QStringList namedFestivals(QDate d)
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
    return names;
}

QStringList festivals(QDate d)
{
    QStringList names = namedFestivals(d);
    if (const QString name = termName(d); !name.isEmpty() && !names.contains(name))
        names << name;
    return names;
}

QString festival(QDate d)
{
    const auto all = festivals(d);
    return all.isEmpty() ? QString() : all.first();
}

QJsonObject encode(const Event& e)
{
    QJsonObject o {{u"title"_s, e.title}, {u"date"_s, iso(e.date)}, {u"kind"_s, e.kind}, {u"moon"_s, e.moon},
        {u"lead"_s, e.lead}, {u"time"_s, e.time.toString(u"HH:mm"_s)}, {u"sent"_s, iso(e.sent)}};
    if (e.onDay)
        o.insert(u"onDay"_s, true);
    if (e.sentEarly.isValid())
        o.insert(u"sentEarly"_s, iso(e.sentEarly));
    return o;
}

Event decode(const QJsonObject& o)
{
    return {o.value(u"title").toString().trimmed(), dateOf(o.value(u"date").toString()), o.value(u"kind").toInt(-1),
        o.value(u"moon").toBool(), o.value(u"lead").toInt(-2), timeOf(o.value(u"time").toString()),
        QDate::fromString(o.value(u"sent").toString(), Qt::ISODate), o.value(u"onDay").toBool(false),
        QDate::fromString(o.value(u"sentEarly").toString(), Qt::ISODate)};
}

QString alertId(const Event& e, QDate targetDate, bool early)
{
    return iso(e.date) + u'|' + QString::number(e.kind) + u'|' + (e.moon ? u'1' : u'0') + u'|' + iso(targetDate)
        + u'|' + (early ? u'1' : u'0') + u'|' + e.title;
}

QJsonObject encodeAlert(const ActiveAlert& a)
{
    QJsonObject o {{u"id"_s, a.id}, {u"title"_s, a.title}, {u"eventDate"_s, iso(a.eventDate)},
        {u"targetDate"_s, iso(a.targetDate)}, {u"kind"_s, a.kind}, {u"moon"_s, a.moon}, {u"early"_s, a.early},
        {u"time"_s, a.time.toString(u"HH:mm"_s)}};
    if (a.snoozeUntil.isValid())
        o.insert(u"snoozeUntil"_s, a.snoozeUntil.toString(Qt::ISODate));
    return o;
}

ActiveAlert decodeAlert(const QJsonObject& o)
{
    return {o.value(u"id").toString(), o.value(u"title").toString().trimmed(),
        dateOf(o.value(u"eventDate").toString()), dateOf(o.value(u"targetDate").toString()),
        o.value(u"kind").toInt(-1), o.value(u"moon").toBool(), o.value(u"early").toBool(),
        timeOf(o.value(u"time").toString()),
        QDateTime::fromString(o.value(u"snoozeUntil").toString(), Qt::ISODate)};
}

bool validAlert(const ActiveAlert& a)
{
    return !a.id.isEmpty() && !a.title.isEmpty() && a.title.size() <= 100 && a.eventDate.isValid()
        && a.targetDate.isValid() && a.time.isValid() && a.kind >= 0 && a.kind <= Anniversary;
}

bool alertMatchesEvent(const ActiveAlert& a, const Event& e)
{
    return a.eventDate == e.date && a.kind == e.kind && a.moon == e.moon && a.title == e.title;
}

QString weekLabel(QDate d)
{
    const int wk = d.weekNumber();
    return QLocale().language() == QLocale::Chinese ? Planner::tr("第%1周").arg(wk) : u"W"_s + QString::number(wk);
}

QString selectedHeaderTitle(QDate d, QDate today)
{
    const QLocale loc;
    if (loc.language() == QLocale::Chinese) {
        const QString fmt = d.year() == today.year() ? u"M月d日 ddd"_s : u"yyyy年M月d日 ddd"_s;
        return loc.toString(d, fmt);
    }
    const QString fmt = d.year() == today.year() ? u"MMM d, ddd"_s : u"MMM d, yyyy · ddd"_s;
    return loc.toString(d, fmt);
}

bool valid(const Event& e)
{
    return !e.title.isEmpty() && e.title.size() <= 100 && e.date.isValid() && e.time.isValid() && e.kind >= 0
        && e.kind <= Anniversary && (e.lead == -1 || e.lead == 0 || e.lead == 1 || e.lead == 3 || e.lead == 7);
}

bool clockLinesValid(const QString& rawTop, const QString& rawBottom)
{
    const auto top = rawTop.trimmed();
    const auto bottom = rawBottom.trimmed();
    if (top.isEmpty() || top.size() > 32 || bottom.size() > 32)
        return false;
    // Check both an ordinary non-holiday date (top must not collapse to empty)
    // and a festival date (rendered text must still fit within Face's 95-char limit).
    const std::array<QDateTime, 3> samples {
        QDateTime::currentDateTime(),
        QDateTime(QDate(2026, 7, 17), QTime(23, 59, 59)),
        QDateTime(QDate(2026, 2, 17), QTime(23, 59, 59)),
    };
    for (const auto& sample : samples) {
        const auto topText = Planner::clockText(sample, top);
        const auto bottomText = Planner::clockText(sample, bottom);
        if (topText.isEmpty() || topText.size() >= 96 || bottomText.size() >= 96
            || topText.count(u'\n') > 2 || bottomText.count(u'\n') > 2)
            return false;
    }
    return true;
}

bool validClock(const QJsonObject& o)
{
    if (!o.value(u"enabled").isBool() || o.value(u"font").toInt(-1) < 0 || o.value(u"font").toInt(-1) > 2
        || o.value(u"tone").toInt(-1) < 0 || o.value(u"tone").toInt(-1) > 2
        || (o.contains(u"align"_s) && (o.value(u"align").toInt(-1) < 0 || o.value(u"align").toInt(-1) > 1)))
        return false;
    const bool enabled = o.value(u"enabled").toBool();
    const auto top = o.value(u"top").toString().trimmed();
    const auto bottom = o.value(u"bottom").toString();
    if (top.size() > 32 || bottom.size() > 32)
        return false;
    if (!enabled)
        return true;
    return clockLinesValid(top, bottom);
}
} // namespace

Planner::Planner(const QString& folder)
    : path(folder.isEmpty() ? QString() : QDir(folder).filePath(u"calendar.json"_s))
    , holidaysPath(folder.isEmpty() ? QString() : QDir(folder).filePath(u"holidays.json"_s))
    , settings {
          {u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s}, {u"font"_s, 0}, {u"tone"_s, 0},
          {u"align"_s, 0}}
{
    reload();
}

Shift Planner::shiftOf(QDate d) const
{
    const auto it = customHolidays.constFind(d.year());
    if (it != customHolidays.constEnd())
        return it->value(d.month() * 100 + d.day(), Ordinary);
    return shift(d);
}

void Planner::loadHolidays()
{
    if (holidaysPath.isEmpty() || fileHeld(holidaysPath.toStdWString(), std::chrono::milliseconds(0)))
        return;
    QFile file(holidaysPath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly))
        return;
    const auto root = QJsonDocument::fromJson(file.readAll()).object();
    QHash<int, QHash<int, Shift>> parsed;
    for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
        bool ok = false;
        const int year = it.key().toInt(&ok);
        if (!ok || year < 1901 || year > 2101 || !it.value().isObject())
            continue;
        const auto obj = it.value().toObject();
        QHash<int, Shift> table;
        for (const auto& v : obj.value(u"off").toArray()) {
            const QDate d = dateOf(v.toString(), true);
            if (d.isValid() && d.year() == year)
                table.insert(d.month() * 100 + d.day(), Off);
        }
        for (const auto& v : obj.value(u"work").toArray()) {
            const QDate d = dateOf(v.toString(), true);
            if (d.isValid() && d.year() == year)
                table.insert(d.month() * 100 + d.day(), Work);
        }
        parsed.insert(year, std::move(table));
    }
    customHolidays = std::move(parsed);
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
    loadHolidays();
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
        QList<ActiveAlert> pendingAlerts;
        if (obj.value(u"alerts").isArray()) {
            for (const auto& item : obj.value(u"alerts").toArray()) {
                auto a = decodeAlert(item.toObject());
                if (validAlert(a))
                    pendingAlerts.append(a);
            }
        }
        events = rows;
        alerts = pendingAlerts;
        settings = obj.value(u"clock").toObject();
        if (!settings.contains(u"align"_s))
            settings.insert(u"align"_s, 0);
    }
    loaded = true;
    error.clear();
    emit problem();
    emit changed();
    emit clockChanged();
    if (!alerts.isEmpty())
        emit alertsChanged();
}

bool Planner::store(const QList<Event>& rows, const QJsonObject& prefs, const QList<ActiveAlert>& pendingAlerts)
{
    if (!loaded || fileHeld(path.toStdWString(), std::chrono::milliseconds(0)))
        return failed("access", int(GetLastError()));
    const QString parentDir = QFileInfo(path).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir))
        return failed("mkdir", 1);
    QJsonArray list;
    for (const Event& e : rows)
        list.append(encode(e));
    QJsonObject root {{u"version"_s, 1}, {u"clock"_s, prefs}, {u"events"_s, list}};
    if (!pendingAlerts.isEmpty()) {
        QJsonArray alertArray;
        for (const ActiveAlert& a : pendingAlerts)
            alertArray.append(encodeAlert(a));
        root.insert(u"alerts"_s, alertArray);
    }
    const auto bytes = QJsonDocument(root).toJson();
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
    if (!validClock(values) || lines.contains(u'\n') || lines.contains(u'\r'))
        return false;
    QJsonObject normalized = values;
    if (!normalized.contains(u"align"_s))
        normalized.insert(u"align"_s, 0);
    if (!store(events, normalized, alerts))
        return false;
    settings = normalized;
    emit clockChanged();
    return true;
}

bool Planner::save(int index, const QJsonObject& values)
{
    auto e = decode(values);
    if (!valid(e) || index < -1 || index >= events.size())
        return false;
    e.sent = {};
    e.sentEarly = {};
    auto rows = events;
    auto nextAlerts = alerts;
    if (index < 0)
        rows.append(e);
    else {
        const auto& old = events[index];
        const bool sameSchedule = old.date == e.date && old.kind == e.kind && old.moon == e.moon
            && old.lead == e.lead && old.onDay == e.onDay && old.time == e.time;
        if (sameSchedule) {
            e.sent = old.sent;
            e.sentEarly = old.sentEarly;
            if (old.title != e.title) {
                for (auto& a : nextAlerts) {
                    if (alertMatchesEvent(a, old)) {
                        a.title = e.title;
                        a.id = alertId(e, a.targetDate, a.early);
                    }
                }
            }
        } else {
            nextAlerts.removeIf([&](const ActiveAlert& a) { return alertMatchesEvent(a, old); });
        }
        rows[index] = e;
    }
    if (!store(rows, settings, nextAlerts))
        return false;
    const bool alertsModified = nextAlerts != alerts;
    events = rows;
    alerts = nextAlerts;
    const auto next = e.next(today);
    const auto target = next.isValid() ? next : e.date;
    if (target.isValid())
        selected = target;
    emit changed();
    if (alertsModified)
        emit alertsChanged();
    tick(QDateTime::currentDateTime());
    return true;
}

bool Planner::remove(int index)
{
    if (index < 0 || index >= events.size())
        return false;
    auto rows = events;
    const Event removed = rows.takeAt(index);
    auto nextAlerts = alerts;
    nextAlerts.removeIf([&](const ActiveAlert& a) { return alertMatchesEvent(a, removed); });
    if (!store(rows, settings, nextAlerts))
        return false;
    const bool alertsModified = nextAlerts != alerts;
    events = rows;
    alerts = nextAlerts;
    emit changed();
    if (alertsModified)
        emit alertsChanged();
    return true;
}

void Planner::dismissAlerts()
{
    dismissAlertsAt(QDateTime::currentDateTime());
}

void Planner::dismissAlertsAt(const QDateTime& now)
{
    lastNow = now;
    auto nextAlerts = alerts;
    nextAlerts.removeIf([&](const ActiveAlert& a) { return a.isDue(now); });
    if (nextAlerts == alerts)
        return;
    if (!store(events, settings, nextAlerts))
        return;
    alerts = nextAlerts;
    emit alertsChanged();
}

void Planner::dismissAlert(const QString& id)
{
    auto nextAlerts = alerts;
    nextAlerts.removeIf([&](const ActiveAlert& a) { return a.id == id; });
    if (nextAlerts == alerts)
        return;
    if (!store(events, settings, nextAlerts))
        return;
    alerts = nextAlerts;
    emit alertsChanged();
}

void Planner::snoozeAlerts(int minutes)
{
    snoozeAlertsAt(minutes, QDateTime::currentDateTime());
}

void Planner::snoozeAlertsAt(int minutes, const QDateTime& now)
{
    const int clamped = qBound(1, minutes, 24 * 60);
    lastNow = now;
    const QDateTime wake = now.addSecs(qint64(clamped) * 60);
    auto nextAlerts = alerts;
    bool changedAny = false;
    for (auto& a : nextAlerts) {
        if (a.isDue(now)) {
            a.snoozeUntil = wake;
            changedAny = true;
        }
    }
    if (!changedAny)
        return;
    if (!store(events, settings, nextAlerts))
        return;
    alerts = nextAlerts;
    emit alertsChanged();
}

void Planner::tick(QDateTime now)
{
    reload();
    lastNow = now;
    bool alertsUpdated = false;
    if (today != now.date()) {
        if (selected == today)
            selected = now.date();
        today = now.date();
        emit changed();
        if (!alerts.isEmpty())
            alertsUpdated = true;
    }
    // Wake snoozed alerts whose snooze window has elapsed.
    for (auto& a : alerts) {
        if (a.snoozeUntil.isValid() && a.snoozeUntil <= now) {
            a.snoozeUntil = {};
            dirty = true;
            alertsUpdated = true;
        }
    }
    // The host keeps only the newest pending toast. Send the entire group
    // in one, including when waking up with several overdue alerts.
    QStringList due;
    QDate firstTarget;
    for (auto& e : events) {
        if (auto alert = e.checkDue(today, now.time()); alert.valid()) {
            if (alert.early && e.onDay && e.lead > 0)
                e.sentEarly = alert.date;
            else
                e.sent = alert.date;
            dirty = true;
            if (!firstTarget.isValid() || alert.date < firstTarget)
                firstTarget = alert.date;
            const qint64 left = today.daysTo(alert.date);
            const QString prefix = left == 0
                ? tr("今天")
                : tr("%1 天后 (%2)").arg(left).arg(alert.date.toString(u"MM-dd"_s));
            due << prefix + u" · "_s + e.title;

            const QString id = alertId(e, alert.date, alert.early);
            auto existing = std::find_if(alerts.begin(), alerts.end(), [&](const ActiveAlert& a) { return a.id == id; });
            if (existing != alerts.end()) {
                existing->snoozeUntil = {};
            } else {
                alerts.append(ActiveAlert {id, e.title, e.date, alert.date, e.kind, e.moon, alert.early, e.time, {}});
            }
            alertsUpdated = true;
        }
    }
    if (!due.isEmpty())
        emit remind(tr("日历提醒 · %1").arg(due.size()), due.join(u'\n'), iso(firstTarget));
    if (dirty)
        store(events, settings, alerts);
    if (alertsUpdated)
        emit alertsChanged();
}

void Planner::select(const QString& isoText)
{
    const auto d = isoText.isEmpty() ? today : dateOf(isoText);
    if (d.isValid() && d != selected) {
        selected = d;
        emit changed();
    }
}

void Planner::move(int months, int days)
{
    select(iso(selected.addMonths(months).addDays(days)));
}

void Planner::jump(int year, int month)
{
    if (year < 1901 || year > 2100 || month < 1 || month > 12)
        return;
    if (year == today.year() && month == today.month()) {
        select({});
        return;
    }
    const QDate first(year, month, 1);
    select(iso(QDate(year, month, qMin(selected.day(), first.daysInMonth()))));
}

QVariantMap Planner::lunarOf(const QString& text) const
{
    const QDate d = dateOf(text, true);
    const Moon m = d.isValid() ? lunar(d) : Moon {};
    return {{u"valid"_s, m.year > 0}, {u"year"_s, m.year}, {u"month"_s, m.month}, {u"day"_s, m.day},
        {u"leap"_s, m.leap}, {u"text"_s, moonName(m, true)}};
}

QString Planner::fromLunar(int year, int month, int day, bool leap) const
{
    if (year < 1901 || year > 2100 || month < 1 || month > 12 || day < 1 || day > 30)
        return {};
    const bool validLeap = leap && leapMonth(year) == month;
    const QDate d = occurrence(Moon {year, month, day, validLeap}, year);
    return d.isValid() ? iso(d) : QString();
}

int Planner::leapMonthOf(int year) const
{
    return leapMonth(year);
}

int Planner::lunarMonthDays(int year, int month, bool leap) const
{
    return lunarDaysInMonth(year, month, leap);
}

QString Planner::defaultTimeFor(const QString& text) const
{
    const QDate d = dateOf(text);
    const QTime now = QTime::currentTime();
    if (d == today && now >= QTime(9, 0)) {
        const int nextHour = qMin(23, now.hour() + 1);
        return QTime(nextHour, 0).toString(u"HH:mm"_s);
    }
    return u"09:00"_s;
}

void Planner::openSystemDateTime() const
{
    emit openSystemDateTimeRequested();
}

void Planner::openCalendar(const QString& iso) const
{
    emit openCalendarRequested(iso);
}

QString Planner::describe(const QString& text) const
{
    auto d = dateOf(text, true);
    if (!d.isValid())
        return {};
    auto parts = QStringList {QLocale().toString(d, u"ddd"_s), tr("农历 %1").arg(moonName(lunar(d), true))};
    for (const auto& name : festivals(d))
        parts << name;
    const Shift s = shiftOf(d);
    if (s == Off || s == Work)
        parts << (s == Off ? tr("放假") : tr("补班"));
    return parts.join(u" · "_s);
}

QString Planner::format(const QString& pattern) const
{
    return clockText(QDateTime::currentDateTime(), pattern);
}

QString Planner::clockPreviewNote(const QString& top, const QString& bottom) const
{
    return clockPreviewNoteAt(QDateTime::currentDateTime(), top, bottom);
}

bool Planner::clockLinesFit(const QString& top, const QString& bottom) const
{
    return clockLinesValid(top, bottom);
}

namespace {
constexpr std::array<QStringView, 6> kClockTokens {
    u"{lunar_short}",
    u"{lunar}",
    u"{festival}",
    u"{term}",
    u"{week}",
    u"{n}",
};

template <typename OnFormat, typename OnToken>
void forEachClockSegment(const QString& pattern, OnFormat&& onFormat, OnToken&& onToken)
{
    qsizetype pos = 0;
    while (pos < pattern.size()) {
        qsizetype hit = -1;
        size_t chosen = 0;
        for (size_t i = 0; i < kClockTokens.size(); ++i) {
            const qsizetype idx = pattern.indexOf(kClockTokens[i], pos);
            if (idx >= 0 && (hit < 0 || idx < hit)) {
                hit = idx;
                chosen = i;
            }
        }
        if (hit < 0) {
            onFormat(QStringView(pattern).mid(pos));
            break;
        }
        const auto token = kClockTokens[chosen];
        const bool quoted = hit > pos && pattern.at(hit - 1) == u'\''
            && hit + token.size() < pattern.size() && pattern.at(hit + token.size()) == u'\'';
        const qsizetype segEnd = quoted ? hit - 1 : hit;
        if (segEnd > pos)
            onFormat(QStringView(pattern).mid(pos, segEnd - pos));
        onToken(chosen);
        pos = hit + token.size() + (quoted ? 1 : 0);
    }
}
} // namespace

QString Planner::clockText(const QDateTime& now, const QString& pattern)
{
    const QLocale loc;
    const QDate d = now.date();
    const Moon m = lunar(d);
    const std::array<QString, kClockTokens.size()> values {
        moonName(m, false),
        moonName(m, true),
        festival(d),
        termName(d),
        weekLabel(d),
        u"\n"_s,
    };
    QString result;
    bool hadEmpty = false;
    bool hadNewline = false;
    forEachClockSegment(
        pattern,
        [&](QStringView segment) { result += loc.toString(now, segment); },
        [&](size_t index) {
            const QString& value = values[index];
            if (value.isEmpty())
                hadEmpty = true;
            else if (value == u"\n"_s)
                hadNewline = true;
            result += value;
        });
    if (hadNewline) {
        const auto rawLines = result.split(u'\n');
        QStringList cleanLines;
        cleanLines.reserve(rawLines.size());
        for (const auto& seg : rawLines) {
            const QString s = seg.simplified();
            if (!s.isEmpty())
                cleanLines << s;
        }
        result = cleanLines.join(u'\n');
    } else if (hadEmpty) {
        result = result.simplified();
    }
    return result;
}

QString Planner::clockPreviewNoteAt(const QDateTime& now, const QString& top, const QString& bottom)
{
    const QString topTrimmed = top.trimmed();
    const QString bottomTrimmed = bottom.trimmed();
    const bool topFestival = topTrimmed.contains(u"{festival}"_s);
    const bool bottomFestival = bottomTrimmed.contains(u"{festival}"_s);
    const bool topTerm = topTrimmed.contains(u"{term}"_s);
    const bool bottomTerm = bottomTrimmed.contains(u"{term}"_s);
    const bool usesFestival = topFestival || bottomFestival;
    const bool usesTerm = topTerm || bottomTerm;
    if (!usesFestival && !usesTerm)
        return {};
    const QDate d = now.date();
    const bool visibleToday = usesFestival ? (!festival(d).isEmpty() && (!usesTerm || !termName(d).isEmpty()))
                                           : !termName(d).isEmpty();
    if (visibleToday)
        return {};
    QDate sampleDate;
    for (int offset = 1; offset <= 366; ++offset) {
        const QDate candidate = d.addDays(offset);
        const bool match = usesFestival ? !namedFestivals(candidate).isEmpty() : term(candidate) >= 0;
        if (match) {
            sampleDate = candidate;
            break;
        }
    }
    if (!sampleDate.isValid())
        return {};
    const QDateTime sample(sampleDate, now.time());
    QStringList parts;
    const auto appendLine = [&](const QString& pattern) {
        const QString formatted = clockText(sample, pattern).replace(u'\n', u' ').simplified();
        if (!formatted.isEmpty())
            parts << formatted;
    };
    if (topFestival || (!usesFestival && topTerm))
        appendLine(topTrimmed);
    if (bottomFestival || (!usesFestival && bottomTerm))
        appendLine(bottomTrimmed);
    if (parts.isEmpty())
        return {};
    return usesFestival ? tr("节日示例：%1").arg(parts.join(u" · "_s)) : tr("节气示例：%1").arg(parts.join(u" · "_s));
}

bool Planner::clockShowsSeconds(const QString& pattern)
{
    bool shows = false;
    forEachClockSegment(
        pattern,
        [&](QStringView segment) {
            if (shows)
                return;
            bool inQuote = false;
            for (QChar ch : segment) {
                if (ch == u'\'') {
                    inQuote = !inQuote;
                } else if (!inQuote && (ch == u's' || ch == u'z')) {
                    shows = true;
                    return;
                }
            }
        },
        [](size_t) {});
    return shows;
}

int Planner::clockRefreshIntervalMs(const QString& top, const QString& bottom)
{
    return (clockShowsSeconds(top) || clockShowsSeconds(bottom)) ? 1000 : 30000;
}

QVariantMap Planner::month() const
{
    const QDate first(selected.year(), selected.month(), 1);
    const auto start = first.addDays(1 - first.dayOfWeek());
    QSet<QDate> marks;
    bool hasSelectedEvents = false;
    for (const auto& e : events) {
        marks.insert(e.next(start));
        if (e.next(selected) == selected)
            hasSelectedEvents = true;
    }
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
            {u"shift"_s, int(shiftOf(d))}});
    }
    QStringList subParts {tr("农历 %1").arg(moonName(lunar(selected), true)), weekLabel(selected)};
    for (const auto& name : festivals(selected))
        subParts << name;
    const Shift selShift = shiftOf(selected);
    if (selShift == Off || selShift == Work)
        subParts << (selShift == Off ? tr("放假") : tr("补班"));
    const qint64 delta = today.daysTo(selected);
    if (delta > 0)
        subParts << tr("%1 天后").arg(delta);
    else if (delta < 0)
        subParts << tr("%1 天前").arg(-delta);

    return {{u"days"_s, days}, {u"weeks"_s, weeks}, {u"week"_s, week}, {u"selected"_s, iso(selected)},
        {u"today"_s, iso(today)}, {u"year"_s, selected.year()}, {u"monthNum"_s, selected.month()},
        {u"todayYear"_s, today.year()}, {u"todayMonth"_s, today.month()}, {u"isToday"_s, selected == today},
        {u"isTodayMonth"_s, selected.year() == today.year() && selected.month() == today.month()},
        {u"hasSelectedEvents"_s, hasSelectedEvents},
        {u"selectedTitle"_s, selectedHeaderTitle(selected, today)},
        {u"selectedSub"_s, subParts.join(u" · "_s)},
        {u"title"_s,
            QLocale().language() == QLocale::Chinese
                ? QLocale().toString(first, u"yyyy年M月"_s)
                : QLocale().standaloneMonthName(first.month()) + u' ' + QString::number(first.year())},
        {u"label"_s, describe(iso(selected))}, {u"known"_s, shiftOf(first) != Unknown}};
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
        row.insert(u"milestone"_s, e.milestone(d));
        row.insert(u"lunarLabel"_s,
            e.moon ? (QLocale().language() == QLocale::Chinese ? moonName(lunar(e.date), true)
                                                               : tr("农历 %1").arg(moonName(lunar(e.date), true)))
                   : QString());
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

QVariantList Planner::dueAlerts() const
{
    return dueAlertsAt(lastNow.isValid() ? lastNow : QDateTime::currentDateTime());
}

QVariantList Planner::dueAlertsAt(const QDateTime& now) const
{
    QList<ActiveAlert> ready;
    for (const auto& a : alerts) {
        if (a.isDue(now))
            ready.append(a);
    }
    std::stable_sort(ready.begin(), ready.end(), [](const ActiveAlert& a, const ActiveAlert& b) {
        return std::tuple(a.targetDate, a.time) < std::tuple(b.targetDate, b.time);
    });
    const QDate refDay = now.isValid() ? now.date() : today;
    QVariantList result;
    result.reserve(ready.size());
    for (const auto& a : ready) {
        const qint64 days = refDay.daysTo(a.targetDate);
        const QString lunarLabel = a.moon
            ? (QLocale().language() == QLocale::Chinese ? moonName(lunar(a.eventDate), true)
                                                        : tr("农历 %1").arg(moonName(lunar(a.eventDate), true)))
            : QString();
        const QString dayPart = days == 0
            ? tr("今天")
            : days > 0 ? tr("%1 天后 (%2)").arg(days).arg(a.targetDate.toString(u"MM-dd"_s))
                       : tr("已过 %1 天 (%2)").arg(-days).arg(a.targetDate.toString(u"MM-dd"_s));
        QStringList meta {dayPart};
        if (!lunarLabel.isEmpty())
            meta << lunarLabel;
        meta << a.time.toString(u"HH:mm"_s);
        const Event stub {a.title, a.eventDate, a.kind, a.moon};
        result.append(QVariantMap {
            {u"id"_s, a.id},
            {u"title"_s, a.title},
            {u"targetDate"_s, iso(a.targetDate)},
            {u"kind"_s, a.kind},
            {u"time"_s, a.time.toString(u"HH:mm"_s)},
            {u"days"_s, days},
            {u"milestone"_s, stub.milestone(a.targetDate)},
            {u"lunarLabel"_s, lunarLabel},
            {u"whenLabel"_s, meta.join(u" · "_s)},
        });
    }
    return result;
}

QDateTime Planner::nextAlertWake(const QDateTime& now) const
{
    QDateTime earliest;
    for (const auto& a : alerts) {
        if (a.snoozeUntil.isValid() && a.snoozeUntil > now
            && (!earliest.isValid() || a.snoozeUntil < earliest)) {
            earliest = a.snoozeUntil;
        }
    }
    return earliest;
}
} // namespace ws::calendar
