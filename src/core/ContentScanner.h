#pragma once

#include "ContentPattern.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws {

// Without a BOM, ASCII and even the start of the first non-ASCII
// character may not yet distinguish UTF-8 from the local code page.
enum class TextEncoding { Utf8, Utf16LE, Utf16BE, Ansi, Undecided };

// SIMD search over raw bytes, folding ASCII letters.
class ByteFinder {
public:
    ByteFinder() = default;
    explicit ByteFinder(std::string needle); // folded internally

    bool empty() const noexcept { return m_needle.empty(); }
    std::size_t size() const noexcept { return m_needle.size(); }
    std::size_t find(const char* data, std::size_t length, std::size_t from) const noexcept;

private:
    std::string m_needle;
};

struct ContentMatch {
    int line = 0; // 1-based
    QString snippet;
    QList<std::pair<qsizetype, qsizetype>> matches; // where the terms are in the snippet: start, length
    // For ranking (see contentRelevance): of the line shown.
    int termsOnLine = 0;
    std::uint32_t wordStarts = 0; // the terms in it at the start of a word ("fix", "fixed"; not "prefix"), one bit each
    bool longLine = false; // longer than is read around a match: packed code or data
    int termCount = 0; // how many things the file had to have ("a b": 2, "a|b": 1)
};

// How well a file matches, higher first: its terms on one line and at the
// start of words, in its name, in your own folders and lately written count
// for it; a line too long to read (packed code, data) against it.
// `words`: the words looked for (ContentPattern::words).
// `priority`: 0 your own folders, 1 elsewhere, 2 hidden, 3 system and program folders.
int contentRelevance(const ContentMatch& match, const QStringList& words, QStringView fileName, int priority,
    std::int64_t ageSeconds);

// Finds whether a text file has what a content search looks for
// (ContentPattern: every one of some terms, "报告 2025", each a word or a
// phrase; either of some, "马上|立即"; regular expressions), anywhere in it,
// and the line to show for it: the first with the most of them, its snippet
// pieced together with where the others are, so every term shows.
//
// A regular expression is matched within a line: on the text decoded, a
// stretch of whole lines at a time.
//
// Files are streamed in chunks (memory stays flat regardless of file size).
// The encoding is detected per file: BOM (UTF-8 / UTF-16 LE / UTF-16 BE),
// otherwise valid UTF-8, otherwise the ANSI code page (GBK on Chinese
// Windows). Raw bytes are pre-filtered with the encoded terms and every
// candidate is verified on decoded text, so multi-byte encodings never
// produce false positives.
class ContentScanner {
public:
    using ReadFn = std::function<std::size_t(char* buffer, std::size_t capacity)>; // 0 = end of file
    using CancelFn = std::function<bool()>;

    explicit ContentScanner(const ContentPattern& pattern, unsigned ansiCodePage = 0 /* 0 = system */);
    // Every one of these, as they are. At most kMaxTerms; empty ones are left out.
    explicit ContentScanner(const QStringList& terms, unsigned ansiCodePage = 0)
        : ContentScanner(ContentPattern::allOf(terms), ansiCodePage)
    {
    }
    // One phrase, spaces and all.
    explicit ContentScanner(const QString& phrase, unsigned ansiCodePage = 0)
        : ContentScanner(QStringList {phrase}, ansiCodePage)
    {
    }

    static constexpr std::size_t kMaxTerms = ContentPattern::kMaxNeedles;

    bool isValid() const noexcept { return !m_ways.empty(); }
    unsigned ansiCodePage() const noexcept { return m_codePage; }

    // Reads at low I/O priority: a scan reads many files, and other programs
    // come first. `large`, if given, says whether the file was left unread for
    // having more than `maxBytes` (a search counts those).
    std::optional<ContentMatch> scanFile(
        std::wstring_view path, std::int64_t maxBytes, const CancelFn& cancelled, bool* large = nullptr,
        bool* unreadable = nullptr) const;
    std::optional<ContentMatch> scan(const ReadFn& read, std::size_t chunkSize, const CancelFn& cancelled) const;

    static TextEncoding detect(std::string_view head, std::size_t* bomLength, bool complete = false);
    static TextEncoding detectUnmarked(std::string_view bytes, bool complete = false);
    static bool isUtf8(std::string_view bytes, bool allowTruncatedTail);
    // How much ends on a character boundary. At most three bytes of an
    // unfinished character (four-byte UTF-8, or UTF-16) need carrying.
    static constexpr std::size_t kMaxPartial = 3;
    static std::size_t wholeBytes(std::string_view bytes, TextEncoding encoding, unsigned codePage) noexcept;
    // The code page of files that are neither UTF-8 nor UTF-16 (GBK on Chinese Windows).
    static unsigned legacyCodePage();
    // A whole text file as a person would read it: by its BOM, else as UTF-8
    // when it is, else in the legacy code page.
    static QString decodeText(std::string_view bytes);
    // With the encoding already detected and the BOM removed.
    static QString decodeText(std::string_view bytes, TextEncoding encoding);
    // How much of a file scan() reads at a time.
    static constexpr std::size_t kChunkBytes = 512 * 1024;

private:
    struct Term {
        QString text;
        bool regex = false;
        QRegularExpression expression; // regex
        // The words as bytes, to find them without decoding the file.
        ByteFinder utf8;
        ByteFinder utf16le;
        ByteFinder utf16be;
        std::optional<ByteFinder> ansi; // none: the code page cannot write it
    };

    QString decode(const char* data, std::size_t length, TextEncoding encoding) const;
    static QString decode(const char* data, std::size_t length, TextEncoding encoding, unsigned codePage);
    // Where a term is in a text, from `from` on: f(at, length) for each
    // place, one after another, until it returns false.
    template <typename F> void forEachHit(const Term& term, QStringView text, qsizetype from, F&& f) const;
    // Which terms a line has, one bit each.
    std::uint32_t termsIn(const QString& line) const;
    // Of those, the ones there at the start of a word.
    std::uint32_t wordStartsIn(const QString& line, std::uint32_t terms) const;
    // `has`: the terms of the line; `others`: where the terms it lacks first are.
    ContentMatch matchIn(const QString& line, int lineNumber, std::uint32_t has, const std::vector<QString>& others) const;
    // The first way all of whose terms are among `seen`; 0 if none.
    std::uint32_t wayIn(std::uint32_t seen, std::uint32_t dead = 0) const noexcept;

    std::vector<Term> m_terms;
    std::vector<std::uint32_t> m_ways; // ContentPattern::ways
    std::uint32_t m_decodedTerms = 0; // expressions and words that need Unicode case folding
    std::size_t m_wordOverlap = 0; // bytes of a decoded word that could straddle a long-line cut
    unsigned m_codePage = 0;
};

} // namespace ws
