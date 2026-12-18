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

// Raw `[.ShellClassInfo]` fields parsed from `desktop.ini` in a single pass.
struct DesktopIni {
    std::wstring localizedResourceName;
    std::wstring iconResource;
    std::wstring iconFile;
    std::wstring iconIndex;
};

// Parses `[.ShellClassInfo]` fields (`LocalizedResourceName`, `IconResource`,
// `IconFile`, `IconIndex`) from raw `desktop.ini` bytes (UTF-16 LE/BE BOM,
// UTF-8 BOM, UTF-8, or system ANSI fallback).
DesktopIni parseDesktopIni(std::string_view rawBytes);

// Parses `[.ShellClassInfo] / LocalizedResourceName` from raw `desktop.ini`
// bytes (UTF-16 LE/BE BOM, UTF-8 BOM, UTF-8, or system ANSI fallback).
// Returns empty when absent or blank.
std::wstring parseLocalizedResourceName(std::string_view rawBytes);

// Parses `@module,-id` or `@"path, with comma",-id` into its module path and
// positive Windows string-table resource id (1..65535).
bool parseIndirectResource(std::wstring_view value, std::wstring& moduleOut, UINT& idOut);

// Parses a `desktop.ini` `IconResource` value (`path,index`, `"path, with comma",index`,
// `@path,-id`, or bare `path` defaulting to index 0).
bool parseIconSpec(std::wstring_view value, std::wstring& moduleOut, int& indexOut);

// Parses `[.ShellClassInfo]` custom folder icon from raw `desktop.ini` bytes:
// prefers `IconResource`, falling back to legacy `IconFile` + `IconIndex`.
bool parseIconResource(std::string_view rawBytes, std::wstring& moduleOut, int& indexOut);

struct FolderInfo {
    std::string displayName; // WTF-8; empty when absent or same as disk name
    std::string iconSpec; // WTF-8, canonical "<resolvedLocalPath>,<index>"; empty when none
};

struct FolderInfoQ {
    QString displayName;
    QString iconSpec;
};

// Resolves folder display names and custom icons from `desktop.ini` within one
// batch/pass. Referenced resource DLLs are mapped strictly as data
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

    // Resolves a parsed icon module path + index for a folder at `folderPath`
    // into a canonical local `"<absPath>,<index>"` WTF-8 spec, or empty when
    // the file does not exist locally or is remote/offline.
    std::string resolveIconValue(std::wstring_view moduleSpec, int index, std::wstring_view folderPath) const;

    // Reads `folderPath\desktop.ini` once if `folderPath` is a local, non-offline
    // directory marked Read-Only or System (Explorer's rule), resolving both
    // its display name (when different from `diskNameUtf8`) and custom icon spec.
    FolderInfo resolveFolderInfo(std::wstring_view folderPath, std::string_view diskNameUtf8);

    // Convenience QString overload for live directory listings and recent items.
    FolderInfoQ resolveFolderInfoQ(const QString& folderPath, const QString& diskName);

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

// One-shot convenience lookups for a single local folder path.
FolderInfoQ folderInfo(const QString& folderPath);
QString folderDisplayName(const QString& folderPath);
QString folderIcon(const QString& folderPath);

struct RefreshStats {
    std::size_t candidates = 0;
    std::size_t resolved = 0;
    std::size_t iconsResolved = 0;
    bool changed = false;
};

// Scans `index` for live `desktop.ini` entries under `longReadLock()`, reads
// and resolves their parent folders' display names and custom icons outside
// any lock, and publishes the resulting sparse tables to `index` under
// `writeLock()`.
RefreshStats refreshIndex(FileIndex& index, std::stop_token stop = {});

} // namespace shellname
} // namespace ws
