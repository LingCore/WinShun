// C++/WinRT headers first.
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Management.Deployment.h>

#include "Catalog.h"

#include "Pinyin.h"

#include <windows.h>
#include <appmodel.h>
#include <objbase.h>
#include <propkey.h>
#include <propsys.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <span>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace uninstall {
namespace {

constexpr wchar_t kUninstall[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
constexpr wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kAppPaths[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\";
constexpr wchar_t kAppsFolderPrefix[] = L"shell:AppsFolder\\";
constexpr wchar_t kAppsFolderClsidPrefix[] = L"::{4234D49B-0245-4DF3-B780-3893943456E1}\\";
constexpr REGSAM kViews[] {KEY_WOW64_64KEY, KEY_WOW64_32KEY};

constexpr GUID kAppUserModel {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}};
constexpr PROPERTYKEY kPackageInstallPath {kAppUserModel, 15};
constexpr PROPERTYKEY kPackageFullName {kAppUserModel, 21};

struct UniqueKey {
    HKEY handle = nullptr;
    ~UniqueKey()
    {
        if (handle)
            ::RegCloseKey(handle);
    }
    UniqueKey() = default;
    UniqueKey(const UniqueKey&) = delete;
    UniqueKey& operator=(const UniqueKey&) = delete;
    HKEY* out() { return &handle; }
    HKEY get() const { return handle; }
};

struct UniqueHandle {
    HANDLE handle = nullptr;
    explicit UniqueHandle(HANDLE h = nullptr) : handle(h) {}
    ~UniqueHandle()
    {
        if (valid())
            ::CloseHandle(handle);
    }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    bool valid() const noexcept { return handle && handle != INVALID_HANDLE_VALUE; }
    HANDLE get() const noexcept { return handle; }
};

struct UniqueFind {
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit UniqueFind(HANDLE h = INVALID_HANDLE_VALUE) : handle(h) {}
    ~UniqueFind()
    {
        if (valid())
            ::FindClose(handle);
    }
    UniqueFind(const UniqueFind&) = delete;
    UniqueFind& operator=(const UniqueFind&) = delete;
    bool valid() const noexcept { return handle != INVALID_HANDLE_VALUE; }
    HANDLE get() const noexcept { return handle; }
};

struct UniquePidl {
    PIDLIST_ABSOLUTE value = nullptr;
    ~UniquePidl() { ::CoTaskMemFree(value); }
    UniquePidl() = default;
    UniquePidl(const UniquePidl&) = delete;
    UniquePidl& operator=(const UniquePidl&) = delete;
};

struct UniqueCoTaskString {
    PWSTR value = nullptr;
    ~UniqueCoTaskString() { ::CoTaskMemFree(value); }
    UniqueCoTaskString() = default;
    UniqueCoTaskString(const UniqueCoTaskString&) = delete;
    UniqueCoTaskString& operator=(const UniqueCoTaskString&) = delete;
};

struct ComScope {
    HRESULT hr = E_FAIL;
    bool initialized = false;
    explicit ComScope(DWORD flags)
        : hr(::CoInitializeEx(nullptr, flags))
        , initialized(hr == S_OK || hr == S_FALSE)
    {
    }
    ~ComScope()
    {
        if (initialized)
            ::CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    bool usable() const noexcept { return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
};

bool equalsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i]))
            return false;
    }
    return true;
}

std::wstring toLower(std::wstring_view s)
{
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s)
        out.push_back(static_cast<wchar_t>(std::towlower(c)));
    return out;
}

std::wstring_view trimmed(std::wstring_view text)
{
    while (!text.empty() && std::iswspace(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && std::iswspace(text.back()))
        text.remove_suffix(1);
    return text;
}

std::wstring_view unquoted(std::wstring_view text)
{
    text = trimmed(text);
    if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
        text = text.substr(1, text.size() - 2);
    return text;
}

bool containsIgnoreCase(std::wstring_view haystack, std::wstring_view needle)
{
    if (needle.empty() || needle.size() > haystack.size())
        return false;
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        if (equalsIgnoreCase(haystack.substr(i, needle.size()), needle))
            return true;
    }
    return false;
}

std::wstring absolutePath(std::wstring_view text)
{
    text = unquoted(text);
    if (text.size() < 4 || !std::iswalpha(text[0]) || text[1] != L':' || (text[2] != L'\\' && text[2] != L'/')
        || text.find_first_of(L"\"<>|?*:", 2) != text.npos)
        return {};
    auto path = std::filesystem::path(text).lexically_normal().make_preferred().wstring();
    if (!path.empty() && path.back() == L'\\')
        path.pop_back();
    return path.size() > 3 ? path : std::wstring();
}

bool inside(std::wstring_view file, std::wstring_view dir)
{
    return !dir.empty() && file.size() > dir.size() && file[dir.size()] == L'\\'
        && equalsIgnoreCase(file.substr(0, dir.size()), dir);
}

bool fileExists(const std::wstring& path)
{
    if (path.empty())
        return false;
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

bool dirExists(const std::wstring& path)
{
    if (path.empty())
        return false;
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

bool gone(const std::wstring& path)
{
    if (::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        return false;
    const DWORD error = ::GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

std::wstring knownFolderPath(const KNOWNFOLDERID& id)
{
    UniqueCoTaskString path;
    if (FAILED(::SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &path.value)) || !path.value)
        return {};
    return absolutePath(path.value);
}

const std::vector<std::wstring>& sharedInstallFolders()
{
    static const std::vector<std::wstring> folders = [] {
        std::vector<std::wstring> list;
        for (const KNOWNFOLDERID* id : {
                 &FOLDERID_ProgramFiles,
                 &FOLDERID_ProgramFilesX86,
                 &FOLDERID_ProgramFilesCommon,
                 &FOLDERID_ProgramFilesCommonX86,
                 &FOLDERID_ProgramData,
                 &FOLDERID_Windows,
                 &FOLDERID_System,
                 &FOLDERID_SystemX86,
                 &FOLDERID_Profile,
                 &FOLDERID_RoamingAppData,
                 &FOLDERID_LocalAppData,
                 &FOLDERID_UserProgramFiles,
                 &FOLDERID_Public,
                 &FOLDERID_Desktop,
                 &FOLDERID_PublicDesktop,
                 &FOLDERID_Downloads,
                 &FOLDERID_Documents,
                 &FOLDERID_Pictures,
                 &FOLDERID_Music,
                 &FOLDERID_Videos,
                 &FOLDERID_StartMenu,
                 &FOLDERID_Programs,
                 &FOLDERID_CommonStartMenu,
                 &FOLDERID_CommonPrograms,
             }) {
            if (auto path = knownFolderPath(*id); !path.empty())
                list.push_back(std::move(path));
        }
        return list;
    }();
    return folders;
}

bool isSharedInstallFolder(std::wstring_view folder)
{
    if (folder.size() <= 3)
        return true;
    return std::ranges::any_of(
        sharedInstallFolders(), [&](const std::wstring& shared) { return equalsIgnoreCase(folder, shared); });
}

const std::vector<std::wstring>& trustedDllRoots()
{
    static const std::vector<std::wstring> folders = [] {
        std::vector<std::wstring> list;
        for (const KNOWNFOLDERID* id : {
                 &FOLDERID_ProgramFiles,
                 &FOLDERID_ProgramFilesX86,
                 &FOLDERID_ProgramFilesCommon,
                 &FOLDERID_ProgramFilesCommonX86,
                 &FOLDERID_ProgramData,
             }) {
            if (auto path = knownFolderPath(*id); !path.empty())
                list.push_back(std::move(path));
        }
        return list;
    }();
    return folders;
}

bool exePath(std::wstring_view path)
{
    return path.size() > 4 && equalsIgnoreCase(path.substr(path.size() - 4), L".exe");
}

bool icoOrExePath(std::wstring_view path)
{
    return path.size() > 4
        && (equalsIgnoreCase(path.substr(path.size() - 4), L".exe")
            || equalsIgnoreCase(path.substr(path.size() - 4), L".ico"));
}

std::wstring regString(HKEY key, const wchar_t* name)
{
    constexpr DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ;
    DWORD size = 0;
    if (::RegGetValueW(key, nullptr, name, flags, nullptr, nullptr, &size) != ERROR_SUCCESS || size > 65536)
        return {};
    std::wstring value(size / sizeof(wchar_t), L'\0');
    if (::RegGetValueW(key, nullptr, name, flags, nullptr, value.data(), &size) != ERROR_SUCCESS)
        return {};
    if (const auto end = value.find(L'\0'); end != value.npos)
        value.resize(end);
    return value;
}

DWORD regDword(HKEY key, const wchar_t* name)
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    ::RegGetValueW(key, nullptr, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
    return value;
}

std::wstring iconPath(std::wstring_view icon)
{
    if (const auto comma = icon.rfind(L','); comma != icon.npos) {
        auto index = trimmed(icon.substr(comma + 1));
        if (index.starts_with(L'-'))
            index.remove_prefix(1);
        if (!index.empty() && std::ranges::all_of(index, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
            icon = icon.substr(0, comma);
    }
    return absolutePath(icon);
}

Command exeCommand(std::wstring_view line)
{
    line = trimmed(line);
    if (line.empty())
        return {};
    if (line.front() == L'"') {
        const auto end = line.find(L'"', 1);
        if (end != line.npos && (end + 1 == line.size() || std::iswspace(line[end + 1]))) {
            auto path = absolutePath(line.substr(1, end - 1));
            if (exePath(path))
                return {std::move(path), std::wstring(trimmed(line.substr(end + 1)))};
        }
        return {};
    }
    for (std::size_t end = 4; end <= line.size(); ++end) {
        if ((end == line.size() || std::iswspace(line[end])) && exePath(line.substr(0, end))) {
            auto path = absolutePath(line.substr(0, end));
            if (!path.empty())
                return {std::move(path), std::wstring(trimmed(line.substr(end)))};
        }
    }
    return {};
}

Command wingetCommand(std::wstring_view line)
{
    line = trimmed(line);
    std::wstring_view rest;
    if (line.size() > 7 && equalsIgnoreCase(line.substr(0, 6), L"winget") && std::iswspace(line[6]))
        rest = trimmed(line.substr(7));
    else if (line.size() > 11 && equalsIgnoreCase(line.substr(0, 10), L"winget.exe") && std::iswspace(line[10]))
        rest = trimmed(line.substr(11));
    else
        return {};
    if (rest.size() <= 10 || !equalsIgnoreCase(rest.substr(0, 9), L"uninstall") || !std::iswspace(rest[9]))
        return {};
    static const std::wstring wingetExe = [] {
        if (const auto local = knownFolderPath(FOLDERID_LocalAppData); !local.empty()) {
            const auto candidate = local + L"\\Microsoft\\WindowsApps\\winget.exe";
            if (fileExists(candidate))
                return candidate;
        }
        return std::wstring();
    }();
    if (wingetExe.empty())
        return {};
    std::wstring args(rest);
    if (!containsIgnoreCase(args, L"--silent") && !containsIgnoreCase(args, L"-h"))
        args += L" --silent";
    if (!containsIgnoreCase(args, L"--disable-interactivity"))
        args += L" --disable-interactivity";
    return {wingetExe, std::move(args), true, true};
}

bool productCode(std::wstring_view key)
{
    if (key.size() != 38 || key.front() != L'{' || key.back() != L'}')
        return false;
    for (std::size_t i = 1; i < key.size() - 1; ++i) {
        if (i == 9 || i == 14 || i == 19 || i == 24) {
            if (key[i] != L'-')
                return false;
        } else if (!std::iswxdigit(key[i])) {
            return false;
        }
    }
    return true;
}

bool isBlockedShellExecutable(std::wstring_view program)
{
    const auto filename = std::filesystem::path(program).filename().wstring();
    static constexpr std::wstring_view kShells[] {
        L"cmd.exe",
        L"powershell.exe",
        L"pwsh.exe",
        L"wscript.exe",
        L"cscript.exe",
        L"mshta.exe",
        L"explorer.exe",
    };
    return std::ranges::any_of(kShells, [&](std::wstring_view shell) { return equalsIgnoreCase(filename, shell); });
}

bool isRundll32(std::wstring_view program)
{
    return equalsIgnoreCase(std::filesystem::path(program).filename().wstring(), L"rundll32.exe");
}

bool validRundll32Uninstall(const Command& command, const std::wstring& productFolder)
{
    std::wstring_view args = trimmed(command.arguments);
    if (args.empty())
        return false;
    std::wstring dllPath;
    std::wstring_view rest;
    if (args.front() == L'"') {
        const auto end = args.find(L'"', 1);
        if (end == args.npos)
            return false;
        dllPath = absolutePath(args.substr(1, end - 1));
        rest = trimmed(args.substr(end + 1));
    } else {
        const auto sep = args.find_first_of(L", \t");
        if (sep == args.npos)
            return false;
        dllPath = absolutePath(args.substr(0, sep));
        rest = trimmed(args.substr(sep));
    }
    if (dllPath.size() <= 4 || !equalsIgnoreCase(std::wstring_view(dllPath).substr(dllPath.size() - 4), L".dll")
        || rest.empty() || !fileExists(dllPath))
        return false;
    if (!productFolder.empty() && inside(dllPath, productFolder))
        return true;
    return std::ranges::any_of(
        trustedDllRoots(), [&](const std::wstring& root) { return inside(dllPath, root); });
}

std::wstring msiInstallLocation(const std::wstring& productGuid)
{
    using MsiGetProductInfoWFn = UINT(WINAPI*)(LPCWSTR, LPCWSTR, LPWSTR, LPDWORD);
    static const auto fn = []() -> MsiGetProductInfoWFn {
        if (HMODULE mod = ::LoadLibraryW(L"msi.dll"))
            return reinterpret_cast<MsiGetProductInfoWFn>(::GetProcAddress(mod, "MsiGetProductInfoW"));
        return nullptr;
    }();
    if (!fn)
        return {};
    wchar_t buf[MAX_PATH * 2] {};
    DWORD len = static_cast<DWORD>(std::size(buf));
    if (fn(productGuid.c_str(), L"InstallLocation", buf, &len) == ERROR_SUCCESS && len > 0)
        return absolutePath(std::wstring_view(buf, len));
    return {};
}

bool isWinShunSelf(std::wstring_view name, std::wstring_view path, std::wstring_view folder)
{
    if (equalsIgnoreCase(trimmed(name), L"Win顺") || equalsIgnoreCase(trimmed(name), L"WinShun")
        || equalsIgnoreCase(trimmed(name), L"Win顺 搜索"))
        return true;
    const auto checkFile = [](std::wstring_view p) {
        if (p.empty())
            return false;
        const auto file = std::filesystem::path(p).filename().wstring();
        return equalsIgnoreCase(file, L"WinShun.exe") || equalsIgnoreCase(file, L"WinShunSearch.exe")
            || equalsIgnoreCase(file, L"WinShunUninstall.exe");
    };
    if (checkFile(path))
        return true;
    static const std::wstring hostRoot = [] {
        wchar_t self[MAX_PATH] {};
        if (::GetModuleFileNameW(nullptr, self, MAX_PATH) == 0)
            return std::wstring();
        // ...\plugins\winshun.uninstall\WinShunUninstall.exe -> 3 parents up is WinShun root
        auto p = std::filesystem::path(self).parent_path();
        if (equalsIgnoreCase(p.filename().wstring(), L"winshun.uninstall"))
            p = p.parent_path();
        if (equalsIgnoreCase(p.filename().wstring(), L"plugins"))
            p = p.parent_path();
        return absolutePath(p.wstring());
    }();
    if (!hostRoot.empty()
        && ((!path.empty() && inside(path, hostRoot))
            || (!folder.empty() && (equalsIgnoreCase(folder, hostRoot) || inside(folder, hostRoot)))))
        return true;
    return false;
}

bool isRuntimeOrSdk(std::wstring_view name, std::wstring_view publisher)
{
    static constexpr std::wstring_view kRuntimePatterns[] {
        L"Visual C++",
        L"Redistributable",
        L"Targeting Pack",
        L"Windows Software Development Kit",
        L"Windows SDK",
        L"Windows App Certification Kit",
        L"Windows Performance Toolkit",
        L"Windows Assessment",
        L"Application Verifier",
        L"Language Pack",
        L"语言包",
        L"Vulkan Run Time",
        L"PhysX",
        L"Microsoft .NET",
        L"Microsoft ASP.NET",
        L"Microsoft Windows Desktop Runtime",
        L"Microsoft Edge WebView2 Runtime",
        L"WebView2 Runtime",
        L"Tools for Office Runtime",
        L"Update for Microsoft",
        L"Click-to-Run Extensibility",
        L"Click-to-Run Localization",
        L"CEF for SOLIDWORKS",
        L"Universal CRT",
        L"WinRT Intellisense",
        L"Kits Configuration Installer",
        L"SDK Arm",
        L"Graphics Driver",
        L"Audio Driver",
        L"Chipset",
    };
    for (const std::wstring_view pat : kRuntimePatterns) {
        if (containsIgnoreCase(name, pat))
            return true;
    }
    if (containsIgnoreCase(publisher, L"NVIDIA") && containsIgnoreCase(name, L"Driver"))
        return true;
    return false;
}

Command resolveRegistryCommand(HKEY entry, const Entry& item)
{
    if (item.msi) {
        wchar_t system[MAX_PATH];
        const UINT size = ::GetSystemDirectoryW(system, MAX_PATH);
        if (size == 0 || size >= MAX_PATH || !productCode(item.key))
            return {};
        return {std::wstring(system, size) + L"\\msiexec.exe", L"/x " + item.key + L" /qn /norestart", true, false};
    }

    const auto usable = [&](const Command& command) {
        if (command.program.empty() || isBlockedShellExecutable(command.program) || !fileExists(command.program))
            return false;
        if (isRundll32(command.program))
            return validRundll32Uninstall(command, item.folder);
        return true;
    };

    const auto quietRaw = regString(entry, L"QuietUninstallString");
    if (auto wg = wingetCommand(quietRaw); !wg.program.empty())
        return wg;
    if (auto quiet = exeCommand(quietRaw); usable(quiet)) {
        quiet.quiet = true;
        return quiet;
    }

    const auto stdRaw = regString(entry, L"UninstallString");
    if (auto wg = wingetCommand(stdRaw); !wg.program.empty())
        return wg;
    if (auto standard = exeCommand(stdRaw); usable(standard))
        return standard;
    return {};
}

bool nsisUninstaller(const std::filesystem::path& program)
{
    std::ifstream stream(program, std::ios::binary);
    char block[512];
    for (int offset = 0; offset < 1024 * 1024 && stream.read(block, sizeof(block)); offset += sizeof(block)) {
        if (!offset && std::string_view(block, 2) != "MZ")
            return false;
        if (offset && (block[0] & 1) && !block[1] && !block[2] && !block[3]
            && std::string_view(block + 4, 16) == "\xef\xbe\xad\xde" "NullsoftInst")
            return true;
    }
    return false;
}

bool steamFolderHasLocalData(const std::filesystem::path& folder)
{
    if (folder.empty())
        return false;
    WIN32_FIND_DATAW data {};
    const auto manifest = folder / L"steamapps" / L"appmanifest_*.acf";
    const UniqueFind games(::FindFirstFileW(manifest.c_str(), &data));
    if (games.valid())
        return true;
    for (const auto& child : {folder / L"steamapps" / L"common", folder / L"userdata"}) {
        std::error_code error;
        const bool empty = std::filesystem::is_empty(child, error);
        if ((!error && !empty) || (error && error != std::errc::no_such_file_or_directory))
            return true;
    }
    return false;
}

bool steamHasLocalData(const Entry& item)
{
    if (item.kind != Kind::Desktop || !equalsIgnoreCase(item.name, L"Steam"))
        return false;
    std::filesystem::path folder;
    if (!item.folder.empty())
        folder = item.folder;
    else if (!item.target.empty())
        folder = std::filesystem::path(item.target).parent_path();
    else if (!item.command.program.empty())
        folder = std::filesystem::path(item.command.program).parent_path();
    return steamFolderHasLocalData(folder);
}

Command preferQuiet(const Entry& item)
{
    auto command = item.command;
    if (command.winget || item.msi)
        return command;
    const auto path = std::filesystem::path(command.program);
    const auto stem = path.stem().wstring();
    std::error_code error;
    if ((command.arguments.empty() || equalsIgnoreCase(command.arguments, L"/SILENT"))
        && stem.size() == 8 && equalsIgnoreCase(std::wstring_view(stem).substr(0, 5), L"unins")
        && std::ranges::all_of(stem.substr(5), [](wchar_t c) { return c >= L'0' && c <= L'9'; })
        && std::filesystem::is_regular_file(std::filesystem::path(path).replace_extension(L".dat"), error)) {
        command.arguments = L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART";
        command.quiet = true;
    } else if (!command.quiet && command.arguments.empty() && !steamHasLocalData(item) && nsisUninstaller(path)) {
        command.arguments = L"/S";
        command.quiet = true;
    }
    return command;
}

bool isWordPrefix(std::wstring_view haystack, std::wstring_view prefix)
{
    if (prefix.size() < 2 || haystack.size() <= prefix.size())
        return false;
    if (!equalsIgnoreCase(haystack.substr(0, prefix.size()), prefix))
        return false;
    const wchar_t prev = prefix.back();
    const wchar_t next = haystack[prefix.size()];
    return !std::iswalnum(next) || !std::iswalnum(prev);
}

bool isWordSuffix(std::wstring_view haystack, std::wstring_view suffix)
{
    if (suffix.size() < 3 || haystack.size() <= suffix.size())
        return false;
    const std::size_t pos = haystack.size() - suffix.size();
    if (!equalsIgnoreCase(haystack.substr(pos), suffix))
        return false;
    return !std::iswalnum(haystack[pos - 1]);
}

std::wstring_view stripTrailingParenQualifier(std::wstring_view text)
{
    text = trimmed(text);
    if (text.size() >= 4 && text.back() == L')') {
        const auto open = text.rfind(L'(');
        if (open != text.npos && open >= 2) {
            const auto inner = trimmed(text.substr(open + 1, text.size() - open - 2));
            if (equalsIgnoreCase(inner, L"64-bit") || equalsIgnoreCase(inner, L"32-bit")
                || equalsIgnoreCase(inner, L"x64") || equalsIgnoreCase(inner, L"x86")
                || equalsIgnoreCase(inner, L"user") || equalsIgnoreCase(inner, L"64bit")
                || equalsIgnoreCase(inner, L"32bit"))
                return trimmed(text.substr(0, open));
        }
    }
    return text;
}

bool nameMatchesProduct(std::wstring_view appName, std::wstring_view displayName)
{
    const auto matchPair = [](std::wstring_view a, std::wstring_view d) {
        if (a.empty() || d.empty())
            return false;
        return equalsIgnoreCase(d, a) || isWordPrefix(d, a) || (d.size() >= 3 && isWordPrefix(a, d))
            || isWordSuffix(d, a);
    };
    const auto rawApp = trimmed(appName);
    const auto rawDisplay = trimmed(displayName);
    if (matchPair(rawApp, rawDisplay))
        return true;
    const auto baseApp = stripTrailingParenQualifier(rawApp);
    const auto baseDisplay = stripTrailingParenQualifier(rawDisplay);
    return (baseApp.size() != rawApp.size() || baseDisplay.size() != rawDisplay.size())
        && matchPair(baseApp, baseDisplay);
}

std::wstring commonNonSharedAncestor(std::wstring_view pathA, std::wstring_view pathB)
{
    if (pathA.empty() || pathB.empty())
        return {};
    std::filesystem::path cur = std::filesystem::path(pathA).parent_path();
    while (!cur.empty()) {
        const auto curStr = absolutePath(cur.wstring());
        if (curStr.empty() || isSharedInstallFolder(curStr))
            break;
        if (equalsIgnoreCase(pathB, curStr) || inside(pathB, curStr))
            return curStr;
        const auto next = cur.parent_path();
        if (next == cur)
            break;
        cur = next;
    }
    return {};
}

bool protectedPackageName(std::wstring_view packageName)
{
    static constexpr std::wstring_view kProtected[] {
        L"Microsoft.WindowsStore",
        L"Microsoft.StorePurchaseApp",
        L"Microsoft.DesktopAppInstaller",
        L"Microsoft.SecHealthUI",
        L"Microsoft.Windows.ShellExperienceHost",
        L"Microsoft.Windows.StartMenuExperienceHost",
        L"windows.immersivecontrolpanel",
    };
    return std::ranges::any_of(kProtected, [&](std::wstring_view name) { return equalsIgnoreCase(packageName, name); });
}

bool isInboxOrSystemPackage(const std::wstring& fullName, const std::wstring& installPath)
{
    using GetOrigin = LONG(WINAPI*)(PCWSTR, PackageOrigin*);
    static const auto getOrigin = reinterpret_cast<GetOrigin>(
        reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"kernelbase.dll"), "GetStagedPackageOrigin")));
    PackageOrigin origin = PackageOrigin_Unknown;
    if (getOrigin)
        getOrigin(fullName.c_str(), &origin);
    if (origin == PackageOrigin_Inbox)
        return true;
    if (origin == PackageOrigin_Unknown) {
        static const std::wstring winDir = knownFolderPath(FOLDERID_Windows);
        if (!winDir.empty() && inside(installPath, winDir))
            return true;
    }
    return false;
}

bool appsFolderHasUninstallVerbCached(const std::wstring& fullName, const std::wstring& aumid)
{
    static std::mutex cacheMutex;
    static std::unordered_map<std::wstring, bool> verbCache;
    const std::wstring cacheKey = toLower(fullName);
    {
        std::lock_guard lock(cacheMutex);
        if (const auto it = verbCache.find(cacheKey); it != verbCache.end())
            return it->second;
    }

    bool hasVerb = false;
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (SUCCEEDED(::SHCreateItemInKnownFolder(FOLDERID_AppsFolder, KF_FLAG_DONT_VERIFY, aumid.c_str(),
            IID_PPV_ARGS(&item)))) {
        Microsoft::WRL::ComPtr<IContextMenu> menu;
        if (SUCCEEDED(item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&menu)))) {
            if (HMENU hmenu = ::CreatePopupMenu()) {
                struct MenuScope {
                    HMENU handle;
                    ~MenuScope() { ::DestroyMenu(handle); }
                } scope {hmenu};
                constexpr UINT kFirst = 1;
                constexpr UINT kLast = 0x7FFF;
                if (SUCCEEDED(menu->QueryContextMenu(hmenu, 0, kFirst, kLast, CMF_NORMAL))) {
                    const int count = ::GetMenuItemCount(hmenu);
                    for (int i = 0; i < count; ++i) {
                        MENUITEMINFOW mii {};
                        mii.cbSize = sizeof(mii);
                        mii.fMask = MIIM_ID | MIIM_FTYPE;
                        if (!::GetMenuItemInfoW(hmenu, static_cast<UINT>(i), TRUE, &mii)
                            || (mii.fType & MFT_SEPARATOR) || mii.wID < kFirst || mii.wID > kLast)
                            continue;
                        wchar_t verb[128] {};
                        if (SUCCEEDED(menu->GetCommandString(mii.wID - kFirst, GCS_VERBW, nullptr,
                                reinterpret_cast<char*>(verb), static_cast<UINT>(std::size(verb))))
                            && equalsIgnoreCase(verb, L"uninstall")) {
                            hasVerb = true;
                            break;
                        }
                    }
                }
            }
        }
    }

    std::lock_guard lock(cacheMutex);
    if (verbCache.size() > 1000)
        verbCache.clear();
    verbCache.emplace(cacheKey, hasVerb);
    return hasVerb;
}

std::wstring formatPackageVersion(const winrt::Windows::ApplicationModel::PackageVersion& v)
{
    return std::to_wstring(v.Major) + L'.' + std::to_wstring(v.Minor) + L'.' + std::to_wstring(v.Build) + L'.'
        + std::to_wstring(v.Revision);
}

std::wstring packageInstallPath(const winrt::Windows::ApplicationModel::Package& package)
{
    try {
        if (const auto path = absolutePath(std::wstring_view(package.EffectivePath())); !path.empty())
            return path;
    } catch (const winrt::hresult_error&) {
    }
    try {
        return absolutePath(std::wstring_view(package.InstalledPath()));
    } catch (const winrt::hresult_error&) {
    }
    return {};
}

bool isAppsFolderTarget(std::wstring_view text, std::wstring_view aumid)
{
    text = unquoted(text);
    const std::wstring shellTarget = std::wstring(kAppsFolderPrefix) + std::wstring(aumid);
    if (equalsIgnoreCase(text, shellTarget))
        return true;
    const std::wstring clsidTarget = std::wstring(kAppsFolderClsidPrefix) + std::wstring(aumid);
    return equalsIgnoreCase(text, clsidTarget);
}

HKEY hive(bool machine) { return machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER; }

std::wstring keyPath(const Entry& item)
{
    return std::wstring(kUninstall) + L'\\' + item.key;
}

bool loadShortcut(const std::filesystem::path& file, Microsoft::WRL::ComPtr<IShellLinkW>& link)
{
    if (!equalsIgnoreCase(file.extension().wstring(), L".lnk"))
        return false;
    const DWORD attrs = ::GetFileAttributesW(file.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return false;
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.GetAddressOf()))))
        return false;
    Microsoft::WRL::ComPtr<IPersistFile> storage;
    return SUCCEEDED(link.As(&storage)) && SUCCEEDED(storage->Load(file.c_str(), STGM_READ));
}

bool shortcutMatchesDesktop(const std::filesystem::path& file, const std::wstring& target, const std::wstring& folder)
{
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    if (!loadShortcut(file, link))
        return false;
    wchar_t resolved[MAX_PATH] {};
    if (link->GetPath(resolved, MAX_PATH, nullptr, SLGP_RAWPATH) != S_OK)
        return false;
    const auto exe = absolutePath(resolved);
    if (!target.empty() && equalsIgnoreCase(exe, target))
        return true;
    return !folder.empty() && !isSharedInstallFolder(folder) && inside(exe, folder);
}

bool shortcutMatchesPackage(const std::filesystem::path& file, const std::wstring& aumid, const std::wstring& folder)
{
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    if (!loadShortcut(file, link))
        return false;
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    if (SUCCEEDED(link.As(&store))) {
        PROPVARIANT pv {};
        if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &pv))) {
            const bool match = pv.vt == VT_LPWSTR && pv.pwszVal && equalsIgnoreCase(pv.pwszVal, aumid);
            ::PropVariantClear(&pv);
            if (match)
                return true;
        }
    }
    UniquePidl pidl;
    if (SUCCEEDED(link->GetIDList(&pidl.value)) && pidl.value) {
        UniqueCoTaskString parsing;
        if (SUCCEEDED(::SHGetNameFromIDList(pidl.value, SIGDN_DESKTOPABSOLUTEPARSING, &parsing.value)) && parsing.value
            && isAppsFolderTarget(parsing.value, aumid))
            return true;
    }
    wchar_t resolved[MAX_PATH] {};
    if (link->GetPath(resolved, MAX_PATH, nullptr, SLGP_RAWPATH) == S_OK) {
        const auto exe = absolutePath(resolved);
        if (!folder.empty() && inside(exe, folder))
            return true;
        if (equalsIgnoreCase(std::filesystem::path(exe).filename().wstring(), L"explorer.exe")) {
            wchar_t args[1024] {};
            if (SUCCEEDED(link->GetArguments(args, static_cast<int>(std::size(args))))
                && isAppsFolderTarget(args, aumid))
                return true;
        }
    }
    return false;
}

bool entryShortcut(const std::filesystem::path& file, const Entry& item)
{
    if (item.kind == Kind::Package)
        return shortcutMatchesPackage(file, item.target, item.folder);
    return shortcutMatchesDesktop(file, item.target, item.kind == Kind::Desktop ? item.folder : std::wstring());
}

std::vector<std::filesystem::path> findShortcuts(const Entry& item)
{
    std::vector<std::filesystem::path> paths;
    const auto scan = [&](const std::filesystem::path& folder, bool groups) {
        std::error_code error;
        for (std::filesystem::directory_iterator it(folder, error); !error && it != std::filesystem::directory_iterator();
             it.increment(error)) {
            const auto& file = it->path();
            if (entryShortcut(file, item))
                paths.push_back(file);
            const DWORD attrs = groups ? ::GetFileAttributesW(file.c_str()) : INVALID_FILE_ATTRIBUTES;
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)
                && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
                std::error_code groupError;
                for (std::filesystem::directory_iterator group(file, groupError);
                     !groupError && group != std::filesystem::directory_iterator(); group.increment(groupError)) {
                    if (entryShortcut(group->path(), item))
                        paths.push_back(group->path());
                }
            }
        }
    };
    for (const auto* id : {&FOLDERID_Desktop, &FOLDERID_Programs}) {
        UniqueCoTaskString path;
        if (SUCCEEDED(::SHGetKnownFolderPath(*id, KF_FLAG_DONT_VERIFY, nullptr, &path.value)) && path.value)
            scan(path.value, id == &FOLDERID_Programs);
    }
    return paths;
}

bool isProtectedSystemTarget(std::wstring_view path)
{
    static const std::wstring winDir = knownFolderPath(FOLDERID_Windows);
    if (!winDir.empty() && inside(path, winDir))
        return true;
    static const std::vector<std::wstring> protectedRoots = [] {
        std::vector<std::wstring> list;
        for (const KNOWNFOLDERID* id : {&FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86}) {
            const auto pf = knownFolderPath(*id);
            if (pf.empty())
                continue;
            for (const wchar_t* sub : {
                     L"\\WindowsApps",
                     L"\\WSL",
                     L"\\Windows Defender",
                     L"\\Windows Media Player",
                     L"\\Internet Explorer",
                     L"\\Windows Kits",
                     L"\\Windows Mail",
                     L"\\Windows NT",
                     L"\\Windows Photo Viewer",
                     L"\\Windows Portable Devices",
                     L"\\Windows Security",
                     L"\\Windows Sidebar",
                     L"\\Microsoft\\Edge",
                     L"\\Microsoft\\EdgeCore",
                     L"\\Microsoft\\EdgeWebView",
                 })
                list.push_back(pf + sub);
        }
        return list;
    }();
    return std::ranges::any_of(
        protectedRoots, [&](const std::wstring& root) { return inside(path, root); });
}

bool isGenericBucketName(std::wstring_view name)
{
    static constexpr std::wstring_view kBuckets[] {
        L"pkg", L"pkgs", L"app", L"apps", L"tool", L"tools", L"portable", L"portables",
        L"software", L"softwares", L"program", L"programs", L"bin", L"bins",
        L"games", L"game", L"common", L"shared", L"microsoft", L"windows", L"utils", L"utilities",
    };
    return std::ranges::any_of(kBuckets, [&](std::wstring_view b) { return equalsIgnoreCase(name, b); });
}

bool folderNameMatchesApp(std::wstring_view folderName, std::wstring_view exeStem, std::wstring_view appName)
{
    const auto matches = [](std::wstring_view a, std::wstring_view b) {
        a = trimmed(a);
        b = trimmed(b);
        return a.size() >= 2 && b.size() >= 2 && (equalsIgnoreCase(a, b) || isWordPrefix(a, b) || isWordPrefix(b, a));
    };
    return matches(folderName, exeStem) || matches(folderName, appName);
}

bool isDedicatedAppRootParent(std::wstring_view folder)
{
    static const std::vector<std::wstring> roots = [] {
        std::vector<std::wstring> list;
        for (const KNOWNFOLDERID* id : {
                 &FOLDERID_ProgramFiles,
                 &FOLDERID_ProgramFilesX86,
                 &FOLDERID_UserProgramFiles,
                 &FOLDERID_LocalAppData,
             }) {
            if (auto path = knownFolderPath(*id); !path.empty())
                list.push_back(std::move(path));
        }
        return list;
    }();
    const auto parent = absolutePath(std::filesystem::path(folder).parent_path().wstring());
    return !parent.empty()
        && std::ranges::any_of(roots, [&](const std::wstring& root) { return equalsIgnoreCase(parent, root); });
}

bool isExclusiveAppFolder(const std::wstring& folder, const std::wstring& exe, const std::wstring& appName,
    const std::vector<std::wstring>& registeredFolders)
{
    if (folder.empty() || isSharedInstallFolder(folder))
        return false;
    const DWORD attrs = ::GetFileAttributesW(folder.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)
        || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        return false;
    const auto folderPath = std::filesystem::path(folder);
    const auto folderName = folderPath.filename().wstring();
    if (isGenericBucketName(folderName) || steamFolderHasLocalData(folderPath))
        return false;
    for (const auto& other : registeredFolders) {
        if (inside(other, folder) || equalsIgnoreCase(other, folder))
            return false;
    }
    const auto exeStem = std::filesystem::path(exe).stem().wstring();
    if (folderNameMatchesApp(folderName, exeStem, appName) || isDedicatedAppRootParent(folder))
        return true;
    std::error_code ec;
    int subdirsWithExe = 0;
    for (std::filesystem::directory_iterator it(folderPath, ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        const DWORD childAttrs = ::GetFileAttributesW(it->path().c_str());
        if (childAttrs == INVALID_FILE_ATTRIBUTES || !(childAttrs & FILE_ATTRIBUTE_DIRECTORY)
            || (childAttrs & FILE_ATTRIBUTE_REPARSE_POINT))
            continue;
        std::error_code subEc;
        for (std::filesystem::directory_iterator sub(it->path(), subEc);
             !subEc && sub != std::filesystem::directory_iterator(); sub.increment(subEc)) {
            if (exePath(sub->path().wstring())) {
                ++subdirsWithExe;
                break;
            }
        }
        if (subdirsWithExe >= 2)
            return false;
    }
    return !absolutePath(folderPath.parent_path().wstring()).empty();
}

struct RecyclePlan {
    bool wholeFolder = false;
    std::wstring primaryPath;
    std::vector<std::wstring> paths;
};

std::optional<RecyclePlan> planPortableRecycle(const std::wstring& target, const std::wstring& appName,
    const std::vector<std::wstring>& registeredFolders, const std::vector<std::wstring>& blockedFolders,
    const std::vector<std::wstring>& blockedIcons)
{
    const auto file = absolutePath(target);
    if (file.empty() || isProtectedSystemTarget(file))
        return {};
    const DWORD attrs = ::GetFileAttributesW(file.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return {};
    const auto ext = std::filesystem::path(file).extension().wstring();
    if (equalsIgnoreCase(ext, L".msc") || equalsIgnoreCase(ext, L".cpl"))
        return {};
    for (const auto& icon : blockedIcons) {
        if (equalsIgnoreCase(icon, file))
            return {};
    }
    for (const auto& f : blockedFolders) {
        if (inside(file, f))
            return {};
    }

    RecyclePlan plan;
    const bool isLink = equalsIgnoreCase(ext, L".lnk");
    const auto parent = absolutePath(std::filesystem::path(file).parent_path().wstring());
    if (!isLink && isExclusiveAppFolder(parent, file, appName, registeredFolders)) {
        plan.wholeFolder = true;
        plan.primaryPath = parent;
    } else {
        plan.wholeFolder = false;
        plan.primaryPath = file;
    }
    plan.paths.push_back(plan.primaryPath);

    if (!isLink) {
        Entry probe;
        probe.kind = Kind::Portable;
        probe.target = file;
        for (const auto& lnk : findShortcuts(probe)) {
            const auto lnkStr = absolutePath(lnk.wstring());
            if (lnkStr.empty() || equalsIgnoreCase(lnkStr, plan.primaryPath)
                || (plan.wholeFolder && inside(lnkStr, plan.primaryPath)))
                continue;
            const bool dup = std::ranges::any_of(
                plan.paths, [&](const std::wstring& existing) { return equalsIgnoreCase(existing, lnkStr); });
            if (!dup)
                plan.paths.push_back(lnkStr);
        }
    }
    return plan;
}

bool isAuxiliaryShortcut(std::wstring_view name, std::wstring_view exe)
{
    if (containsIgnoreCase(name, L"uninstall") || containsIgnoreCase(name, L"卸载"))
        return true;
    const auto stem = std::filesystem::path(exe).stem().wstring();
    return equalsIgnoreCase(std::wstring_view(stem).substr(0, std::min<std::size_t>(5, stem.size())), L"unins");
}

bool isHostedShortcut(std::wstring_view exe, std::wstring_view args)
{
    if (args.empty())
        return false;
    const auto stem = std::filesystem::path(exe).stem().wstring();
    static constexpr std::wstring_view kHosts[] {
        L"cmd", L"powershell", L"pwsh", L"mmc", L"rundll32", L"control", L"explorer",
        L"wscript", L"cscript", L"mshta", L"chrome_proxy", L"msedge_proxy", L"appvlp",
        L"python", L"pythonw", L"py", L"pyw", L"node", L"java", L"javaw", L"wt",
    };
    return std::ranges::any_of(kHosts, [&](std::wstring_view h) { return equalsIgnoreCase(stem, h); });
}

std::wstring shellString(IShellItem2* item, const PROPERTYKEY& key)
{
    UniqueCoTaskString s;
    return SUCCEEDED(item->GetString(key, &s.value)) && s.value ? std::wstring(s.value) : std::wstring();
}

std::wstring shellDisplayName(IShellItem* item, SIGDN form)
{
    UniqueCoTaskString s;
    return SUCCEEDED(item->GetDisplayName(form, &s.value)) && s.value ? std::wstring(s.value) : std::wstring();
}

void addUniqueAlias(std::vector<std::wstring>& aliases, std::wstring_view value, std::wstring_view primaryName)
{
    value = trimmed(value);
    if (value.empty() || equalsIgnoreCase(value, primaryName))
        return;
    if (std::ranges::none_of(aliases, [&](const std::wstring& a) { return equalsIgnoreCase(a, value); }))
        aliases.emplace_back(value);
}

class Fnv1a {
public:
    void add(const void* data, std::size_t size) noexcept
    {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i)
            m_hash = (m_hash ^ p[i]) * 1099511628211ull;
    }
    std::uint64_t value() const noexcept { return m_hash; }

private:
    std::uint64_t m_hash = 14695981039346656037ull;
};

void hashFolderTree(Fnv1a& hash, const std::wstring& dir, int depth)
{
    WIN32_FIND_DATAW data;
    const UniqueFind find(::FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &data,
        FindExSearchLimitToDirectories, nullptr, FIND_FIRST_EX_LARGE_FETCH));
    if (!find.valid())
        return;
    do {
        const std::wstring_view name(data.cFileName);
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            || name == L"." || name == L"..")
            continue;
        const std::wstring child = dir + L'\\' + std::wstring(name);
        hash.add(name.data(), name.size() * sizeof(wchar_t));
        WIN32_FILE_ATTRIBUTE_DATA own {};
        if (::GetFileAttributesExW(child.c_str(), GetFileExInfoStandard, &own))
            hash.add(&own.ftLastWriteTime, sizeof own.ftLastWriteTime);
        if (depth < 6)
            hashFolderTree(hash, child, depth + 1);
    } while (::FindNextFileW(find.get(), &data));
}

bool packageInstalledForUser(const std::wstring& fullName)
{
    try {
        winrt::Windows::Management::Deployment::PackageManager pm;
        return static_cast<bool>(pm.FindPackageForUser(L"", fullName));
    } catch (const winrt::hresult_error&) {
        return true;
    }
}

bool confirmedRemoved(const Entry& item)
{
    if (item.kind == Kind::Package)
        return !packageInstalledForUser(item.key);
    if (item.kind == Kind::Portable)
        return gone(item.target);
    UniqueKey registration;
    const auto state = ::RegOpenKeyExW(hive(item.machine), keyPath(item).c_str(), 0, KEY_READ | item.view,
        registration.out());
    if (state != ERROR_FILE_NOT_FOUND && state != ERROR_PATH_NOT_FOUND)
        return false;
    return item.target.empty() || gone(item.target);
}

struct Cleanup {
    int removed = 0;
    int shortcuts = 0;
    bool incomplete = false;
};

void removeValue(HKEY root, const std::wstring& path, REGSAM view, const std::wstring& value,
    const std::wstring& expected, const Entry& item, Cleanup& cleanup)
{
    UniqueKey writable;
    const auto opened = ::RegOpenKeyExW(root, path.c_str(), 0, KEY_QUERY_VALUE | KEY_SET_VALUE | view, writable.out());
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND)
        return;
    if (opened != ERROR_SUCCESS) {
        cleanup.incomplete = true;
        return;
    }
    if (regString(writable.get(), value.c_str()) != expected || !confirmedRemoved(item))
        return;
    if (::RegDeleteValueW(writable.get(), value.c_str()) == ERROR_SUCCESS)
        ++cleanup.removed;
    else
        cleanup.incomplete = true;
}

bool keySegment(std::wstring_view name)
{
    return !name.empty() && name.size() < 256 && name.find(L'\\') == name.npos;
}

bool runCommandTargetsPackage(std::wstring_view command, const Entry& item)
{
    if (isAppsFolderTarget(command, item.target))
        return true;
    const auto parsed = exeCommand(command);
    if (parsed.program.empty())
        return false;
    if (!item.folder.empty() && gone(item.folder) && inside(parsed.program, item.folder))
        return true;
    return equalsIgnoreCase(std::filesystem::path(parsed.program).filename().wstring(), L"explorer.exe")
        && isAppsFolderTarget(parsed.arguments, item.target);
}

Cleanup cleanRegistrations(const Entry& item)
{
    Cleanup cleanup;
    if (item.kind == Kind::Package) {
        for (const bool machine : {false, true}) {
            for (const REGSAM view : kViews) {
                const HKEY root = hive(machine);
                UniqueKey run;
                if (::RegOpenKeyExW(root, kRun, 0, KEY_QUERY_VALUE | view, run.out()) != ERROR_SUCCESS)
                    continue;
                std::vector<std::pair<std::wstring, std::wstring>> values;
                for (DWORD i = 0;; ++i) {
                    wchar_t name[16384];
                    DWORD size = static_cast<DWORD>(std::size(name));
                    if (::RegEnumValueW(run.get(), i, name, &size, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                        break;
                    const auto command = regString(run.get(), name);
                    if (runCommandTargetsPackage(command, item))
                        values.emplace_back(name, command);
                }
                for (const auto& [name, command] : values)
                    removeValue(root, kRun, view, name, command, item, cleanup);
            }
        }
        return cleanup;
    }

    if (item.kind != Kind::Desktop)
        return cleanup;

    const auto& target = item.target;
    const auto appPath = !target.empty()
        ? std::wstring(kAppPaths) + std::filesystem::path(target).filename().wstring()
        : std::wstring();
    std::vector<std::wstring> productPaths;
    if (keySegment(item.name)) {
        productPaths.push_back(L"Software\\" + item.name);
        if (keySegment(item.publisher))
            productPaths.push_back(L"Software\\" + item.publisher + L"\\" + item.name);
    }
    const bool folderRemoved = !item.folder.empty() && !isSharedInstallFolder(item.folder) && gone(item.folder);
    for (const bool machine : {false, true}) {
        for (const REGSAM view : kViews) {
            const HKEY root = hive(machine);
            UniqueKey run;
            if (::RegOpenKeyExW(root, kRun, 0, KEY_QUERY_VALUE | view, run.out()) == ERROR_SUCCESS) {
                std::vector<std::pair<std::wstring, std::wstring>> values;
                for (DWORD i = 0;; ++i) {
                    wchar_t name[16384];
                    DWORD size = static_cast<DWORD>(std::size(name));
                    if (::RegEnumValueW(run.get(), i, name, &size, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                        break;
                    const auto command = regString(run.get(), name);
                    const auto prog = exeCommand(command).program;
                    if ((!target.empty() && equalsIgnoreCase(prog, target))
                        || (folderRemoved && inside(prog, item.folder)))
                        values.emplace_back(name, command);
                }
                for (const auto& [name, command] : values)
                    removeValue(root, kRun, view, name, command, item, cleanup);
            }
            if (!appPath.empty()) {
                UniqueKey app;
                if (::RegOpenKeyExW(root, appPath.c_str(), 0, KEY_QUERY_VALUE | view, app.out()) == ERROR_SUCCESS) {
                    const auto value = regString(app.get(), nullptr);
                    if (equalsIgnoreCase(absolutePath(value), target))
                        removeValue(root, appPath, view, L"", value, item, cleanup);
                }
            }
            for (const auto& path : productPaths) {
                UniqueKey settings;
                if (::RegOpenKeyExW(root, path.c_str(), 0, KEY_QUERY_VALUE | view, settings.out()) != ERROR_SUCCESS)
                    continue;
                for (const auto* key : {L"InstallDir", L"InstallLocation", L"InstallPath", L"ExePath"}) {
                    const auto value = regString(settings.get(), key);
                    const auto ownedPath = absolutePath(value);
                    if ((!target.empty() && equalsIgnoreCase(ownedPath, target))
                        || (folderRemoved && equalsIgnoreCase(ownedPath, item.folder)))
                        removeValue(root, path, view, key, value, item, cleanup);
                }
            }
        }
    }
    return cleanup;
}

struct PackageRemovalStatus {
    bool completed = false;
    bool cancelled = false;
    HRESULT hr = S_OK;
};

PackageRemovalStatus removePackageOnMta(const std::wstring& fullName)
{
    PackageRemovalStatus status;
    const ComScope com(COINIT_MULTITHREADED);
    if (!com.usable()) {
        status.hr = com.hr;
        return status;
    }
    try {
        winrt::Windows::Management::Deployment::PackageManager pm;
        const auto op = pm.RemovePackageAsync(fullName);
        const UniqueHandle done(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!done.valid()) {
            status.hr = HRESULT_FROM_WIN32(::GetLastError());
            return status;
        }
        op.Completed([event = done.get()](const auto&, winrt::Windows::Foundation::AsyncStatus) {
            ::SetEvent(event);
        });
        if (::WaitForSingleObject(done.get(), INFINITE) != WAIT_OBJECT_0) {
            status.hr = E_FAIL;
            return status;
        }
        const auto asyncStatus = op.Status();
        if (asyncStatus == winrt::Windows::Foundation::AsyncStatus::Canceled) {
            status.cancelled = true;
            return status;
        }
        HRESULT ext = S_OK;
        try {
            if (const auto res = op.GetResults())
                ext = static_cast<HRESULT>(res.ExtendedErrorCode().value);
        } catch (const winrt::hresult_error& e) {
            ext = static_cast<HRESULT>(e.code().value);
        }
        const HRESULT opErr = static_cast<HRESULT>(op.ErrorCode().value);
        if (asyncStatus == winrt::Windows::Foundation::AsyncStatus::Completed && SUCCEEDED(ext) && SUCCEEDED(opErr)) {
            status.completed = true;
            return status;
        }
        status.hr = FAILED(ext) ? ext : (FAILED(opErr) ? opErr : E_FAIL);
    } catch (const winrt::hresult_error& e) {
        status.hr = static_cast<HRESULT>(e.code().value);
    }
    return status;
}

Result runPackage(const Entry& item)
{
    const ComScope com(COINIT_MULTITHREADED);
    if (!com.usable())
        return {Outcome::Failed, static_cast<unsigned long>(com.hr)};
    if (!packageInstalledForUser(item.key))
        return {Outcome::Changed};

    const auto shortcuts = findShortcuts(item);
    PackageRemovalStatus removal;
    if (com.hr == RPC_E_CHANGED_MODE) {
        std::thread worker([&] { removal = removePackageOnMta(item.key); });
        worker.join();
    } else {
        removal = removePackageOnMta(item.key);
    }

    if (removal.cancelled || removal.hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) || removal.hr == E_ABORT)
        return {Outcome::Cancelled, static_cast<unsigned long>(removal.hr)};
    if (removal.hr == HRESULT_FROM_WIN32(ERROR_SUCCESS_REBOOT_REQUIRED)
        || removal.hr == HRESULT_FROM_WIN32(ERROR_SUCCESS_REBOOT_INITIATED))
        return {Outcome::Restart, static_cast<unsigned long>(removal.hr)};
    if (!removal.completed)
        return {Outcome::Failed, static_cast<unsigned long>(removal.hr)};

    for (int attempt = 0; !confirmedRemoved(item); ++attempt) {
        if (attempt == 40)
            return {Outcome::Unverified};
        ::Sleep(250);
    }
    auto cleanup = cleanRegistrations(item);
    for (const auto& path : shortcuts) {
        if (!entryShortcut(path, item) || !confirmedRemoved(item))
            continue;
        if (::DeleteFileW(path.c_str()))
            ++cleanup.shortcuts;
        else if (!gone(path.wstring()))
            cleanup.incomplete = true;
    }
    const auto outcome = !confirmedRemoved(item) ? Outcome::Changed
        : cleanup.incomplete ? Outcome::Leftovers : Outcome::Removed;
    return {outcome, 0, cleanup.removed, cleanup.shortcuts};
}

Result runPortable(const Entry& item)
{
    if (item.recyclePaths.empty() || gone(item.target))
        return {Outcome::Changed};
    const ComScope com(COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (!com.usable())
        return {Outcome::Failed, static_cast<unsigned long>(com.hr)};

    Microsoft::WRL::ComPtr<IFileOperation> op;
    HRESULT hr = ::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op));
    if (FAILED(hr))
        return {Outcome::Failed, static_cast<unsigned long>(hr)};
    op->SetOperationFlags(
        FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_SILENT | FOF_NOERRORUI);

    int queued = 0;
    int shortcuts = 0;
    for (std::size_t i = 0; i < item.recyclePaths.size(); ++i) {
        const auto& path = item.recyclePaths[i];
        if (gone(path))
            continue;
        Microsoft::WRL::ComPtr<IShellItem> shellItem;
        if (SUCCEEDED(::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&shellItem)))
            && SUCCEEDED(op->DeleteItem(shellItem.Get(), nullptr))) {
            ++queued;
            if (i > 0)
                ++shortcuts;
        }
    }
    if (queued == 0)
        return {Outcome::Changed};

    hr = op->PerformOperations();
    BOOL aborted = FALSE;
    op->GetAnyOperationsAborted(&aborted);
    if (aborted)
        return {Outcome::Cancelled};
    if (FAILED(hr))
        return {Outcome::Failed, static_cast<unsigned long>(hr)};
    if (!gone(item.target))
        return {Outcome::Unverified};
    return {Outcome::Removed, 0, 0, shortcuts};
}

Result runDesktop(const Entry& item)
{
    // Re-verify the Uninstall registration still exists and matches.
    UniqueKey reg;
    if (::RegOpenKeyExW(hive(item.machine), keyPath(item).c_str(), 0, KEY_READ | item.view, reg.out()) != ERROR_SUCCESS)
        return {Outcome::Changed};
    const auto liveCmd = resolveRegistryCommand(reg.get(), item);
    if (liveCmd != item.command)
        return {Outcome::Changed};

    const ComScope com(COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (!com.usable())
        return {Outcome::Failed, static_cast<unsigned long>(com.hr)};
    const auto shortcuts = findShortcuts(item);
    const auto command = preferQuiet(item);
    const auto directory = std::filesystem::path(command.program).parent_path().wstring();

    SHELLEXECUTEINFOW execute {};
    execute.cbSize = sizeof(execute);
    execute.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    execute.lpVerb = item.msi && item.machine ? L"runas" : L"open";
    execute.lpFile = command.program.c_str();
    execute.lpParameters = command.arguments.c_str();
    execute.lpDirectory = directory.c_str();
    execute.nShow = command.quiet ? SW_HIDE : SW_SHOWNORMAL;

    BOOL started = ::ShellExecuteExW(&execute);
    DWORD startError = started ? ERROR_SUCCESS : ::GetLastError();
    if (!started && startError == ERROR_ELEVATION_REQUIRED && item.machine && !item.msi) {
        execute.lpVerb = L"runas";
        started = ::ShellExecuteExW(&execute);
        startError = started ? ERROR_SUCCESS : ::GetLastError();
    }
    if (!started)
        return {startError == ERROR_CANCELLED ? Outcome::Cancelled : Outcome::Failed, startError};

    const UniqueHandle process(execute.hProcess);
    if (!process.valid() || ::WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0)
        return {Outcome::Unverified};
    DWORD exit = 0;
    if (!::GetExitCodeProcess(process.get(), &exit))
        return {Outcome::Unverified};
    if (item.msi && (exit == ERROR_SUCCESS_REBOOT_REQUIRED || exit == ERROR_SUCCESS_REBOOT_INITIATED))
        return {Outcome::Restart};
    if (exit == ERROR_CANCELLED || (item.msi && exit == ERROR_INSTALL_USEREXIT))
        return {Outcome::Cancelled};
    if (exit != ERROR_SUCCESS)
        return {Outcome::Failed, exit};

    for (int attempt = 0; !confirmedRemoved(item); ++attempt) {
        if (attempt == 120)
            return {Outcome::Unverified};
        ::Sleep(250);
    }

    auto cleanup = cleanRegistrations(item);
    for (const auto& path : shortcuts) {
        if (!entryShortcut(path, item) || !confirmedRemoved(item))
            continue;
        if (::DeleteFileW(path.c_str()))
            ++cleanup.shortcuts;
        else if (!gone(path.wstring()))
            cleanup.incomplete = true;
    }
    const auto outcome = !confirmedRemoved(item) ? Outcome::Changed
        : cleanup.incomplete ? Outcome::Leftovers : Outcome::Removed;
    return {outcome, 0, cleanup.removed, cleanup.shortcuts};
}

std::string toAsciiLower(std::wstring_view term)
{
    std::string out;
    out.reserve(term.size());
    for (wchar_t c : term) {
        if (c >= 128)
            return {};
        out.push_back(static_cast<char>(c >= L'A' && c <= L'Z' ? c - L'A' + L'a' : c));
    }
    return out;
}

std::wstring asciiWordInitials(std::wstring_view text)
{
    std::wstring initials;
    bool prevAlnum = false;
    for (wchar_t c : text) {
        const bool isAlnum = c < 128 && std::iswalnum(c);
        if (isAlnum && !prevAlnum)
            initials.push_back(static_cast<wchar_t>(std::towlower(c)));
        prevAlnum = isAlnum;
    }
    return initials;
}

int scoreField(std::wstring_view field, std::wstring_view termLower, const ws::pinyin::Matcher* pinyinMatcher)
{
    if (field.empty() || termLower.empty())
        return -1;
    const std::wstring lower = toLower(field);
    if (lower == termLower)
        return 100;
    if (lower.starts_with(termLower))
        return 85;
    if (const auto pos = lower.find(termLower); pos != lower.npos) {
        const bool wordBoundary = pos == 0 || !std::iswalnum(lower[pos - 1]);
        return wordBoundary ? 72 : 55;
    }
    if (pinyinMatcher && pinyinMatcher->valid()) {
        const std::u16string_view u16(reinterpret_cast<const char16_t*>(field.data()), field.size());
        if (const auto span = pinyinMatcher->findUtf16(u16))
            return span->start == 0 ? 78 : 62;
    }
    if (termLower.size() >= 2) {
        const std::wstring initials = asciiWordInitials(field);
        if (initials.starts_with(termLower))
            return initials.size() == termLower.size() ? 66 : 52;
    }
    return -1;
}

std::vector<std::wstring> splitTerms(std::wstring_view query)
{
    std::vector<std::wstring> terms;
    std::size_t i = 0;
    while (i < query.size()) {
        while (i < query.size() && std::iswspace(query[i]))
            ++i;
        const std::size_t start = i;
        while (i < query.size() && !std::iswspace(query[i]))
            ++i;
        if (i > start)
            terms.push_back(toLower(query.substr(start, i - start)));
    }
    return terms;
}

} // namespace

std::uint64_t catalogFingerprint()
{
    Fnv1a hash;
    for (const bool machine : {false, true}) {
        const std::span<const REGSAM> views(kViews, machine ? std::size(kViews) : 1);
        for (const REGSAM view : views) {
            UniqueKey key;
            if (::RegOpenKeyExW(hive(machine), kUninstall, 0, KEY_READ | view, key.out()) != ERROR_SUCCESS)
                continue;
            DWORD subkeys = 0;
            FILETIME written {};
            if (::RegQueryInfoKeyW(key.get(), nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, nullptr, nullptr,
                    nullptr, nullptr, &written)
                == ERROR_SUCCESS) {
                hash.add(&subkeys, sizeof subkeys);
                hash.add(&written, sizeof written);
            }
        }
    }
    UniqueKey pkgRepo;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository"
            L"\\Packages",
            0, KEY_READ, pkgRepo.out())
        == ERROR_SUCCESS) {
        DWORD subkeys = 0;
        FILETIME written {};
        if (::RegQueryInfoKeyW(pkgRepo.get(), nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, nullptr, nullptr,
                nullptr, nullptr, &written)
            == ERROR_SUCCESS) {
            hash.add(&subkeys, sizeof subkeys);
            hash.add(&written, sizeof written);
        }
    }
    for (const KNOWNFOLDERID* folderId : {&FOLDERID_Programs, &FOLDERID_CommonPrograms, &FOLDERID_Desktop}) {
        if (const auto dir = knownFolderPath(*folderId); !dir.empty()) {
            WIN32_FILE_ATTRIBUTE_DATA info {};
            if (::GetFileAttributesExW(dir.c_str(), GetFileExInfoStandard, &info))
                hash.add(&info.ftLastWriteTime, sizeof info.ftLastWriteTime);
            if (folderId != &FOLDERID_Desktop)
                hashFolderTree(hash, dir, 0);
        }
    }
    return hash.value();
}

std::vector<Entry> scanAll()
{
    const ComScope com(COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::vector<Entry> entries;
    std::vector<std::wstring> registeredFolders;
    std::vector<std::wstring> blockedFolders;
    std::vector<std::wstring> blockedIcons;

    // 1. Classic desktop applications from Uninstall registry keys.
    for (const bool machine : {false, true}) {
        const std::span<const REGSAM> views(kViews, machine ? std::size(kViews) : 1);
        for (const REGSAM view : views) {
            UniqueKey list;
            if (::RegOpenKeyExW(hive(machine), kUninstall, 0, KEY_READ | view, list.out()) != ERROR_SUCCESS)
                continue;
            for (DWORD i = 0;; ++i) {
                wchar_t child[256];
                DWORD length = static_cast<DWORD>(std::size(child));
                if (::RegEnumKeyExW(list.get(), i, child, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                    break;
                UniqueKey reg;
                if (::RegOpenKeyExW(list.get(), child, 0, KEY_READ | view, reg.out()) != ERROR_SUCCESS)
                    continue;

                const auto folder = absolutePath(regString(reg.get(), L"InstallLocation"));
                const auto icon = iconPath(regString(reg.get(), L"DisplayIcon"));
                const bool blocked = regDword(reg.get(), L"SystemComponent") || regDword(reg.get(), L"NoRemove");
                if (blocked) {
                    if (!folder.empty() && !isSharedInstallFolder(folder))
                        blockedFolders.push_back(folder);
                    if (!icon.empty())
                        blockedIcons.push_back(icon);
                    continue;
                }
                if (!regString(reg.get(), L"ParentKeyName").empty())
                    continue;

                Entry item;
                item.kind = Kind::Desktop;
                item.key = child;
                item.name = std::wstring(trimmed(regString(reg.get(), L"DisplayName")));
                if (item.name.empty())
                    continue;
                item.publisher = std::wstring(trimmed(regString(reg.get(), L"Publisher")));
                item.version = std::wstring(trimmed(regString(reg.get(), L"DisplayVersion")));
                item.machine = machine;
                item.view = view;
                item.msi = regDword(reg.get(), L"WindowsInstaller") == 1;
                item.sizeKb = regDword(reg.get(), L"EstimatedSize");
                item.folder = folder;
                if (item.folder.empty() && item.msi && productCode(item.key))
                    item.folder = msiInstallLocation(item.key);
                item.command = resolveRegistryCommand(reg.get(), item);
                if (item.command.program.empty())
                    continue;
                if (isWinShunSelf(item.name, icon, item.folder) || isWinShunSelf(item.name, item.command.program, {}))
                    continue;

                if (exePath(icon) && fileExists(icon))
                    item.target = icon;
                if (icoOrExePath(icon) && fileExists(icon))
                    item.iconPath = icon;
                else if (!item.msi && !item.command.winget && !isRundll32(item.command.program)
                    && fileExists(item.command.program))
                    item.iconPath = item.command.program;

                item.runtime = isRuntimeOrSdk(item.name, item.publisher);
                item.id = std::wstring(machine ? (view == KEY_WOW64_32KEY ? L"reg:hklm32:" : L"reg:hklm64:") : L"reg:hkcu64:")
                    + item.key;

                if (!item.folder.empty() && !isSharedInstallFolder(item.folder)) {
                    registeredFolders.push_back(item.folder);
                    addUniqueAlias(item.aliases, std::filesystem::path(item.folder).filename().wstring(), item.name);
                } else if (!item.msi && !item.command.winget && !isRundll32(item.command.program)) {
                    const auto uninstDir = absolutePath(std::filesystem::path(item.command.program).parent_path().wstring());
                    if (!uninstDir.empty() && !isSharedInstallFolder(uninstDir))
                        registeredFolders.push_back(uninstDir);
                }
                if (!item.target.empty())
                    addUniqueAlias(item.aliases, std::filesystem::path(item.target).stem().wstring(), item.name);
                entries.push_back(std::move(item));
            }
        }
    }

    const std::size_t desktopCount = entries.size();

    // 2. Enumerate shell:AppsFolder once for Store/MSIX packages and desktop shortcuts.
    struct ShortcutInfo {
        std::wstring name;
        std::wstring exe;
        std::wstring args;
    };
    std::vector<ShortcutInfo> desktopShortcuts;
    std::unordered_map<std::wstring, std::size_t> packageIndexByFullName;

    if (com.usable()) {
        Microsoft::WRL::ComPtr<IShellItem> appsFolder;
        Microsoft::WRL::ComPtr<IEnumShellItems> enumItems;
        if (SUCCEEDED(::SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&appsFolder)))
            && SUCCEEDED(appsFolder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&enumItems)))) {
            std::optional<winrt::Windows::Management::Deployment::PackageManager> pm;
            try {
                pm.emplace();
            } catch (const winrt::hresult_error&) {
            }

            Microsoft::WRL::ComPtr<IShellItem> shellItem;
            while (enumItems->Next(1, shellItem.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
                Microsoft::WRL::ComPtr<IShellItem2> props;
                const std::wstring name = std::wstring(trimmed(shellDisplayName(shellItem.Get(), SIGDN_NORMALDISPLAY)));
                const std::wstring id = shellDisplayName(shellItem.Get(), SIGDN_PARENTRELATIVEPARSING);
                if (name.empty() || id.empty() || FAILED(shellItem.As(&props)))
                    continue;

                const std::wstring fullName = shellString(props.Get(), kPackageFullName);
                if (!fullName.empty()) {
                    const std::wstring fullLower = toLower(fullName);
                    if (const auto it = packageIndexByFullName.find(fullLower); it != packageIndexByFullName.end()) {
                        addUniqueAlias(entries[it->second].aliases, name, entries[it->second].name);
                        continue;
                    }
                    const std::wstring installDir = absolutePath(shellString(props.Get(), kPackageInstallPath));
                    if (isInboxOrSystemPackage(fullName, installDir) || !pm)
                        continue;
                    try {
                        const auto pkg = pm->FindPackageForUser(L"", fullName);
                        if (!pkg || pkg.IsFramework() || pkg.IsResourcePackage() || pkg.IsBundle()
                            || pkg.SignatureKind() == winrt::Windows::ApplicationModel::PackageSignatureKind::System)
                            continue;
                        const auto pkgId = pkg.Id();
                        const std::wstring pkgName(pkgId.Name());
                        if (protectedPackageName(pkgName))
                            continue;
                        if (!appsFolderHasUninstallVerbCached(fullName, id))
                            continue;

                        Entry item;
                        item.kind = Kind::Package;
                        item.id = L"pkg:" + fullName;
                        item.key = fullName;
                        std::wstring pkgDisplay;
                        try {
                            pkgDisplay = std::wstring(pkg.DisplayName());
                        } catch (const winrt::hresult_error&) {
                        }
                        if (!pkgDisplay.empty()
                            && !equalsIgnoreCase(
                                std::wstring_view(pkgDisplay).substr(0, std::min<std::size_t>(12, pkgDisplay.size())),
                                L"ms-resource:"))
                            item.name = std::move(pkgDisplay);
                        else
                            item.name = name;
                        addUniqueAlias(item.aliases, name, item.name);
                        addUniqueAlias(item.aliases, pkgName, item.name);
                        try {
                            item.publisher = std::wstring(pkg.PublisherDisplayName());
                        } catch (const winrt::hresult_error&) {
                        }
                        item.target = id;
                        const auto pkgPath = packageInstallPath(pkg);
                        item.folder = !pkgPath.empty() ? pkgPath : installDir;
                        item.family = std::wstring(pkgId.FamilyName());
                        item.version = formatPackageVersion(pkgId.Version());
                        packageIndexByFullName.emplace(fullLower, entries.size());
                        entries.push_back(std::move(item));
                    } catch (const winrt::hresult_error&) {
                    }
                } else {
                    const std::wstring target = absolutePath(shellString(props.Get(), PKEY_Link_TargetParsingPath));
                    const std::wstring args = std::wstring(trimmed(shellString(props.Get(), PKEY_Link_Arguments)));
                    if (exePath(target) && fileExists(target) && !isAuxiliaryShortcut(name, target)
                        && !isHostedShortcut(target, args) && !isWinShunSelf(name, target, {}))
                        desktopShortcuts.push_back({name, target, args});
                }
            }
        }

        // Also inspect user Desktop .lnk shortcuts for portable apps not in Start Menu.
        if (const auto desktopDir = knownFolderPath(FOLDERID_Desktop); !desktopDir.empty()) {
            std::error_code ec;
            for (std::filesystem::directory_iterator it(desktopDir, ec);
                 !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
                Microsoft::WRL::ComPtr<IShellLinkW> link;
                if (!loadShortcut(it->path(), link))
                    continue;
                wchar_t resolved[MAX_PATH] {};
                if (link->GetPath(resolved, MAX_PATH, nullptr, SLGP_RAWPATH) != S_OK)
                    continue;
                const auto target = absolutePath(resolved);
                wchar_t argsBuf[1024] {};
                std::wstring args;
                if (SUCCEEDED(link->GetArguments(argsBuf, static_cast<int>(std::size(argsBuf)))))
                    args = std::wstring(trimmed(argsBuf));
                const auto name = it->path().stem().wstring();
                if (exePath(target) && fileExists(target) && !isAuxiliaryShortcut(name, target)
                    && !isHostedShortcut(target, args) && !isWinShunSelf(name, target, {}))
                    desktopShortcuts.push_back({name, target, args});
            }
        }
    }

    // 3. Match desktop shortcuts to existing Registry entries (enriching aliases & icons);
    //    unmatched non-system shortcuts become Portable entries (Recycle Bin fallback).
    std::unordered_set<std::wstring> seenPortablePrimary;
    for (const auto& sc : desktopShortcuts) {
        std::size_t bestIdx = desktopCount;
        int bestTier = 99;
        std::size_t bestDepth = 0;
        for (std::size_t i = 0; i < desktopCount; ++i) {
            const Entry& reg = entries[i];
            int tier = 99;
            std::size_t depth = reg.folder.size();
            if (!reg.target.empty() && equalsIgnoreCase(reg.target, sc.exe)) {
                tier = 1;
            } else if (!reg.folder.empty() && !isSharedInstallFolder(reg.folder) && inside(sc.exe, reg.folder)) {
                const bool multiParent = std::ranges::any_of(
                    registeredFolders, [&](const std::wstring& other) { return inside(other, reg.folder); });
                if (nameMatchesProduct(sc.name, reg.name))
                    tier = 2;
                else if (!multiParent)
                    tier = 3;
            } else if (nameMatchesProduct(sc.name, reg.name) && !reg.folder.empty()
                && !commonNonSharedAncestor(sc.exe, reg.folder).empty()) {
                tier = 2;
            } else if (!reg.msi && !reg.command.winget && !isRundll32(reg.command.program)) {
                const auto uninstDir = absolutePath(std::filesystem::path(reg.command.program).parent_path().wstring());
                if (!uninstDir.empty() && !isSharedInstallFolder(uninstDir) && inside(sc.exe, uninstDir)) {
                    tier = nameMatchesProduct(sc.name, reg.name) ? 2 : 3;
                    depth = uninstDir.size();
                } else if (nameMatchesProduct(sc.name, reg.name)
                    && !commonNonSharedAncestor(sc.exe, reg.command.program).empty()) {
                    tier = 2;
                }
            }
            if (tier == 99 && reg.folder.empty() && nameMatchesProduct(sc.name, reg.name)
                && (reg.msi || containsIgnoreCase(reg.command.program, L"\\Package Cache\\"))) {
                tier = 4;
            }
            if (tier == 99)
                continue;
            if (tier < bestTier || (tier == bestTier && depth > bestDepth)) {
                bestTier = tier;
                bestDepth = depth;
                bestIdx = i;
            }
        }
        if (bestIdx < desktopCount) {
            Entry& reg = entries[bestIdx];
            addUniqueAlias(reg.aliases, sc.name, reg.name);
            addUniqueAlias(reg.aliases, std::filesystem::path(sc.exe).stem().wstring(), reg.name);
            if (reg.iconPath.empty() || reg.msi || reg.command.winget || isRundll32(reg.command.program))
                reg.iconPath = sc.exe;
            if (reg.target.empty())
                reg.target = sc.exe;
            continue;
        }

        const auto plan = planPortableRecycle(sc.exe, sc.name, registeredFolders, blockedFolders, blockedIcons);
        if (!plan)
            continue;
        const std::wstring key = toLower(plan->primaryPath);
        if (!seenPortablePrimary.insert(key).second)
            continue;
        Entry item;
        item.kind = Kind::Portable;
        item.id = L"port:" + plan->primaryPath;
        item.key = sc.exe;
        item.name = sc.name;
        item.target = sc.exe;
        item.iconPath = sc.exe;
        item.folder = plan->wholeFolder ? plan->primaryPath
                                        : absolutePath(std::filesystem::path(sc.exe).parent_path().wstring());
        item.wholeFolder = plan->wholeFolder;
        item.recyclePaths = plan->paths;
        addUniqueAlias(item.aliases, std::filesystem::path(sc.exe).stem().wstring(), item.name);
        if (plan->wholeFolder)
            addUniqueAlias(item.aliases, std::filesystem::path(plan->primaryPath).filename().wstring(), item.name);
        entries.push_back(std::move(item));
    }

    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.runtime != b.runtime)
            return !a.runtime;
        return toLower(a.name) < toLower(b.name);
    });
    return entries;
}

std::vector<Match> search(const std::vector<Entry>& entries, const std::wstring& query, bool showRuntimes,
    std::size_t maxRows)
{
    std::vector<Match> out;
    const auto terms = splitTerms(query);
    if (terms.empty()) {
        for (const Entry& e : entries) {
            if (e.runtime && !showRuntimes)
                continue;
            out.push_back({&e, e.runtime ? 30 : 80});
            if (out.size() >= maxRows)
                break;
        }
        return out;
    }

    std::vector<std::optional<ws::pinyin::Matcher>> pinyinMatchers;
    pinyinMatchers.reserve(terms.size());
    for (const auto& t : terms) {
        const std::string ascii = toAsciiLower(t);
        if (ws::pinyin::isPinyinTerm(ascii))
            pinyinMatchers.emplace_back(std::in_place, ascii, false);
        else
            pinyinMatchers.emplace_back(std::nullopt);
    }

    for (const Entry& e : entries) {
        int totalScore = 0;
        bool matchedAll = true;
        for (std::size_t ti = 0; ti < terms.size(); ++ti) {
            const auto& term = terms[ti];
            const ws::pinyin::Matcher* pm = pinyinMatchers[ti] ? &*pinyinMatchers[ti] : nullptr;
            int best = scoreField(e.name, term, pm);
            for (const auto& alias : e.aliases) {
                if (const int s = scoreField(alias, term, pm); s >= 0)
                    best = std::max(best, std::max(1, s - 4));
            }
            if (!e.publisher.empty()) {
                if (const int s = scoreField(e.publisher, term, pm); s >= 0)
                    best = std::max(best, std::max(1, s - 28));
            }
            if (best < 0) {
                matchedAll = false;
                break;
            }
            totalScore += best;
        }
        if (!matchedAll)
            continue;
        int avg = totalScore / static_cast<int>(terms.size());
        if (e.runtime)
            avg = std::max(1, avg - 25);
        out.push_back({&e, avg});
    }

    std::stable_sort(out.begin(), out.end(), [](const Match& a, const Match& b) {
        if (a.score != b.score)
            return a.score > b.score;
        if (a.entry->runtime != b.entry->runtime)
            return !a.entry->runtime;
        return toLower(a.entry->name) < toLower(b.entry->name);
    });
    if (out.size() > maxRows)
        out.resize(maxRows);
    return out;
}

std::wstring openableFolder(const Entry& entry)
{
    if (!entry.folder.empty() && dirExists(entry.folder))
        return entry.folder;
    if (!entry.target.empty()) {
        const auto parent = absolutePath(std::filesystem::path(entry.target).parent_path().wstring());
        if (!parent.empty() && dirExists(parent))
            return parent;
    }
    if (!entry.command.program.empty() && !entry.msi && !entry.command.winget && !isRundll32(entry.command.program)) {
        const auto parent = absolutePath(std::filesystem::path(entry.command.program).parent_path().wstring());
        if (!parent.empty() && dirExists(parent))
            return parent;
    }
    return {};
}

Result run(const Entry& entry)
{
    switch (entry.kind) {
    case Kind::Desktop: return runDesktop(entry);
    case Kind::Package: return runPackage(entry);
    case Kind::Portable: return runPortable(entry);
    }
    return {Outcome::Failed};
}

} // namespace uninstall
