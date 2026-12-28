#include "ClipModel.h"
#include "ClipThumbnailProvider.h"
#include "FileIconProvider.h"
#include "HotkeySteps.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPersistentModelIndex>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

#include <array>

using namespace ws;
using namespace Qt::StringLiterals;

// ClipModel only asks it for an icon address; the real one needs the shell.
QString FileIconProvider::iconUrl(const QString&, bool)
{
    return {};
}

namespace {

constexpr qint64 kStart = 1'790'000'000'000;

ClipCapture text(const QString& s)
{
    ClipCapture c;
    c.kind = kindOfText(s);
    c.text = s;
    c.source = u"记事本"_s;
    return c;
}

// Six entries, newest first: 苹果 (pinned), 香蕉, 苹果派 (in 工作), 橙子, 梨 (pinned), 葡萄.
struct Fixture {
    QTemporaryDir dir;
    ClipStore store {dir.path()};
    ClipModel model {&store};
    qint64 work = 0;

    Fixture()
    {
        store.open(kStart);
        work = store.addGroup(u"工作"_s);
        qint64 id[6] {};
        const QStringList names {u"葡萄"_s, u"梨"_s, u"橙子"_s, u"苹果派"_s, u"香蕉"_s, u"苹果"_s};
        for (int i = 0; i < 6; ++i)
            id[i] = store.add(text(names[i]), kStart + i);
        const qint64 pinned[] {id[1], id[5]};
        store.setGroup(pinned, ClipStore::kPinned);
        const qint64 grouped[] {id[3]};
        store.setGroup(grouped, work);
        show({});
    }

    void show(const ClipFilter& filter, const QString& query = {})
    {
        model.setRows(store.find(filter), query);
    }
    QStringList picked() const
    {
        QStringList names;
        for (const Clip* c : model.selection())
            names.append(c->text);
        return names;
    }
};

} // namespace

class ClipSelectTest : public QObject {
    Q_OBJECT

private slots:
    void imageFilePresentationKeepsItsOriginalKind_data()
    {
        QTest::addColumn<ClipKind>("kind");
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("thumbnail");
        QTest::newRow("wechat-jpeg") << ClipKind::Files << u"手机截图 #+ 100%.JPG"_s << true;
        QTest::newRow("png") << ClipKind::Files << u"picture.png"_s << true;
        QTest::newRow("gif") << ClipKind::Files << u"animation.gif"_s << true;
        QTest::newRow("image-path") << ClipKind::Path << u"picture.jpeg"_s << true;
        QTest::newRow("document") << ClipKind::Files << u"document.pdf"_s << false;
        QTest::newRow("text") << ClipKind::Text << u"picture.jpg"_s << false;
        QTest::newRow("folder-with-image-suffix") << ClipKind::Files << u"folder.jpg"_s << false;
        QTest::newRow("missing") << ClipKind::Files << u"missing.jpg"_s << false;
        QTest::newRow("multiple") << ClipKind::Files << u"first.jpg\nsecond.png"_s << false;
        QTest::newRow("network") << ClipKind::Files << u"\\\\unavailable\\share\\picture.jpg"_s << false;
    }

    void imageFilePresentationKeepsItsOriginalKind()
    {
        QFETCH(ClipKind, kind);
        QFETCH(QString, name);
        QFETCH(bool, thumbnail);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = name.startsWith(u"\\\\") ? name : dir.filePath(name);
        if (name == u"folder.jpg") {
            QVERIFY(QDir().mkpath(path));
        } else if (!name.startsWith(u"\\\\") && !name.contains(u'\n') && name != u"missing.jpg") {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("metadata-only fixture: the model must not decode images");
        }
        ClipStore store(dir.filePath(u"history"_s));
        QVERIFY(store.open(kStart));
        ClipCapture capture;
        capture.kind = kind;
        capture.text = path;
        capture.source = u"Weixin"_s;
        const qint64 id = store.add(capture, kStart);
        QVERIFY(id > 0);
        ClipModel model(&store);
        model.setRows(store.find({}), {});
        const QModelIndex index = model.index(0);
        const QString expected = thumbnail
            ? ClipThumbnailProvider::url(path, QFileInfo(path).lastModified(QTimeZone::UTC).toMSecsSinceEpoch())
            : QString();
        // Local file probing runs asynchronously off the GUI thread (GitHub #846).
        (void)model.data(index, ClipModel::ImageRole);
        if (thumbnail) {
            QTRY_COMPARE(model.data(index, ClipModel::ImageRole).toString(), expected);
        } else {
            QCoreApplication::processEvents();
            QTest::qWait(20);
            QCOMPARE(model.data(index, ClipModel::ImageRole).toString(), QString());
        }
        QCOMPARE(model.data(index, ClipModel::KindRole).toInt(), static_cast<int>(kind));
        QCOMPARE(store.payload(id).text, path);
        if (thumbnail) {
            QSignalSpy changes(&model, &ClipModel::dataChanged);
            QVERIFY(QFile::remove(path));
            model.refreshTimes();
            QVERIFY(changes.size() >= 1);
            QVERIFY(changes.front().at(2).value<QList<int>>().contains(ClipModel::ImageRole));
            // Trigger stale re-probe; background worker clears the thumbnail once removal is confirmed.
            (void)model.data(index, ClipModel::ImageRole);
            QTRY_VERIFY(model.data(index, ClipModel::ImageRole).toString().isEmpty());
        }
    }

    // Several pictures copied in Explorer are files: the first one's thumbnail,
    // and how many they are (GitHub #328). Not when one of them is no picture.
    void severalPictureFilesShowTheFirst()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto made = [&dir](const QString& name) {
            const QString path = QDir::toNativeSeparators(dir.filePath(name));
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly))
                return QString();
            file.write("by its name alone: the model must not decode images");
            return path;
        };
        const QString first = made(u"first.jpg"_s);
        const QString second = made(u"second.png"_s);
        const QString notes = made(u"notes.txt"_s);
        QVERIFY(!first.isEmpty() && !second.isEmpty() && !notes.isEmpty());
        ClipStore store(dir.filePath(u"history"_s));
        QVERIFY(store.open(kStart));
        const auto add = [&store](ClipKind kind, const QString& text, qint64 at) {
            ClipCapture capture;
            capture.kind = kind;
            capture.text = text;
            return store.add(capture, at);
        };
        QVERIFY(add(ClipKind::Text, u"words"_s, kStart) > 0);
        QVERIFY(add(ClipKind::Files, first + QChar(QChar::LineFeed) + notes, kStart + 1) > 0);
        QVERIFY(add(ClipKind::Files, first + QChar(QChar::LineFeed) + second, kStart + 2) > 0);
        ClipModel model(&store);
        model.setRows(store.find({}), {});
        QCOMPARE(model.rowCount(), 3); // the newest first
        const QString thumbnail
            = ClipThumbnailProvider::url(first, QFileInfo(first).lastModified(QTimeZone::UTC).toMSecsSinceEpoch());
        (void)model.data(model.index(0), ClipModel::ImageRole);
        QTRY_COMPARE(model.data(model.index(0), ClipModel::ImageRole).toString(), thumbnail);
        QCOMPARE(model.data(model.index(0), ClipModel::FileCountRole).toInt(), 2);
        QCOMPARE(model.data(model.index(0), ClipModel::KindRole).toInt(), static_cast<int>(ClipKind::Files));
        (void)model.data(model.index(1), ClipModel::ImageRole);
        QTest::qWait(20);
        QVERIFY(model.data(model.index(1), ClipModel::ImageRole).toString().isEmpty()); // a text file among them
        QCOMPARE(model.data(model.index(1), ClipModel::FileCountRole).toInt(), 2);
        QCOMPARE(model.data(model.index(2), ClipModel::FileCountRole).toInt(), 0);
    }

    // Ctrl+A in 全部: what is in no group, in the order listed.
    // GitHub #609: listing the same entries again (most refreshes) tells the
    // rows to be read anew and nothing else; an entry that went, or came,
    // still goes or comes alone.
    void theSameListAgainOnlyRefreshesIt()
    {
        Fixture f;
        const int rows = f.model.count();
        QVERIFY(rows > 1);
        QSignalSpy reset(&f.model, &QAbstractItemModel::modelReset);
        QSignalSpy inserted(&f.model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(&f.model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy moved(&f.model, &QAbstractItemModel::rowsMoved);
        QSignalSpy changed(&f.model, &QAbstractItemModel::dataChanged);
        QSignalSpy counted(&f.model, &ClipModel::countChanged);
        const std::vector<int> all = f.store.find({});
        f.model.setRows(all, {});
        f.model.setRows(all, {});
        QCOMPARE(reset.size() + inserted.size() + removed.size() + moved.size() + counted.size(), 0);
        QCOMPARE(changed.size(), 2);
        QCOMPARE(changed[0][0].toModelIndex().row(), 0);
        QCOMPARE(changed[0][1].toModelIndex().row(), rows - 1);
        const qint64 second = f.model.idAt(1);
        std::vector<int> fewer = all;
        fewer.erase(fewer.begin() + 1);
        f.model.setRows(fewer, {});
        QCOMPARE(removed.size(), 1);
        QCOMPARE(reset.size(), 0);
        QCOMPARE(f.model.count(), rows - 1);
        QVERIFY(f.model.rowOf(second) < 0);
        f.model.setRows(all, {});
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(f.model.idAt(1), second);
    }

    void allTabSkipsPinnedAndGrouped()
    {
        Fixture f;
        QCOMPARE(f.model.count(), 6);
        QCOMPARE(f.model.selectListed(false), 3);
        QCOMPARE(f.picked(), (QStringList {u"香蕉"_s, u"橙子"_s, u"葡萄"_s}));
        QVERIFY(!f.model.isSelected(0)); // 苹果, pinned
    }

    // A group's tab (and 固定's): all of its entries.
    void groupTabTakesTheWholeGroup()
    {
        Fixture f;
        f.show({ClipFilter::Category::Group, ClipStore::kPinned, {}});
        QCOMPARE(f.model.count(), 2);
        QCOMPARE(f.model.selectListed(true), 2);
        QCOMPARE(f.picked().size(), 2);
        f.show({ClipFilter::Category::Group, f.work, {}});
        QCOMPARE(f.model.selectListed(true), 1);
        QCOMPARE(f.picked(), (QStringList {u"苹果派"_s})); // instead of the earlier picks
    }

    void searchLimitsIt()
    {
        Fixture f;
        f.show({ClipFilter::Category::All, 0, u"香蕉"_s}, u"香蕉"_s);
        QCOMPARE(f.model.selectListed(false), 1);
        QCOMPARE(f.picked(), (QStringList {u"香蕉"_s}));
    }

    // In 全部 (`grouped == false`), Ctrl+A never selects pinned or grouped
    // entries — even when only kept entries are listed or Ctrl+A is pressed
    // twice — so Delete in 全部 can never wipe kept groups.
    void onlyKeptOnesListedAreNotPickedInAll()
    {
        Fixture f;
        f.show({ClipFilter::Category::All, 0, u"苹果"_s}, u"苹果"_s);
        QCOMPARE(f.model.count(), 2); // 苹果 (pinned) and 苹果派 (in 工作)
        QCOMPARE(f.model.selectListed(false), 0);
        QCOMPARE(f.picked().size(), 0);
        QCOMPARE(f.model.keptLeft(), 0);
    }

    void againStillSkipsPinnedAndGrouped()
    {
        Fixture f;
        QSignalSpy spy(&f.model, &ClipModel::selectionChanged);
        QCOMPARE(f.model.keptLeft(), 0);
        QCOMPARE(f.model.selectListed(false), 3);
        QCOMPARE(f.model.keptLeft(), 3);
        QCOMPARE(f.model.selectListed(false), 3);
        QCOMPARE(f.model.keptLeft(), 3);
        QCOMPARE(spy.size(), 1);
        // Another pick is not the history's Ctrl+A: nothing is said of it.
        f.model.clearSelection();
        f.model.toggle(1);
        QCOMPARE(f.model.keptLeft(), 0);
    }

    void filteringRebindsSlotsWithoutChangingPicks()
    {
        Fixture f;
        auto& model = f.model;
        const auto search = [&](const QString& query) {
            model.setRows(f.store.find({ClipFilter::Category::All, 0, query}), query, true);
        };
        model.toggle(1); // 香蕉, away while looking for 苹果
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
        search(u"苹果"_s);
        QCOMPARE(model.count(), 2);
        QCOMPARE(removed.size(), 1);
        QCOMPARE(removed.front()[1].toInt(), 2); // only the tail
        QCOMPARE(model.data(model.index(1), ClipModel::SpokenRole).toString(), u"苹果派"_s);
        QVERIFY(!model.isSelected(1));
        model.toggle(1);
        search({});
        QCOMPARE(resets.size(), 0);
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(inserted.front()[1].toInt(), 2);
        QCOMPARE(f.picked(), (QStringList {u"香蕉"_s, u"苹果派"_s}));
        QCOMPARE(model.data(model.index(2), ClipModel::OrderRole).toInt(), 2);
        // A persistent index must never silently start referring to a different clip.
        const QPersistentModelIndex banana(model.index(1));
        search(u"苹果"_s);
        QVERIFY(!banana.isValid());
        QCOMPARE(resets.size(), 1);
    }

    // Orthogonal content-type filtering composes with both 全部 and any group.
    void orthogonalTypeFilterComposesWithGroups()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const qint64 work = store.addGroup(u"工作"_s);
        const qint64 plainText = store.add(text(u"普通笔记"_s), kStart + 1);
        const qint64 plainLink = store.add(text(u"https://example.org/plain"_s), kStart + 2);
        const qint64 workText = store.add(text(u"工作笔记"_s), kStart + 3);
        const qint64 workLink = store.add(text(u"https://example.org/work"_s), kStart + 4);
        const qint64 workIds[] {workText, workLink};
        store.setGroup(workIds, work);

        const auto ids = [&](const ClipFilter& filter) {
            QList<qint64> out;
            for (const int row : store.find(filter))
                out.append(store.clips()[static_cast<std::size_t>(row)].id);
            return out;
        };
        QCOMPARE(ids({ClipFilter::Category::All, 0, {}, false, false, ClipFilter::Category::Links}),
            (QList<qint64> {workLink, plainLink}));
        QCOMPARE(ids({ClipFilter::Category::Group, work, {}, false, false, ClipFilter::Category::Links}),
            (QList<qint64> {workLink}));
        QCOMPARE(ids({ClipFilter::Category::Group, work, {}, false, false, ClipFilter::Category::Text}),
            (QList<qint64> {workText}));
        QCOMPARE(ids({ClipFilter::Category::Group, work, {}, false, false, ClipFilter::Category::Images}),
            QList<qint64> {});
        QVERIFY(plainText > 0);
    }

    // 删除全部, then Ctrl+Z: one remove, one restore; the pinned and the
    // grouped stay all the while and come back where they were.
    void deleteAllAndUndo()
    {
        Fixture f;
        const std::vector<qint64> ids = f.model.listedIds(false);
        QCOMPARE(ids.size(), std::size_t(3));
        std::vector<ClipRecord> removed = f.store.remove(ids);
        QCOMPARE(removed.size(), std::size_t(3));
        f.show({});
        QCOMPARE(f.model.count(), 3);
        QCOMPARE(f.store.clips().size(), std::size_t(3));

        f.store.restore(std::move(removed));
        f.show({});
        QCOMPARE(f.model.count(), 6);
        QCOMPARE(f.model.listedIds(false).size(), std::size_t(3));
        QCOMPARE(f.store.groupSize(ClipStore::kPinned), 2);
        QCOMPARE(f.store.groupSize(f.work), 1);
    }

    // A hold of the clipboard's hotkey is on an entry (GitHub #107): a copy
    // coming in above moves it a row down, it stays the one; gone, its row is
    // -1 and letting go pastes nothing (Clipboard::finishSteps).
    void heldEntryFollowsItsRow()
    {
        Fixture f;
        const qint64 held = f.model.idAt(ws::hotkeysteps::stepRow(f.model.rowOf(f.model.idAt(0)), f.model.count()));
        QCOMPARE(f.model.rowOf(held), 1);
        f.store.add(text(u"新复制的"_s), kStart + 100);
        f.show({});
        QCOMPARE(f.model.rowOf(held), 2);
        QCOMPARE(ws::hotkeysteps::stepRow(f.model.rowOf(held), f.model.count()), 3);
        const qint64 last = f.model.idAt(f.model.count() - 1);
        QCOMPARE(ws::hotkeysteps::stepRow(f.model.rowOf(last), f.model.count()), 0); // wrap to the newest
        const qint64 gone[] {held};
        f.store.remove(gone);
        f.show({});
        QCOMPARE(f.model.rowOf(held), -1);
    }

    // Deleted entries leave the picks (the whole list picked, then deleted).
    void deletedEntriesAreNoLongerPicked()
    {
        Fixture f;
        QCOMPARE(f.model.selectListed(false), 3);
        f.store.remove(f.model.listedIds(false));
        f.show({});
        QCOMPARE(f.model.selectedCount(), 0);
    }

    // What a screen reader says for a row (SpokenRole, ClipRow's
    // Accessible.name): the words the row shows, without the title's markup;
    // its note first; an entry kept from view by its note alone.
    void spokenNameIsTheRowsWordsPlain()
    {
        QTemporaryDir dir;
        ClipStore store(dir.filePath(u"history"_s));
        QVERIFY(store.open(kStart));
        const qint64 words = store.add(text(u"  <b>会议纪要</b> & 待办\n第二行"_s), kStart);
        // An emoji straddles each cut, at the end of the normal preview
        // and at the start of the excerpt around a match deep in the text.
        const QString body = QString(199, u'字') + u"📅"_s + QString(500, u'字') + u"📅"_s + QString(15, u'字') + u"会议"_s;
        const qint64 longEntry = store.add(text(body), kStart);
        ClipCapture picture;
        picture.kind = ClipKind::Image;
        picture.width = 320;
        picture.height = 240;
        picture.source = u"截图工具"_s;
        QImage pixels(320, 240, QImage::Format_RGB32);
        pixels.fill(Qt::darkCyan);
        QBuffer png(&picture.imageData);
        QVERIFY(png.open(QIODevice::WriteOnly) && pixels.save(&png, "PNG"));
        const qint64 image = store.add(picture, kStart + 1);
        store.setPictureText(image, body);
        const qint64 hidden = store.add(text(u"sk-live-51HqTestKey"_s), kStart + 2);
        store.setNote(hidden, u"支付接口的密钥"_s);
        store.setMasked(std::array {hidden}, true);
        const qint64 hiddenBare = store.add(text(u"Pa55word!"_s), kStart + 3);
        store.setMasked(std::array {hiddenBare}, true);
        const qint64 noted = store.add(text(u"下午三点在三楼开周会"_s), kStart + 4);
        store.setNote(noted, u"提醒"_s);
        // A key kept from view as it came in (GitHub #590); put together here, not written out whole.
        store.setMaskSecrets(true);
        const QString key = u"gh"_s + u"p_"_s + u"AbCd"_s + QString(28, u'x') + u"WxYz"_s;
        const qint64 found = store.add(text(u"<prod> "_s + key), kStart + 5);

        ClipCapture cells = text(u"\t\t"_s); // PowerPoint's empty table cells (GitHub #729)
        cells.html = "<table></table>";
        const qint64 blank = store.add(cells, kStart + 6);
        ClipCapture wordCells = text(u"\t\t\r\n\t\t\r\n"_s); // Word's, which comes with RTF only (GitHub #729)
        wordCells.rtf = "{\\rtf1\\trowd\\cellx1000\\cell\\row}";
        const qint64 wordBlank = store.add(wordCells, kStart + 7);

        ClipModel model(&store);
        model.setRows(store.find({}), {});
        const auto spoken = [&](qint64 id) { return model.data(model.index(model.rowOf(id)), ClipModel::SpokenRole).toString(); };
        const auto title = [&](qint64 id) { return model.data(model.index(model.rowOf(id)), ClipModel::TitleRole).toString(); };
        QCOMPARE(spoken(words), u"<b>会议纪要</b> & 待办 第二行"_s);
        QVERIFY(spoken(longEntry).isValidUtf16());
        QVERIFY(title(words).contains(u"&lt;b&gt;"_s)); // the title is StyledText
        QCOMPARE(spoken(image), u"图片 320 × 240"_s);
        QCOMPARE(spoken(hidden), u"支付接口的密钥"_s);
        QVERIFY(!spoken(hidden).contains(u"sk-live"_s));
        QCOMPARE(spoken(hiddenBare), u"已遮住的内容"_s);
        QCOMPARE(title(hiddenBare), QString(8, QChar(0x2022))); // by hand: nothing of it
        QCOMPARE(title(found), u"&lt;prod&gt; ghp_"_s + QString(6, QChar(0x2022)) + u"WxYz"_s); // a key found: its two ends
        QVERIFY(!title(found).contains(u"AbCd"_s) && !spoken(found).contains(u"AbCd"_s));
        QCOMPARE(spoken(found), u"已遮住的内容"_s);
        QCOMPARE(spoken(noted), u"提醒，下午三点在三楼开周会"_s);
        QCOMPARE(title(blank), u"空白表格"_s); // not a row with nothing on it
        QCOMPARE(spoken(blank), u"空白表格"_s);
        QCOMPARE(title(wordBlank), u"空白表格"_s);
        QCOMPARE(spoken(wordBlank), u"空白表格"_s);

        // A search marks the words found in the title, not in what is said.
        model.setRows(store.find({}), u"待办"_s);
        QVERIFY(title(words).contains(u"<font"_s));
        QCOMPARE(spoken(words), u"<b>会议纪要</b> & 待办 第二行"_s);
        const ClipFilter filter {.query = u"hy"_s};
        model.setRows(store.find(filter), filter.query);
        for (const auto id : {longEntry, image}) {
            QVERIFY(spoken(id).isValidUtf16());
            QVERIFY(spoken(id).contains(u"会议"_s));
            QVERIFY(title(id).contains(u"<font"_s));
        }

        // Told again when the title may have changed (a picture's words read).
        QSignalSpy changed(&model, &ClipModel::dataChanged);
        model.pictureRead(image);
        QCOMPARE(changed.size(), 1);
        QVERIFY(changed.front().at(2).value<QList<int>>().contains(ClipModel::SpokenRole));
    }

    // GitHub #573: a link whose page is known is listed by the page's title,
    // its address leading its details (GitHub #804); one not known, by its address.
    void linksListedByTheirPage()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const qint64 plain = store.add(text(u"https://example.org/a?b=1&c=2"_s), kStart);
        const qint64 known = store.add(text(u"https://www.example.com/news/2026?id=7"_s), kStart + 1);
        QVERIFY(store.setPage(known, u"今日要闻 <快讯> & 更多"_s, u"每天早上八点更新"_s));

        ClipModel model(&store);
        model.setRows(store.find({}), {});
        const auto role = [&](qint64 id, int which) { return model.data(model.index(model.rowOf(id)), which).toString(); };
        QCOMPARE(role(known, ClipModel::TitleRole), u"今日要闻 &lt;快讯&gt; &amp; 更多"_s); // StyledText: its markup is words
        QCOMPARE(role(known, ClipModel::SpokenRole), u"今日要闻 <快讯> & 更多"_s);
        QCOMPARE(role(known, ClipModel::AddressRole), u"example.com/news/2026?id=7"_s);
        QVERIFY(role(known, ClipModel::DetailRole).startsWith(u"example.com/news/2026?id=7 · 记事本 · "_s));
        QVERIFY(role(plain, ClipModel::AddressRole).isEmpty()); // the row's line is the address
        QCOMPARE(role(known, ClipModel::KindRole).toInt(), int(ClipKind::Link));
        QCOMPARE(role(plain, ClipModel::TitleRole), u"https://example.org/a?b=1&amp;c=2"_s);
        QVERIFY(!role(plain, ClipModel::DetailRole).contains(u"example.org"_s)); // the address says it already

        // Searched for: words of the title marked in the title; words the
        // address alone has show the address, marked; both: the title.
        ClipFilter filter;
        filter.query = u"要闻"_s;
        model.setRows(store.find(filter), filter.query);
        QCOMPARE(model.count(), 1);
        QVERIFY(role(known, ClipModel::TitleRole).startsWith(u"今日<font"_s));
        filter.query = u"2026"_s;
        model.setRows(store.find(filter), filter.query);
        QCOMPARE(model.count(), 1);
        QVERIFY(role(known, ClipModel::TitleRole).startsWith(u"https://www.example.com/news/<font"_s));
        QVERIFY(role(known, ClipModel::AddressRole).isEmpty()); // said once
        QVERIFY(!role(known, ClipModel::DetailRole).contains(u"example.com"_s));
        filter.query = u"要闻 example"_s;
        model.setRows(store.find(filter), filter.query);
        QCOMPARE(model.count(), 1);
        QVERIFY(role(known, ClipModel::TitleRole).startsWith(u"今日<font"_s));

        // The page comes while the row is listed: the row is told.
        model.setRows(store.find({}), {});
        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        QVERIFY(store.setPage(plain, u"Example Org"_s, QString()));
        model.pageRead(plain);
        QCOMPARE(changed.size(), 1);
        QVERIFY(changed.front().at(2).value<QList<int>>().contains(ClipModel::TitleRole));
        QVERIFY(changed.front().at(2).value<QList<int>>().contains(ClipModel::AddressRole));
        QCOMPARE(role(plain, ClipModel::TitleRole), u"Example Org"_s);
        // Kept from view: dots, as anything else.
        store.setMasked(std::array {plain}, true);
        QVERIFY(!role(plain, ClipModel::TitleRole).contains(u"Example"_s));
        QVERIFY(!role(plain, ClipModel::DetailRole).contains(u"example.org"_s));
        QVERIFY(role(plain, ClipModel::AddressRole).isEmpty());
    }

    // GitHub #804: with the pages' titles off a link goes by its address
    // alone, as the setting says: also one whose title was read before, and
    // one copied in Edge, which gives the title with the address.
    void linksListedByTheirAddressWithTitlesOff()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const QString readAddress = u"https://www.example.com/news/2026"_s;
        const QString edgeAddress = u"https://example.org/start"_s;
        const qint64 read = store.add(text(readAddress), kStart);
        QVERIFY(store.setPage(read, u"今日要闻"_s, u"每天早上八点更新"_s));
        store.setLinkTitles(false);
        ClipCapture edge = text(edgeAddress);
        edge.html = "<!--StartFragment--><a href=\"https://example.org/start\">新手要闻</a><!--EndFragment-->";
        const qint64 copied = store.add(edge, kStart + 1);

        ClipModel model(&store);
        model.setRows(store.find({}), {});
        const auto role = [&](qint64 id, int which) { return model.data(model.index(model.rowOf(id)), which).toString(); };
        QCOMPARE(role(read, ClipModel::TitleRole), readAddress);
        QCOMPARE(role(read, ClipModel::SpokenRole), readAddress);
        QVERIFY(!role(read, ClipModel::DetailRole).contains(u"example.com"_s)); // the address says it already
        QCOMPARE(role(copied, ClipModel::TitleRole), edgeAddress);

        // The search does not find what no row shows.
        ClipFilter filter;
        filter.query = u"要闻"_s;
        QVERIFY(store.find(filter).empty());
        filter.query = u"news"_s;
        QCOMPARE(store.find(filter).size(), std::size_t(1));

        // On again: the titles known are still there.
        store.setLinkTitles(true);
        filter.query = u"要闻"_s;
        QCOMPARE(store.find(filter).size(), std::size_t(2));
        model.setRows(store.find({}), {});
        QCOMPARE(role(read, ClipModel::TitleRole), u"今日要闻"_s);
        QCOMPARE(role(copied, ClipModel::TitleRole), u"新手要闻"_s);
    }

    void manyEntries()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.setLimits({0, 0}, kStart); // no limit on the number
        ClipModel model(&store);
        constexpr int n = 4000;
        for (int i = 0; i < n; ++i)
            store.add(text(u"条目 %1"_s.arg(i)), kStart + i);
        model.setRows(store.find({}), {});
        QCOMPARE(model.count(), n);
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(model.selectListed(false), n);
        QVERIFY2(timer.elapsed() < 500, qPrintable(u"selecting took %1 ms"_s.arg(timer.elapsed())));
        QCOMPARE(model.selectedCount(), n);
        timer.restart();
        const std::vector<qint64> ids = model.listedIds(false);
        std::vector<ClipRecord> removed = store.remove(ids);
        model.setRows(store.find({}), {});
        QVERIFY2(timer.elapsed() < 5000, qPrintable(u"deleting took %1 ms"_s.arg(timer.elapsed())));
        QCOMPARE(model.count(), 0);
        QCOMPARE(model.selectedCount(), 0);
        store.restore(std::move(removed));
        model.setRows(store.find({}), {});
        QCOMPARE(model.count(), n);
    }

    // A history of tens of thousands, one imported from Ditto: picking a row
    // with Ctrl or Shift held stopped the whole program for seconds (官网反馈
    // dcc3b147), each pick looking every listed entry up in the whole history
    // again; so did what was done to many picked ones at once.
    void picksInALongHistoryStayQuick()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.setLimits({0, 0}, kStart);
        constexpr int n = 30'000;
        std::vector<ClipImportItem> items(n);
        for (int i = 0; i < n; ++i) {
            items[static_cast<std::size_t>(i)].text = u"条目 %1"_s.arg(i);
            items[static_cast<std::size_t>(i)].created = items[static_cast<std::size_t>(i)].used = kStart - 1000 - i;
        }
        QCOMPARE(store.importClips(std::move(items), u"Ditto"_s).added, n);
        store.add(text(u"刚复制的"_s), kStart);
        ClipModel model(&store);
        model.setRows(store.find({}), {});
        QCOMPARE(model.count(), n + 1);

        QElapsedTimer timer;
        timer.start();
        model.toggle(3); // Ctrl+click
        QCOMPARE(model.keptLeft(), 0); // read again by the page on every pick
        model.selectRange(3, 40, true); // Shift+click
        QCOMPARE(model.keptLeft(), 0);
        QCOMPARE(model.selection().size(), std::size_t(38));
        QVERIFY2(timer.elapsed() < 200, qPrintable(u"picking took %1 ms"_s.arg(timer.elapsed())));

        // Shift up from the end, then extend an overlapping range down.
        // The original paste order must survive, even for the overlap.
        timer.restart();
        model.selectRange(n, 2, false);
        model.selectRange(0, n, true);
        const qint64 rangeUs = timer.nsecsElapsed() / 1000;
        qInfo("30001-row reverse and overlapping selections: %lld us", rangeUs);
        QCOMPARE(model.selectedCount(), n + 1);
        const auto order = [&](int row) { return model.data(model.index(row), ClipModel::OrderRole).toInt(); };
        QCOMPARE(order(n), 1);
        QCOMPARE(order(2), n - 1);
        QCOMPARE(order(0), n);
        QCOMPARE(order(1), n + 1);
        QCOMPARE(model.keptLeft(), 0);

        // All of them picked, out of their group, listed again.
        timer.restart();
        QCOMPARE(model.selectListed(true), n + 1);
        std::vector<qint64> ids;
        for (const Clip* c : model.selection())
            ids.push_back(c->id);
        QCOMPARE(ids.size(), std::size_t(n + 1));
        store.setGroup(ids, 0);
        model.setRows(store.find({}), {});
        QCOMPARE(model.selectedCount(), n + 1);
        QCOMPARE(model.listedIds(false).size(), std::size_t(n + 1));
        QVERIFY2(timer.elapsed() < 1000, qPrintable(u"all of them took %1 ms"_s.arg(timer.elapsed())));
    }

    void batchFilterRemovalsAndInsertions()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.setLimits({0, 0}, kStart);
        ClipModel model(&store);
        constexpr int n = 300;
        for (int i = 0; i < n; ++i) {
            const bool keep = (i >= 20 && i < 35) || (i >= 120 && i < 140) || (i >= 250 && i < 260);
            store.add(text(keep ? u"keep_%1"_s.arg(i) : u"drop_%1"_s.arg(i)), kStart + i);
        }
        const std::vector<int> all = store.find({});
        model.setRows(all, {});
        QCOMPARE(model.count(), n);

        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);

        // Narrow to 3 disjoint kept blocks -> 4 contiguous removed runs (not 255 single-row signals).
        const std::vector<int> kept = store.find({ClipFilter::Category::All, 0, u"keep_"_s});
        QCOMPARE(static_cast<int>(kept.size()), 45);
        model.setRows(kept, u"keep_"_s);
        QCOMPARE(reset.size(), 0);
        QCOMPARE(model.count(), 45);
        QCOMPARE(removed.size(), 4);
        QCOMPARE(inserted.size(), 0);
        for (int i = 0; i < 45; ++i)
            QCOMPARE(model.idAt(i), store.clips()[static_cast<std::size_t>(kept[static_cast<std::size_t>(i)])].id);

        // Expand back to all 300 rows -> 4 contiguous inserted runs (not 255 single-row signals).
        model.setRows(all, {});
        QCOMPARE(reset.size(), 0);
        QCOMPARE(model.count(), n);
        QCOMPARE(inserted.size(), 4);
        for (int i = 0; i < n; ++i)
            QCOMPARE(model.idAt(i), store.clips()[static_cast<std::size_t>(all[static_cast<std::size_t>(i)])].id);
    }

    void whenFormattingAndRowCacheInvalidation()
    {
        // Relative & calendar formatting matches QDateTime/QLocale across all buckets.
        const QDateTime nowDt(QDate(2026, 6, 15), QTime(14, 30, 0), QTimeZone::LocalTime);
        const qint64 now = nowDt.toMSecsSinceEpoch();
        QCOMPARE(ClipModel::when(now - 10'000, now), u"刚刚"_s);
        QCOMPARE(ClipModel::when(now - 15LL * 60 * 1000, now), u"15 分钟前"_s);
        const QDateTime earlierToday(QDate(2026, 6, 15), QTime(8, 5, 0), QTimeZone::LocalTime);
        QCOMPARE(ClipModel::when(earlierToday.toMSecsSinceEpoch(), now), u"08:05"_s);
        const QDateTime yest(QDate(2026, 6, 14), QTime(21, 7, 0), QTimeZone::LocalTime);
        QCOMPARE(ClipModel::when(yest.toMSecsSinceEpoch(), now), u"昨天 21:07"_s);
        const QDateTime sameYear(QDate(2026, 3, 9), QTime(12, 0, 0), QTimeZone::LocalTime);
        QCOMPARE(ClipModel::when(sameYear.toMSecsSinceEpoch(), now), u"3月9日"_s);
        const QDateTime prevYear(QDate(2025, 11, 4), QTime(12, 0, 0), QTimeZone::LocalTime);
        QCOMPARE(ClipModel::when(prevYear.toMSecsSinceEpoch(), now), u"2025年11月4日"_s);

        // Cached display roles stay accurate across highlight changes, pageRead, and direct masking.
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(now));
        ClipModel model(&store);
        const qint64 idPlain = store.add(text(u"a < b & c \"d\" > e"_s), now - 5000);
        const qint64 idLink = store.add(text(u"https://example.org/docs"_s), now - 4000);
        model.setRows(store.find({}), {});

        const auto rowOf = [&](qint64 id) { return model.index(model.rowOf(id)); };
        // Special HTML chars are escaped even with no query; plain text avoids unnecessary work.
        QCOMPARE(model.data(rowOf(idPlain), ClipModel::TitleRole).toString(), u"a &lt; b &amp; c &quot;d&quot; &gt; e"_s);
        QCOMPARE(model.data(rowOf(idPlain), ClipModel::SpokenRole).toString(), u"a < b & c \"d\" > e"_s);

        // Highlight color/weight updates invalidate cached title HTML.
        model.setRows(store.find({ClipFilter::Category::All, 0, u"docs"_s}), u"docs"_s);
        model.setHighlightColor(QColor(u"#112233"_s));
        QVERIFY(model.data(rowOf(idLink), ClipModel::TitleRole).toString().contains(u"#112233"_s));
        model.setHighlightColor(QColor(u"#445566"_s));
        QVERIFY(model.data(rowOf(idLink), ClipModel::TitleRole).toString().contains(u"#445566"_s));
        model.setHighlightWeight(400);
        QVERIFY(!model.data(rowOf(idLink), ClipModel::TitleRole).toString().contains(u"<b>"_s));
        model.setHighlightWeight(700);
        QVERIFY(model.data(rowOf(idLink), ClipModel::TitleRole).toString().contains(u"<b>"_s));

        // pageRead evicts the per-id cache entry so updated title & detail appear immediately.
        model.setRows(store.find({}), {});
        QCOMPARE(model.data(rowOf(idLink), ClipModel::TitleRole).toString(), u"https://example.org/docs"_s);
        QVERIFY(store.setPage(idLink, u"Docs Title"_s, {}));
        model.pageRead(idLink);
        QCOMPARE(model.data(rowOf(idLink), ClipModel::TitleRole).toString(), u"Docs Title"_s);
        QVERIFY(model.data(rowOf(idLink), ClipModel::DetailRole).toString().contains(u"example.org"_s));

        // Direct store masking bypasses cached title/detail.
        store.setMasked(std::array {idLink}, true);
        QVERIFY(!model.data(rowOf(idLink), ClipModel::TitleRole).toString().contains(u"Docs Title"_s));
        QVERIFY(model.data(rowOf(idLink), ClipModel::DetailRole).toString().contains(u"已遮住"_s));
    }

    // GitHub #781: AfterPinnedRole marks only the boundary right after the
    // promoted leading pinned rows (even when capped and another pinned item
    // remains in chronological order below).
    void afterPinnedSeparatorMatchesPromotedLeadingCount()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(1'700'000'000'000ll));
        for (int i = 1; i <= 4; ++i) {
            const qint64 id = store.add(text(u"固定条目 %1"_s.arg(i)), 1'700'000'000'000ll + i);
            store.setGroup(std::span(&id, 1), ClipStore::kPinned);
        }
        store.add(text(u"普通条目 1"_s), 1'700'000'000'010ll);

        ClipModel model(&store);
        int leading = 0;
        const auto rows = store.find({ClipFilter::Category::All, 0, u"条目"_s, false}, &leading);
        QCOMPARE(leading, ClipStore::kSearchPinnedPromoted);
        model.setOrdering(leading, ClipModel::Movable::None);
        model.setRows(rows, u"条目"_s);
        QCOMPARE(model.count(), 5);
        for (int r = 0; r < model.count(); ++r)
            QCOMPARE(model.data(model.index(r), ClipModel::AfterPinnedRole).toBool(), r == leading);
    }

    // GitHub #846: switching from "固定" (38 old rows at the end of a large
    // history) back to "全部" (10,000 rows), or toggling a heavily scattered
    // filter, must reset cleanly instead of emitting thousands of insert/remove
    // batches or flooding ListView with thousands of delegates.
    void switchingFromOldPinnedToAllDoesNotFloodDelegates()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.setLimits({0, 0}, kStart);
        constexpr int total = 10'000;
        constexpr int pinnedCount = 38;
        std::vector<ClipImportItem> items(total);
        for (int i = 0; i < total; ++i) {
            items[static_cast<std::size_t>(i)].text = (i % 3 == 0 ? u"alpha_%1"_s : u"beta_%1"_s).arg(i);
            items[static_cast<std::size_t>(i)].created = items[static_cast<std::size_t>(i)].used = kStart - i;
        }
        QCOMPARE(store.importClips(std::move(items), u"CopyQ"_s).added, total);
        // Pin the oldest 38 entries (at the very end of the newest-first list).
        std::vector<qint64> oldestPinned;
        oldestPinned.reserve(pinnedCount);
        const auto& clips = store.clips();
        for (int i = total - pinnedCount; i < total; ++i)
            oldestPinned.push_back(clips[static_cast<std::size_t>(i)].id);
        store.setGroup(oldestPinned, ClipStore::kPinned);

        ClipModel model(&store);
        const std::vector<int> pinnedRows = store.find({ClipFilter::Category::Group, ClipStore::kPinned, {}});
        const std::vector<int> allRows = store.find({});
        const std::vector<int> alphaRows = store.find({ClipFilter::Category::All, 0, u"alpha_"_s});
        QCOMPARE(static_cast<int>(pinnedRows.size()), pinnedCount);
        QCOMPARE(static_cast<int>(allRows.size()), total);

        model.setRows(pinnedRows, {});

        QQmlEngine engine;
        engine.rootContext()->setContextProperty(u"clipModel"_s, &model);
        QQmlComponent component(&engine);
        component.setData(QByteArray(
            "import QtQuick\n"
            "Item {\n"
            "    width: 420; height: 480\n"
            "    property int made: 0\n"
            "    property alias list: list\n"
            "    ListView {\n"
            "        id: list\n"
            "        anchors.fill: parent\n"
            "        model: clipModel\n"
            "        reuseItems: true\n"
            "        delegate: Item { width: 400; height: 40; Component.onCompleted: made++ }\n"
            "    }\n"
            "}\n"),
            QUrl(u"qrc:/tst_clipselect_pinned_to_all.qml"_s));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root != nullptr, qPrintable(component.errorString()));
        QObject* list = root->property("list").value<QObject*>();
        QVERIFY(list != nullptr);
        QMetaObject::invokeMethod(list, "forceLayout");
        root->setProperty("made", 0);

        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);

        QElapsedTimer timer;
        timer.start();
        model.setRows(allRows, {});
        list->setProperty("currentIndex", 0);
        QMetaObject::invokeMethod(list, "positionViewAtBeginning");
        QMetaObject::invokeMethod(list, "forceLayout");
        const qint64 switchMs = timer.elapsed();
        const int made = root->property("made").toInt();
        QVERIFY2(reset.size() == 1 && inserted.isEmpty(),
            qPrintable(u"expected single modelReset on massive pinned->all switch, got reset=%1 inserted=%2"_s
                           .arg(reset.size()).arg(inserted.size())));
        QVERIFY2(made < 60, qPrintable(u"created %1 delegates (expected < 60)"_s.arg(made)));
        QVERIFY2(switchMs < 300, qPrintable(u"pinned->all took %1 ms"_s.arg(switchMs)));

        // Heavily scattered filter (~3,334 disjoint runs) must reset in O(N) instead
        // of emitting thousands of remove/insert signals.
        reset.clear();
        removed.clear();
        inserted.clear();
        timer.restart();
        model.setRows(alphaRows, u"alpha_"_s);
        model.setRows(allRows, {});
        const qint64 scatterMs = timer.elapsed();
        QCOMPARE(reset.size(), 2);
        QCOMPARE(removed.size(), 0);
        QCOMPARE(inserted.size(), 0);
        QVERIFY2(scatterMs < 300, qPrintable(u"scattered filter round-trip took %1 ms"_s.arg(scatterMs)));
    }

    // GitHub #846: probing local files must not block the GUI thread synchronously
    // on GetFileAttributesExW; the first read returns optimistic defaults and the
    // background worker emits dataChanged once disk metadata arrives.
    void localFileProbeRunsAsynchronously()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString gonePath = QDir::toNativeSeparators(dir.filePath(u"gone.txt"_s));
        const QString presentPath = QDir::toNativeSeparators(dir.filePath(u"present.png"_s));
        {
            QFile f(presentPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("placeholder");
        }
        ClipStore store(dir.filePath(u"history"_s));
        QVERIFY(store.open(kStart));
        store.add(ClipCapture {.kind = ClipKind::Files, .text = gonePath}, kStart);
        store.add(ClipCapture {.kind = ClipKind::Files, .text = presentPath}, kStart + 1);

        ClipModel model(&store);
        model.setRows(store.find({}), {});
        QSignalSpy changed(&model, &ClipModel::dataChanged);

        // First read returns optimistic non-missing defaults without blocking.
        QCOMPARE(model.data(model.index(1), ClipModel::MissingRole).toBool(), false);
        QCOMPARE(model.data(model.index(0), ClipModel::ImageRole).toString(), QString());

        // Background worker probes both paths and notifies the rows.
        QTRY_COMPARE(model.data(model.index(1), ClipModel::MissingRole).toBool(), true);
        QTRY_VERIFY(!model.data(model.index(0), ClipModel::ImageRole).toString().isEmpty());
        QVERIFY(changed.size() >= 2);
        QVERIFY(model.data(model.index(1), ClipModel::DetailRole).toString().contains(u"已不存在"_s));

        // Cached probes survive setRows() resets without re-flickering to empty.
        const QString thumb = model.data(model.index(0), ClipModel::ImageRole).toString();
        model.setRows(store.find({}), {}, true);
        QCOMPARE(model.data(model.index(0), ClipModel::ImageRole).toString(), thumb);
        QCOMPARE(model.data(model.index(1), ClipModel::MissingRole).toBool(), true);
        const ClipModel::FileProbe probe = model.fileProbe(presentPath, model.idAt(0));
        QVERIFY(probe.ready && probe.exists && !probe.isDir);
        QCOMPARE(probe.size, qint64(11));
    }

    // m_storeRows must stay aligned with m_store->clips() even when an entry in
    // another category shifts store indexes while the listed IDs stay identical.
    void storeRowsStayAlignedWhenUnlistedEntriesShiftStore()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const qint64 p1 = store.add(text(u"固定甲"_s), kStart);
        const qint64 p2 = store.add(text(u"固定乙"_s), kStart + 1);
        store.setGroup(std::array {p1, p2}, ClipStore::kPinned);

        ClipModel model(&store);
        const ClipFilter pinnedFilter {ClipFilter::Category::Group, ClipStore::kPinned, {}};
        model.setRows(store.find(pinnedFilter), {});
        QCOMPARE(model.count(), 2);
        // Group tab lists entries in the group's own order; capture their initial texts.
        const QString first0 = model.data(model.index(0), ClipModel::SpokenRole).toString();
        const QString second0 = model.data(model.index(1), ClipModel::SpokenRole).toString();
        QVERIFY((first0 == u"固定甲"_s && second0 == u"固定乙"_s) || (first0 == u"固定乙"_s && second0 == u"固定甲"_s));

        // Add unlisted entries at the front of the store, shifting p1/p2's store indexes.
        store.add(text(u"新普通1"_s), kStart + 10);
        store.add(text(u"新普通2"_s), kStart + 11);
        model.setRows(store.find(pinnedFilter), {});
        QCOMPARE(model.count(), 2);
        QCOMPARE(model.data(model.index(0), ClipModel::SpokenRole).toString(), first0);
        QCOMPARE(model.data(model.index(1), ClipModel::SpokenRole).toString(), second0);

        // Pin one more while store indexes shift again; every row must still read its own text.
        const qint64 p3 = store.add(text(u"固定丙"_s), kStart + 20);
        store.setGroup(std::span(&p3, 1), ClipStore::kPinned);
        store.add(text(u"新普通3"_s), kStart + 21);
        model.setRows(store.find(pinnedFilter), {});
        QCOMPARE(model.count(), 3);
        QStringList shown;
        for (int i = 0; i < 3; ++i)
            shown.append(model.data(model.index(i), ClipModel::SpokenRole).toString());
        QVERIFY(shown.contains(u"固定甲"_s) && shown.contains(u"固定乙"_s) && shown.contains(u"固定丙"_s));
    }

    // Measure 57,601-row setRows() (same, reset, single prepend) without hash rebuilds.
    void largeHistorySetRowsStaysFast()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.setLimits({0, 0}, kStart);
        constexpr int total = 57'601;
        std::vector<ClipImportItem> items(total);
        for (int i = 0; i < total; ++i) {
            items[static_cast<std::size_t>(i)].text = u"条目_%1"_s.arg(i);
            items[static_cast<std::size_t>(i)].created = items[static_cast<std::size_t>(i)].used = kStart - i;
        }
        QCOMPARE(store.importClips(std::move(items), u"CopyQ"_s).added, total);
        const std::vector<int> all = store.find({});

        ClipModel model(&store);
        QElapsedTimer timer;
        timer.start();
        model.setRows(all, {}, true);
        const qint64 resetMs = timer.elapsed();
        timer.restart();
        model.setRows(all, {}, false);
        const qint64 sameMs = timer.elapsed();
        store.add(text(u"最新一条"_s), kStart + 100);
        const std::vector<int> withOne = store.find({});
        timer.restart();
        model.setRows(withOne, {}, false);
        const qint64 prependMs = timer.elapsed();
        qInfo("57601-row ClipModel::setRows: reset=%lld ms, same=%lld ms, prepend1=%lld ms",
            resetMs, sameMs, prependMs);
        QCOMPARE(model.count(), total + 1);
        QCOMPARE(model.data(model.index(0), ClipModel::SpokenRole).toString(), u"最新一条"_s);
        QCOMPARE(model.data(model.index(total), ClipModel::SpokenRole).toString(), u"条目_57600"_s);
        QVERIFY2(resetMs < 50 && sameMs < 50 && prependMs < 50,
            qPrintable(u"57601-row setRows too slow: reset=%1 same=%2 prepend=%3"_s
                           .arg(resetMs).arg(sameMs).arg(prependMs)));
    }

    // Same-length replacements (oldMid == newMid == 1) and capacity evictions
    // ([A, B, C] -> [X, A, B]) must not be mistaken for a single-row move:
    // calling beginMoveRows(i, i, i+1) fails without pushing onto Qt's change
    // stack, so an unchecked endMoveRows() pops out-of-bounds memory and crashes.
    void sameLengthReplacementAndEvictionDoNotMisuseMove()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.setLimits({3, 0}, kStart);

        const qint64 a = store.add(text(u"条目甲"_s), kStart + 1);
        const qint64 b = store.add(text(u"条目乙"_s), kStart + 2);
        const qint64 c = store.add(text(u"条目丙"_s), kStart + 3);
        ClipModel model(&store);
        model.setRows(store.find({}), {});
        QCOMPARE(model.count(), 3);
        QCOMPARE(model.idAt(0), c);
        QCOMPARE(model.idAt(1), b);
        QCOMPARE(model.idAt(2), a);

        QSignalSpy moved(&model, &QAbstractItemModel::rowsMoved);
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        QPersistentModelIndex keepB(model.index(1));
        QPersistentModelIndex keepA(model.index(2));

        // 1. Single-slot replacement (oldMid == newMid == 1): [c, b, a] -> [d, b, a].
        QCOMPARE(store.remove(std::span(&c, 1)).size(), std::size_t(1));
        const qint64 d = store.add(text(u"条目丁"_s), kStart + 4);
        model.setRows(store.find({}), {});
        QCOMPARE(moved.size(), 0);
        QCOMPARE(reset.size(), 0);
        QCOMPARE(model.count(), 3);
        QCOMPARE(model.idAt(0), d);
        QCOMPARE(model.idAt(1), b);
        QCOMPARE(model.idAt(2), a);
        QCOMPARE(model.data(model.index(0), ClipModel::SpokenRole).toString(), u"条目丁"_s);
        QVERIFY(keepB.isValid() && keepB.row() == 1);
        QVERIFY(keepA.isValid() && keepA.row() == 2);

        // 2. Single-entry list replaced in place ([only] -> [other]).
        ClipModel single(&store);
        const std::vector<int> allNow = store.find({});
        single.setRows({allNow[0]}, {});
        QPersistentModelIndex keepSingle(single.index(0));
        QSignalSpy singleMoved(&single, &QAbstractItemModel::rowsMoved);
        single.setRows({allNow[1]}, {});
        QCOMPARE(singleMoved.size(), 0);
        QCOMPARE(single.count(), 1);
        QCOMPARE(single.idAt(0), b);
        QCOMPARE(single.data(single.index(0), ClipModel::SpokenRole).toString(), u"条目乙"_s);
        QVERIFY(!keepSingle.isValid());

        // 3. Capacity eviction: new entry prepended, oldest evicted ([d, b, a] -> [e, d, b]).
        const qint64 e = store.add(text(u"条目戊"_s), kStart + 5);
        model.setRows(store.find({}), {});
        QCOMPARE(moved.size(), 0);
        QCOMPARE(model.count(), 3);
        QCOMPARE(model.idAt(0), e);
        QCOMPARE(model.idAt(1), d);
        QCOMPARE(model.idAt(2), b);
        QCOMPARE(model.data(model.index(0), ClipModel::SpokenRole).toString(), u"条目戊"_s);
        QCOMPARE(model.data(model.index(1), ClipModel::SpokenRole).toString(), u"条目丁"_s);
        QCOMPARE(model.data(model.index(2), ClipModel::SpokenRole).toString(), u"条目乙"_s);

        // 4. Reverse shift replacement: [e, d, b] -> [d, b, f] (oldest shifted up, new at tail).
        const std::vector<int> cur = store.find({});
        const qint64 f = store.add(text(u"条目己"_s), kStart + 6); // store now [f, e, d]
        Q_UNUSED(f);
        const std::vector<int> afterF = store.find({}); // [f, e, d]
        // Show [e, d] then shift to [d, f] (same length 2, head dropped, new appended).
        ClipModel shifted(&store);
        shifted.setRows({afterF[1], afterF[2]}, {}); // [e, d]
        QSignalSpy shiftedMoved(&shifted, &QAbstractItemModel::rowsMoved);
        shifted.setRows({afterF[2], afterF[0]}, {}); // [d, f]
        QCOMPARE(shiftedMoved.size(), 0);
        QCOMPARE(shifted.count(), 2);
        QCOMPARE(shifted.idAt(0), d);
        QCOMPARE(shifted.idAt(1), f);
        QCOMPARE(shifted.data(shifted.index(0), ClipModel::SpokenRole).toString(), u"条目丁"_s);
        QCOMPARE(shifted.data(shifted.index(1), ClipModel::SpokenRole).toString(), u"条目己"_s);

        // 5. Genuine single-row moves (up, down, and 2-row swap) still emit rowsMoved,
        // and data() stays aligned with the pre-move order during rowsAboutToBeMoved.
        store.setLimits({0, 0}, kStart);
        ClipModel moveModel(&store);
        moveModel.setRows(store.find({}), {}); // [f, e, d]
        QSignalSpy trueMoved(&moveModel, &QAbstractItemModel::rowsMoved);
        QSignalSpy trueReset(&moveModel, &QAbstractItemModel::modelReset);
        QStringList duringMove;
        QObject::connect(&moveModel, &QAbstractItemModel::rowsAboutToBeMoved, &moveModel, [&] {
            duringMove.clear();
            for (int r = 0; r < moveModel.count(); ++r)
                duringMove.append(moveModel.data(moveModel.index(r), ClipModel::SpokenRole).toString());
        });
        // Move d (row 2) up to row 0 by touching it (and add an unlisted pinned/other shift via touch).
        store.touch(d, kStart + 10); // store now [d, f, e]
        moveModel.setRows(store.find({}), {});
        QCOMPARE(trueMoved.size(), 1);
        QCOMPARE(trueReset.size(), 0);
        QCOMPARE(duringMove, (QStringList {u"条目己"_s, u"条目戊"_s, u"条目丁"_s}));
        QCOMPARE(moveModel.idAt(0), d);
        QCOMPARE(moveModel.idAt(1), f);
        QCOMPARE(moveModel.idAt(2), e);

        // Move d (row 0) down to row 2.
        const std::vector<int> nowRows = store.find({}); // [d, f, e]
        moveModel.setRows({nowRows[1], nowRows[2], nowRows[0]}, {}); // [f, e, d]
        QCOMPARE(trueMoved.size(), 2);
        QCOMPARE(trueReset.size(), 0);
        QCOMPARE(duringMove, (QStringList {u"条目丁"_s, u"条目己"_s, u"条目戊"_s}));
        QCOMPARE(moveModel.idAt(0), f);
        QCOMPARE(moveModel.idAt(1), e);
        QCOMPARE(moveModel.idAt(2), d);

        // 2-row swap: [f, e] -> [e, f].
        moveModel.setRows({nowRows[1], nowRows[2]}, {}, true); // [f, e]
        trueMoved.clear();
        trueReset.clear();
        moveModel.setRows({nowRows[2], nowRows[1]}, {}); // [e, f]
        QCOMPARE(trueMoved.size(), 1);
        QCOMPARE(trueReset.size(), 0);
        QCOMPARE(moveModel.idAt(0), e);
        QCOMPARE(moveModel.idAt(1), f);
    }
};

QTEST_MAIN(ClipSelectTest)
#include "tst_clipselect.moc"
