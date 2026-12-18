#pragma once

#include "ContentIndex.h"
#include "ContentScanner.h"
#include "Crawler.h"
#include "DocExtractor.h"
#include "Ntfs.h"

#include <QStringList>
#include <QJsonObject>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ws {

// Reads files into a ContentIndex in the background: the files a content
// search looks in that have no document yet, and those whose document turned
// dirty. Only on volumes whose change journal is followed: the journal is
// what says a file was written to. Opening a file costs the antivirus a few
// milliseconds of processor time, in its own process: how many files are
// read at once is how many processors that takes, a quarter of them while
// someone uses the computer and half while nobody does (two at a time from a
// hard disk). Files in the user's folders come first, those in crowded
// folders (crowdedFolders) last, the bulk way too. Waits while a content
// search runs, since both open files; what such a search reads itself comes
// in too (Intake). Documents (Word, PDF...) are read by WinShunExtract.exe
// (DocExtractor), a few at a time beside the other files (more while nobody
// uses the computer), and their text is kept in the index; copies of one
// (the same bytes) get its document without being read. Small segments are
// merged while files are read; everything, on as many threads as read
// files, once they are all in.
//
// A first build (or a rebuild) has hundreds of thousands of text files to
// read for the first time, and the antivirus scans each one as it is
// opened. Those go the bulk way when there are enough of them (kBulk*):
// per volume, a session with the index service (or the volume itself, when
// this program may read it: ntfs::VolumeAccess::openBulkRead) that reads
// their bytes off the volume by their MFT records, in disk order within each
// kind of file (Work::order), with no
// file opened; the grams are taken out here as from a file. Files written
// lately, documents, and whatever the session will not give (compressed,
// encrypted, reparse points, not readable by this user, not found) are read
// the usual way instead; nothing is lost, only read differently. Files to
// check (a journal was lost: every document of the volume is unsure) go the
// same way when a volume has enough of them: the scan gives each file's size
// and time, and only those that changed are read.
class ContentIndexer {
public:
    struct Options {
        bool enabled = true;
        QStringList extensions;
        ContentSizeLimits sizeLimits;
        bool documents = true; // and documentExtensions()
        bool includeLowPriority = false;
        // The local disks too ([Content] Index). Off while it is on: only the
        // shares whose contents are indexed (Volume::remote; GitHub #114).
        bool local = true;
        // GitHub #351: folders the index holds and searches leave out
        // (IndexService::Options::hidden): their files are not read either.
        CrawlRules hidden;
        std::vector<std::wstring> localFolders; // empty: all indexed local folders
        // Win顺's own folders (Settings::ownFolders): where the index holds
        // them for their names (searchOwnData), their files are not read.
        OwnFolders unread;

        bool operator==(const Options&) const = default;
    };
    // What it needs from the index service.
    struct Volume {
        std::string root; // "C:"
        bool suspended = false; // being ejected or locked: not touched, its documents kept
        std::uint32_t serial = 0; // VolumeInfo's, for the bulk reads (0: not checked)
        // A network share or WSL folder ("\\nas\docs") whose contents are
        // indexed: its documents are kept, and its own thread reads its
        // files (RemoteContent), not a pass. Suspended while offline.
        bool remote = false;
        // True for NTFS volumes followed through their USN change journal
        // (eligible for MFT bulk reads). False for exFAT / FAT32 / ReFS and
        // walked local volumes, which are read through regular Win32 handles.
        bool journaled = true;

        bool operator==(const Volume&) const = default;
    };
    struct Source {
        std::function<std::shared_ptr<FileIndex>()> index;
        std::function<std::vector<Volume>()> volumes; // those followed through their change journal
        std::function<bool()> ready; // the file index is complete
        std::function<std::shared_ptr<ntfs::VolumeAccess>()> access; // for the bulk reads; may be empty: none
    };
    // How the bulk way went, all told (for the settings and wsbench).
    struct BulkStats {
        std::size_t sessions = 0; // opened
        std::size_t sessionsFailed = 0; // could not be opened, or broke (their files were read the usual way)
        std::size_t files = 0; // read in bulk
        std::uint64_t bytes = 0;
        std::size_t tooLarge = 0; // recorded as too large from the record, without a read
        std::size_t recent = 0; // written lately: kept to the usual way
        std::size_t noRecord = 0; // the folder's record is not known: the usual way
        std::size_t notFound = 0; // the session found no record (the usual way)
        std::size_t denied = 0; // this user may not read it, said the service (the usual way: ACCESS_DENIED)
        std::size_t fallback = 0; // compressed, encrypted, reparse points...: the usual way
        std::size_t confirmed = 0; // files to check that their records showed unchanged (not opened)
        std::size_t verified = 0; // WINSHUN_BULK_VERIFY: read the usual way too and compared
        std::size_t verifyMismatches = 0;
        std::uint64_t mostQueued = 0; // the most bytes delivered and waiting for a reader at once
    };
    BulkStats bulkStats() const noexcept;
    // A session's files are fetched in batches of up to kBulkBatchBytes; what
    // waits in memory for a reader and what is on its way stays within
    // kBulkQueueBytes, for all sessions together. A batch larger than that
    // (one large file) goes alone once nothing waits: it would wait for good
    // otherwise. Measured 2026-11-05 (wsbench --service --content, 4 volumes,
    // 495k files): with 256 MB and 64 MB batches, counted only once delivered,
    // 310-385 MB waited, the main part of a 660-810 MB high; 64 and 16 MB,
    // batches counted from the moment they are asked for, are as fast.
    static constexpr std::uint64_t kBulkBatchBytes = 16ull << 20;
    static constexpr std::uint64_t kBulkQueueBytes = 64ull << 20;
    struct Timing {
        // From starting to the first pass, to let logging on settle; when
        // nothing has been read yet (the first run), no wait. Either way the
        // first pass waits for the file index to be complete (Source::ready).
        std::chrono::milliseconds start {std::chrono::seconds(30)};
        // Woken by a file to read (wake()): the pass waits until none has come
        // for `settle` (a program saves several files, a build writes many),
        // `gather` at most; and passes woken one after another start `gather`
        // apart, so that files written every few seconds are not read for each.
        std::chrono::milliseconds gather {std::chrono::minutes(2)};
        // What no file closed tells (one kept open while written, a folder
        // moved in from outside the index): looked for this often.
        std::chrono::milliseconds interval {std::chrono::minutes(15)};
        std::chrono::milliseconds cooldown {std::chrono::minutes(10)}; // a file is read at most this often
        std::chrono::milliseconds report {std::chrono::seconds(30)}; // diagnostics heartbeat; tests shorten it
        // (gather at most) The files are closed by then: done with by their writers.
        std::chrono::milliseconds settle {std::chrono::seconds(2)};
        // A round waiting for the computer to be idle (setIdleOnly): whether it is, looked at this often.
        std::chrono::milliseconds idleCheck {std::chrono::seconds(30)};
    };

    ContentIndexer(std::shared_ptr<ContentIndex> content, Source source, Options options, Timing timing = {});
    ~ContentIndexer();
    ContentIndexer(const ContentIndexer&) = delete;
    ContentIndexer& operator=(const ContentIndexer&) = delete;

    void setOptions(Options options);
    void wake(); // files to read (new, or written since read): a pass soon (Timing)
    // What Source::volumes gives changed so that a pass should look now, not
    // after the wait for more changes: a share's contents turned on or off
    // (its documents read, or let go at once; GitHub #114).
    void volumesChanged();
    bool reading() const noexcept { return m_reading.load(); }
    // Milliseconds since the current pass last made progress (0 when idle).
    std::int64_t noProgressMs() const noexcept; // files are being read now
    // Of the files the pass under way looks at: how many it has done, of how
    // many; and of those, the ones in crowded folders (read last).
    struct Progress {
        std::size_t done = 0;
        std::size_t total = 0;
        std::size_t crowdedDone = 0;
        std::size_t crowded = 0;
    };
    Progress progress() const noexcept
    {
        return {m_passDone.load(), m_passTotal.load(), m_passCrowdedDone.load(), m_passCrowded.load()};
    }
    // For the "what is it doing" summary (read only, any thread). `pause`
    // says why a pass under way is not at full speed: 0 none, 1 the search box
    // is open or just closed, 2 a content search reads, 3 battery saver, 4
    // someone uses the computer (fewer readers, quieter reads).
    struct Status {
        bool reading = false; // a pass is under way (its tidy-up too); done and total are the last pass's once it is over
        bool finishing = false; // ... and is in the last merge: done == total
        // Not reading: the round waits for the computer to be idle (setIdleOnly), total - done files of it left.
        bool waitingForIdle = false;
        int pause = 0;
        std::size_t done = 0;
        std::size_t total = 0;
        std::int64_t startedMs = 0; // steady clock (steadyMs), of the pass
    };
    Status status() const noexcept;
    // Called (from the reading thread) when a pass starts or ends; set before
    // the first pass. Must not block.
    void setActivityCallback(std::function<void()> callback) { m_onActivity = std::move(callback); }
    // Crowded folders: those that directly hold at least kCrowdedFiles of
    // `candidates` (files a content search looks in), kCrowdedShare of them
    // of one extension. Generated files, mostly (documentation, translation
    // output, resources); their files are read last. Sorted. Measured
    // 2026-10-19 (wsbench --content-plan): these catch 24.5k files, 1.46 GB
    // of 357k candidates here, almost none a user looks for (crowdedFolders()).
    static constexpr std::size_t kCrowdedFiles = 500;
    static constexpr std::size_t kCrowdedShare = 90; // percent
    static std::vector<EntryId> crowdedFolders(const FileIndex& index, std::span<const EntryId> candidates);
    // The order a file to read for the first time gets (lower first).
    enum Order : std::uint8_t { kKnown = 0, kProfile = 1, kOther = 2, kHidden = 3, kCrowded = 4 };
    static Order orderOf(bool inProfile, bool hidden, bool crowded) noexcept
    {
        return crowded ? kCrowded : hidden ? kHidden : inProfile ? kProfile : kOther;
    }
    QJsonObject diagnosticStatus() const; // metadata only; no paths or document text
    // The search box is open: the user may search again any moment, and a
    // search reads the files it needs itself, best with the disks to itself.
    // No file is started (nor segments merged) meanwhile, nor for a few
    // seconds after it closed. Any thread.
    void setSearchBoxOpen(bool open) noexcept;
    // Documents found to be copies of others (the same bytes) and not read
    // again, all told.
    std::size_t copies() const noexcept { return m_copies.load(); }
    bool enabled();
    // Stops reading files and returns once none is open; the next pass starts
    // a little later (and leaves alone volumes that are suspended by then).
    void interrupt();
    // From when pause() returns until resume(), no file is read and no
    // segment written or merged: the content index's files are being moved
    // (IndexService::moveTo).
    void pause();
    void resume();
    // The user's 暂停 ([Content] IndexPaused): a pass under way stops after
    // the files it is reading, and none starts until it is off again; what
    // was read stays in the index, and the next pass goes on with the rest
    // (Lookout). Nor do searches or shares' threads hand files over meanwhile.
    // Apart from pause(): either keeps the indexer still. Returns at once.
    void setUserPaused(bool paused);
    bool userPaused() const noexcept { return m_userPaused.load(); }
    // Only while the computer is idle ([Content] IndexWhenIdle): a round of
    // more files than kIdleOnlyFew (a first build, a folder copied in, a
    // checkout) starts once nobody has used it for kIdleAfter, on mains power
    // with nothing full screen (win32::userAway), and stops after the files it
    // is reading when someone does (what was read stays; the rest waits for
    // the next idle time). Fewer, files someone saved, are read at once as
    // ever. The shares' threads hold their rounds the same way (mayReadRemote).
    static constexpr std::size_t kIdleOnlyFew = 200;
    static constexpr std::chrono::minutes kIdleAfter {5};
    void setIdleOnly(bool on);
    bool idleOnly() const noexcept { return m_idleOnly.load(); }
    void stop(); // idempotent; nothing is taken (Intake) from when it starts

    // Builds the file-eligibility filter matching `options` (extensions,
    // document types, and low-priority folder rule).
    static ContentFilter filterOf(const Options& options);

    // For the threads of network shares and WSL folders, which read their
    // files' contents themselves (RemoteContent; GitHub #114).
    Options options();
    // Whether such a thread may read a file now, as a pass would: on, not
    // paused (by either way) or stopping, no battery saver, no content search reading and no
    // search box open (or just closed). `few`: a handful of files written to
    // lately, read even while the search box is open, or while someone uses
    // the computer when the index is built only while it is idle (setIdleOnly).
    bool mayReadRemote(bool few);
    bool stopping() const noexcept { return m_stopping.load(); } // stop() has begun: a read under way gives up
    DocExtractor* documents() noexcept { return &m_documents; }
    const std::shared_ptr<ContentIndex>& content() const noexcept { return m_content; }

    // One file, read as ContentScanner reads it.
    enum class Outcome {
        Indexed,
        Empty, // nothing to find in it: empty, too large, not readable
        Skipped, // try again later: in use, gone, a cloud file
    };
    struct FileText {
        Outcome outcome = Outcome::Skipped;
        std::vector<grams::Key> keys;
        std::uint32_t stamp = 0; // ContentIndex::stampOf
        QByteArray text; // a document's, packed (ContentIndex::packText)
        std::optional<doctext::DocText> document; // ... and as read, for a search to look through
        bool large = false; // Empty for having more bytes than the limit (a search counts those)
        extractproto::Status extractStatus = extractproto::Status::Ok; // document only: why Empty (Broken/Unsupported/Encrypted/...)
        unsigned long error = 0; // why it could not be opened (Skipped; Empty for no access)
        // The file's size and last write time (FILETIME ticks) as opened; -1: not opened.
        std::int64_t bytes = -1;
        std::int64_t written = 0;
    };
    // A file on a hard disk: a document is read through once, in order,
    // before the extractor jumps about in it. `quiet` (someone uses the
    // computer): at very low I/O priority, after whatever else wants the disk.
    // `remote` (on a share: RemoteContent): a read through that fails is the
    // server's doing, not the file's; the file is left for later (Skipped,
    // FileText::error), not handed to the extractor, which would find nothing.
    struct HardDisk {
        bool on = false;
        bool quiet = false;
        bool remote = false;
    };
    // A document (isDocumentPath) goes to `documents`; without it, it is skipped.
    static FileText readFile(std::wstring_view path, std::int64_t maxBytes, const std::function<bool()>& cancelled,
        DocExtractor* documents = nullptr, HardDisk disk = {});
    // readFile()'s last step for a document: its text from the file open in
    // `file` (`size` bytes), through `documents`. The stamp, size and time
    // are left to the caller, which opened it (RemoteContent: on a thread
    // of its own, GitHub #114).
    static FileText extractDocument(HANDLE file, std::uint64_t size, DocExtractor* documents,
        const std::function<bool()>& cancelled);
    // A text file's bytes, read elsewhere (the bulk way): the same grams as
    // readFile() takes from the file, with `stamp` (ContentIndex::stampOf).
    static FileText collectText(std::span<const char> bytes, std::uint32_t stamp);
    static std::optional<std::uint32_t> stampOf(std::wstring_view path); // size and time only
    // A content search's read of a file: `scanner` looks for its phrase while
    // the whole file is read for the index (the rest of it after a match).
    struct Scanned {
        std::optional<ContentMatch> match;
        FileText text; // Skipped when the read was cut short
    };
    static Scanned scanFile(std::wstring_view path, std::int64_t maxBytes, const ContentScanner& scanner,
        const std::function<bool()>& cancelled);

    // A content search reads the files the index does not know yet (or knew
    // before they were written to) itself. What it reads is kept as if the
    // indexer had read it, so that the next search, for the same text or
    // another, need not open them again. One Intake per search, used from its
    // threads; it takes nothing while the indexer is off or paused, before
    // the file index is complete, or from a volume the indexer does not follow.
    class Intake {
    public:
        explicit Intake(ContentIndexer* indexer); // null: takes nothing
        ~Intake(); // the indexer tidies up after what was taken
        Intake(const Intake&) = delete;
        Intake& operator=(const Intake&) = delete;

        bool wants(std::wstring_view path) const noexcept; // a file on a volume it takes from
        std::uint64_t since() const noexcept; // before reading a file, for take()
        // False: not taken (Skipped, the indexer paused, off or stopping, or no room left).
        bool take(EntryId entry, const FileText& text, std::uint64_t since);

    private:
        ContentIndexer* m_indexer = nullptr;
        std::vector<std::wstring> m_localFolders;
        OwnFolders m_unread;
        std::uint64_t m_scopeRevision = 0;
        std::vector<std::wstring> m_roots; // "C:\"
        std::vector<std::wstring> m_remote; // "\\nas\docs" (Volume::remote; unc::contains)
        std::atomic<std::size_t> m_taken {0};
    };

    // A file a pass reads or checks.
    struct Work {
        EntryId entry;
        bool checkOnly; // compare the size and time; read only if they changed
        bool again; // read before, changed since
        std::uint32_t stamp;
        bool document = false; // read by the DocExtractor
        std::uint8_t order = kKnown; // Order: files read before, then the user's own, others, hidden, crowded ones
        bool crowded = false; // in a crowded folder (read last but with WINSHUN_CROWDED=0)
        std::size_t volume = 0; // in the volumes plan() was given
        bool operator==(const Work&) const = default;
    };
    // What a pass does: the files to read or check, in the order they are
    // best read, and the documents to let go of, ascending.
    struct Plan {
        std::vector<Work> work;
        std::vector<EntryId> retired;
    };
    // Decided file by file, the same whether it looks at every file of the
    // index (`only` null) or at `only` (ascending, each once): the files
    // changed since the last pass and those whose document is due tell a
    // pass all it would find (findWork). `readLately`: read within
    // Timing::cooldown, not read again yet. The caller holds a read lock.
    static Plan plan(const FileIndex& index, const ContentIndex& content, const Options& options,
        const std::vector<Volume>& volumes, const std::function<bool(EntryId)>& readLately,
        const std::vector<EntryId>* only = nullptr);

    // Exponential backoff when a merge or text compaction fails, so a
    // persistent failure (disk full, locked file, 4 GB segment limit) never
    // turns the 250 ms coordinator loop into a full-CPU write storm.
    class MergeBackoff {
    public:
        using Clock = std::chrono::steady_clock;
        static constexpr std::array<Clock::duration, 4> kSteps {
            std::chrono::seconds(30),
            std::chrono::minutes(2),
            std::chrono::minutes(10),
            std::chrono::minutes(30),
        };
        bool ready(Clock::time_point now) const noexcept { return !m_until || now >= *m_until; }
        Clock::duration fail(Clock::time_point now) noexcept
        {
            const std::size_t idx = std::min<std::size_t>(static_cast<std::size_t>(m_failures), kSteps.size() - 1);
            ++m_failures;
            const Clock::duration delay = kSteps[idx];
            m_until = now + delay;
            return delay;
        }
        void reset() noexcept
        {
            m_failures = 0;
            m_until.reset();
        }
        int failures() const noexcept { return m_failures; }

    private:
        int m_failures = 0;
        std::optional<Clock::time_point> m_until;
    };

    // Whether tidy() should fold the index into a single top-level segment.
    // Rewriting a large top-level segment (and then index.bin via SaveDue
    // garbage) after a small batch of changed files causes severe write
    // amplification: wait for a real segment to flush or a substantial
    // share of the index, and rate-limit steady-state full merges.
    static constexpr std::size_t kTidyMergeFiles = 1024;
    static constexpr std::chrono::minutes kTidyMergeInterval {30};
    static bool shouldTidyMerge(const ContentIndex::Stats& stats, std::size_t added,
        std::chrono::steady_clock::time_point now,
        std::optional<std::chrono::steady_clock::time_point> lastMerge) noexcept;

    // The files a pass has to look at (plan()'s `only`), from one pass to the
    // next: those changed since the last (FileIndex::takeChanges), those
    // whose document is due (ContentIndex::dueEntries), those the last pass
    // was to read for the first time (not all got a document: skipped, cut
    // short) and those searches handed over (taken(): Intake). Every file
    // when that cannot be told: the first pass, another file index or its
    // ids renumbered, the content index cleared or restored, other options
    // or volumes, a moved folder under a local scope setting, too many
    // changes; and once a day, should anything have
    // been missed all the same.
    class Lookout {
    public:
        static constexpr std::chrono::hours kEveryFile {24};
        struct Look {
            bool everyFile = true;
            QString why; // ... and why (diagnostics)
            std::vector<EntryId> files; // or these, ascending, each once
        };
        // The caller holds a read lock of the file index, and plans the pass
        // under it; planned() is told what it found.
        Look next(const std::shared_ptr<FileIndex>& index, const ContentIndex& content, const Options& options,
            const std::vector<Volume>& volumes, std::chrono::steady_clock::time_point now);
        void planned(const std::vector<Work>& work);
        void taken(EntryId entry); // a search's read went into the index; any thread

    private:
        bool m_known = false; // the fields below are from the last pass
        std::weak_ptr<FileIndex> m_index;
        std::uint64_t m_generation = 0;
        std::uint64_t m_epoch = 0;
        Options m_options;
        std::vector<Volume> m_volumes;
        std::chrono::steady_clock::time_point m_everyFile; // last looked at
        std::vector<EntryId> m_firstReads; // of the last pass, ascending
        std::mutex m_takenMutex;
        std::vector<EntryId> m_taken;
        bool m_takenLost = false; // more than FileIndex::kMaxChanges
    };

private:
    void run(std::stop_token stop);
    bool pass(const Options& options, std::stop_token stop); // false: cut short
    // plan(), with the files read lately and retiring what it says; `only`:
    // these files (Lookout), or every one.
    std::vector<Work> findWork(const FileIndex& index, const Options& options, const std::vector<Volume>& volumes,
        const std::vector<EntryId>* only);
    bool interrupted(std::stop_token stop);
    // Whether a pass would read any of these files (ContentIndex's listener):
    // of a type read, as far as their names tell. Takes a read lock of the index.
    bool readsAny(std::span<const EntryId> files);
    static int documentProcessLimit() noexcept; // extractors this computer can keep, before memory is looked at
    static int documentProcesses() noexcept; // documents read at once, at most
    static std::uint64_t largeDocumentBytes() noexcept; // documents this large are read one at a time
    void beginMergeScope() noexcept; // marks m_merging and drains in-flight Intake::take() calls
    void endMergeScope() noexcept { m_merging = false; }
    void recordMergeFailure(const char* kind, std::chrono::steady_clock::duration backoff);
    void tidy(std::size_t added); // merges after `added` files were read (by passes or searches)

    std::shared_ptr<ContentIndex> m_content;
    Source m_source;
    Timing m_timing;
    // Held shared while a search hands a file over (Intake::take), alone
    // while the indexer is paused or turned off: nothing is taken then.
    std::shared_mutex m_intakeGate;
    std::atomic<std::size_t> m_taken {0}; // files searches handed over since the last tidy()
    std::mutex m_mutex;
    std::condition_variable_any m_cv;
    Options m_options;
    std::uint64_t m_scopeRevision = 0; // a search started before a scope change cannot add content
    std::shared_ptr<const ContentFilter> m_filter; // the files m_options has read (readsAny)
    bool m_optionsChanged = false;
    bool m_woken = false;
    bool m_passRunning = false;
    bool m_paused = false;
    std::atomic<bool> m_userPaused {false}; // set under m_mutex (the waits read it there)
    bool still() const noexcept { return m_paused || m_userPaused.load(); } // under m_mutex
    std::atomic<bool> m_idleOnly {false}; // set under m_mutex, as m_userPaused
    std::atomic<bool> m_waitingForIdle {false}; // the last pass held its round for idle time (Status)
    // A large round held while someone uses the computer (setIdleOnly): until
    // it is idle, the options change, the user's 暂停, or Timing::interval.
    void waitForIdle(std::unique_lock<std::mutex>& lock, std::stop_token stop);
    std::atomic<bool> m_stopping {false}; // stop() has begun: nothing more is taken
    std::atomic<bool> m_interrupt {false}; // checked before each file
    std::atomic<bool> m_reading {false};
    std::atomic<bool> m_userHere {false}; // the pass under way found someone at the computer
    std::atomic<bool> m_hardDiskPass {false}; // ... and reads from a mechanical disk (one file at a time then)
    std::function<void()> m_onActivity;
    bool searchBoxHolds() const noexcept;
    std::atomic<bool> m_searchBoxOpen {false};
    std::atomic<std::int64_t> m_searchBoxClosed {0}; // steady clock, ms
    std::atomic<std::size_t> m_passDone {0};
    std::atomic<std::size_t> m_passTotal {0};
    std::atomic<std::size_t> m_passCrowdedDone {0};
    std::atomic<std::size_t> m_passCrowded {0};
    std::atomic<std::int64_t> m_passStartedMs {0};
    std::atomic<std::int64_t> m_lastProgressMs {0};
    std::atomic<bool> m_merging {false};
    MergeBackoff m_mergeBackoff; // worker thread only
    MergeBackoff m_textCompactBackoff; // worker thread only
    std::optional<std::chrono::steady_clock::time_point> m_lastFullMerge; // worker thread only
    std::size_t m_tidyAdded = 0; // accumulated files since the last full tidy merge; worker thread only
    std::atomic<std::size_t> m_copies {0};
    struct BulkCounters {
        std::atomic<std::size_t> sessions {0}, sessionsFailed {0}, files {0}, tooLarge {0}, recent {0}, noRecord {0},
            notFound {0}, denied {0}, fallback {0}, confirmed {0}, verified {0}, verifyMismatches {0};
        std::atomic<std::uint64_t> bytes {0}, mostQueued {0};
    } m_bulk;
    // Files read lately, and when: one that keeps changing (a log being
    // written) is read at most every Timing::cooldown; meanwhile searches
    // read it themselves.
    std::unordered_map<EntryId, std::chrono::steady_clock::time_point> m_recentReads;
    std::uint64_t m_generation = 0; // of the FileIndex the ids above are from
    Lookout m_lookout; // the files a pass looks at
    // Sized by the computer, not by the memory of the moment: the queue's room
    // (documentProcesses) goes down and up with the memory, and a pool made
    // small when the pass began would stay small after the memory came free.
    DocExtractor m_documents {documentProcessLimit(), DocExtractor::Priority::Background, largeDocumentBytes()};
    std::jthread m_thread; // last: started once the members above exist
};

} // namespace ws
