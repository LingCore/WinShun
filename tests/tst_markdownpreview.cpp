#include "MarkdownPreview.h"
#include "SyntaxSpans.h"

#include <QAbstractTextDocumentLayout>
#include <QColor>
#include <QElapsedTimer>
#include <QFile>
#include <QFont>
#include <QImage>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QUrl>
#include <QtTest/QtTest>

using namespace Qt::StringLiterals;
using namespace ws::markdownpreview;

class TestMarkdownPreview : public QObject {
    Q_OBJECT

private slots:
    void stripsRemoteImages()
    {
        const QString src = u"![badge](https://img.shields.io/a.svg) ![ref][pic] <img src=\"https://example.com/x.png\"> ok"_s;
        const QString clean = withoutRemoteImages(src);
        QVERIFY(!clean.contains(u"shields.io"_s));
        QVERIFY(!clean.contains(u"example.com"_s));
        QVERIFY(clean.contains(u"\\[badge\\]"_s));
        QVERIFY(clean.contains(u"\\[ref\\]"_s));
        QVERIFY(clean.contains(u"ok"_s));
    }

    void splitsBlocksAndPreservesSemantics()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage icon(320, 160, QImage::Format_RGB32);
        icon.fill(Qt::blue);
        QVERIFY(icon.save(dir.filePath(u"diagram.png"_s)));

        const QUrl base = QUrl::fromLocalFile(dir.path() + u'/');
        const QString src = u"# 发版清单\n\n"
                            "安装**只要一行命令**，见[使用说明][guide]，配置在 `WinShun.ini` 里。\n\n"
                            "![架构图](diagram.png)\n\n"
                            "---\n\n"
                            "- 第一项\n- 第二项\n\n"
                            "| 安装包 | 适合 |\n| --- | --- |\n| 安装版 | 大多数人 |\n| 便携版 | 解压即用 |\n\n"
                            "```sh\nwinget install LingCore.WinShun\n```\n\n"
                            "[guide]: https://example.com/guide\n"_s;

        const Document doc = prepare(src, base);
        QVERIFY(doc.blocks.size() >= 6);

        // Verify block kinds: heading (Rich), paragraph (Rich), local image (Image), rule (Rule), list (Rich), table (Rich), code (Code).
        QCOMPARE(doc.blocks[0].kind, BlockKind::Rich);
        QCOMPARE(doc.blocks[0].plain, u"发版清单"_s);
        QCOMPARE(doc.blocks[1].kind, BlockKind::Rich);
        QVERIFY(doc.blocks[1].text.contains(u"[guide]: https://example.com/guide"_s)); // ref link preserved in chunk
        QVERIFY(!doc.blocks[1].plain.contains(u"https://example.com"_s));
        QCOMPARE(doc.blocks[2].kind, BlockKind::Image);
        QCOMPARE(doc.blocks[2].imageSize, QSize(320, 160));
        QCOMPARE(doc.blocks[2].text, u"架构图"_s);
        QCOMPARE(doc.blocks[3].kind, BlockKind::Rule);

        // Verify inline local images cache their dimensions on the worker thread and resize without disk I/O.
        const QString inlineSrc = u"行内配图 ![缩略](diagram.png) 后面还有文字。\n\n"
                                  "<p align=\"center\">\n<img src=\"diagram.png\" width=\"240\" alt=\"居中图\" />\n</p>\n"_s;
        const Document inlineDoc = prepare(inlineSrc, base);
        QCOMPARE(inlineDoc.blocks.size(), std::size_t { 2 });
        QCOMPARE(inlineDoc.blocks[0].kind, BlockKind::Rich);
        QVERIFY(!inlineDoc.imageSizes.isEmpty());
        QCOMPARE(inlineDoc.blocks[1].kind, BlockKind::Image);
        QCOMPARE(inlineDoc.blocks[1].imageSize, QSize(240, 120));

        QTextDocument td;
        td.setBaseUrl(base);
        td.setMarkdown(inlineDoc.blocks[0].text);
        const bool hasImg = styleBlock(td, base, 200.0, inlineDoc.imageSizes, QColor("#0969DA"), QColor("#F0F0F0"),
            QColor("#CCCCCC"), QColor("#FFFFFF"), 1.0);
        QVERIFY(hasImg);
        resizeBlockImages(td, base, 160.0, inlineDoc.imageSizes);
        bool sawResized = false;
        for (QTextBlock b = td.begin(); b.isValid(); b = b.next()) {
            for (auto it = b.begin(); !it.atEnd(); ++it) {
                const QTextCharFormat cf = it.fragment().charFormat();
                if (cf.isImageFormat()) {
                    const QTextImageFormat img = cf.toImageFormat();
                    QCOMPARE(img.width(), 160.0);
                    QCOMPARE(img.height(), 80.0);
                    sawResized = true;
                }
            }
        }
        QVERIFY(sawResized);

        bool sawCode = false;
        QStringList allPlain;
        for (const Block& b : doc.blocks) {
            if (b.kind == BlockKind::Code) {
                sawCode = true;
                QCOMPARE(b.language, u"sh"_s);
                QCOMPARE(b.text, u"winget install LingCore.WinShun"_s);
            }
            if (!b.plain.isEmpty())
                allPlain.append(b.plain);
        }
        QVERIFY(sawCode);
        const QString joined = allPlain.join(u'\n');
        QVERIFY(joined.contains(u"发版清单"_s));
        QVERIFY(joined.contains(u"winget install LingCore.WinShun"_s));
        QVERIFY(!joined.contains(u'#'));
    }

    void virtualizesLargeMarkdownFast()
    {
        // Build a ~180k-char Markdown document with headings, paragraphs, lists,
        // tables and long fenced code blocks (comparable to docs/使用说明.md).
        QString src;
        src.reserve(190'000);
        for (int s = 0; s < 60; ++s) {
            src += u"## 第 %1 节 功能说明与细节\n\n"_s.arg(s + 1);
            for (int p = 0; p < 5; ++p) {
                src += u"这是一段用于验证超长 Markdown 文档虚拟化预览性能的说明文字，包含 **加粗**、`inline_code` 与 [链接](https://example.com)。"_s.repeated(5) + u"\n\n"_s;
            }
            src += u"- 列表项 A：快速响应与低内存\n- 列表项 B：支持表格与代码块\n- 列表项 C：拖动窗口不卡顿\n\n"_s;
            src += u"| 名称 | 数值 | 说明 |\n| --- | --- | --- |\n| 打开耗时 | <10ms | 仅排版可见块 |\n| 改窗宽 | <2ms | 不重刷无图块 |\n\n"_s;
            src += u"```cpp\n"_s;
            for (int l = 0; l < 55; ++l)
                src += u"int value_%1 = %2; // sample line\n"_s.arg(l).arg(s * 100 + l);
            src += u"```\n\n"_s;
        }
        QVERIFY(src.size() > 150'000);

        QElapsedTimer clock;
        clock.start();
        const Document doc = prepare(src, QUrl());
        const double prepareMs = clock.nsecsElapsed() * 1e-6;
        QVERIFY2(doc.blocks.size() > 400, qPrintable(u"blocks=%1"_s.arg(doc.blocks.size())));
        // Large 55-line code fences must be sliced (<= 40 lines each).
        for (const Block& b : doc.blocks) {
            if (b.kind == BlockKind::Code)
                QVERIFY(b.text.count(u'\n') < 40);
        }

        // Warm up DirectWrite font lookup so the timing measures Markdown layout, not cold process init.
        {
            QTextDocument warm;
            warm.setDefaultFont(QFont(u"Microsoft YaHei UI"_s, 11));
            warm.setMarkdown(u"预热 **warmup** `code`"_s);
            warm.setTextWidth(520.0);
            (void)warm.documentLayout()->documentSize();
        }

        // Simulate laying out and styling only the first 15 visible Rich blocks on the GUI thread.
        clock.restart();
        int styled = 0;
        for (const Block& b : doc.blocks) {
            if (b.kind != BlockKind::Rich)
                continue;
            QTextDocument td;
            td.setDefaultFont(QFont(u"Microsoft YaHei UI"_s, 11));
            td.setMarkdown(b.text);
            td.setTextWidth(520.0);
            const bool hasImg = styleBlock(td, QUrl(), 520.0, doc.imageSizes, QColor("#0969DA"), QColor("#F0F0F0"),
                QColor("#CCCCCC"), QColor("#FFFFFF"), 1.0);
            QVERIFY(!hasImg);
            (void)td.documentLayout()->documentSize();
            if (++styled >= 15)
                break;
        }
        const double visibleGuiMs = clock.nsecsElapsed() * 1e-6;
        qInfo().noquote() << u"Large MD (%1 chars, %2 blocks): prepare(bg)=%3 ms, first 15 visible blocks(GUI)=%4 ms"_s
                                 .arg(src.size()).arg(doc.blocks.size()).arg(prepareMs, 0, 'f', 1).arg(visibleGuiMs, 0, 'f', 1);
        QVERIFY2(prepareMs < 400.0, qPrintable(u"prepare took %1 ms"_s.arg(prepareMs)));
        QVERIFY2(visibleGuiMs < 150.0, qPrintable(u"visible GUI layout took %1 ms"_s.arg(visibleGuiMs)));
    }

    // GitHub #843: fenced code blocks carry syntax highlight spans computed on
    // the worker thread, preserving multiline state across 40-line slices.
    void highlightsFencedCodeBlocksAcrossSlices()
    {
        QCOMPARE(ws::syntax::languageForTag(u"cpp"_s), ws::syntax::Language::CFamily);
        QCOMPARE(ws::syntax::languageForTag(u"C++ title=\"demo\""_s), ws::syntax::Language::CFamily);
        QCOMPARE(ws::syntax::languageForTag(u"{.python}"_s), ws::syntax::Language::Python);
        QCOMPARE(ws::syntax::languageForTag(u"powershell"_s), ws::syntax::Language::Shell);
        QCOMPARE(ws::syntax::languageForTag(u"jsonc"_s), ws::syntax::Language::Json);
        QCOMPARE(ws::syntax::languageForTag(u"unknown-lang"_s), ws::syntax::Language::None);

        QString src = u"```cpp\n"_s;
        for (int i = 0; i < 38; ++i)
            src += u"int a_%1 = %1;\n"_s.arg(i);
        src += u"/* multiline\ncomment start\ncontinued in slice 2 */\nreturn 0;\n```\n\n```plain\nno highlight\n```\n"_s;
        const Document doc = prepare(src, QUrl());
        QList<const Block*> codeBlocks;
        for (const Block& b : doc.blocks) {
            if (b.kind == BlockKind::Code)
                codeBlocks.append(&b);
        }
        QCOMPARE(codeBlocks.size(), 3); // 2 sliced cpp chunks + 1 plain chunk
        QVERIFY(!codeBlocks[0]->codeSpans.isEmpty());
        QVERIFY(!codeBlocks[1]->codeSpans.isEmpty());
        QVERIFY(codeBlocks[2]->codeSpans.isEmpty());
        // First span of slice 2 must be Comment (continuing /* ... */ from slice 1).
        QCOMPARE(codeBlocks[1]->codeSpans[0], 0);
        QCOMPARE(codeBlocks[1]->codeSpans[2], static_cast<int>(ws::syntax::Kind::Comment));
    }

    // GitHub #843: ATX and Setext headings build a clean outline pointing to their blocks.
    void extractsHeadingOutlineForAtxAndSetext()
    {
        const QString src = u"主标题\n===\n\n正文段落。\n\n## **安装** `WinShun`\n\n```md\n# 代码块里的不是标题\n```\n\n### 使用技巧\n\n次级标题\n---\n"_s;
        const Document doc = prepare(src, QUrl());
        QCOMPARE(doc.headings.size(), std::size_t { 4 });
        QCOMPARE(doc.headings[0].level, 1);
        QCOMPARE(doc.headings[0].title, u"主标题"_s);
        QCOMPARE(doc.blocks[static_cast<std::size_t>(doc.headings[0].blockIndex)].plain, u"主标题"_s);
        QCOMPARE(doc.headings[1].level, 2);
        QCOMPARE(doc.headings[1].title, u"安装 WinShun"_s);
        QCOMPARE(doc.headings[2].level, 3);
        QCOMPARE(doc.headings[2].title, u"使用技巧"_s);
        QCOMPARE(doc.headings[3].level, 2);
        QCOMPARE(doc.headings[3].title, u"次级标题"_s);
    }
};

QTEST_MAIN(TestMarkdownPreview)
#include "tst_markdownpreview.moc"
