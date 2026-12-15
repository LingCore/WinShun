#pragma once

#include "Favorites.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <functional>

namespace ws {

class AppCatalog;
class SettingsEditor;
class SystemCatalog;

// Settings → 收藏夹: the favorites (Favorites, the app's) as a list to
// rename, give keywords, put in order, remove, and to add to (a folder or a
// file picked, or dropped on the page), import and export. Whether each is
// still there is asked off the GUI thread (a USB stick, a disk asleep); one
// on a network is not asked at all.
class FavoritesSettings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the settings editor")
    // {path, name, keyword, kind ("folder", "file", "app", "place", "command", "plugin"), icon,
    // shownPath, missing, modifiedText, sizeText, group, groupName, storeIndex; a command's command, …,
    // web for one that is a web address (添加网址), and
    // pressesKeys with its keys ("Ctrl+Shift+T") for a shortcut; hotkey, its own
    // shortcut that works anywhere, and hotkeyError, why that does not work}, in their order.
    Q_PROPERTY(QVariantList items READ items NOTIFY itemsChanged FINAL)
    Q_PROPERTY(QVariantList visibleItems READ visibleItems NOTIFY visibleItemsChanged FINAL)
    Q_PROPERTY(QVariantList groups READ groups NOTIFY groupsChanged FINAL)
    Q_PROPERTY(QString selectedGroup READ selectedGroup WRITE setSelectedGroup NOTIFY selectedGroupChanged FINAL)
    Q_PROPERTY(int ungroupedCount READ ungroupedCount NOTIFY itemsChanged FINAL)
    Q_PROPERTY(int maxGroups READ maxGroups CONSTANT FINAL)
    Q_PROPERTY(QString ungroupedKey READ ungroupedKey CONSTANT FINAL)
    Q_PROPERTY(QVariantList systemLocations READ systemLocations NOTIFY itemsChanged FINAL)
    Q_PROPERTY(int availableAppCount READ availableAppCount NOTIFY availableAppsChanged FINAL)
    Q_PROPERTY(int favoriteAppCount READ favoriteAppCount NOTIFY itemsChanged FINAL)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged FINAL) // what came of the last add, import or export
    // Counts the sites' icons that arrived: a binding on commandIconUrl() reads it to be asked again.
    Q_PROPERTY(int siteIconsArrived READ siteIconsArrived NOTIFY siteIconArrived FINAL)
    // GitHub #397: the column they are sorted by ("name", "modified", "type",
    // "size"; "" none, by hand), which way, and whether the order from
    // before the first sort is kept to go back to (恢复默认).
    Q_PROPERTY(QString sort READ sort NOTIFY orderChanged FINAL)
    Q_PROPERTY(bool sortDescending READ sortDescending NOTIFY orderChanged FINAL)
    Q_PROPERTY(bool canRestoreOrder READ canRestoreOrder NOTIFY orderChanged FINAL)

public:
    explicit FavoritesSettings(SettingsEditor* editor, QObject* parent = nullptr);

    void setStore(Favorites* favorites); // the app's; outlives the settings window
    void setCatalogs(AppCatalog* apps, SystemCatalog* places); // names and icons of the apps and places
    // A plugin's name in the interface's language, empty for one not
    // installed: what a plugin favorite is listed under (gone: missing).
    void setPluginNames(std::function<QString(const QString& pluginId)> names);

    QVariantList items() const { return m_items; }
    QVariantList visibleItems() const { return m_visibleItems; }
    QVariantList groups() const { return m_groups; }
    QString selectedGroup() const { return m_selectedGroup; }
    void setSelectedGroup(const QString& groupId);
    int ungroupedCount() const { return m_ungroupedCount; }
    int maxGroups() const noexcept { return static_cast<int>(kMaxFavoriteGroups); }
    QString ungroupedKey() const { return kUngroupedFavoriteFilter.toString(); }
    QVariantList systemLocations() const;
    int availableAppCount() const;
    int favoriteAppCount() const;
    QString message() const { return m_message; }
    int siteIconsArrived() const { return m_siteIconsArrived; }
    QString sort() const;
    bool sortDescending() const;
    bool canRestoreOrder() const { return m_store && m_store->hasManualOrder(); }

    // A column header clicked: sorted by it (names and types A to Z, dates
    // and sizes newest and largest first, as Explorer), the other way when
    // clicked again, and the third time back to the order of before. By
    // date or size once the disk has been asked, off the GUI thread.
    Q_INVOKABLE void sortBy(const QString& column);
    Q_INVOKABLE void restoreOrder();

    // The favorite's name and keyword: why they cannot be saved, or empty
    // once they are. An empty name: its own (the file's, the app's).
    // Pass a string in `group` to update its group id ("" for ungrouped); omit
    // or pass invalid QVariant to keep its current group.
    Q_INVOKABLE QString save(int index, const QString& name, const QString& keyword, const QVariant& group = {});
    Q_INVOKABLE QString saveCommand(int index, const QString& name, const QString& keyword,
        const QString& command, const QString& directory, const QString& icon = {}, bool silent = false,
        bool administrator = false, bool searchFiles = false, bool fileMenu = false, const QVariant& group = {});
    // A shortcut to press (添加快捷键, Favorite::pressesKeys): its keys as
    // keysOf() wrote them. Index -1 adds one.
    Q_INVOKABLE QString saveKeys(int index, const QString& name, const QString& keyword, const QString& keys,
        const QString& icon = {}, const QVariant& group = {});
    // A web page (添加网址): the address as typed ("zhihu.com" will do); an
    // empty name: the site's, then the page's title once read. Index -1 adds one.
    Q_INVOKABLE QString saveAddress(int index, const QString& name, const QString& keyword, const QString& address,
        const QString& icon = {}, const QVariant& group = {});
    // What was typed as the address it would be kept as; empty: not an address.
    Q_INVOKABLE QString addressFrom(const QString& text) const;
    Q_INVOKABLE void lookUpTitle(const QString& url); // the page's title: titleRead
    // A link dragged from a browser onto the page (FileDropTarget), with the
    // title the browser gave it, if any.
    Q_INVOKABLE void addLink(const QString& url, const QString& title);
    // The favorite's own shortcut (Favorite::hotkey, GitHub #619), in force
    // as soon as it is recorded; empty takes it away. Why it is not taken
    // (another favorite has these keys), or empty. Why Windows or Win顺 will
    // not have it comes from the app afterwards (setHotkeyErrors).
    Q_INVOKABLE QString setHotkey(int index, const QString& hotkey);
    // Why `keys` cannot be the shortcut of the favorite at `index` (-1: one
    // not in `favorites` yet): another of them has these keys; empty if free.
    static QString hotkeyTaken(const FavoriteList& favorites, qsizetype index, const QString& keys);
    // By the favorites' paths, case folded: why each one's shortcut does not work.
    void setHotkeyErrors(QHash<QString, QString> errors);
    Q_INVOKABLE QString createGroup(const QString& name, bool select = true); // empty on success, else error message
    Q_INVOKABLE QString renameGroup(const QString& groupId, const QString& name); // empty on success, else error
    Q_INVOKABLE bool moveGroup(int from, int to);
    Q_INVOKABLE void removeGroup(const QString& groupId);
    Q_INVOKABLE bool setItemGroup(int index, const QString& groupId);
    Q_INVOKABLE QString groupIdByName(const QString& name) const;
    // A key pressed in the recorder (HotkeyRecorder, keyMode): as a shortcut
    // keeps it ("Win+Shift+S"), or empty for one that cannot be pressed.
    Q_INVOKABLE QString keysOf(int key, int modifiers) const;
    Q_INVOKABLE QString pickCommand();
    Q_INVOKABLE QString commandIconUrl(const QString& command, const QString& directory, const QString& icon, bool dark) const;
    Q_INVOKABLE int pickCommandIcon(); // 0: cancelled; otherwise commandIconReady carries this request
    int loadCommandIcon(const QString& path); // same worker, after a native picker or in an isolated preview
    Q_INVOKABLE void remove(int index);
    Q_INVOKABLE bool move(int from, int to);
    Q_INVOKABLE void addFolder(); // asks for it
    Q_INVOKABLE void addFile();
    Q_INVOKABLE void addAppFile(); // asks for a program (.exe/.lnk/...) to keep as an app favorite
    Q_INVOKABLE bool addAppProgram(const QString& path); // same without a dialog (also used in previews/tests)
    Q_INVOKABLE QVariantList filterApps(const QString& query) const; // installed & portable apps for 添加应用
    Q_INVOKABLE bool contains(const QString& path) const;
    Q_INVOKABLE bool toggleApp(const QString& path); // adds or removes an app from the picker
    Q_INVOKABLE void addSystemLocation(const QString& key);
    Q_INVOKABLE void addPaths(const QVariantList& urls); // dropped on the page: "file:///D:/x" or paths
    Q_INVOKABLE void repick(int index); // one that is gone: where it is now
    Q_INVOKABLE void open(int index);
    Q_INVOKABLE int indexOf(const QString& path) const;
    Q_INVOKABLE void importFile();
    Q_INVOKABLE void exportFile();
    Q_INVOKABLE void clearMessage() { setMessage({}); }

    // The favorite whose keyword this is (its name), or empty: for the web
    // shortcuts, which may not take it.
    QString keywordOwner(const QString& keyword) const;

signals:
    void siteIconArrived();
    void titleRead(const QString& url, const QString& title); // lookUpTitle's; empty: the page gave none
    void itemsChanged();
    void visibleItemsChanged();
    void groupsChanged();
    void selectedGroupChanged();
    void availableAppsChanged();
    void messageChanged();
    void orderChanged();
    void commandIconReady(int request, const QString& icon, const QString& error);

private:
    QString validateKeyword(int index, const QString& word) const;
    QString validateGroupName(const QString& name, const QString& ignoreId = {}) const;
    QString activeAddGroup() const;
    void refresh(); // m_items, m_groups and m_visibleItems from the store as it is
    void rebuildVisibleItems();
    // Which are gone, and the others' dates and sizes: in the background,
    // then refresh() and the sort asked for meanwhile.
    void lookForMissing();
    void applyPendingSort();
    void setMessage(const QString& message);
    QString ownName(const Favorite& favorite) const; // the file's or folder's, the app's, the place's
    void addPicked(const QStringList& paths);

    SettingsEditor* m_editor;
    QPointer<Favorites> m_store;
    AppCatalog* m_apps = nullptr;
    SystemCatalog* m_places = nullptr;
    std::function<QString(const QString&)> m_pluginNames;
    QVariantList m_items;
    QVariantList m_visibleItems;
    QVariantList m_groups;
    QString m_selectedGroup;
    int m_ungroupedCount = 0;
    QSet<QString> m_missing; // case-folded paths known not to be there
    QHash<QString, QString> m_hotkeyErrors; // setHotkeyErrors
    FavoriteFactsMap m_facts; // the others' dates and sizes, as the disk last said
    int m_looks = 0; // the newest lookForMissing() wins
    // By date or size, asked for and waiting for the disk: shown in the header meanwhile.
    FavoriteSort m_pendingSort = FavoriteSort::None;
    bool m_pendingDescending = false;
    int m_iconRequest = 0;
    int m_siteIconsArrived = 0;
    QString m_message;
};

} // namespace ws
