#include "PdfPreviewProbe.h"

#include "FilePreview.h"
#include "PdfPageModel.h"
#include "WindowFrame.h"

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
#include <QWheelEvent>

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <cmath>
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

void named(QQuickItem* root, QStringView name, QList<QQuickItem*>& found)
{
    if (!root)
        return;
    if (root->objectName() == name)
        found << root;
    for (auto* child : root->childItems())
        named(child, name, found);
}

QQuickItem* named(QQuickItem* root, QStringView name)
{
    QList<QQuickItem*> found;
    named(root, name, found);
    return found.value(0);
}

// This program's and its document readers'.
qint64 privateBytes()
{
    const auto of = [](HANDLE process) {
        PROCESS_MEMORY_COUNTERS_EX counters {};
        ::GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters);
        return static_cast<qint64>(counters.PrivateUsage);
    };
    qint64 bytes = of(::GetCurrentProcess());
    const HANDLE all = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof entry;
    for (BOOL more = ::Process32FirstW(all, &entry); more; more = ::Process32NextW(all, &entry)) {
        if (entry.th32ParentProcessID != ::GetCurrentProcessId())
            continue;
        if (const HANDLE child = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID)) {
            bytes += of(child);
            ::CloseHandle(child);
        }
    }
    ::CloseHandle(all);
    return bytes;
}

// As a browser leaves it: no preview handler gets it (FilePreview::load).
void markDownloaded(const QString& path)
{
    const std::wstring stream = (QDir::toNativeSeparators(path) + u":Zone.Identifier"_s).toStdWString();
    const HANDLE file = ::CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    constexpr char kZone[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD written = 0;
    ::WriteFile(file, kZone, sizeof kZone - 1, &written, nullptr);
    ::CloseHandle(file);
}

QFont pageFont(qreal points, int weight = QFont::Normal)
{
    QFont font(u"Microsoft YaHei"_s);
    font.setPointSizeF(points);
    font.setWeight(static_cast<QFont::Weight>(weight));
    return font;
}

// A contract as they are: a heading, clauses, a table of prices.
bool writeContract(const QString& path, int pages)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(144);
    writer.setPageMargins(QMarginsF(20, 18, 20, 18), QPageLayout::Millimeter);
    QPainter p(&writer);
    if (!p.isActive())
        return false;
    const QStringList clauses {u"甲方向乙方采购办公设备，品名、数量和单价见附表。乙方应当在合同签订后十五个工作日内完成交货，并负责安装和调试。"_s,
        u"货款分两次支付：合同签订后五个工作日内支付百分之三十，验收合格后十个工作日内支付其余部分。乙方在每次收款前开具等额发票。"_s,
        u"乙方提供三年质保。质保期内出现非人为损坏的，乙方在接到通知后两个工作日内上门处理，不收取费用。"_s,
        u"任何一方迟延履行的，每迟延一日按未履行部分金额的千分之一支付违约金，累计不超过合同总额的百分之十。"_s,
        u"因本合同发生的争议，双方先行协商；协商不成的，提交甲方所在地人民法院处理。"_s};
    const QRectF body(0, 0, writer.width(), writer.height());
    for (int page = 0; page < pages; ++page) {
        if (page > 0)
            writer.newPage();
        qreal y = 0;
        if (page == 0) {
            p.setFont(pageFont(20, QFont::Bold));
            p.drawText(QRectF(0, y, body.width(), 70), Qt::AlignHCenter, u"年度采购合同"_s);
            y += 90;
            p.setFont(pageFont(10));
            p.drawText(QRectF(0, y, body.width(), 30), Qt::AlignRight, u"合同编号：CG-2026-0318"_s);
            y += 46;
        }
        p.setFont(pageFont(13, QFont::Bold));
        p.drawText(QRectF(0, y, body.width(), 40), u"第 %1 条　%2"_s.arg(page + 1).arg(QStringList {u"交货与安装"_s, u"付款方式"_s, u"质量保证"_s, u"违约责任"_s}[page % 4]));
        y += 50;
        p.setFont(pageFont(10.5));
        for (int i = 0; i < 6; ++i) {
            QRectF used;
            p.drawText(QRectF(0, y, body.width(), 400), Qt::TextWordWrap, u"%1.%2　%3"_s.arg(page + 1).arg(i + 1).arg(clauses[(page + i) % clauses.size()]), &used);
            y += used.height() + 14;
        }
        const QStringList cells {u"品名"_s, u"数量"_s, u"单价（元）"_s, u"金额（元）"_s, u"笔记本电脑"_s, u"40"_s, u"6,280"_s, u"251,200"_s,
            u"显示器"_s, u"40"_s, u"1,190"_s, u"47,600"_s, u"激光打印机"_s, u"6"_s, u"2,350"_s, u"14,100"_s};
        y += 10;
        const qreal wide = body.width() / 4;
        p.setPen(QPen(QColor(0x90, 0x90, 0x90), 1));
        for (int i = 0; i < cells.size(); ++i) {
            const QRectF cell((i % 4) * wide, y + (i / 4) * 40, wide, 40);
            if (i < 4)
                p.fillRect(cell, QColor(0xEE, 0xF3, 0xFA));
            p.drawRect(cell);
        }
        p.setPen(Qt::black);
        for (int i = 0; i < cells.size(); ++i)
            p.drawText(QRectF((i % 4) * wide, y + (i / 4) * 40, wide, 40), Qt::AlignCenter, cells[i]);
        p.setFont(pageFont(9));
        p.drawText(QRectF(0, body.height() - 30, body.width(), 30), Qt::AlignCenter, u"第 %1 页，共 %2 页"_s.arg(page + 1).arg(pages));
    }
    return p.end();
}

bool writeSlide(const QString& path)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QSizeF(960, 540), QPageSize::Point));
    writer.setResolution(144);
    writer.setPageMargins(QMarginsF());
    QPainter p(&writer);
    const QRectF page(0, 0, writer.width(), writer.height());
    p.fillRect(page, QColor(0x14, 0x2B, 0x4D));
    p.setPen(Qt::white);
    p.setFont(pageFont(40, QFont::Bold));
    p.drawText(page.adjusted(120, 200, 0, 0), u"第三季度经营汇报"_s);
    p.setFont(pageFont(18));
    p.drawText(page.adjusted(124, 330, 0, 0), u"市场部　2026 年 10 月"_s);
    const int bars[] {180, 260, 220, 340, 420};
    for (int i = 0; i < 5; ++i)
        p.fillRect(QRectF(1130 + i * 130, 860 - bars[i], 84, bars[i]), QColor(0x5B, 0xB5, 0xF0));
    return p.end();
}

// A scan: a picture of a page, with no text in it.
bool writeScan(const QString& path)
{
    QImage page(1240, 1754, QImage::Format_RGB32);
    page.fill(QColor(0xF6, 0xF2, 0xE8));
    QPainter on(&page);
    on.setPen(QColor(0x30, 0x30, 0x30));
    QFont font = pageFont(1);
    font.setPixelSize(40);
    on.setFont(font);
    on.drawText(QRect(140, 160, 960, 900), Qt::TextWordWrap, u"收据\n\n今收到市场部交来活动场地押金人民币伍仟元整。\n\n经手人：王小明\n2026 年 3 月 18 日"_s);
    on.end();
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setPageMargins(QMarginsF());
    QPainter p(&writer);
    p.drawImage(QRect(0, 0, writer.width(), writer.height()), page);
    return p.end();
}

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

// The smallest PDF, behind a password nobody has.
QByteArray lockedPdf()
{
    const QByteArrayList objects {"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] >>"};
    QByteArray pdf = "%PDF-1.4\n";
    QByteArray table = "0000000000 65535 f \n";
    for (int i = 0; i < objects.size(); ++i) {
        table += QByteArray::number(pdf.size()).rightJustified(10, '0') + " 00000 n \n";
        pdf += QByteArray::number(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    const QByteArray id = "<00112233445566778899AABBCCDDEEFF>";
    const QByteArray start = QByteArray::number(pdf.size());
    return pdf + "xref\n0 4\n" + table + "trailer\n<< /Size 4 /Root 1 0 R /ID [" + id + id + "] /Encrypt << /Filter /Standard /V 1 /R 2 /P -4 /O <"
        + QByteArray(64, 'A') + "> /U <" + QByteArray(64, 'B') + "> >> >>\nstartxref\n" + start + "\n%%EOF\n";
}

} // namespace

bool checkPdfPreview(QQmlEngine* engine, const QDir& output, const QString& file, bool narrow)
{
    // Windows come up in the middle of the screen: never on the user's.
    if (QGuiApplication::platformName() != u"offscreen") {
        wchar_t desktop[64] {};
        ::GetUserObjectInformationW(::GetThreadDesktop(::GetCurrentThreadId()), UOI_NAME, desktop, sizeof desktop - sizeof(wchar_t), nullptr);
        if (desktop[0] == 0 || ::_wcsicmp(desktop, L"Default") == 0) {
            qWarning("--renderer d3d11 needs a desktop of its own");
            return false;
        }
    }
    bool passed = true;
    const auto check = [&](bool okay, const QString& what) {
        passed &= okay;
        qInfo().noquote() << (okay ? u"ok: "_s : u"FAILED: "_s) + what;
    };
    QTemporaryDir temp;
    const auto make = [&](const QString& name, const auto& write, bool downloaded = true) {
        const QString path = temp.filePath(name);
        check(write(path), u"made "_s + name);
        if (downloaded)
            markDownloaded(path);
        return path;
    };
    // Ordinary local PDF (not downloaded): WinShun still draws it natively with
    // sidebar thumbnails and the prominent scrollbar rather than handing it to COM.
    const QString contract = make(u"年度采购合同.pdf"_s, [](const QString& path) { return writeContract(path, 12); }, false);
    const QString slide = make(u"第三季度经营汇报.pdf"_s, writeSlide, false);
    const QString book = make(u"设备手册 3000 页.pdf"_s, [](const QString& path) { return writeContract(path, 3000); });
    const QString scan = make(u"扫描的收据.pdf"_s, writeScan);
    const QString locked = make(u"加密的工资单.pdf"_s, [](const QString& path) { return writeBytes(path, lockedPdf()); });
    const QString damaged = make(u"没下载完的说明书.pdf"_s, [](const QString& path) { return writeBytes(path, "%PDF-1.7\n1 0 obj\n<< /Type /Cata"); });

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
    const qreal dpr = window->devicePixelRatio();
    PdfPageModel& pages = *look.pages();

    const auto item = [&](QStringView name) { return named(window->contentItem(), name); };
    const auto sheets = [&] {
        QList<QQuickItem*> found;
        named(window->contentItem(), u"previewPage", found);
        return found;
    };
    const auto pictures = [&](QStringView name) {
        QList<QQuickItem*> found;
        named(window->contentItem(), name, found);
        return found;
    };
    // Every page there has its picture, pixel for pixel.
    const auto sharp = [&] {
        const auto all = pictures(u"previewPageImage");
        return !all.isEmpty() && std::ranges::all_of(all, [&](const QQuickItem* image) {
            return image->property("status").toInt() == 1 && !image->property("smooth").toBool()
                && std::abs(image->implicitWidth() - image->width() * dpr) < 0.01;
        });
    };
    const auto thumbsSharp = [&] {
        const auto all = pictures(u"previewPdfThumbImage");
        return !all.isEmpty() && std::ranges::all_of(all, [&](const QQuickItem* image) {
            return image->property("status").toInt() == 1 && !image->property("smooth").toBool()
                && std::abs(image->implicitWidth() - image->width() * dpr) < 0.01;
        });
    };
    const auto until = [&](const auto& done, int ms = 8000) {
        QElapsedTimer clock;
        clock.start();
        while (!done() && clock.elapsed() < ms)
            wait(2);
        return done();
    };
    // From asked for to its first page there, and to every page near it sharp.
    const auto showFile = [&](const QString& path, const QStringList& words = {}) {
        const QString native = QDir::toNativeSeparators(path);
        bool blank = false; // the window said it was reading, or had nothing
        const auto watch = QObject::connect(&look, &FilePreview::contentChanged, window, [&] { blank |= look.kind() == FilePreview::Loading; });
        QElapsedTimer clock;
        clock.start();
        look.show({.path = native, .name = QFileInfo(path).fileName(), .words = words});
        until([&] { return !look.reading() && look.isShowing(native); });
        const qint64 shown = clock.nsecsElapsed();
        QString said = u"%1: shown after %2 ms"_s.arg(QFileInfo(path).fileName()).arg(shown / 1e6, 0, 'f', 0);
        if (look.kind() == FilePreview::Pages) {
            until(sharp);
            said += u", its pages drawn after %1 ms (%2 pages)"_s.arg(clock.nsecsElapsed() / 1e6, 0, 'f', 0).arg(pages.pageCount());
        }
        QObject::disconnect(watch);
        qInfo().noquote() << u"time: "_s + said + (blank ? u" (by way of an empty window)"_s : QString());
        wait(60);
    };
    const auto grab = [&](const QString& name) {
        wait(50);
        const QImage image = window->grabWindow();
        check(!image.isNull() && image.save(output.filePath(name)), u"saved "_s + name);
        return image;
    };
    const auto wheel = [&](int angle, Qt::KeyboardModifiers modifiers = {}) {
        auto* flick = item(u"previewPages");
        const QPointF at = flick->mapToScene({flick->width() / 2, flick->height() / 2});
        QWheelEvent event(at, window->mapToGlobal(at), {}, {0, angle}, Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto click = [&](QQuickItem* on) {
        const QPointF at = on->mapToScene({on->width() / 2, on->height() / 2});
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, at, window->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
            QCoreApplication::sendEvent(window, &event);
        }
    };
    const auto onPixels = [&] {
        const auto all = sheets();
        return !all.isEmpty() && std::ranges::all_of(all, [&](const QQuickItem* sheet) {
            const QPointF at = sheet->mapToScene({0, 0}) * dpr;
            return std::abs(at.x() - std::round(at.x())) < 0.01 && std::abs(at.y() - std::round(at.y())) < 0.01;
        });
    };

    if (!file.isEmpty()) { // one there is: a copy of it, its pictures and times only
        const QString copy = temp.filePath(QFileInfo(file).fileName());
        check(QFile::copy(file, copy), u"copied it"_s);
        markDownloaded(copy);
        showFile(copy);
        check(look.kind() == FilePreview::Pages, u"its pages"_s);
        grab(u"pdf-own.png"_s);
        look.scroll(FilePreview::PageDown);
        until(sharp);
        grab(u"pdf-own-next.png"_s);
        qint64 total = 0;
        qint64 longest = 0;
        const int steps = std::min(pages.pageCount(), 40);
        auto* own = item(u"previewPages");
        for (int i = 1; i <= steps && own; ++i) { // the end of a jump to a page: until it is drawn
            QElapsedTimer clock;
            clock.start();
            own->setProperty("contentY", (own->property("contentHeight").toReal() - own->height()) * i / steps);
            until(sharp);
            total += clock.nsecsElapsed();
            longest = std::max(longest, clock.nsecsElapsed());
        }
        qInfo().noquote() << u"time: %1 jumps, drawn after %2 ms, %3 ms at the most"_s.arg(steps)
                                 .arg(total / 1e6 / std::max(1, steps), 0, 'f', 0).arg(longest / 1e6, 0, 'f', 0);
        look.close();
        return passed;
    }

    showFile(contract);
    check(look.kind() == FilePreview::Pages, u"a local PDF opens natively by its pages"_s);
    check(look.plain() == FilePreview::Formatted, u"nothing to say under it"_s);
    check(look.summary().contains(u"12"), u"it says how many: "_s + look.summary());
    check(sharp(), u"its pages have the pixels they are shown on"_s);
    check(onPixels(), u"and are on the screen's"_s);
    auto* thumbsRail = item(u"previewPdfThumbs");
    auto* thumbsToggle = item(u"previewPdfThumbsToggle");
    auto* pageBar = item(u"previewPagesBar");
    check(pageBar && pageBar->isVisible() && pageBar->property("prominent").toBool(), u"the prominent right scrollbar is visible"_s);
    if (pageBar) {
        const qreal barRight = pageBar->mapToScene({pageBar->width(), 0}).x();
        check(barRight <= window->width() - frame.resizeMargin(dpr) + 1.0,
            u"right scrollbar clears the window resize edge: %1 vs %2"_s.arg(barRight).arg(window->width() - frame.resizeMargin(dpr)));
    }
    if (narrow) {
        check(!thumbsRail || !thumbsRail->isVisible(), u"narrow window hides the thumbnail sidebar"_s);
        check(!thumbsToggle || !thumbsToggle->isVisible(), u"narrow window hides the thumbnail toggle"_s);
    } else {
        check(thumbsRail && thumbsRail->isVisible(), u"wide window shows the thumbnail sidebar"_s);
        check(thumbsToggle && thumbsToggle->isVisible(), u"wide window shows the thumbnail toggle"_s);
        check(until(thumbsSharp, 4000), u"sidebar thumbnails render sharp"_s);
    }
    grab(u"pdf-contract.png"_s);
    auto* flick = item(u"previewPages");
    check(flick && flick->property("contentHeight").toReal() > 12 * 300, u"as long as all its pages"_s);
    if (!flick)
        return false;

    if (!narrow && thumbsRail && thumbsToggle) {
        // Clicking a thumbnail jumps directly to that page.
        QList<QQuickItem*> thumbs;
        named(thumbsRail, u"previewPdfThumb", thumbs);
        QQuickItem* fourth = nullptr;
        for (QQuickItem* t : thumbs)
            if (t->property("pageNumber").toInt() == 4)
                fourth = t;
        check(fourth != nullptr, u"page 4 thumbnail is instantiated"_s);
        if (fourth) {
            click(fourth);
            check(until(sharp, 3000), u"pages render sharp after thumbnail jump"_s);
            check(pages.currentPage() == 4, u"clicking thumbnail 4 jumped to page %1"_s.arg(pages.currentPage()));
            grab(u"pdf-contract-thumb-jump.png"_s);
        }
        // Toggling the thumbnail sidebar hides it and re-lays pages cleanly, then restores it.
        click(thumbsToggle);
        wait(150);
        check(!thumbsRail->isVisible() && until(sharp, 3000) && onPixels(), u"toggling thumbnails off keeps pages sharp on whole pixels"_s);
        grab(u"pdf-contract-no-thumbs.png"_s);
        click(thumbsToggle);
        wait(150);
        check(thumbsRail->isVisible() && until(sharp, 3000) && until(thumbsSharp, 3000) && onPixels(),
            u"toggling thumbnails back on restores sharp pages and thumbnails"_s);
        look.scroll(FilePreview::Top);
        wait(150);
        check(pages.currentPage() == 1, u"back to page 1 before wheel check"_s);
    }

    // Pressing on the prominent scrollbar track jumps straight there and holds the page pill visible.
    if (pageBar && pageBar->isVisible()) {
        const QPointF trackPt = pageBar->mapToScene({pageBar->width() / 2, pageBar->height() * 0.65});
        QMouseEvent press(QEvent::MouseButtonPress, trackPt, window->mapToGlobal(trackPt), Qt::LeftButton, Qt::LeftButton, {});
        QCoreApplication::sendEvent(window, &press);
        wait(50);
        const int jumped = pages.currentPage();
        auto* number = item(u"previewPageNumber");
        check(jumped >= 5 && jumped <= 11, u"clicking prominent scrollbar track jumped to page %1"_s.arg(jumped));
        check(number && number->isVisible(), u"page indicator stays visible while holding the scrollbar"_s);
        QMouseEvent release(QEvent::MouseButtonRelease, trackPt, window->mapToGlobal(trackPt), Qt::LeftButton, Qt::NoButton, {});
        QCoreApplication::sendEvent(window, &release);
        look.scroll(FilePreview::Top);
        wait(150);
    }

    // The wheel: three lines a notch, at rest on whole pixels, its number shown.
    wheel(-120);
    wait(330);
    const qreal notch = flick->property("contentY").toReal();
    check(std::abs(notch - 108) <= 1, u"a notch of the wheel: %1 px"_s.arg(notch));
    check(onPixels(), u"at rest on whole pixels"_s);
    for (int i = 0; i < 12; ++i)
        wheel(-120);
    wait(400);
    check(pages.currentPage() >= 2, u"twelve more: page %1"_s.arg(pages.currentPage()));
    if (auto* number = item(u"previewPageNumber"))
        check(number->isVisible() && number->width() < flick->width() - 20, u"which page it is, while it scrolls"_s);
    until(sharp);
    grab(u"pdf-contract-scrolled.png"_s);
    wait(1500);
    if (auto* number = item(u"previewPageNumber"))
        check(!number->isVisible(), u"... and no longer than that"_s);

    // The keys (#795), as the launcher and Explorer send them.
    const int before = pages.currentPage();
    for (int i = 0; i < 4; ++i)
        look.scroll(FilePreview::PageDown);
    check(pages.currentPage() > before, u"PageDown: page %1 to %2"_s.arg(before).arg(pages.currentPage()));
    look.scroll(FilePreview::Bottom);
    check(pages.currentPage() == 12, u"End: the last page"_s);
    check(onPixels(), u"on whole pixels there too"_s);
    look.scroll(FilePreview::Top);
    check(pages.currentPage() == 1, u"Home: the first"_s);

    // Larger: about the pointer, stretched at once and sharp a moment later.
    wheel(120, Qt::ControlModifier);
    wheel(120, Qt::ControlModifier);
    check(std::abs(pages.zoom() - 1.44) < 0.001, u"Ctrl and the wheel: %1 times"_s.arg(pages.zoom()));
    // What is in sight of a page too large to be drawn whole.
    const auto partReady = [&] {
        return std::ranges::any_of(pictures(u"previewPagePart"), [&](const QQuickItem* part) {
            return part->isVisible() && part->property("status").toInt() == 1 && std::abs(part->implicitWidth() - part->width() * dpr) < 0.01;
        });
    };
    check(until([&] { return sharp() || partReady(); }, 3000), u"sharp again at the new size"_s);
    check(onPixels(), u"on whole pixels, zoomed"_s);
    grab(u"pdf-contract-zoomed.png"_s);
    for (int i = 0; i < (narrow ? 10 : 7); ++i)
        look.zoom(FilePreview::ZoomIn);
    check(until(partReady, 4000), u"%1 times: what is in sight is drawn at that size"_s.arg(pages.zoom()));
    grab(u"pdf-contract-large.png"_s);
    flick->setProperty("contentX", flick->property("contentX").toReal() + flick->width() * 0.6);
    wait(30);
    check(until(partReady, 4000), u"and where it is dragged to"_s);
    look.zoom(FilePreview::ZoomReset);
    check(until(sharp, 3000) && !partReady(), u"back as wide as the window"_s);

    // Its text, from the page it is at; and back there.
    while (pages.currentPage() < 5)
        look.scroll(FilePreview::PageDown);
    const int left = pages.currentPage();
    auto* toText = item(u"previewPdfText");
    check(toText && toText->isVisible(), u"a button for its text"_s);
    if (toText) {
        const QRect place = window->geometry();
        click(toText);
        until([&] { return !look.reading() && look.kind() == FilePreview::Text; });
        check(window->geometry() == place, u"in the window as it was"_s);
        check(look.kind() == FilePreview::Text && look.hasText() && look.paged(), u"its text, to pick and copy"_s);
        wait(120);
        check(look.startRow() > 0 && look.lineAt(look.startRow()).contains(QString::number(left)),
            u"from the page it was at (%1): "_s.arg(left) + look.lineAt(look.startRow()));
        if (auto* lines = item(u"previewTextLines")) {
            int row = -1;
            QMetaObject::invokeMethod(lines, "indexAt", Q_RETURN_ARG(int, row), Q_ARG(double, 5.0), Q_ARG(double, lines->property("contentY").toReal() + 2));
            const bool atBottom = lines->property("atYEnd").toBool();
            check(row == look.startRow() || (atBottom && row >= 0 && row <= look.startRow()),
                u"at the top of the view: row %1 of %2 (atBottom=%3)"_s.arg(row).arg(look.startRow()).arg(atBottom));
        }
        grab(u"pdf-contract-text.png"_s);
        click(toText);
        until([&] { return !look.reading() && look.kind() == FilePreview::Pages; });
        until(sharp);
        check(window->geometry() == place && look.kind() == FilePreview::Pages && pages.currentPage() == left, u"its pages again, at page %1"_s.arg(pages.currentPage()));
    }

    // The words searched for: it opens at them, and they are marked.
    showFile(contract, {u"违约金"_s});
    const QImage marked = grab(u"pdf-contract-words.png"_s);
    int yellow = 0;
    for (int y = 0; y < marked.height(); ++y)
        for (int x = 0; x < marked.width(); ++x)
            yellow += marked.pixel(x, y) == qRgb(0xFF, 0xE0, 0x8A);
    check(yellow > (narrow ? 25 : 200), u"the words are marked: %1 px"_s.arg(yellow));

    // One slide: a window as high as it, no bare half under it, and no thumbnail sidebar.
    showFile(slide);
    check(look.kind() == FilePreview::Pages && pages.pageCount() == 1, u"a slide"_s);
    check(!thumbsRail || !thumbsRail->isVisible(), u"single-page PDF hides the thumbnail sidebar"_s);
    check(!thumbsToggle || !thumbsToggle->isVisible(), u"single-page PDF hides the thumbnail toggle"_s);
    if (!narrow)
        check(window->height() < window->width(), u"in a window of its shape: %1 x %2"_s.arg(window->width()).arg(window->height()));
    grab(u"pdf-slide.png"_s);

    // A book: as quick, and no more of it here than is looked at.
    wait(300);
    const qint64 memory = privateBytes();
    showFile(book);
    check(pages.pageCount() == 3000, u"3000 pages"_s);
    check(sheets().size() <= 6, u"%1 of them made"_s.arg(sheets().size()));
    QElapsedTimer clock;
    clock.start();
    int most = 0;
    qint64 slowest = 0;
    for (int i = 1; i <= 150; ++i) { // the scroll bar dragged through it
        QElapsedTimer step;
        step.start();
        flick->setProperty("contentY", flick->property("contentHeight").toReal() * i / 151);
        slowest = std::max(slowest, step.nsecsElapsed());
        wait(4);
        most = std::max(most, static_cast<int>(sheets().size()));
    }
    check(most <= 6, u"never more than %1 made"_s.arg(most));
    QElapsedTimer settle;
    settle.start();
    check(until(sharp), u"drawn where it stops"_s);
    qInfo().noquote() << u"time: a step through the book took %1 ms at the most; drawn %2 ms after the last"_s.arg(slowest / 1e6, 0, 'f', 1)
                             .arg(settle.nsecsElapsed() / 1e6, 0, 'f', 0);
    // The pictures are in memory shared with the reader, which neither has as its own.
    qreal pixels = 0;
    for (const QQuickItem* image : pictures(u"previewPageImage"))
        pixels += image->implicitWidth() * image->implicitHeight();
    qInfo().noquote() << u"memory: %1 MB more with the book open, and %2 MB of pictures"_s.arg((privateBytes() - memory) / 1048576.0, 0, 'f', 1)
                             .arg(pixels * 4 / 1048576, 0, 'f', 1);
    grab(u"pdf-book.png"_s);

    // Nothing to copy in a scan; one behind a password, or damaged: why.
    showFile(scan);
    check(look.kind() == FilePreview::Pages, u"a scan"_s);
    look.togglePages();
    until([&] { return !look.reading() && look.kind() != FilePreview::Pages; });
    check(look.kind() == FilePreview::Message && look.paged(), u"it says there is no text: "_s + look.message());
    grab(u"pdf-scan-text.png"_s);
    look.togglePages();
    until([&] { return !look.reading() && look.kind() == FilePreview::Pages; });
    until(sharp);
    grab(u"pdf-scan.png"_s);
    showFile(locked);
    check(look.kind() == FilePreview::Facts, u"behind a password: "_s + look.facts().value(3));
    grab(u"pdf-locked.png"_s);
    showFile(damaged);
    check(look.kind() == FilePreview::Facts, u"damaged: "_s + look.facts().value(3));
    grab(u"pdf-damaged.png"_s);

    // A copied PDF, beside the clipboard's list (ClipFilePreview.qml).
    {
        FilePreview copied(u"clippreview"_s, true);
        copied.addImageProviders(engine);
        QQmlComponent side(engine);
        side.setData(R"(import QtQuick
import WinShun
Window {
    required property FilePreview look
    required property string path
    width: 400; height: 520; color: Theme.background
    ClipFilePreview {
        anchors.fill: parent
        metrics: Theme.metrics
        path: parent.Window.window.path
        isDir: false
        file: ({name: path.split("\\").pop(), folder: "D:\\合同", icon: look.iconUrl})
        host: QtObject {
            property FilePreview filePreview: look
            function showFile(item, path, isDir, dark) {}
            function copyText(text, plain) {}
        }
    }
})", QUrl(u"qrc:/pdf-preview-probe.qml"_s));
        const QString native = QDir::toNativeSeparators(contract);
        std::unique_ptr<QObject> made(side.createWithInitialProperties({{u"look"_s, QVariant::fromValue(&copied)}, {u"path"_s, native}}));
        auto* sideWindow = qobject_cast<QQuickWindow*>(made.get());
        check(sideWindow, u"the clipboard's side preview loads: "_s + side.errorString());
        if (sideWindow) {
            sideWindow->show();
            copied.show({.path = native, .name = QFileInfo(contract).fileName()});
            const auto drawn = [&] {
                auto* page = named(sideWindow->contentItem(), u"previewPageImage");
                return copied.kind() == FilePreview::Pages && page && page->implicitWidth() > 100 && !page->property("smooth").toBool();
            };
            check(until(drawn), u"a copied PDF's pages, sharp"_s);
            auto* toText2 = named(sideWindow->contentItem(), u"previewPdfText");
            check(toText2 && toText2->isVisible(), u"and the button for its text"_s);
            wait(100);
            check(sideWindow->grabWindow().save(output.filePath(u"pdf-clipboard.png"_s)), u"saved pdf-clipboard.png"_s);
            // Toggling thumbnails on another FilePreview instance (e.g. Space preview vs Alt+P / clipboard)
            // must notify this instance so its sidebar and button stay in sync.
            sideWindow->resize(600, 520);
            auto* sideThumbs = named(sideWindow->contentItem(), u"previewPdfThumbs");
            auto* sideToggle = named(sideWindow->contentItem(), u"previewPdfThumbsToggle");
            check(until([&] { return sideThumbs && sideThumbs->isVisible() && sideToggle && sideToggle->isVisible(); }, 2000),
                u"wide clipboard PDF preview shows its thumbnail sidebar"_s);
            int syncedSignals = 0;
            QObject::connect(&copied, &FilePreview::pdfThumbnailsChanged, &copied, [&] { ++syncedSignals; });
            look.togglePdfThumbnails();
            wait(100);
            check(syncedSignals == 1 && sideThumbs && !sideThumbs->isVisible()
                    && sideToggle && !sideToggle->property("active").toBool(),
                u"toggling thumbnails on another preview hides this sidebar in sync"_s);
            look.togglePdfThumbnails();
            wait(100);
            check(syncedSignals == 2 && sideThumbs && sideThumbs->isVisible()
                    && sideToggle && sideToggle->property("active").toBool(),
                u"toggling thumbnails back on restores this sidebar in sync"_s);
            copied.close();
        }
    }

    // From one to the next, as the arrows do: no empty window between them.
    showFile(contract);
    showFile(slide);
    // Closing via the × button (closeByUser) and opening another PDF (#831).
    auto* closeBtn = item(u"previewClose");
    check(closeBtn && closeBtn->isVisible(), u"close button is visible"_s);
    if (closeBtn) {
        click(closeBtn);
        wait(100);
        check(!look.isOpen() && !window->isVisible() && pages.pageCount() == 0,
            u"clicking × closes the PDF preview cleanly"_s);
    }
    showFile(contract);
    check(look.isOpen() && window->isVisible() && look.kind() == FilePreview::Pages && sharp(),
        u"another PDF opens cleanly after closing with ×"_s);
    look.close();
    check(pages.pageCount() == 0 && sheets().isEmpty(), u"closed: nothing of it stays"_s);
    wait(300);
    check(QFile::remove(contract), u"and the file is free"_s);
    root.reset();
    return passed;
}

} // namespace ws::preview
