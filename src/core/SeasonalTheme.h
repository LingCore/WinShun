#pragma once

#include <QDate>
#include <QString>

namespace ws::seasonal {

// Stored mode in Settings::seasonalTheme (Appearance/SeasonalTheme):
// "auto"      — automatically enables Christmas / Spring Festival during their windows
// "off"       — never shows seasonal decorations
// "christmas" — preview / force Christmas decorations
// "spring"    — preview / force Spring Festival decorations
QString normalizeMode(const QString& mode);

// Returns the Chinese New Year's Day (正月初一) Gregorian date for the given
// year (2025..2050), or an invalid QDate outside that range.
QDate springFestivalDay(int year);

// Holiday active on a specific date when mode is "auto":
// - "christmas": Dec 20 .. Dec 26 (inclusive)
// - "spring":    7 days before 正月初一 (小年) .. 14 days after 正月初一 (正月十五 元宵)
// - "":          none
QString holidayForDate(const QDate& date);

// Resolved active holiday for the given mode and date: "" | "christmas" | "spring".
QString activeHoliday(const QString& mode, const QDate& date = QDate::currentDate());

// Unique season key for a holiday on `date`, e.g. "christmas-2026" or "spring-2027".
// Used to remember whether the first-open prompt has already been shown for this holiday season.
// Returns empty string if `holiday` is empty or `date` is invalid.
QString holidayKey(const QString& holiday, const QDate& date = QDate::currentDate());

} // namespace ws::seasonal
