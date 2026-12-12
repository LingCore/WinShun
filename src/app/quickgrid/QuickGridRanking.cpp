#include "QuickGridRanking.h"

#include "AppCatalog.h"
#include "PathText.h"

#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace ws::quickgridranking {

bool isUnsupportedVirtualPath(QStringView path) noexcept
{
    if (path.isEmpty())
        return true;
    if (isAppLaunchPath(path))
        return false;
    // Exclude web URLs, Windows settings URIs, WinShun internal/plugin commands
    const auto starts = [&](QStringView prefix) {
        return path.startsWith(prefix, Qt::CaseInsensitive);
    };
    if (starts(u"http://") || starts(u"https://") || starts(u"ms-settings:")
        || starts(u"winshun:") || starts(u"winshun-plugin:") || starts(u"shell:")
        || starts(u"control:") || starts(u"windowsdefender:")) {
        return true;
    }
    return false;
}

QString classifyKind(
    const QString& path,
    AppKind appKind,
    bool isDir,
    const QStringList& documentExtensions)
{
    if (isUnsupportedVirtualPath(path))
        return {};

    switch (appKind) {
    case AppKind::Store:
    case AppKind::Package:
    case AppKind::System:
        return u"packagedApp"_s;
    case AppKind::Desktop:
        if (path.endsWith(u".lnk"_s, Qt::CaseInsensitive))
            return u"shortcut"_s;
        return u"desktopApp"_s;
    case AppKind::Plugin:
    case AppKind::Setting:
    case AppKind::ControlPanel:
    case AppKind::Security:
    case AppKind::Tool:
    case AppKind::Web:
    case AppKind::Window:
        return {};
    case AppKind::None:
        break;
    }

    if (isAppLaunchPath(path))
        return u"desktopApp"_s; // fallback if app catalog hasn't loaded yet

    if (isDir)
        return u"folder"_s;

    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == u"exe"_s)
        return u"desktopApp"_s;
    if (suffix == u"lnk"_s)
        return u"shortcut"_s;
    if (!suffix.isEmpty() && documentExtensions.contains(suffix))
        return u"document"_s;
    return u"otherFile"_s;
}

bool isKindEnabled(const QuickGridStore& store, QStringView kind) noexcept
{
    if (kind == u"desktopApp")
        return store.includeDesktopApps();
    if (kind == u"packagedApp")
        return store.includePackagedApps();
    if (kind == u"shortcut")
        return store.includeShortcuts();
    if (kind == u"folder")
        return store.includeFolders();
    if (kind == u"document")
        return store.includeDocuments();
    if (kind == u"otherFile")
        return store.includeOtherFiles();
    return false;
}

QuickGridSlots computeSlots(
    const QuickGridStore& store,
    const std::vector<QuickGridCandidate>& candidates,
    const std::function<std::optional<QuickGridItem>(const QuickGridPin&)>& resolvePin,
    bool includeAuto)
{
    const int totalSlots = store.slotCount();
    QuickGridSlots gridSlots(static_cast<std::size_t>(totalSlots));

    QSet<QString> blockedKeys;
    for (const QuickGridBlocked& b : store.blocked()) {
        const QString k = pathtext::pathKey(b.path);
        if (!k.isEmpty())
            blockedKeys.insert(k);
    }

    QSet<QString> placedKeys;

    // 1. Place manual pins into their reserved slots (pins bypass category filter and minimumCount,
    //    but blacklist always overrides pins). Out-of-range pins (when user shrank N×N) are kept
    //    in store.pins() and still reserved in placedKeys so they don't duplicate as auto items.
    for (const QuickGridPin& pin : store.pins()) {
        if (pin.slot < 0 || pin.slot >= QuickGridStore::kMaxSlotCount)
            continue;
        const QString key = pathtext::pathKey(pin.path);
        if (key.isEmpty() || blockedKeys.contains(key) || placedKeys.contains(key))
            continue;
        if (pin.slot >= totalSlots) {
            placedKeys.insert(key);
            continue;
        }
        if (gridSlots[static_cast<std::size_t>(pin.slot)].has_value())
            continue;
        if (!resolvePin)
            continue;
        std::optional<QuickGridItem> resolved = resolvePin(pin);
        if (!resolved.has_value())
            continue;
        resolved->slot = pin.slot;
        resolved->key = key;
        resolved->pinned = true;
        placedKeys.insert(key);
        gridSlots[static_cast<std::size_t>(pin.slot)] = std::move(*resolved);
    }

    if (!includeAuto)
        return gridSlots;

    // 2. Filter auto-recommended candidates
    const int minCount = store.minimumCount();
    std::vector<const QuickGridItem*> pool;
    pool.reserve(candidates.size());
    QSet<QString> seenPoolKeys;

    for (const QuickGridCandidate& c : candidates) {
        const QuickGridItem& item = c.item;
        const QString key = item.key.isEmpty() ? pathtext::pathKey(item.path) : item.key;
        if (key.isEmpty() || blockedKeys.contains(key) || placedKeys.contains(key) || seenPoolKeys.contains(key))
            continue;
        if (!item.available || item.count < minCount)
            continue;
        if (!isKindEnabled(store, item.kind))
            continue;
        seenPoolKeys.insert(key);
        pool.push_back(&item);
    }

    // 3. Deterministic sort according to store.sortMode()
    const QString mode = store.sortMode();
    std::sort(pool.begin(), pool.end(), [&](const QuickGridItem* a, const QuickGridItem* b) {
        if (mode == u"count"_s) {
            if (a->count != b->count)
                return a->count > b->count;
            if (a->last != b->last)
                return a->last > b->last;
            return a->key < b->key;
        }
        if (mode == u"recent"_s) {
            if (a->last != b->last)
                return a->last > b->last;
            return a->key < b->key;
        }
        // Default: "frecency" (14-day half-life weight from ws::History::affinities)
        // Strict weak ordering without epsilon to keep std::sort transitive.
        const double aw = std::isfinite(a->weight) ? a->weight : 0.0;
        const double bw = std::isfinite(b->weight) ? b->weight : 0.0;
        if (aw != bw)
            return aw > bw;
        if (a->last != b->last)
            return a->last > b->last;
        return a->key < b->key;
    });

    // 4. Fill remaining empty slots 0..(N*N-1) left-to-right, top-to-bottom
    std::size_t nextCandidate = 0;
    for (int slot = 0; slot < totalSlots && nextCandidate < pool.size(); ++slot) {
        auto& cell = gridSlots[static_cast<std::size_t>(slot)];
        if (cell.has_value())
            continue;
        QuickGridItem item = *pool[nextCandidate++];
        item.slot = slot;
        item.pinned = false;
        cell = std::move(item);
    }

    return gridSlots;
}

} // namespace ws::quickgridranking
