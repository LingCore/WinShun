// When the index is written to its file again while Win顺 runs
// (savedue::reason, SaveDue.h): what only a walk brings back within half an
// hour, what the change journals keep only once it is a lot to read again.
// Saved every half hour whatever had changed, a PC nobody sat at took the
// 140 MB its index reads to be saved back from Windows 48 times a day.
#include "SaveDue.h"

#include <QtTest>

using namespace std::chrono_literals;
using namespace ws;
using savedue::Reason;
using savedue::Unsaved;

class SaveDueTest : public QObject {
    Q_OBJECT
private slots:
    // Nothing the file lacks: never, however long ago.
    void nothingUnsaved()
    {
        QCOMPARE(savedue::reason({}, 0min, 0), Reason::None);
        QCOMPARE(savedue::reason({}, 24h, 0), Reason::None);
        QVERIFY(!Unsaved {}.any());
    }

    // A walk's names, a share's, a folder watcher's: at the half hour, as ever.
    void walkedWithinTheInterval()
    {
        const Unsaved walked {.walked = true};
        QCOMPARE(savedue::reason(walked, savedue::kInterval - 1s, 0), Reason::None);
        QCOMPARE(savedue::reason(walked, savedue::kInterval, 0), Reason::Walked);
        QVERIFY(walked.any());
    }

    // What the journals brought waits, at the half hour and a day later: a
    // few files a browser wrote are no reason to read 140 MB back.
    void aLittleFromTheJournalsWaits()
    {
        const Unsaved little {.replayed = true, .journalBytes = savedue::kJournalBytes - 1, .documents = savedue::kDocuments - 1};
        QCOMPARE(savedue::reason(little, savedue::kInterval, 0), Reason::None);
        QCOMPARE(savedue::reason(little, 24h, 0), Reason::None);
        QVERIFY(little.any()); // saved when Win顺 quits, however little
    }

    // ... until it is a lot to read again; no sooner than the half hour.
    void aLotFromTheJournals()
    {
        const Unsaved journal {.replayed = true, .journalBytes = savedue::kJournalBytes};
        QCOMPARE(savedue::reason(journal, savedue::kInterval - 1s, 0), Reason::None);
        QCOMPARE(savedue::reason(journal, savedue::kInterval, 0), Reason::Journal);
        // Records that changed nothing of the index count: the positions in
        // the file fall behind all the same.
        QCOMPARE(savedue::reason({.journalBytes = savedue::kJournalBytes}, savedue::kInterval, 0), Reason::Journal);
        QVERIFY(!Unsaved {.journalBytes = savedue::kJournalBytes}.any()); // not worth a save on quitting
    }

    void manyDocumentsRead()
    {
        const Unsaved documents {.replayed = true, .documents = savedue::kDocuments};
        QCOMPARE(savedue::reason(documents, savedue::kInterval - 1s, 0), Reason::None);
        QCOMPARE(savedue::reason(documents, savedue::kInterval, 0), Reason::Documents);
        QVERIFY(Unsaved {.documents = 1}.any());
    }

    // Files only a save lets go of: at once when they are many, at the half
    // hour when they are few (they would lie about until Win顺 quits).
    void garbage()
    {
        QCOMPARE(savedue::reason({}, 0min, savedue::kGarbageBytes), Reason::Garbage);
        QCOMPARE(savedue::reason({.replayed = true}, 1min, savedue::kGarbageBytes - 1), Reason::None);
        QCOMPARE(savedue::reason({.replayed = true}, savedue::kInterval, 1), Reason::Garbage);
    }

    void names()
    {
        QCOMPARE(savedue::name(Reason::None), "none");
        QCOMPARE(savedue::name(Reason::Walked), "walked");
        QCOMPARE(savedue::name(Reason::Garbage), "garbage");
        QCOMPARE(savedue::name(Reason::Journal), "journal");
        QCOMPARE(savedue::name(Reason::Documents), "documents");
    }
};

QTEST_APPLESS_MAIN(SaveDueTest)
#include "tst_savedue.moc"
