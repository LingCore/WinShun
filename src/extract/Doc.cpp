// Word 97–2003 and Word 6.0/95 (.doc, and WPS's .wps saved in it), by [MS-DOC]:
// in Word 97–2003 the text is in the WordDocument stream, in pieces listed by
// the piece table (the Clx in the table stream). A piece is either UTF-16 or
// "compressed": one byte per character in code page 1252. Word 6.0/95 stores
// text in the document's code page directly (or via a Clx in WordDocument).

#include "Cfb.h"
#include "Formats.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace ws::extract {

namespace {

constexpr std::size_t kMaxStream = 512u << 20;

std::uint32_t u32At(const std::string& s, std::size_t at)
{
    std::uint32_t v = 0;
    if (at + 4 <= s.size())
        std::memcpy(&v, s.data() + at, 4);
    return v;
}

std::uint16_t u16At(const std::string& s, std::size_t at)
{
    std::uint16_t v = 0;
    if (at + 2 <= s.size())
        std::memcpy(&v, s.data() + at, 2);
    return v;
}

// Code page 1252's 0x80–0x9F (the rest of the byte range is Latin-1).
constexpr char16_t kCp1252High[32] = {0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030,
    0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};

// Word's special characters, and fields: { code \x14 result } where only the
// result shows (the code is like "HYPERLINK http://..." or "PAGE").
class WordChars {
public:
    explicit WordChars(Writer& out)
        : m_out(out)
    {
    }

    void put(char16_t c)
    {
        switch (c) {
        case 0x13: // field begin
            m_fields.push_back(true); // in its code
            return;
        case 0x14: // field separator: the result follows
            if (!m_fields.empty())
                m_fields.back() = false;
            return;
        case 0x15: // field end
            if (!m_fields.empty())
                m_fields.pop_back();
            return;
        default:
            break;
        }
        if (inCode())
            return;
        switch (c) {
        case 0x0D: // paragraph end
        case 0x0C: // page or section break
            m_out.newline();
            break;
        case 0x0B: // line break
            m_out.space();
            break;
        case 0x07: // end of a table cell, or of a row
            m_out.tab();
            break;
        case 0x09:
            m_out.tab();
            break;
        case 0x1E: // non-breaking hyphen
            m_out.put(char32_t {'-'});
            break;
        case 0x1F: // optional hyphen
        case 0x01: // picture
        case 0x02: // footnote mark
        case 0x03: // footnote separator
        case 0x04: // footnote continuation
        case 0x05: // comment mark
        case 0x08: // drawn object
            break;
        default:
            m_out.put(std::u16string_view(&c, 1));
            break;
        }
    }

    void resetStory()
    {
        m_fields.clear();
        m_out.newline();
    }

private:
    bool inCode() const
    {
        for (const bool code : m_fields) {
            if (code)
                return true;
        }
        return false;
    }

    Writer& m_out;
    std::vector<bool> m_fields; // open fields, innermost last: still in the code?
};

unsigned codePageForLid(std::uint16_t lid, unsigned fallback) noexcept
{
    switch (lid & 0x03FFu) {
    case 0x04: // Chinese
        return (lid == 0x0404 || lid == 0x0C04 || lid == 0x1404) ? 950u : 936u;
    case 0x11: return 932u; // Japanese
    case 0x12: return 949u; // Korean
    case 0x19: return 1251u; // Russian
    case 0x1E: return 874u; // Thai
    case 0x08: return 1253u; // Greek
    case 0x1F: return 1254u; // Turkish
    case 0x0D: return 1255u; // Hebrew
    case 0x01: return 1256u; // Arabic
    case 0x2A: return 1258u; // Vietnamese
    case 0x09: case 0x07: case 0x0C: case 0x0A: case 0x10: case 0x16: case 0x13:
        return 1252u; // Western European
    default:
        return fallback != 0 ? fallback : 1252u;
    }
}

Status extractDoc95(const std::string& word, Writer& out, unsigned fallbackCodePage)
{
    const std::uint16_t flags = u16At(word, 0x0A);
    if (flags & 0x0100)
        return Status::Encrypted;
    const unsigned cp = codePageForLid(u16At(word, 0x06), fallbackCodePage);
    WordChars text(out);
    const auto emitBytes = [&](std::size_t offset, std::size_t count) {
        if (offset >= word.size() || count == 0)
            return;
        const std::size_t avail = std::min<std::size_t>(count, word.size() - offset);
        const std::u16string decoded = decodeCodePage(std::string_view(word).substr(offset, avail), cp);
        for (const char16_t c : decoded) {
            if (out.full())
                break;
            text.put(c);
        }
    };
    if ((flags & 0x0004) == 0) {
        // Non-complex Word 6.0 / 95: contiguous text in [fcMin, fcMac).
        const std::uint32_t fcMin = u32At(word, 0x18);
        const std::uint32_t fcMac = u32At(word, 0x1C);
        if (fcMac <= fcMin || fcMin >= word.size())
            return Status::Broken;
        emitBytes(fcMin, fcMac - fcMin);
        out.newline();
        return Status::Ok;
    }
    // Complex Word 6.0 / 95: Clx lives inside WordDocument at 0x160 / 0x164.
    const std::uint32_t fcClx = u32At(word, 0x160);
    const std::uint32_t lcbClx = u32At(word, 0x164);
    if (std::uint64_t {fcClx} + lcbClx > word.size() || lcbClx == 0)
        return Status::Broken;
    std::size_t at = fcClx;
    const std::size_t end = std::size_t {fcClx} + lcbClx;
    std::size_t plcAt = 0;
    std::uint32_t plcBytes = 0;
    while (at < end) {
        const auto kind = static_cast<unsigned char>(word[at]);
        if (kind == 0x01) {
            at += 3 + u16At(word, at + 1);
        } else if (kind == 0x02) {
            plcBytes = u32At(word, at + 1);
            plcAt = at + 5;
            break;
        } else {
            return Status::Broken;
        }
    }
    if (plcAt == 0 || plcAt + plcBytes > end || plcBytes < 4 + 12)
        return Status::Broken;
    const std::size_t pieces = (plcBytes - 4) / 12;
    for (std::size_t i = 0; i < pieces && !out.full(); ++i) {
        const std::uint32_t cpStart = u32At(word, plcAt + 4 * i);
        const std::uint32_t cpEnd = u32At(word, plcAt + 4 * (i + 1));
        if (cpEnd <= cpStart)
            continue;
        const std::size_t pcd = plcAt + 4 * (pieces + 1) + 8 * i;
        const std::uint32_t fc = u32At(word, pcd + 2);
        emitBytes(fc, cpEnd - cpStart);
    }
    out.newline();
    return Status::Ok;
}

} // namespace

Status extractDoc(Cfb& cfb, Writer& out, unsigned codePage)
{
    std::string word;
    if (!cfb.read(u"WordDocument", word, kMaxStream) || word.size() < 0x180)
        return Status::Broken;
    const std::uint16_t ident = u16At(word, 0);
    const std::uint16_t nFib = u16At(word, 2);
    if (ident == 0xA5DC || (ident == 0xA5EC && nFib < 0x00C1))
        return extractDoc95(word, out, codePage);
    if (ident != 0xA5EC || word.size() < 0x200)
        return Status::Broken;
    const std::uint16_t flags = u16At(word, 0x0A);
    if (flags & 0x0100)
        return Status::Encrypted; // fEncrypted
    // The FIB: a fixed base, then counted arrays of 16-bit and 32-bit values,
    // then fc/lcb pairs.
    const std::uint16_t csw = u16At(word, 0x20);
    const std::size_t lwAt = 0x22 + std::size_t {csw} * 2;
    if (lwAt + 2 > word.size())
        return Status::Broken;
    const std::uint16_t cslw = u16At(word, lwAt);
    const std::size_t fcLcbAt = lwAt + 2 + std::size_t {cslw} * 4;
    if (fcLcbAt + 2 > word.size())
        return Status::Broken;
    const std::uint16_t fcLcbCount = u16At(word, fcLcbAt);
    if (csw != 14 || cslw < 22 || fcLcbCount <= 33)
        return Status::Unsupported;
    const std::size_t blob = fcLcbAt + 2;
    if (blob + 34 * 8 > word.size())
        return Status::Broken;
    const std::uint32_t fcClx = u32At(word, blob + 33 * 8);
    const std::uint32_t lcbClx = u32At(word, blob + 33 * 8 + 4);

    // Story boundaries from FibRgLw (ccpText, ccpFtn, ccpHdd, ...): resetting
    // open field state at each boundary keeps a broken 0x13 in one story from
    // swallowing the stories that follow.
    std::vector<std::uint64_t> storyEnds;
    std::uint64_t storySum = 0;
    for (int s = 3; s <= 10; ++s) {
        const std::uint32_t ccp = u32At(word, lwAt + 2 + static_cast<std::size_t>(s) * 4);
        if (ccp > 0) {
            storySum += ccp;
            storyEnds.push_back(storySum);
        }
    }

    const std::u16string_view primaryTable = (flags & 0x0200) ? u"1Table" : u"0Table";
    const std::u16string_view fallbackTable = (flags & 0x0200) ? u"0Table" : u"1Table";
    std::string table;
    if (!cfb.read(primaryTable, table, kMaxStream) && !cfb.read(fallbackTable, table, kMaxStream))
        return Status::Broken;
    if (std::uint64_t {fcClx} + lcbClx > table.size() || lcbClx == 0)
        return Status::Broken;

    // The Clx: property runs (skipped), then the piece table.
    std::size_t at = fcClx;
    const std::size_t end = std::size_t {fcClx} + lcbClx;
    std::size_t plcAt = 0;
    std::uint32_t plcBytes = 0;
    while (at < end) {
        const auto kind = static_cast<unsigned char>(table[at]);
        if (kind == 0x01) {
            at += 3 + u16At(table, at + 1);
        } else if (kind == 0x02) {
            plcBytes = u32At(table, at + 1);
            plcAt = at + 5;
            break;
        } else {
            return Status::Broken;
        }
    }
    if (plcAt == 0 || plcAt + plcBytes > end || plcBytes < 4 + 12)
        return Status::Broken;

    // PlcPcd: n + 1 character positions, then n piece descriptors of 8 bytes.
    const std::size_t pieces = (plcBytes - 4) / 12;
    WordChars text(out);
    std::size_t nextStory = 0;
    const auto checkStory = [&](std::uint64_t cp) {
        while (nextStory < storyEnds.size() && cp >= storyEnds[nextStory]) {
            text.resetStory();
            ++nextStory;
        }
    };
    for (std::size_t i = 0; i < pieces && !out.full(); ++i) {
        const std::uint32_t cpStart = u32At(table, plcAt + 4 * i);
        const std::uint32_t cpEnd = u32At(table, plcAt + 4 * (i + 1));
        if (cpEnd <= cpStart)
            continue;
        const std::size_t pcd = plcAt + 4 * (pieces + 1) + 8 * i;
        const std::uint32_t fc = u32At(table, pcd + 2);
        const bool compressed = (fc & 0x40000000) != 0;
        const std::uint64_t offset = compressed ? (fc & 0x3FFFFFFF) / 2 : (fc & 0x3FFFFFFF);
        const std::uint64_t count = cpEnd - cpStart;
        const std::uint64_t bytes = compressed ? count : count * 2;
        if (offset >= word.size())
            continue;
        const std::uint64_t available = std::min<std::uint64_t>(bytes, word.size() - offset);
        const char* p = word.data() + offset;
        std::uint64_t cp = cpStart;
        if (compressed) {
            for (std::uint64_t k = 0; k < available && !out.full(); ++k, ++cp) {
                checkStory(cp);
                const auto b = static_cast<unsigned char>(p[k]);
                text.put(b >= 0x80 && b < 0xA0 ? kCp1252High[b - 0x80] : static_cast<char16_t>(b));
            }
        } else {
            for (std::uint64_t k = 0; k + 1 < available && !out.full(); k += 2, ++cp) {
                checkStory(cp);
                char16_t c;
                std::memcpy(&c, p + k, 2);
                text.put(c);
            }
        }
    }
    out.newline();
    return Status::Ok;
}

} // namespace ws::extract
