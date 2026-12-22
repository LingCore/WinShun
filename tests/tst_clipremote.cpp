// Copies as other programs put them on the clipboard, heard by the watcher.
// Made on another computer, as Remote Desktop brings them: offered first and
// their data asked for later (delayed rendering), which can fail at first; and
// carrying Win顺's own mark when that computer runs Win顺 too. Made in a web
// editor: with a format of the page's own beside the text (GitHub #698). A
// table copied with no text at all (GitHub #711).
//
// The tests run in a window station of their own, which has a clipboard of its
// own: the user's is neither read nor replaced (the program starts itself
// again there, and runs nothing when that cannot be done).

#include "platform/ClipboardWatcher.h"

#include "CfHtml.h"

#include <QGuiApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <latch>
#include <mutex>
#include <string>
#include <thread>

#include <windows.h>
#include <shlobj.h>

using namespace ws;
using namespace Qt::StringLiterals;

namespace {

HGLOBAL globalOf(const void* data, std::size_t size)
{
    const HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE, size);
    if (memory) {
        std::memcpy(::GlobalLock(memory), data, size);
        ::GlobalUnlock(memory);
    }
    return memory;
}

void setText(const QString& text)
{
    ::SetClipboardData(CF_UNICODETEXT, globalOf(text.utf16(), (text.size() + 1) * sizeof(char16_t)));
}

UINT formatNamed(const QString& name)
{
    return ::RegisterClipboardFormatW(reinterpret_cast<const wchar_t*>(name.utf16()));
}

// What the clipboard has under `name` now; null when it has none.
QByteArray clipboardData(const QString& name)
{
    for (int attempt = 0; attempt < 100 && !::OpenClipboard(nullptr); ++attempt)
        ::Sleep(10);
    QByteArray bytes;
    if (const HANDLE memory = ::GetClipboardData(formatNamed(name))) {
        bytes = QByteArray(static_cast<const char*>(::GlobalLock(memory)), static_cast<qsizetype>(::GlobalSize(memory)));
        ::GlobalUnlock(memory);
    }
    ::CloseClipboard();
    return bytes;
}

// The other program: a window on a thread of its own that puts things on the
// clipboard when told, and renders them when asked.
class Owner {
public:
    Owner()
    {
        std::latch ready(1);
        m_thread = std::thread([this, &ready] {
            WNDCLASSW wc {};
            wc.lpfnWndProc = &Owner::proc;
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.lpszClassName = L"WinShun.Test.ClipOwner";
            ::RegisterClassW(&wc);
            m_window = ::CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
            ::SetWindowLongPtrW(m_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            ready.count_down();
            MSG msg;
            while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
                ::DispatchMessageW(&msg);
        });
        ready.wait();
    }

    ~Owner()
    {
        ::PostMessageW(m_window, WM_CLOSE, 0, 0);
        m_thread.join();
    }

    // Text offered without its data; the first `refusals` askings get none.
    void offerLater(const QString& text, int refusals)
    {
        run([&] {
            m_text = text;
            m_refusals = refusals;
            m_asked = 0;
            ::SetClipboardData(CF_UNICODETEXT, nullptr);
        });
    }

    // Text with a mark of `format` holding `id`, as a Win顺 writes one.
    void offerMarked(const QString& text, const std::wstring& format, qint64 id)
    {
        run([&] {
            setText(text);
            ::SetClipboardData(::RegisterClipboardFormatW(format.c_str()), globalOf(&id, sizeof id));
        });
    }

    // Text with other formats beside it, each by its registered name.
    void offerFormats(const QString& text, const std::vector<std::pair<QString, QByteArray>>& formats)
    {
        run([&] {
            setText(text);
            for (const auto& [name, data] : formats)
                ::SetClipboardData(formatNamed(name), globalOf(data.constData(), static_cast<std::size_t>(data.size())));
        });
    }

    // Only these formats, no text: by registered name, or a standard one's number.
    void offerOnly(const std::vector<std::pair<QString, QByteArray>>& formats, const QByteArray& dib = {})
    {
        run([&] {
            for (const auto& [name, data] : formats)
                ::SetClipboardData(formatNamed(name), globalOf(data.constData(), static_cast<std::size_t>(data.size())));
            if (!dib.isEmpty())
                ::SetClipboardData(CF_DIB, globalOf(dib.constData(), static_cast<std::size_t>(dib.size())));
        });
    }

    // Files, as a program with nothing of the shell's offers them; `format`
    // beside them, as a file manager's.
    void offerFiles(const QStringList& paths, const QString& format = {})
    {
        run([&] {
            DROPFILES header {.pFiles = sizeof(DROPFILES), .fWide = TRUE};
            QByteArray drop(reinterpret_cast<const char*>(&header), sizeof header);
            for (const QString& path : paths) {
                const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
                drop.append(reinterpret_cast<const char*>(native.c_str()), static_cast<qsizetype>((native.size() + 1) * sizeof(wchar_t)));
            }
            drop.append(2, '\0');
            ::SetClipboardData(CF_HDROP, globalOf(drop.constData(), static_cast<std::size_t>(drop.size())));
            if (!format.isEmpty())
                ::SetClipboardData(formatNamed(format), globalOf("\0\0\0\0", 4));
        });
    }

    int asked() const { return m_asked.load(); }

private:
    static constexpr UINT kRun = WM_APP + 1;

    // `what` on the owner's thread, with the clipboard opened and emptied.
    void run(const std::function<void()>& what)
    {
        ::SendMessageW(m_window, kRun, 0, reinterpret_cast<LPARAM>(&what));
    }

    static LRESULT CALLBACK proc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<Owner*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
        switch (msg) {
        case kRun:
            for (int attempt = 0; attempt < 100 && !::OpenClipboard(window); ++attempt)
                ::Sleep(10);
            ::EmptyClipboard();
            (*reinterpret_cast<const std::function<void()>*>(lParam))();
            ::CloseClipboard();
            return 0;
        case WM_RENDERFORMAT:
            if (self && wParam == CF_UNICODETEXT) {
                ++self->m_asked;
                if (self->m_refusals > 0)
                    --self->m_refusals;
                else
                    setText(self->m_text);
            }
            return 0;
        case WM_DESTROY:
            ::PostQuitMessage(0);
            return 0;
        default:
            return ::DefWindowProcW(window, msg, wParam, lParam);
        }
    }

    HWND m_window = nullptr;
    std::thread m_thread;
    QString m_text; // the owner's thread's
    int m_refusals = 0;
    std::atomic<int> m_asked = 0;
};

// What the watcher was told.
struct Heard {
    std::mutex mutex;
    QStringList captured;
    ClipCapture last;
    QList<qint64> reused;

    ClipboardWatcher::Callbacks callbacks()
    {
        return {.captured =
                    [this](ClipCapture capture) {
                        const std::lock_guard lock(mutex);
                        captured.append(capture.text);
                        last = std::move(capture);
                    },
            .reused =
                [this](qint64 id) {
                    const std::lock_guard lock(mutex);
                    reused.append(id);
                }};
    }
    QStringList texts()
    {
        const std::lock_guard lock(mutex);
        return captured;
    }
    QList<qint64> ids()
    {
        const std::lock_guard lock(mutex);
        return reused;
    }
};

// The name of the mark this computer's Win顺 puts on what it writes.
std::wstring ownMark()
{
    std::wstring found;
    for (int attempt = 0; attempt < 100 && !::OpenClipboard(nullptr); ++attempt)
        ::Sleep(10);
    for (UINT format = ::EnumClipboardFormats(0); format; format = ::EnumClipboardFormats(format)) {
        wchar_t name[256] {};
        if (::GetClipboardFormatNameW(format, name, 256) > 0 && std::wstring_view(name).starts_with(L"WinShun.ClipboardEntry"))
            found = name;
    }
    ::CloseClipboard();
    return found;
}

// This program as another one, by the name of its file: puts text and marks on
// the clipboard and keeps them there until its input ends (runAsAnother).
int copyAsAnother(const QStringList& args)
{
    Owner owner;
    std::vector<std::pair<QString, QByteArray>> marks;
    for (const QString& mark : args.mid(3))
        marks.emplace_back(mark, QByteArray(4, '\0'));
    owner.offerFormats(args.at(2), marks);
    std::puts("copied");
    std::fflush(stdout);
    while (std::getchar() != EOF) { }
    return 0;
}

bool onTheUsersStation()
{
    wchar_t name[256] {};
    DWORD needed = 0;
    return !::GetUserObjectInformationW(::GetProcessWindowStation(), UOI_NAME, name, sizeof name, &needed)
        || ::_wcsicmp(name, L"WinSta0") == 0;
}

// This program again, on a window station of its own; its exit code.
int runOnOwnStation()
{
    const HWINSTA station = ::CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
    wchar_t name[256] {};
    DWORD needed = 0;
    if (!station || !::GetUserObjectInformationW(station, UOI_NAME, name, sizeof name, &needed)) {
        std::printf("SKIP   : no window station of its own (error %lu): the user's clipboard is left alone\n", ::GetLastError());
        return 0;
    }
    const HWINSTA users = ::GetProcessWindowStation();
    ::SetProcessWindowStation(station);
    const HDESK desktop = ::CreateDesktopW(L"clip", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    ::SetProcessWindowStation(users);
    if (!desktop) {
        std::printf("SKIP   : no desktop on it (error %lu): the user's clipboard is left alone\n", ::GetLastError());
        return 0;
    }
    std::wstring where = std::wstring(name) + L"\\clip";
    STARTUPINFOW startup {sizeof startup};
    startup.lpDesktop = where.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = ::GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
    for (const HANDLE handle : {startup.hStdInput, startup.hStdOutput, startup.hStdError})
        ::SetHandleInformation(handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    std::wstring command = ::GetCommandLineW();
    PROCESS_INFORMATION process {};
    if (!::CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) {
        std::printf("FAIL!  : could not start on the window station (error %lu)\n", ::GetLastError());
        return 1;
    }
    DWORD code = 1;
    if (::WaitForSingleObject(process.hProcess, 120'000) == WAIT_OBJECT_0)
        ::GetExitCodeProcess(process.hProcess, &code);
    else
        ::TerminateProcess(process.hProcess, 1);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    ::CloseDesktop(desktop);
    ::CloseWindowStation(station);
    return static_cast<int>(code);
}

} // namespace

class ClipRemoteTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QVERIFY(!onTheUsersStation()); }

    // The station may be the next clipboard test's too (tst_pinclipboard runs
    // only on an empty one): left as found. Never the user's.
    void cleanupTestCase()
    {
        if (!onTheUsersStation() && ::OpenClipboard(nullptr)) {
            ::EmptyClipboard();
            ::CloseClipboard();
        }
    }

    // Remote Desktop fetches the data from the other computer only when asked;
    // asked too soon, or while another program asks, it gives none.
    void aDelayedCopyRefusedAtFirstIsRecorded()
    {
        Owner remote;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        remote.offerLater(u"from the other computer"_s, 2);
        QTRY_COMPARE_WITH_TIMEOUT(heard.texts(), QStringList {u"from the other computer"_s}, 5000);
        QCOMPARE(remote.asked(), 3);
        QTest::qWait(500); // the rendering counts as a change: still one entry
        QCOMPARE(heard.texts().size(), 1);
    }

    void aCopyRefusedForGoodIsGivenUp()
    {
        Owner remote;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        remote.offerLater(u"never comes"_s, 1000);
        QTRY_VERIFY_WITH_TIMEOUT(remote.asked() >= 2, 3000);
        QTest::qWait(5000);
        const int asked = remote.asked();
        QVERIFY2(asked <= 5, qPrintable(QString::number(asked)));
        QTest::qWait(1500);
        QCOMPARE(remote.asked(), asked); // no asking without end
        QVERIFY(heard.texts().isEmpty());
    }

    // Remote Desktop, at both its ends, marks every copy it brings across as
    // not for the clipboard history, whatever the program over there said
    // (GitHub #788, #694): nothing copied there was recorded here, nor the
    // other way. From any other program the mark is its own wish, and a
    // password manager's second mark comes across and still counts.
    void remoteDesktopsMarkIsNotTheProgramsWish_data()
    {
        QTest::addColumn<QString>("program");
        QTest::addColumn<QStringList>("marks");
        QTest::addColumn<QString>("outcome");
        const QStringList history {u"CanIncludeInClipboardHistory"_s, u"CanUploadToCloudClipboard"_s};
        QTest::newRow("from there") << u"mstsc.exe"_s << history << u"captured"_s;
        QTest::newRow("in the session") << u"rdpclip.exe"_s << history << u"captured"_s;
        QTest::newRow("a password, from there") << u"mstsc.exe"_s
                                                << (history + QStringList {u"ExcludeClipboardContentFromMonitorProcessing"_s})
                                                << u"monitoring-excluded"_s;
        QTest::newRow("another program") << u"vault.exe"_s << history << u"history-excluded"_s;
    }
    void remoteDesktopsMarkIsNotTheProgramsWish()
    {
        QFETCH(QString, program);
        QFETCH(QStringList, marks);
        QFETCH(QString, outcome);
        QTemporaryDir dir;
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), dir.filePath(program)));
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());

        QProcess other;
        other.start(dir.filePath(program), QStringList {u"--copy"_s, u"copied over there"_s} + marks);
        QVERIFY(other.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(other.canReadLine(), 10000);
        const auto last = [&] {
            return watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject()[u"outcome"_s].toString();
        };
        QTRY_COMPARE_WITH_TIMEOUT(last(), outcome, 5000);
        QTRY_COMPARE(heard.texts(), outcome == u"captured"_s ? QStringList {u"copied over there"_s} : QStringList {});
        other.closeWriteChannel();
        QVERIFY(other.waitForFinished(10000));
    }

    // Chrome and Edge mark what is copied in a private window as not for the
    // history, and a password from their password manager with the same marks.
    // With the setting on the first is recorded and the second is not: a page's
    // copy names its page, an address is an address, a password is bare words
    // (GitHub #789). A program built on Chromium (uTools) gets the marks on
    // every copy from its pages, which it keeps in memory only: those name
    // their page and are recorded, setting or not (官网 ebdf7a67); its bare
    // words, a password's look, are still not.
    void aPrivateWindowsCopyIsRecordedWhenAsked_data()
    {
        QTest::addColumn<QString>("program");
        QTest::addColumn<bool>("wanted");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("more");
        QTest::addColumn<QString>("outcome");
        const QStringList page {u"Chromium internal source URL"_s, u"Chromium internal source RFH token"_s};
        QTest::newRow("not asked for") << u"chrome.exe"_s << false << u"words"_s << page << u"history-excluded"_s;
        QTest::newRow("a page's") << u"chrome.exe"_s << true << u"words"_s << page << u"captured"_s;
        QTest::newRow("the address bar's") << u"chrome.exe"_s << true << u"https://example.com/a?b=c"_s << QStringList {} << u"captured"_s;
        QTest::newRow("a password") << u"chrome.exe"_s << true << u"httpS3cret!"_s << QStringList {} << u"history-excluded"_s;
        QTest::newRow("marked twice") << u"chrome.exe"_s << true << u"words"_s
                                      << (page + QStringList {u"ExcludeClipboardContentFromMonitorProcessing"_s})
                                      << u"monitoring-excluded"_s;
        QTest::newRow("a program's page") << u"uTools.exe"_s << false << u"words"_s
                                          << QStringList {u"Chromium internal source URL"_s} << u"captured"_s;
        QTest::newRow("a program's page, marked twice") << u"uTools.exe"_s << false << u"words"_s
                                                        << (page + QStringList {u"ExcludeClipboardContentFromMonitorProcessing"_s})
                                                        << u"monitoring-excluded"_s;
        QTest::newRow("a program's bare words") << u"vault.exe"_s << true << u"httpS3cret!"_s << QStringList {}
                                                << u"history-excluded"_s;
    }
    void aPrivateWindowsCopyIsRecordedWhenAsked()
    {
        QFETCH(QString, program);
        QFETCH(bool, wanted);
        QFETCH(QString, text);
        QFETCH(QStringList, more);
        QFETCH(QString, outcome);
        QTemporaryDir dir;
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), dir.filePath(program)));
        Heard heard;
        ClipboardWatcher::Callbacks callbacks = heard.callbacks();
        callbacks.isBrowser = [](const QString& exe) { return exe.compare(u"chrome.exe"_s, Qt::CaseInsensitive) == 0; };
        ClipboardWatcher watcher({.record = true, .privateWindows = wanted}, std::move(callbacks));
        QTRY_VERIFY(watcher.listening());

        QProcess other;
        other.start(dir.filePath(program),
            QStringList {u"--copy"_s, text, u"CanIncludeInClipboardHistory"_s, u"CanUploadToCloudClipboard"_s} + more);
        QVERIFY(other.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(other.canReadLine(), 10000);
        const auto last = [&] {
            return watcher.diagnosticStatus()[u"recent_reads"_s].toArray().last().toObject()[u"outcome"_s].toString();
        };
        QTRY_COMPARE_WITH_TIMEOUT(last(), outcome, 5000);
        QTRY_COMPARE(heard.texts(), outcome == u"captured"_s ? QStringList {text} : QStringList {});
        other.closeWriteChannel();
        QVERIFY(other.waitForFinished(10000));
    }

    // The other computer's Win顺 pastes from its history: its mark comes
    // along. Taken for this one's own write it was not recorded, and another
    // entry of this history moved to the top.
    void anotherComputersMarkIsACopy()
    {
        Owner remote;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        remote.offerMarked(u"pasted over there"_s, L"WinShun.ClipboardEntry", 12345);
        QTRY_COMPARE(heard.texts(), QStringList {u"pasted over there"_s});
        QVERIFY(heard.ids().isEmpty());
    }

    // A web editor's chips are only in the format its page wrote; the text and
    // HTML have spaces where they were. Kept, and put back with the paste.
    void aWebEditorsOwnFormatsAreKept()
    {
        const QString chromium = u"Chromium Web Custom MIME Data Format"_s;
        const QString firefox = u"application/x-moz-custom-clipdata"_s;
        const QByteArray chips = QByteArray("\x10\0\0\0chips\0\x01\x02", 12);
        const QByteArray moz = QByteArray("\0\0\0\x01moz", 7);
        Owner editor;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        editor.offerFormats(u"words    "_s,
            {{u"HTML Format"_s, QByteArray("Version:0.9\r\n<div>words    </div>")}, {chromium, chips}, {firefox, moz},
                {u"Chromium internal source URL"_s, QByteArray("https://example.com/")}, {u"A.Private.Format"_s, "x"}});
        QTRY_COMPARE(heard.texts(), QStringList {u"words    "_s});
        ClipCapture capture;
        {
            const std::lock_guard lock(heard.mutex);
            capture = heard.last;
        }
        QStringList names;
        for (const ClipFormat& format : unpackClipFormats(capture.formats))
            names.append(format.name);
        QCOMPARE(names, (QStringList {chromium, firefox}));
        std::atomic<int> written = -1;
        watcher.write({.text = capture.text, .html = capture.html, .formats = capture.formats, .id = 3},
            [&](auto sequence) { written = sequence ? 1 : 0; });
        QTRY_COMPARE(written.load(), 1);
        QCOMPARE(clipboardData(chromium).first(chips.size()), chips);
        QCOMPARE(clipboardData(firefox).first(moz.size()), moz);
    }

    // PowerPoint, cells or a whole table copied: HTML and its own format, no
    // text. Recorded by the table's words, tab-separated as Excel copies, with
    // both formats kept for pasting back a table (GitHub #711).
    void aTableWithoutTextIsRecorded()
    {
        const QByteArray html = cfhtml::make(
            "<table><col span=2><tr><td><p><span\r\n style='x'>4</span></p></td><td><p>5 &amp; 6</p></td></tr>"
            "<tr><td><p>7</p></td><td><p>first\r\nline</p><p>second</p></td></tr></table>");
        const QByteArray native = QByteArray("\x01\x02""art", 5);
        const QString table = u"Art::Table ClipFormat"_s;
        Owner office;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        office.offerOnly({{u"HTML Format"_s, html}, {table, native}});
        QTRY_COMPARE_WITH_TIMEOUT(heard.texts(), QStringList {u"4\t5 & 6\n7\tfirst line second"_s}, 5000);
        ClipCapture capture;
        {
            const std::lock_guard lock(heard.mutex);
            capture = heard.last;
        }
        QCOMPARE(capture.kind, ClipKind::Text);
        QCOMPARE(capture.html.first(html.size()), html);
        const QList<ClipFormat> kept = unpackClipFormats(capture.formats);
        QCOMPARE(kept.size(), 1);
        QCOMPARE(kept.first().name, table);
        std::atomic<int> written = -1;
        watcher.write({.text = capture.text, .html = capture.html, .formats = capture.formats, .id = 3},
            [&](auto sequence) { written = sequence ? 1 : 0; });
        QTRY_COMPARE(written.load(), 1);
        QCOMPARE(clipboardData(table).first(native.size()), native);
        QCOMPARE(clipboardData(u"HTML Format"_s).first(html.size()), html);
    }

    // What PowerPoint 16 put on the clipboard for one column of a table.
    void aColumnCopiedInPowerPointIsRecorded()
    {
        QFile file(QStringLiteral(WINSHUN_TEST_DATA "/clipboard/powerpoint-column.html"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        Owner office;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        office.offerOnly({{u"HTML Format"_s, file.readAll()}});
        QTRY_COMPARE_WITH_TIMEOUT(heard.texts(), QStringList {u"2\n5\n8"_s}, 5000);
    }

    // Empty cells are a table still (GitHub #729): PowerPoint's own format says
    // so, and they paste back as one. A whole empty table comes with pictures
    // of itself too; it is the table that is kept. A page's table round a
    // picture, without that format, stays the picture.
    void anEmptyPowerPointTableIsRecorded()
    {
        QFile file(QStringLiteral(WINSHUN_TEST_DATA "/clipboard/powerpoint-empty-row.html"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray html = file.readAll();
        const QByteArray native = QByteArray("\x01\x02""art", 5);
        const QString table = u"Art::Table ClipFormat"_s;
        QImage image(4, 3, QImage::Format_RGB32);
        image.fill(Qt::red);
        BITMAPINFOHEADER header {sizeof(BITMAPINFOHEADER), 4, -3, 1, 32, BI_RGB};
        QByteArray dib(reinterpret_cast<const char*>(&header), sizeof header);
        dib.append(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes());
        Owner office;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        office.offerOnly({{u"HTML Format"_s, html}, {table, native}});
        QTRY_COMPARE_WITH_TIMEOUT(heard.texts(), QStringList {u"\t\t"_s}, 5000);
        ClipCapture capture;
        {
            const std::lock_guard lock(heard.mutex);
            capture = heard.last;
        }
        QCOMPARE(capture.kind, ClipKind::Text);
        QCOMPARE(capture.html.first(html.size()), html);
        QCOMPARE(unpackClipFormats(capture.formats).size(), 1);
        QCOMPARE(unpackClipFormats(capture.formats).first().name, table);

        office.offerOnly({{u"HTML Format"_s, html}, {table, native}}, dib); // the whole table: pictured too
        QTRY_COMPARE_WITH_TIMEOUT(heard.texts().size(), 2, 5000);
        {
            const std::lock_guard lock(heard.mutex);
            QCOMPARE(heard.last.kind, ClipKind::Text);
            QCOMPARE(heard.last.text, u"\t\t"_s);
        }

        office.offerOnly({{u"HTML Format"_s, cfhtml::make("<table><tr><td><img src=\"a.png\"></td></tr></table>")}}, dib);
        QTRY_COMPARE_WITH_TIMEOUT(heard.texts().size(), 3, 5000);
        const std::lock_guard lock(heard.mutex);
        QCOMPARE(heard.last.kind, ClipKind::Image);
    }

    // A browser's "copy image" offers HTML around a bitmap: still the picture.
    // HTML alone, with words and no table, is recorded by the words.
    void htmlWithoutTextBesideAPictureStaysThePicture()
    {
        QImage image(4, 3, QImage::Format_RGB32);
        image.fill(Qt::red);
        BITMAPINFOHEADER header {sizeof(BITMAPINFOHEADER), 4, -3, 1, 32, BI_RGB};
        QByteArray dib(reinterpret_cast<const char*>(&header), sizeof header);
        dib.append(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes());
        Owner browser;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        browser.offerOnly({{u"HTML Format"_s, cfhtml::make("<img src=\"https://example.com/a.png\" alt=\"words\">")}}, dib);
        QTRY_COMPARE_WITH_TIMEOUT(heard.texts().size(), 1, 5000);
        {
            const std::lock_guard lock(heard.mutex);
            QCOMPARE(heard.last.kind, ClipKind::Image);
            QCOMPARE(heard.last.width, 4);
        }
        browser.offerOnly({{u"HTML Format"_s, cfhtml::make("<div>one<br>two</div><style>p{}</style>")}});
        QTRY_COMPARE_WITH_TIMEOUT(heard.texts().size(), 2, 5000);
        QCOMPARE(heard.texts().last(), u"one\ntwo"_s);
    }

    // WeChat copies an article's picture as a file in its own temporary
    // folder, gone after a restart (官网 b5f94529): the picture is kept. A
    // file someone put somewhere stays a file, in a folder named "temp" at a
    // drive's top, or copied in a file manager, too.
    void aPictureInATemporaryFolderIsKeptAsAPicture()
    {
        const QTemporaryDir dir(QDir::currentPath() + u"/clip-XXXXXX"_s); // not in %TEMP%
        QVERIFY(dir.isValid());
        const QString cache = dir.filePath(u"FileStorage/Temp/2025-12"_s);
        const QString own = dir.filePath(u"Pictures"_s);
        QVERIFY(QDir().mkpath(cache) && QDir().mkpath(own));
        QImage image(5, 3, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(cache + u"/a.jpg"_s) && image.save(cache + u"/b.png"_s) && image.save(own + u"/a.png"_s));
        QFile words(cache + u"/a.png"_s); // no picture, whatever its name says
        QVERIFY(words.open(QIODevice::WriteOnly) && words.write("words") == 5);
        words.close();

        Owner chat;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        int copies = 0;
        const auto kindOf = [&](const QStringList& paths, const QString& format = {}) {
            chat.offerFiles(paths, format);
            ++copies;
            if (!QTest::qWaitFor([&] { return heard.texts().size() == copies; }, 5000))
                return -1;
            const std::lock_guard lock(heard.mutex);
            return static_cast<int>(heard.last.kind);
        };
        constexpr int files = static_cast<int>(ClipKind::Files);
        constexpr int picture = static_cast<int>(ClipKind::Image);
        QCOMPARE(kindOf({cache + u"/a.jpg"_s}), picture);
        {
            const std::lock_guard lock(heard.mutex);
            QCOMPARE(QSize(heard.last.width, heard.last.height), QSize(5, 3));
            QVERIFY(heard.last.text.isEmpty() && !heard.last.imageData.isEmpty() && !heard.last.hash.isEmpty());
            QCOMPARE(heard.last.imageFormat, ClipImageFormat::Jpeg); // the file's own bytes
        }
        const QTemporaryDir temp;
        QVERIFY(image.save(temp.filePath(u"c.png"_s)));
        QCOMPARE(kindOf({temp.filePath(u"c.png"_s)}), picture);
        QCOMPARE(kindOf({own + u"/a.png"_s}), files);
        QCOMPARE(kindOf({cache + u"/a.jpg"_s, cache + u"/b.png"_s}), files);
        QCOMPARE(kindOf({cache + u"/a.jpg"_s}, u"Shell IDList Array"_s), files);
        QCOMPARE(kindOf({cache + u"/a.png"_s}), files);
        QCOMPARE(kindOf({cache + u"/gone.png"_s}), files);
        QCOMPARE(kindOf({u"C:/temp/gone.png"_s}), files);
    }

    // This computer's own write, put back by a program that borrowed the
    // clipboard, is still its history entry.
    void thisComputersMarkIsItsOwnEntry()
    {
        Owner other;
        Heard heard;
        ClipboardWatcher watcher({true}, heard.callbacks());
        QTRY_VERIFY(watcher.listening());
        std::atomic<int> written = -1;
        watcher.write({.text = u"mine"_s, .id = 7}, [&](auto sequence) { written = sequence ? 1 : 0; });
        QTRY_COMPARE(written.load(), 1);
        const std::wstring mark = ownMark();
        QVERIFY(!mark.empty());
        other.offerMarked(u"mine"_s, mark, 7);
        QTRY_COMPARE(heard.ids(), QList<qint64> {7});
        QVERIFY(heard.texts().isEmpty());
    }
};

int main(int argc, char** argv)
{
    if (onTheUsersStation())
        return runOnOwnStation();
    qputenv("QT_QPA_PLATFORM", "offscreen"); // no window: only the fonts a text document wants
    QGuiApplication app(argc, argv);
    if (app.arguments().value(1) == u"--copy"_s)
        return copyAsAnother(app.arguments());
    ClipRemoteTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_clipremote.moc"
