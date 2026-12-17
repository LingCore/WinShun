#include "ShellDisplayName.h"

#include "FileIndex.h"
#include "Pinyin.h"
#include "TextUtil.h"
#include "Unc.h"
#include "Win32Util.h"
#include "Wtf8.h"

#include <QDir>

#include <algorithm>
#include <cctype>
#include <cwchar>
#include <limits>
#include <vector>

namespace ws::shellname {

namespace {

constexpr std::size_t kMaxDesktopIniBytes = 64 * 1024;
constexpr std::size_t kMaxIndexCandidates = 16384;
// Cloud placeholder attributes: never open files that would trigger hydration.
constexpr DWORD kCloudPlaceholderAttrs
    = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN;

std::wstring_view trimWide(std::wstring_view s) noexcept
{
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t' || s.front() == L'\r' || s.front() == L'\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r' || s.back() == L'\n'))
        s.remove_suffix(1);
    return s;
}

bool equalsAsciiCI(std::wstring_view a, std::wstring_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const wchar_t x = a[i] >= L'A' && a[i] <= L'Z' ? static_cast<wchar_t>(a[i] + 32) : a[i];
        const wchar_t y = b[i] >= L'A' && b[i] <= L'Z' ? static_cast<wchar_t>(b[i] + 32) : b[i];
        if (x != y)
            return false;
    }
    return true;
}

bool hasControlChars(std::wstring_view s) noexcept
{
    for (const wchar_t ch : s) {
        if (ch < 0x20 || ch == 0x7F)
            return true;
    }
    return false;
}

std::wstring decodeIniBytes(std::string_view raw)
{
    if (raw.empty())
        return {};
    const auto* bytes = reinterpret_cast<const unsigned char*>(raw.data());
    // UTF-16 LE BOM (standard format written by Windows / WritePrivateProfileStringW)
    if (raw.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) {
        const std::size_t count = (raw.size() - 2) / 2;
        std::wstring out(count, L'\0');
        for (std::size_t i = 0; i < count; ++i)
            out[i] = static_cast<wchar_t>(bytes[2 + i * 2] | (static_cast<unsigned int>(bytes[2 + i * 2 + 1]) << 8));
        return out;
    }
    // UTF-16 BE BOM
    if (raw.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) {
        const std::size_t count = (raw.size() - 2) / 2;
        std::wstring out(count, L'\0');
        for (std::size_t i = 0; i < count; ++i)
            out[i] = static_cast<wchar_t>((static_cast<unsigned int>(bytes[2 + i * 2]) << 8) | bytes[2 + i * 2 + 1]);
        return out;
    }
    // UTF-8 BOM
    bool forceUtf8 = false;
    if (raw.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        raw.remove_prefix(3);
        forceUtf8 = true;
    }
    if (raw.empty())
        return {};
    const auto convert = [&](UINT codePage, DWORD flags) -> std::wstring {
        const int needed = ::MultiByteToWideChar(codePage, flags, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
        if (needed <= 0)
            return {};
        std::wstring out(static_cast<std::size_t>(needed), L'\0');
        if (::MultiByteToWideChar(codePage, flags, raw.data(), static_cast<int>(raw.size()), out.data(), needed) <= 0)
            return {};
        return out;
    };
    if (forceUtf8)
        return convert(CP_UTF8, 0);
    if (std::wstring utf8 = convert(CP_UTF8, MB_ERR_INVALID_CHARS); !utf8.empty())
        return utf8;
    return convert(CP_ACP, 0);
}

bool readSmallLocalFile(const std::wstring& path, std::string& out)
{
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & kCloudPlaceholderAttrs))
        return false;
    const HANDLE handle = ::CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size {};
    bool ok = false;
    if (::GetFileSizeEx(handle, &size) && size.QuadPart > 0 && static_cast<std::size_t>(size.QuadPart) <= kMaxDesktopIniBytes) {
        out.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read = 0;
        if (::ReadFile(handle, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) && read > 0) {
            out.resize(read);
            ok = true;
        }
    }
    ::CloseHandle(handle);
    return ok;
}

std::wstring lowerKey(std::wstring_view path)
{
    std::wstring key(path);
    for (wchar_t& ch : key) {
        if (ch == L'/')
            ch = L'\\';
        else if (ch >= L'A' && ch <= L'Z')
            ch = static_cast<wchar_t>(ch + 32);
    }
    return key;
}

bool sameWideIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept
{
    return a.size() == b.size()
        && ::CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::wstring utf8ToWide(std::string_view utf8)
{
    if (utf8.empty())
        return {};
    std::u16string u16;
    wtf8::decodeAppend(u16, utf8);
    return std::wstring(reinterpret_cast<const wchar_t*>(u16.data()), u16.size());
}

std::string wideToUtf8(std::wstring_view wide)
{
    if (wide.empty())
        return {};
    return wtf8::fromUtf16(std::u16string_view(reinterpret_cast<const char16_t*>(wide.data()), wide.size()));
}

} // namespace

std::wstring parseLocalizedResourceName(std::string_view rawBytes)
{
    const std::wstring text = decodeIniBytes(rawBytes);
    if (text.empty())
        return {};

    bool inShellSection = false;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find_first_of(L"\r\n", pos);
        if (end == std::wstring::npos)
            end = text.size();
        const std::wstring_view line = trimWide(std::wstring_view(text).substr(pos, end - pos));
        pos = end;
        while (pos < text.size() && (text[pos] == L'\r' || text[pos] == L'\n'))
            ++pos;

        if (line.empty() || line.front() == L';' || line.front() == L'#')
            continue;
        if (line.front() == L'[' && line.back() == L']') {
            const std::wstring_view section = trimWide(line.substr(1, line.size() - 2));
            inShellSection = equalsAsciiCI(section, L".ShellClassInfo");
            continue;
        }
        if (!inShellSection)
            continue;
        const std::size_t eq = line.find(L'=');
        if (eq == std::wstring_view::npos)
            continue;
        const std::wstring_view key = trimWide(line.substr(0, eq));
        if (!equalsAsciiCI(key, L"LocalizedResourceName"))
            continue;
        return std::wstring(trimWide(line.substr(eq + 1)));
    }
    return {};
}

bool parseIndirectResource(std::wstring_view value, std::wstring& moduleOut, UINT& idOut)
{
    value = trimWide(value);
    if (value.size() < 3 || value.front() != L'@')
        return false;
    value.remove_prefix(1);

    const std::size_t comma = value.rfind(L',');
    if (comma == std::wstring_view::npos || comma == 0 || comma + 1 >= value.size())
        return false;

    std::wstring_view mod = trimWide(value.substr(0, comma));
    if (mod.size() >= 2 && mod.front() == L'"' && mod.back() == L'"')
        mod = trimWide(mod.substr(1, mod.size() - 2));
    if (mod.empty())
        return false;

    std::wstring_view idPart = trimWide(value.substr(comma + 1));
    // Optional `;fallback` comment after the resource id.
    if (const std::size_t semi = idPart.find(L';'); semi != std::wstring_view::npos)
        idPart = trimWide(idPart.substr(0, semi));
    if (idPart.empty())
        return false;

    if (idPart.front() == L'-' || idPart.front() == L'+')
        idPart.remove_prefix(1);
    if (idPart.empty())
        return false;

    unsigned long parsed = 0;
    for (const wchar_t ch : idPart) {
        if (ch < L'0' || ch > L'9')
            return false;
        parsed = parsed * 10 + static_cast<unsigned long>(ch - L'0');
        if (parsed > 0xFFFFul)
            return false;
    }
    if (parsed == 0)
        return false;

    moduleOut = std::wstring(mod);
    idOut = static_cast<UINT>(parsed);
    return true;
}

Resolver::~Resolver()
{
    for (const auto& [key, mod] : m_modules) {
        if (mod)
            ::FreeLibrary(mod);
    }
}

std::wstring Resolver::resolveModulePath(std::wstring_view moduleSpec, std::wstring_view folderPath) const
{
    if (moduleSpec.empty() || moduleSpec.size() >= 1024)
        return {};
    std::wstring raw(moduleSpec);
    wchar_t expanded[MAX_PATH * 2] {};
    const DWORD len = ::ExpandEnvironmentStringsW(raw.c_str(), expanded, static_cast<DWORD>(std::size(expanded)));
    if (len == 0 || len > std::size(expanded))
        return {};
    std::wstring path(expanded, len - 1);
    for (wchar_t& ch : path) {
        if (ch == L'/')
            ch = L'\\';
    }
    if (unc::isUnc(path))
        return {}; // never map a DLL over SMB/WebDAV

    // Relative path (.\Res.dll or ..\Res.dll) relative to the folder holding desktop.ini.
    if (path.starts_with(L".\\") || path.starts_with(L"..\\")) {
        if (folderPath.empty())
            return {};
        std::wstring combined(folderPath);
        if (!combined.ends_with(L'\\'))
            combined.push_back(L'\\');
        combined += path;
        wchar_t full[MAX_PATH * 2] {};
        const DWORD n = ::GetFullPathNameW(combined.c_str(), static_cast<DWORD>(std::size(full)), full, nullptr);
        if (n == 0 || n >= std::size(full))
            return {};
        path.assign(full, n);
    } else if (path.find_first_of(L"\\:") == std::wstring::npos) {
        // Bare DLL name: check the folder itself first, then System32 (shell32.dll).
        if (!folderPath.empty()) {
            std::wstring local(folderPath);
            if (!local.ends_with(L'\\'))
                local.push_back(L'\\');
            local += path;
            const DWORD attrs = ::GetFileAttributesW(local.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY) && !(attrs & kCloudPlaceholderAttrs))
                return local;
        }
        wchar_t sys[MAX_PATH] {};
        const UINT n = ::GetSystemDirectoryW(sys, MAX_PATH);
        if (n == 0 || n >= MAX_PATH)
            return {};
        path = std::wstring(sys, n) + L'\\' + path;
    }

    if (path.size() < 3 || path[1] != L':' || path[2] != L'\\')
        return {};
    return path;
}

HMODULE Resolver::loadDataModule(const std::wstring& path)
{
    const std::wstring key = lowerKey(path);
    if (const auto it = m_modules.find(key); it != m_modules.end())
        return it->second;

    HMODULE mod = nullptr;
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY) && !(attrs & kCloudPlaceholderAttrs)) {
        // Mapped purely as data + image resource (enables Windows MUI lookup for
        // shell32.dll.mui while never running DllMain or resolving imports).
        mod = ::LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    }
    m_modules.emplace(key, mod);
    return mod;
}

std::wstring Resolver::resolveValue(std::wstring_view rawValue, std::wstring_view folderPath)
{
    rawValue = trimWide(rawValue);
    if (rawValue.empty())
        return {};
    if (rawValue.front() != L'@') {
        if (hasControlChars(rawValue))
            return {};
        return std::wstring(rawValue);
    }

    std::wstring moduleSpec;
    UINT resourceId = 0;
    if (!parseIndirectResource(rawValue, moduleSpec, resourceId))
        return {};
    const std::wstring modulePath = resolveModulePath(moduleSpec, folderPath);
    if (modulePath.empty())
        return {};
    const HMODULE mod = loadDataModule(modulePath);
    if (!mod)
        return {};

    // Read length + pointer directly from the string table without truncation.
    const wchar_t* ptr = nullptr;
    const int length = ::LoadStringW(mod, resourceId, reinterpret_cast<LPWSTR>(&ptr), 0);
    if (length <= 0 || !ptr)
        return {};
    const std::wstring_view resolved = trimWide(std::wstring_view(ptr, static_cast<std::size_t>(length)));
    if (resolved.empty() || hasControlChars(resolved))
        return {};
    return std::wstring(resolved);
}

std::string Resolver::resolveFolder(std::wstring_view folderPath, std::string_view diskNameUtf8)
{
    if (folderPath.empty() || unc::isUnc(folderPath))
        return {};
    while (folderPath.size() > 3 && folderPath.ends_with(L'\\'))
        folderPath.remove_suffix(1);
    if (folderPath.size() <= 3) // drive roots ("C:\") have volume labels, not desktop.ini folder names
        return {};

    const std::wstring folder(folderPath);
    const DWORD attrs = ::GetFileAttributesW(folder.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & kCloudPlaceholderAttrs))
        return {};
    // Windows Explorer only honors desktop.ini when the folder itself carries
    // Read-Only or System. Checking this first skips ordinary folders in 1 call.
    if (!(attrs & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)))
        return {};

    std::string raw;
    if (!readSmallLocalFile(folder + L"\\desktop.ini", raw))
        return {};

    const std::wstring rawValue = parseLocalizedResourceName(raw);
    if (rawValue.empty())
        return {};
    const std::wstring resolved = resolveValue(rawValue, folder);
    if (resolved.empty())
        return {};

    const std::wstring diskWide = utf8ToWide(diskNameUtf8);
    if (!diskWide.empty() && sameWideIgnoreCase(resolved, diskWide))
        return {};

    return wideToUtf8(resolved);
}

QString Resolver::resolveFolderQ(const QString& folderPath, const QString& diskName)
{
    if (folderPath.isEmpty())
        return {};
    const std::wstring widePath = QDir::toNativeSeparators(folderPath).toStdWString();
    const std::string diskUtf8 = wtf8::fromUtf16(wtf8::view(diskName));
    const std::string resolved = resolveFolder(widePath, diskUtf8);
    return resolved.empty() ? QString() : wtf8::toQString(resolved);
}

QString folderDisplayName(const QString& folderPath)
{
    if (folderPath.isEmpty())
        return {};
    const QString native = QDir::toNativeSeparators(folderPath);
    const qsizetype slash = native.lastIndexOf(u'\\');
    const QString diskName = slash >= 0 && slash + 1 < native.size() ? native.mid(slash + 1) : native;
    Resolver resolver;
    return resolver.resolveFolderQ(native, diskName);
}

RefreshStats refreshIndex(FileIndex& index, std::stop_token stop)
{
    struct Candidate {
        EntryId id = kNoEntry;
        std::wstring path;
        std::string diskName;
    };

    std::vector<Candidate> candidates;
    std::uint64_t generation = 0;
    {
        const auto lock = index.longReadLock();
        generation = index.generation();

        // Step 1: collect every stored name offset equal to "desktop.ini"
        // (usually 1-3 interned offsets across millions of entries).
        std::vector<std::uint32_t> iniOffsets;
        const std::size_t nameChunks = index.nameChunkCount();
        for (std::size_t c = 0; c < nameChunks; ++c) {
            if (stop.stop_requested())
                return {};
            index.forEachName(c, [&](std::uint32_t offset, std::string_view name) {
                if (name.size() == 11 && text::equalsIgnoreAsciiCase(name, "desktop.ini"))
                    iniOffsets.push_back(offset);
            });
        }

        if (!iniOffsets.empty()) {
            std::ranges::sort(iniOffsets);
            const auto matchesIni = [&](std::uint32_t offset) noexcept {
                if (iniOffsets.size() <= 4) {
                    for (const std::uint32_t o : iniOffsets) {
                        if (o == offset)
                            return true;
                    }
                    return false;
                }
                return std::ranges::binary_search(iniOffsets, offset);
            };

            std::vector<EntryId> parentIds;
            const std::size_t chunks = index.chunkCount();
            for (std::size_t c = 0; c < chunks; ++c) {
                if (stop.stop_requested())
                    return {};
                const auto entries = index.scanChunk(c);
                for (std::size_t i = 0; i < entries.size(); ++i) {
                    const EntryScan& e = entries[i];
                    if (e.isDir() || e.isDeleted() || e.parent == kNoEntry || !matchesIni(e.nameOffset))
                        continue;
                    const EntryScan& parent = index.scan(e.parent);
                    if (!parent.isDir() || (parent.flags & (EntryFlag::Deleted | EntryFlag::Root | EntryFlag::Remote | EntryFlag::Offline)))
                        continue;
                    parentIds.push_back(e.parent);
                    if (parentIds.size() >= kMaxIndexCandidates)
                        break;
                }
                if (parentIds.size() >= kMaxIndexCandidates)
                    break;
            }

            std::ranges::sort(parentIds);
            parentIds.erase(std::unique(parentIds.begin(), parentIds.end()), parentIds.end());
            candidates.reserve(parentIds.size());
            for (const EntryId id : parentIds) {
                std::wstring path = index.wpath(id);
                if (path.empty() || unc::isUnc(path))
                    continue;
                candidates.push_back({id, std::move(path), std::string(index.name(id))});
            }
        }
    }

    if (stop.stop_requested())
        return {};

    // Step 2: resolve desktop.ini and any resource strings completely outside
    // any index lock, freeing every mapped resource DLL before returning.
    struct Resolved {
        EntryId id = kNoEntry;
        std::wstring path;
        std::string name;
    };
    std::vector<Resolved> resolved;
    resolved.reserve(candidates.size());
    {
        Resolver resolver;
        for (const Candidate& c : candidates) {
            if (stop.stop_requested())
                return {};
            if (std::string name = resolver.resolveFolder(c.path, c.diskName); !name.empty())
                resolved.push_back({c.id, c.path, std::move(name)});
        }
    }

    if (stop.stop_requested())
        return {};

    // Step 3: compare under readLock() first so unchanged passes never bump
    // writeCount() (which triggers the launcher's auto-refresh banner).
    const auto buildTable = [&]() {
        std::vector<FileIndex::DisplayName> table;
        table.reserve(resolved.size());
        const bool sameGen = index.generation() == generation;
        const std::size_t slotCount = index.slotCount();
        for (const Resolved& r : resolved) {
            const EntryId id = sameGen ? r.id : index.findPath(r.path);
            if (id == kNoEntry || id >= slotCount)
                continue;
            const EntryScan& e = index.scan(id);
            if (!e.isDir() || e.isDeleted())
                continue;
            table.push_back({id, r.name, pinyin::hasHan(r.name)});
        }
        std::ranges::sort(table, [](const FileIndex::DisplayName& a, const FileIndex::DisplayName& b) {
            return a.id < b.id;
        });
        table.erase(std::unique(table.begin(), table.end(),
                        [](const FileIndex::DisplayName& a, const FileIndex::DisplayName& b) { return a.id == b.id; }),
            table.end());
        return table;
    };

    {
        const auto lock = index.readLock();
        const auto current = index.displayNames();
        const auto next = buildTable();
        if (current.size() == next.size() && std::equal(current.begin(), current.end(), next.begin()))
            return {.candidates = candidates.size(), .resolved = resolved.size(), .changed = false};
    }

    if (stop.stop_requested())
        return {};

    bool changed = false;
    {
        auto lock = index.writeLock();
        changed = index.setDisplayNames(buildTable());
    }

    return {.candidates = candidates.size(), .resolved = resolved.size(), .changed = changed};
}

} // namespace ws::shellname
