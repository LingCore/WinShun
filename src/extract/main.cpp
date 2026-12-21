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
// archive and takes one member out of it (ArchiveList.h), for the preview.
//
//   WinShunExtract.exe --thumbnails <handle>
//
// Makes thumbnails by the handlers of the files' types instead (Thumbnails.h,
// ThumbnailProtocol.h), started by WinShun outside the sandbox.

#include "ArchiveList.h"
#include "DocText.h"
#include "Extract.h"
#include "Protocol.h"
#include "Render.h"
#include "TableProtocol.h"
#include "Thumbnails.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <string>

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

    for (;;) {
        ws::extractproto::Request request;
        if (!readExact(pipe, &request, sizeof request))
            return 0; // WinShun closed the pipe
        if (request.magic != ws::extractproto::kRequestMagic && request.magic != ws::extractproto::kRenderMagic
            && request.magic != ws::extractproto::kListMagic && request.magic != ws::extractproto::kTableMagic
            && request.magic != ws::extractproto::kMemberMagic)
            return 3;
        const auto file = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(request.file));
        if (request.magic == ws::extractproto::kMemberMagic) { // one member of an archive
            ws::extractproto::MemberPath named;
            if (!readExact(pipe, &named, sizeof named) || named.bytes > ws::extractproto::kMaxMemberPath)
                return 3;
            std::string path(named.bytes, '\0');
            if (named.bytes > 0 && !readExact(pipe, path.data(), path.size()))
                return 0;
            std::string payload;
            const ws::extractproto::Status status = ws::extract::readMember(file, request.codePage, path, request.maxText, payload);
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
