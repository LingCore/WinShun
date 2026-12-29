// Core data model, layout persistence, snapping/clamping geometry and presets
// for winshun.deskbox. Plain C++ + winshun::Json so tests compile it directly.
#pragma once

#include "winshun.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace deskbox {

enum class BoxKind { Folder, Smart, Note };
enum class SortBy { Name, Modified, Size, Type };
enum class ViewMode { Inherit, Grid, List };

using FilePaths = std::vector<std::wstring>;

struct Tab {
    std::string id;
    std::string title;
    BoxKind kind = BoxKind::Folder;

    // Folder portal target (UTF-8 path; supports %DESKTOP%, %DOWNLOADS%, %DOCUMENTS%, etc.)
    std::string folderPath;
    // Optional non-destructive category filter for Folder tabs:
    // "" (all) | "apps" (.lnk/.url/.exe) | "docs" | "images" | "folders" | "others"
    std::string filterMode;

    // Smart box query forwarded to Win顺 `search_files` / `recent_files`
    std::string smartQuery;
    std::string smartScope = "all"; // all | files | folders | recent
    int smartDays = 7; // for recent or date-bounded smart boxes (0 = no day bound)
    int smartLimit = 40;

    // Note box target (UTF-8 path to local .md/.txt file; empty -> auto file in dataDir/notes/)
    std::string notePath;

    SortBy sortBy = SortBy::Name;
    bool sortDesc = false;
    ViewMode viewMode = ViewMode::Inherit;

    // Each visited subfolder has its own order. The empty key is the tab root.
    std::map<std::wstring, FilePaths> manualOrders;

    bool operator==(const Tab&) const = default;
};

struct Box {
    std::string id;
    int x = 0; // logical pixels relative to virtual desktop origin (or monitor work area)
    int y = 0; // Saved header position. Expanding may temporarily shift the window up.
    int width = 340;
    int height = 280;
    bool collapsed = false; // rolled up to header bar
    bool edgeDock = false; // auto-tuck into slim screen-edge capsule when mouse leaves
    std::string dockEdge; // "" | "top" | "left" | "right"
    bool privacy = false; // per-box privacy shield (blurs/masks items when privacy or always)
    bool locked = false; // lock position & size
    std::string accentHex; // optional "#RRGGBB" header tint; empty = follow Win顺 theme
    int activeTab = 0;
    std::vector<Tab> tabs;

    const Tab* currentTab() const noexcept
    {
        if (tabs.empty())
            return nullptr;
        const int idx = (activeTab >= 0 && activeTab < static_cast<int>(tabs.size())) ? activeTab : 0;
        return &tabs[static_cast<std::size_t>(idx)];
    }
    Tab* currentTab() noexcept
    {
        if (tabs.empty())
            return nullptr;
        const int idx = (activeTab >= 0 && activeTab < static_cast<int>(tabs.size())) ? activeTab : 0;
        return &tabs[static_cast<std::size_t>(idx)];
    }

    bool operator==(const Box&) const = default;
};

struct OrganizeRule {
    std::string id;
    std::string name;
    bool enabled = true;
    std::string sourceFolder; // empty -> Desktop
    std::string targetFolder; // relative subfolder under sourceFolder, or absolute path
    std::vector<std::string> extensions; // lowercase without dot, e.g. "pdf", "docx"
    std::string namePattern; // wildcard pattern (*, ?), optional
    int olderThanDays = 0; // 0 = any age

    bool operator==(const OrganizeRule&) const = default;
};

// Physical screen point under the icon, including negative coordinates on secondary displays.
struct DesktopPosition {
    int x = 0;
    int y = 0;
    bool operator==(const DesktopPosition&) const = default;
};

struct LayoutState {
    int version = 1;
    bool hidden = false; // user toggled hide-all boxes
    bool privacyMode = false; // global privacy shield
    bool externalFolders = false; // open subfolders with WinShun's file manager
    bool nativeDesktop = false; // Missing in layouts from 1.10 and earlier.
    bool hideDesktopIcons = false; // opt-in system desktop icon hide
    bool nativeDesktopOfferShown = false; // Legacy layouts hiding the Windows icon list.
    bool onboardingShown = false; // true after first-run welcome card has been shown
    std::map<std::wstring, DesktopPosition> desktopIcons;
    std::vector<Box> boxes;
    std::vector<OrganizeRule> rules;
    // Empty uses the Windows Desktop. Only built-in category tabs follow this setting.
    std::string storageParent;

    bool operator==(const LayoutState&) const = default;
};

struct RectI {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    int width() const noexcept { return right - left; }
    int height() const noexcept { return bottom - top; }
    bool operator==(const RectI&) const = default;
};

// Geometry constants (logical pixels at 96 DPI).
inline constexpr int kMinBoxWidth = 220;
inline constexpr int kMinBoxHeight = 140;
inline constexpr int kCollapsedHeight = 38;
inline constexpr int kSnapGrid = 8;
inline constexpr int kSnapEdge = 12;
inline constexpr int kSnapGap = 6;
inline constexpr int kScreenMargin = 12;

std::string kindToString(BoxKind k);
BoxKind kindFromString(const std::string& s);
std::string sortToString(SortBy s);
SortBy sortFromString(const std::string& s);
std::string viewToString(ViewMode v);
ViewMode viewFromString(const std::string& s);

// Expands known placeholders (%DESKTOP%, %DOWNLOADS%, %DOCUMENTS%, %PICTURES%,
// %USERPROFILE%) to real Windows Known Folder paths (UTF-8).
std::string resolveKnownPath(const std::string& raw);

// Generates a unique short opaque ID ("b-...", "t-...", "r-...").
std::string makeId(const char* prefix);

// Convert only legacy category tabs. Custom folder mappings and desktop coordinates survive.
void useNativeDesktop(LayoutState& state);
std::string storageCategory(const Tab& tab);
std::optional<std::string> chosenStorageParent(const std::string& selected);
std::filesystem::path storageRoot(const std::string& parent, const std::filesystem::path& desktop);
std::string resolveTabPath(const Tab& tab, const std::string& parent);
bool safeStorageDirectory(const std::filesystem::path& folder, bool create, const std::string& parent);
LayoutState defaultLayout(const RectI& workArea, bool chinese);
// One-click categorized desktop layout: organizes Desktop into clean non-destructive
// category boxes (Apps, Documents & Files, Folders, Recent + Note) without moving files.
LayoutState categorizedDesktopLayout(const RectI& workArea, bool chinese);
std::vector<OrganizeRule> defaultOrganizeRules(bool chinese);

// Returns true if an entry (`isFolder`, lowercase extension without dot) belongs to `filterMode`.
bool matchesCategoryFilter(const std::string& filterMode, bool isFolder, const std::wstring& lowerExt);

// Geometry helpers: clamp inside monitor work area and snap to grid + neighbors.
// Temporary per-monitor fit. Never write the projected bounds into the saved layout.
std::vector<RectI> fitBoxRects(const std::vector<Box>& boxes, const std::vector<RectI>& workAreas);
RectI clampBoxRect(RectI rect, const RectI& workArea, bool collapsed);
struct MoveSnap {
    bool grid = false;
    bool collapsed = false;
    int gap = kSnapGap;
};
RectI snapBoxRect(RectI rect, const RectI& workArea, const std::vector<RectI>& siblings,
    MoveSnap options = {}, bool* didSnap = nullptr);
RectI snapResizeRect(RectI rect, int resizeMask, const RectI& workArea, const std::vector<RectI>& siblings,
    int gap = kSnapGap, bool* didSnap = nullptr);

bool moveActiveTab(Box& box, int slot);
// Merge a tab from source box into target box (removes source box if emptied).
bool mergeTabIntoBox(LayoutState& state, const std::string& sourceBoxId, const std::string& tabId, const std::string& targetBoxId);
// Merge every tab of source box into target box, preserving source's active tab as the newly selected one.
bool mergeBoxIntoBox(LayoutState& state, const std::string& sourceBoxId, const std::string& targetBoxId);
// Split a tab out of a multi-tab box into its own independent box placed at (x, y).
std::optional<std::string> splitTabToNewBox(LayoutState& state, const std::string& sourceBoxId, const std::string& tabId, int x, int y);

// Determines which screen edge ("top" | "left" | "right") a box is closest to for edge docking.
std::string nearestDockEdge(const RectI& rect, const RectI& workArea);
// Computes the slim capsule rectangle (logical pixels) when tucked against `dockEdge`.
RectI edgeCapsuleRect(const RectI& expandedRect, const RectI& workArea, const std::string& dockEdge);

// Serialization.
winshun::Json toJson(const Tab& t);
Tab tabFromJson(const winshun::Json& j);
winshun::Json toJson(const Box& b);
Box boxFromJson(const winshun::Json& j);
winshun::Json toJson(const OrganizeRule& r);
OrganizeRule ruleFromJson(const winshun::Json& j);
winshun::Json toJson(const LayoutState& s);
std::optional<LayoutState> layoutFromJson(const winshun::Json& j);

// File persistence (UTF-8 paths via winshun::fsPath, atomic temp+rename).
bool saveLayoutFile(const std::filesystem::path& file, const LayoutState& state, std::string* error = nullptr);
std::optional<LayoutState> loadLayoutFile(const std::filesystem::path& file, std::string* error = nullptr);

// Layout backup snapshots under `<dataDir>/backups/`.
struct BackupInfo {
    std::string name;
    std::filesystem::path path;
    int boxCount = 0;
    std::filesystem::file_time_type modified {};
    bool operator==(const BackupInfo&) const = default;
};
std::optional<std::filesystem::path> createLayoutBackup(const std::filesystem::path& dataDir, const LayoutState& state, std::string* error = nullptr);
std::vector<BackupInfo> listLayoutBackups(const std::filesystem::path& dataDir);

} // namespace deskbox
