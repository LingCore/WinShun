#pragma once

#include "QuickGridStore.h"
#include "SearchTypes.h"

#include <QString>

#include <functional>
#include <optional>
#include <vector>

namespace ws {

struct QuickGridItem {
    int slot = -1;
    QString key;
    QString path;
    QString name;
    QString target;
    QString iconUrl;
    QString kind; // desktopApp | packagedApp | shortcut | folder | document | otherFile
    SearchResult result;
    bool pinned = false;
    bool available = true;
    int count = 0;
    qint64 last = 0;
    double weight = 0.0;
};

using QuickGridSlots = std::vector<std::optional<QuickGridItem>>;

struct QuickGridCandidate {
    QuickGridItem item;
};

namespace quickgridranking {

// Return true if `path` is an unsupported virtual scheme (plugin, web, settings URI, etc.).
bool isUnsupportedVirtualPath(QStringView path) noexcept;

// Classify an item into one of:
//   "desktopApp" | "packagedApp" | "shortcut" | "folder" | "document" | "otherFile" | "" (unsupported)
QString classifyKind(
    const QString& path,
    AppKind appKind,
    bool isDir,
    const QStringList& documentExtensions);

bool isKindEnabled(const QuickGridStore& store, QStringView kind) noexcept;

// Compute the N*N slots deterministically from store preferences, pins, blacklist,
// and history candidates. Pure logic: no windowing, shell, or disk I/O.
QuickGridSlots computeSlots(
    const QuickGridStore& store,
    const std::vector<QuickGridCandidate>& candidates,
    const std::function<std::optional<QuickGridItem>(const QuickGridPin&)>& resolvePin,
    bool includeAuto = true);

} // namespace quickgridranking

} // namespace ws
