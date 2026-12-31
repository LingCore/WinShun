#pragma once

#include "ArchiveProtocol.h"
#include "DocText.h"
#include "Protocol.h"
#include "TableProtocol.h"
#include "Win32Util.h"

#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace ws {

// Reads the text of documents (Word, Excel, PowerPoint, PDF) in
// WinShunExtract.exe, never in WinShun itself: WinShun runs as administrator,
// and document parsers are big programs fed untrusted files. The extractor
// processes run with a restricted token (no administrator rights, no
// privileges) at low integrity, each in a job that caps its memory, lets it
// start no process, keeps it off the clipboard and other programs' windows,
// and ends it with WinShun. They open no files: each request carries a
// read-only handle to one. A process reads one file at a time; up to
// `maxProcesses` run at once, and those left idle end after a while.
//
// A file the extractor crashes on, or takes too long with, comes back as
// Failed (and the process is replaced); one that could not be tried (no
// extractor could be started, or `cancelled` said stop) as `retry`.
class DocExtractor {
    struct Process;

public:
    enum class Priority { Background, Normal };
    // `alone`: documents of at least this many bytes are read one at a time
    // (0: no such limit), and the process that read one ends after it: a
    // large PDF can take hundreds of megabytes while it is read, and its
    // process keeps much of that afterwards (wsbench --document-memory).
    DocExtractor(int maxProcesses, Priority priority, std::uint64_t alone = 0, std::wstring program = {});
    ~DocExtractor();
    DocExtractor(const DocExtractor&) = delete;
    DocExtractor& operator=(const DocExtractor&) = delete;

    // Why the last attempt to start WinShunExtract.exe failed; `step == nullptr`
    // once one has started (or before any start failed). Privacy-safe (no paths).
    struct StartFailure {
        const char* step = nullptr;
        std::uint32_t error = 0;
        bool missing = false;
    };
    StartFailure lastStartFailure() const;

    // UTF-8 bytes, independent of the original file size (ContentSizeLimits).
    // A workbook can repeat a single shared string in millions of cells.
    static constexpr std::size_t kMaxText = 16u << 20;
    static constexpr std::size_t kMaxWorkbookText = 64u << 20;

    struct Result {
        extractproto::Status status = extractproto::Status::Failed;
        doctext::DocText text; // when Ok
        bool retry = false; // not tried: ask again later
        bool large = false; // not read: more than extractFile's maxBytes (a search counts those)
    };
    // The text of an open file (read access). Waits for a free extractor
    // unless `cancelled` says stop.
    Result extract(HANDLE file, std::uint64_t size, const std::function<bool()>& cancelled);
    // ... of a file by its path, if it has no more than `maxBytes`. A cloud
    // file that is not on this computer is not downloaded: it comes back
    // Failed, as does one that cannot be opened.
    Result extractFile(std::wstring_view path, std::int64_t maxBytes, const std::function<bool()>& cancelled);
    // A file as a picture, for the preview (GitHub #297): a PDF's first
    // page (so an Illustrator .ai) or a Photoshop file's flattened picture,
    // at most `largest` pixels on its longer side (extract::render). As
    // extractFile for what cannot be opened or is not on this computer.
    struct Rendered {
        extractproto::Status status = extractproto::Status::Failed;
        extractproto::PictureHeader size;
        std::string bgra; // size.width * size.height * 4, opaque, top row first
        bool retry = false;
    };
    static constexpr std::uint32_t kLargestPicture = 4096;
    Rendered renderFile(std::wstring_view path, std::uint32_t largest, const std::function<bool()>& cancelled);
    // What is inside an archive (zip, 7z, rar, tar.gz...), for the preview
    // (GitHub #739): what the reader lists of it in `budget` at the most
    // (a .tar.gz is read from its start, so a large one comes back cut: its
    // list says so). Status: Ok, the list; Encrypted, its names are behind a
    // password; Unsupported, not an archive it reads; Broken, damaged from
    // its start; Failed, it could not be read. As extractFile for what cannot
    // be opened or is not on this computer.
    struct Listed {
        extractproto::Status status = extractproto::Status::Failed;
        archiveproto::List list; // when Ok
        bool retry = false;
    };
    Listed listArchive(std::wstring_view path, std::chrono::milliseconds budget, const std::function<bool()>& cancelled);
    // One member of an archive as it unpacks (a picture in it, for the
    // preview), named as listArchive gave it: its path and its index in the
    // list. Status: Ok, the bytes; Encrypted, it needs a password;
    // Unsupported, more than extractproto::kMaxMemberBytes; Broken, gone,
    // damaged or too slow. As extractFile for an archive that cannot be opened.
    struct Member {
        extractproto::Status status = extractproto::Status::Failed;
        std::string bytes; // when Ok
        bool retry = false;
    };
    // No index: a design plugin's small PNG, by name in the ZIP directory.
    Member readArchiveMember(std::wstring_view path, const std::string& member, std::optional<std::uint32_t> index,
        const std::function<bool()>& cancelled);
    // Structured cells of a spreadsheet (.xlsx, .xls, .et, HTML/XML .xls),
    // preserving column indices and formatted dates for the content pane's
    // table preview. Runs in WinShunExtract.exe, never in WinShun.
    struct TableResult {
        extractproto::Status status = extractproto::Status::Failed;
        tableproto::Workbook workbook; // when Ok
        bool retry = false;
        bool large = false;
    };
    TableResult extractTableFile(std::wstring_view path, std::int64_t maxBytes, const std::function<bool()>& cancelled);

    // A PDF open in a process of its own while its pages are looked at (the
    // preview, GitHub #813), until this is gone. Used by one thread at a time.
    // `words` are marked on the pages.
    class PageReader {
    public:
        ~PageReader(); // ends the process, and so lets go of the file
        PageReader(const PageReader&) = delete;
        PageReader& operator=(const PageReader&) = delete;
        const std::vector<extractproto::PageSize>& sizes() const { return m_sizes; }
        // False once a page crashed it, took too long, or was cancelled: open another.
        bool alive() const { return m_process != nullptr; }
        // Part of a page: part.partWidth * part.partHeight * 4 bytes (BGRA,
        // opaque, top row first), drawn where they are read from. Null: that
        // page cannot be drawn (or see alive()).
        std::shared_ptr<const void> draw(const extractproto::PagePart& part, const std::function<bool()>& cancelled);
        // The first of the words from page `from` on, looked for `budget` long at the most.
        std::optional<extractproto::Match> find(
            std::uint32_t from, std::chrono::milliseconds budget, const std::function<bool()>& cancelled);

    private:
        friend class DocExtractor;
        PageReader() = default;
        std::unique_ptr<Process> m_process;
        std::uint64_t m_fileSize = 0;
        std::vector<extractproto::PageSize> m_sizes;
    };
    struct Opened {
        extractproto::Status status = extractproto::Status::Failed;
        std::unique_ptr<PageReader> reader; // when Ok
        bool retry = false;
    };
    // As extractFile for what cannot be opened or is not on this computer.
    Opened openPages(std::wstring_view path, const std::vector<std::u16string>& words, const std::function<bool()>& cancelled,
        const std::string& member = {}, std::uint32_t index = 0);

    void closeIdle(); // ends the extractor processes not reading now

    static std::wstring programPath(); // WinShunExtract.exe, next to this program

private:
    std::unique_ptr<Process> start(StartFailure& failure);
    // One request and its answer. False: no answer (`retry`: not tried, or
    // cancelled); the process that was asked is ended then, and after an
    // answer too with `endAfter`. `after`: sent right after the request (a
    // member's path).
    bool ask(HANDLE file, std::uint64_t size, std::uint32_t magic, std::uint64_t argument, std::uint64_t maxPayload,
        bool endAfter, const std::function<bool()>& cancelled, extractproto::Status& status, std::string& payload,
        bool& retry, std::string after = {});
    std::unique_ptr<Process> acquire(const std::function<bool()>& cancelled);
    void release(std::unique_ptr<Process> process); // null: it was ended
    void reap(std::stop_token stop);
    bool takeAlone(const std::function<bool()>& cancelled); // false: cancelled first
    void releaseAlone();

    const int m_max;
    const Priority m_priority;
    const unsigned m_codePage;
    const std::uint64_t m_alone;
    const std::wstring m_program;
    bool m_aloneBusy = false; // a document of m_alone bytes or more is being read
    mutable std::mutex m_mutex;
    std::condition_variable_any m_cv;
    std::vector<std::unique_ptr<Process>> m_idle;
    int m_running = 0; // processes, idle or reading
    std::chrono::steady_clock::time_point m_retryStartAt {}; // after starting one failed
    StartFailure m_lastStartFailure;
    std::jthread m_reaper; // last: ends idle processes
};

} // namespace ws
