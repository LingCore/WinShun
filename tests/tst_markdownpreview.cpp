// A Markdown file's preview (src/app/MarkdownPreview, GitHub #691): no
// picture fetched from the internet, and the view's document styled.
#include "MarkdownPreview.h"

#include <QColor>
#include <QImage>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextTable>
#include <QUrl>

using namespace Qt::StringLiterals;

class MarkdownPreviewTest : public QObject {
    Q_OBJECT

private slots:
    void picturesFromTheInternetAreLeftOut()
    {
        const QString source = u"![build](https://img.shields.io/x.svg) ![cdn](//cdn.example/a.png \"t\")\n"
                               "![ref][badge] <img width=\"9\" src='http://example.com/b.png'>\n"
                               "![here](pics/here.png) <img src=\"pics/too.png\"> [a link](https://example.com)\n"_s;
        const QString out = ws::markdownpreview::withoutRemoteImages(source);
        QVERIFY2(!out.contains(u"shields") && !out.contains(u"cdn.example") && !out.contains(u"b.png") && !out.contains(u"[badge]"),
            qPrintable(out));
        QVERIFY2(out.contains(u"\\[build\\]") && out.contains(u"\\[cdn\\]") && out.contains(u"\\[ref\\]"), qPrintable(out));
        QVERIFY2(out.contains(u"![here](pics/here.png)") && out.contains(u"<img src=\"pics/too.png\">")
                && out.contains(u"[a link](https://example.com)"),
            qPrintable(out));
    }

    void theDocumentIsStyled()
    {
        QTemporaryDir folder;
        QImage wide(1600, 400, QImage::Format_RGB32);
        wide.fill(Qt::red);
        QVERIFY(wide.save(folder.filePath(u"wide.png"_s)));
        QTextDocument document;
        document.setMarkdown(u"# T\n\n[link](https://example.com) and `code`\n\n```\nblock\n```\n\n|a|b|\n|-|-|\n|1|2|\n\n![w](wide.png)\n"_s);
        ws::markdownpreview::style(document, QUrl::fromLocalFile(folder.path() + u'/'), 400, Qt::green, Qt::yellow, Qt::blue);

        bool link = false, inlineCode = false, block = false, picture = false;
        for (QTextBlock b = document.begin(); b.isValid(); b = b.next()) {
            if (b.text() == u"block")
                block = b.begin().fragment().charFormat().background().color() == QColor(Qt::yellow)
                    && b.blockFormat().bottomMargin() > 0;
            for (auto it = b.begin(); !it.atEnd(); ++it) {
                const QTextCharFormat format = it.fragment().charFormat();
                if (format.isAnchor())
                    link = format.foreground().color() == QColor(Qt::green);
                if (it.fragment().text() == u"code")
                    inlineCode = format.background().color() == QColor(Qt::yellow);
                if (format.isImageFormat())
                    picture = format.toImageFormat().width() == 400 && format.toImageFormat().height() == 100;
            }
        }
        QVERIFY(link);
        QVERIFY(inlineCode);
        QVERIFY(block);
        QVERIFY(picture);
        QTextTable* table = nullptr;
        for (QTextFrame* frame : document.rootFrame()->childFrames())
            table = table ? table : qobject_cast<QTextTable*>(frame);
        QVERIFY(table);
        QCOMPARE(table->format().borderBrush().color(), QColor(Qt::blue));
    }
};

QTEST_MAIN(MarkdownPreviewTest)
#include "tst_markdownpreview.moc"
