// Converts a decimal monetary string (e.g. "123.02", "¥1,234.50") into standard
// Chinese financial uppercase RMB (人民币大写, e.g. "壹佰贰拾叁元零贰分"),
// following PBOC 支付结算办法 rules. Pure decimal-string arithmetic (no double)
// so fractional cents never drift; header-only for standalone C++ plugins.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace winshun {

enum class ChineseAmountError {
    None,
    Invalid,
    TooManyDecimals,
    TooLarge,
};

struct ChineseAmountResult {
    std::string text; // UTF-8 uppercase RMB when error == None
    ChineseAmountError error = ChineseAmountError::None;

    bool ok() const noexcept { return error == ChineseAmountError::None; }
};

namespace detail {

inline bool startsWith(std::string_view s, std::string_view prefix) noexcept
{
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

inline bool endsWith(std::string_view s, std::string_view suffix) noexcept
{
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

inline bool startsWithIgnoreAsciiCase(std::string_view s, std::string_view prefix) noexcept
{
    if (s.size() < prefix.size())
        return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        unsigned char a = static_cast<unsigned char>(s[i]);
        unsigned char b = static_cast<unsigned char>(prefix[i]);
        if (a >= 'A' && a <= 'Z')
            a = static_cast<unsigned char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = static_cast<unsigned char>(b - 'A' + 'a');
        if (a != b)
            return false;
    }
    return true;
}

inline bool endsWithIgnoreAsciiCase(std::string_view s, std::string_view suffix) noexcept
{
    if (s.size() < suffix.size())
        return false;
    return startsWithIgnoreAsciiCase(s.substr(s.size() - suffix.size()), suffix);
}

inline std::string_view trimSpaces(std::string_view s) noexcept
{
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.front());
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            s.remove_prefix(1);
        } else if (startsWith(s, "\xC2\xA0")) { // U+00A0 NBSP
            s.remove_prefix(2);
        } else if (startsWith(s, "\xE3\x80\x80")) { // U+3000 fullwidth space
            s.remove_prefix(3);
        } else {
            break;
        }
    }
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.back());
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            s.remove_suffix(1);
        } else if (endsWith(s, "\xC2\xA0")) {
            s.remove_suffix(2);
        } else if (endsWith(s, "\xE3\x80\x80")) {
            s.remove_suffix(3);
        } else {
            break;
        }
    }
    return s;
}

inline bool stripCurrencyPrefix(std::string_view& s) noexcept
{
    constexpr std::string_view kExact[] = {
        "\xC2\xA5",             // ¥ U+00A5
        "\xEF\xBF\xA5",         // ￥ U+FFE5
        "\xE4\xBA\xBA\xE6\xB0\x91\xE5\xB8\x81", // 人民币
    };
    for (const std::string_view p : kExact) {
        if (startsWith(s, p)) {
            s.remove_prefix(p.size());
            s = trimSpaces(s);
            return true;
        }
    }
    constexpr std::string_view kAscii[] = {"rmb", "cny"};
    for (const std::string_view p : kAscii) {
        if (startsWithIgnoreAsciiCase(s, p)) {
            s.remove_prefix(p.size());
            s = trimSpaces(s);
            return true;
        }
    }
    return false;
}

inline bool stripSign(std::string_view& s, bool& negative) noexcept
{
    if (startsWith(s, "-")) {
        negative = true;
        s.remove_prefix(1);
    } else if (startsWith(s, "+")) {
        s.remove_prefix(1);
    } else if (startsWith(s, "\xEF\xBC\x8D") || startsWith(s, "\xE2\x88\x92")) { // － / −
        negative = true;
        s.remove_prefix(3);
    } else if (startsWith(s, "\xEF\xBC\x8B")) { // ＋
        s.remove_prefix(3);
    } else {
        return false;
    }
    s = trimSpaces(s);
    return true;
}

inline void stripUnitSuffix(std::string_view& s) noexcept
{
    constexpr std::string_view kExact[] = {
        "\xE5\x85\x83", // 元
        "\xE5\x9C\x86", // 圆
        "\xE5\x9D\x97", // 块
    };
    for (const std::string_view u : kExact) {
        if (endsWith(s, u)) {
            s.remove_suffix(u.size());
            s = trimSpaces(s);
            return;
        }
    }
    constexpr std::string_view kAscii[] = {"rmb", "cny"};
    for (const std::string_view u : kAscii) {
        if (endsWithIgnoreAsciiCase(s, u)) {
            s.remove_suffix(u.size());
            s = trimSpaces(s);
            return;
        }
    }
}

// Formats a 1..4 digit non-zero decimal string ("1".."9999") using financial digits.
inline std::string formatSection4(std::string_view digits)
{
    static constexpr const char* kDigit[10] = {
        "\xE9\x9B\xB6", // 零
        "\xE5\xA3\xB9", // 壹
        "\xE8\xB4\xB0", // 贰
        "\xE5\x8F\x81", // 叁
        "\xE8\x82\x86", // 肆
        "\xE4\xBC\x8D", // 伍
        "\xE9\x99\x86", // 陆
        "\xE6\x9F\x92", // 柒
        "\xE6\x8D\x8C", // 捌
        "\xE7\x8E\x96", // 玖
    };
    static constexpr const char* kUnit[4] = {
        "",
        "\xE6\x8B\xBE", // 拾
        "\xE4\xBD\xB0", // 佰
        "\xE4\xBB\x9F", // 仟
    };
    std::string out;
    bool pendingZero = false;
    const std::size_t n = digits.size();
    for (std::size_t i = 0; i < n; ++i) {
        const int d = digits[i] - '0';
        const std::size_t pos = n - 1 - i;
        if (d == 0) {
            pendingZero = true;
        } else {
            if (pendingZero && !out.empty())
                out += kDigit[0];
            pendingZero = false;
            out += kDigit[d];
            out += kUnit[pos];
        }
    }
    return out;
}

inline std::string_view stripLeadingZeros(std::string_view s) noexcept
{
    while (!s.empty() && s.front() == '0')
        s.remove_prefix(1);
    return s;
}

// Formats a 1..8 digit non-zero integer string (up to 99,999,999).
inline std::string formatSection8(std::string_view digits)
{
    digits = stripLeadingZeros(digits);
    if (digits.empty())
        return {};
    if (digits.size() <= 4)
        return formatSection4(digits);
    const std::size_t split = digits.size() - 4;
    const std::string_view high = digits.substr(0, split);
    const std::string_view lowRaw = digits.substr(split);
    const std::string_view low = stripLeadingZeros(lowRaw);
    std::string out = formatSection4(high);
    out += "\xE4\xB8\x87"; // 万
    if (!low.empty()) {
        if (lowRaw.front() == '0')
            out += "\xE9\x9B\xB6"; // 零
        out += formatSection4(low);
    }
    return out;
}

// Formats a 1..16 digit non-zero integer string (up to 9999 万亿).
inline std::string formatInteger(std::string_view digits)
{
    digits = stripLeadingZeros(digits);
    if (digits.empty())
        return {};
    if (digits.size() <= 8)
        return formatSection8(digits);
    const std::size_t split = digits.size() - 8;
    const std::string_view high = digits.substr(0, split);
    const std::string_view lowRaw = digits.substr(split);
    const std::string_view low = stripLeadingZeros(lowRaw);
    std::string out = formatSection8(high);
    out += "\xE4\xBA\xBF"; // 亿
    if (!low.empty()) {
        if (lowRaw.front() == '0')
            out += "\xE9\x9B\xB6"; // 零
        out += formatSection8(low);
    }
    return out;
}

} // namespace detail

inline ChineseAmountResult toChineseAmount(std::string_view raw)
{
    constexpr std::size_t kMaxIntDigits = 16; // up to 9999 万亿
    static constexpr const char* kDigit[10] = {
        "\xE9\x9B\xB6", // 零
        "\xE5\xA3\xB9", // 壹
        "\xE8\xB4\xB0", // 贰
        "\xE5\x8F\x81", // 叁
        "\xE8\x82\x86", // 肆
        "\xE4\xBC\x8D", // 伍
        "\xE9\x99\x86", // 陆
        "\xE6\x9F\x92", // 柒
        "\xE6\x8D\x8C", // 捌
        "\xE7\x8E\x96", // 玖
    };

    std::string_view s = detail::trimSpaces(raw);
    if (s.empty())
        return {{}, ChineseAmountError::Invalid};

    bool negative = false;
    bool hasSign = detail::stripSign(s, negative);
    if (detail::stripCurrencyPrefix(s) && !hasSign)
        hasSign = detail::stripSign(s, negative);
    detail::stripUnitSuffix(s);
    if (s.empty())
        return {{}, ChineseAmountError::Invalid};

    // Normalize fullwidth digits / decimal point and validate characters.
    std::string norm;
    norm.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if ((c >= '0' && c <= '9') || c == '.' || c == ',') {
            norm.push_back(static_cast<char>(c));
            ++i;
        } else if (i + 2 < s.size() && c == 0xEF && static_cast<unsigned char>(s[i + 1]) == 0xBC) {
            const unsigned char lo = static_cast<unsigned char>(s[i + 2]);
            if (lo >= 0x90 && lo <= 0x99) { // ０..９
                norm.push_back(static_cast<char>('0' + (lo - 0x90)));
                i += 3;
            } else if (lo == 0x8E) { // ．
                norm.push_back('.');
                i += 3;
            } else {
                return {{}, ChineseAmountError::Invalid};
            }
        } else {
            return {{}, ChineseAmountError::Invalid};
        }
    }

    const std::size_t dot = norm.find('.');
    if (dot != std::string::npos && norm.find('.', dot + 1) != std::string::npos)
        return {{}, ChineseAmountError::Invalid};

    const std::string_view intRaw = dot == std::string::npos ? std::string_view(norm) : std::string_view(norm).substr(0, dot);
    std::string_view fracRaw = dot == std::string::npos ? std::string_view() : std::string_view(norm).substr(dot + 1);
    if (fracRaw.find(',') != std::string_view::npos)
        return {{}, ChineseAmountError::Invalid};

    // Validate optional thousands grouping commas in integer part.
    std::string intDigits;
    intDigits.reserve(intRaw.size());
    if (intRaw.find(',') != std::string_view::npos) {
        std::size_t pos = 0;
        bool firstGroup = true;
        while (pos <= intRaw.size()) {
            const std::size_t next = intRaw.find(',', pos);
            const std::string_view group = next == std::string_view::npos ? intRaw.substr(pos) : intRaw.substr(pos, next - pos);
            if (firstGroup) {
                if (group.empty() || group.size() > 3)
                    return {{}, ChineseAmountError::Invalid};
                firstGroup = false;
            } else if (group.size() != 3) {
                return {{}, ChineseAmountError::Invalid};
            }
            intDigits.append(group);
            if (next == std::string_view::npos)
                break;
            pos = next + 1;
        }
    } else {
        intDigits.assign(intRaw);
    }

    if (intDigits.empty() && fracRaw.empty())
        return {{}, ChineseAmountError::Invalid};
    // Require at least one digit before '.' if '.' is present? Accept ".5" too as 0.5, reject bare "." (caught above).

    // Strip exact trailing zeros from the fractional part (e.g. "123.0200" -> "123.02").
    while (!fracRaw.empty() && fracRaw.back() == '0')
        fracRaw.remove_suffix(1);
    if (fracRaw.size() > 2)
        return {{}, ChineseAmountError::TooManyDecimals};

    const std::string_view intTrimmed = detail::stripLeadingZeros(intDigits);
    if (intTrimmed.size() > kMaxIntDigits)
        return {{}, ChineseAmountError::TooLarge};

    const int jiao = fracRaw.size() >= 1 ? (fracRaw[0] - '0') : 0;
    const int fen = fracRaw.size() >= 2 ? (fracRaw[1] - '0') : 0;

    if (intTrimmed.empty() && jiao == 0 && fen == 0)
        return {"\xE9\x9B\xB6\xE5\x85\x83\xE6\x95\xB4", ChineseAmountError::None}; // 零元整

    std::string out;
    if (negative)
        out += "\xE8\xB4\x9F"; // 负

    if (!intTrimmed.empty()) {
        out += detail::formatInteger(intTrimmed);
        out += "\xE5\x85\x83"; // 元
        if (jiao == 0 && fen == 0) {
            out += "\xE6\x95\xB4"; // 整
        } else if (jiao > 0 && fen == 0) {
            out += kDigit[jiao];
            out += "\xE8\xA7\x92\xE6\x95\xB4"; // 角整
        } else if (jiao == 0 && fen > 0) {
            out += kDigit[0]; // 零
            out += kDigit[fen];
            out += "\xE5\x88\x86"; // 分
        } else {
            out += kDigit[jiao];
            out += "\xE8\xA7\x92"; // 角
            out += kDigit[fen];
            out += "\xE5\x88\x86"; // 分
        }
    } else {
        if (jiao > 0 && fen == 0) {
            out += kDigit[jiao];
            out += "\xE8\xA7\x92\xE6\x95\xB4"; // 角整
        } else if (jiao == 0 && fen > 0) {
            out += kDigit[fen];
            out += "\xE5\x88\x86"; // 分
        } else {
            out += kDigit[jiao];
            out += "\xE8\xA7\x92"; // 角
            out += kDigit[fen];
            out += "\xE5\x88\x86"; // 分
        }
    }

    return {std::move(out), ChineseAmountError::None};
}

} // namespace winshun
