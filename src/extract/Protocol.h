#pragma once

// How the app talks to WinShunExtract.exe, the process that reads documents
// (see DocExtractor in src/core). Over a pipe: once started, the extractor
// says it is Ready; then one request at a time, the app sends a Request with
// a read-only handle to the file already duplicated into the extractor, and
// the extractor answers with a ResponseHeader followed by `payloadBytes` of
// doctext::serialize() output. A request with kRenderMagic asks for the file
// as a picture instead (Render.h, the preview of .ai and .psd): `maxText` is
// then the most pixels on its longer side, and the payload a PictureHeader
// followed by width * height * 4 bytes (BGRA, opaque, top row first). A request
// with kListMagic asks for the members of an archive (the preview of a zip, 7z,
// rar...): `maxText` is then the time it may take, in milliseconds, and the
// payload an ArchiveProtocol.h list; the status says what became of it (Ok:
// listed, though perhaps not all; Encrypted: its names need a password;
// Unsupported: not an archive it reads; Broken: damaged from its start). A
// request with kMemberMagic asks for one member of an archive, its bytes as
// they unpack (the preview of a picture in it): the Request is followed by a
// MemberPath and that many bytes of the member's path as the list gave it;
// `maxText` is its index in the list. Ok: the payload is its bytes, at most
// kMaxMemberBytes; Encrypted: it needs a password; Unsupported: it is larger;
// Broken: not there any more, damaged, or it took too long. kPreviewPngMagic
// has the same MemberPath but no index: look up a small preview in the ZIP
// directory directly, without listing or unpacking the drawing. A request with
// kTableMagic asks for a spreadsheet's sparse cells in their real
// columns (TableProtocol.h, for the content pane's table preview): `maxText` is
// the text-byte cap. A request with kPagesMagic opens a PDF to look at its pages
// (PdfPages.h, the preview of a .pdf): the Request is followed by a WordsHeader
// and that many bytes of UTF-16, the words to mark on them, each ended by a
// zero. Ok: the payload is a PageSize for each page, and the PDF stays open in
// this process, for requests with kDrawMagic and kFindMagic, until the next
// kPagesMagic or the end. kDrawMagic draws part of a page: `file` is then a
// section (memory the two processes share, writable) of `fileSize` bytes that
// takes the pixels, so that megabytes a page go through no pipe, and a
// PagePart follows; no payload. kFindMagic looks for the words from page
// `maxText` on, for `codePage` milliseconds at the most: the payload is a
// Match. Qt-free.

#include <cstdint>

namespace ws::extractproto {

inline constexpr std::uint32_t kRequestMagic = 0x51525857; // "WXRQ"
inline constexpr std::uint32_t kResponseMagic = 0x53525857; // "WXRS"
inline constexpr std::uint32_t kReadyMagic = 0x59525857; // "WXRY"
inline constexpr std::uint32_t kRenderMagic = 0x50525857; // "WXRP": a Request for a picture
inline constexpr std::uint32_t kListMagic = 0x534C5857; // "WXLS": a Request for the members of an archive
inline constexpr std::uint32_t kTableMagic = 0x42545857; // "WXTB": a Request for structured spreadsheet cells
inline constexpr std::uint32_t kMemberMagic = 0x424D5857; // "WXMB": a Request for one member of an archive
inline constexpr std::uint32_t kPreviewPngMagic = 0x4E505857; // "WXPN": embedded preview by name
inline constexpr std::uint64_t kMaxPreviewPngBytes = std::uint64_t {4} << 20;
// As kPagesMagic, with MemberPath + UTF-8 path after the words. maxText is the
// listing index, so duplicate names cannot silently open a different entry.
inline constexpr std::uint32_t kMemberPagesMagic = 0x504D5857; // "WXMP"
inline constexpr std::uint32_t kPagesMagic = 0x47505857; // "WXPG": a Request that opens a PDF for its pages
inline constexpr std::uint32_t kDrawMagic = 0x52445857; // "WXDR": a Request for part of a page of it
inline constexpr std::uint32_t kFindMagic = 0x44465857; // "WXFD": a Request for the first of the words in it
inline constexpr std::uint32_t kMaxPages = 100'000; // the rest of a PDF with more is not shown
inline constexpr std::uint32_t kMaxWords = 64 * 1024; // bytes
inline constexpr std::uint32_t kMaxMemberPath = 64 * 1024; // bytes of UTF-8
inline constexpr std::uint64_t kMaxMemberBytes = std::uint64_t {64} << 20;

struct MemberPath {
    std::uint32_t bytes = 0; // of the path that follows, at most kMaxMemberPath
};

enum class Status : std::uint8_t {
    Ok, // text found
    NoText, // read, nothing to find (a scanned PDF, an empty sheet)
    Encrypted, // needs a password
    Unsupported, // not a format it reads (Word 95, a private WPS format)
    Broken, // not what its type says, or damaged
    Failed, // (the app's verdict) the extractor crashed, ran out of time or memory
};

struct Ready {
    std::uint32_t magic = kReadyMagic;
    std::uint32_t flags = 0; // kPdf
    static constexpr std::uint32_t kPdf = 1; // PDFium loaded
};

struct Request {
    std::uint32_t magic = kRequestMagic;
    std::uint32_t codePage = 0; // of legacy text with no code page of its own (GBK on Chinese Windows)
    std::uint64_t file = 0; // HANDLE, valid in the extractor
    std::uint64_t fileSize = 0;
    std::uint64_t maxText = 0; // bytes of UTF-8
};

struct ResponseHeader {
    std::uint32_t magic = kResponseMagic;
    Status status = Status::Broken;
    std::uint8_t reserved[3] = {};
    std::uint64_t payloadBytes = 0;
};

struct PictureHeader {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t fullWidth = 0; // the page in points, or the picture as stored
    std::uint32_t fullHeight = 0;
};

struct WordsHeader {
    std::uint32_t bytes = 0; // that follow, at most kMaxWords
};

struct PageSize { // points, as the page is turned
    float width = 0;
    float height = 0;
};

// Part of page `page` (from 0) drawn width × height pixels as a whole.
struct PagePart {
    std::uint32_t page = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t left = 0;
    std::uint32_t top = 0;
    std::uint32_t partWidth = 0;
    std::uint32_t partHeight = 0;
};

struct Match {
    std::uint32_t page = 0; // found: the page it is on; else the page to go on from
    std::uint32_t found = 0;
    float y = 0; // how far down that page, 0..1
};

static_assert(sizeof(PageSize) == 8);
static_assert(sizeof(PagePart) == 28);
static_assert(sizeof(Match) == 12);
static_assert(sizeof(PictureHeader) == 16);
static_assert(sizeof(Ready) == 8);
static_assert(sizeof(Request) == 32);
static_assert(sizeof(ResponseHeader) == 16);

} // namespace ws::extractproto
