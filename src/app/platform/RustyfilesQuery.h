#pragma once

#include "Win32Util.h"

#include <QByteArray>
#include <QDeadlineTimer>
#include <QtGlobal>

#include <string>

namespace ws::rustyfiles {

// The pipe Rustyfiles tells its state through (GitHub #549; its
// crates/rf-win/src/statepipe.rs): one per user and session, named after the
// user (USERNAME in lower case) and the session, there only while its
// Settings › Advanced › "Let scripts read the open folders" is on.
inline std::wstring statePipeName()
{
    DWORD session = 0;
    ::ProcessIdToSessionId(::GetCurrentProcessId(), &session);
    return L"\\\\.\\pipe\\rustyfiles-state-" + qEnvironmentVariable("USERNAME").toLower().toStdWString() + L'-'
        + std::to_wstring(session);
}

// Its answer (pathtext::rustyfilesWindows reads it): it writes the state to
// each client and closes; nothing is read from the client. `server`: the
// process of a Rustyfiles window seen, which must be the one answering. Its
// interface thread makes the answer (Rustyfiles waits 2 s at most for it), so
// this is asked on the file-manager worker, and given up after `waitMs`.
struct State {
    bool off = false; // no such pipe: the switch is off (or it is older than its pipe)
    QByteArray reply; // empty when it is off, busy, or another program answered
};

inline State state(DWORD server, int waitMs = 800)
{
    if (!server)
        return {};
    const QDeadlineTimer deadline(waitMs);
    const std::wstring name = statePipeName();
    const auto connect = [&] {
        return ::CreateFileW(name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    };
    win32::UniqueHandle pipe(connect());
    // One client at a time: another one (the bar and Ctrl+G at once) is being answered.
    while (!pipe.valid() && ::GetLastError() == ERROR_PIPE_BUSY && !deadline.hasExpired()
        && ::WaitNamedPipeW(name.c_str(), static_cast<DWORD>(qMax<qint64>(1, deadline.remainingTime()))))
        pipe.reset(connect());
    if (!pipe.valid())
        return {.off = ::GetLastError() == ERROR_FILE_NOT_FOUND};
    ULONG answering = 0;
    if (!::GetNamedPipeServerProcessId(pipe.get(), &answering) || answering != server)
        return {};
    win32::UniqueHandle event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.valid())
        return {};
    constexpr qsizetype kMost = 32 << 20; // its selections are part of it, 10,000 paths a pane at most
    QByteArray reply;
    char buffer[64 * 1024];
    for (;;) {
        ::ResetEvent(event.get());
        OVERLAPPED operation {};
        operation.hEvent = event.get();
        DWORD done = 0;
        if (!::ReadFile(pipe.get(), buffer, sizeof buffer, &done, &operation)) {
            DWORD error = ::GetLastError();
            if (error == ERROR_IO_PENDING) {
                if (::WaitForSingleObject(event.get(), static_cast<DWORD>(qMax<qint64>(0, deadline.remainingTime())))
                    != WAIT_OBJECT_0) {
                    ::CancelIoEx(pipe.get(), &operation);
                    ::GetOverlappedResult(pipe.get(), &operation, &done, TRUE);
                    return {};
                }
                error = ::GetOverlappedResult(pipe.get(), &operation, &done, FALSE) ? ERROR_SUCCESS : ::GetLastError();
            }
            // All of it: Rustyfiles flushes the answer, then lets the client go.
            if (error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED)
                break;
            if (error != ERROR_SUCCESS && error != ERROR_MORE_DATA)
                return {};
        }
        reply.append(buffer, done);
        if (reply.size() > kMost || deadline.hasExpired())
            return {};
    }
    return {.reply = reply};
}

} // namespace ws::rustyfiles
