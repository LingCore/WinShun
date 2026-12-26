// Non-intrusive conflict detector for winshun.deskbox:
//   - Scans running processes via CreateToolhelp32Snapshot (<2 ms, read-only)
//     to spot competing desktop organizers (Coodesker, Fences, DeskBox,
//     PecoFence, Tencent DesktopMgr, 360 Desktop, XiaoZhi, etc.).
//   - Checks Win顺's WinShun.ini (read-only) for desktop double-click
//     FolderMenu overlap when doubleClickHide is enabled.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace deskbox {

struct ConflictReport {
    std::vector<std::string> thirdPartyApps; // friendly localized names of running desktop organizers
    bool winShunFolderMenuDblClick = false; // Win顺 FolderMenu double-click desktop is also enabled

    bool any() const noexcept { return !thirdPartyApps.empty() || winShunFolderMenuDblClick; }
    bool operator==(const ConflictReport&) const = default;
};

// Matches a process executable filename (e.g. L"Coodesker.exe") against known
// third-party desktop organizers. Returns empty string if unrelated.
std::string matchOrganizerProcessName(std::wstring_view exeName, bool chinese);

// Parses WinShun.ini contents (read-only) and returns true when Win顺's
// FolderMenu is enabled on the desktop with double-click activation.
bool parseWinShunFolderMenuConflict(std::string_view iniContent);

// Runs a fast (<2 ms) read-only conflict check on the current machine.
ConflictReport detectDesktopConflicts(bool doubleClickHideEnabled, bool chinese);

} // namespace deskbox
