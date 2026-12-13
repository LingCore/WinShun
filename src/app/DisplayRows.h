#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace ws {

// The clipboard list as the display process has it (ClipboardDisplayReplica):
// as many rows as the history lists, of which only some are held. The process
// that owns the history sends the list's top and the rows around the one last
// asked for (clipdisplay::spans); a row that is not held reads as an empty
// entry and is asked for (rowsWanted), and so is the next stretch before the
// view gets to its end. A history of tens of thousands of entries was sent
// whole, every row as JSON, each time the window opened and at every change
// (GitHub #609).
class DisplayRows : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged)
    Q_PROPERTY(int keptLeft READ keptLeft NOTIFY selectionChanged) // ClipModel::keptLeft
    Q_PROPERTY(QColor highlightColor MEMBER m_highlight NOTIFY highlightColorChanged)
    Q_PROPERTY(int highlightWeight MEMBER m_highlightWeight NOTIFY highlightColorChanged)
    Q_PROPERTY(QStringList notePalette MEMBER m_notePalette NOTIFY highlightColorChanged)
public:
    explicit DisplayRows(QObject* parent = nullptr);
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override { return m_roles; }
    int count() const { return m_count; }
    int selectedCount() const { return m_selected; }
    int keptLeft() const { return m_keptLeft; }
    // Of a row that is held; 0 and false of one that is not.
    Q_INVOKABLE qint64 idAt(int row) const;
    Q_INVOKABLE bool isSelected(int row) const;
    bool held(int row) const { return m_rows.contains(row); }
    int heldCount() const { return int(m_rows.size()); }

    // One update: begin(), append() for each stretch of rows, commit().
    // `revision` changes when the list itself did (entries came, went or
    // moved): the views start over; else the rows held are replaced and
    // those that differ are told.
    bool begin(int count, int selected, int revision, int keptLeft = 0);
    bool append(int from, const QJsonArray& rows);
    bool commit();

signals:
    void countChanged();
    void selectionChanged();
    void highlightColorChanged();
    // A row that is not held was read, or the view came near the end of
    // those that are: the rows around `row` are to be sent. Once, until the
    // next commit().
    void rowsWanted(int row);

private:
    void want(int row) const;

    QHash<int, QByteArray> m_roles;
    QHash<int, QJsonObject> m_rows, m_pending;
    QJsonObject m_blank; // a row that is not held: every role, empty
    QColor m_highlight;
    int m_highlightWeight = 700;
    QStringList m_notePalette;
    int m_count = 0, m_revision = -1;
    int m_selected = 0, m_pendingSelected = 0, m_pendingRevision = 0, m_expected = -1;
    int m_keptLeft = 0, m_pendingKeptLeft = 0;
    mutable bool m_asked = false;
};

} // namespace ws
