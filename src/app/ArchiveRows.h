#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QString>

namespace ws {

// The rows of the preview of an archive (GitHub #739; FilePreview, PreviewBody.qml):
// the tree of what is inside it (ArchiveTree), a folder's rows shown or
// folded away by a click on it. Every row is held; the list shows the ones no
// closed folder hides. A folder opens or closes by inserting or removing its
// rows, so the list does not jump.
class ArchiveRows : public QAbstractListModel {
    Q_OBJECT

public:
    enum Role { NameRole = Qt::UserRole + 1, DepthRole, FolderRole, OpenRole, SizeRole, ItemsRole, LockedRole, MoreRole, PictureRole, DocumentRole };

    struct Row {
        QString name;
        QString size; // as text ("3.2 MB"); a folder's: all that is in it
        QString items; // a folder: "12 项"
        int depth = 0;
        bool folder = false;
        bool locked = false;
        bool more = false; // not a member: the row that says some are left out (its name)
        int end = 0; // a folder: the rows in it are the next ones, up to this index (exclusive)
        int document = -1; // text or PDF, indexed separately to keep picture navigation unchanged
        int picture = -1; // a picture a click opens in the preview: which of the archive's (FilePreview)
    };

    explicit ArchiveRows(QObject* parent = nullptr)
        : QAbstractListModel(parent)
    {
    }

    // The rows, with the folders above `openDepth` (Row::depth below it) open.
    void reset(QList<Row> rows, int openDepth);
    void clear();
    // The row at `visible` of the list, a folder: closed if it was open, open if it was closed.
    Q_INVOKABLE void toggle(int visible);
    // The rows in all, the ones the list shows.
    int total() const { return static_cast<int>(m_rows.size()); }
    // Where the list shows the row of picture `picture` (Row::picture); -1: in a closed folder.
    Q_INVOKABLE int visibleRowOfPicture(int picture) const;

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(m_visible.size()); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

private:
    // The rows of the folder `index` (all those below it, as far as the
    // folders in them are open) that the list shows when it is open.
    QList<int> shownUnder(int index) const;

    QList<Row> m_rows;
    QList<bool> m_open; // by row: a folder shown open
    QList<int> m_visible; // the list: indices of m_rows
};

} // namespace ws
