#include "CalcSelection.h"

#include "Calc.h"

#include <algorithm>
#include <string_view>

namespace tools::calc {

namespace {

constexpr std::string_view kBlanks = " \t";

std::string_view trimmed(std::string_view s)
{
    const std::size_t from = s.find_first_not_of(kBlanks);
    return from == std::string_view::npos ? std::string_view() : s.substr(from, s.find_last_not_of(kBlanks) - from + 1);
}

// A web page's no-break spaces are blanks as any other.
std::string withPlainBlanks(std::string s)
{
    for (std::size_t at = 0; (at = s.find("\xC2\xA0", at)) != std::string::npos;)
        s.replace(at, 2, " ");
    return s;
}

bool isNumber(std::string_view s)
{
    if (!s.empty() && (s.front() == '-' || s.front() == '+'))
        s.remove_prefix(1);
    return !s.empty() && s.find_first_not_of("0123456789., ") == std::string_view::npos;
}

// "128*7+35", "128*7+35=", "128*7+35 = 900"; false when it is no sum.
bool answerLine(const std::string& line, Answered& out)
{
    std::size_t at = line.find('=');
    std::string sign = "=";
    if (const std::size_t wide = line.find("\xEF\xBC\x9D"); wide < at) { // the full-width one
        at = wide;
        sign = "\xEF\xBC\x9D";
    }
    const bool marked = at != std::string::npos;
    const std::string left = marked ? line.substr(0, at) : line;
    const std::string_view right = marked ? std::string_view(line).substr(at + sign.size()) : std::string_view();
    const std::string_view sum = trimmed(left);
    if (sum.empty() || isNumber(sum) || std::ranges::none_of(sum, [](char c) { return c >= '0' && c <= '9'; })
        || (!trimmed(right).empty() && !isNumber(trimmed(right))))
        return false;
    const Result result = evaluate(std::string(sum));
    if (!result.ok())
        return false;
    const std::string plain = format(result.value, true);
    // The blanks after the last word stay after the result.
    const std::string_view last = marked ? right : std::string_view(left);
    const std::size_t end = last.find_last_not_of(kBlanks);
    const std::string_view after = last.substr(end == std::string_view::npos ? 0 : end + 1);
    out.text += marked ? left : left.substr(0, left.size() - after.size());
    out.text += sign;
    if (!trimmed(right).empty())
        out.text += right.substr(0, right.find_first_not_of(kBlanks)); // "= 931" keeps its blank
    out.text += plain;
    out.text += after;
    out.sums.push_back({0, std::string(sum), format(result.value), plain});
    return true;
}

} // namespace

std::optional<Answered> answer(const std::string& selected)
{
    const std::string text = withPlainBlanks(selected);
    Answered out;
    for (std::size_t from = 0; from <= text.size();) {
        const std::size_t end = std::min(text.find_first_of("\r\n", from), text.size());
        const std::string line = text.substr(from, end - from);
        if (trimmed(line).empty())
            out.text += line;
        else if (!answerLine(line, out))
            return std::nullopt;
        if (end == text.size())
            break;
        const std::size_t next = text.compare(end, 2, "\r\n") == 0 ? end + 2 : end + 1;
        out.text += "\r\n"; // as Windows' clipboard has it
        from = next;
    }
    return out.sums.empty() ? std::nullopt : std::optional(std::move(out));
}

} // namespace tools::calc
