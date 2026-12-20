#include "SeasonalTheme.h"

#include <array>

namespace ws::seasonal {

namespace {

using namespace Qt::StringLiterals;

struct CnyDate {
    int year;
    int month;
    int day;
};

// Gregorian dates of Chinese New Year's Day (正月初一), 2025–2050.
constexpr std::array<CnyDate, 26> kSpringFestivalDays = {{
    {2025, 1, 29},
    {2026, 2, 17},
    {2027, 2, 6},
    {2028, 1, 26},
    {2029, 2, 13},
    {2030, 2, 3},
    {2031, 1, 23},
    {2032, 2, 11},
    {2033, 1, 31},
    {2034, 2, 19},
    {2035, 2, 8},
    {2036, 1, 28},
    {2037, 2, 15},
    {2038, 2, 4},
    {2039, 1, 24},
    {2040, 2, 12},
    {2041, 2, 1},
    {2042, 1, 22},
    {2043, 2, 10},
    {2044, 1, 30},
    {2045, 2, 17},
    {2046, 2, 6},
    {2047, 1, 26},
    {2048, 2, 14},
    {2049, 2, 2},
    {2050, 1, 23},
}};

// Spring Festival window: 7 days before 正月初一 (小年) through 正月十五 (元宵节).
constexpr int kSpringDaysBefore = 7;
constexpr int kSpringDaysAfter = 14;

} // namespace

QString normalizeMode(const QString& mode)
{
    const QString trimmed = mode.trimmed().toLower();
    if (trimmed == u"off" || trimmed == u"christmas" || trimmed == u"spring")
        return trimmed;
    return u"auto"_s;
}

QDate springFestivalDay(int year)
{
    for (const CnyDate& entry : kSpringFestivalDays) {
        if (entry.year == year)
            return QDate(entry.year, entry.month, entry.day);
    }
    return {};
}

QString holidayForDate(const QDate& date)
{
    if (!date.isValid())
        return {};

    // Christmas: Dec 20 .. Dec 26.
    if (date.month() == 12 && date.day() >= 20 && date.day() <= 26)
        return u"christmas"_s;

    // Spring Festival: check current year and adjacent year (handles late-Jan
    // Chinese New Year whose 7-day lead-in starts in mid-Jan, or early-Jan edge).
    for (const int y : {date.year(), date.year() + 1}) {
        const QDate cny = springFestivalDay(y);
        if (!cny.isValid())
            continue;
        if (date >= cny.addDays(-kSpringDaysBefore) && date <= cny.addDays(kSpringDaysAfter))
            return u"spring"_s;
    }
    return {};
}

QString activeHoliday(const QString& mode, const QDate& date)
{
    const QString normalized = normalizeMode(mode);
    if (normalized == u"off")
        return {};
    if (normalized == u"christmas" || normalized == u"spring")
        return normalized;
    return holidayForDate(date);
}

QString holidayKey(const QString& holiday, const QDate& date)
{
    if (holiday.isEmpty() || !date.isValid())
        return {};
    int seasonYear = date.year();
    if (holiday == u"spring") {
        // Normalize to the Gregorian year of 正月初一 so a late-Dec lead-in shares the same key.
        for (const int y : {date.year(), date.year() + 1}) {
            const QDate cny = springFestivalDay(y);
            if (cny.isValid() && date >= cny.addDays(-kSpringDaysBefore) && date <= cny.addDays(kSpringDaysAfter)) {
                seasonYear = y;
                break;
            }
        }
    }
    return holiday + u'-' + QString::number(seasonYear);
}

} // namespace ws::seasonal
