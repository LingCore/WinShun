#include "platform/Foreground.h"
#include "platform/HoldWatch.h"
#include "platform/KeyListener.h"
#include "platform/KeyRouter.h"
#include "platform/QtKeys.h"
#include "platform/TypeToSearch.h"
#include "Diagnostics.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <imm.h>
#include <miniz.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>

using namespace ws;
using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace {

constexpr ULONG_PTR kTestInput = 0x57535445;
std::array<std::atomic<int>, 256> modifierUps {};

LRESULT CALLBACK modifierWitness(int code, WPARAM message, LPARAM data)
{
    if (code == HC_ACTION && (message == WM_KEYUP || message == WM_SYSKEYUP)) {
        const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        if (event.dwExtraInfo == kTestInput && event.vkCode < modifierUps.size())
            ++modifierUps[event.vkCode];
    }
    return ::CallNextHookEx(nullptr, code, message, data);
}

LRESULT CALLBACK receiverProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_KEYDOWN || message == WM_KEYUP) {
        std::printf("%s:%u\n", message == WM_KEYDOWN ? "down" : "up", static_cast<unsigned>(wParam));
        std::fflush(stdout);
    } else if (message == WM_ACTIVATEAPP && !wParam) {
        std::puts("deactivated");
        std::fflush(stdout);
    } else if (message == WM_DESTROY) {
        ::PostQuitMessage(0);
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

// `inDesktop`: the window that takes the keys is put into another as a
// desktop organiser puts its own into the desktop, given a parent and left
// without WS_CHILD. The one around it has the desktop's class name.
int receiver(bool shellCompanion = false, bool inDesktop = false)
{
    const HINSTANCE instance = ::GetModuleHandleW(nullptr);
    WNDCLASSW type {};
    type.lpfnWndProc = receiverProc;
    type.hInstance = instance;
    type.lpszClassName = L"WinShun.KeyRouterTest";
    if (!::RegisterClassW(&type))
        return 1;
    const HWND window = ::CreateWindowW(type.lpszClassName, L"WinShun keyboard routing test (temporary)",
        inDesktop ? WS_POPUP | WS_BORDER : WS_OVERLAPPEDWINDOW, 100, 100, 520, 220, nullptr, nullptr, instance, nullptr);
    if (!window)
        return 2;
    if (inDesktop) {
        WNDCLASSW desktop {};
        desktop.lpfnWndProc = ::DefWindowProcW;
        desktop.hInstance = instance;
        desktop.lpszClassName = L"WorkerW";
        if (!::RegisterClassW(&desktop))
            return 3;
        const HWND around = ::CreateWindowExW(WS_EX_TOOLWINDOW, desktop.lpszClassName, L"", WS_POPUP, 100, 100, 640, 320,
            nullptr, nullptr, instance, nullptr);
        if (!around || !::SetParent(window, around))
            return 4;
        ::ShowWindow(around, SW_SHOWNORMAL);
    }
    int shellLeft = 0, shellHeight = 0;
    if (shellCompanion) {
        shellLeft = ::GetSystemMetrics(SM_CXSCREEN) / 2 - 260;
        shellHeight = ::GetSystemMetrics(SM_CYSCREEN) - 100;
        ::SetWindowPos(window, nullptr, shellLeft, 50, 520, shellHeight, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    ::ImmAssociateContextEx(window, nullptr, 0); // the fixture records raw letters, independent of the user's IME mode
    ::ShowWindow(window, SW_SHOWNORMAL);
    // Launched by a background test runner, the receiver may be refused
    // the foreground even though ShowWindow succeeded (#878).
    foreground::give(window);
    std::printf("window:%llu\n", static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(window)));
    if (shellCompanion) {
        const HWND companion = ::CreateWindowExW(WS_EX_TOOLWINDOW, type.lpszClassName, L"WinShun shell companion test",
            WS_POPUP | WS_BORDER, shellLeft - 280, 50, 280, shellHeight, window, nullptr, instance, nullptr);
        ::ShowWindow(companion, SW_SHOWNOACTIVATE);
        std::printf("companion:%llu\n", static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(companion)));
    }
    std::fflush(stdout);
    MSG message;
    while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
    return 0;
}

// Separate-process WH_KEYBOARD_LL witness standing in for AutoHotkey (#770):
// prints "ready" once hooked, then "up:<vk>" on each synthetic kTestInput key up.
int hookWitness()
{
    const HHOOK hook = ::SetWindowsHookExW(
        WH_KEYBOARD_LL,
        [](int code, WPARAM message, LPARAM data) -> LRESULT {
            if (code == HC_ACTION && (message == WM_KEYUP || message == WM_SYSKEYUP)) {
                const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
                if (event.dwExtraInfo == kTestInput) {
                    std::printf("up:%u\n", static_cast<unsigned>(event.vkCode));
                    std::fflush(stdout);
                }
            }
            return ::CallNextHookEx(nullptr, code, message, data);
        },
        ::GetModuleHandleW(nullptr), 0);
    if (!hook)
        return 1;
    std::puts("ready");
    std::fflush(stdout);
    MSG message;
    while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
    ::UnhookWindowsHookEx(hook);
    return 0;
}

struct PassiveWindow {
    HWND hwnd = ::CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"Passive clipboard test",
        WS_POPUP, 120, 340, 350, 80, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    ~PassiveWindow() { if (hwnd) ::DestroyWindow(hwnd); }
};

// The temporary window of another process that the keys are typed into: its
// own, in front, saying what reached it.
struct Receiver {
    QProcess process;
    HWND window = nullptr;
    QByteArray output;

    bool start(const QString& kind = u"--key-receiver"_s)
    {
        process.setProcessChannelMode(QProcess::MergedChannels);
        process.start(QCoreApplication::applicationFilePath(), {kind});
        if (!process.waitForStarted(5000))
            return false;
        if (!QTest::qWaitFor([&] { return read().contains("window:"); }, 5000))
            return false;
        const QByteArray handle = output.mid(output.indexOf("window:") + 7).split('\n').front().trimmed();
        window = reinterpret_cast<HWND>(handle.toULongLong());
        return window && ::IsWindow(window) && QTest::qWaitFor([&] { return ::GetForegroundWindow() == window; }, 3000);
    }
    const QByteArray& read()
    {
        output += process.readAll();
        return output;
    }
    ~Receiver()
    {
        if (window)
            ::PostMessageW(window, WM_CLOSE, 0, 0);
        if (process.state() != QProcess::NotRunning && !process.waitForFinished(3000))
            process.kill();
    }
};

bool send(HWND target, WORD vk, bool up)
{
    // Never inject into a user window, or while a physical modifier is held.
    if (::GetForegroundWindow() != target)
        return false;
    for (const int modifier : {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN}) {
        if (::GetAsyncKeyState(modifier) & 0x8000)
            return false;
    }
    INPUT input {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.wScan = static_cast<WORD>(::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    if (vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT)
        input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    return ::SendInput(1, &input, sizeof input) == 1;
}

} // namespace

class KeyRouterTest : public QObject {
    Q_OBJECT

private slots:
    void groupSearchChordPolicy()
    {
        KeyRouter::Key key {.key = Qt::Key_G, .modifiers = Qt::ControlModifier, .vk = 'G'};
        QVERIFY(KeyRouter::wantsKey(key));
        QVERIFY(!KeyRouter::wantsKey(key, Qt::AltModifier, KeyRouter::Policy::Menu));
        key.modifiers |= Qt::ShiftModifier;
        QVERIFY(!KeyRouter::wantsKey(key));
        key.modifiers = Qt::ControlModifier;
        key.key = Qt::Key_W;
        key.vk = 'W';
        QVERIFY(!KeyRouter::wantsKey(key)); // unrelated app shortcuts still pass through
        // The clipboard menu's keys, pressed without the menu (GitHub #379): theirs while it is open.
        for (const auto& [qtKey, vk] : {std::pair {Qt::Key_E, UINT('E')}, std::pair {Qt::Key_S, UINT('S')}, std::pair {Qt::Key_T, UINT('T')}}) {
            key = {.key = qtKey, .modifiers = Qt::ControlModifier, .vk = vk};
            QVERIFY(KeyRouter::wantsKey(key));
            key.modifiers |= Qt::ShiftModifier;
            QVERIFY(!KeyRouter::wantsKey(key));
        }
        key = {.key = Qt::Key_F3, .modifiers = Qt::NoModifier, .vk = VK_F3};
        QVERIFY(KeyRouter::wantsKey(key));
        QVERIFY(!KeyRouter::wantsKey(key, Qt::AltModifier, KeyRouter::Policy::Menu));
        key.modifiers = Qt::ShiftModifier;
        QVERIFY(!KeyRouter::wantsKey(key));
        key = {.key = Qt::Key_F5, .modifiers = Qt::NoModifier, .vk = VK_F5};
        QVERIFY(!KeyRouter::wantsKey(key)); // the program's (refresh)

        // The folder menu: Enter, with Ctrl+Shift as administrator; Ctrl+Enter is the program's.
        key = {.key = Qt::Key_Return, .modifiers = Qt::NoModifier, .vk = VK_RETURN};
        QVERIFY(KeyRouter::wantsKey(key, Qt::NoModifier, KeyRouter::Policy::Menu));
        key.modifiers = Qt::ControlModifier | Qt::ShiftModifier;
        QVERIFY(KeyRouter::wantsKey(key, Qt::NoModifier, KeyRouter::Policy::Menu));
        key.modifiers = Qt::ControlModifier;
        QVERIFY(!KeyRouter::wantsKey(key, Qt::NoModifier, KeyRouter::Policy::Menu));

        // Ctrl++ / Ctrl+= / Ctrl+- / Ctrl+0 (main and numpad) route for UI & picture zoom.
        for (const UINT vk : {UINT(VK_OEM_PLUS), UINT(VK_ADD), UINT(VK_OEM_MINUS), UINT(VK_SUBTRACT), UINT('0'), UINT(VK_NUMPAD0)}) {
            key = {.key = Qt::Key_Equal, .modifiers = Qt::ControlModifier, .vk = vk};
            QVERIFY2(KeyRouter::wantsKey(key), qPrintable(QString::number(vk, 16)));
            QVERIFY(!KeyRouter::wantsKey(key, Qt::AltModifier, KeyRouter::Policy::Menu));
            // AltGr / Ctrl+Alt without printable text stays free for other programs.
            key.modifiers = Qt::ControlModifier | Qt::AltModifier;
            QVERIFY(!KeyRouter::wantsKey(key));
            // Shift is only allowed with VK_OEM_PLUS (Ctrl+Shift+= -> Ctrl++).
            key.modifiers = Qt::ControlModifier | Qt::ShiftModifier;
            QCOMPARE(KeyRouter::wantsKey(key), vk == UINT(VK_OEM_PLUS));
        }
    }

    // GitHub #539: the clipboard's hotkey held (Ctrl+`), a digit with its
    // modifiers went to the program in front (a browser's Ctrl+3: its third
    // tab) unless the number keys were Ctrl's. Held, it is the window's.
    void heldHotkeyDigits()
    {
        const auto wants = [](UINT vk, Qt::KeyboardModifiers mods, Qt::KeyboardModifier numberKeys, Qt::KeyboardModifiers hold) {
            const KeyRouter::Key key {.key = int(Qt::Key_0 + (vk - '0')), .modifiers = mods, .vk = vk};
            return KeyRouter::wantsKey(key, numberKeys, KeyRouter::Policy::Clipboard, nullptr, hold);
        };
        for (const Qt::KeyboardModifier numberKeys : {Qt::AltModifier, Qt::NoModifier, Qt::ControlModifier}) {
            QVERIFY(wants('3', Qt::ControlModifier, numberKeys, Qt::ControlModifier));
            QVERIFY(wants('9', Qt::ControlModifier | Qt::ShiftModifier, numberKeys, Qt::ControlModifier));
            QVERIFY(wants('1', Qt::ControlModifier | Qt::ShiftModifier, numberKeys, Qt::ControlModifier | Qt::ShiftModifier));
        }
        // Not held: the program's, as before.
        QVERIFY(!wants('3', Qt::ControlModifier, Qt::AltModifier, Qt::NoModifier));
        QVERIFY(!wants('3', Qt::ControlModifier, Qt::NoModifier, Qt::NoModifier));
        // Other modifiers than the hotkey's, part of them, Win's digits: not the hold's.
        QVERIFY(!wants('3', Qt::ControlModifier, Qt::NoModifier, Qt::ControlModifier | Qt::ShiftModifier));
        QVERIFY(!wants('3', Qt::ControlModifier, Qt::NoModifier, Qt::AltModifier));
        QVERIFY(!wants('3', Qt::ControlModifier | Qt::MetaModifier, Qt::NoModifier, Qt::ControlModifier | Qt::MetaModifier));
        // The number keys' own chord stays what it was while another hotkey is held.
        QVERIFY(wants('3', Qt::AltModifier, Qt::AltModifier, Qt::ControlModifier));
        QVERIFY(!wants('0', Qt::AltModifier, Qt::AltModifier, Qt::AltModifier)); // 1–9 only
    }

    // Customizable clipboard shortcuts (#530): custom chords route while the
    // panel is unfocused, and cleared/replaced defaults pass through to the app behind.
    void customClipboardChords()
    {
        const std::vector<KeyRouter::Chord> custom {
            {UINT('Q'), Qt::AltModifier},
            {UINT('C'), Qt::ControlModifier | Qt::ShiftModifier},
            {UINT('P'), Qt::ControlModifier | Qt::AltModifier},
            {UINT(VK_OEM_2), Qt::ControlModifier},
            {UINT(VK_F2), Qt::NoModifier},
            {UINT(VK_F3), Qt::ShiftModifier},
        };
        const auto wants = [&](int qtKey, Qt::KeyboardModifiers mods, UINT vk) {
            const KeyRouter::Key k {.key = qtKey, .modifiers = mods, .vk = vk};
            return KeyRouter::wantsKey(k, Qt::AltModifier, KeyRouter::Policy::Clipboard, &custom);
        };

        // Custom bindings are intercepted.
        QVERIFY(wants(Qt::Key_Q, Qt::AltModifier, 'Q'));
        QVERIFY(wants(Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier, 'C'));
        QVERIFY(wants(Qt::Key_P, Qt::ControlModifier | Qt::AltModifier, 'P'));
        QVERIFY(wants(Qt::Key_Slash, Qt::ControlModifier, VK_OEM_2));
        QVERIFY(wants(Qt::Key_F2, Qt::NoModifier, VK_F2));
        QVERIFY(wants(Qt::Key_F3, Qt::ShiftModifier, VK_F3));

        // Win + custom chord must never be intercepted.
        QVERIFY(!wants(Qt::Key_Q, Qt::AltModifier | Qt::MetaModifier, 'Q'));
        QVERIFY(!wants(Qt::Key_F2, Qt::MetaModifier, VK_F2));

        // Defaults no longer in customChords pass through to the foreground app.
        QVERIFY(!wants(Qt::Key_F3, Qt::NoModifier, VK_F3));
        QVERIFY(!wants(Qt::Key_T, Qt::ControlModifier, 'T'));
        QVERIFY(!wants(Qt::Key_P, Qt::AltModifier, 'P'));
        QVERIFY(!wants(Qt::Key_G, Qt::ControlModifier, 'G'));
        QVERIFY(!wants(Qt::Key_P, Qt::ControlModifier, 'P'));
        QVERIFY(!wants(Qt::Key_E, Qt::ControlModifier, 'E'));
        QVERIFY(!wants(Qt::Key_S, Qt::ControlModifier, 'S'));

        // Fixed clipboard keys still route as before.
        QVERIFY(wants(Qt::Key_C, Qt::ControlModifier, 'C'));
        QVERIFY(wants(Qt::Key_V, Qt::ControlModifier, 'V'));
        QVERIFY(wants(Qt::Key_A, Qt::ControlModifier, 'A'));
        QVERIFY(wants(Qt::Key_Z, Qt::ControlModifier, 'Z'));
        QVERIFY(wants(Qt::Key_F4, Qt::AltModifier, VK_F4));
        QVERIFY(wants(Qt::Key_F10, Qt::ShiftModifier, VK_F10));
        QVERIFY(wants(Qt::Key_1, Qt::AltModifier, '1'));
        QVERIFY(wants(Qt::Key_Down, Qt::NoModifier, VK_DOWN));
    }

    // The names of the keys routed, and of those TypeToSearch hands over to
    // the launcher (GitHub #203): Qt's, as its own key events have them.
    void qtKeyNames()
    {
        QCOMPARE(qtKeyOf('A', false, false), int(Qt::Key_A));
        QCOMPARE(qtKeyOf('7', false, true), int(Qt::Key_7));
        QCOMPARE(qtKeyOf(VK_NUMPAD3, false, false), int(Qt::Key_3));
        QCOMPARE(qtKeyOf(VK_TAB, false, false), int(Qt::Key_Tab));
        QCOMPARE(qtKeyOf(VK_TAB, false, true), int(Qt::Key_Backtab));
        QCOMPARE(qtKeyOf(VK_RETURN, false, false), int(Qt::Key_Return));
        QCOMPARE(qtKeyOf(VK_RETURN, true, false), int(Qt::Key_Enter)); // the number pad's
        QCOMPARE(qtKeyOf(VK_BACK, false, false), int(Qt::Key_Backspace));
        QCOMPARE(qtKeyOf(VK_ESCAPE, false, false), int(Qt::Key_Escape));
        QCOMPARE(qtKeyOf(VK_F12, false, false), int(Qt::Key_F12));
        QCOMPARE(qtKeyOf(VK_ADD, false, false), int(Qt::Key_Plus));
        QCOMPARE(qtKeyOf(VK_SUBTRACT, false, false), int(Qt::Key_Minus));
        QCOMPARE(qtKeyOf(VK_NUMPAD0, false, false), int(Qt::Key_0));
        QCOMPARE(qtKeyOf(VK_OEM_1, false, false), 0); // named after its character
        QCOMPARE(qtKeyOf(0xE7, false, false), 0); // VK_PACKET: a character, likewise
    }

    void refreshDoesNotActivateOrResumeDrainedRouting()
    {
        PassiveWindow passive;
        QVERIFY(passive.hwnd);
        const HWND foreground = ::GetForegroundWindow();
        std::atomic<int> keys {0};
        std::atomic<int> drained {0};
        KeyRouter router(nullptr, passive.hwnd, {.key = [&](const auto&) { ++keys; }, .drained = [&] { ++drained; }});
        QVERIFY(router.isActive());
        router.refresh();
        router.drain();
        router.refresh(); // a queued click cannot resume a retired session
        QTRY_COMPARE_WITH_TIMEOUT(drained.load(), 1, 2000);
        QCOMPARE(::GetForegroundWindow(), foreground);
        QVERIFY(!::IsWindowVisible(passive.hwnd));
        QCOMPARE(keys.load(), 0);
    }

    void drainFinishesBeforeCallbackAndIsIdempotent()
    {
        PassiveWindow passive;
        QVERIFY(passive.hwnd);
        std::atomic<int> drained {0};
        std::atomic<bool> finishedInCallback {false};
        std::unique_ptr<KeyRouter> router;
        router = std::make_unique<KeyRouter>(nullptr, passive.hwnd, KeyRouter::Callbacks {.drained = [&] {
            finishedInCallback = router->isFinished();
            ++drained;
        }});
        QVERIFY(router->isActive());
        QVERIFY(!router->isFinished());
        router->drain();
        router->drain(); // hideClipboard + stopKeyRouting call drain() twice
        QTRY_COMPARE_WITH_TIMEOUT(drained.load(), 1, 2000);
        QVERIFY(finishedInCallback.load());
        QVERIFY(router->isFinished());
        const auto start = std::chrono::steady_clock::now();
        router.reset();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start);
        QVERIFY2(elapsed.count() < 500, qPrintable(u"join after finished took %1 ms"_s.arg(elapsed.count())));
        QCOMPARE(drained.load(), 1);

        // Destroying without drain() exits cleanly and never invokes drained.
        std::atomic<int> undrained {0};
        {
            KeyRouter plain(nullptr, passive.hwnd, {.drained = [&] { ++undrained; }});
            QVERIFY(plain.isActive());
            QVERIFY(!plain.isFinished());
        }
        QCOMPARE(undrained.load(), 0);
    }

    // The clipboard hotkey's hold watch (GitHub #107), its keys not down:
    // the hook goes in and out on its own thread, nothing to watch, done at once.
    void holdWatchWithItsKeysUpIsInactive()
    {
        std::atomic<int> notes {0};
        std::atomic<int> drained {0};
        constexpr unsigned all = hotkeysteps::kCtrl | hotkeysteps::kAlt | hotkeysteps::kShift | hotkeysteps::kWin;
        HoldWatch watch(all, VK_F9, hotkeysteps::kCtrl, {.note = [&](auto, auto) { ++notes; }, .drained = [&] { ++drained; }});
        QVERIFY(!watch.isActive());
        QCOMPARE(QString::fromLatin1(watch.inactiveReason()), u"keys-up"_s);
        QCOMPARE(watch.setupError(), 0ul);
        watch.drain();
        QCOMPARE(drained.load(), 1);
        watch.drain(); // once
        QCOMPARE(drained.load(), 1);
        QCoreApplication::processEvents();
        QCOMPARE(notes.load(), 0);
    }

    void sessionSummarySurvivesDiagnosticExport()
    {
        PassiveWindow passive;
        QVERIFY(passive.hwnd);
        KeyRouter router(nullptr, passive.hwnd, {.key = [](const auto&) {}});
        QVERIFY(router.isActive());
        const QJsonObject status = router.diagnosticStatus();
        // Use the same journal and ZIP exporter as Settings. Session totals
        // must survive export, without a second diagnostics entry point.
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        diagnostics::initialize(profile.path());
        const auto disableLog = qScopeGuard([] { diagnostics::initialize({}); });
        diagnostics::record(u"clipboard-key-routing-stop"_s, {{u"session"_s, 1}, {u"router"_s, status}});
        const auto exported = diagnostics::exportArchive(*diagnostics::current(), profile.path(), {}, {});
        QVERIFY2(exported.error.isEmpty(), qPrintable(exported.error));
        QFile archive(exported.path);
        QVERIFY(archive.open(QIODevice::ReadOnly));
        const QByteArray packed = archive.readAll();
        mz_zip_archive zip {};
        QVERIFY(mz_zip_reader_init_mem(&zip, packed.constData(), static_cast<size_t>(packed.size()), 0));
        const auto closeZip = qScopeGuard([&] { mz_zip_reader_end(&zip); });
        size_t bytes = 0;
        void* journal = mz_zip_reader_extract_file_to_heap(&zip, "events.jsonl", &bytes, 0);
        QVERIFY(journal);
        const auto freeJournal = qScopeGuard([&] { mz_free(journal); });
        const QJsonObject record = QJsonDocument::fromJson(
            QByteArray(static_cast<const char*>(journal), static_cast<qsizetype>(bytes)).trimmed()).object();
        QCOMPARE(record.value(u"event"_s).toString(), u"clipboard-key-routing-stop"_s);
        QCOMPARE(record.value(u"details"_s).toObject().value(u"router"_s).toObject(), status);
    }

    // GitHub #770: with keyboard Raw Input active (KeyListener) and a watched
    // window still waiting behind Win顺, keeping TypeToSearch's WH_KEYBOARD_LL
    // installed while a window of our own process is in front makes Windows
    // skip our hook and every downstream WH_KEYBOARD_LL hook (AutoHotkey).
    void liveTypeToSearchDoesNotBlindDownstreamHookOverOwnWindow()
    {
        if (qEnvironmentVariableIntValue("WINSHUN_KEYROUTER_LIVE") != 1)
            QSKIP("set WINSHUN_KEYROUTER_LIVE=1 to run live foreground hook tests");
        // Separate-process downstream hook standing in for AutoHotkey, installed
        // BEFORE TypeToSearch hooks the foreign window.
        QProcess ahk;
        ahk.setProcessChannelMode(QProcess::MergedChannels);
        ahk.start(QCoreApplication::applicationFilePath(), {u"--hook-witness"_s});
        const auto stopAhk = qScopeGuard([&] {
            if (ahk.state() != QProcess::NotRunning) {
                ahk.kill();
                ahk.waitForFinished(3000);
            }
        });
        QVERIFY(ahk.waitForStarted(5000));
        QByteArray ahkOut;
        QVERIFY(QTest::qWaitFor([&] {
            ahkOut += ahk.readAll();
            return ahkOut.contains("ready");
        }, 5000));

        KeyListener listener({.doubleCtrl = [](const KeyListener::Tap&) {}});
        QVERIFY(listener.isActive());

        // Start a foreign window first so TypeToSearch hooks it (putting
        // TypeToSearch's WH_KEYBOARD_LL ahead of `ahk` in the hook chain),
        // then bring a window of our own process to the front while the foreign
        // window remains watched.
        Receiver foreign;
        QVERIFY(foreign.start());
        TypeToSearch typing(TypeToSearch::Surfaces {.desktop = true, .dialog = true}, TypeToSearch::Callbacks {});
        typing.setDialog(foreign.window);
        QTRY_VERIFY_WITH_TIMEOUT(typing.isHooked(), 2000);

        const HWND own = ::CreateWindowExW(0, L"STATIC", L"WinShun own foreground test",
            WS_OVERLAPPEDWINDOW, 160, 160, 420, 180, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(own);
        const auto destroyOwn = qScopeGuard([&] { ::DestroyWindow(own); });
        ::ShowWindow(own, SW_SHOWNORMAL);
        QVERIFY(foreground::give(own));
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), own, 2000);
        typing.checkFront();

        // While our own window is in front (and not holding keys), TypeToSearch
        // must drop WH_KEYBOARD_LL so downstream hooks (AutoHotkey) still see keys.
        QTRY_VERIFY_WITH_TIMEOUT(!typing.isHooked(), 2000);
        const auto sendF24 = [&](bool up) {
            if (::GetForegroundWindow() != own)
                return false;
            INPUT input {};
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = VK_F24;
            input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
            input.ki.dwExtraInfo = kTestInput;
            return ::SendInput(1, &input, sizeof input) == 1;
        };
        QVERIFY(sendF24(false));
        QVERIFY(sendF24(true));
        QVERIFY(QTest::qWaitFor([&] {
            ahkOut += ahk.readAll();
            return ahkOut.contains("up:135");
        }, 2000));

        // Hiding our own window brings the watched foreign window back forward:
        // TypeToSearch must notice and re-install its hook (#648 preserved).
        ::ShowWindow(own, SW_HIDE);
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), foreign.window, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(typing.isHooked(), 2000);
    }

    // GitHub #845: Space preview in a standard Windows Open dialog's file list
    // works even when DialogBar / dialogTyping are off, Esc closes only the
    // preview (not the dialog), and Space in the file name box stays normal.
    void liveSpacePreviewInFileDialog()
    {
        if (qEnvironmentVariableIntValue("WINSHUN_KEYROUTER_LIVE") != 1)
            QSKIP("set WINSHUN_KEYROUTER_LIVE=1 to run live foreground hook tests");
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        {
            QFile f(fixture.filePath(u"sample-doc.txt"_s));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("hello\n");
        }
        const QString title = QUuid::createUuid().toString();
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(),
            {u"--open-dialog-fixture"_s, QDir::toNativeSeparators(fixture.path()), title});
        QVERIFY(child.waitForStarted());
        HWND dialog = nullptr;
        const auto stop = qScopeGuard([&] {
            if (child.state() == QProcess::NotRunning)
                return;
            DWORD owner = 0;
            if (dialog && ::GetWindowThreadProcessId(dialog, &owner) && owner == DWORD(child.processId()))
                ::PostMessageW(dialog, WM_CLOSE, 0, 0);
            if (!child.waitForFinished(2000)) {
                child.kill();
                child.waitForFinished();
            }
        });
        QTRY_VERIFY_WITH_TIMEOUT((dialog = ::FindWindowW(L"#32770", reinterpret_cast<LPCWSTR>(title.utf16()))) != nullptr
                && ::IsWindowVisible(dialog) && folderview::isShellFileDialog(dialog),
            6000);
        HWND view = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((view = folderview::dialogFileView(dialog)) != nullptr, 3000);
        QVERIFY(foreground::give(dialog));
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), dialog, 2000);

        std::atomic<int> shows = 0;
        std::atomic<int> closes = 0;
        std::atomic<int> ignoredNotItems = 0;
        std::atomic<int> ignoredModifiers = 0;
        std::atomic<int> refreshed = 0;
        std::atomic<int> typedDialogs = 0;
        std::atomic<HWND> seenRoot = nullptr;
        std::atomic<HWND> seenTab = nullptr;
        TypeToSearch::Callbacks callbacks;
        callbacks.preview = [&](spacepreview::Act act, HWND root, HWND tab, unsigned) {
            if (act == spacepreview::Act::Show) {
                seenRoot = root;
                seenTab = tab;
                ++shows;
            } else if (act == spacepreview::Act::Close) {
                ++closes;
            }
        };
        callbacks.previewIgnored = [&](TypeToSearch::Callbacks::PreviewIgnored info) {
            if (std::string_view(info.why) == "focus-not-items" && std::string_view(info.surface) == "dialog")
                ++ignoredNotItems;
            if (std::string_view(info.why) == "modifiers" && std::string_view(info.surface) == "dialog")
                ++ignoredModifiers;
            if (std::string_view(info.why) == "hook-refreshed" && std::string_view(info.surface) == "dialog")
                ++refreshed;
        };
        callbacks.typedInDialog = [&](HWND, unsigned, TypeToSearch::RequestId) { ++typedDialogs; };

        // Only preview is enabled (dialogTyping is false, setDialog is never called).
        TypeToSearch typing(TypeToSearch::Surfaces {.preview = true}, std::move(callbacks));
        QTRY_VERIFY_WITH_TIMEOUT(typing.isHooked(), 2000);
        QVERIFY(typing.diagnosticStatus().dialogFront);

        // Move focus into the Shell file list.
        ::SendMessageTimeoutW(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(view), TRUE, SMTO_ABORTIFHUNG, 1000, nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(([dialog, view] {
            GUITHREADINFO info {sizeof info};
            return ::GetGUIThreadInfo(::GetWindowThreadProcessId(dialog, nullptr), &info) && info.hwndFocus == view;
        }()), 2000);

        const auto tapKey = [dialog](WORD vk) {
            QVERIFY(::GetForegroundWindow() == dialog);
            INPUT in[2] {};
            in[0].type = INPUT_KEYBOARD;
            in[0].ki.wVk = vk;
            in[0].ki.wScan = static_cast<WORD>(::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
            in[0].ki.dwExtraInfo = kTestInput;
            in[1] = in[0];
            in[1].ki.dwFlags = KEYEVENTF_KEYUP;
            ::SendInput(2, in, sizeof(INPUT));
        };

        // #875: a release the keyboard hook missed must still clear the Caps
        // Lock chord state, or every Space in the file list is ignored until
        // the hook is re-installed. Raw Input sees the release either way.
        std::atomic<int> capsReleases = 0;
        KeyListener::Callbacks listenerCallbacks;
        listenerCallbacks.capsLockReleased = [&typing, &capsReleases](DWORD time) {
            typing.capsLockReleased(time);
            ++capsReleases;
        };
        KeyListener listener(std::move(listenerCallbacks));
        QVERIFY(listener.isActive());
        bool capsToggled = false;
        const auto restoreCapsLock = qScopeGuard([&] {
            if (!capsToggled || ::GetForegroundWindow() != dialog)
                return;
            INPUT in[2] {};
            in[0].type = INPUT_KEYBOARD;
            in[0].ki.wVk = VK_CAPITAL;
            in[0].ki.wScan = static_cast<WORD>(::MapVirtualKeyW(VK_CAPITAL, MAPVK_VK_TO_VSC));
            in[0].ki.dwExtraInfo = kTestInput;
            in[1] = in[0];
            in[1].ki.dwFlags = KEYEVENTF_KEYUP;
            ::SendInput(2, in, sizeof(INPUT));
        });
        const auto sendCaps = [dialog](bool up, ULONG_PTR extra) {
            QVERIFY(::GetForegroundWindow() == dialog);
            INPUT in {};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = VK_CAPITAL;
            in.ki.wScan = static_cast<WORD>(::MapVirtualKeyW(VK_CAPITAL, MAPVK_VK_TO_VSC));
            in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
            in.ki.dwExtraInfo = extra;
            QVERIFY(::SendInput(1, &in, sizeof(INPUT)) == 1);
        };
        // Down reaches the hook; the up is marked ours, so the hook skips it
        // just as when Windows drops it. KeyListener's Raw Input still sees it.
        sendCaps(false, kTestInput);
        capsToggled = true;
        sendCaps(true, kOwnInput);
        QTRY_COMPARE_WITH_TIMEOUT(capsReleases.load(), 1, 2000);
        QTest::qWait(150);
        tapKey(VK_SPACE);
        QTRY_COMPARE_WITH_TIMEOUT(shows.load(), 1, 2000);
        QCOMPARE(ignoredModifiers.load(), 0);
        // Put Caps Lock's state back (it toggles on the press, not the release).
        sendCaps(false, kTestInput);
        sendCaps(true, kTestInput);
        capsToggled = false;
        // The Space above opened the preview; close it so the existing checks
        // below start from a clean state.
        typing.setPreview(true, false, false);
        tapKey(VK_ESCAPE);
        QTRY_COMPARE_WITH_TIMEOUT(closes.load(), 1, 2000);
        typing.setPreview(false, false, false);
        QTest::qWait(150);
        QVERIFY(::IsWindow(dialog) && ::IsWindowVisible(dialog));
        QCOMPARE(shows.load(), 1);
        shows = 0;
        closes = 0;

        // #875: simulate Raw Input reporting a press the hook never saw.
        // A stale report is ignored. A fresh one re-arms, never replays.
        typing.checkSpace(dialog, ::GetTickCount() - 2000);
        typing.checkSpace(dialog, ::GetTickCount());
        QTRY_COMPARE_WITH_TIMEOUT(refreshed.load(), 1, 2000);
        QVERIFY(typing.isHooked());
        QCOMPARE(shows.load(), 0);

        // 1. Space in the file list triggers Show with root=dialog, tab=view.
        tapKey(VK_SPACE);
        QTRY_COMPARE_WITH_TIMEOUT(shows.load(), 1, 2000);
        QCOMPARE(seenRoot.load(), dialog);
        QCOMPARE(seenTab.load(), view);

        // 2. Esc while preview is up triggers Close and is swallowed (dialog stays open!).
        typing.setPreview(true, false, false);
        tapKey(VK_ESCAPE);
        QTRY_COMPARE_WITH_TIMEOUT(closes.load(), 1, 2000);
        typing.setPreview(false, false, false);
        QTest::qWait(150);
        QVERIFY(::IsWindow(dialog) && ::IsWindowVisible(dialog));

        // 3. Focus the File name box: Space must type into it, never open preview.
        const HWND comboEx = ::GetDlgItem(dialog, 0x47C);
        const HWND combo = comboEx ? ::FindWindowExW(comboEx, nullptr, L"ComboBox", nullptr) : nullptr;
        const HWND edit = combo ? ::FindWindowExW(combo, nullptr, L"Edit", nullptr) : nullptr;
        QVERIFY(edit != nullptr);
        QVERIFY(foreground::give(dialog));
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), dialog, 2000);
        ::SendMessageTimeoutW(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(edit), TRUE, SMTO_ABORTIFHUNG, 1000, nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(([dialog, edit] {
            GUITHREADINFO info {sizeof info};
            return ::GetGUIThreadInfo(::GetWindowThreadProcessId(dialog, nullptr), &info) && info.hwndFocus == edit;
        }()), 2000);
        ::SendMessageTimeoutW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"a"), SMTO_ABORTIFHUNG, 1000, nullptr);
        ::SendMessageTimeoutW(edit, EM_SETSEL, 1, 1, SMTO_ABORTIFHUNG, 1000, nullptr);
        tapKey(VK_SPACE);
        typing.checkSpace(dialog, ::GetTickCount()); // already seen, deliberately passed
        QTRY_VERIFY_WITH_TIMEOUT(([edit] {
            wchar_t buf[64] {};
            DWORD_PTR n = 0;
            return ::SendMessageTimeoutW(edit, WM_GETTEXT, 64, reinterpret_cast<LPARAM>(buf), SMTO_ABORTIFHUNG, 500, &n)
                && std::wstring_view(buf).find(L' ') != std::wstring_view::npos;
        }()), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(ignoredNotItems.load(), 1, 2000);
        QCOMPARE(shows.load(), 1);
        QCOMPARE(refreshed.load(), 1);

        // 4. Typing a letter in the file list with dialogTyping=false must not fire typedInDialog.
        ::SendMessageTimeoutW(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(view), TRUE, SMTO_ABORTIFHUNG, 1000, nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(([dialog, view] {
            GUITHREADINFO info {sizeof info};
            return ::GetGUIThreadInfo(::GetWindowThreadProcessId(dialog, nullptr), &info) && info.hwndFocus == view;
        }()), 2000);
        tapKey('S');
        QTest::qWait(150);
        QCOMPARE(typedDialogs.load(), 0);
    }

};

int main(int argc, char** argv)
{
    if (argc > 1 && qstrcmp(argv[1], "--key-receiver") == 0)
        return receiver();
    if (argc > 1 && qstrcmp(argv[1], "--shell-receiver") == 0)
        return receiver(true);
    if (argc > 1 && qstrcmp(argv[1], "--desktop-receiver") == 0)
        return receiver(false, true);
    if (argc > 1 && qstrcmp(argv[1], "--hook-witness") == 0)
        return hookWitness();
    QCoreApplication app(argc, argv);
    if (argc == 4 && qstrcmp(argv[1], "--open-dialog-fixture") == 0) {
        const QStringList args = app.arguments();
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(com))
            return 1;
        const auto uninit = qScopeGuard([] { ::CoUninitialize(); });
        Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
        Microsoft::WRL::ComPtr<IShellItem> folder;
        if (FAILED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))
            || FAILED(::SHCreateItemFromParsingName(reinterpret_cast<LPCWSTR>(args[2].utf16()),
                nullptr, IID_PPV_ARGS(&folder))))
            return 2;
        GUID client {};
        ::CoCreateGuid(&client);
        dialog->SetClientGuid(client);
        const auto clear = qScopeGuard([&] { dialog->ClearClientData(); });
        FILEOPENDIALOGOPTIONS opts {};
        dialog->GetOptions(&opts);
        dialog->SetOptions(opts | FOS_DONTADDTORECENT | FOS_NOCHANGEDIR);
        dialog->SetTitle(reinterpret_cast<LPCWSTR>(args[3].utf16()));
        dialog->SetFolder(folder.Get());
        dialog->Show(nullptr);
        return 0;
    }
    KeyRouterTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_keyrouter.moc"
