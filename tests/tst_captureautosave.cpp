// Automatic screenshot saving (#853): action trigger matrix, off-GUI serial
// queue (unique filenames on rapid captures, format/template handling, clean
// drain on destruction) and error-stage diagnostics for unwritable folders.
#include "CaptureAutoSave.h"
#include "CaptureSession.h"

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMetaEnum>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>

#include <mutex>
#include <vector>

using namespace ws::capture;
using namespace Qt::StringLiterals;

class CaptureAutoSaveTest : public QObject {
    Q_OBJECT

private slots:
    // Auto-save runs only for capture outputs that produce a screenshot without
    // already writing a file (copy, pin, hang), never manual saves or OCR-only flows.
    void actionMatrix()
    {
        using Action = CaptureSession::Action;
        const QMetaEnum actions = QMetaEnum::fromType<Action>();
        const QList<Action> autoSaved {Action::Copy, Action::CopyPin, Action::Pin, Action::Hang};
        for (int i = 0; i < actions.keyCount(); ++i) {
            const auto action = static_cast<Action>(actions.value(i));
            QCOMPARE(CaptureSession::autoSavesPicture(action, false), autoSaved.contains(action));
            QVERIFY(!CaptureSession::autoSavesPicture(action, true));
        }
    }

    // Rapid back-to-back enqueues sharing a constant filename template must all
    // succeed on disk with distinct suffixes, honor format/template, and drain
    // cleanly when the queue is destroyed.
    void queueWritesUniqueFilesAndDrains()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = dir.filePath(u"shots"_s);

        QImage img(40, 24, QImage::Format_RGB32);
        img.fill(qRgb(40, 120, 200));

        std::mutex resultsMutex;
        std::vector<AutoSaveOutcome> outcomes;
        {
            AutoSaveQueue queue;
            SavePrefs prefs;
            prefs.folder = folder;
            prefs.nameFormat = u"Shot_{app}_{w}x{h}"_s;
            prefs.format = SaveFormat::Webp;
            for (int i = 0; i < 3; ++i) {
                queue.enqueue({img, prefs, u"Code"_s, {}, [&](AutoSaveOutcome out) {
                    std::scoped_lock lock(resultsMutex);
                    outcomes.push_back(std::move(out));
                }});
            }
        }
        QCOMPARE(outcomes.size(), std::size_t {3});
        QSet<QString> paths;
        for (const AutoSaveOutcome& o : outcomes) {
            QVERIFY2(o.error.isEmpty(), qPrintable(o.error));
            QVERIFY(o.stage.isEmpty());
            QVERIFY(o.path.endsWith(u".webp"_s, Qt::CaseInsensitive));
            QVERIFY(QFileInfo(o.path).fileName().startsWith(u"Shot_Code_40x24"_s));
            QVERIFY(QFileInfo::exists(o.path));
            paths.insert(o.path);
        }
        QCOMPARE(paths.size(), 3);
    }

    // An unwritable target path (e.g. regular file occupying the folder path)
    // reports a readable error and diagnostic stage without crashing.
    void unwritableFolderReportsStage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString blocked = dir.filePath(u"not-a-dir"_s);
        {
            QFile blocker(blocked);
            QVERIFY(blocker.open(QIODevice::WriteOnly));
            blocker.write("x");
        }
        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(qRgb(20, 80, 140));
        SavePrefs badPrefs;
        badPrefs.folder = blocked;
        const AutoSaveOutcome failed = writeScreenshotToFolder(img, badPrefs);
        QVERIFY(!failed.error.isEmpty());
        QCOMPARE(failed.stage, u"mkdir"_s);
    }
};

QTEST_GUILESS_MAIN(CaptureAutoSaveTest)
#include "tst_captureautosave.moc"
