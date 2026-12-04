#include "UiStall.h"

#include "ThreadCalls.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include <tlhelp32.h>

namespace ws {

namespace {

using namespace std::chrono_literals;

constexpr wchar_t kWindowClass[] = L"WinShun.UiStallWatch";
constexpr UINT kAsk = WM_APP;
constexpr auto kAway = 60s; // nobody at the PC: not asked
constexpr int kOtherFrames = 20; // of each other thread: what it waits in, and who asked
constexpr int kMostOthers = 32; // different stacks written down
constexpr qsizetype kPartBytes = 5000; // of the other threads' calls in one entry

// Milliseconds the PC was awake since it started: a wait it slept through is short by this clock.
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

bool away()
{
    LASTINPUTINFO last {sizeof last, 0};
    return ::GetLastInputInfo(&last) && ::GetTickCount() - last.dwTime >= static_cast<DWORD>(std::chrono::milliseconds(kAway).count());
}

using threadcalls::Frames;
using threadcalls::kStackBytes;
using threadcalls::named;

} // namespace

UiStallWatch::UiStallWatch(Sink sink, Options options)
    : m_sink(std::move(sink))
    , m_options(options)
{
    const HINSTANCE instance = ::GetModuleHandleW(nullptr);
    WNDCLASSEXW type {sizeof type};
    type.lpfnWndProc = &UiStallWatch::windowProc;
    type.hInstance = instance;
    type.lpszClassName = kWindowClass;
    ::RegisterClassExW(&type); // again for a second watch: there already
    m_window = ::CreateWindowExW(0, kWindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    m_answered = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_stop = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ::DuplicateHandle(::GetCurrentProcess(), ::GetCurrentThread(), ::GetCurrentProcess(), &m_watched,
        THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
    ULONG_PTR low = 0, high = 0;
    ::GetCurrentThreadStackLimits(&low, &high);
    m_stackTop = high;
    if (!m_window || !m_answered || !m_stop || !m_watched)
        return; // not watched: nothing else depends on it
    ::SetWindowLongPtrW(m_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    m_thread = std::jthread([this] { run(); });
}

UiStallWatch::~UiStallWatch()
{
    if (m_stop)
        ::SetEvent(m_stop);
    if (m_thread.joinable())
        m_thread.join();
    if (m_window)
        ::DestroyWindow(m_window);
    for (const HANDLE handle : {m_watched, m_answered, m_stop}) {
        if (handle)
            ::CloseHandle(handle);
    }
}

LRESULT CALLBACK UiStallWatch::windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == kAsk) {
        if (const auto* watch = reinterpret_cast<const UiStallWatch*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA)))
            ::SetEvent(watch->m_answered);
        return 0;
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

UiStallWatch::Waited UiStallWatch::wait(std::chrono::milliseconds limit) const
{
    const std::array handles {m_stop, m_answered};
    switch (::WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, static_cast<DWORD>(limit.count()))) {
    case WAIT_OBJECT_0 + 1:
        return Waited::Answered;
    case WAIT_TIMEOUT:
        return Waited::Late;
    default:
        return Waited::Stopped;
    }
}

UiStallWatch::Spent UiStallWatch::spent() const
{
    Spent spent;
    FILETIME created, exited, kernel, user;
    if (::GetThreadTimes(m_watched, &created, &exited, &kernel, &user))
        spent.threadMs = milliseconds(kernel, user);
    if (::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user))
        spent.processMs = milliseconds(kernel, user);
    return spent;
}

void UiStallWatch::run()
{
    int stalls = 0;
    for (;;) {
        if (::WaitForSingleObject(m_stop, static_cast<DWORD>(m_options.every.count())) != WAIT_TIMEOUT)
            return;
        if (m_options.onlyWhileUsed && away())
            continue;
        const Spent before = spent();
        const qint64 asked = awakeMs();
        ::ResetEvent(m_answered);
        if (!::PostMessageW(m_window, kAsk, 0, 0))
            continue;
        Waited waited = wait(m_options.late);
        if (waited == Waited::Late && awakeMs() - asked < m_options.late.count() * 9 / 10)
            waited = wait(m_options.late); // slept through: asked for the same time awake
        if (waited == Waited::Stopped)
            return;
        if (waited == Waited::Answered)
            continue;
        const int stall = ++stalls;
        int samples = 0;
        while (waited == Waited::Late) {
            if (stall <= m_options.stalls && samples < m_options.samples) {
                const Spent now = spent();
                const qint64 ms = awakeMs() - asked;
                QJsonObject details = look();
                // Before anything is written: as close to the same moment as can be.
                const QJsonArray others = m_options.others && samples == 0 ? lookAtOthers() : QJsonArray();
                details.insert(QStringLiteral("stall"), stall);
                details.insert(QStringLiteral("sample"), ++samples);
                details.insert(QStringLiteral("ms"), ms);
                details.insert(QStringLiteral("ui_cpu_ms"), now.threadMs - before.threadMs);
                details.insert(QStringLiteral("process_cpu_ms"), now.processMs - before.processMs);
                details.insert(QStringLiteral("busy"), (now.threadMs - before.threadMs) * 2 >= ms);
                m_sink(QStringLiteral("ui-stall"), std::move(details));
                // In parts: the journal takes 8 KB an entry, and a program with a
                // graphics driver in it has some dozens of threads.
                std::vector<QJsonArray> parts;
                qsizetype size = 0;
                for (const QJsonValue thread : others) {
                    const qsizetype bytes = QJsonDocument(thread.toObject()).toJson(QJsonDocument::Compact).size();
                    if (parts.empty() || size + bytes > kPartBytes) {
                        parts.emplace_back();
                        size = 0;
                    }
                    parts.back().append(thread);
                    size += bytes;
                }
                for (std::size_t i = 0; i < parts.size(); ++i) {
                    m_sink(QStringLiteral("ui-stall-threads"), {{QStringLiteral("stall"), stall},
                        {QStringLiteral("part"), static_cast<int>(i + 1)}, {QStringLiteral("of"), static_cast<int>(parts.size())},
                        {QStringLiteral("threads"), parts[i]}});
                }
            }
            waited = wait(m_options.again);
        }
        if (waited == Waited::Stopped)
            return;
        if (stall <= m_options.stalls) {
            m_sink(QStringLiteral("ui-stall-end"), {{QStringLiteral("stall"), stall},
                {QStringLiteral("ms"), awakeMs() - asked}, {QStringLiteral("samples"), samples}});
        }
    }
}

QJsonObject UiStallWatch::look()
{
    QJsonObject details;
#if defined(_M_X64)
    m_copy.resize(kStackBytes); // before the thread is stopped: it may hold the heap's lock then
    alignas(16) CONTEXT context {};
    context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    std::size_t bytes = 0;
    if (::SuspendThread(m_watched) == static_cast<DWORD>(-1))
        return details;
    if (::GetThreadContext(m_watched, &context) && context.Rsp < m_stackTop) {
        bytes = std::min<std::size_t>(kStackBytes, m_stackTop - context.Rsp);
        std::memcpy(m_copy.data(), reinterpret_cast<const void*>(context.Rsp), bytes);
    }
    ::ResumeThread(m_watched);
    if (bytes == 0)
        return details;
    Frames frames;
    threadcalls::walk(context, m_copy.data(), bytes, frames);
    QJsonArray names;
    for (int i = 0; i < frames.count; ++i)
        names.append(named(frames.at[static_cast<std::size_t>(i)]));
    details.insert(QStringLiteral("frames"), names);
#endif
    return details;
}

// The program's other threads, read the same way. The interface's thread
// waiting says only that it waits (for the thread that draws, for a lock):
// what holds it up is in another's calls. Threads in the same calls (a pool
// at rest) are written once, with how many they are.
QJsonArray UiStallWatch::lookAtOthers()
{
    QJsonArray threads;
#if defined(_M_X64)
    struct Other {
        HANDLE thread = nullptr;
        Frames frames;
    };
    std::vector<Other> all;
    const DWORD process = ::GetCurrentProcessId();
    const DWORD self = ::GetCurrentThreadId();
    const DWORD watched = ::GetThreadId(m_watched);
    if (const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry {sizeof entry};
        for (BOOL more = ::Thread32First(snapshot, &entry); more; more = ::Thread32Next(snapshot, &entry)) {
            if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self || entry.th32ThreadID == watched)
                continue;
            if (const HANDLE thread = ::OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION,
                    FALSE, entry.th32ThreadID))
                all.push_back({thread, {}});
        }
        ::CloseHandle(snapshot);
    }
    for (Other& other : all)
        threadcalls::read(other.thread, m_copy, other.frames);
    struct Seen {
        QString calls;
        QJsonArray frames;
        QStringList names;
        int count = 0;
    };
    std::vector<Seen> seen;
    for (const Other& other : all) {
        const QString name = threadcalls::nameOf(other.thread);
        ::CloseHandle(other.thread);
        if (other.frames.count == 0)
            continue;
        QJsonArray frames;
        QString calls;
        for (int i = 0; i < std::min<int>(other.frames.count, kOtherFrames); ++i) {
            const QString call = named(other.frames.at[static_cast<std::size_t>(i)]);
            frames.append(call);
            calls += call + QLatin1Char('\n');
        }
        auto same = std::ranges::find(seen, calls, &Seen::calls);
        if (same == seen.end())
            same = seen.insert(seen.end(), Seen {calls, frames, {}, 0});
        ++same->count;
        if (!name.isEmpty() && !same->names.contains(name))
            same->names.append(name);
    }
    for (const Seen& one : seen) {
        if (threads.size() >= kMostOthers)
            break;
        QJsonObject thread {{QStringLiteral("frames"), one.frames}};
        if (one.count > 1)
            thread.insert(QStringLiteral("count"), one.count);
        if (!one.names.isEmpty())
            thread.insert(QStringLiteral("name"), one.names.join(QLatin1Char(',')));
        threads.append(thread);
    }
#endif
    return threads;
}

} // namespace ws
