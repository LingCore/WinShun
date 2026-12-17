#pragma once

// What WinShunExtract.exe answers to a request for a spreadsheet's cells in
// their real columns (Protocol.h, kTableMagic: the content pane's table
// preview). Only non-empty cells are sent (sparse rows); each cell keeps its
// 0-based sheet column index (0 = A, 26 = AA) and each row its 1-based sheet
// row number. The reader is sandboxed, so parse() checks every count and length
// before allocating or copying. Qt-free; both the app and extractor include it.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ws::tableproto {

inline constexpr std::uint32_t kMagic = 0x31425457; // "WTB1"
inline constexpr std::uint32_t kMaxSheets = 256;
inline constexpr std::uint32_t kMaxRows = 100'000;
inline constexpr std::uint32_t kMaxCells = 1'000'000;
inline constexpr std::uint16_t kMaxCol = 16'383; // Excel's XFD (0-based)
inline constexpr std::size_t kMaxTextBytes = std::size_t {24} << 20;
inline constexpr std::uint64_t kMaxPayload = std::uint64_t {48} << 20;

inline constexpr std::uint32_t kTruncated = 1;

struct Cell {
    std::uint16_t col = 0; // 0-based sheet column
    std::string text; // UTF-8, single-line
};

struct Row {
    std::uint32_t number = 0; // 1-based sheet row number
    std::vector<Cell> cells; // ascending col
};

struct Sheet {
    std::string name; // UTF-8
    std::uint16_t maxCol = 0; // 1 + largest col in this sheet (0 when empty)
    std::vector<Row> rows; // ascending number
};

struct Workbook {
    std::vector<Sheet> sheets;
    bool truncated = false;
};

struct Header {
    std::uint32_t magic = kMagic;
    std::uint32_t sheets = 0;
    std::uint32_t flags = 0; // kTruncated
    std::uint32_t reserved = 0;
};

struct SheetHeader {
    std::uint32_t nameBytes = 0;
    std::uint32_t rows = 0;
    std::uint16_t maxCol = 0;
    std::uint16_t reserved = 0;
};

struct RowHeader {
    std::uint32_t number = 0;
    std::uint32_t cells = 0;
};

struct CellHeader {
    std::uint16_t col = 0;
    std::uint16_t reserved = 0;
    std::uint32_t textBytes = 0;
};

static_assert(sizeof(Header) == 16);
static_assert(sizeof(SheetHeader) == 12);
static_assert(sizeof(RowHeader) == 8);
static_assert(sizeof(CellHeader) == 8);

inline std::string serialize(const Workbook& workbook)
{
    std::string out;
    const auto appendPod = [&](const auto& value) {
        out.append(reinterpret_cast<const char*>(&value), sizeof value);
    };
    const std::uint32_t sheetCount = static_cast<std::uint32_t>(std::min<std::size_t>(workbook.sheets.size(), kMaxSheets));
    Header header;
    header.sheets = sheetCount;
    header.flags = workbook.truncated ? kTruncated : 0;
    appendPod(header);
    for (std::uint32_t s = 0; s < sheetCount; ++s) {
        const Sheet& sheet = workbook.sheets[s];
        SheetHeader sh;
        sh.nameBytes = static_cast<std::uint32_t>(sheet.name.size());
        sh.rows = static_cast<std::uint32_t>(sheet.rows.size());
        sh.maxCol = sheet.maxCol;
        appendPod(sh);
        out.append(sheet.name);
        for (const Row& row : sheet.rows) {
            RowHeader rh;
            rh.number = row.number;
            rh.cells = static_cast<std::uint32_t>(row.cells.size());
            appendPod(rh);
            for (const Cell& cell : row.cells) {
                CellHeader ch;
                ch.col = cell.col;
                ch.textBytes = static_cast<std::uint32_t>(cell.text.size());
                appendPod(ch);
                out.append(cell.text);
            }
        }
    }
    return out;
}

inline std::optional<Workbook> parse(std::string_view payload)
{
    const auto takePod = [&](auto& value) {
        if (payload.size() < sizeof value)
            return false;
        std::memcpy(&value, payload.data(), sizeof value);
        payload.remove_prefix(sizeof value);
        return true;
    };
    Header header;
    if (!takePod(header) || header.magic != kMagic || header.sheets > kMaxSheets
        || (header.flags & ~kTruncated) != 0 || header.reserved != 0)
        return std::nullopt;
    Workbook wb;
    wb.truncated = (header.flags & kTruncated) != 0;
    wb.sheets.reserve(header.sheets);
    std::uint64_t totalRows = 0;
    std::uint64_t totalCells = 0;
    std::uint64_t totalText = 0;
    for (std::uint32_t s = 0; s < header.sheets; ++s) {
        SheetHeader sh;
        if (!takePod(sh) || sh.reserved != 0 || sh.maxCol > kMaxCol + 1 || sh.nameBytes > payload.size())
            return std::nullopt;
        totalText += sh.nameBytes;
        totalRows += sh.rows;
        if (totalText > kMaxTextBytes || totalRows > kMaxRows)
            return std::nullopt;
        Sheet& sheet = wb.sheets.emplace_back();
        sheet.name.assign(payload.substr(0, sh.nameBytes));
        payload.remove_prefix(sh.nameBytes);
        sheet.maxCol = sh.maxCol;
        sheet.rows.reserve(sh.rows);
        for (std::uint32_t r = 0; r < sh.rows; ++r) {
            RowHeader rh;
            if (!takePod(rh))
                return std::nullopt;
            totalCells += rh.cells;
            if (totalCells > kMaxCells)
                return std::nullopt;
            Row& row = sheet.rows.emplace_back();
            row.number = rh.number;
            row.cells.reserve(rh.cells);
            for (std::uint32_t c = 0; c < rh.cells; ++c) {
                CellHeader ch;
                if (!takePod(ch) || ch.reserved != 0 || ch.col > kMaxCol || ch.textBytes > payload.size())
                    return std::nullopt;
                totalText += ch.textBytes;
                if (totalText > kMaxTextBytes)
                    return std::nullopt;
                Cell& cell = row.cells.emplace_back();
                cell.col = ch.col;
                cell.text.assign(payload.substr(0, ch.textBytes));
                payload.remove_prefix(ch.textBytes);
                if (cell.col + 1 > sheet.maxCol)
                    sheet.maxCol = static_cast<std::uint16_t>(cell.col + 1);
            }
        }
    }
    if (!payload.empty())
        return std::nullopt;
    return wb;
}

} // namespace ws::tableproto
