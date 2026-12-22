// WinShunPluginHost.exe: the process that starts and watches plugin
// processes for Win顺 (the plugin design, §2–3; stage 0's findings in
// docs/pitfalls.md "插件系统"). Win顺 runs elevated and must not start
// plugins itself; it starts this program once with the user's normal
// rights (Explorer's token), and this program starts every plugin with a
// plain CreateProcessW: handle list and a nested job that ends it with
// Win顺 and holds its memory limit (the strict sandbox: a low token,
// mitigation policy and the manifest's limits too), all on the ordinary
// path. No Qt, static C runtime:
// it is the first thing a plugin waits for.
//
//   WinShunPluginHost.exe --pipe <name> --key <key>
//
// It connects to Win顺's named pipe `name` (made by plugin::Runner), says
// hello with `key` and the facts about its own token, then speaks lines:
//
//   Win顺 -> runner     "_ {control message}"     a JSON object, "op" says which:
//                        start   {id, exe, args[], cwd, env[[name,value]…], memoryMB, processes,
//                                 clipboardRead, clipboardWrite, ui, strict, encoding, stdin,
//                                 inProcess}   "tools" | "switches": on a thread here (InProcess.h)
//                        stop    {id}             TerminateJobObject (in process: its input ends)
//                        shutdown                 stop everything and exit
//                       "<id> <line>"             a line for the plugin's stdin
//   runner -> Win顺     "_ {control message}":
//                        hello   {key, pid, …facts…}
//                        started {id, pid, createUs, inProcess} | failed {id, stage, error, cause?, program?}
//                                 (cause: a refused start's, explainDenial)
//                        stderr  {id, text}
//                        exited  {id, code, stderrTail[], overlong}
//                        log     {text}
//                       "<id> <line>"             a line of the plugin's stdout, as UTF-8
//
// When the pipe breaks (Win顺 gone) it ends every plugin and exits; Win顺's
// job (KILL_ON_JOB_CLOSE) does the same should it not get to.

#include "InProcess.h"
#include "Json.h"
#include "Lite.h"
#include "Sandbox.h"

#include <windows.h>
#include <aclapi.h>
#include <shellapi.h>

#include <atomic>
#include <cstdio>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace ws::plugin;
using lite::Handle;

namespace {

constexpr int kStderrTailLines = 20;

// The pipe to Win顺: overlapped, read by the main thread, written by any.
class Uplink {
public:
    bool open(const std::wstring& name, DWORD* error)
    {
        const std::wstring path = L"\\\\.\\pipe\\" + name;
        for (int attempt = 0; attempt < 50; ++attempt) {
            const HANDLE handle = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION, nullptr);
            if (handle != INVALID_HANDLE_VALUE) {
                DWORD mode = PIPE_READMODE_BYTE | PIPE_WAIT;
                ::SetNamedPipeHandleState(handle, &mode, nullptr, nullptr);
                m_handle.reset(handle);
                m_readEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
                m_writeEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
                return true;
            }
            *error = ::GetLastError();
            if (*error != ERROR_FILE_NOT_FOUND && *error != ERROR_PIPE_BUSY)
                return false;
            ::Sleep(40);
        }
        return false;
    }

    bool send(const std::string& line)
    {
        const std::lock_guard lock(m_writeMutex);
        if (!m_handle.valid() || m_writeBroken)
            return false;
        const std::string text = line + '\n';
        const char* p = text.data();
        std::size_t n = text.size();
        while (n > 0) {
            OVERLAPPED overlapped {};
            overlapped.hEvent = m_writeEvent.get();
            ::ResetEvent(m_writeEvent.get());
            DWORD put = 0;
            if (!::WriteFile(m_handle.get(), p, static_cast<DWORD>(n > (1u << 20) ? (1u << 20) : n), &put, &overlapped)) {
                if (::GetLastError() != ERROR_IO_PENDING || !::GetOverlappedResult(m_handle.get(), &overlapped, &put, TRUE)) {
                    m_writeBroken = true;
                    return false;
                }
            }
            if (put == 0) {
                m_writeBroken = true;
                return false;
            }
            p += put;
            n -= put;
        }
        return true;
    }

    // The next line; nullopt once the pipe is broken. `idle` runs every
    // half second while nothing comes.
    std::optional<std::string> readLine(const std::function<void()>& idle)
    {
        for (;;) {
            if (const std::size_t nl = m_buffer.find('\n'); nl != std::string::npos) {
                std::string line = m_buffer.substr(0, nl);
                m_buffer.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                return line;
            }
            if (m_eof)
                return std::nullopt;
            if (!m_readPending) {
                m_readOverlapped = OVERLAPPED {};
                m_readOverlapped.hEvent = m_readEvent.get();
                ::ResetEvent(m_readEvent.get());
                DWORD got = 0;
                if (::ReadFile(m_handle.get(), m_chunk.data(), static_cast<DWORD>(m_chunk.size()), &got, &m_readOverlapped)) {
                    if (got == 0) {
                        m_eof = true;
                        continue;
                    }
                    m_buffer.append(m_chunk.data(), got);
                    continue;
                }
                if (::GetLastError() != ERROR_IO_PENDING) {
                    m_eof = true;
                    continue;
                }
                m_readPending = true;
            }
            if (::WaitForSingleObject(m_readEvent.get(), 500) != WAIT_OBJECT_0) {
                idle();
                continue;
            }
            DWORD got = 0;
            m_readPending = false;
            if (!::GetOverlappedResult(m_handle.get(), &m_readOverlapped, &got, FALSE) || got == 0) {
                m_eof = true;
                continue;
            }
            m_buffer.append(m_chunk.data(), got);
            if (m_buffer.size() > lite::LineReader::kMaxLine)
                m_eof = true; // a line that never ends: Win顺 would not send one
        }
    }

    void close()
    {
        if (m_handle.valid())
            ::CancelIoEx(m_handle.get(), nullptr);
        if (m_readPending) {
            DWORD unused = 0;
            ::GetOverlappedResult(m_handle.get(), &m_readOverlapped, &unused, TRUE);
            m_readPending = false;
        }
        m_handle.reset();
    }

private:
    Handle m_handle;
    Handle m_readEvent;
    Handle m_writeEvent;
    std::mutex m_writeMutex;
    bool m_writeBroken = false;
    std::string m_buffer;
    std::vector<char> m_chunk = std::vector<char>(64 * 1024);
    bool m_readPending = false;
    OVERLAPPED m_readOverlapped {};
    bool m_eof = false;
};

Uplink g_uplink;

void sendControl(json::Value::Object message)
{
    g_uplink.send("_ " + json::write(json::Value(std::move(message))));
}

void log(const std::string& text)
{
    sendControl({{"op", "log"}, {"text", text}});
}

// A plugin inside this process that will not stop: only ending the host
// ends it (Win顺 sees the pipe break and starts everything again).
[[noreturn]] void giveUp(unsigned long long id, const char* why)
{
    log("plugin " + std::to_string(id) + " runs inside the host and " + why + ": the host ends");
    ::ExitProcess(4);
}

// One plugin process: its job, its three pipes, and the threads that read
// its stdout and stderr and write its stdin. Or a plugin on a thread here
// (`run`): the same pipes, no process, no job.
struct Instance {
    unsigned long long id = 0;
    DWORD pid = 0;
    Handle process;
    Handle job;
    std::shared_ptr<inprocess::Run> run;
    bool closeInput = false; // under `mutex`: the writer then closes stdinWrite, and it returns
    Handle stdinWrite;
    Handle stdoutRead;
    Handle stderrRead;
    UINT codePage = CP_UTF8; // of its stdout
    std::thread outThread, errThread, inThread;
    Handle inEvent; // auto-reset: a line queued
    Handle stopEvent; // manual-reset: the process is gone
    Handle stderrDone; // manual-reset: the stderr thread ended
    std::mutex mutex;
    std::deque<std::string> inQueue;
    std::deque<std::string> stderrTail;
    std::atomic<bool> done {false};

    // `lenient`: for what the runner puts into its own control lines (stderr).
    // Bytes taken as UTF-8 that are not (a batch file's echo, Qt's default
    // message handler, a PowerShell parse error: the ANSI code page) are read
    // as the ANSI code page, else the host drops the line as bad JSON.
    std::string decode(const std::string& line, bool lenient = false) const
    {
        if (codePage == CP_UTF8)
            return !lenient || lite::validUtf8(line) ? line : lite::utf8(lite::wide(line, CP_ACP));
        return lite::utf8(lite::wide(line, codePage));
    }

    void readStdout()
    {
        lite::LineReader reader(stdoutRead.get());
        const std::string prefix = std::to_string(id) + ' ';
        std::string line;
        while (reader.next(line))
            g_uplink.send(prefix + decode(line));
        if (!line.empty() && !reader.overlong())
            g_uplink.send(prefix + decode(line)); // the last line without its newline
        DWORD code = 0;
        if (run) {
            // It closes its output when it returns: done, or about to be.
            if (reader.overlong())
                stopInput();
            if (::WaitForSingleObject(run->done.get(), 10000) != WAIT_OBJECT_0)
                giveUp(id, reader.overlong() ? "wrote a line too long" : "closed its output but goes on");
            code = run->code;
        } else {
            if (reader.overlong())
                ::TerminateJobObject(job.get(), 2);
            // Its stdout is closed: it has exited, or is about to (or keeps
            // running with stdout closed, which is not a plugin: ended then).
            if (::WaitForSingleObject(process.get(), 10000) != WAIT_OBJECT_0) {
                ::TerminateJobObject(job.get(), 3);
                ::WaitForSingleObject(process.get(), 5000);
            }
            ::GetExitCodeProcess(process.get(), &code);
        }
        ::WaitForSingleObject(stderrDone.get(), 500); // the tail, if it is still coming
        json::Value::Array tail;
        {
            const std::lock_guard lock(mutex);
            for (const std::string& s : stderrTail)
                tail.push_back(s);
        }
        sendControl({{"op", "exited"}, {"id", id}, {"code", static_cast<unsigned long>(code)}, {"stderrTail", std::move(tail)},
            {"overlong", reader.overlong()}});
        ::SetEvent(stopEvent.get());
        done = true;
    }

    void readStderr()
    {
        lite::LineReader reader(stderrRead.get());
        std::string line;
        const auto keep = [&](const std::string& text) {
            const std::string decoded = decode(text, true);
            {
                const std::lock_guard lock(mutex);
                stderrTail.push_back(decoded);
                if (stderrTail.size() > kStderrTailLines)
                    stderrTail.pop_front();
            }
            sendControl({{"op", "stderr"}, {"id", id}, {"text", decoded}});
        };
        while (reader.next(line))
            keep(line);
        if (!line.empty())
            keep(line);
        ::SetEvent(stderrDone.get());
    }

    void writeStdin()
    {
        const HANDLE events[] = {stopEvent.get(), inEvent.get()};
        for (;;) {
            const DWORD which = ::WaitForMultipleObjects(2, events, FALSE, INFINITE);
            if (which != WAIT_OBJECT_0 + 1)
                break;
            for (;;) {
                std::string line;
                {
                    const std::lock_guard lock(mutex);
                    if (inQueue.empty()) {
                        if (!closeInput)
                            break;
                        stdinWrite.reset(); // its read ends: it returns
                        return;
                    }
                    line = std::move(inQueue.front());
                    inQueue.pop_front();
                }
                if (!lite::writeAll(stdinWrite.get(), line + '\n'))
                    return; // the process is gone (or stopped reading): nothing more to write
            }
        }
    }

    void queueLine(std::string line)
    {
        {
            const std::lock_guard lock(mutex);
            inQueue.push_back(std::move(line));
        }
        ::SetEvent(inEvent.get());
    }

    // A plugin here: its input ends after what is queued (it returns then).
    void stopInput()
    {
        {
            const std::lock_guard lock(mutex);
            closeInput = true;
        }
        ::SetEvent(inEvent.get());
    }

    // `stop` from Win顺. A plugin here has 5 seconds to return.
    void stop()
    {
        if (!run) {
            ::TerminateJobObject(job.get(), 1);
            return;
        }
        stopInput();
        std::thread([run = run, id = id] {
            if (::WaitForSingleObject(run->done.get(), 5000) != WAIT_OBJECT_0)
                giveUp(id, "did not stop");
        }).detach();
    }

    // False: a plugin here that did not return in time, its threads still
    // using this (the caller leaves it to the end of the process).
    bool end()
    {
        if (run && !done) {
            stopInput();
            if (::WaitForSingleObject(run->done.get(), 2000) != WAIT_OBJECT_0) {
                for (std::thread* t : {&outThread, &errThread, &inThread}) {
                    if (t->joinable())
                        t->detach();
                }
                return false;
            }
        }
        if (job.valid())
            ::TerminateJobObject(job.get(), 1);
        ::SetEvent(stopEvent.get());
        if (outThread.joinable())
            outThread.join();
        if (errThread.joinable())
            errThread.join();
        if (inThread.joinable())
            inThread.join();
        return true;
    }
};

std::map<unsigned long long, std::unique_ptr<Instance>> g_instances;

// Three anonymous pipes with the child's ends inheritable.
bool makePipe(Handle& ours, Handle& theirs, bool ourEndReads)
{
    SECURITY_ATTRIBUTES inheritable {sizeof inheritable, nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!::CreatePipe(&read, &write, &inheritable, 64 * 1024))
        return false;
    if (ourEndReads) {
        ours.reset(read);
        theirs.reset(write);
    } else {
        ours.reset(write);
        theirs.reset(read);
    }
    return ::SetHandleInformation(ours.get(), HANDLE_FLAG_INHERIT, 0) != 0;
}

void launched(std::unique_ptr<Instance> instance, DWORD pid, long long createUs, bool inProcess)
{
    Instance* raw = instance.get();
    raw->outThread = std::thread([raw] { raw->readStdout(); });
    raw->errThread = std::thread([raw] { raw->readStderr(); });
    if (raw->stdinWrite.valid())
        raw->inThread = std::thread([raw] { raw->writeStdin(); });
    const unsigned long long id = raw->id;
    g_instances[id] = std::move(instance);
    sendControl({{"op", "started"}, {"id", id}, {"pid", static_cast<unsigned long>(pid)}, {"createUs", createUs},
        {"inProcess", inProcess}});
}

// The image-load rules a strict plugin's process gets (start()): no program
// or DLL from a network place, none labelled low integrity. Either refuses a
// program with a plain 5, as a security program does.
constexpr DWORD64 kImageLoadRules = PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON
    | PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_LOW_LABEL_ALWAYS_ON;

// The NT status behind the last Win32 error: a 5 is STATUS_ACCESS_DENIED,
// or STATUS_DELETE_PENDING (a file on its way out), among others.
unsigned long lastNtStatus()
{
    using Get = LONG(NTAPI*)();
    static const auto get = reinterpret_cast<Get>(::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "RtlGetLastNtStatus"));
    return get ? static_cast<unsigned long>(get()) : 0;
}

std::string hex(unsigned long value)
{
    char text[16];
    std::snprintf(text, sizeof text, "0x%08lX", value);
    return text;
}

// What Windows says when it would not start a plugin's program (error 5),
// told in plugins.log, and the cause the card gives in words:
//   "permissions"  the file's or folder's permissions do not let the plugin run it
//   "imageRule"    a strict plugin's: our image-load rules above refuse it,
//                  a network place, a low label
//   "deleting"     the file is pending deletion (STATUS_DELETE_PENDING)
//   "blocked"      none of the above: something outside Win顺 stops it, a
//                  security program most often (2026-11-30: a reporter's
//                  screenshot plugin refused at every start for days, other
//                  plugins fine, gone with the next version's file)
struct Denial {
    std::string cause;
    std::string facts;
};

std::optional<bool> accessAllowed(const std::wstring& path, HANDLE impersonation, DWORD desired)
{
    if (!impersonation || path.empty())
        return std::nullopt;
    DWORD needed = 0;
    const SECURITY_INFORMATION what = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    ::GetFileSecurityW(path.c_str(), what, nullptr, 0, &needed);
    if (!needed)
        return std::nullopt;
    std::vector<BYTE> sd(needed);
    if (!::GetFileSecurityW(path.c_str(), what, sd.data(), needed, &needed))
        return std::nullopt;
    GENERIC_MAPPING mapping {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
    PRIVILEGE_SET privileges {};
    DWORD privilegesSize = sizeof privileges;
    DWORD granted = 0;
    BOOL allowed = FALSE;
    if (!::AccessCheck(sd.data(), impersonation, desired, &mapping, &privileges, &privilegesSize, &granted, &allowed))
        return std::nullopt;
    return allowed != FALSE;
}

Denial explainDenial(const std::wstring& exe, const std::wstring& cwd, HANDLE strictToken, unsigned long createStatus)
{
    Denial d;
    std::string& f = d.facts;
    f = "; NT status " + hex(createStatus);

    WIN32_FILE_ATTRIBUTE_DATA data {};
    if (::GetFileAttributesExW(exe.c_str(), GetFileExInfoStandard, &data)) {
        const unsigned long long bytes = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        f += "; the file: " + std::to_string(bytes) + " bytes, attributes " + hex(data.dwFileAttributes);
    } else {
        f += "; the file: error " + std::to_string(::GetLastError());
    }

    wchar_t volume[MAX_PATH] = {};
    bool remote = false;
    if (::GetVolumePathNameW(exe.c_str(), volume, MAX_PATH)) {
        static const char* const kinds[] = {"unknown", "no root", "removable", "fixed", "remote", "optical", "RAM disk"};
        const UINT type = ::GetDriveTypeW(volume);
        remote = type == DRIVE_REMOTE;
        f += std::string(", on a ") + (type < std::size(kinds) ? kinds[type] : "?") + " drive";
    }

    // Its integrity label: "none" is the usual (medium, implied).
    bool low = false;
    {
        std::wstring path = exe;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        PACL sacl = nullptr;
        std::string label = "unreadable";
        if (::GetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, &sacl,
                &descriptor)
            == ERROR_SUCCESS) {
            label = "none";
            for (DWORD i = 0; sacl && i < sacl->AceCount; ++i) {
                void* ace = nullptr;
                if (!::GetAce(sacl, i, &ace) || static_cast<ACE_HEADER*>(ace)->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
                    continue;
                const PSID sid = &static_cast<SYSTEM_MANDATORY_LABEL_ACE*>(ace)->SidStart;
                const DWORD rid = *::GetSidSubAuthority(sid, *::GetSidSubAuthorityCount(sid) - 1);
                low = rid < SECURITY_MANDATORY_MEDIUM_RID;
                label = rid < SECURITY_MANDATORY_LOW_RID ? "untrusted"
                    : rid < SECURITY_MANDATORY_MEDIUM_RID ? "low"
                    : rid < SECURITY_MANDATORY_HIGH_RID   ? "medium"
                                                          : "high";
            }
            ::LocalFree(descriptor);
        }
        f += ", label " + label;
    }

    // Whether the file's (and working folder's) permissions let the plugin's token run it.
    std::optional<bool> mayRun;
    std::optional<bool> cwdMayEnter;
    {
        HANDLE source = strictToken;
        Handle own;
        if (!source) {
            HANDLE token = nullptr;
            if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &token))
                own.reset(token);
            source = own.get();
        }
        HANDLE impersonation = nullptr;
        if (source && ::DuplicateTokenEx(source, TOKEN_QUERY, nullptr, SecurityImpersonation, TokenImpersonation, &impersonation)) {
            const Handle check(impersonation);
            mayRun = accessAllowed(exe, check.get(), FILE_EXECUTE | FILE_READ_DATA);
            if (!cwd.empty())
                cwdMayEnter = accessAllowed(cwd, check.get(), FILE_TRAVERSE);
        }
        f += std::string("; its permissions let the plugin run it: ") + (mayRun ? (*mayRun ? "yes" : "no") : "unknown");
        if (cwdMayEnter == false)
            f += "; its folder lets the plugin enter it: no";
    }

    // Whether it opens as a program is loaded, whether Windows lets an image
    // section be made from it (code integrity, SmartScreen, minifilters), and
    // whether the file system serving it is a network one, as the rule sees
    // it (a drive letter mapped by some cloud drive says "fixed").
    {
        const HANDLE file = ::CreateFileW(exe.c_str(), FILE_EXECUTE | FILE_READ_DATA | SYNCHRONIZE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            FILE_REMOTE_PROTOCOL_INFO protocol {};
            protocol.StructureVersion = 2;
            protocol.StructureSize = sizeof protocol;
            if (::GetFileInformationByHandleEx(file, FileRemoteProtocolInfo, &protocol, sizeof protocol)) {
                remote = true;
                f += ", over a network protocol";
            }
            f += "; it opens: yes";
            const HANDLE section = ::CreateFileMappingW(file, nullptr, PAGE_EXECUTE_READ | SEC_IMAGE, 0, 0, nullptr);
            if (section) {
                ::CloseHandle(section);
                f += "; image section: yes";
            } else {
                const DWORD mapError = ::GetLastError();
                f += "; image section: error " + std::to_string(mapError) + " (NT status " + hex(lastNtStatus()) + ")";
            }
            ::CloseHandle(file);
        } else {
            const DWORD error = ::GetLastError();
            f += "; it opens: error " + std::to_string(error) + " (NT status " + hex(lastNtStatus()) + ")";
        }
    }

    constexpr unsigned long kStatusDeletePending = 0xC0000056UL;
    if (createStatus == kStatusDeletePending)
        d.cause = "deleting";
    else if (mayRun == false || cwdMayEnter == false)
        d.cause = "permissions";
    else if (strictToken && (low || remote))
        d.cause = "imageRule";
    else
        d.cause = "blocked";
    return d;
}

// A plugin that comes with Win顺, on a thread here (InProcess.h). The
// child's ends become its own: it closes them when it returns.
void startInProcess(std::unique_ptr<Instance> instance, const std::string& kind, const std::wstring& exe, const std::wstring& appDir,
    HANDLE in, HANDLE out, HANDLE err)
{
    const unsigned long long id = instance->id;
    // Not inherited by the plugin processes started later.
    for (const HANDLE h : {in, out, err})
        ::SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
    if (!instance->stdinWrite.valid()) {
        ::CloseHandle(in);
        ::CloseHandle(out);
        ::CloseHandle(err);
        sendControl({{"op", "failed"}, {"id", id}, {"stage", "inProcess"}, {"error", static_cast<unsigned long>(ERROR_NOT_SUPPORTED)}});
        return;
    }
    const LARGE_INTEGER started = lite::tick();
    std::string problem;
    unsigned long error = 0;
    instance->run = inprocess::start(kind, exe, appDir, in, out, err, &problem, &error);
    if (!instance->run) {
        log("cannot run " + kind + " inside the host: " + problem);
        // Windows' own code (a "126" for everything hid what was missing).
        sendControl({{"op", "failed"}, {"id", id}, {"stage", "inProcess"},
            {"error", error ? error : static_cast<unsigned long>(ERROR_MOD_NOT_FOUND)}});
        return;
    }
    launched(std::move(instance), ::GetCurrentProcessId(), lite::microsecondsSince(started), true);
}

void start(const json::Value& m)
{
    const unsigned long long id = static_cast<unsigned long long>(m["id"].toInt());
    const auto fail = [&](const char* stage, DWORD error, const std::string& cause = {}, const std::string& program = {}) {
        json::Value::Object message {{"op", "failed"}, {"id", id}, {"stage", stage}, {"error", static_cast<unsigned long>(error)}};
        if (!cause.empty()) {
            message.emplace("cause", cause);
            message.emplace("program", program);
        }
        sendControl(std::move(message));
    };
    if (g_instances.count(id)) {
        fail("id", ERROR_ALREADY_EXISTS);
        return;
    }
    auto instance = std::make_unique<Instance>();
    instance->id = id;
    instance->codePage = m["encoding"].toString() == "oem" ? CP_OEMCP : CP_UTF8;
    instance->inEvent.reset(::CreateEventW(nullptr, FALSE, FALSE, nullptr));
    instance->stopEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    instance->stderrDone.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));

    Handle childStdin, childStdout, childStderr;
    const bool stdinOpen = m["stdin"].toBool(true);
    if (stdinOpen) {
        if (!makePipe(instance->stdinWrite, childStdin, false)) {
            fail("CreatePipe", ::GetLastError());
            return;
        }
    } else {
        // Nothing to read: NUL, not a pipe that is never written (an
        // interpreter may wait on it).
        SECURITY_ATTRIBUTES inheritable {sizeof inheritable, nullptr, TRUE};
        childStdin.reset(::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING, 0, nullptr));
        if (!childStdin.valid()) {
            fail("CreateFile(NUL)", ::GetLastError());
            return;
        }
    }
    if (!makePipe(instance->stdoutRead, childStdout, true) || !makePipe(instance->stderrRead, childStderr, true)) {
        fail("CreatePipe", ::GetLastError());
        return;
    }
    if (const std::string kind = m["inProcess"].toString(); !kind.empty()) {
        std::wstring appDir;
        for (const json::Value& pair : m["env"].toArray()) {
            const json::Value::Array& kv = pair.toArray();
            if (kv.size() == 2 && kv[0].toString() == "WS_APP_DIR")
                appDir = lite::wide(kv[1].toString());
        }
        startInProcess(std::move(instance), kind, lite::wide(m["exe"].toString()), appDir, childStdin.release(),
            childStdout.release(), childStderr.release());
        return;
    }

    const bool strict = m["strict"].toBool();
    sandbox::JobLimits limits;
    limits.memoryMB = static_cast<unsigned>(m["memoryMB"].toInt(512));
    limits.strict = strict;
    limits.processes = m["processes"].toBool();
    limits.clipboardRead = m["clipboardRead"].toBool();
    limits.clipboardWrite = m["clipboardWrite"].toBool();
    limits.ui = m["ui"].toBool();
    DWORD error = 0;
    instance->job = sandbox::makeJob(true, limits, &error);
    if (!instance->job.valid()) {
        fail("CreateJobObject", error);
        return;
    }
    Handle token;
    if (strict) {
        token = sandbox::restrictedToken(SECURITY_MANDATORY_LOW_RID, &error);
        if (!token.valid()) {
            fail("CreateRestrictedToken", error);
            return;
        }
    }

    // The user's environment (ours is the user's: this process runs as the
    // user) plus what Win顺 adds.
    std::vector<std::pair<std::wstring, std::wstring>> extra;
    for (const json::Value& pair : m["env"].toArray()) {
        const json::Value::Array& kv = pair.toArray();
        if (kv.size() == 2)
            extra.emplace_back(lite::wide(kv[0].toString()), lite::wide(kv[1].toString()));
    }
    HANDLE own = nullptr;
    ::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &own);
    const Handle ownToken(own);
    // The elevated runner's (an `elevated` plugin, Win顺 itself elevated) is
    // the same user's environment.
    std::vector<wchar_t> environment = sandbox::environmentFor(ownToken.get(), extra);
    if (const std::wstring qtDir = lite::wide(m["qtDir"].toString()); !qtDir.empty())
        environment = sandbox::withHostQt(environment, qtDir);

    // Only the three standard handles are inherited. A strict plugin gets
    // mitigations too, without PROHIBIT_DYNAMIC_CODE (interpreters generate
    // code).
    SIZE_T size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
    std::vector<char> attributes(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    if (!::InitializeProcThreadAttributeList(list, 2, 0, &size)) {
        fail("InitializeProcThreadAttributeList", ::GetLastError());
        return;
    }
    HANDLE inherited[3] = {childStdin.get(), childStdout.get(), childStderr.get()};
    DWORD64 mitigations[2] = {PROCESS_CREATION_MITIGATION_POLICY_HEAP_TERMINATE_ALWAYS_ON
            | PROCESS_CREATION_MITIGATION_POLICY_BOTTOM_UP_ASLR_ALWAYS_ON
            | PROCESS_CREATION_MITIGATION_POLICY_HIGH_ENTROPY_ASLR_ALWAYS_ON | kImageLoadRules,
        0};
    // UI plugins accept text through the user's input method. Disabling
    // extension points also blocks legacy IMEs; keep that policy for the
    // runner and headless plugins, not for an explicitly permitted UI.
    if (!limits.ui)
        mitigations[0] |= PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON;
    if (!::UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof inherited, nullptr, nullptr)
        || (strict
            && !::UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, mitigations, sizeof mitigations, nullptr, nullptr))) {
        fail("UpdateProcThreadAttribute", ::GetLastError());
        ::DeleteProcThreadAttributeList(list);
        return;
    }
    STARTUPINFOEXW startup {};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = childStdin.get();
    startup.StartupInfo.hStdOutput = childStdout.get();
    startup.StartupInfo.hStdError = childStderr.get();
    startup.lpAttributeList = list;

    const std::wstring exe = lite::wide(m["exe"].toString());
    std::vector<std::wstring> args;
    for (const json::Value& a : m["args"].toArray())
        args.push_back(lite::wide(a.toString()));
    std::wstring line = sandbox::commandLine(exe, args);
    const std::wstring cwd = lite::wide(m["cwd"].toString());
    const DWORD flags = CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT;
    PROCESS_INFORMATION info {};
    const LARGE_INTEGER started = lite::tick();
    BOOL created = FALSE;
    if (strict)
        created = ::CreateProcessAsUserW(token.get(), exe.c_str(), line.data(), nullptr, nullptr, TRUE, flags, environment.data(),
            cwd.empty() ? nullptr : cwd.c_str(), &startup.StartupInfo, &info);
    else
        created = ::CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, flags, environment.data(),
            cwd.empty() ? nullptr : cwd.c_str(), &startup.StartupInfo, &info);
    const DWORD createError = ::GetLastError();
    const unsigned long createStatus = created ? 0 : lastNtStatus();
    const long long createUs = lite::microsecondsSince(started);
    ::DeleteProcThreadAttributeList(list);
    // Our copies of the child's ends go now, or its pipes never break.
    childStdin.reset();
    childStdout.reset();
    childStderr.reset();
    if (!created) {
        // Which program and folder, for plugins.log: a 267 says only that
        // the folder would not do; a 5, who refused (explainDenial).
        Denial denial;
        if (createError == ERROR_ACCESS_DENIED)
            denial = explainDenial(exe, cwd, strict ? token.get() : nullptr, createStatus);
        log("cannot start " + lite::utf8(exe) + " in " + (cwd.empty() ? std::string("(no folder)") : lite::utf8(cwd))
            + ": error " + std::to_string(createError) + denial.facts);
        const std::size_t slash = exe.find_last_of(L"\\/");
        fail(strict ? "CreateProcessAsUserW" : "CreateProcessW", createError, denial.cause,
            lite::utf8(slash == std::wstring::npos ? exe : exe.substr(slash + 1)));
        return;
    }
    instance->process.reset(info.hProcess);
    instance->pid = info.dwProcessId;
    const Handle thread(info.hThread);
    if (!::AssignProcessToJobObject(instance->job.get(), info.hProcess)) {
        const DWORD assignError = ::GetLastError();
        ::TerminateProcess(info.hProcess, 1);
        fail("AssignProcessToJobObject", assignError);
        return;
    }
    ::ResumeThread(info.hThread);

    launched(std::move(instance), info.dwProcessId, createUs, false);
}

void reap()
{
    for (auto it = g_instances.begin(); it != g_instances.end();) {
        if (it->second->done) {
            it->second->end();
            it = g_instances.erase(it);
        } else
            ++it;
    }
}

void shutdown()
{
    for (auto& [id, instance] : g_instances) {
        if (!instance->end())
            instance.release(); // its threads still run: kept until the process ends
    }
    g_instances.clear();
}

void handleControl(const std::string& text)
{
    std::string problem;
    const std::optional<json::Value> message = json::parse(text, &problem);
    if (!message || !message->isObject()) {
        log("bad control message: " + problem);
        return;
    }
    const std::string op = (*message)["op"].toString();
    if (op == "start")
        start(*message);
    else if (op == "stop") {
        const auto it = g_instances.find(static_cast<unsigned long long>((*message)["id"].toInt()));
        if (it != g_instances.end())
            it->second->stop();
    } else if (op == "shutdown") {
        shutdown();
        ::ExitProcess(0);
    } else
        log("unknown op: " + op);
}

int run(int argc, wchar_t** argv)
{
    std::wstring pipe, key;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::wstring(argv[i]) == L"--pipe")
            pipe = argv[++i];
        else if (std::wstring(argv[i]) == L"--key")
            key = argv[++i];
    }
    if (pipe.empty()) {
        std::fputs("usage: WinShunPluginHost.exe --pipe <name> --key <key>  (started by WinShun)\n", stderr);
        return 1;
    }
    DWORD error = 0;
    if (!g_uplink.open(pipe, &error)) {
        std::fprintf(stderr, "cannot open the pipe (error %lu)\n", error);
        return static_cast<int>(error); // Win顺 logs it (Runner::start)
    }
    json::Value facts = sandbox::collectFacts({});
    json::Value::Object hello = facts.toObject();
    hello["op"] = "hello";
    hello["key"] = lite::utf8(key);
    sendControl(std::move(hello));

    for (;;) {
        const std::optional<std::string> line = g_uplink.readLine(reap);
        if (!line)
            break; // Win顺 is gone
        reap();
        if (line->empty())
            continue;
        if (line->front() == '_' && line->size() > 1 && (*line)[1] == ' ') {
            handleControl(line->substr(2));
            continue;
        }
        const std::size_t space = line->find(' ');
        if (space == std::string::npos)
            continue;
        const unsigned long long id = std::strtoull(line->c_str(), nullptr, 10);
        const auto it = g_instances.find(id);
        if (it != g_instances.end() && !it->second->done)
            it->second->queueLine(line->substr(space + 1));
    }
    shutdown();
    g_uplink.close();
    return 0;
}

} // namespace

// A windowed program (no console of its own, ever); the arguments come
// from the command line as wmain would get them.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    int argc = 0;
    wchar_t** argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    const int code = run(argc, argv);
    ::LocalFree(argv);
    return code;
}
