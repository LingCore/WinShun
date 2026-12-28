#include "CpuBusy.h"

#include "ThreadCalls.h"

#include <QJsonArray>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

#include <tlhelp32.h>

namespace ws {

namespace {

constexpr int kFrames = 16; // of a thread's calls: what it computes, and who asked

// Milliseconds the PC was awake since it started: a reading it slept through is none.
qint64 awakeMs()
{
    ULONGLONG time = 0;
    ::QueryUnbiasedInterruptTime(&time);
    return static_cast<qint64>(time / 10'000);
}

qint64 milliseconds(const FILETIME& kernel, const FILETIME& user)
{
    const auto ticks = [](const FILETIME& time) { return (static_cast<quint64>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
    return static_cast<qint64>((ticks(kernel) + ticks(user)) / 10'000);
}

qint64 processMs()
{
    FILETIME created, exited, kernel, user;
    return ::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user) ? milliseconds(kernel, user) : 0;
}

qint64 threadMs(HANDLE thread)
{
    FILETIME created, exited, kernel, user;
    return ::GetThreadTimes(thread, &created, &exited, &kernel, &user) ? milliseconds(kernel, user) : 0;
}

struct ProcessIo {
    std::uint64_t readBytes = 0;
    std::uint64_t writeBytes = 0;
};

ProcessIo processIo()
{
    IO_COUNTERS io {};
    if (!::GetProcessIoCounters(::GetCurrentProcess(), &io))
        return {};
    return {io.ReadTransferCount, io.WriteTransferCount};
}

double megabytes(std::uint64_t bytes)
{
    return std::round(static_cast<double>(bytes) / (1024.0 * 1024.0) * 10.0) / 10.0;
}

double hundredths(double value)
{
    return std::round(value * 100) / 100;
}

// What the totals grew by; one that is new counts from nothing.
QJsonObject grown(const QJsonObject& from, const QJsonObject& to)
{
    QJsonObject out;
    for (auto it = to.begin(); it != to.end(); ++it) {
        const qint64 by = it.value().toInteger() - from.value(it.key()).toInteger();
        if (by > 0)
            out.insert(it.key(), by);
    }
    return out;
}

} // namespace

CpuBusyWatch::CpuBusyWatch(Sink sink, Options options)
    : m_sink(std::move(sink))
    , m_options(std::move(options))
{
    m_stop = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_stop)
        return; // not watched: nothing else depends on it
    m_thread = std::jthread([this] { run(); });
}

CpuBusyWatch::~CpuBusyWatch()
{
    if (m_stop)
        ::SetEvent(m_stop);
    if (m_thread.joinable())
        m_thread.join();
    if (m_stop)
        ::CloseHandle(m_stop);
}

bool CpuBusyWatch::stopped(std::chrono::milliseconds wait) const
{
    return ::WaitForSingleObject(m_stop, static_cast<DWORD>(wait.count())) != WAIT_TIMEOUT;
}

void CpuBusyWatch::run()
{
    try {
        const auto totals = [this] { return m_options.context ? m_options.context() : QJsonObject(); };
        const auto bulkBytes = [this] { return m_options.bulkBytes ? m_options.bulkBytes() : 0; };
        const auto isExpectedBusy = [this] { return m_options.expectedBusy && m_options.expectedBusy(); };
        const qint64 every = m_options.every.count();
        int episodes = 0;
        int busyReadings = 0; // in a row
        int samples = 0; // of this episode, written down
        qint64 beganAt = 0, beganCpu = 0, writtenAt = 0; // the busy readings' start; the last time written down
        ProcessIo beganIo {};
        QJsonObject beganTotals, lastTotals = totals();
        qint64 lastAt = awakeMs(), lastCpu = processMs();
        ProcessIo lastIo = processIo();
        WriteWindow writeWindow(m_options.writeWindow.count());
        writeWindow.push(lastAt, lastIo.writeBytes, lastIo.readBytes, bulkBytes());
        int writeEpisodes = 0;
        qint64 writeLoggedAt = 0;
        bool anomalyFired = false;

        for (;;) {
            if (stopped(m_options.every))
                return;
            const qint64 at = awakeMs(), cpu = processMs();
            const ProcessIo io = processIo();
            const QJsonObject nowTotals = totals();
            writeWindow.push(at, io.writeBytes, io.readBytes, bulkBytes());
            bool sampledStacks = false;
            // Slept through (the clock stood still): no reading, and nothing ends.
            const bool read = at - lastAt >= every * 9 / 10;
            const bool busy = read && static_cast<double>(cpu - lastCpu) >= m_options.cores * static_cast<double>(at - lastAt);
            const double recentCores = read && at > lastAt
                ? hundredths(static_cast<double>(cpu - lastCpu) / static_cast<double>(at - lastAt))
                : 0.0;
            if (read && busy) {
                if (busyReadings++ == 0) {
                    beganAt = lastAt;
                    beganCpu = lastCpu;
                    beganIo = lastIo;
                    beganTotals = lastTotals;
                    samples = 0;
                }
                const bool first = busyReadings == m_options.readings;
                if (first)
                    ++episodes;
                if (episodes <= m_options.episodes && busyReadings >= m_options.readings
                    && (first || at - writtenAt >= m_options.again.count())) {
                    writtenAt = at;
                    ++samples;
                    SYSTEM_INFO system {};
                    ::GetSystemInfo(&system);
                    const std::uint64_t dWrite = io.writeBytes >= beganIo.writeBytes ? io.writeBytes - beganIo.writeBytes : 0;
                    const std::uint64_t dRead = io.readBytes >= beganIo.readBytes ? io.readBytes - beganIo.readBytes : 0;
                    m_sink(QStringLiteral("cpu-busy"), {{QStringLiteral("episode"), episodes}, {QStringLiteral("sample"), samples},
                        {QStringLiteral("seconds"), (at - beganAt) / 1000},
                        {QStringLiteral("cores"), hundredths(static_cast<double>(cpu - beganCpu) / static_cast<double>(at - beganAt))},
                        {QStringLiteral("processors"), static_cast<qint64>(system.dwNumberOfProcessors)},
                        {QStringLiteral("write_mb"), megabytes(dWrite)},
                        {QStringLiteral("read_mb"), megabytes(dRead)},
                        {QStringLiteral("counted"), grown(beganTotals, nowTotals)}});
                    lookAtThreads(episodes, samples);
                    sampledStacks = true;
                }
            } else if (read) {
                if (busyReadings >= m_options.readings && episodes <= m_options.episodes) {
                    const std::uint64_t dWrite = lastIo.writeBytes >= beganIo.writeBytes ? lastIo.writeBytes - beganIo.writeBytes : 0;
                    const std::uint64_t dRead = lastIo.readBytes >= beganIo.readBytes ? lastIo.readBytes - beganIo.readBytes : 0;
                    m_sink(QStringLiteral("cpu-busy-end"), {{QStringLiteral("episode"), episodes},
                        {QStringLiteral("seconds"), (lastAt - beganAt) / 1000}, {QStringLiteral("cpu_seconds"), (lastCpu - beganCpu) / 1000},
                        {QStringLiteral("write_mb"), megabytes(dWrite)}, {QStringLiteral("read_mb"), megabytes(dRead)},
                        {QStringLiteral("samples"), samples}});
                }
                busyReadings = 0;
            }

            // Rolling disk-write storm detection (catches write amplification
            // even when CPU stays below `m_options.cores`).
            const WriteWindow::Delta wd = writeWindow.delta();
            const bool writeStorm = read && wd.ms > 0
                && WriteWindow::isWriteStorm(wd.writeBytes, wd.readBytes, m_options.writeLogBytes, m_options.writeUnconditionalBytes);
            if (writeStorm && writeEpisodes < m_options.episodes
                && (writeEpisodes == 0 || at - writeLoggedAt >= m_options.again.count())) {
                ++writeEpisodes;
                writeLoggedAt = at;
                m_sink(QStringLiteral("io-write-busy"),
                    {{QStringLiteral("episode"), writeEpisodes}, {QStringLiteral("seconds"), wd.ms / 1000},
                        {QStringLiteral("write_mb"), megabytes(wd.writeBytes)},
                        {QStringLiteral("read_mb"), megabytes(wd.readBytes)},
                        {QStringLiteral("cores"), recentCores},
                        {QStringLiteral("counted"), grown(lastTotals, nowTotals)}});
                if (!sampledStacks) {
                    lookAtThreads(1000 + writeEpisodes, 1, "io-write");
                    sampledStacks = true;
                }
            }

            // Self-protection & proactive alert: at most once per run.
            if (read && !anomalyFired && m_options.onAnomaly) {
                const bool writeAmpAlert = wd.ms > 0
                    && WriteWindow::amplified(wd.writeBytes, wd.readBytes, m_options.writeAlertBytes);
                const bool writeHugeAlert = wd.ms > 0 && wd.writeBytes >= m_options.writeUnconditionalBytes && !isExpectedBusy();
                const bool cpuSustainedAlert = busy && busyReadings >= m_options.readings
                    && m_options.cpuAlertAfter.count() > 0 && (at - beganAt) >= m_options.cpuAlertAfter.count()
                    && !isExpectedBusy();
                if (writeAmpAlert || writeHugeAlert || cpuSustainedAlert) {
                    anomalyFired = true;
                    if (!sampledStacks)
                        lookAtThreads(2000, 1, (writeAmpAlert || writeHugeAlert) ? "io-write-anomaly" : "cpu-anomaly");
                    Anomaly a;
                    if (writeAmpAlert || writeHugeAlert) {
                        a.kind = Anomaly::Kind::DiskWrite;
                        a.seconds = wd.ms / 1000;
                        a.cores = recentCores;
                        a.writeBytes = wd.writeBytes;
                        a.readBytes = wd.readBytes;
                    } else {
                        a.kind = Anomaly::Kind::SustainedCpu;
                        a.seconds = (at - beganAt) / 1000;
                        a.cores = hundredths(static_cast<double>(cpu - beganCpu) / static_cast<double>(at - beganAt));
                        a.writeBytes = io.writeBytes >= beganIo.writeBytes ? io.writeBytes - beganIo.writeBytes : 0;
                        a.readBytes = io.readBytes >= beganIo.readBytes ? io.readBytes - beganIo.readBytes : 0;
                    }
                    m_options.onAnomaly(a);
                }
            }

            // After the look, which took its own time and computed a little itself.
            lastAt = awakeMs();
            lastCpu = processMs();
            lastIo = processIo();
            lastTotals = nowTotals;
        }
    } catch (...) {
        // Never abort the app from the background health watchdog.
    }
}

// The threads that computed the most over `look`, and the calls each is in.
void CpuBusyWatch::lookAtThreads(int episode, int sample, const char* trigger)
{
    struct Thread {
        HANDLE handle = nullptr;
        qint64 before = 0;
        qint64 spent = 0;
    };
    std::vector<Thread> all;
    const DWORD process = ::GetCurrentProcessId();
    const DWORD self = ::GetCurrentThreadId();
    if (const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry {sizeof entry};
        for (BOOL more = ::Thread32First(snapshot, &entry); more; more = ::Thread32Next(snapshot, &entry)) {
            if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self)
                continue;
            if (const HANDLE thread = ::OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION,
                    FALSE, entry.th32ThreadID))
                all.push_back({thread, threadMs(thread), 0});
        }
        ::CloseHandle(snapshot);
    }
    const qint64 from = awakeMs();
    const bool ended = stopped(m_options.look);
    const qint64 over = (std::max<qint64>)(1, awakeMs() - from);
    for (Thread& thread : all)
        thread.spent = ended ? 0 : threadMs(thread.handle) - thread.before;
    std::ranges::sort(all, std::greater(), &Thread::spent);
    const std::size_t most = (std::min<std::size_t>)(all.size(), static_cast<std::size_t>((std::max)(0, m_options.threads)));
    // Each one's calls at a few moments: one moment may be between two pieces of work.
    std::vector<QStringList> seen(most); // a thread's different calls, one text each
    std::vector<QJsonArray> calls(most);
    m_copy.resize(threadcalls::kStackBytes);
    for (int look = 0; look < m_options.looks && !ended; ++look) {
        if (look > 0 && stopped(m_options.between))
            break;
        for (std::size_t i = 0; i < most && all[i].spent > 0; ++i) {
            threadcalls::Frames frames;
            if (!threadcalls::read(all[i].handle, m_copy, frames))
                continue;
            QJsonArray names;
            QString text;
            for (int f = 0; f < (std::min)(frames.count, kFrames); ++f) {
                const QString call = threadcalls::named(frames.at[static_cast<std::size_t>(f)]);
                names.append(call);
                text += call + QLatin1Char('\n');
            }
            if (!seen[i].contains(text)) {
                seen[i].append(text);
                calls[i].append(names);
            }
        }
    }
    for (std::size_t i = 0; i < most && all[i].spent > 0; ++i) {
        QJsonObject details {{QStringLiteral("episode"), episode}, {QStringLiteral("sample"), sample},
            {QStringLiteral("rank"), static_cast<qint64>(i + 1)}, {QStringLiteral("ms"), all[i].spent},
            {QStringLiteral("of_ms"), over}, {QStringLiteral("calls"), calls[i]}};
        if (trigger)
            details.insert(QStringLiteral("trigger"), QString::fromLatin1(trigger));
        if (const QString name = threadcalls::nameOf(all[i].handle); !name.isEmpty())
            details.insert(QStringLiteral("name"), name);
        m_sink(QStringLiteral("cpu-busy-thread"), std::move(details));
    }
    for (const Thread& thread : all)
        ::CloseHandle(thread.handle);
}

} // namespace ws
