#pragma once

#include "ClipStore.h"

#include <QAbstractListModel>
#include <QColor>
#include <QDate>
#include <QHash>
#include <QList>
#include <QSet>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace ws {

// The entries the clipboard page lists (ClipStore::find), with what a row
// shows. Several can be picked; the order they were picked in is the order
// they are pasted in, and each picked row shows its number.
class ClipModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by Clipboard")
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged FINAL)
    Q_PROPERTY(int keptLeft READ keptLeft NOTIFY selectionChanged FINAL) // what a second Ctrl+A adds
    Q_PROPERTY(QColor highlightColor READ highlightColor WRITE setHighlightColor NOTIFY highlightColorChanged FINAL)
    // The style's match weight (Theme.matchWeight): bold from DemiBold up.
    Q_PROPERTY(int highlightWeight READ highlightWeight WRITE setHighlightWeight NOTIFY highlightColorChanged FINAL)
    // The notes' colours in this theme (Theme.noteColors, "#rrggbb"), for Clip::noteColor 1, 2, ...
    Q_PROPERTY(QStringList notePalette READ notePalette WRITE setNotePalette NOTIFY highlightColorChanged FINAL)

public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        KindRole, // ClipKind
        TitleRole, // the first line (or where the query matched), highlighted: StyledText
        DetailRole, // "微信 · 3 分钟前 · 128 字"
        IconRole, // files and paths: the file's icon
        ImageRole, // pictures, and local picture files copied (the first one's): their thumbnail source
        ColorRole, // text that is a colour ("#3B82F6"): that colour; else empty
        OrderRole, // picked: 1, 2, ... in the order picked; 0 if not
        GroupRole, // the group's name, "" if none
        PinnedRole, // in "固定"
        MissingRole, // files and paths: the (first) file is gone
        MovableRole, // can be moved in its group's own order (a drag, Ctrl+Up/Down)
        AfterPinnedRole, // the first row after those in "固定" listed first: a line above it
        ScreenshotRole, // a picture Win顺's capture took (Clip::screenshot): tagged 截图
        PastedRole, // pasted from the list before, and marksPasted: a mark on the row
        FileCountRole, // files and paths: how many; 0 for anything else
        HotkeyRole, // its own shortcut (Clip::hotkey), "Ctrl+Alt+1"; empty for none
        // A formula 公式识别 copied (Clip::formula, GitHub #514): its look's
        // size at the document's size, in logical pixels (the look is drawn
        // kClipLookScale times that); 0 for anything else. The row shows it
        // drawn where words show their first line (ImageRole: its look).
        FormulaWidthRole,
        FormulaHeightRole,
        // What a screen reader says for the row (ClipRow's Accessible.name):
        // its note, then the words the title shows, plain; a formula's code.
        SpokenRole,
        // A link listed by its page's title: its address (linkpage::shortAddress,
        // GitHub #804), which leads the details too; empty for anything else.
        AddressRole,
    };

    // Which rows can be moved in their group's order: none (a search, the
    // list newest first), all (a group's tab), or those in "固定" (listed first).
    enum class Movable { None, All, Pinned };

    explicit ClipModel(const ClipStore* store, QObject* parent = nullptr);
    ~ClipModel() override;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return static_cast<int>(m_ids.size()); }
    const Clip* at(int row) const;
    int rowOf(qint64 id) const; // -1 if not listed
    Q_INVOKABLE qint64 idAt(int row) const; // 0 if out of range

    struct FileProbe {
        bool exists = true;
        bool isDir = false;
        qint64 size = 0;
        qint64 modifiedMs = 0;
        bool ready = false;
        bool stale = false;
    };

    // Cached async disk probe for a local file/folder (never blocks the GUI
    // thread on GetFileAttributesExW). If not cached yet, queues a background
    // probe and returns optimistic defaults (`ready == false`); once probed,
    // emits dataChanged for `clipId` so rows and previews refresh cleanly.
    FileProbe fileProbe(const QString& path, qint64 clipId) const { return probeLocalFile(path, clipId); }

    // The rows to show: indexes into the store's clips(); set them again
    // whenever the store changes. Rows that stay keep their delegates (rows
    // that come and go are inserted and removed, not the whole list reset),
    // unless `reset` is asked for (switching category, search or order) or the
    // diff is too large/fragmented. Small search edits can reuse the visible
    // slots even when the entries themselves change.
    // Picked entries stay picked while they are in the history, listed or
    // not: pick one, search for the next, pick that too.
    void setRows(const std::vector<int>& rows, const QString& query, bool reset = false);
    // How the next setRows() is listed: how many leading rows are promoted "固定"
    // entries (for AfterPinnedRole separator), and which rows can move.
    void setOrdering(int pinnedLeading, Movable movable)
    {
        m_pinnedLeading = std::max(0, pinnedLeading);
        m_movable = movable;
    }
    bool movable(int row) const;
    // Rows pasted before get a mark: wanted while a paste leaves the entry in
    // its place (ClipStore::keepsPlaceOnPaste); else the last pasted is on top.
    void setMarksPasted(bool on);
    void invalidateFileProbes(); // before refreshing the rows on open
    void refreshTimes(); // "3 分钟前" moved on
    void retranslate() { refreshTimes(); }
    void pictureSaved(qint64 id); // its file is there now (ClipStore::imagePending)
    void pictureRead(qint64 id); // the words in it are known now (the preview shows them)
    void fileRead(qint64 id); // a copied file's own text is known now (the preview shows it)
    void pageRead(qint64 id); // a link's page is known now, or was asked in vain (its row and the preview show it)

    int selectedCount() const { return static_cast<int>(m_selected.size()); }
    Q_INVOKABLE bool isSelected(int row) const;
    void toggle(int row);
    void selectRange(int from, int to, bool add);
    void clearSelection();
    // The listed entries a whole-list action takes (Ctrl+A, delete all): all
    // of them, or with `grouped` false only those in no group ("固定" too is one).
    std::vector<qint64> listedIds(bool grouped) const;
    // Picks them in the order listed, instead of what was picked; how many.
    // Nothing to pick leaves the picks as they are. With `grouped` false,
    // pinned and grouped entries are always left untouched so Ctrl+A + Delete
    // in 全部 can never wipe kept groups.
    int selectListed(bool grouped);
    // With just the history's picked: how many pinned/grouped entries were kept out.
    int keptLeft() const;
    std::vector<const Clip*> selection() const; // in the order picked

    QColor highlightColor() const { return m_highlightColor; }
    void setHighlightColor(const QColor& color);
    int highlightWeight() const { return m_highlightWeight; }
    void setHighlightWeight(int weight);
    QStringList notePalette() const { return m_notePalette; }
    void setNotePalette(const QStringList& colors);

    // "刚刚", "3 分钟前", "昨天 14:32", "9月30日"
    static QString when(qint64 ms, qint64 now);
    // "#3b82f6" for a colour value (colortext::parse), "#803b82f6" with alpha, else empty.
    static QString colorOf(const Clip& clip);
    // A formula's form, as 公式识别 names it: "LaTeX 公式"…; empty for None.
    static QString formulaName(ClipFormula formula);

signals:
    void countChanged();
    void selectionChanged();
    void highlightColorChanged();

private:
    // The first line (or where the query matched): `marked`, StyledText with
    // the words found highlighted; else plain, as a screen reader says it.
    QString title(const Clip& clip, bool marked) const;
    QString noteHtml(const Clip& clip) const; // the note leading the title: bold, in its colour
    QString detail(const Clip& clip) const;
    bool titled(const Clip& clip) const; // a link its row lists by its page's title
    QString address(const Clip& clip) const;
    QString groupName(qint64 group) const;
    bool fileMissing(const Clip& clip) const;
    void updateNow(qint64 now);
    void selectionEdited(); // repaints the numbers
    bool moveOne(const std::vector<qint64>& ids, const std::vector<int>& rows); // m_ids to `ids` as one row moved (signalled); else false

    struct CachedRow {
        std::uint8_t mask = 0;
        QString title;
        QString spoken;
        QString detail;
        QString icon;
        QString image;
        QString swatch;
    };
    struct FileProbeWorker;
    const FileProbe& probeLocalFile(const QString& path, qint64 clipId) const;
    void queueFileProbe(const QString& path, qint64 clipId) const;
    void onFileProbed(const QString& path, bool exists, bool isDir, qint64 size, qint64 modifiedMs);
    CachedRow& cacheFor(qint64 id) const;

    const ClipStore* m_store;
    std::vector<qint64> m_ids; // of the rows
    std::vector<int> m_storeRows; // parallel to m_ids: index in m_store->clips() (-1 if removed)
    QString m_query;
    ClipMatcher m_matcher {QString()}; // of m_query, for the titles
    QList<qint64> m_selected; // ids, in the order picked
    QColor m_highlightColor {0x00, 0x5F, 0xB8};
    int m_highlightWeight = 700; // QFont::Bold
    QStringList m_notePalette;
    int m_pinnedLeading = 0;
    bool m_marksPasted = false;
    Movable m_movable = Movable::None;
    qint64 m_now = 0; // what "3 分钟前" is counted from
    QDate m_today; // local date of m_now
    QDate m_yesterday; // m_today.addDays(-1)
    mutable QHash<QString, FileProbe> m_fileProbes; // local path -> async-probed exists/isDir/modifiedMs
    mutable QSet<QString> m_pendingProbes; // paths currently queued or in flight on m_probeWorker
    mutable QHash<QString, QList<qint64>> m_probeWaiters; // path -> clip ids to notify on probe completion
    mutable std::shared_ptr<FileProbeWorker> m_probeWorker;
    mutable QHash<qint64, CachedRow> m_rowCache; // clip id -> formatted role strings while rows/time stay fixed
};

} // namespace ws
