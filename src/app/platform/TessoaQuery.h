#pragma once

#include "Win32Util.h"

#include <QByteArray>
#include <QDeadlineTimer>
#include <QStringDecoder>
#include <QStringTokenizer>
#include <QtEndian>

#include <vector>

namespace ws::tessoa {

// Tessoa/Listary.FileAppPlugin.Tessoa public launcher protocol. One
// exchange per connection, off the UI thread. A null string is a failed
// exchange; an empty frame is a real answer, including for an unknown verb.
inline QString query(HWND window, const QByteArray& operation)
{
    DWORD pid = 0;
    if (!window || !::GetWindowThreadProcessId(window, &pid)) return {};
    const QDeadlineTimer deadline(600);
    const std::wstring name = L"\\\\.\\pipe\\tessoa.q." + std::to_wstring(pid);
    const auto connect = [&] {
        return ::CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    };
    win32::UniqueHandle pipe(connect());
    if (!pipe.valid() && ::GetLastError() == ERROR_PIPE_BUSY && ::WaitNamedPipeW(name.c_str(), 300))
        pipe.reset(connect());
    ULONG server = 0;
    if (!pipe.valid() || !::GetNamedPipeServerProcessId(pipe.get(), &server) || server != pid) return {};
    win32::UniqueHandle event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.valid()) return {};
    const auto transfer = [&](char* bytes, DWORD length, bool read) {
        while (length && !deadline.hasExpired()) {
            ::ResetEvent(event.get());
            OVERLAPPED operation {};
            operation.hEvent = event.get();
            DWORD done = 0;
            const BOOL immediate = read ? ::ReadFile(pipe.get(), bytes, length, &done, &operation)
                                        : ::WriteFile(pipe.get(), bytes, length, &done, &operation);
            if (!immediate) {
                if (::GetLastError() != ERROR_IO_PENDING) return false;
                if (::WaitForSingleObject(event.get(), static_cast<DWORD>(deadline.remainingTime())) != WAIT_OBJECT_0) {
                    ::CancelIoEx(pipe.get(), &operation);
                    ::GetOverlappedResult(pipe.get(), &operation, &done, TRUE);
                    return false;
                }
                if (!::GetOverlappedResult(pipe.get(), &operation, &done, FALSE)) return false;
            }
            if (!done || done > length) return false;
            bytes += done;
            length -= done;
        }
        return length == 0;
    };
    QByteArray request = "v 1\nop " + operation + "\nhwnd "
        + QByteArray::number(reinterpret_cast<quintptr>(window)) + '\n';
    quint32 length = qToLittleEndian(static_cast<quint32>(request.size()));
    if (!transfer(reinterpret_cast<char*>(&length), sizeof length, false)
        || !transfer(request.data(), static_cast<DWORD>(request.size()), false)
        || !transfer(reinterpret_cast<char*>(&length), sizeof length, true)) return {};
    length = qFromLittleEndian(length);
    if (length > (1u << 20)) return {};
    QByteArray response(length, Qt::Uninitialized);
    if (!transfer(response.data(), length, true)) return {};
    DWORD currentPid = 0;
    if (!::GetWindowThreadProcessId(window, &currentPid) || currentPid != pid) return {};
    if (!length) return QStringLiteral("");
    QStringDecoder decode(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString text = decode(response);
    if (decode.hasError() || text.contains(QChar::Null)) return {};
    return text;
}

inline bool absolutePath(QStringView path)
{
    return !path.contains(u'\n') && !path.contains(u'\r')
        && ((path.size() >= 3 && path[0].isLetter() && path[1] == u':' && (path[2] == u'\\' || path[2] == u'/'))
            || path.startsWith(u"\\\\"));
}

inline QString currentFolder(HWND window)
{
    const auto path = query(window, QByteArrayLiteral("query-cwd"));
    return absolutePath(path) ? path : QString();
}

struct Tab {
    QString path;
    QChar state; // 'c' current, 'v' visible in another pane, 'b' background
};
struct Listing {
    int api = 0;
    std::vector<Tab> tabs;
};

inline Listing parseTabs(const QString& answer)
{
    if (answer.isNull()) return {};
    if (answer.isEmpty()) return {1, {}}; // only API 1 peers need a second request for query-cwd
    const QStringView text(answer);
    const qsizetype end = text.indexOf(u'\n');
    const QStringView header = end < 0 ? text : text.sliced(0, end);
    if (!header.startsWith(u"api ")) return {};
    bool apiOk = false;
    Listing result;
    result.api = header.sliced(4).toInt(&apiOk);
    if (!apiOk || result.api < 2) return {};
    if (end < 0) return result;
    for (QStringView row : QStringTokenizer(text.sliced(end + 1), u'\n')) {
        if (!row.startsWith(u"tab ")) continue;
        const auto space = row.indexOf(u' ', 4);
        if (space <= 4 || space + 3 >= row.size() || row[space + 2] != u' ') continue;
        bool valid = false;
        (void)row.sliced(4, space - 4).toULongLong(&valid);
        const auto state = row[space + 1];
        const auto path = row.sliced(space + 3); // the rest, including spaces
        if (valid && (state == u'c' || state == u'v' || state == u'b') && absolutePath(path))
            result.tabs.push_back({path.toString(), state});
    }
    return result;
}

inline Listing tabs(HWND window)
{
    return parseTabs(query(window, QByteArrayLiteral("query-tabs")));
}

// Unscoped calls use the configured program. Scoped calls must go through
// navigate(), which checks the live peer rather than its file version.
enum class Target { Manager, Picker };
bool launch(const std::wstring& exe, const std::wstring& path, bool reveal, bool wait = false);
bool navigate(HWND window, const std::wstring& path, bool reveal, Target target = Target::Manager);

} // namespace ws::tessoa
