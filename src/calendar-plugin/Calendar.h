#pragma once

#include <QDateTime>

namespace ws::calendar {
struct Year {
    unsigned char start, leap;
    unsigned short months;
    unsigned char terms[12];
    int length(int index) const { return 29 + ((months >> index) & 1); }
};
inline constexpr Year years[] = {
#include "Almanac.inc"
};

struct Moon {
    int year = 0, month = 0, day = 0;
    bool leap = false;
    bool operator==(const Moon&) const = default;
};

inline Moon lunar(QDate d)
{
    if (d < QDate(1901, 1, 1) || d.year() > 2101)
        return {};
    int y = d.year();
    if (d.dayOfYear() <= years[y - 1900].start)
        --y;
    const Year& info = years[y - 1900];
    auto days = QDate(y, 1, 1).daysTo(d) - info.start;
    for (int i = 0; i < (info.leap ? 13 : 12); ++i) {
        if (days < info.length(i))
            return {y, i + 1 - int(info.leap && i >= info.leap), int(days + 1), info.leap && i == info.leap};
        days -= info.length(i);
    }
    return {};
}

// A leap-month birthday uses the ordinary month when that leap month is absent.
// Both calendars clamp an absent last day to the last day of the month.
inline QDate occurrence(Moon m, int y)
{
    if (y < 1900 || y > 2101 || !m.month)
        return {};
    const Year& info = years[y - 1900];
    const int index = m.month - 1 + int(info.leap && (info.leap < m.month || (info.leap == m.month && m.leap)));
    int days = info.start;
    for (int i = 0; i < index; ++i)
        days += info.length(i);
    return QDate(y, 1, 1).addDays(days + qMin(m.day, info.length(index)) - 1);
}

inline int term(QDate d)
{
    if (d.year() < 1900 || d.year() > 2101)
        return -1;
    const auto pair = years[d.year() - 1900].terms[d.month() - 1];
    const int first = (d.month() - 1) * 2;
    return d.day() == (pair >> 4) + 1 ? first : d.day() == (pair & 15) + 16 ? first + 1 : -1;
}

enum Shift { Unknown, Ordinary, Off, Work };

// State Council notices, 国办发明电〔2025〕7号 and 2026-11-05.
// https://www.beijing.gov.cn/cs/gncs/zcwj/202603/t20260327_4568275.html
// https://www.gov.cn/zhengce/zhengceku/202611/content_7085102.htm
inline Shift shift(QDate d)
{
    const int md = d.month() * 100 + d.day();
    if (d.year() == 2026) {
        if (md == 104 || md == 214 || md == 228 || md == 509 || md == 920 || md == 1010)
            return Work;
        if (md <= 103 || (215 <= md && md <= 223) || (404 <= md && md <= 406) || (501 <= md && md <= 505)
            || (619 <= md && md <= 621) || (925 <= md && md <= 927) || (1001 <= md && md <= 1007))
            return Off;
    } else if (d.year() == 2027) {
        if (md == 131 || md == 214 || md == 508 || md == 926 || md == 1009)
            return Work;
        if (md <= 103 || (205 <= md && md <= 213) || (403 <= md && md <= 405) || (501 <= md && md <= 505) || md == 609
            || md == 915 || (1001 <= md && md <= 1007))
            return Off;
    } else
        return Unknown;
    return Ordinary;
}

enum Kind { Countdown, Birthday, Anniversary };
struct Event {
    QString title;
    QDate date;
    int kind = Countdown;
    bool moon = false;
    int lead = 0;
    QTime time {9, 0};
    QDate sent {};

    QDate next(QDate from) const
    {
        if (date >= from)
            return date;
        if (kind == Countdown)
            return {};
        if (!moon) {
            auto d = date.addYears(from.year() - date.year());
            return d >= from ? d : date.addYears(from.year() + 1 - date.year());
        }
        const auto m = lunar(date);
        const int y = lunar(from).year;
        auto d = occurrence(m, y);
        return d >= from ? d : occurrence(m, y + 1);
    }

    QDate due(QDate today, QTime now) const
    {
        const auto d = next(today);
        if (lead < 0 || !d.isValid() || d <= sent)
            return {};
        const auto notify = d.addDays(-lead);
        return today > notify || (today == notify && now >= time) ? d : QDate();
    }
};
} // namespace ws::calendar
