// WinShunExtract.exe: reads the text out of documents for WinShun's content
// index and content search. WinShun runs as administrator (it reads the
// MFT); document parsers are large and the documents untrusted, so they run
// here instead: started by WinShun (DocExtractor) with a restricted token at
// low integrity, in a job that caps its memory and lets it start nothing.
// It opens no files itself: each request comes with a handle to the file.
//
//   WinShunExtract.exe --pipe <handle>
//
// Requests and answers go over the pipe (Protocol.h), one at a time, until
// WinShun closes it. Besides text and pictures it lists what is inside an
// archive and takes one member out of it (ArchiveList.h), for the preview,
// and draws the pages of a PDF it keeps open (PdfPages.h).
//
//   WinShunExtract.exe --thumbnails <handle>
//
// Makes thumbnails by the handlers of the files' types instead (Thumbnails.h,
// ThumbnailProtocol.h), started by WinShun outside the sandbox.

#include "ArchiveList.h"
#include "DocText.h"
#include "Extract.h"
#include "PdfPages.h"
#include "Protocol.h"
#include "Render.h"
#include "TableProtocol.h"
#include "Zip.h"
#include "Thumbnails.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace {

bool readExact(HANDLE pipe, void* buffer, std::size_t n)
{
    auto* p = static_cast<char*>(buffer);
    while (n > 0) {
        DWORD got = 0;
        if (!::ReadFile(pipe, p, static_cast<DWORD>(std::min<std::size_t>(n, 1u << 20)), &got, nullptr) || got == 0)
            return false;
        p += got;
        n -= got;
    }
    return true;
}

bool writeExact(HANDLE pipe, const void* buffer, std::size_t n)
{
    const auto* p = static_cast<const char*>(buffer);
    while (n > 0) {
        DWORD put = 0;
        if (!::WriteFile(pipe, p, static_cast<DWORD>(std::min<std::size_t>(n, 1u << 20)), &put, nullptr) || put == 0)
            return false;
        p += put;
        n -= put;
    }
    return true;
}

// The PDF whose pages are looked at (kPagesMagic), and the file it is read from.
struct OpenPdf {
    OpenPdf(HANDLE handle, std::uint64_t size)
        : file(handle)
        , source(handle, size)
    {
    }
    ~OpenPdf()
    {
        pages.reset();
        ::CloseHandle(file);
    }
    HANDLE file;
    ws::extract::HandleSource source;
    // MemorySource refers to these bytes for as long as PDFium requests pages.
    std::string member;
    std::unique_ptr<ws::extract::MemorySource> memory;
    std::unique_ptr<ws::extract::PdfPages> pages;
};

// Part of a page into the section sent with the request.
ws::extractproto::Status drawPart(OpenPdf* pdf, const ws::extractproto::PagePart& part, HANDLE section, std::uint64_t bytes)
{
    using ws::extractproto::Status;
    const std::uint64_t needed = std::uint64_t {part.partWidth} * part.partHeight * 4;
    if (!pdf || needed == 0 || needed > bytes)
        return Status::Unsupported;
    void* const pixels = ::MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, static_cast<SIZE_T>(needed));
    if (!pixels)
        return Status::Unsupported;
    const bool drawn = pdf->pages->draw(part, static_cast<unsigned char*>(pixels));
    ::UnmapViewOfFile(pixels);
    return drawn ? Status::Ok : Status::Broken;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR commandLine, int)
{
    // A crash ends the process quietly: WinShun sees the pipe break.
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

    // Thumbnails by the handlers of their types (Thumbnails.h), with the
    // user's rights as WinShun has them, outside the sandbox: they keep what
    // they make in the user's thumbnail cache.
    if (const wchar_t* thumbnails = std::wcsstr(commandLine, L"--thumbnails "))
        return ws::thumbnails::serve(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(std::wcstoull(thumbnails + 13, nullptr, 16))));

    const wchar_t* arg = std::wcsstr(commandLine, L"--pipe ");
    if (!arg)
        return 2;
    const auto pipe = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(std::wcstoull(arg + 7, nullptr, 16)));

    ws::extractproto::Ready ready;
    if (ws::extract::loadPdfium())
        ready.flags |= ws::extractproto::Ready::kPdf;
    if (!writeExact(pipe, &ready, sizeof ready))
        return 0;

    std::unique_ptr<OpenPdf> pdf;
    for (;;) {
        ws::extractproto::Request request;
        if (!readExact(pipe, &request, sizeof request))
            return 0; // WinShun closed the pipe
        if (request.magic != ws::extractproto::kRequestMagic && request.magic != ws::extractproto::kRenderMagic
            && request.magic != ws::extractproto::kListMagic && request.magic != ws::extractproto::kTableMagic
            && request.magic != ws::extractproto::kMemberMagic && request.magic != ws::extractproto::kPreviewPngMagic
            && request.magic != ws::extractproto::kPagesMagic && request.magic != ws::extractproto::kMemberPagesMagic
            && request.magic != ws::extractproto::kDrawMagic && request.magic != ws::extractproto::kFindMagic)
            return 3;
        const auto file = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(request.file));
        const auto answer = [pipe](ws::extractproto::Status status, const void* payload, std::size_t bytes) {
            ws::extractproto::ResponseHeader header;
            header.status = status;
            header.payloadBytes = bytes;
            return writeExact(pipe, &header, sizeof header) && writeExact(pipe, payload, bytes);
        };
        if (request.magic == ws::extractproto::kPagesMagic || request.magic == ws::extractproto::kMemberPagesMagic) {
            pdf.reset();
            ws::extractproto::WordsHeader sent;
            if (!readExact(pipe, &sent, sizeof sent) || sent.bytes > ws::extractproto::kMaxWords || sent.bytes % 2 != 0)
                return 3;
            std::u16string text(sent.bytes / 2, u'\0');
            if (sent.bytes > 0 && !readExact(pipe, text.data(), sent.bytes))
                return 0;
            std::vector<std::u16string> words;
            for (std::size_t at = 0; at < text.size();) {
                const std::size_t end = std::min(text.find(u'\0', at), text.size());
                words.push_back(text.substr(at, end - at));
                at = end + 1;
            }
            auto opened = std::make_unique<OpenPdf>(file, request.fileSize);
            ws::extractproto::Status status = ws::extractproto::Status::Broken;
            ws::extract::Source* source = &opened->source;
            if (request.magic == ws::extractproto::kMemberPagesMagic) {
                ws::extractproto::MemberPath named;
                if (!readExact(pipe, &named, sizeof named) || !named.bytes || named.bytes > ws::extractproto::kMaxMemberPath)
                    return 3;
                std::string path(named.bytes, '\0');
                if (!readExact(pipe, path.data(), path.size()))
                    return 0;
                status = ws::extract::readMember(file, request.codePage, path, request.maxText, opened->member);
                if (status != ws::extractproto::Status::Ok) {
                    if (!answer(status, nullptr, 0))
                        return 0;
                    continue;
                }
                opened->memory = std::make_unique<ws::extract::MemorySource>(opened->member);
                source = opened->memory.get();
            }
            opened->pages = ws::extract::PdfPages::open(*source, std::move(words), status);
            if (!opened->pages) {
                if (!answer(status, nullptr, 0))
                    return 0;
                continue;
            }
            pdf = std::move(opened);
            const auto& sizes = pdf->pages->sizes();
            if (!answer(status, sizes.data(), sizes.size() * sizeof sizes[0]))
                return 0;
            continue;
        }
        if (request.magic == ws::extractproto::kDrawMagic) { // part of a page of it
            ws::extractproto::PagePart part;
            if (!readExact(pipe, &part, sizeof part))
                return 0;
            const ws::extractproto::Status status = drawPart(pdf.get(), part, file, request.fileSize);
            ::CloseHandle(file);
            if (!answer(status, nullptr, 0))
                return 0;
            continue;
        }
        if (request.magic == ws::extractproto::kFindMagic) { // where the words begin in it
            if (!pdf)
                return 3;
            const ws::extractproto::Match match
                = pdf->pages->find(static_cast<std::uint32_t>(std::min<std::uint64_t>(request.maxText, ws::extractproto::kMaxPages)),
                    std::chrono::milliseconds(request.codePage));
            if (!answer(ws::extractproto::Status::Ok, &match, sizeof match))
                return 0;
            continue;
        }
        if (request.magic == ws::extractproto::kMemberMagic || request.magic == ws::extractproto::kPreviewPngMagic) {
            ws::extractproto::MemberPath named;
            if (!readExact(pipe, &named, sizeof named) || named.bytes > ws::extractproto::kMaxMemberPath)
                return 3;
            std::string path(named.bytes, '\0');
            if (named.bytes > 0 && !readExact(pipe, path.data(), path.size()))
                return 0;
            std::string payload;
            ws::extractproto::Status status;
            if (request.magic == ws::extractproto::kPreviewPngMagic) {
                ws::extract::HandleSource source(file, request.fileSize);
                ws::extract::Zip zip(source, ws::extractproto::kMaxPreviewPngBytes);
                const auto index = zip.find(path);
                status = index && zip.readComplete(*index, payload) ? ws::extractproto::Status::Ok : ws::extractproto::Status::Unsupported;
            } else {
                status = ws::extract::readMember(file, request.codePage, path, request.maxText, payload);
            }
            ::CloseHandle(file);
            ws::extractproto::ResponseHeader header;
            header.status = status;
            header.payloadBytes = status == ws::extractproto::Status::Ok ? payload.size() : 0;
            if (!writeExact(pipe, &header, sizeof header) || !writeExact(pipe, payload.data(), static_cast<std::size_t>(header.payloadBytes)))
                return 0;
            continue;
        }
        if (request.magic == ws::extractproto::kTableMagic) { // structured spreadsheet cells
            ws::extract::Options options;
            options.maxText = static_cast<std::size_t>(std::min<std::uint64_t>(request.maxText, ws::tableproto::kMaxTextBytes));
            options.codePage = request.codePage;
            ws::tableproto::Workbook workbook;
            ws::extract::HandleSource source(file, request.fileSize);
            const ws::extractproto::Status status = ws::extract::extractTable(source, options, workbook);
            ::CloseHandle(file);
            const std::string payload = status == ws::extractproto::Status::Ok
                ? ws::tableproto::serialize(workbook)
                : std::string();
            ws::extractproto::ResponseHeader header;
            header.status = status;
            header.payloadBytes = payload.size();
            if (!writeExact(pipe, &header, sizeof header) || !writeExact(pipe, payload.data(), payload.size()))
                return 0;
            continue;
        }
        if (request.magic == ws::extractproto::kListMagic) { // what is in the archive
            std::string payload;
            const ws::extractproto::Status status = ws::extract::listArchive(file, request.codePage, request.maxText, payload);
            ::CloseHandle(file);
            ws::extractproto::ResponseHeader header;
            header.status = status;
            header.payloadBytes = payload.size();
            if (!writeExact(pipe, &header, sizeof header) || !writeExact(pipe, payload.data(), payload.size()))
                return 0;
            continue;
        }
        if (request.magic == ws::extractproto::kRenderMagic) { // the file as a picture
            ws::extract::Picture picture;
            ws::extract::HandleSource source(file, request.fileSize);
            const ws::extractproto::Status status
                = ws::extract::render(source, static_cast<std::uint32_t>(std::min<std::uint64_t>(request.maxText, 8192)), picture);
            ::CloseHandle(file);
            const ws::extractproto::PictureHeader size {picture.width, picture.height, picture.fullWidth, picture.fullHeight};
            const bool ok = status == ws::extractproto::Status::Ok;
            ws::extractproto::ResponseHeader header;
            header.status = status;
            header.payloadBytes = ok ? sizeof size + picture.bgra.size() : 0;
            if (!writeExact(pipe, &header, sizeof header)
                || (ok && (!writeExact(pipe, &size, sizeof size) || !writeExact(pipe, picture.bgra.data(), picture.bgra.size()))))
                return 0;
            continue;
        }
        ws::extract::Options options;
        options.maxText = static_cast<std::size_t>(std::min<std::uint64_t>(request.maxText, 256u << 20));
        options.codePage = request.codePage;
        ws::doctext::DocText text;
        ws::extract::HandleSource source(file, request.fileSize);
        const ws::extractproto::Status status = ws::extract::extract(source, options, text);
        ::CloseHandle(file);

        const std::string payload = status == ws::extractproto::Status::Ok ? ws::doctext::serialize(text) : std::string();
        ws::extractproto::ResponseHeader header;
        header.status = status;
        header.payloadBytes = payload.size();
        if (!writeExact(pipe, &header, sizeof header) || !writeExact(pipe, payload.data(), payload.size()))
            return 0;
    }
}
