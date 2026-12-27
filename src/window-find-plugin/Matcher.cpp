#include "Matcher.h"

#include "Pinyin.h"
#include "TextUtil.h"

#include <algorithm>
#include <cwctype>
#include <optional>
#include <utility>

namespace winfind {

namespace {

wchar_t lowerAscii(wchar_t c) noexcept
{
    return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c;
}

bool equalsIgnoreAsciiCase(std::wstring_view a, std::wstring_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lowerAscii(a[i]) != lowerAscii(b[i]))
            return false;
    }
    return true;
}

bool startsWithIgnoreAsciiCase(std::wstring_view s, std::wstring_view prefix) noexcept
{
    if (s.size() < prefix.size())
        return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (lowerAscii(s[i]) != lowerAscii(prefix[i]))
            return false;
    }
    return true;
}

bool isPureAsciiFolded(std::wstring_view s, std::string& ascii)
{
    ascii.clear();
    ascii.reserve(s.size());
    for (const wchar_t c : s) {
        if (c >= 128)
            return false;
        ascii.push_back(static_cast<char>(lowerAscii(c)));
    }
    return true;
}

bool isSeparator(wchar_t c) noexcept
{
    return c == L' ' || c == L'_' || c == L'-' || c == L'/' || c == L'\\' || c == L'.' || c == L':'
        || c == L'(' || c == L')' || c == L'[' || c == L']' || c == L'·' || c == L'›' || c == L'\t'
        || c == L',' || c == L';' || c == L'«' || c == L'»';
}

enum class Script : std::uint8_t { Sep, Digit, Latin, Cyrillic, Other };

Script scriptOf(wchar_t c) noexcept
{
    if (isSeparator(c))
        return Script::Sep;
    if (c >= L'0' && c <= L'9')
        return Script::Digit;
    if ((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= 0x00C0 && c <= 0x024F) || (c >= 0x1E00 && c <= 0x1EFF))
        return Script::Latin;
    if (c >= 0x0400 && c <= 0x052F)
        return Script::Cyrillic;
    return Script::Other;
}

bool isWordBoundary(std::wstring_view text, std::size_t pos) noexcept
{
    if (pos == 0)
        return true;
    const wchar_t prev = text[pos - 1];
    const wchar_t cur = text[pos];
    if (isSeparator(prev))
        return true;
    // camelCase hump (Latin or Cyrillic).
    if (prev >= L'a' && prev <= L'z' && cur >= L'A' && cur <= L'Z')
        return true;
    if (prev >= 0x0430 && prev <= 0x044F && cur >= 0x0410 && cur <= 0x042F)
        return true;
    return scriptOf(prev) != scriptOf(cur);
}

// Convert a range [foldedStart, foldedStart + foldedLen) in FoldedText back to an
// exact Span in the original UTF-16 string.
Span mapSpan(const FoldedText& ft, std::size_t foldedStart, std::size_t foldedLen) noexcept
{
    if (foldedLen == 0 || foldedStart >= ft.origStart.size())
        return {};
    const std::size_t last = std::min(ft.origStart.size() - 1, foldedStart + foldedLen - 1);
    const std::size_t start = ft.origStart[foldedStart];
    const std::size_t end = ft.origStart[last] + ft.origLen[last];
    return Span {start, end > start ? (end - start) : 0};
}

std::optional<Filter> parseFilterToken(std::wstring_view token) noexcept
{
    if (token.size() < 2)
        return std::nullopt;
    const wchar_t lead = token.front();
    if (lead != L'@' && lead != L':')
        return std::nullopt;
    const std::wstring tag = foldUnicode(token.substr(1)).text;
    if (tag == L"list" || tag == L"item" || tag == L"tree" || tag == L"列表" || tag == L"树"
        || tag == L"список" || tag == L"дерево")
        return Filter::List;
    if (tag == L"tab" || tag == L"tabs" || tag == L"标签" || tag == L"标签页"
        || tag == L"вкладка" || tag == L"вкладки")
        return Filter::Tab;
    if (tag == L"btn" || tag == L"button" || tag == L"buttons" || tag == L"link" || tag == L"menu"
        || tag == L"按钮" || tag == L"菜单" || tag == L"кнопка" || tag == L"кнопки" || tag == L"меню")
        return Filter::Button;
    if (tag == L"check" || tag == L"toggle" || tag == L"switch" || tag == L"开关" || tag == L"选项"
        || tag == L"перекл" || tag == L"флажок")
        return Filter::Toggle;
    if (tag == L"input" || tag == L"edit" || tag == L"field" || tag == L"输入" || tag == L"输入框"
        || tag == L"поле" || tag == L"поля" || tag == L"ввод")
        return Filter::Input;
    if (tag == L"all" || tag == L"全部" || tag == L"все")
        return Filter::All;
    return std::nullopt;
}

struct TermHit {
    int score = 0;
    std::vector<Span> spans;
};

// Ordered subsequence match with word-boundary and adjacency bonuses on FoldedText,
// returning highlight spans mapped back to the original UTF-16 text.
std::optional<TermHit> fuzzySubsequence(std::wstring_view orig, const FoldedText& field, std::wstring_view foldedTerm)
{
    const std::wstring_view foldedText = field.text;
    if (foldedTerm.empty() || foldedTerm.size() > foldedText.size())
        return std::nullopt;

    // 1. Word-initial acronym match first (e.g. "бс" -> "Безопасность сети", "epm" -> "Enable Protected Mode").
    {
        std::vector<std::size_t> acronymPos;
        acronymPos.reserve(foldedTerm.size());
        std::size_t ti = 0;
        int skippedWords = 0;
        for (std::size_t i = 0; i < foldedText.size() && ti < foldedTerm.size(); ++i) {
            if (!isWordBoundary(orig, field.origStart[i]))
                continue;
            if (foldedText[i] == foldedTerm[ti]) {
                acronymPos.push_back(i);
                ++ti;
            } else if (!acronymPos.empty()) {
                ++skippedWords;
            }
        }
        if (ti == foldedTerm.size()) {
            int score = 520 - skippedWords * 12 - static_cast<int>(std::min<std::size_t>(orig.size(), 40));
            if (acronymPos[0] == 0)
                score += 40;
            std::vector<Span> spans;
            spans.reserve(acronymPos.size());
            for (const std::size_t p : acronymPos)
                spans.push_back(mapSpan(field, p, 1));
            return TermHit {std::max(380, score), mergeSpans(std::move(spans))};
        }
    }

    // 2. General ordered subsequence fallback.
    std::vector<std::size_t> pos;
    pos.reserve(foldedTerm.size());
    std::size_t ti = 0;
    for (std::size_t i = 0; i < foldedText.size() && ti < foldedTerm.size(); ++i) {
        if (foldedText[i] == foldedTerm[ti]) {
            pos.push_back(i);
            ++ti;
        }
    }
    if (ti < foldedTerm.size())
        return std::nullopt;

    // Prefer a word-boundary start if one exists for the full subsequence.
    if (pos[0] > 0 && !isWordBoundary(orig, field.origStart[pos[0]])) {
        for (std::size_t start = pos[0] + 1; start < foldedText.size(); ++start) {
            if (foldedText[start] != foldedTerm[0] || !isWordBoundary(orig, field.origStart[start]))
                continue;
            std::vector<std::size_t> alt;
            alt.reserve(foldedTerm.size());
            alt.push_back(start);
            std::size_t k = 1;
            for (std::size_t j = start + 1; j < foldedText.size() && k < foldedTerm.size(); ++j) {
                if (foldedText[j] == foldedTerm[k]) {
                    alt.push_back(j);
                    ++k;
                }
            }
            if (k == foldedTerm.size()) {
                pos = std::move(alt);
                break;
            }
        }
    }

    int score = 260;
    int consecutive = 0;
    int boundaries = 0;
    int gaps = 0;
    for (std::size_t k = 0; k < pos.size(); ++k) {
        if (isWordBoundary(orig, field.origStart[pos[k]]))
            ++boundaries;
        if (k > 0) {
            const std::size_t diff = pos[k] - pos[k - 1];
            if (diff == 1)
                ++consecutive;
            else
                gaps += static_cast<int>(diff - 1);
        }
    }
    if (foldedTerm.size() >= 2 && gaps > static_cast<int>(foldedTerm.size()) * 6 && boundaries < static_cast<int>(foldedTerm.size()))
        return std::nullopt;
    score += consecutive * 18 + boundaries * 24 - gaps * 3;
    if (pos[0] == 0)
        score += 20;

    std::vector<Span> spans;
    spans.reserve(pos.size());
    for (const std::size_t p : pos)
        spans.push_back(mapSpan(field, p, 1));
    return TermHit {std::max(100, score), mergeSpans(std::move(spans))};
}

// Match one folded query term against one field (`orig` + pre-folded `field`).
std::optional<TermHit> matchField(std::wstring_view orig, const FoldedText& field, std::wstring_view foldedTerm,
    const std::string& asciiTerm, const ws::pinyin::Matcher* pinyinMatcher)
{
    if (orig.empty() || field.text.empty() || foldedTerm.empty())
        return std::nullopt;

    // 1. Exact / prefix / direct substring match (works for EN, RU incl. ё->е, European diacritics, ZH).
    if (const std::size_t found = field.text.find(foldedTerm); found != std::wstring_view::npos) {
        const Span span = mapSpan(field, found, foldedTerm.size());
        int score = 700;
        if (found == 0 && field.text.size() == foldedTerm.size())
            score = 1000;
        else if (found == 0)
            score = 900;
        else if (isWordBoundary(orig, span.start))
            score = 800;
        score -= static_cast<int>(std::min<std::size_t>(orig.size(), 60));
        return TermHit {score, {span}};
    }

    // 2. WinShun Pinyin match (Chinese initials, full pinyin, polyphones, single-letter initial).
    const std::u16string_view u16(reinterpret_cast<const char16_t*>(orig.data()), orig.size());
    if (pinyinMatcher && pinyinMatcher->valid()) {
        if (const auto span = pinyinMatcher->findUtf16(u16)) {
            int score = 680;
            if (span->start == 0 && span->length == orig.size())
                score = 860;
            else if (span->start == 0)
                score = 790;
            else if (isWordBoundary(orig, span->start))
                score = 730;
            score -= static_cast<int>(std::min<std::size_t>(orig.size(), 60));
            return TermHit {score, {{span->start, span->length}}};
        }
    } else if (asciiTerm.size() == 1 && asciiTerm[0] >= 'a' && asciiTerm[0] <= 'z') {
        if (const auto span = ws::pinyin::findInitialUtf16(u16, asciiTerm[0])) {
            int score = span->start == 0 ? 740 : (isWordBoundary(orig, span->start) ? 670 : 600);
            score -= static_cast<int>(std::min<std::size_t>(orig.size(), 60));
            return TermHit {score, {{span->start, span->length}}};
        }
    }

    // 3. Ordered subsequence / word-initials fuzzy match (EN/RU/European: "intnet", "бс", "zdy").
    if (foldedTerm.size() >= 2)
        return fuzzySubsequence(orig, field, foldedTerm);

    return std::nullopt;
}

std::wstring fileNameOf(std::wstring_view path)
{
    const std::size_t slash = path.find_last_of(L"\\/");
    const std::wstring_view base = slash == std::wstring_view::npos ? path : path.substr(slash + 1);
    return foldUnicode(base).text;
}

std::wstring stripExe(std::wstring s)
{
    if (s.size() > 4 && s.ends_with(L".exe"))
        s.resize(s.size() - 4);
    return s;
}

} // namespace

Lang langFromLocale(std::string_view locale) noexcept
{
    if (locale.size() >= 2 && (locale[0] == 'r' || locale[0] == 'R') && (locale[1] == 'u' || locale[1] == 'U'))
        return Lang::Ru;
    if (locale.size() >= 2 && (locale[0] == 'e' || locale[0] == 'E') && (locale[1] == 'n' || locale[1] == 'N'))
        return Lang::En;
    if (locale.size() >= 2 && (locale[0] == 'z' || locale[0] == 'Z') && (locale[1] == 'h' || locale[1] == 'H'))
        return Lang::Zh;
    return Lang::En;
}

FoldedText foldUnicode(std::wstring_view raw)
{
    FoldedText out;
    if (raw.empty())
        return out;

    // Fast path for pure ASCII (most filenames, English UI labels, Latin queries).
    bool allAscii = true;
    for (const wchar_t c : raw) {
        if (c >= 128) {
            allAscii = false;
            break;
        }
    }
    if (allAscii) {
        out.text.resize(raw.size());
        out.origStart.resize(raw.size());
        out.origLen.assign(raw.size(), 1);
        for (std::size_t i = 0; i < raw.size(); ++i) {
            out.text[i] = lowerAscii(raw[i]);
            out.origStart[i] = i;
        }
        return out;
    }

    // Lowercase via Windows invariant locale: handles Cyrillic, Greek, Latin Extended
    // cleanly regardless of the C runtime locale.
    std::wstring lowered(raw.size(), L'\0');
    const int n = ::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
        raw.data(), static_cast<int>(raw.size()), lowered.data(), static_cast<int>(lowered.size()),
        nullptr, nullptr, 0);
    if (n <= 0 || static_cast<std::size_t>(n) != raw.size()) {
        // Rare 1->N lowercase expansion fallback: query required size and map 1:1 per char.
        lowered.clear();
        lowered.reserve(raw.size());
        for (const wchar_t c : raw) {
            wchar_t tmp[4] {};
            const int got = ::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, &c, 1, tmp, 4, nullptr, nullptr, 0);
            lowered.push_back(got > 0 ? tmp[0] : lowerAscii(c));
        }
    }

    out.text.reserve(raw.size());
    out.origStart.reserve(raw.size());
    out.origLen.reserve(raw.size());

    const auto appendChar = [&](wchar_t ch, std::size_t origIdx) {
        out.text.push_back(ch);
        out.origStart.push_back(origIdx);
        out.origLen.push_back(1);
    };

    for (std::size_t i = 0; i < lowered.size(); ++i) {
        const wchar_t c = lowered[i];
        // Cyrillic: fold 'ё' -> 'е', keep all other Cyrillic letters (including distinct 'й') intact.
        if (c == 0x0451) {
            appendChar(0x0435, i);
            continue;
        }
        if (c >= 0x0400 && c <= 0x052F) {
            appendChar(c, i);
            continue;
        }
        // Combining diacritical mark following a Latin base character: absorb into previous span.
        if (c >= 0x0300 && c <= 0x036F) {
            if (!out.origLen.empty() && scriptOf(out.text.back()) == Script::Latin)
                ++out.origLen.back();
            continue;
        }
        // Common European Latin ligatures & stroked letters that don't decompose in FoldStringW.
        switch (c) {
        case 0x00DF: // ß
            appendChar(L's', i);
            appendChar(L's', i);
            continue;
        case 0x00E6: // æ
            appendChar(L'a', i);
            appendChar(L'e', i);
            continue;
        case 0x0153: // œ
            appendChar(L'o', i);
            appendChar(L'e', i);
            continue;
        case 0x0142: // ł
            appendChar(L'l', i);
            continue;
        case 0x00F8: // ø
            appendChar(L'o', i);
            continue;
        case 0x0111: // đ
            appendChar(L'd', i);
            continue;
        default:
            break;
        }
        // Accented Latin (É, Ü, Ö, Ä, Ñ, Ç, Š, Ž, etc.): decompose and drop combining marks.
        if ((c >= 0x00C0 && c <= 0x024F) || (c >= 0x1E00 && c <= 0x1EFF)) {
            wchar_t comp[8] {};
            const int cn = ::FoldStringW(MAP_COMPOSITE, &c, 1, comp, static_cast<int>(std::size(comp)));
            if (cn > 0) {
                bool emittedAny = false;
                for (int k = 0; k < cn; ++k) {
                    if (comp[k] >= 0x0300 && comp[k] <= 0x036F)
                        continue;
                    appendChar(comp[k] < 128 ? lowerAscii(comp[k]) : comp[k], i);
                    emittedAny = true;
                }
                if (emittedAny)
                    continue;
            }
        }
        appendChar(c, i);
    }
    return out;
}

ParsedQuery parseQuery(std::wstring_view raw)
{
    ParsedQuery out;
    std::size_t i = 0;
    while (i < raw.size()) {
        while (i < raw.size() && std::iswspace(raw[i]))
            ++i;
        if (i >= raw.size())
            break;
        const std::size_t start = i;
        while (i < raw.size() && !std::iswspace(raw[i]))
            ++i;
        const std::wstring_view token = raw.substr(start, i - start);
        if (const auto filter = parseFilterToken(token)) {
            out.filter = *filter;
            out.explicitFilter = true;
        } else {
            std::wstring folded = foldUnicode(token).text;
            if (!folded.empty())
                out.terms.push_back(std::move(folded));
        }
    }
    return out;
}

bool matchesFilter(Kind kind, Filter filter) noexcept
{
    switch (filter) {
    case Filter::All:
        return true;
    case Filter::List:
        return kind == Kind::ListItem || kind == Kind::TreeItem;
    case Filter::Tab:
        return kind == Kind::Tab;
    case Filter::Button:
        return kind == Kind::Button || kind == Kind::Link || kind == Kind::MenuItem || kind == Kind::ComboBox;
    case Filter::Toggle:
        return kind == Kind::CheckBox;
    case Filter::Input:
        return kind == Kind::Input;
    }
    return true;
}

Action actionFor(Kind kind, bool secondary) noexcept
{
    switch (kind) {
    case Kind::ListItem:
    case Kind::TreeItem:
        return secondary ? Action::ActivateItem : Action::SelectAndClose;
    case Kind::Tab:
        return Action::SelectTab;
    case Kind::Button:
    case Kind::Link:
    case Kind::MenuItem:
        return Action::Invoke;
    case Kind::CheckBox:
        return Action::Toggle;
    case Kind::ComboBox:
    case Kind::Input:
    case Kind::Other:
        return Action::FocusControl;
    }
    return Action::FocusControl;
}

std::vector<Span> mergeSpans(std::vector<Span> spans)
{
    if (spans.size() <= 1)
        return spans;
    std::ranges::sort(spans, [](const Span& a, const Span& b) {
        return a.start < b.start || (a.start == b.start && a.length > b.length);
    });
    std::vector<Span> merged;
    merged.reserve(spans.size());
    for (const Span& s : spans) {
        if (s.length == 0)
            continue;
        if (merged.empty() || s.start > merged.back().start + merged.back().length) {
            merged.push_back(s);
        } else {
            const std::size_t end = std::max(merged.back().start + merged.back().length, s.start + s.length);
            merged.back().length = end - merged.back().start;
        }
    }
    return merged;
}

std::vector<Match> filterTargets(const std::vector<Target>& targets, std::wstring_view query,
    Filter uiFilter, std::size_t limit)
{
    const ParsedQuery parsed = parseQuery(query);
    const Filter effectiveFilter = parsed.explicitFilter ? parsed.filter : uiFilter;

    std::vector<Match> results;
    if (targets.empty() || limit == 0)
        return results;

    if (parsed.terms.empty()) {
        results.reserve(std::min(targets.size(), limit));
        for (std::size_t i = 0; i < targets.size() && results.size() < limit; ++i) {
            if (!matchesFilter(targets[i].kind, effectiveFilter))
                continue;
            results.push_back(Match {.targetIndex = i, .score = 0});
        }
        return results;
    }

    struct CompiledTerm {
        std::wstring folded;
        std::string ascii;
        std::optional<ws::pinyin::Matcher> pinyin;
        // Neighbouring controls often share the same breadcrumb. Its
        // match and highlight offsets are valid for that exact text only.
        std::wstring_view lastDetail;
        std::optional<TermHit> detailHit;
    };
    std::vector<CompiledTerm> compiled;
    compiled.reserve(parsed.terms.size());
    for (const std::wstring& term : parsed.terms) {
        CompiledTerm ct;
        ct.folded = term;
        if (isPureAsciiFolded(term, ct.ascii) && ws::pinyin::isPinyinTerm(ct.ascii))
            ct.pinyin.emplace(ct.ascii, false);
        compiled.push_back(std::move(ct));
    }

    results.reserve(std::min<std::size_t>(targets.size(), 64));
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const Target& t = targets[i];
        if (!matchesFilter(t.kind, effectiveFilter))
            continue;
        const FoldedText foldedName = foldUnicode(t.name);
        std::optional<FoldedText> foldedDetail;

        int totalScore = 0;
        std::vector<Span> nameSpans;
        std::vector<Span> detailSpans;
        bool matchedAll = true;
        for (CompiledTerm& ct : compiled) {
            const ws::pinyin::Matcher* pm = ct.pinyin ? &*ct.pinyin : nullptr;
            const auto nameHit = matchField(t.name, foldedName, ct.folded, ct.ascii, pm);
            const int nameScore = nameHit ? (nameHit->score + 200) : -1;
            if (ct.lastDetail != t.detail) {
                ct.lastDetail = t.detail;
                ct.detailHit.reset();
                if (!t.detail.empty()) {
                    if (!foldedDetail)
                        foldedDetail = foldUnicode(t.detail);
                    ct.detailHit = matchField(t.detail, *foldedDetail, ct.folded, ct.ascii, pm);
                }
            }
            const auto& detailHit = ct.detailHit;
            if (nameHit && (!detailHit || nameScore >= detailHit->score)) {
                totalScore += nameScore;
                nameSpans.insert(nameSpans.end(), nameHit->spans.begin(), nameHit->spans.end());
                continue;
            }
            if (detailHit) {
                totalScore += detailHit->score;
                detailSpans.insert(detailSpans.end(), detailHit->spans.begin(), detailHit->spans.end());
                continue;
            }
            matchedAll = false;
            break;
        }
        if (!matchedAll)
            continue;
        if (!t.offscreen)
            totalScore += 15;
        if (t.enabled)
            totalScore += 10;
        if (t.selected)
            totalScore += 5;
        results.push_back(Match {
            .targetIndex = i,
            .score = totalScore,
            .nameSpans = std::move(nameSpans),
            .detailSpans = std::move(detailSpans),
        });
    }

    const auto better = [](const Match& a, const Match& b) {
        return a.score != b.score ? a.score > b.score : a.targetIndex < b.targetIndex;
    };
    if (results.size() > limit) {
        std::nth_element(results.begin(), results.begin() + static_cast<std::ptrdiff_t>(limit), results.end(), better);
        results.resize(limit);
    }
    std::ranges::sort(results, better);
    for (auto& match : results) {
        match.nameSpans = mergeSpans(std::move(match.nameSpans));
        match.detailSpans = mergeSpans(std::move(match.detailSpans));
    }
    return results;
}

const wchar_t* kindLabel(Kind kind, Lang lang) noexcept
{
    switch (kind) {
    case Kind::ListItem: return lang == Lang::Zh ? L"列表" : lang == Lang::Ru ? L"Список" : L"Item";
    case Kind::TreeItem: return lang == Lang::Zh ? L"树节点" : lang == Lang::Ru ? L"Дерево" : L"Tree";
    case Kind::Tab:      return lang == Lang::Zh ? L"标签" : lang == Lang::Ru ? L"Вкладка" : L"Tab";
    case Kind::Button:   return lang == Lang::Zh ? L"按钮" : lang == Lang::Ru ? L"Кнопка" : L"Button";
    case Kind::CheckBox: return lang == Lang::Zh ? L"开关" : lang == Lang::Ru ? L"Перекл." : L"Toggle";
    case Kind::MenuItem: return lang == Lang::Zh ? L"菜单" : lang == Lang::Ru ? L"Меню" : L"Menu";
    case Kind::Link:     return lang == Lang::Zh ? L"链接" : lang == Lang::Ru ? L"Ссылка" : L"Link";
    case Kind::ComboBox: return lang == Lang::Zh ? L"下拉" : lang == Lang::Ru ? L"Выбор" : L"Combo";
    case Kind::Input:    return lang == Lang::Zh ? L"输入框" : lang == Lang::Ru ? L"Поле" : L"Input";
    case Kind::Other:    return lang == Lang::Zh ? L"控件" : lang == Lang::Ru ? L"Элемент" : L"Control";
    }
    return lang == Lang::Zh ? L"控件" : lang == Lang::Ru ? L"Элемент" : L"Control";
}

bool isClassicListClass(std::wstring_view className) noexcept
{
    return equalsIgnoreAsciiCase(className, L"SysListView32")
        || equalsIgnoreAsciiCase(className, L"SysTreeView32")
        || equalsIgnoreAsciiCase(className, L"ListBox")
        || equalsIgnoreAsciiCase(className, L"TListView")
        || equalsIgnoreAsciiCase(className, L"TTreeView")
        || equalsIgnoreAsciiCase(className, L"TListBox");
}

bool isTextInputClass(std::wstring_view className) noexcept
{
    return equalsIgnoreAsciiCase(className, L"Edit")
        || equalsIgnoreAsciiCase(className, L"ComboBox")
        || equalsIgnoreAsciiCase(className, L"ComboLBox")
        || equalsIgnoreAsciiCase(className, L"Scintilla")
        || equalsIgnoreAsciiCase(className, L"TEdit")
        || equalsIgnoreAsciiCase(className, L"TMemo")
        || equalsIgnoreAsciiCase(className, L"TComboBox")
        || startsWithIgnoreAsciiCase(className, L"RichEdit")
        || startsWithIgnoreAsciiCase(className, L"TRichEdit");
}

bool isCoreManagedTopClass(std::wstring_view className) noexcept
{
    return equalsIgnoreAsciiCase(className, L"CabinetWClass")
        || equalsIgnoreAsciiCase(className, L"ExploreWClass")
        || equalsIgnoreAsciiCase(className, L"Progman")
        || equalsIgnoreAsciiCase(className, L"WorkerW")
        || equalsIgnoreAsciiCase(className, L"360ExplorerFrame")
        || equalsIgnoreAsciiCase(className, L"dopus.lister")
        || equalsIgnoreAsciiCase(className, L"ArkeWindow")
        || startsWithIgnoreAsciiCase(className, L"Clover_WidgetWin_");
}

bool isCoreManagedAncestorClass(std::wstring_view className) noexcept
{
    return equalsIgnoreAsciiCase(className, L"SHELLDLL_DefView")
        || equalsIgnoreAsciiCase(className, L"DirectUIHWND");
}

std::vector<std::wstring> parseExcludedPrograms(std::wstring_view raw)
{
    std::vector<std::wstring> out;
    std::size_t i = 0;
    while (i < raw.size()) {
        while (i < raw.size() && (raw[i] == L';' || raw[i] == L',' || std::iswspace(raw[i])))
            ++i;
        const std::size_t start = i;
        while (i < raw.size() && raw[i] != L';' && raw[i] != L',' && raw[i] != L'\r' && raw[i] != L'\n')
            ++i;
        std::size_t end = i;
        while (end > start && std::iswspace(raw[end - 1]))
            --end;
        if (end > start) {
            std::wstring name = stripExe(fileNameOf(raw.substr(start, end - start)));
            if (!name.empty() && std::ranges::find(out, name) == out.end())
                out.push_back(std::move(name));
        }
    }
    return out;
}

bool isExcludedProgram(std::wstring_view programOrPath, const std::vector<std::wstring>& excluded)
{
    if (programOrPath.empty() || excluded.empty())
        return false;
    const std::wstring base = stripExe(fileNameOf(programOrPath));
    return std::ranges::find(excluded, base) != excluded.end();
}

bool mayStartListTyping(unsigned vk, bool press, bool combination, bool mouseDown) noexcept
{
    if (!press || combination || mouseDown)
        return false;
    // Letters, digits, numpad digits, and OEM keys that carry letters on Russian
    // (Б/Ю/Ж/Э/Х/Ъ/Ё), German (Ü/Ö/Ä/ß), French AZERTY (M), Spanish (Ñ), etc.
    // FocusWatch translates via ToUnicodeEx and verifies isTypingText() so pure
    // punctuation on English layouts is left untouched.
    return (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        || (vk >= VK_OEM_1 && vk <= VK_OEM_3) || (vk >= VK_OEM_4 && vk <= VK_OEM_8) || vk == VK_OEM_102;
}

bool isTypingText(std::wstring_view translated)
{
    if (translated.empty())
        return false;
    std::vector<WORD> types(translated.size(), 0);
    if (!::GetStringTypeW(CT_CTYPE1, translated.data(), static_cast<int>(translated.size()), types.data()))
        return false;
    for (const WORD t : types) {
        if ((t & (C1_ALPHA | C1_DIGIT)) != 0)
            return true;
    }
    return false;
}

RECT computePopupRect(Mode mode, const RECT& anchor, const RECT& windowBounds, const RECT& work,
    int width, int height) noexcept
{
    const int workW = std::max<int>(1, work.right - work.left);
    const int workH = std::max<int>(1, work.bottom - work.top);
    const int w = std::min(std::max(160, width), workW);
    const int h = std::min(std::max(44, height), workH);

    int x = work.left + (workW - w) / 2;
    int y = work.top + std::max(0, (workH - h) / 4);

    const bool hasAnchor = anchor.right > anchor.left && anchor.bottom > anchor.top;
    const bool hasWindow = windowBounds.right > windowBounds.left && windowBounds.bottom > windowBounds.top;

    if (mode == Mode::Control && hasAnchor) {
        const int anchorW = anchor.right - anchor.left;
        x = anchorW >= w ? (anchor.right - w) : anchor.left;
        const int gap = 4;
        if (anchor.bottom + gap + h <= work.bottom)
            y = anchor.bottom + gap;
        else if (anchor.bottom - h >= work.top)
            y = anchor.bottom - h;
        else
            y = work.bottom - h;
    } else if (hasWindow) {
        const int winW = windowBounds.right - windowBounds.left;
        const int winH = windowBounds.bottom - windowBounds.top;
        x = windowBounds.left + (winW - w) / 2;
        y = windowBounds.top + std::min(std::max(36, winH / 6), std::max(36, winH - h - 16));
    }

    x = std::clamp(x, static_cast<int>(work.left), static_cast<int>(work.right) - w);
    y = std::clamp(y, static_cast<int>(work.top), static_cast<int>(work.bottom) - h);
    return RECT {x, y, x + w, y + h};
}

RECT clipTargetRect(const RECT& item, const RECT& container) noexcept
{
    if (item.right <= item.left || item.bottom <= item.top)
        return {};
    if (container.right <= container.left || container.bottom <= container.top)
        return item;
    RECT clipped {};
    if (!::IntersectRect(&clipped, &item, &container))
        return {};
    if (clipped.right - clipped.left < 2 || clipped.bottom - clipped.top < 2)
        return {};
    return clipped;
}

} // namespace winfind
