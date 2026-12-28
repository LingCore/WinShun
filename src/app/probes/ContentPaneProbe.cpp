#include "ContentPaneProbe.h"
#include "AppCatalog.h"
#include "Clipboard.h"
#include "ContentPane.h"
#include "ContentIndexer.h"
#include "FilePreview.h"
#include "History.h"
#include "IndexService.h"
#include "Launcher.h"
#include "Placement.h"
#include "Preview.h"
#include "QuickLook.h"
#include "SystemCatalog.h"
#include "WindowFrame.h"
#include "platform/ClipboardWatcher.h"
#include "platform/ContentOpen.h"
#include "platform/PreviewHost.h"

#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfWriter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <miniz.h>
#include <windows.h>
#include <psapi.h>

#include <functional>

using namespace Qt::StringLiterals;
namespace ws::preview {
namespace {
SIZE_T privateKiB()
{
    PROCESS_MEMORY_COUNTERS_EX counters {};
    ::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters);
    return counters.PrivateUsage / 1024;
}
void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
QByteArray onePagePdf()
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    QPdfWriter writer(&buffer);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(144);
    QPainter painter(&writer);
    painter.setFont(QFont(u"Microsoft YaHei"_s, 14));
    painter.drawText(QRect(0, 0, writer.width(), 400), Qt::TextWordWrap, u"pdfneedle 设备验收单\n\n笔记本电脑 40 台，显示器 40 台，外观完好，通电正常。"_s);
    painter.end();
    return bytes;
}
template<typename Fn> bool until(Fn ready, int timeout = 15000)
{
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < timeout) wait(10);
    return ready();
}
QQuickItem* named(QQuickItem* root, const QString& name)
{
    if (!root) return nullptr;
    if (root->objectName() == name) return root;
    for (auto* item : root->childItems()) if (auto* found = named(item, name)) return found;
    return nullptr;
}
QByteArray spreadsheet()
{
    mz_zip_archive zip {};
    if (!mz_zip_writer_init_heap(&zip, 0, 0)) return {};
    const auto put = [&](const char* path, const QByteArray& bytes) {
        return mz_zip_writer_add_mem(&zip, path, bytes.constData(), static_cast<size_t>(bytes.size()), MZ_BEST_SPEED);
    };
    const bool ok = put("[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/></Types>")
        && put("_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>")
        && put("xl/workbook.xml", u"<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets><sheet name=\"北区\" sheetId=\"1\" r:id=\"rId1\"/><sheet name=\"South\" sheetId=\"2\" r:id=\"rId2\"/></sheets></workbook>"_s.toUtf8())
        && put("xl/_rels/workbook.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet2.xml\"/></Relationships>")
        && put("xl/worksheets/sheet1.xml", u"<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData><row r=\"7\"><c r=\"A7\" t=\"inlineStr\"><is><t>needle 华北销售</t></is></c><c r=\"D7\" t=\"inlineStr\"><is><t>region</t></is></c></row><row r=\"53\"><c r=\"C53\" t=\"inlineStr\"><is><t>预算说明</t></is></c></row><row r=\"90\"><c r=\"B90\" t=\"inlineStr\"><is><t>needle</t></is></c></row></sheetData></worksheet>"_s.toUtf8())
        && put("xl/worksheets/sheet2.xml", "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData><row r=\"5\"><c r=\"A5\" t=\"inlineStr\"><is><t>needle South</t></is></c></row></sheetData></worksheet>");
    void* bytes = nullptr;
    size_t size = 0;
    const bool finished = ok && mz_zip_writer_finalize_heap_archive(&zip, &bytes, &size);
    QByteArray result;
    if (finished) result = QByteArray(static_cast<const char*>(bytes), static_cast<qsizetype>(size));
    mz_free(bytes);
    mz_zip_writer_end(&zip);
    return result;
}
QByteArray richSpreadsheet()
{
    mz_zip_archive zip {};
    if (!mz_zip_writer_init_heap(&zip, 0, 0)) return {};
    const auto put = [&](const char* path, const QByteArray& bytes) {
        return mz_zip_writer_add_mem(&zip, path, bytes.constData(), static_cast<size_t>(bytes.size()), MZ_BEST_SPEED);
    };
    const bool ok = put("[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/></Types>")
        && put("_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>")
        && put("xl/workbook.xml", u"<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets><sheet name=\"华东订单\" sheetId=\"1\" r:id=\"rId1\"/><sheet name=\"华南订单\" sheetId=\"2\" r:id=\"rId2\"/></sheets></workbook>"_s.toUtf8())
        && put("xl/_rels/workbook.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet2.xml\"/><Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>")
        && put("xl/styles.xml", "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><cellXfs count=\"2\"><xf numFmtId=\"0\"/><xf numFmtId=\"14\"/></cellXfs></styleSheet>")
        // Row 1: single-cell title banner; Row 2: 8-col header (col D intentionally blank spacer); Rows 3..7: realistic orders with Excel date serials.
        && put("xl/worksheets/sheet1.xml", u"<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>"
            "<row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>2026年Q3 华东区销售订单明细表</t></is></c></row>"
            "<row r=\"2\"><c r=\"A2\" t=\"inlineStr\"><is><t>订单编号</t></is></c><c r=\"B2\" t=\"inlineStr\"><is><t>客户名称</t></is></c><c r=\"C2\" t=\"inlineStr\"><is><t>产品型号</t></is></c><c r=\"E2\" t=\"inlineStr\"><is><t>区域</t></is></c><c r=\"F2\" t=\"inlineStr\"><is><t>下单日期</t></is></c><c r=\"G2\" t=\"inlineStr\"><is><t>金额(元)</t></is></c><c r=\"H2\" t=\"inlineStr\"><is><t>负责人</t></is></c><c r=\"I2\" t=\"inlineStr\"><is><t>备注</t></is></c></row>"
            "<row r=\"3\"><c r=\"A3\" t=\"inlineStr\"><is><t>SO-260301</t></is></c><c r=\"B3\" t=\"inlineStr\"><is><t>星辰精密制造</t></is></c><c r=\"C3\" t=\"inlineStr\"><is><t>PLC-400 Pro</t></is></c><c r=\"E3\" t=\"inlineStr\"><is><t>上海</t></is></c><c r=\"F3\" s=\"1\"><v>46095</v></c><c r=\"G3\"><v>128500</v></c><c r=\"H3\" t=\"inlineStr\"><is><t>林工</t></is></c><c r=\"I3\" t=\"inlineStr\"><is><t>首批交付完成</t></is></c></row>"
            "<row r=\"4\"><c r=\"A4\" t=\"inlineStr\"><is><t>SO-260302</t></is></c><c r=\"B4\" t=\"inlineStr\"><is><t>宏远自动化</t></is></c><c r=\"C4\" t=\"inlineStr\"><is><t>HMI-10T</t></is></c><c r=\"E4\" t=\"inlineStr\"><is><t>苏州</t></is></c><c r=\"F4\" s=\"1\"><v>46096</v></c><c r=\"G4\"><v>64200</v></c><c r=\"H4\" t=\"inlineStr\"><is><t>周敏</t></is></c></row>"
            "<row r=\"5\"><c r=\"A5\" t=\"inlineStr\"><is><t>SO-260303</t></is></c><c r=\"B5\" t=\"inlineStr\"><is><t>明德光电</t></is></c><c r=\"C5\" t=\"inlineStr\"><is><t>IO-16DI</t></is></c><c r=\"E5\" t=\"inlineStr\"><is><t>杭州</t></is></c><c r=\"F5\" s=\"1\"><v>46098</v></c><c r=\"G5\"><v>43000</v></c><c r=\"H5\" t=\"inlineStr\"><is><t>陈涛</t></is></c><c r=\"I5\" t=\"inlineStr\"><is><t>星辰渠道转介绍，优先发货</t></is></c></row>"
            "<row r=\"6\"><c r=\"A6\" t=\"inlineStr\"><is><t>SO-260304</t></is></c><c r=\"B6\" t=\"inlineStr\"><is><t>星辰能源设备</t></is></c><c r=\"C6\" t=\"inlineStr\"><is><t>HMI-15W</t></is></c><c r=\"E6\" t=\"inlineStr\"><is><t>南京</t></is></c><c r=\"F6\" s=\"1\"><v>46100</v></c><c r=\"G6\"><v>95000</v></c><c r=\"H6\" t=\"inlineStr\"><is><t>林工</t></is></c><c r=\"I6\" t=\"inlineStr\"><is><t>含定制固件</t></is></c></row>"
            "</sheetData></worksheet>"_s.toUtf8())
        && put("xl/worksheets/sheet2.xml", u"<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>"
            "<row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>订单编号</t></is></c><c r=\"B1\" t=\"inlineStr\"><is><t>客户名称</t></is></c><c r=\"E1\" t=\"inlineStr\"><is><t>区域</t></is></c><c r=\"I1\" t=\"inlineStr\"><is><t>备注</t></is></c></row>"
            "<row r=\"2\"><c r=\"A2\" t=\"inlineStr\"><is><t>SO-260399</t></is></c><c r=\"B2\" t=\"inlineStr\"><is><t>星辰深圳分公司</t></is></c><c r=\"E2\" t=\"inlineStr\"><is><t>深圳</t></is></c><c r=\"I2\" t=\"inlineStr\"><is><t>华南大客户</t></is></c></row>"
            "</sheetData></worksheet>"_s.toUtf8());
    void* bytes = nullptr;
    size_t size = 0;
    const bool finished = ok && mz_zip_writer_finalize_heap_archive(&zip, &bytes, &size);
    QByteArray result;
    if (finished) result = QByteArray(static_cast<const char*>(bytes), static_cast<qsizetype>(size));
    mz_free(bytes);
    mz_zip_writer_end(&zip);
    return result;
}
}

// Reproduce the failed COM activation without modifying the user's Office associations.
struct SpreadsheetProbe {
    static void failed(FilePreview& look, const QString& path, long error)
    {
        look.m_noHandlerFor = path;
        look.m_failedHandler = FilePreview::PendingFailure {PreviewHost::Failure::Starting, error, 0, false,
            QUuid(u"{e260f96c-8ef4-4c24-a2b9-455f1d116531}"_s)};
        look.load({.path = path, .name = QFileInfo(path).fileName()});
    }
};

bool checkSpreadsheetPreview(QQmlEngine* engine, const QDir& output, int width)
{
    keepWindowsUnseen();
    QTemporaryDir temp;
    if (!temp.isValid()) return false;
    QFile file(temp.filePath(u"月度订单明细.xlsx"_s));
    const auto bytes = richSpreadsheet();
    if (bytes.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return false;
    file.close();
    // Exercise the downloaded-file path without starting an Office COM server
    // on every short-lived screenshot desktop. The panel test covers native Office.
    QFile zone(file.fileName() + u":Zone.Identifier"_s);
    if (!zone.open(QIODevice::WriteOnly) || zone.write("[ZoneTransfer]\r\nZoneId=3\r\n") <= 0) return false;
    zone.close();
    QuickLook quick(temp.filePath(u"quicklook.ini"_s));
    auto& look = *quick.preview();
    look.setBuiltInOnly(true);
    look.addImageProviders(engine);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"PreviewWindow"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"preview"_s, QVariant::fromValue(&look)}, {u"frame"_s, QVariant::fromValue(&frame)},
        {u"quickLook"_s, QVariant::fromValue(&quick)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    if (!window) return false;
    window->create();
    frame.setWindow(window);
    look.setWindowFactory([window] { return window; });
    look.setStandalone(QGuiApplication::primaryScreen());
    look.setUserSize(QSize(width > 0 ? width : 760, 420));
    const auto click = [window](QQuickItem* item, QPointF point, Qt::MouseButton button = Qt::LeftButton) {
        const QPointF at = item->mapToScene(point);
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), button, button, {});
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), button, {}, {});
        QCoreApplication::sendEvent(window, &press);
        QCoreApplication::sendEvent(window, &release);
    };
    look.show({.path = QDir::toNativeSeparators(file.fileName()), .name = QFileInfo(file).fileName()});
    if (!until([&] { return !look.reading(); })) return false;
    wait(150);
    auto* button = named(window->contentItem(), u"previewSpreadsheet"_s);
    const auto grid = [&] { return named(window->contentItem(), u"previewTable"_s); };
    if (!button || !button->isVisible() || grid() || look.tableModel() || look.kind() != FilePreview::Text) {
        qWarning("Expected the spreadsheet switch beside the original preview");
        return false;
    }
    window->grabWindow();
    const auto before = privateKiB();
    QElapsedTimer timer;
    timer.start();
    click(button, button->boundingRect().center());
    if (!until([&] { return grid() && !look.reading(); })) return false;
    window->grabWindow(); // a cloaked desktop need not have laid out the delegates yet
    qInfo() << "Spreadsheet ready in ms" << timer.elapsed();
    wait(100);
    auto* list = named(grid(), u"contentTextTableList"_s);
    if (!list) return false;
    const int gutter = grid()->property("gutterWidth").toInt();
    const int row = grid()->property("rowHeight").toInt();
    click(list, {gutter + 16., row * 2.5});
    wait(80);
    // The exact selection used by both Alt+P and Space, without touching the user's clipboard.
    const auto copyKey = [&] {
        return spacepreview::Keys().key('C', true, {.files = true, .ctrl = true,
            .showing = quick.isShowing(), .textPicked = quick.hasTextPicked()}, 1000);
    };
    const bool picked = look.selectedText() == u"SO-260301" && copyKey().act == spacepreview::Act::Copy;
    const auto* name = named(window->contentItem(), u"previewName"_s);
    const bool headerFits = name && name->width() >= 48;
    const bool saved = window->grabWindow().save(output.filePath(u"spreadsheet.png"_s));
    qInfo() << "Preview process private KiB before and after showing the sheet" << before << privateKiB();
    click(list, {gutter + 16., row * 2.5}, Qt::RightButton);
    wait(100);
    QPointer<QQuickWindow> menu;
    for (auto* candidate : QGuiApplication::topLevelWindows()) {
        if (candidate->isVisible() && candidate->property("key").toString() == u"tableCell")
            menu = qobject_cast<QQuickWindow*>(candidate);
    }
    const bool actions = menu && menu->grabWindow().save(output.filePath(u"spreadsheet-menu.png"_s));
    auto* second = named(window->contentItem(), u"previewSheet1"_s);
    if (!second || !second->isVisible()) return false;
    click(second, second->boundingRect().center());
    wait(80);
    const bool switched = (!menu || !menu->isVisible()) && !copyKey().take && look.tableModel()->activeSheet() == 1;
    click(list, {gutter + 16., row * 1.5});
    const bool scoped = look.selectedText() == u"SO-260399" && !look.tableModel()->formatColumnValues(0).contains(u"SO-260301");
    click(button, button->boundingRect().center());
    const bool restored = until([&] { return !look.reading() && !grid(); }) && !look.hasSelection()
        && !look.tableModel() && look.kind() == FilePreview::Text && zone.exists();
    qInfo() << "Cell, menu, sheet change, column scope, original preview:" << picked << actions << switched << scoped << restored;
    if (!picked || !headerFits || !saved || !actions || !switched || !scoped || !restored) return false;

    if (width == window->minimumWidth())
        look.setUserSize(window->minimumSize());
    for (const auto& suffix : {u".xlsm"_s, u".et"_s}) {
        const QString path = QDir::toNativeSeparators(temp.filePath(u"月度订单明细"_s + suffix));
        QFile book(path);
        if (!book.open(QIODevice::WriteOnly) || book.write(bytes) != bytes.size()) return false;
        book.close();
        SpreadsheetProbe::failed(look, path, E_ACCESSDENIED);
        if (!until([&] { return !look.reading(); }) || grid() || look.kind() != FilePreview::Text) return false;
        const auto initial = privateKiB();
        timer.restart();
        SpreadsheetProbe::failed(look, path, REGDB_E_CLASSNOTREG);
        if (!until([&] { return !look.reading(); }) || !grid() || !look.tableModel()
            || look.sheetNames().size() != 2 || look.tableModel()->cellTextAt(2, 0) != u"SO-260301"
            || look.plain() != FilePreview::Formatted) {
            qWarning() << "Missing WPS preview must show the workbook automatically" << suffix << look.kind();
            return false;
        }
        window->grabWindow();
        qInfo() << "WPS fallback" << suffix << "ms" << timer.elapsed() << "private KiB" << initial << privateKiB();
        if (!window->grabWindow().save(output.filePath(u"fallback"_s + suffix + u".png"_s))) return false;
        click(button, button->boundingRect().center());
        if (!until([&] { return !look.reading(); }) || grid() || look.tableModel() || look.kind() != FilePreview::Text
            || look.plain() != FilePreview::HandlerFailed || !look.plainNote().contains(u"0x80040154"_s)) return false;
        auto* retry = named(window->contentItem(), u"previewShowFormatted"_s);
        if (!retry || !retry->isVisible()) return false;
        // Mark just this test file before retry so no real Office server starts.
        QFile mark(path + u":Zone.Identifier"_s);
        if (!mark.open(QIODevice::WriteOnly) || mark.write("[ZoneTransfer]\r\nZoneId=3\r\n") <= 0) return false;
        mark.close();
        click(retry, retry->boundingRect().center());
        if (!until([&] { return !look.reading(); }) || grid() || look.plain() == FilePreview::HandlerFailed || !mark.exists())
            return false;
    }
    // An HTML table exported as .xls must not turn into the raw markup.
    QFile report(temp.filePath(u"订单清单.xls"_s));
    if (!report.open(QIODevice::WriteOnly) || report.write("<table><tr><td>Order</td><td>SO-260301</td></tr></table>") <= 0)
        return false;
    report.close();
    SpreadsheetProbe::failed(look, QDir::toNativeSeparators(report.fileName()), REGDB_E_CLASSNOTREG);
    if (!until([&] { return !look.reading(); }) || !look.tableModel() || look.tableModel()->cellTextAt(0, 1) != u"SO-260301") {
        qWarning() << "Expected cells for an HTML export" << look.kind();
        return false;
    }
    // A plain text export with the same suffix has no grid.
    if (!report.open(QIODevice::WriteOnly) || report.write("Order SO-260301") <= 0) return false;
    report.close();
    SpreadsheetProbe::failed(look, QDir::toNativeSeparators(report.fileName()), REGDB_E_CLASSNOTREG);
    const bool keptText = until([&] { return !look.reading(); }) && !grid() && !look.tableMode()
        && look.allText().contains(u"SO-260301"_s);
    look.close();
    return keptText;
}

bool checkContentPane(QQmlEngine* qml, const QDir& output)
{
    keepWindowsUnseen();
    QTemporaryDir temp;
    IndexService index(temp.filePath(u"index"_s), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temp.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(true, {u"txt"_s}, ContentSizeLimits{}, false, true);
    launcher.contentPane()->filePreview()->addImageProviders(qml);
    // The launcher's own preview, beside the box (no window here: made by the app).
    FilePreview side;
    side.setBuiltInOnly(true); // never QuickLook or Seer, should one run here
    launcher.setPreview(&side);
    ClipStore store(temp.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temp.filePath(u"placement.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    window->setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    window->setProperty("_q_showWithoutActivating", true);
    const int offscreen = static_cast<int>(24000 / window->devicePixelRatio());
    window->setPosition(offscreen, offscreen);
    window->show();
    keepRendering(window);
    launcher.setPanel(true);
    pump(1000); // it gives itself a size as it opens
    window->resize(1300, 820);
    window->contentItem()->setSize(QSizeF(window->size()));
    auto* pane = launcher.contentPane();
    pane->loadPreferences(temp.filePath(u"pane.ini"_s));
    QString copied;
    pane->setCopier([&copied](const QString& text) { copied = text; });
    const auto files = index.index();
    const EntryId root = files->addRoot(QDir::toNativeSeparators(temp.path()).toUtf8().toStdString());
    const auto write = [&](const QString& name, const QByteArray& bytes) {
        QFile file(temp.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return QString();
        file.close();
        const auto lock = files->writeLock();
        files->add(root, name.toUtf8().toStdString(), 0);
        return QDir::toNativeSeparators(file.fileName());
    };
    const QString text = write(u"季度经营分析.txt"_s,
        u"2026 年第三季度经营分析\nneedle 华东 region：收入增长 18%\n对照：NEEDLE regional\nneedle needle 重点项目\n后续安排与说明\n"_s.toUtf8());
    const QString sheet = write(u"区域销售.xlsx"_s, spreadsheet());
    const QString other = write(u"另一个文件.txt"_s, "needle other\n");
    bool passed = true;
    QJsonObject results;
    const auto check = [&](const QString& key, bool value) {
        results.insert(key, value);
        passed = passed && value;
        if (!value) qWarning().noquote() << "content pane failed:" << key;
    };
    if (QCoreApplication::arguments().contains(u"--content-memory"_s)) {
        ContentPane details(&index);
        details.loadPreferences(temp.filePath(u"memory-pane.ini"_s));
        const QByteArray line("needle order details 2026-12-28 10:00:00 region 12345678901\n");
        const QString path = write(u"订单明细.txt"_s, line.repeated(200000));
        details.setOpened(true);
        details.setTab(2);
        details.setActive(true);
        details.update({}, u"needle"_s, path, {}, {}, {path, path, {}, {}, false, {}, false}, 1, 1, true, false, {}, 0);
        const auto loaded = [&] { return !details.busy() && details.textLines()->rowCount() >= 200000; };
        const auto empty = [&] { return !details.textLines()->rowCount() && !details.hits()->rowCount(); };
        check(u"loaded"_s, until(loaded));
        wait(300);
        results.insert(u"shown_mib"_s, privateKiB() / 1024.0);
        details.setOpened(false);
        check(u"collapsed"_s, empty());
        wait(500);
        results.insert(u"collapsed_mib"_s, privateKiB() / 1024.0);
        details.setOpened(true);
        check(u"reopened"_s, until(loaded));
        details.setTab(0);
        check(u"left_details"_s, empty());
        details.setTab(2);
        check(u"returned"_s, until(loaded));
        details.setActive(false);
        check(u"inactive"_s, empty());
        window->hide();
        QFile log(output.filePath(u"content-memory.json"_s));
        return log.open(QIODevice::WriteOnly) && log.write(QJsonDocument(results).toJson()) > 0 && passed;
    }
    const auto snap = [&](const QString& name) {
        window->contentItem()->setSize(QSizeF(window->size()));
        window->requestUpdate();
        wait(120);
        QImage image = window->grabWindow();
        return !image.isNull() && image.save(output.filePath(name + u".png"_s));
    };
    const auto choose = [&](const QString& path) {
        auto* list = named(window->contentItem(), u"panelResultList"_s);
        if (!list) return false;
        list->setProperty("currentIndex", launcher.results()->indexOf(path));
        return until([&] { return !pane->busy() && pane->path() == path && pane->hits()->rowCount() > 0; });
    };
    {
        const QString first = write(u"preview-alpha.txt"_s, "First file\nA second line\n");
        const QString second = write(u"preview-beta.txt"_s, "Second file\n");
        launcher.setScope(Launcher::Files);
        launcher.setQuery(u"preview"_s);
        if (!until([&] { return !launcher.searching() && launcher.results()->indexOf(first) >= 0
                && launcher.results()->indexOf(second) >= 0; }, 4000))
            return false;
        auto* list = named(window->contentItem(), u"panelResultList"_s);
        auto* input = named(window->contentItem(), u"panelSearchField"_s);
        if (!list || !input)
            return false;
        const int firstRow = launcher.results()->indexOf(first);
        const int secondRow = launcher.results()->indexOf(second);
        const bool doubleClick = launcher.doubleClickToOpen();
        const bool clickPreviews = launcher.clickPreviews();
        launcher.setDoubleClickToOpen(true);
        launcher.setClickPreviews(true);
        const auto click = [window](QQuickItem* item, const QPointF& point) {
            const QPointF at = item->mapToScene(point);
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &press);
            QCoreApplication::sendEvent(window, &release);
        };
        list->setProperty("currentIndex", firstRow);
        if (!until([&] { return list->property("currentItem").value<QQuickItem*>(); }, 2000))
            return false;
        auto* row = list->property("currentItem").value<QQuickItem*>();
        click(row, {32, row->height() / 2});
        auto* preview = pane->filePreview();
        check(u"uses_the_inline_preview_without_a_popup"_s, until([&] {
            return launcher.panelPreviewOpen() && preview->path() == first && preview->kind() == FilePreview::Text && !side.isOpen();
        }, 4000));
        auto* view = named(window->contentItem(), u"contentPaneView"_s);
        auto* tabs = named(window->contentItem(), u"contentPaneTabs"_s);
        check(u"right_column_next_to_results"_s, view && view->isVisible() && tabs && !tabs->isVisible()
            && list->mapRectToScene(list->boundingRect()).right() <= view->mapRectToScene(view->boundingRect()).left());
        check(u"panel_preview_screenshot"_s, snap(u"panel-file-preview"_s));
        list->setProperty("currentIndex", secondRow);
        check(u"follows_the_selected_file"_s, until([&] { return preview->path() == second && preview->kind() == FilePreview::Text; }, 4000));
        input->forceActiveFocus();
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, {});
        QCoreApplication::sendEvent(window, &escape);
        check(u"escape_returns_to_the_results"_s, !launcher.panelPreviewOpen() && window->isVisible()
            && launcher.query() == u"preview" && list->property("currentIndex").toInt() == secondRow);

        launcher.previewRow(secondRow);
        window->resize(660, 760);
        check(u"compact_preview_keeps_the_selected_file"_s, until([&] {
            auto* compact = named(window->contentItem(), u"contentPaneView"_s);
            return compact && compact->isVisible() && compact->property("compact").toBool() && preview->path() == second;
        }, 4000));
        auto* close = named(window->contentItem(), u"contentPaneClose"_s);
        if (close && close->isVisible())
            click(close, close->boundingRect().center());
        check(u"close_button_restores_the_list"_s, !launcher.panelPreviewOpen() && window->isVisible()
            && list->property("currentIndex").toInt() == secondRow);
        launcher.previewRow(secondRow);
        launcher.setPanel(false);
        check(u"collapsing_hands_preview_back_to_the_search_box"_s, !launcher.panelPreviewOpen()
            && until([&] { return side.isShowing(second); }, 4000));
        launcher.setPanel(true);
        window->resize(1300, 820);
        check(u"expanding_hands_preview_to_the_panel"_s, until([&] {
            return launcher.panelPreviewOpen() && preview->isShowing(second) && !side.isOpen();
        }, 4000));
        launcher.setScope(Launcher::All);
        check(u"switching_scope_closes_the_preview"_s, !launcher.panelPreviewOpen() && !side.isOpen());
        launcher.closePanelPreview();
        launcher.setDoubleClickToOpen(doubleClick);
        launcher.setClickPreviews(clickPreviews);
    }
    launcher.setScope(Launcher::Content);
    launcher.setQuery(u"needle"_s);
    check(u"real_search"_s, until([&] { return !launcher.searching() && launcher.results()->count() == 3; }));
    check(u"selected_text_load"_s, choose(text));
    const auto termCount = [&] { return pane->terms().isEmpty() ? qint64(-1) : pane->terms()[0].toMap().value(u"count"_s).toLongLong(); };
    check(u"all_occurrences"_s, termCount() == 4);
    auto* paneItem = named(window->contentItem(), u"contentPaneView"_s);
    check(u"pane_geometry"_s, paneItem && paneItem->isVisible() && paneItem->width() >= 320);
    check(u"hits_screenshot"_s, snap(u"hits"_s));
    // 内容's table: the path column holds the path (the matching line used to take its place, and files of one
    // name could not be told apart), the line has a column of its own with its place in the file, and a double
    // click on a column's separator fits the column to what it shows.
    {
        auto* list = named(window->contentItem(), u"panelResultList"_s);
        auto* current = list ? list->property("currentItem").value<QQuickItem*>() : nullptr;
        const QModelIndex hit = launcher.results()->index(launcher.results()->indexOf(text));
        const QString folder = launcher.results()->data(hit, ResultModel::FolderRole).toString();
        const QString place = launcher.results()->data(hit, ResultModel::LocationRole).toString();
        auto* pathText = current ? named(current, u"panelPathText"_s) : nullptr;
        auto* lineText = current ? named(current, u"panelMatchText"_s) : nullptr;
        auto* placeText = current ? named(current, u"panelMatchPlace"_s) : nullptr;
        check(u"path_column_is_the_folder"_s, !folder.isEmpty() && pathText && pathText->property("text").toString() == folder);
        check(u"match_column_has_the_line"_s, lineText && lineText->isVisible()
            && lineText->property("text").toString().contains(u"needle", Qt::CaseInsensitive));
        check(u"match_column_has_the_place"_s, !place.isEmpty() && placeText && placeText->isVisible()
            && placeText->property("text").toString() == place);
        // The place ("第 2 行") was in the 大小 column too: now only the matching line's column has it.
        const std::function<int(QQuickItem*)> showing = [&](QQuickItem* item) {
            int count = item->property("text").toString() == place ? 1 : 0;
            for (auto* child : item->childItems())
                count += showing(child);
            return count;
        };
        check(u"size_column_does_not_repeat_the_place"_s, current && showing(current) == 1);
        const auto widthOf = [&](const QString& id) {
            for (const QVariant& column : launcher.panelColumns()->visibleColumns()) {
                if (column.toMap().value(u"id"_s).toString() == id)
                    return column.toMap().value(u"width"_s).toInt();
            }
            return -1;
        };
        const auto clickAt = [&](const QString& name, bool twice) {
            auto* item = named(window->contentItem(), name);
            if (!item || !list) return false;
            // Past the list's end a separator lies under the pane, whose buttons would take the click (its layout's
            // did, now and then: the path column is as wide as this run's temporary folder is long).
            const qreal past = item->mapToItem(list, QPointF(item->width(), 0)).x() - list->width();
            if (past > 0) {
                list->setProperty("contentX", list->property("contentX").toReal() + past);
                wait(30);
            }
            const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
            const auto send = [&](QEvent::Type type, Qt::MouseButtons held) {
                QMouseEvent event(type, at, window->mapToGlobal(at), Qt::LeftButton, held, {});
                QCoreApplication::sendEvent(window, &event);
            };
            send(QEvent::MouseButtonPress, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, {});
            if (twice) { // as Qt gives the second press of a double click: the press, then the double click
                send(QEvent::MouseButtonPress, Qt::LeftButton);
                send(QEvent::MouseButtonDblClick, Qt::LeftButton);
                send(QEvent::MouseButtonRelease, {});
            }
            wait(80);
            list->setProperty("contentX", 0);
            return pane->layout() == u"right";
        };
        const auto allPathsWhole = [&] {
            auto* rows = list ? list->property("contentItem").value<QQuickItem*>() : nullptr;
            int seen = 0;
            for (auto* row : rows ? rows->childItems() : QList<QQuickItem*>()) {
                auto* shown = named(row, u"panelPathText"_s);
                if (!shown || !shown->isVisible()) continue;
                ++seen;
                if (shown->property("truncated").toBool()) return false;
            }
            return seen > 0;
        };
        const int sortBefore = launcher.panelSortKey();
        check(u"match_header_is_there"_s, named(window->contentItem(), u"columnHeader-match"_s) != nullptr);
        check(u"match_header_click_sorts_nothing"_s, clickAt(u"columnHeader-match"_s, false) && launcher.panelSortKey() == sortBefore);
        launcher.panelColumns()->resize(u"path"_s, 120); // narrow: a folder of this temporary place never fits
        wait(80);
        const int pathBefore = widthOf(u"path"_s);
        check(u"path_is_cut_before_fitting"_s, !allPathsWhole());
        check(u"one_click_on_the_separator_keeps_the_width"_s, clickAt(u"columnResize-path"_s, false) && widthOf(u"path"_s) == pathBefore);
        check(u"double_click_fits_the_path_column"_s, clickAt(u"columnResize-path"_s, true) && widthOf(u"path"_s) > pathBefore
            && allPathsWhole());
        check(u"fitted_column_stays_in_sight"_s, list && widthOf(u"path"_s) <= list->width());
        check(u"fitted_screenshot"_s, snap(u"hits-fitted"_s));
        const int fitted = widthOf(u"path"_s);
        check(u"double_click_again_changes_nothing"_s, clickAt(u"columnResize-path"_s, true) && widthOf(u"path"_s) == fitted);
        check(u"name_fits_by_double_click"_s, clickAt(u"columnResize-name"_s, true)
            && widthOf(u"name"_s) >= 120 && list && widthOf(u"name"_s) <= list->width());
        launcher.panelColumns()->resize(u"path"_s, 288);
        launcher.panelColumns()->resize(u"name"_s, 280);
        wait(80);
    }
    pane->setFilter(u"region"_s, false, true, false);
    check(u"whole_word_refinement"_s, until([&] { return !pane->busy() && pane->hits()->rowCount() == 3; }));
    check(u"refinement_chip_count"_s, pane->terms().size() == 2 && pane->terms()[1].toMap().value(u"count"_s).toInt() == 1);
    pane->toggleTerm(1);
    check(u"refinement_chip_toggle"_s, until([&] { return !pane->busy() && pane->hits()->rowCount() == 5; }));
    pane->setFilter(u"["_s, false, false, true);
    check(u"invalid_regex_feedback"_s, until([&] { return !pane->busy() && pane->hits()->rowCount() == 0 && !pane->message().isEmpty(); }));
    pane->setFilter({}, false, false, false);
    check(u"refinement_restored"_s, until([&] { return !pane->busy() && termCount() == 4; }));
    int positions = 0;
    QObject::connect(pane, &ContentPane::positionRequested, pane, [&](int, int) { ++positions; });
    pane->nextMatch(1);
    check(u"next_match"_s, positions > 0);
    const auto key = [&](int key, Qt::KeyboardModifiers modifiers) {
        QKeyEvent event(QEvent::KeyPress, key, modifiers);
        QCoreApplication::sendEvent(window, &event);
    };
    key(Qt::Key_3, Qt::ControlModifier | Qt::ShiftModifier);
    check(u"tab_shortcut"_s, until([&] { return pane->tab() == 2; }));
    check(u"spreadsheet_load"_s, choose(sheet));
    check(u"real_sheets"_s, pane->sheets().size() == 2 && termCount() == 3);
    check(u"spreadsheet_default_nowrap"_s, pane->tabular() && !pane->wordWrap());
    pane->setTab(1);
    check(u"sheet_chips_visible_in_hits"_s, until([&] {
        auto* row = named(window->contentItem(), u"contentSheetRow"_s);
        return row && row->isVisible();
    }));
    pane->setSheet(0);
    check(u"sheet_filter_in_hits"_s, until([&] { return !pane->busy() && pane->hits()->rowCount() > 0 && pane->hits()->rowCount() <= 3; }));
    pane->setTab(2);
    check(u"sheet_filter"_s, until([&] { return !pane->busy() && pane->textLines()->rowCount() == 3; }));
    const auto first = pane->textLines()->index(0, 0);
    check(u"real_row_number"_s, pane->textLines()->data(first, ContentLines::Location).toString().contains(u"7"));
    check(u"separated_cells"_s, pane->textLines()->data(first, ContentLines::Value).toString().contains(u'\t'));
    check(u"text_screenshot"_s, snap(u"text-sheets"_s));
    // Phase 1: flexible width (>1200 allowed), narrow compact list, bottom split, focus preview & zoom.
    pane->setTab(1);
    pane->setSheet(-1);
    check(u"sheet_reset_all"_s, until([&] { return !pane->busy() && pane->hits()->rowCount() >= 3; }));
    pane->setPreferredWidth(920);
    check(u"narrow_list_activates"_s, until([&] {
        auto* narrowHeader = named(window->contentItem(), u"narrowListHeader"_s);
        auto* list = named(window->contentItem(), u"panelResultList"_s);
        return narrowHeader && narrowHeader->isVisible() && list && list->width() >= 180 && list->width() < 280;
    }));
    if (auto* list = named(window->contentItem(), u"panelResultList"_s)) // 2026-12-19: failed while the screen was locked or off
        qInfo() << "narrow list:" << list->width() << "wide in a window of" << window->size() << "at" << window->devicePixelRatio()
                << "scope" << launcher.scope() << "pane open" << pane->opened() << "focused" << pane->focused() << pane->layout()
                << "preview open" << launcher.panelPreviewOpen();
    check(u"narrow_list_screenshot"_s, snap(u"narrow-list"_s));
    pane->setLayout(u"bottom"_s);
    pane->setPreferredHeight(360);
    check(u"bottom_split_geometry"_s, until([&] {
        auto* detail = named(window->contentItem(), u"contentPaneView"_s);
        auto* list = named(window->contentItem(), u"panelResultList"_s);
        return detail && list && detail->isVisible()
            && detail->mapToScene(QPointF(0, 0)).y() > list->mapToScene(QPointF(0, 0)).y()
            && detail->width() >= 1000;
    }));
    check(u"bottom_split_screenshot"_s, snap(u"bottom-split"_s));
    pane->setFocused(true);
    check(u"focus_mode_geometry"_s, until([&] {
        auto* detail = named(window->contentItem(), u"contentPaneView"_s);
        auto* nav = named(window->contentItem(), u"contentPaneFileNav"_s);
        return detail && detail->width() == window->width() && nav && nav->isVisible();
    }));
    check(u"focus_mode_screenshot"_s, snap(u"focus-mode"_s));
    key(Qt::Key_Escape, Qt::NoModifier);
    check(u"escape_exits_focus_mode"_s, until([&] { return !pane->focused(); }));
    pane->setLayout(u"right"_s);
    pane->adjustFontScale(-2);
    check(u"zoom_scales_down"_s, pane->fontScale() == 80);
    pane->adjustFontScale(0);
    check(u"zoom_resets"_s, pane->fontScale() == 100);
    pane->setPreferredWidth(1600);
    check(u"wide_width_not_capped_at_1200"_s, pane->preferredWidth() == 1600);
    pane->setPreferredWidth(420);
    pane->setTab(2);
    check(u"back_to_text_tab"_s, until([&] { return !pane->busy(); }));
    auto* resultList = named(window->contentItem(), u"panelResultList"_s);
    for (int i = 0; i < 25; ++i) if (resultList) resultList->setProperty("currentIndex", launcher.results()->indexOf(i % 2 ? text : sheet));
    if (resultList) resultList->setProperty("currentIndex", launcher.results()->indexOf(other));
    check(u"rapid_selection_latest_wins"_s, until([&] { return !pane->busy() && pane->path() == other && termCount() == 1; }));
    QFile changed(other);
    check(u"modify_fixture"_s, changed.open(QIODevice::WriteOnly));
    changed.write("needle needle changed\n"); changed.close();
    pane->refresh();
    check(u"version_invalidation"_s, until([&] { return !pane->busy() && termCount() == 2; }));
    pane->nextMatch(1);
    const QString beforeClose = pane->matchStatus();
    pane->setOpened(false);
    check(u"closed_has_no_detail_work"_s, !pane->busy() && !pane->hits()->rowCount() && !pane->textLines()->rowCount());
    // The table alone, wide and at the narrowest the window goes: nothing cut that need not be, nothing over anything.
    window->resize(1300, 820);
    check(u"table_screenshot"_s, snap(u"table"_s));
    window->resize(640, 520);
    check(u"table_narrow_screenshot"_s, snap(u"table-narrow"_s));
    window->resize(1300, 820);
    pane->setPreferredWidth(480);
    ContentPane restored(&index);
    restored.loadPreferences(temp.filePath(u"pane.ini"_s));
    check(u"preferences_persist"_s, !restored.opened() && restored.preferredWidth() == 480 && restored.tab() == 2);
    pane->setOpened(true);
    check(u"reopened_same_match"_s, until([&] { return !pane->busy() && pane->matchStatus() == beforeClose; }));
    window->resize(640, 520);
    check(u"narrow_geometry"_s, until([&] {
        auto* detail = named(window->contentItem(), u"contentPaneView"_s);
        return detail && detail->width() == window->width();
    }));
    check(u"narrow_screenshot"_s, snap(u"narrow"_s));
    window->resize(1300, 820);
    pane->setTab(0);
    check(u"summary_screenshot"_s, snap(u"summary"_s));
    pane->setTab(4);
    check(u"report_choices_loaded"_s, until([&] { return named(window->contentItem(), u"contentReportScope"_s) != nullptr; }));
    for (const QString& name : {u"contentReportScope"_s, u"contentReportFormat"_s}) {
        auto* choice = named(window->contentItem(), name);
        check(name + u"_themed"_s, choice && choice->property("flat").toBool());
        if (!choice) continue;
        auto* content = choice->property("contentItem").value<QQuickItem*>();
        auto* inner = content ? content->property("background").value<QQuickItem*>() : nullptr;
        check(name + u"_single_surface"_s, !inner || !inner->isVisible());
        auto* popup = choice->property("popup").value<QObject*>();
        check(name + u"_opens"_s, popup && QMetaObject::invokeMethod(popup, "open"));
        wait(120);
        check(name + u"_screenshot"_s, snap(name));
        if (popup) QMetaObject::invokeMethod(popup, "close");
    }
    pane->prepareReport(false, false, true, true, true);
    check(u"current_report"_s, until([&] { return !pane->reporting() && pane->reportReady(); }));
    auto report = pane->reportSnapshot();
    check(u"report_has_every_match"_s, report && report->tables.size() >= 2 && report->tables[1].rows.size() == 9);
    if (report) {
        for (int i = 0; i < 4; ++i) {
            const QStringList extensions {u"txt"_s, u"csv"_s, u"html"_s, u"xlsx"_s};
            QFile file(output.filePath(u"report."_s + extensions[i]));
            const QByteArray bytes = contentreport::render(*report, static_cast<contentreport::Format>(i));
            check(u"export_%1"_s.arg(i), file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && bytes.size() > 50);
        }
    }
    check(u"report_screenshot"_s, snap(u"report"_s));
    pane->setReportOptions(1, true, false, false);
    check(u"options_invalidate_snapshot"_s, !pane->reportReady());
    launcher.results()->setSelection({sheet});
    pane->prepareReport(true, false, true, true, false);
    check(u"selected_report_ready"_s, until([&] { return !pane->reporting() && pane->reportReady(); }));
    report = pane->reportSnapshot();
    check(u"selected_report_scope"_s, report && report->tables.front().rows.size() == 1
        && report->tables.front().rows.front()[1] == sheet);
    launcher.clearSelection();
    for (int i = 0; i < 305; ++i) write(u"more-%1.txt"_s.arg(i), "needle more\n");
    pane->prepareReport(false, true, true, true, false);
    check(u"full_report_beyond_page_limit"_s, until([&] { return !pane->reporting() && pane->reportReady(); }, 30000));
    report = pane->reportSnapshot();
    check(u"full_report_file_count"_s, report && !report->tables.empty() && report->tables[0].rows.size() == 308);
    write(u"bad.xlsx"_s, QByteArray("PK\x03\x04", 4) + QByteArray(64, '\0'));
    write(u"over-limit.txt"_s, QByteArray((16 << 20) + 1, 'x'));
    pane->prepareReport(false, true, true, true, false);
    check(u"skipped_report_ready"_s, until([&] { return !pane->reporting() && pane->reportReady(); }, 30000));
    report = pane->reportSnapshot();
    bool badListed = false, largeListed = false;
    if (report) for (const auto& row : report->tables.front().rows) {
        badListed = badListed || row[1].endsWith(u"bad.xlsx");
        largeListed = largeListed || row[1].endsWith(u"over-limit.txt");
    }
    check(u"skips_and_failures_in_report"_s, badListed && largeListed);
    results.insert(u"bad_document_listed"_s, badListed);
    results.insert(u"oversize_listed"_s, largeListed);
    pane->prepareReport(false, true, true, true, true);
    pane->cancelReport();
    wait(100);
    check(u"cancel_does_not_publish_partial_report"_s, !pane->reporting() && !pane->reportReady());
    pane->setTab(3);
    if (resultList) resultList->setProperty("currentIndex", launcher.results()->indexOf(sheet));
    FilePreview* tabPreview = pane->filePreview();
    // A document: its handler, or the extracted text / file details when unavailable.
    const bool previewSettled = until([&] {
        return tabPreview->path() == sheet
            && ((tabPreview->kind() == FilePreview::Handler && pane->previewRect().has_value())
                || tabPreview->kind() == FilePreview::Facts || tabPreview->kind() == FilePreview::Text);
    }, 15000);
    check(u"real_handler_or_explicit_fallback"_s, previewSettled);
    results.insert(u"real_xlsx_preview_visible"_s, pane->previewRect().has_value());
    if (const auto bounds = pane->previewRect()) {
        // The page's width, less the area's margins (8 each side, PreviewBody.qml).
        check(u"preview_viewport_width"_s, std::abs(bounds->width() - qRound((pane->preferredWidth() - 16) * window->devicePixelRatio())) < 4);
        pane->setTab(2);
        check(u"preview_hidden_on_tab_change"_s, until([&] { return !pane->previewRect(); }));
        pane->setTab(3);
    }
    check(u"preview_tab_screenshot"_s, snap(u"preview"_s));
    results.insert(u"xlsx_handler_installed"_s, PreviewHost::handlerFor(sheet).has_value());
    auto* switchView = named(window->contentItem(), u"previewSpreadsheet"_s);
    check(u"spreadsheet_available_in_panel"_s, switchView && until([&] { return switchView->isVisible() && !tabPreview->reading(); }));
    if (switchView && switchView->isVisible()) {
        QMetaObject::invokeMethod(switchView, "clicked");
        check(u"spreadsheet_replaces_native_popup"_s, until([&] {
            return tabPreview->kind() == FilePreview::Table && !pane->previewRect() && tabPreview->tableModel();
        }));
        if (auto* table = tabPreview->tableModel()) {
            table->setSelection(0, 3); // D7, with B7 and C7 empty
            check(u"spreadsheet_sparse_cell"_s, tabPreview->selectedText() == u"region");
            check(u"spreadsheet_panel_screenshot"_s, snap(u"preview-cells"_s));
            table->setSelection(0, 1);
            check(u"empty_cell_clears_copy"_s, !tabPreview->hasSelection());
        }
    }

    // GitHub #224: the 预览 tab shows what the launcher's own preview does: a
    // Markdown file (no handler for it here, as on most PCs) as its text.
    launcher.setContentOptions(true, {u"txt"_s, u"md"_s}, ContentSizeLimits{}, false, true);
    const QString markdown = write(u"说明.md"_s, QStringList {u"# 标题"_s, {}, u"mdneedle 第一段"_s, {}, u"- 一"_s, u"- 二"_s, {}}
        .join(QChar::LineFeed).toUtf8());
    launcher.setQuery(u"mdneedle"_s);
    check(u"markdown_found"_s, until([&] { return !launcher.searching() && launcher.results()->indexOf(markdown) >= 0; }));
    if (resultList) resultList->setProperty("currentIndex", launcher.results()->indexOf(markdown));
    check(u"markdown_selected"_s, until([&] { return pane->path() == markdown && !pane->busy(); })); // 预览: no matches read
    check(u"markdown_preview_as_text"_s, until([&] {
        return tabPreview->path() == markdown && tabPreview->kind() == FilePreview::Text && tabPreview->lineCount() == 6;
    }));
    check(u"markdown_preview_summary"_s, tabPreview->summary().contains(u"UTF-8"_s));
    check(u"changing_file_clears_preview_cells"_s, !tabPreview->tableModel() && !tabPreview->hasSelection() && !tabPreview->spreadsheet());
    auto* previewBody = named(window->contentItem(), u"contentPreviewBody"_s);
    auto* previewLines = named(window->contentItem(), u"previewTextLines"_s);
    check(u"markdown_preview_drawn"_s, previewBody && previewBody->isVisible() && previewLines && previewLines->isVisible()
        && previewLines->property("count").toInt() == 6 && previewLines->width() > 200);
    check(u"markdown_preview_screenshot"_s, snap(u"preview-markdown"_s));
    // A PDF that was downloaded: no handler gets it, its pages are drawn in the tab (GitHub #813).
    const QString pdf = write(u"pdfneedle.pdf"_s, onePagePdf());
    if (QFile mark(pdf + u":Zone.Identifier"_s); mark.open(QIODevice::WriteOnly))
        mark.write("[ZoneTransfer]\r\nZoneId=3\r\n");
    launcher.setContentOptions(true, {u"txt"_s, u"md"_s, u"pdf"_s}, ContentSizeLimits{}, false, true);
    launcher.setQuery(u"pdfneedle"_s);
    check(u"pdf_found"_s, until([&] { return !launcher.searching() && launcher.results()->indexOf(pdf) >= 0; }));
    if (resultList) resultList->setProperty("currentIndex", launcher.results()->indexOf(pdf));
    check(u"pdf_pages_in_tab"_s, until([&] {
        const QQuickItem* page = named(window->contentItem(), u"previewPageImage"_s);
        return tabPreview->path() == pdf && tabPreview->kind() == FilePreview::Pages && page && page->implicitWidth() > 200
            && page->implicitWidth() == qRound(page->width() * window->devicePixelRatio());
    }));
    const auto* toText = named(window->contentItem(), u"previewPdfText"_s);
    check(u"pdf_text_button_in_tab"_s, toText && toText->isVisible());
    check(u"pdf_preview_screenshot"_s, snap(u"preview-pdf"_s));
    launcher.setQuery(u"mdneedle"_s);
    check(u"markdown_found_again"_s, until([&] { return !launcher.searching() && launcher.results()->indexOf(markdown) >= 0; }));
    // The current row moves: the tab follows, no window of its own anywhere.
    if (resultList) resultList->setProperty("currentIndex", launcher.results()->indexOf(markdown));
    check(u"tab_preview_has_no_window"_s, tabPreview->window() == nullptr);

    // GitHub #224: the preview window beside the box gives way to the 预览
    // tab when the panel's details come, and comes back when they go.
    const int mdRow = launcher.results()->indexOf(markdown);
    pane->setTab(1);
    launcher.setPanel(false);
    launcher.togglePreview(mdRow);
    check(u"box_preview_opens"_s, side.isOpen() && pane->tab() == 1);
    launcher.setPanel(true);
    check(u"panel_takes_over_preview"_s, !side.isOpen() && pane->tab() == ContentPane::PreviewTab);
    check(u"taken_over_preview_in_tab"_s, until([&] { return tabPreview->path() == markdown && tabPreview->kind() == FilePreview::Text; }));
    launcher.togglePreview(mdRow); // Alt+P in the details: back to the tab before
    check(u"alt_p_in_details_toggles_tab"_s, !side.isOpen() && pane->tab() == 1);
    launcher.setPanel(false);
    check(u"preview_put_away_in_details_not_back"_s, !side.isOpen());
    launcher.togglePreview(mdRow);
    launcher.setPanel(true);
    check(u"panel_takes_over_again"_s, !side.isOpen() && pane->tab() == ContentPane::PreviewTab);
    launcher.togglePreview(mdRow);
    launcher.togglePreview(mdRow);
    check(u"alt_p_in_details_shows_tab"_s, !side.isOpen() && pane->tab() == ContentPane::PreviewTab);
    launcher.setPanel(false);
    check(u"box_gets_preview_back"_s, side.isOpen() && side.path() == markdown);
    launcher.togglePreview(mdRow); // closed by the user in the box: not back in the panel either
    launcher.setPanel(true);
    check(u"closed_preview_stays_closed"_s, !side.isOpen() && pane->tab() == ContentPane::PreviewTab);
    launcher.setPanel(false);
    check(u"closed_preview_not_back"_s, !side.isOpen());
    launcher.setPanel(true);
    check(u"line_aware_code_args"_s, contentopen::arguments(u"C:\\Code\\Code.exe"_s, text, 42)
        == std::optional(u"--goto \"%1:42\""_s.arg(text)));
    check(u"line_aware_notepadpp_args"_s, contentopen::arguments(u"notepad++.exe"_s, text, 42)
        == std::optional(u"-n42 \"%1\""_s.arg(text)));
    const auto args = [&](const QString& program) { return contentopen::arguments(program, text, 42); };
    check(u"line_aware_vscode_family"_s, args(u"C:\\VS Code\\Code - Insiders.exe"_s) == std::optional(u"--goto \"%1:42\""_s.arg(text))
        && args(u"VSCodium.exe"_s) == args(u"Code.exe"_s) && args(u"Cursor.exe"_s) == args(u"Code.exe"_s) && args(u"Windsurf.exe"_s) == args(u"Code.exe"_s));
    check(u"line_aware_sublime_zed"_s, args(u"sublime_text.exe"_s) == std::optional(u"\"%1:42\""_s.arg(text))
        && args(u"subl.exe"_s) == args(u"sublime_text.exe"_s) && args(u"Zed.exe"_s) == args(u"subl.exe"_s));
    check(u"line_aware_jetbrains"_s, args(u"idea64.exe"_s) == std::optional(u"--line 42 \"%1\""_s.arg(text))
        && args(u"PyCharm64.exe"_s) == args(u"idea64.exe"_s) && args(u"rider64.exe"_s) == args(u"idea64.exe"_s));
    check(u"line_aware_notepad_family"_s, args(u"Notepad4.exe"_s) == std::optional(u"/g 42 \"%1\""_s.arg(text))
        && args(u"Notepad3.exe"_s) == args(u"Notepad4.exe"_s) && args(u"notepad2.exe"_s) == args(u"Notepad4.exe"_s));
    check(u"line_aware_emeditor_gvim"_s, args(u"EmEditor.exe"_s) == std::optional(u"/l 42 \"%1\""_s.arg(text))
        && args(u"gvim.exe"_s) == std::optional(u"+42 \"%1\""_s.arg(text)));
    check(u"line_unaware_editors_keep_plain_open"_s, !args(u"notepad.exe"_s) && !contentopen::arguments(u"Code.exe"_s, text, 0)
        && !contentopen::arguments(u"Code.exe"_s, u"C:\\a\"b.txt"_s, 42));
    check(u"clipboard_capture_off"_s, !watcher.running());
    {
        // GitHub #202: a plugin's row that is no file, its details asked for,
        // then given as text, then not to be had.
        ContentPane details(&index);
        details.loadPreferences(temp.filePath(u"details-pane.ini"_s));
        details.setOpened(true);
        details.setTab(1);
        details.setActive(true);
        SearchEngine::Request request;
        request.text = u"needle"_s;
        ContentPane::Subject subject {u"winshun-plugin:test.mail/main/m1"_s, {}, u"发票邮件"_s, {}, false,
            ContentPane::tr("正在向插件获取详情…"), true};
        const auto show = [&] { details.update(request, u"needle"_s, u"needle"_s, {}, {}, subject, 0, 0, true, false, {}, 2); };
        show();
        check(u"plugin_details_waiting"_s, details.busy() && details.title() == u"发票邮件"_s
            && details.matchStatus() == ContentPane::tr("正在向插件获取详情…"));
        check(u"plugin_rows_in_summary"_s, details.summary().contains(ContentPane::tr("插件结果（不是文件，不计入报告）：%1").arg(2)));
        subject.message.clear();
        subject.waiting = false;
        subject.text = std::make_shared<const QString>(u"From: a\r\nSubject: needle\r\n\r\nneedle and NEEDLE\r\n"_s);
        show();
        const auto count = [&] { return details.terms().isEmpty() ? -1 : details.terms()[0].toMap().value(u"count"_s).toInt(); };
        check(u"plugin_details_text"_s, until([&] { return !details.busy() && count() == 3; })
            && details.textLines()->rowCount() >= 3 && details.path().isEmpty() && details.title() == u"发票邮件"_s);
        subject.text.reset();
        subject.message = u"无法获取详情：插件没有回答"_s;
        show();
        check(u"plugin_details_failed"_s, !details.busy() && details.message() == subject.message && details.hits()->rowCount() == 0);
        details.setActive(false);
    }
    {
        // GitHub #295: either of some words, and regular expressions, typed
        // into the real box: the rows, their snippets, the pane's counts,
        // the ".*" key and what a broken expression says.
        const QString minutes = write(u"会议纪要.txt"_s, u"第一行\n请立即处理这个问题\n电话 13812345678\n"_s.toUtf8());
        const QString notice = write(u"通知.txt"_s, u"马上开会\nv12.3 发布\n"_s.toUtf8());
        const QString neither = write(u"无关.txt"_s, u"这里什么都没有\n"_s.toUtf8());
        const auto found = [&](const QString& path) { return launcher.results()->indexOf(path) >= 0; };
        const auto rowOf = [&](const QString& path) { return launcher.results()->at(launcher.results()->indexOf(path)); };
        const auto settled = [&] { return until([&] { return !launcher.searching(); }); };
        const auto counts = [&] {
            QList<qint64> out;
            for (const QVariant& term : pane->terms())
                out.append(term.toMap().value(u"count"_s).toLongLong());
            return out;
        };
        pane->setTab(1);
        launcher.setQuery(u"马上|立即"_s);
        check(u"either_word_finds_both"_s, until([&] { return !launcher.searching() && found(minutes) && found(notice); })
            && !found(neither) && launcher.results()->count() == 2);
        check(u"either_word_row"_s, found(minutes) && rowOf(minutes)->line == 2 && rowOf(minutes)->snippet == u"请立即处理这个问题");
        check(u"either_word_pane_counts"_s, choose(minutes) && pane->terms().size() == 2 && counts() == QList<qint64> {0, 1});
        check(u"either_word_screenshot"_s, snap(u"either-word"_s));
        launcher.setQuery(u"马上 | 立即"_s);
        check(u"either_word_apart"_s, settled() && found(minutes) && found(notice) && launcher.results()->count() == 2);

        launcher.setQuery(uR"(regex:1[3-9]\d{9})"_s);
        check(u"regex_prefix_finds"_s, until([&] { return !launcher.searching() && found(minutes); }) && launcher.results()->count() == 1);
        check(u"regex_prefix_row"_s, found(minutes) && rowOf(minutes)->line == 3 && rowOf(minutes)->snippet.contains(u"13812345678"));
        check(u"regex_prefix_pane_count"_s, choose(minutes) && counts() == QList<qint64> {1});
        check(u"regex_prefix_no_error"_s, launcher.queryError().isEmpty());

        auto* chip = named(window->contentItem(), u"regexChip"_s);
        check(u"regex_chip_hidden_when_off"_s, chip && !chip->isVisible());
        launcher.setRegexMode(true);
        launcher.setQuery(uR"(v\d+\.\d+ 发布|开会)"_s);
        check(u"regex_mode_finds"_s, until([&] { return !launcher.searching() && found(notice); }) && launcher.results()->count() == 1);
        check(u"regex_mode_pane_counts"_s, choose(notice) && counts() == QList<qint64> {1, 2});
        check(u"regex_chip_shown_in_content"_s, chip && chip->isVisible() && launcher.scope() == Launcher::Content);
        check(u"regex_mode_screenshot"_s, snap(u"regex-mode"_s));
        launcher.setQuery(u"马上|立即"_s); // an expression of its own: either
        check(u"regex_mode_alternation"_s, until([&] { return !launcher.searching() && found(minutes) && found(notice); })
            && launcher.results()->count() == 2);
        // The panel says how many files have the words (GitHub #476), 内容 too.
        check(u"content_count_in_status"_s, until([&] { return launcher.statusText().contains(u'2'); }) && launcher.panel());
        if (!launcher.statusText().contains(u'2'))
            qInfo().noquote() << u"content status: \"%1\", panel %2"_s.arg(launcher.statusText()).arg(launcher.panel());
        launcher.setQuery(u"发布("_s);
        check(u"regex_broken_says_why"_s, until([&] { return !launcher.queryError().isEmpty() && !launcher.searching(); })
            && launcher.statusText() == launcher.queryError() && launcher.results()->count() == 0);
        check(u"regex_broken_screenshot"_s, snap(u"regex-broken"_s));
        launcher.setRegexMode(false);
        check(u"regex_off_same_words_literal"_s, until([&] { return launcher.queryError().isEmpty() && !launcher.searching(); })
            && launcher.results()->count() == 0);
        launcher.setQuery(u"发布"_s);
        check(u"plain_word_still_found"_s, until([&] { return !launcher.searching() && found(notice); }));
    }
    {
        // Phase 2: Native structured table preview (smart sticky header, empty-col pruning,
        // Excel date formatting, CSV support, lossless TSV copy with/without header, cell & column copy).
        window->resize(1300, 820);
        launcher.setContentOptions(true, {u"txt"_s, u"md"_s, u"csv"_s}, ContentSizeLimits{}, false, true);
        const QString ledger = write(u"月度订单明细.xlsx"_s, richSpreadsheet());
        const QString csvFile = write(u"客户清单.csv"_s,
            u"编号,客户名称,城市,备注\nC-01,\"星辰科技, 上海\",上海,重点签约\nC-02,远航电气,宁波,常规\n"_s.toUtf8());
        pane->setTab(1);
        pane->setTableMode(true);
        pane->setCopyWithHeader(true);
        pane->setLayout(u"right"_s);
        pane->setPreferredWidth(880);
        launcher.setQuery(u"星辰"_s);
        check(u"rich_table_found"_s, until([&] {
            return !launcher.searching() && launcher.results()->indexOf(ledger) >= 0 && launcher.results()->indexOf(csvFile) >= 0;
        }));
        check(u"rich_table_selected"_s, choose(ledger));
        check(u"table_mode_active"_s, pane->hasTable() && pane->tableMode());
        auto* hitTable = pane->hitTable();
        auto* textTable = pane->textTable();
        check(u"table_smart_header_skips_banner"_s, hitTable->headerRowNumber() == 2 && !hitTable->headerPinned());
        // Column D (rawCol 3) is completely blank and pruned -> 8 columns: A, B, C, E, F, G, H, I.
        QStringList colLetters;
        bool colBMatched = false;
        bool colIMatched = false;
        for (const QVariant& item : hitTable->columns()) {
            const auto map = item.toMap();
            const QString letter = map.value(u"letter"_s).toString();
            colLetters.append(letter);
            if (letter == u"B") colBMatched = map.value(u"hasMatch"_s).toBool();
            if (letter == u"I") colIMatched = map.value(u"hasMatch"_s).toBool();
        }
        check(u"table_prunes_empty_spacer_col"_s, colLetters == QStringList {u"A"_s, u"B"_s, u"C"_s, u"E"_s, u"F"_s, u"G"_s, u"H"_s, u"I"_s});
        check(u"table_hit_column_indicator"_s, colBMatched && colIMatched);
        // Find first data row of 华东订单 (row 3 -> col F is display col 4 = formatted date 2026-03-14).
        int firstDataRow = -1;
        for (int r = 0; r < hitTable->rowCount(); ++r) {
            if (!hitTable->isSectionAt(r) && hitTable->rowNumberAt(r) == 3) {
                firstDataRow = r;
                break;
            }
        }
        check(u"table_formats_excel_date"_s, firstDataRow >= 0 && hitTable->cellTextAt(firstDataRow, 4) == u"2026-03-14"_s);
        // Filter to sheet 0 (华东订单) for clean single-sheet TSV copy checks + screenshots.
        pane->setSheet(0);
        check(u"rich_sheet0_filtered"_s, until([&] { return !pane->busy() && hitTable->rowCount() >= 3; }));
        check(u"table_rich_hits_screenshot"_s, snap(u"table-rich-hits"_s));

        pane->copyText(true);
        const QString copiedWithHdr = copied;
        check(u"table_lossless_tsv_copy_with_header"_s,
            copiedWithHdr.startsWith(u"订单编号\t客户名称\t产品型号\t区域\t下单日期\t金额(元)\t负责人\t备注\n"_s)
            && copiedWithHdr.contains(u"SO-260301\t星辰精密制造\tPLC-400 Pro\t上海\t2026-03-14\t128500\t林工\t首批交付完成\n"_s)
            && !pane->copyFeedback().isEmpty());
        pane->setCopyWithHeader(false);
        pane->copyText(true);
        const QString copiedNoHdr = copied;
        check(u"table_copy_without_header"_s, !copiedNoHdr.startsWith(u"订单编号"_s) && copiedNoHdr.contains(u"SO-260301\t星辰精密制造"_s));
        pane->setCopyWithHeader(true);

        // Copy single cell & copy entire column values.
        pane->copyTableCell(0, 1, false);
        check(u"table_copy_cell"_s, copied == u"星辰精密制造"_s);
        pane->copyTableColumn(0, false);
        const QString colA = copied;
        check(u"table_copy_column"_s, colA.contains(u"SO-260301"_s) && colA.contains(u"SO-260303"_s));

        // Manual header override & restore.
        pane->setTableHeaderRow(0, 3);
        check(u"table_manual_header_override"_s, hitTable->headerRowNumber() == 3 && hitTable->headerPinned());
        pane->setTableHeaderRow(0, 0);
        check(u"table_restore_auto_header"_s, hitTable->headerRowNumber() == 2 && !hitTable->headerPinned());

        // Full Text table view screenshot, Bottom-split table screenshot, Focus-mode table screenshot.
        pane->setTab(2);
        check(u"rich_text_tab_loaded"_s, until([&] { return !pane->busy() && textTable->rowCount() == 6; }));
        check(u"table_rich_text_screenshot"_s, snap(u"table-rich-text"_s));
        pane->setTab(1);
        pane->setSheet(-1);
        check(u"rich_all_sheets_loaded"_s, until([&] { return !pane->busy() && hitTable->rowCount() >= 5; }));
        pane->setLayout(u"bottom"_s);
        pane->setPreferredHeight(420);
        check(u"table_rich_bottom_screenshot"_s, snap(u"table-rich-bottom"_s));
        pane->setFocused(true);
        check(u"table_rich_focus_screenshot"_s, snap(u"table-rich-focus"_s));
        pane->setFocused(false);
        pane->setLayout(u"right"_s);

        // Toggle table mode <-> plain lines mode cleanly.
        pane->toggleTableMode();
        check(u"table_toggle_to_plain_lines"_s, !pane->tableMode() && until([&] {
            auto* lines = named(window->contentItem(), u"contentHitLines"_s);
            return lines && lines->isVisible();
        }));
        pane->toggleTableMode();
        check(u"table_toggle_back_to_grid"_s, pane->tableMode() && until([&] {
            auto* grid = named(window->contentItem(), u"contentHitTable"_s);
            return grid && grid->isVisible();
        }));

        // RFC-4180 CSV file opens directly as native grid with quoted comma intact.
        check(u"csv_table_selected"_s, choose(csvFile));
        check(u"table_csv_native_grid"_s, pane->hasTable() && hitTable->headerRowNumber() == 1
            && hitTable->columns().size() == 4 && hitTable->cellTextAt(0, 1) == u"星辰科技, 上海"_s);
        pane->setPreferredWidth(420);
    }
    pane->setActive(false);
    check(u"inactive_releases_table"_s, !pane->hasTable() && !pane->hitTable()->rowCount() && !pane->textTable()->rowCount());
    window->hide();
    QFile log(output.filePath(u"content-pane.json"_s));
    if (log.open(QIODevice::WriteOnly)) log.write(QJsonDocument(results).toJson(QJsonDocument::Indented));
    return passed;
}
}
