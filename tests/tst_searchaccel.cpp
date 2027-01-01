#include "FileIndex.h"
#include "NameSearch.h"
#include "Query.h"
#include "SearchAccel.h"

#include <QTest>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

using namespace ws;
using namespace Qt::StringLiterals;

class SearchAccelTest : public QObject {
    Q_OBJECT

private slots:
    void nameSearchDenseBoundaryAtMaxMatched()
    {
        // maxMatched = max(distinctNames / 4, 4096) = 4096 for this small
        // index (the root name and 4096 file names): exactly that many
        // distinct names match, which the distinct-name pass may hold.
        FileIndex index;
        const EntryId root = index.addRoot("C:");
        for (int i = 0; i < 4096; ++i)
            index.add(root, "dense" + std::to_string(i), 0);
        WorkerPool pool(4);
        QVERIFY(warmSearchAccel(index, pool));
        std::vector<EntryId> moved;
        std::uint64_t epoch = 0;
        const auto accel = index.cachedSearchAccel(moved, epoch);
        QVERIFY(accel);
        QCOMPARE(accel->distinctNames, std::uint32_t {4097});
        const std::size_t maxMatched = std::max<std::size_t>(accel->distinctNames / 4, 4096);
        QCOMPARE(maxMatched, std::size_t {4096});

        const NameMatcher matcher(ws::parseQuery(u"dense"_s));
        bool overLimit = false;
        QCOMPARE(matchDistinctNamesAccelForTest(index, matcher, maxMatched, pool, overLimit), std::size_t {4096});
        QVERIFY(!overLimit);
        const auto out = searchNames(index, matcher, {.limit = 10}, pool, {});
        QVERIFY(!out.cancelled);
        QCOMPARE(out.totalMatches, maxMatched);
        QCOMPARE(out.hits.size(), std::size_t {10});
    }

    void nameSearchDenseBoundaryMaxMatchedPlusOne()
    {
        // One more distinct matching name than maxMatched: the pass stops at
        // the limit -- overLimit set, no names held -- and search() still
        // finds every match through the EntryScan fallback.
        FileIndex index;
        const EntryId root = index.addRoot("C:");
        for (int i = 0; i < 4097; ++i)
            index.add(root, "dense" + std::to_string(i), 0);
        WorkerPool pool(4);
        QVERIFY(warmSearchAccel(index, pool));
        std::vector<EntryId> moved;
        std::uint64_t epoch = 0;
        const auto accel = index.cachedSearchAccel(moved, epoch);
        QVERIFY(accel);
        QCOMPARE(accel->distinctNames, std::uint32_t {4098});
        const std::size_t maxMatched = std::max<std::size_t>(accel->distinctNames / 4, 4096);
        QCOMPARE(maxMatched, std::size_t {4096});

        const NameMatcher matcher(ws::parseQuery(u"dense"_s));
        bool overLimit = false;
        QCOMPARE(matchDistinctNamesAccelForTest(index, matcher, maxMatched, pool, overLimit), std::size_t {0});
        QVERIFY(overLimit);
        const auto out = searchNames(index, matcher, {.limit = 10}, pool, {});
        QVERIFY(!out.cancelled);
        QCOMPARE(out.totalMatches, std::size_t {4097});
        QCOMPARE(out.hits.size(), std::size_t {10});
    }

    void nameSearchDenseOverLimitPaths()
    {
        // Multi-chunk index exercising every distinct-name fast path with
        // bounded and unbounded limits: zero-match, maxMatches==0, exact cache,
        // prefix narrowing, extension buckets (decides & parallel classify),
        // multi-chunk chunk-stream scan, and general parallel chunk scan.
        FileIndex index;
        const EntryId root = index.addRoot("C:");
        constexpr std::size_t kDense = 12000;
        for (std::size_t i = 0; i < kDense; ++i)
            index.add(root, "dense_long_name_padding_" + std::to_string(i) + ".jpg", 0);
        for (int i = 0; i < 64; ++i)
            index.add(root, "other_" + std::to_string(i) + ".txt", 0);

        WorkerPool pool(4);
        QVERIFY(warmSearchAccel(index, pool));
        std::vector<EntryId> moved;
        std::uint64_t epoch = 0;
        const auto accel = index.cachedSearchAccel(moved, epoch);
        QVERIFY(accel);
        QVERIFY(accel->indexedNameChunks >= 2);

        bool overLimit = true;

        // Zero-match must never be flagged as overLimit.
        const NameMatcher zeroMatcher(ws::parseQuery(u"nomatchxyz"_s));
        QCOMPARE(matchDistinctNamesAccelForTest(index, zeroMatcher, 4096, pool, overLimit), std::size_t {0});
        QVERIFY(!overLimit);
        const auto zeroOut = searchNames(index, zeroMatcher, {.limit = 10}, pool, {});
        QCOMPARE(zeroOut.totalMatches, std::size_t {0});

        // maxMatches == 0 means unlimited; subsequent bounded exact-cache hits
        // still enforce their limit.
        const NameMatcher denseMatcher(ws::parseQuery(u"dense"_s));
        QCOMPARE(matchDistinctNamesAccelForTest(index, denseMatcher, 0, pool, overLimit), kDense);
        QVERIFY(!overLimit);
        QCOMPARE(matchDistinctNamesAccelForTest(index, denseMatcher, 4096, pool, overLimit), std::size_t {0});
        QVERIFY(overLimit);
        QCOMPARE(matchDistinctNamesAccelForTest(index, denseMatcher, kDense, pool, overLimit), kDense);
        QVERIFY(!overLimit);

        // Prefix narrowing from the cached "dense" result enforces maxMatches.
        const NameMatcher narrowMatcher(ws::parseQuery(u"dense_long"_s));
        QCOMPARE(matchDistinctNamesAccelForTest(index, narrowMatcher, 4096, pool, overLimit), std::size_t {0});
        QVERIFY(overLimit);
        QCOMPARE(matchDistinctNamesAccelForTest(index, narrowMatcher, kDense, pool, overLimit), kDense);
        QVERIFY(!overLimit);

        // Multi-chunk literal chunk-stream early-stop and fallback completeness.
        const NameMatcher chunkMatcher(ws::parseQuery(u"padding"_s));
        QCOMPARE(matchDistinctNamesAccelForTest(index, chunkMatcher, 100, pool, overLimit), std::size_t {0});
        QVERIFY(overLimit);
        const auto chunkOut = searchNames(index, chunkMatcher, {.limit = 10}, pool, {});
        QVERIFY(!chunkOut.cancelled);
        QCOMPARE(chunkOut.totalMatches, kDense);

        // Extension bucket fast path (decides == true).
        const NameMatcher extDecides(ws::parseQuery(u"ext:jpg"_s));
        QVERIFY(extDecides.extensionFastPath().decides);
        QCOMPARE(matchDistinctNamesAccelForTest(index, extDecides, kDense - 1, pool, overLimit), std::size_t {0});
        QVERIFY(overLimit);
        QCOMPARE(matchDistinctNamesAccelForTest(index, extDecides, kDense, pool, overLimit), kDense);
        QVERIFY(!overLimit);
        const auto extOut = searchNames(index, extDecides, {.limit = 10}, pool, {});
        QCOMPARE(extOut.totalMatches, kDense);

        // Extension bucket parallel classify path (decides == false, totalCand > 4096).
        const NameMatcher extFiltered(ws::parseQuery(u"ext:jpg padding"_s));
        QVERIFY(!extFiltered.extensionFastPath().extensions.empty());
        QVERIFY(!extFiltered.extensionFastPath().decides);
        QCOMPARE(matchDistinctNamesAccelForTest(index, extFiltered, 4096, pool, overLimit), std::size_t {0});
        QVERIFY(overLimit);
        QCOMPARE(matchDistinctNamesAccelForTest(index, extFiltered, kDense, pool, overLimit), kDense);
        QVERIFY(!overLimit);

        // General parallel chunk scan (no extension or literal fast path).
        const NameMatcher generalMatcher(ws::parseQuery(u"regex:[0-9]{4}"_s));
        QVERIFY(generalMatcher.extensionFastPath().extensions.empty());
        QVERIFY(generalMatcher.literalFastPath().mode == NameMatcher::LiteralFastPath::Mode::None);
        QCOMPARE(matchDistinctNamesAccelForTest(index, generalMatcher, 4096, pool, overLimit), std::size_t {0});
        QVERIFY(overLimit);
        const auto genOut = searchNames(index, generalMatcher, {.limit = 10}, pool, {});
        QVERIFY(!genOut.cancelled);
        QCOMPARE(genOut.totalMatches, std::size_t {11000}); // 1000..11999 have >= 4 digits
        QCOMPARE(matchDistinctNamesAccelForTest(index, generalMatcher, 11000, pool, overLimit), std::size_t {11000});
        QVERIFY(!overLimit);
    }

    void searchAccelOverlappingMatches()
    {
        FileIndex index;
        const auto root = index.addRoot("D:");
        index.add(root, "报告_bg.txt", 0); // both literal and pinyin
        index.add(root, "报告.pdf", 0);
        index.add(root, "Budget Guide.exe", 0);
        WorkerPool pool(4);
        for (const auto& text : {u"bg"_s, u"bg bg"_s}) {
            const NameMatcher matcher(parseQuery(text));
            bool overLimit = false;
            QCOMPARE(matchDistinctNamesAccelForTest(index, matcher, 3, pool, overLimit), std::size_t {3});
            QVERIFY(!overLimit);
            QCOMPARE(matchDistinctNamesAccelForTest(index, matcher, 2, pool, overLimit), std::size_t {0});
            QVERIFY(overLimit);
            const auto out = searchNames(index, matcher, {}, pool, {});
            QCOMPARE(out.totalMatches, std::size_t {3});
            QCOMPARE(out.hits.size(), std::size_t {3});
        }
    }

    void chineseVariantsAreLazy()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        index.add(root, "圖書館H₂O", 0);
        index.add(root, "图书馆H2O", 0);
        WorkerPool pool(2);
        QVERIFY(warmSearchAccel(index, pool));
        std::vector<EntryId> moved;
        std::uint64_t epoch = 0;
        const auto accel = index.cachedSearchAccel(moved, epoch);
        QVERIFY(accel);
        const auto count = [&](const QString& text, bool chinese) {
            const NameMatcher matcher(parseQuery(text), false, NameMatcher::spellingFor(chinese));
            bool over = false;
            return matchDistinctNamesAccelForTest(index, matcher, 2, pool, over);
        };
        QCOMPARE(count(u"图书馆h"_s, false), 1u);
        QCOMPARE(count(u"h2o"_s, true), 2u);
        QCOMPARE(count(u"\"图书馆\""_s, true), 1u);
        QVERIFY(accel->chineseNames.empty());
        QCOMPARE(count(u"图书馆h2o"_s, true), 2u);
        QVERIFY(!accel->chineseNames.empty());
        QCOMPARE(count(u"图书馆h2o"_s, false), 1u);
        QCOMPARE(count(u"圖書館h2o"_s, true), 2u);
    }

    void searchWhileTrimming()
    {
        FileIndex index;
        const auto root = index.addRoot("D:");
        const auto id = index.add(root, "record-9277.txt", 0);
        const NameMatcher matcher(parseQuery(u"record-9277"_s));
        WorkerPool pool(1);
        // IdleTrim drops the index's reference, even while a reader is
        // getting or publishing its prefix cache. The query must keep its own.
        std::atomic<bool> failed = false;
        std::jthread trim([&](std::stop_token stop) {
            try {
                while (!stop.stop_requested()) {
                    index.trimCaches();
                    std::this_thread::yield();
                }
            } catch (...) {
                failed = true;
            }
        });
        for (int i = 0; i < 4000; ++i) {
            const auto lock = index.readLock();
            const auto out = searchNames(index, matcher, {}, pool, {});
            QCOMPARE(out.totalMatches, std::size_t {1});
            QCOMPARE(out.hits.front().id, id);
        }
        trim.request_stop();
        trim.join();
        QVERIFY(!failed);
    }

    void searchAccelLazySections()
    {
        // buildSearchAccel fills only the always-needed name lookup core; the
        // Han and program name tables, the extension index and the NameId ->
        // EntryId CSR are built by the first query that needs each of them.
        FileIndex index;
        const EntryId root = index.addRoot("C:");
        const EntryId dir = index.add(root, "资料", EntryFlag::Directory);
        index.add(dir, "报告.txt", 0);
        index.add(dir, "a_1.md", 0);
        index.add(dir, "setup.exe", 0);
        const EntryId numbered = index.add(dir, "1_2.exe", 0);
        WorkerPool pool(4);

        QVERIFY(ws::warmSearchAccel(index, pool));
        std::vector<EntryId> moved;
        std::uint64_t epoch = 0;
        const auto accel = index.cachedSearchAccel(moved, epoch);
        QVERIFY(accel);
        QCOMPARE(accel->lazyBuilt.load(std::memory_order_acquire), std::uint8_t {0});
        QVERIFY(accel->hanNames.empty() && accel->programNames.empty());
        QVERIFY(accel->extTable.empty() && accel->nameEntry.empty() && accel->nameEntries.empty());

        // Plain numeric literal query: only the postings are needed.
        const auto plain = searchNames(index, NameMatcher(ws::parseQuery(u"a_1"_s)), {.limit = 10}, pool, {});
        QCOMPARE(plain.totalMatches, std::size_t {1});
        QCOMPARE(accel->lazyBuilt.load(std::memory_order_acquire), SearchAccel::kLazyEntries);
        QCOMPARE(accel->nameEntry.size(), static_cast<std::size_t>(accel->distinctNames));
        QVERIFY(accel->nameEntries.empty());
        QVERIFY(accel->extTable.empty());

        // ext: query: the extension index is made on first use.
        const auto ext = searchNames(index, NameMatcher(ws::parseQuery(u"ext:md"_s)), {.limit = 10}, pool, {});
        QCOMPARE(ext.totalMatches, std::size_t {1});
        QCOMPARE(accel->lazyBuilt.load(std::memory_order_acquire),
            static_cast<std::uint8_t>(SearchAccel::kLazyEntries | SearchAccel::kLazyExt));
        QVERIFY(!accel->extTable.empty());

        // Digits can be the initials of a program, but never need pinyin masks.
        const auto digits = searchNames(index, NameMatcher(ws::parseQuery(u"12"_s)), {.limit = 10}, pool, {});
        QCOMPARE(digits.totalMatches, std::size_t {1});
        QCOMPARE(digits.hits.front().id, numbered);
        QVERIFY(!accel->programNames.empty());
        QVERIFY(accel->hanNames.empty());

        // Pinyin query: the Han name table is made on first use.
        const auto pinyin = searchNames(index, NameMatcher(ws::parseQuery(u"baogao"_s)), {.limit = 10}, pool, {});
        QCOMPARE(pinyin.totalMatches, std::size_t {1});
        QCOMPARE(accel->lazyBuilt.load(std::memory_order_acquire),
            static_cast<std::uint8_t>(SearchAccel::kLazyEntries | SearchAccel::kLazyExt | SearchAccel::kLazyNames));
        QVERIFY(!accel->hanNames.empty());

        // Repeated queries still work and never rebuild anything.
        const auto again = searchNames(index, NameMatcher(ws::parseQuery(u"ext:md"_s)), {.limit = 10}, pool, {});
        QCOMPARE(again.totalMatches, std::size_t {1});
        QCOMPARE(accel->lazyBuilt.load(std::memory_order_acquire),
            static_cast<std::uint8_t>(SearchAccel::kLazyEntries | SearchAccel::kLazyExt | SearchAccel::kLazyNames));

        // The other order, after trim. Syllable marks rule out program initials.
        index.trimCaches();
        const auto syllables = searchNames(index, NameMatcher(ws::parseQuery(u"bao'gao"_s)), {.limit = 10}, pool, {});
        QCOMPARE(syllables.totalMatches, std::size_t {1});
        const auto fresh = index.cachedSearchAccel(moved, epoch);
        QVERIFY(fresh && !fresh->hanNames.empty());
        QVERIFY(fresh->programNames.empty());
        const auto both = searchNames(index, NameMatcher(ws::parseQuery(u"12"_s)), {.limit = 10}, pool, {});
        QCOMPARE(both.totalMatches, std::size_t {1});
        QCOMPARE(both.hits.front().id, numbered);
    }

    void searchAccelEntriesAcrossSlicesAndChunks()
    {
        // The lazy EntryId CSR is built in 16,384-slot slices.  Keep matches
        // on both slice and 64K chunk boundaries so the direct EntryScan
        // second pass cannot silently skip a boundary or use the wrong chunk.
        FileIndex index;
        const EntryId root = index.addRoot("C:");
        std::vector<EntryId> expected;
        for (std::size_t i = 1; i <= 70000; ++i) {
            const bool boundary = i == 1 || i == 16384 || i == 32768 || i == 65536 || i == 69999;
            const std::string name = boundary ? "boundary.txt" : "filler_" + std::to_string(i) + ".txt";
            const EntryId id = index.add(root, name, 0);
            if (boundary)
                expected.push_back(id);
        }

        WorkerPool pool(4);
        QVERIFY(ws::warmSearchAccel(index, pool));
        const auto out = searchNames(index, NameMatcher(ws::parseQuery(u"boundary.txt"_s)), {.limit = 100}, pool, {});
        QVERIFY(!out.cancelled);
        QCOMPARE(out.totalMatches, expected.size());
        QCOMPARE(out.hits.size(), expected.size());

        std::vector<EntryId> actual;
        actual.reserve(out.hits.size());
        for (const auto& hit : out.hits)
            actual.push_back(hit.id);
        std::sort(actual.begin(), actual.end());
        std::sort(expected.begin(), expected.end());
        QCOMPARE(actual, expected);
    }

    void searchAccelSharedNames()
    {
        // Names are stored before their entries and reused across slices.
        // Exercise both sides of the short-list limit, including empty
        // records and a shared name which becomes unique before the build.
        FileIndex index;
        const EntryId root = index.addRoot("D:");
        const auto shared = index.storeName("shared.txt");
        const auto pair = index.storeName("pair.txt");
        const auto medium = index.storeName("medium.txt");
        const auto longer = index.storeName("longer.txt");
        const auto other = index.storeName("other.txt");
        const auto unused = index.storeName("unused.txt");
        std::vector<EntryId> expected;
        for (int i = 0; i < 66000; ++i) {
            const auto dir = index.add(root, "dir_" + std::to_string(i), EntryFlag::Directory);
            expected.push_back(index.addStored(dir, shared, 0));
            if (i < 2)
                index.addStored(dir, pair, 0);
            if (i < 254)
                index.addStored(dir, medium, 0);
            if (i < 255)
                index.addStored(dir, longer, 0);
        }
        const auto only = index.addStored(root, other, 0);
        const auto removed = index.addStored(index.parent(expected.front()), other, 0);
        WorkerPool pool(4);
        QVERIFY(warmSearchAccel(index, pool));
        QVERIFY(index.remove(removed));
        std::vector<EntryId> moved;
        std::uint64_t epoch = 0;
        const auto accel = index.cachedSearchAccel(moved, epoch);
        QVERIFY(accel);
        const auto before = accel->memoryBytes();
        const NameMatcher matcher(parseQuery(u"shared.txt"_s));
        const auto out = searchNames(index, matcher, {.limit = 20}, pool, {});
        QCOMPARE(out.totalMatches, expected.size());
        QCOMPARE(out.hits.size(), std::size_t {20});
        for (std::size_t i = 0; i < out.hits.size(); ++i)
            QCOMPARE(out.hits[i].id, expected[i]);
        const auto entries = [&](std::uint32_t offset) { return accel->entriesOf(accel->locateExactOffset(offset)); };
        const auto hits = entries(shared);
        std::vector<EntryId> actual(hits.begin(), hits.end());
        std::sort(actual.begin(), actual.end());
        QCOMPARE(actual, expected);
        QCOMPARE(entries(pair).size(), std::size_t {2});
        QCOMPARE(entries(medium).size(), std::size_t {254});
        QCOMPARE(entries(longer).size(), std::size_t {255});
        QCOMPARE(entries(other).size(), std::size_t {1});
        QCOMPARE(entries(other).front(), only);
        QVERIFY(entries(unused).empty());
        QVERIFY(entries(index.scan(root).nameOffset).empty());
        // One word per name, with a separate list only for shared names.
        QVERIFY(accel->memoryBytes() - before < (accel->distinctNames + expected.size() + 1000) * sizeof(EntryId));

        // A cache hit on a single name may still have a long list to rank.
        // Allow the initial check and the first batch, then change the query.
        std::atomic<int> polls = 0;
        const auto cancelled = searchNames(index, matcher, {.limit = 20}, pool, [&] { return ++polls >= 3; });
        QVERIFY(cancelled.cancelled);
        QVERIFY(cancelled.hits.empty());

        // Completing an exact path needs neither all the matching IDs nor
        // the full extension index. The subset must use the lowest IDs.
        const auto paths = findRelativePath(index, {"SHARED.txt"}, false, 20, pool, {});
        QCOMPARE(paths, std::vector<EntryId>(expected.begin(), expected.begin() + 20));
        QVERIFY(paths.capacity() < expected.size());
        QVERIFY(accel->extTable.empty());
        QCOMPARE(findRelativePath(index, {"dir_65999", "shared.txt"}, false, 1, pool, {}),
            std::vector<EntryId> {expected.back()});
        polls = 0;
        QVERIFY(findRelativePath(index, {"shared.txt"}, false, 20, pool, [&] { return ++polls >= 3; }).empty());
    }

    void searchAccelLazyAfterLiveMutations()
    {
        // Regression test: live mutations (new names appended to the active name
        // chunk, tail entries reusing an existing name, renames) between
        // warmSearchAccel() and the first lazy build of Names / Ext / Entries
        // must never read past chunkUsedBytes/nameOffsets or duplicate tail hits.
        FileIndex index;
        index.setInterning(true);
        const EntryId root = index.addRoot("C:");
        const EntryId dir = index.add(root, "资料", EntryFlag::Directory);
        const EntryId dir2 = index.add(root, "备份", EntryFlag::Directory);
        const EntryId report1 = index.add(dir, "报告.txt", 0);
        const EntryId md1 = index.add(dir, "a_1.md", 0);
        index.add(dir, "setup.exe", 0);
        WorkerPool pool(4);

        QVERIFY(ws::warmSearchAccel(index, pool));
        std::vector<EntryId> moved;
        std::uint64_t epoch = 0;
        const auto accel = index.cachedSearchAccel(moved, epoch);
        QVERIFY(accel);
        QCOMPARE(accel->lazyBuilt.load(std::memory_order_acquire), std::uint8_t {0});

        // Mutate while SearchAccel is cached with all lazy sections unbuilt:
        // 1) Tail entry reusing an already-interned name ("报告.txt") -> must not appear twice.
        const EntryId report2 = index.add(dir2, "报告.txt", 0);
        // 2) Brand-new Han name, new extension, and new program name appended past chunkUsedBytes.
        const EntryId hanTail = index.add(dir, "新增报告.docx", 0);
        const EntryId progTail = index.add(dir, "new_tool.exe", 0);
        // 3) Rename an indexed entry to a brand-new extension/name.
        QVERIFY(index.move(md1, dir, "renamed_tail.pdf"));

        // Confirm the cached SearchAccel is still in use (not invalidated).
        QCOMPARE(index.cachedSearchAccel(moved, epoch).get(), accel.get());

        // Entries CSR must cover only [0, indexedSlots), never duplicating report2.
        const auto dupCheck = searchNames(index, NameMatcher(ws::parseQuery(u"报告.txt"_s)), {.limit = 10}, pool, {});
        QCOMPARE(dupCheck.totalMatches, std::size_t {2});
        QCOMPARE(dupCheck.hits.size(), std::size_t {2});
        QVERIFY(dupCheck.hits[0].id != dupCheck.hits[1].id);
        QVERIFY((dupCheck.hits[0].id == report1 && dupCheck.hits[1].id == report2)
            || (dupCheck.hits[0].id == report2 && dupCheck.hits[1].id == report1));

        // Relative path lookup must also never duplicate report2.
        const auto relHits = ws::findRelativePath(index, {"备份", "报告.txt"}, false, 10, pool, {});
        QCOMPARE(relHits.size(), std::size_t {1});
        QCOMPARE(relHits[0], report2);

        // Extension lazy build must stop at chunkUsedBytes (never index newly appended names with OOB nid).
        const auto extTxt = searchNames(index, NameMatcher(ws::parseQuery(u"ext:txt"_s)), {.limit = 10}, pool, {});
        QCOMPARE(extTxt.totalMatches, std::size_t {2});
        const auto extDocx = searchNames(index, NameMatcher(ws::parseQuery(u"ext:docx"_s)), {.limit = 10}, pool, {});
        QCOMPARE(extDocx.totalMatches, std::size_t {1});
        QCOMPARE(extDocx.hits[0].id, hanTail);
        const auto extPdf = searchNames(index, NameMatcher(ws::parseQuery(u"ext:pdf"_s)), {.limit = 10}, pool, {});
        QCOMPARE(extPdf.totalMatches, std::size_t {1});
        QCOMPARE(extPdf.hits[0].id, md1);

        // Names lazy build (Han pinyin + program initials) must stop at chunkUsedBytes.
        const auto pyOldAndNew = searchNames(index, NameMatcher(ws::parseQuery(u"baogao"_s)), {.limit = 10}, pool, {});
        QCOMPARE(pyOldAndNew.totalMatches, std::size_t {3});
        const auto pyTailOnly = searchNames(index, NameMatcher(ws::parseQuery(u"xzbg"_s)), {.limit = 10}, pool, {});
        QCOMPARE(pyTailOnly.totalMatches, std::size_t {1});
        QCOMPARE(pyTailOnly.hits[0].id, hanTail);
        const auto initTail = searchNames(index, NameMatcher(ws::parseQuery(u"nt"_s)), {.limit = 10}, pool, {});
        QCOMPARE(initTail.totalMatches, std::size_t {1});
        QCOMPARE(initTail.hits[0].id, progTail);

        // A rename can beat both the already indexed entry and a tail entry
        // even when the result limit was reached before checking moved IDs.
        QVERIFY(index.move(md1, dir2, "setup.exe"));
        index.add(root, "Setup.exe", 0);
        QCOMPARE(findRelativePath(index, {"SETUP.EXE"}, false, 1, pool, {}), std::vector<EntryId> {md1});

        // Non-chunk-stream query and findRelativePath miss must not eagerly build unused sections.
        index.trimCaches();
        QVERIFY(ws::warmSearchAccel(index, pool));
        const auto accel2 = index.cachedSearchAccel(moved, epoch);
        QVERIFY(accel2);
        const auto relMiss = ws::findRelativePath(index, {"资料", "no_such_item"}, false, 10, pool, {});
        QVERIFY(relMiss.empty());
        QCOMPARE(accel2->lazyBuilt.load(std::memory_order_acquire), std::uint8_t {0});
        const auto shortMulti = searchNames(index, NameMatcher(ws::parseQuery(u"z baogao"_s)), {.limit = 10}, pool, {});
        QCOMPARE(shortMulti.totalMatches, std::size_t {0});
        QCOMPARE(accel2->lazyBuilt.load(std::memory_order_acquire) & SearchAccel::kLazyNames, 0);

        // Concurrent lazy initialization across multiple readers under readLock().
        index.trimCaches();
        QVERIFY(ws::warmSearchAccel(index, pool));
        {
            std::atomic<bool> ok {true};
            std::vector<std::thread> readers;
            for (int t = 0; t < 4; ++t) {
                readers.emplace_back([&, t] {
                    const auto lock = index.readLock();
                    if (t == 0) {
                        if (searchNames(index, NameMatcher(ws::parseQuery(u"ext:docx"_s)), {.limit = 10}, pool, {}).totalMatches != 1)
                            ok.store(false);
                    } else if (t == 1) {
                        if (searchNames(index, NameMatcher(ws::parseQuery(u"baogao"_s)), {.limit = 10}, pool, {}).totalMatches != 3)
                            ok.store(false);
                    } else if (t == 2) {
                        if (searchNames(index, NameMatcher(ws::parseQuery(u"报告.txt"_s)), {.limit = 10}, pool, {}).totalMatches != 2)
                            ok.store(false);
                    } else {
                        if (ws::findRelativePath(index, {"资料", "报告.txt"}, false, 10, pool, {}).size() != 1)
                            ok.store(false);
                    }
                });
            }
            for (auto& th : readers)
                th.join();
            QVERIFY(ok.load());
        }
    }

    // GitHub #842: CSR accelerated path and linear scan path must produce
    // identical top-K hits and scores when recencyNow is active across mixed
    // ages, depths, flags, and preferred extensions.
    void searchAccelParityWithRecency()
    {
        constexpr FileTime kNow = 1'798'000'000u;
        constexpr FileTime kUntil = kNow + 86'400u;
        FileIndex csrIndex;
        FileIndex linearIndex(0); // budget 0 -> accelEligible() == false, forces linear scan
        QVERIFY(!linearIndex.accelEligible());

        const auto populate = [&](FileIndex& idx) {
            const EntryId drive = idx.addRoot("D:");
            const EntryId work = idx.add(drive, "Work", EntryFlag::Directory);
            const EntryId deep = idx.add(idx.add(work, "2026", EntryFlag::Directory), "Q4", EntryFlag::Directory);
            const EntryId sys = idx.add(drive, "ProgramData", static_cast<std::uint8_t>(EntryFlag::Directory | EntryFlag::LowPriority));
            for (int i = 0; i < 6000; ++i) {
                const EntryId parent = (i % 5 == 0) ? deep : (i % 7 == 0) ? sys : work;
                const std::uint8_t flags = (parent == sys) ? EntryFlag::LowPriority
                    : (i % 13 == 0) ? EntryFlag::Hidden : std::uint8_t {0};
                const std::string ext = (i % 11 == 0) ? ".exe" : (i % 3 == 0) ? ".pdf" : ".html";
                const std::string prefix = (i % 4 == 0) ? "2026_doc_" : (i % 4 == 1) ? "doc_item_" : "other_";
                const EntryId id = idx.add(parent, prefix + std::to_string(i) + ext, flags);
                const FileTime age = static_cast<FileTime>((i % 6) * 20 * 86'400);
                idx.setModified(id, kNow - age - static_cast<FileTime>(i % 3600));
            }
            idx.setModified(idx.add(work, "unique_old.pdf", 0), kNow - 365u * 86'400u);
            idx.setModified(idx.add(deep, "2026-12-24_unique_final.pdf", 0), kNow - 60u);
        };
        populate(csrIndex);
        populate(linearIndex);
        QVERIFY(csrIndex.accelEligible());
        QVERIFY(!linearIndex.accelEligible());

        WorkerPool pool(4);
        QVERIFY(ws::warmSearchAccel(csrIndex, pool));
        const PreferredTypes programs({"exe"});
        for (const QString& q : {u"doc"_s, u"d"_s, u"2026 doc"_s, u"ext:pdf doc"_s, u"unique"_s}) {
            const NameMatcher matcher(ws::parseQuery(q));
            const NameSearchOptions opts {.limit = 40, .kindsApart = true, .trustedUntil = kUntil,
                .recencyNow = kNow, .preferred = programs};
            const NameSearchOutput csr = searchNames(csrIndex, matcher, opts, pool, {});
            const NameSearchOutput lin = searchNames(linearIndex, matcher, opts, pool, {});
            QCOMPARE(csr.totalMatches, lin.totalMatches);
            QCOMPARE(csr.hits.size(), lin.hits.size());
            for (std::size_t i = 0; i < csr.hits.size(); ++i) {
                QCOMPARE(csr.hits[i].id, lin.hits[i].id);
                QCOMPARE(csr.hits[i].score, lin.hits[i].score);
                QCOMPARE(csr.hits[i].modified, lin.hits[i].modified);
            }
            if (q == u"unique") {
                QCOMPARE(csr.hits.size(), std::size_t {2});
                QCOMPARE(csrIndex.name(csr.hits[0].id), std::string_view("2026-12-24_unique_final.pdf"));
                QCOMPARE(csrIndex.name(csr.hits[1].id), std::string_view("unique_old.pdf"));
            }
        }
    }
};

QTEST_GUILESS_MAIN(SearchAccelTest)
#include "tst_searchaccel.moc"
