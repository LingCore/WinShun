#pragma once

#include <QJsonObject>
#include <QString>

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <thread>
#include <vector>

namespace ws {

// What keeps the program computing or writing heavily when it should be at
// rest ("almost half the processor in Task Manager, the fan at full speed",
// 2026-12-04; or a write-amplification / merge / log loop writing hundreds of
// GB over days without the user noticing).
//
// A thread of its own reads the process's processor time and I/O counters
// every ten seconds: two cheap kernel calls.
// - Half a processor or more for three readings in a row logs "cpu-busy" (with
//   write_mb / read_mb) and the busiest threads' stacks ("cpu-busy-thread").
// - A rolling 10-minute write burst (>= 512 MB with Write >= 4x Read, or
//   >= 2 GB) logs "io-write-busy" and captures thread stacks too, even when
//   CPU stays below 0.5 cores.
// - If a genuine runaway anomaly persists (sustained high CPU for >= 10 min
//   while not doing expected work, or >= 1 GB written in 10 min with
//   Write >= 4x Read), `onAnomaly` is called once per run so the app can
//   self-protect (pause background indexing) and proactively alert the user
//   to export diagnostics instead of letting it run silently for days.
class CpuBusyWatch {
public:
    struct Anomaly {
        enum class Kind { SustainedCpu, DiskWrite };
        Kind kind = Kind::SustainedCpu;
        qint64 seconds = 0;
        double cores = 0;
        std::uint64_t writeBytes = 0;
        std::uint64_t readBytes = 0;
    };

    // Rolling window of (awakeMs, writeBytes, readBytes) for write-storm
    // detection. Pure logic so unit tests can exercise every threshold directly.
    class WriteWindow {
    public:
        struct Delta {
            qint64 ms = 0;
            std::uint64_t writeBytes = 0;
            std::uint64_t readBytes = 0;
        };

        explicit WriteWindow(qint64 windowMs = 600'000) noexcept
            : m_windowMs(windowMs > 0 ? windowMs : 600'000)
        {
        }

        void push(qint64 atMs, std::uint64_t writeBytes, std::uint64_t readBytes, std::uint64_t bulkBytes = 0)
        {
            if (!m_samples.empty() && atMs < m_samples.back().atMs)
                m_samples.clear(); // clock went backward: restart cleanly
            m_samples.push_back({atMs, writeBytes, readBytes, bulkBytes});
            // Keep one sample at or before the window boundary so the span covers up to m_windowMs.
            while (m_samples.size() > 2 && atMs - m_samples[1].atMs >= m_windowMs)
                m_samples.pop_front();
        }

        Delta delta() const noexcept
        {
            if (m_samples.size() < 2)
                return {};
            const Sample& first = m_samples.front();
            const Sample& last = m_samples.back();
            // The index service reads on our behalf. Direct volume reads can
            // appear in both totals, so use the larger delta, not their sum.
            const auto process = last.readBytes >= first.readBytes ? last.readBytes - first.readBytes : 0;
            const auto bulk = last.bulkBytes >= first.bulkBytes ? last.bulkBytes - first.bulkBytes : 0;
            return {
                last.atMs > first.atMs ? last.atMs - first.atMs : 0,
                last.writeBytes >= first.writeBytes ? last.writeBytes - first.writeBytes : 0,
                std::max(process, bulk),
            };
        }

        // Legitimate content indexing normally reads more than it writes, and
        // backups read at least as much as they write. Runaway write
        // amplification / merge loops / log storms have Write >> Read.
        static constexpr bool amplified(std::uint64_t writeBytes, std::uint64_t readBytes,
            std::uint64_t minWriteBytes, std::uint64_t ratio = 4) noexcept
        {
            return writeBytes >= minWriteBytes && (ratio == 0 || (writeBytes / ratio) >= readBytes);
        }

        static constexpr bool isWriteStorm(std::uint64_t writeBytes, std::uint64_t readBytes,
            std::uint64_t minWriteBytes, std::uint64_t unconditionalBytes, std::uint64_t ratio = 4) noexcept
        {
            return writeBytes >= unconditionalBytes || amplified(writeBytes, readBytes, minWriteBytes, ratio);
        }

    private:
        struct Sample {
            qint64 atMs = 0;
            std::uint64_t writeBytes = 0;
            std::uint64_t readBytes = 0;
            std::uint64_t bulkBytes = 0;
        };
        qint64 m_windowMs = 600'000;
        std::deque<Sample> m_samples;
    };

    struct Options {
        std::chrono::milliseconds every {10'000}; // the processor time is read this often
        double cores = 0.5; // of one processor over a reading: busy
        int readings = 3; // busy that many in a row: written down
        std::chrono::milliseconds look {500}; // the threads' shares, over this long
        std::chrono::milliseconds between {40}; // a thread's calls, read this far apart
        int threads = 6; // the busiest, with their calls
        int looks = 3; // at each one's calls
        std::chrono::milliseconds again {600'000}; // written down again while it lasts
        int episodes = 8; // per run; the ones after are left out
        // Rolling disk-write watch and sustained anomaly thresholds.
        std::chrono::milliseconds writeWindow {600'000};
        std::uint64_t writeLogBytes = std::uint64_t {512} << 20; // 512 MB / 10 min (Write >= 4x Read) -> log + stacks
        std::uint64_t writeAlertBytes = std::uint64_t {1} << 30; // 1 GB / 10 min (Write >= 4x Read) -> anomaly alert
        std::uint64_t writeUnconditionalBytes = std::uint64_t {2} << 30; // 2 GB / 10 min (when not expectedBusy) -> alert
        std::chrono::milliseconds cpuAlertAfter {600'000}; // 10 min sustained >= cores (when not expectedBusy) -> alert
        // Totals that only count up, by name, read every `every` on the
        // watch's thread: what they grew by while busy is written down.
        std::function<QJsonObject()> context;
        // Cumulative file bytes consumed by the bulk indexer, including service reads.
        std::function<std::uint64_t()> bulkBytes;
        // True while high CPU or heavy I/O is expected (initial file index
        // build, actively progressing content build). Must be thread-safe.
        std::function<bool()> expectedBusy;
        // Called at most once per run on the watch's thread after stacks are
        // logged when a sustained runaway CPU or disk-write anomaly is detected.
        std::function<void(const Anomaly&)> onAnomaly;
    };
    // "cpu-busy" {episode, sample, seconds, cores, processors, write_mb, read_mb, counted},
    // "io-write-busy" {episode, sample, seconds, write_mb, read_mb, cores, counted},
    // "cpu-busy-thread" {episode, sample, rank, name, ms, of_ms, trigger?, calls: [[frames]]},
    // "cpu-busy-end" {episode, seconds, cpu_seconds, write_mb, read_mb, samples}.
    // Called on the watch's thread.
    using Sink = std::function<void(const QString& event, QJsonObject details)>;

    explicit CpuBusyWatch(Sink sink, Options options);
    explicit CpuBusyWatch(Sink sink)
        : CpuBusyWatch(std::move(sink), Options {})
    {
    }
    ~CpuBusyWatch();

    CpuBusyWatch(const CpuBusyWatch&) = delete;
    CpuBusyWatch& operator=(const CpuBusyWatch&) = delete;

private:
    void run();
    bool stopped(std::chrono::milliseconds wait) const; // waited, unless told to end
    void lookAtThreads(int episode, int sample, const char* trigger = nullptr);

    const Sink m_sink;
    const Options m_options;
    HANDLE m_stop = nullptr;
    std::vector<std::byte> m_copy; // the top of a thread's stack, as it was
    std::jthread m_thread;
};

} // namespace ws
