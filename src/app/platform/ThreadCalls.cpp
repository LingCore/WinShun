#include "ThreadCalls.h"

#include "CodeAddress.h"

#include <algorithm>
#include <cstring>

namespace ws::threadcalls {

#if defined(_M_X64)

void walk(const CONTEXT& registers, const std::byte* copy, std::size_t bytes, Frames& frames) noexcept
{
    CONTEXT context = registers;
    const DWORD64 from = context.Rsp;
    const DWORD64 delta = reinterpret_cast<DWORD64>(copy) - from;
    const auto inStack = [&](DWORD64 address) { return address >= from && address - from < bytes; };
    const auto inCopy = [&](DWORD64 address) {
        return address >= reinterpret_cast<DWORD64>(copy) && address - reinterpret_cast<DWORD64>(copy) + sizeof(DWORD64) <= bytes;
    };
    // Registers a function may keep its frame in, or have saved for its caller.
    const auto moved = [&] {
        for (DWORD64* value : {&context.Rbx, &context.Rbp, &context.Rsi, &context.Rdi, &context.R12, &context.R13,
                 &context.R14, &context.R15}) {
            if (inStack(*value))
                *value += delta;
        }
    };
    context.Rsp += delta;
    moved();
    // Structured exceptions: nothing in here may need unwinding.
    __try {
        while (frames.count < kMaxFrames && context.Rip && inCopy(context.Rsp)) {
            frames.at[static_cast<std::size_t>(frames.count++)] = context.Rip;
            DWORD64 base = 0;
            if (const PRUNTIME_FUNCTION function = ::RtlLookupFunctionEntry(context.Rip, &base, nullptr)) {
                void* handler = nullptr;
                DWORD64 frame = 0;
                ::RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &handler, &frame, nullptr);
            } else { // a leaf: it has only its return address on the stack
                context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
                context.Rsp += sizeof(DWORD64);
            }
            if (inStack(context.Rsp)) // set from a frame register read off the stack
                context.Rsp += delta;
            moved();
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool read(HANDLE thread, std::vector<std::byte>& copy, Frames& frames) noexcept
{
    if (copy.size() < kStackBytes)
        return false;
    alignas(16) CONTEXT context {};
    context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    std::size_t bytes = 0;
    // Stopped, it may hold the heap's lock: only calls into Windows until it runs again.
    if (::SuspendThread(thread) == static_cast<DWORD>(-1))
        return false;
    MEMORY_BASIC_INFORMATION region {};
    if (::GetThreadContext(thread, &context)
        && ::VirtualQuery(reinterpret_cast<const void*>(context.Rsp), &region, sizeof region)
        && region.State == MEM_COMMIT && !(region.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
        // The committed part of a stack is one region, up to the stack's base.
        const DWORD64 end = reinterpret_cast<DWORD64>(region.BaseAddress) + region.RegionSize;
        bytes = std::min<std::size_t>(kStackBytes, end - context.Rsp);
        std::memcpy(copy.data(), reinterpret_cast<const void*>(context.Rsp), bytes);
    }
    ::ResumeThread(thread);
    if (bytes == 0)
        return false;
    walk(context, copy.data(), bytes, frames);
    return frames.count > 0;
}

#else

void walk(const CONTEXT&, const std::byte*, std::size_t, Frames&) noexcept
{
}

bool read(HANDLE, std::vector<std::byte>&, Frames&) noexcept
{
    return false;
}

#endif

QString named(quintptr address)
{
    std::array<char, 512> text {};
    const std::size_t length = codeaddress::describe(address, text.data(), text.size());
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(length));
}

QString nameOf(HANDLE thread)
{
    using Described = HRESULT(WINAPI*)(HANDLE, PWSTR*); // GetThreadDescription: Windows 10 1607 on
    static const auto described = reinterpret_cast<Described>(
        reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription")));
    QString name;
    if (PWSTR text = nullptr; described && SUCCEEDED(described(thread, &text)) && text) {
        name = QString::fromWCharArray(text);
        ::LocalFree(text);
    }
    return name;
}

} // namespace ws::threadcalls
