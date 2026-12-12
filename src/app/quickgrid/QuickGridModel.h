#pragma once

#include "QuickGridRanking.h"

#include <QAbstractListModel>
#include <QtQml/qqmlregistration.h>

namespace ws {

// Dynamic columns×rows row model for Quick Grid. Emits per-slot dataChanged()
// when size is unchanged so icons stay loaded, and insert/remove rows when shape changes.
class QuickGridModel final : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(int filledCount READ filledCount NOTIFY filledCountChanged FINAL)
    Q_PROPERTY(int columns READ columns NOTIFY gridShapeChanged FINAL)
    Q_PROPERTY(int rows READ rows NOTIFY gridShapeChanged FINAL)

public:
    enum Role {
        SlotRole = Qt::UserRole + 1,
        KeyRole,
        NameRole,
        PathRole,
        TargetRole,
        IconUrlRole,
        KindRole,
        PinnedRole,
        AvailableRole,
        EmptyRole,
        CountRole,
        LastUsedRole,
    };

    explicit QuickGridModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setSlots(int columns, int rows, const QuickGridSlots& gridSlots);
    const std::optional<QuickGridItem>& itemAt(int slot) const;
    int filledCount() const noexcept { return m_filledCount; }
    int columns() const noexcept { return m_columns; }
    int rows() const noexcept { return m_rows; }

signals:
    void filledCountChanged();
    void gridShapeChanged();

private:
    QuickGridSlots m_slots;
    int m_columns = QuickGridStore::kDefaultColumns;
    int m_rows = QuickGridStore::kDefaultRows;
    int m_filledCount = 0;
};

} // namespace ws
