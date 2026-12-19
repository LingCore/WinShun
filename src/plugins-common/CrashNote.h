#pragma once

// What a plugin process says on stderr as it dies: why, where (module+offset,
// then the calls that led there) and what it was doing. Win顺 keeps the last
// 20 stderr lines of a plugin that ended on its own and writes them to
// plugins.log, and the diagnostics package carries that file. Before this the
// log held an exit code (c0000005 …) and nothing of where.
//
//   wsplugin::crashnote::install();      // once, first thing in main()
//   wsplugin::crashnote::guardThread();  // first thing in every thread of its own
//   wsplugin::crashnote::doing("…");     // a string literal: what this thread is at
//
// Two ends are written: an unhandled exception (a bad address, a mapped
// file's page that could not be read) and std::terminate (a thread threw and
// nobody caught: the exception's what()). A fast-fail of the C runtime and a
// stack that ran out give nobody a chance to write: the exit code is all
// there is then.
//
// Plain buffers and no allocation on the way out: the process may be in no
// state to ask for memory. The offsets are read with the symbols of that
// version of the plugin (docs/pitfalls/installer-build-and-testing.md, the
// section on crashes, stalls and symbols).

#include "CodeAddress.h" // src/app/platform; its .cpp is built into the plugin

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>

namespace wsplugin::crashnote {

namespace detail {

constexpr DWORD kCppException = 0xE06D7363; // MSVC's throw: std::terminate has it next
constexpr USHORT kFrames = 12; // written
constexpr USHORT kFramesRead = 48; // Windows' own way from an exception to the filter is ten of them

inline thread_local const char* t_doing = nullptr;
inline std::atomic<bool> g_written {false};
inline LPTOP_LEVEL_EXCEPTION_FILTER g_previous = nullptr;

inline void say(const char* text, int length) noexcept
{
    if (length <= 0)
        return;
    DWORD written = 0;
    ::WriteFile(::GetStdHandle(STD_ERROR_HANDLE), text, static_cast<DWORD>(length), &written, nullptr);
}

// One line per fact, each starting with "crash:" so a log search finds them.
inline void write(const char* detail, const EXCEPTION_RECORD* exception) noexcept
{
    if (g_written.exchange(true))
        return; // a second one meanwhile: the first stands
    std::array<char, 700> line {};
    std::array<char, 400> where {};
    const auto out = [&](int length) {
        say(line.data(), (std::min)(length, static_cast<int>(line.size()) - 1));
    };
    if (exception) {
        ws::codeaddress::describe(reinterpret_cast<std::uintptr_t>(exception->ExceptionAddress), where.data(), where.size());
        const auto code = static_cast<unsigned long>(exception->ExceptionCode);
        if (exception->ExceptionCode == EXCEPTION_IN_PAGE_ERROR && exception->NumberParameters >= 3) {
            // The pages of a mapped file that could not be read: a disk or a
            // network place that failed, a file cut short under the mapping.
            out(std::snprintf(line.data(), line.size(),
                "crash: exception %08lx at %s: a page of a mapped file could not be read (status %08llx, address 0x%llx)\n", code,
                where.data(), static_cast<unsigned long long>(exception->ExceptionInformation[2]),
                static_cast<unsigned long long>(exception->ExceptionInformation[1])));
        } else if (exception->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && exception->NumberParameters >= 2) {
            const ULONG_PTR kind = exception->ExceptionInformation[0];
            out(std::snprintf(line.data(), line.size(), "crash: exception %08lx at %s: %s address 0x%llx\n", code, where.data(),
                kind == 0 ? "reading" : kind == 1 ? "writing" : "running", static_cast<unsigned long long>(exception->ExceptionInformation[1])));
        } else {
            out(std::snprintf(line.data(), line.size(), "crash: exception %08lx at %s\n", code, where.data()));
        }
    } else {
        out(std::snprintf(line.data(), line.size(), "crash: terminate: %s\n", detail ? detail : ""));
    }
    out(std::snprintf(line.data(), line.size(), "crash: thread %lu, doing: %s\n", static_cast<unsigned long>(::GetCurrentThreadId()),
        t_doing ? t_doing : "(nothing noted)"));
    std::array<void*, kFramesRead> frames {};
    const USHORT count = ::RtlCaptureStackBackTrace(1, kFramesRead, frames.data(), nullptr); // not this function
    const auto last = frames.begin() + count;
    const auto at = exception ? std::find(frames.begin(), last, exception->ExceptionAddress) : last;
    const auto first = at == last ? frames.begin() : at; // from where it happened on, where that is among them
    for (auto frame = first; frame != last && frame - first < kFrames; ++frame) {
        ws::codeaddress::describe(reinterpret_cast<std::uintptr_t>(*frame), where.data(), where.size());
        out(std::snprintf(line.data(), line.size(), "crash: frame %u %s\n", static_cast<unsigned>(frame - first), where.data()));
    }
}

inline LONG WINAPI onException(EXCEPTION_POINTERS* info) noexcept
{
    const EXCEPTION_RECORD* exception = info ? info->ExceptionRecord : nullptr;
    // A C++ throw nobody caught goes to std::terminate, which writes it; not
    // a stack that ran out either: nothing more fits on it.
    if (exception && exception->ExceptionCode != kCppException && exception->ExceptionCode != EXCEPTION_STACK_OVERFLOW)
        write(nullptr, exception);
    return g_previous ? g_previous(info) : EXCEPTION_CONTINUE_SEARCH;
}

[[noreturn]] inline void onTerminate()
{
    std::array<char, 300> what {};
    if (const std::exception_ptr current = std::current_exception()) {
        try {
            std::rethrow_exception(current);
        } catch (const std::exception& e) {
            std::snprintf(what.data(), what.size(), "%s", e.what());
        } catch (...) {
            std::snprintf(what.data(), what.size(), "an exception that is not a std::exception");
        }
    } else {
        std::snprintf(what.data(), what.size(), "called with no exception in flight");
    }
    write(what.data(), nullptr);
    std::abort();
}

} // namespace detail

// std::set_terminate is per thread with the MSVC runtime: each thread that
// may end in std::terminate installs it.
inline void guardThread()
{
    std::set_terminate(detail::onTerminate);
}

inline void install()
{
    std::array<char, 64> warm {}; // the look-ups' one-time set-up, here rather than on the way out
    ws::codeaddress::describe(reinterpret_cast<std::uintptr_t>(&install), warm.data(), warm.size());
    detail::g_previous = ::SetUnhandledExceptionFilter(detail::onException);
    guardThread();
}

// What this thread is at, as a string literal (only the pointer is kept).
inline void doing(const char* literal) noexcept
{
    detail::t_doing = literal;
}

} // namespace wsplugin::crashnote
