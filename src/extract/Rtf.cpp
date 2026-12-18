// Rich Text Format (RTF) saved under a document's name (commonly ".doc" from
// WordPad, WPS, OA systems and report exporters). Decodes ANSI code page runs
// (\ansicpg, per-font \fcharset, \'xx hex escapes) and Unicode escapes (\uN),
// while skipping header/style/picture destinations and \binN binary runs.

#include "Formats.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ws::extract {

namespace {

constexpr std::size_t kMaxDepth = 256;

char lowerAscii(char c) noexcept
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool isAlpha(char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool isDigit(char c) noexcept
{
    return c >= '0' && c <= '9';
}

int hexVal(char c) noexcept
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

unsigned charsetToCodePage(int charset) noexcept
{
    switch (charset) {
    case 0: return 1252; // ANSI
    case 77: return 10000; // Mac
    case 128: return 932; // Shift-JIS
    case 129: return 949; // Hangul
    case 130: return 1361; // Johab
    case 134: return 936; // GB2312 / GBK
    case 136: return 950; // Chinese Big5
    case 161: return 1253; // Greek
    case 162: return 1254; // Turkish
    case 163: return 1258; // Vietnamese
    case 177: return 1255; // Hebrew
    case 178: return 1256; // Arabic
    case 186: return 1257; // Baltic
    case 204: return 1251; // Cyrillic
    case 222: return 874; // Thai
    case 238: return 1250; // Eastern European
    default: return 0;
    }
}

bool isSkippedDestination(std::string_view word) noexcept
{
    static constexpr std::string_view kSkip[] = {
        "bkmkend", "bkmkstart", "blipuid", "colorschememapping", "colortbl", "datafield", "datastore",
        "fldinst", "fonttbl", "info", "latentstyles", "listoverridetable", "listtable", "mmathpr",
        "nonshppict", "objclass", "objdata", "object", "objname", "pgdsctbl", "pict", "private1",
        "revtbl", "rsidtbl", "rxe", "stylesheet", "tc", "themedata", "xe", "xmlnstbl",
    };
    return std::ranges::binary_search(kSkip, word);
}

struct State {
    unsigned uc = 1;
    unsigned codePage = 0; // 0: use document code page
    bool skip = false;
    bool inFontTbl = false;
    int fontId = -1;
};

} // namespace

bool looksLikeRtf(std::string_view head)
{
    std::size_t i = 0;
    if (head.starts_with("\xEF\xBB\xBF"))
        i = 3;
    while (i < head.size() && (head[i] == ' ' || head[i] == '\t' || head[i] == '\r' || head[i] == '\n'))
        ++i;
    if (i + 5 > head.size() || head[i] != '{' || head[i + 1] != '\\')
        return false;
    return lowerAscii(head[i + 2]) == 'r' && lowerAscii(head[i + 3]) == 't' && lowerAscii(head[i + 4]) == 'f';
}

Status extractRtf(std::string_view bytes, Writer& out, unsigned defaultCodePage)
{
    std::size_t i = 0;
    if (bytes.starts_with("\xEF\xBB\xBF"))
        i = 3;
    while (i < bytes.size() && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n'))
        ++i;
    if (!looksLikeRtf(bytes.substr(i)))
        return Status::Unsupported;

    unsigned docCodePage = defaultCodePage != 0 ? defaultCodePage : 1252;
    bool explicitDocCodePage = false;
    int defaultFontId = -1;
    std::unordered_map<int, unsigned> fontCodePages;
    std::vector<State> stack;
    stack.reserve(32);
    State cur;
    std::string pending; // ANSI/DBCS bytes waiting to be decoded together

    const auto activeCodePage = [&]() -> unsigned {
        if (cur.codePage != 0)
            return cur.codePage;
        if (!explicitDocCodePage && defaultFontId >= 0) {
            if (const auto it = fontCodePages.find(defaultFontId); it != fontCodePages.end())
                return it->second;
        }
        return docCodePage;
    };
    const auto flushPending = [&]() {
        if (pending.empty())
            return;
        if (!cur.skip && !out.full())
            out.put(decodeCodePage(pending, activeCodePage()));
        pending.clear();
    };

    bool groupJustOpened = false;
    unsigned skipAnsiChars = 0; // fallback chars right after \uN

    while (i < bytes.size() && !out.full()) {
        const char ch = bytes[i];
        if (ch == '{') {
            flushPending();
            skipAnsiChars = 0;
            if (stack.size() < kMaxDepth)
                stack.push_back(cur);
            groupJustOpened = true;
            ++i;
            continue;
        }
        if (ch == '}') {
            flushPending();
            skipAnsiChars = 0;
            groupJustOpened = false;
            if (!stack.empty()) {
                cur = stack.back();
                stack.pop_back();
            }
            ++i;
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            ++i;
            continue;
        }
        if (ch != '\\') {
            groupJustOpened = false;
            if (cur.inFontTbl && ch == ';') {
                cur.fontId = -1;
                ++i;
                continue;
            }
            if (skipAnsiChars > 0) {
                --skipAnsiChars;
                ++i;
                continue;
            }
            if (!cur.skip)
                pending.push_back(ch);
            ++i;
            continue;
        }

        // Backslash: control symbol or control word.
        ++i;
        if (i >= bytes.size())
            break;
        const char next = bytes[i];
        if (!isAlpha(next)) {
            ++i;
            if (next == '\'') {
                // \'hh: hex-encoded byte in the active code page.
                groupJustOpened = false;
                if (i + 1 < bytes.size()) {
                    const int hi = hexVal(bytes[i]);
                    const int lo = hexVal(bytes[i + 1]);
                    if (hi >= 0 && lo >= 0) {
                        i += 2;
                        if (skipAnsiChars > 0) {
                            --skipAnsiChars;
                        } else if (!cur.skip) {
                            pending.push_back(static_cast<char>((hi << 4) | lo));
                        }
                    }
                }
                continue;
            }
            flushPending();
            skipAnsiChars = 0;
            if (next == '*') {
                if (groupJustOpened)
                    cur.skip = true;
                groupJustOpened = false;
                continue;
            }
            groupJustOpened = false;
            if (cur.skip)
                continue;
            switch (next) {
            case '\\':
            case '{':
            case '}':
                out.put(static_cast<char32_t>(static_cast<unsigned char>(next)));
                break;
            case '~':
                out.space();
                break;
            case '_':
                out.put(char32_t {'-'});
                break;
            case '\r':
            case '\n':
                out.newline();
                break;
            case '-': // optional hyphen
            default:
                break;
            }
            continue;
        }

        // Control word: ASCII letters, optional signed integer parameter, optional single space delimiter.
        const std::size_t wordStart = i;
        while (i < bytes.size() && isAlpha(bytes[i]))
            ++i;
        std::string word;
        word.reserve(std::min<std::size_t>(i - wordStart, 32));
        for (std::size_t k = wordStart; k < i && word.size() < 32; ++k)
            word.push_back(lowerAscii(bytes[k]));

        bool hasParam = false;
        std::int64_t param = 0;
        if (i < bytes.size() && (bytes[i] == '-' || isDigit(bytes[i]))) {
            hasParam = true;
            const bool neg = bytes[i] == '-';
            if (neg)
                ++i;
            std::uint64_t mag = 0;
            while (i < bytes.size() && isDigit(bytes[i])) {
                if (mag < 1'000'000'000ull)
                    mag = mag * 10 + static_cast<std::uint64_t>(bytes[i] - '0');
                ++i;
            }
            param = neg ? -static_cast<std::int64_t>(mag) : static_cast<std::int64_t>(mag);
        }
        if (i < bytes.size() && bytes[i] == ' ')
            ++i;

        if (word == "bin") {
            flushPending();
            skipAnsiChars = 0;
            groupJustOpened = false;
            if (hasParam && param > 0) {
                const std::size_t skipBytes = static_cast<std::size_t>(
                    std::min<std::uint64_t>(static_cast<std::uint64_t>(param), bytes.size() - i));
                i += skipBytes;
            }
            continue;
        }

        const bool wasGroupStart = groupJustOpened;
        groupJustOpened = false;

        if (wasGroupStart && word == "fonttbl") {
            flushPending();
            cur.skip = true;
            cur.inFontTbl = true;
            cur.fontId = -1;
            continue;
        }
        if (wasGroupStart && isSkippedDestination(word)) {
            flushPending();
            cur.skip = true;
            continue;
        }

        if (cur.inFontTbl) {
            if (word == "f" && hasParam && param >= 0 && param <= 65535) {
                cur.fontId = static_cast<int>(param);
            } else if (word == "fcharset" && hasParam && cur.fontId >= 0) {
                if (const unsigned cp = charsetToCodePage(static_cast<int>(param)); cp != 0)
                    fontCodePages[cur.fontId] = cp;
            } else if (word == "cpg" && hasParam && param > 0 && cur.fontId >= 0) {
                fontCodePages[cur.fontId] = static_cast<unsigned>(param);
            }
            continue;
        }

        if (word == "ansicpg" && hasParam && param > 0) {
            flushPending();
            docCodePage = static_cast<unsigned>(param);
            explicitDocCodePage = true;
            continue;
        }
        if (word == "deff" && hasParam && param >= 0 && param <= 65535) {
            defaultFontId = static_cast<int>(param);
            continue;
        }
        if (word == "mac") {
            flushPending();
            docCodePage = 10000;
            continue;
        }
        if (word == "pc") {
            flushPending();
            docCodePage = 437;
            continue;
        }
        if (word == "pca") {
            flushPending();
            docCodePage = 850;
            continue;
        }
        if (word == "uc" && hasParam && param >= 0) {
            cur.uc = static_cast<unsigned>(std::min<std::int64_t>(param, 16));
            continue;
        }
        if (word == "f" && hasParam) {
            flushPending();
            if (const auto it = fontCodePages.find(static_cast<int>(param)); it != fontCodePages.end())
                cur.codePage = it->second;
            else
                cur.codePage = 0;
            continue;
        }

        if (cur.skip)
            continue;

        if (word == "u" && hasParam) {
            flushPending();
            const std::int64_t raw = param < 0 ? param + 65536 : param;
            if (raw >= 0 && raw <= 0xFFFF) {
                const char16_t u16 = static_cast<char16_t>(raw);
                out.put(std::u16string_view(&u16, 1));
            } else if (raw > 0xFFFF && raw <= 0x10FFFF) {
                out.put(static_cast<char32_t>(raw));
            }
            skipAnsiChars = cur.uc;
            continue;
        }

        flushPending();
        skipAnsiChars = 0;

        if (word == "par" || word == "line" || word == "page" || word == "sect" || word == "row")
            out.newline();
        else if (word == "tab" || word == "cell")
            out.tab();
        else if (word == "emdash")
            out.put(char32_t {0x2014});
        else if (word == "endash")
            out.put(char32_t {0x2013});
        else if (word == "lquote")
            out.put(char32_t {0x2018});
        else if (word == "rquote")
            out.put(char32_t {0x2019});
        else if (word == "ldblquote")
            out.put(char32_t {0x201C});
        else if (word == "rdblquote")
            out.put(char32_t {0x201D});
        else if (word == "bullet")
            out.put(char32_t {0x2022});
        else if (word == "enspace" || word == "emspace" || word == "qmspace")
            out.space();
    }

    flushPending();
    out.newline();
    return Status::Ok;
}

} // namespace ws::extract
