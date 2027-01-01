#pragma once

#include "SearchTypes.h"

#include <QAbstractListModel>
#include <QColor>
#include <QDateTime>
#include <QFont>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QtQml/qqmlregistration.h>
#include <functional>
#include <memory>

namespace ws {

class Switches;
class FileIndex;
class FolderSizes;

// The visible result list. Holds at most a few hundred rows; HTML for match
// highlighting is generated lazily for the rows QML actually draws.
//
// Never reset: new results are written over the rows already there, so the
// view keeps its delegates (no rebuilt rows, lost hover or reloaded icons)
// and an unchanged list signals nothing at all.
//
// Several rows can be selected (Ctrl / Shift with the mouse or arrows). The
// selection is kept by path, so it stays with its files when a refresh moves
// rows; files that leave the list leave it too.
class ResultModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by Launcher")
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
    Q_PROPERTY(QColor highlightColor READ highlightColor WRITE setHighlightColor NOTIFY highlightColorChanged FINAL)
    // The style's match weight (Theme.matchWeight): bold from DemiBold up.
    Q_PROPERTY(int highlightWeight READ highlightWeight WRITE setHighlightWeight NOTIFY highlightColorChanged FINAL)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged FINAL)
    // Typed in a folder's window (GitHub #110): the first row that is not in
    // that folder (ElsewhereRole), where the list's caption goes; -1: none.
    Q_PROPERTY(int elsewhereRow READ elsewhereRow NOTIFY elsewhereRowChanged FINAL)

public:
    static QString iconFor(const SearchResult& result);

    enum Role {
        NameRole = Qt::UserRole + 1,
        NameHtmlRole,
        FolderRole,
        PathRole,
        IsDirRole,
        IconRole,
        // A picture's, video's, PDF's thumbnail (ThumbnailProvider), shown over
        // the icon once loaded; "" for none, or when they are turned off.
        ThumbnailRole,
        GalleryThumbnailRole, // gallery previews also work when list thumbnails are off
        SnippetHtmlRole,
        LineRole,
        LocationRole, // of a content match: "第 3 行", "第 2 页", "Sheet1 第 12 行"
        RecentRole,
        IsAppRole, // an app or a place in Windows
        PlaceRole, // a place: a page of Settings, a Control Panel task, a system tool, a web page
        WebRole, // a web shortcut's site, or a search on it
        PackagedAppRole,
        ElevatableRole, // run as administrator
        AdminRunRole, // Enter runs it as administrator: remembered so (Launcher::adminRemembered)
        RevealableRole, // has a file or folder to open the location of
        CopyableRole, // has a file to copy for pasting in Explorer
        SelectedRole,
        ModifiedRole, // when a file or folder was last written, briefly: "昨天 14:32"; empty when not known
        ModifiedFullRole, // the same in full, for its tip
        ModifiedDateRole, // the panel's column: "2026-10-14 14:32"; empty when not known
        SizeRole, // a file's size, or an asynchronous index estimate for a folder in the panel
        CreatedDateRole,
        TypeNameRole,
        FolderNameRole,
        OfflineRole, // on a network share that cannot be reached now
        PluginRole, // a plugin's row (SearchResult::plugin)
        SourceRole, // ... the plugin's name, for its badge; empty otherwise
        FavoriteRole, // one of its user's favorites
        FavoriteKeywordRole, // ... its keyword; empty: none
        FavoriteGroupRole, // ... its group display name; empty: ungrouped
        MissingRole, // a favorite no longer there
        EmptyRole, // a folder with nothing in it, or a file of 0 bytes (GitHub #391)
        OpenedRole, // opened from this list already (markOpened): tagged 已打开
        // Where the terms the name lacks are in its folder (found there, "弯管机" in
        // F:\模型\3轴弯管机模型): start, length, start, length...; none for a content match.
        FolderMatchesRole,
        NameMatchesRole, // the same for the terms in a file's or folder's name; none for an app
        SuggestionRole, // a web search on one of the site's suggestions (SearchResult::suggestion)
        // A system switch's row (SearchResult::switchId), as Switches has it
        // now; typed defaults ("", -1, false) for any other row.
        SwitchIdRole,
        SwitchOnRole, // -1 not known, 0 off, 1 on, 2 mixed
        SwitchLevelRole, // the volume, 0-100; -1 for the others
        SwitchBusyRole, // being written
        SwitchNoteRole, // the second line: a device, why it is not ready
        SwitchErrorRole, // ... in red: why the last write failed
        SwitchReadyRole, // draws its switch (ready, or not read yet); else the row is an ordinary place
        StatusRowRole, // listed above the recent items because it is on (SearchResult::statusRow)
        ElsewhereRole, // typed in a folder's window: not in that folder (SearchResult::elsewhere)
        // A plugin's row that has its own text to copy (`copy`), or whose Enter
        // copies its title: it shows the copy button (Ctrl+C copies any row's).
        PluginCopiesRole,
        // A plugin's row that stands for a file (plugin::fileOf): copied, its
        // path copied and dragged out as that file's own row (GitHub #448).
        PluginFileRole,
        // A plugin's row: its second line while the keyboard is on another
        // row (PluginRow::subtitleAway); empty: the folder line as ever.
        FolderAwayRole,
        SettingsActionRole, // WinShun's own settings; no file or command to copy
        WindowResultRole,
        TrayResultRole, // an app running in the notification area, with no window (SearchResult::inTray)
        PartOfSpeechRole,
        PresentationRole,
        RenamableRole, // file or folder that can be renamed in place (launcherparts::renamable)
        AliasableRole, // app or listed program that can be given an alias (launcherparts::aliasable)
        PropertiesAvailableRole, // file, folder, app target, or plugin file with Windows Properties
    };

    explicit ResultModel(QObject* parent = nullptr);
    ~ResultModel() override;
    void setFolderIndex(std::function<std::shared_ptr<FileIndex>()> index);
    void setFolderSizesEnabled(bool on);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const noexcept { return static_cast<int>(m_items.size()); }
    int elsewhereRow() const noexcept { return m_elsewhereRow; }
    const SearchResult* at(int row) const;
    const SearchResults& items() const noexcept { return m_items; }
    Q_INVOKABLE int indexOf(const QString& path) const; // -1 if no row has that path
    static bool canReveal(const SearchResult& result);
    Q_INVOKABLE QString pathAt(int row) const; // empty if out of range
    // The row the highlight starts on when rows are new: the first, but not
    // a status row (keep awake, listed above the recent items), which Enter
    // must not act on at once. 0 when there is no other. Back out of a
    // folder (GitHub #361), the folder's row (startRow).
    Q_INVOKABLE int defaultRow() const;
    // The row of the folder a step out of it came from (setStartPath), which
    // the list starts on wherever it is; -1 for none.
    Q_INVOKABLE int startRow() const;
    void setStartPath(const QString& path) { m_startPath = path; }
    const QString& startPath() const noexcept { return m_startPath; }
    // Per row (the first 64), what Enter copies when the row's title is the
    // payload: a plugin's row that opens, searches and sets nothing and says
    // what to copy (a translation, a sum). Empty for every other row.
    Q_INVOKABLE QStringList copyTexts() const;
    // `text` with `matches` (NameMatchesRole, FolderMatchesRole) highlighted,
    // shortened in the middle to `width` in `font` as Text.ElideMiddle would,
    // but around them: they stay in sight, with the start and the end of the
    // text. Without matches, in its middle: a name keeps its extension and
    // what is just before it (elide::shortenedHtml).
    Q_INVOKABLE static QString elidedHtml(const QString& text, const QVariantList& matches, qreal width, const QFont& font,
        const QColor& color, int weight = QFont::Bold);
    // `text` with `matches` highlighted and not shortened: for a Text that cuts it off at its end
    // (the panel's path column keeps the start of a path whatever the words searched for).
    Q_INVOKABLE static QString highlightedHtml(const QString& text, const QVariantList& matches, const QColor& color,
        int weight = QFont::Bold);
    // How wide, in `font`, the longest text a panel column (PanelColumns' id) shows in the first `maxRows`
    // rows is: what a double click on its separator fits it to. Starts nothing: a folder's size not
    // worked out yet counts for nothing.
    Q_INVOKABLE qreal widestText(const QString& column, const QFont& font, int maxRows = 5000) const;

    void assign(SearchResults items, QStringList highlights, QStringList fuzzyHighlights = {}, bool matchChineseVariants = false);
    bool setInTray(const QSet<QString>& paths); // updates inTray on program rows in place; true if any changed
    void update(int row, const SearchResult& item);
    void append(const SearchResults& items);
    void insert(int row, const SearchResult& item);
    bool remove(const QString& path); // false if no row has that path
    void removeRange(int row, int rows); // `rows` rows from `row` (fewer at the end)
    int removeAll(const QSet<QString>& paths); // number of rows removed
    void clear();
    // While a list refreshes itself (Launcher): the folders' sizes worked out
    // stay, instead of 计算中… at every change of a file.
    void setSizesKept(bool kept) { m_sizesKept = kept; }
    void retranslate(); // the language changed: apps' second line, web searches' title, places of content matches
    static QString location(const SearchResult& r); // LocationRole
    // ModifiedRole, ModifiedFullRole: in the default locale, against `now` (local time).
    static QString modifiedText(std::uint32_t modified, const QDateTime& now, bool withTime = false);
    void setShowModifiedTime(bool on);
    static QString modifiedFullText(std::uint32_t modified);

    QColor highlightColor() const { return m_highlightColor; }
    void setHighlightColor(const QColor& color);
    int highlightWeight() const { return m_highlightWeight; }
    void setHighlightWeight(int weight);
    void setThumbnails(bool on); // ThumbnailRole: Settings::thumbnails
    // The rows of system switches take their state from it, and follow it.
    void setSwitches(Switches* switches);
    // A row's title or footer words for what it asks of its switch ("关闭蓝牙",
    // "音量设为 30%"): `title` for the row (a plain row is just its name), else
    // for the footer's Enter ("切换到浅色", "音量设为 30"). `intent` is what
    // Enter will do (Switches::resolve) for the footer, the row's own for the title.
    static QString switchWords(const SearchResult& row, const SwitchIntent& intent, bool title);
    // The rows of switch `id` are drawn again: its state, or the minutes in its second line, are different.
    void switchChanged(const QString& id);

    int selectedCount() const { return static_cast<int>(m_selected.size()); }
    const QSet<QString>& selectedPaths() const { return m_selected; }
    Q_INVOKABLE bool isSelected(int row) const;
    void setSelection(QSet<QString> paths); // of rows in the list; others are left out
    // The files and folders opened from the list while the same words were
    // searched for: tagged 已打开 in it, and in the lists the same words find
    // after (another scope, a filter, the box up again). Going through dozens
    // of results with the same name, the ones looked at already are told
    // from the rest (feedback 2026-11-26). The Launcher forgets them as the
    // words change.
    void markOpened(const QString& path);
    void clearOpened();
    bool opened(const QString& path) const { return m_opened.contains(path.toLower()); }
    SearchResults selection() const; // in list order, each file once

signals:
    void switchNudged(const QString& id); // asked for what it already is: its row's switch lights up
    void countChanged();
    void highlightColorChanged();
    void selectionChanged();
    void elsewhereRowChanged();

private:
    struct Cache;
    // SizeRole's text; `work` false: never starts a folder's size (widestText).
    QString sizeCell(const SearchResult& r, bool work) const;
    QString switchTitle(const SearchResult& r) const; // a switch row's title when it is not its name, else empty
    const QDateTime& cachedNow() const;
    void keepSelectionInList(); // after rows went away
    void findElsewhere(); // after rows changed: elsewhereRow
    int m_elsewhereRow = -1;
    QString m_startPath; // the Launcher's, for the rows of the query it was set with
    SearchResults m_items;
    bool m_matchChineseVariants = false;
    QStringList m_highlights;
    QStringList m_fuzzyHighlights;
    QColor m_highlightColor {0x00, 0x5F, 0xB8};
    int m_highlightWeight = QFont::Bold;
    bool m_thumbnails = true;
    bool m_showModifiedTime = false;
    QSet<QString> m_selected; // paths
    QSet<QString> m_opened; // paths in lower case (markOpened)
    QPointer<Switches> m_switches;
    bool m_folderSizesEnabled = false;
    bool m_sizesKept = false;
    std::unique_ptr<FolderSizes> m_folderSizes;
    std::unique_ptr<Cache> m_cache;
    mutable QDateTime m_cachedNow;
    mutable std::uint64_t m_cachedNowTick = 0;
};

} // namespace ws
