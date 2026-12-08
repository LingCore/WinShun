#include "ClipboardDisplayProtocol.h"
#include "DisplayProfile.h"
#include "DisplayRows.h"

#include <QSignalSpy>
#include <QtTest>

using namespace ws::clipdisplay;
using namespace Qt::StringLiterals;

class ClipboardDisplayTest : public QObject {
    Q_OBJECT
private slots:
    void splitAtEveryBoundary()
    {
        const QJsonObject expected {{u"type"_s, u"state"_s}, {u"text"_s, u"图片\n完整文字\""_s}, {u"id"_s, 179}};
        const QByteArray bytes = frame(expected);
        for (int split = 0; split <= bytes.size(); ++split) {
            Decoder decoder;
            QJsonObject received;
            QVERIFY(decoder.append(QByteArrayView(bytes).first(split)));
            const bool complete = decoder.take(received);
            QCOMPARE(complete, split == bytes.size());
            QVERIFY(decoder.append(QByteArrayView(bytes).sliced(split)));
            if (!complete) QVERIFY(decoder.take(received));
            QCOMPARE(received, expected);
            QVERIFY(!decoder.take(received));
            QVERIFY(!decoder.failed());
        }
    }
    void coalescedFrames()
    {
        Decoder decoder;
        QVERIFY(decoder.append(frame({{u"sequence"_s, 1}}) + frame({{u"sequence"_s, 2}})));
        QJsonObject object;
        QVERIFY(decoder.take(object)); QCOMPARE(object.value(u"sequence"_s).toInt(), 1);
        QVERIFY(decoder.take(object)); QCOMPARE(object.value(u"sequence"_s).toInt(), 2);
        QVERIFY(!decoder.take(object)); QVERIFY(!decoder.failed());
    }
    void oversizedHeaderRejectedWithoutPayload()
    {
        QByteArray bytes(4, Qt::Uninitialized);
        qToLittleEndian<quint32>(kMaxFrame + 1, bytes.data());
        Decoder decoder;
        QVERIFY(!decoder.append(bytes));
        QVERIFY(decoder.failed());
        QVERIFY(!decoder.append(frame({{u"type"_s, u"ready"_s}})));
    }
    void malformedAndNonObjectRejected()
    {
        for (const QByteArray payload : {QByteArray("[1,2]"), QByteArray("{broken"), QByteArray()}) {
            QByteArray bytes(4, Qt::Uninitialized);
            qToLittleEndian<quint32>(quint32(payload.size()), bytes.data());
            bytes += payload;
            Decoder decoder;
            QVERIFY(decoder.append(bytes));
            QJsonObject object;
            QVERIFY(!decoder.take(object));
            QVERIFY(decoder.failed());
        }
    }
    void outgoingAndBufferedLimit()
    {
        QVERIFY(frame({{u"text"_s, QString(int(kMaxFrame), u'x')}}).isEmpty());
        Decoder decoder;
        QVERIFY(!decoder.append(QByteArray(3 * kMaxFrame + 1, 'x')));
        QVERIFY(decoder.failed());
    }
    // GitHub #609: a history of 56,000 entries was sent to the display
    // whole. What is sent is the list's top and the rows around the one the
    // view asked for, however long the list.
    void onlySomeRowsAreSent()
    {
        QCOMPARE(spans(0, 0).head, Span {});
        QVERIFY(spans(0, 0).around.empty());
        QCOMPARE(spans(50, 0).head, (Span {0, 50}));
        QVERIFY(spans(50, 49).around.empty()); // all of a short list is its top
        const Spans top = spans(56'627, 0);
        QCOMPARE(top.head, (Span {0, kHeadRows}));
        QCOMPARE(top.around, (Span {kHeadRows, kRowsAfter})); // on from the top, no row twice
        const Spans deep = spans(56'627, 30'000);
        QCOMPARE(deep.head, (Span {0, kHeadRows}));
        QCOMPARE(deep.around, (Span {30'000 - kRowsBefore, 30'000 + kRowsAfter}));
        QCOMPARE(spans(56'627, 56'626).around, (Span {56'626 - kRowsBefore, 56'627}));
        QCOMPARE(spans(56'627, 1'000'000).around.to, 56'627); // a row past the end: the last
        QCOMPARE(spans(56'627, -5).around, top.around);
        for (const int wanted : {0, 100, 200, 5'000, 56'626}) {
            const Spans s = spans(56'627, wanted);
            QVERIFY((s.head.to - s.head.from) + (s.around.to - s.around.from) <= kMaxHeldRows);
            QVERIFY(s.around.empty() || s.around.from >= s.head.to);
        }
    }

    // The display's list: as long as the history's, holding what it was
    // sent; a row it does not hold reads as an empty entry and is asked for.
    void rowsNotHeldAreAskedFor()
    {
        const auto rows = [](int from, int to, const QString& mark = {}) {
            QJsonArray out;
            for (int i = from; i < to; ++i)
                out.append(QJsonObject {{u"clipId"_s, 1000 + i}, {u"title"_s, mark + QString::number(i)}, {u"order"_s, i == 3 ? 1 : 0},
                    {u"pinned"_s, false}});
            return out;
        };
        ws::DisplayRows list;
        const int title = list.roleNames().key("title");
        const int pinned = list.roleNames().key("pinned");
        QSignalSpy wanted(&list, &ws::DisplayRows::rowsWanted);
        QSignalSpy reset(&list, &QAbstractItemModel::modelReset);
        QSignalSpy changed(&list, &QAbstractItemModel::dataChanged);
        QSignalSpy counted(&list, &ws::DisplayRows::countChanged);

        QVERIFY(list.begin(56'627, 1, 1));
        QVERIFY(list.append(0, rows(0, kHeadRows)));
        QVERIFY(list.append(kHeadRows, rows(kHeadRows, kRowsAfter)));
        QVERIFY(list.commit());
        QCOMPARE(list.rowCount(), 56'627);
        QCOMPARE(list.count(), 56'627);
        QCOMPARE(list.selectedCount(), 1);
        QCOMPARE(reset.size(), 1);
        QCOMPARE(counted.size(), 1);
        QCOMPARE(list.data(list.index(5), title).toString(), u"5"_s);
        QCOMPARE(list.idAt(5), 1005);
        QVERIFY(list.isSelected(3) && !list.isSelected(4));
        QCoreApplication::processEvents();
        QCOMPARE(wanted.size(), 0); // far from the end of what it holds

        // A row it does not hold: an empty entry of the same kinds of values, asked for once.
        QCOMPARE(list.data(list.index(30'000), title), QVariant(QString()));
        QCOMPARE(list.data(list.index(30'000), pinned), QVariant(false));
        QCOMPARE(list.data(list.index(30'001), title), QVariant(QString()));
        QCOMPARE(list.idAt(30'000), 0);
        QVERIFY(!list.isSelected(30'000));
        QCOMPARE(wanted.size(), 0); // not from inside the read
        QCoreApplication::processEvents();
        QCOMPARE(wanted.size(), 1);
        QCOMPARE(wanted[0][0].toInt(), 30'000);

        // They come: the same list, so no view starts over; the rows newly held are told.
        const Span around = spans(56'627, 30'000).around;
        QVERIFY(list.begin(56'627, 1, 1));
        QVERIFY(list.append(0, rows(0, kHeadRows)));
        QVERIFY(list.append(around.from, rows(around.from, around.to)));
        QVERIFY(list.commit());
        QCOMPARE(reset.size(), 1);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(changed[0][0].toModelIndex().row(), around.from);
        QCOMPARE(changed[0][1].toModelIndex().row(), around.to - 1);
        QCOMPARE(list.data(list.index(30'000), title).toString(), u"30000"_s);
        QVERIFY(!list.held(kHeadRows + 5)); // what it held between the two is let go
        QCoreApplication::processEvents();
        QCOMPARE(wanted.size(), 1);

        // Near the end of what it holds, the next stretch is asked for ahead of the view.
        list.data(list.index(around.to - 10), title);
        QCoreApplication::processEvents();
        QCOMPARE(wanted.size(), 2);
        QCOMPARE(wanted[1][0].toInt(), around.to - 10 + kRowsAhead);

        // One row changed, nothing else: that row alone is told.
        changed.clear();
        QJsonArray edited = rows(around.from, around.to);
        QJsonObject one = edited[7].toObject();
        one.insert(u"title"_s, u"edited"_s);
        edited[7] = one;
        QVERIFY(list.begin(56'627, 1, 1));
        QVERIFY(list.append(0, rows(0, kHeadRows)));
        QVERIFY(list.append(around.from, edited));
        QVERIFY(list.commit());
        QCOMPARE(changed.size(), 1);
        QCOMPARE(changed[0][0].toModelIndex().row(), around.from + 7);
        QCOMPARE(changed[0][1].toModelIndex().row(), around.from + 7);

        // The list itself changed (an entry came): the views start over.
        QVERIFY(list.begin(56'628, 0, 2));
        QVERIFY(list.append(0, rows(0, kHeadRows, u"n"_s)));
        QVERIFY(list.commit());
        QCOMPARE(reset.size(), 2);
        QCOMPARE(list.count(), 56'628);
        QCOMPARE(list.selectedCount(), 0);
        QCOMPARE(list.data(list.index(0), title).toString(), u"n0"_s);

        // What may not be: rows past the end, a row twice, more than can be held, a list without its first row.
        QVERIFY(!list.begin(kMaxRows + 1, 0, 3));
        QVERIFY(!list.begin(10, 11, 3));
        QVERIFY(list.begin(10, 0, 3));
        QVERIFY(!list.append(5, rows(5, 11)));
        QVERIFY(list.append(5, rows(5, 10)));
        QVERIFY(!list.append(9, rows(9, 10)));
        QVERIFY(!list.commit()); // row 0 is not there
        QVERIFY(list.begin(56'627, 0, 3));
        QVERIFY(list.append(0, rows(0, kMaxHeldRows)));
        QVERIFY(!list.append(kMaxHeldRows, rows(kMaxHeldRows, kMaxHeldRows + 1)));
        QVERIFY(list.begin(0, 0, 4));
        QVERIFY(list.commit()); // an empty list
        QCOMPARE(list.rowCount(), 0);
    }

    // The display process is ended with its job and leaves its folder: the
    // next one removes it, and never the folder of one still running.
    void profileFoldersSwept()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QDir dir(root.path());
        const auto file = [&dir](const QString& name) {
            QFile made(dir.filePath(name));
            return made.open(QIODevice::WriteOnly) && made.write("x") == 1;
        };
        const QDateTime now = QDateTime::currentDateTimeUtc();
        QVERIFY(dir.mkpath(u"WinShun-display-killed"_s) && file(u"WinShun-display-killed/state.ini"_s));
        QVERIFY(dir.mkpath(u"WinShun-AbCdEf"_s)); // the second folder of versions up to 0.23
        QVERIFY(dir.mkpath(u"WinShun-InUse1"_s) && file(u"WinShun-InUse1/import.db"_s));
        QVERIFY(dir.mkpath(u"WinShun-preview-12345678"_s) && dir.mkpath(u"Other-display-1"_s));
        ws::DisplayProfile running(root.path());
        QVERIFY(running.isValid());
        QVERIFY(QFileInfo(running.path()).fileName().startsWith(u"WinShun-display-"));

        // Just made, no lock file in it yet: another process is about to take it.
        QCOMPARE(ws::DisplayProfile::sweep(root.path(), now), 0);
        QCOMPARE(dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 6);

        // A day on: what was left goes, what is in use or another's stays.
        QVERIFY(file(dir.relativeFilePath(running.path() + u"/state.ini"_s)));
        QCOMPARE(ws::DisplayProfile::sweep(root.path(), now.addDays(2)), 2);
        QVERIFY(!dir.exists(u"WinShun-display-killed"_s));
        QVERIFY(!dir.exists(u"WinShun-AbCdEf"_s));
        QVERIFY(dir.exists(u"WinShun-InUse1/import.db"_s));
        QVERIFY(dir.exists(u"WinShun-preview-12345678"_s) && dir.exists(u"Other-display-1"_s));
        QVERIFY(QFileInfo::exists(running.path() + u"/state.ini"_s));
        QVERIFY(running.isValid());
    }
    void profileFolderGoesWithItsOwner()
    {
        QTemporaryDir root;
        QString path;
        {
            const ws::DisplayProfile profile(root.path());
            QVERIFY(profile.isValid());
            path = profile.path();
        }
        QVERIFY(!QFileInfo::exists(path));
        QVERIFY(!ws::DisplayProfile(root.path() + u"/missing"_s).isValid());
    }
};

QTEST_GUILESS_MAIN(ClipboardDisplayTest)
#include "tst_clipboarddisplay.moc"
