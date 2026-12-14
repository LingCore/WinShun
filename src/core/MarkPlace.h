#pragma once

#include <QList>
#include <QStringView>

#include <algorithm>
#include <utility>

namespace ws {

// Where a query's word is marked in `text`, beside the other words' marks
// `marked` (start, length): not inside one of those, at a word's start for
// preference, so "cheat e" marks the E of Engine and not the e in Cheat
// (GitHub #716). With no such place, its first; -1: not there as written.
inline qsizetype placeToMark(QStringView text, QStringView word, const QList<std::pair<qsizetype, qsizetype>>& marked)
{
    constexpr int kLookFurther = 16; // for a word's start: an entry's text may be megabytes
    if (word.isEmpty())
        return -1;
    qsizetype first = -1;
    qsizetype free = -1;
    int further = 0;
    for (qsizetype at = text.indexOf(word, 0, Qt::CaseInsensitive); at >= 0 && further <= kLookFurther;
         at = text.indexOf(word, at + 1, Qt::CaseInsensitive)) {
        if (first < 0)
            first = at;
        const bool taken = std::ranges::any_of(marked, [&](const std::pair<qsizetype, qsizetype>& mark) {
            return at < mark.first + mark.second && mark.first < at + word.size();
        });
        if (taken)
            continue;
        // A word starts after a space or a sign, or at a capital after a small letter.
        if (at == 0 || !text[at - 1].isLetterOrNumber() || (text[at].isUpper() && text[at - 1].isLower()))
            return at;
        if (free < 0)
            free = at;
        ++further;
    }
    return free >= 0 ? free : first;
}

} // namespace ws
