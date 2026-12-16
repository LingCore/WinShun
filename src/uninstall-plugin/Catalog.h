#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace uninstall {

enum class Kind { Desktop, Package, Portable };

struct Command {
    std::wstring program;
    std::wstring arguments;
    bool quiet = false;
    bool winget = false;

    bool operator==(const Command&) const = default;
};

struct Entry {
    Kind kind = Kind::Desktop;
    std::wstring id;        // Stable identifier within snapshot
    std::wstring key;       // Desktop: Uninstall subkey; Package: PackageFullName; Portable: target file
    std::wstring name;      // Display name
    std::wstring publisher;
    std::wstring version;
    std::wstring folder;    // Install folder (Desktop/Package) or recycled folder (Portable wholeFolder)
    std::wstring target;    // Desktop: primary exe if known; Package: AUMID; Portable: exe/lnk path
    std::wstring iconPath;  // Desktop/Portable: file path for "file:" icon
    std::wstring family;    // Package: PackageFamilyName
    std::vector<std::wstring> aliases;      // Shortcut names, exe stems, extra app names in same package
    std::vector<std::wstring> recyclePaths; // Portable: primary path + verified shortcuts
    Command command;        // Desktop only
    unsigned long view = 0; // Desktop only
    unsigned long sizeKb = 0;
    bool machine = false;   // Desktop only
    bool msi = false;       // Desktop only
    bool runtime = false;   // VC++/.NET/SDK runtime or driver component
    bool wholeFolder = false; // Portable: true = recycle folder, false = recycle file

    bool operator==(const Entry&) const = default;
};

struct Match {
    const Entry* entry = nullptr;
    int score = 0;
};

// Lightweight hash of Uninstall keys, per-user package repository, Start menu
// folders and Desktop shortcuts: changes when apps are installed or removed.
std::uint64_t catalogFingerprint();

// Forward-enumerates all removable Desktop registry entries, Store/MSIX
// packages, and unregistered portable desktop apps.
std::vector<Entry> scanAll();

// Filters and ranks `entries` against `query` (supports multi-word, case-folded,
// word-initials and Chinese pinyin matching). Runtime/SDK components are hidden
// when `query` is empty and `showRuntimes` is false, and always searchable by name.
std::vector<Match> search(const std::vector<Entry>& entries, const std::wstring& query, bool showRuntimes,
    std::size_t maxRows);

// Folder to open for Ctrl+Enter ("Open install folder"), or empty if none.
std::wstring openableFolder(const Entry& entry);

enum class Outcome { Removed, Leftovers, Restart, Cancelled, Changed, Failed, Unverified };

struct Result {
    Outcome outcome = Outcome::Failed;
    unsigned long error = 0;
    int cleaned = 0;
    int shortcuts = 0;
};

// Executes the uninstall (Desktop / Store / MSIX) or Recycle Bin move (Portable).
// Blocks until completion (including UAC). Call on a worker thread.
Result run(const Entry& entry);

} // namespace uninstall
