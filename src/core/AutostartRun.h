#pragma once

#include <cstddef>
#include <cwctype>
#include <string>
#include <string_view>

namespace ws::autostart {

// The autostart that stands in for the logon task when Task Scheduler will not
// take it (GitHub #52: the name "WinShun" belongs to another account's task on
// this computer, or a policy forbids tasks): the value "WinShun" under
// HKCU\Software\Microsoft\Windows\CurrentVersion\Run, `"<exe>" --background`.
constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupApprovedRunKeyPath[]
    = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
constexpr wchar_t kAppCompatLayersKeyPath[]
    = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers";
constexpr wchar_t kRunValueName[] = L"WinShun";

inline bool equalsIgnoreCaseAscii(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i]))
            return false;
    }
    return true;
}

inline std::wstring_view trimSpaces(std::wstring_view text)
{
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t'))
        text.remove_suffix(1);
    return text;
}

// Strips surrounding whitespace and one matching pair of quotes from a Task
// Scheduler IExecAction::Path value.
inline std::wstring stripTaskPathQuotes(std::wstring_view path)
{
    path = trimSpaces(path);
    if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"') {
        path.remove_prefix(1);
        path.remove_suffix(1);
    }
    return std::wstring(path);
}

// Windows Task Manager / Settings "Startup apps" disables a Run-key entry
// without removing it, writing a 12-byte REG_BINARY value under
// Explorer\StartupApproved\Run whose first byte is odd (0x03, 0x07, ...);
// missing values and even leading bytes (0x02, 0x06) mean enabled.
inline bool startupApprovedEnabled(const unsigned char* data, std::size_t size)
{
    return !data || size == 0 || (data[0] & 1u) == 0;
}

// Fast path for matching a LogonTrigger::UserId against the current user's
// SID or SAM name ("DOMAIN\user"). Empty trigger UserId matches any user.
inline bool triggerUserMatches(std::wstring_view triggerUser, std::wstring_view currentSid, std::wstring_view currentSam)
{
    const std::wstring_view user = trimSpaces(triggerUser);
    if (user.empty())
        return true;
    if (!currentSid.empty() && equalsIgnoreCaseAscii(user, currentSid))
        return true;
    if (!currentSam.empty() && equalsIgnoreCaseAscii(user, currentSam))
        return true;
    return false;
}

// Whether an AppCompatFlags\Layers value contains the RUNASADMIN compatibility
// flag (Windows skips Run-key entries that carry RUNASADMIN).
inline bool hasRunAsAdminLayer(std::wstring_view flags)
{
    std::size_t i = 0;
    while (i < flags.size()) {
        while (i < flags.size() && (flags[i] == L' ' || flags[i] == L'\t'))
            ++i;
        const std::size_t start = i;
        while (i < flags.size() && flags[i] != L' ' && flags[i] != L'\t')
            ++i;
        if (i > start && equalsIgnoreCaseAscii(flags.substr(start, i - start), L"RUNASADMIN"))
            return true;
    }
    return false;
}

inline std::wstring runCommand(const std::wstring& exe)
{
    return L"\"" + exe + L"\" --background";
}

// The program a Run value starts: the quoted path, else up to the first space.
inline std::wstring runCommandProgram(const std::wstring& command)
{
    std::size_t begin = 0;
    while (begin < command.size() && command[begin] == L' ')
        ++begin;
    if (begin >= command.size())
        return {};
    if (command[begin] == L'"') {
        const std::size_t close = command.find(L'"', begin + 1);
        return command.substr(begin + 1, close == std::wstring::npos ? std::wstring::npos : close - begin - 1);
    }
    const std::size_t space = command.find(L' ', begin);
    return command.substr(begin, space == std::wstring::npos ? std::wstring::npos : space - begin);
}

// Whether a Run value starts `exe` (a path compares without regard to case).
inline bool runCommandStarts(const std::wstring& command, const std::wstring& exe)
{
    const std::wstring program = runCommandProgram(command);
    return !program.empty() && equalsIgnoreCaseAscii(program, exe);
}

} // namespace ws::autostart
