#pragma once

#include <QString>

#include <cstddef>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace ws {

class FileIndex;

namespace shellname {

// Parses `[.ShellClassInfo] / LocalizedResourceName` from raw `desktop.ini`
// bytes (UTF-16 LE/BE BOM, UTF-8 BOM, UTF-8, or system ANSI fallback).
// Returns empty when absent or blank.
std::wstring parseLocalizedResourceName(std::string_view rawBytes);

// Parses `@module,-id` or `@"path, with comma",-id` into its module path and
// positive Windows string-table resource id (1..65535).
bool parseIndirectResource(std::wstring_view value, std::wstring& moduleOut, UINT& idOut);

// Resolves folder display names from `desktop.ini` within one batch/pass.
// Referenced resource DLLs are mapped strictly as data
// (`LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE`, so no DLL code
// ever runs) and all handles are released when the Resolver is destroyed so
// user-built resource DLLs are never kept locked.
class Resolver {
public:
    Resolver() = default;
    ~Resolver();
    Resolver(const Resolver&) = delete;
    Resolver& operator=(const Resolver&) = delete;

    // Resolves a raw `LocalizedResourceName` value (plain text or `@dll,-id`)
    // for a folder at `folderPath`. Returns empty on failure.
    std::wstring resolveValue(std::wstring_view rawValue, std::wstring_view folderPath);

    // Reads `folderPath\desktop.ini` if `folderPath` is a local, non-offline
    // directory marked Read-Only or System (Explorer's rule), resolves its
    // Shell display name, and returns it as UTF-8 when it differs from
    // `diskNameUtf8` (case-insensitively). Returns empty otherwise.
    std::string resolveFolder(std::wstring_view folderPath, std::string_view diskNameUtf8);

    // Convenience QString overload for live directory listings and recent items.
    QString resolveFolderQ(const QString& folderPath, const QString& diskName);

private:
    HMODULE loadDataModule(const std::wstring& path);
    std::wstring resolveModulePath(std::wstring_view moduleSpec, std::wstring_view folderPath) const;

    // Normalized lower-case path -> mapped data-only HMODULE (nullptr = failed).
    std::unordered_map<std::wstring, HMODULE> m_modules;
};

// One-shot convenience lookup for a single local folder path.
QString folderDisplayName(const QString& folderPath);

struct RefreshStats {
    std::size_t candidates = 0;
    std::size_t resolved = 0;
    bool changed = false;
};

// Scans `index` for live `desktop.ini` entries under `longReadLock()`, reads
// and resolves their parent folders' display names outside any lock, and
// publishes the resulting sparse alias table to `index` under `writeLock()`.
RefreshStats refreshIndex(FileIndex& index, std::stop_token stop = {});

} // namespace shellname
} // namespace ws
