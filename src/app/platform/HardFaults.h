#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <windows.h>

namespace ws::memory {

// This process's hard page faults so far: the ones read from the disk, which
// PROCESS_MEMORY_COUNTERS::PageFaultCount does not tell from those answered
// out of memory. Windows has the number only in its list of all processes
// (SYSTEM_PROCESS_INFORMATION::HardFaultCount, inside winternl.h's
// Reserved1): a few MB and up to ~20 ms with many processes running, so not
// on the GUI thread while a window comes. -1: not told.
inline std::int64_t hardFaults()
{
    using Query = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
    static const auto query = reinterpret_cast<Query>(
        reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    if (!query)
        return -1;
    constexpr ULONG kSystemProcessInformation = 5;
    std::vector<std::byte> buffer(1 << 20);
    ULONG needed = 0;
    while (query(kSystemProcessInformation, buffer.data(), static_cast<ULONG>(buffer.size()), &needed) < 0) {
        if (needed <= buffer.size() || buffer.size() >= (64u << 20))
            return -1;
        buffer.resize(needed + (64u << 10));
    }
    const auto self = static_cast<std::uintptr_t>(::GetCurrentProcessId());
    for (std::size_t at = 0;;) {
        const std::byte* entry = buffer.data() + at;
        std::uintptr_t id = 0;
        std::memcpy(&id, entry + 80, sizeof id); // UniqueProcessId
        if (id == self) {
            ULONG hard = 0;
            std::memcpy(&hard, entry + 16, sizeof hard); // HardFaultCount
            return hard;
        }
        ULONG next = 0;
        std::memcpy(&next, entry, sizeof next); // NextEntryOffset
        if (next == 0)
            return -1;
        at += next;
    }
}

} // namespace ws::memory
