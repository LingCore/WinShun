#include "DisplayRows.h"

#include "ClipboardDisplayProtocol.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws {

DisplayRows::DisplayRows(QObject* parent)
    : QAbstractListModel(parent)
{
    const QList<QByteArray> names {"clipId", "kind", "title", "detail", "icon", "image", "swatch", "order",
        "groupName", "pinned", "missing", "movable", "afterPinned", "screenshot", "pasted", "fileCount", "hotkey",
        "formulaWidth", "formulaHeight", "spoken", "address"};
    for (int i = 0; i < names.size(); ++i)
        m_roles.insert(Qt::UserRole + i + 1, names[i]);
}

int DisplayRows::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : count(); }

QVariant DisplayRows::data(const QModelIndex& index, int role) const
{
    const int row = index.row();
    if (row < 0 || row >= count())
        return {};
    const auto key = m_roles.constFind(role);
    if (key == m_roles.cend())
        return {};
    const QLatin1StringView name(key.value());
    const auto it = m_rows.constFind(row);
    if (it == m_rows.cend()) {
        want(row);
        return m_blank.value(name).toVariant();
    }
    // The stretch after or before it, ahead of the view getting there.
    if (const int ahead = std::min(row + clipdisplay::kRowsAhead, count() - 1); !m_rows.contains(ahead))
        want(ahead);
    else if (const int behind = std::max(row - clipdisplay::kRowsAhead, 0); !m_rows.contains(behind))
        want(behind);
    return it->value(name).toVariant();
}

void DisplayRows::want(int row) const
{
    if (m_asked)
        return;
    m_asked = true;
    // Not from inside data(): a view is reading it.
    QMetaObject::invokeMethod(const_cast<DisplayRows*>(this), [this, row] { emit const_cast<DisplayRows*>(this)->rowsWanted(row); },
        Qt::QueuedConnection);
}

qint64 DisplayRows::idAt(int row) const
{
    const auto it = m_rows.constFind(row);
    return it == m_rows.cend() ? 0 : it->value(u"clipId"_s).toInteger();
}

bool DisplayRows::isSelected(int row) const
{
    const auto it = m_rows.constFind(row);
    return it != m_rows.cend() && it->value(u"order"_s).toInt() > 0;
}

bool DisplayRows::begin(int count, int selected, int revision, int keptLeft)
{
    if (count < 0 || count > clipdisplay::kMaxRows || selected < 0 || selected > count)
        return false;
    m_expected = count;
    m_pendingSelected = selected;
    m_pendingKeptLeft = keptLeft;
    m_pendingRevision = revision;
    m_pending.clear();
    return true;
}

bool DisplayRows::append(int from, const QJsonArray& rows)
{
    if (m_expected < 0 || from < 0 || rows.size() > m_expected - from
        || m_pending.size() + rows.size() > clipdisplay::kMaxHeldRows)
        return false;
    for (int i = 0; i < rows.size(); ++i) {
        if (!rows[i].isObject() || m_pending.contains(from + i))
            return false;
        m_pending.insert(from + i, rows[i].toObject());
    }
    return true;
}

bool DisplayRows::commit()
{
    // A list with entries holds its first at least.
    if (m_expected < 0 || (m_expected > 0 && !m_pending.contains(0)))
        return false;
    const int oldCount = count();
    const bool sameList = m_pendingRevision == m_revision && m_expected == oldCount;
    m_revision = m_pendingRevision;
    m_asked = false;
    if (m_blank.isEmpty() && !m_pending.isEmpty()) {
        const QJsonObject& first = *m_pending.constFind(0);
        for (auto it = first.constBegin(); it != first.constEnd(); ++it)
            m_blank.insert(it.key(), it->isString() ? QJsonValue(QString()) : it->isBool() ? QJsonValue(false)
                    : it->isDouble() ? QJsonValue(0) : QJsonValue());
    }
    if (sameList) {
        // The same entries in the same places: those newly held, and those
        // that changed, in stretches.
        QList<int> changed;
        for (auto it = m_pending.constBegin(); it != m_pending.constEnd(); ++it) {
            const auto had = m_rows.constFind(it.key());
            if (had == m_rows.cend() || *had != *it)
                changed.append(it.key());
        }
        m_rows = std::move(m_pending);
        std::sort(changed.begin(), changed.end());
        for (qsizetype i = 0; i < changed.size();) {
            qsizetype j = i;
            while (j + 1 < changed.size() && changed[j + 1] == changed[j] + 1)
                ++j;
            emit dataChanged(index(changed[i]), index(changed[j]));
            i = j + 1;
        }
    } else {
        beginResetModel();
        m_rows = std::move(m_pending);
        m_count = m_expected;
        endResetModel();
    }
    m_pending.clear();
    m_expected = -1;
    if (oldCount != count())
        emit countChanged();
    if (m_selected != m_pendingSelected || m_keptLeft != m_pendingKeptLeft) {
        m_keptLeft = m_pendingKeptLeft;
        m_selected = m_pendingSelected;
        emit selectionChanged();
    }
    return true;
}

} // namespace ws

#include "moc_DisplayRows.cpp"
