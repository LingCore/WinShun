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
// that cannot participate (such as a Chinese word).
std::string alternate(std::string_view name);
std::string queryKey(std::string_view foldedLiteral);

// Called after the literal search missed. An empty key disables the fallback.
int score(std::string_view name, std::string_view literal, std::string_view folded);

// Offset and length in the original UTF-16 text, including combining marks.
std::optional<std::pair<qsizetype, qsizetype>> span(QStringView name, QStringView term);

} // namespace ws::namefold
