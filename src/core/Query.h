#pragma once

#include "ContentPattern.h"
#include "FileIndex.h"
#include "HiddenFolders.h"
#include "Pinyin.h"
#include "SearchTypes.h"

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QRegularExpression>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws {

// A :keyword or keyword: token anywhere outside quotes. Unknown keywords,
// drive letters and quoted tokens remain ordinary words (GitHub #119).
struct FileTypeQuery {
    QString words;
    std::optional<int> type; // -2: folders; otherwise an index in FileTypes
    QList<int> types; // multiple file categories, joined by a comma
};
std::optional<QString> normalizedTypeKeyword(QStringView text);
FileTypeQuery splitFileTypeQuery(const QString& text, const FileTypes& types, QStringView folderKeyword);

// The quick filters named among what is typed, each by its keyword as a
// kind of file is (":nobin 报告", "报告 nobin:"; any case, never quoted, a
// drive's "C:" is none): any number of them, and what is left to search for.
QuickFilterQuery splitQuickFilterQuery(const QString& text, const QuickFilters& filters);

// What a space typed right after `text` makes of it where the user asked for
// that (GitHub #599, Settings::typeKeywordSpace): `text` with its colon and
// the space ("doc" → "doc: "), when it is nothing but the keyword of a kind
// of file, of folders or of a quick filter (any case). Empty for any other
// text: the space is a space.
QString keywordCompleted(QStringView text, const FileTypes& types, QStringView folderKeyword, const QuickFilters& filters);

// 名称 in the panel's filters (GitHub #457: what a name begins with, ends
// with, must exclude or must contain, without the syntax): the same as a condition
// typed, for the query to carry as a quick filter's is. `starts` and `ends`
// are taken whole, spaces and all; `ends` is the end of the name before its
// extension or with it ("终稿" finds 报告终稿.docx, ".docx" too); `lacks` is
// words, each one kept out, and `contains` requires every word. Quotes are dropped.
QString nameCondition(const QString& starts, const QString& ends, const QString& lacks, const QString& contains = {});

// One whitespace-separated piece of the query.
//
//   report          name contains "report"
//   bg  baogao      Chinese names by pinyin too (报告): see Pinyin.h
//   "annual report" quoted: spaces are part of the term
//   !draft          name must NOT contain "draft"
//   !node_modules\  nothing inside a folder whose name contains "node_modules"
//   *.pdf  a?c      wildcard match against the whole name
//   proj\readme     "readme" in the name, under a folder containing "proj"
//   regex:^IMG_\d+  a regular expression on the name (any case; (?-i) for exact)
//   fz:rpt          FZF fuzzy subsequence match on the name (fuzzy: works too);
//                   independent of normal syntax and usable even when fuzzy mode is off
//   C:\My Files\a   a path from a drive (or share) is one term, spaces and all
//   ext:pdf,docx    only files with these extensions
//   size:>10mb      only files of such a size: >, >=, <, <=, 1mb..5mb (or 1mb-5mb),
//                   units b k/kb m/mb g/gb t/tb (1024 each), or empty, tiny (< 10 KB),
//                   small (< 100 KB), medium (< 1 MB), large (< 16 MB), huge (< 128 MB),
//                   gigantic (the rest), as Everything names them
//   dm:7d           written in the last 7 days (w: weeks, m: months, y: years);
//                   today, yesterday, thisweek, thismonth, thisyear; 2026, 2026-01,
//                   2026-01-15, >2026-01-15, <2026-02, 2026-01-15..2026-02-01
struct QueryTerm {
    std::string text; // folded UTF-8; the last segment for path terms
    std::vector<std::string> ancestors; // folded folder segments, outermost first
    bool negated = false;
    bool wildcard = false;
    bool quoted = false; // surrounded by quotes: always literal, never fuzzy
    bool fuzzy = false; // explicit fz:/fuzzy: subsequence term (independent of normal syntax)
    struct RegexPrefilter {
        std::vector<std::string> anyLiterals; // alternatives or Unicode case equivalents: at least one must occur
        std::uint64_t asciiLo = 0; // bytes 0..63 allowed in mandatory class run
        std::uint64_t asciiHi = 0; // bytes 64..127 allowed in mandatory class run
        std::uint16_t minRun = 0;  // minimum consecutive matching bytes required (0: disabled)
        bool nonAsciiCannotMatch = false; // true for pure ASCII bracket classes without Unicode case-fold aliases
        bool exactAscii = false; // entire regex is just this unanchored ASCII class run (skip PCRE2 on ASCII hits)
        bool literalPrefix = false; // ^word or word$ with at most the ſ/K case equivalents
        bool literalSuffix = false; // both for ^word$
    };

    // A cheap pre-filter, folded: wildcard terms' longest part without * or ?;
    // a regular expression's longest run every match has (may be empty).
    std::string literal;
    bool regex = false;
    QRegularExpression expression; // compiled once; names only, no pinyin expansion
    RegexPrefilter regexPrefilter;
};

struct ParsedQuery {
    std::vector<ParsedQuery> alternatives; // OR of AND groups; filters belong to their group
    QString error;
    std::vector<QueryTerm> terms;
    std::vector<std::string> extensions; // folded, without the dot
    // Set by the search, not typed: a kind of file chosen that is every file
    // (kEveryFileExtension): files alone, of any extension or none, and as
    // they would be found without it; never a folder.
    bool filesOnly = false;
    // Set by the search, not typed: files with these extensions never match
    // (Settings' skipped file types), but in NameMatcher::match(index, ...)
    // only; a favorite or a path asked for by name stays.
    std::vector<std::string> excludedExtensions; // folded, without the dot
    // The same for Settings' skipped file names (GitHub #132): folded
    // wildcards ("~$*"), each against a file's whole name.
    std::vector<std::string> excludedFileNames;
    // Set by the search too: queries of their own that a file or folder must
    // fit as well, every one (the panel's quick filters, each saved as the
    // text of a query: "!$RECYCLE.BIN\", "ext:pdf size:>1mb"). They narrow
    // what the query finds and are nothing to find by: isEmpty() does not
    // count them, and they neither rank nor highlight.
    std::vector<ParsedQuery> conditions;
    // Set by the search as well (GitHub #351): folders the index holds and
    // the search leaves out, with all that is in them; none when null.
    std::shared_ptr<const HiddenFolders> hiddenFolders;
    EntryFilter filter; // size: and dm: (never folders)
    QStringList highlights; // plain terms to highlight in result names
    QStringList fuzzyHighlights; // explicit fz:/fuzzy: terms (discrete highlight)

    // Nothing to find by: a filter alone (size:>1gb) lists what fits it.
    bool isEmpty() const noexcept { return error.isEmpty() && alternatives.empty() && terms.empty() && extensions.empty() && !filter.any(); }
    bool hasFilters() const noexcept;
};

// What a size: or dm: token stands for (parseQuery takes them from the
// query); false for anything else, or one it cannot read (left in the query
// as a word). `now`: local time, for today, 7d and the like.
bool parseSizeToken(QStringView token, EntryFilter& filter);
bool parseDateToken(QStringView token, const QDateTime& now, EntryFilter& filter);
// "10mb", "1.5 g", "40 KB", "200" (a bare number counted in bareUnit bytes):
// bytes, or nothing. Also the search panel's own size boxes (bare: MB).
std::optional<std::uint64_t> parseSizeValue(QStringView s, std::uint64_t bareUnit = 1);
// Intersect the filter with an inclusive byte range, using the index's size precision.
void narrowBySize(EntryFilter& filter, std::uint64_t from, std::optional<std::uint64_t> to = std::nullopt);
// "2026", "2026-1", "2026-01-15" (or with / or .): the first moment of that
// year, month or day, and the first moment after it.
std::optional<std::pair<QDateTime, QDateTime>> parseDateValue(QStringView s);
// A size in bytes written briefly: "1.2 MB", "356 KB", "0 B".
QString sizeText(std::uint64_t bytes);

// Whether a name (UTF-8, its extension and all, any case) is one of the
// patterns: folded, with * and ? (Settings' skipped file names).
bool nameMatchesAny(std::string_view name, const std::vector<std::string>& foldedPatterns) noexcept;

// A folder a content search is to look in, named among its words.
//
//   年度报告 abc/        in every folder named abc (a full-width ／ or a \ will do)
//   年度报告 工作/abc/   ... named abc in a folder named 工作
//   年度报告 /abc        the same as abc/, but only as the last word, after others
//   D:\My Files\ 报告    in that folder (spaces and all, up to "\ "), or "%USERPROFILE%\Documents\"
//   "D:\My Files\" 报告  the same, quoted
struct ContentFolderSpec {
    QString typed; // as it was typed: "abc/", "/abc", "D:\My Files\"
    QString path; // from a drive or share, normalized ("D:\My Files", "D:\"); else empty, and:
    QStringList names; // the folder's name and those it is in, outermost first ("工作", "abc")
    friend bool operator==(const ContentFolderSpec&, const ContentFolderSpec&) = default;
};

// Which files a content search reads, named among its words as a name search
// names them (QueryTerm), never quoted:
//
//   年度报告 ext:docx    only in files of that type ("ext:py;js": of these)
//   年度报告 *.docx      the same; "报告*.docx": so named, "!*.min.js": none so named
//
// A word with a * needs a dot as well ("*.py"): "**重点**" and "a*b" are
// what to find. In quotes ("*.py") any of them is.
struct ContentQuery {
    QString words; // the rest: what to find in the files (contentTerms)
    std::vector<ContentFolderSpec> folders;
    QStringList files; // as typed: "ext:py", "*.md"; a file is read when it fits every one
    QString withoutFiles; // the text as typed with those taken out; the text itself when there are none

    // `files` as one query for parseQuery: a condition on the files read.
    QString fileCondition() const { return files.join(u' '); }
};

// What a content search was typed as: its words, the folders named among
// them (ContentFolderSpec) and the files it is narrowed to (`files`). A line
// of code is all words but for those: "a/" or "/usr/bin" in it are what it
// says. So are regular expressions (`regexMode`, as contentPattern takes it:
// "\d+/" and "ext:py" are each one), after a folder given by its path at the
// start.
ContentQuery splitContentQuery(const QString& text, bool regexMode = false);

// `regexTerms`: every term is a regular expression, as if each had regex:
// before it (the search box's regex mode, Ctrl+R, as Everything's); ext:,
// size:, dm:, ! and " | " still work, and a path typed is no path.
// `allowFuzzyPrefix`: recognizes independent fz:/fuzzy: tokens (false for
// Everything IPC compatibility).
ParsedQuery parseQuery(const QString& text, bool regexTerms = false, bool allowFuzzyPrefix = true);

// Whether `query` has at least one unquoted plain term eligible for automatic
// FZF fuzzy matching (>=3 code points, no wildcard/regex/explicit fz:).
bool isFuzzyEligible(const ParsedQuery& query) noexcept;

// Saved queries to narrow a search with (ParsedQuery::conditions), read: one
// that says nothing or cannot be read (a broken regex:) is left out.
std::vector<ParsedQuery> parseConditions(const QStringList& texts);

// The query read aloud: each term with Chinese characters as pinyin, its
// syllables written apart ("年度报高" → "nian'du'bao'gao"), for finding a
// name that sounds the same (年度报告) when nothing is spelled that way (the
// name search tries these only then). Written apart, each character typed
// is one character of the name, read whole: the letters run together would
// also find what they spell across characters (中行仪: 中心供应, zhong xin
// g yi; GitHub #615). A character with several readings (行: xing, hang) gives a
// query per combination, the common readings first, up to a few; the rest
// take the most common one. Exclusions, wildcards, ext: and the terms with
// no Chinese stay as they are; the highlights are the pinyin, which the
// result list reads back into the names. Empty when no term has Chinese
// characters it can read.
std::vector<ParsedQuery> homophoneQueries(const ParsedQuery& query);

// Decides whether a name matches and how well. Higher scores rank first;
// -1 means no match. Thread-safe (immutable after construction).
//
// Several terms ("合同 2025", "src app"): each is in the name or, ranked
// lower, in the name of a folder the item is in; at least one is in the name.
class NameMatcher {
public:
    struct MatchResult {
        int score = -1;
        bool fuzzy = false; // matched only via FZF subsequence (explicit fz: or auto fuzzy)
        bool exactSuffix = false;
        bool matched() const noexcept { return score >= 0; }
    };

    // Classification of a distinct index name for NameBits pre-filtering:
    // FuzzyOnly entries can skip V2 DP scoring once Top-K is full of Normal hits.
    enum class NameCandidate : std::uint8_t { None = 0, Normal = 1, FuzzyOnly = 2 };

    // `autoFuzzy`: enables FZF subsequence fallback on eligible unquoted plain
    // terms (>=3 chars, passing fuzzy::passesAutoThreshold). Off by default so
    // Everything IPC, QuickFilters and existing callers stay strictly deterministic.
    enum class Spelling { Flexible, Literal, Chinese };
    static constexpr Spelling spellingFor(bool matchChineseVariants) noexcept
    {
        return matchChineseVariants ? Spelling::Chinese : Spelling::Flexible;
    }
    explicit NameMatcher(const ParsedQuery& query, bool autoFuzzy = false, Spelling spelling = Spelling::Flexible);

    // Which terms the folders of an index hold, kept while one search looks
    // at many entries (siblings share them): one per thread and query.
    class Folders {
    private:
        friend class NameMatcher;
        struct Slot {
            EntryId folder = kNoEntry;
            std::uint64_t terms = 0; // in it or any folder it is in
        };
        static constexpr std::size_t kSlots = 1024;
        std::vector<Slot> m_slots; // made when first needed
        std::vector<Folders> m_alternatives;
        std::vector<Folders> m_conditions;
        HiddenFolders::Memo m_hidden;
    };

    // Whether an entry with this name (stored in the index, so padded) may
    // match, whatever its folders and kind: false rules out every entry that
    // has it, so a search can look at each distinct name once and then only
    // at the entries whose name may match. `fileExtLength` as for a file;
    // `han`: whether it has Chinese characters.
    bool nameMayMatch(std::string_view name, std::size_t fileExtLength, bool han) const;
    // A parallel scan may keep its own compiled expression for this matcher.
    // Use one per chunk and only with the matcher it was made for.
    struct NameScan {
        unsigned calls = 0;
        std::optional<QRegularExpression> expression;
    };
    NameCandidate classifyName(std::string_view name, std::size_t fileExtLength, bool han, NameScan* scan = nullptr) const;
    // Whether nameMayMatch() ever says no (a query of folders alone does not).
    bool filtersNames() const noexcept;
    // Whether this matcher has any explicit fz: or automatic fuzzy terms.
    bool hasFuzzyTerms() const noexcept { return m_hasFuzzy; }

    // Fast-path introspection for NameSearch / SearchAccel.
    bool isInvalid() const noexcept { return m_invalid; }
    bool hasHiddenFolders() const noexcept { return m_hidden != nullptr; }
    const HiddenFolders* hiddenFolders() const noexcept { return m_hidden.get(); }
    bool singleRegexPreVerified() const noexcept;
    bool canPreScoreName() const noexcept;
    bool singleLiteralGuaranteesMatch() const noexcept
    {
        return canPreScoreName() && !m_filesOnly && !m_hidden && m_excluded.empty() && m_excludedNames.empty()
            && !m_suffixQuery && !m_positive[0].pinyin.valid() && !m_positive[0].initials;
    }
    std::size_t singleLiteralLength() const noexcept
    {
        return m_positive.size() == 1 ? m_positive[0].term.text.size() : 0;
    }

    struct PreScoredName {
        int fileScore = -1;
        int dirScore = -1;
        bool exactSuffix = false;
        bool excludedFile = false;
        bool exactNameFile = false;
    };
    PreScoredName preScoreName(std::string_view name, std::size_t fileExtLength, bool han, bool checkExcluded) const;

    struct ExtFastPath {
        std::vector<std::string> extensions; // folded, without dot, each 1..127 bytes
        bool decides = false; // true: membership in bucket guarantees classifyName == Normal
    };
    ExtFastPath extensionFastPath() const;

    struct LiteralTermRef {
        std::string_view text;
        const pinyin::Matcher* pinyin = nullptr; // non-null when valid()
        bool initials = false;
        bool variant = false; // also scan the alternate spellings
        bool chinese = false;
        bool verifyVariant = false; // both the query and the name changed spelling
    };
    struct LiteralFastPath {
        enum class Mode : std::uint8_t { None, Required, AnyOf };
        Mode mode = Mode::None;
        bool decides = false; // true: hitting a term guarantees classifyName == Normal
        std::vector<LiteralTermRef> terms;
    };
    LiteralFastPath literalFastPath() const;

    struct CacheSignature {
        bool cacheable = false;
        bool singleSimpleTerm = false; // 1 plain term, no neg/ext/alts/fuzzy
        bool hasPinyin = false;
        bool hasInitials = false;
        bool hasSyllableMarks = false;
        bool checkVariants = false;
        bool chinese = false;
        std::string termText;
        std::string fullKey; // canonical key for classifyName() equivalence
    };
    CacheSignature cacheSignature() const;
    bool canNarrowFrom(const CacheSignature& cached) const noexcept;

    // Why an entry that matched the query was left out.
    enum class SkipReason : std::uint8_t { None, ExcludedFile, HiddenFolder };

    // Caller holds index.readLock().
    int match(const FileIndex& index, const EntryScan& entry, Folders& folders, EntryId id = kNoEntry) const;
    int match(const FileIndex& index, const EntryScan& entry) const;
    // Like match(), but says whether FZF subsequence matching was needed, and
    // when the entry would match and is left out only by
    // excludedExtensions/excludedFileNames (when `checkExcluded`) or
    // hiddenFolders, returns its match and reports why in `reason`.
    // `skipFuzzyScore`: when true and the name was already classified FuzzyOnly
    // by classifyName(), skips redundant V2 DP scoring on single-term queries
    // while keeping every filter/exclusion check exact for totalMatches.
    MatchResult matchDetailed(const FileIndex& index, const EntryScan& entry, Folders& folders, EntryId id,
        SkipReason& reason, bool checkExcluded = true, bool skipFuzzyScore = false,
        bool skipPreVerifiedRegex = false) const;
    // Matches `entry` using a folder's Shell display name (GitHub #743) in
    // place of its on-disk name, reusing every filter, folder-segment,
    // condition, and hidden-folder check.
    MatchResult matchAliasDetailed(const FileIndex& index, const EntryScan& entry, Folders& folders, EntryId id,
        std::string_view aliasName, bool aliasHasHan, SkipReason& reason, bool checkExcluded = true) const;
    bool hasExcludedFiles() const noexcept;
    // Matches a full path that is not (necessarily) in the index, e.g. history.
    int matchPath(const QString& fullPath, bool isDir, FileTime modified = 0, FileSize size = kUnknownSize) const;
    MatchResult matchPathDetailed(const QString& fullPath, bool isDir, FileTime modified = 0, FileSize size = kUnknownSize) const;
    // Matches a bare UTF-8 name with no folders or extension, such as an
    // app's display name: folder terms and ext: never match it.
    int matchName(std::string_view name) const;
    MatchResult matchNameDetailed(std::string_view name) const;
    // Also applies when a catalog matches initials or a keyword outside score().
    bool passesNameFilters(std::string_view name) const;
    // Whether the query is one plain term that is the whole name (UTF-8),
    // with or without its extension: "readme" for "README.md".
    bool isExactName(std::string_view name, bool isDir) const;
    // The same for a name as Qt holds it, converted only when its length
    // allows it to be one.
    bool isExactName(QStringView name, bool isDir) const;
    // A single literal such as ".pdf" or ".tar.gz". Other name matches
    // still qualify, but files ending in the whole literal come first.
    bool isSuffixQuery() const noexcept { return m_suffixQuery; }

private:
    // matchDetailed() but for ParsedQuery::hiddenFolders.
    MatchResult matchShownDetailed(const FileIndex& index, const EntryScan& entry, Folders& folders, EntryId id,
        SkipReason& reason, bool checkExcluded, bool skipFuzzyScore, bool skipPreVerifiedRegex,
        std::string_view overrideName = {}, bool overrideHan = false) const;

    bool m_invalid = false;
    bool m_suffixQuery = false;
    bool m_hasFuzzy = false;
    bool m_filesOnly = false; // ParsedQuery::filesOnly
    bool m_chinese = false;
    std::shared_ptr<const HiddenFolders> m_hidden;
    EntryFilter m_filter;
    std::vector<NameMatcher> m_alternatives;
    std::vector<NameMatcher> m_conditions; // ParsedQuery::conditions: all of them, as well as this
    struct FolderTerm {
        pinyin::Matcher pinyin;
        std::string folded;
    };
    struct Positive {
        QueryTerm term;
        pinyin::Matcher pinyin; // valid() when the term can be read as pinyin
        pinyin::Matcher commonPinyin; // the same with each character's most common reading only
        std::vector<FolderTerm> folders;
        bool initials = false; // a short ASCII term may name a program by word initials
        bool explicitFuzzy = false; // fz:/fuzzy: prefix
        bool autoFuzzy = false; // eligible for automatic FZF fallback/mode
        std::size_t patternChars = 0; // code-point count when explicitFuzzy || autoFuzzy
        std::string folded; // alternate spelling, empty for literal-only searches
    };

    // `han()`: whether the name has Chinese characters (asked only when it
    // matters, as working it out reads the name).
    template <bool Padded, typename Han, typename AncestorsMatch, typename FolderTerms>
    MatchResult score(std::string_view name, bool isDir, Han&& han, std::size_t extLength, AncestorsMatch&& ancestorsMatch,
        FolderTerms&& folderTerms, bool skipFuzzyScore = false, bool skipPreVerifiedRegex = false) const;
    // Which of m_folderTerms a folder's own name has.
    std::uint64_t termsInFolder(std::string_view name, bool han, bool padded) const;
    // ... it or any folder it is in.
    std::uint64_t termsInFolders(const FileIndex& index, EntryId folder, Folders* folders) const;

    std::vector<Positive> m_positive;
    // The longest term every matching name has (as it is, or as pinyin): a
    // quick test before the rest. -1: none such. `m_quickDecides`: nothing
    // else about a name can rule it out.
    int m_quick = -1;
    bool m_quickDecides = false;
    std::uint64_t m_folderTerms = 0; // m_positive's that may be in a folder's name instead, one bit each
    std::vector<QueryTerm> m_negative;
    std::vector<std::string> m_extensions;
    std::vector<std::string> m_excluded; // ParsedQuery::excludedExtensions
    std::size_t m_excludedLongest = 0; // of those: a longer extension is none of them
    std::vector<std::string> m_excludedNames; // ParsedQuery::excludedFileNames
};

} // namespace ws
