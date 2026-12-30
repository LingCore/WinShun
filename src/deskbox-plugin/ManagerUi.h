// Native Win顺 hostUi window builder & event handler for winshun.deskbox:
//   - Main Manager window (Boxes, Auto-Organize preview/execute/undo, Backups)
//   - Quick Note editor window (edits local Markdown files for Note tabs)
#pragma once

#include "ConflictCheck.h"
#include "Look.h"
#include "Model.h"
#include "Organizer.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace deskbox {

struct RuleDraft {
    std::string name;
    std::string source;
    std::string target;
    std::string exts;
    std::string pattern;
};

struct FolderDraft {
    std::string title;
    std::string path;
};

struct ManagerState {
    std::string activeTab = "boxes"; // boxes | organize | backups
    std::string panel = "none"; // none | add_folder | add_smart | add_note | add_rule | preview_organize | delete_backup
    std::string noticeText;
    std::string noticeTone; // ok | warn | error
    std::optional<BackupInfo> pendingDeletion;
    std::optional<std::string> storageDraft;
    std::optional<RuleDraft> ruleDraft;
    std::optional<FolderDraft> folderDraft;
    void clearDrafts()
    {
        storageDraft.reset();
        ruleDraft.reset();
        folderDraft.reset();
    }
    OrganizePlan lastPlan;
    std::string editingNoteBoxId;
    std::string editingNoteTabId;
    std::string editingNoteTitle;
    std::string editingNoteText;

    std::string renameKind; // "file" | "tab"
    std::string renameTargetPath;
    std::string renameBoxId;
    std::string renameTabId;
    std::string renameInitial;
    int boxOpacityPct = 72;
    int boxBlurPct = 60;
    int edgeExpandDelayMs = 0;
    int edgeCollapseDelayMs = 350;
};

// Builds the Win顺 `ui_open` / `ui_update` JSON spec for the Manager window.
winshun::Json buildManagerWindow(const LayoutState& layout, const ManagerState& ui,
    const std::vector<UndoBatch>& undoHistory, const std::vector<BackupInfo>& backups,
    Lang lang, const ConflictReport& conflicts = {});

// Builds the Win顺 `ui_open` JSON spec for the one-time Welcome & Conflict Check card.
winshun::Json buildWelcomeWindow(const ConflictReport& conflicts, bool doubleClickHide, Lang lang, bool native = true);

// Builds the Win顺 `ui_open` JSON spec for editing a Quick Note tab.
winshun::Json buildNoteEditorWindow(const ManagerState& ui, Lang lang);

// Builds the Win顺 `ui_open` JSON spec for renaming a file/folder or a tab.
winshun::Json buildRenameWindow(const ManagerState& ui, Lang lang);

} // namespace deskbox
