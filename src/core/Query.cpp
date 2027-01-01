#include "Query.h"

#include "FuzzyMatch.h"
#include "Kana.h"
#include "NameFold.h"
#include "PathText.h"
#include "TextUtil.h"
#include "Wtf8.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

// The colon of a keyword (":doc", "doc:"), also as a Chinese input method
// types it ("：", GitHub #599).
constexpr bool isColon(QChar c) noexcept
{
    return c == u':' || c == u'：';
}

// The keyword a token is, without its colon; empty for a token that is none:
// one in quotes, a drive ("C:"), a word.
QStringView keywordOf(QStringView token, bool hasQuotes)
{
    if (hasQuotes || token.size() < 2)
        return {};
    if (isColon(token.front()))
        return token.sliced(1);
    if (isColon(token.back()) && !(token.size() == 2 && token.front().isLetter())) // a drive, "C:"
        return token.chopped(1);
    return {};
}

} // namespace

std::optional<QString> normalizedTypeKeyword(QStringView text)
{
    text = text.trimmed();
    if (!text.isEmpty() && isColon(text.front()))
        text = text.mid(1);
    else if (!text.isEmpty() && isColon(text.back()))
        text = text.chopped(1);
    if (text.size() > 32 || std::ranges::any_of(text, [](QChar c) {
            return !c.isLetterOrNumber() && c != u'_' && c != u'-';
        }))
        return std::nullopt;
    return text.toString().toLower();
}

FileTypeQuery splitFileTypeQuery(const QString& text, const FileTypes& types, QStringView folderKeyword)
{
    const QStringView trimmed = QStringView(text).trimmed();
    FileTypeQuery result{trimmed.toString(), std::nullopt};
    for (qsizetype start = 0; start < trimmed.size();) {
        while (start < trimmed.size() && trimmed[start].isSpace())
            ++start;
        qsizetype end = start;
        bool quoted = false;
        bool hasQuotes = false;
        while (end < trimmed.size() && (quoted || !trimmed[end].isSpace())) {
            if (trimmed[end] == u'"') {
                quoted = !quoted;
                hasQuotes = true;
            }
            ++end;
        }
        const QStringView keyword = keywordOf(trimmed.sliced(start, end - start), hasQuotes);
        QList<int> selected;
        if (!keyword.isEmpty()) {
            const auto parts = keyword.toString().split(u',', Qt::KeepEmptyParts);
            for (const QString& part : parts) {
                int type = -1;
                if (!folderKeyword.isEmpty() && part.compare(folderKeyword, Qt::CaseInsensitive) == 0)
                    type = -2;
                else {
                    for (qsizetype i = 0; i < types.size(); ++i) {
                        if (!types[i].keyword.isEmpty() && part.compare(types[i].keyword, Qt::CaseInsensitive) == 0) {
                            type = int(i);
                            break;
                        }
                    }
                }
                if (type == -1 || (type == -2 && parts.size() != 1)) {
                    selected.clear(); // an unknown or mixed group stays literal, as before
                    break;
                }
                if (!selected.contains(type))
                    selected.append(type);
            }
        }
        if (!selected.isEmpty()) {
            result.type = selected.first();
            if (keyword.contains(u','))
                result.types = selected;
            result.words = (trimmed.left(start).trimmed().toString() + u' '
                + trimmed.mid(end).trimmed()).trimmed();
            return result;
        }
        start = end;
    }
    return result;
}

QString keywordCompleted(QStringView text, const FileTypes& types, QStringView folderKeyword, const QuickFilters& filters)
{
    QStringView head;
    QStringView word = text;
    // Also after an explicit folder path prefix ("D:\work\ doc" → "D:\work\ doc: ",
    // website feedback 557c2fe5).
    if (const qsizetype space = text.lastIndexOf(u' '); space >= 0) {
        const QStringView prefix = text.left(space).trimmed();
        if (!prefix.isEmpty() && (prefix.endsWith(u'\\') || prefix.endsWith(u'/'))
            && !pathtext::pathFromText(prefix.toString()).isEmpty()) {
            head = text.left(space + 1);
            word = text.mid(space + 1);
        }
    }
    if (word.isEmpty() || word.size() > 32)
        return {};
    const auto is = [word](QStringView keyword) { return !keyword.isEmpty() && word.compare(keyword, Qt::CaseInsensitive) == 0; };
    if (is(folderKeyword) || std::ranges::any_of(types, is, &FileType::keyword) || std::ranges::any_of(filters, is, &QuickFilter::keyword))
        return head.toString() + word.toString() + u": "_s;
    return {};
}

QString nameCondition(const QString& starts, const QString& ends, const QString& lacks, const QString& contains)
{
    const auto plain = [](QString text) { return text.remove(u'"').trimmed(); };
    QStringList parts;
    if (const QString text = plain(starts); !text.isEmpty())
        parts.append(u"regex:\"\\A%1\""_s.arg(QRegularExpression::escape(text)));
    if (const QString text = plain(ends); !text.isEmpty())
        parts.append(u"regex:\"%1(\\.[^.]*)?\\z\""_s.arg(QRegularExpression::escape(text)));
    for (const QString& word : plain(contains).split(QChar::Space, Qt::SkipEmptyParts))
        parts.append(u"regex:\"%1\""_s.arg(QRegularExpression::escape(word)));
    for (QString word : plain(lacks).split(QChar::Space, Qt::SkipEmptyParts)) {
        while (word.startsWith(u'!'))
            word.remove(0, 1);
        if (!word.isEmpty())
            parts.append(u"!regex:\"%1\""_s.arg(QRegularExpression::escape(word)));
    }
    return parts.join(QChar::Space);
}

QuickFilterQuery splitQuickFilterQuery(const QString& text, const QuickFilters& filters)
{
    QuickFilterQuery result {text, {}};
    if (std::ranges::none_of(filters, [](const QuickFilter& f) { return !f.keyword.isEmpty(); }) || std::ranges::none_of(text, isColon))
        return result;
    for (qsizetype start = 0; start < result.words.size();) {
        const QStringView words(result.words);
        while (start < words.size() && words[start].isSpace())
            ++start;
        qsizetype end = start;
        bool quoted = false;
        bool hasQuotes = false;
        while (end < words.size() && (quoted || !words[end].isSpace())) {
            if (words[end] == u'"') {
                quoted = !quoted;
                hasQuotes = true;
            }
            ++end;
        }
        const QStringView keyword = keywordOf(words.sliced(start, end - start), hasQuotes);
        int found = -1;
        for (qsizetype i = 0; i < filters.size() && found < 0 && !keyword.isEmpty(); ++i) {
            if (!filters[i].keyword.isEmpty() && keyword.compare(filters[i].keyword, Qt::CaseInsensitive) == 0)
                found = int(i);
        }
        if (found < 0) {
            start = end;
            continue;
        }
        if (!result.filters.contains(found))
            result.filters.append(found);
        // The token goes, the words around it as they were typed.
        const QString before = words.left(start).trimmed().toString();
        const QString after = words.mid(end).trimmed().toString();
        result.words = before.isEmpty() || after.isEmpty() ? before + after : before + u' ' + after;
        start = before.size();
    }
    return result;
}

namespace {

std::string foldedUtf8(const QString& s)
{
    return text::foldAscii(wtf8::fromUtf16(wtf8::view(s)));
}

bool isPathSeparator(QChar c)
{
    return c == u'\\' || c == u'/';
}

const QRegularExpression& separatorRegex()
{
    static const QRegularExpression re(u"[\\\\/]"_s);
    return re;
}

// The longest run of plain characters that every match of a regular
// expression contains ("disk.*" → "disk", "^IMG_\d+" → "IMG_"), for the
// quick look the plain words get before the expression itself runs (GitHub
// #411: a regex alone over every name took 1 s for 3 million). Empty when
// nothing is sure: an alternative outside parentheses, inline options, \Q,
// a hex or property escape. Only what the ASCII-folded search finds as the
// case-insensitive expression would: ASCII and letters without case (汉字).
QString requiredLiteral(QStringView pattern)
{
    if (pattern.contains(u"(?") || pattern.contains(u"(*"))
        return {}; // (?x) and the like change what is plain
    QString best;
    QString run;
    const auto endRun = [&] {
        if (run.size() > best.size())
            best = run;
        run.clear();
    };
    const auto isAsciiAlnum = [](QChar c) { return c.unicode() < 0x80 && c.isLetterOrNumber(); };
    int depth = 0;
    qsizetype i = 0;
    while (i < pattern.size()) {
        const QChar c = pattern[i];
        std::optional<QChar> plain; // the atom's character, when it is one
        if (c == u'\\') {
            if (i + 1 >= pattern.size())
                return {};
            const QChar next = pattern[i + 1];
            if (isAsciiAlnum(next)) {
                // \d \w \b \A ... are no characters; \x41, \p{L}, \1 are, but not plainly.
                if (next.isDigit() || QStringView(u"xpPNuocgkQE").contains(next))
                    return {};
            } else {
                plain = next;
            }
            i += 2;
        } else if (c == u'[') {
            // A class: skipped to its end (a ] first in it is one of its characters).
            qsizetype j = i + 1;
            if (j < pattern.size() && pattern[j] == u'^')
                ++j;
            if (j < pattern.size() && pattern[j] == u']')
                ++j;
            for (; j < pattern.size() && pattern[j] != u']'; ++j) {
                if (pattern[j] == u'\\')
                    ++j;
                else if (pattern[j] == u'[' && j + 1 < pattern.size() && pattern[j + 1] == u':')
                    j = std::max(j, pattern.indexOf(u":]", j + 2) + 1);
            }
            if (j >= pattern.size())
                return {};
            i = j + 1;
        } else if (c == u'(') {
            ++depth; // what is inside may be optional or one of alternatives: not counted
            endRun();
            ++i;
            continue;
        } else if (c == u')') {
            depth = std::max(0, depth - 1);
            ++i;
        } else if (c == u'|') {
            if (depth == 0)
                return {}; // either side: neither is sure
            ++i;
            continue;
        } else if (c == u'.' || c == u'^' || c == u'$') {
            ++i;
        } else if (c == u'*' || c == u'+' || c == u'?' || c == u'{') {
            return {}; // a quantifier with nothing before it: not a pattern to guess at
        } else {
            plain = c;
            ++i;
        }
        // What follows the atom: none of it may be there, or more of it.
        bool optional = false;
        bool repeated = false;
        if (i < pattern.size()) {
            const QChar q = pattern[i];
            if (q == u'*' || q == u'?' || q == u'+') {
                optional = q != u'+';
                repeated = true;
                ++i;
            } else if (q == u'{') {
                const qsizetype close = pattern.indexOf(u'}', i);
                const QStringView inside = close < 0 ? QStringView() : pattern.sliced(i + 1, close - i - 1);
                const qsizetype comma = inside.indexOf(u',');
                bool ok = false;
                const int least = (comma < 0 ? inside : inside.first(comma)).toInt(&ok);
                if (!ok)
                    return {}; // a { PCRE reads as itself: not worth the guess
                optional = least == 0;
                repeated = true;
                i = close + 1;
            }
            if (repeated && i < pattern.size() && (pattern[i] == u'?' || pattern[i] == u'+'))
                ++i; // lazy or possessive
        }
        const bool sure = depth == 0 && plain && !optional && !needsUnicodeCaseFold(*plain);
        if (sure)
            run.append(*plain);
        if (!sure || repeated)
            endRun();
    }
    endRun();
    return best;
}

void setAsciiCaseBit(std::uint64_t& lo, std::uint64_t& hi, unsigned char ch) noexcept
{
    auto setOne = [&](unsigned char c) {
        if (c < 64)
            lo |= std::uint64_t {1} << c;
        else if (c < 128)
            hi |= std::uint64_t {1} << (c - 64);
    };
    setOne(ch);
    if (ch >= 'a' && ch <= 'z')
        setOne(static_cast<unsigned char>(ch - 32));
    else if (ch >= 'A' && ch <= 'Z')
        setOne(static_cast<unsigned char>(ch + 32));
}

// Parses a non-negated pure-ASCII bracket class [...] starting at `i` ('[').
// Returns index past ']', or -1 if unsupported / contains non-ASCII / escapes.
qsizetype parsePureAsciiBracketClass(QStringView pattern, qsizetype i, std::uint64_t& lo, std::uint64_t& hi) noexcept
{
    const qsizetype n = pattern.size();
    qsizetype j = i + 1;
    if (j >= n || pattern[j] == u'^')
        return -1;
    lo = 0;
    hi = 0;
    bool first = true;
    while (j < n) {
        const QChar c = pattern[j];
        if (c == u']' && !first)
            return j + 1;
        first = false;
        if (c.unicode() >= 0x80 || c == u'\\')
            return -1;
        if (c == u'[' && j + 1 < n && (pattern[j + 1] == u':' || pattern[j + 1] == u'.' || pattern[j + 1] == u'='))
            return -1;
        if (j + 2 < n && pattern[j + 1] == u'-' && pattern[j + 2] != u']') {
            const QChar endC = pattern[j + 2];
            if (endC.unicode() >= 0x80 || endC == u'\\' || endC < c)
                return -1;
            for (int ch = c.unicode(); ch <= endC.unicode(); ++ch)
                setAsciiCaseBit(lo, hi, static_cast<unsigned char>(ch));
            j += 3;
        } else {
            setAsciiCaseBit(lo, hi, static_cast<unsigned char>(c.unicode()));
            ++j;
        }
    }
    return -1;
}

// Strips a single balanced outer "(...)" wrapping the whole pattern, when not "(?...)".
QStringView stripOuterParens(QStringView pattern) noexcept
{
    while (pattern.size() >= 2 && pattern.front() == u'(' && pattern.back() == u')'
        && !(pattern.size() >= 2 && pattern[1] == u'?')) {
        int depth = 0;
        bool wrapsAll = true;
        bool inClass = false;
        for (qsizetype i = 0; i < pattern.size(); ++i) {
            const QChar c = pattern[i];
            if (c == u'\\') {
                ++i;
                continue;
            }
            if (inClass) {
                if (c == u']')
                    inClass = false;
                continue;
            }
            if (c == u'[') {
                inClass = true;
                if (i + 1 < pattern.size() && pattern[i + 1] == u'^')
                    ++i;
                if (i + 1 < pattern.size() && pattern[i + 1] == u']')
                    ++i;
                continue;
            }
            if (c == u'(') {
                ++depth;
            } else if (c == u')') {
                --depth;
                if (depth == 0 && i + 1 < pattern.size()) {
                    wrapsAll = false;
                    break;
                }
            }
        }
        if (!wrapsAll || depth != 0)
            break;
        pattern = pattern.sliced(1, pattern.size() - 2);
    }
    return pattern;
}

QueryTerm::RegexPrefilter buildRegexPrefilter(QStringView pattern, bool hasRequiredLiteral)
{
    QueryTerm::RegexPrefilter pf;
    if (pattern.isEmpty() || pattern.contains(u"(?") || pattern.contains(u"(*"))
        return pf;

    // 1. Top-level alternation literal prefilter (e.g. "foo|bar", "(foo|bar)"):
    //    only when requiredLiteral() found nothing.
    const QStringView stripped = stripOuterParens(pattern);
    {
        std::vector<QStringView> branches;
        int depth = 0;
        bool inClass = false;
        qsizetype start = 0;
        for (qsizetype i = 0; i < stripped.size(); ++i) {
            const QChar c = stripped[i];
            if (c == u'\\') {
                ++i;
                continue;
            }
            if (inClass) {
                if (c == u']')
                    inClass = false;
                continue;
            }
            if (c == u'[') {
                inClass = true;
                if (i + 1 < stripped.size() && stripped[i + 1] == u'^')
                    ++i;
                if (i + 1 < stripped.size() && stripped[i + 1] == u']')
                    ++i;
                continue;
            }
            if (c == u'(')
                ++depth;
            else if (c == u')')
                depth = std::max(0, depth - 1);
            else if (c == u'|' && depth == 0) {
                branches.push_back(stripped.sliced(start, i - start));
                start = i + 1;
            }
        }
        if (!branches.empty()) {
            branches.push_back(stripped.sliced(start));
            if (!hasRequiredLiteral && branches.size() <= 16) {
                bool allHaveLit = true;
                for (const QStringView b : branches) {
                    const QString lit = requiredLiteral(b);
                    if (lit.isEmpty()) {
                        allHaveLit = false;
                        break;
                    }
                    pf.anyLiterals.push_back(foldedUtf8(lit));
                }
                if (!allHaveLit)
                    pf.anyLiterals.clear();
            }
            return pf; // top-level alternation: no single mandatory class run
        }
    }

    // 2. Mandatory ASCII character-class run (e.g. [0-9]{8}, \d{4}, [a-f0-9]{16}).
    std::uint64_t bestLo = 0;
    std::uint64_t bestHi = 0;
    std::uint16_t bestRun = 0;
    bool bestBracket = false;
    std::uint64_t curLo = 0;
    std::uint64_t curHi = 0;
    std::uint32_t curRun = 0;
    bool curBracket = false;

    const auto commitRun = [&] {
        if (curRun >= 2 && (curLo != 0 || curHi != 0)) {
            const auto runClamped = static_cast<std::uint16_t>(std::min<std::uint32_t>(curRun, 0xFFFFu));
            const int curBits = std::popcount(curLo) + std::popcount(curHi);
            const int bestBits = std::popcount(bestLo) + std::popcount(bestHi);
            if (runClamped > bestRun || (runClamped == bestRun && (bestRun == 0 || curBits < bestBits))) {
                bestLo = curLo;
                bestHi = curHi;
                bestRun = runClamped;
                bestBracket = curBracket;
            }
        }
        curLo = 0;
        curHi = 0;
        curRun = 0;
        curBracket = false;
    };

    int depth = 0;
    int topLevelAtoms = 0;
    bool singleBracketExact = false;
    qsizetype i = 0;
    const qsizetype n = pattern.size();
    while (i < n) {
        const QChar c = pattern[i];
        std::uint64_t atomLo = 0;
        std::uint64_t atomHi = 0;
        bool atomValid = false;
        bool atomBracket = false;
        if (c == u'\\') {
            if (i + 1 >= n)
                return {};
            const QChar next = pattern[i + 1];
            if (next == u'd') {
                for (unsigned char d = '0'; d <= '9'; ++d)
                    atomLo |= std::uint64_t {1} << d;
                atomValid = true;
            } else if (next == u'w') {
                for (unsigned char d = '0'; d <= '9'; ++d)
                    atomLo |= std::uint64_t {1} << d;
                for (unsigned char ch = 'a'; ch <= 'z'; ++ch)
                    setAsciiCaseBit(atomLo, atomHi, ch);
                atomHi |= std::uint64_t {1} << ('_' - 64);
                atomValid = true;
            } else if (next.isDigit() || QStringView(u"xpPNuocgkQE").contains(next)) {
                return {};
            }
            i += 2;
        } else if (c == u'[') {
            if (depth == 0) {
                const qsizetype after = parsePureAsciiBracketClass(pattern, i, atomLo, atomHi);
                if (after > 0) {
                    atomValid = (atomLo != 0 || atomHi != 0);
                    atomBracket = atomValid;
                    i = after;
                } else {
                    qsizetype j = i + 1;
                    if (j < n && pattern[j] == u'^')
                        ++j;
                    if (j < n && pattern[j] == u']')
                        ++j;
                    for (; j < n && pattern[j] != u']'; ++j) {
                        if (pattern[j] == u'\\')
                            ++j;
                        else if (pattern[j] == u'[' && j + 1 < n && pattern[j + 1] == u':')
                            j = std::max(j, pattern.indexOf(u":]", j + 2) + 1);
                    }
                    if (j >= n)
                        return {};
                    i = j + 1;
                }
            } else {
                qsizetype j = i + 1;
                if (j < n && pattern[j] == u'^')
                    ++j;
                if (j < n && pattern[j] == u']')
                    ++j;
                for (; j < n && pattern[j] != u']'; ++j) {
                    if (pattern[j] == u'\\')
                        ++j;
                }
                if (j >= n)
                    return {};
                i = j + 1;
            }
        } else if (c == u'(') {
            if (depth == 0)
                ++topLevelAtoms;
            ++depth;
            commitRun();
            ++i;
            continue;
        } else if (c == u')') {
            depth = std::max(0, depth - 1);
            ++i;
        } else if (c == u'|') {
            if (depth == 0)
                return {};
            ++i;
            continue;
        } else if (c == u'*' || c == u'+' || c == u'?' || c == u'{') {
            return {};
        } else {
            ++i;
        }

        if (depth == 0)
            ++topLevelAtoms;

        // Parse optional quantifier on this atom.
        std::uint32_t least = 1;
        bool exactQuant = true;
        if (i < n) {
            const QChar q = pattern[i];
            if (q == u'*' || q == u'?') {
                least = 0;
                exactQuant = false;
                ++i;
            } else if (q == u'+') {
                least = 1;
                exactQuant = true;
                ++i;
            } else if (q == u'{') {
                const qsizetype close = pattern.indexOf(u'}', i);
                if (close < 0)
                    return {};
                const QStringView inside = pattern.sliced(i + 1, close - i - 1);
                const qsizetype comma = inside.indexOf(u',');
                bool ok = false;
                const int minVal = (comma < 0 ? inside : inside.first(comma)).toInt(&ok);
                if (!ok || minVal < 0)
                    return {};
                if (comma >= 0 && comma + 1 < inside.size()) {
                    bool maxOk = false;
                    const int maxVal = inside.sliced(comma + 1).toInt(&maxOk);
                    if (!maxOk || maxVal < minVal)
                        return {};
                }
                least = static_cast<std::uint32_t>(minVal);
                exactQuant = least >= 1;
                i = close + 1;
            }
            if (i < n && (pattern[i] == u'?' || pattern[i] == u'+'))
                ++i;
        }

        if (depth == 0 && atomValid && least > 0) {
            if (curRun > 0 && curLo == atomLo && curHi == atomHi && curBracket == atomBracket) {
                curRun += least;
            } else {
                commitRun();
                curLo = atomLo;
                curHi = atomHi;
                curRun = least;
                curBracket = atomBracket;
            }
            if (topLevelAtoms == 1 && i == n && atomBracket && exactQuant && least >= 1)
                singleBracketExact = true;
        } else {
            commitRun();
        }
    }
    commitRun();

    if (bestRun >= 2) {
        pf.asciiLo = bestLo;
        pf.asciiHi = bestHi;
        pf.minRun = bestRun;
        // Under Unicode case folding, only ASCII 'i', 'k', 's' have non-ASCII fold aliases
        // (Kelvin sign U+212A, Long S U+017F, dotless i). Other pure ASCII bracket classes
        // can NEVER match any non-ASCII byte.
        constexpr std::uint64_t kUnicodeFoldMask = (std::uint64_t {1} << ('i' - 64))
            | (std::uint64_t {1} << ('I' - 64)) | (std::uint64_t {1} << ('k' - 64))
            | (std::uint64_t {1} << ('K' - 64)) | (std::uint64_t {1} << ('s' - 64))
            | (std::uint64_t {1} << ('S' - 64));
        pf.nonAsciiCannotMatch = bestBracket && (bestHi & kUnicodeFoldMask) == 0;
        pf.exactAscii = singleBracketExact && topLevelAtoms == 1 && bestBracket;
    }
    return pf;
}

enum class RunCheck : std::uint8_t { NoMatch, MaybeMatch, ExactMatch };

RunCheck checkAsciiClassRun(std::string_view name, const QueryTerm::RegexPrefilter& pf) noexcept
{
    if (pf.minRun == 0)
        return RunCheck::MaybeMatch;
    const std::size_t n = name.size();
    const std::size_t need = pf.minRun;
    if (n < need)
        return RunCheck::NoMatch;
    const std::uint64_t lo = pf.asciiLo;
    const std::uint64_t hi = pf.asciiHi;
    const char* const p = name.data();
    // Ultra-fast path for pure ASCII digit runs ([0-9]{N}): 1 unsigned subtract per byte.
    constexpr std::uint64_t kDigitsLo = 0x03FF'0000'0000'0000ull; // bits 48..57 ('0'..'9')
    if (pf.nonAsciiCannotMatch && lo == kDigitsLo && hi == 0) {
        std::size_t run = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (static_cast<unsigned char>(p[i] - '0') < 10u) {
                if (++run >= need)
                    return pf.exactAscii ? RunCheck::ExactMatch : RunCheck::MaybeMatch;
            } else {
                run = 0;
                if (n - i <= need)
                    return RunCheck::NoMatch;
            }
        }
        return RunCheck::NoMatch;
    }
    if (pf.nonAsciiCannotMatch) {
        std::size_t asciiRun = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const auto b = static_cast<unsigned char>(p[i]);
            const bool ok = b < 64 ? (((lo >> b) & 1ull) != 0) : (b < 128 && (((hi >> (b - 64)) & 1ull) != 0));
            if (ok) {
                if (++asciiRun >= need)
                    return pf.exactAscii ? RunCheck::ExactMatch : RunCheck::MaybeMatch;
            } else {
                asciiRun = 0;
                if (n - i <= need)
                    return RunCheck::NoMatch;
            }
        }
        return RunCheck::NoMatch;
    }
    std::size_t anyRun = 0;
    std::size_t asciiRun = 0;
    bool maybe = false;
    for (std::size_t i = 0; i < n; ++i) {
        const auto b = static_cast<unsigned char>(p[i]);
        if (b < 128) {
            const bool ok = b < 64 ? (((lo >> b) & 1ull) != 0) : (((hi >> (b - 64)) & 1ull) != 0);
            if (ok) {
                ++anyRun;
                if (++asciiRun >= need)
                    return pf.exactAscii ? RunCheck::ExactMatch : RunCheck::MaybeMatch;
                if (anyRun >= need) {
                    if (!pf.exactAscii)
                        return RunCheck::MaybeMatch;
                    maybe = true;
                }
            } else {
                anyRun = 0;
                asciiRun = 0;
            }
        } else {
            asciiRun = 0;
            if (++anyRun >= need) {
                if (!pf.exactAscii)
                    return RunCheck::MaybeMatch;
                maybe = true;
            }
        }
    }
    return maybe ? RunCheck::MaybeMatch : RunCheck::NoMatch;
}

// A regular expression on an index name, decoded into one buffer per
// thread rather than two new strings a name.
bool regexMatches(const QRegularExpression& expression, std::string_view name)
{
    thread_local std::u16string utf16;
    utf16.clear();
    wtf8::decodeAppend(utf16, name);
    return expression.matchView(QStringView(utf16.data(), static_cast<qsizetype>(utf16.size()))).hasMatch();
}

} // namespace

bool nameMatchesAny(std::string_view name, const std::vector<std::string>& foldedPatterns) noexcept
{
    return std::ranges::any_of(foldedPatterns, [&](const std::string& p) { return text::globMatch(name, p); });
}

namespace {

constexpr QChar kWideSlash(0xFF0F); // ／, as a Chinese keyboard layout types /
constexpr QChar kWideBackslash(0xFF3C); // ＼

bool isScopeSeparator(QChar c)
{
    return c == u'/' || c == u'\\' || c == kWideSlash || c == kWideBackslash;
}

// A name a folder can have (as Windows allows them, and no "." or "..").
bool isFolderName(QStringView name)
{
    if (name.isEmpty() || name == u"." || name == u".." || name.front().isSpace() || name.back().isSpace())
        return false;
    return std::ranges::all_of(name, [](QChar c) { return c.unicode() >= 32 && !QStringView(u"<>\"|?*:/\\").contains(c); });
}

// "工作/abc/" -> {"工作", "abc"}; empty when a part is no folder's name.
QStringList folderNames(QStringView text)
{
    QStringList names;
    qsizetype from = 0;
    for (qsizetype i = 0; i <= text.size(); ++i) {
        if (i < text.size() && !isScopeSeparator(text[i]))
            continue;
        const QStringView part = text.sliced(from, i - from);
        from = i + 1;
        if (part.isEmpty())
            continue;
        if (!isFolderName(part))
            return {};
        names.append(part.toString());
    }
    return names;
}

// A word as queryWords() takes it, and where it is in the text.
struct Piece {
    qsizetype start;
    qsizetype end;
    bool quoted;
};

std::vector<Piece> pieces(const QString& text)
{
    std::vector<Piece> found;
    bool quoted = false;
    qsizetype start = -1;
    bool hadQuote = false;
    for (qsizetype i = 0; i <= text.size(); ++i) {
        const bool atEnd = i == text.size();
        if (!atEnd && text[i] == u'"') {
            quoted = !quoted;
            hadQuote = true;
            if (start < 0)
                start = i;
            continue;
        }
        if (atEnd || (!quoted && text[i].isSpace())) {
            if (start >= 0)
                found.push_back({start, i, hadQuote});
            start = -1;
            hadQuote = false;
            continue;
        }
        if (start < 0)
            start = i;
    }
    return found;
}

// A path from a drive or share starting at `from` ("D:\My Files\ 报告",
// "\\nas\docs\", "%USERPROFILE%\Documents\", or quoted), up to the first
// separator followed by a space or the end: no name starts with a space, and
// the path is to a folder. How long it is, or 0.
qsizetype folderPathAt(const QString& text, qsizetype from, QString& path)
{
    const QStringView rest = QStringView(text).sliced(from);
    const auto separatorEnds = [&](qsizetype i) {
        return isScopeSeparator(rest[i]) && (i + 1 == rest.size() || rest[i + 1].isSpace());
    };
    if (rest.startsWith(u'"')) {
        const qsizetype close = rest.indexOf(u'"', 1);
        if (close < 2 || !isScopeSeparator(rest[close - 1]) || (close + 1 < rest.size() && !rest[close + 1].isSpace()))
            return 0;
        path = pathtext::pathFromText(rest.sliced(1, close - 1).toString());
        return path.isEmpty() ? 0 : close + 1;
    }
    const bool drive = rest.size() >= 3 && rest[0].isLetter() && rest[0].unicode() < 128 && rest[1] == u':'
        && isScopeSeparator(rest[2]);
    if (!drive && !rest.startsWith(u"\\\\") && !rest.startsWith(u'%'))
        return 0;
    for (qsizetype i = 2; i < rest.size(); ++i) {
        if (rest[i] == u'"')
            return 0;
        if (separatorEnds(i)) {
            QString typed = rest.first(i + 1).toString();
            typed.replace(kWideSlash, u'/').replace(kWideBackslash, u'\\');
            path = pathtext::pathFromText(typed);
            return path.isEmpty() ? 0 : i + 1;
        }
    }
    return 0;
}

// A word that says which files to read (ContentQuery::files): "ext:py",
// "*.md", "报告*.docx", "!*.min.js".
bool isFileWord(QStringView word)
{
    if (word.size() > 4 && word.startsWith(u"ext:", Qt::CaseInsensitive))
        return true;
    if (word.size() > 1 && word.startsWith(u'!'))
        word = word.sliced(1);
    static constexpr QStringView kNotInNames = u"<>:\"|/\\";
    return word.contains(u'*') && word.contains(u'.')
        && std::ranges::none_of(word, [](QChar c) { return kNotInNames.contains(c); })
        && std::ranges::any_of(word, [](QChar c) { return c != u'*' && c != u'?' && c != u'.'; }); // "*.*" is every file
}

ContentQuery splitContentFolders(const QString& text, bool regexMode);

} // namespace

ContentQuery splitContentQuery(const QString& text, bool regexMode)
{
    QStringList files;
    QString rest;
    if (!regexMode) {
        // Taken out with the space after each: what is left may be a line of
        // code, searched for as it is.
        qsizetype kept = 0;
        for (const Piece& p : pieces(text)) {
            const QStringView word = QStringView(text).sliced(p.start, p.end - p.start);
            if (p.quoted || !isFileWord(word))
                continue;
            files.append(word.toString());
            rest += QStringView(text).sliced(kept, p.start - kept);
            kept = p.end;
            while (kept < text.size() && text[kept].isSpace())
                ++kept;
        }
        rest += QStringView(text).sliced(kept);
    }
    if (files.isEmpty()) {
        ContentQuery query = splitContentFolders(text, regexMode);
        query.withoutFiles = text;
        return query;
    }
    ContentQuery query = splitContentFolders(rest, false);
    query.files = std::move(files);
    query.withoutFiles = rest.trimmed();
    return query;
}

namespace {

ContentQuery splitContentFolders(const QString& text, bool regexMode)
{
    ContentQuery query;
    if (text.trimmed().isEmpty()) {
        query.words = text;
        return query;
    }
    if (regexMode || looksLikeCode(text.trimmed())) {
        // A folder first is where to look, whatever its name has in it
        // ("D:\Program Files (x86)\ 词", as Explorer's "search here" types it);
        // only the rest may be code.
        qsizetype lead = 0;
        while (text[lead].isSpace())
            ++lead;
        QString path;
        const qsizetype length = folderPathAt(text, lead, path);
        if (length == 0) {
            query.words = text;
            return query;
        }
        const QString rest = text.sliced(lead + length);
        if (regexMode || looksLikeCode(rest.trimmed())) {
            query.folders.push_back({text.sliced(lead, length), path, {}});
            query.words = rest.trimmed();
            return query;
        }
        // Words after it: on below, as for any folder.
    }
    // The words, with what names a folder taken out: the stretches kept.
    QString words;
    qsizetype kept = 0;
    const auto takeOut = [&](qsizetype start, qsizetype end) {
        words += QStringView(text).sliced(kept, start - kept);
        words += u' ';
        kept = end;
    };

    // Paths first: theirs may have spaces in them.
    std::vector<std::pair<qsizetype, qsizetype>> paths;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (i > 0 && !text[i - 1].isSpace())
            continue;
        QString path;
        if (const qsizetype length = folderPathAt(text, i, path); length > 0) {
            query.folders.push_back({text.sliced(i, length), path, {}});
            paths.push_back({i, i + length});
            i += length - 1;
        }
    }
    const std::vector<Piece> found = pieces(text);
    // The last word that is not a path: the only place for "/abc".
    const Piece* last = nullptr;
    for (const Piece& p : found) {
        if (std::ranges::none_of(paths, [&](const auto& span) { return p.start >= span.first && p.start < span.second; }))
            last = &p;
    }
    qsizetype others = 0; // the words that stay words
    std::vector<std::pair<const Piece*, QStringList>> named;
    for (const Piece& p : found) {
        if (std::ranges::any_of(paths, [&](const auto& span) { return p.start >= span.first && p.start < span.second; }))
            continue;
        const QStringView word = QStringView(text).sliced(p.start, p.end - p.start);
        const bool plain = !p.quoted && !word.startsWith(u'!') && !word.contains(u'*') && !word.contains(u'?')
            && !word.startsWith(u"ext:", Qt::CaseInsensitive);
        QStringList names;
        if (plain && isScopeSeparator(word.back()))
            names = folderNames(word);
        else if (plain && &p == last && word.size() > 1 && (word.front() == u'/' || word.front() == kWideSlash)
            && std::ranges::none_of(word.sliced(1), isScopeSeparator))
            names = folderNames(word.sliced(1));
        if (names.isEmpty())
            ++others;
        else
            named.push_back({&p, std::move(names)});
    }
    // "/abc" alone is something to find ("/usr"), not where to look.
    if (others == 0 && !named.empty() && !isScopeSeparator(QStringView(text).sliced(named.back().first->end - 1).front()))
        named.pop_back();

    // Taken out in the order they are in the text.
    std::vector<std::pair<qsizetype, qsizetype>> spans = paths;
    for (const auto& [p, names] : named) {
        query.folders.push_back({text.sliced(p->start, p->end - p->start), {}, names});
        spans.push_back({p->start, p->end});
    }
    std::ranges::sort(spans);
    std::ranges::stable_sort(query.folders, {}, [&](const ContentFolderSpec& f) { return text.indexOf(f.typed); });
    for (const auto& [start, end] : spans)
        takeOut(start, end);
    if (query.folders.empty()) {
        query.words = text;
        return query;
    }
    words += QStringView(text).sliced(kept);
    query.words = words.trimmed();
    return query;
}

} // namespace

std::optional<std::uint64_t> parseSizeValue(QStringView s, std::uint64_t bareUnit)
{
    s = s.trimmed();
    qsizetype digits = 0;
    while (digits < s.size() && (s[digits].isDigit() || s[digits] == u'.'))
        ++digits;
    if (digits == 0)
        return std::nullopt;
    bool ok = false;
    const double value = s.first(digits).toDouble(&ok);
    if (!ok || value < 0)
        return std::nullopt;
    const QString unit = s.sliced(digits).trimmed().toString().toLower();
    double scale = 1;
    if (unit.isEmpty())
        scale = static_cast<double>(bareUnit);
    else if (unit == u"b")
        scale = 1;
    else if (unit == u"k" || unit == u"kb")
        scale = 1024.0;
    else if (unit == u"m" || unit == u"mb")
        scale = 1024.0 * 1024;
    else if (unit == u"g" || unit == u"gb")
        scale = 1024.0 * 1024 * 1024;
    else if (unit == u"t" || unit == u"tb")
        scale = 1024.0 * 1024 * 1024 * 1024;
    else
        return std::nullopt;
    const double bytes = value * scale;
    return bytes >= 1.8e19 ? std::numeric_limits<std::uint64_t>::max() : static_cast<std::uint64_t>(bytes + 0.5);
}

std::optional<std::pair<QDateTime, QDateTime>> parseDateValue(QStringView s)
{
    const QStringList parts = s.trimmed().toString().split(QRegularExpression(u"[-/.]"_s), Qt::SkipEmptyParts);
    if (parts.isEmpty() || parts.size() > 3)
        return std::nullopt;
    int numbers[3] = {0, 1, 1};
    for (qsizetype i = 0; i < parts.size(); ++i) {
        bool ok = false;
        numbers[i] = parts[i].toInt(&ok);
        if (!ok)
            return std::nullopt;
    }
    if (numbers[0] < 1980 || numbers[0] > 2200)
        return std::nullopt;
    const QDate date(numbers[0], numbers[1], numbers[2]);
    if (!date.isValid())
        return std::nullopt;
    const QDate end = parts.size() == 1 ? date.addYears(1) : parts.size() == 2 ? date.addMonths(1) : date.addDays(1);
    return std::pair {date.startOfDay(), end.startOfDay()};
}

namespace {

FileTime fileTimeAt(const QDateTime& when)
{
    const qint64 secs = when.toSecsSinceEpoch();
    return secs <= 0 ? 0 : secs >= 0xFFFF'FFFFll ? 0xFFFF'FFFFu : static_cast<FileTime>(secs);
}

} // namespace

void narrowBySize(EntryFilter& filter, std::uint64_t from, std::optional<std::uint64_t> to)
{
    // Sizes in the index are positive float bits. At 100 MB, adding one
    // byte rounds back to 100 MB. Round each bound towards the allowed
    // interval. An equality test looks for the same packed size.
    const FileSize limit = packSize(std::numeric_limits<std::uint64_t>::max()); // 2^64 cannot be unpacked
    FileSize low = packSize(from);
    FileSize high = to ? packSize(*to) : kUnknownSize;
    if (from != to) {
        if (low < limit && unpackSize(low) < from)
            ++low;
        if (to && (high == limit || unpackSize(high) > *to))
            --high;
    }
    filter.minSize = std::max(filter.minSize, low);
    filter.maxSize = std::min(filter.maxSize, high);
    filter.requireKnownSize = true;
}

bool parseSizeToken(QStringView token, EntryFilter& filter)
{
    QStringView s = token.sliced(5).trimmed(); // after "size:"
    if (s.isEmpty())
        return false;
    const QString word = s.toString().toLower();
    // Everything's names for the usual sizes.
    struct Bucket {
        const char16_t* name;
        std::uint64_t from;
        std::uint64_t to; // exclusive; 0: no bound
    };
    static constexpr Bucket kBuckets[] = {
        {u"empty", 0, 1},
        {u"tiny", 0, 10 << 10},
        {u"small", 10 << 10, 100 << 10},
        {u"medium", 100 << 10, 1 << 20},
        {u"large", 1 << 20, 16 << 20},
        {u"huge", 16 << 20, 128 << 20},
        {u"gigantic", 128 << 20, 0},
    };
    for (const Bucket& b : kBuckets) {
        if (word == b.name) {
            narrowBySize(filter, b.from, b.to ? std::optional(b.to - 1) : std::nullopt);
            return true;
        }
    }
    // A range: "1mb..5mb", "1mb-5mb" (the dash not inside a number's unit).
    qsizetype dots = s.indexOf(u"..");
    qsizetype dash = dots >= 0 ? -1 : s.indexOf(u'-', 1);
    if (dots >= 0 || dash >= 0) {
        const qsizetype at = dots >= 0 ? dots : dash;
        const auto from = parseSizeValue(s.first(at));
        const auto to = parseSizeValue(s.sliced(at + (dots >= 0 ? 2 : 1)));
        if (!from || !to || *from > *to)
            return false;
        narrowBySize(filter, *from, to);
        return true;
    }
    enum { AtLeast, Above, AtMost, Below, Equal } how = AtLeast;
    if (s.startsWith(u">=")) {
        s = s.sliced(2);
    } else if (s.startsWith(u"<=")) {
        s = s.sliced(2);
        how = AtMost;
    } else if (s.startsWith(u'>')) {
        s = s.sliced(1);
        how = Above;
    } else if (s.startsWith(u'<')) {
        s = s.sliced(1);
        how = Below;
    } else if (s.startsWith(u'=')) {
        s = s.sliced(1);
        how = Equal;
    }
    const auto value = parseSizeValue(s);
    if (!value)
        return false;
    switch (how) {
    case AtLeast:
        narrowBySize(filter, *value);
        break;
    case Above:
        if (*value == std::numeric_limits<std::uint64_t>::max())
            filter.minSize = kUnknownSize; // no known size can fit
        else
            narrowBySize(filter, *value + 1);
        break;
    case AtMost:
        narrowBySize(filter, 0, value);
        break;
    case Below:
        if (*value == 0)
            filter.minSize = kUnknownSize;
        else
            narrowBySize(filter, 0, *value - 1);
        break;
    case Equal:
        narrowBySize(filter, *value, value);
        break;
    }
    return true;
}

bool parseDateToken(QStringView token, const QDateTime& now, EntryFilter& filter)
{
    QStringView s = token.sliced(3).trimmed(); // after "dm:"
    if (s.isEmpty())
        return false;
    const QString word = s.toString().toLower();
    const QDate today = now.date();
    const auto since = [&](const QDateTime& from) {
        filter.after = std::max(filter.after, fileTimeAt(from));
        return true;
    };
    const auto between = [&](const QDateTime& from, const QDateTime& to) {
        filter.after = std::max(filter.after, fileTimeAt(from));
        const FileTime before = fileTimeAt(to);
        filter.before = filter.before == 0 ? before : std::min(filter.before, before);
        return true;
    };
    if (word == u"today")
        return since(today.startOfDay());
    if (word == u"yesterday")
        return between(today.addDays(-1).startOfDay(), today.startOfDay());
    if (word == u"thisweek")
        return since(today.addDays(1 - today.dayOfWeek()).startOfDay());
    if (word == u"thismonth")
        return since(QDate(today.year(), today.month(), 1).startOfDay());
    if (word == u"thisyear")
        return since(QDate(today.year(), 1, 1).startOfDay());
    // "7d", "2w", "3m", "1y": within the last so many.
    if (word.size() >= 2 && word.back().isLetter()) {
        bool ok = false;
        const int n = word.first(word.size() - 1).toInt(&ok);
        if (ok && n >= 0) {
            switch (word.back().unicode()) {
            case u'd':
                return since(now.addDays(-n));
            case u'w':
                return since(now.addDays(-7LL * n));
            case u'm':
                return since(now.addMonths(-n));
            case u'y':
                return since(now.addYears(-n));
            default:
                break;
            }
        }
    }
    if (const qsizetype dots = s.indexOf(u".."); dots >= 0) {
        const auto from = parseDateValue(s.first(dots));
        const auto to = parseDateValue(s.sliced(dots + 2));
        if (!from || !to || from->first > to->first)
            return false;
        return between(from->first, to->second);
    }
    if (s.startsWith(u">=") || s.startsWith(u'>')) {
        const bool inclusive = s.startsWith(u">=");
        const auto value = parseDateValue(s.sliced(inclusive ? 2 : 1));
        return value && since(inclusive ? value->first : value->second);
    }
    if (s.startsWith(u"<=") || s.startsWith(u'<')) {
        const bool inclusive = s.startsWith(u"<=");
        const auto value = parseDateValue(s.sliced(inclusive ? 2 : 1));
        if (!value)
            return false;
        const FileTime before = fileTimeAt(inclusive ? value->second : value->first);
        filter.before = filter.before == 0 ? before : std::min(filter.before, before);
        return true;
    }
    const auto value = parseDateValue(s);
    return value && between(value->first, value->second);
}

QString sizeText(std::uint64_t bytes)
{
    static constexpr const char16_t* kUnits[] = {u"B", u"KB", u"MB", u"GB", u"TB"};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1000 && unit + 1 < std::size(kUnits)) {
        value /= 1024;
        ++unit;
    }
    if (unit == 0)
        return QString::number(bytes) + u" B";
    // Three figures: 1.23 MB, 12.3 MB, 123 MB.
    const int decimals = value < 10 ? 2 : value < 100 ? 1 : 0;
    return QString::number(value, 'f', decimals) + u' ' + kUnits[unit];
}

ParsedQuery parseQuery(const QString& text, bool regexTerms, bool allowFuzzyPrefix)
{
    ParsedQuery q;
    qsizetype start = 0;
    const auto spans = pieces(text);
    for (const Piece& piece : spans) {
        if (piece.quoted || QStringView(text).sliced(piece.start, piece.end - piece.start) != u"|")
            continue;
        const QString branch = text.sliced(start, piece.start - start).trimmed();
        if (branch.isEmpty() || q.alternatives.size() >= 32) {
            q.error = branch.isEmpty() ? QObject::tr("“|”两侧都需要搜索条件") : QObject::tr("搜索条件过多");
            return q;
        }
        q.alternatives.push_back(parseQuery(branch, regexTerms, allowFuzzyPrefix));
        start = piece.end;
    }
    if (!q.alternatives.empty()) {
        const QString branch = text.sliced(start).trimmed();
        if (branch.isEmpty()) {
            q.error = QObject::tr("“|”两侧都需要搜索条件");
            return q;
        }
        q.alternatives.push_back(parseQuery(branch, regexTerms, allowFuzzyPrefix));
        for (const ParsedQuery& group : q.alternatives) {
            q.highlights.append(group.highlights);
            q.fuzzyHighlights.append(group.fuzzyHighlights);
            if (!group.error.isEmpty())
                q.error = group.error;
        }
        q.highlights.removeDuplicates();
        q.fuzzyHighlights.removeDuplicates();
        return q;
    }
    // A path typed or pasted whole ("C:\Users\me\Tencent Files\x") is one
    // term: its spaces are in the names, not between terms.
    const pathtext::TypedPath typed = regexTerms ? pathtext::TypedPath() : pathtext::splitTyped(text);
    struct Token { QString text; bool quotedLiteral; };
    std::vector<Token> tokens;
    const auto addWords = [&](const QString& from, const std::vector<Piece>& words) {
        for (const Piece& span : words) {
            const QString raw = from.sliced(span.start, span.end - span.start);
            const QString word = queryWords(raw).value(0);
            if (!word.isEmpty())
                tokens.push_back({word, raw.startsWith(u'"')});
        }
    };
    if (typed.folder.isEmpty()) {
        addWords(text, spans);
    } else {
        const QString folder = typed.folder.endsWith(u'\\') ? typed.folder : typed.folder + u'\\';
        const QString rest = typed.name.trimmed();
        // No name starts with a space: after "\ " the folder's path has ended,
        // and syntax tokens or several words there are separate terms ("D:\ 报告 2025", "D:\ ^foo").
        if (!typed.name.isEmpty() && typed.name.front().isSpace()
            && (rest.startsWith(u'!') || rest.startsWith(u'^') || rest.endsWith(u'$')
                || std::ranges::any_of(rest, [](QChar c) { return c.isSpace(); }))) {
            tokens.push_back({folder, false});
            addWords(typed.name, pieces(typed.name));
        } else {
            tokens.push_back({folder + rest, false});
        }
    }
    const QDateTime now = QDateTime::currentDateTime();
    for (auto [token, quotedLiteral] : tokens) {
        if (!quotedLiteral) {
            if (token.startsWith(u"size:", Qt::CaseInsensitive) && parseSizeToken(token, q.filter))
                continue;
            if (token.startsWith(u"dm:", Qt::CaseInsensitive) && parseDateToken(token, now, q.filter))
                continue;
            if (token.startsWith(u"ext:", Qt::CaseInsensitive)) {
                const QStringList exts = token.mid(4).split(QRegularExpression(u"[,;|]"_s), Qt::SkipEmptyParts);
                for (QString ext : exts) {
                    while (ext.startsWith(u'*') || ext.startsWith(u'.'))
                        ext.remove(0, 1);
                    if (!ext.isEmpty())
                        q.extensions.push_back(foldedUtf8(ext));
                }
                continue;
            }
        }

        QueryTerm term;
        term.quoted = quotedLiteral;
        if (!quotedLiteral && token.size() > 1 && token.startsWith(u'!')) {
            term.negated = true;
            token.remove(0, 1);
        }

        const qsizetype regexPrefix = quotedLiteral ? 0
            : token.startsWith(u"regex:", Qt::CaseInsensitive) ? 6
            : token.startsWith(u"re:", Qt::CaseInsensitive) ? 3 : 0;
        const bool prefixed = regexPrefix != 0;
        const bool regex = prefixed || regexTerms;
        const bool prefix = !quotedLiteral && token.startsWith(u'^');
        const bool suffix = !quotedLiteral && token.endsWith(u'$');
        if (regex || prefix || suffix) {
            QString pattern;
            if (regex) {
                pattern = prefixed ? token.mid(regexPrefix) : token;
            } else {
                token = token.mid(prefix ? 1 : 0, token.size() - (prefix ? 1 : 0) - (suffix ? 1 : 0));
                pattern = (prefix ? u"\\A"_s : QString()) + QRegularExpression::escape(token)
                    + (suffix ? u"\\z"_s : QString());
            }
            term.regex = true;
            term.text = foldedUtf8(token);
            term.expression = QRegularExpression(u"(*LIMIT_MATCH=10000)(*LIMIT_DEPTH=100)"_s + pattern,
                QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
            if ((regex && pattern.isEmpty()) || !term.expression.isValid()) {
                q.error = QObject::tr("正则表达式无效：%1").arg(pattern.isEmpty() ? QObject::tr("请输入表达式")
                    : term.expression.errorString());
                return q;
            }
            term.expression.optimize();
            // Anchors use the same Unicode case folding as an explicit regex.
            // A folded byte search for the entire token would reject e.g. ^über on Überblick.
            term.literal = foldedUtf8(requiredLiteral(pattern));
            if (regex)
                term.regexPrefilter = buildRegexPrefilter(pattern, !term.literal.empty());
            else if (!term.literal.empty() && term.literal == term.text) {
                term.regexPrefilter.literalPrefix = prefix;
                term.regexPrefilter.literalSuffix = suffix;
            }
            // PCRE also folds long s and the Kelvin sign to ASCII. Let the
            // expression decide those names without disabling the fast scan.
            auto& any = term.regexPrefilter.anyLiterals;
            if (term.literal.find_first_of("ks") != std::string::npos)
                any.push_back(std::exchange(term.literal, {}));
            for (const auto& [letter, other] : {std::pair {'s', "ſ"}, {'k', "K"}}) {
                if (std::ranges::any_of(any, [letter](const auto& s) { return s.find(letter) != std::string::npos; }))
                    any.emplace_back(other);
            }
            if (!regex && !term.negated && !token.isEmpty())
                q.highlights.append(token);
            q.terms.push_back(std::move(term));
            continue;
        }

        if (!quotedLiteral && allowFuzzyPrefix) {
            const qsizetype fuzzyPrefix = token.startsWith(u"fuzzy:", Qt::CaseInsensitive) ? 6
                : token.startsWith(u"fz:", Qt::CaseInsensitive) ? 3 : 0;
            if (fuzzyPrefix != 0) {
                token = token.mid(fuzzyPrefix);
                if (token.isEmpty())
                    continue;
                term.fuzzy = true;
            }
        }

        if (!quotedLiteral && std::any_of(token.cbegin(), token.cend(), isPathSeparator)) {
            QStringList parts = token.split(separatorRegex());
            const QString last = parts.takeLast();
            for (const QString& part : parts) {
                if (!part.isEmpty())
                    term.ancestors.push_back(foldedUtf8(part));
            }
            token = last;
            if (token.isEmpty())
                term.fuzzy = false;
        }

        term.wildcard = !quotedLiteral && !term.fuzzy && (token.contains(u'*') || token.contains(u'?'));
        term.text = foldedUtf8(token);
        if (term.wildcard) {
            std::size_t run = 0; // where the literal run between wildcards began
            for (std::size_t i = 0; i <= term.text.size(); ++i) {
                if (i == term.text.size() || term.text[i] == '*' || term.text[i] == '?') {
                    if (i - run > term.literal.size())
                        term.literal = term.text.substr(run, i - run);
                    run = i + 1;
                }
            }
        }
        if (term.text.empty() && term.ancestors.empty())
            continue;
        if (!term.negated && !term.wildcard && !token.isEmpty()) {
            q.highlights.append(token);
            if (term.fuzzy)
                q.fuzzyHighlights.append(token);
        }
        q.terms.push_back(std::move(term));
    }
    return q;
}

bool isFuzzyEligible(const ParsedQuery& query) noexcept
{
    if (!query.error.isEmpty())
        return false;
    if (!query.alternatives.empty())
        return std::ranges::any_of(query.alternatives, [](const ParsedQuery& b) { return isFuzzyEligible(b); });
    return std::ranges::any_of(query.terms, [](const QueryTerm& t) {
        return !t.negated && !t.wildcard && !t.regex && !t.quoted && !t.fuzzy
            && fuzzy::isEligibleAutoTerm(t.text);
    });
}

bool ParsedQuery::hasFilters() const noexcept
{
    return filter.any() || std::ranges::any_of(alternatives, [](const ParsedQuery& q) { return q.hasFilters(); });
}

std::vector<ParsedQuery> homophoneQueries(const ParsedQuery& query)
{
    if (!query.alternatives.empty() || !query.error.isEmpty()
        || std::ranges::any_of(query.terms, [](const QueryTerm& t) { return t.regex || t.fuzzy; }))
        return {};
    constexpr std::size_t kMostQueries = 8; // each is a search over the whole index
    // Each term to read, in pieces: a Chinese character's readings, or a run
    // of other characters as it is (one "reading").
    struct Spoken {
        std::size_t term;
        std::vector<QStringList> pieces;
    };
    std::vector<Spoken> spoken;
    for (std::size_t i = 0; i < query.terms.size(); ++i) {
        const QueryTerm& t = query.terms[i];
        if (t.negated || t.quoted || t.wildcard || t.text.empty())
            continue;
        std::vector<QStringList> pieces;
        QString run;
        bool han = false;
        for (const char32_t c : wtf8::toQString(t.text).toUcs4()) {
            const pinyin::Readings readings = pinyin::readings(c);
            if (readings.count == 0) {
                run.append(QString::fromUcs4(&c, 1));
                continue;
            }
            if (!run.isEmpty())
                pieces.push_back({std::exchange(run, QString())});
            QStringList options;
            for (const std::string_view reading : readings)
                options.append(QString::fromLatin1(reading));
            pieces.push_back(std::move(options));
            han = true;
        }
        if (!han)
            continue;
        if (!run.isEmpty())
            pieces.push_back({run});
        spoken.push_back({i, std::move(pieces)});
    }
    if (spoken.empty())
        return {};

    // The characters with more than one reading, and which reading each takes
    // in the query being made: counted up as an odometer (the first character
    // slowest), so the first query is every character's most common reading.
    std::vector<std::pair<std::size_t, std::size_t>> several; // in spoken, piece
    for (std::size_t s = 0; s < spoken.size(); ++s) {
        for (std::size_t p = 0; p < spoken[s].pieces.size(); ++p) {
            if (spoken[s].pieces[p].size() > 1)
                several.push_back({s, p});
        }
    }
    std::vector<qsizetype> chosen(several.size(), 0);
    std::vector<ParsedQuery> queries;
    for (;;) {
        ParsedQuery q = query;
        q.highlights.clear();
        std::vector<QString> texts(spoken.size());
        for (std::size_t s = 0; s < spoken.size(); ++s) {
            QString text;
            for (std::size_t p = 0; p < spoken[s].pieces.size(); ++p) {
                const auto it = std::find(several.begin(), several.end(), std::pair {s, p});
                const qsizetype which = it == several.end() ? 0 : chosen[static_cast<std::size_t>(it - several.begin())];
                // Written apart: a character typed is a character of the
                // name, read whole (pinyin::Matcher, GitHub #615).
                if (p > 0)
                    text += QLatin1Char(pinyin::kSyllableMark);
                text += spoken[s].pieces[p][which];
            }
            q.terms[spoken[s].term].text = foldedUtf8(text);
            texts[s] = text;
        }
        // The highlights as parseQuery gives them (one per term that is
        // neither an exclusion nor a wildcard, in order): the pinyin for the
        // terms read, the rest as they were.
        qsizetype k = 0;
        for (std::size_t i = 0; i < q.terms.size(); ++i) {
            const QueryTerm& t = q.terms[i];
            if (t.negated || t.wildcard || t.text.empty())
                continue;
            const auto it = std::find_if(spoken.begin(), spoken.end(), [&](const Spoken& s) { return s.term == i; });
            if (it != spoken.end())
                q.highlights.append(texts[static_cast<std::size_t>(it - spoken.begin())]);
            else if (k < query.highlights.size())
                q.highlights.append(query.highlights[k]);
            ++k;
        }
        queries.push_back(std::move(q));
        if (queries.size() >= kMostQueries)
            break;
        // The next combination, the last character's reading changing fastest.
        std::size_t d = several.size();
        while (d > 0) {
            --d;
            if (++chosen[d] < spoken[several[d].first].pieces[several[d].second].size())
                break;
            chosen[d] = 0;
            if (d == 0)
                return queries; // every combination made
        }
        if (several.empty())
            break;
    }
    return queries;
}

std::vector<ParsedQuery> parseConditions(const QStringList& texts)
{
    std::vector<ParsedQuery> conditions;
    for (const QString& text : texts) {
        ParsedQuery condition = parseQuery(text);
        if (condition.error.isEmpty() && !condition.isEmpty())
            conditions.push_back(std::move(condition));
    }
    return conditions;
}

NameMatcher::NameMatcher(const ParsedQuery& query, bool autoFuzzy, Spelling spelling)
    : m_filesOnly(query.filesOnly)
    , m_chinese(spelling == Spelling::Chinese)
    , m_hidden(query.hiddenFolders)
    , m_extensions(query.extensions)
    , m_excluded(query.excludedExtensions)
    , m_excludedNames(query.excludedFileNames)
{
    m_invalid = !query.error.isEmpty();
    m_filter = query.filter;
    for (const ParsedQuery& branch : query.alternatives) {
        m_alternatives.emplace_back(branch, autoFuzzy, spelling);
        m_alternatives.back().m_suffixQuery = false; // one OR branch must not outrank the others
        m_hasFuzzy = m_hasFuzzy || m_alternatives.back().hasFuzzyTerms();
    }
    for (const ParsedQuery& condition : query.conditions)
        m_conditions.emplace_back(condition, false, Spelling::Literal);
    for (const std::string& e : m_excluded)
        m_excludedLongest = std::max(m_excludedLongest, e.size());
    for (const auto& t : query.terms) {
        if (t.negated) {
            m_negative.push_back(t); // plain exclusions stay literal; only explicit !fz: is fuzzy
            if (t.fuzzy)
                m_hasFuzzy = true;
            continue;
        }
        const bool explicitFuzzy = t.fuzzy && !t.text.empty();
        const bool termAutoFuzzy = autoFuzzy && !explicitFuzzy && !t.wildcard && !t.regex && !t.quoted
            && fuzzy::isEligibleAutoTerm(t.text);
        const std::string_view text
            = t.wildcard || t.regex || explicitFuzzy ? std::string_view() : std::string_view(t.text);
        Positive p {t, pinyin::Matcher(text), pinyin::Matcher(text, true), {}, false, explicitFuzzy, termAutoFuzzy,
            (explicitFuzzy || termAutoFuzzy) ? fuzzy::codePointCount(t.text) : 0};
        p.initials = !explicitFuzzy && text.size() >= 2 && text.size() <= 12
            && std::ranges::all_of(text, [](unsigned char c) {
                   return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
               });
        if (explicitFuzzy || termAutoFuzzy)
            m_hasFuzzy = true;
        const bool flexible = spelling != Spelling::Literal && !t.quoted && !t.regex && !t.wildcard && !explicitFuzzy;
        if (flexible && !text.empty())
            p.folded = namefold::queryKey(text, m_chinese);
        for (const std::string& segment : t.ancestors)
            p.folders.push_back({pinyin::Matcher(segment), flexible ? namefold::queryKey(segment, m_chinese) : std::string()});
        m_positive.push_back(std::move(p));
    }
    // Longest term first: it rejects the most names before the others are tried.
    std::stable_sort(m_positive.begin(), m_positive.end(),
        [](const Positive& a, const Positive& b) { return a.term.text.size() > b.term.text.size(); });

    // With something else to find in the name (another term, an extension),
    // a plain word may be a folder's instead: "src app" finds src\app\.
    if (m_positive.size() + (m_extensions.empty() ? 0 : 1) >= 2) {
        for (std::size_t i = 0; i < m_positive.size() && i < 64; ++i) {
            const QueryTerm& t = m_positive[i].term;
            if (!t.wildcard && !t.regex && !t.fuzzy && !t.text.empty() && t.ancestors.empty())
                m_folderTerms |= std::uint64_t {1} << i;
        }
    }
    for (std::size_t i = 0; i < m_positive.size() && i < 64; ++i) {
        const QueryTerm& t = m_positive[i].term;
        if (!t.wildcard && !t.regex && !t.text.empty() && !(m_folderTerms >> i & 1)) {
            m_quick = static_cast<int>(i);
            break;
        }
    }
    m_quickDecides = m_quick >= 0 && m_positive.size() == 1 && m_negative.empty() && m_extensions.empty();
    if (m_positive.size() == 1 && m_alternatives.empty()) {
        const QueryTerm& t = m_positive.front().term;
        m_suffixQuery = !t.wildcard && !t.regex && !t.fuzzy && t.text.starts_with('.') && !t.text.ends_with('.');
    }
}

namespace {

NameMatcher::MatchResult betterMatch(NameMatcher::MatchResult a, NameMatcher::MatchResult b) noexcept
{
    if (!a.matched())
        return b;
    if (!b.matched())
        return a;
    if (a.fuzzy != b.fuzzy)
        return a.fuzzy ? b : a;
    return a.score >= b.score ? a : b;
}

int scoreWithCoverage(int score, std::size_t covered, std::size_t length) noexcept
{
    if (length && covered)
        score += static_cast<int>(25 * std::min(covered, length) / length);
    // Negative means no match. A less common reading in the middle of a
    // long name (hang in 年度银行账单明细.xlsx) can cost more than it earns.
    return std::max(0, score);
}

bool programInitials(std::string_view name, std::size_t extLength, std::string_view initials)
{
    if (extLength != 3 || name.size() <= extLength + 1)
        return false;
    const std::string_view extension = name.substr(name.size() - extLength);
    constexpr std::string_view programs[] {"exe", "com", "lnk", "bat", "cmd", "ps1"};
    if (!std::ranges::any_of(programs, [&](std::string_view ext) { return text::equalsFolded(extension, ext); }))
        return false;
    return text::wordInitialsMatch(name.substr(0, name.size() - extLength - 1), initials);
}

// Index names are stored with padding, so they can use the SIMD search.
template <bool Padded> std::size_t find(std::string_view haystack, std::string_view folded)
{
    if constexpr (Padded)
        return text::findFoldedPadded(haystack, folded);
    else
        return text::findFolded(haystack, folded);
}

// A byte hit on ｶ in ｶﾞ ends in the middle of a voiced syllable. Look for
// a later literal before trying alternate spellings. Explicit syntax keeps
// the usual literal comparison.
template <bool Padded> std::size_t findPlain(std::string_view name, std::string_view term, std::string_view key)
{
    auto pos = find<Padded>(name, term);
    if (!key.empty() && term.size() >= 3 && static_cast<unsigned char>(term.back()) >= 0x80) {
        while (pos != text::npos && kana::splits(name, pos + term.size()))
            pos = text::findFolded(name, term, pos + term.size());
    }
    return pos;
}

template <bool Padded> bool regexMatchesTerm(const QueryTerm& t, std::string_view name, NameMatcher::NameScan* scan = nullptr)
{
    const QueryTerm::RegexPrefilter& pf = t.regexPrefilter;
    if (pf.literalPrefix || pf.literalSuffix) {
        const std::size_t n = t.text.size();
        if (name.size() < n)
            return false;
        const auto part = pf.literalPrefix && pf.literalSuffix ? name
            : name.substr(pf.literalPrefix ? 0 : name.size() - n, n);
        if (text::equalsFolded(part, t.text))
            return true;
        // Only a longer UTF-8 spelling (ſ or K) can still match this edge.
        if (pf.anyLiterals.empty() || text::findFirstNonAscii(part.data(), part.size()) == part.size())
            return false;
    }
    if (!t.literal.empty() && find<Padded>(name, t.literal) == text::npos)
        return false;
    if (!pf.anyLiterals.empty()) {
        bool any = false;
        for (const std::string& lit : pf.anyLiterals) {
            if (find<Padded>(name, lit) != text::npos) {
                any = true;
                break;
            }
        }
        if (!any)
            return false;
    }
    if (pf.minRun > 0) {
        const RunCheck rc = checkAsciiClassRun(name, pf);
        if (rc == RunCheck::NoMatch)
            return false;
        if (rc == RunCheck::ExactMatch)
            return true;
    }
    // QRegularExpression copies share their data. For frequent matches
    // compiling once per chunk avoids contention between workers. Keep
    // using the original for sparse candidates where compiling costs more.
    constexpr unsigned kShareThrough = 64;
    if (!scan || (!scan->expression && ++scan->calls <= kShareThrough))
        return regexMatches(t.expression, name);
    if (!scan->expression)
        scan->expression.emplace(t.expression.pattern(), t.expression.patternOptions());
    Q_ASSERT(*scan->expression == t.expression);
    return regexMatches(*scan->expression, name);
}

} // namespace

template <bool Padded, typename Han, typename AncestorsMatch, typename FolderTerms>
NameMatcher::MatchResult NameMatcher::score(std::string_view name, bool isDir, Han&& han, std::size_t extLength,
    AncestorsMatch&& ancestorsMatch, FolderTerms&& folderTerms, bool skipFuzzyScore, bool skipPreVerifiedRegex) const
{
    if (m_invalid || (m_filesOnly && isDir))
        return {};
    int score = 0;
    bool usedFuzzy = false;
    int literalNameTerms = 0;
    std::size_t covered = 0;
    std::optional<pinyin::Span> pinyinMatch; // of a lone term, for the exact-name bonus
    std::uint64_t elsewhere = 0; // terms not in the name, to be found in its folders
    std::uint64_t deferredFuzzy = 0; // fuzzy-candidate terms deferred until cheap filters & folders pass
    bool nonDeferredInName = !m_extensions.empty(); // something non-deferred is in the name (checked below)
    std::size_t nameChars = 0;
    const auto countNameChars = [&] {
        if (nameChars == 0)
            nameChars = fuzzy::codePointCount(name);
        return nameChars;
    };

    for (std::size_t i = 0; i < m_positive.size(); ++i) {
        const Positive& p = m_positive[i];
        const QueryTerm& t = p.term;
        if (!t.text.empty() || t.regex) {
            if (t.regex) {
                if (!skipPreVerifiedRegex && !regexMatchesTerm<Padded>(t, name))
                    return {};
                score += 20;
                ++literalNameTerms;
                nonDeferredInName = true;
            } else if (t.wildcard) {
                if (!t.literal.empty() && find<Padded>(name, t.literal) == text::npos)
                    return {};
                if (!text::globMatch(name, t.text))
                    return {};
                score += 10;
                covered += static_cast<std::size_t>(
                    std::count_if(t.text.begin(), t.text.end(), [](char c) { return c != '*' && c != '?'; }));
                ++literalNameTerms;
                nonDeferredInName = true;
            } else if (p.explicitFuzzy) {
                if (!fuzzy::isSubsequence(name, t.text))
                    return {};
                if (i < 64) {
                    deferredFuzzy |= std::uint64_t {1} << i;
                } else {
                    const auto matched = fuzzy::matchScore(name, t.text);
                    if (!matched)
                        return {};
                    score += fuzzy::normalizedScore(*matched, p.patternChars, countNameChars());
                    usedFuzzy = true;
                    nonDeferredInName = true;
                }
            } else if (std::size_t pos = findPlain<Padded>(name, t.text, p.folded); pos != text::npos) {
                int bonus = 4;
                if (pos == 0) {
                    bonus = 30;
                } else {
                    // Prefer an occurrence that starts a word ("my_report" > "deportation").
                    for (int tries = 0; tries < 4 && pos != text::npos; ++tries) {
                        if (text::isWordStart(name, pos)) {
                            bonus = 18;
                            break;
                        }
                        pos = text::findFolded(name, t.text, pos + 1);
                    }
                }
                score += bonus;
                covered += t.text.size();
                ++literalNameTerms;
                nonDeferredInName = true;
            } else if (const int variant = namefold::score(name, t.text, p.folded, m_chinese); variant >= 0) {
                score += variant;
                ++literalNameTerms;
                nonDeferredInName = true;
            } else {
                // Not spelled out: maybe as pinyin ("bg" for 报告), ranked a little lower,
                // and lower still when it takes a less common reading (解 as xie).
                auto span = p.pinyin.valid() && han() ? p.pinyin.findUtf8(name) : std::nullopt;
                if (!span && p.initials && !isDir && programInitials(name, extLength, t.text)) {
                    score += 12; // below literal word matches, above a word's middle
                    covered += t.text.size();
                    ++literalNameTerms;
                    nonDeferredInName = true;
                } else if (!span && p.autoFuzzy) {
                    if (fuzzy::isSubsequence(name, t.text, true)) {
                        if (i < 64) {
                            deferredFuzzy |= std::uint64_t {1} << i;
                        } else if (const auto matched = fuzzy::matchScore(name, t.text);
                                   matched && fuzzy::passesAutoThreshold(*matched, p.patternChars)) {
                            score += fuzzy::normalizedScore(*matched, p.patternChars, countNameChars());
                            usedFuzzy = true;
                            nonDeferredInName = true;
                        } else {
                            return {};
                        }
                    } else if (i < 64 && (m_folderTerms >> i & 1)) {
                        elsewhere |= std::uint64_t {1} << i;
                        continue;
                    } else {
                        return {};
                    }
                } else if (!span) {
                    if (i < 64 && (m_folderTerms >> i & 1)) {
                        elsewhere |= std::uint64_t {1} << i;
                        continue;
                    }
                    return {};
                } else {
                    int bonus = -12;
                    if (const auto common = p.commonPinyin.findUtf8(name)) {
                        span = common;
                        bonus = 0;
                    }
                    bonus += span->start == 0 ? 26 : text::isWordStart(name, span->start) ? 16 : 4;
                    score += bonus;
                    covered += span->length;
                    pinyinMatch = span;
                    ++literalNameTerms;
                    nonDeferredInName = true;
                }
            }
        }
        if (!t.ancestors.empty() && !ancestorsMatch(t.ancestors, p.folders.data()))
            return {};
    }

    // "!draft" leaves out names with "draft"; "!node_modules\" everything in
    // such a folder; "!tmp\*.log" only the .log files in one; "!fz:abc" fuzzy exclusion.
    for (const auto& t : m_negative) {
        const bool nameHit
            = t.regex ? regexMatchesTerm<Padded>(t, name)
            : t.fuzzy ? fuzzy::isSubsequence(name, t.text)
            : t.text.empty() || (t.wildcard ? text::globMatch(name, t.text) : find<Padded>(name, t.text) != text::npos);
        if (nameHit && (t.ancestors.empty() || ancestorsMatch(t.ancestors, nullptr)))
            return {};
    }

    if (!m_extensions.empty()) {
        if (isDir || extLength == 0)
            return {};
        const std::string_view ext = name.substr(name.size() - extLength);
        const bool ok = std::any_of(
            m_extensions.begin(), m_extensions.end(), [&](const std::string& e) { return text::equalsFolded(ext, e); });
        if (!ok)
            return {};
    }

    // Check known folder terms before running deferred Smith-Waterman V2 DP so
    // multi-term queries (e.g. "core nsrch") reject entries with non-matching
    // ancestor folders without paying for fuzzy DP on every candidate name.
    bool foldersLoaded = false;
    std::uint64_t cachedFolders = 0;
    const auto loadFolders = [&] {
        if (!foldersLoaded) {
            cachedFolders = folderTerms();
            foldersLoaded = true;
        }
        return cachedFolders;
    };
    if (elsewhere != 0) {
        if ((!nonDeferredInName && deferredFuzzy == 0) || (loadFolders() & elsewhere) != elsewhere)
            return {};
    }

    int fuzzyInName = 0;
    for (std::uint64_t bits = deferredFuzzy; bits != 0; bits &= bits - 1) {
        const auto i = static_cast<std::size_t>(std::countr_zero(bits));
        const Positive& p = m_positive[i];
        const QueryTerm& t = p.term;
        if (skipFuzzyScore && m_quickDecides && t.ancestors.empty()) {
            score += 1;
            usedFuzzy = true;
            ++fuzzyInName;
        } else if (const auto matched = fuzzy::matchScore(name, t.text);
                   matched && (p.explicitFuzzy || fuzzy::passesAutoThreshold(*matched, p.patternChars))) {
            score += fuzzy::normalizedScore(*matched, p.patternChars, countNameChars());
            usedFuzzy = true;
            ++fuzzyInName;
        } else if (!p.explicitFuzzy && (m_folderTerms >> i & 1) && (loadFolders() >> i & 1)) {
            elsewhere |= std::uint64_t {1} << i;
        } else {
            return {};
        }
    }

    // The rest in the folders it is in: a little, below any place in the name.
    if (elsewhere != 0) {
        if (!nonDeferredInName && fuzzyInName == 0)
            return {};
        score += 3 * std::popcount(elsewhere);
    }

    // In multi-term queries mixing literal/folder terms and fuzzy terms, keep
    // literal matches ahead of entries where all terms matched only fuzzily.
    if (usedFuzzy && m_positive.size() > 1)
        score += literalNameTerms * 100 + std::popcount(elsewhere) * 85;

    bool exactSuffix = false;
    if (!usedFuzzy && m_positive.size() == 1 && !m_positive[0].term.wildcard && !m_positive[0].term.regex
        && !m_positive[0].term.text.empty()) {
        const std::string& t = m_positive[0].term.text;
        exactSuffix = m_suffixQuery && !isDir && name.size() >= t.size()
            && text::equalsFolded(name.substr(name.size() - t.size()), t);
        const std::size_t stem
            = extLength > 0 && name.size() > extLength + 1 ? name.size() - extLength - 1 : name.size();
        if (pinyinMatch) {
            if (pinyinMatch->start == 0 && pinyinMatch->length >= stem)
                score += 40; // the whole name (without extension) as pinyin
        } else if (text::equalsFolded(name, t)) {
            score += 60; // exact name
        } else if (stem < name.size() && text::equalsFolded(name.substr(0, stem), t)) {
            score += 45; // exact name without extension
        }
    }

    return {scoreWithCoverage(score, covered, name.size()), usedFuzzy, exactSuffix};
}

namespace {

// `pinyin` is null for exclusions, which stay literal.
bool folderMatches(std::string_view folder, bool han, const std::string& segment, const pinyin::Matcher* pinyin,
    bool padded, std::string_view folded, bool chinese)
{
    if ((padded ? findPlain<true>(folder, segment, folded) : findPlain<false>(folder, segment, folded)) != text::npos)
        return true;
    return namefold::score(folder, segment, folded, chinese) >= 0 || (han && pinyin && pinyin->valid() && pinyin->findUtf8(folder));
}

} // namespace

std::uint64_t NameMatcher::termsInFolder(std::string_view name, bool han, bool padded) const
{
    std::uint64_t terms = 0;
    for (std::uint64_t left = m_folderTerms; left != 0; left &= left - 1) {
        const auto i = static_cast<std::size_t>(std::countr_zero(left));
        const auto& p = m_positive[i];
        if (folderMatches(name, han, p.term.text, &p.pinyin, padded, p.folded, m_chinese))
            terms |= std::uint64_t {1} << i;
    }
    return terms;
}

std::uint64_t NameMatcher::termsInFolders(const FileIndex& index, EntryId folder, Folders* folders) const
{
    if (folders && folders->m_slots.empty())
        folders->m_slots.resize(Folders::kSlots);
    const auto slotOf = [&](EntryId id) -> Folders::Slot& { return folders->m_slots[id % Folders::kSlots]; };
    const auto own = [&](EntryId id) {
        const EntryScan& e = index.scan(id);
        std::uint64_t t = termsInFolder(index.name(e), e.flags & EntryFlag::Han, true);
        if (const auto* alias = index.findDisplayName(id))
            t |= termsInFolder(alias->name, alias->hasHan, true);
        return t;
    };

    // Up to a folder known already (or the top), then down again, noting each.
    std::array<EntryId, 64> chain;
    std::size_t length = 0;
    std::uint64_t terms = 0;
    EntryId cur = folder;
    for (; cur != kNoEntry && length < chain.size(); cur = index.parent(cur)) {
        if (folders && slotOf(cur).folder == cur) {
            terms = slotOf(cur).terms;
            break;
        }
        chain[length++] = cur;
    }
    if (length == chain.size()) { // that deep: the rest unnoted
        for (; cur != kNoEntry; cur = index.parent(cur))
            terms |= own(cur);
    }
    while (length > 0) {
        const EntryId id = chain[--length];
        terms |= own(id);
        if (folders)
            slotOf(id) = {id, terms};
    }
    return terms;
}

bool NameMatcher::hasExcludedFiles() const noexcept
{
    return !m_excluded.empty() || !m_excludedNames.empty()
        || std::ranges::any_of(m_alternatives, [](const NameMatcher& m) { return m.hasExcludedFiles(); });
}

int NameMatcher::match(const FileIndex& index, const EntryScan& entry, Folders& folders, EntryId id) const
{
    SkipReason reason = SkipReason::None;
    const MatchResult scored = matchDetailed(index, entry, folders, id, reason, false);
    return reason == SkipReason::None ? scored.score : -1;
}

NameMatcher::MatchResult NameMatcher::matchDetailed(const FileIndex& index, const EntryScan& entry, Folders& folders,
    EntryId id, SkipReason& reason, bool checkExcluded, bool skipFuzzyScore, bool skipPreVerifiedRegex) const
{
    reason = SkipReason::None;
    const MatchResult scored
        = matchShownDetailed(index, entry, folders, id, reason, checkExcluded, skipFuzzyScore, skipPreVerifiedRegex);
    if (!scored.matched())
        return {};
    // Last: only what matches is looked up in its folders.
    if (m_hidden && m_hidden->hides(index, entry, folders.m_hidden)) {
        if (reason == SkipReason::None) {
            reason = SkipReason::HiddenFolder;
            return scored;
        }
        // Skipped by both a hidden folder and a file rule: not shown under either alone.
        reason = SkipReason::None;
        return {};
    }
    return scored;
}

NameMatcher::MatchResult NameMatcher::matchAliasDetailed(const FileIndex& index, const EntryScan& entry,
    Folders& folders, EntryId id, std::string_view aliasName, bool aliasHasHan, SkipReason& reason,
    bool checkExcluded) const
{
    reason = SkipReason::None;
    const MatchResult scored
        = matchShownDetailed(index, entry, folders, id, reason, checkExcluded, false, false, aliasName, aliasHasHan);
    if (!scored.matched())
        return {};
    if (m_hidden && m_hidden->hides(index, entry, folders.m_hidden)) {
        if (reason == SkipReason::None) {
            reason = SkipReason::HiddenFolder;
            return scored;
        }
        reason = SkipReason::None;
        return {};
    }
    return scored;
}

NameMatcher::MatchResult NameMatcher::matchShownDetailed(const FileIndex& index, const EntryScan& entry,
    Folders& folders, EntryId id, SkipReason& reason, bool checkExcluded, bool skipFuzzyScore,
    bool skipPreVerifiedRegex, std::string_view overrideName, bool overrideHan) const
{
    reason = SkipReason::None;
    if (m_invalid)
        return {};
    const bool usingAlias = !overrideName.empty();
    if (!m_conditions.empty()) {
        folders.m_conditions.resize(m_conditions.size());
        for (std::size_t i = 0; i < m_conditions.size(); ++i) {
            if (usingAlias) {
                SkipReason condReason = SkipReason::None;
                const MatchResult cond = m_conditions[i].matchAliasDetailed(
                    index, entry, folders.m_conditions[i], id, overrideName, overrideHan, condReason, false);
                if (!cond.matched() || condReason != SkipReason::None)
                    return {};
            } else if (m_conditions[i].match(index, entry, folders.m_conditions[i], id) < 0) {
                return {};
            }
        }
    }
    if (!m_alternatives.empty()) {
        folders.m_alternatives.resize(m_alternatives.size());
        MatchResult bestShown;
        MatchResult bestExcluded;
        MatchResult bestHidden;
        for (std::size_t i = 0; i < m_alternatives.size(); ++i) {
            SkipReason branchReason = SkipReason::None;
            const MatchResult s = usingAlias
                ? m_alternatives[i].matchAliasDetailed(
                      index, entry, folders.m_alternatives[i], id, overrideName, overrideHan, branchReason, checkExcluded)
                : m_alternatives[i].matchDetailed(
                      index, entry, folders.m_alternatives[i], id, branchReason, checkExcluded, false, false);
            if (!s.matched())
                continue;
            if (branchReason == SkipReason::None)
                bestShown = betterMatch(bestShown, s);
            else if (branchReason == SkipReason::ExcludedFile)
                bestExcluded = betterMatch(bestExcluded, s);
            else if (branchReason == SkipReason::HiddenFolder)
                bestHidden = betterMatch(bestHidden, s);
        }
        if (bestShown.matched())
            return bestShown;
        if (bestExcluded.matched()) {
            reason = SkipReason::ExcludedFile;
            return bestExcluded;
        }
        if (bestHidden.matched()) {
            reason = SkipReason::HiddenFolder;
            return bestHidden;
        }
        return {};
    }
    if (m_filter.any()) {
        if (id == kNoEntry)
            id = index.findChild(entry.parent, index.name(entry), true);
        if (id == kNoEntry || !m_filter.fits(index.modified(id), index.size(id), entry.isDir()))
            return {};
    }
    // A skipped type: a file only (a folder named "x.bak" stays), and before
    // the rest when skipped counts are not asked for, so that the name is not
    // searched for nothing. Not in nameMayMatch: a name is shared by a file
    // and a folder.
    std::size_t entryExtLength = 0;
    const std::string_view entryName
        = usingAlias ? overrideName : (entry.isDir() ? index.name(entry) : index.fileName(entry, entryExtLength));
    bool excludedExt = false;
    if (!m_excluded.empty() && !entry.isDir()) {
        if (entryExtLength > 0 && entryExtLength <= m_excludedLongest) {
            const std::string_view ext = entryName.substr(entryName.size() - entryExtLength);
            if (std::any_of(m_excluded.begin(), m_excluded.end(),
                    [&](const std::string& e) { return text::equalsFolded(ext, e); })) {
                if (!checkExcluded)
                    return {};
                excludedExt = true;
            }
        }
    }
    const MatchResult scored = score<true>(
        entryName, entry.isDir(), [&] { return usingAlias ? overrideHan : (entry.flags & EntryFlag::Han) != 0; },
        entryExtLength,
        [&](const std::vector<std::string>& segments, const FolderTerm* folders) {
            // Walk up from the parent, consuming segments innermost-first.
            auto j = static_cast<std::ptrdiff_t>(segments.size()) - 1;
            for (EntryId cur = entry.parent; cur != kNoEntry && j >= 0; cur = index.parent(cur)) {
                const auto k = static_cast<std::size_t>(j);
                const EntryScan& folder = index.scan(cur);
                const auto* alias = index.findDisplayName(cur);
                const auto matches = [&](std::string_view text, bool han) {
                    return folderMatches(text, han, segments[k], folders ? &folders[k].pinyin : nullptr, true,
                        folders ? std::string_view(folders[k].folded) : std::string_view(), m_chinese);
                };
                if (matches(index.name(folder), folder.flags & EntryFlag::Han) || (alias && matches(alias->name, alias->hasHan)))
                    --j;
            }
            return j < 0;
        },
        [&] { return termsInFolders(index, entry.parent, &folders); }, skipFuzzyScore,
        !usingAlias && skipPreVerifiedRegex && singleRegexPreVerified());
    if (!scored.matched())
        return {};
    // A skipped file name, files only as above; after the rest, as a pattern
    // costs more than an extension and few names that match are skipped.
    if (excludedExt || (!m_excludedNames.empty() && !entry.isDir() && nameMatchesAny(entryName, m_excludedNames))) {
        if (!checkExcluded)
            return {};
        reason = SkipReason::ExcludedFile;
        return scored;
    }
    return scored;
}

NameMatcher::NameCandidate NameMatcher::classifyName(
    std::string_view name, std::size_t fileExtLength, bool han, NameScan* scan) const
{
    if (m_invalid)
        return NameCandidate::None;
    if (!m_alternatives.empty()) {
        NameCandidate best = NameCandidate::None;
        for (const NameMatcher& m : m_alternatives) {
            const NameCandidate c = m.classifyName(name, fileExtLength, han);
            if (c == NameCandidate::Normal)
                return NameCandidate::Normal;
            if (c == NameCandidate::FuzzyOnly)
                best = NameCandidate::FuzzyOnly;
        }
        return best;
    }
    if (m_quick >= 0) {
        const Positive& p = m_positive[static_cast<std::size_t>(m_quick)];
        if (p.explicitFuzzy) {
            if (!fuzzy::isSubsequence(name, p.term.text))
                return NameCandidate::None;
            if (m_quickDecides)
                return NameCandidate::FuzzyOnly;
        } else {
            const bool normal = findPlain<true>(name, p.term.text, p.folded) != text::npos
                || namefold::score(name, p.term.text, p.folded, m_chinese) >= 0
                || (han && p.pinyin.valid() && p.pinyin.findUtf8(name))
                || (p.initials && programInitials(name, fileExtLength, p.term.text));
            if (normal) {
                if (m_quickDecides)
                    return NameCandidate::Normal;
            } else {
                if (!p.autoFuzzy || !fuzzy::isSubsequence(name, p.term.text, true))
                    return NameCandidate::None;
                const auto matched = fuzzy::matchScore(name, p.term.text);
                if (!matched || !fuzzy::passesAutoThreshold(*matched, p.patternChars))
                    return NameCandidate::None;
                if (m_quickDecides)
                    return NameCandidate::FuzzyOnly;
            }
        }
    } else if (!m_hasFuzzy && m_positive.size() == 1 && m_positive[0].term.regex && m_negative.empty()
        && m_extensions.empty()) {
        return regexMatchesTerm<true>(m_positive[0].term, name, scan) ? NameCandidate::Normal : NameCandidate::None;
    } else if (!m_hasFuzzy && !m_positive.empty() && m_extensions.empty() && m_negative.empty()
        && m_positive.size() <= 64
        && (m_positive.size() == 64 ? m_folderTerms == ~std::uint64_t {0}
                                    : m_folderTerms == ((std::uint64_t {1} << m_positive.size()) - 1))) {
        // Multi-term plain query ("report 2025"): skip full score() work; any
        // positive term present in the name suffices for Pass 1.
        for (const Positive& p : m_positive) {
            if (findPlain<true>(name, p.term.text, p.folded) != text::npos
                || namefold::score(name, p.term.text, p.folded, m_chinese) >= 0
                || (han && p.pinyin.valid() && p.pinyin.findUtf8(name))
                || (p.initials && programInitials(name, fileExtLength, p.term.text)))
                return NameCandidate::Normal;
        }
        return NameCandidate::None;
    }
    // What depends on the entry, at its most lenient: a file, in folders
    // that hold every term. Exclusions by folder rule nothing out here (they
    // are the calls without pinyin).
    const MatchResult res = score<true>(
        name, false, [han] { return han; }, fileExtLength,
        [](const std::vector<std::string>&, const FolderTerm* folders) { return folders != nullptr; },
        [] { return ~std::uint64_t {0}; });
    if (!res.matched())
        return NameCandidate::None;
    return res.fuzzy ? NameCandidate::FuzzyOnly : NameCandidate::Normal;
}

bool NameMatcher::singleRegexPreVerified() const noexcept
{
    return !m_invalid && m_alternatives.empty() && m_conditions.empty() && m_positive.size() == 1
        && m_positive[0].term.regex && m_positive[0].term.ancestors.empty() && m_negative.empty()
        && m_extensions.empty();
}

bool NameMatcher::canPreScoreName() const noexcept
{
    return !m_invalid && m_alternatives.empty() && m_conditions.empty() && !m_filter.any()
        && m_quick == 0 && m_quickDecides && !m_hasFuzzy && m_positive[0].term.ancestors.empty();
}

NameMatcher::PreScoredName NameMatcher::preScoreName(
    std::string_view name, std::size_t fileExtLength, bool han, bool checkExcluded) const
{
    PreScoredName out;
    if (!m_excluded.empty() && fileExtLength > 0 && fileExtLength <= m_excludedLongest) {
        const std::string_view ext = name.substr(name.size() - fileExtLength);
        out.excludedFile = std::any_of(m_excluded.begin(), m_excluded.end(),
            [&](const std::string& e) { return text::equalsFolded(ext, e); });
    }
    if (!out.excludedFile && !m_excludedNames.empty())
        out.excludedFile = nameMatchesAny(name, m_excludedNames);

    const Positive& p = m_positive[0];
    const std::string& t = p.term.text;
    const std::size_t fileStem
        = fileExtLength > 0 && name.size() > fileExtLength + 1 ? name.size() - fileExtLength - 1 : name.size();

    if (std::size_t pos = findPlain<true>(name, t, p.folded); pos != text::npos) {
        int base = 4;
        if (pos == 0) {
            base = 30;
        } else {
            for (int tries = 0; tries < 4 && pos != text::npos; ++tries) {
                if (text::isWordStart(name, pos)) {
                    base = 18;
                    break;
                }
                pos = text::findFolded(name, t, pos + 1);
            }
        }
        base = scoreWithCoverage(base, t.size(), name.size());
        int fileScore = base;
        int dirScore = m_filesOnly ? -1 : base;
        if (text::equalsFolded(name, t)) {
            fileScore += 60;
            if (!m_filesOnly)
                dirScore += 60;
            out.exactNameFile = true;
        } else if (fileStem < name.size() && text::equalsFolded(name.substr(0, fileStem), t)) {
            fileScore += 45;
            out.exactNameFile = true;
        }
        out.fileScore = (!checkExcluded && out.excludedFile) ? -1 : fileScore;
        out.dirScore = dirScore;
        out.exactSuffix = m_suffixQuery && name.size() >= t.size()
            && text::equalsFolded(name.substr(name.size() - t.size()), t);
        return out;
    }

    if (const int variant = namefold::score(name, t, p.folded, m_chinese); variant >= 0) {
        out.fileScore = (!checkExcluded && out.excludedFile) ? -1 : variant;
        out.dirScore = m_filesOnly ? -1 : variant;
        return out;
    }

    // An exact name or suffix would have matched literally above.
    // This name already passed classification. Try the preferred reading
    // first so most pinyin hits need only one scan for their score.
    const bool tryPinyin = han && p.pinyin.valid();
    auto span = tryPinyin ? p.commonPinyin.findUtf8(name) : std::nullopt;
    const int penalty = span ? 0 : 12;
    if (tryPinyin && !span)
        span = p.pinyin.findUtf8(name);
    if (span) {
        int base = (span->start == 0 ? 26 : text::isWordStart(name, span->start) ? 16 : 4) - penalty;
        base = scoreWithCoverage(base, span->length, name.size());
        int fileScore = base;
        int dirScore = m_filesOnly ? -1 : base;
        if (span->start == 0) {
            if (span->length >= fileStem)
                fileScore += 40;
            if (!m_filesOnly && span->length >= name.size())
                dirScore += 40;
        }
        out.fileScore = (!checkExcluded && out.excludedFile) ? -1 : fileScore;
        out.dirScore = dirScore;
        return out;
    }

    if (p.initials && programInitials(name, fileExtLength, t)) {
        out.fileScore = (!checkExcluded && out.excludedFile) ? -1 : scoreWithCoverage(12, t.size(), name.size());
        out.dirScore = -1; // programInitials applies only to files
    }
    return out;
}

NameMatcher::ExtFastPath NameMatcher::extensionFastPath() const
{
    ExtFastPath out;
    if (m_invalid || !m_alternatives.empty() || m_hasFuzzy)
        return out;
    if (!m_extensions.empty()) {
        for (const std::string& e : m_extensions) {
            if (e.empty() || e.size() >= 0x80)
                return {};
            if (std::ranges::find(out.extensions, e) == out.extensions.end())
                out.extensions.push_back(e);
        }
        out.decides = m_positive.empty() && m_negative.empty();
        return out;
    }
    // Single or multi-term query containing a wildcard ending in ".<ext>" (e.g. "*.pdf", "report*.pdf", "*.tar.gz").
    for (const Positive& p : m_positive) {
        const QueryTerm& t = p.term;
        if (!t.wildcard || t.text.empty())
            continue;
        const std::size_t dot = t.text.rfind('.');
        if (dot == std::string::npos || dot + 1 >= t.text.size())
            continue;
        const std::string_view suffix = std::string_view(t.text).substr(dot + 1);
        if (suffix.size() >= 0x80 || suffix.find('*') != std::string_view::npos
            || suffix.find('?') != std::string_view::npos)
            continue;
        out.extensions.emplace_back(suffix);
        out.decides = m_positive.size() == 1 && m_negative.empty() && dot == 1 && t.text[0] == '*';
        return out;
    }
    return out;
}

NameMatcher::LiteralFastPath NameMatcher::literalFastPath() const
{
    LiteralFastPath out;
    const auto addPlain = [&](const Positive& p) {
        const bool chinese = m_chinese && pinyin::hasHan(p.folded);
        const bool canonical = p.folded == p.term.text;
        out.terms.push_back({p.term.text, p.pinyin.valid() ? &p.pinyin : nullptr, p.initials, canonical, canonical && chinese});
        if (kana::canTakeMark(p.folded))
            out.decides = false; // check for a following voicing mark in the original name
        if (!p.folded.empty() && p.folded != p.term.text) {
            out.terms.push_back({p.folded, nullptr, false, true, chinese, true});
            if (namefold::hasCircle(p.term.text))
                out.decides = false; // e.g. ① must not pick up the 1 in 2021
        }
    };
    if (m_invalid || !m_alternatives.empty() || m_hasFuzzy || m_positive.empty())
        return out;
    if (m_quick >= 0) {
        const Positive& p = m_positive[static_cast<std::size_t>(m_quick)];
        out.mode = LiteralFastPath::Mode::Required;
        out.decides = m_quickDecides;
        addPlain(p);
        return out;
    }
    // Multi-term plain query ("report 2025"): every positive term is a folder-eligible plain term,
    // and at least one must match the filename itself.
    if (m_extensions.empty() && m_positive.size() <= 8
        && m_folderTerms == ((std::uint64_t {1} << m_positive.size()) - 1)) {
        out.mode = LiteralFastPath::Mode::AnyOf;
        out.decides = m_negative.empty();
        out.terms.reserve(m_positive.size());
        for (const Positive& p : m_positive)
            addPlain(p);
        return out;
    }
    // Required literal inside a positive regex or wildcard term (e.g. "regex:^IMG_\d+", "*report*.txt").
    const QueryTerm* bestLit = nullptr;
    for (const Positive& p : m_positive) {
        const QueryTerm& t = p.term;
        if ((t.regex || t.wildcard) && !t.literal.empty()
            && (!bestLit || t.literal.size() > bestLit->literal.size()))
            bestLit = &t;
    }
    if (bestLit) {
        out.mode = LiteralFastPath::Mode::Required;
        out.decides = false;
        out.terms.push_back({bestLit->literal, nullptr, false});
        return out;
    }
    // Alternatives or Unicode case equivalents, at least one required.
    for (const Positive& p : m_positive) {
        const QueryTerm& t = p.term;
        if (t.regex && !t.regexPrefilter.anyLiterals.empty() && t.regexPrefilter.anyLiterals.size() <= 8) {
            out.mode = LiteralFastPath::Mode::AnyOf;
            out.decides = false;
            out.terms.reserve(t.regexPrefilter.anyLiterals.size());
            for (const std::string& lit : t.regexPrefilter.anyLiterals)
                out.terms.push_back({lit, nullptr, false});
            return out;
        }
    }
    return out;
}

namespace {

void appendKeyBytes(std::string& key, std::string_view s)
{
    const auto len = static_cast<std::uint32_t>(s.size());
    key.append(reinterpret_cast<const char*>(&len), sizeof len);
    key.append(s);
}

} // namespace

NameMatcher::CacheSignature NameMatcher::cacheSignature() const
{
    CacheSignature sig;
    if (m_invalid)
        return sig;
    sig.cacheable = true;
    std::string& key = sig.fullKey;
    key.reserve(64);
    const auto altCount = static_cast<std::uint32_t>(m_alternatives.size());
    key.append(reinterpret_cast<const char*>(&altCount), sizeof altCount);
    if (!m_alternatives.empty()) {
        for (const NameMatcher& alt : m_alternatives) {
            const CacheSignature sub = alt.cacheSignature();
            if (!sub.cacheable)
                return {};
            appendKeyBytes(key, sub.fullKey);
        }
        return sig;
    }
    key.append(reinterpret_cast<const char*>(&m_folderTerms), sizeof m_folderTerms);
    const auto posCount = static_cast<std::uint32_t>(m_positive.size());
    key.append(reinterpret_cast<const char*>(&posCount), sizeof posCount);
    for (const Positive& p : m_positive) {
        const std::uint8_t flags = static_cast<std::uint8_t>(
            (p.term.wildcard ? 1 : 0) | (p.term.regex ? 2 : 0) | (p.explicitFuzzy ? 4 : 0) | (p.autoFuzzy ? 8 : 0)
            | (p.folded.empty() ? 0 : 16) | (m_chinese ? 32 : 0));
        key.push_back(static_cast<char>(flags));
        if (p.term.regex) {
            const QByteArray pat = p.term.expression.pattern().toUtf8();
            appendKeyBytes(key, {pat.data(), static_cast<std::size_t>(pat.size())});
        } else {
            appendKeyBytes(key, p.term.text);
        }
    }
    for (const QueryTerm& n : m_negative) {
        if (!n.ancestors.empty())
            continue; // ancestor-scoped exclusions do not affect classifyName()
        const std::uint8_t flags = static_cast<std::uint8_t>(
            0x80 | (n.wildcard ? 1 : 0) | (n.regex ? 2 : 0) | (n.fuzzy ? 4 : 0));
        key.push_back(static_cast<char>(flags));
        if (n.regex) {
            const QByteArray pat = n.expression.pattern().toUtf8();
            appendKeyBytes(key, {pat.data(), static_cast<std::size_t>(pat.size())});
        } else {
            appendKeyBytes(key, n.text);
        }
    }
    key.push_back(0x7F); // separator before extensions
    for (const std::string& e : m_extensions)
        appendKeyBytes(key, e);

    if (!m_hasFuzzy && m_quick == 0 && m_quickDecides) {
        const Positive& p = m_positive[0];
        // "第1" does not include 第⑩章, but extending it to "第10" does.
        sig.singleSimpleTerm = p.folded.empty() || p.folded.back() < '1' || p.folded.back() > '5';
        sig.termText = p.term.text;
        sig.hasPinyin = p.pinyin.valid();
        sig.hasInitials = p.initials;
        sig.hasSyllableMarks = p.pinyin.hasSyllableMarks();
        sig.checkVariants = !p.folded.empty();
        sig.chinese = m_chinese;
    }
    return sig;
}

bool NameMatcher::canNarrowFrom(const CacheSignature& cached) const noexcept
{
    if (!cached.cacheable || !cached.singleSimpleTerm || cached.termText.empty())
        return false;
    if (m_invalid || !m_alternatives.empty() || m_hasFuzzy || m_quick < 0)
        return false;
    const Positive& p = m_positive[static_cast<std::size_t>(m_quick)];
    if (p.term.text.size() <= cached.termText.size() || !p.term.text.starts_with(cached.termText))
        return false;
    if (!p.folded.empty() && kana::splits(p.term.text, cached.termText.size()))
        return false; // typing ﾞ after ｶ introduces ガ, absent from the earlier results
    if (p.pinyin.valid() && (!cached.hasPinyin || cached.hasSyllableMarks || p.pinyin.hasSyllableMarks()))
        return false;
    if (p.initials && !cached.hasInitials)
        return false;
    if (m_chinese != cached.chinese || (!p.folded.empty() && !cached.checkVariants))
        return false;
    return true;
}

bool NameMatcher::nameMayMatch(std::string_view name, std::size_t fileExtLength, bool han) const
{
    return classifyName(name, fileExtLength, han) != NameCandidate::None;
}

bool NameMatcher::filtersNames() const noexcept
{
    if (!m_alternatives.empty())
        return std::ranges::all_of(m_alternatives, [](const NameMatcher& m) { return m.filtersNames(); });
    if (!m_extensions.empty())
        return true;
    const auto byName = [](const QueryTerm& t) { return t.regex || !t.text.empty(); };
    return std::any_of(m_positive.begin(), m_positive.end(), [&](const Positive& p) { return byName(p.term); })
        || std::any_of(m_negative.begin(), m_negative.end(),
            [&](const QueryTerm& t) { return byName(t) && t.ancestors.empty(); });
}

int NameMatcher::match(const FileIndex& index, const EntryScan& entry) const
{
    Folders folders;
    return match(index, entry, folders);
}

int NameMatcher::matchPath(const QString& fullPath, bool isDir, FileTime modified, FileSize size) const
{
    return matchPathDetailed(fullPath, isDir, modified, size).score;
}

NameMatcher::MatchResult NameMatcher::matchPathDetailed(const QString& fullPath, bool isDir, FileTime modified, FileSize size) const
{
    if (m_invalid)
        return {};
    if (std::ranges::any_of(m_conditions, [&](const NameMatcher& m) { return m.matchPath(fullPath, isDir, modified, size) < 0; }))
        return {};
    if (!m_alternatives.empty()) {
        MatchResult best;
        for (const NameMatcher& m : m_alternatives)
            best = betterMatch(best, m.matchPathDetailed(fullPath, isDir, modified, size));
        return best;
    }
    if (!m_filter.fits(modified, size, isDir))
        return {};
    QStringList parts = fullPath.split(separatorRegex(), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return {};
    const std::string name = wtf8::fromUtf16(wtf8::view(parts.takeLast()));
    const std::size_t extLength = extensionLength(name, isDir);
    return score<false>(
        name, isDir, [&] { return pinyin::hasHan(name); }, extLength,
        [&](const std::vector<std::string>& segments, const FolderTerm* folders) {
            auto j = static_cast<std::ptrdiff_t>(segments.size()) - 1;
            for (auto it = parts.crbegin(); it != parts.crend() && j >= 0; ++it) {
                const auto k = static_cast<std::size_t>(j);
                const std::string folder = wtf8::fromUtf16(wtf8::view(*it));
                if (folderMatches(folder, pinyin::hasHan(folder), segments[k], folders ? &folders[k].pinyin : nullptr,
                        false, folders ? std::string_view(folders[k].folded) : std::string_view(), m_chinese))
                    --j;
            }
            return j < 0;
        },
        [&] {
            std::uint64_t terms = 0;
            for (const QString& part : parts) {
                const std::string folder = wtf8::fromUtf16(wtf8::view(part));
                terms |= termsInFolder(folder, pinyin::hasHan(folder), false);
            }
            return terms;
        });
}

bool NameMatcher::isExactName(std::string_view name, bool isDir) const
{
    if (m_invalid || !m_alternatives.empty() || m_positive.size() != 1 || m_positive[0].term.wildcard || m_positive[0].term.regex || m_positive[0].term.text.empty())
        return false;
    const std::string& t = m_positive[0].term.text;
    if (text::equalsFolded(name, t))
        return true;
    const std::size_t extLength = extensionLength(name, isDir);
    return extLength > 0 && name.size() > extLength + 1
        && text::equalsFolded(name.substr(0, name.size() - extLength - 1), t);
}

bool NameMatcher::isExactName(QStringView name, bool isDir) const
{
    if (m_positive.size() != 1 || m_positive[0].term.wildcard || m_positive[0].term.text.empty())
        return false;
    // A UTF-16 unit is a byte of UTF-8 at least: a name longer than what
    // was typed is it only by its extension, the dot no further in than
    // that. The rest are not converted (ws's 100 000 rows: 14 ms of it).
    const auto typed = static_cast<qsizetype>(m_positive[0].term.text.size());
    if (name.size() > typed && !name.first(typed + 1).contains(u'.'))
        return false;
    return isExactName(
        wtf8::fromUtf16(std::u16string_view(name.utf16(), static_cast<std::size_t>(name.size()))), isDir);
}

int NameMatcher::matchName(std::string_view name) const
{
    return matchNameDetailed(name).score;
}

bool NameMatcher::passesNameFilters(std::string_view name) const
{
    // As if typed: an app or a place is in no folder and has no size, so
    // "!$RECYCLE.BIN\" leaves it be, and ext: or size: leaves it out.
    return !m_invalid && !m_filter.any() && m_extensions.empty()
        && std::ranges::all_of(m_conditions, [&](const NameMatcher& m) { return m.matchName(name) >= 0; });
}

NameMatcher::MatchResult NameMatcher::matchNameDetailed(std::string_view name) const
{
    if (!passesNameFilters(name))
        return {};
    if (!m_alternatives.empty()) {
        MatchResult best;
        for (const NameMatcher& m : m_alternatives)
            best = betterMatch(best, m.matchNameDetailed(name));
        return best;
    }
    return score<false>(
        name, false, [&] { return pinyin::hasHan(name); }, 0,
        [](const std::vector<std::string>&, const FolderTerm*) { return false; },
        [] { return std::uint64_t {0}; });
}

} // namespace ws
