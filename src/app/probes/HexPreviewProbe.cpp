#include "HexPreviewProbe.h"

#include "FilePreview.h"
#include "HexRows.h"
#include "Preview.h"
#include "WindowFrame.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>

#include <windows.h>
#include <psapi.h>

#include <atomic>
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

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size();
}

QByteArray sampleFirmware(int totalBytes)
{
    QByteArray data(totalBytes, '\xFF');
    // ARM Cortex-M4 vector table (MSP 0x20020000, Reset_Handler 0x08000181, NMI, HardFault).
    const unsigned char header[] {
        0x00, 0x00, 0x02, 0x20, 0x81, 0x01, 0x00, 0x08, 0xA5, 0x01, 0x00, 0x08, 0xB1, 0x01, 0x00, 0x08,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC9, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00,
    };
    std::memcpy(data.data(), header, sizeof header);
    const QByteArray banner("STM32F407_BOOT v2.4.1  BUILD 2026-12-28\0\0\0\0\xDE\xAD\xBE\xEF", 47);
    std::memcpy(data.data() + 0x20, banner.constData(), static_cast<std::size_t>(banner.size()));
    for (int i = 0x60; i < std::min(totalBytes, 4096); ++i)
        data[i] = static_cast<char>((i * 73 + 19) & 0xFF);
    return data;
}

qint64 privateCommitKb()
{
    PROCESS_MEMORY_COUNTERS_EX pmc {};
    pmc.cb = sizeof pmc;
    if (!::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof pmc))
        return -1;
    return static_cast<qint64>(pmc.PrivateUsage / 1024);
}

} // namespace

bool checkHexPreview(QQmlEngine* engine, const QDir& output, bool narrow, int width)
{
    keepWindowsUnseen();
    bool passed = true;
    const auto check = [&](bool okay, const QString& what) {
        passed &= okay;
        qInfo().noquote() << (okay ? u"ok: "_s : u"FAILED: "_s) + what;
    };

    QTemporaryDir temp;
    if (!temp.isValid())
        return false;
    const QString firmware = temp.filePath(u"stm32f407_bootloader.bin"_s);
    const QString flashFF = temp.filePath(u"erased_nor_flash.bin"_s);
    const QString calibDat = temp.filePath(u"sensor_calibration.dat"_s);
    const QString emptyBin = temp.filePath(u"empty_patch.bin"_s);
    check(writeBytes(firmware, sampleFirmware(320 * 1024)), u"made 320 KB firmware .bin"_s);
    check(writeBytes(flashFF, QByteArray(4096, '\xFF')), u"made all-0xFF flash .bin"_s);
    {
        QByteArray dat;
        dat.append("\x7F\x45\x4C\x46\x01\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00", 16);
        dat.append("CALIB_OK_CH01\x00\x02\x03", 16);
        dat.append(QByteArray(96, '\xAA'));
        check(writeBytes(calibDat, dat), u"made binary .dat"_s);
    }
    check(writeBytes(emptyBin, {}), u"made empty .bin"_s);

    FilePreview look;
    look.setBuiltInOnly(true);
    look.addImageProviders(engine);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"PreviewWindow"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"preview"_s, QVariant::fromValue(&look)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"preview window loads: "_s + component.errorString());
    if (!window)
        return false;
    window->create();
    frame.setWindow(window);
    frame.setResizable(true);
    look.setWindowFactory([window] { return window; });
    look.setStandalone(QGuiApplication::primaryScreen());
    if (narrow)
        look.setUserSize(QSize(360, 420));
    else if (width > 0)
        look.setUserSize(QSize(width, 520));

    const auto showFile = [&](const QString& path) {
        const QString native = QDir::toNativeSeparators(path);
        QElapsedTimer clock;
        clock.start();
        look.show({.path = native, .name = QFileInfo(path).fileName()});
        for (int i = 0; i < 400 && (look.reading() || !look.isShowing(native) || look.kind() == FilePreview::Loading); ++i)
            wait(10);
        const qint64 elapsed = clock.elapsed();
        wait(120);
        window->grabWindow();
        return elapsed;
    };
    const auto grab = [&](const QString& file) {
        wait(40);
        const QImage image = window->grabWindow();
        check(!image.isNull() && image.save(output.filePath(file)), u"saved "_s + file);
    };

    // Warm up D3D11 window once with empty.bin so load latency and memory delta
    // measure Hex preview itself rather than cold RHI device creation.
    showFile(emptyBin);
    check(look.kind() == FilePreview::Message && !look.message().isEmpty(), u"empty .bin shows empty-file message"_s);

    const qint64 memBeforeKb = privateCommitKb();
    const qint64 loadMs = showFile(firmware);
    const qint64 memAfterKb = privateCommitKb();
    qInfo("HexPreviewProbe: 320 KB .bin loaded in %lld ms (warm), private commit delta %+lld KB (width=%d, bpr=%d)",
        loadMs, memAfterKb - memBeforeKb, window->width(), look.hexRows()->bytesPerRow());

    check(look.kind() == FilePreview::Hex, u".bin opens directly in Hex mode"_s);
    check(look.hexAvailable() && look.hexMode(), u"hexAvailable and hexMode are true for .bin"_s);
    check(look.hexRows()->byteCount() == static_cast<int>(kHexPreviewBytes) && look.hexRows()->truncated(),
        u"320 KB .bin loads first 256 KB and marks truncated"_s);
    check(look.hasText() && look.canScroll(), u"Hex preview supports copy/selectAll and keyboard scrolling"_s);
    const int expectedBpr = narrow ? 8 : 16;
    check(look.hexRows()->bytesPerRow() == expectedBpr,
        u"bytesPerRow=%1 (expected %2 at window width %3)"_s.arg(look.hexRows()->bytesPerRow()).arg(expectedBpr).arg(window->width()));

    // Verify file handle is NOT held open while previewing.
    {
        const HANDLE probeWrite = ::CreateFileW(QDir::toNativeSeparators(firmware).toStdWString().c_str(),
            GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        check(probeWrite != INVALID_HANDLE_VALUE, u"preview does not lock the .bin file"_s);
        if (probeWrite != INVALID_HANDLE_VALUE)
            ::CloseHandle(probeWrite);
    }

    // Verify header column geometry: no overlap and no clipping out of header width.
    auto* hexHeader = named(window->contentItem(), u"previewHexHeader"_s);
    auto* offLbl = named(window->contentItem(), u"previewHexOffsetHeader"_s);
    auto* bytesLbl = named(window->contentItem(), u"previewHexBytesHeader"_s);
    auto* asciiLbl = named(window->contentItem(), u"previewHexAsciiHeader"_s);
    check(hexHeader && offLbl && bytesLbl && asciiLbl, u"hex column header items exist"_s);
    if (hexHeader && offLbl && bytesLbl && asciiLbl) {
        const qreal offRight = offLbl->x() + std::min(offLbl->width(), offLbl->implicitWidth());
        const qreal bytesRight = bytesLbl->x() + bytesLbl->implicitWidth();
        const qreal asciiRight = asciiLbl->x() + std::min(asciiLbl->width(), asciiLbl->implicitWidth());
        check(offRight <= bytesLbl->x() - 2, u"offset header does not overlap bytes header"_s);
        check(bytesRight <= asciiLbl->x() - 2, u"bytes header does not overlap ASCII header"_s);
        check(asciiRight <= hexHeader->width() - 4, u"ASCII header stays inside preview width"_s);
    }

    // Verify top window header has no overlap between title and buttons.
    auto* nameLbl = named(window->contentItem(), u"previewName"_s);
    auto* hexBtn = named(window->contentItem(), u"previewHex"_s);
    check(nameLbl && hexBtn && hexBtn->isVisible(), u"previewName and HexButton are visible"_s);
    if (nameLbl && hexBtn) {
        const qreal nameRight = nameLbl->mapToScene(QPointF(nameLbl->width(), 0)).x();
        const qreal btnLeft = hexBtn->mapToScene(QPointF(0, 0)).x();
        check(nameRight <= btnLeft + 1, u"file title does not overlap header buttons"_s);
    }

    grab(u"hex-firmware.png"_s);

    // Verify keyboard scrolling and selectAll.
    auto* hexList = named(window->contentItem(), u"previewHexRows"_s);
    check(hexList != nullptr, u"hex ListView exists"_s);
    if (hexList) {
        check(look.scroll(FilePreview::PageDown), u"scroll(PageDown) accepted"_s);
        wait(40);
        check(hexList->property("contentY").toReal() > 0, u"hex ListView scrolled down"_s);
        check(look.scroll(FilePreview::Top), u"scroll(Top) accepted"_s);
        wait(40);
    }
    check(look.selectAll() && look.allSelected(), u"selectAll selects all hex rows"_s);
    check(look.selectedText().startsWith(u"00000000  00 00 02 20"_s), u"selectedText starts with formatted vector table"_s);

    // Toggle .bin -> Facts -> Hex.
    const auto toggle = [&](const char* what) {
        QElapsedTimer clock;
        clock.start();
        look.toggleHex();
        while (clock.elapsed() < 4000 && (look.reading() || look.kind() == FilePreview::Loading))
            wait(1);
        qInfo("HexPreviewProbe: %s toggle took %lld ms", what, clock.elapsed());
        wait(120);
        window->grabWindow();
    };
    toggle("bin to facts (first)");
    check(look.kind() == FilePreview::Facts && look.hexAvailable() && !look.hexMode(),
        u"toggleHex switches .bin cleanly to Facts"_s);
    grab(u"hex-firmware-facts.png"_s);
    // Metadata is still available under an exclusive lock. A second read
    // of the bytes would fail, and checking the path on the UI thread can
    // hang the preview when the file is on a disconnected share.
    const auto checked = std::make_shared<std::atomic_bool>(false);
    const DWORD ui = ::GetCurrentThreadId();
    FilePreview::setReadProbe([checked, ui](const QString&) { *checked = ::GetCurrentThreadId() != ui; });
    const HANDLE locked = ::CreateFileW(QDir::toNativeSeparators(firmware).toStdWString().c_str(),
        GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(locked != INVALID_HANDLE_VALUE, u"held firmware against a second read"_s);
    toggle("bin back to hex (kept)");
    if (locked != INVALID_HANDLE_VALUE)
        ::CloseHandle(locked);
    FilePreview::setReadProbe({});
    check(checked->load(), u"checked the cached file on the reader thread"_s);
    check(look.kind() == FilePreview::Hex && look.hexMode(), u"toggleHex switches .bin back to Hex"_s);
    toggle("bin to facts again (kept)");
    check(look.kind() == FilePreview::Facts && !look.hexMode(), u"toggleHex returns to the kept facts"_s);
    toggle("bin back to hex again (kept)");
    check(look.kind() == FilePreview::Hex && look.hexMode(), u"toggleHex returns to the kept hex view"_s);
    toggle("bin before replacement");
    check(writeBytes(firmware, QByteArray(128, 'A')), u"replaced firmware with a smaller file"_s);
    toggle("bin after resize");
    check(look.hexRows()->byteCount() == 128, u"size change invalidates the kept bytes"_s);
    toggle("bin before same-size change");
    const auto later = QFileInfo(firmware).lastModified().addSecs(10);
    QFile replacement(firmware);
    check(replacement.open(QIODevice::WriteOnly) && replacement.write(QByteArray(128, 'B')) == 128
            && replacement.flush() && replacement.setFileTime(later, QFileDevice::FileModificationTime),
        u"rewrote firmware with a different timestamp"_s);
    replacement.close();
    toggle("bin after timestamp change");
    check(look.allText().startsWith(u"00000000  42 42"_s), u"same-size edit invalidates the kept bytes"_s);

    // All-0xFF erased flash .bin opens directly in Hex (never ANSI mojibake).
    showFile(flashFF);
    check(look.kind() == FilePreview::Hex, u"all-0xFF .bin opens as Hex"_s);
    check(look.hexRowAt(0).contains(u"FF FF FF FF"_s), u"all-0xFF row shows FF bytes"_s);

    // Generic binary .dat opens as Facts first (zero disruption), with Hex toggle available.
    showFile(calibDat);
    check(look.kind() == FilePreview::Facts && look.hexAvailable() && !look.hexMode(),
        u"non-.bin binary opens in Facts with Hex toggle available"_s);
    grab(u"hex-dat-facts.png"_s);
    toggle("dat to hex (first)");
    check(look.kind() == FilePreview::Hex && look.hexMode(), u"toggleHex opens .dat in Hex mode"_s);
    check(look.allText().contains(u"CALIB_OK"_s) && look.allText().contains(u"_CH01"_s),
        u"ASCII column surfaces embedded strings"_s);
    grab(u"hex-dat-toggled.png"_s);
    toggle("dat back to facts (kept)");
    check(look.kind() == FilePreview::Facts && !look.hexMode(), u"toggleHex returns .dat to its kept facts"_s);
    toggle("dat to hex again (kept)");
    check(look.kind() == FilePreview::Hex && look.hexMode(), u"toggleHex returns .dat to its kept hex view"_s);

    look.close();
    check(look.hexRows()->byteCount() == 0, u"close() releases hex buffer"_s);
    root.reset();
    return passed;
}

} // namespace ws::preview
