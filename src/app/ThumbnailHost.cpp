#include "ThumbnailHost.h"

#include "DiagnosticLog.h"
#include "DocExtractor.h"
#include "ShellPixels.h"
#include "ThumbnailProtocol.h"
#include "Win32Util.h"

#include <QDebug>
#include <QDir>
#include <QHash>
#include <QMutex>
#include <QSet>

#include <windows.h>
#include <shlwapi.h>

#include <algorithm>
#include <condition_variable>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws::thumbnailhost {

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kIdleEnd = 60s; // the process ends after this without a thumbnail to make
constexpr auto kWriteWait = 2s; // for it to take a request: past that it is stuck
constexpr auto kRetryStart = 60s; // after it could not be started
constexpr int kWorkers = 3; // what it makes at once (Thumbnails.cpp): that many stuck, it is ended
constexpr int kMostFailures = 20; // a last resort against repeatedly crashing or stuck handlers
constexpr int kStrikes = 2; // its ends with a type's file in the making (no word which), before that type is refused
constexpr std::uint32_t kMaxSide = 2560; // what is taken of a larger thumbnail than asked (BIGGERSIZEOK): Windows' largest cached

// One run of the process: it ends with it.
struct Connection {
    std::uint64_t generation = 0;
    win32::UniqueHandle job; // closing it ends the process
    win32::UniqueHandle pipe; // our end, overlapped
    win32::UniqueHandle writeEvent;
    bool ending = false; // ended by us (idle, close(), stuck): no fault of a handler's
    bool crashTold = false; // it said which handler crashed
    int stuck = 0; // requests it did not answer in time
    std::map<std::uint32_t, QString> making; // the types of the requests not answered yet, by id (callers may have given up)

    ~Connection()
    {
        if (job.valid())
            ::TerminateJobObject(job.get(), 1);
    }
};

struct Pending {
    std::uint64_t generation = 0;
    bool done = false;
    Result result;
};

class Host {
public:
    static Host& instance()
    {
        static Host* const host = new Host; // never destroyed: its threads may outlive everything at exit
        return *host;
    }

    Result make(const QString& path, int px, const std::function<bool()>& cancelled, std::chrono::milliseconds wait);
    void close();

private:
    bool startLocked();
    bool writeLocked(Connection& connection, const QString& path, std::uint32_t id, int px);
    void read(std::shared_ptr<Connection> connection);
    void endLocked(const std::shared_ptr<Connection>& connection); // it ends, by us
    void failedLocked(const std::shared_ptr<Connection>& connection);
    void endedLocked(const std::shared_ptr<Connection>& connection); // it has ended
    void refuseLocked(const QString& type, const QString& why);
    void watchIdle();

    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::shared_ptr<Connection> m_connection;
    std::uint64_t m_generation = 0;
    std::uint32_t m_nextId = 0;
    std::map<std::uint32_t, Pending*> m_pending;
    QSet<QString> m_refused;
    QHash<QString, int> m_strikes;
    int m_failures = 0;
    Clock::time_point m_retryStartAt {};
    Clock::time_point m_lastUse {};
    bool m_watching = false;
};

QString typeOf(const QString& path)
{
    const qsizetype dot = path.lastIndexOf(u'.');
    const qsizetype slash = std::max(path.lastIndexOf(u'\\'), path.lastIndexOf(u'/'));
    return dot > slash ? path.mid(dot + 1).toLower() : QString();
}

bool Host::startLocked()
{
    if (Clock::now() < m_retryStartAt)
        return false;
    if (m_failures >= kMostFailures)
        return false;
    const auto failed = [this](const char* step, DWORD err = ::GetLastError()) {
        m_retryStartAt = Clock::now() + kRetryStart;
        const bool missing = err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
        qWarning().noquote() << u"Thumbnail handlers: their process did not start (%1, error %2%3)"_s
                                    .arg(QLatin1StringView(step))
                                    .arg(err)
                                    .arg(missing ? u", missing"_s : QString());
        diagnostics::record(u"thumbnail-host-start-failed"_s,
            {{u"step"_s, QString::fromLatin1(step)}, {u"error"_s, static_cast<qint64>(err)}, {u"missing"_s, missing}});
        return false;
    };
    static std::atomic<unsigned> counter {0};
    wchar_t name[96];
    std::swprintf(name, std::size(name), L"\\\\.\\pipe\\WinShun.thumbnails.%lu.%u.%llu", ::GetCurrentProcessId(),
        counter.fetch_add(1), static_cast<unsigned long long>(::GetTickCount64()));
    auto connection = std::make_shared<Connection>();
    connection->pipe.reset(::CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 64 * 1024, 1 << 20, 0, nullptr));
    if (!connection->pipe.valid())
        return failed("CreateNamedPipeW");
    // Its end overlapped too: it reads requests while it writes answers.
    SECURITY_ATTRIBUTES inheritable {sizeof inheritable, nullptr, TRUE};
    const win32::UniqueHandle client(::CreateFileW(
        name, GENERIC_READ | GENERIC_WRITE, 0, &inheritable, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
    connection->writeEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    connection->job.reset(::CreateJobObjectW(nullptr, nullptr));
    if (!client.valid() || !connection->writeEvent.valid() || !connection->job.valid())
        return failed("CreateFileW");
    // It ends with WinShun; a handler that takes memory without end is stopped at 2 GB.
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    limits.ProcessMemoryLimit = 2ull << 30;
    if (!::SetInformationJobObject(connection->job.get(), JobObjectExtendedLimitInformation, &limits, sizeof limits))
        return failed("SetInformationJobObject");

    SIZE_T size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> attributes(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    if (!::InitializeProcThreadAttributeList(list, 1, 0, &size))
        return failed("InitializeProcThreadAttributeList");
    HANDLE inherited = client.get(); // only the pipe
    const bool listed
        = ::UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &inherited, sizeof inherited, nullptr, nullptr);
    STARTUPINFOEXW startup {};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_FORCEOFFFEEDBACK; // background work, like the document reader
    startup.lpAttributeList = list;
    const std::wstring program = DocExtractor::programPath();
    const std::wstring folder = program.substr(0, program.find_last_of(L'\\'));
    wchar_t handle[32];
    std::swprintf(handle, std::size(handle), L"%llx", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(client.get())));
    std::wstring commandLine = L"\"" + program + L"\" --thumbnails " + handle;
    PROCESS_INFORMATION info {};
    // With WinShun's own rights (as the handlers had in it): Windows keeps
    // what they make in the user's thumbnail cache. Below normal: a screenful
    // being made does not take the processor from what the user does.
    const BOOL created = listed
        && ::CreateProcessW(program.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
            CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | BELOW_NORMAL_PRIORITY_CLASS, nullptr,
            folder.c_str(), &startup.StartupInfo, &info);
    const DWORD createErr = created ? 0 : ::GetLastError();
    ::DeleteProcThreadAttributeList(list);
    if (!created)
        return failed(listed ? "CreateProcessW" : "UpdateProcThreadAttribute", createErr);
    const win32::UniqueHandle process(info.hProcess);
    const win32::UniqueHandle thread(info.hThread);
    if (!::AssignProcessToJobObject(connection->job.get(), info.hProcess)) {
        const DWORD err = ::GetLastError();
        ::TerminateProcess(info.hProcess, 1);
        return failed("AssignProcessToJobObject", err);
    }
    ::ResumeThread(info.hThread);
    connection->generation = ++m_generation;
    diagnostics::record(u"thumbnail-host-started"_s, {{u"starts"_s, qint64(m_generation)}, {u"failures"_s, m_failures}});
    m_connection = connection;
    std::thread([this, connection] { read(connection); }).detach();
    if (!std::exchange(m_watching, true))
        std::thread([this] { watchIdle(); }).detach();
    return true;
}

bool Host::writeLocked(Connection& connection, const QString& path, std::uint32_t id, int px)
{
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    thumbproto::Request request;
    request.id = id;
    request.size = static_cast<std::uint32_t>(px);
    request.pathChars = static_cast<std::uint32_t>(native.size());
    std::string bytes(sizeof request + native.size() * sizeof(wchar_t), '\0');
    std::memcpy(bytes.data(), &request, sizeof request);
    std::memcpy(bytes.data() + sizeof request, native.data(), native.size() * sizeof(wchar_t));
    OVERLAPPED overlapped {};
    overlapped.hEvent = connection.writeEvent.get();
    ::ResetEvent(overlapped.hEvent);
    DWORD written = 0;
    if (!::WriteFile(connection.pipe.get(), bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, &overlapped)
        && ::GetLastError() != ERROR_IO_PENDING)
        return false;
    if (::WaitForSingleObject(overlapped.hEvent, static_cast<DWORD>(std::chrono::milliseconds(kWriteWait).count())) != WAIT_OBJECT_0) {
        ::CancelIoEx(connection.pipe.get(), &overlapped);
        ::GetOverlappedResult(connection.pipe.get(), &overlapped, &written, TRUE);
        return false;
    }
    return ::GetOverlappedResult(connection.pipe.get(), &overlapped, &written, FALSE) && written == bytes.size();
}

Result Host::make(const QString& path, int px, const std::function<bool()>& cancelled, std::chrono::milliseconds wait)
{
    if (path.isEmpty() || path.size() > static_cast<qsizetype>(thumbproto::kMaxPathChars))
        return {Outcome::None, {}};
    px = std::clamp(px, 1, static_cast<int>(thumbproto::kLargest));
    const QString type = typeOf(path);
    Pending pending;
    std::uint32_t id = 0;
    std::shared_ptr<Connection> connection;
    {
        std::unique_lock lock(m_mutex);
        if (m_refused.contains(type))
            return {Outcome::Refused, {}};
        if (!m_connection && !startLocked())
            return {};
        connection = m_connection;
        id = ++m_nextId == 0 ? ++m_nextId : m_nextId;
        pending.generation = connection->generation;
        m_pending.emplace(id, &pending);
        m_lastUse = Clock::now();
        if (!writeLocked(*connection, path, id, px)) {
            m_pending.erase(id);
            failedLocked(connection);
            endLocked(connection);
            return {};
        }
        connection->making.emplace(id, type);
        const Clock::time_point deadline = Clock::now() + wait;
        while (!pending.done) {
            if (cancelled && cancelled()) {
                m_pending.erase(id);
                return {};
            }
            if (Clock::now() >= deadline) {
                m_pending.erase(id);
                refuseLocked(type, u"did not come back in %1 s"_s.arg(wait.count() / 1000.0, 0, 'g', 3));
                // Its thread is held by it: with all of them so, the process is no use.
                if (++connection->stuck >= kWorkers) {
                    failedLocked(connection);
                    endLocked(connection);
                }
                return {Outcome::Refused, {}};
            }
            m_changed.wait_for(lock, 100ms);
        }
        m_pending.erase(id);
        m_lastUse = Clock::now();
    }
    if (pending.result.outcome == Outcome::Made
        && (pending.result.image.width() > px || pending.result.image.height() > px))
        pending.result.image = pending.result.image.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return std::move(pending.result);
}

void Host::read(std::shared_ptr<Connection> connection)
{
    const win32::UniqueHandle event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    const auto readAll = [&](void* buffer, std::size_t n) {
        auto* p = static_cast<char*>(buffer);
        while (n > 0 && event.valid()) {
            OVERLAPPED overlapped {};
            overlapped.hEvent = event.get();
            ::ResetEvent(event.get());
            DWORD got = 0;
            const auto ask = static_cast<DWORD>(std::min<std::size_t>(n, 1u << 20));
            if ((!::ReadFile(connection->pipe.get(), p, ask, nullptr, &overlapped) && ::GetLastError() != ERROR_IO_PENDING)
                || !::GetOverlappedResult(connection->pipe.get(), &overlapped, &got, TRUE) || got == 0)
                return false;
            p += got;
            n -= got;
        }
        return n == 0;
    };
    for (;;) {
        thumbproto::Answer header;
        if (!readAll(&header, sizeof header) || header.magic != thumbproto::kAnswerMagic)
            break;
        Result result {Outcome::None, {}};
        QString crash; // where its handler crashed: "ugshext.dll+1f479"
        if (header.status == thumbproto::Status::Ok) {
            if (header.width == 0 || header.height == 0 || header.width > kMaxSide || header.height > kMaxSide)
                break;
            QImage image(static_cast<int>(header.width), static_cast<int>(header.height), QImage::Format_ARGB32);
            if (image.isNull() || image.bytesPerLine() != static_cast<qsizetype>(header.width) * 4
                || !readAll(image.bits(), static_cast<std::size_t>(image.sizeInBytes())))
                break;
            result = {Outcome::Made, fromShellPixels(std::move(image))};
        } else if (header.status == thumbproto::Status::Crashed) {
            std::wstring module(std::min(header.moduleChars, thumbproto::kMaxModuleChars), L'\0');
            if (!module.empty() && !readAll(module.data(), module.size() * sizeof(wchar_t)))
                module.clear();
            crash = u"%1 at %2+%3"_s.arg(header.code, 8, 16, QLatin1Char('0'))
                        .arg(module.empty() ? u"?"_s : QString::fromStdWString(module))
                        .arg(header.offset, 0, 16);
            result = {Outcome::Refused, {}};
        } else if (header.status != thumbproto::Status::None) {
            break;
        }
        const std::lock_guard lock(m_mutex);
        const auto it = m_pending.find(header.id);
        Pending* pending = it != m_pending.end() && it->second->generation == connection->generation ? it->second : nullptr;
        const auto making = connection->making.find(header.id);
        const std::optional<QString> type = making != connection->making.end() ? std::optional(making->second) : std::nullopt;
        if (making != connection->making.end())
            connection->making.erase(making);
        if (!crash.isEmpty()) {
            connection->crashTold = true;
            failedLocked(connection); // ending: the next thumbnail starts another
            // Known by its request's id, the caller waiting or not.
            if (type)
                refuseLocked(*type, u"crashed (%1)"_s.arg(crash));
            diagnostics::record(u"thumbnail-handler-crash"_s, {{u"type"_s, type.value_or(QString())}, {u"at"_s, crash}});
        }
        if (pending) {
            pending->result = std::move(result);
            pending->done = true;
            m_changed.notify_all();
        }
        if (!crash.isEmpty())
            break; // it ends now
    }
    const std::lock_guard lock(m_mutex);
    endedLocked(connection);
}

void Host::refuseLocked(const QString& type, const QString& why)
{
    if (m_refused.contains(type))
        return;
    m_refused.insert(type);
    qWarning().noquote() << u"Thumbnail handler for %1 files %2: no more thumbnails of the type this run"_s.arg(
        type.isEmpty() ? u"(no type)"_s : u'.' + type, why);
}

void Host::endLocked(const std::shared_ptr<Connection>& connection)
{
    connection->ending = true;
    ::TerminateJobObject(connection->job.get(), 1); // its reader sees the pipe break
    if (m_connection == connection)
        m_connection.reset();
}

void Host::endedLocked(const std::shared_ptr<Connection>& connection)
{
    failedLocked(connection); // no-op if already disconnected, including normal idle exits
    // What it was making when it went down without a word (a stack overflow,
    // a handler that ended the process itself): any of those types may be to
    // blame. Each gets a strike; it is refused at kStrikes.
    const bool unexplained = !connection->ending && !connection->crashTold;
    QSet<QString> suspects;
    for (const auto& [id, type] : connection->making)
        suspects.insert(type);
    connection->making.clear();
    for (auto& [id, pending] : m_pending) {
        if (pending->generation != connection->generation || pending->done)
            continue;
        pending->result = {};
        pending->done = true;
    }
    if (unexplained && !suspects.isEmpty()) {
        qWarning().noquote() << u"Thumbnail handlers: their process ended unexpectedly while making thumbnails of %1"_s.arg(
            QStringList(suspects.cbegin(), suspects.cend()).join(u", "_s));
        diagnostics::record(u"thumbnail-host-ended"_s, {{u"types"_s, QStringList(suspects.cbegin(), suspects.cend()).join(u',')}});
        for (const QString& type : std::as_const(suspects)) {
            if (++m_strikes[type] >= kStrikes)
                refuseLocked(type, u"was being used each time their process went down"_s);
        }
    }
    m_changed.notify_all();
}

void Host::failedLocked(const std::shared_ptr<Connection>& connection)
{
    if (m_connection != connection)
        return;
    m_connection.reset();
    if (++m_failures == kMostFailures) {
        qWarning("Thumbnail handlers: their process failed %d times this run; no more thumbnails made by them", kMostFailures);
        diagnostics::record(u"thumbnail-host-disabled"_s, {{u"failures"_s, m_failures}});
    }
}

void Host::close()
{
    const std::lock_guard lock(m_mutex);
    if (m_connection)
        endLocked(m_connection);
}

void Host::watchIdle()
{
    std::unique_lock lock(m_mutex);
    for (;;) {
        m_changed.wait_for(lock, 10s);
        if (m_connection && m_pending.empty() && Clock::now() - m_lastUse >= kIdleEnd)
            endLocked(m_connection);
    }
}

} // namespace

Result make(const QString& path, int px, const std::function<bool()>& cancelled, std::chrono::milliseconds wait)
{
    return Host::instance().make(path, px, cancelled, wait);
}

void close()
{
    Host::instance().close();
}

bool typeHasHandler(const QString& path)
{
    const QString type = typeOf(path);
    if (type.isEmpty())
        return false;
    static QMutex mutex;
    static QHash<QString, bool> known;
    {
        const QMutexLocker lock(&mutex);
        if (const auto it = known.constFind(type); it != known.cend())
            return *it;
    }
    const std::wstring extension = L'.' + type.toStdWString();
    bool has = false;
    for (const wchar_t* interfaceId : {L"{e357fccd-a995-4576-b01f-234630154e96}", L"{BB2E617C-0920-11d1-9A0B-00C04FC2D6C1}"}) {
        wchar_t handler[64];
        DWORD size = static_cast<DWORD>(std::size(handler));
        has = has || ::AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_SHELLEXTENSION, extension.c_str(), interfaceId, handler, &size) == S_OK;
    }
    const QMutexLocker lock(&mutex);
    known.insert(type, has);
    return has;
}

} // namespace ws::thumbnailhost
