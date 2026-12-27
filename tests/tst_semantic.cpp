// The winshun.semantic plugin's pieces that need no Win顺 and no model
// (src/semantic-plugin): passages, the vector store, the settings of the
// model services, and how the 本地模型 plugin is asked which model it runs
// (a local server plays it). And WinShunSemantic.exe itself, spoken to as
// Win顺 speaks to it, where it offers the 本地模型 plugin on its card.

#include "Chunker.h"
#include "FileHold.h"
#include "Embedder.h"
#include "Store.h"

#include <QFile>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

#include <psapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <random>
#include <thread>

using namespace Qt::StringLiterals;
using namespace semantic;

namespace {

std::vector<float> unit(std::size_t dims, unsigned seed)
{
    std::mt19937 random(seed);
    std::normal_distribution<float> normal;
    std::vector<float> v(dims);
    double sum = 0;
    for (float& x : v) {
        x = normal(random);
        sum += static_cast<double>(x) * x;
    }
    for (float& x : v)
        x = static_cast<float>(x / std::sqrt(sum));
    return v;
}

// `base` turned a little: close to it, not the same.
std::vector<float> nudged(const std::vector<float>& base, unsigned seed, float amount)
{
    std::vector<float> noise = unit(base.size(), seed);
    double sum = 0;
    for (std::size_t i = 0; i < base.size(); ++i) {
        noise[i] = base[i] + amount * noise[i];
        sum += static_cast<double>(noise[i]) * noise[i];
    }
    for (float& x : noise)
        x = static_cast<float>(x / std::sqrt(sum));
    return noise;
}

NewFile file(const std::string& path, std::uint32_t stamp, std::vector<std::vector<float>> vectors)
{
    NewFile f;
    f.path = path;
    f.stamp = stamp;
    int n = 0;
    for (auto& v : vectors)
        f.passages.push_back({"[page " + std::to_string(++n) + "]", "passage " + std::to_string(n) + " of " + path, std::move(v)});
    return f;
}

// What this process has committed (the memory a job's limit counts).
std::size_t processCommit()
{
    PROCESS_MEMORY_COUNTERS_EX counters {sizeof counters};
    ::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters);
    return static_cast<std::size_t>(counters.PagefileUsage);
}

} // namespace

class TestSemantic : public QObject {
    Q_OBJECT

private slots:
    void passagesFollowLinesAndMarks()
    {
        std::string text = "[page 1]\n";
        for (int i = 0; i < 30; ++i)
            text += "这是第一页的一行文字，二十个字左右。\n"; // 18 characters + newline each
        text += "\n[page 2]\nshort\n";
        const std::vector<Passage> parts = passages(text);
        QVERIFY(parts.size() >= 2);
        QCOMPARE(parts.front().where, std::string("[page 1]"));
        for (const Passage& p : parts) {
            QVERIFY(codePoints(p.text) <= kMost);
            QVERIFY(p.text.find("[page") == std::string::npos); // marks are not text
        }
        QCOMPARE(parts.back().where, std::string("[page 2]"));
        QCOMPARE(parts.back().text, std::string("short"));
        // Whole lines: none is cut in the middle.
        for (const Passage& p : parts) {
            if (p.where == "[page 1]")
                QVERIFY(p.text.ends_with("。"));
        }
    }

    void passagesCutLongLinesAndStop()
    {
        const std::string line(5000, 'x'); // one line of 5000 characters
        const std::vector<Passage> parts = passages(line + "\n");
        QCOMPARE(parts.size(), std::size_t {5});
        for (const Passage& p : parts)
            QCOMPARE(codePoints(p.text), kMost);
        // Never half a character, however long the line.
        std::string chinese;
        for (int i = 0; i < 2500; ++i)
            chinese += "字";
        for (const Passage& p : passages(chinese))
            QCOMPARE(p.text.size() % 3, std::size_t {0});
        // A huge file gives at most kMostPassages.
        std::string many;
        for (int i = 0; i < 2000; ++i)
            many += std::string(700, 'a') + "\n";
        QCOMPARE(passages(many).size(), kMostPassages);
        QVERIFY(passages("").empty());
        QVERIFY(passages("\n\n  \n").empty());
    }

    void snippetFoldsSpace()
    {
        QCOMPARE(snippet("a  b\n\nc", 10), std::string("a b c"));
        QCOMPARE(snippet("一二三四五", 3), std::string("一二三…"));
        QCOMPARE(snippet("  lead", 10), std::string("lead"));
    }

    void signedScoresAndOddDimensions()
    {
        for (unsigned dims : {1u, 15u, 16u, 17u, 31u, 32u, 65u, 1024u, 8192u}) {
            QTemporaryDir dir;
            Store store(dir.path().toStdWString() + L"\\semantic");
            QVERIFY(store.open("signed"));
            std::vector<float> a(dims, 1.0f);
            for (unsigned i = 0; i < dims; i += 3)
                a[i] = -1.0f;
            auto b = a;
            for (float& value : b)
                value = -value;
            store.add(file("same", 1, {a}));
            store.add(file("opposite", 1, {b}));
            QVERIFY(store.flush());
            QVERIFY(store.search(a, 0).empty());
            const auto hits = store.search(a, 2);
            QCOMPARE(hits.size(), std::size_t(2));
            QCOMPARE(hits.front().score, float(dims));
            QCOMPARE(hits.back().score, -float(dims));
        }
    }
    void storeFindsReplacesRemoves()
    {
        QTemporaryDir dir;
        const std::wstring folder = dir.path().toStdWString() + L"\\semantic";
        const auto a = unit(64, 1);
        const auto b = unit(64, 2);
        const auto c = unit(64, 3);
        {
            Store store(folder);
            QVERIFY(store.open("model-1"));
            store.add(file("C:\\docs\\a.docx", 1, {a, unit(64, 10)}));
            store.add(file("C:\\docs\\b.pdf", 1, {b}));
            store.add(file("C:\\docs\\empty.pdf", 7, {})); // no text: kept, not searched
            QVERIFY(store.flush());
            QCOMPARE(store.files(), std::size_t {3});
            QCOMPARE(store.passages(), std::size_t {3});

            std::vector<Hit> hits = store.search(nudged(a, 5, 0.3f), 10);
            QCOMPARE(hits.size(), std::size_t {2});
            QCOMPARE(hits.front().path, std::string("C:\\docs\\a.docx"));
            QCOMPARE(hits.front().where, std::string("[page 1]"));
            QVERIFY(hits.front().score > 0.8f && hits.front().score > hits.back().score);
            QCOMPARE(store.search(nudged(b, 6, 0.3f), 1).front().path, std::string("C:\\docs\\b.pdf"));

            // The file changed: its new passages replace the old ones (a later segment).
            store.add(file("C:\\docs\\a.docx", 2, {c}));
            store.remove("C:\\docs\\b.pdf");
            QVERIFY(store.flush());
            QCOMPARE(store.files(), std::size_t {2});
            QCOMPARE(store.stamps().at("C:\\docs\\a.docx"), 2u);
            hits = store.search(a, 10);
            QCOMPARE(hits.size(), std::size_t {1});
            QCOMPARE(hits.front().path, std::string("C:\\docs\\a.docx"));
            QVERIFY(hits.front().score < 0.5f); // a's old passages are gone
            QVERIFY(store.search(c, 1).front().score > 0.98f); // int8: close to exact
        }
        // Opened again: the same.
        {
            Store store(folder);
            QVERIFY(store.open("model-1"));
            QCOMPARE(store.files(), std::size_t {2});
            QCOMPARE(store.stamps().at("C:\\docs\\a.docx"), 2u);
            QVERIFY(!store.stamps().contains("C:\\docs\\b.pdf"));
            QCOMPARE(store.search(c, 1).front().path, std::string("C:\\docs\\a.docx"));
        }
        // Which model it was held by another program: that is not another model.
        {
            FileHold hold(dir.path() + QStringLiteral("/semantic/model.txt"));
            QVERIFY(hold.held());
            Store store(folder);
            QVERIFY(!store.open("model-1"));
            hold.let();
            QVERIFY(store.open("model-1"));
            QCOMPARE(store.files(), std::size_t {2});
        }
        // Another model: nothing of the old one is kept.
        {
            Store store(folder);
            QVERIFY(store.open("model-2"));
            QCOMPARE(store.files(), std::size_t {0});
            QVERIFY(store.search(c, 5).empty());
        }
    }

    void storeCompacts()
    {
        QTemporaryDir dir;
        const std::wstring folder = dir.path().toStdWString() + L"\\semantic";
        Store store(folder);
        QVERIFY(store.open("m"));
        // Many small segments of the same files, replaced again and again.
        for (unsigned round = 0; round < 30; ++round) {
            for (unsigned f = 0; f < 50; ++f)
                store.add(file("C:\\f" + std::to_string(f) + ".docx", round, {unit(32, round * 100 + f)}));
            QVERIFY(store.flush());
        }
        QCOMPARE(store.files(), std::size_t {50});
        QVERIFY(store.compactIfWorth());
        int segments = 0;
        WIN32_FIND_DATAW found;
        const HANDLE find = ::FindFirstFileW((folder + L"\\seg-*").c_str(), &found);
        for (BOOL more = find != INVALID_HANDLE_VALUE; more; more = ::FindNextFileW(find, &found))
            ++segments;
        ::FindClose(find);
        QCOMPARE(segments, 1);
        QCOMPARE(store.files(), std::size_t {50});
        QCOMPARE(store.passages(), std::size_t {50});
        QCOMPARE(store.stamps().at("C:\\f7.docx"), 29u);
        QCOMPARE(store.search(unit(32, 29 * 100 + 7), 1).front().path, std::string("C:\\f7.docx"));
    }

    // Compacting reads the records straight from the mapped segments. It used
    // to copy the whole index into memory first: hundreds of MB for tens of
    // thousands of files, in a plugin that lives under a 512 MB limit
    // (memoryMB), so std::bad_alloc ended the process with c0000409, on every
    // start, until Win顺 switched it off (a report, 2026-12-15).
    void storeCompactsWithoutCopyingTheIndex()
    {
        QTemporaryDir dir;
        const std::wstring folder = dir.path().toStdWString() + L"\\semantic";
        Store store(folder);
        QVERIFY(store.open("m"));
        std::vector<std::vector<float>> some; // vectors of a real model's size, a few reused: only the bytes count here
        for (unsigned i = 0; i < 16; ++i)
            some.push_back(unit(1024, i));
        for (unsigned f = 0; f < 6000; ++f) {
            std::vector<std::vector<float>> vectors;
            for (unsigned k = 0; k < 8; ++k)
                vectors.push_back(some[(f + k) % some.size()]);
            store.add(file("C:\\docs\\f" + std::to_string(f) + ".docx", 1, std::move(vectors)));
            if (f % 20 == 19)
                QVERIFY(store.flush());
        }
        QVERIFY(store.flush());

        const std::size_t before = processCommit();
        std::atomic<bool> done {false};
        std::atomic<std::size_t> peak {before};
        std::thread sampler([&] {
            while (!done) {
                const std::size_t now = processCommit();
                std::size_t seen = peak;
                while (now > seen && !peak.compare_exchange_weak(seen, now)) {
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
        const bool compacted = store.compactIfWorth();
        done = true;
        sampler.join();
        QVERIFY(compacted);

        qint64 indexBytes = 0;
        WIN32_FIND_DATAW found;
        const HANDLE find = ::FindFirstFileW((folder + L"\\seg-*.bin").c_str(), &found);
        int segments = 0;
        for (BOOL more = find != INVALID_HANDLE_VALUE; more; more = ::FindNextFileW(find, &found)) {
            indexBytes += (static_cast<qint64>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
            ++segments;
        }
        ::FindClose(find);
        QCOMPARE(segments, 1);
        QVERIFY(indexBytes > 40 * 1024 * 1024);
        const qint64 grew = static_cast<qint64>(peak.load()) - static_cast<qint64>(before);
        QVERIFY2(grew < indexBytes / 4, qPrintable(u"commit grew by %1 MB while compacting an index of %2 MB"_s.arg(grew >> 20).arg(indexBytes >> 20)));
        QCOMPARE(store.files(), std::size_t {6000});
        QCOMPARE(store.search(some[3], 1).size(), std::size_t {1});
    }

    // Memory runs out while the index is read (the plugin lives under a limit,
    // memoryMB, and a big enough index does not fit): the exception goes to the
    // caller, and what was half read must not stay behind pointing into a
    // segment that is gone (the next search read freed pages), nor stop the
    // index from loading once there is memory again.
    void storeStaysConsistentWhenMemoryRunsOut()
    {
        QTemporaryDir dir;
        const std::wstring folder = dir.path().toStdWString() + L"\\semantic";
        const auto a = unit(8, 1); // vectors are mapped, not on the heap: small ones make the heap the part that matters
        {
            Store store(folder);
            QVERIFY(store.open("m"));
            for (unsigned f = 0; f < 80000; ++f) {
                store.add(file("C:\\docs\\f" + std::to_string(f) + ".docx", 1, {a}));
                if (f % 2000 == 1999)
                    QVERIFY(store.flush());
            }
            QVERIFY(store.flush());
        }
        const HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
        if (!job || !::AssignProcessToJobObject(job, ::GetCurrentProcess()))
            QSKIP("this process cannot be given a memory limit here");
        const auto limit = [job](std::size_t bytes) { // 0: none
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION info {};
            if (bytes) {
                info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
                info.ProcessMemoryLimit = bytes;
            }
            return ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof info) != 0;
        };

        Store store(folder);
        bool threw = false;
        QVERIFY(limit(processCommit() + (3 << 20))); // the index needs about 20 MB of heap
        try {
            store.open("m");
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        QVERIFY(limit(0));
        QVERIFY(threw);
        QCOMPARE(store.files(), std::size_t {0});
        QCOMPARE(store.passages(), std::size_t {0});
        QVERIFY(store.search(a, 5).empty()); // reads nothing that is gone

        // Memory is there again: the index on disk is whole, and loads.
        QVERIFY(store.open("m"));
        QCOMPARE(store.files(), std::size_t {80000});
        QCOMPARE(store.search(a, 1).size(), std::size_t {1});
        ::CloseHandle(job);
    }

    // What the card says when the index does not fit in the plugin's memory:
    // the limit when it is known, and the one thing to do about it.
    void outOfMemoryTextNamesTheLimitAndTheWay()
    {
        const std::string zh = outOfMemoryText(512, true);
        QVERIFY2(zh.find("512 MB") != std::string::npos, zh.c_str());
        QVERIFY2(zh.find("只看这些文件夹") != std::string::npos, zh.c_str());
        const std::string en = outOfMemoryText(512, false);
        QVERIFY2(en.find("512 MB") != std::string::npos, en.c_str());
        QVERIFY2(en.find("Only these folders") != std::string::npos, en.c_str());
        // No limit to read: no "0 MB".
        QVERIFY(outOfMemoryText(0, true).find("0 MB") == std::string::npos);
        QVERIFY(outOfMemoryText(0, false).find("0 MB") == std::string::npos);
        QVERIFY(outOfMemoryText(0, true).find("只看这些文件夹") != std::string::npos);
    }

    // The limit is read from the job the process is in, as Win顺 sets it.
    void memoryLimitIsReadFromTheJob()
    {
        const HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
        if (!job || !::AssignProcessToJobObject(job, ::GetCurrentProcess()))
            QSKIP("this process cannot be given a memory limit here");
        const auto limit = [job](std::size_t bytes) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION info {};
            if (bytes) {
                info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
                info.ProcessMemoryLimit = bytes;
            }
            return ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof info) != 0;
        };
        QVERIFY(limit(std::size_t {1536} << 20));
        QCOMPARE(memoryLimitMB(), std::size_t {1536});
        QVERIFY(limit(0));
        QCOMPARE(memoryLimitMB(), std::size_t {0});
        ::CloseHandle(job);
    }

    // A segment damaged part-way (power cut after the rename, a disk that
    // lied): the records before the bad one stay searchable and the ones it
    // cut off are read again. The segment is never unmapped under records
    // that still point into it (that was a crash in the first search).
    void storeKeepsWhatPrecedesADamagedRecord()
    {
        QTemporaryDir dir;
        const std::wstring folder = dir.path().toStdWString() + L"\\semantic";
        const auto a = unit(64, 1);
        const auto b = unit(64, 2);
        {
            Store store(folder);
            QVERIFY(store.open("m"));
            store.add(file("C:\\docs\\a.docx", 1, {a}));
            store.add(file("C:\\docs\\b.pdf", 1, {b}));
            QVERIFY(store.flush());
        }
        // A record is its type byte, the path's length (2 bytes), the path…
        QFile segment(dir.path() + u"/semantic/seg-00000001.bin"_s);
        QVERIFY(segment.open(QIODevice::ReadWrite));
        QByteArray bytes = segment.readAll();
        const qsizetype at = bytes.indexOf("C:\\docs\\b.pdf");
        QVERIFY(at > 3);
        bytes[at - 3] = 0x7F; // a type no record has
        QVERIFY(segment.seek(0));
        QCOMPARE(segment.write(bytes), bytes.size());
        segment.close();

        {
            Store store(folder);
            QVERIFY(store.open("m"));
            QCOMPARE(store.files(), std::size_t {1});
            QVERIFY(!store.stamps().contains("C:\\docs\\b.pdf")); // read again by the next pass
            const std::vector<Hit> hits = store.search(a, 5); // reads the mapped segment
            QCOMPARE(hits.size(), std::size_t {1});
            QCOMPARE(hits.front().path, std::string("C:\\docs\\a.docx"));
            QVERIFY(hits.front().score > 0.98f);
            // Read again: written after the damaged one, found beside the first.
            store.add(file("C:\\docs\\b.pdf", 2, {b}));
            QVERIFY(store.flush());
            QCOMPARE(store.files(), std::size_t {2});
            QCOMPARE(store.search(b, 1).front().path, std::string("C:\\docs\\b.pdf"));
            QCOMPARE(store.search(a, 1).front().path, std::string("C:\\docs\\a.docx"));
        }
        Store store(folder);
        QVERIFY(store.open("m"));
        QCOMPARE(store.files(), std::size_t {2});
        QCOMPARE(store.search(b, 1).front().path, std::string("C:\\docs\\b.pdf"));
        QCOMPARE(store.search(a, 1).front().path, std::string("C:\\docs\\a.docx"));
    }

    void providers()
    {
        using winshun::Json;
        Provider p = providerFrom(Json::Object {{"provider", "ollama"}}, true);
        QVERIFY(p.configured()); // a local one needs no key
        QVERIFY(p.local);
        QCOMPARE(p.model, std::string("qwen3-embedding:0.6b"));
        QVERIFY(p.queryPrefix.starts_with("Instruct:"));
        QVERIFY(p.docPrefix.empty());

        p = providerFrom(Json::Object {{"provider", "bailian"}}, true);
        QVERIFY(!p.configured()); // no key yet
        p = providerFrom(Json::Object {{"provider", "bailian"}, {"bailianKey", " sk-1 "}}, true);
        QVERIFY(p.configured());
        QCOMPARE(p.key, std::string("sk-1"));
        QCOMPARE(p.batch, 10); // its limit

        // Another endpoint, written with /embeddings or a trailing slash.
        p = providerFrom(Json::Object {{"provider", "custom"}, {"endpoint", "http://localhost:8080/v1/embeddings"}, {"model", "intfloat/multilingual-e5-small"}}, true);
        QCOMPARE(p.endpoint, std::string("http://localhost:8080/v1"));
        QVERIFY(p.local && p.configured());
        QCOMPARE(p.queryPrefix, std::string("query: "));
        QCOMPARE(p.docPrefix, std::string("passage: "));
        p = providerFrom(Json::Object {{"provider", "custom"}, {"endpoint", "https://api.example.com/v1/"}, {"model", "m"}}, true);
        QCOMPARE(p.endpoint, std::string("https://api.example.com/v1"));
        QVERIFY(!p.local && !p.configured());

        // The signature changes with what the vectors depend on.
        const Provider q = providerFrom(Json::Object {{"provider", "ollama"}, {"model", "bge-m3"}}, true);
        QVERIFY(q.signature() != providerFrom(Json::Object {{"provider", "ollama"}}, true).signature());
        QCOMPARE(providerFrom(Json::Object {{"provider", "nonsense"}}, true).id, std::string("none"));
        QVERIFY(!providerFrom(Json::Object {}, true).configured());
    }

    // The 本地模型 plugin: no key, its own port, and the model it says it runs.
    void localProvider()
    {
        using winshun::Json;
        Provider p = providerFrom(Json::Object {{"provider", "local"}}, true);
        QVERIFY(p.local && p.modelFromService);
        QVERIFY(!p.configured()); // until the model is known
        QCOMPARE(p.endpoint, std::string("http://127.0.0.1:39281/v1"));
        // The endpoint field is shared by every service: one left from another
        // service is not where the local model is.
        QCOMPARE(providerFrom(Json::Object {{"provider", "local"}, {"endpoint", "https://api.openai.com/v1"}}, true).endpoint,
            std::string("http://127.0.0.1:39281/v1"));
        setModel(p, "qwen3-embedding-0.6b");
        QVERIFY(p.configured());
        QVERIFY(p.queryPrefix.starts_with("Instruct:")); // its family's prefix
        Provider other = p;
        setModel(other, "bge-m3-q4_k_m");
        QVERIFY(other.queryPrefix.empty());
        QVERIFY(other.signature() != p.signature()); // another model: another index
        // Nor the model field: the model is the one the plugin says it runs
        // (a name left from another service would give the wrong prefixes).
        p = providerFrom(Json::Object {{"provider", "local"}, {"model", "BAAI/bge-m3"}, {"apiKey", "sk-1"}}, true);
        QVERIFY(p.modelFromService && !p.configured() && p.model.empty() && p.key.empty());
    }

    // Each service reads only the fields its card shows (showWhen): the
    // endpoint and the model are shared, and one left from another service
    // is not this one's; each cloud keeps its own key.
    void providersReadTheirOwnFields()
    {
        using winshun::Json;
        const auto with = [](const char* provider) {
            return providerFrom(Json::Object {{"provider", provider}, {"endpoint", "http://127.0.0.1:8080/v1"},
                {"model", "intfloat/multilingual-e5-small"}, {"siliconflowKey", "sk-sf"}, {"bailianKey", "sk-bl"}}, true);
        };
        // A cloud preset at its own address, with its own key.
        Provider p = with("siliconflow");
        QCOMPARE(p.endpoint, std::string("https://api.siliconflow.cn/v1"));
        QCOMPARE(p.key, std::string("sk-sf"));
        QCOMPARE(p.model, std::string("intfloat/multilingual-e5-small")); // the model is its to choose
        QCOMPARE(with("bailian").key, std::string("sk-bl"));
        QVERIFY(with("openai").key.empty()); // not another service's
        QVERIFY(!with("openai").configured());
        // A server on this computer at its port; another API at its address, and no key unless its own.
        QCOMPARE(with("ollama").endpoint, std::string("http://127.0.0.1:8080/v1"));
        QCOMPARE(with("lmstudio").endpoint, std::string("http://127.0.0.1:8080/v1"));
        QVERIFY(with("ollama").key.empty());
        p = with("custom");
        QCOMPARE(p.endpoint, std::string("http://127.0.0.1:8080/v1"));
        QVERIFY(p.key.empty() && p.local && p.configured());
        // The shared key of 1.2.1 and earlier, for a service without its own.
        p = providerFrom(Json::Object {{"provider", "openai"}, {"apiKey", "sk-old"}}, true);
        QCOMPARE(p.key, std::string("sk-old"));
        p = providerFrom(Json::Object {{"provider", "openai"}, {"apiKey", "sk-old"}, {"openaiKey", "sk-new"}}, true);
        QCOMPARE(p.key, std::string("sk-new"));
    }

    void localModelIsAsked()
    {
        using winshun::Json;
        // The plugin's relay, played: /v1/models as told, /v1/embeddings refused as it refuses.
        // (No raw strings: moc loses the class after one with a quote before its parenthesis.)
        const auto json = [](const Json& value) { return QByteArray::fromStdString(value.dump()); };
        const Json chat = Json::Object {{"id", "qwen3.5-2b"}, {"kind", "chat"}};
        const Json embedding = Json::Object {{"id", "bge-m3"}, {"kind", "embedding"}};
        QByteArray models = json(Json::Object {{"object", "list"}, {"data", Json::Array {chat, embedding}}});
        const QByteArray refusal = json(Json::Object {{"error",
            Json::Object {{"message", "还没下载嵌入模型"}, {"type", "winshun_local_model"}, {"code", "no_model"}}}});
        int probes = 0;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                    const QByteArray request = socket->peek(1 << 16);
                    const qsizetype head = request.indexOf("\r\n\r\n");
                    if (head < 0)
                        return;
                    const bool post = request.startsWith("POST ");
                    if (post && !request.mid(head + 4).contains(']')) // its body is still to come
                        return;
                    socket->readAll();
                    probes += post;
                    const QByteArray body = post ? refusal : models;
                    socket->write((post ? "HTTP/1.1 503 Service Unavailable\r\n" : "HTTP/1.1 200 OK\r\n")
                        + QByteArray("Content-Type: application/json\r\nConnection: close\r\nContent-Length: ") + QByteArray::number(body.size())
                        + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        const Provider p = providerFrom(
            Json::Object {{"provider", "local"}, {"localEndpoint", "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1"}}, true);
        bool loading = true;
        const auto ask = [&](std::string& model) {
            auto answer = std::async(std::launch::async, [&] { return localModel(p, true, model, &loading); });
            while (answer.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            return answer.get();
        };
        std::string model;
        QCOMPARE(ask(model), std::string());
        QCOMPARE(model, std::string("bge-m3")); // the one that embeds, not the one that chats
        QVERIFY(!loading); // a plugin before 1.2.6 does not say
        QCOMPARE(probes, 0);
        Json busy = embedding;
        busy.set("loading", true);
        models = json(Json::Object {{"object", "list"}, {"data", Json::Array {chat, busy}}});
        QCOMPARE(ask(model), std::string());
        QVERIFY(loading);

        // None yet: it is asked for one, and its own words come back.
        models = json(Json::Object {{"object", "list"}, {"data", Json::Array {chat}}});
        model.clear();
        QCOMPARE(ask(model), std::string("还没下载嵌入模型"));
        QVERIFY(model.empty());
        QCOMPARE(probes, 1);

        // Not running: said so, with where to turn it on.
        server.close();
        const std::string away = ask(model);
        QVERIFY2(away.find("没在运行") != std::string::npos, away.c_str());
    }

    // No model service chosen and the 本地模型 plugin on this computer: the
    // card and the row in the search box offer it, and one click sets it
    // (winshun/settings/update). Chosen, without its embedding model: the
    // card says it waits for it, with their card a click away (Win顺 0.57.0,
    // statusCards).
    void protocolOffersTheLocalModels()
    {
        using winshun::Json;
        const auto json = [](const Json& value) { return QByteArray::fromStdString(value.dump()); };
        const QByteArray models = json(Json::Object {{"object", "list"}, {"data", Json::Array {Json::Object {{"id", "qwen3.5-2b"}, {"kind", "chat"}}}}});
        const QByteArray refusal = json(Json::Object {{"error",
            Json::Object {{"message", "no embedding model yet"}, {"type", "winshun_local_model"}, {"code", "no_model"}}}});
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                    const QByteArray request = socket->peek(1 << 16);
                    const qsizetype head = request.indexOf("\r\n\r\n");
                    if (head < 0)
                        return;
                    const bool post = request.startsWith("POST ");
                    if (post && !request.mid(head + 4).contains(']'))
                        return;
                    socket->readAll();
                    const QByteArray body = post ? refusal : models;
                    socket->write((post ? "HTTP/1.1 503 Service Unavailable\r\n" : "HTTP/1.1 200 OK\r\n")
                        + QByteArray("Content-Type: application/json\r\nConnection: close\r\nContent-Length: ") + QByteArray::number(body.size())
                        + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        const std::string endpoint = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1";

        QTemporaryDir data;
        QVERIFY(data.isValid());
        QProcess process;
        QByteArray output;
        std::map<long long, Json> replies;
        std::vector<Json> statuses;
        std::vector<Json> updates;
        connect(&process, &QProcess::readyReadStandardOutput, &process, [&] {
            output += process.readAllStandardOutput();
            while (output.contains('\n')) {
                const auto end = output.indexOf('\n');
                const auto message = Json::parse(output.first(end).toStdString());
                output.remove(0, end + 1);
                if (!message)
                    continue;
                const std::string method = (*message)["method"].toString();
                if (method.empty() && (*message)["id"].isNumber())
                    replies[(*message)["id"].toInt()] = *message;
                else if (method == "winshun/status")
                    statuses.push_back((*message)["params"]);
                else if (method == "winshun/settings/update")
                    updates.push_back((*message)["params"]["settings"]);
            }
        });
        process.start(QCoreApplication::applicationDirPath() + u"/WinShunSemantic.exe"_s);
        QVERIFY(process.waitForStarted());
        const auto send = [&](const char* method, Json params, int id = 0) {
            Json message(Json::Object {{"jsonrpc", "2.0"}, {"method", method}, {"params", std::move(params)}});
            if (id)
                message.set("id", id);
            process.write(QByteArray::fromStdString(message.dump()) + '\n');
        };
        const auto lineSays = [&](const std::string& words) {
            return QTest::qWaitFor([&] { return !statuses.empty() && statuses.back()["text"].toString().find(words) != std::string::npos; }, 10000);
        };

        send("initialize", Json::Object {{"locale", "zh"}, {"dataDir", data.path().toStdString()},
            {"capabilities", Json::Object {{"settingsLinks", true}, {"statusCards", true}}},
            {"settings", Json::Object {{"provider", "none"}, {"localEndpoint", endpoint}}}}, 1);
        QVERIFY(QTest::qWaitFor([&] { return replies.contains(1); }, 5000));
        QVERIFY2(lineSays("本机装了“本地模型”"), statuses.empty() ? "no line" : statuses.back().dump().c_str());
        QCOMPARE(statuses.back()["actions"].toArray().size(), std::size_t(1));
        QCOMPARE(statuses.back()["actions"].toArray()[0]["id"].toString(), std::string("uselocal"));
        QVERIFY(statuses.back()["text"].toString().find("下载嵌入模型") != std::string::npos); // none there yet

        send("query", Json::Object {{"queryId", 1}, {"command", "find"}, {"text", ""}}, 2);
        QVERIFY(QTest::qWaitFor([&] { return replies.contains(2); }, 5000));
        const Json row = replies[2]["result"]["items"].toArray()[0];
        QCOMPARE(row["id"].toString(), std::string("uselocal"));
        QCOMPARE(row["actions"].toArray()[0]["id"].toString(), std::string("uselocal"));

        send("action", Json::Object {{"command", "find"}, {"action", "uselocal"}, {"item", row}, {"trigger", "query"}}, 3);
        QVERIFY(QTest::qWaitFor([&] { return replies.contains(3) && !updates.empty(); }, 5000));
        QCOMPARE(updates.back()["provider"].toString(), std::string("local"));

        // Win顺 hands the setting back; no embedding model there yet.
        send("settingsChanged", Json::Object {{"settings", Json::Object {{"provider", "local"}, {"localEndpoint", endpoint}}}});
        QVERIFY2(lineSays("语义索引在等本地模型：no embedding model yet"), statuses.back().dump().c_str());
        const Json::Array& buttons = statuses.back()["actions"].toArray();
        QCOMPARE(buttons.size(), std::size_t(2));
        QCOMPARE(buttons[0]["id"].toString(), std::string("localmodel"));
        QCOMPARE(buttons[1]["id"].toString(), std::string("retry"));
        send("action", Json::Object {{"command", ""}, {"action", "localmodel"}, {"item", Json::Object {}}, {"trigger", "status"}}, 4);
        QVERIFY(QTest::qWaitFor([&] { return replies.contains(4); }, 5000));
        QCOMPARE(replies[4]["result"]["effects"].toArray()[0]["url"].toString(), std::string("winshun:settings/plugin/winshun.localmodel"));

        send("shutdown", Json::Object {}, 5);
        QVERIFY(QTest::qWaitFor([&] { return process.state() == QProcess::NotRunning; }, 10000));
    }

    // Issue #879: local model batches keep requests small (2 passages per call),
    // split and retry when a batch times out right after a cold load or on a
    // slow CPU (when /v1/models already shows loading=false), retry when the PC
    // slept mid-request, keep waiting when loading=true, and log diagnostics
    // without leaking passage text.
    void localBatchTimeoutRecoveryAndDiagnostics()
    {
        using winshun::Json;
        const auto json = [](const Json& value) { return QByteArray::fromStdString(value.dump()); };

        // Local preset uses a small batch matching llama-server's 2 slots.
        Provider localPreset = providerFrom(Json::Object {{"provider", "local"}}, true);
        QCOMPARE(localPreset.batch, 2);

        struct ServerState {
            bool loading = false;
            int stallFirst = 0; // first N POST /v1/embeddings calls stall past timeout
            bool stallMulti = false; // POST with >1 input stalls past timeout
            int posts = 0;
            std::vector<int> postSizes;
        } state;

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [&, socket, buffer] {
                    buffer->append(socket->readAll());
                    const qsizetype headEnd = buffer->indexOf("\r\n\r\n");
                    if (headEnd < 0)
                        return;
                    const QByteArray head = buffer->left(headEnd);
                    qsizetype contentLength = 0;
                    for (const QByteArray& line : head.split('\n')) {
                        if (line.toLower().startsWith("content-length:"))
                            contentLength = line.mid(15).trimmed().toLongLong();
                    }
                    if (buffer->size() < headEnd + 4 + contentLength)
                        return;
                    const QByteArray bodyBytes = buffer->mid(headEnd + 4, contentLength);
                    if (head.startsWith("GET ")) {
                        const QByteArray models = json(Json::Object {
                            {"object", "list"},
                            {"data", Json::Array {Json::Object {{"id", "qwen3-embedding-0.6b"}, {"kind", "embedding"}, {"loading", state.loading}}}}});
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                            + QByteArray::number(models.size()) + "\r\n\r\n" + models);
                        socket->disconnectFromHost();
                        return;
                    }
                    ++state.posts;
                    const auto parsed = Json::parse(bodyBytes.toStdString());
                    const int count = parsed ? static_cast<int>((*parsed)["input"].toArray().size()) : 0;
                    state.postSizes.push_back(count);
                    if (state.posts <= state.stallFirst || (state.stallMulti && count > 1))
                        return; // stall without replying until WinHTTP times out
                    Json::Array data;
                    for (int i = 0; i < count; ++i) {
                        const std::string text = (*parsed)["input"].toArray()[static_cast<std::size_t>(i)].toString();
                        const double tag = static_cast<double>(text.size() % 17 + 1);
                        data.push_back(Json::Object {{"index", i}, {"embedding", Json::Array {tag, 1.0}}});
                    }
                    const QByteArray reply = json(Json::Object {{"data", Json(std::move(data))}});
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(reply.size()) + "\r\n\r\n" + reply);
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });

        Provider p = providerFrom(Json::Object {{"provider", "local"},
            {"localEndpoint", "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1"}}, true);
        setModel(p, "qwen3-embedding-0.6b");

        const auto runEmbed = [&](const std::vector<std::string>& texts, const EmbedHooks& hooks) {
            auto future = std::async(std::launch::async, [&] { return embed(p, texts, false, true, hooks); });
            while (future.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            return future.get();
        };

        // 1. Multi-item batch times out (slow CPU or cold start that just finished,
        //    so /v1/models reports loading=false): splits to single items and succeeds.
        {
            state = {};
            state.stallMulti = true;
            std::vector<std::string> logs;
            EmbedHooks hooks;
            hooks.batchTimeoutMs = 300;
            hooks.log = [&](const std::string& line) { logs.push_back(line); };
            const Embedded r = runEmbed({"SECRET_PASSAGE_ALPHA", "SECRET_PASSAGE_BETA_LONGER"}, hooks);
            QVERIFY2(r.error.empty(), r.error.c_str());
            QCOMPARE(r.vectors.size(), std::size_t(2));
            QVERIFY(r.vectors[0] != r.vectors[1]);
            QCOMPARE(state.postSizes, (std::vector<int> {2, 1, 1}));
            QVERIFY(!logs.empty());
            for (const std::string& line : logs) {
                QVERIFY(line.find("SECRET_PASSAGE") == std::string::npos);
            }
        }

        // 2. Single-item batch times out because a cold load took most of the window
        //    and finished right before timeout (loading=false): retries once and succeeds.
        {
            state = {};
            state.stallFirst = 1;
            EmbedHooks hooks;
            hooks.batchTimeoutMs = 300;
            hooks.log = [](const std::string&) {};
            const Embedded r = runEmbed({"ONLY_ONE_PASSAGE"}, hooks);
            QVERIFY2(r.error.empty(), r.error.c_str());
            QCOMPARE(r.vectors.size(), std::size_t(1));
            QCOMPARE(state.postSizes, (std::vector<int> {1, 1}));
        }

        // 3. System sleep / Modern Standby during the request: wall clock jumps far
        //    ahead of unbiased awake clock; retries without failing.
        {
            state = {};
            state.stallFirst = 1;
            int ticks = 0;
            std::vector<std::string> logs;
            EmbedHooks hooks;
            hooks.batchTimeoutMs = 300;
            hooks.now = [&]() -> ClockSample {
                ++ticks;
                if (ticks == 1)
                    return {1000, 1000};
                if (ticks == 2)
                    return {121000, 1500}; // 120s wall time, only 0.5s awake -> slept
                return {122000, 2500};
            };
            hooks.log = [&](const std::string& line) { logs.push_back(line); };
            const Embedded r = runEmbed({"SLEEP_PASSAGE_A", "SLEEP_PASSAGE_B"}, hooks);
            QVERIFY2(r.error.empty(), r.error.c_str());
            QCOMPARE(r.vectors.size(), std::size_t(2));
            QCOMPARE(state.postSizes, (std::vector<int> {2, 2}));
            QVERIFY(std::any_of(logs.begin(), logs.end(), [](const std::string& s) { return s.find("sleep") != std::string::npos; }));
        }

        // 4. Model is still loading (loading=true): stop immediately and report loading
        //    so the indexer enters waitForModel() instead of burning retries.
        {
            state = {};
            state.loading = true;
            state.stallFirst = 10;
            EmbedHooks hooks;
            hooks.batchTimeoutMs = 300;
            hooks.log = [](const std::string&) {};
            const Embedded r = runEmbed({"LOADING_A", "LOADING_B"}, hooks);
            QVERIFY(r.loading);
            QCOMPARE(state.posts, 1);
        }

        // 5. Persistent timeout gives up cleanly with bounded retries and diagnostic log.
        {
            state = {};
            state.stallFirst = 10;
            std::vector<std::string> logs;
            EmbedHooks hooks;
            hooks.batchTimeoutMs = 300;
            hooks.log = [&](const std::string& line) { logs.push_back(line); };
            const Embedded r = runEmbed({"SENSITIVE_DOC_TEXT_1", "SENSITIVE_DOC_TEXT_2"}, hooks);
            QVERIFY(!r.error.empty() && r.retryLater && !r.loading);
            QVERIFY2(r.error.find("没有及时回答") != std::string::npos, r.error.c_str());
            QVERIFY(state.posts <= 2); // initial 2-item batch + 1 split item fails -> stops
            QVERIFY(std::any_of(logs.begin(), logs.end(), [](const std::string& s) {
                return s.find("12002") != std::string::npos && s.find("local") != std::string::npos;
            }));
            for (const std::string& line : logs) {
                QVERIFY(line.find("SENSITIVE_DOC_TEXT") == std::string::npos);
            }
        }
    }
};

QTEST_GUILESS_MAIN(TestSemantic)
#include "tst_semantic.moc"
