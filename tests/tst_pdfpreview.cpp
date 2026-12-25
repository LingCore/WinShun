// The pages of a PDF in the preview (GitHub #813): drawn by the document
// reader (WinShunExtract.exe, asked through DocExtractor::openPages), on a
// thread of their own (PdfPageRenderer), and laid out (PdfPageModel).

#include "DocExtractor.h"
#include "MakePdf.h"
#include "PdfPageModel.h"
#include "PdfPageRenderer.h"

#include <QFile>
#include <QImage>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <vector>

using namespace ws;
using namespace Qt::StringLiterals;
using Part = extractproto::PagePart;
using Status = extractproto::Status;

namespace {

Part whole(int page, int width, int height)
{
    const auto w = static_cast<std::uint32_t>(width);
    const auto h = static_cast<std::uint32_t>(height);
    return {static_cast<std::uint32_t>(page), w, h, 0, 0, w, h};
}

int darkPixels(const QImage& image)
{
    int dark = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            dark += qGray(image.pixel(x, y)) < 100;
    return dark;
}

int markedPixels(const QImage& image) // the marker's yellow
{
    int marked = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            marked += image.pixel(x, y) == qRgb(0xFF, 0xE0, 0x8A);
    return marked;
}

// The document readers this test has started.
std::vector<DWORD> readers()
{
    std::vector<DWORD> found;
    const HANDLE all = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof entry;
    for (BOOL more = ::Process32FirstW(all, &entry); more; more = ::Process32NextW(all, &entry)) {
        if (entry.th32ParentProcessID == ::GetCurrentProcessId() && ::_wcsicmp(entry.szExeFile, L"WinShunExtract.exe") == 0)
            found.push_back(entry.th32ProcessID);
    }
    ::CloseHandle(all);
    return found;
}

std::vector<extractproto::PageSize> pages(int count, float width = 595, float height = 842)
{
    return std::vector<extractproto::PageSize>(static_cast<std::size_t>(count), extractproto::PageSize {width, height});
}

} // namespace

class tst_pdfpreview : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::unique_ptr<DocExtractor> m_extractor;

    std::wstring write(const QString& name, const QByteArray& data)
    {
        QFile f(m_dir.filePath(name));
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size())
            return {};
        return QDir::toNativeSeparators(f.fileName()).toStdWString();
    }

    PdfPageRenderer::Document document(const std::wstring& path)
    {
        PdfPageRenderer::Document made;
        made.reader = m_extractor->openPages(path, {}, {}).reader;
        made.reopen = [this, path](const std::function<bool()>& cancelled) { return m_extractor->openPages(path, {}, cancelled); };
        return made;
    }

private slots:
    void initTestCase()
    {
        if (!QFile::exists(QString::fromStdWString(DocExtractor::programPath())))
            QSKIP("WinShunExtract.exe is not built with this preset");
        m_extractor = std::make_unique<DocExtractor>(1, DocExtractor::Priority::Normal);
    }
    void cleanupTestCase() { m_extractor.reset(); }

    void missingExtractorReportsFailure()
    {
        const std::wstring pdf = write(u"missing-helper.pdf"_s, makePdf({{"Hello"}}));
        const std::wstring missingExe = QDir::toNativeSeparators(m_dir.filePath(u"WinShunExtract-missing.exe"_s)).toStdWString();
        DocExtractor broken(1, DocExtractor::Priority::Normal, 0, missingExe);
        QVERIFY(!broken.lastStartFailure().step);

        const DocExtractor::Opened opened = broken.openPages(pdf, {}, {});
        QCOMPARE(opened.status, Status::Failed);
        QVERIFY(opened.retry);
        QVERIFY(!opened.reader);

        const DocExtractor::StartFailure failure = broken.lastStartFailure();
        QVERIFY(failure.step != nullptr);
        QCOMPARE(QString::fromLatin1(failure.step), u"CreateProcessAsUserW"_s);
        QCOMPARE(failure.error, static_cast<std::uint32_t>(ERROR_FILE_NOT_FOUND));
        QVERIFY(failure.missing);

        const DocExtractor::Listed listed = broken.listArchive(pdf, std::chrono::seconds(1), {});
        QCOMPARE(listed.status, Status::Failed);
        QVERIFY(listed.retry);

        const DocExtractor::Result text = broken.extractFile(pdf, 1 << 20, {});
        QCOMPARE(text.status, Status::Failed);
        QVERIFY(text.retry);

        // A healthy extractor keeps lastStartFailure() empty.
        QVERIFY(m_extractor->openPages(pdf, {}, {}).reader != nullptr);
        QVERIFY(!m_extractor->lastStartFailure().step);
    }

    void drawsPagesAndPartsOfThem()
    {
        const std::wstring path = write(u"a.pdf"_s, makePdf({{"Contract", "number"}, {"Second page"}, {"Contract again"}}));
        const DocExtractor::Opened opened = m_extractor->openPages(path, {u"contract"}, {});
        QCOMPARE(opened.status, Status::Ok);
        QCOMPARE(opened.reader->sizes().size(), 3u);
        QCOMPARE(opened.reader->sizes()[1].width, 400.0f);
        QCOMPARE(opened.reader->sizes()[1].height, 200.0f);

        const QImage page = PdfPageRenderer::picture(opened.reader->draw(whole(0, 800, 400), {}), whole(0, 800, 400));
        QCOMPARE(page.size(), QSize(800, 400));
        QCOMPARE(page.pixel(799, 399), qRgb(255, 255, 255)); // paper
        QVERIFY(darkPixels(page) > 200); // letters
        QVERIFY(markedPixels(page) > 500); // "Contract", in any case
        const QImage second = PdfPageRenderer::picture(opened.reader->draw(whole(1, 800, 400), {}), whole(1, 800, 400));
        QVERIFY(darkPixels(second) > 200);
        QCOMPARE(markedPixels(second), 0);

        // A part is those pixels of the whole, marks and all.
        Part part = whole(0, 800, 400);
        part.left = 30;
        part.top = 10;
        part.partWidth = 211;
        part.partHeight = 97;
        const QImage piece = PdfPageRenderer::picture(opened.reader->draw(part, {}), part);
        QCOMPARE(piece, page.copy(30, 10, 211, 97));

        // Where the words are: on this page first, then further on, then nowhere.
        const auto here = opened.reader->find(0, std::chrono::seconds(5), {});
        QVERIFY(here && here->found);
        QCOMPARE(here->page, 0u);
        QVERIFY2(here->y > 0 && here->y < 0.2f, qPrintable(QString::number(here->y)));
        QCOMPARE(opened.reader->find(1, std::chrono::seconds(5), {})->page, 2u);
        const DocExtractor::Opened other = m_extractor->openPages(path, {u"nowhere"}, {});
        const auto none = other.reader->find(0, std::chrono::seconds(5), {});
        QVERIFY(none && !none->found);
        QCOMPARE(none->page, 3u);

        // What cannot be: refused, and the reader is there for the next.
        QVERIFY(!opened.reader->draw(whole(3, 800, 400), {}));
        part.left = 700;
        QVERIFY(!opened.reader->draw(part, {}));
        QVERIFY(!opened.reader->draw(whole(0, 300'000, 10), {}));
        QVERIFY(opened.reader->alive());
        QVERIFY(opened.reader->draw(whole(0, 80, 40), {}));
        // Open, but not in anyone's way.
        QVERIFY(::DeleteFileW(path.c_str()));
    }

    // A stamp, the seal of a digital signature and what is filled into a form
    // are part of what is seen: an invoice without its seal looks forged.
    void drawsStampsAndFormFields()
    {
        QByteArray pdf = makePdf({{"Invoice"}});
        pdf.replace("/MediaBox [0 0 400 200]", "/MediaBox [0 0 400 200] /Annots [91 0 R 92 0 R 93 0 R]");
        pdf.replace("/Type /Catalog", "/Type /Catalog /AcroForm << /Fields [92 0 R 93 0 R] /DA (/Helv 24 Tf 0 g)"
                                      " /DR << /Font << /Helv << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>");
        const QByteArray seal = "1 0 0 rg 0 0 80 80 re f";
        pdf.replace("xref\n0 ", "90 0 obj\n<< /Type /XObject /Subtype /Form /BBox [0 0 80 80] /Length " + QByteArray::number(seal.size())
                + " >>\nstream\n" + seal + "\nendstream\nendobj\n"
                "91 0 obj\n<< /Type /Annot /Subtype /Stamp /F 4 /Rect [20 20 100 100] /AP << /N 90 0 R >> >>\nendobj\n"
                "92 0 obj\n<< /Type /Annot /Subtype /Widget /FT /Sig /T (seal) /F 4 /Rect [120 20 200 100] /AP << /N 90 0 R >> >>\nendobj\n"
                "93 0 obj\n<< /Type /Annot /Subtype /Widget /FT /Tx /T (name) /V (NAME) /F 4 /Rect [220 20 380 60] >>\nendobj\n"
                "xref\n0 ");
        pdf.replace("trailer\n<< /Size ", "trailer\n<< /Size 94 /Was ");
        const DocExtractor::Opened opened = m_extractor->openPages(write(u"seal.pdf"_s, pdf), {}, {});
        QCOMPARE(opened.status, Status::Ok);
        const QImage page = PdfPageRenderer::picture(opened.reader->draw(whole(0, 400, 200), {}), whole(0, 400, 200));
        QCOMPARE(page.pixel(60, 140), qRgb(255, 0, 0)); // the stamp
        QCOMPARE(page.pixel(160, 140), qRgb(255, 0, 0)); // the signature
        QVERIFY(darkPixels(page.copy(220, 140, 160, 40)) > 50); // the text filled in
        // A part of it has them at the same place, and page after page as well.
        Part part = whole(0, 400, 200);
        part.left = 130;
        part.top = 90;
        part.partWidth = 100;
        part.partHeight = 80;
        QCOMPARE(PdfPageRenderer::picture(opened.reader->draw(part, {}), part), page.copy(130, 90, 100, 80));
    }

    void saysWhyItCannot()
    {
        QCOMPARE(m_extractor->openPages(write(u"text.pdf"_s, "not a PDF at all"), {}, {}).status, Status::Broken);
        QCOMPARE(m_extractor->openPages(write(u"empty.pdf"_s, {}), {}, {}).status, Status::Failed);
        QCOMPARE(m_extractor->openPages(L"C:\\gone\\missing.pdf", {}, {}).status, Status::Failed);
        QByteArray locked = makePdf({{"Secret"}});
        locked.replace("/Root 1 0 R", "/Root 1 0 R /ID [<00112233445566778899AABBCCDDEEFF> <00112233445566778899AABBCCDDEEFF>]"
                                      " /Encrypt << /Filter /Standard /V 1 /R 2 /P -4 /O <" + QByteArray(64, 'A') + "> /U <"
                + QByteArray(64, 'B') + "> >>");
        QCOMPARE(m_extractor->openPages(write(u"locked.pdf"_s, locked), {}, {}).status, Status::Encrypted);
    }

    // The page the view is at comes first, one no longer wanted not at all,
    // and another document ends the wait for this one's.
    void drawsTheNearestFirst()
    {
        const std::wstring path = write(u"many.pdf"_s, makePdf(std::vector<std::vector<std::string>>(60, {"A page of a book"})));
        PdfPageRenderer renderer;
        std::mutex mutex;
        std::vector<int> drawn;
        int refused = 0;
        const quint64 serial = renderer.open(document(path));
        renderer.setCurrentPage(40);
        std::vector<std::shared_ptr<PdfPageRenderer::Job>> jobs;
        for (int page = 0; page < 60; ++page) {
            jobs.push_back(renderer.draw(serial, whole(page, 800, 400), [&, page](QImage picture) {
                const std::lock_guard lock(mutex);
                if (picture.isNull())
                    ++refused;
                else
                    drawn.push_back(page);
            }));
        }
        QVERIFY(renderer.cancel(jobs[59]));
        QVERIFY(!renderer.cancel(jobs[59])); // once
        const auto done = [&] {
            const std::lock_guard lock(mutex);
            return drawn.size();
        };
        QTRY_COMPARE_WITH_TIMEOUT(done(), 59u, 20'000);
        {
            const std::lock_guard lock(mutex);
            // The first may have begun before the rest were asked for; then outwards from 40.
            const auto near = std::ranges::find(drawn, 40) - drawn.begin();
            QVERIFY2(near <= 2, qPrintable(QString::number(near)));
            QVERIFY(std::ranges::find(drawn, 1) - drawn.begin() > 50);
            QVERIFY(std::ranges::find(drawn, 59) == drawn.end());
        }
        for (int page = 0; page < 60; ++page)
            renderer.draw(serial, whole(page, 1600, 800), [&](QImage picture) {
                const std::lock_guard lock(mutex);
                refused += picture.isNull();
            });
        renderer.close();
        const auto told = [&] {
            const std::lock_guard lock(mutex);
            return refused;
        };
        QTRY_VERIFY(told() >= 58); // one or two may have been drawn by then
        const auto late = renderer.draw(serial, whole(0, 80, 40), [&](QImage picture) { QVERIFY(picture.isNull()); });
        QVERIFY(!renderer.cancel(late)); // told at once
        // The reader's process is gone with it, and the file is free.
        QTRY_VERIFY_WITH_TIMEOUT(readers().empty(), 5'000);
    }

    void opensItAgainWhenTheReaderEnds()
    {
        const std::wstring path = write(u"again.pdf"_s, makePdf({{"One"}, {"Two"}}));
        PdfPageRenderer renderer;
        std::atomic<int> drawn = 0;
        const quint64 serial = renderer.open(document(path));
        const auto ask = [&](int page) {
            renderer.draw(serial, whole(page, 400, 200), [&](QImage picture) { drawn += picture.isNull() ? 100 : 1; });
        };
        ask(0);
        QTRY_COMPARE_WITH_TIMEOUT(drawn.load(), 1, 10'000);
        const std::vector<DWORD> now = readers();
        QCOMPARE(now.size(), 1u);
        const HANDLE process = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, now[0]);
        QVERIFY(process && ::TerminateProcess(process, 9));
        ::WaitForSingleObject(process, 5'000);
        ::CloseHandle(process);
        ask(1); // the page it is at when that is seen
        QTRY_COMPARE_WITH_TIMEOUT(drawn.load(), 101, 10'000);
        ask(0);
        QTRY_COMPARE_WITH_TIMEOUT(drawn.load(), 102, 10'000);
    }

    void looksForTheWordsBetweenPages()
    {
        std::vector<std::vector<std::string>> book(300, {"A page of a book"});
        book[250] = {"The number of the contract"};
        const std::wstring path = write(u"words.pdf"_s, makePdf(book));
        std::atomic<int> foundOn = -1;
        PdfPageRenderer renderer([&](quint64, int page, double) { foundOn = page; });
        PdfPageRenderer::Document made;
        made.reader = m_extractor->openPages(path, {u"contract"}, {}).reader;
        made.findFrom = 0;
        renderer.open(std::move(made));
        QTRY_COMPARE_WITH_TIMEOUT(foundOn.load(), 250, 10'000);
    }

    void pictureNamesGoBothWays()
    {
        Part part = whole(3, 1302, 1842);
        QCOMPARE(PdfPageRenderer::name(7, part), u"7/3/1302/1842"_s);
        const auto back = PdfPageRenderer::parseName(u"7/3/1302/1842"_s);
        QVERIFY(back && back->serial == 7 && !back->thumbnail && back->part.partWidth == 1302 && back->part.partHeight == 1842);
        const QString thumbName = PdfPageRenderer::name(7, whole(3, 120, 170), true);
        QCOMPARE(thumbName, u"t/7/3/120/170"_s);
        const auto thumbBack = PdfPageRenderer::parseName(thumbName);
        QVERIFY(thumbBack && thumbBack->serial == 7 && thumbBack->thumbnail && thumbBack->part.page == 3
            && thumbBack->part.width == 120 && thumbBack->part.height == 170);
        part.left = 10;
        part.top = 20;
        part.partWidth = 300;
        part.partHeight = 400;
        const auto piece = PdfPageRenderer::parseName(PdfPageRenderer::name(7, part));
        QVERIFY(piece && !piece->thumbnail && std::memcmp(&piece->part, &part, sizeof part) == 0);
        for (const QString& bad : {u""_s, u"1/2/3"_s, u"1/2/x/4"_s, u"1/2/3/99999999999"_s, u"1/2/3/4/5"_s, u"x/1/2/3/4"_s, u"t/1/2/3"_s})
            QVERIFY2(!PdfPageRenderer::parseName(bad), qPrintable(bad));
    }

    // Main-view page draws always jump ahead of queued thumbnail draws so
    // scrolling never stalls behind a backlog of sidebar thumbnails.
    void drawsMainPagesBeforeThumbnails()
    {
        const std::wstring path = write(u"prio.pdf"_s, makePdf(std::vector<std::vector<std::string>>(40, {"Page text"})));
        PdfPageRenderer renderer;
        std::mutex mutex;
        std::vector<std::pair<int, bool>> order;
        const quint64 serial = renderer.open(document(path));
        renderer.setCurrentPage(20);
        // Queue thumbnails first, then main-view pages at larger sizes.
        for (int page = 0; page < 40; ++page) {
            renderer.draw(serial, whole(page, 120, 170), [&, page](QImage picture) {
                if (!picture.isNull()) {
                    const std::lock_guard lock(mutex);
                    order.emplace_back(page, true);
                }
            }, true);
        }
        for (const int page : {19, 20, 21}) {
            renderer.draw(serial, whole(page, 800, 400), [&, page](QImage picture) {
                if (!picture.isNull()) {
                    const std::lock_guard lock(mutex);
                    order.emplace_back(page, false);
                }
            }, false);
        }
        const auto count = [&] {
            const std::lock_guard lock(mutex);
            return order.size();
        };
        QTRY_COMPARE_WITH_TIMEOUT(count(), 43u, 20'000);
        const std::lock_guard lock(mutex);
        // At most one thumbnail may have started before the main pages were enqueued;
        // every main page must finish right at the front of the order.
        int latestMain = -1;
        for (int i = 0; i < static_cast<int>(order.size()); ++i)
            if (!order[static_cast<std::size_t>(i)].second)
                latestMain = i;
        QVERIFY2(latestMain >= 0 && latestMain <= 4, qPrintable(QString::number(latestMain)));
    }

    // Where the pages are: on whole pixels at any scale, and only those near
    // the view are rows, however long the document is.
    void laysOutALongDocument_data()
    {
        QTest::addColumn<qreal>("dpr");
        QTest::newRow("100 %") << 1.0;
        QTest::newRow("125 %") << 1.25;
        QTest::newRow("150 %") << 1.5;
        QTest::newRow("175 %") << 1.75;
    }
    void laysOutALongDocument()
    {
        QFETCH(const qreal, dpr);
        PdfPageModel model(std::make_shared<PdfPageRenderer>());
        PdfPageModel::Document document;
        document.sizes = pages(5000);
        document.sizes[1] = {842, 595}; // one on its side
        document.scheme = u"test"_s;
        model.open(std::move(document));
        QCOMPARE(model.rowCount(), 0); // no view yet
        QCOMPARE(model.setView(901, 733, dpr), QPointF(0, 0));
        QVERIFY(model.rowCount() > 0 && model.rowCount() < 6);
        const auto value = [&](int row, int role) { return model.index(row).data(role).toDouble(); };
        const auto onPixels = [&](qreal logical) { return std::abs(logical * dpr - std::round(logical * dpr)) < 1e-6; };
        for (int row = 0; row < model.rowCount(); ++row) {
            for (const int role : {PdfPageModel::XRole, PdfPageModel::YRole, PdfPageModel::WidthRole, PdfPageModel::HeightRole})
                QVERIFY2(onPixels(value(row, role)), qPrintable(u"row %1, role %2: %3"_s.arg(row).arg(role).arg(value(row, role))));
            // In the middle, to a pixel; as wide as the view lets it be.
            QVERIFY(std::abs(2 * value(row, PdfPageModel::XRole) + value(row, PdfPageModel::WidthRole) - 901) <= 2 / dpr + 1);
            QVERIFY(std::abs(value(row, PdfPageModel::WidthRole) - 869) < 1 / dpr + 0.5);
        }
        QVERIFY(std::abs(value(1, PdfPageModel::YRole) - value(0, PdfPageModel::YRole) - value(0, PdfPageModel::HeightRole) - 12) <= 1);

        // Its pictures have the pixels they are shown on.
        QTRY_VERIFY(!model.index(0).data(PdfPageModel::SourceRole).toString().isEmpty());
        const auto name = PdfPageRenderer::parseName(model.index(0).data(PdfPageModel::SourceRole).toString().section(u'/', 3));
        QVERIFY(name);
        QCOMPARE(static_cast<qreal>(name->part.width), value(0, PdfPageModel::WidthRole) * dpr);
        QCOMPARE(static_cast<qreal>(name->part.height), value(0, PdfPageModel::HeightRole) * dpr);

        // All the way down: rows by number, one after another, never many.
        int most = 0;
        for (qreal y = 0; y < model.contentHeight() - 733; y = y < 20'000 ? y + 271 : y * 1.7) {
            model.moveTo(0, y);
            most = std::max(most, model.rowCount());
            for (int row = 1; row < model.rowCount(); ++row)
                QCOMPARE(value(row, PdfPageModel::PageRole), value(row - 1, PdfPageModel::PageRole) + 1);
            QVERIFY(value(0, PdfPageModel::YRole) <= std::max(16.0 + 1, y));
            QVERIFY(value(model.rowCount() - 1, PdfPageModel::YRole) + value(model.rowCount() - 1, PdfPageModel::HeightRole) >= y + 733 - 12);
            QVERIFY(!model.index(0).data(PdfPageModel::SourceRole).toString().isEmpty()); // scrolled to: drawn at once
        }
        QVERIFY2(most <= 6, qPrintable(QString::number(most)));
        model.moveTo(0, model.contentHeight() - 733);
        QCOMPARE(model.currentPage(), 5000);
        model.close();
        QCOMPARE(model.rowCount(), 0);
        QCOMPARE(model.pageCount(), 0);
        QCOMPARE(model.contentHeight(), 0.0);
    }

    // What is under the pointer stays there while it zooms, and what is at
    // the top while the view changes size.
    void keepsTheirPlace()
    {
        constexpr qreal dpr = 1.5;
        PdfPageModel model(std::make_shared<PdfPageRenderer>());
        PdfPageModel::Document document;
        document.sizes = pages(100);
        document.scheme = u"test"_s;
        model.open(std::move(document));
        model.setView(900, 700, dpr);
        model.moveTo(0, 30'000);
        const auto under = [&](QPointF at, QPointF pointer) { // the page there, and where on it
            const QPointF spot = at + pointer;
            for (int row = 0; row < model.rowCount(); ++row) {
                const QModelIndex i = model.index(row);
                const QRectF rect(i.data(PdfPageModel::XRole).toDouble(), i.data(PdfPageModel::YRole).toDouble(),
                    i.data(PdfPageModel::WidthRole).toDouble(), i.data(PdfPageModel::HeightRole).toDouble());
                if (rect.contains(spot))
                    return std::tuple(i.data(PdfPageModel::PageRole).toInt(), (spot.x() - rect.x()) / rect.width(), (spot.y() - rect.y()) / rect.height());
            }
            return std::tuple(-1, 0.0, 0.0);
        };
        const QPointF pointer(612, 333);
        const auto before = under({0, 30'000}, pointer);
        QVERIFY(std::get<0>(before) > 0);
        for (const qreal zoom : {1.2, 1.44, 3.0, 8.0, 20.0, 2.0}) {
            const QPointF at = model.zoomTo(zoom, pointer.x(), pointer.y());
            QCOMPARE(model.zoom(), std::min(zoom, PdfPageModel::kMostZoom));
            const auto now = under(at, pointer);
            QCOMPARE(std::get<0>(now), std::get<0>(before));
            QVERIFY(std::abs(std::get<1>(now) - std::get<1>(before)) < 0.002);
            QVERIFY(std::abs(std::get<2>(now) - std::get<2>(before)) < 0.002);
        }
        // Back to the width of the view: no wider than it, so nothing to scroll sideways.
        const QPointF fitted = model.zoomTo(1, pointer.x(), pointer.y());
        QCOMPARE(fitted.x(), 0.0);
        QCOMPARE(model.contentWidth(), 900.0);
        const auto top = under(fitted, {450, 0});
        QVERIFY(std::get<0>(top) > 0);
        for (const QSizeF view : {QSizeF(500, 700), QSizeF(1400, 900), QSizeF(361, 280)}) {
            const auto now = under(model.setView(view.width(), view.height(), dpr), {view.width() / 2, 0});
            QCOMPARE(std::get<0>(now), std::get<0>(top));
            QVERIFY(std::abs(std::get<2>(now) - std::get<2>(top)) < 0.01);
        }
    }

    // A page larger than one picture may be: a coarser whole, and what is in
    // sight of it drawn at its size, again where the view goes.
    void drawsWhatIsInSightOfALargePage()
    {
        constexpr qreal dpr = 1.5;
        PdfPageModel model(std::make_shared<PdfPageRenderer>());
        PdfPageModel::Document document;
        document.sizes = pages(3);
        document.scheme = u"test"_s;
        model.open(std::move(document));
        model.setView(900, 700, dpr);
        QTest::qWait(20);
        QVERIFY(model.index(0).data(PdfPageModel::PartSourceRole).toString().isEmpty()); // sharp as it is
        QPointF at = model.zoomTo(6, 450, 350);
        const auto part = [&] {
            const auto name = PdfPageRenderer::parseName(model.index(0).data(PdfPageModel::PartSourceRole).toString().section(u'/', 3));
            return name ? name->part : Part {};
        };
        QTRY_VERIFY(part().partWidth > 0);
        const QSizeF page(model.index(0).data(PdfPageModel::WidthRole).toDouble() * dpr, model.index(0).data(PdfPageModel::HeightRole).toDouble() * dpr);
        const auto covers = [&](const Part& p) {
            const QRectF seen((at.x() - model.index(0).data(PdfPageModel::XRole).toDouble()) * dpr,
                (at.y() - model.index(0).data(PdfPageModel::YRole).toDouble()) * dpr, 900 * dpr, 700 * dpr);
            return QRectF(p.left, p.top, p.partWidth, p.partHeight).adjusted(-1, -1, 1, 1).contains(seen.intersected(QRectF({0, 0}, page)));
        };
        const Part first = part();
        QCOMPARE(QSizeF(first.width, first.height), page);
        QVERIFY(covers(first));
        QVERIFY(first.partWidth * first.partHeight < 4'000'000u);
        const auto coarse = PdfPageRenderer::parseName(model.index(0).data(PdfPageModel::SourceRole).toString().section(u'/', 3));
        QVERIFY(coarse && coarse->part.width * coarse->part.height <= 9'000'000u && coarse->part.width < first.width);
        at += QPointF(40, 40); // still within it
        model.moveTo(at.x(), at.y());
        QTest::qWait(120);
        QCOMPARE(part().left, first.left);
        at += QPointF(600, 900);
        model.moveTo(at.x(), at.y());
        QTRY_VERIFY(part().left != first.left);
        QVERIFY(covers(part()));
        model.zoomTo(1, 0, 0);
        QTRY_VERIFY(model.index(0).data(PdfPageModel::PartSourceRole).toString().isEmpty());
        QCOMPARE(PdfPageModel::pictureSize({1302, 1842}), QSize(1302, 1842));
        const QSize strip = PdfPageModel::pictureSize({900, 40'000});
        QVERIFY(strip.height() <= 8192 && strip.width() > 0);
    }

    // It opens at the words searched for, goes there when they are found a
    // moment later, and no more once its user went elsewhere.
    void opensAtTheWords()
    {
        PdfPageModel model(std::make_shared<PdfPageRenderer>());
        QSignalSpy wanted(&model, &PdfPageModel::placeWanted);
        const auto open = [&](int page, qreal down) {
            PdfPageModel::Document document;
            document.sizes = pages(50);
            document.scheme = u"test"_s;
            document.serial = 5;
            document.page = page;
            document.down = down;
            document.firstSource = u"image://first/1"_s;
            document.firstSize = QSize(10, 10);
            model.open(std::move(document));
        };
        open(20, 0.5);
        QPointF at = model.setView(900, 700, 1);
        const qreal pageHeight = std::round(868 * 842.0 / 595);
        QVERIFY(std::abs(at.y() - (16 + 20 * (pageHeight + 12) + pageHeight / 2 - 700 / 3.0)) < 2);
        QCOMPARE(model.currentPage(), 21);
        bool shown = false; // the one drawn before the window was there, until its own is
        for (int row = 0; row < model.rowCount(); ++row)
            shown |= model.index(row).data(PdfPageModel::SourceRole).toString() == u"image://first/1";
        QVERIFY(shown);
        at = model.setView(700, 700, 1); // the window has its size a moment later: still there
        QCOMPARE(model.currentPage(), 21);

        open(0, 0);
        model.setView(900, 700, 1);
        model.found(4, 30, 0.1); // of a document that is gone
        QCOMPARE(wanted.count(), 0);
        model.found(5, 30, 0.1);
        QCOMPARE(wanted.count(), 1);
        at = wanted.first().first().toPointF();
        model.moveTo(at.x(), at.y());
        QCOMPARE(model.currentPage(), 31);
        open(0, 0);
        model.setView(900, 700, 1);
        model.moveTo(0, 300);
        model.found(5, 30, 0.1);
        QCOMPARE(wanted.count(), 1);
    }

    void asTallAsItsPages()
    {
        PdfPageModel model(std::make_shared<PdfPageRenderer>());
        PdfPageModel::Document document;
        document.sizes = pages(1, 960, 540); // a slide
        document.scheme = u"test"_s;
        model.open(document);
        QVERIFY(std::abs(model.heightFor(900, 1, 800) - (32 + 868 * 540.0 / 960)) < 1);
        document.sizes = pages(1, 226, 300); // a receipt: at twice its size, not blown up to the window's
        model.open(document);
        QVERIFY(std::abs(model.heightFor(900, 1, 1000) - (32 + 2 * 400)) < 3);
        document.sizes = pages(3000);
        model.open(document);
        QCOMPARE(model.heightFor(900, 1, 800), 800.0);
    }

    // Sidebar thumbnails: proportional, on whole device pixels, tagged as
    // low-priority thumbnails, and clicking one jumps straight to that page.
    void thumbnailsAndJumpToPage_data()
    {
        QTest::addColumn<qreal>("dpr");
        QTest::newRow("100 %") << 1.0;
        QTest::newRow("125 %") << 1.25;
        QTest::newRow("150 %") << 1.5;
        QTest::newRow("175 %") << 1.75;
    }
    void thumbnailsAndJumpToPage()
    {
        QFETCH(const qreal, dpr);
        PdfPageModel model(std::make_shared<PdfPageRenderer>());
        PdfPageModel::Document document;
        document.sizes = pages(20);
        document.sizes[1] = {960, 540}; // landscape slide
        document.sizes[2] = {200, 1200}; // tall strip
        document.serial = 11;
        document.scheme = u"test"_s;
        model.open(std::move(document));
        QCOMPARE(model.serial(), quint64(11));
        model.setView(800, 700, dpr);

        const auto onPixels = [&](qreal logical) { return std::abs(logical * dpr - std::round(logical * dpr)) < 1e-6; };
        for (const int page : {0, 1, 2}) {
            const QSizeF sz = model.thumbnailSize(page, 78, 108, dpr);
            QVERIFY(sz.width() > 0 && sz.width() <= 78.0 + 1.0 / dpr);
            QVERIFY(sz.height() > 0 && sz.height() <= 108.0 + 1.0 / dpr);
            QVERIFY(onPixels(sz.width()));
            QVERIFY(onPixels(sz.height()));
            const QString url = model.thumbnailSource(page, sz.width(), sz.height(), dpr);
            QVERIFY(url.startsWith(u"image://test/t/11/"_s));
            const auto parsed = PdfPageRenderer::parseName(url.section(u'/', 3));
            QVERIFY(parsed && parsed->thumbnail && parsed->serial == 11 && parsed->part.page == static_cast<std::uint32_t>(page));
            QCOMPARE(static_cast<qreal>(parsed->part.width), std::round(sz.width() * dpr));
            QCOMPARE(static_cast<qreal>(parsed->part.height), std::round(sz.height() * dpr));
        }
        // Portrait page is taller than wide; landscape page is wider than tall.
        const QSizeF portrait = model.thumbnailSize(0, 78, 108, dpr);
        const QSizeF landscape = model.thumbnailSize(1, 78, 108, dpr);
        QVERIFY(portrait.height() > portrait.width());
        QVERIFY(landscape.width() > landscape.height());
        QVERIFY(model.thumbnailSize(-1, 78, 108, dpr).isEmpty());
        QVERIFY(model.thumbnailSource(20, 78, 108, dpr).isEmpty());

        // Jump to page 10 (1-based), page 20, page 1, and out-of-range clamped cleanly.
        const QPointF at10 = model.jumpToPage(10);
        QVERIFY(onPixels(at10.y()));
        model.moveTo(at10.x(), at10.y());
        QCOMPARE(model.currentPage(), 10);
        const QPointF at20 = model.jumpToPage(20);
        model.moveTo(at20.x(), at20.y());
        QCOMPARE(model.currentPage(), 20);
        const QPointF at1 = model.jumpToPage(1);
        QCOMPARE(at1.y(), 0.0);
        model.moveTo(at1.x(), at1.y());
        QCOMPARE(model.currentPage(), 1);
        // Late word-find does not yank the user away after jumping via thumbnail.
        QSignalSpy wanted(&model, &PdfPageModel::placeWanted);
        model.found(11, 15, 0.2);
        QCOMPARE(wanted.count(), 0);
    }

    // Multi-page short/landscape PDFs (e.g. 16:9 slides in a tall window):
    // top of document stays on page 1, and clicking a thumbnail keeps that
    // exact page selected instead of highlighting the next slide below it.
    void shortPagesKeepCurrentPageOnOpenAndJump()
    {
        PdfPageModel model(std::make_shared<PdfPageRenderer>());
        PdfPageModel::Document document;
        document.sizes = pages(10, 960, 540);
        document.serial = 12;
        document.scheme = u"test"_s;
        model.open(std::move(document));
        model.setView(920, 1200, 1.0);
        QCOMPARE(model.currentPage(), 1);

        for (const int target : {4, 7, 1, 10}) {
            const QPointF pos = model.jumpToPage(target);
            model.moveTo(pos.x(), pos.y());
            QCOMPARE(model.currentPage(), target);
        }
    }
};

QTEST_GUILESS_MAIN(tst_pdfpreview)
#include "tst_pdfpreview.moc"
