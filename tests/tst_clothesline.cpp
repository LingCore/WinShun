#include "Clothesline.h"
#include "FileHold.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace ws::capture;

namespace {

constexpr qint64 kNoon = 1796558400000; // 2026-12-06 12:00:00 UTC

// A picture's files as the plugin writes them: the picture, its thumbnail, its project.
line::Item hang(line::Store& store, QSize size, qint64 ms, bool project = false)
{
    line::Item item = store.reserve(size, project, ms);
    QImage picture(size, QImage::Format_ARGB32_Premultiplied);
    picture.fill(Qt::darkCyan);
    if (!picture.save(item.file, "PNG") || !line::thumbnail(picture).save(item.thumb, "PNG"))
        return {};
    if (project) {
        QFile out(item.project);
        if (!out.open(QIODevice::WriteOnly) || out.write("project") != 7)
            return {};
    }
    store.add(item);
    return item;
}

QList<quint64> ids(const QList<line::Item>& items)
{
    QList<quint64> result;
    for (const line::Item& item : items)
        result.append(item.id);
    return result;
}

} // namespace

class ClotheslineTest : public QObject {
    Q_OBJECT

private slots:
    // ---- the geometry ----

    // Called from a side the row hangs there, inside the margins; many cards
    // take the room there is and hang as they do about the middle.
    void theRowHangsWhereItWasCalledFrom()
    {
        const double width = 1707;
        const double lowest = line::kSideMargin + line::kThumbWidth / 2.0 + line::kInset;
        QCOMPARE(line::centres(3, width).at(1), width / 2);
        QCOMPARE(line::centres(3, width, 900).at(1), 900.0);
        QCOMPARE(line::centres(3, width, width).last(), width - lowest);
        QCOMPARE(line::centres(3, width, 0).first(), lowest);
        QCOMPARE(line::centres(1, width, width), QList<double> {width - lowest});
        QCOMPARE(line::centres(20, width, 0), line::centres(20, width));
        QCOMPARE(line::centres(2, 100, 0), line::centres(2, 100)); // no room for one
    }

    // ---- off the middle of the edge: the hanger ----

    void hangerComesDownOnlyWhenGoneTo_data()
    {
        QTest::addColumn<int>("x"); // where the pointer rested, on a monitor right of another
        QTest::addColumn<double>("scale");
        for (const double scale : {1.0, 1.5}) {
            QTest::addRow("right corner %g", scale) << 4479 << scale;
            QTest::addRow("left corner %g", scale) << 1920 << scale;
            QTest::addRow("a tab %g", scale) << 2300 << scale;
        }
    }
    void hangerComesDownOnlyWhenGoneTo()
    {
        QFETCH(int, x);
        QFETCH(double, scale);
        using Watch = line::HangerWatch;
        const QRect monitor(1920, 0, 2560, 1440);
        const QPoint from(x, 0);
        QVERIFY(line::edgeBand(monitor, scale, false).contains(from));
        QVERIFY(!line::restBand(monitor, scale, false).contains(from));
        const QRect hanger = line::hangerRect(from, monitor, scale);
        QVERIFY(monitor.contains(hanger));
        QVERIFY(hanger.top() >= 40 * scale); // clear of a title bar
        const QPoint below(x, hanger.center().y()); // straight down from there
        Watch watch;
        const auto shown = [&] { watch.show(from, hanger, monitor, scale, 0); };

        shown();
        QCOMPARE(watch.feed(from, false, 100), Watch::Now::Stay);
        QCOMPARE(watch.feed(QPoint(x, hanger.top() / 2), false, 130), Watch::Now::Stay); // on its way
        QCOMPARE(watch.feed(below, false, 160), Watch::Now::Stay);
        QCOMPARE(watch.feed(below, false, 160 + Watch::kOnMs), Watch::Now::Down);
        QVERIFY(!watch.showing());

        shown(); // over it on the way to the page
        QCOMPARE(watch.feed(below, false, 100), Watch::Now::Stay);
        QCOMPARE(watch.feed(QPoint(x, 600), false, 160), Watch::Now::Stay);
        QCOMPARE(watch.feed(QPoint(x, 700), false, 160 + Watch::kAwayMs), Watch::Now::Gone);

        shown(); // the close button, or a tab, clicked
        QCOMPARE(watch.feed(from, true, 60), Watch::Now::Gone);
        QVERIFY(!watch.showing());

        shown(); // resting on, for a tab's tip
        QCOMPARE(watch.feed(from, false, Watch::kShownMs - 1), Watch::Now::Stay);
        QCOMPARE(watch.feed(from, false, Watch::kShownMs), Watch::Now::Gone);
    }

    // ---- a card held and moved ----

    // An index from before the cards could be moved lists them by age, the
    // kept ones anywhere: the row is what it showed then, the kept first.
    void anIndexFromBeforeKeepsItsRow()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"line"_s);
        QVERIFY(QDir().mkpath(folder));
        quint64 a = 0, b = 0, c = 0;
        {
            line::Store store(folder);
            store.load();
            a = hang(store, QSize(100, 100), kNoon).id;
            b = hang(store, QSize(100, 100), kNoon + 1000).id;
            c = hang(store, QSize(100, 100), kNoon + 2000).id;
            QVERIFY(store.move(c, 0)); // not what an old index could say: put back by age below
        }
        const QString index = QDir(folder).filePath(u"index.json"_s);
        QFile file(index);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        QCOMPARE(root.value(u"version"_s).toInt(), 2);
        root.insert(u"version"_s, 1);
        QJsonArray items = root.value(u"items"_s).toArray();
        for (qsizetype i = 0; i < items.size(); ++i) {
            QJsonObject item = items[i].toObject();
            if (quint64(item.value(u"id"_s).toInteger()) == b)
                item.insert(u"kept"_s, true);
            items[i] = item;
        }
        root.insert(u"items"_s, items);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QJsonDocument(root).toJson());
        file.close();

        line::Store store(folder);
        store.load();
        QCOMPARE(ids(store.items()), (QList<quint64> {b, a, c}));
        line::Store again(folder); // written back as the row: the same the next time
        again.load();
        QCOMPARE(ids(again.items()), (QList<quint64> {b, a, c}));
    }

    // ---- when it comes down ----

    // ---- what hangs ----

    void hangsAndComesBackAfterARestart()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"line"_s);
        QVERIFY(QDir().mkpath(folder));
        quint64 first = 0;
        quint64 second = 0;
        {
            line::Store store(folder);
            store.load();
            QCOMPARE(store.count(), 0);
            const line::Item a = hang(store, QSize(800, 600), kNoon, true);
            const line::Item b = hang(store, QSize(300, 200), kNoon + 5000);
            QVERIFY(a.id != 0 && b.id != 0 && a.id != b.id);
            first = a.id;
            second = b.id;
            QCOMPARE(QFileInfo(a.file).fileName().left(8), u"WinShun_"_s);
            QVERIFY(a.file.endsWith(u".png"_s));
            QVERIFY(!a.project.isEmpty() && b.project.isEmpty());
            QVERIFY(store.setKept(second, true));
        }
        line::Store again(folder);
        again.load();
        QCOMPARE(ids(again.items()), (QList<quint64> {second, first})); // the kept one first
        const line::Item* a = again.find(first);
        QVERIFY(a);
        QCOMPARE(a->size, QSize(800, 600));
        QCOMPARE(a->createdMs, kNoon);
        QVERIFY(QFileInfo(a->file).isFile() && QFileInfo(a->thumb).isFile() && QFileInfo(a->project).isFile());
        QVERIFY(again.find(second)->kept);
        // A new one after the restart gets a number of its own.
        const line::Item c = hang(again, QSize(10, 10), kNoon + 9000);
        QVERIFY(c.id > second);
    }

    // Two pictures within one second: two files, the second not over the first.
    void twoInOneSecondKeepBothFiles()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        const line::Item a = store.reserve(QSize(10, 10), false, kNoon);
        const line::Item b = store.reserve(QSize(10, 10), false, kNoon + 300); // the first is not written yet
        QVERIFY(a.file != b.file);
        QVERIFY(b.file.endsWith(u"_1.png"_s));
        store.discard(a);
        store.discard(b);
        // Given up: the name is free again.
        QCOMPARE(store.reserve(QSize(10, 10), false, kNoon).file, a.file);
    }

    // More than the limit: the oldest that is not kept goes, with its files.
    void theOldestMakesRoom()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        QVERIFY(store.setLimit(3).isEmpty());
        QList<line::Item> hung;
        for (int i = 0; i < 3; ++i)
            hung.append(hang(store, QSize(40, 30), kNoon + i * 2000, i == 0));
        QVERIFY(store.setKept(hung[0].id, true));
        QCOMPARE(store.count(), 3);

        // The fourth and fifth fit beside the kept one: the limit counts the rest.
        hung.append(hang(store, QSize(40, 30), kNoon + 6000));
        QCOMPARE(store.count(), 4);
        hung.append(hang(store, QSize(40, 30), kNoon + 8000));
        QCOMPARE(ids(store.items()), (QList<quint64> {hung[0].id, hung[2].id, hung[3].id, hung[4].id}));
        QVERIFY(!QFileInfo::exists(hung[1].file));
        QVERIFY(!QFileInfo::exists(hung[1].thumb));
        QVERIFY(QFileInfo::exists(hung[0].file) && QFileInfo::exists(hung[0].project));

        // Fewer allowed: what no longer fits is handed back and gone.
        const QList<line::Item> gone = store.setLimit(1);
        QCOMPARE(ids(gone), (QList<quint64> {hung[2].id, hung[3].id}));
        QCOMPARE(ids(store.items()), (QList<quint64> {hung[0].id, hung[4].id}));
        QVERIFY(!QFileInfo::exists(hung[3].file));
    }

    // Let go of, a kept picture stays until a new one needs its place.
    void lettingGoDoesNotDropIt()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        store.setLimit(1);
        const line::Item a = hang(store, QSize(40, 30), kNoon);
        QVERIFY(store.setKept(a.id, true));
        const line::Item b = hang(store, QSize(40, 30), kNoon + 2000);
        QCOMPARE(store.count(), 2);
        QVERIFY(store.setKept(a.id, false));
        QCOMPARE(store.count(), 2); // still there
        QVERIFY(QFileInfo::exists(a.file));
        const line::Item c = hang(store, QSize(40, 30), kNoon + 4000);
        QCOMPARE(ids(store.items()), (QList<quint64> {c.id}));
        QVERIFY(!QFileInfo::exists(a.file) && !QFileInfo::exists(b.file));
        QVERIFY(!store.setKept(999, true)); // not on the line
    }

    void noMoreKeptThanFit()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        store.setLimit(50);
        QList<line::Item> hung;
        for (int i = 0; i <= line::Store::kMaxKept; ++i)
            hung.append(hang(store, QSize(8, 8), kNoon + i * 1000));
        for (int i = 0; i < line::Store::kMaxKept; ++i)
            QVERIFY(store.setKept(hung[i].id, true));
        QVERIFY(!store.setKept(hung.last().id, true));
        QVERIFY(!store.find(hung.last().id)->kept);
    }

    void takingDownRemovesTheFiles()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        const line::Item a = hang(store, QSize(40, 30), kNoon, true);
        const line::Item b = hang(store, QSize(40, 30), kNoon + 2000);
        const line::Item c = hang(store, QSize(40, 30), kNoon + 4000);
        QVERIFY(store.setKept(b.id, true));
        QVERIFY(store.remove(a.id));
        QVERIFY(!store.remove(a.id));
        QVERIFY(!QFileInfo::exists(a.file) && !QFileInfo::exists(a.thumb) && !QFileInfo::exists(a.project));
        store.clear(false);
        QCOMPARE(ids(store.items()), (QList<quint64> {b.id}));
        QVERIFY(!QFileInfo::exists(c.file) && QFileInfo::exists(b.file));
        store.clear(true);
        QCOMPARE(store.count(), 0);
        QVERIFY(!QFileInfo::exists(b.file));
        // Only the index is left in the folder.
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files), QStringList {u"index.json"_s});
    }

    // An index that names a file elsewhere (damaged, or written by someone
    // else): that file is neither shown nor ever deleted.
    void aFileElsewhereIsNeverTouched()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"line"_s);
        const QString elsewhere = temp.filePath(u"elsewhere"_s);
        QVERIFY(QDir().mkpath(folder) && QDir().mkpath(elsewhere));
        const QString precious = QDir(elsewhere).filePath(u"precious.png"_s);
        QImage picture(20, 20, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::red);
        QVERIFY(picture.save(precious, "PNG"));
        QVERIFY(picture.save(QDir(folder).filePath(u"thumb-1.png"_s), "PNG"));
        QVERIFY(picture.save(QDir(folder).filePath(u"stray.png"_s), "PNG")); // not named by the index

        const auto entry = [](int id, const QString& file, const QString& thumb) {
            return QJsonObject {{u"id"_s, id}, {u"file"_s, file}, {u"thumb"_s, thumb}, {u"w"_s, 20}, {u"h"_s, 20}, {u"created"_s, kNoon}};
        };
        const QJsonArray items {entry(1, u"../elsewhere/precious.png"_s, u"thumb-1.png"_s),
            entry(2, QDir::toNativeSeparators(precious), u"thumb-1.png"_s), entry(3, u"gone.png"_s, u"thumb-1.png"_s)};
        QFile index(QDir(folder).filePath(u"index.json"_s));
        QVERIFY(index.open(QIODevice::WriteOnly));
        index.write(QJsonDocument(QJsonObject {{u"version"_s, 1}, {u"items"_s, items}}).toJson());
        index.close();

        line::Store store(folder);
        store.load();
        QCOMPARE(store.count(), 0);
        store.clear(true);
        QVERIFY(QFileInfo::exists(precious));
        QVERIFY(QFileInfo::exists(QDir(folder).filePath(u"stray.png"_s)));
        // discard() of an item that points outside leaves it alone too.
        line::Item outside;
        outside.id = 77;
        outside.file = precious;
        outside.thumb = QDir(elsewhere).filePath(u"precious.png"_s);
        store.discard(outside);
        QVERIFY(QFileInfo::exists(precious));
    }

    // A folder where a file was expected is not removed.
    void aFolderIsNeverRemoved()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        line::Item item = store.reserve(QSize(10, 10), false, kNoon);
        QVERIFY(QDir().mkpath(item.file)); // a folder under the picture's name
        QFile inside(QDir(item.file).filePath(u"kept.txt"_s));
        QVERIFY(inside.open(QIODevice::WriteOnly));
        inside.close();
        store.discard(item);
        QVERIFY(QFileInfo(item.file).isDir());
        QVERIFY(QFileInfo::exists(inside.fileName()));
    }

    // Held by another program as it is read: not an empty line, and nothing is hung over it.
    void aHeldIndexIsNotAnEmptyLine()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        store.load();
        const line::Item a = hang(store, QSize(40, 30), kNoon);
        QVERIFY(a.id != 0);
        FileHold hold(temp.filePath(u"index.json"_s));
        QVERIFY(hold.held());
        line::Store unread(temp.path());
        unread.load();
        hold.let();
        unread.add(unread.reserve(QSize(50, 20), false, kNoon + 1000));
        line::Store again(temp.path());
        again.load();
        QVERIFY(again.find(a.id));
        QCOMPARE(again.find(a.id)->file, a.file);
    }

    void anUnreadableIndexIsAnEmptyLine()
    {
        QTemporaryDir temp;
        QFile index(temp.filePath(u"index.json"_s));
        QVERIFY(index.open(QIODevice::WriteOnly));
        index.write("{ not json");
        index.close();
        line::Store store(temp.path());
        store.load();
        QCOMPARE(store.count(), 0);
        QCOMPARE(QDir(temp.path()).entryList({u"index.corrupt-*.json"_s}, QDir::Files).size(), 1);
        const line::Item a = hang(store, QSize(40, 30), kNoon);
        QVERIFY(a.id != 0);
        line::Store again(temp.path());
        again.load();
        QCOMPARE(again.count(), 1);
    }

    // Replacing a hung picture in place keeps its id, order, kept state and
    // creation time, swaps in a fresh thumbnail path so the window drops its
    // cached image, and updates or removes the .wsedit project file cleanly.
    void replaceKeepsOrderKeptAndUpdatesFiles()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        const line::Item a = hang(store, QSize(40, 30), kNoon, false);
        const line::Item b = hang(store, QSize(50, 40), kNoon + 2000, false);
        const line::Item c = hang(store, QSize(60, 50), kNoon + 4000, true);
        QVERIFY(store.setKept(b.id, true));
        // Order now: [b (kept), a, c]. Move a before b -> [a, b (kept), c].
        QVERIFY(store.move(a.id, 0));
        QCOMPARE(ids(store.items()), (QList<quint64> {a.id, b.id, c.id}));

        // 1) Replace b (no project -> has project, resized, kept + position preserved).
        const QString oldThumb = b.thumb;
        const std::optional<line::Replacement> r1 = store.prepareReplace(b.id, QSize(80, 60), true);
        QVERIFY(r1.has_value());
        QCOMPARE(r1->file, b.file);
        QVERIFY(r1->thumb != oldThumb);
        QVERIFY(!r1->project.isEmpty());
        QImage edited(80, 60, QImage::Format_ARGB32_Premultiplied);
        edited.fill(Qt::red);
        QVERIFY(edited.save(r1->file, "PNG"));
        QVERIFY(line::thumbnail(edited).save(r1->thumb, "PNG"));
        {
            QFile out(r1->project);
            QVERIFY(out.open(QIODevice::WriteOnly));
            QCOMPARE(out.write("project-v1"), qint64(10));
        }
        QVERIFY(store.applyReplace(*r1));
        QCOMPARE(ids(store.items()), (QList<quint64> {a.id, b.id, c.id}));
        const line::Item* bAfter1 = store.find(b.id);
        QVERIFY(bAfter1 != nullptr);
        QVERIFY(bAfter1->kept);
        QCOMPARE(bAfter1->createdMs, kNoon + 2000);
        QCOMPARE(bAfter1->size, QSize(80, 60));
        QCOMPARE(bAfter1->file, b.file);
        QCOMPARE(bAfter1->thumb, r1->thumb);
        QCOMPARE(bAfter1->project, r1->project);
        QVERIFY(!QFileInfo::exists(oldThumb));
        QVERIFY(QFileInfo::exists(r1->thumb));
        QVERIFY(QFileInfo::exists(r1->project));

        // 2) Replace b again with all annotations removed -> old project file deleted.
        const QString thumb1 = r1->thumb;
        const QString proj1 = r1->project;
        const std::optional<line::Replacement> r2 = store.prepareReplace(b.id, QSize(70, 50), false);
        QVERIFY(r2.has_value());
        QVERIFY(r2->thumb != thumb1);
        QVERIFY(r2->project.isEmpty());
        QImage plain(70, 50, QImage::Format_ARGB32_Premultiplied);
        plain.fill(Qt::blue);
        QVERIFY(plain.save(r2->file, "PNG"));
        QVERIFY(line::thumbnail(plain).save(r2->thumb, "PNG"));
        QVERIFY(store.applyReplace(*r2));
        const line::Item* bAfter2 = store.find(b.id);
        QVERIFY(bAfter2 != nullptr);
        QVERIFY(bAfter2->project.isEmpty());
        QCOMPARE(bAfter2->size, QSize(70, 50));
        QVERIFY(!QFileInfo::exists(thumb1));
        QVERIFY(!QFileInfo::exists(proj1));
        QVERIFY(QFileInfo::exists(r2->thumb));

        // Reloading from disk preserves the replaced metadata and order.
        line::Store reloaded(temp.path());
        QVERIFY(reloaded.load());
        QCOMPARE(ids(reloaded.items()), (QList<quint64> {a.id, b.id, c.id}));
        const line::Item* bLoaded = reloaded.find(b.id);
        QVERIFY(bLoaded != nullptr);
        QVERIFY(bLoaded->kept);
        QCOMPARE(bLoaded->size, QSize(70, 50));
        QCOMPARE(bLoaded->thumb, r2->thumb);
        QVERIFY(bLoaded->project.isEmpty());
    }

    void replaceMissingOrDiscardedLeavesStoreIntact()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        const line::Item a = hang(store, QSize(40, 30), kNoon, true);
        QVERIFY(!store.prepareReplace(999, QSize(40, 30), false).has_value());

        // Discarding a failed replace cleans only the newly staged files, never the original ones.
        const std::optional<line::Replacement> staged = store.prepareReplace(a.id, QSize(50, 50), true);
        QVERIFY(staged.has_value());
        QImage img(50, 50, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::green);
        QVERIFY(line::thumbnail(img).save(staged->thumb, "PNG"));
        {
            QFile out(staged->project);
            QVERIFY(out.open(QIODevice::WriteOnly));
            out.write("staged");
        }
        store.discardReplace(*staged);
        QVERIFY(!QFileInfo::exists(staged->thumb));
        QVERIFY(!QFileInfo::exists(staged->project));
        QVERIFY(QFileInfo::exists(a.file));
        QVERIFY(QFileInfo::exists(a.thumb));
        QVERIFY(QFileInfo::exists(a.project));

        // Removing the card while a replace is in flight makes applyReplace return false cleanly.
        const std::optional<line::Replacement> raced = store.prepareReplace(a.id, QSize(50, 50), true);
        QVERIFY(raced.has_value());
        QVERIFY(line::thumbnail(img).save(raced->thumb, "PNG"));
        QVERIFY(store.remove(a.id));
        QVERIFY(!store.applyReplace(*raced));
        store.discardReplace(*raced);
        QVERIFY(!QFileInfo::exists(raced->thumb));
    }
};

QTEST_GUILESS_MAIN(ClotheslineTest)
#include "tst_clothesline.moc"
