// PageSet::images() keeps the pages of program images, and
// HotPages::kept(..., imagesOnly=true) filters the windows' pages through it:
// the memory-plentiful branch of IdleTrim leaves only those in memory.

#include "platform/HotPages.h"

#include <QtTest>
#include <windows.h>
#include <psapi.h>

#include <cstring>

using ws::HotPages;
using ws::PageSet;

namespace {

__declspec(noinline) int imageProbe(int x)
{
    return x * 3 + 1;
}

bool readableImagePageAt(const void* address, std::uintptr_t& page)
{
    MEMORY_BASIC_INFORMATION m {};
    if (!::VirtualQuery(address, &m, sizeof m))
        return false;
    constexpr DWORD kNot = PAGE_NOACCESS | PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE;
    if (m.State != MEM_COMMIT || m.Type != MEM_IMAGE || m.Protect == 0 || (m.Protect & kNot) || m.RegionSize < PageSet::kPage)
        return false;
    page = reinterpret_cast<std::uintptr_t>(m.BaseAddress);
    return true;
}

} // namespace

class HotPagesTest : public QObject {
    Q_OBJECT
private slots:
    void imagesKeepsOnlyImagePages()
    {
        // A page of this program's own code: MEM_IMAGE, file-backed, not private.
        volatile int probe = imageProbe(7);
        (void)probe;
        std::uintptr_t imagePage = 0;
        QVERIFY(readableImagePageAt(reinterpret_cast<const void*>(&imageProbe), imagePage));
        std::uintptr_t dllPage = 0;
        QVERIFY(readableImagePageAt(reinterpret_cast<const void*>(&::GetCurrentProcessId), dllPage));

        auto* heap = ::VirtualAlloc(nullptr, 64 * 1024, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        QVERIFY(heap);
        std::memset(heap, 0x5a, 64 * 1024);
        const auto heapPage = reinterpret_cast<std::uintptr_t>(heap);
        MEMORY_BASIC_INFORMATION heapInfo {};
        ::VirtualQuery(heap, &heapInfo, sizeof heapInfo);
        QCOMPARE(heapInfo.Type, MEM_PRIVATE);

        // images() keeps the image page and drops the heap page.
        const PageSet mixed(std::vector<PageSet::Range> {{imagePage, PageSet::kPage}, {heapPage, 64 * 1024}});
        const PageSet images = mixed.images();
        QCOMPARE(images.bytes(), PageSet::kPage);
        QCOMPARE(images.ranges().size(), std::size_t {1});
        QCOMPARE(images.ranges()[0].start, imagePage);
        // committed() is the wider set: it still has both.
        QCOMPARE(mixed.committed().bytes(), PageSet::kPage + 64 * 1024);

        // images() drops reserved-but-uncommitted ranges.
        auto* reserved = ::VirtualAlloc(nullptr, 64 * 1024, MEM_RESERVE, PAGE_NOACCESS);
        QVERIFY(reserved);
        const PageSet notCommitted(std::vector<PageSet::Range> {{reinterpret_cast<std::uintptr_t>(reserved), 64 * 1024}});
        QVERIFY(notCommitted.images().empty());
        ::VirtualFree(reserved, 0, MEM_RELEASE);

        ::VirtualFree(heap, 0, MEM_RELEASE);
    }

    void keptFiltersHeapPagesWhenImagesOnly()
    {
        volatile int probe = imageProbe(7);
        (void)probe;
        std::uintptr_t imagePage = 0;
        QVERIFY(readableImagePageAt(reinterpret_cast<const void*>(&imageProbe), imagePage));
        std::uintptr_t dllPage = 0;
        QVERIFY(readableImagePageAt(reinterpret_cast<const void*>(&::GetCurrentProcessId), dllPage));

        auto* heap = ::VirtualAlloc(nullptr, 64 * 1024, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        QVERIFY(heap);
        const auto heapPage = reinterpret_cast<std::uintptr_t>(heap);

        HotPages imageWindow;
        imageWindow.learn(PageSet(std::vector<PageSet::Range> {{imagePage, PageSet::kPage}}));
        HotPages heapWindow;
        heapWindow.learn(PageSet(std::vector<PageSet::Range> {{heapPage, 64 * 1024}}));

        const PageSet lean = HotPages::kept({&imageWindow, &heapWindow}, std::size_t {1} << 30, true);
        QCOMPARE(lean.bytes(), PageSet::kPage);
        QCOMPARE(lean.ranges().size(), std::size_t {1});
        QCOMPARE(lean.ranges()[0].start, imagePage);

        const PageSet wide = HotPages::kept({&imageWindow, &heapWindow}, std::size_t {1} << 30, false);
        QCOMPARE(wide.bytes(), PageSet::kPage + 64 * 1024);
        // Default is imagesOnly=false: the short-of-memory path is unchanged.
        QVERIFY(HotPages::kept({&imageWindow, &heapWindow}, std::size_t {1} << 30) == wide);

        // `most` is applied after the images filter: 8 KB fits the 4 KB image
        // page, not the 64 KB heap.
        const PageSet capped = HotPages::kept({&imageWindow, &heapWindow}, 8 * 1024, true);
        QCOMPARE(capped.bytes(), PageSet::kPage);
        QCOMPARE(capped.ranges().size(), std::size_t {1});
        QCOMPARE(capped.ranges()[0].start, imagePage);

        // A null window in the list is skipped, as before.
        const PageSet withNull = HotPages::kept({nullptr, &imageWindow, nullptr}, std::size_t {1} << 30, true);
        QCOMPARE(withNull.bytes(), PageSet::kPage);

        // With a DLL page as well: both image pages stay, the heap does not.
        HotPages dllWindow;
        dllWindow.learn(PageSet(std::vector<PageSet::Range> {{dllPage, PageSet::kPage}}));
        const PageSet two = HotPages::kept({&imageWindow, &dllWindow, &heapWindow}, std::size_t {1} << 30, true);
        QCOMPARE(two.bytes(), 2 * PageSet::kPage);
        QVERIFY(two.intersected(PageSet(std::vector<PageSet::Range> {{heapPage, 64 * 1024}})).empty());

        ::VirtualFree(heap, 0, MEM_RELEASE);
    }

    void keptBytesForMemorySize()
    {
        constexpr std::size_t mb = std::size_t {1} << 20;
        QCOMPARE(HotPages::keptBytesFor(1ull << 30), 16 * mb);
        QCOMPARE(HotPages::keptBytesFor(2ull << 30), 16 * mb);
        QCOMPARE(HotPages::keptBytesFor(8ull << 30), 32 * mb);
        QCOMPARE(HotPages::keptBytesFor(32ull << 30), 64 * mb);
        QCOMPARE(HotPages::keptBytesFor(128ull << 30), 64 * mb);
        QCOMPARE(HotPages::keptBytesShort(), 2 * HotPages::keptBytes());
    }
};

QTEST_GUILESS_MAIN(HotPagesTest)
#include "tst_hotpages.moc"
