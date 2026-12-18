// MHTML / MIME HTML (Single File Web Page) saved under a document's name
// (commonly ".doc" or ".xls" exported by OA/ERP systems, FreeMarker templates,
// or Word/WPS "Save as Single File Web Page"). Splits multipart MIME bodies,
// decodes quoted-printable / base64 text parts and skips binary/style parts.

#include "Formats.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace ws::extract {

namespace {

constexpr int kMaxMultipartDepth = 8;
constexpr std::size_t kMaxParts = 512;

char lowerAscii(char c) noexcept
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string foldAscii(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (const char c : s)
        out.push_back(lowerAscii(c));
    return out;
}

std::string_view trim(std::string_view s) noexcept
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    return s;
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

struct Headers {
    std::string contentType;
    std::string transferEncoding;
    bool hasMimeVersion = false;
    std::size_t bodyOffset = 0;
};

// Parses RFC 822 / MIME headers up to the first blank line.
bool parseHeaders(std::string_view data, Headers& out)
{
    out = {};
    std::size_t pos = 0;
    if (data.starts_with("\xEF\xBB\xBF"))
        pos = 3;
    std::string curName;
    std::string curValue;
    bool anyHeader = false;

    const auto commit = [&]() {
        if (curName.empty())
            return;
        if (curName == "mime-version")
            out.hasMimeVersion = true;
        else if (curName == "content-type")
            out.contentType = std::string(trim(curValue));
        else if (curName == "content-transfer-encoding")
            out.transferEncoding = foldAscii(trim(curValue));
        curName.clear();
        curValue.clear();
    };

    while (pos < data.size()) {
        const std::size_t nl = data.find('\n', pos);
        const std::size_t lineEnd = nl == std::string_view::npos ? data.size() : nl;
        std::string_view line = data.substr(pos, lineEnd - pos);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        pos = nl == std::string_view::npos ? data.size() : nl + 1;

        if (line.empty()) {
            commit();
            out.bodyOffset = pos;
            return anyHeader;
        }
        if ((line.front() == ' ' || line.front() == '\t') && !curName.empty()) {
            curValue.push_back(' ');
            curValue.append(trim(line));
            continue;
        }
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            if (nl == std::string_view::npos && anyHeader)
                break; // probe buffer ended mid-header
            return false;
        }
        for (std::size_t k = 0; k < colon; ++k) {
            const auto c = static_cast<unsigned char>(line[k]);
            if (c <= 0x20 || c >= 0x7F)
                return false;
        }
        commit();
        curName = foldAscii(line.substr(0, colon));
        curValue = std::string(trim(line.substr(colon + 1)));
        anyHeader = true;
    }
    commit();
    out.bodyOffset = pos;
    return anyHeader;
}

std::string mediaTypeOf(std::string_view contentType)
{
    const std::size_t semi = contentType.find(';');
    return foldAscii(trim(semi == std::string_view::npos ? contentType : contentType.substr(0, semi)));
}

// Extracts a parameter like boundary="..." or charset=... from a Content-Type header.
std::string headerParam(std::string_view contentType, std::string_view keyLower)
{
    std::size_t pos = contentType.find(';');
    while (pos != std::string_view::npos) {
        ++pos;
        while (pos < contentType.size() && (contentType[pos] == ' ' || contentType[pos] == '\t'))
            ++pos;
        const std::size_t eq = contentType.find('=', pos);
        if (eq == std::string_view::npos)
            break;
        const std::string name = foldAscii(trim(contentType.substr(pos, eq - pos)));
        std::size_t valStart = eq + 1;
        while (valStart < contentType.size() && (contentType[valStart] == ' ' || contentType[valStart] == '\t'))
            ++valStart;
        std::string value;
        if (valStart < contentType.size() && (contentType[valStart] == '"' || contentType[valStart] == '\'')) {
            const char quote = contentType[valStart++];
            const std::size_t valEnd = contentType.find(quote, valStart);
            if (valEnd == std::string_view::npos) {
                value = std::string(contentType.substr(valStart));
                pos = std::string_view::npos;
            } else {
                value = std::string(contentType.substr(valStart, valEnd - valStart));
                pos = contentType.find(';', valEnd + 1);
            }
        } else {
            const std::size_t nextSemi = contentType.find(';', valStart);
            const std::size_t valEnd = nextSemi == std::string_view::npos ? contentType.size() : nextSemi;
            value = std::string(trim(contentType.substr(valStart, valEnd - valStart)));
            pos = nextSemi;
        }
        if (name == keyLower)
            return value;
    }
    return {};
}

unsigned charsetCodePage(std::string_view contentType, unsigned fallback) noexcept
{
    const std::string cs = foldAscii(headerParam(contentType, "charset"));
    if (cs.empty())
        return fallback;
    if (cs == "utf-8" || cs == "utf8")
        return 65001;
    if (cs == "gb2312" || cs == "gbk" || cs == "x-gbk")
        return 936;
    if (cs == "gb18030")
        return 54936;
    if (cs == "big5")
        return 950;
    if (cs == "shift_jis" || cs == "sjis" || cs == "shift-jis")
        return 932;
    if (cs == "euc-kr" || cs == "ks_c_5601-1987")
        return 949;
    if (cs == "windows-1252" || cs == "iso-8859-1" || cs == "us-ascii" || cs == "ascii")
        return 1252;
    if (cs == "windows-1251" || cs == "koi8-r")
        return cs == "koi8-r" ? 20866u : 1251u;
    return fallback;
}

std::string decodeQuotedPrintable(std::string_view in)
{
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size();) {
        if (in[i] == '=') {
            // Soft line break: "=" followed by optional spaces/tabs then CRLF or LF.
            std::size_t j = i + 1;
            while (j < in.size() && (in[j] == ' ' || in[j] == '\t'))
                ++j;
            if (j < in.size() && in[j] == '\r') {
                ++j;
                if (j < in.size() && in[j] == '\n')
                    ++j;
                i = j;
                continue;
            }
            if (j < in.size() && in[j] == '\n') {
                i = j + 1;
                continue;
            }
            if (i + 2 < in.size()) {
                const int hi = hexVal(in[i + 1]);
                const int lo = hexVal(in[i + 2]);
                if (hi >= 0 && lo >= 0) {
                    out.push_back(static_cast<char>((hi << 4) | lo));
                    i += 3;
                    continue;
                }
            }
        }
        out.push_back(in[i++]);
    }
    return out;
}

std::string decodeBase64(std::string_view in)
{
    static constexpr std::array<std::int8_t, 256> kTable = [] {
        std::array<std::int8_t, 256> t {};
        t.fill(-1);
        for (int c = 'A'; c <= 'Z'; ++c) t[static_cast<std::size_t>(c)] = static_cast<std::int8_t>(c - 'A');
        for (int c = 'a'; c <= 'z'; ++c) t[static_cast<std::size_t>(c)] = static_cast<std::int8_t>(c - 'a' + 26);
        for (int c = '0'; c <= '9'; ++c) t[static_cast<std::size_t>(c)] = static_cast<std::int8_t>(c - '0' + 52);
        t['+'] = 62;
        t['/'] = 63;
        return t;
    }();
    std::string out;
    out.reserve(in.size() * 3 / 4);
    std::uint32_t acc = 0;
    int bits = 0;
    for (const char ch : in) {
        if (ch == '=')
            break;
        const std::int8_t v = kTable[static_cast<unsigned char>(ch)];
        if (v < 0)
            continue;
        acc = (acc << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

std::string decodeBody(std::string_view body, std::string_view encoding)
{
    if (encoding == "quoted-printable")
        return decodeQuotedPrintable(body);
    if (encoding == "base64")
        return decodeBase64(body);
    return std::string(body);
}

bool isMarkupMedia(std::string_view media) noexcept
{
    return media == "text/html" || media == "text/xml" || media == "application/xml" || media == "application/xhtml+xml";
}

bool isPlainMedia(std::string_view media) noexcept
{
    return media == "text/plain";
}

// Calls `onPart(partBytes)` for each part delimited by `--<boundary>`.
template <typename F>
void forEachPart(std::string_view body, std::string_view boundary, F&& onPart)
{
    if (boundary.empty())
        return;
    const std::string delim = "--" + std::string(boundary);
    std::size_t pos = body.find(delim);
    std::size_t count = 0;
    while (pos != std::string_view::npos && count < kMaxParts) {
        pos += delim.size();
        if (pos + 1 < body.size() && body[pos] == '-' && body[pos + 1] == '-')
            break; // closing boundary
        // Skip optional whitespace and end-of-line after boundary.
        while (pos < body.size() && (body[pos] == ' ' || body[pos] == '\t'))
            ++pos;
        if (pos < body.size() && body[pos] == '\r')
            ++pos;
        if (pos < body.size() && body[pos] == '\n')
            ++pos;

        const std::size_t next = body.find(delim, pos);
        std::size_t partEnd = next == std::string_view::npos ? body.size() : next;
        // Strip the CRLF/LF immediately preceding the next boundary.
        if (partEnd > pos && body[partEnd - 1] == '\n') {
            --partEnd;
            if (partEnd > pos && body[partEnd - 1] == '\r')
                --partEnd;
        }
        onPart(body.substr(pos, partEnd - pos));
        ++count;
        pos = next;
    }
}

bool extractEntity(std::string_view data, Writer& out, unsigned defaultCodePage, int depth)
{
    if (depth > kMaxMultipartDepth || out.full())
        return false;
    Headers hdr;
    if (!parseHeaders(data, hdr))
        return false;
    const std::string media = mediaTypeOf(hdr.contentType);
    const std::string_view body = data.substr(hdr.bodyOffset);
    if (media.starts_with("multipart/")) {
        const std::string boundary = headerParam(hdr.contentType, "boundary");
        if (boundary.empty())
            return false;
        bool any = false;
        forEachPart(body, boundary, [&](std::string_view part) {
            if (!out.full() && extractEntity(part, out, defaultCodePage, depth + 1))
                any = true;
        });
        return any;
    }
    if (isMarkupMedia(media)) {
        const std::string decoded = decodeBody(body, hdr.transferEncoding);
        const unsigned cp = charsetCodePage(hdr.contentType, defaultCodePage);
        extractMarkup(decoded, out, cp);
        return true;
    }
    if (isPlainMedia(media)) {
        const std::string decoded = decodeBody(body, hdr.transferEncoding);
        const unsigned cp = charsetCodePage(hdr.contentType, defaultCodePage);
        extractPlain(decoded, out, cp);
        return true;
    }
    return false;
}

Status extractEntityTable(std::string_view data, unsigned defaultCodePage, const Options& options,
    tableproto::Workbook& out, int depth)
{
    if (depth > kMaxMultipartDepth)
        return Status::Unsupported;
    Headers hdr;
    if (!parseHeaders(data, hdr))
        return Status::Unsupported;
    const std::string media = mediaTypeOf(hdr.contentType);
    const std::string_view body = data.substr(hdr.bodyOffset);
    if (media.starts_with("multipart/")) {
        const std::string boundary = headerParam(hdr.contentType, "boundary");
        if (boundary.empty())
            return Status::Unsupported;
        Status result = Status::Unsupported;
        forEachPart(body, boundary, [&](std::string_view part) {
            if (result == Status::Ok)
                return;
            if (extractEntityTable(part, defaultCodePage, options, out, depth + 1) == Status::Ok)
                result = Status::Ok;
        });
        return result;
    }
    if (isMarkupMedia(media)) {
        const std::string decoded = decodeBody(body, hdr.transferEncoding);
        const unsigned cp = charsetCodePage(hdr.contentType, defaultCodePage);
        return extractMarkupTable(decoded, cp, options, out);
    }
    return Status::Unsupported;
}

} // namespace

bool looksLikeMhtml(std::string_view head)
{
    Headers hdr;
    if (!parseHeaders(head, hdr))
        return false;
    const std::string media = mediaTypeOf(hdr.contentType);
    if (media.starts_with("multipart/"))
        return !headerParam(hdr.contentType, "boundary").empty();
    return isMarkupMedia(media)
        && (hdr.hasMimeVersion || hdr.transferEncoding == "quoted-printable" || hdr.transferEncoding == "base64");
}

Status extractMhtml(std::string_view bytes, Writer& out, unsigned defaultCodePage)
{
    return extractEntity(bytes, out, defaultCodePage, 0) ? Status::Ok : Status::Broken;
}

Status extractMhtmlTable(std::string_view bytes, unsigned defaultCodePage, const Options& options,
    tableproto::Workbook& out)
{
    return extractEntityTable(bytes, defaultCodePage, options, out, 0);
}

} // namespace ws::extract
