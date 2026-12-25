#pragma once

#include "SearchTypes.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QStringView>

#include <optional>

namespace ws {

// Something its user keeps at hand: a folder, a file, an app or a place in
// Windows, a command, or what a plugin's row does (截图翻译, a command's
// keyword). Listed first in the launcher with nothing typed (in the dialog
// box's list after where its user is now: the folders open in file managers,
// the path copied), first among the matches when typed; its keyword alone
// ("gz") puts it on top, Enter opens it, Tab goes into a folder.
struct Favorite {
    enum class Kind : quint8 { Folder, File, App, Place, Command, Plugin };
    Kind kind = Kind::Folder;
    // As SearchResult::path and History write it: a file's or folder's full
    // path ("D:\工作文档", "C:\"), an app's "shell:AppsFolder\<id>", a
    // place's "winshun-place:<key>", a plugin row's
    // "winshun-plugin:<plugin>/<command>/<item>" (the row's own: the two are
    // one in the list).
    QString path;
    // What it is shown as: its own name when added, or what its user renamed
    // it to. Also what it is shown as once it is gone (an app uninstalled).
    QString name;
    QString keyword; // one word, matched ignoring case; empty: none
    // Command only: executable and arguments; {query} is one quoted argument.
    // Or a shortcut to press, "winshun:keys/Ctrl+Shift+T" (KeyChord.h): only
    // its keyword alone finds it, and none of the options below apply to it.
    QString command;
    QString workingDirectory; // Command only, optional
    QString icon; // Command only: a normalized PNG data URL; empty: the program's icon
    // Command only (GitHub #112): no console window for a console program, a
    // script or a .bat (a GUI program is shown as ever); and as administrator.
    bool silent = false;
    bool runAsAdmin = false;
    // Command only (GitHub #319): the words after its keyword are looked
    // for as files and folders, and the one chosen is what {query} gets
    // ("code 项目" then Enter on a folder found). Off: the words themselves.
    bool searchFiles = false;
    // Command only (GitHub #61): listed in Explorer's menu on a file or a
    // folder (Win顺 命令 ›), which hands that path to {query}.
    bool fileMenu = false;
    // Plugin only: the item as its plugin gave it (its id, icon, what Enter
    // does, its data; not the words under it, which go stale), sent back to
    // it as it was with the action; and that action's id (empty: "default").
    // Made by favoriteOf; the plugin module makes a row of it again
    // (plugin::favoriteRow).
    QJsonObject pluginItem;
    QString pluginAction;
    // Optional single-level group (FavoriteGroup::id); empty: ungrouped.
    QString group;
    // A shortcut of its own that works anywhere ("Ctrl+Alt+D", GitHub #619):
    // a folder opens in the search box, the newest in it first; anything
    // else is opened as Enter on its row opens it. Empty: none. Never for a
    // favorite that presses keys itself (pressesKeys).
    QString hotkey;

    bool isFileOrFolder() const noexcept { return kind == Kind::Folder || kind == Kind::File; }
    bool isPortableApp() const noexcept; // an app kept by its program file path rather than shell:AppsFolder
    bool pressesKeys() const noexcept; // a command that is a shortcut to press
    bool opensAddress() const; // a command that is a web address (添加网址)
    friend bool operator==(const Favorite&, const Favorite&) = default;
};

using FavoriteList = QList<Favorite>; // in the order shown

// Single-level user group for favorites (optional; empty list means flat
// favorites as before).
struct FavoriteGroup {
    QString id; // opaque stable id; empty is reserved for ungrouped
    QString name; // trimmed display name, unique ignoring case
    friend bool operator==(const FavoriteGroup&, const FavoriteGroup&) = default;
};
using FavoriteGroupList = QList<FavoriteGroup>;

inline constexpr qsizetype kMaxFavoriteGroups = 32;
inline constexpr qsizetype kMaxFavoriteGroupName = 32;
inline constexpr QStringView kUngroupedFavoriteFilter = u"__ungrouped__";

bool isValidFavoriteGroupName(QStringView name) noexcept;
qsizetype indexOfFavoriteGroup(const FavoriteGroupList& groups, QStringView id);
qsizetype indexOfFavoriteGroupName(const FavoriteGroupList& groups, QStringView name);
QString favoriteGroupName(const FavoriteGroupList& groups, QStringView id);
bool favoriteMatchesGroupFilter(const Favorite& favorite, QStringView filter) noexcept;

// The favorite a row stands for: a file's or folder's (a content match's:
// its file), an app's or a place's, a plugin row's that can be kept
// (PluginRow::favorite), a web page's (打开网址, a site's row; not a search
// for words, which changes with them); none for any other plugin row.
std::optional<Favorite> favoriteOf(const SearchResult& row);

// A web address as a favorite keeps it and a command line may be: http or
// https, something after it, no spaces.
bool isWebAddress(QStringView text);
// A new favorite that opens `url`, named `name`, else after its site. It is
// a command whose line is the address: an older Win顺 opens it the same way.
Favorite addressFavorite(const QString& url, const QString& name = {});
// The favorite that opens this page, written however ("https://a.com" and
// "https://A.com/" are one); -1: none.
qsizetype indexOfAddress(const FavoriteList& favorites, QStringView url);
// The favorite that stands for a row: a web row's by its address, any other
// by its path; -1: not kept.
qsizetype indexOfRow(const FavoriteList& favorites, const SearchResult& row);

// "winshun-plugin:<plugin>/<command>/<item>", each part there and the
// plugin's id one a plugin can have: a plugin favorite's path.
bool isPluginFavoritePath(QStringView path) noexcept;
// The parts of such a path; all empty for any other.
struct PluginFavoritePath {
    QString pluginId;
    QString commandId;
    QString itemId;
};
PluginFavoritePath pluginFavoritePath(QStringView path);
inline constexpr qsizetype kMaxPluginItemBytes = 16 * 1024; // compact JSON, as kept
// A plugin favorite's row as Win顺 keeps it (AppKind::Plugin, `favorite`):
// its ids, item, icon and action, its name. Its plugin's name, what Enter
// does and whether the plugin is there come from the plugin as it is now
// (plugin::fillFavoriteRow).
SearchResult pluginFavoriteRow(const Favorite& favorite);
// A plugin row's link to a row of another plugin's command (capability
// commandLinks): "winshun:plugin/<plugin id>/<command id>/<item id>", done
// as Enter on that row is (Translate's 截图翻译, which is the screenshot
// plugin's). The row as the favorites keep one (winshun-plugin:…), or empty
// for a link that is not one.
inline constexpr QStringView kPluginCommandLink = u"winshun:plugin/";
QString pluginCommandLinkPath(QStringView url);

// A file or folder at `path` as a favorite: the path as the store keeps it
// (backslashes, none at the end but a drive's), named after its last part.
Favorite favoriteForPath(QStringView path, bool folder);

// The favorites the drop pie's helper asks for (GitHub #505): it runs as the
// desktop's user while Win顺 runs as administrator, and hands the change to
// Win顺 in a file. Files and folders only, made anew from their paths by the
// one reading it: nothing else (never a command) comes in that way.
struct FavoriteRequest {
    FavoriteList add;
    QStringList remove;
    bool isEmpty() const noexcept { return add.isEmpty() && remove.isEmpty(); }
};
inline constexpr int kMaxRequestItems = 100; // read from the file at most, each way
QByteArray writeFavoriteRequest(const FavoriteRequest& request);
FavoriteRequest readFavoriteRequest(QByteArrayView json);

// Whether a scope lists a favorite of this kind: 全部 all, 文件 files and
// folders, 文件夹 folders, 内容 none.
bool scopeShows(Scope scope, Favorite::Kind kind) noexcept;

// The favorite whose keyword is all that was typed (trimmed, ignoring case):
// its index, or -1. "gz" and " GZ " find it; "gzx" and "gz 报告" do not.
qsizetype typedFavoriteKeyword(const FavoriteList& favorites, QStringView text);

// A command's keyword may be followed by words. Other favorites still match
// only the complete keyword, and so does a shortcut's (pressesKeys). The
// words are passed as one Windows argument.
qsizetype typedCommandKeyword(const FavoriteList& favorites, QStringView text);
QString commandWords(const Favorite& favorite, QStringView text);
// A folder favorite's keyword followed by whitespace ("dev " or "dev login")
// scopes the search directly to that folder (GitHub #867). Leading whitespace
// is ignored; trailing whitespace after the keyword is preserved so "dev "
// lists the folder while "dev" alone keeps the folder row at #1 to open it.
qsizetype typedFolderKeyword(const FavoriteList& favorites, QStringView text);
QString folderKeywordWords(const Favorite& favorite, QStringView text);
QString commandArguments(QStringView arguments, QStringView words);
// Bounded PNG bytes from a command's saved icon; empty for an invalid icon.
QByteArray favoriteIconPng(QStringView icon);

// A keyword one can type and that is no path: not empty, no spaces or
// quotes (as a web shortcut's), no \ / or :.
bool isValidFavoriteKeyword(QStringView keyword) noexcept;

qsizetype indexOfFavorite(const FavoriteList& favorites, QStringView path); // ignoring case; -1: not there

// ---- sorted by a column (GitHub #397) --------------------------------------
// Settings › 收藏夹's column headers put the favorites in an order, as
// Explorer's do: by name ("2" before "10", Chinese by pinyin on a Chinese
// system), by date modified, by type (folders, files by extension, apps,
// places, commands) or by size (files only, as Explorer: no folder has one).
enum class FavoriteSort : quint8 { None, Name, Modified, Type, Size };

// What the disk says of a file or folder favorite, for the date and size
// sorts: -1 where it said nothing (gone, on a server that did not answer,
// a folder's size, an app's anything).
struct FavoriteFacts {
    qint64 modified = -1; // seconds since 1970
    qint64 size = -1;
    friend bool operator==(const FavoriteFacts&, const FavoriteFacts&) = default;
};
using FavoriteFactsMap = QHash<QString, FavoriteFacts>; // by pathtext::pathKey(path)

// The favorites in that order: the ones with no date (no size) last either
// way; ties by name, then as they were.
FavoriteList sortedFavorites(FavoriteList favorites, FavoriteSort sort, bool descending, const FavoriteFactsMap& facts = {});

QString favoriteSortName(FavoriteSort sort); // "name", "modified", "type", "size"; "" for None
FavoriteSort favoriteSortNamed(QStringView name); // None for any other

// ---- the file ------------------------------------------------------------
// favorites.json in the data folder, also used for export. Version 1 for
// ordinary favorites, 2 for commands, 3 for commands with embedded icons,
// 4 for commands run silently or as administrator, 5 for plugin favorites,
// 6 for portable/program-file apps, 7 for single-level favorite groups,
// 8 for favorites with a shortcut of their own.
// Older builds keep newer files read-only rather than dropping their data.

// How they were put in order (the store's own file only, never an export):
// the column, and the order they had before the first sort, to go back to.
// Older builds ignore it and drop it on their next save.
struct FavoritesOrder {
    FavoriteSort sort = FavoriteSort::None;
    bool descending = false;
    QStringList manual; // paths; empty: none kept
    bool operator==(const FavoritesOrder&) const = default;
};

QByteArray writeFavoritesFile(const FavoriteList& favorites, const FavoritesOrder& order = {},
    const FavoriteGroupList& groups = {});

struct FavoritesFile {
    FavoriteList favorites;
    FavoritesOrder order;
    FavoriteGroupList groups;
    int skipped = 0; // entries with no path, of no kind known, or there twice
    int badIcons = 0; // commands kept with automatic icons instead
};
// Null for a file that is not one of these (or not JSON), `newer` set when
// it is one a newer Win顺 wrote. A keyword that cannot be typed is dropped,
// one already taken by an earlier entry too.
std::optional<FavoritesFile> readFavoritesFile(QByteArrayView json, bool* newer = nullptr);

// The folders pinned in the dialog box's list before there were favorites
// (dialog-pins.txt, newest first): favorites in that order.
FavoriteList favoritesFromPins(const QStringList& pinnedFolders);

// Its user's favorites, kept in one file and saved on every change. Lives on
// the GUI thread; a search takes a copy of items().
class Favorites : public QObject {
    Q_OBJECT

public:
    // `filePath`: favorites.json. `pinsFile`: the dialog box's pins of old,
    // taken over once when there is no favorites.json yet.
    explicit Favorites(QString filePath, QString pinsFile = {}, QObject* parent = nullptr);

    // A file that cannot be read is kept aside as favorites.json.bad, not
    // overwritten; one a newer Win顺 wrote is read-only meanwhile.
    void load();

    const FavoriteList& items() const noexcept { return m_items; }
    const FavoriteGroupList& groups() const noexcept { return m_groups; }
    QString groupName(QStringView groupId) const { return favoriteGroupName(m_groups, groupId); }
    qsizetype indexOfGroup(QStringView groupId) const { return indexOfFavoriteGroup(m_groups, groupId); }
    qsizetype indexOfGroupName(QStringView name) const { return indexOfFavoriteGroupName(m_groups, name); }
    qsizetype indexOf(QStringView path) const { return indexOfFavorite(m_items, path); }
    bool contains(QStringView path) const { return indexOf(path) >= 0; }

    bool add(Favorite favorite, qsizetype at = -1); // false: already there (or no path); at -1: at the end
    int addAll(const FavoriteList& favorites); // how many were not there yet
    // Brought in from a file (导入): the new ones added; one there already
    // given the keyword it lacks (if free), the name its user gave it
    // there (if its own here), and its group if ungrouped here.
    struct Merged {
        int added = 0;
        int completed = 0;
    };
    Merged merge(const FavoriteList& favorites, const FavoriteGroupList& groups = {});
    bool remove(QStringView path);
    int removeAll(const QStringList& paths);
    // The drop pie's 收藏 (GitHub #505): its files and folders added, and
    // the file and folder favorites at its remove paths taken away (an app,
    // a place or a command never). How many were added, how many removed.
    struct Applied {
        int added = 0;
        int removed = 0;
    };
    Applied apply(const FavoriteRequest& request);
    // Its name, keyword, group or path ("重新选择"); false if the path is another
    // favorite's or nothing changed.
    bool update(qsizetype index, const Favorite& favorite);
    // Put by hand into another place: no longer in a column's order (the
    // order before the first sort is still kept to go back to).
    bool move(qsizetype from, qsizetype to);

    // Single-level groups: deleting a group moves its items back to ungrouped
    // and never deletes any favorites.
    QString addGroup(const QString& name); // returns new group id, or empty if invalid/duplicate/full
    bool renameGroup(QStringView groupId, const QString& name);
    bool moveGroup(qsizetype from, qsizetype to);
    bool removeGroup(QStringView groupId);
    bool setItemGroup(QStringView path, const QString& groupId);
    bool setItemGroupAt(qsizetype index, const QString& groupId);

    // Sorted by a column, as it is to be everywhere (the launcher's list,
    // the drop pie, the dialog box's). The first sort keeps the order they
    // had, which restoreOrder() brings back. While by name or type, those
    // added or renamed go into their place; by date or size (what the disk
    // said when sorted), those added go last and the sort is over.
    bool sortBy(FavoriteSort sort, bool descending, const FavoriteFactsMap& facts = {});
    // The order kept from before the first sort, those added since after
    // them; no column then. False when none was kept.
    bool restoreOrder();
    FavoriteSort sort() const noexcept { return m_order.sort; }
    bool sortDescending() const noexcept { return m_order.descending; }
    bool hasManualOrder() const noexcept { return !m_order.manual.isEmpty(); }

    // All of it, and all of it replaced, for settings sync (多台电脑同步).
    FavoritesFile contents() const { return {m_items, m_order, m_groups}; }
    void replaceAll(const FavoritesFile& file);
    // A newer Win顺's file, or one held by another program (HeldFile.h; read
    // again soon): shown as none and left alone.
    bool readOnly() const noexcept { return m_readOnly || m_held; }
    bool held() const noexcept { return m_held; }
    // load() could not read the file and set it aside: what is listed since
    // is not what its user had, and no one removed the rest.
    bool lostFile() const noexcept { return m_lostFile; }

signals:
    void changed();

private:
    bool insert(Favorite favorite, qsizetype at); // named, its keyword checked; not saved
    void keepSorted(bool added); // after a change, before it is saved
    void save();

    QString m_filePath;
    QString m_pinsFile;
    FavoriteList m_items;
    FavoriteGroupList m_groups;
    FavoritesOrder m_order;
    bool m_readOnly = false; // a newer Win顺's file
    bool m_held = false; // see readOnly()
    bool m_lostFile = false; // see lostFile()
};

} // namespace ws
