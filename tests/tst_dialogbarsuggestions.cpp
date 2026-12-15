#include "DialogBarSuggestions.h"

#include <QFileInfo>
#include <QtTest>

using namespace ws;
using namespace ws::dialogbar;
using namespace Qt::StringLiterals;

namespace {

QString leafName(const QString& path)
{
    const QFileInfo info(path);
    const QString name = info.fileName();
    return name.isEmpty() ? path : name;
}

SuggestionInputs sampleInputs()
{
    SuggestionInputs in;
    in.explorer = {u"D:\\Work\\Alpha"_s, u"D:\\Work\\Beta"_s, u"D:\\Work\\Gamma"_s};
    in.explorerTags = {u"资源管理器"_s, u"Directory Opus"_s, u"Total Commander"_s};
    in.clipboard = u"D:\\Inbox\\spec.pdf"_s;
    in.clipboardIsDir = false;
    in.clipboardTag = u"剪贴板"_s;

    SearchResult favDir;
    favDir.path = u"D:\\Work\\Beta"_s; // duplicate of explorer (case-insensitive)
    favDir.name = u"Beta Fav"_s;
    favDir.isDir = true;
    favDir.favorite = true;

    SearchResult favDir2;
    favDir2.path = u"E:\\Archive"_s;
    favDir2.name = u"归档"_s;
    favDir2.isDir = true;
    favDir2.favorite = true;

    SearchResult favFile;
    favFile.path = u"E:\\Notes\\todo.md"_s;
    favFile.name = u"Todo"_s;
    favFile.isDir = false;
    favFile.favorite = true;

    in.favorites = {favDir, favDir2, favFile};
    in.favoriteTags = {u"收藏"_s, u"收藏 · arc"_s, u"收藏"_s};
    in.recent = {u"d:\\work\\alpha"_s, u"C:\\Temp\\RecentOne"_s};
    in.recentTag = u"最近"_s;
    in.maxExplorer = 2;
    return in;
}

} // namespace

class DialogBarSuggestionsTest : public QObject {
    Q_OBJECT

private slots:
    // GitHub #569: in "Open with" > "Choose an app on your PC", typing the
    // app's name ("libreoffice") found its folders and shortcuts, never the
    // program to pick (scalc.exe), which the name does not find.
    void anAppsNameFindsItsProgram()
    {
        const auto app = [](const QString& name, const QString& target, AppKind kind = AppKind::Desktop) {
            AppInfo a;
            a.name = name;
            a.id = target;
            a.target = target;
            a.kind = kind;
            a.prepare(AppAliases());
            return a;
        };
        AppList apps {
            app(u"LibreOffice Calc"_s, u"D:\\scoop\\apps\\libreoffice\\current\\LibreOffice\\program\\scalc.exe"_s),
            app(u"LibreOffice Writer"_s, u"D:/scoop/apps/libreoffice/current/LibreOffice/program/swriter.exe"_s),
            app(u"LibreOffice Writer (again)"_s, u"d:\\scoop\\apps\\libreoffice\\current\\libreoffice\\program\\SWRITER.EXE"_s),
            app(u"LibreOffice Help"_s, u"D:\\scoop\\apps\\libreoffice\\current\\help\\index.html"_s),
            app(u"LibreOffice Store"_s, u"C:\\Program Files\\WindowsApps\\LibreOffice"_s, AppKind::Store),
            app(u"Notepad"_s, u"C:\\Windows\\notepad.exe"_s),
            app(u"Notepad Plus"_s, u"D:\\Editors\\plus.exe"_s),
        };
        const QStringList programs {u"exe"_s, u"pif"_s, u"com"_s, u"bat"_s, u"cmd"_s};
        AppPrograms found = appPrograms(apps, u"libreoffice"_s, programs, FuzzyMode::Off, 5);
        QStringList paths;
        for (const SearchResult& row : std::as_const(found.rows)) {
            paths.append(row.path);
            QVERIFY(!row.isDir && !row.isApp());
        }
        // Its programs as files, each once (two shortcuts to one), slashes as Windows writes them;
        // not the manual (no program), not the packaged one (a folder).
        QCOMPARE(found.rows.size(), 2);
        QVERIFY2(paths.contains(u"D:\\scoop\\apps\\libreoffice\\current\\LibreOffice\\program\\scalc.exe"_s), qPrintable(paths.join(u'|')));
        QVERIFY2(paths.contains(u"D:\\scoop\\apps\\libreoffice\\current\\LibreOffice\\program\\swriter.exe"_s), qPrintable(paths.join(u'|')));
        const qsizetype calc = paths.indexOf(u"D:\\scoop\\apps\\libreoffice\\current\\LibreOffice\\program\\scalc.exe"_s);
        QCOMPARE(found.rows[calc].name, u"scalc.exe"_s);
        QCOMPARE(found.names[calc], u"LibreOffice Calc"_s); // what the row is tagged with
        QCOMPARE(found.names.size(), found.rows.size());
        // No more than asked for; nothing for nothing typed, for a dialog of another type, for a name no app has.
        QCOMPARE(appPrograms(apps, u"libreoffice"_s, programs, FuzzyMode::Off, 1).rows.size(), 1);
        QVERIFY(appPrograms(apps, u"  "_s, programs, FuzzyMode::Off, 5).rows.isEmpty());
        QVERIFY(appPrograms(apps, u"libreoffice"_s, {u"txt"_s}, FuzzyMode::Off, 5).rows.isEmpty());
        QVERIFY(appPrograms(apps, u"libreoffice"_s, {}, FuzzyMode::Off, 5).rows.isEmpty());
        QVERIFY(appPrograms(apps, u"zqxjk"_s, programs, FuzzyMode::Off, 5).rows.isEmpty());
        QCOMPARE(appPrograms(apps, u"notepad"_s, programs, FuzzyMode::Off, 5).rows.value(0).path, u"C:\\Windows\\notepad.exe"_s);
        // Only this folder, including descendants. Apply it before counting the first hit.
        const auto scoped = appPrograms(apps, u"libreoffice"_s, programs, FuzzyMode::Off, 1, u"D:\\scoop\\apps\\"_s);
        QCOMPARE(scoped.rows.size(), 1);
        QVERIFY(appPrograms(apps, u"libreoffice"_s, programs, FuzzyMode::Off, 5, u"D:\\scoop\\app"_s).rows.isEmpty());
        const auto editors = appPrograms(apps, u"notepad"_s, programs, FuzzyMode::Off, 1, u"d:\\"_s);
        QCOMPARE(editors.rows.size(), 1);
        QCOMPARE(editors.rows.first().path, u"D:\\Editors\\plus.exe"_s);
    }

    void suggestionPathIdentity()
    {
        SuggestionInputs in;
        in.explorer = {u"D:\\Work\\Alpha\\"_s, u"d:\\work\\Alpha"_s, u"D:\\Work\\Beta"_s};
        in.maxExplorer = 2;
        in.recent = {u"D:/Work/Alpha"_s, u"\\\\wsl$\\Ubuntu\\home\\User"_s,
            u"\\\\wsl.localhost\\Ubuntu\\home\\User"_s, u"\\\\wsl$\\Ubuntu\\home\\user"_s};
        const auto list = buildSuggestions(in, {}, leafName);
        QCOMPARE(list.rows.size(), 4);
        QCOMPARE(list.rows[1].path, in.explorer.last());
        QCOMPARE(list.rows[2].path, in.recent[1]);
        QCOMPARE(list.rows[3].path, in.recent.last());
    }

    void allSourcesOrderCapAndDedup()
    {
        const SuggestionInputs in = sampleInputs();
        const SuggestionSources all;
        QVERIFY(all.any());

        const SuggestionList list = buildSuggestions(in, all, leafName);
        QCOMPARE(list.rows.size(), 6);
        QCOMPARE(list.tags.size(), 6);

        // Open file managers capped at maxExplorer=2.
        QCOMPARE(list.rows[0].path, u"D:\\Work\\Alpha"_s);
        QCOMPARE(list.rows[0].name, u"Alpha"_s);
        QCOMPARE(list.tags[0], u"资源管理器"_s);
        QCOMPARE(list.rows[1].path, u"D:\\Work\\Beta"_s);
        QCOMPARE(list.tags[1], u"Directory Opus"_s);

        // Clipboard item next.
        QCOMPARE(list.rows[2].path, u"D:\\Inbox\\spec.pdf"_s);
        QVERIFY(!list.rows[2].isDir);
        QCOMPARE(list.tags[2], u"剪贴板"_s);

        // Favorites: duplicate D:\Work\Beta skipped, Archive and todo.md kept with custom names.
        QCOMPARE(list.rows[3].path, u"E:\\Archive"_s);
        QCOMPARE(list.rows[3].name, u"归档"_s);
        QCOMPARE(list.tags[3], u"收藏 · arc"_s);
        QCOMPARE(list.rows[4].path, u"E:\\Notes\\todo.md"_s);
        QCOMPARE(list.rows[4].name, u"Todo"_s);
        QVERIFY(!list.rows[4].isDir);

        // Recent: duplicate d:\work\alpha skipped case-insensitively, RecentOne kept.
        QCOMPARE(list.rows[5].path, u"C:\\Temp\\RecentOne"_s);
        QVERIFY(list.rows[5].recent);
        QCOMPARE(list.tags[5], u"最近"_s);
    }

    // GitHub #438: choosing only open folders + favorites omits recent and clipboard completely.
    void selectiveSourcesPrivacyFiltering()
    {
        const SuggestionInputs in = sampleInputs();
        const SuggestionSources openAndFav {.open = true, .clipboard = false, .favorites = true, .recent = false};
        const SuggestionList list = buildSuggestions(in, openAndFav, leafName);
        QCOMPARE(list.rows.size(), 4);
        QCOMPARE(list.rows[0].path, u"D:\\Work\\Alpha"_s);
        QCOMPARE(list.rows[1].path, u"D:\\Work\\Beta"_s);
        QCOMPARE(list.rows[2].path, u"E:\\Archive"_s);
        QCOMPARE(list.rows[3].path, u"E:\\Notes\\todo.md"_s);

        // Only favorites enabled: Beta is no longer deduplicated against disabled explorer.
        const SuggestionSources favOnly {.open = false, .clipboard = false, .favorites = true, .recent = false};
        const SuggestionList favList = buildSuggestions(in, favOnly, leafName);
        QCOMPARE(favList.rows.size(), 3);
        QCOMPARE(favList.rows[0].path, u"D:\\Work\\Beta"_s);
        QCOMPARE(favList.rows[0].name, u"Beta Fav"_s);

        // Folder picker omits favorite files even when favorites are enabled.
        SuggestionInputs folderPicker = in;
        folderPicker.foldersOnly = true;
        const SuggestionList folderList = buildSuggestions(folderPicker, favOnly, leafName);
        QCOMPARE(folderList.rows.size(), 2);
        QCOMPARE(folderList.rows[0].path, u"D:\\Work\\Beta"_s);
        QCOMPARE(folderList.rows[1].path, u"E:\\Archive"_s);
    }

    // All four unchecked: neither focus nor Down key shows suggestions.
    void allDisabledBlocksFocusAndDownKey()
    {
        const SuggestionInputs in = sampleInputs();
        const SuggestionSources none {.open = false, .clipboard = false, .favorites = false, .recent = false};
        QVERIFY(!none.any());
        QVERIFY(!shouldSuggest(none, true, false));
        QVERIFY(!shouldSuggest(none, false, true));
        QVERIFY(!canAskSuggestions(none, false, false, u""_s));
        QVERIFY(buildSuggestions(in, none, leafName).rows.isEmpty());

        // With at least one source enabled, Down works when focus auto-list is off and query is empty.
        const SuggestionSources one {.open = false, .clipboard = false, .favorites = true, .recent = false};
        QVERIFY(shouldSuggest(one, true, false));
        QVERIFY(!shouldSuggest(one, false, false));
        QVERIFY(canAskSuggestions(one, false, false, u""_s));
        QVERIFY(!canAskSuggestions(one, false, false, u"abc"_s));
        QVERIFY(!canAskSuggestions(one, true, false, u""_s));
        QVERIFY(shouldSuggest(one, false, true));
        QVERIFY(!canAskSuggestions(one, false, true, u""_s));
    }

    // GitHub #507: the bar searches the whole PC unless 当前文件夹优先 or
    // 只搜当前文件夹 was chosen; a dialog on This PC (no folder) the whole PC
    // whatever was chosen.
    void searchLooksEverywhereUnlessAsked()
    {
        const QString folder = u"C:\\Users\\me\\jpegview"_s;
        const SearchScope everywhere = searchScope(false, false, folder);
        QVERIFY(everywhere.currentFolder.isEmpty());
        QVERIFY(!everywhere.currentFolderOnly);

        const SearchScope first = searchScope(false, true, folder);
        QCOMPARE(first.currentFolder, folder);
        QVERIFY(!first.currentFolderOnly);

        // Alone, the folder is searched the same whichever way Ctrl+Shift+D goes back.
        for (const bool folderFirst : {false, true}) {
            const SearchScope only = searchScope(true, folderFirst, folder);
            QCOMPARE(only.currentFolder, folder);
            QVERIFY(only.currentFolderOnly);
        }

        for (const bool folderOnly : {false, true}) {
            for (const bool folderFirst : {false, true}) {
                const SearchScope thisPc = searchScope(folderOnly, folderFirst, {});
                QVERIFY(thisPc.currentFolder.isEmpty());
                QVERIFY(!thisPc.currentFolderOnly);
            }
        }
    }

    // What a search found, as the bar lists it: the favorites, then the
    // dialog's folder (当前文件夹优先), then elsewhere; the Open dialog's type
    // and the Save dialog's folders first within each part, never across.
    void foundRowsKeepTheDialogsFolderFirst()
    {
        const auto row = [](const QString& name, bool isDir, bool elsewhere, bool favorite = false) {
            SearchResult r;
            r.name = name;
            r.path = u"D:\\"_s + name;
            r.isDir = isDir;
            r.elsewhere = elsewhere;
            r.favorite = favorite;
            return r;
        };
        const SearchResults found {row(u"notes.txt"_s, false, true), row(u"v2.2"_s, true, false), row(u"a.csv"_s, false, false),
            row(u"fav.csv"_s, false, true, true), row(u"b.txt"_s, false, false), row(u"old"_s, true, true)};
        const auto names = [](const SearchResults& rows) {
            QStringList list;
            for (const SearchResult& r : rows)
                list.append(r.name);
            return list;
        };
        SearchResults open = found;
        arrangeFound(open, {}, false);
        QCOMPARE(names(open), (QStringList {u"fav.csv"_s, u"v2.2"_s, u"a.csv"_s, u"b.txt"_s, u"notes.txt"_s, u"old"_s}));

        SearchResults typed = found; // *.txt shown: within each part, folders and .txt before the .csv
        arrangeFound(typed, [](const SearchResult& r) { return r.name.endsWith(u".txt"_s); }, false);
        QCOMPARE(names(typed), (QStringList {u"fav.csv"_s, u"v2.2"_s, u"b.txt"_s, u"a.csv"_s, u"notes.txt"_s, u"old"_s}));

        SearchResults save = found; // where to save: folders first within each part
        arrangeFound(save, {}, true);
        QCOMPARE(names(save), (QStringList {u"fav.csv"_s, u"v2.2"_s, u"a.csv"_s, u"b.txt"_s, u"old"_s, u"notes.txt"_s}));

        SearchResults none; // nothing found: nothing to do
        arrangeFound(none, {}, true);
        QVERIFY(none.isEmpty());
    }

    void quickViewsIsolateSourcesAndRespectPrivacy()
    {
        SuggestionInputs in = sampleInputs();
        // Add 12 distinct recent folders (plus duplicate d:\work\alpha) to verify All cap vs full Recent view.
        in.recent = {u"d:\\work\\alpha"_s};
        for (int i = 1; i <= 12; ++i)
            in.recent.append(u"C:\\Temp\\Recent%1"_s.arg(i));
        in.maxAllRecent = 10;

        const SuggestionSources all;
        const SuggestionList mixed = buildSuggestions(in, all, leafName, QuickView::All);
        // 2 explorer + 1 clipboard + 2 non-dup favorites + 10 capped non-dup recent = 15.
        QCOMPARE(mixed.rows.size(), 15);

        // Favorites quick view lists all favorites (including Beta that Explorer also shows).
        const SuggestionList favOnly = buildSuggestions(in, all, leafName, QuickView::Favorites);
        QCOMPARE(favOnly.rows.size(), 3);
        QCOMPARE(favOnly.rows[0].path, u"D:\\Work\\Beta"_s);
        QCOMPARE(favOnly.rows[0].name, u"Beta Fav"_s);
        QCOMPARE(favOnly.rows[1].path, u"E:\\Archive"_s);
        QCOMPARE(favOnly.rows[2].path, u"E:\\Notes\\todo.md"_s);

        // Recent quick view lists all gathered recent folders (including Alpha that Explorer also shows) without the All cap.
        const SuggestionList recentOnly = buildSuggestions(in, all, leafName, QuickView::Recent);
        QCOMPARE(recentOnly.rows.size(), 13);
        QCOMPARE(recentOnly.rows[0].path, u"d:\\work\\alpha"_s);
        QCOMPARE(recentOnly.rows[12].path, u"C:\\Temp\\Recent12"_s);

        // Privacy: disabling a source in settings blocks its quick view completely.
        const SuggestionSources noRecent {.open = true, .clipboard = true, .favorites = true, .recent = false};
        QVERIFY(!shouldSuggest(noRecent, true, false, QuickView::Recent));
        QVERIFY(buildSuggestions(in, noRecent, leafName, QuickView::Recent).rows.isEmpty());

        // With suggestOnFocus off, explicit Favorites / Recent quick views still open, and toggling back closes.
        QVERIFY(!shouldSuggest(all, false, false, QuickView::All));
        QVERIFY(shouldSuggest(all, false, false, QuickView::Favorites));
        QVERIFY(shouldSuggest(all, false, false, QuickView::Recent));
        QVERIFY(!canAskSuggestions(all, false, false, u""_s, QuickView::Favorites));
    }

    void toggleQuickViewAndPrependRecent()
    {
        QCOMPARE(toggleQuickView(QuickView::All, QuickView::Favorites, true), QuickView::Favorites);
        QCOMPARE(toggleQuickView(QuickView::Favorites, QuickView::Favorites, true), QuickView::All);
        QCOMPARE(toggleQuickView(QuickView::Favorites, QuickView::Recent, true), QuickView::Recent);
        QCOMPARE(toggleQuickView(QuickView::Recent, QuickView::Recent, true), QuickView::All);
        QCOMPARE(toggleQuickView(QuickView::All, QuickView::Recent, false), QuickView::All);
        QCOMPARE(toggleQuickView(QuickView::Favorites, QuickView::All, true), QuickView::All);

        QStringList recent {u"D:\\Old"_s, u"E:\\Work\\Project"_s, u"C:\\"_s};
        prependRecent(recent, u"e:\\work\\project\\"_s, 3);
        QCOMPARE(recent, (QStringList {u"e:\\work\\project"_s, u"D:\\Old"_s, u"C:\\"_s}));

        prependRecent(recent, u"C:\\"_s, 3);
        QCOMPARE(recent, (QStringList {u"C:\\"_s, u"e:\\work\\project"_s, u"D:\\Old"_s}));

        prependRecent(recent, u"F:\\BrandNew\\"_s, 3);
        QCOMPARE(recent, (QStringList {u"F:\\BrandNew"_s, u"C:\\"_s, u"e:\\work\\project"_s}));
        prependRecent(recent, u"E:/Work/Project/"_s, 3);
        QCOMPARE(recent, (QStringList {u"E:\\Work\\Project"_s, u"F:\\BrandNew"_s, u"C:\\"_s}));
    }

    // GitHub #686: beside a dialog that opens files, the files used lately of
    // the type it shows are a part of 最近 of their own, so that they take no
    // room from the folders there, nor in the list of everything.
    void recentFilesApartFromTheFolders()
    {
        QVERIFY(hasExtension(u"C:\\a\\报告.DOCX"_s, {u"docx"_s}));
        QVERIFY(!hasExtension(u"docx"_s, {u"docx"_s}));
        QVERIFY(!hasExtension(u"a.xdocx"_s, {u"docx"_s}));

        SuggestionInputs in;
        in.recent = {u"D:\\Work"_s, u"D:\\Pictures"_s};
        in.recentFiles = {u"D:\\Work\\报告.docx"_s};
        in.recentTag = u"最近"_s;
        for (const QuickView view : {QuickView::Recent, QuickView::All}) {
            const SuggestionList folders = buildSuggestions(in, {}, leafName, view);
            QCOMPARE(folders.rows.size(), 2);
            QVERIFY(folders.rows[0].isDir && folders.rows[1].isDir);
        }

        in.showRecentFiles = true; // the 文件 pill of 最近
        const SuggestionList files = buildSuggestions(in, {}, leafName, QuickView::Recent);
        QCOMPARE(files.rows.size(), 1);
        QVERIFY(!files.rows[0].isDir);
        QCOMPARE(files.rows[0].name, u"报告.docx"_s);
        QVERIFY(files.rows[0].recent);
        QCOMPARE(buildSuggestions(in, {}, leafName, QuickView::All).rows.size(), 2);

        in.foldersOnly = true; // a folder picker takes no file
        const SuggestionList picker = buildSuggestions(in, {}, leafName, QuickView::Recent);
        QCOMPARE(picker.rows.size(), 2);
    }

    // GitHub #552: the bar reads the launcher's keywords.
    void kindKeywordsAndQuickFilters()
    {
        const FileTypes types {
            {u"文档"_s, {u"docx"_s, u"pdf"_s}, u"documents"_s, u"doc"_s, {}},
            {u"图片"_s, {u"jpg"_s, u"png"_s}, u"pictures"_s, u"pic"_s, u"D:\\Photos"_s},
            {u"全部文件"_s, {QString::fromLatin1(kEveryFileExtension)}, u"files"_s, u"file"_s, {}},
        };
        const QuickFilters filters {{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s, u"nobin"_s, {}},
            {u"大文件"_s, u"size:>100mb"_s, u"big"_s, u"largest"_s}};

        // Nothing named: the words as typed, nothing narrowed.
        KindQuery plain = kindQuery(u"  报告 2026 "_s, types, u"folder", filters, false);
        QCOMPARE(plain.words, u"报告 2026"_s);
        QVERIFY(!plain.named() && plain.extensions.isEmpty() && plain.conditions.isEmpty());

        // A kind named before or after the words; a drive is no keyword.
        for (const QString& typed : {u":doc 报告"_s, u"报告 doc:"_s, u"报告 :DOC"_s}) {
            const KindQuery doc = kindQuery(typed, types, u"folder", filters, false);
            QCOMPARE(doc.words, u"报告"_s);
            QCOMPARE(doc.scope, std::optional(Scope::Files));
            QCOMPARE(doc.extensions, (QStringList {u"docx"_s, u"pdf"_s}));
            QVERIFY(doc.typeFolders.isEmpty() && doc.named());
        }
        QVERIFY(!kindQuery(u"C: 报告"_s, types, u"folder", filters, false).named());

        // The folders' keyword; alone, it lists (named) with no words left.
        const KindQuery folders = kindQuery(u":folder"_s, types, u"folder", filters, false);
        QCOMPARE(folders.scope, std::optional(Scope::Folders));
        QVERIFY(folders.words.isEmpty() && folders.named());

        // Kinds joined by a comma: their extensions together; one not bound to a folder: anywhere.
        const KindQuery two = kindQuery(u":doc,pic 年度"_s, types, u"folder", filters, false);
        QCOMPARE(two.extensions, (QStringList {u"docx"_s, u"pdf"_s, u"jpg"_s, u"png"_s}));
        QVERIFY(two.typeFolders.isEmpty());
        const KindQuery bound = kindQuery(u":pic 年度"_s, types, u"folder", filters, false);
        QCOMPARE(bound.typeFolders, (QStringList {u"D:\\Photos"_s}));
        const KindQuery every = kindQuery(u":file,doc 年度"_s, types, u"folder", filters, false);
        QCOMPARE(every.extensions, (QStringList {QString::fromLatin1(kEveryFileExtension)}));

        // Quick filters, any number, beside a kind; their queries every one to fit.
        const KindQuery quick = kindQuery(u":nobin 报告 :doc big:"_s, types, u"folder", filters, false);
        QCOMPARE(quick.words, u"报告"_s);
        QCOMPARE(quick.conditions, (QStringList {u"!$RECYCLE.BIN\\"_s, u"size:>100mb"_s}));
        QCOMPARE(quick.extensions, (QStringList {u"docx"_s, u"pdf"_s}));
        const KindQuery alone = kindQuery(u":big"_s, types, u"folder", filters, false);
        QVERIFY(alone.words.isEmpty() && alone.named() && !alone.scope);

        // A folder picker: a kind of file is taken out of the words, nothing narrowed to files.
        const KindQuery picker = kindQuery(u":doc 项目"_s, types, u"folder", filters, true);
        QCOMPARE(picker.words, u"项目"_s);
        QVERIFY(!picker.scope && picker.extensions.isEmpty());
        QCOMPARE(kindQuery(u":folder 项目"_s, types, u"folder", filters, true).scope, std::optional(Scope::Folders));

        // Unknown keywords stay words.
        QCOMPARE(kindQuery(u":nothing 报告"_s, types, u"folder", filters, false).words, u":nothing 报告"_s);
    }

    // Nothing named as typed: the rows are guesses and the bar says so (they
    // look like hits otherwise: 659208 listed 658499-208.xlsx). Rows that an
    // always-on fuzzy match adds sit among the real ones and are no fallback.
    void rowsFoundByFallbackSayHow()
    {
        SearchResult direct;
        direct.path = u"D:\\合同\\659208.xlsx"_s;
        SearchResult reading = direct;
        reading.approximate = true;
        SearchResult fuzzy = direct;
        fuzzy.approximate = true;
        fuzzy.fuzzy = true;
        SearchResult alwaysOn = direct;
        alwaysOn.fuzzy = true;

        QCOMPARE(approximationOf({}), Approximation::None);
        QCOMPARE(approximationOf({direct}), Approximation::None);
        QCOMPARE(approximationOf({direct, alwaysOn}), Approximation::None);
        QCOMPARE(approximationOf({reading, reading}), Approximation::Reading);
        QCOMPARE(approximationOf({fuzzy, fuzzy}), Approximation::Fuzzy);
        QCOMPARE(approximationOf({direct, reading}), Approximation::Reading); // a favorite listed first does not hide it
        QCOMPARE(approximationOf({reading, fuzzy}), Approximation::Fuzzy);
    }
};

QTEST_GUILESS_MAIN(DialogBarSuggestionsTest)
#include "tst_dialogbarsuggestions.moc"
