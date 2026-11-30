#pragma once

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::win32 {

// Move-only owner of a kernel HANDLE.
class UniqueHandle {
public:
    UniqueHandle() noexcept = default;
    explicit UniqueHandle(HANDLE h) noexcept
        : m_handle(h)
    {
    }
    ~UniqueHandle() { reset(); }

    UniqueHandle(UniqueHandle&& other) noexcept
        : m_handle(std::exchange(other.m_handle, nullptr))
    {
    }
    UniqueHandle& operator=(UniqueHandle&& other) noexcept
    {
        if (this != &other) {
            reset();
            m_handle = std::exchange(other.m_handle, nullptr);
        }
        return *this;
    }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    HANDLE get() const noexcept { return m_handle; }
    bool valid() const noexcept { return m_handle != nullptr && m_handle != INVALID_HANDLE_VALUE; }
    void reset(HANDLE h = nullptr) noexcept
    {
        if (valid())
            ::CloseHandle(m_handle);
        m_handle = h;
    }

private:
    HANDLE m_handle = nullptr;
};

// Owner of a FindFirstFile search handle.
class UniqueFind {
public:
    explicit UniqueFind(HANDLE h) noexcept
        : m_handle(h)
    {
    }
    ~UniqueFind()
    {
        if (valid())
            ::FindClose(m_handle);
    }
    UniqueFind(const UniqueFind&) = delete;
    UniqueFind& operator=(const UniqueFind&) = delete;

    HANDLE get() const noexcept { return m_handle; }
    bool valid() const noexcept { return m_handle != INVALID_HANDLE_VALUE; }

private:
    HANDLE m_handle;
};

// Owner of an open registry key.
class UniqueKey {
public:
    UniqueKey() noexcept = default;
    ~UniqueKey()
    {
        if (m_key)
            ::RegCloseKey(m_key);
    }
    UniqueKey(const UniqueKey&) = delete;
    UniqueKey& operator=(const UniqueKey&) = delete;

    HKEY get() const noexcept { return m_key; }
    HKEY* out() noexcept { return &m_key; }

private:
    HKEY m_key = nullptr;
};

// Ordinal, case-insensitive comparison: the same rule NTFS uses for names.
inline bool equalsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    if (a.empty())
        return true;
    return ::CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE)
        == CSTR_EQUAL;
}

// "C:\dir" -> "\\?\C:\dir" so paths longer than MAX_PATH keep working.
std::wstring longPath(std::wstring_view path);

// Expands %VAR% references, e.g. "%WINDIR%\WinSxS".
std::wstring expandEnvironment(std::wstring_view text);

// Current Windows locations, without checking disks or creating directories.
std::wstring knownFolder(const GUID& id);
// Profile plus the redirectable personal folders, for indexing/search priority.
std::vector<std::wstring> userFolders();

// Nobody has used the keyboard or mouse for `quiet`, nothing runs full
// screen (a film, a game, slides) and the computer is on mains power: work
// that can wait may go faster now (the content index's reads, GitHub #52's
// verifications of the chosen folders), or start (the content index's
// rounds when it is built only then). WINSHUN_USER=away or present
// pretends, for testing.
bool userAway(std::chrono::milliseconds quiet = std::chrono::minutes(2));

// A FILETIME as one count of 100-nanosecond intervals since 1601.
inline std::int64_t ticks(const FILETIME& time) noexcept
{
    return static_cast<std::int64_t>((std::uint64_t {time.dwHighDateTime} << 32) | time.dwLowDateTime);
}

} // namespace ws::win32
