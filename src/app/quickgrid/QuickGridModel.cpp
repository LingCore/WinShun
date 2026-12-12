#include "QuickGridModel.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

bool slotVisualEquals(const std::optional<QuickGridItem>& a, const std::optional<QuickGridItem>& b)
{
    if (a.has_value() != b.has_value())
        return false;
    if (!a.has_value())
        return true;
    return a->key == b->key
        && a->path == b->path
        && a->name == b->name
        && a->target == b->target
        && a->iconUrl == b->iconUrl
        && a->kind == b->kind
        && a->pinned == b->pinned
        && a->available == b->available
        && a->count == b->count
        && a->last == b->last;
}

} // namespace

QuickGridModel::QuickGridModel(QObject* parent)
    : QAbstractListModel(parent)
    , m_slots(static_cast<std::size_t>(QuickGridStore::kDefaultColumns * QuickGridStore::kDefaultRows))
{
}

int QuickGridModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_slots.size());
}

QVariant QuickGridModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_slots.size()))
        return {};

    const int slot = index.row();
    const auto& cell = m_slots[static_cast<std::size_t>(slot)];
    if (!cell.has_value()) {
        switch (role) {
        case SlotRole: return slot;
        case EmptyRole: return true;
        case PinnedRole: return false;
        case AvailableRole: return false;
        case CountRole: return 0;
        case LastUsedRole: return qint64(0);
        default: return QString();
        }
    }

    const QuickGridItem& item = *cell;
    switch (role) {
    case SlotRole: return slot;
    case KeyRole: return item.key;
    case NameRole: return item.name;
    case PathRole: return item.path;
    case TargetRole: return item.target;
    case IconUrlRole: return item.iconUrl;
    case KindRole: return item.kind;
    case PinnedRole: return item.pinned;
    case AvailableRole: return item.available;
    case EmptyRole: return false;
    case CountRole: return item.count;
    case LastUsedRole: return item.last;
    default: return {};
    }
}

QHash<int, QByteArray> QuickGridModel::roleNames() const
{
    return {
        {SlotRole, "slot"},
        {KeyRole, "itemKey"},
        {NameRole, "name"},
        {PathRole, "path"},
        {TargetRole, "target"},
        {IconUrlRole, "iconUrl"},
        {KindRole, "kind"},
        {PinnedRole, "pinned"},
        {AvailableRole, "available"},
        {EmptyRole, "empty"},
        {CountRole, "useCount"},
        {LastUsedRole, "lastUsed"},
    };
}

void QuickGridModel::setSlots(int columns, int rows, const QuickGridSlots& gridSlots)
{
    const int clampedCols = std::clamp(columns, QuickGridStore::kMinDimension, QuickGridStore::kMaxDimension);
    const int clampedRows = std::clamp(rows, QuickGridStore::kMinDimension, QuickGridStore::kMaxDimension);
    const std::size_t expectedSize = static_cast<std::size_t>(clampedCols * clampedRows);

    QuickGridSlots normalized = gridSlots;
    if (normalized.size() != expectedSize)
        normalized.resize(expectedSize);

    const bool shapeWillChange = (m_columns != clampedCols || m_rows != clampedRows);
    const int oldCount = static_cast<int>(m_slots.size());
    const int newCount = static_cast<int>(normalized.size());

    // When growing, update columns/rows before inserting rows so GridLayout already has
    // enough capacity for the newly inserted items.
    if (shapeWillChange && newCount > oldCount) {
        m_columns = clampedCols;
        m_rows = clampedRows;
        emit gridShapeChanged();
    }

    int filled = 0;
    for (const auto& cell : normalized) {
        if (cell.has_value())
            ++filled;
    }
    const bool filledChanged = (m_filledCount != filled);

    if (newCount > oldCount) {
        beginInsertRows(QModelIndex(), oldCount, newCount - 1);
        m_slots.resize(static_cast<std::size_t>(newCount));
        for (int i = oldCount; i < newCount; ++i)
            m_slots[static_cast<std::size_t>(i)] = normalized[static_cast<std::size_t>(i)];
        m_filledCount = filled;
        endInsertRows();
    } else if (newCount < oldCount) {
        beginRemoveRows(QModelIndex(), newCount, oldCount - 1);
        m_slots.resize(static_cast<std::size_t>(newCount));
        m_filledCount = filled;
        endRemoveRows();
    } else {
        m_filledCount = filled;
    }

    // When shrinking or reshaping with equal slot count, update columns/rows after row count settles.
    if (shapeWillChange && newCount <= oldCount) {
        m_columns = clampedCols;
        m_rows = clampedRows;
        emit gridShapeChanged();
    }

    const int overlap = std::min(oldCount, newCount);
    for (int i = 0; i < overlap; ++i) {
        const auto idx = static_cast<std::size_t>(i);
        if (!slotVisualEquals(m_slots[idx], normalized[idx])) {
            m_slots[idx] = normalized[idx];
            const QModelIndex mi = index(i, 0);
            emit dataChanged(mi, mi);
        } else {
            // Keep internal SearchResult up to date even when visual fields match
            m_slots[idx] = normalized[idx];
        }
    }

    if (filledChanged)
        emit filledCountChanged();
}

const std::optional<QuickGridItem>& QuickGridModel::itemAt(int slot) const
{
    static const std::optional<QuickGridItem> kEmpty;
    if (slot < 0 || slot >= static_cast<int>(m_slots.size()))
        return kEmpty;
    return m_slots[static_cast<std::size_t>(slot)];
}

} // namespace ws
