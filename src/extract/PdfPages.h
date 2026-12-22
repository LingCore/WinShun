#pragma once

#include "Protocol.h"
#include "Source.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ws::extract {

using extractproto::Status;

// A PDF kept open while its pages are looked at (the preview, GitHub #813):
// the size of each, and any part of one drawn at any scale into memory the
// caller has. The words searched for are marked on the pages, as they are in
// a text file's lines. Untrusted parser on untrusted input: the app calls it
// only in WinShunExtract.exe (DocExtractor::openPages).
class PdfPages {
public:
    // `source` has to outlive it. Null, and `status` says why, when it cannot be opened.
    static std::unique_ptr<PdfPages> open(Source& source, std::vector<std::u16string> words, Status& status);
    ~PdfPages();

    // In points, as each page is turned; at most kMaxPages of them.
    const std::vector<extractproto::PageSize>& sizes() const;
    // `bgra`: part.partWidth * part.partHeight * 4 bytes, opaque, top row
    // first. False: there is no such page, or it cannot be read.
    bool draw(const extractproto::PagePart& part, unsigned char* bgra);
    // The first of the words from page `from` on, for `budget` at the most:
    // where it is, or the page to go on from.
    extractproto::Match find(std::uint32_t from, std::chrono::milliseconds budget);

private:
    struct Private;
    explicit PdfPages(std::unique_ptr<Private> p);
    std::unique_ptr<Private> d;
};

} // namespace ws::extract
