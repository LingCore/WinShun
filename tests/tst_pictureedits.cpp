// picture_edit (a plugin lends a picture to the annotation editor): what a
// call may ask for, whose edit is whose, and how the result is written.
#include "PictureEdits.h"

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace ws::pictureedit;

class TestPictureEdits : public QObject {
    Q_OBJECT

private:
    static void touch(const QString& path, const QByteArray& bytes = "x")
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(bytes);
    }

private slots:
    void whatACallMayAskFor()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString data = QDir(temp.path()).filePath(u"me.data"_s);
        const QString other = QDir(temp.path()).filePath(u"other.data"_s);
        touch(data + u"/cache/step 一.png"_s);
        touch(data + u"/docs/step.wsedit"_s);
        touch(data + u"/photo.webp"_s);
        touch(other + u"/theirs.png"_s);
        QString error;

        // The least: a picture; it is the result too, and no project is written.
        auto plain = plan({{u"file"_s, QDir::toNativeSeparators(data + u"/cache/step 一.png"_s)}}, data, &error);
        QVERIFY2(plain.has_value(), qPrintable(error));
        QCOMPARE(plain->result, plain->file);
        QVERIFY(plain->project.isEmpty() && plain->resultProject.isEmpty());

        // With a project: it is written back where it was unless another place is named.
        auto withProject = plan({{u"file"_s, data + u"/cache/step 一.png"_s}, {u"project"_s, data + u"/docs/step.wsedit"_s}}, data, &error);
        QVERIFY2(withProject.has_value(), qPrintable(error));
        QCOMPARE(withProject->resultProject, withProject->project);
        auto elsewhere = plan({{u"file"_s, data + u"/cache/step 一.png"_s}, {u"project"_s, data + u"/docs/step.wsedit"_s},
                                  {u"result"_s, data + u"/cache/new/step-2.PNG"_s}, {u"resultProject"_s, data + u"/docs/new.wsedit"_s}},
            data, &error);
        QVERIFY2(elsewhere.has_value(), qPrintable(error));
        QCOMPARE(elsewhere->result, data + u"/cache/new/step-2.PNG"_s); // need not exist yet
        // A project only for the result: a picture that had none gets one.
        auto fresh = plan({{u"file"_s, data + u"/cache/step 一.png"_s}, {u"resultProject"_s, data + u"/docs/made.wsedit"_s}}, data, &error);
        QVERIFY2(fresh.has_value(), qPrintable(error));
        QVERIFY(fresh->project.isEmpty());

        // A format this does not write needs a result that it does.
        QVERIFY(!plan({{u"file"_s, data + u"/photo.webp"_s}}, data, &error));
        QVERIFY(error.contains(u"result"_s));
        QVERIFY(plan({{u"file"_s, data + u"/photo.webp"_s}, {u"result"_s, data + u"/photo.jpg"_s}}, data, &error).has_value());

        // Refused: nothing, a file that is not there, another plugin's, a way out of the folder, a relative path.
        QVERIFY(!plan({}, data, &error));
        QVERIFY(!plan({{u"file"_s, data + u"/cache/none.png"_s}}, data, &error));
        QVERIFY(!plan({{u"file"_s, other + u"/theirs.png"_s}}, data, &error));
        QVERIFY(!plan({{u"file"_s, data + u"/../other.data/theirs.png"_s}}, data, &error));
        QVERIFY(!plan({{u"file"_s, u"cache/step.png"_s}}, data, &error));
        QVERIFY(!plan({{u"file"_s, data + u"/cache/step 一.png"_s}, {u"result"_s, other + u"/out.png"_s}}, data, &error));
        QVERIFY(!plan({{u"file"_s, data + u"/cache/step 一.png"_s}, {u"project"_s, other + u"/theirs.png"_s}}, data, &error));
        QVERIFY(!plan({{u"file"_s, data + u"/cache/step 一.png"_s}, {u"resultProject"_s, temp.path() + u"/x.wsedit"_s}}, data, &error));
        QVERIFY(!plan({{u"file"_s, data + u"/cache/step 一.png"_s}, {u"resultProject"_s, data + u"/cache/STEP 一.png"_s}}, data, &error));
        QVERIFY(!plan({{u"file"_s, data + u"/cache/step 一.png"_s}}, QString(), &error)); // a plugin with no data folder
    }

    void whoseEditIsWhose()
    {
        Sessions sessions;
        const QString a = sessions.begin({u"wei.steps"_s, u"winshun.capture"_s, u"a.png"_s, {}});
        const QString b = sessions.begin({u"wei.steps"_s, u"winshun.capture"_s, u"b.png"_s, {}});
        const QString c = sessions.begin({u"other"_s, u"winshun.capture"_s, u"c.png"_s, {}});
        QVERIFY(a != b && b != c && !a.isEmpty());
        // Only the plugin it was given to finishes an edit, and only once.
        QVERIFY(!sessions.take(a, u"wei.steps"_s));
        QVERIFY(!sessions.take(u"nope"_s, u"winshun.capture"_s));
        const auto taken = sessions.take(a, u"winshun.capture"_s);
        QVERIFY(taken.has_value());
        QCOMPARE(taken->result, u"a.png"_s);
        QVERIFY(!sessions.take(a, u"winshun.capture"_s));
        // The lender ended: its edits are over, the others go on.
        const auto gone = sessions.takeOf(u"wei.steps"_s);
        QCOMPARE(gone.size(), size_t(1));
        QCOMPARE(gone[0].first, b);
        // The editor ended: every edit it had.
        const auto rest = sessions.takeOf(u"winshun.capture"_s);
        QCOMPARE(rest.size(), size_t(1));
        QCOMPARE(rest[0].second.owner, u"other"_s);
        QVERIFY(sessions.empty());
    }

    void theResultIsWritten()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QImage image(40, 30, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        for (int x = 0; x < 20; ++x)
            image.setPixelColor(x, 5, QColor(200, 30, 30));
        QString error;
        // PNG keeps the transparency, in a folder made for it.
        const QString png = temp.path() + u"/new/成品.png"_s;
        QVERIFY2(savePicture(image, png, &error), qPrintable(error));
        const QImage back(png);
        QCOMPARE(back.size(), image.size());
        QCOMPARE(back.pixelColor(30, 20).alpha(), 0);
        QCOMPARE(back.pixelColor(3, 5), QColor(200, 30, 30));
        // JPEG has none: what was transparent is white, not black.
        const QString jpg = temp.path() + u"/out.jpg"_s;
        QVERIFY2(savePicture(image, jpg, &error), qPrintable(error));
        QVERIFY(QImage(jpg).pixelColor(30, 20).lightness() > 240);
        // A result that cannot be written leaves the file there as it was.
        touch(temp.path() + u"/keep.png"_s, "old");
        QVERIFY(!savePicture(QImage(), temp.path() + u"/keep.png"_s, &error));
        QVERIFY(!savePicture(image, temp.path() + u"/keep.gif"_s, &error));
        QFile keep(temp.path() + u"/keep.png"_s);
        QVERIFY(keep.open(QIODevice::ReadOnly));
        QCOMPARE(keep.readAll(), QByteArray("old"));
        // The project: the bytes as given, over the old ones.
        const QString project = temp.path() + u"/docs/step.wsedit"_s;
        QVERIFY2(saveBytes("first", project, &error), qPrintable(error));
        QVERIFY2(saveBytes("second, longer", project, &error), qPrintable(error));
        QFile read(project);
        QVERIFY(read.open(QIODevice::ReadOnly));
        QCOMPARE(read.readAll(), QByteArray("second, longer"));
    }
};

QTEST_MAIN(TestPictureEdits)
#include "tst_pictureedits.moc"
