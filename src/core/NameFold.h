#pragma once

#include <QStringView>

#include <optional>
#include <string>
#include <string_view>
#include <utility>

// Alternate spelling for ordinary name searches only. Never use this for
// file identity, path lookup, extensions or parsing the search syntax.
namespace ws::namefold {

// No key for an ordinary name, or for a query made up solely of characters
// that cannot participate. Chinese variants are opt-in.
std::string alternate(std::string_view name, bool chinese = false);
// Separate sparse table: only names whose Han characters actually change.
std::string chineseAlternate(std::string_view name);
std::string queryKey(std::string_view foldedLiteral, bool chinese = false);

// Both the byte scan and the UTF-16 highlighter use folded ASCII digits.
template <class Text> constexpr bool insideNumber(const Text& text, std::size_t at) noexcept
{
    const auto digit = [](auto c) { return c >= u'0' && c <= u'9'; };
    return at > 0 && at < static_cast<std::size_t>(text.size()) && digit(text[at - 1]) && digit(text[at]);
}

bool hasCircle(std::string_view text) noexcept;

// Called after the literal search missed. An empty key disables the fallback.
int score(std::string_view name, std::string_view literal, std::string_view folded, bool chinese = false);

// Offset and length in the original UTF-16 text, including combining marks.
std::optional<std::pair<qsizetype, qsizetype>> span(QStringView name, QStringView term, bool chinese = false);

} // namespace ws::namefold
