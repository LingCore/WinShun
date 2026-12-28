// Dispatch/lease regressions use only private window messages: no global
// keystrokes or user files. serviceWorker optionally uses a real SYSTEM
// --console service on WINSHUN_KEY_TEST_PIPE, without installing/replacing it.
#include "KeyListener.h"
#include "HotkeyPresses.h"
#include "HotkeyText.h"
#include "CopilotKey.h"
#include "HotkeyRecheck.h"
#include "KeyListenerProtocol.h"
#include "LoneAlt.h"
#include "NumberKeys.h"
#include "OwnInput.h"
#include "PlainHotkeys.h"
#include "ServiceKeyListener.h"
#include "VolumeProtocol.h"
#include "Win32Util.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <algorithm>
#include <array>
#include <atomic>
#include <latch>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace ws;
using namespace ws::volproto;
using namespace Qt::StringLiterals;

namespace {
// A message-only window counting WM_HOTKEY, for plainkeys.
struct HotkeyWindow {
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_HOTKEY) {
            auto* self = reinterpret_cast<HotkeyWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (self) {
                ++self->count;
                self->lastId = static_cast<int>(wParam);
                self->lastVk = HIWORD(lParam);
                if (self->pressed)
                    self->pressed();
            }
            return 0;
        }
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    HotkeyWindow()
    {
        WNDCLASSW type {};
        type.lpfnWndProc = proc;
        type.hInstance = ::GetModuleHandleW(nullptr);
        type.lpszClassName = L"WinShun.Test.PlainHotkeys";
        ::RegisterClassW(&type);
        hwnd = ::CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    }
    ~HotkeyWindow()
    {
        plainkeys::unregisterAll(hwnd);
        ::DestroyWindow(hwnd);
    }
    HWND hwnd = nullptr;
    int count = 0;
    int lastId = 0;
    UINT lastVk = 0;
    std::function<void()> pressed;
};

// A function key from F24 down that nobody holds alone, or 0.
UINT freePlainKey()
{
    for (UINT vk = VK_F24; vk >= VK_F13; --vk) {
        if (::RegisterHotKey(nullptr, 0x7243, MOD_NOREPEAT, vk)) {
            ::UnregisterHotKey(nullptr, 0x7243);
            return vk;
        }
    }
    return 0;
}
} // namespace

class KeyListenerTest : public QObject {
    Q_OBJECT

    // `reports`: 0 for a listener from before double Alt, kReportsAlt for one from before double Shift.
    static void ready(KeyListener& listener, DWORD pid, LPARAM reports = keyproto::kReportsAlt | keyproto::kReportsShift)
    {
        listener.setServiceProcess(pid);
        ::SendMessageW(listener.window(), keyproto::kReady, pid, reports);
    }

    static void tap(KeyListener& listener, DWORD pid, DWORD key, DWORD time)
    {
        ::SendMessageW(listener.window(), keyproto::kTap, keyproto::tapWord(pid, key, false), time);
    }

private slots:
    void copilotKey()
    {
        QCOMPARE(hotkeys::launcherLabel(u"Win+Shift+F23"_s), u"Copilot"_s);
        QCOMPARE(hotkeys::launcherLabel(u"Shift+Meta+F23"_s), u"Copilot"_s);
        QCOMPARE(hotkeys::launcherLabel(u"Win+C"_s), u"Win+C"_s);
        using enum CopilotKey::Action;
        CopilotKey::Press key;
        const auto chord = Qt::MetaModifier | Qt::ShiftModifier;
        QCOMPARE(key.event('C', true, Qt::MetaModifier), Pass);
        QCOMPARE(key.event(VK_F23, true, Qt::ShiftModifier), Pass);
        QCOMPARE(key.event(VK_F23, true, chord | Qt::ControlModifier), Pass);
        QCOMPARE(key.event(VK_F23, true, chord | Qt::AltModifier), Pass);
        QCOMPARE(key.event(VK_F23, true, chord, true), Pass); // held before binding
        QCOMPARE(key.event(VK_F23, false, chord), Pass);
        QCOMPARE(key.event(VK_F23, true, chord), Open);
        QCOMPARE(key.event(VK_LWIN, false, Qt::ShiftModifier), Pass);
        QCOMPARE(key.event(VK_F23, true, {}), Consume); // held across focus change
        QCOMPARE(key.event(VK_F23, false, {}), Consume);
        QCOMPARE(key.event(VK_F23, true, chord), Open);
    }

    void routingAndHandover()
    {
        std::atomic<int> count {0};
        KeyListener listener({.doubleCtrl = [&](const KeyListener::Tap&) { ++count; }});
        QVERIFY(listener.isActive());
        constexpr DWORD first = 12345, second = 54321;
        DWORD time = ::GetTickCount() - 100;
        tap(listener, first, VK_LCONTROL, time);
        QCOMPARE(count.load(), 0); // no ready/lease yet
        ready(listener, first);
        QVERIFY(listener.serviceActive());
        tap(listener, second, VK_LCONTROL, time);
        QCOMPARE(count.load(), 0); // a stale or unrelated worker
        tap(listener, first, VK_LCONTROL, time);
        QCOMPARE(count.load(), 1);
        tap(listener, first, VK_LCONTROL, time);
        QCOMPARE(count.load(), 1); // same physical gesture, one notification
        listener.setSide(DoubleTapDetector::Side::Right);
        tap(listener, first, VK_LCONTROL, ++time);
        QCOMPARE(count.load(), 1);
        tap(listener, first, VK_RCONTROL, ++time);
        QCOMPARE(count.load(), 2);
        ready(listener, second);
        tap(listener, first, VK_RCONTROL, ++time);
        QCOMPARE(count.load(), 2);
        tap(listener, second, VK_RCONTROL, ++time);
        QCOMPARE(count.load(), 3);
        tap(listener, second, VK_RCONTROL, time - 2000);
        QCOMPARE(count.load(), 3); // old queued events cannot toggle later
        listener.setServiceProcess(0);
        QVERIFY(!listener.serviceActive());
        tap(listener, second, VK_RCONTROL, ++time);
        QCOMPARE(count.load(), 3);
    }

    // GitHub #111: the UIAccess listener tells where the double tap began
    // (keyproto::tapTimes), for "pressed again"; one from before, nothing.
    void serviceTapFirstPress()
    {
        std::vector<KeyListener::Tap> taps; // the listener's thread adds them while the test waits in SendMessage
        KeyListener listener({.doubleCtrl = [&](const KeyListener::Tap& tap) { taps.push_back(tap); }});
        QVERIFY(listener.isActive());
        constexpr DWORD pid = 12345;
        ready(listener, pid);
        const auto time = static_cast<std::uint32_t>(::GetTickCount() - 100);
        ::SendMessageW(listener.window(), keyproto::kTap, keyproto::tapWord(pid, VK_LCONTROL, false),
            keyproto::tapTimes(time, 310));
        QCOMPARE(taps.size(), std::size_t {1});
        QCOMPARE(taps[0].time, time);
        QVERIFY(taps[0].firstPress == std::optional<std::uint32_t>(time - 310));
        QVERIFY(taps[0].from == KeyListener::Tap::From::Helper);
        tap(listener, pid, VK_LCONTROL, time + 1); // a listener from before: the time alone
        QCOMPARE(taps.size(), std::size_t {2});
        QCOMPARE(taps[1].time, time + 1);
        QVERIFY(!taps[1].firstPress);
    }

    // GitHub #606: a double Alt during which another window came to the
    // front was Alt+Tab twice, whatever was seen of the Tab. The listener
    // counts its own start as a window coming to the front.
    void altThatSwitchedWindowsIsNoDoubleAlt()
    {
        std::vector<KeyListener::Tap> taps; // the listener's thread adds them while the test waits in SendMessage
        std::vector<KeyListener::Note> notes;
        const auto before = static_cast<std::uint32_t>(::GetTickCount());
        ::Sleep(50);
        KeyListener listener({.doubleCtrl = [&](const KeyListener::Tap& tap) { taps.push_back(tap); },
            .note = [&](const KeyListener::Note& note) { notes.push_back(note); }});
        QVERIFY(listener.isActive());
        listener.setKeys(KeyListener::Keys::All);
        constexpr DWORD pid = 12345;
        ready(listener, pid);
        ::Sleep(50);
        // Each some time after the last: taps a few ms apart are one gesture
        // told twice (TapTeller).
        const auto tapNow = [&](DWORD key, std::optional<std::uint32_t> firstPress) {
            ::Sleep(100);
            const auto now = static_cast<std::uint32_t>(::GetTickCount());
            ::SendMessageW(listener.window(), keyproto::kTap, keyproto::tapWord(pid, key, false),
                keyproto::tapTimes(now, now - firstPress.value_or(now - 10)));
        };
        // Ctrl's is one whenever it began: Ctrl+Tab switches no window.
        tapNow(VK_LCONTROL, before);
        QCOMPARE(taps.size(), std::size_t {1});
        QCOMPARE(notes.size(), std::size_t {0});
        // Alt's, begun before the window came to the front, ended after.
        tapNow(VK_LMENU, before);
        QCOMPARE(taps.size(), std::size_t {1});
        QCOMPARE(notes.size(), std::size_t {1});
        QVERIFY(notes[0].kind == KeyListener::Note::Kind::Switched);
        // Begun after it: a double Alt. (No window may come to the front
        // in its 10 ms.)
        tapNow(VK_LMENU, std::nullopt);
        QCOMPARE(taps.size(), std::size_t {2});
        QCOMPARE(taps[1].key, std::uint32_t {VK_LMENU});
    }

    void altTaps()
    {
        std::atomic<int> count {0};
        std::vector<std::string> lines; // the listener's thread writes them while the test waits in SendMessage
        KeyListener listener({.doubleCtrl = [&](const KeyListener::Tap&) { ++count; },
            .log = [&](const std::string& line) { lines.push_back(line); }});
        constexpr DWORD pid = 12345;
        DWORD time = ::GetTickCount() - 100;
        ready(listener, pid); // it tells of Ctrl's and Alt's taps; only the key set counts
        tap(listener, pid, VK_LMENU, ++time);
        QCOMPARE(count.load(), 0);
        listener.setKeys(KeyListener::Keys::Alt);
        tap(listener, pid, VK_LCONTROL, ++time);
        QCOMPARE(count.load(), 0);
        tap(listener, pid, VK_LMENU, ++time);
        QCOMPARE(count.load(), 1);
        listener.setSide(DoubleTapDetector::Side::Right);
        tap(listener, pid, VK_LMENU, ++time);
        QCOMPARE(count.load(), 1);
        tap(listener, pid, VK_RMENU, ++time);
        QCOMPARE(count.load(), 2);
        // One from before double Alt: Alt's are this process's own Raw Input's
        // to tell of, Ctrl's still its. The log says so, once.
        const auto oldService = [&] {
            return std::ranges::count_if(lines, [](const std::string& l) { return l.starts_with("Double Alt or Shift:"); });
        };
        QCOMPARE(oldService(), 0);
        ready(listener, pid, 0);
        ready(listener, pid, 0);
        QCOMPARE(oldService(), 1);
        QVERIFY(listener.serviceActive());
        tap(listener, pid, VK_RMENU, ++time);
        QCOMPARE(count.load(), 2);
        listener.setKeys(KeyListener::Keys::Ctrl);
        listener.setSide(DoubleTapDetector::Side::Both);
        tap(listener, pid, VK_LCONTROL, ++time);
        QCOMPARE(count.load(), 3);
    }

    void shiftTaps()
    {
        std::atomic<int> count {0};
        std::vector<std::string> lines;
        KeyListener listener({.doubleCtrl = [&](const KeyListener::Tap&) { ++count; },
            .log = [&](const std::string& line) { lines.push_back(line); }});
        constexpr DWORD pid = 12345;
        DWORD time = ::GetTickCount() - 100;
        ready(listener, pid);
        tap(listener, pid, VK_LSHIFT, ++time);
        QCOMPARE(count.load(), 0); // Ctrl is the key set
        listener.setKeys(KeyListener::Keys::Shift);
        tap(listener, pid, VK_LCONTROL, ++time);
        QCOMPARE(count.load(), 0);
        tap(listener, pid, VK_LMENU, ++time);
        QCOMPARE(count.load(), 0);
        tap(listener, pid, VK_LSHIFT, ++time);
        QCOMPARE(count.load(), 1);
        listener.setSide(DoubleTapDetector::Side::Right);
        tap(listener, pid, VK_LSHIFT, ++time);
        QCOMPARE(count.load(), 1);
        tap(listener, pid, VK_RSHIFT, ++time);
        QCOMPARE(count.load(), 2);
        // One from before double Shift (it tells of Ctrl and Alt): Shift's are
        // this process's own Raw Input's to tell of; the log says so, once.
        const auto oldService = [&] {
            return std::ranges::count_if(lines, [](const std::string& l) { return l.starts_with("Double Alt or Shift:"); });
        };
        QCOMPARE(oldService(), 0);
        ready(listener, pid, keyproto::kReportsAlt);
        ready(listener, pid, keyproto::kReportsAlt);
        QCOMPARE(oldService(), 1);
        QVERIFY(listener.serviceActive());
        tap(listener, pid, VK_RSHIFT, ++time);
        QCOMPARE(count.load(), 2);
        listener.setKeys(KeyListener::Keys::Alt); // Alt's it still tells of
        listener.setSide(DoubleTapDetector::Side::Both);
        tap(listener, pid, VK_LMENU, ++time);
        QCOMPARE(count.load(), 3);
    }

    // The search's key and the clipboard's own: both told, the side being
    // the search's alone.
    void twoKeys()
    {
        std::vector<std::uint32_t> told; // the listener's thread adds them while the test waits in SendMessage
        KeyListener listener({.doubleCtrl = [&](const KeyListener::Tap& tap) { told.push_back(tap.key); }});
        QVERIFY(listener.isActive());
        constexpr DWORD pid = 12345;
        DWORD time = ::GetTickCount() - 100;
        ready(listener, pid);
        listener.setKeys(KeyListener::Keys::Ctrl | KeyListener::Keys::Shift);
        listener.setSide(DoubleTapDetector::Side::Right, KeyListener::Keys::Ctrl);
        tap(listener, pid, VK_LCONTROL, ++time); // not its side
        tap(listener, pid, VK_LMENU, ++time); // not a key set
        tap(listener, pid, VK_RCONTROL, ++time);
        tap(listener, pid, VK_LSHIFT, ++time); // either of its two
        QCOMPARE(told, (std::vector<std::uint32_t> {VK_RCONTROL, VK_LSHIFT}));
        // A service from before double Shift does not tell of one of them:
        // both are left to this process's own Raw Input.
        ready(listener, pid, keyproto::kReportsAlt);
        tap(listener, pid, VK_RCONTROL, ++time);
        QCOMPARE(told.size(), std::size_t {2});
        listener.setKeys(KeyListener::Keys::None);
        ready(listener, pid);
        tap(listener, pid, VK_RCONTROL, ++time);
        QCOMPARE(told.size(), std::size_t {2});
    }

    // A browser takes the keyboard to its menu on a lone Alt and keeps it
    // there: the listener asks about the window in front as an Alt whose
    // double tap counts goes down, to mask it. The answer here is no, so
    // nothing is sent. The keys come as a hook of Win顺's hands them over.
    void loneAltAskedAboutAsItGoesDown()
    {
        QVERIFY(loneAltTakesKeyboard(L"Chrome_WidgetWin_1")); // Chrome, Edge and the like
        QVERIFY(!loneAltTakesKeyboard(L"OpusApp")); // Word gives the keyboard back by itself
        QVERIFY(!loneAltTakesKeyboard(L"Notepad"));
        if (!::GetForegroundWindow())
            QSKIP("no window in front");
        std::atomic<int> asked {0};
        KeyListener listener({.doubleCtrl = [](const KeyListener::Tap&) {},
            .keepLoneAltFrom = [&](HWND) {
                ++asked;
                return false;
            }});
        QVERIFY(listener.isActive());
        const KeyboardRawInputAside aside; // what the user types meanwhile stays out of it
        const auto key = [](DWORD vk, bool up, ULONG_PTR extra = 0) {
            KBDLLHOOKSTRUCT event {};
            event.vkCode = vk;
            event.scanCode = 0x38;
            event.flags = (up ? LLKHF_UP : 0) | (vk == VK_RMENU ? LLKHF_EXTENDED : 0);
            event.time = ::GetTickCount();
            event.dwExtraInfo = extra;
            KeyListener::hookedKey(event);
        };
        const auto press = [&](DWORD vk, ULONG_PTR extra = 0) {
            key(vk, false, extra);
            key(vk, true, extra);
        };
        // Each batch is read on the listener's thread, with the keys set then.
        const auto askedAfter = [&] {
            QTest::qWait(150);
            return asked.exchange(0);
        };
        listener.setKeys(KeyListener::Keys::Ctrl);
        press(VK_LMENU);
        QCOMPARE(askedAfter(), 0); // Alt's double tap does not count
        listener.setKeys(KeyListener::Keys::Alt);
        press(VK_LMENU);
        press(VK_RMENU);
        QCOMPARE(askedAfter(), 2);
        key(VK_LMENU, false);
        key(VK_LMENU, false); // held: its repeats
        key(VK_LMENU, false);
        key(VK_LMENU, true);
        QCOMPARE(askedAfter(), 1);
        press(VK_LMENU, kOwnInput); // Win顺's own keys
        press(VK_LMENU, kOwnMask);
        QCOMPARE(askedAfter(), 0);
        listener.setSide(DoubleTapDetector::Side::Right);
        press(VK_LMENU);
        QCOMPARE(askedAfter(), 0);
        press(VK_RMENU);
        QCOMPARE(askedAfter(), 1);
    }

    void recordingShortcutPausesRemoteTaps()
    {
        std::atomic<int> count {0};
        KeyListener listener({.doubleCtrl = [&](const KeyListener::Tap&) { ++count; }});
        ready(listener, 12345);
        const RAWINPUTDEVICE remove {1, 6, RIDEV_REMOVE, nullptr};
        QVERIFY(::RegisterRawInputDevices(&remove, 1, sizeof remove));
        tap(listener, 12345, VK_LCONTROL, ::GetTickCount() - 10);
        QCOMPARE(count.load(), 0);
        const RAWINPUTDEVICE restore {1, 6, RIDEV_INPUTSINK, listener.window()};
        QVERIFY(::RegisterRawInputDevices(&restore, 1, sizeof restore));
        tap(listener, 12345, VK_LCONTROL, ::GetTickCount());
        QCOMPARE(count.load(), 1);
    }

    void stalledWorkerFallsBack()
    {
        KeyListener listener({.doubleCtrl = [](const KeyListener::Tap&) { }});
        ready(listener, 12345);
        QVERIFY(listener.serviceActive());
        QTRY_VERIFY_WITH_TIMEOUT(!listener.serviceActive(), keyproto::kLeaseMs + 1000);
        QVERIFY(listener.isActive()); // local Raw Input remains registered
    }

    void noServiceDoesNotBlockOrDisableLocalListener()
    {
        const QByteArray pipe = "WinShun.Test.Missing." + QUuid::createUuid().toByteArray(QUuid::Id128);
        qputenv("WINSHUN_PIPE", pipe);
        KeyListener listener({.doubleCtrl = [](const KeyListener::Tap&) { }});
        QElapsedTimer elapsed;
        elapsed.start();
        {
            ServiceKeyListener service(listener.window(), [&](DWORD pid) { listener.setServiceProcess(pid); });
            QTest::qWait(50);
            QVERIFY(!listener.serviceActive());
            QVERIFY(listener.isActive());
        }
        QVERIFY(elapsed.elapsed() < 1500); // cancellation interrupts the retry delay
        qunsetenv("WINSHUN_PIPE");
    }

    void ordinaryServiceRefusesWorker()
    {
        const QByteArray name = "WinShun.Test.Keys." + QUuid::createUuid().toByteArray(QUuid::Id128);
        QProcess server;
        server.start(QString::fromUtf8(WINSHUN_SERVICE_EXE),
            {QStringLiteral("--console"), QStringLiteral("--pipe"), QString::fromLatin1(name),
                QStringLiteral("--no-privileges")});
        QVERIFY(server.waitForStarted());
        QVERIFY(server.waitForReadyRead());
        Channel channel(::CreateFileW(fullPipePath(QString::fromLatin1(name).toStdWString()).c_str(),
            GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
        QVERIFY(channel.valid());
        Writer w;
        encode(w, Hello {});
        QVERIFY(channel.write(w.finish(Type::Hello), 1000));
        Type type {};
        std::vector<std::byte> payload;
        QVERIFY(channel.read(type, payload, 1000));
        HelloOk ok;
        QVERIFY(type == Type::HelloOk && decode(payload, ok));
        QCOMPARE(ok.capabilities & kCapabilityKeyListener, 0u);
        QCOMPARE(ok.capabilities & kCapabilityHotkeyRelay, 0u);
        w.reset();
        w.u64(1);
        QVERIFY(channel.write(w.finish(Type::OpenKeyListener), 1000));
        QVERIFY(channel.read(type, payload, 1000));
        Error error;
        QVERIFY(type == Type::Error && decode(payload, error));
        QCOMPARE(error.code, DWORD(ERROR_NOT_SUPPORTED));
        channel.close();
        server.kill(); // only the isolated child this test started
        QVERIFY(server.waitForFinished());
    }

    // The service goes when Win顺 does: with no program of its name running
    // for a while, it stops. A copy of ping.exe stands in for Win顺.
    void serviceStopsOnceNoAppRuns()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const QString name = u"wsidle-"_s + QUuid::createUuid().toString(QUuid::Id128).left(8) + u".exe"_s;
        const QString app = folder.filePath(name);
        QVERIFY(QFile::copy(qEnvironmentVariable("SystemRoot") + u"/System32/ping.exe"_s, app));
        const auto start = [&](QProcess& server) {
            server.start(QString::fromUtf8(WINSHUN_SERVICE_EXE),
                {u"--console"_s, u"--pipe"_s, u"WinShun.Test.Idle."_s + QUuid::createUuid().toString(QUuid::Id128),
                    u"--no-privileges"_s, u"--idle-stop"_s, u"1"_s, u"--app-name"_s, name});
            return server.waitForStarted() && server.waitForReadyRead();
        };
        { // nobody there: gone after the wait
            QProcess server;
            QVERIFY(start(server));
            QVERIFY(server.waitForFinished(8000));
            QCOMPARE(server.exitCode(), 0);
        }
        QProcess running;
        running.start(app, {u"-n"_s, u"6"_s, u"127.0.0.1"_s}); // about 5 s
        QVERIFY(running.waitForStarted());
        QProcess server;
        QVERIFY(start(server));
        QVERIFY(!server.waitForFinished(3000)); // it runs: the service stays
        QVERIFY(running.waitForFinished(10000));
        QVERIFY(server.waitForFinished(8000)); // gone: so is the service
        QCOMPARE(server.exitCode(), 0);
    }

    void workerCannotBeStartedWithoutUiAccess()
    {
        QProcess child;
        child.start(QString::fromUtf8(WINSHUN_SERVICE_EXE),
            {QStringLiteral("--listen-keys"), QString::number(::GetCurrentProcessId()), QStringLiteral("1")});
        QVERIFY(child.waitForFinished());
        QCOMPARE(child.exitCode(), int(ERROR_ACCESS_DENIED));
    }

    // GitHub #243: only F1-F24 and PrintScreen, at most 32, each as the
    // service checked it; the UIAccess check comes after.
    void workerRelaysPlainKeysOnly()
    {
        const auto run = [](const QString& keys) {
            QProcess child;
            child.start(QString::fromUtf8(WINSHUN_SERVICE_EXE),
                {QStringLiteral("--listen-keys"), QString::number(::GetCurrentProcessId()), QStringLiteral("1"), keys});
            child.waitForFinished();
            return child.exitCode();
        };
        QCOMPARE(run(QStringLiteral("112,44,135")), int(ERROR_ACCESS_DENIED)); // F1, PrintScreen, F24: no UIAccess here
        QCOMPARE(run(QStringLiteral("65")), int(ERROR_INVALID_PARAMETER)); // A types
        QCOMPARE(run(QStringLiteral("13")), int(ERROR_INVALID_PARAMETER)); // Enter
        QCOMPARE(run(QStringLiteral("112,x")), int(ERROR_INVALID_PARAMETER));
        QStringList many;
        for (int i = 0; i < 33; ++i)
            many << QString::number(VK_F1 + i % 24);
        QCOMPARE(run(many.join(u',')), int(ERROR_INVALID_PARAMETER));
        static_assert(keyproto::relayable(VK_F1) && keyproto::relayable(VK_F24) && keyproto::relayable(VK_SNAPSHOT));
        static_assert(!keyproto::relayable('A') && !keyproto::relayable(VK_RETURN) && !keyproto::relayable(VK_ESCAPE)
            && !keyproto::relayable(VK_SPACE) && !keyproto::relayable(VK_OEM_3));
    }

    // The drop pie's key on a file held still (no drag yet) is the pie's only
    // where the press was on a list of files: File Explorer's and the file
    // dialogs', the desktop's, folder trees, Total Commander's panels, and
    // Directory Opus's file displays, the one for 详细信息 and the one for
    // 图标 and 缩略图 (left out, the key was typed into Opus and no pie
    // came). Not what merely sits near a list.
    void fileListsByClass()
    {
        for (const wchar_t* name : {L"DirectUIHWND", L"SysListView32", L"SysTreeView32", L"LCLListBox", L"TMyListBox",
                 L"dopus.filedisplay", L"dopus.iconfiledisplay"})
            QVERIFY2(listsFilesClass(name), qPrintable(QString::fromWCharArray(name)));
        for (const wchar_t* name : {L"", L"Edit", L"dopus.lister", L"dopus.filedisplaycontainer", L"dopus.button.display.popup",
                 L"TTOTAL_CMD", L"CabinetWClass", L"Chrome_WidgetWin_1"})
            QVERIFY2(!listsFilesClass(name), qPrintable(QString::fromWCharArray(name)));
    }

    // The middle button while a file is held brings up the drop pie (GitHub
    // #723): taken, press and release both, since Windows ends a drag on it.
    // Not otherwise, nor Win顺's own click put back.
    void theMiddleButtonWhileAFileIsHeld()
    {
        MiddleTake middle;
        QVERIFY(!middle.take(WM_MBUTTONDOWN, true, false)); // nothing held: the program's
        middle.wanted = true;
        QVERIFY(!middle.take(WM_MBUTTONDOWN, false, false)); // no left button: no file held
        QVERIFY(!middle.take(WM_MBUTTONDOWN, true, true)); // Win顺's own
        QVERIFY(!middle.take(WM_MOUSEMOVE, true, false));
        QVERIFY(middle.take(WM_MBUTTONDOWN, true, false));
        middle.wanted = false; // the left button let go first
        QVERIFY(middle.taken);
        QVERIFY(middle.take(WM_MBUTTONUP, false, false)); // its release too
        QVERIFY(!middle.taken);
        QVERIFY(!middle.take(WM_MBUTTONUP, false, false)); // a release of no press taken
    }

    // A key held down: Windows' MOD_NOREPEAT lets its repeats through again
    // once any hotkey is registered or unregistered, which the drop pie does
    // with Tab each time it comes and goes. It went on and off for as long as
    // its key was held. Real repeats of a function key nobody uses.
    void aHeldHotkeyIsOnePress()
    {
        const UINT vk = freePlainKey();
        if (!vk)
            QSKIP("Every function key F13-F24 is held by some program here.");
        const auto key = [vk](bool down) {
            INPUT input {};
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = static_cast<WORD>(vk);
            input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
            ::SendInput(1, &input, sizeof input);
        };
        HotkeyWindow window;
        HotkeyPresses presses;
        int pressed = 0;
        constexpr UINT kMods = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;
        window.pressed = [&] {
            if (presses.press(window.lastVk, static_cast<std::uint32_t>(::GetMessageTime())))
                ++pressed;
            // As the pie: another hotkey comes with it, and goes.
            if (!::UnregisterHotKey(window.hwnd, 2))
                ::RegisterHotKey(window.hwnd, 2, kMods, vk);
        };
        QVERIFY(::RegisterHotKey(window.hwnd, 1, MOD_NOREPEAT, vk));
        const auto cleanup = qScopeGuard([&] {
            key(false);
            ::UnregisterHotKey(window.hwnd, 1);
            ::UnregisterHotKey(window.hwnd, 2);
        });
        for (int round = 1; round <= 2; ++round) {
            window.count = 0;
            key(true);
            QTest::qWait(300); // the keyboard delay
            for (int i = 0; i < 8; ++i) {
                key(true);
                QTest::qWait(33);
            }
            if (window.count < 2)
                QSKIP("No key reaches this desktop, or this Windows keeps MOD_NOREPEAT to its word.");
            QCOMPARE(pressed, round); // let go and pressed again: another
            key(false);
            QTest::qWait(60);
        }
    }

    void whichHotkeysAreRepeats()
    {
        static std::atomic<bool> down;
        const auto keyState = [](int) -> SHORT { return down ? SHORT(-32768) : SHORT(0); };
        down = true;
        HotkeyPresses presses(keyState);
        const auto start = static_cast<std::uint32_t>(::GetTickCount()) - 1200; // told of late: its thread was busy
        QVERIFY(presses.press('A', start));
        QVERIFY(presses.press('A', start + 100)); // sooner than any repeat: a quick second press, its release not seen yet
        QVERIFY(!presses.press('A', start + 600));
        QVERIFY(!presses.press('A', start + 633));
        QVERIFY(presses.press('B', start + 640)); // another key
        QVERIFY(!presses.press('B', start + 1100));
        // Let go: a repeat made before that and told of only now is one still,
        // a press made after it is not.
        down = false;
        QThread::msleep(100);
        QVERIFY(!presses.press('B', start + 1133));
        QVERIFY(presses.press('B', static_cast<std::uint32_t>(::GetTickCount())));
        // Down for good, its release lost: not dead.
        down = true;
        const auto stuck = static_cast<std::uint32_t>(::GetTickCount());
        QVERIFY(presses.press('C', stuck));
        QVERIFY(!presses.press('C', stuck + 1000));
        QVERIFY(presses.press('C', stuck + 2600));
    }
    // Registered through plainkeys: a plain function key is relayed, one with
    // a modifier is not (Windows gives it over administrators' windows too);
    // deliver() posts the WM_HOTKEY Windows would have, to its holder.
    void plainKeysRegistry()
    {
        const UINT vk = freePlainKey();
        if (!vk)
            QSKIP("Every function key F13-F24 is held by some program here.");
        HotkeyWindow window;
        int changes = 0;
        plainkeys::setChanged([&] { ++changes; });
        auto cleanup = qScopeGuard([] { plainkeys::setChanged(nullptr); });
        QVERIFY(plainkeys::registerHotkey(window.hwnd, 7, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, vk));
        QCOMPARE(changes, 0);
        QVERIFY(plainkeys::relayed().empty());
        QVERIFY(plainkeys::registerHotkey(window.hwnd, 9, MOD_NOREPEAT, vk));
        QCOMPARE(changes, 1);
        QCOMPARE(plainkeys::relayed(), std::vector<std::uint32_t> {vk});
        QVERIFY(!plainkeys::registerHotkey(window.hwnd, 10, MOD_NOREPEAT, vk)); // Windows: one holder
        QCOMPARE(::GetLastError(), DWORD(ERROR_HOTKEY_ALREADY_REGISTERED));
        QCOMPARE(changes, 1);
        QVERIFY(plainkeys::deliver(vk));
        QTRY_COMPARE(window.count, 1);
        QCOMPARE(window.lastId, 9);
        QCOMPARE(window.lastVk, vk);
        QVERIFY(!plainkeys::deliver(vk == VK_F24 ? VK_F23 : VK_F24));
        plainkeys::unregisterHotkey(window.hwnd, 9);
        QCOMPARE(changes, 2);
        QVERIFY(plainkeys::relayed().empty());
        QVERIFY(!plainkeys::deliver(vk));
        plainkeys::unregisterHotkey(window.hwnd, 7);
        QCOMPARE(changes, 2);
        QVERIFY(freePlainKey() != 0); // let go of
    }

    // After a sleep a registration may be gone (GitHub #736: Alt+Space did
    // nothing, the tray icon still worked). recheck() tells one still there
    // from one that went, puts it back when the keys are free, and says so
    // when another program holds them by then.
    void hotkeyRecheck()
    {
        using hotkeycheck::State;
        const UINT vk = freePlainKey();
        if (!vk)
            QSKIP("Every function key F13-F24 is held by some program here.");
        constexpr UINT modifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;
        HotkeyWindow window;
        HotkeyWindow another; // the other program
        QVERIFY(::RegisterHotKey(window.hwnd, 7, modifiers, vk));
        const auto heldByWindow = [&] {
            const bool free = ::RegisterHotKey(another.hwnd, 1, modifiers, vk);
            if (free)
                ::UnregisterHotKey(another.hwnd, 1);
            return !free && ::GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
        };

        // Still there: told so, and not let go by the check.
        DWORD error = 0;
        QCOMPARE(hotkeycheck::recheck(window.hwnd, 7, modifiers, vk, &error), State::Held);
        QCOMPARE(error, DWORD(0));
        QVERIFY(heldByWindow());

        // Let go by the system, the keys free: back, and held again.
        QVERIFY(::UnregisterHotKey(window.hwnd, 7));
        QVERIFY(!heldByWindow());
        QCOMPARE(hotkeycheck::recheck(window.hwnd, 7, modifiers, vk, &error), State::Restored);
        QVERIFY(heldByWindow());

        // Let go, and another program holds the keys by now: told so, theirs untouched.
        QVERIFY(::UnregisterHotKey(window.hwnd, 7));
        QVERIFY(::RegisterHotKey(another.hwnd, 1, modifiers, vk));
        QCOMPARE(hotkeycheck::recheck(window.hwnd, 7, modifiers, vk, &error), State::Taken);
        QCOMPARE(error, DWORD(ERROR_HOTKEY_ALREADY_REGISTERED));
        QVERIFY(::UnregisterHotKey(another.hwnd, 1)); // still theirs: it was not given up
        QVERIFY(!::UnregisterHotKey(window.hwnd, 7)); // and nothing of ours was left behind
        QVERIFY(freePlainKey() != 0);
    }

    // The UIAccess listener's word of a plain hotkey: from the listener this
    // process has now only, with the key and whether a program sent it.
    void plainHotkeyFromTheListener()
    {
        std::vector<std::pair<std::uint32_t, bool>> told; // the listener's thread adds while the test waits in SendMessage
        KeyListener listener({.plainHotkey = [&](std::uint32_t vk, bool sent) { told.emplace_back(vk, sent); }});
        QVERIFY(listener.isActive());
        constexpr DWORD pid = 12345, other = 54321;
        ::SendMessageW(listener.window(), keyproto::kHotkey, keyproto::hotkeyWord(pid, VK_F1, false), ::GetTickCount());
        QVERIFY(told.empty()); // no listener yet
        ready(listener, pid);
        ::SendMessageW(listener.window(), keyproto::kHotkey, keyproto::hotkeyWord(other, VK_F1, false), ::GetTickCount());
        QVERIFY(told.empty());
        ::SendMessageW(listener.window(), keyproto::kHotkey, keyproto::hotkeyWord(pid, VK_SNAPSHOT, true), ::GetTickCount());
        QCOMPARE(told.size(), std::size_t {1});
        QCOMPARE(told[0].first, std::uint32_t(VK_SNAPSHOT));
        QVERIFY(told[0].second);
        // No double tap wanted: the listener is there for the hotkeys alone.
        ::SendMessageW(listener.window(), keyproto::kTap, keyproto::tapWord(pid, VK_LCONTROL, false), ::GetTickCount());
        QCOMPARE(told.size(), std::size_t {1});
    }

    // The number keys' hook sets the keyboard's Raw Input aside while it
    // lives; drained with no digit down, it goes at once and gives it back
    // before it is destroyed (App then drops it).
    void numberKeyHookDrainsAtOnce()
    {
        KeyListener listener({.doubleCtrl = [](const KeyListener::Tap&) {}});
        QVERIFY(listener.isActive());
        QTRY_VERIFY(keyboardRawInput().registration.has_value());
        std::atomic<int> keys {0};
        std::atomic<int> drained {0};
        numberkeys::Hook hook(numberkeys::Modifier::Alt, 1u << 5, [&](const auto&) { ++keys; }, [&] { ++drained; });
        QVERIFY(hook.isActive());
        QVERIFY(!keyboardRawInput().registration.has_value());
        hook.drain();
        QTRY_COMPARE_WITH_TIMEOUT(drained.load(), 1, 2000);
        QVERIFY(keyboardRawInput().registration.has_value());
        QCOMPARE(keys.load(), 0);
    }

};

QTEST_GUILESS_MAIN(KeyListenerTest)
#include "tst_keylistener.moc"
