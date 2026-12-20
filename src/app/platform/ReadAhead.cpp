#include "ReadAhead.h"

#include "Win32Util.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <thread>
#include <utility>

#include <windows.h>
#include <psapi.h>

namespace ws::readahead {

namespace {

namespace fs = std::filesystem;

std::atomic<std::size_t> g_bytes {0};
std::atomic<int> g_files {0};
std::atomic<int> g_ms {-1};

bool endsWith(const std::wstring& name, std::wstring_view end)
{
    return name.size() >= end.size()
        && ::CompareStringOrdinal(name.data() + name.size() - end.size(), static_cast<int>(end.size()), end.data(),
               static_cast<int>(end.size()), TRUE)
        == CSTR_EQUAL;
}

bool startsWith(const std::wstring& name, std::wstring_view start)
{
    return name.size() >= start.size()
        && ::CompareStringOrdinal(name.data(), static_cast<int>(start.size()), start.data(), static_cast<int>(start.size()), TRUE)
        == CSTR_EQUAL;
}

// What a folder holds, as far as it can be listed. Not by range-for over the
// iterator: that throws when a folder cannot be read, and nothing on the
// reading thread would catch it.
template <class Iterator>
std::vector<fs::path> listed(const fs::path& folder)
{
    std::vector<fs::path> paths;
    std::error_code error;
    for (Iterator at(folder, fs::directory_options::skip_permission_denied, error); at != Iterator {}; at.increment(error))
        paths.push_back(at->path());
    return paths;
}

// The programs of ours already loaded, the program itself with them: the
// loader has mapped them, and read of them only what it needed.
void readLoaded(const std::wstring& folder)
{
    std::array<HMODULE, 512> modules {};
    DWORD bytes = 0;
    if (!::EnumProcessModules(::GetCurrentProcess(), modules.data(), sizeof modules, &bytes))
        return;
    std::vector<WIN32_MEMORY_RANGE_ENTRY> ranges;
    std::size_t total = 0;
    for (std::size_t i = 0; i < std::min<std::size_t>(bytes / sizeof(HMODULE), modules.size()); ++i) {
        std::array<wchar_t, 1024> path {};
        MODULEINFO info {};
        if (!::GetModuleFileNameW(modules[i], path.data(), static_cast<DWORD>(path.size()))
            || !startsWith(path.data(), folder + L'\\')
            || !::GetModuleInformation(::GetCurrentProcess(), modules[i], &info, sizeof info))
            continue;
        ranges.push_back({info.lpBaseOfDll, info.SizeOfImage});
        total += info.SizeOfImage;
    }
    // All in one call: side by side, as far as the disk takes them.
    if (!ranges.empty() && ::PrefetchVirtualMemory(::GetCurrentProcess(), ranges.size(), ranges.data(), 0)) {
        g_bytes += total;
        g_files += static_cast<int>(ranges.size());
    }
}

} // namespace

Files filesOf(const std::wstring& folder)
{
    Files files;
    for (const fs::path& path : listed<fs::directory_iterator>(folder)) {
        const std::wstring name = path.filename().native();
        if (startsWith(name, L"Qt6") && endsWith(name, L".dll"))
            files.images.push_back(path.native());
    }
    for (const wchar_t* part : {L"platforms", L"imageformats", L"sqldrivers", L"qml"}) {
        for (const fs::path& path : listed<fs::recursive_directory_iterator>(fs::path(folder) / part)) {
            if (endsWith(path.native(), L".dll"))
                files.images.push_back(path.native());
        }
    }
    for (const fs::path& path : listed<fs::directory_iterator>(fs::path(folder) / L"fonts")) {
        if (endsWith(path.native(), L".ttf"))
            files.data.push_back(path.native());
    }
    return files;
}

std::size_t read(const std::wstring& path, As as)
{
    const win32::UniqueHandle file(::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, 0, nullptr));
    LARGE_INTEGER size {};
    if (!file.valid() || !::GetFileSizeEx(file.get(), &size) || size.QuadPart <= 0)
        return 0;
    const win32::UniqueHandle section(
        ::CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | (as == As::Image ? SEC_IMAGE : 0), 0, 0, nullptr));
    if (!section.valid())
        return 0;
    const std::unique_ptr<const void, decltype([](const void* view) { ::UnmapViewOfFile(view); })> view(
        ::MapViewOfFile(section.get(), FILE_MAP_READ, 0, 0, 0));
    if (!view)
        return 0;
    // A program takes more room loaded than in its file: as far as the view goes.
    std::size_t bytes = static_cast<std::size_t>(size.QuadPart);
    if (as == As::Image) {
        bytes = 0;
        const auto* const base = static_cast<const std::byte*>(view.get());
        MEMORY_BASIC_INFORMATION part {};
        while (::VirtualQuery(base + bytes, &part, sizeof part) && part.AllocationBase == view.get())
            bytes += part.RegionSize;
    }
    WIN32_MEMORY_RANGE_ENTRY range {const_cast<void*>(view.get()), bytes};
    return ::PrefetchVirtualMemory(::GetCurrentProcess(), 1, &range, 0) ? bytes : 0;
}

void start(std::wstring folder)
{
    // Detached: they hold nothing of the program's, and end with it.
    std::thread([folder = std::move(folder)] {
        const ULONGLONG begun = ::GetTickCount64();
        std::jthread loaded([&folder] { readLoaded(folder); });
        // The rest, each thread the next one: opening a file waits for the disk too.
        const Files files = filesOf(folder);
        std::vector<std::pair<const std::wstring*, As>> all;
        for (const std::wstring& path : files.data) // the font first: the first words need it
            all.emplace_back(&path, As::Data);
        for (const std::wstring& path : files.images)
            all.emplace_back(&path, As::Image);
        std::atomic<std::size_t> next {0};
        {
            std::array<std::jthread, 4> readers;
            for (std::jthread& reader : readers) {
                reader = std::jthread([&all, &next] {
                    for (std::size_t i = next++; i < all.size(); i = next++) {
                        if (all[i].second == As::Image && ::GetModuleHandleW(all[i].first->c_str()))
                            continue; // readLoaded's, or the program came to it first
                        if (const std::size_t bytes = read(*all[i].first, all[i].second)) {
                            g_bytes += bytes;
                            ++g_files;
                        }
                    }
                });
            }
        }
        loaded.join();
        g_ms = static_cast<int>(::GetTickCount64() - begun);
    }).detach();
}

std::optional<Done> done()
{
    const int ms = g_ms;
    return ms < 0 ? std::nullopt : std::optional(Done {g_bytes, g_files, ms});
}

} // namespace ws::readahead
