// The logic of the winshun.bookmarks plugin (src/bookmarks-plugin/Bookmarks):
// the Bookmarks file format, the folder text, percent-decoding like Python's
// unquote, Unicode lower case, matching, scoring and the rows. Files are
// made in a temporary folder; nothing of the real browsers is read.

#include "Firefox.h"

#include <winsqlite/winsqlite3.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace bm;

namespace {

QString q(const std::string& s)
{
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

QString Q(const char* s)
{
    return QString::fromUtf8(s);
}

std::string url(const char* title, const char* address)
{
    return std::string("{\"type\":\"url\",\"name\":\"") + title + "\",\"url\":\"" + address + "\"}";
}

std::string file(const std::string& bar, const std::string& other = "{\"type\":\"folder\",\"name\":\"Other\",\"children\":[]}")
{
    return "{\"roots\":{\"bookmark_bar\":{\"type\":\"folder\",\"name\":\"Bar\",\"children\":[" + bar + "]},\"other\":" + other
        + ",\"sync_transaction_version\":\"1\"},\"version\":1}";
}

std::vector<Entry> entries(const std::string& content)
{
    return parseFile(content, "Chrome");
}

Entry entry(const std::string& title, const std::string& address, const std::string& folder = "Bar")
{
    return {title, address, folder, "Chrome"};
}

} // namespace

class TstBookmarks : public QObject {
    Q_OBJECT

private slots:
    void nestedFolders()
    {
        const std::string inner = url("Deep", "https://deep.example/");
        const std::string content = file(url("Top", "https://top.example/") + ",{\"type\":\"folder\",\"name\":\"Work\",\"children\":[{\"type\":\"folder\",\"name\":\"Docs\",\"children\":["
                                         + inner + "]}]}",
                                         "{\"type\":\"folder\",\"name\":\"\",\"children\":[" + url("Nameless", "https://n.example/") + "]}");
        const auto found = entries(content);
        QCOMPARE(found.size(), size_t(3));
        QCOMPARE(q(found[0].title), Q("Top"));
        QCOMPARE(q(found[0].folder), Q("Bar")); // the root's own name is in
        QCOMPARE(q(found[1].folder), Q("Bar › Work › Docs"));
        QCOMPARE(q(found[2].folder), Q("")); // a nameless root and nothing above
        QCOMPARE(q(found[1].browser), Q("Chrome"));
    }
    void badFiles()
    {
        QVERIFY(entries("").empty());
        QVERIFY(entries("not json").empty());
        QVERIFY(entries("[1,2]").empty());
        QVERIFY(entries("{\"roots\":5}").empty());
        QVERIFY(entries("{\"roots\":{\"a\":3,\"b\":\"x\"}}").empty());
        // A child that is not an object is skipped, the rest is read.
        const auto found = entries("{\"roots\":{\"a\":{\"type\":\"folder\",\"name\":\"A\",\"children\":[7," + url("T", "https://t.example/") + "]}}}");
        QCOMPARE(found.size(), size_t(1));
    }
    void byteOrderMark()
    {
        const auto found = entries("\xEF\xBB\xBF" + file(url("Top", "https://top.example/")));
        QCOMPARE(found.size(), size_t(1));
    }
    void readFileShared()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("Bookmarks"));
        // Held open for writing, as a running browser does.
        QFile held(path);
        QVERIFY(held.open(QIODevice::WriteOnly));
        held.write(file(url("Top", "https://top.example/")).c_str());
        held.flush();
        const std::string content = readFile(path.toUtf8().toStdString());
        QCOMPARE(entries(content).size(), size_t(1));
        QVERIFY(readFile((dir.filePath(QStringLiteral("missing"))).toUtf8().toStdString()).empty());
    }
    void findsFiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString chrome = dir.filePath(QStringLiteral("Google/Chrome/User Data"));
        const QString edge = dir.filePath(QStringLiteral("Microsoft/Edge/User Data"));
        for (const QString& p : {chrome + u"/Default", chrome + u"/Profile 1", chrome + u"/NoFile", chrome + u"/.hidden", edge + u"/Default"})
            QVERIFY(QDir().mkpath(p));
        for (const QString& p : {chrome + u"/Default/Bookmarks", chrome + u"/Profile 1/Bookmarks", chrome + u"/.hidden/Bookmarks", edge + u"/Default/Bookmarks"}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        QVERIFY(QDir().mkpath(edge + u"/Profile 2/Bookmarks")); // a folder is not a file
        const QString extra = dir.filePath(QStringLiteral("Brave.Bookmarks"));
        QFile f(extra);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.close();

        const std::string base = QDir::toNativeSeparators(dir.path()).toUtf8().toStdString();
        const auto files = bookmarkFiles(base, QDir::toNativeSeparators(extra).toUtf8().toStdString());
        QCOMPARE(files.size(), size_t(4));
        QVERIFY(q(files[0]).endsWith(u"Default\\Bookmarks") && q(files[0]).contains(u"Chrome"));
        QVERIFY(q(files[1]).endsWith(u"Profile 1\\Bookmarks"));
        QVERIFY(q(files[2]).contains(u"Edge"));
        QCOMPARE(q(files[3]), QDir::toNativeSeparators(extra));
        QCOMPARE(bookmarkFiles(base, std::string()).size(), size_t(3));
        QCOMPARE(bookmarkFiles(base, QDir::toNativeSeparators(dir.filePath(QStringLiteral("nope"))).toUtf8().toStdString()).size(), size_t(3));
        QCOMPARE(bookmarkFiles(std::string(), std::string()).size(), size_t(0));

        // A browser switched off in the settings (GitHub #724) is not read,
        // bookmarks or history; a file the user named is read all the same.
        const std::string named = QDir::toNativeSeparators(extra).toUtf8().toStdString();
        const auto noEdge = bookmarkFiles(base, named, {.edge = false});
        QCOMPARE(noEdge.size(), size_t(3));
        QVERIFY(std::ranges::none_of(noEdge, [](const std::string& f) { return q(f).contains(u"Edge"); }));
        const auto noChrome = bookmarkFiles(base, std::string(), {.chrome = false});
        QCOMPARE(noChrome.size(), size_t(1));
        QVERIFY(q(noChrome[0]).contains(u"Edge"));
        QCOMPARE(bookmarkFiles(base, named, {.chrome = false, .edge = false}).size(), size_t(1));
        QFile visits(chrome + u"/Default/History");
        QVERIFY(visits.open(QIODevice::WriteOnly));
        visits.close();
        QCOMPARE(historyFiles(base, std::string()).size(), size_t(1));
        QCOMPARE(historyFiles(base, std::string(), {.chrome = false}).size(), size_t(0));
    }
    // The setting names one browser's Bookmarks file; the account list beside
    // it is read too, or that browser loses its account bookmarks as well.
    void extraFileWithAccountBeside()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString brave = dir.filePath(QStringLiteral("Brave"));
        QVERIFY(QDir().mkpath(brave));
        // The named file, its account list, and a decoy that is not it.
        for (const QString& p : {brave + u"/Bookmarks", brave + u"/AccountBookmarks", brave + u"/NotBookmarks"}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }

        const std::string named = QDir::toNativeSeparators(brave + u"/Bookmarks").toUtf8().toStdString();
        const auto files = bookmarkFiles(std::string(), named);
        QCOMPARE(files.size(), size_t(2));
        QCOMPARE(q(files[0]), QDir::toNativeSeparators(brave + u"/Bookmarks"));
        QCOMPARE(q(files[1]), QDir::toNativeSeparators(brave + u"/AccountBookmarks"));

        // Naming the account file itself must not read it twice, in any case:
        // Windows compares names without case.
        const std::string account = QDir::toNativeSeparators(brave + u"/AccountBookmarks").toUtf8().toStdString();
        QCOMPARE(bookmarkFiles(std::string(), account).size(), size_t(1));
        std::string upper = account;
        for (char& c : upper) {
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        }
        QCOMPARE(bookmarkFiles(std::string(), upper).size(), size_t(1));

        // A bare file name has no directory to look in: nothing is read
        // beside it, and it is not resolved against the working directory.
        QCOMPARE(bookmarkFiles(std::string(), std::string("no-such-bookmarks-file-3f9a")).size(), size_t(0));

        // No account list beside it: just the named file.
        QFile::remove(brave + u"/AccountBookmarks");
        QCOMPARE(bookmarkFiles(std::string(), named).size(), size_t(1));
    }

    // AccountBookmarks — sometimes with no Bookmarks at all.
    void findsAccountBookmarks()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString chrome = dir.filePath(QStringLiteral("Google/Chrome/User Data"));
        const QString edge = dir.filePath(QStringLiteral("Microsoft/Edge/User Data"));
        for (const QString& p : {chrome + u"/Default", chrome + u"/Profile 1", edge + u"/Default"})
            QVERIFY(QDir().mkpath(p));
        // A signed-in profile whose local list is gone: the account's is the only one.
        for (const QString& p : {chrome + u"/Default/AccountBookmarks", chrome + u"/Profile 1/Bookmarks", chrome + u"/Profile 1/AccountBookmarks", edge + u"/Default/AccountBookmarks"}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }

        const std::string base = QDir::toNativeSeparators(dir.path()).toUtf8().toStdString();
        const auto files = bookmarkFiles(base, std::string());
        QCOMPARE(files.size(), size_t(4));
        QVERIFY(q(files[0]).endsWith(u"Default\\AccountBookmarks") && q(files[0]).contains(u"Chrome"));
        QVERIFY(q(files[1]).endsWith(u"Profile 1\\Bookmarks")); // both of a profile, its list first
        QVERIFY(q(files[2]).endsWith(u"Profile 1\\AccountBookmarks"));
        QVERIFY(q(files[3]).contains(u"Edge") && q(files[3]).endsWith(u"AccountBookmarks"));
        QCOMPARE(q(browserOf(files[0], true)), Q("Chrome"));
        QCOMPARE(q(browserOf(files[3], true)), Q("Edge"));
    }
    void browserNames()
    {
        QCOMPARE(q(browserOf("C:\\U\\a\\Local\\Google\\Chrome\\User Data\\Default\\Bookmarks", true)), Q("Chrome"));
        QCOMPARE(q(browserOf("C:\\u\\LOCAL\\MICROSOFT\\EDGE\\user data\\Default\\Bookmarks", true)), Q("Edge"));
        QCOMPARE(q(browserOf("C:\\x\\BraveSoftware\\Brave-Browser\\Bookmarks", true)), Q("Brave"));
        QCOMPARE(q(browserOf("C:\\x\\Vivaldi\\User Data\\Bookmarks", false)), Q("Vivaldi"));
        QCOMPARE(q(browserOf("C:\\x\\Opera Software\\Opera Stable\\Bookmarks", false)), Q("Opera"));
        QCOMPARE(q(browserOf("D:\\mine\\Bookmarks", true)), Q("书签文件"));
        QCOMPARE(q(browserOf("D:\\mine\\Bookmarks", false)), Q("Bookmarks file"));
    }
    void percentDecoding()
    {
        QCOMPARE(q(unquote("https://a.example/dotFiles#%E5%AE%89%E8%A3%85")), Q("https://a.example/dotFiles#安装"));
        QCOMPARE(q(unquote("a+b%20c")), Q("a+b c")); // "+" stays
        QCOMPARE(q(unquote("100%")), Q("100%"));
        QCOMPARE(q(unquote("%zz%4")), Q("%zz%4"));
        QCOMPARE(q(unquote("%41%62")), Q("Ab"));
        QCOMPARE(q(unquote("x%FFy")), Q("x\uFFFDy")); // a byte that is never UTF-8
        QCOMPARE(q(unquote("x%E5%AEy")), Q("x\uFFFDy")); // one cut sequence, one U+FFFD
        QCOMPARE(q(unquote("%E5%E5%AE%89")), Q("\uFFFD安"));
        QCOMPARE(q(unquote("%C0%AF")), Q("\uFFFD\uFFFD")); // overlong
        QCOMPARE(q(unquote("%ED%A0%80")), Q("\uFFFD\uFFFD\uFFFD")); // a surrogate
        QCOMPARE(q(unquote("%F0%9F%98%80")), Q("😀"));
        QCOMPARE(q(unquote("安%E5%AE%89")), Q("安安"));
    }
    void lowerCase()
    {
        QCOMPARE(q(lower("ÄÖÜ ABC")), Q("äöü abc"));
        QCOMPARE(q(lower("ПРИВЕТ Мир")), Q("привет мир"));
        QCOMPARE(q(lower("安装 Ω")), Q("安装 ω"));
        QCOMPARE(q(lower("")), Q(""));
    }
    void splitWords()
    {
        const auto w = words("  Foo\tBAR\u3000Äö  baz\n");
        QCOMPARE(w.size(), size_t(4));
        QCOMPARE(q(w[0]), Q("foo"));
        QCOMPARE(q(w[1]), Q("bar"));
        QCOMPARE(q(w[2]), Q("äö"));
        QCOMPARE(q(w[3]), Q("baz"));
        QVERIFY(words("").empty());
        QVERIFY(words(" \u3000\t").empty());
    }
    void matchesEveryWord()
    {
        const std::vector<Entry> all {entry("Qt docs", "https://doc.qt.io/", "Bar › Dev"), entry("Cats", "https://cats.example/qt"), entry("Dogs", "https://dogs.example/")};
        const auto rows = search(all, "QT", true);
        QCOMPARE(rows.size(), size_t(2));
        QCOMPARE(q(rows[0].title), Q("Qt docs"));
        QCOMPARE(q(rows[1].title), Q("Cats"));
        QCOMPARE(search(all, "qt dev", true).size(), size_t(1)); // the folder counts
        QCOMPARE(search(all, "dogs cats", true).front().id, std::string("none")); // every word must be there
    }
    void scores()
    {
        const std::vector<Entry> all {entry("Other", "https://x.example/ab"), entry("Alpha Beta", "https://y.example/"), entry("Alpha", "https://z.example/beta")};
        const auto rows = search(all, "alpha beta", true);
        QCOMPARE(rows.size(), size_t(2));
        // Both words in the title: 80, ahead; the address-only match: 60. Stable otherwise.
        QCOMPARE(q(rows[0].title), Q("Alpha Beta"));
        QCOMPARE(rows[0].score, 80);
        QCOMPARE(q(rows[1].title), Q("Alpha"));
        QCOMPARE(rows[1].score, 60);
        // The ids follow the order found, not the order shown.
        QCOMPARE(rows[0].id, std::string("bm-0"));
        QCOMPARE(rows[1].id, std::string("bm-1"));
        QCOMPARE(search({entry("Zed", "https://q.example/")}, "", true).front().score, 80);
    }
    void unicodeMatching()
    {
        const std::vector<Entry> all {entry("ÄPFEL und Öl", "https://a.example/"), entry("Привет МИР", "https://b.example/"), entry("x", "https://c.example/%E5%AE%89%E8%A3%85")};
        QCOMPARE(search(all, "äpfel öl", true).size(), size_t(1));
        QCOMPARE(search(all, "ÄPFEL", true).front().score, 80);
        QCOMPARE(q(search(all, "мир", false).front().title), Q("Привет МИР"));
        const auto decoded = search(all, "安装", true); // matched decoded, opened as it is
        QCOMPARE(decoded.size(), size_t(1));
        QCOMPARE(decoded.front().score, 60);
        QCOMPARE(q(decoded.front().open["url"].toString()), Q("https://c.example/%E5%AE%89%E8%A3%85"));
        QCOMPARE(q(decoded.front().subtitle), Q("Chrome · Bar · https://c.example/安装"));
        QCOMPARE(q(decoded.front().match), Q("x https://c.example/安装"));
    }
    void rowFields()
    {
        const auto rows = search({entry("Site", "https://site.example/a%20b", "Bar › Dev"), entry("", "ftp://files.example/%E5%AE%89"), entry("Page", "HTTP://UPPER.example/", "")}, "", true);
        QCOMPARE(rows.size(), size_t(3));
        QCOMPARE(q(rows[0].subtitle), Q("Chrome · Bar › Dev · https://site.example/a b"));
        QCOMPARE(q(rows[0].icon), Q("site:https://site.example/a%20b"));
        QCOMPARE(q(rows[0].copy), Q("https://site.example/a%20b"));
        QCOMPARE(q(rows[0].match), Q("Site https://site.example/a b"));
        QCOMPARE(q(rows[1].title), Q("ftp://files.example/安")); // no title: the shown address
        QCOMPARE(q(rows[1].icon), Q("glyph:U+E734"));
        QCOMPARE(q(rows[2].icon), Q("site:HTTP://UPPER.example/"));
        QCOMPARE(q(rows[2].subtitle), Q("Chrome · HTTP://UPPER.example/")); // an empty folder is left out
        QVERIFY(rows[0].valid);
    }
    void duplicates()
    {
        const auto rows = search({entry("One", "https://d.example/A"), entry("Two", "https://D.example/a", "Other"), entry("Three", "https://d.example/b")}, "", true);
        QCOMPARE(rows.size(), size_t(2));
        QCOMPARE(q(rows[0].title), Q("One"));
        QCOMPARE(q(rows[1].title), Q("Three"));
    }
    void capAtFifty()
    {
        std::vector<Entry> many;
        for (int i = 0; i < 200; ++i)
            many.push_back(entry("Mark " + std::to_string(i), "https://m.example/" + std::to_string(i)));
        const auto rows = search(many, "", true);
        QCOMPARE(rows.size(), size_t(50));
        QCOMPARE(q(rows[49].title), Q("Mark 49"));
        QCOMPARE(rows[49].id, std::string("bm-49"));
        // A more selective query can still reach the very last entry.
        many.push_back(entry("Mark Z", "https://z.example/", "Bar"));
        QCOMPARE(search(many, "z.example", true).size(), size_t(1));
        QCOMPARE(search(many, "mark", true).size(), size_t(50));
    }
    void nothingFound()
    {
        const auto none = search({}, "abc", true);
        QCOMPARE(none.size(), size_t(1));
        QCOMPARE(none[0].id, std::string("none"));
        QVERIFY(!none[0].valid);
        QCOMPARE(q(none[0].title), Q("没有找到书签文件"));
        QCOMPARE(q(none[0].subtitle), Q("设置里打开着的 Chrome、Edge、Firefox 会自动读；其他浏览器的在设置里指定"));
        QCOMPARE(q(search({}, "", false)[0].title), Q("No bookmarks file found"));
        QCOMPARE(q(search({}, "", false)[0].subtitle), Q("Chrome, Edge and Firefox are read when switched on in the settings; name another browser's file there"));

        const auto miss = search({entry("A", "https://a.example/")}, "zzz", true);
        QCOMPARE(miss.size(), size_t(1));
        QVERIFY(!miss[0].valid);
        QCOMPARE(q(miss[0].title), Q("没有匹配的书签"));
        QCOMPARE(q(miss[0].subtitle), Q("zzz"));
        QCOMPARE(q(search({entry("A", "https://a.example/")}, "zzz", false)[0].title), Q("No matching bookmark"));
        QCOMPARE(q(miss[0].icon), Q("glyph:U+E734"));
    }
    void pinyinMatching()
    {
        const std::vector<Entry> all {entry("西安交通大学", "https://xjtu.example/"), entry("在线视频", "https://video.example/"),
                                      entry("Plain English", "https://english.example/")};
        // Initials, whole syllables and mixes all find it ...
        QCOMPARE(search(all, "xjtu", true).size(), size_t(1));
        QCOMPARE(q(search(all, "xian", true).front().title), Q("西安交通大学"));
        QCOMPARE(q(search(all, "xajt", true).front().title), Q("西安交通大学"));
        // ... and a title that says the word outranks one that only spells it:
        // 西安 literally reads "xian", 在线 is zai**xian**.
        const auto rows = search(all, "xian", true);
        QCOMPARE(rows.size(), size_t(2));
        QCOMPARE(q(rows[0].title), Q("西安交通大学"));
        QCOMPARE(rows[0].score, 76); // pinyin, and it starts the title
        QCOMPARE(q(rows[1].title), Q("在线视频"));
        QCOMPARE(rows[1].score, 70); // pinyin in the middle of the title
        // Chinese typed as Chinese still matches literally and ranks first.
        QCOMPARE(search(all, "西安", true).front().score, 80);
        // English stays literal: "plain" is not the pinyin of anything.
        QCOMPARE(search(all, "plain", true).size(), size_t(1));
        // One letter is a literal search, so it does not turn into pinyin: "x"
        // appears in every address here, and it never reads 西.
        QCOMPARE(search(all, "x", true).size(), size_t(3));
        // Pinyin only applies to text that has Chinese in it. "xian" is in the
        // title, so it matches literally; "xa" only would as pinyin, which an
        // ASCII name does not get. (The address must not contain "xa" itself.)
        const std::vector<Entry> ascii {entry("xian", "https://q.test/")};
        QCOMPARE(search(ascii, "xian", true).size(), size_t(1));
        QCOMPARE(search(ascii, "xa", true).front().id, std::string("none"));
    }
    // Pinyin is read from the title and from the folders, never from the
    // address: a folder the user made is a name they chose (网安 answers "wa"),
    // while an address is ASCII nearly always and was never named.
    void pinyinIsReadFromTheTitleAndTheFolders()
    {
        const std::vector<Entry> all {
            entry("Hack The Box", "https://hackthebox.example/", "书签栏 › 网安"),
            entry("CTF Wiki", "https://wiki.example/", "书签栏 › 网安"),
            entry("知乎", "https://zhihu.example/", "书签栏"),
        };
        // A folder the user named is pinyin-searchable: 网安 is wang/an.
        QCOMPARE(search(all, "wa", true).size(), size_t(2));
        QCOMPARE(search(all, "wangan", true).size(), size_t(2));
        QCOMPARE(search(all, "书签栏", true).size(), size_t(3)); // literally, too
        // The title is read as pinyin as before: 知乎 is zhi/hu.
        QCOMPARE(q(search(all, "zh", true).front().title), Q("知乎"));
        // The address is not: "hackthebox" matches literally, and no pinyin is
        // tried on it, so a spelling that only the address could answer misses.
        QCOMPARE(q(search(all, "hackthebox", true).front().title), Q("Hack The Box"));
        // A miss still comes back as one row, the "no bookmark" message, so it
        // is the row that has to be checked, not the size.
        QVERIFY(!search(all, "htb", true).front().valid); // no ASCII initials
        // A term may not span the title and the folder: the newline stops it.
        QVERIFY(!search(all, "box书", true).front().valid);
    }
    void syllableMarksInMixedNames()
    {
        const auto rows = search({entry("Xian", "https://a.test/", "旅行"), entry("西安", "https://b.test/"),
                                  entry("Xian", "https://c.test/", "Travel")}, "xi'an", true);
        QCOMPARE(rows.size(), size_t(2));
        QCOMPARE(rows[0].id, std::string("bm-1"));
        QCOMPARE(rows[0].score, 76);
        QCOMPARE(rows[1].id, std::string("bm-0"));
        QCOMPARE(rows[1].score, 60);
    }
    // The browser's own two folders are not read as pinyin. Every profile has
    // them, under the same name, so they say nothing about what is inside --
    // and 书签栏 spells "sql" (shu-qian-lan) while 其他书签 starts "qt"
    // (qi-ta), so reading them matched the whole bar for unrelated queries.
    void theBrowsersOwnFoldersAreNotSpelled()
    {
        const std::vector<Entry> all {
            entry("Hack The Box", "https://hackthebox.example/", "书签栏"),
            entry("CTF Wiki", "https://wiki.example/", "书签栏"),
            entry("网易云音乐", "https://music.example/", "其他书签"),
        };
        // The complaint this fixes: "sql" is 书签栏's initials and "qt" is
        // 其他书签's, and neither says anything about the bookmarks below.
        QVERIFY(!search(all, "sql", true).front().valid);
        QVERIFY(!search(all, "qt", true).front().valid);
        QVERIFY(!search(all, "sqt", true).front().valid);
        // Typing the name still finds them literally: the literal search reads
        // the whole folder text, built-in names included.
        QCOMPARE(search(all, "书签栏", true).size(), size_t(2));
        QCOMPARE(search(all, "其他书签", true).size(), size_t(1));
        // A folder the user named inside the bar is still spelled: 工具 is
        // gong/ju, and the built-in parent above it stays out of the way.
        const std::vector<Entry> inner {entry("知乎", "https://zhihu.example/", "书签栏 › 工具")};
        QCOMPARE(search(inner, "gj", true).size(), size_t(1));
        QCOMPARE(search(inner, "gongju", true).size(), size_t(1));
        // The English names count too: the file stores whichever language the
        // browser runs in.
        const std::vector<Entry> english {entry("Hack The Box", "https://h.example/", "Bookmarks bar")};
        QVERIFY(!search(english, "bb", true).front().valid);
        QCOMPARE(search(english, "Bookmarks bar", true).size(), size_t(1));
        // A built-in name only stops being spelled where it is a whole folder:
        // a folder the user named 书签栏备份 is their own name and is read.
        const std::vector<Entry> own {entry("X", "https://x.example/", "书签栏备份")};
        QCOMPARE(search(own, "sqlbf", true).size(), size_t(1));
    }
    // The rows are capped at 50, and the cap has to come after the ranking:
    // more bookmarks match than fit, and the one that says the word may be the
    // last of them in file order.
    void theBestFiftyOutliveTheFileOrder()
    {
        std::vector<Entry> many;
        for (int i = 1; i <= 60; ++i) // "xian" as pinyin inside the title: zai-xian
            many.push_back(entry("在线工具" + std::to_string(i), "https://z" + std::to_string(i) + ".example/"));
        many.push_back(entry("西安交通大学", "https://xjtu.example/")); // 61st: the one that counts
        const auto rows = search(many, "xian", true);
        QCOMPARE(rows.size(), size_t(50));
        // Ranking over the whole list puts it first; cutting to the first 50
        // in file order would have left it out entirely.
        QCOMPARE(q(rows.front().title), Q("西安交通大学"));
        QCOMPARE(rows.front().score, 76);
        QCOMPARE(rows.front().id, std::string("bm-60")); // id counts even the hits beyond the cap
        QCOMPARE(q(rows[1].title), Q("在线工具1")); // stable: file order within a score
        QCOMPARE(rows[1].score, 70);
    }

    // The browsing history (GitHub #160). The databases are made here with
    // the same SQLite that reads them; nothing of a real browser is opened.
    void historyRead()
    {
        QTemporaryDir dir;
        const std::string path = QDir::toNativeSeparators(dir.filePath(Q("历史 #1%/History"))).toStdString();
        QVERIFY(QDir().mkpath(dir.filePath(Q("历史 #1%"))));
        sqlite3* db = historyDb(path, {{"https://a.example/", "Alpha", 300, 0}, {"https://b.example/", "Beta", 500, 0},
                                          {"https://hidden.example/", "Hidden", 900, 1}, {"https://never.example/", "Never", 0, 0},
                                          {"https://c.example/", "", 400, 0}});
        QVERIFY(db);
        // The browser's own lock on it, held while it runs: read all the same.
        QCOMPARE(sqlite3_exec(db, "PRAGMA locking_mode=EXCLUSIVE; BEGIN EXCLUSIVE", nullptr, nullptr, nullptr), SQLITE_OK);
        const std::vector<Visit> visits = readHistory(path, "Chrome");
        QCOMPARE(visits.size(), size_t(3)); // not the hidden one, not the one never opened
        QCOMPARE(q(visits[0].title), Q("Beta")); // the last opened first
        QCOMPARE(visits[0].lastVisit, 500ll);
        QCOMPARE(q(visits[0].browser), Q("Chrome"));
        QCOMPARE(q(visits[1].url), Q("https://c.example/"));
        QCOMPARE(q(visits[2].title), Q("Alpha"));
        QCOMPARE(readHistory(path, "Chrome", 2).size(), size_t(2));
        sqlite3_close(db);
        // Not a database, a database of something else, no file: nothing, and no file made.
        const QString text = dir.filePath(Q("Bookmarks"));
        QFile plain(text);
        QVERIFY(plain.open(QIODevice::WriteOnly) && plain.write("{\"roots\":{}}") > 0);
        plain.close();
        QVERIFY(readHistory(QDir::toNativeSeparators(text).toStdString(), "Chrome").empty());
        const std::string other = QDir::toNativeSeparators(dir.filePath(Q("Other"))).toStdString();
        sqlite3* odd = nullptr;
        QCOMPARE(sqlite3_open(other.c_str(), &odd), SQLITE_OK);
        QCOMPARE(sqlite3_exec(odd, "CREATE TABLE notes (x)", nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_close(odd);
        QVERIFY(readHistory(other, "Chrome").empty());
        const QString missing = dir.filePath(Q("Missing"));
        QVERIFY(readHistory(QDir::toNativeSeparators(missing).toStdString(), "Chrome").empty());
        QVERIFY(!QFile::exists(missing));

    }
    void historyFilesFound()
    {
        QTemporaryDir dir;
        const QString local = dir.path();
        for (const char* file : {"Google/Chrome/User Data/Default/History", "Google/Chrome/User Data/Profile 1/History",
                 "Microsoft/Edge/User Data/Default/History", "Brave/User Data/Default/History", "Brave/User Data/Default/Bookmarks"}) {
            const QString path = local + QLatin1Char('/') + QLatin1String(file);
            QVERIFY(QDir().mkpath(QFileInfo(path).path()));
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        QVERIFY(QDir().mkpath(local + Q("/Google/Chrome/User Data/Guest Profile"))); // a profile with none
        const std::string root = QDir::toNativeSeparators(local).toStdString();
        QCOMPARE(historyFiles(root, {}).size(), size_t(3));
        // Another browser, named by its Bookmarks file: the History beside it.
        const std::string brave = QDir::toNativeSeparators(local + Q("/Brave/User Data/Default/Bookmarks")).toStdString();
        const std::vector<std::string> files = historyFiles(root, brave);
        QCOMPARE(files.size(), size_t(4));
        QVERIFY(q(files.back()).endsWith(Q("Default\\History")));
        QCOMPARE(q(browserOf(files.back(), true)), Q("Brave"));
        QCOMPARE(historyFiles({}, "Bookmarks").size(), size_t(0)); // a bare name: nothing beside it
    }
    void historySearch()
    {
        const long long now = localMicros(2026, 11, 14, 12, 0);
        const long long minute = 60ll * 1'000'000;
        const std::vector<Visit> visits {
            {"在线工具", "https://tools.example/", "Chrome", now - 3 * minute},
            {"西安交通大学", "https://xjtu.example/", "Edge", localMicros(2026, 11, 13, 9, 30)},
            {"Release notes", "https://github.example/xian/releases", "Chrome", localMicros(2026, 3, 4, 18, 40)},
            {"", "https://files.example/%E5%AE%89%E8%A3%85", "Chrome", localMicros(2025, 3, 4, 8, 0)},
            {"西安交通大学 again", "https://XJTU.example/", "Chrome", now - minute}, // the same address, opened later elsewhere
        };
        // Nothing typed: the pages last opened, each address once.
        auto rows = searchHistory(visits, "", true, now);
        QCOMPARE(rows.size(), size_t(4));
        QCOMPARE(q(rows[0].title), Q("西安交通大学 again"));
        QCOMPARE(q(rows[0].subtitle), Q("Chrome · 今天 11:59 · https://XJTU.example/"));
        QCOMPARE(q(rows[1].subtitle), Q("Chrome · 今天 11:57 · https://tools.example/"));
        QCOMPARE(q(rows[2].subtitle), Q("Chrome · 03-04 18:40 · https://github.example/xian/releases"));
        QCOMPARE(q(rows[3].title), Q("https://files.example/安装")); // no title: the address as read
        QCOMPARE(q(rows[3].subtitle), Q("Chrome · 2025-03-04 · https://files.example/安装"));
        QCOMPARE(q(rows[3].open["url"].toString()), Q("https://files.example/%E5%AE%89%E8%A3%85"));
        QCOMPARE(q(rows[0].icon), Q("site:https://XJTU.example/"));
        QCOMPARE(q(rows[0].copy), Q("https://XJTU.example/"));
        QCOMPARE(rows[0].id, std::string("bh-0"));
        QVERIFY(rows[0].valid);
        // Yesterday, and in English.
        const std::vector<Visit> one {visits[1]};
        QCOMPARE(q(searchHistory(one, "", true, now).front().subtitle), Q("Edge · 昨天 09:30 · https://xjtu.example/"));
        QCOMPARE(q(searchHistory(one, "", false, now).front().subtitle), Q("Edge · Yesterday 09:30 · https://xjtu.example/"));
        QCOMPARE(q(searchHistory({visits[0]}, "", false, now).front().subtitle), Q("Chrome · Today 11:57 · https://tools.example/"));
        // Words: said in the title, spelled in it (pinyin), in the address only; all of them or none.
        rows = searchHistory(visits, "xian", true, now);
        QCOMPARE(rows.size(), size_t(3));
        QCOMPARE(q(rows[0].title), Q("西安交通大学 again")); // spelled, the later of the two spelled
        QCOMPARE(rows[0].score, 74);
        QCOMPARE(q(rows[1].title), Q("在线工具"));
        QCOMPARE(q(rows[2].title), Q("Release notes")); // in its address
        QCOMPARE(rows[2].score, 62);
        QCOMPARE(searchHistory(visits, "交通", true, now).front().score, 80);
        QCOMPARE(searchHistory(visits, "安装", true, now).size(), size_t(1)); // the address as read
        QCOMPARE(searchHistory(visits, "RELEASE github", true, now).size(), size_t(1));
        // None: why.
        rows = searchHistory(visits, "nothing-like-it", true, now);
        QCOMPARE(rows.size(), size_t(1));
        QVERIFY(!rows[0].valid);
        QCOMPARE(q(rows[0].title), Q("没有匹配的浏览历史"));
        QCOMPARE(q(searchHistory({}, "", true, now, false).front().title), Q("没有找到浏览历史"));
        QCOMPARE(q(searchHistory({}, "", false, now, false).front().title), Q("No browsing history found"));
        QVERIFY(!historyOff(true).front().valid);
        QVERIFY(q(historyOff(true).front().subtitle).contains(Q("搜索浏览历史")));
    }
    void historyBestFifty()
    {
        const long long now = localMicros(2026, 11, 14, 12, 0);
        std::vector<Visit> many;
        for (int i = 0; i < 200; ++i)
            many.push_back({"Page " + std::to_string(i), "https://p.example/" + std::to_string(i), "Chrome", now - i * 1'000'000ll});
        many.push_back({"docs", "https://d.example/page", "Chrome", now - 500 * 1'000'000ll}); // the oldest, by its address
        many.push_back({"The page itself", "https://t.example/", "Chrome", now - 900 * 1'000'000ll}); // older still, by its title
        QCOMPARE(searchHistory(many, "", true, now).size(), size_t(50));
        QCOMPARE(q(searchHistory(many, "", true, now)[49].title), Q("Page 49"));
        const auto rows = searchHistory(many, "page", true, now);
        QCOMPARE(rows.size(), size_t(50));
        QCOMPARE(q(rows[0].title), Q("Page 0")); // said in the title, the last opened first
        QVERIFY(std::ranges::all_of(rows, [](const winshun::Item& row) { return row.score == 80; }));
        QVERIFY(std::ranges::any_of(searchHistory(many, "itself", true, now), [](const winshun::Item& row) { return row.title == "The page itself"; }));
    }

    void historyLateTitleAndDuplicate()
    {
        const auto now = localMicros(2026, 11, 14, 12, 0);
        std::vector<Visit> visits {{"Guide", "https://other.test/", "Edge", now - 1000},
                                   {"Guide", "https://GUIDE.test/55", "Edge", now - 500}};
        for (int i = 0; i < 60; ++i)
            visits.push_back({"Docs", "https://guide.test/" + std::to_string(i), "Chrome", now - i});
        const auto rows = searchHistory(visits, "guide", true, now);
        QCOMPARE(rows.size(), size_t(50));
        // The more recent match claims its URL even beyond the first 50.
        QCOMPARE(rows[0].id, std::string("bh-60"));
        QCOMPARE(rows[0].copy, std::string("https://other.test/"));
        QCOMPARE(rows[1].id, std::string("bh-0"));
        QCOMPARE(rows[49].id, std::string("bh-48"));
    }

    // Firefox's places.sqlite: bookmarks with their folders, Firefox's own
    // top folders named, tags and place: searches left out; the history with
    // its times moved to Chromium's count. Made here with the schema's
    // columns that are read.
    void firefoxPlaces()
    {
        QTemporaryDir dir;
        const QString folder = dir.filePath(Q("Mozilla/Firefox/Profiles/ab12.default-release"));
        QVERIFY(QDir().mkpath(folder));
        const std::string path = QDir::toNativeSeparators(folder + Q("/places.sqlite")).toStdString();
        sqlite3* db = nullptr;
        QCOMPARE(sqlite3_open(path.c_str(), &db), SQLITE_OK);
        const char* sql =
            "CREATE TABLE moz_places (id INTEGER PRIMARY KEY, url TEXT, title TEXT, hidden INTEGER DEFAULT 0, last_visit_date INTEGER);"
            "CREATE TABLE moz_bookmarks (id INTEGER PRIMARY KEY, type INTEGER, fk INTEGER, parent INTEGER, position INTEGER, title TEXT, guid TEXT);"
            "INSERT INTO moz_places VALUES (1, 'https://a.example/', 'A page', 0, 1700000000000000),"
            " (2, 'https://b.example/%E5%AE%89', 'B page', 0, 1600000000000000), (3, 'place:sort=8', 'Recent', 0, 0),"
            " (4, 'https://hidden.example/', 'Hidden', 1, 1800000000000000), (5, 'https://tagged.example/', 'Tagged', 0, NULL);"
            "INSERT INTO moz_bookmarks VALUES (1, 2, NULL, 0, 0, '', 'root________'),"
            " (2, 2, NULL, 1, 0, 'menu', 'menu________'), (3, 2, NULL, 1, 1, 'toolbar', 'toolbar_____'),"
            " (4, 2, NULL, 1, 2, 'tags', 'tags________'), (5, 2, NULL, 1, 3, 'unfiled', 'unfiled_____'),"
            " (6, 2, NULL, 3, 0, '工作', 'f1'), (7, 1, 1, 6, 0, '甲', 'b1'), (8, 1, 2, 3, 1, '', 'b2'),"
            " (9, 1, 3, 2, 0, 'Recent', 'b3'), (10, 2, NULL, 4, 0, 'mytag', 't1'), (11, 1, 5, 10, 0, NULL, 't2'),"
            " (12, 1, 5, 5, 0, 'Tagged one', 'b4'), (13, 3, NULL, 3, 2, '', 's1');";
        QCOMPARE(sqlite3_exec(db, sql, nullptr, nullptr, nullptr), SQLITE_OK);
        // Firefox keeps it locked while it runs: read all the same.
        QCOMPARE(sqlite3_exec(db, "PRAGMA locking_mode=EXCLUSIVE; BEGIN EXCLUSIVE", nullptr, nullptr, nullptr), SQLITE_OK);

        QVERIFY(isPlaces(path));
        QVERIFY(isPlaces("PLACES.SQLITE"));
        QVERIFY(!isPlaces("C:\\x\\Bookmarks"));
        QCOMPARE(q(browserOf(path, true)), Q("Firefox"));
        const std::vector<Entry> marks = readPlaces(path, "Firefox", true);
        QCOMPARE(marks.size(), size_t(3)); // not the place: search, not the tag
        // In the browser's order: down the toolbar (its folder first), then the other bookmarks.
        QCOMPARE(q(marks[0].title), Q("甲"));
        QCOMPARE(q(marks[0].folder), Q("书签工具栏 › 工作"));
        QCOMPARE(q(marks[0].url), Q("https://a.example/"));
        QCOMPARE(q(marks[1].title), Q("B page")); // no title of its own: the page's
        QCOMPARE(q(marks[1].folder), Q("书签工具栏"));
        QCOMPARE(q(marks[2].title), Q("Tagged one"));
        QCOMPARE(q(marks[2].folder), Q("其他书签"));
        QCOMPARE(q(readPlaces(path, "Firefox", false)[0].folder), Q("Bookmarks Toolbar › 工作"));

        const std::vector<Visit> visits = readPlacesHistory(path, "Firefox");
        QCOMPARE(visits.size(), size_t(2)); // not hidden, not never visited, not place:
        QCOMPARE(q(visits[0].title), Q("A page"));
        QCOMPARE(visits[0].lastVisit, 1700000000000000ll + 11644473600ll * 1000000);
        sqlite3_close(db);

        // Found under the profiles folder; not a places database: nothing.
        const std::vector<std::string> found = placesFiles(QDir::toNativeSeparators(dir.path()).toStdString(), {});
        QCOMPARE(found.size(), size_t(1));
        QVERIFY(q(found[0]).endsWith(Q("ab12.default-release\\places.sqlite")));
        QVERIFY(placesFiles({}, {}).empty());
        const QString text = dir.filePath(Q("places.sqlite"));
        QFile plain(text);
        QVERIFY(plain.open(QIODevice::WriteOnly) && plain.write("not a database") > 0);
        plain.close();
        QVERIFY(readPlaces(QDir::toNativeSeparators(text).toStdString(), "Firefox", true).empty());
        QVERIFY(readPlacesHistory(QDir::toNativeSeparators(text).toStdString(), "Firefox").empty());
        // Typing the pinyin of a folder the user made finds it; the toolbar's name does not.
        QCOMPARE(search(marks, "gz", true).size(), size_t(1));
        QCOMPARE(q(search(marks, "gz", true)[0].title), Q("甲"));
    }

private:
    struct Row {
        const char* url;
        const char* title;
        long long lastVisit;
        int hidden;
    };
    // A History database with the browsers' own table, left open as a browser leaves it.
    static sqlite3* historyDb(const std::string& path, std::initializer_list<Row> rows)
    {
        sqlite3* db = nullptr;
        if (sqlite3_open(path.c_str(), &db) != SQLITE_OK
            || sqlite3_exec(db,
                   "CREATE TABLE urls(id INTEGER PRIMARY KEY AUTOINCREMENT, url LONGVARCHAR, title LONGVARCHAR, "
                   "visit_count INTEGER DEFAULT 0 NOT NULL, typed_count INTEGER DEFAULT 0 NOT NULL, "
                   "last_visit_time INTEGER NOT NULL, hidden INTEGER DEFAULT 0 NOT NULL)",
                   nullptr, nullptr, nullptr)
                != SQLITE_OK) {
            sqlite3_close(db);
            return nullptr;
        }
        sqlite3_stmt* insert = nullptr;
        sqlite3_prepare_v2(db, "INSERT INTO urls(url, title, last_visit_time, hidden) VALUES (?, ?, ?, ?)", -1, &insert, nullptr);
        for (const Row& row : rows) {
            sqlite3_bind_text(insert, 1, row.url, -1, SQLITE_STATIC);
            sqlite3_bind_text(insert, 2, row.title, -1, SQLITE_STATIC);
            sqlite3_bind_int64(insert, 3, row.lastVisit);
            sqlite3_bind_int(insert, 4, row.hidden);
            sqlite3_step(insert);
            sqlite3_reset(insert);
        }
        sqlite3_finalize(insert);
        return db;
    }
    // A local date and time as the history counts it.
    static long long localMicros(int year, int month, int day, int hour, int minute)
    {
        SYSTEMTIME local {};
        local.wYear = static_cast<WORD>(year);
        local.wMonth = static_cast<WORD>(month);
        local.wDay = static_cast<WORD>(day);
        local.wHour = static_cast<WORD>(hour);
        local.wMinute = static_cast<WORD>(minute);
        SYSTEMTIME utc;
        FILETIME ft;
        ::TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc);
        ::SystemTimeToFileTime(&utc, &ft);
        ULARGE_INTEGER ticks;
        ticks.LowPart = ft.dwLowDateTime;
        ticks.HighPart = ft.dwHighDateTime;
        return static_cast<long long>(ticks.QuadPart / 10);
    }

};

QTEST_APPLESS_MAIN(TstBookmarks)
#include "tst_bookmarks.moc"
