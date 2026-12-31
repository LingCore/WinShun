#include "DocExtractor.h"

#include "ContentScanner.h"
#include "DiagnosticLog.h"

#include <cstring>
#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

namespace ws {

namespace {

constexpr auto kIdleExit = 30s; // an extractor with nothing to read ends after this
constexpr auto kStartWait = 10s; // for an extractor to say it is ready
constexpr auto kRetryStart = 60s; // after one could not be started
constexpr auto kPageTime = 20s; // for one page to be drawn: one of a great many lines takes seconds
// A ceiling, not a reservation: a PDF page with a huge drawing can take over
// a gigabyte while it is read (seen: 1.2 GB for a 94 MB manual).
constexpr std::uint64_t kMaxProcessMemory = 2ull << 30;
// In addition to the text: places, sheet names and the serialized header.
constexpr std::uint64_t kMaxMetadata = doctext::kMaxPlaces * 12 + doctext::kMaxSheets * (2 + 0xFFFF) + 64;

// How long a file may take: more for a larger one (a PDF of hundreds of pages).
std::chrono::milliseconds timeFor(std::uint64_t size)
{
    return std::min<std::chrono::milliseconds>(20s + std::chrono::milliseconds(size / 1024 / 8), 180s);
}

enum class Io { Done, Failed, TimedOut, Cancelled };

// Reads or writes all of `buffer` on the (overlapped) pipe by `deadline`.
Io transfer(bool write, HANDLE pipe, HANDLE event, void* buffer, std::size_t n,
    std::chrono::steady_clock::time_point deadline, const std::function<bool()>& cancelled)
{
    auto* p = static_cast<char*>(buffer);
    std::size_t done = 0;
    while (done < n) {
        OVERLAPPED overlapped {};
        overlapped.hEvent = event;
        ::ResetEvent(event);
        const auto ask = static_cast<DWORD>(std::min<std::size_t>(n - done, 1u << 20));
        const BOOL ok
            = write ? ::WriteFile(pipe, p + done, ask, nullptr, &overlapped) : ::ReadFile(pipe, p + done, ask, nullptr, &overlapped);
        if (!ok && ::GetLastError() != ERROR_IO_PENDING)
            return Io::Failed;
        for (;;) {
            if (::WaitForSingleObject(event, 50) == WAIT_OBJECT_0)
                break;
            const bool stop = cancelled && cancelled();
            if (stop || std::chrono::steady_clock::now() >= deadline) {
                ::CancelIoEx(pipe, &overlapped);
                DWORD ignored = 0;
                ::GetOverlappedResult(pipe, &overlapped, &ignored, TRUE);
                return stop ? Io::Cancelled : Io::TimedOut;
            }
        }
        DWORD moved = 0;
        if (!::GetOverlappedResult(pipe, &overlapped, &moved, FALSE) || moved == 0)
            return Io::Failed;
        done += moved;
    }
    return Io::Done;
}

// Our own token, made into one without administrator rights or privileges,
// at low integrity; objects it creates are its user's and the system's.
win32::UniqueHandle restrictedToken()
{
    HANDLE own = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(),
            TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &own))
        return {};
    const win32::UniqueHandle ownToken(own);

    BYTE administrators[SECURITY_MAX_SID_SIZE];
    BYTE localAdministrator[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof administrators;
    if (!::CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, administrators, &size))
        return {};
    size = sizeof localAdministrator;
    if (!::CreateWellKnownSid(WinLocalAccountAndAdministratorSid, nullptr, localAdministrator, &size))
        return {};
    SID_AND_ATTRIBUTES deny[] = {{administrators, 0}, {localAdministrator, 0}};
    HANDLE restricted = nullptr;
    if (!::CreateRestrictedToken(own, DISABLE_MAX_PRIVILEGE, 2, deny, 0, nullptr, 0, nullptr, &restricted))
        return {};
    win32::UniqueHandle token(restricted);

    BYTE low[SECURITY_MAX_SID_SIZE];
    size = sizeof low;
    if (!::CreateWellKnownSid(WinLowLabelSid, nullptr, low, &size))
        return {};
    TOKEN_MANDATORY_LABEL label {};
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = low;
    if (!::SetTokenInformation(restricted, TokenIntegrityLevel, &label, sizeof label + ::GetLengthSid(low)))
        return {};

    // The default DACL (of what the extractor creates, its process among
    // them): its user and the system. An elevated token's grants only
    // Administrators, which the extractor is not.
    BYTE userBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    BYTE system[SECURITY_MAX_SID_SIZE];
    size = sizeof system;
    DWORD got = 0;
    if (::GetTokenInformation(own, TokenUser, userBuffer, sizeof userBuffer, &got)
        && ::CreateWellKnownSid(WinLocalSystemSid, nullptr, system, &size)) {
        const PSID user = reinterpret_cast<TOKEN_USER*>(userBuffer)->User.Sid;
        BYTE aclBuffer[256];
        auto* acl = reinterpret_cast<PACL>(aclBuffer);
        if (::InitializeAcl(acl, sizeof aclBuffer, ACL_REVISION) && ::AddAccessAllowedAce(acl, ACL_REVISION, GENERIC_ALL, user)
            && ::AddAccessAllowedAce(acl, ACL_REVISION, GENERIC_ALL, system)) {
            TOKEN_DEFAULT_DACL dacl {acl};
            ::SetTokenInformation(restricted, TokenDefaultDacl, &dacl, sizeof dacl);
        }
    }
    return token;
}

// A job that ends its process with WinShun (or when the job is closed),
// caps its memory, lets it start nothing and keeps it to itself.
win32::UniqueHandle sandboxJob()
{
    win32::UniqueHandle job(::CreateJobObjectW(nullptr, nullptr));
    if (!job.valid())
        return {};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS
        | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.ProcessMemoryLimit = kMaxProcessMemory;
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui {};
    ui.UIRestrictionsClass = JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS
        | JOB_OBJECT_UILIMIT_EXITWINDOWS | JOB_OBJECT_UILIMIT_GLOBALATOMS | JOB_OBJECT_UILIMIT_HANDLES
        | JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD | JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS;
    if (!::SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof limits)
        || !::SetInformationJobObject(job.get(), JobObjectBasicUIRestrictions, &ui, sizeof ui))
        return {};
    return job;
}

} // namespace

struct DocExtractor::Process {
    win32::UniqueHandle job; // closing it ends the process
    win32::UniqueHandle process;
    win32::UniqueHandle pipe;
    win32::UniqueHandle event;
    std::chrono::steady_clock::time_point idleSince;
    bool firstRequest = true;

    // A request, with `after` right behind it, and its answer. Anything but
    // Done leaves the pipe in the middle of something: the process is to be
    // ended. `about`: the bytes of the file it is about, for the log.
    Io converse(extractproto::Request request, std::string_view after, std::uint64_t maxPayload, std::uint64_t about,
        std::chrono::milliseconds time, const std::function<bool()>& cancelled, extractproto::Status& status,
        std::string& payload)
    {
        // Distinguish new readers from work on an existing process, without
        // logging file names or one event per document (官网 65d85f0f).
        if (std::exchange(firstRequest, false) && diagnostics::enabled()) {
            static std::atomic<unsigned> starts {0};
            const unsigned count = starts.fetch_add(1, std::memory_order_relaxed) + 1;
            if (count <= 8 || count % 32 == 0) {
                const char* purpose = (request.magic == extractproto::kPagesMagic || request.magic == extractproto::kMemberPagesMagic) ? "pdf-pages"
                    : request.magic == extractproto::kRenderMagic ? "render"
                    : request.magic == extractproto::kPreviewPngMagic ? "preview-png"
                    : request.magic == extractproto::kListMagic || request.magic == extractproto::kMemberMagic ? "archive"
                    : request.magic == extractproto::kTableMagic ? "table" : "text";
                diagnostics::record(QStringLiteral("document-extractor-started"),
                    {{QStringLiteral("purpose"), QString::fromLatin1(purpose)}, {QStringLiteral("starts"), qint64(count)}});
            }
        }
        const auto deadline = std::chrono::steady_clock::now() + time;
        extractproto::ResponseHeader header;
        header.magic = 0;
        Io io = transfer(true, pipe.get(), event.get(), &request, sizeof request, deadline, cancelled);
        if (io == Io::Done && !after.empty())
            io = transfer(true, pipe.get(), event.get(), const_cast<char*>(after.data()), after.size(), deadline, cancelled);
        if (io == Io::Done)
            io = transfer(false, pipe.get(), event.get(), &header, sizeof header, deadline, cancelled);
        if (io == Io::Done && (header.magic != extractproto::kResponseMagic || header.payloadBytes > maxPayload
                                  || header.status > extractproto::Status::Broken))
            io = Io::Failed;
        if (io == Io::Done && header.payloadBytes > 0) {
            payload.resize(static_cast<std::size_t>(header.payloadBytes));
            io = transfer(false, pipe.get(), event.get(), payload.data(), payload.size(), deadline, cancelled);
        }
        if (io == Io::Done) {
            status = header.status;
        } else if (io != Io::Cancelled) {
            DWORD exitCode = STILL_ACTIVE;
            ::WaitForSingleObject(process.get(), 100);
            ::GetExitCodeProcess(process.get(), &exitCode);
            qWarning("WinShun: the document reader %s (exit code 0x%08lx)",
                io == Io::TimedOut ? "took too long" : "stopped", exitCode);
            diagnostics::record(QStringLiteral("document-extractor-error"),
                {{QStringLiteral("reason"), io == Io::TimedOut ? QStringLiteral("timeout") : QStringLiteral("stopped")},
                    {QStringLiteral("file_bytes"), static_cast<qint64>(about)},
                    {QStringLiteral("timeout_ms"), static_cast<qint64>(time.count())},
                    {QStringLiteral("exit_code"), static_cast<qint64>(exitCode)}});
        }
        return io;
    }

    ~Process()
    {
        // Gone, with the file handle it may hold, before this returns: a
        // volume being ejected waits for every handle on it to close.
        if (job.valid())
            ::TerminateJobObject(job.get(), 1);
        if (process.valid())
            ::WaitForSingleObject(process.get(), 5000);
    }
};

DocExtractor::DocExtractor(int maxProcesses, Priority priority, std::uint64_t alone, std::wstring program)
    : m_max(std::max(1, maxProcesses))
    , m_priority(priority)
    , m_codePage(ContentScanner::legacyCodePage())
    , m_alone(alone)
    , m_program(std::move(program))
{
    m_reaper = std::jthread([this](std::stop_token stop) { reap(stop); });
}

DocExtractor::StartFailure DocExtractor::lastStartFailure() const
{
    std::lock_guard lock(m_mutex);
    return m_lastStartFailure;
}

DocExtractor::~DocExtractor()
{
    m_reaper.request_stop();
    m_cv.notify_all();
    if (m_reaper.joinable())
        m_reaper.join();
    std::lock_guard lock(m_mutex);
    m_idle.clear();
}

std::wstring DocExtractor::programPath()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (n < path.size()) {
            path.resize(n);
            break;
        }
        path.resize(path.size() * 2);
    }
    path.resize(path.find_last_of(L'\\') + 1);
    return path + L"WinShunExtract.exe";
}

std::unique_ptr<DocExtractor::Process> DocExtractor::start(StartFailure& failure)
{
    failure = {};
    const std::wstring program = m_program.empty() ? programPath() : m_program;
    const auto recordFailure = [&](const char* step, DWORD err, bool checkMissing = false) -> std::unique_ptr<Process> {
        bool missing = false;
        if (checkMissing) {
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
                missing = true;
            } else {
                const DWORD attrs = ::GetFileAttributesW(program.c_str());
                const DWORD probeErr = attrs == INVALID_FILE_ATTRIBUTES ? ::GetLastError() : 0;
                missing = attrs == INVALID_FILE_ATTRIBUTES
                    && (probeErr == ERROR_FILE_NOT_FOUND || probeErr == ERROR_PATH_NOT_FOUND);
            }
        }
        failure = {step, static_cast<std::uint32_t>(err), missing};
        qWarning("WinShun: document reader (WinShunExtract.exe) did not start (%s, error %lu%s)", step,
            static_cast<unsigned long>(err), missing ? ", missing" : "");
        diagnostics::record(QStringLiteral("document-extractor-start-failed"),
            {{QStringLiteral("step"), QString::fromLatin1(step)},
                {QStringLiteral("error"), static_cast<qint64>(err)},
                {QStringLiteral("missing"), missing}});
        return nullptr;
    };

    static std::atomic<unsigned> counter {0};
    wchar_t name[96];
    std::swprintf(name, std::size(name), L"\\\\.\\pipe\\WinShun.extract.%lu.%u.%llu", ::GetCurrentProcessId(),
        counter.fetch_add(1), static_cast<unsigned long long>(::GetTickCount64()));
    auto p = std::make_unique<Process>();
    p->pipe.reset(::CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 64 * 1024, 64 * 1024, 0,
        nullptr));
    if (!p->pipe.valid())
        return recordFailure("CreateNamedPipeW", ::GetLastError());
    SECURITY_ATTRIBUTES inheritable {sizeof inheritable, nullptr, TRUE};
    win32::UniqueHandle client(
        ::CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, &inheritable, OPEN_EXISTING, 0, nullptr));
    if (!client.valid())
        return recordFailure("CreateFileW", ::GetLastError());
    p->event.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!p->event.valid())
        return recordFailure("CreateEventW", ::GetLastError());
    const win32::UniqueHandle token = restrictedToken();
    if (!token.valid())
        return recordFailure("restrictedToken", ::GetLastError());
    p->job = sandboxJob();
    if (!p->job.valid())
        return recordFailure("sandboxJob", ::GetLastError());

    // Only the pipe is inherited; and mitigations no document reader needs
    // to be without (it generates no code, loads nothing from the network).
    SIZE_T size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
    std::vector<char> attributes(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    if (!::InitializeProcThreadAttributeList(list, 2, 0, &size))
        return recordFailure("InitializeProcThreadAttributeList", ::GetLastError());
    HANDLE inherited = client.get();
    DWORD64 mitigations[2] = {PROCESS_CREATION_MITIGATION_POLICY_HEAP_TERMINATE_ALWAYS_ON
            | PROCESS_CREATION_MITIGATION_POLICY_BOTTOM_UP_ASLR_ALWAYS_ON
            | PROCESS_CREATION_MITIGATION_POLICY_HIGH_ENTROPY_ASLR_ALWAYS_ON
            | PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON
            | PROCESS_CREATION_MITIGATION_POLICY_PROHIBIT_DYNAMIC_CODE_ALWAYS_ON
            | PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON
            | PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_LOW_LABEL_ALWAYS_ON,
        0};
    const bool listed = ::UpdateProcThreadAttribute(
                            list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &inherited, sizeof inherited, nullptr, nullptr)
        && ::UpdateProcThreadAttribute(
            list, 0, PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, mitigations, sizeof mitigations, nullptr, nullptr);
    const DWORD listError = listed ? 0 : ::GetLastError();
    STARTUPINFOEXW startup {};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_FORCEOFFFEEDBACK; // no app-starting cursor for a windowless reader
    startup.lpAttributeList = list;

    const std::size_t slash = program.find_last_of(L"\\/");
    const std::wstring folder = slash == std::wstring::npos ? std::wstring() : program.substr(0, slash);
    wchar_t handle[32];
    std::swprintf(handle, std::size(handle), L"%llx",
        static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(client.get())));
    std::wstring commandLine = L"\"" + program + L"\" --pipe " + handle;
    PROCESS_INFORMATION info {};
    const BOOL created = listed
        && ::CreateProcessAsUserW(token.get(), program.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
            CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
            folder.empty() ? nullptr : folder.c_str(), &startup.StartupInfo, &info);
    const DWORD createError = created ? 0 : ::GetLastError();
    ::DeleteProcThreadAttributeList(list);
    if (!listed)
        return recordFailure("UpdateProcThreadAttribute", listError);
    if (!created)
        return recordFailure("CreateProcessAsUserW", createError, true);
    // Only the child may keep this end. If it exits before Ready, the
    // reader must see the broken pipe immediately, not wait ten seconds.
    client.reset();
    p->process.reset(info.hProcess);
    const win32::UniqueHandle thread(info.hThread);
    if (!::AssignProcessToJobObject(p->job.get(), info.hProcess)) {
        const DWORD err = ::GetLastError();
        ::TerminateProcess(info.hProcess, 1);
        return recordFailure("AssignProcessToJobObject", err);
    }
    // A lower processor priority only. Background mode (disk and memory
    // priority very low too) made no difference to documents read alone, but
    // while the content indexer read other files they took nearly four times
    // as long (93 ms each rather than 25), and one ran past its 20 s
    // (wsbench --extract --sandbox --background, --service --content).
    ::SetPriorityClass(info.hProcess, m_priority == Priority::Background ? IDLE_PRIORITY_CLASS : BELOW_NORMAL_PRIORITY_CLASS);
    ::ResumeThread(info.hThread);

    extractproto::Ready ready;
    ready.magic = 0;
    if (transfer(false, p->pipe.get(), p->event.get(), &ready, sizeof ready, std::chrono::steady_clock::now() + kStartWait,
            {})
            != Io::Done
        || ready.magic != extractproto::kReadyMagic) {
        DWORD exitCode = STILL_ACTIVE;
        ::WaitForSingleObject(p->process.get(), 100);
        ::GetExitCodeProcess(p->process.get(), &exitCode);
        const DWORD err = exitCode != STILL_ACTIVE && exitCode != 0 ? exitCode : 0;
        return recordFailure("Ready", err);
    }
    return p;
}

std::unique_ptr<DocExtractor::Process> DocExtractor::acquire(const std::function<bool()>& cancelled)
{
    std::unique_lock lock(m_mutex);
    for (;;) {
        if (!m_idle.empty()) {
            auto p = std::move(m_idle.back());
            m_idle.pop_back();
            return p;
        }
        if (m_running < m_max) {
            if (std::chrono::steady_clock::now() < m_retryStartAt)
                return nullptr;
            ++m_running;
            lock.unlock();
            StartFailure failure;
            auto p = start(failure);
            lock.lock();
            if (!p) {
                --m_running;
                m_lastStartFailure = failure;
                m_retryStartAt = std::chrono::steady_clock::now() + kRetryStart;
                m_cv.notify_all();
            } else {
                m_lastStartFailure = {};
            }
            return p;
        }
        if (cancelled && cancelled())
            return nullptr;
        m_cv.wait_for(lock, 50ms);
    }
}

void DocExtractor::release(std::unique_ptr<Process> process)
{
    std::lock_guard lock(m_mutex);
    if (process) {
        process->idleSince = std::chrono::steady_clock::now();
        m_idle.push_back(std::move(process));
    } else {
        --m_running;
    }
    m_cv.notify_all();
}

bool DocExtractor::takeAlone(const std::function<bool()>& cancelled)
{
    std::unique_lock lock(m_mutex);
    while (m_aloneBusy) {
        if (cancelled && cancelled())
            return false;
        m_cv.wait_for(lock, 50ms);
    }
    m_aloneBusy = true;
    return true;
}

void DocExtractor::releaseAlone()
{
    {
        std::lock_guard lock(m_mutex);
        m_aloneBusy = false;
    }
    m_cv.notify_all();
}

void DocExtractor::closeIdle()
{
    std::vector<std::unique_ptr<Process>> closing;
    {
        std::lock_guard lock(m_mutex);
        closing.swap(m_idle);
        m_running -= static_cast<int>(closing.size());
    }
    m_cv.notify_all();
}

void DocExtractor::reap(std::stop_token stop)
{
    std::unique_lock lock(m_mutex);
    while (!stop.stop_requested()) {
        m_cv.wait_for(lock, stop, 5s, [] { return false; });
        const auto now = std::chrono::steady_clock::now();
        std::vector<std::unique_ptr<Process>> closing;
        for (auto it = m_idle.begin(); it != m_idle.end();) {
            if (now - (*it)->idleSince >= kIdleExit) {
                closing.push_back(std::move(*it));
                it = m_idle.erase(it);
                --m_running;
            } else {
                ++it;
            }
        }
        if (!closing.empty()) {
            lock.unlock();
            closing.clear(); // ends them
            lock.lock();
        }
    }
}

DocExtractor::Result DocExtractor::extractFile(
    std::wstring_view path, std::int64_t maxBytes, const std::function<bool()>& cancelled)
{
    const win32::UniqueHandle file(::CreateFileW(win32::longPath(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr));
    FILE_BASIC_INFO basic {};
    LARGE_INTEGER size {};
    if (!file.valid() || !::GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof basic)
        || !::GetFileSizeEx(file.get(), &size))
        return {};
    constexpr DWORD kNotHere = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN
        | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if ((basic.FileAttributes & kNotHere) || size.QuadPart <= 0)
        return {};
    if (size.QuadPart > maxBytes) {
        Result result;
        result.large = true;
        return result;
    }
    FILE_IO_PRIORITY_HINT_INFO hint {};
    hint.PriorityHint = IoPriorityHintLow;
    ::SetFileInformationByHandle(file.get(), FileIoPriorityHintInfo, &hint, sizeof hint);
    return extract(file.get(), static_cast<std::uint64_t>(size.QuadPart), cancelled);
}

bool DocExtractor::ask(HANDLE file, std::uint64_t size, std::uint32_t magic, std::uint64_t argument,
    std::uint64_t maxPayload, bool endAfter, const std::function<bool()>& cancelled, extractproto::Status& status,
    std::string& payload, bool& retry, std::string after)
{
    auto p = acquire(cancelled);
    if (!p) {
        retry = true;
        return false;
    }
    HANDLE remote = nullptr;
    if (!::DuplicateHandle(::GetCurrentProcess(), file, p->process.get(), &remote, FILE_GENERIC_READ, FALSE, 0)) {
        release(std::move(p));
        retry = true;
        return false;
    }
    extractproto::Request request;
    request.magic = magic;
    request.codePage = m_codePage;
    request.file = reinterpret_cast<std::uintptr_t>(remote);
    request.fileSize = size;
    request.maxText = argument;
    const Io io = p->converse(request, after, maxPayload, size, timeFor(size), cancelled, status, payload);
    if (io != Io::Done) {
        p.reset(); // in the middle of something: ended, and replaced when needed
        release(nullptr);
        retry = io == Io::Cancelled;
        return false;
    }
    if (endAfter) {
        p.reset();
        release(nullptr);
    } else {
        release(std::move(p));
    }
    return true;
}

DocExtractor::PageReader::~PageReader() = default;

DocExtractor::Opened DocExtractor::openPages(
    std::wstring_view path, const std::vector<std::u16string>& words, const std::function<bool()>& cancelled,
    const std::string& member, std::uint32_t index)
{
    Opened result;
    if (member.size() > extractproto::kMaxMemberPath)
        return result;
    const win32::UniqueHandle file(::CreateFileW(win32::longPath(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr));
    FILE_BASIC_INFO basic {};
    LARGE_INTEGER size {};
    if (!file.valid() || !::GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof basic)
        || !::GetFileSizeEx(file.get(), &size))
        return result;
    constexpr DWORD kNotHere = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN
        | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if ((basic.FileAttributes & kNotHere) || size.QuadPart <= 0)
        return result;
    auto p = acquire(cancelled);
    if (!p) {
        result.retry = true;
        return result;
    }
    release(nullptr); // the reader's from here on: another may be started for the next file
    HANDLE remote = nullptr;
    if (!::DuplicateHandle(::GetCurrentProcess(), file.get(), p->process.get(), &remote, FILE_GENERIC_READ, FALSE, 0)) {
        result.retry = true;
        return result;
    }
    // Someone is looking at what it draws.
    ::SetPriorityClass(p->process.get(), NORMAL_PRIORITY_CLASS);
    std::u16string joined;
    for (const std::u16string& word : words) {
        if ((joined.size() + word.size() + 1) * 2 > extractproto::kMaxWords)
            break;
        joined += word;
        joined += u'\0';
    }
    extractproto::WordsHeader sent;
    sent.bytes = static_cast<std::uint32_t>(joined.size() * 2);
    std::string after(reinterpret_cast<const char*>(&sent), sizeof sent);
    after.append(reinterpret_cast<const char*>(joined.data()), sent.bytes);
    const auto fileSize = static_cast<std::uint64_t>(size.QuadPart);
    extractproto::Request request;
    request.magic = extractproto::kPagesMagic;
    if (!member.empty()) {
        request.magic = extractproto::kMemberPagesMagic;
        request.maxText = index;
        request.codePage = m_codePage;
        const extractproto::MemberPath named {static_cast<std::uint32_t>(member.size())};
        after.append(reinterpret_cast<const char*>(&named), sizeof named);
        after += member;
    }
    request.file = reinterpret_cast<std::uintptr_t>(remote);
    request.fileSize = fileSize;
    std::string payload;
    const Io io = p->converse(request, after, std::uint64_t {extractproto::kMaxPages} * sizeof(extractproto::PageSize), fileSize,
        timeFor(fileSize), cancelled, result.status, payload);
    if (io != Io::Done) {
        result.retry = io == Io::Cancelled;
        return result;
    }
    if (result.status != extractproto::Status::Ok)
        return result;
    std::vector<extractproto::PageSize> sizes(payload.size() / sizeof(extractproto::PageSize));
    std::memcpy(sizes.data(), payload.data(), sizes.size() * sizeof(extractproto::PageSize));
    // The process reads anyone's files: what it says is looked at before it is laid out.
    const auto usable = [](const extractproto::PageSize& s) {
        return s.width >= 1 && s.height >= 1 && s.width <= 200'000 && s.height <= 200'000; // false for a NaN too
    };
    if (sizes.empty() || !std::ranges::all_of(sizes, usable)) {
        result.status = extractproto::Status::Failed;
        return result;
    }
    result.reader.reset(new PageReader);
    result.reader->m_process = std::move(p);
    result.reader->m_fileSize = fileSize;
    result.reader->m_sizes = std::move(sizes);
    return result;
}

std::shared_ptr<const void> DocExtractor::PageReader::draw(
    const extractproto::PagePart& part, const std::function<bool()>& cancelled)
{
    const std::uint64_t bytes = std::uint64_t {part.partWidth} * part.partHeight * 4;
    if (!m_process || bytes == 0 || bytes > std::uint64_t {1} << 30)
        return nullptr;
    const win32::UniqueHandle section(::CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        static_cast<DWORD>(bytes >> 32), static_cast<DWORD>(bytes), nullptr));
    if (!section.valid())
        return nullptr;
    const void* const pixels = ::MapViewOfFile(section.get(), FILE_MAP_READ, 0, 0, static_cast<SIZE_T>(bytes));
    if (!pixels)
        return nullptr;
    std::shared_ptr<const void> view(pixels, [](const void* p) { ::UnmapViewOfFile(p); });
    HANDLE remote = nullptr;
    if (!::DuplicateHandle(::GetCurrentProcess(), section.get(), m_process->process.get(), &remote, FILE_MAP_WRITE, FALSE, 0)) {
        m_process.reset(); // it is gone
        return nullptr;
    }
    extractproto::Request request;
    request.magic = extractproto::kDrawMagic;
    request.file = reinterpret_cast<std::uintptr_t>(remote);
    request.fileSize = bytes;
    extractproto::Status status = extractproto::Status::Failed;
    std::string payload;
    if (m_process->converse(request, {reinterpret_cast<const char*>(&part), sizeof part}, 0, m_fileSize, kPageTime, cancelled,
            status, payload)
        != Io::Done) {
        m_process.reset();
        return nullptr;
    }
    return status == extractproto::Status::Ok ? view : nullptr;
}

std::optional<extractproto::Match> DocExtractor::PageReader::find(
    std::uint32_t from, std::chrono::milliseconds budget, const std::function<bool()>& cancelled)
{
    if (!m_process)
        return std::nullopt;
    extractproto::Request request;
    request.magic = extractproto::kFindMagic;
    request.codePage = static_cast<std::uint32_t>(budget.count());
    request.maxText = from;
    extractproto::Status status = extractproto::Status::Failed;
    extractproto::Match match;
    std::string payload;
    if (m_process->converse(request, {}, sizeof match, m_fileSize, kPageTime, cancelled, status, payload) != Io::Done) {
        m_process.reset();
        return std::nullopt;
    }
    if (status != extractproto::Status::Ok || payload.size() != sizeof match)
        return std::nullopt;
    std::memcpy(&match, payload.data(), sizeof match);
    if (!(match.y >= 0 && match.y <= 1))
        match.y = 0;
    return match;
}

DocExtractor::Rendered DocExtractor::renderFile(
    std::wstring_view path, std::uint32_t largest, const std::function<bool()>& cancelled)
{
    Rendered result;
    const win32::UniqueHandle file(::CreateFileW(win32::longPath(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr));
    FILE_BASIC_INFO basic {};
    LARGE_INTEGER size {};
    if (!file.valid() || !::GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof basic)
        || !::GetFileSizeEx(file.get(), &size))
        return result;
    constexpr DWORD kNotHere = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN
        | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if ((basic.FileAttributes & kNotHere) || size.QuadPart <= 0)
        return result;
    largest = std::min(largest, kLargestPicture);
    std::string payload;
    extractproto::Status status = extractproto::Status::Failed;
    // The process is ended after it: a page of drawings can leave it with
    // hundreds of megabytes, and previews come one at a time.
    if (!ask(file.get(), static_cast<std::uint64_t>(size.QuadPart), extractproto::kRenderMagic, largest,
            sizeof(extractproto::PictureHeader) + std::uint64_t {kLargestPicture} * kLargestPicture * 4, true, cancelled,
            status, payload, result.retry))
        return result;
    result.status = status;
    if (status != extractproto::Status::Ok)
        return result;
    result.status = extractproto::Status::Failed;
    if (payload.size() < sizeof result.size)
        return result;
    std::memcpy(&result.size, payload.data(), sizeof result.size);
    const std::uint64_t bytes = std::uint64_t {result.size.width} * result.size.height * 4;
    if (result.size.width == 0 || result.size.height == 0 || result.size.width > largest || result.size.height > largest
        || payload.size() != sizeof result.size + bytes)
        return result;
    payload.erase(0, sizeof result.size);
    result.bgra = std::move(payload);
    result.status = extractproto::Status::Ok;
    return result;
}

DocExtractor::Listed DocExtractor::listArchive(
    std::wstring_view path, std::chrono::milliseconds budget, const std::function<bool()>& cancelled)
{
    Listed result;
    const win32::UniqueHandle file(::CreateFileW(win32::longPath(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr));
    FILE_BASIC_INFO basic {};
    LARGE_INTEGER size {};
    if (!file.valid() || !::GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof basic)
        || !::GetFileSizeEx(file.get(), &size))
        return result;
    constexpr DWORD kNotHere = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN
        | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if ((basic.FileAttributes & kNotHere) || size.QuadPart <= 0)
        return result;
    std::string payload;
    extractproto::Status status = extractproto::Status::Failed;
    // The process stays for the next one: a list is made of small strings.
    if (!ask(file.get(), static_cast<std::uint64_t>(size.QuadPart), extractproto::kListMagic,
            static_cast<std::uint64_t>(std::max<std::int64_t>(budget.count(), 0)), archiveproto::kMaxPayload, false, cancelled,
            status, payload, result.retry))
        return result;
    result.status = status;
    if (status != extractproto::Status::Ok)
        return result;
    if (auto list = archiveproto::parse(payload))
        result.list = std::move(*list);
    else
        result.status = extractproto::Status::Failed;
    return result;
}

DocExtractor::Member DocExtractor::readArchiveMember(
    std::wstring_view path, const std::string& member, std::optional<std::uint32_t> index, const std::function<bool()>& cancelled)
{
    Member result;
    if (member.empty() || member.size() > extractproto::kMaxMemberPath)
        return result;
    const win32::UniqueHandle file(::CreateFileW(win32::longPath(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr));
    FILE_BASIC_INFO basic {};
    LARGE_INTEGER size {};
    if (!file.valid() || !::GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof basic)
        || !::GetFileSizeEx(file.get(), &size))
        return result;
    constexpr DWORD kNotHere = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN
        | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if ((basic.FileAttributes & kNotHere) || size.QuadPart <= 0)
        return result;
    extractproto::MemberPath named;
    named.bytes = static_cast<std::uint32_t>(member.size());
    std::string after(reinterpret_cast<const char*>(&named), sizeof named);
    after += member;
    std::string payload;
    extractproto::Status status = extractproto::Status::Failed;
    // The process stays for the next one: a member is read into one string.
    const auto magic = index ? extractproto::kMemberMagic : extractproto::kPreviewPngMagic;
    const auto limit = index ? extractproto::kMaxMemberBytes : extractproto::kMaxPreviewPngBytes;
    if (!ask(file.get(), static_cast<std::uint64_t>(size.QuadPart), magic, index.value_or(0),
            limit, false, cancelled, status, payload, result.retry, std::move(after)))
        return result;
    result.status = status;
    if (status == extractproto::Status::Ok)
        result.bytes = std::move(payload);
    return result;
}

DocExtractor::TableResult DocExtractor::extractTableFile(
    std::wstring_view path, std::int64_t maxBytes, const std::function<bool()>& cancelled)
{
    TableResult result;
    const win32::UniqueHandle file(::CreateFileW(win32::longPath(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr));
    FILE_BASIC_INFO basic {};
    LARGE_INTEGER size {};
    if (!file.valid() || !::GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof basic)
        || !::GetFileSizeEx(file.get(), &size))
        return result;
    constexpr DWORD kNotHere = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN
        | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if ((basic.FileAttributes & kNotHere) || size.QuadPart <= 0)
        return result;
    if (size.QuadPart > maxBytes) {
        result.large = true;
        return result;
    }
    FILE_IO_PRIORITY_HINT_INFO hint {};
    hint.PriorityHint = IoPriorityHintLow;
    ::SetFileInformationByHandle(file.get(), FileIoPriorityHintInfo, &hint, sizeof hint);
    const std::uint64_t fileBytes = static_cast<std::uint64_t>(size.QuadPart);
    const bool alone = m_alone > 0 && fileBytes >= m_alone;
    if (alone && !takeAlone(cancelled)) {
        result.retry = true;
        return result;
    }
    const struct Alone {
        DocExtractor* extractor;
        bool on;
        ~Alone()
        {
            if (on)
                extractor->releaseAlone();
        }
    } aloneTaken {this, alone};
    std::string payload;
    extractproto::Status status = extractproto::Status::Failed;
    if (!ask(file.get(), fileBytes, extractproto::kTableMagic, tableproto::kMaxTextBytes, tableproto::kMaxPayload,
            alone, cancelled, status, payload, result.retry))
        return result;
    result.status = status;
    if (status == extractproto::Status::Ok) {
        if (auto wb = tableproto::parse(payload))
            result.workbook = std::move(*wb);
        else
            result.status = extractproto::Status::Failed;
    }
    return result;
}

DocExtractor::Result DocExtractor::extract(HANDLE file, std::uint64_t size, const std::function<bool()>& cancelled)
{
    struct Alone {
        DocExtractor* extractor;
        bool on = false;
        ~Alone()
        {
            if (on)
                extractor->releaseAlone();
        }
    } alone {this};
    const auto read = [&](std::size_t limit, bool large) {
        Result result;
        // Wait before acquiring a process. End it after a large read so its
        // private memory isn't kept for the next file.
        if (large) {
            if ((cancelled && cancelled()) || (!alone.on && !takeAlone(cancelled))) {
                result.retry = true;
                return result;
            }
            alone.on = true;
        }
        std::string payload;
        if (!ask(file, size, extractproto::kRequestMagic, limit, limit + kMaxMetadata, large, cancelled,
                result.status, payload, result.retry))
            return result;
        if (result.status == extractproto::Status::Ok) {
            if (auto text = doctext::deserialize(payload, limit))
                result.text = std::move(*text);
            else
                result.status = extractproto::Status::Failed;
        }
        return result;
    };

    Result first = read(kMaxText, m_alone > 0 && size >= m_alone);
    if (!first.text.truncated || first.text.sheets.empty())
        return first;

    // The file may be tiny on disk. Only a truncated workbook needs a
    // second pass, even for handle-only requests (e.g. a network share).
    // Keep the marked prefix if the larger read runs out of time or memory.
    Result more = read(kMaxWorkbookText, true);
    if (more.retry || more.status == extractproto::Status::Ok)
        return more;
    return first;
}

} // namespace ws
