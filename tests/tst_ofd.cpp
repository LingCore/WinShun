#include "ContentIndex.h"
#include "ContentIndexer.h"
#include "DocExtractor.h"
#include "Documents.h"
#include "Extract.h"
#include "Source.h"
#include "miniz.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace ws;
using namespace Qt::StringLiterals;

namespace {

QByteArray makeZip(const std::vector<std::pair<std::string, std::string>>& entries)
{
    mz_zip_archive zip {};
    if (!mz_zip_writer_init_heap(&zip, 0, 0))
        return {};
    for (const auto& [name, data] : entries)
        mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(), MZ_DEFAULT_LEVEL);
    void* buffer = nullptr;
    size_t size = 0;
    mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size);
    QByteArray out(static_cast<const char*>(buffer), static_cast<qsizetype>(size));
    mz_zip_writer_end(&zip);
    return out;
}

struct Extracted {
    extract::Status status = extract::Status::Unsupported;
    doctext::DocText text;
};

Extracted extractBytes(const QByteArray& bytes, std::size_t maxText = 16u << 20)
{
    Extracted out;
    extract::MemorySource source({bytes.constData(), static_cast<std::size_t>(bytes.size())});
    extract::Options options;
    options.maxText = maxText;
    options.codePage = 936;
    out.status = extract::extract(source, options, out.text);
    return out;
}

} // namespace

class OfdTest : public QObject {
    Q_OBJECT

private slots:
    void recognizedAsDocumentFormat()
    {
        QVERIFY(isDocumentExtension("ofd"));
        QVERIFY(isDocumentPath(L"D:\\Invoices\\电子发票.OFD"));
        QCOMPARE(ContentSizeLimits::kindOf("ofd"), ContentSizeLimits::Document);
        QCOMPARE(ContentSizeLimits::kindOf("OFD"), ContentSizeLimits::Document);
    }

    // OFD (GB/T 33190, website feedback 3a640cf3): extracts DocInfo metadata,
    // referenced template text, and page TextObject/TextCode runs in page order
    // with page markers and line grouping by Boundary Y.
    void extractsPagesTemplatesAndMetadata()
    {
        const std::string ofdXml
            = R"(<?xml version="1.0" encoding="UTF-8"?>)"
              R"(<ofd:OFD xmlns:ofd="http://www.ofdspec.org/2016" Version="1.1" DocType="OFD">)"
              R"(<ofd:DocBody><ofd:DocInfo><ofd:Title>增值税电子普通发票</ofd:Title><ofd:Author>税务总局</ofd:Author></ofd:DocInfo>)"
              R"(<ofd:DocRoot>Doc_0/Document.xml</ofd:DocRoot></ofd:DocBody></ofd:OFD>)";
        const std::string docXml
            = R"(<?xml version="1.0" encoding="UTF-8"?>)"
              R"(<ofd:Document xmlns:ofd="http://www.ofdspec.org/2016">)"
              R"(<ofd:CommonData><ofd:TemplatePage ID="10" BaseLoc="Tpls/Tpl_0/Content.xml"/></ofd:CommonData>)"
              R"(<ofd:Pages><ofd:Page ID="1" BaseLoc="Pages/Page_0/Content.xml"/>)"
              R"(<ofd:Page ID="2" BaseLoc="/Doc_0/Pages/Page_1/Content.xml"/></ofd:Pages></ofd:Document>)";
        const std::string tplXml
            = R"(<?xml version="1.0" encoding="UTF-8"?>)"
              R"(<ofd:Page xmlns:ofd="http://www.ofdspec.org/2016"><ofd:Content><ofd:Layer ID="1">)"
              R"(<ofd:TextObject ID="2" Boundary="10 10 40 5"><ofd:TextCode X="0" Y="4">发票代码：</ofd:TextCode></ofd:TextObject>)"
              R"(</ofd:Layer></ofd:Content></ofd:Page>)";
        const std::string page0
            = R"(<?xml version="1.0" encoding="UTF-8"?>)"
              R"(<ofd:Page xmlns:ofd="http://www.ofdspec.org/2016"><ofd:Template TemplateID="10"/>)"
              R"(<ofd:Content><ofd:Layer ID="3">)"
              R"(<ofd:TextObject ID="4" Boundary="55 10.2 50 5"><ofd:TextCode X="0" Y="4">031002300111</ofd:TextCode></ofd:TextObject>)"
              R"(<ofd:TextObject ID="9" Boundary="115 10.4 30 5"><ofd:TextCode X="0" Y="4">开票日期</ofd:TextCode></ofd:TextObject>)"
              R"(<ofd:PageBlock ID="5"><ofd:TextObject ID="6" Boundary="10 25 80 5">)"
              R"(<ofd:TextCode X="0" Y="4">购买方：</ofd:TextCode><ofd:TextCode X="15" Y="4">星辰&amp;科技</ofd:TextCode>)"
              R"(</ofd:TextObject></ofd:PageBlock>)"
              R"(</ofd:Layer></ofd:Content></ofd:Page>)";
        const std::string page1
            = R"(<?xml version="1.0" encoding="UTF-8"?>)"
              R"(<ofd:Page xmlns:ofd="http://www.ofdspec.org/2016"><ofd:Content><ofd:Layer ID="7">)"
              R"(<ofd:TextObject ID="8" Boundary="10 12 60 5"><ofd:TextCode X="0" Y="4">第二页附注</ofd:TextCode></ofd:TextObject>)"
              R"(</ofd:Layer></ofd:Content></ofd:Page>)";
        const QByteArray invoice = makeZip({{"OFD.xml", ofdXml}, {"Doc_0/Document.xml", docXml},
            {"Doc_0/Tpls/Tpl_0/Content.xml", tplXml}, {"Doc_0/Pages/Page_0/Content.xml", page0},
            {"Doc_0/Pages/Page_1/Content.xml", page1}});
        const Extracted out = extractBytes(invoice);
        QCOMPARE(out.status, extract::Status::Ok);
        const QString text = QString::fromUtf8(out.text.text);
        QVERIFY2(text.contains(u"增值税电子普通发票"_s), qPrintable(text));
        QVERIFY2(text.contains(u"发票代码："_s), qPrintable(text));
        // Same visual line (y=10.2 and y=10.4) stays on one line separated by space.
        QVERIFY2(text.contains(u"031002300111 开票日期"_s), qPrintable(text));
        QVERIFY2(text.contains(u"购买方：星辰&科技"_s), qPrintable(text));
        QVERIFY2(text.contains(u"第二页附注"_s), qPrintable(text));
        bool hasPage2 = false;
        for (const doctext::Place& p : out.text.places)
            if (p.kind == doctext::PlaceKind::Page && p.number == 2)
                hasPage2 = true;
        QVERIFY(hasPage2);

        // Size limit truncates cleanly.
        const Extracted cut = extractBytes(invoice, 24);
        QVERIFY(cut.text.truncated);

        // Image-only OFD yields NoText; missing DocRoot yields Broken.
        const std::string blankPage
            = R"(<ofd:Page xmlns:ofd="http://www.ofdspec.org/2016"><ofd:Content><ofd:Layer ID="1"/></ofd:Content></ofd:Page>)";
        const std::string minOfd
            = R"(<ofd:OFD xmlns:ofd="http://www.ofdspec.org/2016"><ofd:DocBody><ofd:DocRoot>Doc_0/Document.xml</ofd:DocRoot></ofd:DocBody></ofd:OFD>)";
        const std::string minDoc
            = R"(<ofd:Document xmlns:ofd="http://www.ofdspec.org/2016"><ofd:Pages><ofd:Page ID="1" BaseLoc="Pages/Page_0/Content.xml"/></ofd:Pages></ofd:Document>)";
        const QByteArray blankOfd = makeZip({{"OFD.xml", minOfd}, {"Doc_0/Document.xml", minDoc}, {"Doc_0/Pages/Page_0/Content.xml", blankPage}});
        QCOMPARE(extractBytes(blankOfd).status, extract::Status::NoText);
        const QByteArray emptyOfd = makeZip({{"OFD.xml", "<ofd:OFD/>"}});
        QCOMPARE(extractBytes(emptyOfd).status, extract::Status::Broken);
    }

    // End-to-end through the real sandboxed WinShunExtract.exe process and ContentIndexer.
    void contentIndexerReadsOfdThroughExtractor()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(u"电子发票.ofd"_s);
        QFile file(path);
        const std::string ofdXml
            = R"(<ofd:OFD xmlns:ofd="http://www.ofdspec.org/2016"><ofd:DocBody><ofd:DocRoot>Doc_0/Document.xml</ofd:DocRoot></ofd:DocBody></ofd:OFD>)";
        const std::string docXml
            = R"(<ofd:Document xmlns:ofd="http://www.ofdspec.org/2016"><ofd:Pages><ofd:Page ID="1" BaseLoc="Pages/Page_0/Content.xml"/></ofd:Pages></ofd:Document>)";
        const std::string pageXml
            = R"(<ofd:Page xmlns:ofd="http://www.ofdspec.org/2016"><ofd:Content><ofd:Layer ID="1"><ofd:TextObject ID="2" Boundary="10 10 80 5"><ofd:TextCode X="0" Y="4">数电发票报销凭证</ofd:TextCode></ofd:TextObject></ofd:Layer></ofd:Content></ofd:Page>)";
        const QByteArray bytes = makeZip({{"OFD.xml", ofdXml}, {"Doc_0/Document.xml", docXml},
            {"Doc_0/Pages/Page_0/Content.xml", pageXml}});
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), bytes.size());
        file.close();

        DocExtractor extractor(1, DocExtractor::Priority::Normal);
        const ContentIndexer::FileText indexed
            = ContentIndexer::readFile(QDir::toNativeSeparators(path).toStdWString(), 0, {}, &extractor);
        QCOMPARE(indexed.outcome, ContentIndexer::Outcome::Indexed);
        QVERIFY(indexed.document && QString::fromStdString(indexed.document->text).contains(u"数电发票报销凭证"_s));
        const auto need = grams::ofPhrase(u"报销凭证"_s);
        QVERIFY(!need.empty());
        for (const auto key : need)
            QVERIFY(std::ranges::binary_search(indexed.keys, key));
    }
};

QTEST_GUILESS_MAIN(OfdTest)
#include "tst_ofd.moc"
