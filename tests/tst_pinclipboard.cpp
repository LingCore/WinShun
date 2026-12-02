// Real clipboard IO on a private window station, never the user's clipboard.
#include "PinImage.h"
#include "ClipImage.h"
#include "ImageOrigin.h"
#include "platform/ClipboardBorrow.h"
#include "platform/ClipboardWatcher.h"
#include "platform/Paster.h"

#include "ClipboardWin.h" // winshun.sync's

#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonDocument>
#include <QMimeData>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <cmath>
#include <cstring>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;
using namespace ws;
namespace pin = ws::captureplugin::pinimage;

namespace {
QByteArray unicodeBytes(const QString& text)
{
    return QByteArray(reinterpret_cast<const char*>(text.utf16()), (text.size() + 1) * sizeof(char16_t));
}

struct DelayedClipboardData {
    QByteArray bytes;
    UINT format = CF_UNICODETEXT;
    int rendered = 0;
    int unexpectedRenders = 0;
    DWORD renderDelayMs = 0;

    HWND createOwner()
    {
        const HINSTANCE instance = ::GetModuleHandleW(nullptr);
        constexpr auto name = L"WinShun.TestDelayedClipboardData";
        static const ATOM registered = [instance, name] {
            WNDCLASSW type {};
            type.lpfnWndProc = &DelayedClipboardData::windowProc;
            type.hInstance = instance;
            type.lpszClassName = name;
            return ::RegisterClassW(&type);
        }();
        return registered ? ::CreateWindowExW(0, name, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, this) : nullptr;
    }

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE)
            ::SetWindowLongPtrW(window, GWLP_USERDATA,
                reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        auto* offer = reinterpret_cast<DelayedClipboardData*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_RENDERFORMAT && offer) {
            if (wParam != offer->format) {
                ++offer->unexpectedRenders;
                return 0;
            }
            ++offer->rendered;
            if (offer->renderDelayMs)
                ::Sleep(offer->renderDelayMs);
            const HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(offer->bytes.size()));
            if (memory) {
                if (void* data = ::GlobalLock(memory)) {
                    std::memcpy(data, offer->bytes.constData(), static_cast<std::size_t>(offer->bytes.size()));
                    ::GlobalUnlock(memory);
                    if (::SetClipboardData(offer->format, memory))
                        return 0;
                }
                ::GlobalFree(memory);
            }
            return 0;
        }
        return ::DefWindowProcW(window, message, wParam, lParam);
    }
};
} // namespace

class TestPinClipboard : public QObject {
    Q_OBJECT

    QImage m_image {32, 24, QImage::Format_ARGB32_Premultiplied};

    void write(ClipWrite data)
    {
        ClipboardWatcher writer({}, {}); // writing works when history is off
        std::atomic<int> result = -1;
        writer.write(std::move(data), [&](auto sequence) { result = sequence ? 1 : 0; });
        QTRY_COMPARE_WITH_TIMEOUT(result.load(), 1, 3000);
    }

    pin::ClipboardPicture read(pin::LastCapture last = {})
    {
        return std::async(std::launch::async, [this, last] { return pin::readClipboard(last); }).get();
    }

    // With no `owner`, its window is gone by the time the watcher reads it.
    void writeFormats(const std::vector<std::pair<UINT, QByteArray>>& formats, HWND owner = nullptr)
    {
        const HWND window = owner ? owner : ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
            HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(window);
        const auto destroy = qScopeGuard([window, owner] { if (!owner) ::DestroyWindow(window); });
        QVERIFY(::OpenClipboard(window));
        const auto close = qScopeGuard([] { ::CloseClipboard(); });
        ::EmptyClipboard();
        for (const auto& [format, bytes] : formats) {
            if (bytes.isNull()) {
                QVERIFY(owner);
                ::SetClipboardData(format, nullptr);
                QVERIFY(::IsClipboardFormatAvailable(format));
                continue;
            }
            const HGLOBAL handle = ::GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(bytes.size()));
            QVERIFY(handle);
            void* data = ::GlobalLock(handle);
            if (!data) {
                ::GlobalFree(handle);
                QFAIL("GlobalLock failed");
            }
            std::memcpy(data, bytes.constData(), static_cast<std::size_t>(bytes.size()));
            ::GlobalUnlock(handle);
            const bool set = ::SetClipboardData(format, handle) != nullptr;
            if (!set)
                ::GlobalFree(handle);
            QVERIFY(set);
        }
    }

    static QByteArray dib(bool v5)
    {
        const quint32 pixels[] {qRgb(220, 60, 30), qRgb(20, 30, 40)};
        QByteArray bytes;
        if (v5) {
            BITMAPV5HEADER header {};
            header.bV5Size = sizeof header;
            header.bV5Width = 2;
            header.bV5Height = 1;
            header.bV5Planes = 1;
            header.bV5BitCount = 32;
            header.bV5Compression = BI_BITFIELDS;
            header.bV5RedMask = 0x00FF0000;
            header.bV5GreenMask = 0x0000FF00;
            header.bV5BlueMask = 0x000000FF;
            header.bV5AlphaMask = 0xFF000000;
            header.bV5CSType = LCS_sRGB;
            bytes = QByteArray(reinterpret_cast<const char*>(&header), sizeof header);
        } else {
            BITMAPINFOHEADER header {sizeof(BITMAPINFOHEADER)};
            header.biWidth = 2;
            header.biHeight = 1;
            header.biPlanes = 1;
            header.biBitCount = 32;
            header.biCompression = BI_RGB;
            bytes = QByteArray(reinterpret_cast<const char*>(&header), sizeof header);
        }
        bytes.append(reinterpret_cast<const char*>(pixels), sizeof pixels);
        return bytes;
    }

private slots:
    void initTestCase() { m_image.fill(QColor(220, 60, 30)); }

    void copyDuringBorrowIsRecordedWhenLeftOnClipboard()
    {
        const QString text = u"new user copy during shortcut"_s;
        ClipboardWatcher watcher({.record = true}, {});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 3000);
        const int attempts = watcher.diagnosticStatus().value(u"read_attempts"_s).toInt();
        clipboard_borrow::begin();
        bool borrowing = true;
        const auto end = qScopeGuard([&] { if (borrowing) clipboard_borrow::end(0); });
        writeFormats({{CF_UNICODETEXT, unicodeBytes(text)}});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.diagnosticStatus().value(u"read_attempts"_s).toInt() > attempts, 3000);
        clipboard_borrow::end(0); // the borrow left the newer copy alone
        borrowing = false;
        QTRY_COMPARE_WITH_TIMEOUT(watcher.diagnosticStatus().value(u"recent_reads"_s).toArray().last()
                .toObject().value(u"outcome"_s).toString(), u"captured"_s, 1200);
    }

    void laterCopyCancelsHistoryPaste()
    {
        std::promise<std::optional<DWORD>> written;
        auto sequence = written.get_future();
        ClipboardWatcher watcher({}, {});
        watcher.write({.text = u"history A"_s}, [&](auto revision) { written.set_value(revision); });
        QTRY_VERIFY_WITH_TIMEOUT(sequence.wait_for(0ms) == std::future_status::ready, 3000);
        const auto expected = sequence.get();
        QVERIFY(expected);
        QCOMPARE(*expected, ::GetClipboardSequenceNumber());
        {
            QVERIFY(::OpenClipboard(nullptr));
            const auto close = qScopeGuard([] { ::CloseClipboard(); });
            QVERIFY(::GetClipboardData(CF_TEXT)); // Windows synthesizes it from Unicode
        }
        QCOMPARE(*expected, ::GetClipboardSequenceNumber());
        writeFormats({{CF_UNICODETEXT, unicodeBytes(u"later copy B"_s)}});
        QVERIFY(*expected != ::GetClipboardSequenceNumber());
        const auto send = +[](UINT, LPINPUT, int) -> UINT { return 1; };
        const auto result = paste::sendPasteKeys(::GetDesktopWindow(), nullptr, send, expected);
        QCOMPARE(result.error, DWORD{ERROR_REVISION_MISMATCH});
        QCOMPARE(result.sent, UINT{0});
        QCOMPARE(result.requested, UINT{0});
        QCOMPARE(QGuiApplication::clipboard()->text(), u"later copy B"_s);
    }

    void watcherDiagnosticsContainMetadataWithoutPayloads()
    {
        const QString text = u"隐私测试：2026年11月2日 / PRIVATE_CLIPBOARD_CONTENT"_s;
        std::promise<ClipCapture> promise;
        auto captured = promise.get_future();
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture capture) { promise.set_value(std::move(capture)); }});
        watcher.setOptions({true, false});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        QVERIFY(watcher.diagnosticStatus()[u"recent_reads"_s].toArray().isEmpty());
        const UINT privateFormat = ::RegisterClipboardFormatW(L"PRIVATE_FORMAT_NAME_DO_NOT_EXPORT");
        writeFormats({{CF_UNICODETEXT, unicodeBytes(text)}, {privateFormat, QByteArray("PRIVATE_FORMAT_PAYLOAD")}});
        const DWORD sequence = ::GetClipboardSequenceNumber();
        QTRY_VERIFY_WITH_TIMEOUT(captured.wait_for(0ms) == std::future_status::ready, 3000);
        const ClipCapture capture = captured.get();
        QCOMPARE(capture.text, text);
        QTRY_COMPARE_WITH_TIMEOUT(watcher.diagnosticStatus()[u"read_attempts"_s].toInteger(), 1, 3000);
        const auto status = watcher.diagnosticStatus();
        const auto event = status[u"recent_reads"_s].toArray().last().toObject();
        QCOMPARE(event[u"outcome"_s].toString(), u"captured"_s);
        QCOMPARE(event[u"sequence_before"_s].toInteger(), sequence);
        QCOMPARE(event[u"sequence_opened"_s].toInteger(), sequence);
        QCOMPARE(event[u"sequence_after"_s].toInteger(), sequence);
        QCOMPARE(event[u"owner_pid_read"_s].toInteger(), 0);
        QVERIFY(event[u"foreground_fallback"_s].toBool()); // writeFormats destroys its owner window
        const auto unicode = event[u"unicode_text"_s].toObject();
        QCOMPARE(unicode[u"utf16_units"_s].toInteger(), text.size());
        QVERIFY(unicode[u"bytes"_s].toInteger() >= unicodeBytes(text).size());
        QVERIFY(unicode[u"terminated"_s].toBool());
        QVERIFY(!unicode[u"odd_bytes"_s].toBool());
        bool sawUnicode = false, sawPrivate = false;
        for (const auto format : event[u"formats"_s].toArray()) {
            const auto item = format.toObject();
            if (item[u"id"_s].toInt() == CF_UNICODETEXT)
                sawUnicode = item[u"name"_s].toString() == u"CF_UNICODETEXT"_s;
            if (item[u"id"_s].toInt() == static_cast<int>(privateFormat)) {
                sawPrivate = true;
                QVERIFY(!item.contains(u"name"_s));
            }
        }
        QVERIFY(sawUnicode && sawPrivate);
        const QByteArray json = QJsonDocument(status).toJson();
        QVERIFY(!json.contains(text.toUtf8()));
        QVERIFY(!json.contains("PRIVATE_"));
        QVERIFY(!json.contains(capture.hash.toHex()));
        QVERIFY(!json.contains(capture.hash.toBase64()));
        QVERIFY(!json.contains("hash"));
        QVERIFY(!json.contains(QCoreApplication::applicationDirPath().toUtf8()));
    }

    void watcherDiagnosticsRespectPrivacyFlags_data()
    {
        QTest::addColumn<QString>("format");
        QTest::addColumn<QString>("outcome");
        QTest::newRow("excluded-monitoring") << u"ExcludeClipboardContentFromMonitorProcessing"_s << u"monitoring-excluded"_s;
        QTest::newRow("viewer-ignore") << u"Clipboard Viewer Ignore"_s << u"monitoring-excluded"_s;
        QTest::newRow("excluded-history") << u"CanIncludeInClipboardHistory"_s << u"history-excluded"_s;
    }

    void watcherDiagnosticsRespectPrivacyFlags()
    {
        QFETCH(QString, format);
        QFETCH(QString, outcome);
        std::atomic<int> captures = 0;
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture) { ++captures; }});
        watcher.setOptions({true, false});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        writeFormats({{CF_UNICODETEXT, unicodeBytes(u"PRIVATE_PASSWORD_DO_NOT_READ"_s)},
            {::RegisterClipboardFormatW(qUtf16Printable(format)), QByteArray(sizeof(DWORD), '\0')}});
        QTRY_COMPARE_WITH_TIMEOUT(watcher.diagnosticStatus()[u"read_attempts"_s].toInteger(), 1, 3000);
        const auto event = watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject();
        QCOMPARE(event[u"outcome"_s].toString(), outcome);
        QVERIFY(!event.contains(u"unicode_text"_s));
        QVERIFY(!event.contains(u"formats"_s));
        QVERIFY(!event.contains(u"source_exe"_s));
        QCOMPARE(captures.load(), 0);
    }

    void watcherDiagnosticsKeepOnlyTheOutcomeForExcludedApps()
    {
        // This test copies, from a window it keeps: it is the program excluded.
        const HWND owner = ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
            HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(owner);
        const auto destroy = qScopeGuard([owner] { ::DestroyWindow(owner); });
        std::atomic<int> captures = 0;
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture) { ++captures; }});
        watcher.setOptions({true, false, {QFileInfo(QCoreApplication::applicationFilePath()).completeBaseName().toLower()}});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        writeFormats({{CF_UNICODETEXT, unicodeBytes(u"EXCLUDED_APP_TEXT"_s)}}, owner);
        QTRY_COMPARE_WITH_TIMEOUT(watcher.diagnosticStatus()[u"read_attempts"_s].toInteger(), 1, 3000);
        const auto event = watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject();
        QCOMPARE(event[u"outcome"_s].toString(), u"app-excluded"_s);
        QVERIFY(!event.contains(u"open_attempts"_s)); // its clipboard is not even opened
        QVERIFY(!event.contains(u"owner_pid_before"_s));
        QVERIFY(!event.contains(u"formats"_s));
        QVERIFY(!event.contains(u"source_exe"_s));
        QVERIFY(!event.contains(u"source_pid"_s));
        QCOMPARE(captures.load(), 0);
    }

    void watcherDiagnosticsBoundRecordsAndFormatsDuringConcurrentSnapshots()
    {
        ClipboardWatcher watcher({}, {});
        watcher.setOptions({true, false});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        std::atomic<bool> valid = true;
        std::jthread snapshots([&](std::stop_token stop) {
            while (!stop.stop_requested()) {
                const auto status = watcher.diagnosticStatus();
                const auto recent = status[u"recent_reads"_s].toArray();
                if (recent.size() > status[u"max_read_records"_s].toInt())
                    valid = false;
                for (const auto event : recent) {
                    if (event.toObject()[u"formats"_s].toArray().size() > status[u"max_formats_per_read"_s].toInt())
                        valid = false;
                }
                std::this_thread::sleep_for(1ms);
            }
        });
        const int limit = watcher.diagnosticStatus()[u"max_read_records"_s].toInt();
        for (int i = 1; i <= limit + 3; ++i) {
            writeFormats({{CF_UNICODETEXT, unicodeBytes(QString::number(i))}});
            QTRY_COMPARE_WITH_TIMEOUT(watcher.diagnosticStatus()[u"read_attempts"_s].toInteger(), i, 3000);
        }
        QCOMPARE(watcher.diagnosticStatus()[u"recent_reads"_s].toArray().size(), limit);
        std::vector<std::pair<UINT, QByteArray>> offers;
        const int formatLimit = watcher.diagnosticStatus()[u"max_formats_per_read"_s].toInt();
        for (int i = 0; i < formatLimit + 4; ++i) {
            const QString name = u"PRIVATE_FORMAT_%1"_s.arg(i);
            offers.emplace_back(::RegisterClipboardFormatW(qUtf16Printable(name)), QByteArray("private"));
        }
        writeFormats(offers);
        QTRY_COMPARE_WITH_TIMEOUT(watcher.diagnosticStatus()[u"read_attempts"_s].toInteger(), limit + 4, 3000);
        const auto status = watcher.diagnosticStatus();
        const auto recent = status[u"recent_reads"_s].toArray();
        QCOMPARE(recent.size(), limit);
        QCOMPARE(recent.last().toObject()[u"formats"_s].toArray().size(), formatLimit);
        QVERIFY(recent.last().toObject()[u"formats_truncated"_s].toBool());
        QVERIFY(!QJsonDocument(status).toJson().contains("PRIVATE_FORMAT"));
        snapshots.request_stop();
        snapshots.join();
        QVERIFY(valid.load());
    }

    void watcherDiagnosticsReportBusyClipboardAndRecover()
    {
        ClipboardWatcher watcher({}, {});
        watcher.setOptions({true, false});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        writeFormats({{CF_UNICODETEXT, unicodeBytes(u"recover after lock"_s)}});
        const HWND window = ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
            HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        QVERIFY(::OpenClipboard(window));
        bool open = true;
        const auto close = qScopeGuard([&] {
            if (open)
                ::CloseClipboard();
        });
        QTRY_VERIFY_WITH_TIMEOUT(!watcher.diagnosticStatus()[u"recent_reads"_s].toArray().isEmpty(), 3000);
        const auto failed = watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject();
        QCOMPARE(failed[u"outcome"_s].toString(), u"open-failed"_s);
        QCOMPARE(failed[u"open_attempts"_s].toInt(), 10);
        QVERIFY(failed[u"last_open_error"_s].toInteger() != ERROR_SUCCESS);
        QCOMPARE(failed[u"blocker_pid"_s].toInteger(), ::GetCurrentProcessId());
        QCOMPARE(failed[u"blocker_exe"_s].toString(), QFileInfo(QCoreApplication::applicationFilePath()).fileName());
        QVERIFY(!failed.contains(u"unicode_text"_s));
        // The retries of the one held clipboard stay one record.
        QTRY_VERIFY_WITH_TIMEOUT(watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject()[u"read_tries"_s].toInt() >= 2, 3000);
        int failedRecords = 0;
        for (const auto record : watcher.diagnosticStatus()[u"recent_reads"_s].toArray())
            failedRecords += record.toObject()[u"outcome"_s].toString() == u"open-failed"_s;
        QCOMPARE(failedRecords, 1);
        ::CloseClipboard();
        open = false;
        QTRY_COMPARE_WITH_TIMEOUT(watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject()[u"outcome"_s].toString(), u"captured"_s, 3000);
        QVERIFY(watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject()[u"retry"_s].toInt() >= 1);
    }

    void watcherCapturesDelayedUnicodeWithoutExtraRendering_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("officeFormats");
        QTest::addColumn<bool>("wordOwner");
        QTest::newRow("word-document") << u"Short text from a document with many images"_s << true << true;
        QTest::newRow("plain") << u"延迟渲染：2026年11月2日"_s << false << false;
        QTest::newRow("large-document") << QString(64 * 1024 + 1, u'文') << true << false;
        QTest::newRow("over-one-million") << QString(1024 * 1024 + 1, u'文') << true << false;
    }

    void watcherCapturesDelayedUnicodeWithoutExtraRendering()
    {
        QFETCH(QString, text);
        QFETCH(bool, officeFormats);
        QFETCH(bool, wordOwner);
        if (wordOwner && QFileInfo(QCoreApplication::applicationFilePath()).fileName() != u"WINWORD.EXE") {
            // The watcher identifies the actual clipboard owner's executable.
            // Run the same fixture under that name, on this test's private desktop.
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            const QString word = dir.filePath(u"WINWORD.EXE"_s);
            const QString reportPath = dir.filePath(u"word-clipboard.txt"_s);
            QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), word));
            QVERIFY(::OpenClipboard(nullptr));
            const bool emptied = ::EmptyClipboard();
            ::CloseClipboard();
            QVERIFY(emptied);
            STARTUPINFOW startup {sizeof startup};
            ::GetStartupInfoW(&startup);
            QVERIFY(startup.lpDesktop);
            QProcess child;
            child.setCreateProcessArgumentsModifier([&](QProcess::CreateProcessArguments* args) {
                args->startupInfo->lpDesktop = startup.lpDesktop;
            });
            child.start(word, {u"watcherCapturesDelayedUnicodeWithoutExtraRendering:word-document"_s,
                u"-o"_s, reportPath + u",txt"_s});
            QVERIFY2(child.waitForStarted(5000), qPrintable(child.errorString()));
            QVERIFY2(child.waitForFinished(10000), qPrintable(child.errorString()));
            QFile report(reportPath);
            const QByteArray output = report.open(QIODevice::ReadOnly) ? report.readAll() : child.readAllStandardError();
            QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0, output.constData());
            return;
        }
        DelayedClipboardData offer {unicodeBytes(text)};
        if (!officeFormats)
            offer.renderDelayMs = 60;
        const HWND window = offer.createOwner();
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        std::promise<ClipCapture> promise;
        auto captured = promise.get_future();
        std::atomic<bool> fulfilled = false;
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture capture) {
            if (!fulfilled.exchange(true))
                promise.set_value(std::move(capture));
        }});
        watcher.setOptions({true, true});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        {
            QVERIFY(::OpenClipboard(window));
            const auto close = qScopeGuard([] { ::CloseClipboard(); });
            QVERIFY(::EmptyClipboard());
            ::SetClipboardData(CF_UNICODETEXT, nullptr);
            if (officeFormats) {
                for (const auto* name : {L"HTML Format", L"Rich Text Format", L"Object Descriptor", L"Embed Source"}) {
                    const UINT format = ::RegisterClipboardFormatW(name);
                    ::SetClipboardData(format, nullptr);
                    QVERIFY(::IsClipboardFormatAvailable(format));
                }
            }
            ::SetClipboardData(::RegisterClipboardFormatW(L"PRIVATE_DELAYED_FORMAT_DO_NOT_READ"), nullptr);
        }
        QTRY_VERIFY_WITH_TIMEOUT(captured.wait_for(0ms) == std::future_status::ready, 3000);
        QCOMPARE(captured.get().text, text);
        QCOMPARE(offer.rendered, 1);
        QCOMPARE(offer.unexpectedRenders, 0);
        QTRY_VERIFY_WITH_TIMEOUT(watcher.diagnosticStatus()[u"read_attempts"_s].toInteger() >= 1, 3000);
        const auto event = watcher.diagnosticStatus()[u"recent_reads"_s].toArray().first().toObject();
        QCOMPARE(event[u"outcome"_s].toString(), u"captured"_s);
        if (!officeFormats) {
            const auto slow = event[u"slow_reads"_s].toArray();
            QCOMPARE(slow.size(), 1);
            const auto entry = slow.first().toObject();
            QCOMPARE(entry[u"stage"_s].toString(), u"unicode_text"_s);
            QVERIFY(entry[u"elapsed_us"_s].toInteger() >= 50000);
            QVERIFY(event[u"lock_elapsed_us"_s].toInteger() >= entry[u"elapsed_us"_s].toInteger());
        }
        // Windows does not guarantee a sequence change for every rendering.
        // Record the observed values without imposing a discard policy.
        QVERIFY(event[u"sequence_opened"_s].toInteger() > 0);
        QVERIFY(event[u"sequence_after"_s].toInteger() > 0);
        QCOMPARE(event[u"owner_pid_read"_s].toInteger(), ::GetCurrentProcessId());
        QVERIFY(!event[u"foreground_fallback"_s].toBool());
        if (wordOwner)
            QCOMPARE(event[u"source_exe"_s].toString().toLower(), u"winword.exe"_s);
    }

    void watcherKeepsRichTextAtTheHistoryLimit()
    {
        const QString text(64 * 1024, u'文');
        const QByteArray html("<b>bold</b>");
        const QByteArray rtf("{\\rtf1\\b bold}");
        std::promise<ClipCapture> promise;
        auto captured = promise.get_future();
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture capture) { promise.set_value(std::move(capture)); }});
        watcher.setOptions({true, true});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        writeFormats({{CF_UNICODETEXT, unicodeBytes(text)},
            {::RegisterClipboardFormatW(L"HTML Format"), html + '\0'},
            {::RegisterClipboardFormatW(L"Rich Text Format"), rtf + '\0'}});
        QTRY_VERIFY_WITH_TIMEOUT(captured.wait_for(0ms) == std::future_status::ready, 3000);
        const auto copy = captured.get();
        QCOMPARE(copy.text, text);
        QCOMPARE(copy.html, html);
        QCOMPARE(copy.rtf, rtf);
    }

    void watcherStopsAtFirstDecodableImage_data()
    {
        QTest::addColumn<bool>("validGif");
        QTest::newRow("animated-gif") << true;
        QTest::newRow("damaged-gif") << false;
    }

    void watcherStopsAtFirstDecodableImage()
    {
        QFETCH(bool, validGif);
        QFile fixture(QStringLiteral(WINSHUN_TEST_DATA "/clipboard-animated.gif"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const QByteArray gif = fixture.readAll();
        const QByteArray png = encodeClipImage(m_image).data;
        DelayedClipboardData offer {validGif ? gif : QByteArray("damaged"), ::RegisterClipboardFormatW(L"GIF")};
        const HWND window = offer.createOwner();
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        std::promise<ClipCapture> promise;
        auto captured = promise.get_future();
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture capture) { promise.set_value(std::move(capture)); }});
        watcher.setOptions({true, true});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);

        writeFormats({{offer.format, {}}, {::RegisterClipboardFormatW(L"PNG"), png}, {CF_DIBV5, {}}}, window);
        QTRY_VERIFY_WITH_TIMEOUT(watcher.diagnosticStatus()[u"read_attempts"_s].toInt() > 0, 3000);
        watcher.recordHeldNow();
        QTRY_VERIFY_WITH_TIMEOUT(captured.wait_for(0ms) == std::future_status::ready, 3000);
        const ClipCapture copy = captured.get();
        QCOMPARE(copy.kind, ClipKind::Image);
        QCOMPARE(copy.imageData, validGif ? gif : png);
        QCOMPARE(copy.animated, validGif);
        QCOMPARE(offer.rendered, 1);
        QCOMPARE(offer.unexpectedRenders, 0);
    }

    // GitHub #538: a picture copied by a program that draws it only when
    // asked (Qt's own clipboard, which screenshot tools are built on, makes
    // its PNG then), pasted a moment later. The paste has the clipboard to
    // itself: the history reads the picture after, as it was drawn for the
    // paste, not drawn twice.
    void pasteRightAfterPictureCopyIsNotBlocked()
    {
        const QByteArray png = encodeClipImage(m_image).data;
        DelayedClipboardData offer {png, ::RegisterClipboardFormatW(L"PNG")};
        offer.renderDelayMs = 600; // a big picture
        const HWND window = offer.createOwner();
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        std::promise<ClipCapture> promise;
        auto captured = promise.get_future();
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture capture) { promise.set_value(std::move(capture)); }});
        watcher.setOptions({true, true});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);

        writeFormats({{offer.format, {}}}, window);
        QElapsedTimer copied;
        copied.start();
        // A program pasting 0.1 s after the copy: a few tries to open the
        // clipboard, then the picture (drawn on this thread, which pumps).
        std::atomic<int> pasted = -1;
        std::thread paster([&] {
            ::Sleep(100);
            bool open = false;
            for (int attempt = 0; attempt < 5 && !open; ++attempt) {
                open = ::OpenClipboard(nullptr);
                if (!open)
                    ::Sleep(10);
            }
            if (!open) {
                pasted = 0;
                return;
            }
            const HANDLE data = ::GetClipboardData(offer.format);
            pasted = data && ::GlobalSize(data) == static_cast<SIZE_T>(png.size()) ? 1 : 2;
            ::CloseClipboard();
        });
        QTRY_VERIFY_WITH_TIMEOUT(pasted.load() >= 0, 5000);
        paster.join();
        QCOMPARE(pasted.load(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(captured.wait_for(0ms) == std::future_status::ready, 5000);
        QVERIFY(copied.elapsed() >= 1000); // read once a paste right after had its turn
        const ClipCapture copy = captured.get();
        QCOMPARE(copy.kind, ClipKind::Image);
        QCOMPARE(copy.imageData, png);
        QCOMPARE(offer.rendered, 1);
        QCOMPARE(offer.unexpectedRenders, 0);
        const auto event = watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject();
        QCOMPARE(event[u"outcome"_s].toString(), u"captured"_s);
        QVERIFY(event[u"picture_waited_ms"_s].toInteger() >= 1000);
    }

    // The history looked at (or a paste from it) right after a picture was
    // copied: read at once, not when the wait is over. Another copy before
    // that replaces it: the picture was never read, the new copy is.
    void waitingPictureIsReadWhenWanted()
    {
        const QByteArray png = encodeClipImage(m_image).data;
        QList<ClipCapture> captures;
        ClipboardWatcher watcher({}, {.captured = [this, &captures](ClipCapture capture) {
            QMetaObject::invokeMethod(
                this, [&captures, capture = std::move(capture)] { captures.append(capture); }, Qt::QueuedConnection);
        }});
        watcher.setOptions({true, true});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);

        writeFormats({{::RegisterClipboardFormatW(L"PNG"), png}});
        QElapsedTimer copied;
        copied.start();
        QTest::qWait(200);
        QVERIFY(captures.isEmpty());
        watcher.recordHeldNow();
        QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 1, 3000);
        QVERIFY(copied.elapsed() < 1000);
        QCOMPARE(captures[0].kind, ClipKind::Image);
        QCOMPARE(captures[0].imageData, png);

        // Replaced while it waits: only the text that replaced it.
        const QImage other = m_image.flipped(Qt::Horizontal);
        writeFormats({{::RegisterClipboardFormatW(L"PNG"), encodeClipImage(other).data}});
        QTest::qWait(200);
        writeFormats({{CF_UNICODETEXT, unicodeBytes(u"复制的文字"_s)}});
        QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 2, 3000);
        QTest::qWait(1800); // past the wait: the picture replaced never comes
        QCOMPARE(captures.size(), 2);
        QCOMPARE(captures[1].kind, ClipKind::Text);
        QCOMPARE(captures[1].text, u"复制的文字"_s);
        const auto event = watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject();
        QVERIFY(event[u"picture_replaced"_s].toBool());
    }

    // winshun.sync (shunsync::ClipboardWin) with no other device online:
    // what is copied goes nowhere, and the clipboard is not even opened for
    // it (a picture drawn only when asked is never drawn for it).
    void syncReadsNothingWhileNoDeviceIsOnline()
    {
        DelayedClipboardData offer {encodeClipImage(m_image).data, ::RegisterClipboardFormatW(L"PNG")};
        const HWND window = offer.createOwner();
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        std::atomic<int> copies = 0;
        std::atomic<int> asked = 0;
        shunsync::ClipboardWin sync([&](shunsync::Copied) { ++copies; }, {}, [&] {
            ++asked;
            return false;
        });
        QVERIFY(sync.start());

        writeFormats({{offer.format, {}}}, window);
        QTRY_COMPARE_WITH_TIMEOUT(asked.load(), 1, 3000);
        writeFormats({{CF_UNICODETEXT, unicodeBytes(u"复制的文字"_s)}});
        QTRY_COMPARE_WITH_TIMEOUT(asked.load(), 2, 3000);
        QTest::qWait(300);
        QCOMPARE(copies.load(), 0);
        QCOMPARE(offer.rendered, 0);
    }

    // GitHub #538 in winshun.sync: text is sent on at once; a picture copied
    // alone, drawn only when asked, waits for a paste right after the copy
    // (once the sync had read it in 0.15 s, the paste found the clipboard
    // held), and a bitmap with no PNG is made one, the clipboard closed.
    void syncLetsAPasteRightAfterAPictureCopyGoFirst()
    {
        std::mutex mutex;
        std::vector<shunsync::Copied> copies;
        const auto count = [&] {
            const std::lock_guard lock(mutex);
            return copies.size();
        };
        shunsync::ClipboardWin sync([&](shunsync::Copied copy) {
            const std::lock_guard lock(mutex);
            copies.push_back(std::move(copy));
        }, {}, [] { return true; });
        QVERIFY(sync.start());

        QElapsedTimer copied;
        writeFormats({{CF_UNICODETEXT, unicodeBytes(u"复制的文字"_s)}});
        copied.start();
        QTRY_COMPARE_WITH_TIMEOUT(count(), std::size_t(1), 3000);
        QVERIFY(copied.elapsed() < 1000);
        QCOMPARE(copies[0].kind, shunsync::Copied::Kind::Text);
        QCOMPARE(QString::fromStdString(copies[0].text), u"复制的文字"_s);

        const QByteArray png = encodeClipImage(m_image).data;
        DelayedClipboardData offer {png, ::RegisterClipboardFormatW(L"PNG")};
        offer.renderDelayMs = 600; // a big picture
        const HWND window = offer.createOwner();
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        writeFormats({{offer.format, {}}}, window);
        copied.restart();
        std::atomic<int> pasted = -1;
        std::thread paster([&] {
            ::Sleep(300); // past the sync's 0.15 s settle
            bool open = false;
            for (int attempt = 0; attempt < 5 && !open; ++attempt) {
                open = ::OpenClipboard(nullptr);
                if (!open)
                    ::Sleep(10);
            }
            if (!open) {
                pasted = 0;
                return;
            }
            const HANDLE data = ::GetClipboardData(offer.format);
            pasted = data && ::GlobalSize(data) == static_cast<SIZE_T>(png.size()) ? 1 : 2;
            ::CloseClipboard();
        });
        QTRY_VERIFY_WITH_TIMEOUT(pasted.load() >= 0, 5000);
        paster.join();
        QCOMPARE(pasted.load(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(count(), std::size_t(2), 5000);
        QVERIFY(copied.elapsed() >= 1000);
        QCOMPARE(copies[1].kind, shunsync::Copied::Kind::Image);
        QCOMPARE(QByteArray::fromStdString(copies[1].png), png);
        QCOMPARE(copies[1].width, m_image.width());
        QCOMPARE(copies[1].height, m_image.height());
        QCOMPARE(offer.rendered, 1);
        QCOMPARE(offer.unexpectedRenders, 0);

        writeFormats({{CF_DIB, dib(false)}}); // CF_BITMAP is made of it
        QTRY_COMPARE_WITH_TIMEOUT(count(), std::size_t(3), 5000);
        QCOMPARE(copies[2].kind, shunsync::Copied::Kind::Image);
        QCOMPARE(copies[2].width, 2);
        QCOMPARE(copies[2].height, 1);
        const QImage made = QImage::fromData(QByteArray::fromStdString(copies[2].png), "PNG");
        QCOMPARE(made.size(), QSize(2, 1));
        QCOMPARE(made.pixelColor(0, 0), QColor(220, 60, 30));
    }

    void bitmapBeforeAnyCapture()
    {
        write({.imageData = encodeClipImage(m_image).data});
        const auto picture = read();
        QCOMPARE(picture.status, pin::ClipboardStatus::Image);
        QCOMPARE(picture.image.convertToFormat(QImage::Format_ARGB32), m_image.convertToFormat(QImage::Format_ARGB32));
    }

    void nativeBitmaps_data()
    {
        QTest::addColumn<bool>("v5");
        QTest::newRow("CF_DIB") << false;
        QTest::newRow("CF_DIBV5") << true;
    }

    void nativeBitmaps()
    {
        QFETCH(bool, v5);
        writeFormats({{v5 ? CF_DIBV5 : CF_DIB, dib(v5)}});
        const auto picture = read();
        QCOMPARE(picture.status, pin::ClipboardStatus::Image);
        QCOMPARE(picture.image.size(), QSize(2, 1));
        QCOMPARE(picture.image.pixelColor(0, 0), QColor(220, 60, 30));
    }

    void damagedV5FallsBackToDib()
    {
        writeFormats({{CF_DIBV5, QByteArray("damaged")}, {CF_DIB, dib(false)}});
        const auto picture = read();
        QCOMPARE(picture.status, pin::ClipboardStatus::Image);
        QCOMPARE(picture.image.size(), QSize(2, 1));
    }

    void asynchronousOwnCopyRetainsTheCapture()
    {
        write({.text = u"before capture"_s});
        const pin::LastCapture last {u"capture-a"_s, ::GetClipboardSequenceNumber()};
        QCOMPARE(read(last).status, pin::ClipboardStatus::LastCapture); // copy still pending
        write({.imageData = encodeClipImage(m_image).data, .imageOrigin = last.id});
        QVERIFY(::GetClipboardSequenceNumber() != last.clipboardSequence);
        QCOMPARE(read(last).status, pin::ClipboardStatus::LastCapture); // write completed later

        // Pixel equality is not provenance: an external copy of the same pixels
        // is a new clipboard picture, and an older capture's identity is too.
        write({.imageData = encodeClipImage(m_image).data});
        QCOMPARE(read(last).status, pin::ClipboardStatus::Image);
        write({.imageData = encodeClipImage(m_image).data, .imageOrigin = u"older-capture"_s});
        QCOMPARE(read(last).status, pin::ClipboardStatus::Image);
    }

    void externalCopyReplacesOwnImage()
    {
        const pin::LastCapture last {u"last-capture"_s, 0};
        write({.imageData = encodeClipImage(m_image).data, .imageOrigin = last.id});
        QCOMPARE(read(last).status, pin::ClipboardStatus::LastCapture);
        QImage other(17, 19, QImage::Format_ARGB32_Premultiplied);
        other.fill(Qt::blue);
        write({.imageData = encodeClipImage(other).data});
        const auto picture = read(last);
        QCOMPARE(picture.status, pin::ClipboardStatus::Image);
        QCOMPARE(picture.image.convertToFormat(QImage::Format_ARGB32), other.convertToFormat(QImage::Format_ARGB32));
        // Words copied since (GitHub #388): they are what is pinned, as they were copied.
        write({.text = u"text has no picture\r\n第二行"_s});
        const auto words = read(last);
        QCOMPARE(words.status, pin::ClipboardStatus::Text);
        QCOMPARE(words.text, u"text has no picture\r\n第二行"_s);
        QVERIFY(words.image.isNull());
        write({.text = u" \r\n\t"_s}); // only spaces: nothing to pin, the capture may be
        QCOMPARE(read(last).status, pin::ClipboardStatus::Empty);
        write({.text = u"words beside"_s, .imageData = encodeClipImage(m_image).data}); // a picture comes first
        QCOMPARE(read(last).status, pin::ClipboardStatus::Image);
    }

    // Copied words drawn to pin (GitHub #388): a card of the panel's colour,
    // at the monitor's scale, wrapped at a reading width, never endless.
    void textCard()
    {
        const pin::TextLook light {QColor(250, 250, 250), QColor(20, 20, 20), QColor(128, 128, 128), false, {}};
        const QImage one = pin::renderText(u"贴住这一段话 hello"_s, 96, light);
        QVERIFY(!one.isNull());
        QCOMPARE(one.format(), QImage::Format_RGB32);
        QCOMPARE(one.pixelColor(1, 1), QColor(250, 250, 250));
        int ink = 0;
        for (int y = 0; y < one.height(); ++y) {
            for (int x = 0; x < one.width(); ++x)
                ink += one.pixelColor(x, y).lightness() < 120;
        }
        QVERIFY2(ink > 50, qPrintable(QString::number(ink))); // the words are there
        const QImage larger = pin::renderText(u"贴住这一段话 hello"_s, 144, light);
        QVERIFY(std::abs(larger.height() - one.height() * 1.5) <= 4);
        QVERIFY(std::abs(larger.width() - one.width() * 1.5) <= 6);

        const QImage wrapped = pin::renderText(QString(400, u'字'), 96, light);
        QVERIFY(wrapped.width() <= 560 + 2 * 14 + 1);
        QVERIFY(wrapped.height() > 4 * one.height());
        QStringList many;
        for (int i = 0; i < 500; ++i)
            many.append(u"第 %1 行"_s.arg(i));
        const QImage tall = pin::renderText(many.join(u'\n'), 96, light);
        const QImage fifty = pin::renderText(many.mid(0, 50).join(u'\n'), 96, light);
        QVERIFY(tall.height() > fifty.height()); // and the … below
        QVERIFY(tall.height() < fifty.height() + 2 * one.height());
        const QImage endless = pin::renderText(QString(200'000, u'a'), 96, light);
        QVERIFY(!endless.isNull());
        QVERIFY(endless.height() <= tall.height());

        // A see-through panel (the glass style) on an opaque grey of the theme's.
        const pin::TextLook glass {QColor(0, 0, 0, 0), QColor(240, 240, 240), QColor(160, 160, 160), true, {}};
        QCOMPARE(pin::renderText(u"dark"_s, 96, glass).pixelColor(1, 1), QColor(0x2b, 0x2b, 0x2b));
        QVERIFY(pin::renderText(u"  \n\t "_s, 96, light).isNull());
        QVERIFY(pin::renderText({}, 96, light).isNull());

        // renderTextWithLines produces exact selectable line geometry with zero OCR.
        const pin::RenderedText rendered = pin::renderTextWithLines(u"第一行 hello\n  indented world"_s, 96, light);
        QVERIFY(!rendered.image.isNull());
        QCOMPARE(rendered.lines.size(), 2);
        QCOMPARE(rendered.lines[0].text, u"第一行 hello"_s);
        QCOMPARE(rendered.lines[1].text, u"indented world"_s);
        for (const auto& rl : rendered.lines) {
            QCOMPARE(rl.quad.size(), 4);
            QVERIFY(rendered.image.rect().contains(rl.quad.boundingRect().toAlignedRect()));
            QCOMPARE(rl.chars.size(), rl.text.size());
        }
    }

    void qtFallbackCarriesTheSameOrigin()
    {
        auto* data = new QMimeData;
        data->setImageData(m_image);
        data->setData(QString::fromLatin1(kImageOriginMime), QByteArray("qt-fallback\0", 12));
        QGuiApplication::clipboard()->setMimeData(data);
        auto result = std::async(std::launch::async, [this] {
            return pin::readClipboard({u"qt-fallback"_s, 0});
        });
        // Pump Windows delayed-render messages while the worker reads Qt's offer.
        QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(0ms) == std::future_status::ready, 3000);
        QCOMPARE(result.get().status, pin::ClipboardStatus::LastCapture);
        QGuiApplication::clipboard()->clear();
    }

    void copiedFilesUseTheProductionWicDecoder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = dir.filePath(u"图片"_s);
        QVERIFY(QDir().mkpath(folder));
        const QString path = folder + u"/照片.tiff"_s;
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray tiff = QByteArray::fromBase64(
            "SUkqAAgAAAAKAAABBAABAAAAAQAAAAEBBAABAAAAAQAAAAIBAwADAAAAhgAAAAMBAwABAAAAAQAAAAYBAwABAAAAAgAAABEBBAABAAAAjAAAABUBAwABAAAAAwAAABYBBAABAAAAAQAAABcBBAABAAAAAwAAABwBAwABAAAAAQAAAAAAAAAIAAgACADcPB4=");
        QCOMPARE(file.write(tiff), tiff.size());
        file.close();
        const QString text = dir.filePath(u"first.txt"_s);
        QFile first(text);
        QVERIFY(first.open(QIODevice::WriteOnly));
        QVERIFY(first.write("not a picture") > 0);
        first.close();
        // No Qt image plugins: TIFF is exactly the format rejected by the PR's
        // canRead() gate. WIC must still read it, after skipping a non-image file.
        const QStringList paths = QCoreApplication::libraryPaths();
        QCoreApplication::setLibraryPaths({dir.path()});
        const auto restore = qScopeGuard([paths] { QCoreApplication::setLibraryPaths(paths); });
        QVERIFY(!QImageReader(path).canRead());
        write({.files = {text, path}});
        const auto picture = read();
        QCOMPARE(picture.status, pin::ClipboardStatus::Image);
        QCOMPARE(picture.image.size(), QSize(1, 1));
        QCOMPARE(picture.image.pixelColor(0, 0), QColor(220, 60, 30));
    }

    void malformedPictureDoesNotPretendToBeAnEmptyClipboard()
    {
        const HWND window = ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
            HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        const HGLOBAL handle = ::GlobalAlloc(GMEM_MOVEABLE, 16);
        QVERIFY(handle);
        void* bytes = ::GlobalLock(handle);
        QVERIFY(bytes);
        std::memset(bytes, 0, 16);
        ::GlobalUnlock(handle);
        QVERIFY(::OpenClipboard(window));
        ::EmptyClipboard();
        const bool set = ::SetClipboardData(::RegisterClipboardFormatW(L"PNG"), handle) != nullptr;
        ::CloseClipboard();
        QVERIFY(set);
        QCOMPARE(read().status, pin::ClipboardStatus::Unreadable);
    }

    void busyClipboardIsReported()
    {
        const HWND window = ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
            HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        QVERIFY(::OpenClipboard(window));
        const auto close = qScopeGuard([] { ::CloseClipboard(); });
        QCOMPARE(read().status, pin::ClipboardStatus::Busy);
    }

    void placement_data()
    {
        QTest::addColumn<qreal>("scale");
        for (const qreal scale : {1.0, 1.25, 1.5, 1.75, 2.0})
            QTest::newRow(qPrintable(QString::number(scale))) << scale;
    }

    void placement()
    {
        QFETCH(qreal, scale);
        const QRect work(-qRound(1920 * scale), -qRound(1200 * scale), qRound(1920 * scale), qRound(1160 * scale));
        QImage large(4000, 3000, QImage::Format_RGB888);
        large.fill(Qt::green);
        // Its own pixels stay (#269): the pin shows a picture larger than the
        // screen fitted, it is not stored fitted. Its middle is at the cursor.
        for (const QPoint cursor : {work.center(), work.topLeft(), work.bottomRight()}) {
            const auto placed = pin::prepare(large, {cursor, work});
            QVERIFY(!placed.image.isNull());
            QCOMPARE(placed.image.size(), large.size());
            QCOMPARE(placed.origin, cursor - QPoint(large.width() / 2, large.height() / 2));
            QCOMPARE(placed.anchor, cursor);
            QCOMPARE(placed.image.format(), QImage::Format_RGB32);
        }
        const auto small = pin::prepare(m_image, {work.center(), work});
        QCOMPARE(small.image.size(), m_image.size());
        QCOMPARE(small.origin, work.center() - QPoint(m_image.width() / 2, m_image.height() / 2));
    }

    // Several pictures pinned at once (a 文件 entry of picture files, picked
    // entries): each a step on from the one before, towards the side with
    // more room, at the monitor's scale; never off its work area.
    void cascade_data()
    {
        QTest::addColumn<int>("dpi");
        for (const int dpi : {96, 120, 144, 168})
            QTest::newRow(qPrintable(QString::number(dpi))) << dpi;
    }

    void cascade()
    {
        QFETCH(int, dpi);
        const QRect work(-1920, 0, 1920, 1040); // left of the main monitor
        const int step = pin::kCascadeStep * dpi / 96;
        const pin::Placement start {work.topLeft() + QPoint(400, 300), work, dpi}; // more room right and down
        QCOMPARE(pin::cascaded(start, 0).cursor, start.cursor);
        QCOMPARE(pin::cascaded(start, -3).cursor, start.cursor);
        QCOMPARE(pin::cascaded(start, 1).cursor, start.cursor + QPoint(step, step));
        QCOMPARE(pin::cascaded(start, 3).cursor, start.cursor + QPoint(3 * step, 3 * step));
        QCOMPARE(pin::cascaded(start, 3).work, work);
        QCOMPARE(pin::cascaded(start, 3).dpi, dpi);
        // Near the bottom right corner: up and left, where there is room.
        const pin::Placement corner {work.bottomRight() - QPoint(10, 10), work, dpi};
        QCOMPARE(pin::cascaded(corner, 2).cursor, corner.cursor - QPoint(2 * step, 2 * step));
        // Near the top right: left and down.
        const pin::Placement top {QPoint(work.right() - 5, work.top() + 5), work, dpi};
        QCOMPARE(pin::cascaded(top, 1).cursor, top.cursor + QPoint(-step, step));
        // More slots than the area has room for: held at its edge.
        for (int slot = 1; slot <= 100; slot += 11)
            QVERIFY(work.contains(pin::cascaded(start, slot).cursor));
        QCOMPARE(pin::cascaded(start, 100).cursor, work.bottomRight());
    }

    // CF_HDROP image file returns its sourcePath and non-zero clipboardSequence (#427, #446);
    // plain DIB images keep sourcePath empty.
    void clipboardFileSourcePath()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = QDir::toNativeSeparators(dir.filePath(u"source.png"_s));
        QVERIFY(m_image.save(file, "PNG"));

        write({.files = {file}});
        const auto fromFile = read();
        QCOMPARE(fromFile.status, pin::ClipboardStatus::Image);
        QCOMPARE(fromFile.sourcePath, file);
        QVERIFY(!fromFile.downscaled);
        QVERIFY(fromFile.clipboardSequence != 0);

        writeFormats({{CF_DIB, dib(false)}});
        const auto fromDib = read();
        QCOMPARE(fromDib.status, pin::ClipboardStatus::Image);
        QVERIFY(fromDib.sourcePath.isEmpty());
        QVERIFY(fromDib.clipboardSequence != 0);
        QVERIFY(fromDib.clipboardSequence != fromFile.clipboardSequence);
    }
};

int main(int argc, char** argv)
{
    const QString requested = qEnvironmentVariable("WINSHUN_PIN_TEST_STATION");
    if (requested.isEmpty()) {
        QCoreApplication runner(argc, argv);
        const HWINSTA original = ::GetProcessWindowStation();
        QString name = u"WinShun-PinTest-%1"_s.arg(::GetCurrentProcessId());
        HWINSTA station = ::CreateWindowStationW(qUtf16Printable(name), CWF_CREATE_ONLY, WINSTA_ALL_ACCESS, nullptr);
        if (!station) {
            station = ::CreateWindowStationW(nullptr, CWF_CREATE_ONLY, WINSTA_ALL_ACCESS, nullptr);
            if (!station && ::GetLastError() == ERROR_ALREADY_EXISTS)
                station = ::CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
            wchar_t generated[256] {};
            DWORD size = 0;
            if (station && ::GetUserObjectInformationW(station, UOI_NAME, generated, sizeof generated, &size))
                name = QString::fromWCharArray(generated);
        }
        // Non-administrators share the logon session's noninteractive station.
        // Serialize tests there, use a unique desktop, and require an empty
        // clipboard in the child. Never borrow WinSta0 or replace existing data.
        USEROBJECTFLAGS stationFlags {};
        DWORD size = 0;
        if (!station || name.compare(u"WinSta0"_s, Qt::CaseInsensitive) == 0
            || !::GetUserObjectInformationW(station, UOI_FLAGS, &stationFlags, sizeof stationFlags, &size)
            || (stationFlags.dwFlags & WSF_VISIBLE)) {
            qCritical("A noninteractive clipboard station is required");
            if (station)
                ::CloseWindowStation(station);
            return 2;
        }
        const QString mutexName = u"Local\\WinShun.PinClipboardTest.%1"_s.arg(name);
        const HANDLE mutex = ::CreateMutexW(nullptr, FALSE, qUtf16Printable(mutexName));
        if (!mutex)
            return 2;
        const DWORD waited = ::WaitForSingleObject(mutex, 5000);
        const auto unlock = qScopeGuard([mutex, waited] {
            if (waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED)
                ::ReleaseMutex(mutex);
            ::CloseHandle(mutex);
        });
        if (waited != WAIT_OBJECT_0 && waited != WAIT_ABANDONED)
            return 2;
        const QString desktopName = u"PinClipboardTest-%1"_s.arg(::GetCurrentProcessId());
        HDESK desktop = nullptr;
        if (station && ::SetProcessWindowStation(station))
            desktop = ::CreateDesktopW(qUtf16Printable(desktopName), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        ::SetProcessWindowStation(original);
        const auto cleanup = qScopeGuard([&] {
            if (desktop)
                ::CloseDesktop(desktop);
            if (station)
                ::CloseWindowStation(station);
        });
        if (!desktop) {
            qCritical() << "Test desktop creation failed:" << ::GetLastError();
            return 2; // never fall back to the user's clipboard
        }
        QProcess child;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_PIN_TEST_STATION"_s, name);
        child.setProcessEnvironment(env);
        child.setProcessChannelMode(QProcess::ForwardedChannels);
        const std::wstring target = (name + u'\\' + desktopName).toStdWString();
        child.setCreateProcessArgumentsModifier([&](QProcess::CreateProcessArguments* arguments) {
            arguments->startupInfo->lpDesktop = const_cast<wchar_t*>(target.c_str());
        });
        child.start(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1));
        if (!child.waitForStarted(5000) || !child.waitForFinished(60000))
            return 2;
        return child.exitStatus() == QProcess::NormalExit ? child.exitCode() : 2;
    }
    wchar_t name[256] {};
    DWORD size = 0;
    USEROBJECTFLAGS flags {};
    if (!::GetUserObjectInformationW(::GetProcessWindowStation(), UOI_NAME, name, sizeof name, &size)
        || requested != QString::fromWCharArray(name) || requested.compare(u"WinSta0"_s, Qt::CaseInsensitive) == 0
        || !::GetUserObjectInformationW(::GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof flags, &size)
        || (flags.dwFlags & WSF_VISIBLE))
        return 2;
    QGuiApplication app(argc, argv);
    if (!::OpenClipboard(nullptr)) {
        qCritical() << "Test clipboard unavailable:" << ::GetLastError();
        return 2;
    }
    const bool empty = ::CountClipboardFormats() == 0;
    ::CloseClipboard();
    if (!empty) {
        qCritical("The noninteractive clipboard contains existing data; leaving it intact");
        return 2;
    }
    TestPinClipboard test;
    const int result = QTest::qExec(&test, argc, argv);
    QGuiApplication::clipboard()->clear();
    if (::OpenClipboard(nullptr)) {
        ::EmptyClipboard();
        ::CloseClipboard();
    }
    return result;
}

#include "tst_pinclipboard.moc"
