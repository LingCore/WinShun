#include "ArchivePreviewProbe.h"

#include "ArchiveRows.h"
#include "Catalog.h"
#include "FilePreview.h"
#include "Preview.h"
#include "WindowFrame.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfWriter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>
#include <miniz.h>

#include <memory>

using namespace Qt::StringLiterals;

namespace ws::preview {
namespace {

void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

QQuickItem* named(QQuickItem* root, QStringView name)
{
    if (!root)
        return nullptr;
    if (root->objectName() == name)
        return root;
    for (auto* child : root->childItems()) {
        if (auto* found = named(child, name))
            return found;
    }
    return nullptr;
}

// A zip of `names`, each with that many bytes (zeros: they pack to nothing).
bool writeZip(const QString& path, const QList<QPair<QString, int>>& names)
{
    mz_zip_archive zip {};
    if (!mz_zip_writer_init_heap(&zip, 0, 0))
        return false;
    bool ok = true;
    for (const auto& [name, size] : names) {
        const QByteArray utf8 = name.toUtf8();
        const QByteArray data(size, '\0');
        ok = ok && mz_zip_writer_add_mem(&zip, utf8.constData(), data.constData(), static_cast<size_t>(data.size()), MZ_BEST_SPEED);
    }
    void* bytes = nullptr;
    size_t size = 0;
    ok = ok && mz_zip_writer_finalize_heap_archive(&zip, &bytes, &size);
    if (ok) {
        QFile out(path);
        ok = out.open(QIODevice::WriteOnly) && out.write(static_cast<const char*>(bytes), static_cast<qint64>(size)) == static_cast<qint64>(size);
    }
    mz_free(bytes);
    mz_zip_writer_end(&zip);
    return ok;
}

// A zip of `files`, each with its bytes.
bool writeZipOf(const QString& path, const QList<QPair<QString, QByteArray>>& files)
{
    mz_zip_archive zip {};
    if (!mz_zip_writer_init_heap(&zip, 0, 0))
        return false;
    bool ok = true;
    for (const auto& [name, data] : files)
        ok = ok && mz_zip_writer_add_mem(&zip, name.toUtf8().constData(), data.constData(), static_cast<size_t>(data.size()), MZ_BEST_SPEED);
    void* bytes = nullptr;
    size_t size = 0;
    ok = ok && mz_zip_writer_finalize_heap_archive(&zip, &bytes, &size);
    if (ok) {
        QFile out(path);
        ok = out.open(QIODevice::WriteOnly) && out.write(static_cast<const char*>(bytes), static_cast<qint64>(size)) == static_cast<qint64>(size);
    }
    mz_free(bytes);
    mz_zip_writer_end(&zip);
    return ok;
}

// A picture to put in a zip: a sky over a hill, in `tone`, as PNG.
QByteArray landscape(QSize size, QColor tone)
{
    QImage image(size, QImage::Format_RGB32);
    QPainter p(&image);
    p.fillRect(image.rect(), tone.lighter(140));
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xFF, 0xF2, 0xC8));
    p.drawEllipse(QPointF(size.width() * 0.72, size.height() * 0.3), size.height() * 0.12, size.height() * 0.12);
    p.setBrush(tone.darker(160));
    p.drawEllipse(QPointF(size.width() * 0.3, size.height() * 1.15), size.width() * 0.7, size.height() * 0.6);
    p.end();
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return png;
}

} // namespace

bool checkArchivePreview(QQmlEngine* engine, const QDir& output, const QString& fixtures, bool narrow, int width,
    const QString& designManifest, const QString& sample)
{
    // Windows come up in the middle of the screen: never on the user's.
    if (!designManifest.isEmpty() || !sample.isEmpty())
        keepWindowsUnseen();
    else if (QGuiApplication::platformName() != u"offscreen")
        return false;
    bool passed = true;
    const auto check = [&](bool okay, const QString& what) {
        passed &= okay;
        qInfo().noquote() << (okay ? u"ok: "_s : u"FAILED: "_s) + what;
    };
    QTemporaryDir temp;
    if (!temp.isValid())
        return false;
    const QString zips = temp.filePath(u"archives"_s);
    QDir().mkpath(zips);

    FilePreview look;
    look.setBuiltInOnly(true);
    look.addImageProviders(engine);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"PreviewWindow"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"preview"_s, QVariant::fromValue(&look)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window, u"the preview window loads: "_s + component.errorString());
    if (!window)
        return false;
    window->create();
    frame.setWindow(window);
    frame.setResizable(true);
    look.setWindowFactory([window] { return window; });
    look.setStandalone(QGuiApplication::primaryScreen());
    if (narrow)
        look.setUserSize(QSize(360, 420)); // the narrowest an edge can be dragged to, and then some height
    else if (width > 0)
        look.setUserSize(QSize(width, 560)); // a wider one, for a picture (--width)

    const auto showFile = [&](const QString& path) {
        const QString native = QDir::toNativeSeparators(path);
        QElapsedTimer elapsed;
        elapsed.start();
        look.show({.path = native, .name = QFileInfo(path).fileName()});
        while (elapsed.elapsed() < 8000 && (look.reading() || !look.isShowing(native) || look.kind() == FilePreview::Loading))
            wait(designManifest.isEmpty() ? 20 : 1);
        if (!designManifest.isEmpty())
            qInfo() << "Design preview: elapsed ms, kind, pixels" << elapsed.elapsed() << look.kind() << look.imageSize();
        wait(150);
        window->grabWindow(); // drawn once
    };
    const auto grab = [&](const QString& file) {
        wait(50);
        const QImage image = window->grabWindow();
        check(!image.isNull() && image.save(output.filePath(file)), u"saved "_s + file);
    };
    const auto rows = [&] { return look.archiveRows()->rowCount(); };
    const auto text = [&](QStringView object) {
        auto* item = named(window->contentItem(), object);
        return item ? item->property("text").toString() : QString();
    };

    if (!designManifest.isEmpty()) {
        const QString plugins = temp.filePath(u"plugins"_s);
        const QString dir = plugins + u"/winshun.design"_s;
        check(QDir().mkpath(dir) && QFile::copy(designManifest, dir + u"/plugin.json"_s), u"installed design manifest"_s);
        plugin::Catalog catalog(plugins, {});
        catalog.scan();
        FilePreview::setDesignCatalog(&catalog);
        const auto* entry = catalog.find(u"winshun.design");
        check(entry && entry->usable() && !entry->manifest->runtime, u"design plugin runs no code"_s);
        const QString drawing = zips + u"/设计稿.CDR"_s;
        const QString page = u"previews/page1.png"_s;
        const QString canvas = u"Previews/Thumbnail.PNG"_s;
        QImage paper(181, 256, QImage::Format_RGB32);
        paper.fill(Qt::white);
        QByteArray blank;
        QBuffer buffer(&blank);
        buffer.open(QIODevice::WriteOnly);
        check(paper.save(&buffer, "PNG") && writeZipOf(drawing, {{page, blank}, {canvas, landscape({452, 256}, Qt::blue)}}),
            u"blank first page before a wider canvas"_s);
        catalog.setEnabled(u"winshun.design"_s, true);
        showFile(drawing);
        check(look.kind() == FilePreview::Picture && look.imageSize() == QSize(452, 256), u"shows canvas, not page one"_s);
        grab(u"design.png"_s);
        auto* bar = named(window->contentItem(), u"previewPictureBar");
        check(bar && !bar->isVisible(), u"no vertical bar when the drawing fits"_s);
        auto* summary = named(window->contentItem(), u"previewSummary");
        check(summary && summary->isVisible() && !summary->property("truncated").toBool(), u"drawing summary fits"_s);
        auto* view = named(window->contentItem(), u"previewPictureFlick");
        check(view && view->isVisible() && look.zoom(FilePreview::ZoomIn) && view->property("zoom").toReal() > 0,
            u"canvas zooms like a picture"_s);
        for (int i = 0; i < 8; ++i)
            look.zoom(FilePreview::ZoomIn);
        check(bar && bar->isVisible(), u"enlarged drawing can scroll"_s);
        if (!sample.isEmpty()) {
            showFile(sample);
            check(look.kind() == FilePreview::Picture, u"real design file"_s);
            grab(u"design-real.png"_s);
        }
        const QString missing = zips + u"/page-only.cdr"_s;
        check(writeZipOf(missing, {{page, blank}}), u"page only"_s);
        showFile(missing);
        check(!look.reading() && look.kind() != FilePreview::Picture, u"missing canvas falls through"_s);
        const QString broken = zips + u"/broken.cdr"_s;
        check(writeZipOf(broken, {{canvas, "bad"}, {page, blank}}), u"damaged preview"_s);
        showFile(broken);
        check(!look.reading() && look.kind() != FilePreview::Picture, u"damaged canvas falls through"_s);
        const QString large = zips + u"/large.cdr"_s;
        QByteArray padded = landscape({452, 256}, Qt::red);
        padded.append(QByteArray(4 * 1024 * 1024, '\0'));
        check(writeZipOf(large, {{canvas, padded}}), u"tiny ZIP with oversized preview"_s);
        showFile(large);
        check(!look.reading() && look.kind() != FilePreview::Picture, u"oversized preview falls through"_s);
        catalog.setEnabled(u"winshun.design"_s, false);
        showFile(drawing);
        check(look.kind() != FilePreview::Picture, u"disabled plugin leaves preview alone"_s);
        look.close();
        root.reset();
        return passed;
    }

    if (!sample.isEmpty()) {
        showFile(sample);
        check(look.kind() == FilePreview::Archive && rows() > 0, u"sample archive list"_s);
        grab(u"archive-sample.png"_s);
        auto* model = look.archiveRows();
        for (int row = 0; row < rows(); ++row) {
            const auto index = model->index(row, 0);
            const int document = index.data(ArchiveRows::DocumentRole).toInt();
            if (document < 0 || !index.data(ArchiveRows::NameRole).toString().endsWith(u".pdf", Qt::CaseInsensitive))
                continue;
            look.openArchiveDocument(document);
            QElapsedTimer timer;
            timer.start();
            while (look.reading() && timer.elapsed() < 8000)
                wait(20);
            wait(500);
            break;
        }
        check(look.kind() == FilePreview::Pages && !look.archiveDocument().isEmpty(), u"sample PDF in archive"_s);
        grab(u"archive-sample-pdf.png"_s);
        look.close();
        root.reset();
        return passed;
    }

    // A project's folder: one folder at the top, as most are packed.
    const QString project = zips + u"/WinShun 资料.zip"_s;
    QList<QPair<QString, int>> names {
        {u"WinShun 资料/README.md"_s, 3'400},
        {u"WinShun 资料/合同/2026 年度采购合同.docx"_s, 123'000},
        {u"WinShun 资料/合同/附件/报价单.xlsx"_s, 48'000},
        {u"WinShun 资料/合同/附件/付款计划.pdf"_s, 1'200'000},
        {u"WinShun 资料/会议纪要/2026-03-14 周会.md"_s, 2'100},
        {u"WinShun 资料/会议纪要/2026-03-21 周会.md"_s, 2'300},
        {u"WinShun 资料/a-very-long-file-name-that-does-not-fit-in-a-narrow-preview-window-at-all-and-goes-on.txt"_s, 90},
        {u"WinShun 资料/空文件.txt"_s, 0},
    };
    for (int i = 1; i <= 24; ++i)
        names.append({u"WinShun 资料/截图/屏幕截图 %1.png"_s.arg(i, 3, 10, QLatin1Char('0')), 80'000 + i * 3'111});
    check(writeZip(project, names), u"made the project zip"_s);
    const QString many = zips + u"/批量导出.zip"_s;
    QList<QPair<QString, int>> lots;
    for (int i = 0; i < 6200; ++i)
        lots.append({u"导出/第 %1 批/记录 %2.csv"_s.arg(i / 100 + 1).arg(i + 1), 100 + i});
    check(writeZip(many, lots), u"made the zip of many files"_s);
    const QString empty = zips + u"/空的.zip"_s;
    check(writeZip(empty, {}), u"made the empty zip"_s);

    // The project: its folder opens at first, the folders in it closed.
    showFile(project);
    check(look.kind() == FilePreview::Archive, u"a zip is shown as an archive"_s);
    // 5 folders (the top one, 合同, 附件, 会议纪要, 截图) and 32 files.
    check(look.archiveSummary().contains(u"32") && look.archiveSummary().contains(u"5"), u"it says what it holds: "_s + look.archiveSummary());
    check(look.archiveNote().isEmpty(), u"nothing else to say of a whole zip: "_s + look.archiveNote());
    const int atFirst = rows();
    check(atFirst > 5 && atFirst < 40, u"the top folder is open, the rest closed: %1 rows"_s.arg(atFirst));
    check(look.archiveRows()->index(0, 0).data(ArchiveRows::OpenRole).toBool(), u"the first row (the top folder) shows open"_s);
    grab(u"archive-project.png"_s);
    // The head says its words whole, and every row has room for its name.
    if (auto* summary = named(window->contentItem(), u"previewArchiveSummary"))
        check(!summary->property("truncated").toBool(), u"the summary is not cut: "_s + text(u"previewArchiveSummary"));
    if (auto* list = named(window->contentItem(), u"previewArchiveRows"))
        check(list->height() > 100, u"the list has room: %1 px"_s.arg(list->height()));

    // Pictures in it (官网 66d5f578): a click on one shows it where the list
    // was, the one before and after a click away; one that cannot be read
    // says so; a click on the picture is the list again, as it was.
    const QString album = zips + u"/旅行照片.zip"_s;
    check(writeZipOf(album, {{u"旅行照片/说明.txt"_s, QByteArray("三张照片，一张坏的。")},
                                {u"旅行照片/01 海边.png"_s, landscape({1200, 800}, QColor(0x3D, 0x8F, 0xC9))},
                                {u"旅行照片/02 山里.png"_s, landscape({800, 1000}, QColor(0x4E, 0x9A, 0x5B))},
                                {u"旅行照片/03 坏的.jpg"_s, QByteArray("not a picture at all").repeated(20)},
                                {u"旅行照片/04 黄昏.png"_s, landscape({1000, 700}, QColor(0xD9, 0x7B, 0x3A))}}),
        u"made the zip of pictures"_s);
    showFile(album);
    check(look.kind() == FilePreview::Archive && look.archivePictureCount() == 4, u"four pictures to show: %1"_s.arg(look.archivePictureCount()));
    grab(u"archive-pictures-list.png"_s);
    const auto pictureShown = [&] {
        for (int i = 0; i < 300 && look.archivePictureUrl().isEmpty() && look.archivePictureNote().isEmpty(); ++i)
            wait(20);
        wait(150);
    };
    const int firstRow = static_cast<ArchiveRows*>(look.archiveRows())->visibleRowOfPicture(0);
    check(firstRow >= 0, u"the first picture's row shows"_s);
    const auto clickItem = [&](QQuickItem* item) {
        check(item && item->isVisible(), u"click target is visible"_s);
        if (!item)
            return;
        const QPointF at = item->mapToScene({item->width() / 2, item->height() / 2});
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent click(type, at, window->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
            QCoreApplication::sendEvent(window, &click);
        }
    };
    const auto clickRow = [&](int row) {
        QQuickItem* item = nullptr;
        if (auto* list = named(window->contentItem(), u"previewArchiveRows"))
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, item), Q_ARG(int, row));
        clickItem(item);
    };
    clickRow(firstRow);
    pictureShown();
    check(look.archivePicture() == 0 && !look.archivePictureUrl().isEmpty(),
        u"a click on its row shows the first picture: %1 %2"_s.arg(look.archivePictureName(), look.archivePictureNote()));
    grab(u"archive-picture.png"_s);
    look.scroll(FilePreview::PageDown); // Ctrl+PageDown in the launcher, Ctrl+→ in Explorer
    pictureShown();
    check(look.archivePicture() == 1 && !look.archivePictureUrl().isEmpty(), u"PageDown is the next one: "_s + look.archivePictureName());
    grab(u"archive-picture-next.png"_s);
    look.stepArchivePicture(1);
    pictureShown();
    check(look.archivePicture() == 2 && look.archivePictureUrl().isEmpty() && !look.archivePictureNote().isEmpty(),
        u"a damaged one says so: "_s + look.archivePictureNote());
    grab(u"archive-picture-damaged.png"_s);
    look.stepArchivePicture(5);
    pictureShown();
    check(look.archivePicture() == 3, u"no further than the last"_s);
    if (QQuickItem* image = named(window->contentItem(), u"previewArchiveImage")) {
        const QPointF at = image->mapToScene({image->width() / 2, image->height() / 2});
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent click(type, at, window->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
            QCoreApplication::sendEvent(window, &click);
        }
    }
    wait(50);
    check(look.archivePicture() < 0, u"a click on the picture is the list again"_s);

    // #925: an actual two-page PDF and Unicode text, alongside a broken
    // PDF. Returning keeps the tree, and reading one never opens another.
    QByteArray pdf;
    {
        QBuffer buffer(&pdf);
        buffer.open(QIODevice::WriteOnly);
        QPdfWriter writer(&buffer);
        writer.setResolution(96);
        QPainter painter(&writer);
        painter.setFont(QFont(u"Segoe UI"_s, 32));
        painter.drawText(48, 96, u"Archive preview"_s);
        writer.newPage();
        painter.drawText(48, 96, u"Page 2"_s);
    }
    const QString docs = zips + u"/Documents.zip"_s;
    check(writeZipOf(docs, {{u"01 Notes.txt"_s, u"会议纪要 · Notes\n\nRésumé 2026\nПример текста"_s.toUtf8()},
        {u"02 Report.pdf"_s, pdf}, {u"03 Broken.pdf"_s, QByteArray("invalid")}, {u"04 App.exe"_s, "MZ"}}), u"made documents"_s);
    showFile(docs);
    QElapsedTimer readTime;
    const auto settle = [&] {
        QElapsedTimer timer;
        timer.start();
        while (look.reading() && timer.elapsed() < 8000)
            wait(2);
        if (readTime.isValid()) {
            qInfo("Archive click to ready: kind %d, %lld ms", static_cast<int>(look.kind()), readTime.elapsed());
            readTime.invalidate();
        }
        wait(150);
    };
    const auto doc = [&](int row) {
        const auto* model = look.archiveRows();
        return model->index(row, 0).data(ArchiveRows::DocumentRole).toInt();
    };
    check(rows() == 4 && doc(0) >= 0 && doc(1) >= 0 && doc(3) == -1, u"only safe document rows are clickable"_s);
    grab(u"archive-documents.png"_s);
    const auto checkSummary = [&] {
        auto* summary = named(window->contentItem(), u"previewSummary");
        check(summary && !summary->property("truncated").toBool(), u"archive header fits"_s);
    };
    if (narrow)
        checkSummary();
    readTime.start();
    clickRow(0);
    settle();
    check(look.kind() == FilePreview::Text && look.hasText() && look.lineCount() == 4, u"Unicode text, four lines"_s);
    grab(u"archive-text.png"_s);
    auto* title = named(window->contentItem(), u"previewArchiveDocumentName");
    check(title && !title->property("truncated").toBool(), u"the name fits next to Back"_s);
    clickItem(named(window->contentItem(), u"previewArchiveDocumentBack"));
    wait(50);
    check(look.kind() == FilePreview::Archive && rows() == 4, u"back to the same list"_s);
    if (narrow)
        checkSummary();
    readTime.start();
    clickRow(1);
    settle();
    check(look.kind() == FilePreview::Pages && look.pages()->pageCount() == 2 && !look.paged(), u"two PDF pages in memory"_s);
    grab(u"archive-pdf.png"_s);
    look.scroll(FilePreview::PageDown);
    wait(350);
    grab(u"archive-page-down.png"_s);
    look.closeArchiveDocument();
    look.openArchiveDocument(doc(2));
    settle();
    check(look.kind() == FilePreview::Message && !look.message().isEmpty(), u"damaged PDF has a reason"_s);
    grab(u"archive-broken.png"_s);
    look.closeArchiveDocument();
    look.openArchiveDocument(doc(1));
    look.closeArchiveDocument();
    wait(100);
    check(look.kind() == FilePreview::Archive, u"cancelled PDF cannot replace the list"_s);
    look.show({.path = QDir::toNativeSeparators(docs), .name = u"01 Notes.txt"_s, .archiveMember = u"01 Notes.txt"_s});
    settle();
    check(look.kind() == FilePreview::Text && look.hasText() && look.path().isEmpty(), u"selected entry never opens the outer ZIP"_s);
    grab(u"archive-direct.png"_s);
    look.follow(FilePreview::Item {.path = QDir::toNativeSeparators(docs), .name = u"02 Report.pdf"_s, .archiveMember = u"02 Report.pdf"_s});
    settle();
    check(look.kind() == FilePreview::Pages && look.pages()->pageCount() == 2, u"follow another entry in the same ZIP"_s);

    const QString duplicates = zips + u"/Duplicates.zip"_s;
    check(writeZipOf(duplicates, {{u"same.txt"_s, "one"}, {u"same.txt"_s, "two"}}), u"made duplicate names"_s);
    look.follow(FilePreview::Item {.path = QDir::toNativeSeparators(duplicates), .name = u"same.txt"_s, .archiveMember = u"same.txt"_s});
    settle();
    check(look.kind() == FilePreview::Message && !look.hasText(), u"ambiguous selection does not guess"_s);
    look.follow(FilePreview::Item {.path = QDir::toNativeSeparators(album), .name = u"01 海边.png"_s, .archiveMember = u"旅行照片\\01 海边.png"_s});
    settle();
    check(look.kind() == FilePreview::Picture && !look.imageUrl().isEmpty(), u"nested image selected directly"_s);

    // Thousands of files: the tree is cut, and says so.
    showFile(many);
    check(look.kind() == FilePreview::Archive, u"a zip of thousands is an archive too"_s);
    // 63 folders and 6200 files make 6263 rows: 5000 are made, 1263 left out.
    check(look.archiveNote().contains(u"1263") || look.archiveNote().contains(u"1,263") || look.archiveNote().contains(u"1 263"),
        u"it says how many rows are left out: "_s + look.archiveNote());
    check(rows() < 400, u"only what fits shows at first: %1 rows"_s.arg(rows()));
    grab(u"archive-many.png"_s);
    const int before = rows();
    // A click on a closed folder opens it, one more closes it again.
    int closedFolder = -1;
    for (int i = 0; i < rows() && closedFolder < 0; ++i) {
        const QModelIndex at = look.archiveRows()->index(i, 0);
        if (at.data(ArchiveRows::FolderRole).toBool() && !at.data(ArchiveRows::OpenRole).toBool())
            closedFolder = i;
    }
    check(closedFolder >= 0, u"a closed folder is in the list"_s);
    if (closedFolder >= 0) {
        clickRow(closedFolder);
        wait(50);
        const int expanded = rows();
        check(expanded > before, u"a click on the folder opens it: %1 -> %2 rows"_s.arg(before).arg(expanded));
        grab(u"archive-many-opened.png"_s);
        if (auto* list = named(window->contentItem(), u"previewArchiveRows")) {
            list->setProperty("contentY", 600);
            wait(50);
            const qreal leftAt = list->property("contentY").toReal();
            look.openArchiveDocument(doc(closedFolder + 20));
            settle();
            check(!look.archiveDocument().isEmpty(), u"opened an entry down the list"_s);
            look.closeArchiveDocument();
            wait(50);
            check(leftAt > 0 && qAbs(leftAt - list->property("contentY").toReal()) < 1 && rows() == expanded,
                u"Back keeps the scroll position and the folder open"_s);
            QMetaObject::invokeMethod(list, "positionViewAtBeginning");
            wait(50);
        }
        clickRow(closedFolder);
        wait(50);
        check(rows() == before, u"another click closes it: %1 rows"_s.arg(rows()));
    }

    // The empty one.
    showFile(empty);
    check(look.kind() == FilePreview::Message, u"an empty zip says so"_s);
    grab(u"archive-empty.png"_s);

    if (!fixtures.isEmpty()) {
        const auto fixture = [&](const QString& name) { return QDir(fixtures).filePath(name); };
        showFile(fixture(u"locked-files.7z"_s));
        check(look.kind() == FilePreview::Archive && look.archiveNote().length() > 0, u"data behind a password: names shown, and said: "_s + look.archiveNote());
        grab(u"archive-locked-files.png"_s);
        showFile(fixture(u"locked-names.7z"_s));
        check(look.kind() == FilePreview::Facts && look.facts().size() >= 4, u"names behind a password: the facts, with why"_s);
        grab(u"archive-locked-names.png"_s);
        showFile(fixture(u"cut-short.zip"_s));
        check(look.kind() == FilePreview::Archive && look.archiveNote().length() > 0, u"a zip cut short: what there is, and said: "_s + look.archiveNote());
        grab(u"archive-cut-short.png"_s);
        showFile(fixture(u"not-an-archive.zip"_s));
        check(look.kind() == FilePreview::Facts, u"a text called .zip: the facts"_s);
        grab(u"archive-not-an-archive.png"_s);
        showFile(fixture(u"names-gbk.zip"_s));
        check(look.kind() == FilePreview::Archive, u"an old zip with GBK names"_s);
        grab(u"archive-gbk.png"_s);
        showFile(fixture(u"files.tar.gz"_s));
        check(look.kind() == FilePreview::Archive, u"a .tar.gz"_s);
    }
    look.close();
    check(look.archiveRows()->rowCount() == 0, u"closed: the rows are let go"_s);
    root.reset();
    return passed;
}

} // namespace ws::preview
