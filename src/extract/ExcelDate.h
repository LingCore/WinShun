#pragma once

// Excel date/time number-format recognition and serial-number formatting, plus
// tiny UTF-16/cell-text helpers shared by the spreadsheet table parsers
// (Ooxml.cpp, Xls.cpp, Markup.cpp). Qt-free.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace ws::extract {

enum class ExcelDateKind : std::uint8_t {
    None,
    Date,
    Time,
    DateTime,
};

// ECMA-376 §18.8.30 + BIFF8 CJK built-in number formats.
inline ExcelDateKind builtInExcelDateKind(std::uint32_t numFmtId) noexcept
{
    switch (numFmtId) {
    case 14:
    case 15:
    case 16:
    case 17:
    case 27:
    case 28:
    case 29:
    case 30:
    case 31:
    case 36:
    case 50:
    case 51:
    case 52:
    case 53:
    case 54:
    case 55:
    case 56:
    case 57:
    case 58:
        return ExcelDateKind::Date;
    case 18:
    case 19:
    case 20:
    case 21:
    case 32:
    case 33:
    case 45:
    case 46:
    case 47:
        return ExcelDateKind::Time;
    case 22:
        return ExcelDateKind::DateTime;
    default:
        return ExcelDateKind::None;
    }
}

inline ExcelDateKind excelDateKindForFormat(std::string_view code) noexcept
{
    // Inspect the positive (first) section before any ';'.
    if (const std::size_t semi = code.find(';'); semi != std::string_view::npos)
        code = code.substr(0, semi);
    bool hasDate = false;
    bool hasTime = false;
    bool inQuotes = false;
    for (std::size_t i = 0; i < code.size(); ++i) {
        const char ch = code[i];
        if (ch == '"') {
            inQuotes = !inQuotes;
            continue;
        }
        if (inQuotes) {
            // CJK date literals inside quotes ("年", "月", "日").
            if (i + 2 < code.size()) {
                const std::string_view tri = code.substr(i, 3);
                if (tri == "\xE5\xB9\xB4" || tri == "\xE6\x9C\x88" || tri == "\xE6\x97\xA5")
                    hasDate = true;
            }
            continue;
        }
        if (ch == '\\' || ch == '_' || ch == '*') {
            ++i; // skip escaped or padding character
            continue;
        }
        if (ch == '[') {
            const std::size_t close = code.find(']', i + 1);
            if (close == std::string_view::npos)
                break;
            const std::string_view inner = code.substr(i + 1, close - i - 1);
            if (inner == "h" || inner == "hh" || inner == "H" || inner == "HH"
                || inner == "m" || inner == "mm" || inner == "M" || inner == "MM"
                || inner == "s" || inner == "ss" || inner == "S" || inner == "SS")
                hasTime = true;
            i = close;
            continue;
        }
        if (i + 2 < code.size()) {
            const std::string_view tri = code.substr(i, 3);
            if (tri == "\xE5\xB9\xB4" || tri == "\xE6\x9C\x88" || tri == "\xE6\x97\xA5") {
                hasDate = true;
                i += 2;
                continue;
            }
        }
        const char lo = (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
        if (lo == 'y' || lo == 'd')
            hasDate = true;
        else if (lo == 'h' || lo == 's')
            hasTime = true;
        else if (lo == 'm') {
            // 'm' is month unless right next to h/s; treating lone m as date when y/d absent is handled below.
            if (!hasTime)
                hasDate = true;
        }
    }
    if (hasDate && hasTime)
        return ExcelDateKind::DateTime;
    if (hasDate)
        return ExcelDateKind::Date;
    if (hasTime)
        return ExcelDateKind::Time;
    return ExcelDateKind::None;
}

// Howard Hinnant's civil-from-days algorithm: days since 1970-01-01 -> (year, month, day).
inline void civilFromUnixDays(std::int64_t z, int& year, unsigned& month, unsigned& day) noexcept
{
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097); // [0, 146096]
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; // [0, 399]
    const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100); // [0, 365]
    const unsigned mp = (5 * doy + 2) / 153; // [0, 11]
    day = doy - (153 * mp + 2) / 5 + 1; // [1, 31]
    month = mp < 10 ? mp + 3 : mp - 9; // [1, 12]
    year = static_cast<int>(y + (month <= 2 ? 1 : 0));
}

inline std::optional<std::string> formatExcelDate(double serial, bool date1904, ExcelDateKind kind)
{
    if (kind == ExcelDateKind::None || !std::isfinite(serial) || serial < 0.0 || serial > 2958465.99999)
        return std::nullopt;
    double whole = std::floor(serial);
    double frac = serial - whole;
    std::int64_t dayCount = static_cast<std::int64_t>(whole);
    std::int64_t secs = static_cast<std::int64_t>(std::llround(frac * 86400.0));
    if (secs >= 86400) {
        secs -= 86400;
        ++dayCount;
    } else if (secs < 0) {
        secs = 0;
    }
    const int hh = static_cast<int>(secs / 3600);
    const int mm = static_cast<int>((secs % 3600) / 60);
    const int ss = static_cast<int>(secs % 60);

    char buf[32];
    if (kind == ExcelDateKind::Time) {
        if (ss != 0)
            std::snprintf(buf, sizeof buf, "%02d:%02d:%02d", hh, mm, ss);
        else
            std::snprintf(buf, sizeof buf, "%02d:%02d", hh, mm);
        return std::string(buf);
    }

    int year = 1900;
    unsigned month = 1;
    unsigned day = 1;
    if (!date1904 && dayCount == 60) {
        // Excel's historical 1900-02-29 leap-day bug.
        year = 1900;
        month = 2;
        day = 29;
    } else {
        std::int64_t unixDays = 0;
        if (date1904) {
            unixDays = dayCount - 24107; // 1904-01-01 is 24107 days before 1970-01-01
        } else {
            if (dayCount < 1)
                return std::nullopt;
            unixDays = dayCount >= 61 ? (dayCount - 25569) : (dayCount - 25568);
        }
        civilFromUnixDays(unixDays, year, month, day);
    }

    if (kind == ExcelDateKind::DateTime || secs != 0) {
        if (ss != 0)
            std::snprintf(buf, sizeof buf, "%04d-%02u-%02u %02d:%02d:%02d", year, month, day, hh, mm, ss);
        else
            std::snprintf(buf, sizeof buf, "%04d-%02u-%02u %02d:%02d", year, month, day, hh, mm);
    } else {
        std::snprintf(buf, sizeof buf, "%04d-%02u-%02u", year, month, day);
    }
    return std::string(buf);
}

inline void appendUtf8CodePoint(std::string& out, char32_t cp)
{
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        cp = 0xFFFD;
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

inline std::string utf16ToUtf8(std::u16string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        char32_t cp = s[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            ++i;
        }
        appendUtf8CodePoint(out, cp);
    }
    return out;
}

inline std::string cleanCellText(std::string_view raw)
{
    std::string out;
    out.reserve(raw.size());
    for (const char ch : raw) {
        if (ch == '\r' || ch == '\n' || ch == '\t')
            out.push_back(' ');
        else if (static_cast<unsigned char>(ch) >= 0x20)
            out.push_back(ch);
    }
    std::size_t start = 0;
    while (start < out.size() && out[start] == ' ')
        ++start;
    std::size_t end = out.size();
    while (end > start && out[end - 1] == ' ')
        --end;
    if (start == 0 && end == out.size())
        return out;
    return out.substr(start, end - start);
}

} // namespace ws::extract
