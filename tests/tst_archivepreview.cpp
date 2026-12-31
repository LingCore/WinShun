// The preview of archives (GitHub #739): what the document reader lists of an
// archive (WinShunExtract.exe asked through DocExtractor, on the small
// archives of tests/fixtures/archives and on some made here), the payload it
// answers with, and the tree the preview shows of that list (ArchiveTree).
// Run on demand: ctest -R ^tst_archivepreview$

#include "ArchiveProtocol.h"
#include "ArchiveTree.h"
#include "DocExtractor.h"
#include "TestJunction.h"
#include "Win32Util.h"

#include <miniz.h>

#include <QElapsedTimer>
#include <QFile>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QtTest>

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>

using namespace ws;
using namespace Qt::StringLiterals;

namespace {

const QString kFixtures = QStringLiteral(WINSHUN_ARCHIVE_FIXTURES);

archiveproto::Member file(const char* path, std::uint64_t size = 1, bool locked = false, std::int64_t modified = 0)
{
    archiveproto::Member m;
    m.path = path;
    m.size = size;
    m.locked = locked;
    m.modified = modified;
    return m;
}

archiveproto::Member folder(const char* path, std::int64_t modified = 0)
{
    archiveproto::Member m;
    m.path = path;
    m.folder = true;
    m.modified = modified;
    return m;
}

// The files (not the folders) of a list, as the preview would say them.
QStringList filesOf(const DocExtractor::Listed& listed)
{
    QStringList files;
    for (const archiveproto::Member& m : listed.list.members) {
        if (!m.folder)
            files << QString::fromUtf8(m.path);
    }
    files.sort();
    return files;
}

QStringList namesOf(const archivetree::Tree& tree)
{
    QStringList names;
    for (const archivetree::Row& row : tree.rows) {
        const QString shown = row.more > 0 ? u"\u2026 %1"_s.arg(row.more) : QString::fromUtf8(row.name) + (row.folder ? u"\\"_s : QString());
        names << QString(row.depth * 2, u' ') + shown;
    }
    return names;
}

// What the reader processes this program started hold (private bytes), in MB.
double extractorPrivateMB()
{
    double total = 0;
    const win32::UniqueHandle snapshot(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry {sizeof entry};
    for (BOOL more = ::Process32FirstW(snapshot.get(), &entry); more; more = ::Process32NextW(snapshot.get(), &entry)) {
        if (entry.th32ParentProcessID != ::GetCurrentProcessId() || ::_wcsicmp(entry.szExeFile, L"WinShunExtract.exe") != 0)
            continue;
        const win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID));
        PROCESS_MEMORY_COUNTERS_EX counters {sizeof counters};
        if (process.valid() && ::GetProcessMemoryInfo(process.get(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters))
            total += static_cast<double>(counters.PrivateUsage) / (1024.0 * 1024.0);
    }
    return total;
}
// A .tar.gz of one large member and a small one after it: the zero bytes would
// compress so well that one read of the compressed file holds all of it, so
// the data is a block of random bytes repeated.
void writeLargeTarGz(const QString& path, qint64 bytes)
{
    QByteArray pattern(1024, Qt::Uninitialized);
    QRandomGenerator generator(7);
    for (char& c : pattern)
        c = static_cast<char>(generator.generate() & 0xFF);
    const auto tarHeader = [](const char* name, qint64 size) {
        QByteArray header(512, '\0');
        std::memcpy(header.data(), name, std::strlen(name));
        std::memcpy(header.data() + 100, "0000644", 8);
        std::memcpy(header.data() + 108, "0000000", 8);
        std::memcpy(header.data() + 116, "0000000", 8);
        std::memcpy(header.data() + 124, QByteArray::number(size, 8).rightJustified(11, '0').constData(), 12);
        std::memcpy(header.data() + 136, "14000000000", 12);
        std::memset(header.data() + 148, ' ', 8);
        header[156] = '0';
        std::memcpy(header.data() + 257, "ustar\0" "00", 8);
        unsigned sum = 0;
        for (const char c : header)
            sum += static_cast<unsigned char>(c);
        std::memcpy(header.data() + 148, QByteArray::number(sum, 8).rightJustified(6, '0').constData(), 6);
        header[154] = '\0';
        header[155] = ' ';
        return header;
    };

    QFile out(path);
    QVERIFY2(out.open(QIODevice::WriteOnly), "cannot write the .tar.gz");
    const unsigned char gzipHeader[10] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0xFF};
    out.write(reinterpret_cast<const char*>(gzipHeader), sizeof gzipHeader);
    mz_stream stream {};
    QVERIFY(mz_deflateInit2(&stream, MZ_BEST_SPEED, MZ_DEFLATED, -MZ_DEFAULT_WINDOW_BITS, 9, MZ_DEFAULT_STRATEGY) == MZ_OK);
    mz_ulong crc = MZ_CRC32_INIT;
    qint64 total = 0;
    QByteArray block(1 << 20, Qt::Uninitialized);
    const auto feed = [&](const QByteArray& data, int flush) {
        crc = mz_crc32(crc, reinterpret_cast<const unsigned char*>(data.constData()), static_cast<size_t>(data.size()));
        total += data.size();
        stream.next_in = reinterpret_cast<const unsigned char*>(data.constData());
        stream.avail_in = static_cast<unsigned>(data.size());
        QByteArray compressed(1 << 20, Qt::Uninitialized);
        do {
            stream.next_out = reinterpret_cast<unsigned char*>(compressed.data());
            stream.avail_out = static_cast<unsigned>(compressed.size());
            mz_deflate(&stream, flush);
            out.write(compressed.constData(), compressed.size() - static_cast<qint64>(stream.avail_out));
        } while (stream.avail_in > 0 || stream.avail_out == 0);
    };
    for (int i = 0; i < block.size(); i += pattern.size())
        std::memcpy(block.data() + i, pattern.constData(), static_cast<size_t>(pattern.size()));
    feed(tarHeader("big.bin", bytes), MZ_NO_FLUSH);
    for (qint64 left = bytes; left > 0;) {
        const qint64 n = std::min<qint64>(left, block.size());
        feed(n == block.size() ? block : block.left(n), MZ_NO_FLUSH);
        left -= n;
    }
    feed(QByteArray((512 - bytes % 512) % 512, '\0'), MZ_NO_FLUSH);
    feed(tarHeader("after.txt", 5) + QByteArray("hello") + QByteArray(512 - 5, '\0') + QByteArray(1024, '\0'), MZ_FINISH);
    mz_deflateEnd(&stream);
    const quint32 tail[2] = {static_cast<quint32>(crc), static_cast<quint32>(total)};
    out.write(reinterpret_cast<const char*>(tail), sizeof tail);
}

} // namespace

class TestArchivePreview : public QObject {
    Q_OBJECT

    std::unique_ptr<DocExtractor> m_reader;

    DocExtractor::Listed list(const QString& path, std::chrono::milliseconds budget = std::chrono::seconds(3),
        const std::function<bool()>& cancelled = {})
    {
        return m_reader->listArchive(QDir::toNativeSeparators(path).toStdWString(), budget, cancelled);
    }
    DocExtractor::Listed fixture(const QString& name) { return list(kFixtures + u'/' + name); }

private slots:
    void initTestCase()
    {
        if (!QFile::exists(QString::fromStdWString(DocExtractor::programPath())))
            QSKIP("WinShunExtract.exe is not built with this preset");
        m_reader = std::make_unique<DocExtractor>(1, DocExtractor::Priority::Normal);
    }
    void cleanupTestCase()
    {
        if (m_reader)
            m_reader->closeIdle();
    }

    void duplicateNamesRequireExactPosition()
    {
        QTemporaryDir dir;
        mz_zip_archive zip {};
        QVERIFY(mz_zip_writer_init_heap(&zip, 0, 0));
        QVERIFY(mz_zip_writer_add_mem(&zip, "notes.txt", "first", 5, MZ_NO_COMPRESSION));
        QVERIFY(mz_zip_writer_add_mem(&zip, "notes.txt", "second", 6, MZ_NO_COMPRESSION));
        void* buffer = nullptr;
        size_t size = 0;
        QVERIFY(mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size));
        mz_zip_writer_end(&zip);
        const std::unique_ptr<void, decltype(&mz_free)> data(buffer, &mz_free);
        QFile out(dir.filePath(u"duplicate.zip"_s));
        QVERIFY(out.open(QIODevice::WriteOnly));
        QCOMPARE(out.write(static_cast<const char*>(data.get()), size), static_cast<qint64>(size));
        out.close();

        const auto archive = QDir::toNativeSeparators(out.fileName()).toStdWString();
        const auto read = [&](int i) { return m_reader->readArchiveMember(archive, "notes.txt", i, {}); };
        QCOMPARE(read(0).bytes, std::string("first"));
        QCOMPARE(read(1).bytes, std::string("second"));
        QCOMPARE(read(2).status, extractproto::Status::Broken);
    }

    // ---- the payload ---------------------------------------------------------------

    void payloadRoundTrips()
    {
        std::string body;
        archiveproto::append(body, file("a\\b.txt", 1234, true, 1'700'000'000));
        archiveproto::append(body, folder("a"));
        archiveproto::append(body, file("名字.md", 0));
        const std::string payload = archiveproto::finish(body, 3, archiveproto::Cut::Time);
        const auto list = archiveproto::parse(payload);
        QVERIFY(list);
        QCOMPARE(list->members.size(), std::size_t {3});
        QCOMPARE(list->cut, archiveproto::Cut::Time);
        QCOMPARE(list->members[0].path, std::string("a\\b.txt"));
        QCOMPARE(list->members[0].size, std::uint64_t {1234});
        QCOMPARE(list->members[0].modified, std::int64_t {1'700'000'000});
        QVERIFY(list->members[0].locked && !list->members[0].folder);
        QVERIFY(list->members[1].folder && !list->members[1].locked);
        QCOMPARE(list->members[2].path, std::string("名字.md"));
        // None at all is a list too.
        const auto none = archiveproto::parse(archiveproto::finish({}, 0, archiveproto::Cut::None));
        QVERIFY(none && none->members.empty());
    }

    // What comes from the reader is checked, whatever it says.
    void payloadRefusesWhatIsNotOurs()
    {
        std::string body;
        archiveproto::append(body, file("a.txt"));
        archiveproto::append(body, file("b.txt"));
        const std::string good = archiveproto::finish(body, 2, archiveproto::Cut::None);
        QVERIFY(archiveproto::parse(good));
        QVERIFY(!archiveproto::parse(good.substr(0, good.size() - 1))); // a path cut short
        QVERIFY(!archiveproto::parse(good.substr(0, 7))); // not even a header
        QVERIFY(!archiveproto::parse(good + "x")); // more than it says
        QVERIFY(!archiveproto::parse(archiveproto::finish(body, 3, archiveproto::Cut::None))); // fewer members than it says
        QVERIFY(!archiveproto::parse(archiveproto::finish(body, 1, archiveproto::Cut::None))); // more members than it says
        QVERIFY(!archiveproto::parse(archiveproto::finish(body, 2, static_cast<archiveproto::Cut>(9)))); // a reason there is not
        QVERIFY(!archiveproto::parse(archiveproto::finish({}, static_cast<std::uint32_t>(archiveproto::kMaxMembers + 1), archiveproto::Cut::None)));
        // A path as long as 4 GB, in a payload of a few bytes.
        std::string lie = good;
        const std::uint32_t huge = 0xFFFF'FFF0;
        std::memcpy(lie.data() + sizeof(archiveproto::Header) + offsetof(archiveproto::Record, pathBytes), &huge, sizeof huge);
        QVERIFY(!archiveproto::parse(lie));
        // A flag nothing sends.
        std::string odd = good;
        const std::uint32_t flags = 0x80;
        std::memcpy(odd.data() + sizeof(archiveproto::Header) + offsetof(archiveproto::Record, flags), &flags, sizeof flags);
        QVERIFY(!archiveproto::parse(odd));
    }

    // ---- the tree ------------------------------------------------------------------

    void treeNestsFoldersTheArchiveHasNoEntryFor()
    {
        // As names-gbk.zip lists: an entry for 合同, none for 合同\附件.
        const archivetree::Tree tree = archivetree::build(
            {folder("合同", 1'700'000'000), file("合同\\2026 年度采购合同.docx", 100), file("合同\\附件\\报价单.xlsx", 20),
                file("notes\\Read Me.TXT", 3), file("notes\\会议纪要.md", 35, false, 1'773'480'412)},
            100);
        QCOMPARE(namesOf(tree), (QStringList {u"notes\\"_s, u"  Read Me.TXT"_s, u"  会议纪要.md"_s, u"合同\\"_s, u"  附件\\"_s,
                                     u"    报价单.xlsx"_s, u"  2026 年度采购合同.docx"_s}));
        QCOMPARE(tree.files, std::uint64_t {4});
        QCOMPARE(tree.folders, std::uint64_t {3});
        QCOMPARE(tree.bytes, std::uint64_t {158});
        QCOMPARE(tree.hidden, std::size_t {0});
        // A folder says what is in it, and when its own entry says it was made.
        const archivetree::Row& contract = tree.rows[3];
        QCOMPARE(contract.name, std::string("合同"));
        QCOMPARE(contract.size, std::uint64_t {120});
        QCOMPARE(contract.items, std::uint32_t {2});
        QCOMPARE(contract.modified, std::int64_t {1'700'000'000});
        QCOMPARE(tree.rows[4].modified, std::int64_t {0}); // 附件: no entry, no time
        QCOMPARE(tree.rows[4].items, std::uint32_t {1});
        // Each row says where what is in it ends.
        QCOMPARE(tree.rows[0].end, std::uint32_t {3});
        QCOMPARE(tree.rows[1].end, std::uint32_t {2});
        QCOMPARE(tree.rows[3].end, std::uint32_t {7});
        QCOMPARE(tree.rows[4].end, std::uint32_t {6});
        QVERIFY(!tree.anyLocked);
    }

    void treeOrdersAsTheFileListDoes()
    {
        QVERIFY(archivetree::compareNames("file2", "file10") < 0);
        QVERIFY(archivetree::compareNames("file10", "file2") > 0);
        QVERIFY(archivetree::compareNames("Zebra", "apple") > 0);
        QVERIFY(archivetree::compareNames("apple", "Zebra") < 0);
        QVERIFY(archivetree::compareNames("abc", "abcd") < 0);
        QVERIFY(archivetree::compareNames("a", "") > 0);
        QVERIFY(archivetree::compareNames("img007", "img7") != 0); // never two names the same to the list
        QCOMPARE(archivetree::compareNames("x", "x"), 0);
        // Case alone still has an order, the same both ways round.
        const auto sign = [](int n) { return n < 0 ? -1 : n > 0 ? 1 : 0; };
        QVERIFY(archivetree::compareNames("A.txt", "a.txt") != 0);
        QCOMPARE(sign(archivetree::compareNames("A.txt", "a.txt")), -sign(archivetree::compareNames("a.txt", "A.txt")));
        const archivetree::Tree tree = archivetree::build({file("b10.txt"), file("B2.txt"), file("a.txt"), folder("zz"), folder("Aa"), file("b10.txt", 5)}, 100);
        QCOMPARE(namesOf(tree), (QStringList {u"Aa\\"_s, u"zz\\"_s, u"a.txt"_s, u"B2.txt"_s, u"b10.txt"_s, u"b10.txt"_s}));
        // Two of one name stay in the archive's order (a zip may hold both).
        QCOMPARE(tree.rows[4].size, std::uint64_t {1});
        QCOMPARE(tree.rows[5].size, std::uint64_t {5});
    }

    // The order Explorer has in a Chinese Windows: by pinyin, not by the bytes of the characters
    // (合同 is he-tong, 会议纪要 hui-yi-ji-yao, 截图 jie-tu; as bytes 会 comes before 合).
    void treeOrdersChineseNamesByPinyin()
    {
        wchar_t locale[LOCALE_NAME_MAX_LENGTH] {};
        ::GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
        if (QString::fromWCharArray(locale) != u"zh-CN")
            QSKIP("pinyin is the order of a Chinese (China) Windows");
        const archivetree::Tree tree = archivetree::build({folder("截图"), folder("会议纪要"), folder("合同")}, 10);
        QCOMPARE(namesOf(tree), (QStringList {u"合同\\"_s, u"会议纪要\\"_s, u"截图\\"_s}));
    }

    void treeCutsRowsButCountsAll()
    {
        std::vector<archiveproto::Member> members;
        for (int i = 0; i < 10; ++i)
            members.push_back(file(QByteArray("d\\f" + QByteArray::number(i) + ".txt").constData(), 10));
        const archivetree::Tree tree = archivetree::build(members, 4);
        // d, f0, f1, f2, and a row to say that seven more are in d.
        QCOMPARE(tree.rows.size(), std::size_t {5});
        QCOMPARE(tree.hidden, std::size_t {7}); // f3 ... f9
        QCOMPARE(tree.files, std::uint64_t {10});
        QCOMPARE(tree.folders, std::uint64_t {1});
        QCOMPARE(tree.bytes, std::uint64_t {100});
        QCOMPARE(tree.rows[0].size, std::uint64_t {100}); // the folder knows all it holds
        QCOMPARE(tree.rows[0].items, std::uint32_t {10});
        QCOMPARE(tree.rows[0].end, std::uint32_t {5}); // and ends where its rows do, the one saying so too
        QCOMPARE(tree.rows[4].more, std::uint32_t {7});
        QCOMPARE(tree.rows[4].depth, std::uint32_t {1});
        QCOMPARE(tree.rows[4].end, std::uint32_t {5});
        // Nothing cut: no such row.
        const archivetree::Tree whole = archivetree::build(members, 11);
        QCOMPARE(whole.rows.size(), std::size_t {11});
        QCOMPARE(whole.hidden, std::size_t {0});
        for (const archivetree::Row& row : whole.rows)
            QCOMPARE(row.more, std::uint32_t {0});
    }

    // What is cut is the depth of the big folder, not the folders after it: the
    // archive of a project has node_modules before src, and src is wanted.
    void treeKeepsEveryTopFolderWhenCutting()
    {
        std::vector<archiveproto::Member> members;
        for (int i = 0; i < 100; ++i)
            members.push_back(file(QByteArray("node_modules\\pkg\\file" + QByteArray::number(i) + ".js").constData()));
        members.push_back(file("src\\a.cpp"));
        members.push_back(file("src\\b.cpp"));
        members.push_back(file("docs\\readme.md"));
        const archivetree::Tree tree = archivetree::build(members, 12);
        // The three folders, then one level down (docs: 1, node_modules: pkg, src: 2), then room for 5 of pkg's files.
        QCOMPARE(namesOf(tree), (QStringList {u"docs\\"_s, u"  readme.md"_s, u"node_modules\\"_s, u"  pkg\\"_s, u"    file0.js"_s, u"    file1.js"_s,
                                     u"    file2.js"_s, u"    file3.js"_s, u"    file4.js"_s, u"    \u2026 95"_s, u"src\\"_s, u"  a.cpp"_s, u"  b.cpp"_s}));
        QCOMPARE(tree.hidden, std::size_t {95});
        QCOMPARE(tree.files, std::uint64_t {103});
        QCOMPARE(tree.folders, std::uint64_t {4});
        // Each folder's end takes in the row that says so.
        QCOMPARE(tree.rows[2].end, std::uint32_t {10}); // node_modules
        QCOMPARE(tree.rows[3].end, std::uint32_t {10}); // pkg
        QCOMPARE(tree.rows[9].more, std::uint32_t {95});
    }
    void treeMarksLockedFiles()
    {
        const archivetree::Tree tree = archivetree::build({file("a.txt", 1, true), file("b.txt", 1, false)}, 10);
        QVERIFY(tree.anyLocked);
        QVERIFY(tree.rows[0].locked && !tree.rows[1].locked);
    }

    // An archive's paths are anyone's: nothing in them may make the tree fail.
    void treeSurvivesStrangePaths()
    {
        std::string deep;
        for (int i = 0; i < 5000; ++i)
            deep += "d\\";
        deep += "file.txt";
        archiveproto::Member deepFile;
        deepFile.path = deep;
        deepFile.size = 7;
        const archivetree::Tree tree = archivetree::build({deepFile, file("a\\\\b.txt"), file("\\lead.txt"), file("trail\\"), file(""), folder(""), file("..\\up.txt")}, 100000);
        QCOMPARE(tree.files, std::uint64_t {4}); // the deep one, a\b, lead, up: "trail\" is a folder, the empty ones nothing
        QVERIFY(!tree.rows.empty());
        std::uint32_t deepest = 0;
        for (const archivetree::Row& row : tree.rows)
            deepest = std::max(deepest, row.depth);
        QVERIFY(deepest <= archivetree::kMaxDepth);
        QCOMPARE(tree.bytes, std::uint64_t {7 + 1 + 1 + 1}); // every file's size, once
    }

    void treeOpensAsDeepAsFits()
    {
        // One folder holding 20 folders of 20 files: the top folder opens, the 20 stay closed.
        std::vector<archiveproto::Member> members;
        for (int i = 0; i < 20; ++i) {
            for (int j = 0; j < 20; ++j)
                members.push_back(file(QByteArray("top\\sub" + QByteArray::number(i) + "\\f" + QByteArray::number(j)).constData()));
        }
        archivetree::Tree tree = archivetree::build(members, 10000);
        QCOMPARE(archivetree::openDepth(tree, 200), std::uint32_t {1}); // 1 + 20 rows show, 421 would not
        QCOMPARE(archivetree::openDepth(tree, 1000), std::uint32_t {2}); // everything
        QCOMPARE(archivetree::openDepth(tree, 5), std::uint32_t {0}); // the top level at least
        // Many files at the top: they all show, whatever the limit.
        members.clear();
        for (int i = 0; i < 300; ++i)
            members.push_back(file(QByteArray("f" + QByteArray::number(i)).constData()));
        members.push_back(file("dir\\inside"));
        tree = archivetree::build(members, 10000);
        QCOMPARE(archivetree::openDepth(tree, 200), std::uint32_t {0});
        QCOMPARE(archivetree::openDepth(archivetree::Tree {}, 200), std::uint32_t {0});
    }

    void treeOfManyMembersIsQuick()
    {
        std::vector<archiveproto::Member> members;
        members.reserve(archiveproto::kMaxMembers);
        for (std::size_t i = 0; i < archiveproto::kMaxMembers; ++i) {
            const std::string path = "project\\module" + std::to_string(i % 40) + "\\src\\part" + std::to_string(i % 977) + "\\file" + std::to_string(i) + ".cpp";
            members.push_back(file(path.c_str(), i));
        }
        QElapsedTimer timer;
        timer.start();
        const archivetree::Tree tree = archivetree::build(members, 5000);
        const qint64 ms = timer.elapsed();
        qInfo("a tree of %zu members (%zu rows kept): %lld ms", members.size(), tree.rows.size(), ms);
        // The 5000, and the rows that say where some are left out (here every folder of a part has one).
        QVERIFY2(tree.rows.size() >= 5000 && tree.rows.size() <= 2 * 5000, qPrintable(QString::number(tree.rows.size())));
        QCOMPARE(tree.files, std::uint64_t {archiveproto::kMaxMembers});
        QVERIFY2(ms < 10000, qPrintable(QString::number(ms))); // 0.8 s here; the order is the system's (CompareStringEx)
    }

    // ---- what the reader lists, in the sandboxed process -----------------------------

    void listsEachKind_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QStringList>("files");
        const QStringList sample {u"notes\\Read Me.TXT"_s, u"notes\\会议纪要.md"_s, u"合同\\2026 年度采购合同.docx"_s, u"合同\\附件\\报价单.xlsx"_s};
        for (const QString& name : {u"names-utf8.zip"_s, u"names-gbk.zip"_s, u"names-utf8-unflagged.zip"_s, u"files.7z"_s, u"files.tar"_s,
                 u"files.tar.gz"_s, u"files.tar.xz"_s, u"locked-files.7z"_s})
            QTest::newRow(qPrintable(name)) << name << sample;
        QTest::newRow("rar5.rar") << u"rar5.rar"_s << QStringList {u"helloworld.txt"_s};
    }
    void listsEachKind()
    {
        QFETCH(QString, name);
        QFETCH(QStringList, files);
        const DocExtractor::Listed listed = fixture(name);
        QCOMPARE(listed.status, extractproto::Status::Ok);
        QCOMPARE(listed.list.cut, archiveproto::Cut::None);
        QCOMPARE(filesOf(listed), [&] {
            QStringList sorted = files;
            sorted.sort();
            return sorted;
        }());
        // The tree of it as the preview would show it.
        const archivetree::Tree tree = archivetree::build(listed.list.members, 100);
        QCOMPARE(tree.files, std::uint64_t {static_cast<std::uint64_t>(files.size())});
        QVERIFY(!tree.rows.empty());
    }

    void listsSizesTimesAndLocks()
    {
        DocExtractor::Listed listed = fixture(u"files.7z"_s);
        QCOMPARE(listed.status, extractproto::Status::Ok);
        const archiveproto::Member* notes = nullptr;
        for (const archiveproto::Member& m : listed.list.members) {
            if (m.path == "notes\\会议纪要.md")
                notes = &m;
        }
        QVERIFY(notes);
        QCOMPARE(notes->size, std::uint64_t {35});
        QVERIFY(std::abs(notes->modified - 1'773'480'412) <= 86'400);
        QVERIFY(!notes->locked && !notes->folder);
        // Names in the clear, data behind a password: each file says so.
        listed = fixture(u"locked-files.7z"_s);
        QCOMPARE(listed.status, extractproto::Status::Ok);
        QVERIFY(!listed.list.members.empty());
        for (const archiveproto::Member& m : listed.list.members)
            QVERIFY2(m.locked || m.folder, m.path.c_str());
        QVERIFY(archivetree::build(listed.list.members, 100).anyLocked);
    }

    void listsOldZipNamesInTheCodePageOfTheirPc()
    {
        // names-gbk.zip does not say its names are GBK: read as the code page of this PC.
        const DocExtractor::Listed listed = fixture(u"names-gbk.zip"_s);
        QCOMPARE(listed.status, extractproto::Status::Ok);
        if (GetACP() != 936)
            QSKIP("the names are GBK: they read right on a PC whose code page is 936");
        QVERIFY(filesOf(listed).contains(u"合同\\附件\\报价单.xlsx"_s));
    }

    void saysWhatItCannotList()
    {
        // The names behind a password.
        QCOMPARE(fixture(u"locked-names.7z"_s).status, extractproto::Status::Encrypted);
        QCOMPARE(fixture(u"locked-names.rar"_s).status, extractproto::Status::Encrypted);
        // A text file called .zip.
        QCOMPARE(fixture(u"not-an-archive.zip"_s).status, extractproto::Status::Unsupported);
        // A file that is not there; a folder.
        const DocExtractor::Listed missing = fixture(u"no-such-file.zip"_s);
        QCOMPARE(missing.status, extractproto::Status::Failed);
        QVERIFY(!missing.retry);
        QCOMPARE(list(kFixtures).status, extractproto::Status::Failed);
        // A download cut short: what can still be read, and said cut.
        const DocExtractor::Listed cut = fixture(u"cut-short.zip"_s);
        QCOMPARE(cut.status, extractproto::Status::Ok);
        QCOMPARE(cut.list.cut, archiveproto::Cut::Damaged);
        QVERIFY(!cut.list.members.empty());
    }

    void listsManyMembers_data()
    {
        QTest::addColumn<int>("members");
        QTest::addColumn<int>("listed");
        QTest::addColumn<bool>("whole");
        QTest::newRow("50,000") << 50'000 << 50'000 << true;
        // One more than the reader takes: the list is cut there, and says so.
        QTest::newRow("one more than it reads") << static_cast<int>(archiveproto::kMaxMembers + 1) << static_cast<int>(archiveproto::kMaxMembers) << false;
    }
    void listsManyMembers()
    {
        QFETCH(int, members);
        QFETCH(int, listed);
        QFETCH(bool, whole);
        QTemporaryDir dir;
        mz_zip_archive zip {};
        QVERIFY(mz_zip_writer_init_heap(&zip, 0, 0));
        for (int i = 0; i < members; ++i) {
            const QByteArray name = "folder" + QByteArray::number(i % 200) + "/sub/file" + QByteArray::number(i) + ".txt";
            QVERIFY(mz_zip_writer_add_mem(&zip, name.constData(), "x", 1, MZ_NO_COMPRESSION));
        }
        void* buffer = nullptr;
        size_t size = 0;
        QVERIFY(mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size));
        QFile out(dir.filePath(u"many.zip"_s));
        QVERIFY(out.open(QIODevice::WriteOnly) && out.write(static_cast<const char*>(buffer), static_cast<qint64>(size)) == static_cast<qint64>(size));
        out.close();
        mz_zip_writer_end(&zip);
        std::free(buffer);

        QElapsedTimer timer;
        timer.start();
        const DocExtractor::Listed result = list(out.fileName());
        const qint64 ms = timer.elapsed();
        qInfo("the reader listed %zu of %d members of a %.1f MB zip: %lld ms; its process holds %.0f MB", result.list.members.size(), members,
            static_cast<double>(out.size()) / 1e6, ms, extractorPrivateMB());
        QCOMPARE(result.status, extractproto::Status::Ok);
        QCOMPARE(result.list.members.size(), static_cast<std::size_t>(listed));
        QCOMPARE(result.list.cut, whole ? archiveproto::Cut::None : archiveproto::Cut::Count);
        QVERIFY2(ms < 10000, qPrintable(QString::number(ms)));
    }
    // A .tar.gz is read from its start: the reader gives up when its time is
    // out, and says the list is cut, with what it has.
    void givesUpWhenItsTimeIsOut()
    {
        const QString path = largeTarGz();
        QVERIFY(!path.isEmpty());
        QElapsedTimer timer;
        timer.start();
        const DocExtractor::Listed listed = list(path, std::chrono::milliseconds(1));
        const qint64 ms = timer.elapsed();
        qInfo("a 400 MB .tar.gz (%.1f MB packed) with 1 ms: %lld ms, %zu members", static_cast<double>(QFileInfo(path).size()) / 1e6, ms,
            listed.list.members.size());
        QCOMPARE(listed.status, extractproto::Status::Ok);
        QCOMPARE(listed.list.cut, archiveproto::Cut::Time);
        QVERIFY(listed.list.members.size() <= 1); // big.bin at most: after.txt is past the time
        QVERIFY2(ms < 10000, qPrintable(QString::number(ms)));
        // Given the time, all of it.
        QElapsedTimer whole;
        whole.start();
        const DocExtractor::Listed all = list(path, std::chrono::seconds(20));
        qInfo("... and the whole of it with 20 s: %lld ms", whole.elapsed());
        QCOMPARE(all.status, extractproto::Status::Ok);
        QCOMPARE(all.list.cut, archiveproto::Cut::None);
        QCOMPARE(all.list.members.size(), std::size_t {2});
    }

    // Asked to stop in the middle of a read (the reader answers in a blink for
    // most: then it is the answer), the reader is ended, and the next list is
    // made by another.
    void aStoppedListLeavesTheNextOneAlone()
    {
        const QString path = largeTarGz();
        QVERIFY(!path.isEmpty());
        const DocExtractor::Listed stopped = list(path, std::chrono::seconds(20), [] { return true; });
        QVERIFY(stopped.retry || stopped.status == extractproto::Status::Ok);
        QVERIFY(stopped.retry == stopped.list.members.empty());
        QCOMPARE(fixture(u"files.7z"_s).status, extractproto::Status::Ok);
    }

    // GitHub #843: folder directory tree scan builds the same sorted tree,
    // respects depth/entry caps, and never descends into directory junctions.
    void listsFolderTreeBoundedWithoutFollowingJunctions()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        MadeLinks links;
        const QDir root(dir.path());
        QVERIFY(root.mkpath(u"sample/docs/deep/too-deep"_s));
        QVERIFY(root.mkpath(u"sample/src"_s));
        QVERIFY(root.mkpath(u"outside"_s));
        const auto touch = [](const QString& path, const QByteArray& bytes) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(bytes), bytes.size());
        };
        touch(root.filePath(u"sample/README.md"_s), "hello");
        touch(root.filePath(u"sample/docs/guide.txt"_s), "1234567890");
        touch(root.filePath(u"sample/docs/deep/too-deep/hidden.txt"_s), "deep");
        touch(root.filePath(u"outside/secret.txt"_s), "outside");
        QVERIFY(makeJunction(links << root.filePath(u"sample/link"_s), root.filePath(u"outside"_s)));

        archivetree::FolderScanOptions opts;
        opts.maxDepth = 3;
        opts.maxEntries = 100;
        const archivetree::FolderScan scan = archivetree::listFolder(
            QDir::toNativeSeparators(root.filePath(u"sample"_s)).toStdWString(), opts);
        QVERIFY(!scan.cutByTime);
        QVERIFY(!scan.cutByCount);
        QVERIFY(scan.cutByDepth);
        const archivetree::Tree tree = archivetree::build(scan.members, 100);
        const QStringList names = namesOf(tree);
        QVERIFY(names.contains(u"docs\\"_s));
        QVERIFY(names.contains(u"link\\"_s));
        QVERIFY(names.contains(u"README.md"_s));
        QVERIFY(names.contains(u"  guide.txt"_s));
        QVERIFY(!names.contains(u"  secret.txt"_s)); // junction was NOT followed
        QVERIFY(!names.contains(u"      hidden.txt"_s)); // depth cap respected
        QCOMPARE(tree.bytes, std::uint64_t {15});

        opts.maxEntries = 2;
        const archivetree::FolderScan capped = archivetree::listFolder(
            QDir::toNativeSeparators(root.filePath(u"sample"_s)).toStdWString(), opts);
        QVERIFY(capped.cutByCount);
        QCOMPARE(capped.members.size(), std::size_t {2});
    }

private:
    // The .tar.gz of givesUpWhenItsTimeIsOut, made once.
    QString largeTarGz()
    {
        if (!m_large.isValid())
            return {};
        const QString path = m_large.filePath(u"large.tar.gz"_s);
        if (!QFileInfo::exists(path))
            writeLargeTarGz(path, 400ll << 20);
        return QFileInfo::exists(path) ? path : QString();
    }
    QTemporaryDir m_large;
};

QTEST_GUILESS_MAIN(TestArchivePreview)
#include "tst_archivepreview.moc"
