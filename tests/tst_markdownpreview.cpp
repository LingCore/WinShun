// A Markdown file's preview (src/app/MarkdownPreview, GitHub #691): no
// picture fetched from the internet, the view's document styled, and a
// table's lines even as the TextEdit draws them at 150 % (GitHub #732), in
// the preview and in a plugin's 使用说明 (src/app/ReadingStyle).
#include "MarkdownPreview.h"
#include "ReadingStyle.h"

#include <QColor>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextTable>
#include <QUrl>

#include <memory>

using namespace Qt::StringLiterals;

namespace {

// The runs of consecutive numbers in `lines`: how thick each line is.
QList<int> thicknesses(const QList<int>& lines)
{
    QList<int> out;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (i && lines[i] == lines[i - 1] + 1)
            ++out.last();
        else
            out.append(1);
    }
    return out;
}

} // namespace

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
        ws::markdownpreview::style(document, QUrl::fromLocalFile(folder.path() + u'/'), 400, Qt::green, Qt::yellow, Qt::blue,
            Qt::white, 1);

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

    void tableLinesAreEven_data()
    {
        QTest::addColumn<bool>("reading"); // ReadingStyle's table, from HTML
        QTest::addColumn<int>("width");
        QTest::addColumn<int>("x");
        QTest::addColumn<int>("y");
        // Widths that wrap the cells differently, and places that put the
        // lines on each fraction of a device pixel.
        for (const int width : {660, 541, 437, 360}) { // 360: the narrowest window
            for (const int x : {16, 17}) {
                for (const int y : {8, 9, 10}) {
                    QTest::addRow("preview %d wide at %d,%d", width, x, y) << false << width << x << y;
                    QTest::addRow("reading %d wide at %d,%d", width, x, y) << true << width << x << y;
                }
            }
        }
    }

    // As the window draws it, at the reporter's 150 %: a TextEdit, then the
    // styling. The words are the page's own colour, so whatever else is drawn
    // is a line.
    void tableLinesAreEven()
    {
        QFETCH(bool, reading);
        QFETCH(int, width);
        QFETCH(int, x);
        QFETCH(int, y);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
import QtQuick
Window {
    property int atX
    property int atY
    x: -4000; y: -4000; height: 520
    flags: Qt.Tool | Qt.FramelessWindowHint
    visible: true
    color: "white"
    TextEdit {
        objectName: "page"
        x: parent.parent ? atX : 0
        y: atY
        textFormat: TextEdit.MarkdownText
        wrapMode: TextEdit.Wrap
        color: "white"
        font.pixelSize: 15
        text: "| 安装包 | 适合谁 | 大小 | 说明 |\n| --- | --- | --- | --- |\n| 安装版 | 大多数人 | 24 MB | 带开机自启和索引服务 |\n| 便携版 | 解压即用的那一种 | 31 MB | 放在 U 盘里带走 |\n| Scoop | 会用命令行 | 31 MB | 命令行安装 |\n| 增量包 | 已经装过的 | 6 MB | 应用内更新自动挑 |\n"
    }
}
)",
            {});
        std::unique_ptr<QObject> root(component.createWithInitialProperties({{u"width"_s, width}}));
        auto* window = qobject_cast<QQuickWindow*>(root.get());
        QVERIFY2(window, qPrintable(component.errorString()));
        QQuickItem* page = nullptr;
        for (QQuickItem* item : window->contentItem()->childItems())
            page = item->objectName() == u"page"_s ? item : page;
        QVERIFY(page);
        page->setPosition(QPointF(x, y));
        page->setWidth(width - 32);
        auto* text = page->property("textDocument").value<QQuickTextDocument*>();
        QVERIFY(text);
        if (reading) {
            page->setProperty("textFormat", 1); // TextEdit.RichText
            QString html = u"<table>"_s;
            for (const char16_t* row : {u"安装包,适合谁,大小,说明", u"安装版,大多数人,24 MB,带开机自启和索引服务",
                     u"便携版,解压即用的那一种,31 MB,放在 U 盘里带走", u"Scoop,会用命令行,31 MB,命令行安装",
                     u"增量包,已经装过的,6 MB,应用内更新自动挑"})
                html += u"<tr><td>"_s + QString::fromUtf16(row).split(u',').join(u"</td><td>"_s) + u"</td></tr>"_s;
            page->setProperty("text", html + u"</table>"_s);
        }
        // The preview's own colours (Theme.subtext at 35 % on a light page).
        QColor rule(0x5C, 0x5C, 0x5C);
        rule.setAlphaF(0.35f);
        const qreal line = qreal(2) / 1.5; // Theme.edge at 150 %
        ws::ReadingStyle readingStyle;
        if (reading) {
            readingStyle.setRuleColor(rule);
            readingStyle.setPageColor(Qt::white);
            readingStyle.setLineWidth(line);
            readingStyle.setTextDocument(text);
        } else {
            ws::markdownpreview::style(*text->textDocument(), QUrl(), width - 32, Qt::blue, Qt::white, rule, Qt::white, line);
        }
        QTest::qWait(50);
        const QImage grabbed = window->grabWindow().convertToFormat(QImage::Format_RGB32);
        QCOMPARE(window->effectiveDevicePixelRatio(), 1.5);

        const QRgb paper = qRgb(255, 255, 255);
        QRect table;
        QSet<QRgb> colours;
        for (int row = 0; row < grabbed.height(); ++row) {
            for (int column = 0; column < grabbed.width(); ++column) {
                if (const QRgb c = grabbed.pixel(column, row); c != paper) {
                    table |= QRect(column, row, 1, 1);
                    colours.insert(c);
                }
            }
        }
        QVERIFY(table.width() > 300 && table.height() > 100);
        QStringList seen;
        for (const QRgb c : std::as_const(colours))
            seen.append(QColor(c).name());
        QVERIFY2(colours.size() == 1, qPrintable(u"one colour, where lines cross too, not "_s + seen.join(u' ')));

        QList<int> rows, columns;
        for (int row = table.top(); row <= table.bottom(); ++row) {
            int drawn = 0;
            for (int column = table.left(); column <= table.right(); ++column)
                drawn += grabbed.pixel(column, row) != paper;
            if (drawn > table.width() * 9 / 10)
                rows.append(row);
        }
        for (int column = table.left(); column <= table.right(); ++column) {
            int drawn = 0;
            for (int row = table.top(); row <= table.bottom(); ++row)
                drawn += grabbed.pixel(column, row) != paper;
            if (drawn > table.height() * 9 / 10)
                columns.append(column);
        }
        const auto list = [](const QList<int>& values) {
            QStringList out;
            for (const int v : values)
                out.append(QString::number(v));
            return out.join(u' ');
        };
        // Six lines across, five down, each 2 device pixels (1 logical).
        QVERIFY2(thicknesses(rows) == QList<int>(6, 2), qPrintable(u"lines across: "_s + list(thicknesses(rows))));
        QVERIFY2(thicknesses(columns) == QList<int>(5, 2), qPrintable(u"lines down: "_s + list(thicknesses(columns))));
    }
};

int main(int argc, char** argv)
{
    // The reporter's scale, whatever this computer's screen has.
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
    qputenv("QT_SCALE_FACTOR", "1.5");
    QGuiApplication app(argc, argv);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11); // as Win顺 draws
    MarkdownPreviewTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_markdownpreview.moc"
