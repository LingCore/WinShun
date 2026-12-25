#include "TextPostProcess.h"

#include "Pinyin.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <unordered_set>

namespace micfeedback {

namespace {

bool isHorizontalSpace(char32_t cp) noexcept
{
    return cp == ' ' || cp == '\t' || cp == 0x00A0u || cp == 0x3000u;
}

std::string trimWhitespace(std::string_view sv)
{
    const auto trimPrefix = [&](std::string_view tok) {
        if (sv.size() >= tok.size() && sv.compare(0, tok.size(), tok) == 0) {
            sv.remove_prefix(tok.size());
            return true;
        }
        return false;
    };
    const auto trimSuffix = [&](std::string_view tok) {
        if (sv.size() >= tok.size() && sv.compare(sv.size() - tok.size(), tok.size(), tok) == 0) {
            sv.remove_suffix(tok.size());
            return true;
        }
        return false;
    };
    bool changed = true;
    while (changed && !sv.empty()) {
        changed = false;
        while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
            sv.remove_prefix(1);
            changed = true;
        }
        while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
            sv.remove_suffix(1);
            changed = true;
        }
        if (trimPrefix("\xC2\xA0") || trimPrefix("\xE3\x80\x80"))
            changed = true;
        if (trimSuffix("\xC2\xA0") || trimSuffix("\xE3\x80\x80"))
            changed = true;
    }
    return std::string(sv);
}

bool isAllAscii(std::string_view s) noexcept
{
    for (unsigned char c : s) {
        if (c >= 0x80u)
            return false;
    }
    return true;
}

bool isAsciiWordChar(unsigned char c) noexcept
{
    return std::isalnum(c) != 0 || c == '_';
}

bool isAsciiLetter(char32_t cp) noexcept
{
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
}

bool isAsciiDigit(char32_t cp) noexcept
{
    return cp >= '0' && cp <= '9';
}

char lowerAscii(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool isCjkCodepoint(std::uint32_t cp) noexcept
{
    return (cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu)
        || (cp >= 0x3040u && cp <= 0x30FFu) || (cp >= 0xAC00u && cp <= 0xD7AFu);
}

bool isLatinOrDigit(std::uint32_t cp) noexcept
{
    return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
}

bool isCjkLatinBoundary(char32_t a, char32_t b) noexcept
{
    return (isCjkCodepoint(a) && isLatinOrDigit(b)) || (isLatinOrDigit(a) && isCjkCodepoint(b));
}

bool codepointsEqualIgnoreAsciiCase(char32_t a, char32_t b) noexcept
{
    if (a < 0x80u && b < 0x80u)
        return lowerAscii(static_cast<char>(a)) == lowerAscii(static_cast<char>(b));
    return a == b;
}

// Decodes one UTF-8 codepoint starting at `pos` and advances `pos`.
std::uint32_t nextCodepoint(const std::string& s, std::size_t& pos) noexcept
{
    const unsigned char b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80u) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xE0u) == 0xC0u && pos + 1 < s.size()) {
        const std::uint32_t cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[pos + 1]) & 0x3Fu);
        pos += 2;
        return cp;
    }
    if ((b0 & 0xF0u) == 0xE0u && pos + 2 < s.size()) {
        const std::uint32_t cp = ((b0 & 0x0Fu) << 12)
            | ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 6)
            | (static_cast<unsigned char>(s[pos + 2]) & 0x3Fu);
        pos += 3;
        return cp;
    }
    if ((b0 & 0xF8u) == 0xF0u && pos + 3 < s.size()) {
        const std::uint32_t cp = ((b0 & 0x07u) << 18)
            | ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 12)
            | ((static_cast<unsigned char>(s[pos + 2]) & 0x3Fu) << 6)
            | (static_cast<unsigned char>(s[pos + 3]) & 0x3Fu);
        pos += 4;
        return cp;
    }
    ++pos;
    return 0xFFFDu;
}

// Unpacks up to 3 toneless pinyin readings for a Han character from WinShun's
// compiled PinyinTable.cpp (zero Qt dependency, full polyphonic coverage).
struct HanReadings {
    std::array<std::string_view, 3> items {};
    std::size_t count = 0;
};

HanReadings hanReadingsOf(char32_t cp) noexcept
{
    HanReadings r;
    if (!ws::pinyin::isHan(cp))
        return r;
    for (std::uint32_t packed = ws::pinyin::detail::kReadings[cp - ws::pinyin::kFirstHan]; packed != 0; packed >>= 10) {
        if (const std::uint32_t syllable = packed & 0x3FFu; syllable > 0 && syllable <= ws::pinyin::detail::kSyllableCount)
            r.items[r.count++] = ws::pinyin::detail::kSyllables[syllable - 1];
    }
    return r;
}

// Parses optional polyphonic reading hints such as "解(xie)老师" or "单(shan)先生".
// Plain ASCII letters inside parentheses immediately following a Han character
// pin that character's expected pinyin reading; parentheses are stripped from
// the canonical output string.
HomophoneHotword parseHomophoneHotword(const std::string& rawTerm)
{
    HomophoneHotword hw;
    std::size_t pos = 0;
    while (pos < rawTerm.size()) {
        const std::size_t start = pos;
        const std::uint32_t cp = nextCodepoint(rawTerm, pos);
        const bool han = ws::pinyin::isHan(cp);
        hw.canonical.append(rawTerm, start, pos - start);

        HotwordSlot slot;
        slot.codepoint = cp;
        slot.isHan = han;
        if (han) {
            ++hw.hanCount;
            // Check for immediate "(pinyin)" or "（pinyin）" annotation.
            std::size_t openLen = 0;
            if (pos < rawTerm.size() && rawTerm[pos] == '(')
                openLen = 1;
            else if (pos + 2 < rawTerm.size() && rawTerm.compare(pos, 3, "\xEF\xBC\x88") == 0)
                openLen = 3;
            if (openLen > 0) {
                std::size_t closePos = std::string::npos;
                std::size_t closeLen = 0;
                const std::size_t bodyStart = pos + openLen;
                const std::size_t pAscii = rawTerm.find(')', bodyStart);
                const std::size_t pFull = rawTerm.find("\xEF\xBC\x89", bodyStart);
                if (pAscii != std::string::npos && (pFull == std::string::npos || pAscii < pFull)) {
                    closePos = pAscii;
                    closeLen = 1;
                } else if (pFull != std::string::npos) {
                    closePos = pFull;
                    closeLen = 3;
                }
                if (closePos != std::string::npos && closePos > bodyStart && (closePos - bodyStart) <= 8u) {
                    std::string py;
                    bool allLetters = true;
                    for (std::size_t k = bodyStart; k < closePos; ++k) {
                        const char ch = lowerAscii(rawTerm[k]);
                        if (ch >= 'a' && ch <= 'z')
                            py.push_back(ch);
                        else {
                            allLetters = false;
                            break;
                        }
                    }
                    if (allLetters && !py.empty()) {
                        slot.pinnedPinyin = std::move(py);
                        pos = closePos + closeLen;
                    }
                }
            }
        }
        hw.chars.push_back(std::move(slot));
    }
    return hw;
}

bool slotMatchesCodepoint(const HotwordSlot& slot, char32_t textCp) noexcept
{
    if (!slot.isHan) {
        if (slot.codepoint < 0x80u && textCp < 0x80u)
            return lowerAscii(static_cast<char>(slot.codepoint)) == lowerAscii(static_cast<char>(textCp));
        return slot.codepoint == textCp;
    }
    if (!ws::pinyin::isHan(textCp))
        return false;
    const HanReadings textReadings = hanReadingsOf(textCp);
    if (textReadings.count == 0)
        return slot.codepoint == textCp;

    if (!slot.pinnedPinyin.empty()) {
        for (std::size_t i = 0; i < textReadings.count; ++i) {
            if (textReadings.items[i] == slot.pinnedPinyin)
                return true;
        }
        return false;
    }

    if (slot.codepoint == textCp)
        return true;
    const HanReadings slotReadings = hanReadingsOf(slot.codepoint);
    for (std::size_t i = 0; i < slotReadings.count; ++i) {
        for (std::size_t j = 0; j < textReadings.count; ++j) {
            if (slotReadings.items[i] == textReadings.items[j])
                return true;
        }
    }
    return false;
}

// Replaces homophone / polyphonic-confusion occurrences of user hotwords (>=2 Han
// characters) while preserving spans already matched by explicit literal rules.
std::string applyHomophoneHotwords(const std::string& text,
    const std::vector<HomophoneHotword>& homophones,
    std::vector<std::pair<std::size_t, std::size_t>>& protectedSpans)
{
    if (text.empty() || homophones.empty())
        return text;

    // Decode UTF-8 text into codepoints with byte ranges.
    struct CpSpan {
        char32_t cp = 0;
        std::size_t begin = 0;
        std::size_t end = 0;
        bool locked = false;
    };
    std::vector<CpSpan> cps;
    cps.reserve(text.size());
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t b = pos;
        const std::uint32_t cp = nextCodepoint(text, pos);
        bool locked = false;
        for (const auto& [pb, pe] : protectedSpans) {
            if (b < pe && pos > pb) {
                locked = true;
                break;
            }
        }
        cps.push_back({cp, b, pos, locked});
    }

    std::string out;
    out.reserve(text.size() + 16);
    std::vector<std::pair<std::size_t, std::size_t>> nextProtected;

    std::size_t i = 0;
    while (i < cps.size()) {
        if (cps[i].locked) {
            const std::size_t spanStart = out.size();
            while (i < cps.size() && cps[i].locked) {
                out.append(text, cps[i].begin, cps[i].end - cps[i].begin);
                ++i;
            }
            nextProtected.emplace_back(spanStart, out.size());
            continue;
        }

        bool matched = false;
        for (const auto& hw : homophones) {
            const std::size_t len = hw.chars.size();
            if (len == 0)
                continue;
            // Left ASCII word boundary when a hotword begins with an ASCII word char.
            if (!hw.chars.front().isHan && hw.chars.front().codepoint < 0x80u
                && isAsciiWordChar(static_cast<unsigned char>(hw.chars.front().codepoint))
                && i > 0 && cps[i - 1].cp < 0x80u
                && isAsciiWordChar(static_cast<unsigned char>(cps[i - 1].cp))) {
                continue;
            }
            bool ok = true;
            std::size_t k = 0;
            std::size_t ti = i;
            char32_t prevCp = 0;
            while (k < len) {
                if (k > 0) {
                    std::size_t nextK = k;
                    while (nextK < len && !hw.chars[nextK].isHan && isHorizontalSpace(hw.chars[nextK].codepoint))
                        ++nextK;
                    if (nextK < len && isCjkLatinBoundary(prevCp, hw.chars[nextK].codepoint)) {
                        k = nextK;
                        while (ti < cps.size() && !cps[ti].locked && isHorizontalSpace(cps[ti].cp))
                            ++ti;
                    }
                }
                if (ti >= cps.size() || cps[ti].locked || !slotMatchesCodepoint(hw.chars[k], cps[ti].cp)) {
                    ok = false;
                    break;
                }
                prevCp = hw.chars[k].codepoint;
                ++k;
                ++ti;
            }
            if (ok && ti < cps.size()) {
                if (isAsciiLetter(prevCp) && isAsciiLetter(cps[ti].cp))
                    ok = false;
                else if (isAsciiDigit(prevCp) && isAsciiDigit(cps[ti].cp))
                    ok = false;
            }
            if (ok) {
                const std::size_t spanStart = out.size();
                out += hw.canonical;
                nextProtected.emplace_back(spanStart, out.size());
                i = ti;
                matched = true;
                break;
            }
        }
        if (!matched) {
            out.append(text, cps[i].begin, cps[i].end - cps[i].begin);
            ++i;
        }
    }

    protectedSpans = std::move(nextProtected);
    return out;
}

std::string applySmartCjkLatinSpacing(const std::string& input,
    const std::vector<std::pair<std::size_t, std::size_t>>& protectedSpans)
{
    const auto insideProtected = [&](std::size_t boundaryPos) noexcept {
        for (const auto& [b, e] : protectedSpans) {
            if (boundaryPos > b && boundaryPos < e)
                return true;
        }
        return false;
    };

    std::string out;
    out.reserve(input.size() + 16);
    std::uint32_t prevCp = 0;
    std::size_t pos = 0;
    while (pos < input.size()) {
        const std::size_t start = pos;
        const std::uint32_t cp = nextCodepoint(input, pos);
        if (prevCp != 0 && !insideProtected(start)) {
            const bool cjkToLatin = isCjkCodepoint(prevCp) && isLatinOrDigit(cp);
            const bool latinToCjk = isLatinOrDigit(prevCp) && isCjkCodepoint(cp);
            if (cjkToLatin || latinToCjk)
                out.push_back(' ');
        }
        out.append(input, start, pos - start);
        prevCp = cp;
    }
    return out;
}

std::string replaceRulesTrackingSpans(const std::string& text,
    const std::vector<std::pair<std::string, std::string>>& rules,
    std::vector<std::pair<std::size_t, std::size_t>>& outProtectedSpans)
{
    outProtectedSpans.clear();
    if (text.empty() || rules.empty())
        return text;

    struct CpSpan {
        char32_t cp = 0;
        std::size_t begin = 0;
        std::size_t end = 0;
    };
    std::vector<CpSpan> textCps;
    textCps.reserve(text.size());
    for (std::size_t pos = 0; pos < text.size();) {
        const std::size_t b = pos;
        const char32_t cp = nextCodepoint(text, pos);
        textCps.push_back({cp, b, pos});
    }

    struct DecodedRule {
        std::vector<char32_t> from;
        std::string_view to;
        bool allAscii = false;
    };
    std::vector<DecodedRule> decodedRules;
    decodedRules.reserve(rules.size());
    for (const auto& [from, to] : rules) {
        if (from.empty())
            continue;
        DecodedRule dr;
        dr.to = to;
        dr.allAscii = isAllAscii(from);
        for (std::size_t pos = 0; pos < from.size();)
            dr.from.push_back(nextCodepoint(from, pos));
        if (!dr.from.empty())
            decodedRules.push_back(std::move(dr));
    }

    std::string out;
    out.reserve(text.size() + 16);
    std::size_t i = 0;
    while (i < textCps.size()) {
        bool matched = false;
        for (const auto& rule : decodedRules) {
            const auto& pat = rule.from;
            if (rule.allAscii) {
                if (i + pat.size() > textCps.size())
                    continue;
                bool ok = true;
                for (std::size_t k = 0; k < pat.size(); ++k) {
                    if (!codepointsEqualIgnoreAsciiCase(textCps[i + k].cp, pat[k])) {
                        ok = false;
                        break;
                    }
                }
                if (ok
                    && isAsciiWordChar(static_cast<unsigned char>(pat.front()))
                    && isAsciiWordChar(static_cast<unsigned char>(pat.back()))) {
                    if (i > 0 && textCps[i - 1].cp < 0x80u
                        && isAsciiWordChar(static_cast<unsigned char>(textCps[i - 1].cp)))
                        ok = false;
                    if (i + pat.size() < textCps.size() && textCps[i + pat.size()].cp < 0x80u
                        && isAsciiWordChar(static_cast<unsigned char>(textCps[i + pat.size()].cp)))
                        ok = false;
                }
                if (ok) {
                    const std::size_t spanStart = out.size();
                    out.append(rule.to);
                    outProtectedSpans.emplace_back(spanStart, out.size());
                    i += pat.size();
                    matched = true;
                    break;
                }
                continue;
            }

            // Mixed/CJK rule: case-insensitive on ASCII segments, and tolerates
            // optional horizontal whitespace on CJK <-> Latin/digit boundaries
            // (so "修狗TV" matches ASR output "修狗 TV" and vice versa).
            if (pat.front() < 0x80u && isAsciiWordChar(static_cast<unsigned char>(pat.front()))
                && i > 0 && textCps[i - 1].cp < 0x80u
                && isAsciiWordChar(static_cast<unsigned char>(textCps[i - 1].cp))) {
                continue;
            }
            bool ok = true;
            std::size_t ri = 0;
            std::size_t ti = i;
            char32_t prevPatCp = 0;
            while (ri < pat.size()) {
                if (ri > 0) {
                    std::size_t nextRi = ri;
                    while (nextRi < pat.size() && isHorizontalSpace(pat[nextRi]))
                        ++nextRi;
                    if (nextRi < pat.size() && isCjkLatinBoundary(prevPatCp, pat[nextRi])) {
                        ri = nextRi;
                        while (ti < textCps.size() && isHorizontalSpace(textCps[ti].cp))
                            ++ti;
                    }
                }
                if (ti >= textCps.size() || !codepointsEqualIgnoreAsciiCase(textCps[ti].cp, pat[ri])) {
                    ok = false;
                    break;
                }
                prevPatCp = pat[ri];
                ++ri;
                ++ti;
            }
            if (ok && ti < textCps.size()) {
                if (isAsciiLetter(prevPatCp) && isAsciiLetter(textCps[ti].cp))
                    ok = false;
                else if (isAsciiDigit(prevPatCp) && isAsciiDigit(textCps[ti].cp))
                    ok = false;
            }
            if (ok) {
                const std::size_t spanStart = out.size();
                out.append(rule.to);
                outProtectedSpans.emplace_back(spanStart, out.size());
                i = ti;
                matched = true;
                break;
            }
        }
        if (!matched) {
            out.append(text, textCps[i].begin, textCps[i].end - textCps[i].begin);
            ++i;
        }
    }
    return out;
}

} // namespace

TermDictionary parseTermDictionary(const std::string& raw)
{
    TermDictionary dict;
    std::unordered_set<std::string> seenHot;
    const auto addHot = [&](const std::string& rawWord) {
        if (rawWord.empty())
            return;
        HomophoneHotword hw = parseHomophoneHotword(rawWord);
        if (hw.canonical.empty())
            return;
        if (seenHot.insert(hw.canonical).second) {
            dict.hotwords.push_back(hw.canonical);
            if (hw.hanCount >= 2u)
                dict.homophones.push_back(std::move(hw));
        }
    };

    std::size_t start = 0;
    while (start <= raw.size()) {
        std::size_t end = raw.find('\n', start);
        if (end == std::string::npos)
            end = raw.size();
        const std::string line = trimWhitespace(std::string_view(raw).substr(start, end - start));
        start = end + 1;
        if (line.empty() || line[0] == '#')
            continue;

        // Check separators in priority order: "->", "=", "＝" (UTF-8 EF BC 9D).
        std::size_t sepPos = line.find("->");
        std::size_t sepLen = 2;
        if (sepPos == std::string::npos) {
            sepPos = line.find('=');
            sepLen = 1;
        }
        if (sepPos == std::string::npos) {
            sepPos = line.find("\xEF\xBC\x9D");
            sepLen = 3;
        }

        if (sepPos != std::string::npos) {
            const std::string from = trimWhitespace(std::string_view(line).substr(0, sepPos));
            const std::string to = trimWhitespace(std::string_view(line).substr(sepPos + sepLen));
            if (!from.empty() && !to.empty()) {
                dict.replacements.emplace_back(from, to);
                addHot(to);
            }
        } else {
            addHot(line);
        }
    }

    // Apply longer source terms first so "win顺插件" matches before "win顺".
    std::stable_sort(dict.replacements.begin(), dict.replacements.end(),
        [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
    // Longer homophone hotwords match before shorter substrings.
    std::stable_sort(dict.homophones.begin(), dict.homophones.end(),
        [](const auto& a, const auto& b) { return a.chars.size() > b.chars.size(); });
    return dict;
}

std::string stripSenseVoiceTags(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (i + 1 < text.size() && text[i] == '<' && text[i + 1] == '|') {
            const std::size_t close = text.find("|>", i + 2);
            if (close != std::string::npos && (close - i) < 48) {
                i = close + 2;
                continue;
            }
        }
        out.push_back(text[i]);
        ++i;
    }

    // Collapse runs of ASCII spaces and trim edges.
    std::string collapsed;
    collapsed.reserve(out.size());
    bool prevSpace = true;
    for (char c : out) {
        if (c == ' ' || c == '\t') {
            if (!prevSpace) {
                collapsed.push_back(' ');
                prevSpace = true;
            }
        } else {
            collapsed.push_back(c);
            prevSpace = (c == '\n');
        }
    }
    return trimWhitespace(collapsed);
}

std::string applyLocalPostProcess(const std::string& raw, const TermDictionary& dict,
    bool smartSpacing, bool stripTrailingPeriod)
{
    std::string text = stripSenseVoiceTags(raw);
    if (text.empty())
        return {};

    std::vector<std::pair<std::size_t, std::size_t>> protectedSpans;
    text = replaceRulesTrackingSpans(text, dict.replacements, protectedSpans);
    text = applyHomophoneHotwords(text, dict.homophones, protectedSpans);

    if (smartSpacing)
        text = applySmartCjkLatinSpacing(text, protectedSpans);

    if (stripTrailingPeriod) {
        // Strip a single trailing Chinese period "。" (E3 80 82) or ASCII ".".
        if (text.size() >= 3 && text.compare(text.size() - 3, 3, "\xE3\x80\x82") == 0) {
            text.resize(text.size() - 3);
        } else if (text.size() >= 2 && text.back() == '.' && text[text.size() - 2] != '.') {
            text.pop_back();
        }
    }

    return trimWhitespace(text);
}

std::string buildAsrPrompt(const TermDictionary& dict, std::size_t maxBytes)
{
    if (dict.hotwords.empty())
        return {};
    std::string out;
    for (const std::string& term : dict.hotwords) {
        const std::string next = out.empty() ? term : (", " + term);
        if (out.size() + next.size() > maxBytes)
            break;
        out += next;
    }
    return out;
}

TargetAppKind classifyTargetApp(const std::string& exeFileName) noexcept
{
    if (exeFileName.empty())
        return TargetAppKind::General;
    std::string name;
    const std::size_t slash = exeFileName.find_last_of("\\/");
    const std::string_view base = (slash == std::string::npos)
        ? std::string_view(exeFileName)
        : std::string_view(exeFileName).substr(slash + 1);
    name.reserve(base.size());
    for (char c : base)
        name.push_back(lowerAscii(c));

    static constexpr const char* kChatApps[] = {
        "wechat.exe", "weixin.exe", "qq.exe", "qqnt.exe", "tim.exe",
        "feishu.exe", "lark.exe", "dingtalk.exe", "wxwork.exe",
        "slack.exe", "discord.exe", "telegram.exe", "teams.exe", "ms-teams.exe",
        "winshun.exe",
    };
    for (const char* a : kChatApps) {
        if (name == a)
            return TargetAppKind::ChatOrSearch;
    }

    static constexpr const char* kCodeApps[] = {
        "code.exe", "code - insiders.exe", "cursor.exe", "windsurf.exe", "antigravity.exe",
        "devenv.exe", "idea64.exe", "clion64.exe", "pycharm64.exe", "webstorm64.exe", "goland64.exe", "rider64.exe",
        "windowsterminal.exe", "wt.exe", "pwsh.exe", "powershell.exe", "cmd.exe", "mintty.exe", "wezterm-gui.exe",
    };
    for (const char* a : kCodeApps) {
        if (name == a)
            return TargetAppKind::CodeOrTerm;
    }
    return TargetAppKind::General;
}

std::string buildPolishSystemPrompt(PolishStyle style, const std::string& customInstruction,
    const TermDictionary& dict, bool chinese, TargetAppKind appKind)
{
    std::string prompt;
    switch (style) {
    case PolishStyle::Formal:
        prompt = chinese
            ? "你是语音输入润色助手。将用户的口语转写整理为清晰、自然、专业得体的书面文字：去除“嗯、啊、那个、就是说”等口癖与重复，合并自我纠正的内容；根据整句上下文仔细纠正多音字与同音错别字（如“的/地/得”“在/再”“做/作”“登录/登陆”“账/帐”以及重/行/长/差/数/调等读音相近导致的错字），补全准确标点。严格保持原意，绝不扩写、不添加额外解释、不加引号，只输出最终文本。"
            : "You are a voice dictation editor. Polish the user's speech transcript into clear, professional written prose: remove filler words, resolve self-corrections, fix homophone/context typos, and fix punctuation. Preserve the exact meaning without adding commentary or quotes. Output ONLY the final text.";
        break;
    case PolishStyle::TranslateEn:
        prompt = "You are a voice-to-English translator. Translate the user's spoken transcript into natural, idiomatic English, removing filler words and resolving self-corrections. Output ONLY the translated English text without quotes or explanations.";
        break;
    case PolishStyle::Custom:
        prompt = trimWhitespace(customInstruction);
        if (prompt.empty()) {
            prompt = chinese
                ? "整理用户的语音转写，去除口癖、合并自我纠正、按语境纠正多音字与同音错别字、补全标点，只输出最终文本。"
                : "Clean up the voice transcript: remove fillers, merge self-corrections, fix homophones and punctuation, and output ONLY the final text.";
        }
        break;
    case PolishStyle::Clean:
    default:
        prompt = chinese
            ? "你是语音输入整理助手。把用户的口语转写整理成干净顺滑的文字：去掉“嗯、啊、呃、那个、就是说”等无意义口癖与结巴重复；如果说话中途改口（如“三点不对四点”），只保留最终意思（“四点”）；结合前后语境仔细纠正多音字与同音错别字（如“的/地/得”“在/再”“做/作”“登录/登陆”“账/帐”及重/行/长/差/数/调等误写）；补全合理标点与中英文间空格。绝不改变原意，不续写、不回答问题、不加任何解释或前缀，只直接输出整理后的文字。"
            : "You are a voice dictation cleaner. Turn spoken transcripts into clean, natural text: strip filler words (um, uh, like), resolve mid-sentence self-corrections to the intended meaning, fix homophones using context, and fix capitalization and punctuation. Never answer questions, expand, or add commentary. Output ONLY the cleaned text.";
        break;
    }

    if (appKind == TargetAppKind::CodeOrTerm && style != PolishStyle::TranslateEn) {
        prompt += chinese
            ? "\n当前目标为代码编辑器/终端：保持英文技术术语、文件名、命令、驼峰标识符原样准确，不要翻译代码词。"
            : "\nTarget is a code editor/terminal: preserve technical terms, filenames, CLI flags, and identifiers verbatim.";
    } else if (appKind == TargetAppKind::ChatOrSearch && style == PolishStyle::Clean) {
        prompt += chinese
            ? "\n当前目标为聊天/搜索输入框：语气自然简洁，短句结尾不必强加句号。"
            : "\nTarget is a chat/search box: keep it natural and concise without forcing a trailing period on short messages.";
    }

    const std::string glossary = buildAsrPrompt(dict, 600);
    if (!glossary.empty()) {
        prompt += chinese ? "\n常用专有名词拼写请优先使用：" : "\nPreferred spelling for terms/names: ";
        prompt += glossary;
    }
    return prompt;
}

std::string previewExcerpt(const std::string& utf8, std::size_t maxCodepoints)
{
    if (utf8.empty())
        return {};
    std::string cleaned;
    cleaned.reserve(utf8.size());
    for (char c : utf8) {
        if (c == '\r' || c == '\n' || c == '\t') {
            if (!cleaned.empty() && cleaned.back() != ' ')
                cleaned.push_back(' ');
        } else {
            cleaned.push_back(c);
        }
    }
    cleaned = trimWhitespace(cleaned);
    std::size_t pos = 0;
    std::size_t count = 0;
    while (pos < cleaned.size() && count < maxCodepoints) {
        (void)nextCodepoint(cleaned, pos);
        ++count;
    }
    if (pos >= cleaned.size())
        return cleaned;
    return cleaned.substr(0, pos) + "…";
}

} // namespace micfeedback
