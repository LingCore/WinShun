#include "AnnotationFormat.h"
#include "CaptureHistory.h"
#include "CapturePinHistory.h"
#include "PinHistory.h"

#include <QJsonDocument>
#include <QSet>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace ws::capture;

namespace {

QImage solidImage(QSize size, QColor color)
{
    QImage img(size, QImage::Format_RGB32);
    img.fill(color);
    return img;
}

} // namespace

class PinHistoryTest : public QObject {
    Q_OBJECT

private slots:
    void orderAndNameRoundTrip()
    {
        QCOMPARE(pinHistoryOrderFromName(u"closed"_s), PinHistoryOrder::RecentClosed);
        QCOMPARE(pinHistoryOrderFromName(u"created"_s), PinHistoryOrder::CreatedTime);
        QCOMPARE(pinHistoryOrderFromName(u" CREATED "_s), PinHistoryOrder::CreatedTime);
        QCOMPARE(pinHistoryOrderFromName(u"unknown"_s), PinHistoryOrder::RecentClosed);
        QCOMPARE(pinHistoryOrderName(PinHistoryOrder::RecentClosed), u"closed"_s);
        QCOMPARE(pinHistoryOrderName(PinHistoryOrder::CreatedTime), u"created"_s);
    }

    void sequentialRecallSkipsOpenPins()
    {
        PinHistory history;
        history.setLimit(10);
        history.setOrder(PinHistoryOrder::RecentClosed);

        const quint64 a = history.record({.image = solidImage({16, 16}, Qt::red), .origin = {10, 10}, .createdMs = 100});
        const quint64 b = history.record({.image = solidImage({16, 16}, Qt::green), .origin = {20, 20}, .createdMs = 200});
        const quint64 c = history.record({.image = solidImage({16, 16}, Qt::blue), .origin = {30, 30}, .createdMs = 300});
        QCOMPARE(history.count(), 3);

        QSet<quint64> open;
        const auto isOpen = [&](quint64 id) { return open.contains(id); };

        // Repeated presses restore C -> B -> A -> none.
        auto first = history.nextToRestore(isOpen);
        QVERIFY(first.has_value());
        QCOMPARE(first->id, c);
        open.insert(c);

        auto second = history.nextToRestore(isOpen);
        QVERIFY(second.has_value());
        QCOMPARE(second->id, b);
        open.insert(b);

        auto third = history.nextToRestore(isOpen);
        QVERIFY(third.has_value());
        QCOMPARE(third->id, a);
        open.insert(a);

        QVERIFY(!history.nextToRestore(isOpen).has_value());
    }

    void pinsOnlyRecallsClosedPinsAndEvictsUnpinnedFirst()
    {
        PinHistory history;
        history.setLimit(10);
        history.setPinsOnly(true);

        // Raw captures that were never pinned are ignored in pins-only mode.
        const quint64 rawShot = history.record({.image = solidImage({16, 16}, Qt::red), .createdMs = 100});
        QCOMPARE(rawShot, 0ULL);
        QCOMPARE(history.count(), 0);

        // A screenshot pinned during capture, a picture pinned from the clipboard,
        // and a text card explicitly pinned by the user all count once closed.
        const quint64 shotPin = history.record({.image = solidImage({16, 16}, Qt::red), .origin = {10, 10},
            .pinned = true, .createdMs = 200});
        const quint64 clipboardPin = history.record({.image = solidImage({16, 16}, Qt::green), .origin = {20, 20},
            .screenshot = false, .pinned = true, .createdMs = 300});
        const quint64 textPin = history.record({.image = solidImage({16, 16}, Qt::blue), .origin = {30, 30},
            .screenshot = false, .pinned = true, .copiedText = u"pinned note"_s, .createdMs = 400});
        QVERIFY(shotPin != 0);
        QVERIFY(clipboardPin != 0);
        QVERIFY(textPin != 0);
        QCOMPARE(history.count(), 3);
        QCOMPARE(history.pinCount(), 3);

        // Pins still open on screen (closedMs == 0) are not eligible for recall yet.
        const auto noneOpen = [](quint64) { return false; };
        QVERIFY(!history.nextToRestore(noneOpen).has_value());

        history.markClosed(shotPin, 500);
        history.markClosed(clipboardPin, 600);
        history.markClosed(textPin, 700);
        const auto first = history.nextToRestore(noneOpen);
        QVERIFY(first.has_value());
        QCOMPARE(first->id, textPin);
        QCOMPARE(first->copiedText, u"pinned note"_s);

        const auto openText = [textPin](quint64 id) { return id == textPin; };
        const auto second = history.nextToRestore(openText);
        QVERIFY(second.has_value());
        QCOMPARE(second->id, clipboardPin);
        QVERIFY(!second->screenshot);

        const auto openTwo = [textPin, clipboardPin](quint64 id) { return id == textPin || id == clipboardPin; };
        const auto third = history.nextToRestore(openTwo);
        QVERIFY(third.has_value());
        QCOMPARE(third->id, shotPin);

        const auto allOpen = [&](quint64 id) { return id == shotPin || id == clipboardPin || id == textPin; };
        QVERIFY(!history.nextToRestore(allOpen).has_value());

        // Switching pinsOnly on preserves existing entries, skips unpinned captures,
        // and evicts unpinned captures before actual pins under count or byte pressure.
        PinHistory full;
        full.setLimit(2);
        const quint64 raw1 = full.record({.png = QByteArray(500, '1'), .screenshot = true, .createdMs = 500});
        const quint64 raw2 = full.record({.png = QByteArray(500, '2'), .screenshot = true, .createdMs = 600});
        QCOMPARE(full.count(), 2);
        QCOMPARE(full.pinCount(), 0);

        full.setPinsOnly(true);
        QVERIFY(full.pinsOnly());
        QCOMPARE(full.count(), 2);
        QVERIFY(!full.nextToRestore(noneOpen).has_value());

        // An older closed pin must evict raw1 rather than itself.
        const quint64 oldPin = full.record({
            .png = QByteArray(500, 'p'),
            .screenshot = false,
            .pinned = true,
            .createdMs = 100,
            .closedMs = 150,
        });
        QVERIFY(oldPin != 0);
        QVERIFY(full.find(oldPin) != nullptr);
        QVERIFY(full.find(raw1) == nullptr);
        QVERIFY(full.find(raw2) != nullptr);
        QCOMPARE(full.pinCount(), 1);
        QCOMPARE(full.nextToRestore(noneOpen)->id, oldPin);

        // Byte-budget pruning also evicts remaining unpinned entries before pins.
        full.setMaxBytes(600);
        QVERIFY(full.find(oldPin) != nullptr);
        QVERIFY(full.find(raw2) == nullptr);
        QCOMPARE(full.count(), 1);

        // A raw capture later restored onto screen (in another mode) is immediately
        // recognized as pinned via markPinned(), and becomes recallable once closed.
        PinHistory restored;
        restored.setLimit(5);
        const quint64 wasRaw = restored.record({.image = solidImage({8, 8}, Qt::cyan), .createdMs = 100});
        QCOMPARE(restored.pinCount(), 0);
        restored.markPinned(wasRaw);
        restored.setPinsOnly(true);
        QCOMPARE(restored.pinCount(), 1);
        QVERIFY(!restored.nextToRestore(noneOpen).has_value()); // still open on screen
        restored.markClosed(wasRaw, 200);
        QCOMPARE(restored.nextToRestore(noneOpen)->id, wasRaw);
    }

    void recentClosedVsCreatedOrder()
    {
        PinHistory history;
        history.setLimit(10);

        const quint64 a = history.record({.image = solidImage({10, 10}, Qt::red), .origin = {1, 1}, .createdMs = 100});
        const quint64 b = history.record({.image = solidImage({10, 10}, Qt::green), .origin = {2, 2}, .createdMs = 200});
        const quint64 c = history.record({.image = solidImage({10, 10}, Qt::blue), .origin = {3, 3}, .createdMs = 300});

        // Close C at t=500, then close A at t=600 (B remains open).
        history.markClosed(c, 500);
        history.markClosed(a, 600);
        const auto openB = [b](quint64 id) { return id == b; };

        // RecentClosed brings back A (closed last) first, then C.
        history.setOrder(PinHistoryOrder::RecentClosed);
        auto r1 = history.nextToRestore(openB);
        QVERIFY(r1.has_value());
        QCOMPARE(r1->id, a);

        // CreatedTime ignores close times and brings back C (created newer than A) first.
        history.setOrder(PinHistoryOrder::CreatedTime);
        auto r2 = history.nextToRestore(openB);
        QVERIFY(r2.has_value());
        QCOMPARE(r2->id, c);

        // A fresh capture at t=700 outranks the pin closed at t=600 in RecentClosed mode too.
        history.setOrder(PinHistoryOrder::RecentClosed);
        const quint64 d = history.record({.image = solidImage({10, 10}, Qt::yellow), .origin = {4, 4}, .createdMs = 700});
        auto r3 = history.nextToRestore(openB);
        QVERIFY(r3.has_value());
        QCOMPARE(r3->id, d);
    }

    void pngEncodingAndGenerationGuard()
    {
        PinHistory history;
        history.setLimit(5);

        const QImage initial = solidImage({20, 12}, QColor(0x22, 0x88, 0xCC));
        const quint64 id = history.record({.image = initial, .createdMs = 100});
        const quint64 gen1 = history.generationOf(id);
        QCOMPARE(gen1, 1ULL);

        // Edit the pin before gen1 finishes encoding in the background.
        const QImage edited = solidImage({24, 16}, QColor(0xEE, 0x44, 0x11));
        const quint64 gen2 = history.updateImage(id, edited, QByteArray("proj"));
        QCOMPARE(gen2, 2ULL);

        // Stale gen1 PNG is dropped; gen2 keeps its edited image.
        history.setEncodedPng(id, gen1, PinHistory::encodePng(initial));
        const PinHistoryEntry* entry = history.find(id);
        QVERIFY(entry != nullptr);
        QVERIFY(!entry->image.isNull());
        QCOMPARE(entry->image.size(), QSize(24, 16));
        QVERIFY(entry->png.isEmpty());

        // Matching gen2 PNG replaces the uncompressed QImage and decodes back faithfully.
        history.setEncodedPng(id, gen2, PinHistory::encodePng(edited));
        entry = history.find(id);
        QVERIFY(entry != nullptr);
        QVERIFY(entry->image.isNull());
        QVERIFY(!entry->png.isEmpty());
        const QImage decoded = PinHistory::resolveImage(*entry);
        QCOMPARE(decoded.size(), QSize(24, 16));
        QCOMPARE(decoded.pixelColor(0, 0), QColor(0xEE, 0x44, 0x11));
    }

    void markClosedRefreshesStateAndLimitPrunesOldest()
    {
        PinHistory history;
        history.setLimit(2);
        history.setOrder(PinHistoryOrder::RecentClosed);

        const quint64 a = history.record({.image = solidImage({8, 8}, Qt::red), .origin = {1, 2}, .createdMs = 100});
        const quint64 b = history.record({.image = solidImage({8, 8}, Qt::green), .origin = {3, 4}, .createdMs = 200});
        history.markClosed(a, 500, solidImage({9, 9}, Qt::cyan), QByteArray("p2"), QPoint(77, 88), u"C:\\a.png"_s);

        // Adding C evicts B (key 200) rather than A (closed at 500).
        const quint64 c = history.record({.image = solidImage({8, 8}, Qt::blue), .origin = {5, 6}, .createdMs = 300});
        QCOMPARE(history.count(), 2);
        QVERIFY(history.find(b) == nullptr);
        const PinHistoryEntry* keptA = history.find(a);
        QVERIFY(keptA != nullptr);
        QCOMPARE(keptA->origin, QPoint(77, 88));
        QCOMPARE(keptA->sourcePath, u"C:\\a.png"_s);
        QCOMPARE(keptA->project, QByteArray("p2"));
        QVERIFY(history.find(c) != nullptr);

        // Setting limit to 0 clears all entries and refuses new records.
        history.setLimit(0);
        QVERIFY(!history.enabled());
        QCOMPARE(history.count(), 0);
        QCOMPARE(history.record({.image = solidImage({8, 8}, Qt::white), .createdMs = 999}), 0ULL);
    }

    void memoryBudgetEvictsOldestButKeepsNewest()
    {
        PinHistory history;
        history.setLimit(10);
        history.setMaxBytes(2000);
        history.setOrder(PinHistoryOrder::RecentClosed);

        const quint64 a = history.record({.png = QByteArray(900, 'a'), .createdMs = 100});
        const quint64 b = history.record({.png = QByteArray(900, 'b'), .createdMs = 200});
        QCOMPARE(history.count(), 2);
        QCOMPARE(history.totalBytes(), std::size_t {1800});

        // Adding C pushes total over 2000 bytes: oldest (A) is evicted, B & C stay.
        const quint64 c = history.record({.png = QByteArray(900, 'c'), .createdMs = 300});
        QCOMPARE(history.count(), 2);
        QVERIFY(history.find(a) == nullptr);
        QVERIFY(history.find(b) != nullptr);
        QVERIFY(history.find(c) != nullptr);
        QCOMPARE(history.totalBytes(), std::size_t {1800});

        // A single entry larger than the budget still stays as the sole newest entry.
        const quint64 huge = history.record({.png = QByteArray(3000, 'h'), .createdMs = 400});
        QCOMPARE(history.count(), 1);
        QVERIFY(history.find(huge) != nullptr);
        QCOMPARE(history.totalBytes(), std::size_t {3000});

        // A picture still being encoded is the pin's own and not counted: a
        // big capture does not push the others out before it is a PNG.
        history.clear();
        history.setMaxBytes(2000);
        const quint64 x = history.record({.png = QByteArray(1200, 'x'), .createdMs = 500});
        const quint64 y = history.record({.image = solidImage({64, 64}, Qt::red), .createdMs = 600});
        QCOMPARE(history.count(), 2);
        QCOMPARE(history.totalBytes(), std::size_t {1200});
        history.setEncodedPng(y, history.generationOf(y), QByteArray(200, 'y'));
        QCOMPARE(history.count(), 2);
        QCOMPARE(history.totalBytes(), std::size_t {1400});
        // Encoded larger than what is left: the older entry goes then.
        const quint64 z = history.record({.image = solidImage({64, 64}, Qt::blue), .createdMs = 700});
        history.setEncodedPng(z, history.generationOf(z), QByteArray(900, 'z'));
        QVERIFY(history.find(x) == nullptr);
        QVERIFY(history.find(y) != nullptr);
        QVERIFY(history.find(z) != nullptr);
        QCOMPARE(history.totalBytes(), std::size_t {1100});
    }

    void deduplicatesCaptureHistoryIdAndLooksUpClipboard()
    {
        PinHistory history;
        history.setLimit(10);

        const quint64 first = history.record({
            .image = solidImage({12, 12}, Qt::red),
            .captureHistoryId = u"1700000001"_s,
            .clipboardOriginId = u"orig-1"_s,
            .clipboardSeq = 42,
            .createdMs = 100,
        });
        QVERIFY(history.containsCaptureHistoryId(u"1700000001"_s));
        QCOMPARE(history.findByClipboardOrigin(u"orig-1"_s), std::optional<quint64>(first));
        QCOMPARE(history.findByClipboardSeq(42), std::optional<quint64>(first));

        // Recording the same captureHistoryId updates in place rather than duplicating.
        const quint64 again = history.record({
            .image = solidImage({14, 14}, Qt::blue),
            .captureHistoryId = u"1700000001"_s,
            .createdMs = 200,
        });
        QCOMPARE(again, first);
        QCOMPARE(history.count(), 1);
        QCOMPARE(history.find(first)->image.size(), QSize(14, 14));
    }

    void renderHistoryShotSingleAndSpanning()
    {
        // Single monitor with a rectangle annotation inside the selection.
        HistoryShot single;
        single.id = u"1700000010"_s;
        single.screens.push_back({QRect(100, 50, 200, 150), 1.0, solidImage({200, 150}, Qt::white)});
        single.screen = 0;
        single.selection = QRect(20, 30, 80, 60);

        annot::Document doc;
        doc.canvas = QSize(200, 150);
        doc.crop = single.selection;
        annot::Item rect;
        rect.id = 1;
        rect.kind = annot::Kind::Rect;
        rect.points = {QPointF(30, 40), QPointF(70, 70)};
        rect.style.color = qRgb(0xFF, 0x00, 0x00);
        rect.style.width = 4;
        doc.items.append(rect);
        single.document = QJsonDocument(annot::toJson(doc)).toJson(QJsonDocument::Compact);

        const auto rendered = renderHistoryShot(single);
        QVERIFY(rendered.has_value());
        QCOMPARE(rendered->origin, QPoint(120, 80));
        QCOMPARE(rendered->image.size(), QSize(80, 60));
        QVERIFY(!rendered->project.isEmpty());
        // The rectangle outline sits at local (10, 10) inside the 80x60 crop.
        QCOMPARE(rendered->image.pixelColor(10, 10), QColor(0xFF, 0x00, 0x00));
        QCOMPARE(rendered->image.pixelColor(0, 0), QColor(Qt::white));

        // Spanning two monitors side by side: left monitor red, right monitor blue.
        HistoryShot spanning;
        spanning.id = u"1700000020"_s;
        spanning.screens.push_back({QRect(0, 0, 100, 100), 1.0, solidImage({100, 100}, QColor(0xDD, 0x22, 0x22))});
        spanning.screens.push_back({QRect(100, 0, 100, 100), 1.0, solidImage({100, 100}, QColor(0x22, 0x44, 0xDD))});
        spanning.spans = true;
        spanning.screen = -1;
        spanning.selection = QRect(80, 10, 40, 30);

        const auto spanRendered = renderHistoryShot(spanning);
        QVERIFY(spanRendered.has_value());
        QCOMPARE(spanRendered->origin, QPoint(80, 10));
        QCOMPARE(spanRendered->image.size(), QSize(40, 30));
        QCOMPARE(spanRendered->image.pixelColor(5, 5), QColor(0xDD, 0x22, 0x22));
        QCOMPARE(spanRendered->image.pixelColor(35, 5), QColor(0x22, 0x44, 0xDD));
    }

    void orderedListRemoveAndImageSizePreservedAcrossEncoding()
    {
        PinHistory history;
        history.setLimit(10);
        history.setOrder(PinHistoryOrder::RecentClosed);

        const QImage imgA = solidImage({320, 180}, Qt::red);
        const QImage imgB = solidImage({640, 480}, Qt::green);
        const QImage imgC = solidImage({800, 600}, Qt::blue);
        const quint64 a = history.record({.image = imgA, .pinned = true, .createdMs = 100});
        const quint64 b = history.record({.png = PinHistory::encodePng(imgB), .pinned = false, .createdMs = 200});
        const quint64 c = history.record({.image = imgC, .pinned = true, .createdMs = 300});

        // Dimensions are preserved both before and after background PNG encoding.
        QCOMPARE(history.find(a)->imageSize, QSize(320, 180));
        QCOMPARE(history.find(b)->imageSize, QSize(640, 480));
        history.setEncodedPng(a, history.generationOf(a), PinHistory::encodePng(imgA));
        QVERIFY(history.find(a)->image.isNull());
        QCOMPARE(history.find(a)->imageSize, QSize(320, 180));

        // Closing A later pushes it ahead of C and B under RecentClosed.
        history.markClosed(a, 500);
        const auto ordered = history.ordered();
        QCOMPARE(ordered.size(), std::size_t {3});
        QCOMPARE(ordered[0]->id, a);
        QCOMPARE(ordered[1]->id, c);
        QCOMPARE(ordered[2]->id, b);

        // pinsOnly hides unpinned raw captures from ordered() too.
        history.setPinsOnly(true);
        const auto pinnedOnly = history.ordered();
        QCOMPARE(pinnedOnly.size(), std::size_t {2});
        QCOMPARE(pinnedOnly[0]->id, a);
        QCOMPARE(pinnedOnly[1]->id, c);

        // Removing an entry drops it from both ordered() and nextToRestore().
        history.setPinsOnly(false);
        QVERIFY(!history.remove(99999));
        QVERIFY(history.remove(a));
        QVERIFY(!history.remove(a));
        QCOMPARE(history.count(), 2);
        QVERIFY(history.find(a) == nullptr);
        const auto next = history.nextToRestore([](quint64) { return false; });
        QVERIFY(next.has_value());
        QCOMPARE(next->id, c);
    }

    void captureHistorySummaryRemoveAndClear()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"capture-history"_s);

        CaptureHistory history;
        history.setFolder(folder);
        history.setLimit(10);

        HistoryShot s1;
        s1.id = u"1700000001000"_s;
        s1.screens.push_back({QRect(0, 0, 120, 90), 1.0, solidImage({120, 90}, Qt::white)});
        s1.screen = 0;
        s1.selection = QRect(10, 15, 64, 48);
        history.add(std::move(s1));

        HistoryShot s2;
        s2.id = u"1700000002000"_s;
        s2.screens.push_back({QRect(0, 0, 160, 120), 1.0, solidImage({160, 120}, Qt::black)});
        s2.screen = 0;
        s2.selection = QRect(20, 20, 80, 50);
        s2.document = QByteArray("{\"items\":[]}");
        history.add(std::move(s2));
        history.flush();

        QCOMPARE(history.ids(), QStringList({u"1700000002000"_s, u"1700000001000"_s}));

        const auto sum1 = CaptureHistory::readSummary(folder, u"1700000001000"_s);
        QVERIFY(sum1.has_value());
        QCOMPARE(sum1->selectionSize, QSize(64, 48));
        QCOMPARE(sum1->createdMs, 1700000001000LL);
        QVERIFY(!sum1->annotated);

        const auto sum2 = CaptureHistory::readSummary(folder, u"1700000002000"_s);
        QVERIFY(sum2.has_value());
        QCOMPARE(sum2->selectionSize, QSize(80, 50));
        QVERIFY(sum2->annotated);

        // Unsafe / traversal ids are rejected without touching anything outside.
        QVERIFY(!history.remove(u"../escape"_s));
        QVERIFY(!history.remove(u"1700000002000/sub"_s));
        QVERIFY(!history.remove(u"not-digits"_s));
        QCOMPARE(history.ids().size(), 2);

        // Removing a single valid id deletes only that shot.
        QVERIFY(history.remove(u"1700000002000"_s));
        QCOMPARE(history.ids(), QStringList({u"1700000001000"_s}));
        QVERIFY(!QDir(folder).exists(u"1700000002000"_s));

        // clear() removes all remaining shots while keeping history enabled.
        history.clear();
        QVERIFY(history.ids().isEmpty());
        QVERIFY(history.enabled());
    }

    void visibleBytesExcludesHiddenUnpinnedEntriesInPinsOnlyMode()
    {
        PinHistory history;
        history.setLimit(10);

        const quint64 rawId = history.record({.png = QByteArray(4000, 'r'), .pinned = false, .createdMs = 100});
        const quint64 pinId = history.record({.png = QByteArray(1200, 'p'), .pinned = true, .createdMs = 200, .closedMs = 250});
        QVERIFY(rawId != 0 && pinId != 0);
        QCOMPARE(history.totalBytes(), std::size_t {5200});
        QCOMPARE(history.visibleBytes(), std::size_t {5200});

        history.setPinsOnly(true);
        QCOMPARE(history.totalBytes(), std::size_t {5200});
        QCOMPARE(history.visibleBytes(), std::size_t {1200});

        history.setLimit(0);
        QCOMPARE(history.visibleBytes(), std::size_t {0});
    }

    void panelModelMarksPinnedVsUnpinnedAndSkipsDecodeWhenInactive()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"capture-history"_s);

        CaptureHistory disk;
        disk.setFolder(folder);
        disk.setLimit(10);
        HistoryShot diskShot;
        diskShot.id = u"1700000003000"_s;
        diskShot.screens.push_back({QRect(0, 0, 120, 90), 1.0, solidImage({120, 90}, Qt::darkCyan)});
        diskShot.screen = 0;
        diskShot.selection = QRect(10, 10, 60, 40);
        disk.add(std::move(diskShot));
        disk.flush();

        PinHistory history;
        history.setLimit(10);
        const QByteArray rawPng = PinHistory::encodePng(solidImage({80, 60}, Qt::red));
        const QByteArray pinPng = PinHistory::encodePng(solidImage({100, 70}, Qt::blue));
        QVERIFY(!rawPng.isEmpty() && !pinPng.isEmpty());
        const quint64 rawId = history.record({.png = rawPng, .pinned = false, .createdMs = 100});
        const quint64 pinId = history.record({.png = pinPng, .pinned = true, .createdMs = 200, .closedMs = 250});
        QVERIFY(rawId != 0 && pinId != 0);

        ws::captureplugin::CapturePinHistory model;
        const auto noneOpen = [](quint64) { return false; };
        model.refresh(history, noneOpen, folder, disk.ids(), u"F3"_s);
        QCOMPARE(model.count(), 3);
        QTRY_VERIFY(model.cachedThumbnails() == 3);

        // Order: closed pin (t=250), unpinned capture (t=100), disk-only capture.
        QCOMPARE(model.data(model.index(0), ws::captureplugin::CapturePinHistory::PinnedRole).toBool(), true);
        QCOMPARE(model.data(model.index(0), ws::captureplugin::CapturePinHistory::DiskOnlyRole).toBool(), false);
        QCOMPARE(model.data(model.index(1), ws::captureplugin::CapturePinHistory::PinnedRole).toBool(), false);
        QCOMPARE(model.data(model.index(1), ws::captureplugin::CapturePinHistory::DiskOnlyRole).toBool(), false);
        QCOMPARE(model.data(model.index(2), ws::captureplugin::CapturePinHistory::PinnedRole).toBool(), false);
        QCOMPARE(model.data(model.index(2), ws::captureplugin::CapturePinHistory::DiskOnlyRole).toBool(), true);

        // Switching to pins-only hides unpinned & disk entries and reports only visible bytes.
        history.setPinsOnly(true);
        model.refresh(history, noneOpen, folder, disk.ids(), u"F3"_s);
        QCOMPARE(model.count(), 1);
        QVERIFY(model.pinsOnly());
        QCOMPARE(model.data(model.index(0), ws::captureplugin::CapturePinHistory::PinnedRole).toBool(), true);
        QVERIFY(model.usageText().contains(u"1 "_s));

        // Closing the window marks the model inactive, frees cached thumbnails, and ignores
        // subsequent passive refreshes so background decoding stays at zero while hidden.
        model.setActive(false);
        QCOMPARE(model.count(), 0);
        QCOMPARE(model.cachedThumbnails(), 0);

        history.setPinsOnly(false);
        model.refresh(history, noneOpen, folder, disk.ids(), u"F3"_s);
        QCoreApplication::processEvents();
        QCOMPARE(model.count(), 0);
        QCOMPARE(model.cachedThumbnails(), 0);

        // Reopening re-enables refresh and populates thumbnails again.
        model.setActive(true);
        model.refresh(history, noneOpen, folder, disk.ids(), u"F3"_s);
        QCOMPARE(model.count(), 3);
        QTRY_VERIFY(model.cachedThumbnails() == 3);

        // #921: host clipboard screenshots merge with OCR text, deduplicate matching local entries,
        // and filter cleanly by mode ("all" / "screenshots" / "pins") and search terms.
        const QString clipFile1 = temp.filePath(u"clip-match.png"_s);
        const QString clipFile2 = temp.filePath(u"clip-older.png"_s);
        QVERIFY(solidImage({100, 70}, Qt::blue).save(clipFile1, "PNG"));
        QVERIFY(solidImage({90, 50}, Qt::darkGreen).save(clipFile2, "PNG"));
        std::vector<ws::captureplugin::CapturePinHistory::ClipScreenshot> clips {
            {42, clipFile1, u"发票编号 INV-9001"_s, {100, 70}, 200}, // matches pinId (100x70, t=200) -> attaches OCR, no duplicate
            {99, clipFile2, u"订单详情 ORDER-7788"_s, {90, 50}, 50}, // older clipboard-only screenshot
        };
        model.refresh(history, noneOpen, folder, disk.ids(), u"F3"_s, clips);
        QCOMPARE(model.totalCount(), 4);
        QCOMPARE(model.count(), 4);
        QCOMPARE(model.data(model.index(0), ws::captureplugin::CapturePinHistory::OcrTextRole).toString(), u"发票编号 INV-9001"_s);
        QCOMPARE(model.data(model.index(3), ws::captureplugin::CapturePinHistory::ClipOnlyRole).toBool(), true);
        QTRY_VERIFY(model.cachedThumbnails() == 4);

        model.setFilterMode(u"pins"_s);
        QCOMPARE(model.count(), 1);
        model.setFilterMode(u"screenshots"_s);
        QCOMPARE(model.count(), 4);
        model.setSearchText(u"ORDER-7788"_s);
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.data(model.index(0), ws::captureplugin::CapturePinHistory::ClipOnlyRole).toBool(), true);
        qint64 removedClip = 0;
        QObject::connect(&model, &ws::captureplugin::CapturePinHistory::removeRequested, &model,
            [&](quint64, const QString&, qint64 clipId) { removedClip = clipId; });
        model.remove(0);
        QCOMPARE(removedClip, qint64(99));

        model.setSearchText(u"INV-9001"_s);
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.data(model.index(0), ws::captureplugin::CapturePinHistory::PinnedRole).toBool(), true);

        model.setSearchText({});
        model.setFilterMode(u"all"_s);
        QCOMPARE(model.count(), 4);
    }

    // Regression for #940: duplicate pins, usedMs matching, non-screenshot clipboard pins,
    // PinHistory OCR retention across generation changes, and live on-demand OCR updates.
    void duplicatePinsShareMatchedClipOcr()
    {
        PinHistory history;
        history.setLimit(10);
        const QByteArray shotPng = PinHistory::encodePng(solidImage({612, 60}, Qt::white));
        const QByteArray clipPinPng = PinHistory::encodePng(solidImage({320, 120}, Qt::lightGray));
        const QByteArray localPng = PinHistory::encodePng(solidImage({469, 227}, Qt::white));
        QVERIFY(!shotPng.isEmpty() && !clipPinPng.isEmpty() && !localPng.isEmpty());

        // 1. PinHistory OCR storage + generation guard + updateImage/markClosed semantics.
        const quint64 firstPin = history.record({.png = shotPng, .screenshot = true, .pinned = true, .createdMs = 10'000, .closedMs = 10'500});
        const quint64 secondPin = history.record({.png = shotPng, .screenshot = true, .pinned = true, .createdMs = 11'000, .closedMs = 11'500});
        const quint64 clipboardPin = history.record({.png = clipPinPng, .screenshot = false, .pinned = true, .createdMs = 20'000, .closedMs = 20'500});
        const quint64 localPin = history.record({.png = localPng, .screenshot = true, .pinned = true, .createdMs = 30'000, .closedMs = 30'500});
        QVERIFY(firstPin != 0 && secondPin != 0 && clipboardPin != 0 && localPin != 0);

        // Stale generation OCR is ignored; matching generation is persisted and cleared on pixel edit.
        const quint64 gen1 = history.generationOf(localPin);
        QVERIFY(!history.setOcrText(localPin, gen1 + 9, u"stale"_s));
        QVERIFY(history.setOcrText(localPin, gen1, u"  hello   world  "_s));
        QCOMPARE(history.find(localPin)->ocrText, u"hello world"_s);
        QVERIFY(history.find(localPin)->ocrRead);
        history.markClosed(localPin, 31'000); // no pixel change preserves OCR
        QCOMPARE(history.find(localPin)->ocrText, u"hello world"_s);
        QVERIFY(history.find(localPin)->ocrRead);
        const quint64 gen2 = history.updateImage(localPin, solidImage({469, 227}, Qt::yellow), {});
        QVERIFY(gen2 > gen1);
        QVERIFY(history.find(localPin)->ocrText.isEmpty());
        QVERIFY(!history.find(localPin)->ocrRead);

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString clipFile = temp.filePath(u"dup.png"_s);
        QVERIFY(solidImage({612, 60}, Qt::white).save(clipFile, "PNG"));

        ws::captureplugin::CapturePinHistory model;
        // Host ClipStore deduplicated the repeated screenshot: createdMs is old (1000),
        // while usedMs (10200) matches both pins taken around t=10000..11000.
        std::vector<ws::captureplugin::CapturePinHistory::ClipScreenshot> clips {
            {77, clipFile, u"Loaded Winsock delay-load crash"_s, {612, 60}, 1'000, 10'200, true},
        };
        std::vector<ws::captureplugin::CapturePinHistory::ImageOcr> imageOcr {
            {{320, 120}, 2'000, 20'100, u"Clipboard diagram alpha"_s},
            {{800, 600}, 5'000, 5'000, u"Unpinned clipboard image must not appear"_s},
        };
        model.refresh(history, [](quint64) { return false; }, {}, {}, u"F3"_s, clips, imageOcr);
        QCOMPARE(model.totalCount(), 4); // single clip deduplicated; unpinned imageOcr never adds cards

        model.setFilterMode(u"pins"_s);
        model.setSearchText(u"load"_s);
        QCOMPARE(model.count(), 2); // BOTH #1 and #2 match "load"

        // Non-screenshot clipboard pin inherits OCR from imageOcr and is searchable under pins.
        model.setSearchText(u"diagram"_s);
        QCOMPARE(model.count(), 1);

        // Unread localPin (no host clip match) is queued for on-demand OCR and updates active search live.
        const auto pending = model.pendingOcrTargets();
        QCOMPARE(pending.size(), std::size_t {1});
        QCOMPARE(pending.front().memoryId, localPin);
        QVERIFY(pending.front().inCurrentFilter);

        model.setSearchText(u"关注"_s);
        QCOMPARE(model.count(), 0);
        model.setRecognizing(true);
        QVERIFY(model.recognizing());
        QVERIFY(model.applyOcrText(pending.front().key, u"+ 关注"_s));
        model.setRecognizing(false);
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.data(model.index(0), ws::captureplugin::CapturePinHistory::OcrTextRole).toString(), u"+ 关注"_s);
        QVERIFY(model.pendingOcrTargets().empty());
    }
};

QTEST_MAIN(PinHistoryTest)
#include "tst_pinhistory.moc"
