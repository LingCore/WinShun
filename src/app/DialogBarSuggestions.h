#pragma once

#include "AppCatalog.h"
#include "PathText.h"
#include "Query.h"
#include "SearchTypes.h"

#include <QSet>
#include <QString>
#include <QStringList>
#include <QStringView>

#include <algorithm>
#include <functional>
#include <optional>

namespace ws::dialogbar {

// Which suggestion sources appear when the dialog search bar has nothing typed
// (GitHub #438). Unchecked sources are omitted both on focus and on Down;
// normal typing/search is unaffected. All four off disables empty-query
// suggestions altogether.
struct SuggestionSources {
    bool open = true; // folders currently open in file managers
    bool clipboard = true; // a file or folder path on the clipboard
    bool favorites = true; // favorite folders (and files outside folder pickers)
    bool recent = true; // folders used lately, and (in 最近 alone) files where the dialog opens files

    [[nodiscard]] constexpr bool any() const noexcept { return open || clipboard || favorites || recent; }
    constexpr bool operator==(const SuggestionSources&) const = default;
};

// Focused empty-query view toggled from the dialog bar's Favorites / Recent
// buttons (or Alt+B / Alt+R). All shows the combined suggestion list; Favorites
// and Recent isolate their own source without cross-source deduplication.
enum class QuickView {
    All,
    Favorites,
    Recent,
};

struct SuggestionInputs {
    QStringList explorer;
    QStringList explorerTags;
    QString clipboard;
    bool clipboardIsDir = false;
    QString clipboardTag;
    SearchResults favorites;
    QStringList favoriteTags;
    QStringList recent; // folders used lately, newest first
    // Where the dialog opens files: the files used lately, newest first, listed
    // in place of the folders in the Recent view while `showRecentFiles`.
    QStringList recentFiles;
    bool showRecentFiles = false;
    QString recentTag;
    bool foldersOnly = false;
    qsizetype maxExplorer = 5;
    qsizetype maxAllRecent = 10; // cap recent rows in the mixed All view; Recent view shows all gathered rows
};

struct SuggestionList {
    SearchResults rows;
    QStringList tags;
};

[[nodiscard]] constexpr SuggestionSources effectiveSources(SuggestionSources sources, QuickView view) noexcept
{
    switch (view) {
    case QuickView::Favorites:
        return {.open = false, .clipboard = false, .favorites = sources.favorites, .recent = false};
    case QuickView::Recent:
        return {.open = false, .clipboard = false, .favorites = false, .recent = sources.recent};
    case QuickView::All:
        break;
    }
    return sources;
}

[[nodiscard]] constexpr bool shouldSuggest(
    SuggestionSources sources, bool suggestOnFocus, bool asked, QuickView view = QuickView::All) noexcept
{
    if (view == QuickView::Favorites)
        return sources.favorites;
    if (view == QuickView::Recent)
        return sources.recent;
    return sources.any() && (suggestOnFocus || asked);
}

[[nodiscard]] inline bool canAskSuggestions(
    SuggestionSources sources, bool suggestOnFocus, bool asked, QStringView query, QuickView view = QuickView::All) noexcept
{
    return sources.any() && !shouldSuggest(sources, suggestOnFocus, asked, view) && query.trimmed().isEmpty();
}

[[nodiscard]] constexpr QuickView toggleQuickView(QuickView current, QuickView requested, bool available) noexcept
{
    if (!available || requested == QuickView::All || current == requested)
        return QuickView::All;
    return requested;
}

// The same folder may arrive from Explorer, favorites and history with
// different separators. Keep drive roots intact and let pathKey handle WSL.
inline QString suggestionPath(QString path)
{
    path.replace(u'/', u'\\');
    while (path.size() > 3 && path.endsWith(u'\\'))
        path.chop(1);
    return path;
}

// Whether a file's name (or path) ends in one of the dialog's extensions
// (without the dot).
inline bool hasExtension(const QString& name, const QStringList& extensions)
{
    return std::ranges::any_of(extensions, [&](const QString& extension) {
        return name.size() > extension.size() && name[name.size() - extension.size() - 1] == u'.'
            && name.endsWith(extension, Qt::CaseInsensitive);
    });
}

// Keep a newly visited folder (or file) at the top before the background
// refresh completes.
inline void prependRecent(QStringList& recent, QString folder, qsizetype max)
{
    if (max <= 0)
        return;
    folder = suggestionPath(std::move(folder));
    if (folder.isEmpty())
        return;
    recent.removeIf([&](const QString& existing) { return pathtext::samePath(suggestionPath(existing), folder); });
    recent.prepend(folder);
    while (recent.size() > max)
        recent.removeLast();
}

// Assemble the empty-query suggestions according to `sources` and `view`,
// deduplicating paths in priority order: open file
// managers, clipboard, favorites, recent folders.
[[nodiscard]] inline SuggestionList buildSuggestions(const SuggestionInputs& in, SuggestionSources sources,
    const std::function<QString(const QString&)>& nameOf, QuickView view = QuickView::All)
{
    const SuggestionSources active = effectiveSources(sources, view);
    SuggestionList out;
    if (!active.any())
        return out;
    QSet<QString> seen;
    const auto add = [&](const QString& path, bool isDir, const QString& tag, bool recent = false,
                         const QString& name = {}) -> bool {
        const QString key = pathtext::pathKey(suggestionPath(path));
        if (key.isEmpty() || seen.contains(key))
            return false;
        seen.insert(key);
        SearchResult row;
        row.path = path;
        row.name = name.isEmpty() ? (nameOf ? nameOf(path) : path) : name;
        row.isDir = isDir;
        row.recent = recent;
        out.rows.append(std::move(row));
        out.tags.append(tag);
        return true;
    };
    if (active.open) {
        for (qsizetype i = 0; i < in.explorer.size() && out.rows.size() < in.maxExplorer; ++i)
            add(in.explorer[i], true, in.explorerTags.value(i));
    }
    if (active.clipboard && !in.clipboard.isEmpty())
        add(in.clipboard, in.clipboardIsDir, in.clipboardTag);
    if (active.favorites) {
        for (qsizetype i = 0; i < in.favorites.size(); ++i) {
            const SearchResult& f = in.favorites[i];
            if (!in.foldersOnly || f.isDir)
                add(f.path, f.isDir, in.favoriteTags.value(i), false, f.name);
        }
    }
    if (active.recent) {
        const bool files = view == QuickView::Recent && in.showRecentFiles && !in.foldersOnly;
        const QStringList& entries = files ? in.recentFiles : in.recent;
        const qsizetype limit = view == QuickView::Recent ? entries.size() : std::max<qsizetype>(0, in.maxAllRecent);
        qsizetype added = 0;
        for (const QString& entry : entries) {
            if (added >= limit)
                break;
            if (add(entry, !files, in.recentTag, true))
                ++added;
        }
    }
    return out;
}

// Where the bar's search looks (Request::currentFolder, currentFolderOnly):
// the whole PC as anywhere unless chosen otherwise (GitHub #507), the
// dialog's folder first (`folderFirst`, 当前文件夹优先) or that folder alone
// (`folderOnly`, #286). A dialog nowhere on a disk (This PC, a library:
// `dialogFolder` empty) has the whole PC searched whatever was chosen.
struct SearchScope {
    QString currentFolder;
    bool currentFolderOnly = false;
};

[[nodiscard]] inline SearchScope searchScope(bool folderOnly, bool folderFirst, const QString& dialogFolder)
{
    if (dialogFolder.isEmpty() || !(folderOnly || folderFirst))
        return {};
    return {dialogFolder, folderOnly};
}

// What is typed in the bar, read as the launcher reads it (GitHub #552): the
// kind of file named by its keyword (":doc 报告", "报告 doc:", several joined
// by a comma), the folders' keyword (":folder"), and the quick filters named
// by theirs (":nobin"), each taken out of the words to search for. A folder
// picker lists folders whatever is named: a kind of file there is only taken
// out of the words.
struct KindQuery {
    QString words; // what is left to search for
    std::optional<Scope> scope; // a kind named: Folders, or Files of `extensions`
    QStringList extensions; // without the dot; kEveryFileExtension alone: any file
    QStringList typeFolders; // where the kinds are bound to (FileType::folder); empty: anywhere
    QStringList conditions; // the quick filters' queries, every one to fit
    // Something named: a kind or a filter alone lists what it lets through.
    [[nodiscard]] bool named() const noexcept { return scope.has_value() || !conditions.isEmpty(); }
};

[[nodiscard]] inline KindQuery kindQuery(const QString& text, const FileTypes& types, QStringView folderKeyword,
    const QuickFilters& filters, bool foldersOnly)
{
    KindQuery out;
    const QuickFilterQuery quick = splitQuickFilterQuery(text.trimmed(), filters);
    for (const int i : quick.filters)
        out.conditions.append(filters[i].query);
    const FileTypeQuery kind = splitFileTypeQuery(quick.filters.isEmpty() ? text : quick.words, types, folderKeyword);
    out.words = kind.words;
    if (!kind.type)
        return out;
    if (*kind.type == -2) {
        out.scope = Scope::Folders;
        return out;
    }
    if (foldersOnly)
        return out;
    bool anywhere = false;
    for (const int type : kind.types.isEmpty() ? QList<int> {*kind.type} : kind.types) {
        out.extensions.append(types[type].extensions);
        if (types[type].folder.isEmpty())
            anywhere = true; // one kind not bound: the whole index (as the launcher's strip)
        else
            out.typeFolders.append(types[type].folder);
    }
    if (listsEveryFile(out.extensions))
        out.extensions = {QString::fromLatin1(kEveryFileExtension)};
    out.extensions.removeDuplicates();
    if (anywhere)
        out.typeFolders.clear();
    out.typeFolders.removeDuplicates();
    out.scope = Scope::Files;
    return out;
}

// The rows a search found, as the bar lists them: the favorites first, then
// what lies in the dialog's folder (the engine's rows not `elsewhere`, the
// folder searched first), then the rest. In each part the files of the type
// the Open dialog shows go before other files (`shownType`; none: any), and
// where to save (`save`) the folders before the files.
inline void arrangeFound(SearchResults& rows, const std::function<bool(const SearchResult&)>& shownType, bool save)
{
    const auto arrangePart = [&](SearchResults::iterator first, SearchResults::iterator last) {
        if (shownType)
            std::stable_partition(first, last, [&](const SearchResult& r) { return r.isDir || shownType(r); });
        if (save)
            std::stable_partition(first, last, [](const SearchResult& r) { return r.isDir; });
    };
    const auto favoritesEnd = std::stable_partition(rows.begin(), rows.end(), [](const SearchResult& r) { return r.favorite; });
    const auto insideEnd = std::stable_partition(favoritesEnd, rows.end(), [](const SearchResult& r) { return !r.elsewhere; });
    arrangePart(rows.begin(), favoritesEnd);
    arrangePart(favoritesEnd, insideEnd);
    arrangePart(insideEnd, rows.end());
}

// A dialog that takes programs ("Open with" > "Choose an app on your PC"; a
// program's "browse for the editor"): the name typed is the app's
// ("libreoffice"), the file wanted its program (scalc.exe), which the name
// does not find and which lies levels down in a folder nobody knows (GitHub
// #569). The programs of the installed apps `words` find, as files, the best
// first and each once, `most` at most; `names` has what each app is called,
// row for row. Only desktop apps whose program is a file of the dialog's type
// (`extensions`, lower case): a packaged app has none to pick, an uninstaller
// or a manual is not what "the app" means.
struct AppPrograms {
    SearchResults rows;
    QStringList names;
};
inline AppPrograms appPrograms(const AppList& apps, const QString& words, const QStringList& extensions, FuzzyMode fuzzy, int most,
    const QString& onlyIn = {}, bool matchChineseVariants = false)
{
    AppPrograms found;
    if (words.trimmed().isEmpty() || extensions.isEmpty() || most <= 0)
        return found;
    const ParsedQuery query = parseQuery(words);
    const NameMatcher matcher(query, false, NameMatcher::spellingFor(matchChineseVariants));
    QString scope = pathtext::pathKey(suggestionPath(onlyIn));
    if (!scope.isEmpty() && !scope.endsWith(u'\\'))
        scope += u'\\';
    for (const AppHit& hit : searchApps(apps, query, matcher, {}, {}, fuzzy)) { // best first
        const AppInfo& app = apps[hit.index];
        const qsizetype slash = std::max(app.target.lastIndexOf(u'\\'), app.target.lastIndexOf(u'/'));
        const qsizetype dot = app.target.lastIndexOf(u'.');
        if (app.kind != AppKind::Desktop || app.auxiliary || slash < 0 || dot < slash
            || !extensions.contains(app.target.mid(dot + 1).toLower()))
            continue;
        QString path = app.target;
        path.replace(u'/', u'\\');
        if (!scope.isEmpty() && !pathtext::pathKey(path).startsWith(scope))
            continue;
        if (std::ranges::any_of(found.rows, [&](const SearchResult& r) { return pathtext::samePath(r.path, path); }))
            continue; // two shortcuts to one program
        SearchResult row;
        row.name = path.mid(slash + 1);
        row.path = std::move(path);
        found.rows.append(std::move(row));
        found.names.append(hit.otherName >= 0 && hit.otherName < app.otherNames.size() ? app.otherNames[hit.otherName] : app.name);
        if (found.rows.size() >= most)
            break;
    }
    return found;
}

} // namespace ws::dialogbar
