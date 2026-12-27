#include "Processes.h"

#include "../core/MojibakeName.h"

#include <windows.h>
#include <winternl.h>

#include <dwmapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <cwctype>
#include <memory>
#include <unordered_set>

namespace kill {

namespace {

constexpr NTSTATUS kInfoLengthMismatch = static_cast<NTSTATUS>(0xC0000004L);

struct HandleCloser {
    void operator()(HANDLE h) const
    {
        if (h && h != INVALID_HANDLE_VALUE)
            ::CloseHandle(h);
    }
};
using Handle = std::unique_ptr<void, HandleCloser>;

Handle open(DWORD access, unsigned long pid)
{
    return Handle(::OpenProcess(access, FALSE, pid));
}

std::uint64_t createdAt(HANDLE process)
{
    FILETIME created {}, exited {}, kernel {}, user {};
    if (!::GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    return (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

bool exited(HANDLE process)
{
    return ::WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
}

// Windows stops with a blue screen when it ends (csrss, wininit and the
// like mark themselves so): what Task Manager warns of.
bool critical(unsigned long pid)
{
    const Handle h = open(PROCESS_QUERY_INFORMATION, pid);
    if (!h)
        return false; // then it cannot be ended from here either
    ULONG breaks = 0;
    return ::NtQueryInformationProcess(h.get(), ProcessBreakOnTermination, &breaks, sizeof breaks, nullptr) >= 0 && breaks != 0;
}

// A protected process (PPL: an antivirus, Windows' own services), which not
// even an administrator may end.
bool protectedProcess(HANDLE limited)
{
    PROCESS_PROTECTION_LEVEL_INFORMATION info {};
    return ::GetProcessInformation(limited, ProcessProtectionLevelInfo, &info, sizeof info)
        && info.ProtectionLevel != PROTECTION_LEVEL_NONE;
}

std::wstring_view trimmed(std::wstring_view s)
{
    while (!s.empty() && std::iswspace(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && std::iswspace(s.back()))
        s.remove_suffix(1);
    return s;
}

bool sameText(std::wstring_view a, std::wstring_view b)
{
    return ::CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

// Its children and theirs, each with its creation time. A process whose
// parent's PID is another process's now (the parent ended, the PID was
// given again) is no child of it: one created before the parent is left
// out, as taskkill does.
std::vector<std::pair<unsigned long, std::uint64_t>> descendants(unsigned long root, std::uint64_t rootCreated)
{
    const Handle snap(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snap || snap.get() == INVALID_HANDLE_VALUE)
        return {};
    std::vector<std::pair<DWORD, DWORD>> edges; // (pid, its parent's)
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof entry;
    for (BOOL ok = ::Process32FirstW(snap.get(), &entry); ok; ok = ::Process32NextW(snap.get(), &entry))
        edges.emplace_back(entry.th32ProcessID, entry.th32ParentProcessID);

    const DWORD self = ::GetCurrentProcessId();
    std::vector<std::pair<unsigned long, std::uint64_t>> found {{root, rootCreated}};
    std::unordered_set<unsigned long> seen {root};
    for (std::size_t i = 0; i < found.size(); ++i) {
        const auto [parent, parentCreated] = found[i];
        for (const auto& [pid, ppid] : edges) {
            if (ppid != parent || pid == 0 || pid == self || seen.contains(pid))
                continue;
            const Handle child = open(PROCESS_QUERY_LIMITED_INFORMATION, pid);
            const std::uint64_t created = child ? createdAt(child.get()) : 0;
            if (parentCreated && created && created < parentCreated)
                continue;
            seen.insert(pid);
            found.emplace_back(pid, created);
        }
    }
    found.erase(found.begin());
    return found;
}

// One of the children: true when it is gone (ended now, or before).
bool endChild(unsigned long pid, std::uint64_t started)
{
    const Handle h = open(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, pid);
    if (!h)
        return ::GetLastError() == ERROR_INVALID_PARAMETER;
    if (exited(h.get()) || (started && createdAt(h.get()) != started))
        return true;
    if (critical(pid))
        return false;
    return ::TerminateProcess(h.get(), 1) || exited(h.get());
}

} // namespace

std::vector<Process> snapshot()
{
    std::vector<std::byte> buffer(512 * 1024);
    for (int tries = 0; tries < 8; ++tries) {
        ULONG needed = 0;
        const NTSTATUS status = ::NtQuerySystemInformation(SystemProcessInformation, buffer.data(), static_cast<ULONG>(buffer.size()), &needed);
        if (status == kInfoLengthMismatch) { // more processes than room: again, with room for a few more
            buffer.resize(std::max<std::size_t>(needed + 64 * 1024, buffer.size() * 2));
            continue;
        }
        if (status < 0)
            return {};
        std::vector<Process> all;
        for (std::size_t offset = 0;;) {
            const auto* p = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(buffer.data() + offset);
            Process process;
            process.pid = static_cast<unsigned long>(reinterpret_cast<ULONG_PTR>(p->UniqueProcessId));
            process.name.assign(p->ImageName.Buffer ? p->ImageName.Buffer : L"", p->ImageName.Length / sizeof(wchar_t));
            if (process.name.size() > 4 && sameText(std::wstring_view(process.name).substr(process.name.size() - 4), L".exe"))
                process.name.resize(process.name.size() - 4);
            process.workingSet = p->WorkingSetSize;
            all.push_back(std::move(process));
            if (p->NextEntryOffset == 0)
                break;
            offset += p->NextEntryOffset;
        }
        return all;
    }
    return {};
}

bool isSystemName(std::wstring_view name)
{
    static constexpr std::array<std::wstring_view, 34> kSystem {L"svchost", L"csrss", L"wininit", L"winlogon", L"lsass", L"services",
        L"smss", L"fontdrvhost", L"dwm", L"sihost", L"taskhostw", L"RuntimeBroker", L"conhost", L"ctfmon", L"SearchHost",
        L"StartMenuExperienceHost", L"ShellExperienceHost", L"TextInputHost", L"SecurityHealthService", L"MsMpEng", L"NisSrv",
        L"audiodg", L"dllhost", L"WmiPrvSE", L"spoolsv", L"Memory Compression", L"Registry", L"System", L"Idle", L"LsaIso",
        L"SgrmBroker", L"dasHost", L"WUDFHost", L"backgroundTaskHost"};
    return std::any_of(kSystem.begin(), kSystem.end(), [&](std::wstring_view s) { return sameText(s, name); });
}

std::wstring lower(std::wstring_view text)
{
    if (text.empty())
        return {};
    std::wstring out(text.size(), L'\0');
    const int n = ::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.data(), static_cast<int>(text.size()), out.data(),
        static_cast<int>(out.size()), nullptr, nullptr, 0);
    if (n <= 0)
        return std::wstring(text);
    out.resize(static_cast<std::size_t>(n));
    return out;
}

std::vector<Process> pick(std::vector<Process> all, std::wstring_view text, bool showSystem, std::size_t rows, unsigned long self,
    const std::function<std::wstring(unsigned long pid)>& moreWords)
{
    const std::wstring typed = lower(trimmed(text));
    const bool number = !typed.empty() && std::all_of(typed.begin(), typed.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    unsigned long wanted = 0; // 0 matches nothing: PID 0 is never listed
    if (number && typed.size() <= 10) {
        const unsigned long long value = std::wcstoull(typed.c_str(), nullptr, 10);
        wanted = value <= 0xFFFFFFFFull ? static_cast<unsigned long>(value) : 0;
    }
    // Rank before asking Windows for descriptions. Once the visible
    // rows are full, no later process can displace one of them.
    if (!rows)
        return {};
    if (!number)
        std::stable_sort(all.begin(), all.end(), [](const Process& a, const Process& b) { return a.workingSet > b.workingSet; });
    std::vector<Process> out;
    out.reserve(std::min(rows, all.size()));
    for (Process& p : all) {
        if (p.pid == 0 || p.pid == self)
            continue;
        if (number) {
            if (p.pid != wanted)
                continue;
        } else if (!typed.empty()) {
            if (lower(p.name).find(typed) == std::wstring::npos && (!moreWords || lower(moreWords(p.pid)).find(typed) == std::wstring::npos))
                continue;
        } else if (!showSystem && isSystemName(p.name)) {
            continue;
        }
        out.push_back(std::move(p));
        if (out.size() == rows)
            break;
    }
    return out;
}

static std::wstring imagePath(const Handle& h)
{
    if (!h)
        return {};
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD size = static_cast<DWORD>(path.size());
        if (::QueryFullProcessImageNameW(h.get(), 0, path.data(), &size)) {
            path.resize(size);
            return path;
        }
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || path.size() >= 32768)
            return {};
        path.resize(path.size() * 4);
    }
}

std::wstring pathOf(unsigned long pid)
{
    return imagePath(open(PROCESS_QUERY_LIMITED_INFORMATION, pid));
}

Facts factsOf(unsigned long pid)
{
    Facts facts;
    const Handle limited = open(PROCESS_QUERY_LIMITED_INFORMATION, pid);
    facts.path = imagePath(limited);
    if (limited)
        facts.started = createdAt(limited.get());
    if (const Handle terminate = open(PROCESS_TERMINATE, pid))
        facts.reach = critical(pid) ? Reach::Critical : Reach::Endable;
    else if ((limited && protectedProcess(limited.get())) || runningElevated())
        facts.reach = Reach::Protected;
    else
        facts.reach = Reach::NeedsAdmin;
    return facts;
}

std::unordered_map<unsigned long, std::wstring> windowTitles()
{
    std::unordered_map<unsigned long, std::wstring> titles;
    ::EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            auto& out = *reinterpret_cast<std::unordered_map<unsigned long, std::wstring>*>(param);
            if (!::IsWindowVisible(hwnd) || ::GetWindow(hwnd, GW_OWNER))
                return TRUE;
            DWORD cloaked = 0; // a suspended app's window, one on another virtual desktop's shell
            if (SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
                return TRUE;
            DWORD pid = 0;
            ::GetWindowThreadProcessId(hwnd, &pid);
            if (out.contains(pid)) // the frontmost one is had (the windows come front to back)
                return TRUE;
            // Another process's window: its text is read from Windows, no
            // message is sent (a hung program cannot stall this).
            wchar_t text[512];
            const int n = ::GetWindowTextW(hwnd, text, static_cast<int>(std::size(text)));
            if (n > 0)
                out.emplace(pid, std::wstring(text, static_cast<std::size_t>(n)));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&titles));
    return titles;
}

std::wstring descriptionOf(const std::wstring& path)
{
    if (path.empty())
        return {};
    DWORD ignored = 0;
    const DWORD size = ::GetFileVersionInfoSizeExW(FILE_VER_GET_LOCALISED, path.c_str(), &ignored);
    if (size == 0)
        return {};
    std::vector<std::byte> data(size);
    if (!::GetFileVersionInfoExW(FILE_VER_GET_LOCALISED, path.c_str(), 0, size, data.data()))
        return {};
    struct Translation {
        WORD language;
        WORD codePage;
    };
    std::vector<Translation> tried;
    Translation* listed = nullptr;
    UINT bytes = 0;
    if (::VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&listed), &bytes) && listed)
        tried.assign(listed, listed + bytes / sizeof(Translation));
    tried.push_back({0x0409, 0x04B0}); // what most programs have when they say nothing of it
    tried.push_back({0x0409, 0x04E4});
    tried.push_back({0x0804, 0x04B0});
    for (const Translation& t : tried) {
        wchar_t key[64];
        std::swprintf(key, std::size(key), L"\\StringFileInfo\\%04x%04x\\FileDescription", t.language, t.codePage);
        wchar_t* value = nullptr;
        UINT length = 0;
        if (::VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&value), &length) && value && length > 1) {
            const std::wstring_view text = trimmed(std::wstring_view(value, std::wcslen(value)));
            if (!text.empty())
                return ws::ungarbledName(text);
        }
    }
    return {};
}

bool runningElevated()
{
    // The Administrators group enabled in this process's token: an elevated
    // token. A filtered one (UAC's normal rights), or Win顺's for a plugin
    // with normal rights (the group taken out), has it for deny only.
    static const bool elevated = [] {
        SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
        PSID admins = nullptr;
        if (!::AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins))
            return false;
        BOOL member = FALSE;
        const bool ok = ::CheckTokenMembership(nullptr, admins, &member) != FALSE;
        ::FreeSid(admins);
        return ok && member != FALSE;
    }();
    return elevated;
}

Ending end(unsigned long pid, std::uint64_t started, bool children)
{
    const Handle h = open(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, pid);
    if (!h) {
        const DWORD error = ::GetLastError();
        if (error == ERROR_INVALID_PARAMETER) // no such process
            return {Outcome::Gone};
        if (error == ERROR_ACCESS_DENIED)
            return {Outcome::Denied};
        return {Outcome::Failed, error};
    }
    const std::uint64_t created = createdAt(h.get());
    if (exited(h.get()) || (started && created && created != started))
        return {Outcome::Gone};
    if (critical(pid))
        return {Outcome::Critical};
    // The children are found before it ends (Windows keeps their parent's
    // PID), and ended after it, so that it cannot start new ones meanwhile.
    const auto tree = children ? descendants(pid, created) : std::vector<std::pair<unsigned long, std::uint64_t>> {};
    if (!::TerminateProcess(h.get(), 1)) {
        const DWORD error = ::GetLastError();
        if (exited(h.get()))
            return {Outcome::Gone};
        return {error == ERROR_ACCESS_DENIED ? Outcome::Denied : Outcome::Failed, error};
    }
    Ending ending {Outcome::Ended};
    for (const auto& [child, childStarted] : tree) {
        if (!endChild(child, childStarted))
            ++ending.childrenLeft;
    }
    ::WaitForSingleObject(h.get(), 2000); // gone from the list asked for next
    return ending;
}

std::wstring errorText(unsigned long error)
{
    wchar_t* buffer = nullptr;
    const DWORD n = ::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0,
        reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring text = n && buffer ? std::wstring(buffer, n) : std::wstring();
    if (buffer)
        ::LocalFree(buffer);
    while (!text.empty() && (std::iswspace(text.back()) || text.back() == L'.' || text.back() == L'。'))
        text.pop_back();
    if (text.empty())
        text = L"error " + std::to_wstring(error);
    return text;
}

} // namespace kill
