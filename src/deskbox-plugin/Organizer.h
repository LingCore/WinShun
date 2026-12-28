// Rule-based auto-organization with dry-run preview, safe non-destructive
// collision resolution, and transactional Undo log for winshun.deskbox.
// Never follows symlinks/junctions and never overwrites existing files.
#pragma once

#include "Model.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace deskbox {

struct PlannedMove {
    std::filesystem::path from;
    std::filesystem::path to;
    std::string ruleId;
    std::string ruleName;
    bool renamedForCollision = false;
    std::string identity; // Native desktop file identity at preview time.
};

struct OrganizePlan {
    std::vector<PlannedMove> moves;
    bool nativeDesktop = false;
    std::filesystem::path desktop;
    std::string storageParent;
    bool storageUnavailable = false;
    int skippedSystem = 0;
    int skippedReparse = 0;
    int skippedUnmatched = 0;
};

struct UndoMove {
    std::string from; // original path before organize (UTF-8)
    std::string to; // destination path after organize (UTF-8)
    std::string identity;
};

struct UndoBatch {
    std::string id;
    std::int64_t timestampSec = 0;
    std::vector<UndoMove> moves;
    std::string storageParent; // snapshot for undo after changing the category location
    std::string desktop;
    std::vector<std::string> createdDirs; // dirs created during execution (UTF-8)
};

struct OrganizeResult {
    std::vector<UndoMove> completed;
    int moved = 0;
    int failed = 0;
    std::string batchId;
    std::string lastError;
};

struct UndoResult {
    int restored = 0;
    int skipped = 0;
    int failed = 0;
    int removedEmptyDirs = 0;
    std::string batchId;
    std::string lastError;
};

// Case-insensitive wildcard matcher supporting '*' and '?'.
bool wildcardMatch(const std::wstring& text, const std::wstring& pattern);

// Returns a non-colliding target path ("report (2).pdf" if "report.pdf" exists
// or is already reserved in `reserved`).
std::filesystem::path uniqueDestination(const std::filesystem::path& targetDir, const std::wstring& fileName,
    const std::vector<std::filesystem::path>& reserved, bool* renamed = nullptr);

// Dry-run planner: scans top-level regular files in each rule's sourceFolder
// (skipping hidden/system/reparse-point items and directories).
OrganizePlan planOrganize(const std::vector<OrganizeRule>& rules, std::int64_t nowUnixSec = 0);

OrganizePlan planNativeDesktop(const LayoutState& layout, const std::filesystem::path& desktop);

// Executes `plan`, persists an UndoBatch in `<dataDir>/undo.json`.
// When `useShellOp` is true, uses Windows IFileOperation (Explorer Ctrl+Z friendly);
// otherwise uses MoveFileExW (used in unit tests or headless fallback).
OrganizeResult executeOrganizePlan(const OrganizePlan& plan, const std::filesystem::path& dataDir, bool useShellOp = false,
    const std::atomic<bool>* stopping = nullptr);

// Undo history management (`<dataDir>/undo.json`, retains latest 20 batches).
std::vector<UndoBatch> loadUndoHistory(const std::filesystem::path& dataDir, bool* readable = nullptr);
UndoResult undoLastOrganize(const std::filesystem::path& dataDir, const std::atomic<bool>* stopping = nullptr);

} // namespace deskbox
