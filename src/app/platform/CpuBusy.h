#pragma once

#include <QJsonObject>
#include <QString>

#include <windows.h>

#include <chrono>
#include <cstddef>
#include <functional>
#include <thread>
#include <vector>

namespace ws {

// What keeps the program computing when it should be at rest ("almost half
// the processor in Task Manager, the fan at full speed", 2026-12-04: a PC
// without a graphics driver, where every frame is drawn by the processor;
// the journal said how much was spent, 282 s in 109, and nothing of where).
//
// A thread of its own reads the process's processor time every ten seconds:
// one number. Half a processor or more for three readings in a row is
// written down, once: how much, what counted up meanwhile
// (`context`: the frames each window drew), and then the busiest threads,
// each with its name, its share and the calls it was in at three moments,
// innermost first, as "module+offset" (ThreadCalls.h). Again every ten
// minutes while it lasts, and how long it lasted once it is over.
//
// Work that is meant to take long (the first index, reading file contents)
// is written down the same way: the calls say which it is. No names but
// those of modules, exported functions and threads; no text, no paths.
class CpuBusyWatch {
public:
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
        // Totals that only count up, by name, read every `every` on the
        // watch's thread: what they grew by while busy is written down.
        std::function<QJsonObject()> context;
    };
    // "cpu-busy" {episode, sample, seconds, cores, processors, counted}, then "cpu-busy-thread" {episode, sample, rank, name, ms,
    // of_ms, calls: [[frames]]} for each of the busiest, and "cpu-busy-end"
    // {episode, seconds, cpu_seconds, samples}. Called on the watch's thread.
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
    void lookAtThreads(int episode, int sample);

    const Sink m_sink;
    const Options m_options;
    HANDLE m_stop = nullptr;
    std::vector<std::byte> m_copy; // the top of a thread's stack, as it was
    std::jthread m_thread;
};

} // namespace ws
