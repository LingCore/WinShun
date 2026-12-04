#pragma once

#include <QString>

#include <windows.h>

#include <array>
#include <cstddef>
#include <vector>

// The calls a thread of this program is in, read while it runs on: for the
// diagnostics journal's "ui-stall" (UiStall.h) and "cpu-busy" (CpuBusy.h).
//
// A thread is stopped only for as long as it takes to copy the top of its
// stack: stopped, it may hold a lock that anything else here would wait on
// for good (the heap's, the loader's), so nothing is allocated, looked up or
// logged until it runs again; the walk up the calls is done on the copy.
namespace ws::threadcalls {

inline constexpr std::size_t kStackBytes = 256 * 1024; // of the top of the stack: some hundred calls
inline constexpr int kMaxFrames = 48;

struct Frames {
    std::array<quintptr, kMaxFrames> at {}; // innermost first
    int count = 0;
};

// Up the calls from a thread's registers and a copy of the top of its stack
// (`bytes` from where its stack pointer was). A stack that makes no sense
// ends the walk. Nothing on a processor other than x64.
void walk(const CONTEXT& context, const std::byte* copy, std::size_t bytes, Frames& frames) noexcept;

// Another thread's calls (a handle with THREAD_SUSPEND_RESUME and
// THREAD_GET_CONTEXT). `copy`: kStackBytes at least, made before. False when
// it could not be read: gone, or not x64.
bool read(HANDLE thread, std::vector<std::byte>& copy, Frames& frames) noexcept;

// "Qt6Core.dll+1a2b3c", "win32u.dll+1234 NtUserMessageCall+14" (codeaddress::describe).
QString named(quintptr address);

// The name the program gave the thread ("QSGRenderThread"); empty without one.
QString nameOf(HANDLE thread); // THREAD_QUERY_LIMITED_INFORMATION

} // namespace ws::threadcalls
