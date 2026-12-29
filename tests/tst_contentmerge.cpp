#include "ContentIndex.h"
#include "DiagnosticLog.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace ws;

class ContentMergeTest : public QObject {
    Q_OBJECT

    static std::vector<EntryId> matchesOf(const ContentIndex& content, const QString& phrase)
    {
        std::vector<EntryId> out;
        for (const std::uint32_t k : content.lookup(phrase).known) {
            if (k & ContentIndex::Lookup::kMatch)
                out.push_back(k & ~ContentIndex::Lookup::kMatch);
        }
        return out;
    }

private slots:
    void missingAndTruncatedSegmentsAreDistinguishable()
    {
        QTemporaryDir dir;
        QTemporaryDir target;
        QVERIFY(dir.isValid() && target.isValid());
        ContentIndex index(dir.path());
        QVERIFY(index.add(0, grams::ofPhrase(u"报告"_s), false, 0, 0));
        QVERIFY(index.merge());
        diagnostics::initialize(dir.path());
        const auto stop = qScopeGuard([] { diagnostics::initialize({}); });
        QVERIFY(!index.relocate(target.path()));
        QFile file(target.filePath(QFileInfo(index.segmentPaths().front()).fileName()));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("bad"), 3);
        file.close();
        QVERIFY(!index.relocate(target.path()));
        QList<QJsonObject> failures;
        for (const auto& log : diagnostics::current()->snapshot()) {
            QVERIFY(!log.bytes.contains(".grams"));
            for (const auto& line : log.bytes.split('\n')) {
                const auto event = QJsonDocument::fromJson(line).object();
                if (event.value(u"event"_s) == u"content-segment-failed"_s)
                    failures.append(event.value(u"details"_s).toObject());
            }
        }
        QCOMPARE(failures.size(), 2);
        QCOMPARE(failures[0].value(u"stage"_s).toString(), u"open"_s);
        QCOMPARE(failures[0].value(u"win32_error"_s).toInt(), 2); // ERROR_FILE_NOT_FOUND
        QCOMPARE(failures[1].value(u"stage"_s).toString(), u"short-header"_s);
        QCOMPARE(failures[1].value(u"bytes"_s).toInteger(), 3);
        QVERIFY(!failures[1].contains(u"win32_error"_s));
    }

    void contentMergeWithCopiesAcrossSegments()
    {
        // Two readers missed each other's copy across a flush (#899). Recreate
        // that snapshot without a timing race: one copy in segment 1 and a
        // second, independently numbered copy in the snapshot's memory.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto report = grams::ofPhrase(u"季度报告"_s);
        ContentIndex first(dir.path());
        QVERIFY(first.add(0, report, false, 0, 0));
        QVERIFY(first.merge());
        ContentIndex second(dir.filePath(u"other"_s));
        QVERIFY(second.add(0, grams::ofPhrase(u"年度计划"_s), false, 0, 0));
        QVERIFY(second.merge());
        QVERIFY(second.add(1, report, false, 0, 0));
        std::vector<std::uint64_t> segments;
        ContentIndex index(dir.path());
        QVERIFY(index.restore(second.serialize({0, 1}, segments), 2));
        const std::vector<EntryId> both {0, 1};
        QCOMPARE(matchesOf(index, u"报告"_s), both);
        QVERIFY(index.merge(2));
        QCOMPARE(matchesOf(index, u"报告"_s), both);
        ContentIndex reopened(dir.path());
        QVERIFY(reopened.restore(index.serialize(both, segments), 2));
        QVERIFY(reopened.add(2, report, false, 0, 0));
        QCOMPARE(reopened.stats().memoryPairs, std::size_t {0});
        reopened.retire(std::vector<EntryId> {0});
        QVERIFY(reopened.merge());
        QCOMPARE(matchesOf(reopened, u"报告"_s), (std::vector<EntryId> {1, 2}));
    }
};

QTEST_GUILESS_MAIN(ContentMergeTest)
#include "tst_contentmerge.moc"
