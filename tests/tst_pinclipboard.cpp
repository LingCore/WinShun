// Real clipboard IO on a private window station, never the user's clipboard.
#include "PinImage.h"
#include "FileClip.h"
#include "ClipImage.h"
#include "ImageOrigin.h"
#include "RoundedCorners.h"
#include "platform/ClipboardBorrow.h"
#include "platform/ClipboardWatcher.h"
#include "platform/Paster.h"

#include "ClipboardWin.h" // winshun.sync's

#include <QBuffer>
#include <QClipboard>
#include <QColorSpace>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonDocument>
#include <QMimeData>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include <windows.h>
#include <shellapi.h>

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
    // Other formats it can give when asked (each counted); any not named here
    // and asked for is an unexpected render.
    std::vector<std::pair<UINT, QByteArray>> others;
    std::map<UINT, int> renderedOthers;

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
            const QByteArray* bytes = &offer->bytes;
            if (wParam == offer->format) {
                ++offer->rendered;
                if (offer->renderDelayMs)
                    ::Sleep(offer->renderDelayMs);
            } else if (const auto other = std::ranges::find(offer->others, static_cast<UINT>(wParam),
                           &std::pair<UINT, QByteArray>::first);
                       other != offer->others.end()) {
                ++offer->renderedOthers[other->first];
                bytes = &other->second;
                if (bytes->isNull())
                    return 0; // offered, and never given (a null array): the program says nothing
            } else {
                ++offer->unexpectedRenders;
                return 0;
            }
            const HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(bytes->size()));
            if (memory) {
                if (void* data = ::GlobalLock(memory)) {
                    std::memcpy(data, bytes->constData(), static_cast<std::size_t>(bytes->size()));
                    ::GlobalUnlock(memory);
                    if (::SetClipboardData(static_cast<UINT>(wParam), memory))
                        return 0;
                }
                ::GlobalFree(memory);
            }
            return 0;
        }
        return ::DefWindowProcW(window, message, wParam, lParam);
    }
};

bool runningAsWord()
{
    return QFileInfo(QCoreApplication::applicationFilePath()).fileName() == u"WINWORD.EXE";
}

// Runs the test row `row` ("function:data tag") again in a copy of this
// program named WINWORD.EXE, on this test's private desktop: the watcher
// knows who owns a copy by the program's name. Empty when it passed, else why not.
QString runAsWord(const QString& row)
{
    QTemporaryDir dir;
    if (!dir.isValid())
        return u"no temporary folder"_s;
    const QString word = dir.filePath(u"WINWORD.EXE"_s);
    const QString reportPath = dir.filePath(u"word-clipboard.txt"_s);
    if (!QFile::copy(QCoreApplication::applicationFilePath(), word))
        return u"the copy named WINWORD.EXE was not made"_s;
    if (!::OpenClipboard(nullptr))
        return u"the clipboard is not open to this test"_s;
    const bool emptied = ::EmptyClipboard();
    ::CloseClipboard();
    if (!emptied)
        return u"the clipboard was not emptied"_s;
    STARTUPINFOW startup {sizeof startup};
    ::GetStartupInfoW(&startup);
    if (!startup.lpDesktop)
        return u"no desktop to run on"_s;
    QProcess child;
    child.setCreateProcessArgumentsModifier([&](QProcess::CreateProcessArguments* args) {
        args->startupInfo->lpDesktop = startup.lpDesktop;
    });
    child.start(word, {row, u"-o"_s, reportPath + u",txt"_s});
    if (!child.waitForStarted(5000) || !child.waitForFinished(15000))
        return child.errorString();
    QFile report(reportPath);
    const QByteArray output = report.open(QIODevice::ReadOnly) ? report.readAll() : child.readAllStandardError();
    if (child.exitStatus() != QProcess::NormalExit || child.exitCode() != 0)
        return QString::fromLocal8Bit(output);
    return {};
}

// The picture qtCopy() copies: 4:3, noise (Qt takes about a second for its
// PNG of 3200 x 2400 pixels), alpha from 128 up.
QImage qtCopyImage(int height)
{
    QImage image(height * 4 / 3, height, QImage::Format_ARGB32);
    auto* pixels = reinterpret_cast<quint32*>(image.bits());
    quint32 state = 12345;
    for (qsizetype i = 0, n = image.sizeInBytes() / 4; i < n; ++i) {
        state = state * 1664525u + 1013904223u;
        pixels[i] = state | 0x80000000u;
    }
    return image;
}

// Whether `image` has `expected`'s pixels, whatever colour space it is marked
// with (WIC's PNG says sRGB).
bool samePixels(QImage image, const QImage& expected)
{
    image = image.convertToFormat(expected.format());
    image.setColorSpace({});
    return image == expected;
}

// A Qt program that copied qtCopyImage(height) (this test run again:
// qtCopy()), as Qt copies: through OLE, each format made only when it is
// asked for. It clears the clipboard and quits when this goes.
class QtCopy {
public:
    explicit QtCopy(int height)
    {
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_PIN_TEST_QT_COPY"_s, QString::number(height));
        m_process.setProcessEnvironment(env);
        m_process.start(QCoreApplication::applicationFilePath(), {});
        m_copied = m_process.waitForReadyRead(10000) && m_process.readLine().trimmed() == "copied";
    }
    ~QtCopy()
    {
        m_process.closeWriteChannel();
        if (!m_process.waitForFinished(10000))
            m_process.kill();
    }
    QtCopy(const QtCopy&) = delete;
    QtCopy& operator=(const QtCopy&) = delete;
    bool copied() const { return m_copied; }

private:
    QProcess m_process;
    bool m_copied = false;
};

// A program pasting `format` 0.1 s after a copy: tries three times in 30 ms
// to open the clipboard (a program that pastes tries once). 1: pasted, 0:
// the clipboard was busy, 2: nothing to paste.
std::thread pasteSoon(UINT format, std::atomic<int>& pasted, DWORD after = 100)
{
    return std::thread([format, &pasted, after] {
        const HWND window = ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        ::Sleep(after);
        bool open = false;
        for (int attempt = 0; attempt < 3 && !open; ++attempt) {
            open = ::OpenClipboard(window);
            if (!open)
                ::Sleep(10);
        }
        if (!open) {
            pasted = 0;
            return;
        }
        const HANDLE data = ::GetClipboardData(format);
        pasted = data && ::GlobalSize(data) > 0 ? 1 : 2;
        ::CloseClipboard();
    });
}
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
        if (wordOwner && !runningAsWord()) {
            // The watcher identifies the actual clipboard owner's executable.
            const QString failed = runAsWord(u"watcherCapturesDelayedUnicodeWithoutExtraRendering:word-document"_s);
            QVERIFY2(failed.isEmpty(), qPrintable(failed));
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

    // Word's RTF is read for a small selection with no picture in it (GitHub
    // #729), after a look at what Word saves of the selection ("Native", a
    // document whose part names are plain bytes). Its RTF writes each picture
    // again as a bitmap, which kept every Word copy as text only
    // (docs/validation/word-clipboard-f19): a picture, however it is found,
    // keeps the text alone and leaves RTF unasked.
    void watcherReadsWordRtfOnlyWhenTheSelectionHasNoPicture_data()
    {
        const QByteArray saved = "\xD0\xCF\x11\xE0 Root Entry Package PK word/document.xml PK [Content_Types].xml";
        const QByteArray table = "{\\rtf1\\ansi\\trowd\\cellx1000\\intbl a\\cell\\row}";
        QTest::addColumn<QString>("text");
        QTest::addColumn<QByteArray>("native"); // empty: not offered
        QTest::addColumn<QByteArray>("rtf");
        QTest::addColumn<bool>("captured"); // an entry is made at all
        QTest::addColumn<bool>("keepsRtf");
        QTest::addColumn<int>("nativeAsked");
        QTest::addColumn<int>("rtfAsked");
        QTest::newRow("table") << u"a\tb\r\nc\td\r\n"_s << saved << table << true << true << 1 << 1;
        QTest::newRow("table-of-empty-cells") << u"\t\t\r\n\t\t\r\n"_s << saved << table << true << true << 1 << 1;
        QTest::newRow("blank-lines-are-no-table") << u"\r\n\r\n"_s << saved << QByteArray("{\\rtf1\\par}") << false << false << 1 << 1;
        QTest::newRow("largest-selection") << QString(8 * 1024, u'a') << saved << table << true << true << 1 << 1;
        QTest::newRow("larger-selection") << QString(8 * 1024 + 1, u'a') << saved << table << true << false << 0 << 0;
        QTest::newRow("picture-on-a-line") << u"intro\r\n \r\nafter\r\n"_s << saved << table << true << false << 0 << 0;
        QTest::newRow("picture-in-a-cell") << u"a\t \r\n"_s << saved << table << true << false << 0 << 0;
        QTest::newRow("picture-in-the-saved-document") << u"a\tb x\r\n"_s << (saved + " PK word/media/image1.png") << table
                                                       << true << false << 1 << 0;
        QTest::newRow("saved-document-not-understood") << u"a\tb\r\n"_s << QByteArray("another form") << table << true << false << 1 << 0;
        QTest::newRow("saved-document-too-big") << u"a\tb\r\n"_s << (saved + QByteArray(1024 * 1024, 'x')) << table << true << false << 1 << 0;
        QTest::newRow("no-saved-document") << u"a\tb\r\n"_s << QByteArray() << table << true << false << 0 << 0;
    }

    void watcherReadsWordRtfOnlyWhenTheSelectionHasNoPicture()
    {
        QFETCH(QString, text);
        QFETCH(QByteArray, native);
        QFETCH(QByteArray, rtf);
        QFETCH(bool, captured);
        QFETCH(bool, keepsRtf);
        QFETCH(int, nativeAsked);
        QFETCH(int, rtfAsked);
        if (!runningAsWord()) {
            const QString failed = runAsWord(u"watcherReadsWordRtfOnlyWhenTheSelectionHasNoPicture:"_s
                + QString::fromLatin1(QTest::currentDataTag()));
            QVERIFY2(failed.isEmpty(), qPrintable(failed));
            return;
        }
        const UINT nativeFormat = ::RegisterClipboardFormatW(L"Native");
        const UINT rtfFormat = ::RegisterClipboardFormatW(L"Rich Text Format");
        const UINT htmlFormat = ::RegisterClipboardFormatW(L"HTML Format");
        DelayedClipboardData offer {unicodeBytes(text)};
        offer.others.emplace_back(rtfFormat, rtf);
        offer.others.emplace_back(htmlFormat, QByteArray("<table></table>"));
        if (!native.isEmpty())
            offer.others.emplace_back(nativeFormat, native);
        const HWND window = offer.createOwner();
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        std::promise<ClipCapture> promise;
        auto heard = promise.get_future();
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
            // What Word offers with every copy; of these, only the two named above are ever given.
            for (const auto* name : {L"HTML Format", L"Rich Text Format", L"Object Descriptor", L"Embed Source"})
                ::SetClipboardData(::RegisterClipboardFormatW(name), nullptr);
            if (!native.isEmpty())
                ::SetClipboardData(nativeFormat, nullptr);
        }
        // The owner's window is served by this thread, which must keep pumping.
        QTRY_VERIFY_WITH_TIMEOUT(watcher.diagnosticStatus()[u"read_attempts"_s].toInteger() >= 1, 3000);
        if (captured)
            QTRY_VERIFY_WITH_TIMEOUT(heard.wait_for(0ms) == std::future_status::ready, 3000);
        else
            QTest::qWait(400);
        QCOMPARE(heard.wait_for(0ms) == std::future_status::ready, captured);
        const auto event = watcher.diagnosticStatus()[u"recent_reads"_s].toArray().first().toObject();
        if (captured) {
            const ClipCapture capture = heard.get();
            QCOMPARE(capture.text, text);
            QCOMPARE(capture.rtf, keepsRtf ? rtf : QByteArray());
            QVERIFY(capture.html.isEmpty());
            QCOMPARE(event[u"word_plain_text"_s].toBool(), !keepsRtf);
        }
        QCOMPARE(offer.rendered, 1); // the text
        QCOMPARE(offer.renderedOthers[nativeFormat], nativeAsked);
        QCOMPARE(offer.renderedOthers[rtfFormat], rtfAsked);
        // Its HTML is asked only to note whether Word gives it, and only of a
        // table (a copy that is kept with its RTF), never kept.
        QCOMPARE(offer.renderedOthers[htmlFormat], keepsRtf && rtf.contains("\\trowd") ? 1 : 0);
        QCOMPARE(offer.unexpectedRenders, 0); // the object formats: never asked
        QCOMPARE(event[u"source_exe"_s].toString().toLower(), u"winword.exe"_s);
    }

    // Whether Word gives its HTML is noted in the diagnostics (GitHub #729), to
    // learn from a real desktop if a table could paste into PowerPoint as one.
    // Only numbers are kept: the HTML itself never, and it is asked only of a
    // copied table, a few times in a run.
    void watcherNotesWhetherWordGivesItsHtmlForATable_data()
    {
        const QByteArray saved = "\xD0\xCF\x11\xE0 Root Entry Package PK word/document.xml PK [Content_Types].xml";
        const QByteArray table = "{\\rtf1\\ansi\\trowd\\cellx1000\\intbl a\\cell\\row}";
        const QByteArray words = "{\\rtf1\\ansi\\b bold}";
        const QByteArray html = "<html><BODY><Table><tr><td>a</td></tr></table></body></html>";
        QTest::addColumn<QByteArray>("native");
        QTest::addColumn<QByteArray>("rtf");
        QTest::addColumn<bool>("htmlOffered");
        QTest::addColumn<QByteArray>("html"); // a null array: offered, never given
        QTest::addColumn<int>("copies");
        QTest::addColumn<int>("htmlAsked");
        QTest::addColumn<int>("readable");
        QTest::addColumn<bool>("table");
        QTest::newRow("html-given") << saved << table << true << html << 1 << 1 << 1 << true;
        QTest::newRow("html-without-a-table-tag") << saved << table << true << QByteArray("<p>a</p>") << 1 << 1 << 1 << false;
        QTest::newRow("html-offered-never-given") << saved << table << true << QByteArray() << 1 << 1 << 0 << false;
        QTest::newRow("not-a-table") << saved << words << true << html << 1 << 0 << 0 << false;
        QTest::newRow("no-html-offered") << saved << table << false << html << 1 << 0 << 0 << false;
        QTest::newRow("picture-in-the-selection") << (saved + " PK word/media/image1.png") << table << true << html << 1 << 0 << 0 << false;
        QTest::newRow("asked-five-times-at-most") << saved << table << true << html << 7 << 5 << 5 << true;
    }

    void watcherNotesWhetherWordGivesItsHtmlForATable()
    {
        QFETCH(QByteArray, native);
        QFETCH(QByteArray, rtf);
        QFETCH(bool, htmlOffered);
        QFETCH(QByteArray, html);
        QFETCH(int, copies);
        QFETCH(int, htmlAsked);
        QFETCH(int, readable);
        QFETCH(bool, table);
        if (!runningAsWord()) {
            const QString failed = runAsWord(u"watcherNotesWhetherWordGivesItsHtmlForATable:"_s
                + QString::fromLatin1(QTest::currentDataTag()));
            QVERIFY2(failed.isEmpty(), qPrintable(failed));
            return;
        }
        const UINT nativeFormat = ::RegisterClipboardFormatW(L"Native");
        const UINT rtfFormat = ::RegisterClipboardFormatW(L"Rich Text Format");
        const UINT htmlFormat = ::RegisterClipboardFormatW(L"HTML Format");
        const QString text = u"a\tb\r\n"_s;
        DelayedClipboardData offer {unicodeBytes(text)};
        offer.others.emplace_back(rtfFormat, rtf);
        offer.others.emplace_back(nativeFormat, native);
        offer.others.emplace_back(htmlFormat, html);
        const HWND window = offer.createOwner();
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        std::atomic<int> captures = 0;
        std::atomic<bool> htmlKept = false;
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture capture) {
            ++captures;
            if (!capture.html.isEmpty())
                htmlKept = true;
        }});
        watcher.setOptions({true, true});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        QVERIFY(!watcher.diagnosticStatus().contains(u"word_html_probe"_s)); // nothing asked yet
        for (int copy = 1; copy <= copies; ++copy) {
            {
                QVERIFY(::OpenClipboard(window));
                const auto close = qScopeGuard([] { ::CloseClipboard(); });
                QVERIFY(::EmptyClipboard());
                ::SetClipboardData(CF_UNICODETEXT, nullptr);
                ::SetClipboardData(rtfFormat, nullptr);
                ::SetClipboardData(nativeFormat, nullptr);
                if (htmlOffered)
                    ::SetClipboardData(htmlFormat, nullptr);
            }
            // The owner's window is served by this thread, which must keep pumping.
            QTRY_VERIFY_WITH_TIMEOUT(captures.load() >= copy, 3000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(watcher.diagnosticStatus()[u"read_attempts"_s].toInteger() >= copies, 3000);
        QCOMPARE(offer.renderedOthers[htmlFormat], htmlAsked);
        QCOMPARE(offer.unexpectedRenders, 0);
        QVERIFY(!htmlKept.load()); // noted, never kept
        const QJsonObject status = watcher.diagnosticStatus();
        if (htmlAsked == 0) {
            QVERIFY(!status.contains(u"word_html_probe"_s));
            return;
        }
        const QJsonObject probe = status[u"word_html_probe"_s].toObject();
        QCOMPARE(probe[u"probes"_s].toInt(), htmlAsked);
        QCOMPARE(probe[u"max_probes"_s].toInt(), 5);
        QCOMPARE(probe[u"readable"_s].toInt(), readable);
        QCOMPARE(probe[u"unreadable"_s].toInt(), htmlAsked - readable);
        const qint64 expectedBytes = readable ? static_cast<qint64>(html.size()) : 0;
        QCOMPARE(probe[u"last_bytes"_s].toInteger(), expectedBytes);
        QCOMPARE(probe[u"last_has_table_tag"_s].toBool(), table);
        QVERIFY(probe[u"last_elapsed_us"_s].toInteger() >= 0);
        QVERIFY(!probe[u"last_at"_s].toString().isEmpty());
        // Numbers only: no HTML and nothing of the copy in what is exported.
        const QByteArray exported = QJsonDocument(status).toJson();
        QVERIFY(!exported.contains("<td>"));
        QVERIFY(!exported.contains("a\\tb"));
        // The record of the read itself says how much came back.
        const QJsonArray reads = status[u"recent_reads"_s].toArray();
        QCOMPARE(reads.first().toObject()[u"word_html_bytes"_s].toInteger(), expectedBytes);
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

    // OneNote copies its words with a bitmap and a metafile of how they looked
    // (background, fonts). A pin or a chat takes the bitmap; the history kept
    // the words and the HTML alone, so a paste from it was drawn again from the
    // HTML, without the background and in other sizes (reported with PixPin,
    // where Ditto's paste of the same copy looked as it did in OneNote).
    void aCopyWithItsPictureKeepsThePictureAndPastesItBack_data()
    {
        QTest::addColumn<bool>("copiesAsPicture"); // a program that copies its words as a picture too
        QTest::addColumn<bool>("images");
        QTest::addColumn<int>("length");
        QTest::addColumn<bool>("kept");
        QTest::newRow("short copy") << true << true << 40 << true;
        QTest::newRow("another program") << false << true << 40 << false;
        QTest::newRow("images disabled") << true << false << 40 << false;
        QTest::newRow("at the limit") << true << true << 4000 << true;
        QTest::newRow("over the limit") << true << true << 4001 << false;
    }

    void aCopyWithItsPictureKeepsThePictureAndPastesItBack()
    {
        QFETCH(bool, copiesAsPicture);
        QFETCH(bool, images);
        QFETCH(int, length);
        QFETCH(bool, kept);
        const QString text(length, u'文');
        const QByteArray html("<p style=\"background:#ffd966\">words</p>");
        const QByteArray bitmap = dib(false);
        const HWND owner = ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
            ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(owner);
        const auto destroy = qScopeGuard([owner] { ::DestroyWindow(owner); });
        ClipboardWatcher::Options options {true, images};
        if (copiesAsPicture)
            options.copiesAsPicture = {QFileInfo(QCoreApplication::applicationFilePath()).fileName().toUpper()};
        std::promise<ClipCapture> promise;
        auto captured = promise.get_future();
        std::atomic<bool> fulfilled = false; // the paste below is a copy to it too
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture capture) {
            if (!fulfilled.exchange(true))
                promise.set_value(std::move(capture));
        }});
        watcher.setOptions(options);
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        writeFormats({{CF_UNICODETEXT, unicodeBytes(text)},
            {::RegisterClipboardFormatW(L"HTML Format"), html + '\0'},
            {CF_DIB, bitmap}}, owner);
        QTRY_VERIFY_WITH_TIMEOUT(captured.wait_for(0ms) == std::future_status::ready, 3000);
        const ClipCapture copy = captured.get();
        QCOMPARE(copy.text, text);
        QCOMPARE(copy.html, html);
        const QList<ClipFormat> pictures = unpackClipFormats(copy.formats);
        if (!kept) {
            QVERIFY(pictures.isEmpty());
            return;
        }
        QCOMPARE(pictures.size(), 1);
        QCOMPARE(pictures.first().name, u"CF_DIB"_s);
        QCOMPARE(pictures.first().data.left(bitmap.size()), bitmap);

        // Pasted from the history: the picture is on the clipboard again, with the words.
        ClipWrite paste;
        paste.text = copy.text;
        paste.html = copy.html;
        paste.formats = copy.formats;
        write(std::move(paste));
        QVERIFY(::OpenClipboard(owner));
        const auto close = qScopeGuard([] { ::CloseClipboard(); });
        QVERIFY(::IsClipboardFormatAvailable(CF_UNICODETEXT));
        QVERIFY(::IsClipboardFormatAvailable(::RegisterClipboardFormatW(L"HTML Format")));
        QVERIFY(::IsClipboardFormatAvailable(CF_DIB));
        const HANDLE handle = ::GetClipboardData(CF_DIB);
        QVERIFY(handle);
        const auto* pasted = static_cast<const char*>(::GlobalLock(handle));
        QVERIFY(pasted);
        const auto unlock = qScopeGuard([handle] { ::GlobalUnlock(handle); });
        QVERIFY(::GlobalSize(handle) >= static_cast<SIZE_T>(bitmap.size()));
        QCOMPARE(QByteArray(pasted, bitmap.size()), bitmap);
    }

    // 圆角: a picture with transparent corners goes to the clipboard as a PNG and
    // a CF_DIBV5 with their transparency, and as a 24-bit CF_DIB, for the programs
    // that read only that, laid on white: white corners, not black.
    void aRoundedPictureCopiesWithItsCorners()
    {
        QImage square(40, 30, QImage::Format_RGB32);
        square.fill(qRgb(220, 60, 30));
        const QImage rounded = ws::capture::roundedCorners(square, 12);
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly) && rounded.save(&buffer, "PNG"));
        ClipWrite data;
        data.imageData = png;
        data.image = rounded;
        write(std::move(data));

        QVERIFY(::OpenClipboard(nullptr));
        const auto close = qScopeGuard([] { ::CloseClipboard(); });
        const auto bytesOf = [](UINT format) {
            const HANDLE handle = ::GetClipboardData(format);
            QByteArray bytes;
            if (const void* data = handle ? ::GlobalLock(handle) : nullptr) {
                bytes = QByteArray(static_cast<const char*>(data), static_cast<qsizetype>(::GlobalSize(handle)));
                ::GlobalUnlock(handle);
            }
            return bytes;
        };
        // The PNG keeps the transparency.
        const QImage fromPng = QImage::fromData(bytesOf(::RegisterClipboardFormatW(L"PNG")), "PNG");
        QVERIFY(!fromPng.isNull());
        QCOMPARE(qAlpha(fromPng.pixel(0, 0)), 0);
        QCOMPARE(qAlpha(fromPng.pixel(20, 15)), 255);
        // CF_DIBV5: 32 bits, bottom-up; its top left pixel is the first of the last row.
        const QByteArray v5 = bytesOf(CF_DIBV5);
        QVERIFY(v5.size() >= static_cast<qsizetype>(sizeof(BITMAPV5HEADER) + 40 * 30 * 4));
        const auto* v5Pixels = reinterpret_cast<const quint8*>(v5.constData()) + sizeof(BITMAPV5HEADER);
        const quint8* v5Corner = v5Pixels + 29 * 40 * 4;
        QCOMPARE(int(v5Corner[3]), 0);
        // CF_DIB: 24 bits, rows padded to four bytes, what is transparent laid on white
        // (writeDib24Rows): white corners, not black ones, in a program that reads only this.
        const QByteArray plain = bytesOf(CF_DIB);
        const auto* header = reinterpret_cast<const BITMAPINFOHEADER*>(plain.constData());
        QVERIFY(plain.size() >= static_cast<qsizetype>(sizeof(BITMAPINFOHEADER)));
        QCOMPARE(int(header->biBitCount), 24);
        const int stride = (40 * 3 + 3) / 4 * 4;
        const auto* rows = reinterpret_cast<const quint8*>(plain.constData()) + header->biSize;
        const quint8* corner = rows + 29 * stride; // bottom-up: the top row is the last
        QCOMPARE(int(corner[0]), 255);
        QCOMPARE(int(corner[1]), 255);
        QCOMPARE(int(corner[2]), 255);
        const quint8* middle = rows + 15 * stride + 20 * 3; // the picture itself is untouched
        QCOMPARE(int(middle[0]), 30); // B
        QCOMPARE(int(middle[1]), 60); // G
        QCOMPARE(int(middle[2]), 220); // R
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

    // GitHub #538: a big picture copied by a Qt program (screenshot tools
    // and 微信 are built on Qt), which makes each format only when it is
    // asked for (a PNG of 3200 x 2400 pixels: a second; a JPEG: 0.12 s),
    // pasted 0.1 s after the copy. The history asks the program for its
    // bitmap through OLE, at once: the clipboard is free for the paste all
    // along, and the picture is kept exact (not Qt's JPEG of it).
    void pasteRightAfterQtPictureCopyIsNotBlocked()
    {
        std::promise<ClipCapture> promise;
        auto captured = promise.get_future();
        ClipboardWatcher watcher({}, {.captured = [&](ClipCapture capture) { promise.set_value(std::move(capture)); }});
        watcher.setOptions({true, true});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);

        QtCopy copy(2400);
        QVERIFY(copy.copied());
        const QDateTime copiedAt = QDateTime::currentDateTimeUtc();
        std::atomic<int> pasted = -1;
        std::thread paster = pasteSoon(CF_DIB, pasted);
        QTRY_VERIFY_WITH_TIMEOUT(pasted.load() >= 0, 10000);
        paster.join();
        QCOMPARE(pasted.load(), 1);

        const auto lastRead = [&] {
            const QJsonArray reads = watcher.diagnosticStatus()[u"recent_reads"_s].toArray();
            return reads.isEmpty() ? QJsonObject() : reads.last().toObject();
        };
        QTRY_COMPARE_WITH_TIMEOUT(lastRead()[u"outcome"_s].toString(), u"held"_s, 10000); // for 有道 (see recordHeldNow)
        const QJsonObject read = lastRead();
        QCOMPARE(read[u"ole_picture_format"_s].toInteger(), qint64(CF_DIBV5));
        const QDateTime readAt = QDateTime::fromString(read[u"at"_s].toString(), Qt::ISODateWithMs);
        QVERIFY2(readAt < copiedAt.addMSecs(500), qPrintable(readAt.toString(Qt::ISODateWithMs))); // read at once
        watcher.recordHeldNow();
        QTRY_VERIFY_WITH_TIMEOUT(captured.wait_for(0ms) == std::future_status::ready, 3000);
        const ClipCapture picture = captured.get();
        QCOMPARE(picture.kind, ClipKind::Image);
        QCOMPARE(picture.imageFormat, ClipImageFormat::Png);
        QCOMPARE(QSize(picture.width, picture.height), QSize(3200, 2400));
        QVERIFY(samePixels(QImage::fromData(picture.imageData, "PNG"), qtCopyImage(2400)));
    }

    // A picture a Qt program copied, then text 0.3 s later: both are in the
    // history (the picture read at once, not waiting while another copy can
    // take its place: GitHub #538's first answer lost it).
    void qtPictureThenTextSoonAfterAreBothRecorded()
    {
        QList<ClipCapture> captures;
        ClipboardWatcher watcher({}, {.captured = [this, &captures](ClipCapture capture) {
            QMetaObject::invokeMethod(
                this, [&captures, capture = std::move(capture)] { captures.append(capture); }, Qt::QueuedConnection);
        }});
        watcher.setOptions({true, true});
        QTRY_VERIFY_WITH_TIMEOUT(watcher.listening(), 2000);
        {
            QtCopy copy(1200);
            QVERIFY(copy.copied());
            QTest::qWait(300);
            writeFormats({{CF_UNICODETEXT, unicodeBytes(u"复制的文字"_s)}});
            QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 2, 5000);
        }
        QCOMPARE(captures[0].kind, ClipKind::Image);
        QCOMPARE(QSize(captures[0].width, captures[0].height), QSize(1600, 1200));
        QVERIFY(samePixels(QImage::fromData(captures[0].imageData, "PNG"), qtCopyImage(1200)));
        QCOMPARE(captures[1].kind, ClipKind::Text);
        QCOMPARE(captures[1].text, u"复制的文字"_s);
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

    // GitHub #538 in winshun.sync: text is sent on at once; a big picture a
    // Qt program copied is asked of it through OLE, its bitmap: a paste 0.2 s
    // after the copy has the clipboard, and the picture goes on in a moment,
    // exact, its alpha kept (its PNG under the protocol's 15 MB). A bitmap with no PNG is made one, the clipboard
    // closed.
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

        {
            QtCopy copy(1500);
            QVERIFY(copy.copied());
            copied.restart();
            std::atomic<int> pasted = -1;
            std::thread paster = pasteSoon(CF_DIB, pasted, 200); // past the sync's 0.15 s settle
            QTRY_VERIFY_WITH_TIMEOUT(pasted.load() >= 0, 10000);
            paster.join();
            QCOMPARE(pasted.load(), 1);
            QTRY_COMPARE_WITH_TIMEOUT(count(), std::size_t(2), 10000);
            QVERIFY2(copied.elapsed() < 1400, qPrintable(QString::number(copied.elapsed()))); // no wait
        }
        QCOMPARE(copies[1].kind, shunsync::Copied::Kind::Image);
        QCOMPARE(copies[1].width, 2000);
        QCOMPARE(copies[1].height, 1500);
        QVERIFY(samePixels(QImage::fromData(QByteArray::fromStdString(copies[1].png), "PNG"), qtCopyImage(1500)));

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

    // A pin pressed while a copy of Win顺's is on its way to the clipboard:
    // it waits for the write, so what is pinned is the copy — not the picture
    // before it, which is what made "copy an image from the history, pin" pin
    // the last screenshot (the capture the clipboard still held).
    void aPinWaitsForACopyOnItsWay()
    {
        write({.imageData = encodeClipImage(m_image).data, .imageOrigin = u"capture-a"_s});
        const pin::LastCapture last {u"capture-a"_s, 0};
        QImage copied(21, 13, QImage::Format_ARGB32_Premultiplied);
        copied.fill(Qt::darkGreen);
        std::atomic<bool> writing = true;
        std::thread writer([&] {
            std::this_thread::sleep_for(150ms); // its file written, its PNG encoded: no write yet
            ClipboardWatcher clipboard({}, {});
            clipboard.write({.imageData = encodeClipImage(copied).data}, [&](auto) { writing = false; });
        });
        // Read as a pin used to: the capture is still what the clipboard holds.
        QCOMPARE(read(last).status, pin::ClipboardStatus::LastCapture);
        QVERIFY(pin::awaitClipboardWrite([&] { return writing.load(); }));
        const auto picture = read(last);
        QCOMPARE(picture.status, pin::ClipboardStatus::Image);
        QCOMPARE(picture.image.convertToFormat(QImage::Format_ARGB32), copied.convertToFormat(QImage::Format_ARGB32));
        writer.join();
        // Nothing on its way: no wait at all; one gone quiet: bounded.
        QVERIFY(!pin::awaitClipboardWrite([] { return false; }));
        QElapsedTimer clock;
        clock.start();
        QVERIFY(pin::awaitClipboardWrite([] { return true; }, 30));
        QVERIFY(clock.elapsed() < 1000);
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
        QCOMPARE(small.image.format(), QImage::Format_RGB32); // an alpha channel with nothing clear in it
    }

    // 透明底的 PNG: read from its file (Windows' codec) and made ready for a
    // pin, its clear places are still clear and what is drawn in it is as it
    // was; the pin shows what is under it there (tst_pinwindow).
    void seeThroughFileStaysSeeThrough()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage logo(48, 32, QImage::Format_ARGB32);
        logo.fill(Qt::transparent);
        for (int y = 8; y < 24; ++y) {
            for (int x = 12; x < 36; ++x)
                logo.setPixel(x, y, qRgba(30, 120, 220, 255));
        }
        for (int x = 12; x < 36; ++x)
            logo.setPixel(x, 26, qRgba(255, 255, 255, 128)); // half there
        const QString file = QDir::toNativeSeparators(dir.filePath(u"logo.png"_s));
        QVERIFY(logo.save(file, "PNG"));
        const QRect work(0, 0, 1920, 1040);
        const auto placed = pin::prepare(pin::readFile(file), {work.center(), work});
        QCOMPARE(placed.image.size(), logo.size());
        QCOMPARE(placed.image.format(), QImage::Format_ARGB32_Premultiplied);
        QCOMPARE(qAlpha(placed.image.pixel(0, 0)), 0);
        QCOMPARE(placed.image.pixel(20, 16), qRgba(30, 120, 220, 255));
        QCOMPARE(qAlpha(placed.image.pixel(20, 26)), 128);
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

    // 复制为文件 (GitHub #589): a pin's picture written as a PNG named as a
    // saved screenshot is, and on the clipboard as Explorer's Copy puts a
    // file there: the file list names it, so a folder pastes a file. The
    // files of earlier days go; a folder beside them is never touched.
    void aPictureCopiedAsAFile()
    {
        using namespace ws::captureplugin;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = dir.filePath(u"copied"_s);
        const QString first = writePictureCopy(m_image, folder);
        QVERIFY2(QFileInfo(first).isFile(), qPrintable(first));
        QVERIFY(QFileInfo(first).fileName().startsWith(u"WinShun_"_s) && first.endsWith(u".png"_s));
        QCOMPARE(QImageReader(first).size(), m_image.size());
        const QString second = writePictureCopy(m_image, folder); // within the same second: a name of its own
        QVERIFY(QFileInfo(second).isFile() && second != first);
        QVERIFY(writePictureCopy(QImage(), folder).isEmpty());

        QVERIFY(copyFileToClipboard(first));
        QVERIFY(::OpenClipboard(nullptr));
        QString listed;
        if (const HDROP drop = static_cast<HDROP>(::GetClipboardData(CF_HDROP)); drop && ::DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) == 1) {
            wchar_t path[MAX_PATH * 4] {};
            ::DragQueryFileW(drop, 0, path, static_cast<UINT>(std::size(path)));
            listed = QString::fromWCharArray(path);
        }
        ::CloseClipboard();
        QCOMPARE(QDir::fromNativeSeparators(listed), QDir::fromNativeSeparators(first));
        const auto fromClipboard = read(); // and a pin made of it finds the picture
        QCOMPARE(fromClipboard.status, pin::ClipboardStatus::Image);
        QVERIFY(!copyFileToClipboard(dir.filePath(u"not-there.png"_s)));
        QVERIFY(!copyFileToClipboard(folder)); // a folder is no picture

        // An old one goes with the next copy; today's, and a folder beside them, stay.
        QVERIFY(QDir(folder).mkdir(u"kept"_s));
        QFile aged(first);
        QVERIFY(aged.open(QIODevice::ReadWrite));
        QVERIFY(aged.setFileTime(QDateTime::currentDateTime().addMSecs(-kCopyKeptMs - 60'000), QFileDevice::FileModificationTime));
        aged.close();
        QCOMPARE(dropOldCopies(folder, kCopyKeptMs), 1);
        QVERIFY(!QFileInfo::exists(first));
        QVERIFY(QFileInfo(second).isFile());
        QVERIFY(QDir(folder + u"/kept"_s).exists());
        QCOMPARE(dropOldCopies(dir.filePath(u"never-made"_s), 0), 0);
    }
};

// A Qt program that copied a picture (QtCopy), until its stdin is closed
// (a minute at most). For a live test on the real clipboard:
// WINSHUN_PIN_TEST_QT_COPY_MARKED marks it as a test's copy, kept out of
// Windows' history and of any Win顺 but the test's own
// (WINSHUN_TEST_NO_CLIP_HISTORY); WINSHUN_PIN_TEST_QT_COPY_SAVE names a PNG
// to save the picture to, to compare the history's with.
int qtCopy(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    const QImage image = qtCopyImage(qEnvironmentVariableIntValue("WINSHUN_PIN_TEST_QT_COPY"));
    if (const QString save = qEnvironmentVariable("WINSHUN_PIN_TEST_QT_COPY_SAVE"); !save.isEmpty() && !image.save(save, "PNG"))
        return 1;
    auto* copy = new QMimeData;
    copy->setImageData(image);
    if (qEnvironmentVariableIsSet("WINSHUN_PIN_TEST_QT_COPY_MARKED")) {
        const auto format = [](QLatin1StringView name) { return u"application/x-qt-windows-mime;value=\"%1\""_s.arg(name); };
        for (const QLatin1StringView name : {"ExcludeClipboardContentFromMonitorProcessing"_L1,
                 "CanIncludeInClipboardHistory"_L1, "CanUploadToCloudClipboard"_L1})
            copy->setData(format(name), QByteArray(4, '\0'));
        copy->setData(format("WinShun.Test.Copy"_L1), QByteArray(1, '\1'));
    }
    QGuiApplication::clipboard()->setMimeData(copy);
    std::puts("copied");
    std::fflush(stdout);
    static std::atomic<bool> done = false;
    std::thread([] {
        while (std::getchar() != EOF) {
        }
        done = true;
    }).detach();
    QElapsedTimer running;
    running.start();
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &app, [&running] {
        if (done || running.elapsed() > 60'000) {
            QGuiApplication::clipboard()->clear(); // never left to OLE to draw it all
            QCoreApplication::quit();
        }
    });
    poll.start(50);
    return app.exec();
}

int main(int argc, char** argv)
{
    if (qEnvironmentVariableIsSet("WINSHUN_PIN_TEST_QT_COPY"))
        return qtCopy(argc, argv);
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
