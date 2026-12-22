#include "PastePlainProbe.h"

#include "App.h"
#include "ClipImage.h"
#include "ClipStore.h"
#include "Clipboard.h"
#include "DiagnosticLog.h"
#include "DialogBar.h"
#include "DropPie.h"
#include "Favorites.h"
#include "FolderMenu.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "Settings.h"
#include "platform/DialogJump.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/FolderViewHit.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QGuiApplication>
#include <QProcess>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScreen>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string_view>
#include <vector>

#include <windows.h>
#include <imm.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uiautomation.h>
#include <wrl/client.h>

using namespace Qt::StringLiterals;

namespace ws::preview {

namespace {

constexpr UINT kModifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
constexpr UINT kKey = VK_F22;
constexpr wchar_t kTargetTitle[] = L"WinShun paste-plain target";

// The text box of another process (a paste never goes into Win顺's own
// windows): Windows PowerShell's WinForms RichTextBox, which pastes the RTF
// of a copy when there is one. Once something is in it, what it holds is
// written down and it closes; after 30 s it closes empty.
constexpr char kTargetScript[] = R"PS(param([string]$result)
Add-Type -AssemblyName System.Windows.Forms
$form = New-Object System.Windows.Forms.Form
$form.Text = 'WinShun paste-plain target'
$form.TopMost = $true
$form.StartPosition = 'CenterScreen'
$form.Width = 460
$form.Height = 200
$box = New-Object System.Windows.Forms.RichTextBox
$box.Dock = 'Fill'
$form.Controls.Add($box)
$timer = New-Object System.Windows.Forms.Timer
$timer.Interval = 300
$script:waited = 0
$script:seen = 0
$timer.Add_Tick({
    $script:waited += 300
    if ($box.TextLength -gt 0) { $script:seen += 1 }
    if ($script:seen -ge 2 -or $script:waited -ge 30000) {
        $timer.Stop()
        $o = [ordered]@{ text = $box.Text; rtf = $box.Rtf; timedOut = ($box.TextLength -eq 0) }
        [IO.File]::WriteAllText($result, ($o | ConvertTo-Json -Compress), (New-Object Text.UTF8Encoding $false))
        $form.Close()
    }
})
$form.Add_Shown({ $form.Activate(); [void]$box.Focus(); $timer.Start() })
[void]$form.ShowDialog()
)PS";

void pump(int ms)
{
    QElapsedTimer timer;
    timer.start();
    do
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    while (timer.elapsed() < ms);
}

void waitForQuietInput()
{
    QElapsedTimer waited;
    waited.start();
    for (;;) {
        LASTINPUTINFO last {};
        last.cbSize = sizeof last;
        if (!::GetLastInputInfo(&last) || ::GetTickCount() - last.dwTime >= 3000 || waited.elapsed() > 120'000)
            return;
        pump(200);
    }
}

bool openClipboard()
{
    for (int i = 0; i < 40; ++i) {
        if (::OpenClipboard(nullptr))
            return true;
        ::Sleep(25);
    }
    return false;
}

struct Item {
    UINT format = 0;
    QByteArray data;
};

// Everything on the clipboard that is memory (not a GDI handle), to put back.
std::vector<Item> saveClipboard(bool& ok)
{
    std::vector<Item> items;
    ok = openClipboard();
    if (!ok)
        return items;
    for (UINT format = ::EnumClipboardFormats(0); format; format = ::EnumClipboardFormats(format)) {
        if (format == CF_BITMAP || format == CF_ENHMETAFILE || format == CF_METAFILEPICT || format == CF_PALETTE
            || format == CF_OWNERDISPLAY || format == CF_DSPBITMAP || format == CF_DSPENHMETAFILE || format == CF_DSPMETAFILEPICT
            || (format >= CF_GDIOBJFIRST && format <= CF_GDIOBJLAST))
            continue;
        const HANDLE handle = ::GetClipboardData(format);
        const void* data = handle ? ::GlobalLock(handle) : nullptr;
        if (!data)
            continue;
        items.push_back({format, QByteArray(static_cast<const char*>(data), static_cast<qsizetype>(::GlobalSize(handle)))});
        ::GlobalUnlock(handle);
    }
    ::CloseClipboard();
    return items;
}

// Put on the clipboard with the formats that keep it out of every history
// (Windows' own, Win顺's that runs): ClipboardWatcher's WINSHUN_TEST_NO_CLIP_HISTORY.
bool putOnClipboard(const std::vector<Item>& items)
{
    if (!openClipboard())
        return false;
    ::EmptyClipboard();
    bool ok = true;
    const auto add = [&](UINT format, const void* data, std::size_t size) {
        const HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE, std::max<std::size_t>(size, 1));
        void* to = memory ? ::GlobalLock(memory) : nullptr;
        if (!to) {
            ok = false;
            return;
        }
        std::memcpy(to, data, size);
        ::GlobalUnlock(memory);
        if (!::SetClipboardData(format, memory)) {
            ::GlobalFree(memory);
            ok = false;
        }
    };
    for (const Item& item : items)
        add(item.format, item.data.constData(), static_cast<std::size_t>(item.data.size()));
    const DWORD zero = 0;
    add(::RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"), &zero, sizeof zero);
    add(::RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"), &zero, sizeof zero);
    ::CloseClipboard();
    return ok;
}

HWND findTarget(qint64 pid, const wchar_t* named = kTargetTitle)
{
    struct Find { DWORD pid; const wchar_t* named; HWND found; } find {static_cast<DWORD>(pid), named, nullptr};
    ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto* f = reinterpret_cast<Find*>(data);
        DWORD pid = 0;
        ::GetWindowThreadProcessId(window, &pid);
        wchar_t title[64] {};
        ::GetWindowTextW(window, title, 64);
        if (pid == f->pid && std::wcscmp(title, f->named) == 0) {
            f->found = window;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&find));
    return find.found;
}

bool inFront(HWND target)
{
    return ::GetAncestor(::GetForegroundWindow(), GA_ROOT) == target;
}

void bringToFront(HWND target)
{
    // Minimized (a game that did so by itself when the probe's App started): in front it would stay an icon.
    ::ShowWindow(target, ::IsIconic(target) ? SW_RESTORE : SW_SHOW);
    if (inFront(target))
        return;
    const DWORD front = ::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr);
    const DWORD ours = ::GetCurrentThreadId();
    const bool attached = front && front != ours && ::AttachThreadInput(ours, front, TRUE);
    ::SetForegroundWindow(target);
    ::BringWindowToTop(target);
    if (attached)
        ::AttachThreadInput(ours, front, FALSE);
}

// The chord pressed and let go, as a person would (the keys then are up for the paste).
void pressChord(UINT key = kKey)
{
    INPUT keys[8] {};
    const WORD order[] {VK_CONTROL, VK_MENU, VK_SHIFT, static_cast<WORD>(key)};
    for (int i = 0; i < 4; ++i) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = order[i];
        keys[7 - i].type = INPUT_KEYBOARD;
        keys[7 - i].ki.wVk = order[i];
        keys[7 - i].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    ::SendInput(8, keys, sizeof(INPUT));
}

// Ctrl and `key`, as the hand presses them.
void pressCtrl(WORD key)
{
    INPUT keys[4] {};
    const WORD order[] {VK_CONTROL, key};
    for (int i = 0; i < 2; ++i) {
        keys[i].type = keys[3 - i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = keys[3 - i].ki.wVk = order[i];
        keys[3 - i].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    ::SendInput(4, keys, sizeof(INPUT));
}

void pressKey(WORD key)
{
    INPUT keys[2] {};
    keys[0].type = keys[1].type = INPUT_KEYBOARD;
    keys[0].ki.wVk = keys[1].ki.wVk = key;
    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
    ::SendInput(2, keys, sizeof(INPUT));
}

bool chordFree(UINT key)
{
    constexpr int id = 0xBF08;
    if (!::RegisterHotKey(nullptr, id, kModifiers | MOD_NOREPEAT, key))
        return false;
    ::UnregisterHotKey(nullptr, id);
    return true;
}

// Registered by this process (the App's hotkey): another registration of it fails so.
bool chordOurs(UINT key)
{
    constexpr int id = 0xBF09;
    if (::RegisterHotKey(nullptr, id, kModifiers | MOD_NOREPEAT, key)) {
        ::UnregisterHotKey(nullptr, id);
        return false;
    }
    return ::GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
}

} // namespace

namespace {
const QString kCommandPlugin = u"test.keys"_s;
} // namespace

struct CommandHotkeyProbe {
    static QQuickWindow* window(App& app) { return app.m_window.data(); }
    static FolderMenu* folderMenu(App& app) { return app.m_folderMenu.get(); }
    static DialogBar* dialogBar(App& app) { return app.m_dialogBar.get(); }
    static DialogJump* dialogJump(App& app) { return app.m_dialogJump.get(); }
    static QQuickWindow* dialogBarWindow(App& app) { return app.m_barWindow.data(); }
    static DropPie* dropPie(App& app) { return app.m_dropPie.get(); }
    static QQuickWindow* dropPieWindow(App& app) { return app.m_dropPieWindow.data(); }
    static const Favorites& favorites(App& app) { return *app.m_favorites; }
    // 搜索的范围 chosen as the settings page chooses it (SettingsEditor):
    // "all", "first" or "only"; "only" keeps the way back as it was.
    static void setDialogScope(App& app, const QString& scope)
    {
        app.m_settings.dialogBarFolderOnly = scope == u"only";
        if (!app.m_settings.dialogBarFolderOnly)
            app.m_settings.dialogBarFolderFirst = scope == u"first";
        app.applyDialogs();
    }
    static void setDialogLettersOnOpen(App& app, bool on)
    {
        app.m_settings.letterJumpDialogBarOnOpen = on;
        app.applyDialogs();
    }
    static QString typed(App& app) { return app.m_launcher->query(); }
    static Launcher& launcher(App& app) { return *app.m_launcher; }
    static qsizetype registered(App& app) { return app.m_commandHotkeys.size(); }
    static QString error(App& app, const QString& command) { return app.m_commandHotkeyErrors.value(kCommandPlugin + u'/' + command); }
};

namespace {
constexpr UINT kActivationKey = VK_F21;
constexpr QRgb kProbePicture = qRgb(255, 0, 0); // what the harness looks for in the program
} // namespace

bool activationPasteChordFree()
{
    return chordFree(kActivationKey);
}

bool seedActivationPastePicture(const QString& clipboardFolder, int width)
{
    ClipStore store(clipboardFolder);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!store.open(now))
        return false;
    QImage picture(width, width * 2 / 3, QImage::Format_ARGB32);
    picture.fill(kProbePicture);
    const DecodedClipImage encoded = encodeClipImage(picture);
    ClipCapture clip;
    clip.kind = ClipKind::Image;
    clip.imageData = encoded.data;
    clip.imageFormat = encoded.format;
    clip.hash = encoded.hash;
    clip.width = picture.width();
    clip.height = picture.height();
    clip.source = u"Activation paste probe"_s;
    const bool added = !encoded.data.isEmpty() && store.add(clip, now) != 0;
    store.flush();
    return added;
}

namespace {
bool clickAt(HWND window, POINT at);
} // namespace

// --probe-runtime <folder> --activation-paste-check <window> [--click-first | --copy-first] (WINSHUN_TEST_NO_CLIP_HISTORY set)
// The production App beside the Win顺 that runs, its clipboard's hotkey set to
// Ctrl+Alt+Shift+F21 (free before it started, its own after), one red picture
// in its history (seedActivationPastePicture). <window> (a number, the HWND)
// is brought to the front, the chord pressed for real (SendInput, only while
// <window> is in front): the clipboard opens over it without the focus, its
// keys routed, the way it opens over any program. Enter pastes the picture.
// --click-first: its search field is clicked for real before, as a user who
// clicks in it does: the clipboard takes the front, <window> gets it back
// with the paste (GitHub #432, again: pasted at once, the stale picture).
// --copy-first: Ctrl+C copies the picture instead, Esc puts the clipboard
// away, and the program's own Ctrl+V pastes it (the program never left the
// front: it pasted what it had read before, GitHub #432 again).
// Passed here: the keys went while <window> was in front, and it is in front
// after. Whether the red picture is what went in is the harness's to read off
// the program (its document's colour), against the picture the program read
// as it came to the front. The clipboard as it was is put back after, marked
// so that no history records it. Into activation-paste.json; the App's
// journal ("clipboard-paste", reactivated) is in this run's profile.
bool checkActivationPaste(App&, const QStringList& args, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "activation paste: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"activation-paste.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "activation paste: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    check(qEnvironmentVariableIsSet("WINSHUN_TEST_NO_CLIP_HISTORY"), "WINSHUN_TEST_NO_CLIP_HISTORY not set: the paste would be in the histories");
    const qsizetype at = args.indexOf(u"--activation-paste-check"_s);
    const auto target = reinterpret_cast<HWND>(static_cast<quintptr>(at >= 0 && at + 1 < args.size() ? args[at + 1].toULongLong() : 0));
    check(target && ::IsWindow(target), "no window to paste into (--activation-paste-check <HWND>)");
    pump(1500); // started, its hotkeys registered
    const bool ours = chordOurs(kActivationKey);
    report.insert(u"hotkey_registered"_s, ours);
    check(ours, "the clipboard's hotkey is not registered");
    if (!ok)
        return finish();

    bool savedOk = false;
    const std::vector<Item> before = saveClipboard(savedOk);
    report.insert(u"clipboard_saved_formats"_s, static_cast<int>(before.size()));
    check(savedOk, "the clipboard could not be read to be put back");
    if (!ok)
        return finish();
    waitForQuietInput();
    bringToFront(target);
    pump(600);
    report.insert(u"target_in_front"_s, inFront(target));
    check(inFront(target), "the window could not be brought to the front (no key sent)");
    if (ok)
        pressChord(kActivationKey); // the clipboard over it, its keys routed
    pump(900);
    const bool frontAtEnter = inFront(target);
    report.insert(u"target_in_front_at_enter"_s, frontAtEnter);
    check(frontAtEnter, "the window lost the front as the clipboard opened");
    QQuickWindow* window = nullptr;
    for (QWindow* candidate : QGuiApplication::topLevelWindows()) {
        if (candidate->isVisible() && QByteArray(candidate->metaObject()->className()).startsWith("ClipboardWindow_"))
            window = qobject_cast<QQuickWindow*>(candidate);
    }
    auto* field = window ? window->findChild<QQuickItem*>(u"clipboardSearchField"_s) : nullptr;
    if (ok)
        check(window && field, "the clipboard's window did not open");
    if (ok) {
        const auto hwnd = reinterpret_cast<HWND>(window->winId());
        if (args.contains(u"--click-first"_s)) {
            const QPointF middle = field->mapToScene(QPointF(field->width() / 2, field->height() / 2)) * window->devicePixelRatio();
            POINT point {qRound(middle.x()), qRound(middle.y())};
            ::ClientToScreen(hwnd, &point);
            check(clickAt(hwnd, point), "the search field is not under the pointer (no click made)");
            pump(500);
            const bool clipboardFront = ::GetForegroundWindow() == hwnd;
            report.insert(u"clipboard_in_front_after_click"_s, clipboardFront);
            check(clipboardFront, "the clipboard did not take the front as its field was clicked");
        }
    }
    if (ok && args.contains(u"--copy-first"_s)) {
        pressCtrl('C'); // the entry copied; the clipboard stays
        pump(700);
        const bool stayed = window && window->isVisible();
        report.insert(u"clipboard_open_after_copy"_s, stayed);
        check(stayed, "the clipboard went as the entry was copied");
        pressKey(VK_ESCAPE);
        pump(600);
        const bool frontAtPaste = inFront(target);
        report.insert(u"target_in_front_at_paste"_s, frontAtPaste);
        check(frontAtPaste, "the window is not in front after the clipboard went (no paste made)");
        if (ok)
            pressCtrl('V'); // the program's own paste, as the user's
    } else if (ok) {
        pressKey(VK_RETURN);
    }
    pump(2500); // the paste: the window back in front, a moment, the keys
    report.insert(u"target_in_front_after"_s, inFront(target));
    const bool picture = openClipboard() && (::IsClipboardFormatAvailable(CF_DIB) || ::IsClipboardFormatAvailable(CF_DIBV5));
    if (picture)
        ::CloseClipboard();
    report.insert(u"clipboard_picture"_s, picture);
    if (ok)
        check(picture, "the picture never went on the clipboard (nothing was pasted)");
    const bool restored = putOnClipboard(before) || putOnClipboard(before);
    report.insert(u"clipboard_restored"_s, restored);
    check(restored, "the clipboard as it was could not be put back");
    return finish();
}

namespace {

const QString kFocusEntry = u"WinShun 点搜索框用输入法 field focus 7741"_s;
const QString kFocusOther = u"WinShun another entry 7742"_s;
const QString kFocusTyped = u"输入法"_s;

// As an input method hands its words over: characters, no keys (VK_PACKET).
// They reach only the window with the keyboard focus.
void typeText(const QString& text)
{
    std::vector<INPUT> keys;
    for (const QChar c : text) {
        for (const bool up : {false, true}) {
            INPUT key {};
            key.type = INPUT_KEYBOARD;
            key.ki.wScan = c.unicode();
            key.ki.dwFlags = KEYEVENTF_UNICODE | (up ? KEYEVENTF_KEYUP : 0);
            keys.push_back(key);
        }
    }
    ::SendInput(static_cast<UINT>(keys.size()), keys.data(), sizeof(INPUT));
}

// A left click there, the pointer put back after. Only onto `window`.
bool clickAt(HWND window, POINT at)
{
    POINT was {};
    ::GetCursorPos(&was);
    ::SetCursorPos(at.x, at.y);
    pump(120);
    const bool onIt = ::GetAncestor(::WindowFromPoint(at), GA_ROOT) == window;
    if (onIt) {
        INPUT buttons[2] {};
        buttons[0].type = buttons[1].type = INPUT_MOUSE;
        buttons[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        buttons[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        ::SendInput(2, buttons, sizeof(INPUT));
        pump(120);
    }
    ::SetCursorPos(was.x, was.y);
    return onIt;
}

} // namespace

bool seedFieldFocus(const QString& clipboardFolder)
{
    ClipStore store(clipboardFolder);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!store.open(now))
        return false;
    ClipCapture entry;
    entry.text = kFocusEntry;
    entry.source = u"Field focus probe"_s;
    ClipCapture newer = entry;
    newer.text = kFocusOther;
    const bool seeded = store.add(entry, now - 2000) != 0 && store.add(newer, now - 1000) != 0;
    store.flush();
    return seeded;
}

// --probe-runtime <folder> --field-focus-check (WINSHUN_TEST_NO_CLIP_HISTORY set)
// The production App beside the Win顺 that runs, its clipboard's hotkey
// Ctrl+Alt+Shift+F21 and two entries in its history (seedFieldFocus). A text
// box of another process is brought to the front and the chord pressed for
// real: the clipboard opens over it without the focus, its keys routed. Then
// its search field is clicked for real (only while the pointer is on the
// clipboard's window). Passed: the window is in front with the field in
// focus and no keys routed; 输入法, typed as an input method hands words over
// (characters, which go to the focus alone), is the search and leaves the one
// entry that has it; Enter pastes that entry into the box. The clipboard as it
// was is saved first and put back after, marked so that no history records it.
// Into field-focus.json.
bool checkFieldFocus(App&, const QStringList&, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "field focus: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"field-focus.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "field focus: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    check(qEnvironmentVariableIsSet("WINSHUN_TEST_NO_CLIP_HISTORY"), "WINSHUN_TEST_NO_CLIP_HISTORY not set: the paste would be in the histories");
    pump(1500); // started, its hotkeys registered
    const bool ours = chordOurs(kActivationKey);
    report.insert(u"hotkey_registered"_s, ours);
    check(ours, "the clipboard's hotkey is not registered");
    if (!ok)
        return finish();

    bool savedOk = false;
    const std::vector<Item> before = saveClipboard(savedOk);
    report.insert(u"clipboard_saved_formats"_s, static_cast<int>(before.size()));
    check(savedOk, "the clipboard could not be read to be put back");
    if (!ok)
        return finish();
    const QString resultPath = output.filePath(u"target.json"_s);
    const QString scriptPath = output.filePath(u"target.ps1"_s);
    QFile::remove(resultPath);
    {
        QFile script(scriptPath);
        check(script.open(QIODevice::WriteOnly) && script.write(kTargetScript) > 0, "the target's script not written");
    }
    qint64 pid = 0;
    const bool started = ok && QProcess::startDetached(u"powershell.exe"_s,
        {u"-NoProfile"_s, u"-STA"_s, u"-ExecutionPolicy"_s, u"Bypass"_s, u"-File"_s, QDir::toNativeSeparators(scriptPath),
            QDir::toNativeSeparators(resultPath)}, {}, &pid);
    check(started, "the target did not start");
    HWND target = nullptr;
    QElapsedTimer limit;
    limit.start();
    while (started && !(target = findTarget(pid)) && limit.elapsed() < 20'000)
        pump(100);
    check(target, "the target's window never came");

    bool changed = false; // the user's clipboard may be replaced (the paste): to be put back
    if (ok) {
        waitForQuietInput();
        bringToFront(target);
        pump(600);
        check(inFront(target), "the target could not be brought to the front (no key sent)");
        if (ok && inFront(target))
            pressChord(kActivationKey); // the clipboard over it, its keys routed
        pump(900);
        QQuickWindow* window = nullptr;
        for (QWindow* candidate : QGuiApplication::topLevelWindows()) {
            if (candidate->isVisible() && QByteArray(candidate->metaObject()->className()).startsWith("ClipboardWindow_"))
                window = qobject_cast<QQuickWindow*>(candidate);
        }
        auto* clipboard = window ? qobject_cast<Clipboard*>(window->property("clipboard").value<QObject*>()) : nullptr;
        auto* field = window ? window->findChild<QQuickItem*>(u"clipboardSearchField"_s) : nullptr;
        check(window && clipboard && field, "the clipboard's window did not open");
        if (ok) {
            const auto hwnd = reinterpret_cast<HWND>(window->winId());
            report.insert(u"opened_without_focus"_s, inFront(target));
            report.insert(u"opened_keys_routed"_s, clipboard->keysRouted());
            check(inFront(target) && clipboard->keysRouted(), "the clipboard did not open over the target with its keys routed");

            // What a Shift alone under a Chinese layout brings up: pinyin in the
            // field, and below it the click that brings the input method, each in full.
            const auto shownInFull = [&](const QString& name, QStringView word, const QString& as = {}) {
                auto* text = window->findChild<QQuickItem*>(name);
                const QString said = text ? text->property("text").toString() : QString();
                report.insert(as.isEmpty() ? name : as, said);
                return text && text->isVisible() && said.contains(word) && !text->property("truncated").toBool();
            };
            // The empty field itself says the click, before any Shift (GitHub #470).
            if (auto* text = window->findChild<QQuickItem*>(u"clipboardSearchPlaceholder"_s)) {
                report.insert(u"placeholder_room"_s, text->width());
                report.insert(u"placeholder_needs"_s, text->implicitWidth());
            }
            check(shownInFull(u"clipboardSearchPlaceholder"_s, u"输入法", u"placeholder_opened"_s),
                "the empty field does not say the click that brings the input method, or is cut off");
            window->grabWindow().save(output.filePath(u"field-opened.png"_s));
            emit clipboard->pinyinHintRequested();
            pump(400);
            check(shownInFull(u"clipboardSearchPlaceholder"_s, u"拼音"), "the field does not say pinyin finds Chinese, or is cut off");
            check(shownInFull(u"clipboardInputMethodNote"_s, u"输入法"), "nothing says how to use the input method, or it is cut off");
            window->grabWindow().save(output.filePath(u"field-hint.png"_s));

            // The field's middle, in the screen's pixels.
            const QPointF middle = field->mapToScene(QPointF(field->width() / 2, field->height() / 2)) * window->devicePixelRatio();
            POINT at {qRound(middle.x()), qRound(middle.y())};
            ::ClientToScreen(hwnd, &at);
            const bool clicked = ok && clickAt(hwnd, at);
            check(clicked, "the search field is not under the pointer (no click made)");
            pump(500);
            const bool front = ::GetForegroundWindow() == hwnd;
            report.insert(u"window_in_front_after_click"_s, front);
            report.insert(u"keys_routed_after_click"_s, clipboard->keysRouted());
            report.insert(u"field_has_focus"_s, field->hasActiveFocus());
            check(front, "the clipboard's window did not take the focus on the click");
            check(!clipboard->keysRouted(), "the keys are still routed after the click");
            check(field->hasActiveFocus(), "the search field does not have the focus");
            if (auto* text = window->findChild<QQuickItem*>(u"clipboardSearchPlaceholder"_s)) {
                const QString said = text->property("text").toString();
                report.insert(u"placeholder_focused"_s, said);
                check(!said.contains(u"输入法"), "the field still asks for the click it has had");
            }
            if (ok && ::GetForegroundWindow() == hwnd) { // checked again just before the keys
                typeText(kFocusTyped);
                pump(500);
                report.insert(u"query"_s, clipboard->query());
                report.insert(u"rows"_s, clipboard->items()->count());
                check(clipboard->query() == kFocusTyped, "what was typed as an input method does is not the search");
                check(clipboard->items()->count() == 1, "the search did not leave the one entry that has the words");
                window->grabWindow().save(output.filePath(u"field-typed.png"_s));
            }
            if (ok && ::GetForegroundWindow() == hwnd) {
                changed = true;
                pressKey(VK_RETURN);
                limit.restart();
                while (!QFile::exists(resultPath) && limit.elapsed() < 12'000)
                    pump(100);
                pump(500);
                QFile result(resultPath);
                const QJsonObject got = result.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(result.readAll()).object() : QJsonObject();
                const QString text = got.value(u"text"_s).toString();
                report.insert(u"target_text"_s, text);
                check(text == kFocusEntry, "Enter did not paste the entry into the target");
                std::fprintf(stderr, "field focus: target got \"%s\"\n", qPrintable(text));
            }
        }
    }
    if (pid > 0) {
        if (const HANDLE process = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid))) {
            if (::WaitForSingleObject(process, 3000) == WAIT_TIMEOUT)
                ::TerminateProcess(process, 1);
            ::CloseHandle(process);
        }
    }
    if (changed) {
        const bool restored = putOnClipboard(before) || putOnClipboard(before);
        report.insert(u"clipboard_restored"_s, restored);
        check(restored, "the clipboard as it was could not be put back");
    }
    QFile::remove(scriptPath);
    return finish();
}

// --probe-runtime <folder> --full-screen-game-check <window> (WINSHUN_TEST_NO_CLIP_HISTORY set)
// The production App beside the Win顺 that runs, its clipboard's hotkey
// Ctrl+Alt+Shift+F21 and two entries in its history (seedFieldFocus).
// <window> (a number, the HWND) is a game in Direct3D's exclusive full screen
// (tests/live/game-fullscreen/fsgame.cpp, which takes full screen again each
// time it comes to the front). Twice it is brought to the front and the chord
// pressed for real: the clipboard takes the focus over it, the game leaves
// full screen for it, and the clipboard is still there, in front, two and a
// half seconds on. The first time Esc closes it, the second Enter pastes;
// both give the game the front back. What the game got (its keys) is in its
// own log, for the harness. The clipboard as it was is saved first and put
// back after, marked so that no history records it. Into full-screen-game.json.
bool checkFullScreenGame(App&, const QStringList& args, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "full-screen game: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"full-screen-game.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "full-screen game: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(50);
        return done();
    };
    check(qEnvironmentVariableIsSet("WINSHUN_TEST_NO_CLIP_HISTORY"), "WINSHUN_TEST_NO_CLIP_HISTORY not set: the paste would be in the histories");
    const qsizetype at = args.indexOf(u"--full-screen-game-check"_s);
    const auto target = reinterpret_cast<HWND>(static_cast<quintptr>(at >= 0 && at + 1 < args.size() ? args[at + 1].toULongLong() : 0));
    check(target && ::IsWindow(target), "no game to open over (--full-screen-game-check <HWND>)");
    pump(1500); // started, its hotkeys registered
    const bool ours = chordOurs(kActivationKey);
    report.insert(u"hotkey_registered"_s, ours);
    check(ours, "the clipboard's hotkey is not registered");
    if (!ok)
        return finish();

    bool savedOk = false;
    const std::vector<Item> before = saveClipboard(savedOk);
    check(savedOk, "the clipboard could not be read to be put back");
    if (!ok)
        return finish();
    bool changed = false; // the user's clipboard replaced by the paste: to be put back
    waitForQuietInput();
    for (const WORD key : {static_cast<WORD>(VK_ESCAPE), static_cast<WORD>(VK_RETURN)}) {
        QJsonObject round;
        const auto done = qScopeGuard([&] { report.insert(key == VK_ESCAPE ? u"escape"_s : u"enter"_s, round); });
        bringToFront(target);
        QUERY_USER_NOTIFICATION_STATE state {};
        const bool exclusive = waitFor([&] {
            return inFront(target) && SUCCEEDED(::SHQueryUserNotificationState(&state)) && state == QUNS_RUNNING_D3D_FULL_SCREEN;
        }, 6000);
        pump(500); // the change of display mode over
        round.insert(u"game_in_front"_s, inFront(target));
        round.insert(u"game_exclusive"_s, exclusive);
        check(exclusive, "the game is not in front in exclusive full screen (no key sent)");
        if (!ok)
            break;
        pressChord(kActivationKey);
        QQuickWindow* window = nullptr;
        const auto panel = [&] {
            for (QWindow* candidate : QGuiApplication::topLevelWindows()) {
                if (candidate->isVisible() && QByteArray(candidate->metaObject()->className()).startsWith("ClipboardWindow_"))
                    window = qobject_cast<QQuickWindow*>(candidate);
            }
            return window && ::GetForegroundWindow() == reinterpret_cast<HWND>(window->winId());
        };
        QElapsedTimer opened;
        opened.start();
        const bool tookFocus = waitFor(panel, 4000);
        round.insert(u"focus_taken_ms"_s, opened.elapsed());
        round.insert(u"focus_taken"_s, tookFocus);
        check(tookFocus, "the clipboard did not take the focus over the game");
        if (!ok)
            break;
        const auto hwnd = reinterpret_cast<HWND>(window->winId());
        auto* clipboard = qobject_cast<Clipboard*>(window->property("clipboard").value<QObject*>());
        pump(2500); // the game out of full screen meanwhile, the display mode changed
        const bool stayed = window->isVisible() && ::GetForegroundWindow() == hwnd;
        round.insert(u"stayed_in_front"_s, stayed);
        round.insert(u"keys_routed"_s, clipboard && clipboard->keysRouted());
        round.insert(u"game_minimized"_s, static_cast<bool>(::IsIconic(target)));
        ::SHQueryUserNotificationState(&state);
        round.insert(u"game_left_exclusive"_s, state != QUNS_RUNNING_D3D_FULL_SCREEN);
        check(stayed, "the clipboard did not stay up in front as the game left full screen");
        check(clipboard && !clipboard->keysRouted(), "the keys are routed although it has the focus");
        if (!ok)
            break;
        window->grabWindow().save(output.filePath(key == VK_ESCAPE ? u"game-escape.png"_s : u"game-enter.png"_s));
        if (::GetForegroundWindow() != hwnd) // checked again just before the key
            break;
        changed = changed || key == VK_RETURN;
        pressKey(key);
        const bool back = waitFor([&] { return !window->isVisible() && inFront(target) && !::IsIconic(target); }, 6000);
        round.insert(u"panel_hidden"_s, !window->isVisible());
        round.insert(u"game_back_in_front"_s, back);
        check(back, key == VK_ESCAPE ? "Esc did not give the game the front back" : "Enter did not give the game the front back");
        pump(1500); // the paste keys after it is in front
        if (key == VK_RETURN) {
            const QString text = QGuiApplication::clipboard()->text();
            round.insert(u"clipboard_text"_s, text);
            check(text == kFocusOther, "Enter did not put the entry on the clipboard to paste");
        }
        if (!ok)
            break;
    }
    if (changed) {
        const bool restored = putOnClipboard(before) || putOnClipboard(before);
        report.insert(u"clipboard_restored"_s, restored);
        check(restored, "the clipboard as it was could not be put back");
    }
    return finish();
}

namespace {
QString argAfter(const QStringList& args, const QString& name)
{
    const qsizetype at = args.indexOf(name);
    return at >= 0 && at + 1 < args.size() ? args.at(at + 1) : QString();
}

// The input method of `window`'s thread as the keys reach it: its keyboard
// layout (0804: Chinese) and whether its IME is open (Chinese mode).
QJsonObject inputMethodOf(HWND window)
{
    const HKL layout = ::GetKeyboardLayout(::GetWindowThreadProcessId(window, nullptr));
    const HWND ime = ::ImmGetDefaultIMEWnd(window);
    const LRESULT open = ime ? ::SendMessageW(ime, WM_IME_CONTROL, 0x0005 /* IMC_GETOPENSTATUS */, 0) : 0;
    return {{u"layout"_s, QString::number(reinterpret_cast<quintptr>(layout) & 0xFFFF, 16)}, {u"ime_open"_s, open != 0}};
}
} // namespace

namespace {
const QString kScopeWord = u"scopeprobe"_s;
const QString kHereFile = u"here/scopeprobe-notes.txt"_s; // where the dialog shows
const QString kElsewhereFile = u"elsewhere/scopeprobe.txt"_s; // the better match by its name alone
const QString kTypedFile = u"here/2068-report.txt"_s; // typed for in the dialog's file list

bool samePath(const QString& a, const QString& b)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(a)).compare(QDir::cleanPath(QDir::fromNativeSeparators(b)), Qt::CaseInsensitive)
        == 0;
}

bool writeFavorites(const QString& dataDir, const FavoriteList& favorites)
{
    QFile file(dataDir + u"/favorites.json"_s);
    const QByteArray json = writeFavoritesFile(favorites);
    return QDir().mkpath(dataDir) && file.open(QIODevice::WriteOnly) && file.write(json) == json.size();
}

Favorite folderFavorite(const QString& path)
{
    Favorite folder;
    folder.kind = Favorite::Kind::Folder;
    folder.path = QDir::toNativeSeparators(QDir::cleanPath(path));
    folder.name = QFileInfo(path).fileName();
    return folder;
}

// Double Ctrl as a hand taps it: left Ctrl twice, each press short, the
// gap between them as a finger leaves it.
void tapCtrlTwice()
{
    const auto key = [](bool up) {
        INPUT input {};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = VK_CONTROL;
        input.ki.wScan = 0x1D;
        input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
        ::SendInput(1, &input, sizeof input);
    };
    key(false);
    pump(50);
    key(true);
    pump(130);
    key(false);
    pump(50);
    key(true);
}

// The file list of a file dialog: the window under its shell view.
HWND dialogFileList(HWND dialog)
{
    HWND view = nullptr;
    ::EnumChildWindows(
        dialog,
        [](HWND child, LPARAM found) -> BOOL {
            if (!::IsWindowVisible(child) || !folderview::inShellView(child))
                return TRUE;
            *reinterpret_cast<HWND*>(found) = child;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&view));
    return view;
}

// The text of an Open dialog's file name box (cmb13).
QString fileNameBox(HWND dialog)
{
    wchar_t text[MAX_PATH] {};
    ::GetDlgItemTextW(dialog, 0x47C, text, MAX_PATH);
    return QString::fromWCharArray(text);
}

bool keysOrButtonsDown()
{
    for (const int vk : {VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_ESCAPE, VK_OEM_3, int('A'), VK_LBUTTON, VK_RBUTTON})
        if (::GetAsyncKeyState(vk) & 0x8000)
            return true;
    return false;
}

// `window` as it draws itself (no screen around it: nothing of the user's),
// see-through parts over a plain light desktop; `crop` in its own pixels.
bool saveDrawn(QQuickWindow* window, const QString& path, const QRect& crop = {})
{
    const QImage shot = window->grabWindow();
    const QRect area = crop.isNull() ? shot.rect() : crop & shot.rect();
    if (area.isEmpty())
        return false;
    QImage canvas(area.size(), QImage::Format_RGB32);
    canvas.fill(QColor(0xF3, 0xF3, 0xF3));
    QPainter painter(&canvas);
    painter.drawImage(QPoint(), shot.copy(area));
    painter.end();
    return canvas.save(path);
}
} // namespace

namespace {
void moveTo(POINT pt);
void leftButton(bool down);
} // namespace

bool seedDialogLive(Settings& settings, const QString& dataDir, const QStringList& args)
{
    settings.doubleCtrl = true; // into the bar as the hand goes: double Ctrl
    settings.doubleTapKey = u"ctrl"_s;
    settings.doubleTapAction = u"launcher"_s;
    settings.letterJump = true;
    settings.letterJumpDialogBarOnOpen = true; // 打开即直达 (GitHub #508), the bar's
    settings.dialogBarFolderOnly = false; // 整个电脑, as it comes (GitHub #507)
    settings.dialogBarFolderFirst = false;
    settings.dialogBarSuggestions = true;
    // Only the favorites below as its rows: not the user's File Explorer
    // windows, clipboard or recent folders (they would be in its pictures).
    settings.dialogBarSuggestOpen = false;
    settings.dialogBarSuggestClipboard = false;
    settings.dialogBarSuggestRecent = false;
    settings.dialogBarSuggestFavorites = true;
    settings.explorerTyping = false; // the user's own folder windows stay theirs
    settings.dialogTyping = true;
    const QDir files(argAfter(args, u"--dialog-files"_s));
    if (!files.exists(u"elsewhere"_s) || !files.exists(u"here"_s))
        return false;
    if (args.contains(u"--type-round"_s)) {
        QFile typed(files.filePath(kTypedFile));
        if (!typed.open(QIODevice::WriteOnly) || typed.write("typed") != 5)
            return false;
    }
    return writeFavorites(dataDir, {folderFavorite(files.filePath(u"elsewhere"_s)), folderFavorite(files.absolutePath())});
}

// --probe-runtime <folder> --dialog-live-check --file-dialog-window <hwnd>
//     --file-dialog-pid <pid> --dialog-files <dir>
// The search bar under a real Open dialog of another process (<dir>\here
// shown in it; <dir>\elsewhere beside it; favorites seedDialogLive's):
// 1. 搜索的范围 (GitHub #507) as the settings page sets it: 整个电脑 (as it
//    comes) finds elsewhere's better-named file first; 当前文件夹优先 puts
//    the dialog's folder's first, the other still there; 只搜当前文件夹
//    finds only that one, and the bar names the folder.
// 2. 打开即直达 (GitHub #508): a real double Ctrl over the dialog goes into
//    the bar with the letters on its rows at once; a real A takes the dialog
//    to the first row's folder, the A in no box.
// 3. In so again, Esc goes back to the dialog, which stays open.
// 4. With --jump-round, Ctrl+G: to the folder of the File Explorer window
//    used last, again to the next window's, the first again once the dialog
//    was taken elsewhere, and the same with that window minimized (GitHub
//    #553, #561). Two Explorer windows of the probe's own, closed after.
// GitHub #686, each with its flag: 6. --type-round, typing in the file list;
// 7. --recent-round, a file used lately under 最近's 文件 pill; 8. --hover-round, the
// pointer resting on the bar.
// --no-double-ctrl leaves out 2 and 3, beside a running Win顺.
// Into dialog-live.json, with a picture of each.
bool checkDialogLive(App& app, const QStringList& args, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "dialog live: FAILED: %s\n", what);
        }
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(20);
        return done();
    };
    const auto dialog = reinterpret_cast<HWND>(argAfter(args, u"--file-dialog-window"_s).toULongLong());
    const DWORD expected = argAfter(args, u"--file-dialog-pid"_s).toULong();
    const QDir files(argAfter(args, u"--dialog-files"_s));
    const QString here = files.filePath(u"here"_s);
    const QString hereFile = files.filePath(kHereFile);
    const QString elsewhereFile = files.filePath(kElsewhereFile);
    DWORD pid = 0;
    if (dialog)
        ::GetWindowThreadProcessId(dialog, &pid);
    check(dialog && expected && pid == expected && filedialog::kind(dialog) == filedialog::Kind::Open,
        "no Open dialog of the given process");
    check(QFileInfo::exists(hereFile) && QFileInfo::exists(elsewhereFile), "the harness's two files are not there");
    check(samePath(QString::fromStdWString(filedialog::currentFolder(dialog)), here), "the dialog does not show here\\");
    DialogBar* bar = CommandHotkeyProbe::dialogBar(app);
    check(bar, "the dialog bar was not made");
    QQuickWindow* window = nullptr;
    HWND barWindow = nullptr;
    QQuickItem* hints = nullptr;
    if (ok) {
        waitForQuietInput();
        INPUT nothing {};
        nothing.type = INPUT_MOUSE; // the foreground handoff production makes; no move, no button
        ::SendInput(1, &nothing, sizeof nothing);
        bringToFront(dialog);
        const bool shown = waitFor([&] {
            window = CommandHotkeyProbe::dialogBarWindow(app);
            return inFront(dialog) && bar->isShown() && window && window->isVisible();
        }, 8000);
        check(shown, "the bar did not come under the dialog in front");
        if (shown) {
            barWindow = reinterpret_cast<HWND>(window->winId());
            hints = window->findChild<QQuickItem*>(u"dialogNumberHints"_s);
            check(hints, "the bar's letters not found");
        }
    }
    const auto inBar = [&] { return window->isActive() && ::GetForegroundWindow() == barWindow; };
    const auto grab = [&](const QString& name) {
        pump(250);
        saveDrawn(window, output.filePath(name));
    };

    // 1. The three scopes, the bar in use (its list shows); the letters not
    // come with it, for the pictures' numbers.
    if (ok) {
        QJsonObject part;
        CommandHotkeyProbe::setDialogLettersOnOpen(app, false);
        bar->toggleFocus(); // as double Ctrl does
        check(waitFor(inBar, 3000), "the bar did not take the keyboard for the scopes");
        const auto order = [&] {
            QStringList found;
            for (int at = 0; at < bar->results()->rowCount(); ++at) {
                const QString path = bar->results()->pathAt(at);
                if (samePath(path, hereFile))
                    found.append(u"here"_s);
                else if (samePath(path, elsewhereFile))
                    found.append(u"elsewhere"_s);
            }
            return found;
        };
        struct Scope {
            QString setting;
            QStringList wanted;
            bool named; // the bar names the folder it searches
        };
        const Scope scopes[] {{u"all"_s, {u"elsewhere"_s, u"here"_s}, false}, {u"first"_s, {u"here"_s, u"elsewhere"_s}, false},
            {u"only"_s, {u"here"_s}, true}};
        for (const Scope& scope : scopes) {
            if (!ok)
                break;
            if (scope.setting != u"all") // all: as it comes, nothing set
                CommandHotkeyProbe::setDialogScope(app, scope.setting);
            QElapsedTimer asked;
            // Asked again now and then: the index may still be on its first walk.
            const bool found = waitFor([&] {
                if (!asked.isValid() || asked.elapsed() > 1500) {
                    bar->setQuery({});
                    pump(50);
                    bar->setQuery(kScopeWord);
                    asked.start();
                }
                return order() == scope.wanted;
            }, 15'000);
            QJsonObject seen {{u"order"_s, QJsonArray::fromStringList(order())}, {u"scope_name"_s, bar->scopeName()},
                {u"folder_first"_s, bar->folderFirst()}, {u"rows"_s, bar->rows()}};
            part.insert(scope.setting, seen);
            check(found, "a scope did not give its order (see dialog-live.json)");
            check(bar->scopeName().isEmpty() != scope.named, "the bar's folder name is wrong for a scope");
            if (found)
                grab(u"dialog-scope-%1.png"_s.arg(scope.setting));
        }
        CommandHotkeyProbe::setDialogScope(app, u"all"_s);
        bar->setQuery({});
        pump(200);
        bar->back();
        CommandHotkeyProbe::setDialogLettersOnOpen(app, true);
        part.insert(u"dialog_in_front_after"_s, waitFor([&] { return inFront(dialog); }, 3000));
        report.insert(u"scopes"_s, part);
    }

    // Double Ctrl over the dialog: the bar with its letters at once.
    const auto inWithLetters = [&](QJsonObject& part) {
        waitForQuietInput();
        if (!inFront(dialog))
            bringToFront(dialog);
        const bool front = waitFor([&] { return inFront(dialog) && !window->isActive(); }, 3000);
        part.insert(u"dialog_in_front"_s, front);
        if (front && !keysOrButtonsDown() && inFront(dialog)) // only over the dialog, nothing held
            tapCtrlTwice();
        const bool up = waitFor([&] { return inBar() && hints->property("jumping").toBool() && bar->rows() > 0; }, 4000);
        part.insert(u"in_bar_with_letters"_s, up);
        part.insert(u"jumped_on_open"_s, hints->property("jumpedOnOpen").toBool());
        part.insert(u"rows"_s, bar->rows());
        part.insert(u"input_method"_s, inputMethodOf(barWindow));
        return up;
    };

    // 2 and 3 are skipped with --no-double-ctrl, beside a running Win顺 that
    // answers the double Ctrl too.
    const bool doubleCtrl = !args.contains(u"--no-double-ctrl"_s);
    // 2. A letter.
    if (ok && doubleCtrl) {
        QJsonObject part;
        const bool up = inWithLetters(part);
        check(up, "double Ctrl did not bring the bar with its letters");
        const QString first = up ? bar->results()->pathAt(0) : QString();
        part.insert(u"first_row"_s, QDir::toNativeSeparators(first));
        check(!first.isEmpty() && !samePath(first, here), "the first row is not a folder elsewhere");
        if (ok) {
            grab(u"dialog-letters-open.png"_s);
            if (inBar()) // checked again just before the key: only into our own window
                pressKey('A');
            const bool went = waitFor([&] {
                return !window->isActive() && inFront(dialog) && samePath(QString::fromStdWString(filedialog::currentFolder(dialog)), first);
            }, 6000);
            part.insert(u"dialog_went_there"_s, went);
            part.insert(u"dialog_folder"_s, QString::fromStdWString(filedialog::currentFolder(dialog)));
            const QString name = fileNameBox(dialog);
            part.insert(u"file_name_box"_s, name);
            check(went, "A did not take the dialog to the first row's folder");
            check(name.compare(u"a"_s, Qt::CaseInsensitive) != 0, "the A went into the dialog's file name box");
        }
        part.insert(u"key_left_down"_s, keysOrButtonsDown());
        check(!keysOrButtonsDown(), "a key is left down after the letter");
        report.insert(u"letter"_s, part);
    }

    // 3. Esc.
    if (ok && doubleCtrl) {
        QJsonObject part;
        const QString before = QString::fromStdWString(filedialog::currentFolder(dialog));
        check(inWithLetters(part), "in again, no letters");
        if (ok && inBar())
            pressKey(VK_ESCAPE);
        part.insert(u"dialog_in_front"_s, waitFor([&] { return inFront(dialog) && !window->isActive(); }, 3000));
        pump(600); // an Esc that went on would close it now
        part.insert(u"dialog_still_open"_s, ::IsWindow(dialog) && ::IsWindowVisible(dialog));
        part.insert(u"folder_kept"_s, samePath(QString::fromStdWString(filedialog::currentFolder(dialog)), before));
        check(part.value(u"dialog_in_front"_s).toBool(), "Esc did not give the dialog the keyboard back");
        check(part.value(u"dialog_still_open"_s).toBool(), "Esc closed the dialog");
        check(part.value(u"folder_kept"_s).toBool(), "Esc took the dialog elsewhere");
        check(!keysOrButtonsDown(), "a key is left down after Esc");
        report.insert(u"escape"_s, part);
    }

    // 4. Ctrl+G (--jump-round; GitHub #553, #561), asked as its hotkey asks
    // (DialogJump::jump), with two File Explorer windows of the probe's own:
    // <dir> in the one used last, <dir>\elsewhere in the one before it. The
    // first press goes to <dir>, the next to <dir>\elsewhere; taken back to
    // here\ as its user would, the dialog goes to <dir> again; and so it
    // does with <dir>'s window minimized, behind the other one.
    if (ok && args.contains(u"--jump-round"_s)) {
        QJsonObject part;
        DialogJump* jump = CommandHotkeyProbe::dialogJump(app);
        check(jump, "file dialogs are not followed");
        const QString root = files.absolutePath();
        const QString elsewhere = files.filePath(u"elsewhere"_s);
        const auto tabShowing = [](const QString& folder) {
            for (HWND frame = ::FindWindowExW(nullptr, nullptr, L"CabinetWClass", nullptr); frame;
                frame = ::FindWindowExW(nullptr, frame, L"CabinetWClass", nullptr)) {
                for (HWND tab = ::FindWindowExW(frame, nullptr, L"ShellTabWindowClass", nullptr); tab;
                    tab = ::FindWindowExW(frame, tab, L"ShellTabWindowClass", nullptr)) {
                    if (samePath(QString::fromStdWString(filemanager::explorerFolder(tab)), folder))
                        return tab;
                }
            }
            return HWND {};
        };
        std::vector<HWND> tabs;
        const auto closeTabs = qScopeGuard([&tabs] {
            for (const HWND tab : tabs) { // Explorer's own "close tab"; the window goes with its last one
                DWORD_PTR result = 0;
                if (::IsWindow(tab))
                    ::SendMessageTimeoutW(tab, WM_COMMAND, 0xA021, 1, SMTO_ABORTIFHUNG, 2000, &result);
            }
        });
        const auto open = [&](const QString& folder) {
            HWND tab = nullptr;
            // /n: a window of its own (Explorer may open a folder as a tab of one it has).
            if (ok && QProcess::startDetached(u"explorer.exe"_s, {u"/n,"_s + QDir::toNativeSeparators(folder)})
                && waitFor([&] { return (tab = tabShowing(folder)) != nullptr; }, 10'000))
                tabs.push_back(tab);
            check(tab, "a File Explorer window of the probe's did not open");
            const HWND frame = tab ? ::GetAncestor(tab, GA_ROOT) : nullptr;
            if (frame) { // in front, as its user would have it: the one used last
                bringToFront(frame);
                check(waitFor([&] { return inFront(frame); }, 5000), "the File Explorer window did not come to the front");
                pump(300);
            }
            return frame;
        };
        const auto zOrder = [](HWND wanted) {
            int at = 0;
            for (HWND w = ::GetTopWindow(nullptr); w; w = ::GetWindow(w, GW_HWNDNEXT), ++at) {
                if (w == wanted)
                    return at;
            }
            return -1;
        };
        const HWND elsewhereWindow = open(elsewhere);
        part.insert(u"used_after_first_window"_s, filemanager::usedLast() == elsewhereWindow);
        const HWND rootWindow = open(root);
        part.insert(u"used_after_second_window"_s, filemanager::usedLast() == rootWindow);
        check(rootWindow && elsewhereWindow && rootWindow != elsewhereWindow, "File Explorer did not open two windows");
        const auto at = [&] { return QString::fromStdWString(filedialog::currentFolder(dialog)); };
        const auto dialogInFront = [&] {
            bringToFront(dialog);
            return waitFor([&] { return inFront(dialog) && jump->dialog() == dialog; }, 5000);
        };
        QJsonArray presses;
        const auto pressed = [&](const QString& wanted) {
            // What the file managers tell now, the dialog's place before and after: the press in full.
            QJsonArray told;
            for (const filemanager::Folder& folder : filemanager::openFolders()) {
                if (told.size() < 3)
                    told.append(QString::fromStdWString(folder.path));
            }
            const QString from = at();
            QElapsedTimer took;
            took.start();
            jump->jump();
            const bool went = waitFor([&] { return samePath(at(), wanted); }, 6000);
            const qint64 ms = took.elapsed();
            pump(300); // the move noted
            const HWND used = filemanager::usedLast();
            presses.append(QJsonObject {{u"told"_s, told}, {u"from"_s, from}, {u"wanted"_s, wanted}, {u"at"_s, at()},
                {u"ms"_s, ms}, {u"followed"_s, jump->dialog() == dialog},
                {u"used"_s, used == rootWindow ? u"root"_s : used == elsewhereWindow ? u"elsewhere"_s : used ? u"another"_s : u"none"_s},
                {u"z"_s, QJsonArray {zOrder(dialog), zOrder(rootWindow), zOrder(elsewhereWindow)}},
                {u"front_of_root"_s, QString::fromStdWString(filemanager::frontFolder(rootWindow))},
                {u"front_of_elsewhere"_s, QString::fromStdWString(filemanager::frontFolder(elsewhereWindow))}});
            return went;
        };
        const auto takenBack = [&] { // as its user goes elsewhere in it
            return filedialog::goTo(dialog, QDir::toNativeSeparators(here).toStdWString())
                && waitFor([&] { return samePath(at(), here); }, 5000);
        };
        if (ok) {
            // As its user goes: from the dialog to <dir>'s window (a window
            // only opened is not always told as come to the front), and back.
            check(dialogInFront(), "the dialog did not come to the front");
            bringToFront(rootWindow);
            part.insert(u"window_used"_s,
                waitFor([&] { return inFront(rootWindow) && filemanager::usedLast() == rootWindow; }, 5000));
            check(dialogInFront(), "the dialog did not come back to the front");
            part.insert(u"taken_to_start"_s, ok && takenBack()); // wherever the parts before left it
            part.insert(u"first"_s, ok && pressed(root));
            part.insert(u"again"_s, ok && pressed(elsewhere));
            part.insert(u"taken_back"_s, ok && takenBack());
            part.insert(u"first_after_that"_s, ok && pressed(root));
            // #561: the window used last minimized, behind the other one.
            part.insert(u"taken_back_twice"_s, ok && takenBack());
            ::ShowWindow(rootWindow, SW_MINIMIZE);
            part.insert(u"minimized"_s, waitFor([&] { return ::IsIconic(rootWindow) != FALSE; }, 5000));
            check(dialogInFront(), "the dialog is not in front with the window minimized");
            part.insert(u"first_minimized"_s, ok && pressed(root));
            part.insert(u"again_minimized"_s, ok && pressed(elsewhere));
            part.insert(u"at"_s, at());
            for (const char* step : {"window_used", "taken_to_start", "first", "again", "taken_back", "first_after_that", "taken_back_twice", "minimized",
                     "first_minimized", "again_minimized"}) {
                if (!part.value(QLatin1StringView(step)).toBool()) {
                    ok = false;
                    std::fprintf(stderr, "dialog live: FAILED: Ctrl+G: %s (the dialog at %s)\n", step, qPrintable(at()));
                }
            }
        }
        part.insert(u"presses"_s, presses);
        report.insert(u"jump_round"_s, part);
    }

    // 5. An app's name finds its program (--app-program <name>
    // --app-program-file <its exe>; GitHub #569): the harness's dialog takes
    // programs (its file type has *.exe), as "Open with" > "Choose an app on
    // your PC" does. The name of an app installed here, typed in the bar, has
    // that program as its first row, tagged with what the app is called;
    // chosen, the dialog goes to the program's folder.
    if (ok && args.contains(u"--app-program"_s)) {
        QJsonObject part;
        const QString words = argAfter(args, u"--app-program"_s);
        const QString program = QDir::toNativeSeparators(argAfter(args, u"--app-program-file"_s));
        check(QFileInfo(program).isFile(), "the app's program given is no file");
        part.insert(u"dialog_type"_s, QString::fromStdWString(filedialog::fileType(dialog)));
        waitForQuietInput();
        if (!inFront(dialog))
            bringToFront(dialog);
        CommandHotkeyProbe::setDialogLettersOnOpen(app, false);
        bar->toggleFocus();
        check(waitFor(inBar, 3000), "the bar did not take the keyboard for the app's name");
        QElapsedTimer asked;
        const auto first = [&] { return bar->results()->rowCount() > 0 ? bar->results()->pathAt(0) : QString(); };
        const bool found = waitFor([&] { // asked again now and then: the apps are listed in the background
            if (!asked.isValid() || asked.elapsed() > 1500) {
                bar->setQuery({});
                pump(50);
                bar->setQuery(words);
                asked.start();
            }
            return samePath(first(), program);
        }, 15'000);
        part.insert(u"typed"_s, words);
        part.insert(u"first_row"_s, first());
        part.insert(u"first_tag"_s, bar->tags().value(0));
        part.insert(u"rows"_s, bar->rows());
        check(found, "the app's program is not the first row (see dialog-live.json)");
        check(!found || (!bar->tags().value(0).isEmpty() && bar->appPrograms() >= 1), "the program's row does not say which app it is");
        if (found) {
            grab(u"dialog-app-program.png"_s);
            bar->choose(0);
            const QString folder = QFileInfo(program).absolutePath();
            const bool there = waitFor([&] {
                return !::IsWindow(dialog) || samePath(QString::fromStdWString(filedialog::currentFolder(dialog)), folder);
            }, 5000);
            part.insert(u"dialog_still_open"_s, ::IsWindow(dialog) != FALSE);
            part.insert(u"dialog_at"_s, ::IsWindow(dialog) ? QString::fromStdWString(filedialog::currentFolder(dialog)) : QString());
            check(there, "choosing the row did not take the dialog to the program's folder");
        }
        CommandHotkeyProbe::setDialogLettersOnOpen(app, true);
        report.insert(u"app_program"_s, part);
    }

    const auto click = [] {
        leftButton(true);
        pump(40);
        leftButton(false);
    };

    // 6. Typing in the dialog's file list (--type-round; GitHub #686): the keys
    // go into the bar, the dialog's folder first; Esc twice goes back to the
    // list; typing again starts afresh; typed in the file name box, they stay
    // there. Digits: in an input method's Chinese mode too they go as typed.
    if (ok && args.contains(u"--type-round"_s)) {
        QJsonObject part;
        bar->setQuery({});
        CommandHotkeyProbe::setDialogLettersOnOpen(app, false);
        const HWND view = dialogFileList(dialog);
        check(view, "the dialog's file list was not found");
        const auto listFocused = [&] {
            GUITHREADINFO info {sizeof info};
            return ::GetGUIThreadInfo(::GetWindowThreadProcessId(dialog, nullptr), &info) && info.hwndFocus
                && folderview::inShellView(info.hwndFocus);
        };
        // Typed on as a hand does: the first key starts it, the rest follow it
        // into the bar as it takes the keyboard.
        const auto type = [&](const char* keys) {
            for (const char* key = keys; *key; ++key) {
                pressKey(static_cast<WORD>(*key));
                pump(30);
            }
        };
        if (view) {
            waitForQuietInput();
            if (!inFront(dialog))
                bringToFront(dialog);
            RECT r {};
            ::GetWindowRect(view, &r);
            moveTo({r.right - 40, r.bottom - 30}); // its blank space
            pump(100);
            click();
        }
        check(waitFor([&] { return inFront(dialog) && listFocused(); }, 3000), "the file list did not take the focus");
        pump(500);
        const QString nameBefore = fileNameBox(dialog);
        if (ok && listFocused())
            type("2068");
        const bool typed = waitFor([&] { return inBar() && bar->query() == u"2068"_s; }, 4000);
        part.insert(u"typed"_s, typed);
        part.insert(u"query"_s, bar->query());
        part.insert(u"input_method"_s, inputMethodOf(barWindow));
        check(typed, "the keys typed in the file list did not reach the bar");
        const QString typedFile = files.filePath(kTypedFile);
        const bool found = waitFor(
            [&] { return bar->results()->rowCount() > 0 && samePath(bar->results()->pathAt(0), typedFile); }, 8000);
        part.insert(u"first_row"_s, bar->results()->rowCount() > 0 ? bar->results()->pathAt(0) : QString());
        part.insert(u"rows"_s, bar->rows());
        check(found, "the file of the dialog's folder is not first");
        part.insert(u"name_box"_s, fileNameBox(dialog));
        check(fileNameBox(dialog) == nameBefore, "a key typed in the list went into the file name box");
        if (found)
            grab(u"dialog-typed.png"_s);
        if (inBar())
            pressKey(VK_ESCAPE);
        check(waitFor([&] { return bar->query().isEmpty(); }, 2000), "Esc did not clear the words");
        if (inBar())
            pressKey(VK_ESCAPE);
        check(waitFor([&] { return inFront(dialog) && !window->isActive() && listFocused(); }, 3000),
            "Esc did not go back to the file list");
        pump(500);
        if (ok && inFront(dialog) && listFocused())
            type("20");
        const bool again = waitFor([&] { return inBar() && bar->query() == u"20"_s; }, 4000);
        part.insert(u"typed_again"_s, again);
        part.insert(u"query_again"_s, bar->query());
        check(again, "typing again did not start afresh");
        for (int i = 0; i < 2 && inBar(); ++i) {
            pressKey(VK_ESCAPE);
            pump(250);
        }
        check(waitFor([&] { return inFront(dialog) && !window->isActive(); }, 3000), "Esc did not give the dialog the keys back");
        if (const HWND nameBox = ::GetDlgItem(dialog, 0x47C); ok && nameBox) {
            RECT r {};
            ::GetWindowRect(nameBox, &r);
            moveTo({(r.left + r.right) / 2, (r.top + r.bottom) / 2});
            pump(100);
            click();
            pump(400);
            if (inFront(dialog))
                type("77");
            pump(600);
            // The box's own edit: the ComboBoxEx32 around it tells no text.
            const auto typedThere = [&] {
                GUITHREADINFO info {sizeof info};
                wchar_t text[MAX_PATH] {};
                if (::GetGUIThreadInfo(::GetWindowThreadProcessId(dialog, nullptr), &info) && info.hwndFocus
                    && ::IsChild(nameBox, info.hwndFocus))
                    ::SendMessageTimeoutW(info.hwndFocus, WM_GETTEXT, MAX_PATH, reinterpret_cast<LPARAM>(text),
                        SMTO_ABORTIFHUNG, 1000, nullptr);
                return QString::fromWCharArray(text);
            };
            part.insert(u"name_box_typed"_s, typedThere());
            part.insert(u"bar_stayed_out"_s, !window->isActive());
            check(!window->isActive() && typedThere().contains(u"77"_s), "keys typed in the file name box went to the bar");
        }
        part.insert(u"key_left_down"_s, keysOrButtonsDown());
        check(!keysOrButtonsDown(), "a key is left down after typing");
        CommandHotkeyProbe::setDialogLettersOnOpen(app, true);
        report.insert(u"type_round"_s, part);
    }

    // 7. Beside an Open dialog, a file used lately is listed itself (GitHub
    // #686; --recent-round, run with WINSHUN_RECENT=own: the probe's history
    // alone, not the user's Windows list): one picked through the bar, then
    // the Recent view.
    if (ok && args.contains(u"--recent-round"_s)) {
        QJsonObject part;
        check(qEnvironmentVariable("WINSHUN_RECENT") == u"own"_s, "--recent-round reads the user's recent files without WINSHUN_RECENT=own");
        const QString typedFile = QDir::toNativeSeparators(files.filePath(kTypedFile));
        CommandHotkeyProbe::setDialogLettersOnOpen(app, false);
        bar->setSuggestionSources({false, false, false, true}); // after: that applies the settings' again
        waitForQuietInput();
        if (!inFront(dialog))
            bringToFront(dialog);
        bar->toggleFocus();
        check(ok && waitFor(inBar, 3000), "the bar did not take the keyboard for the recent files");
        bar->setQuery(u"2068"_s);
        const bool found = waitFor(
            [&] { return bar->results()->rowCount() > 0 && samePath(bar->results()->pathAt(0), typedFile); }, 8000);
        check(found, "the file to pick was not found");
        if (found)
            bar->choose(0); // as Ctrl+Enter: the dialog goes there, the name in its box
        check(waitFor([&] { return inFront(dialog) && !window->isActive(); }, 3000), "the dialog did not come back");
        pump(1000);
        bar->toggleFocus();
        check(waitFor(inBar, 3000), "the bar did not take the keyboard again");
        bar->toggleQuickView(DialogBar::RecentView);
        const auto listed = [&](const QString& path, bool folder) {
            for (int at = 0; at < bar->results()->rowCount(); ++at) {
                const SearchResult* row = bar->results()->at(at);
                if (row && samePath(row->path, path))
                    return row->isDir == folder;
            }
            return false;
        };
        const QString itsFolder = QDir::toNativeSeparators(QFileInfo(typedFile).absolutePath());
        check(waitFor([&] { return listed(itsFolder, true); }, 5000) && !listed(typedFile, false),
            "the Recent view does not show the file's folder, folders alone");
        bar->setRecentGroup(u"files"_s); // the 文件 pill
        const bool file = waitFor([&] { return listed(typedFile, false); }, 5000);
        part.insert(u"file_listed"_s, file);
        QJsonArray rows;
        for (int at = 0; at < bar->results()->rowCount(); ++at) {
            if (const SearchResult* row = bar->results()->at(at))
                rows.append(QJsonObject {{u"path"_s, row->path}, {u"folder"_s, row->isDir}});
        }
        part.insert(u"rows"_s, rows);
        check(file, "the file just picked is not in the Recent view as a file");
        if (file)
            grab(u"dialog-recent.png"_s);
        bar->back();
        CommandHotkeyProbe::setDialogLettersOnOpen(app, true);
        report.insert(u"recent_round"_s, part);
    }

    // 8. The pointer resting on the bar (--hover-round; GitHub #686): the list
    // up without the keyboard, gone as the pointer leaves; the Favorites
    // button's view likewise, kept by a click on it; a click on a row goes
    // there. The bar on the right of the dialog: the user's own Win顺 has its
    // bar under it.
    if (ok && args.contains(u"--hover-round"_s)) {
        QJsonObject part;
        bar->setQuery({});
        bar->setPlace(u"right"_s);
        bar->setHover(true);
        waitForQuietInput();
        if (!inFront(dialog))
            bringToFront(dialog);
        check(waitFor([&] { return inFront(dialog) && !window->isActive() && bar->isShown(); }, 3000),
            "the dialog did not come back with its bar");
        pump(800);
        barWindow = reinterpret_cast<HWND>(window->winId());
        const auto physical = [&](const QString& name, qreal dy = -1) -> POINT {
            auto* item = window->findChild<QQuickItem*>(name);
            RECT r {};
            ::GetWindowRect(barWindow, &r);
            if (!item)
                return {r.left, r.top};
            const QPointF at = item->mapToScene(QPointF(item->width() / 2, dy >= 0 ? dy : item->height() / 2));
            const qreal dpr = window->devicePixelRatio();
            return {r.left + qRound(at.x() * dpr), r.top + qRound(at.y() * dpr)};
        };
        RECT frame {};
        ::GetWindowRect(dialog, &frame);
        const POINT away {(frame.left + frame.right) / 2, frame.top + 12}; // the dialog's title bar
        const auto rest = [&](POINT at) {
            moveTo(away);
            pump(100);
            moveTo({at.x - 6, at.y});
            pump(40);
            moveTo(at);
        };
        rest(physical(u"dialogSearchField"_s));
        const bool up = waitFor([&] { return bar->peeking() && bar->rows() > 0; }, 3000);
        part.insert(u"box_opens"_s, up);
        part.insert(u"dialog_keeps_keys"_s, inFront(dialog) && !window->isActive());
        check(up && inFront(dialog) && !window->isActive(), "resting on the box did not open the list without the keyboard");
        if (up) {
            grab(u"dialog-hover-box.png"_s);
            moveTo(physical(u"dialogResults"_s, bar->rowHeight() / 2 + 4)); // its first row
            pump(700);
            part.insert(u"stays_over_list"_s, bar->peeking());
            check(bar->peeking(), "the list closed under the pointer");
        }
        moveTo(away);
        const bool closed = waitFor([&] { return !bar->peeking() && bar->rows() == 0; }, 2000);
        part.insert(u"closes_on_leaving"_s, closed);
        check(closed, "the list stayed after the pointer left");
        pump(300);
        const POINT favorites = physical(u"dialogFavoritesButton"_s);
        rest(favorites);
        const bool view = waitFor(
            [&] { return bar->peeking() && bar->quickView() == DialogBar::FavoritesView && bar->rows() > 0; }, 3000);
        part.insert(u"favorites_opens"_s, view);
        check(view, "resting on the Favorites button did not open its view");
        if (view) {
            grab(u"dialog-hover-favorites.png"_s);
            moveTo(favorites);
            pump(100);
            click();
            const bool kept = waitFor(
                [&] { return inBar() && bar->quickView() == DialogBar::FavoritesView && bar->rows() > 0; }, 3000);
            pump(400);
            part.insert(u"click_keeps_view"_s, kept && bar->quickView() == DialogBar::FavoritesView);
            check(kept && bar->quickView() == DialogBar::FavoritesView, "the click on Favorites closed the view hover put up");
            bar->back();
            check(waitFor([&] { return inFront(dialog) && !window->isActive(); }, 3000), "the dialog did not come back");
        }
        moveTo(away);
        pump(600);
        rest(physical(u"dialogSearchField"_s));
        if (ok && waitFor([&] { return bar->peeking() && bar->rows() > 0; }, 3000)) {
            const QString wanted = bar->results()->pathAt(0);
            moveTo(physical(u"dialogResults"_s, bar->rowHeight() / 2 + 4));
            pump(300);
            click();
            const bool went = waitFor([&] {
                return inFront(dialog) && samePath(QString::fromStdWString(filedialog::currentFolder(dialog)), wanted);
            }, 6000);
            part.insert(u"row_click_goes"_s, went);
            part.insert(u"row_clicked"_s, QDir::toNativeSeparators(wanted));
            part.insert(u"dialog_at"_s, QString::fromStdWString(filedialog::currentFolder(dialog)));
            check(went, "the row clicked while hover had the list up did not take the dialog there");
        } else {
            check(false, "resting on the box again did not open the list");
        }
        moveTo(away);
        part.insert(u"key_left_down"_s, keysOrButtonsDown());
        check(!keysOrButtonsDown(), "a button is left down after hovering");
        bar->setHover(false);
        bar->setPlace(u"auto"_s);
        report.insert(u"hover_round"_s, part);
    }

    report.insert(u"passed"_s, ok);
    QFile file(output.filePath(u"dialog-live.json"_s));
    const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
    std::fprintf(stderr, "dialog live: %s\n", ok ? "passed" : "FAILED");
    return ok && saved;
}

namespace {
// Where a hand presses `path`'s item in File Explorer's window `explorer`
// to drag it (physical pixels), by UI Automation: the item's clickable
// point, else the middle of its name.
std::optional<POINT> itemPoint(HWND explorer, const QString& path)
{
    using Microsoft::WRL::ComPtr;
    SHFILEINFOW info {};
    if (!::SHGetFileInfoW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(path).utf16()), 0, &info, sizeof info,
            SHGFI_DISPLAYNAME))
        return std::nullopt;
    ComPtr<IUIAutomation> automation;
    ComPtr<IUIAutomationElement> root;
    if (FAILED(::CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))
        || FAILED(automation->ElementFromHandle(explorer, &root)) || !root)
        return std::nullopt;
    VARIANT name {};
    name.vt = VT_BSTR;
    name.bstrVal = ::SysAllocString(info.szDisplayName);
    VARIANT type {};
    type.vt = VT_I4;
    type.lVal = UIA_ListItemControlTypeId;
    ComPtr<IUIAutomationCondition> named, listItem, both;
    ComPtr<IUIAutomationElement> item;
    const bool found = SUCCEEDED(automation->CreatePropertyCondition(UIA_NamePropertyId, name, &named))
        && SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &listItem))
        && SUCCEEDED(automation->CreateAndCondition(named.Get(), listItem.Get(), &both))
        && SUCCEEDED(root->FindFirst(TreeScope_Descendants, both.Get(), &item)) && item;
    ::VariantClear(&name);
    if (!found)
        return std::nullopt;
    POINT at {};
    BOOL clickable = FALSE;
    if (SUCCEEDED(item->GetClickablePoint(&at, &clickable)) && clickable)
        return at;
    RECT box {};
    if (FAILED(item->get_CurrentBoundingRectangle(&box)) || box.right <= box.left)
        return std::nullopt;
    return POINT {(box.left + box.right) / 2, (box.top + box.bottom) / 2};
}

// The pointer to `pt` (physical) as a mouse moves it: SendInput, absolute
// over the whole desktop.
void moveTo(POINT pt)
{
    const int left = ::GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int top = ::GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int width = std::max(2, ::GetSystemMetrics(SM_CXVIRTUALSCREEN));
    const int height = std::max(2, ::GetSystemMetrics(SM_CYVIRTUALSCREEN));
    INPUT input {};
    input.type = INPUT_MOUSE;
    input.mi.dx = ::MulDiv(pt.x - left, 65535, width - 1);
    input.mi.dy = ::MulDiv(pt.y - top, 65535, height - 1);
    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    ::SendInput(1, &input, sizeof input);
}

void leftButton(bool down)
{
    INPUT input {};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    ::SendInput(1, &input, sizeof input);
}

POINT cursor()
{
    POINT pt {};
    ::GetPhysicalCursorPos(&pt);
    return pt;
}

bool closeTo(POINT a, POINT b, int pixels)
{
    return std::abs(a.x - b.x) <= pixels && std::abs(a.y - b.y) <= pixels;
}

// The key under Esc (scan code 0x29) as a keyboard sends it, by the layout of
// the program in front.
void dragKey(bool down)
{
    const HKL layout = ::GetKeyboardLayout(::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr));
    INPUT key {};
    key.type = INPUT_KEYBOARD;
    key.ki.wVk = static_cast<WORD>(::MapVirtualKeyExW(0x29, MAPVK_VSC_TO_VK, layout));
    key.ki.wScan = 0x29;
    key.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    ::SendInput(1, &key, sizeof key);
}

void pressDragKey()
{
    dragKey(true);
    dragKey(false);
}

// An OLE drag under way in `window`'s thread: it holds the mouse with OLE's window.
bool oleDragIn(HWND window)
{
    GUITHREADINFO info {sizeof info};
    if (!window || !::GetGUIThreadInfo(::GetWindowThreadProcessId(window, nullptr), &info) || !info.hwndCapture)
        return false;
    wchar_t name[32] {};
    ::GetClassNameW(info.hwndCapture, name, 32);
    return std::wcscmp(name, L"CLIPBRDWNDCLASS") == 0;
}
} // namespace

bool seedDropPieLive(const QString& dataDir, const QStringList& args)
{
    FavoriteList folders;
    for (const QString& folder : argAfter(args, u"--pie-folders"_s).split(u';', Qt::SkipEmptyParts)) {
        if (!QFileInfo(folder).isDir())
            return false;
        folders.push_back(folderFavorite(folder));
    }
    return !folders.empty() && writeFavorites(dataDir, folders);
}

// --probe-runtime <folder> --drop-pie-live-check --explorer-window <hwnd>
//     --drag-file <path> --pie-folders <a;b> [--press-at <x>,<y>]
// 拖放圆盘's 收藏 (GitHub #505) by a real drag: <path>, alone in its folder,
// pressed in File Explorer's window <hwnd> (of that folder) and dragged as a
// mouse drags (SendInput), the key under Esc pressed, the pointer taken to
// 收藏 and let go: it is a favorite, the file where it was. Pressed again
// and held still, the key pressed with no drag begun: Win顺 begins the drag
// itself, 收藏 is filled: let go, it is taken out. With more than eight
// folders, a third drag with the key held down, repeating as a keyboard
// does: the pie comes once and stays. Whatever fails while the
// button is down, Esc ends the drag before the button goes up: nothing is
// ever dropped anywhere else. Into drop-pie-live.json, with a picture.
// <hwnd> may be another file manager's window (Directory Opus's lister);
// one that does not tell of its items through UI Automation is pressed at
// --press-at (physical pixels, on the file's item).
bool checkDropPieLive(App& app, const QStringList& args, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "drop pie live: FAILED: %s\n", what);
        }
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(20);
        return done();
    };
    const auto explorer = reinterpret_cast<HWND>(argAfter(args, u"--explorer-window"_s).toULongLong());
    const QString file = QDir::toNativeSeparators(QDir::cleanPath(argAfter(args, u"--drag-file"_s)));
    const QDir folder = QFileInfo(file).absoluteDir();
    const QStringList held = folder.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    check(explorer && ::IsWindow(explorer), "no file manager window given");
    std::optional<POINT> pressAt;
    if (const QStringList xy = argAfter(args, u"--press-at"_s).split(u',', Qt::SkipEmptyParts); xy.size() == 2)
        pressAt = POINT {xy[0].toInt(), xy[1].toInt()};
    check(QFileInfo(file).isFile() && held == QStringList {QFileInfo(file).fileName()}, "the file is not alone in its folder");
    check(!::GetSystemMetrics(SM_SWAPBUTTON), "the mouse's buttons are swapped: not tried");
    DropPie* pie = CommandHotkeyProbe::dropPie(app);
    QQuickWindow* pieWindow = CommandHotkeyProbe::dropPieWindow(app);
    check(pie && pieWindow, "the drop pie was not made");
    if (ok)
        check(waitFor([&] { return pie->dropReady(); }, 5000), "the drop pie took no drop site");
    const Favorites& favorites = CommandHotkeyProbe::favorites(app);

    // One drag to 收藏 and let go there; `filled`: whether it should show the
    // file as a favorite already. `heldStill`: the key comes with the file
    // pressed and not moved, and the drag is Win顺's to begin.
    const auto dragToStar = [&](QJsonObject& part, bool filled, bool heldStill, const QString& picture, bool keyHeld = false) {
        waitForQuietInput();
        bringToFront(explorer);
        const bool front = waitFor([&] { return inFront(explorer); }, 3000);
        part.insert(u"explorer_in_front"_s, front);
        check(front, "the file manager did not come to the front");
        const std::optional<POINT> at = !front ? std::nullopt : pressAt ? pressAt : itemPoint(explorer, file);
        check(at.has_value(), "the file's item not found in the file manager");
        if (!ok)
            return;
        const POINT from = *at;
        const HWND view = ::WindowFromPoint(from);
        check(::GetAncestor(view, GA_ROOT) == explorer, "something covers the file's item");
        if (!ok)
            return;
        moveTo(from);
        pump(120);
        check(closeTo(cursor(), from, 2) && inFront(explorer) && !keysOrButtonsDown(), "the pointer did not stay on the item");
        if (!ok)
            return;
        leftButton(true);
        bool down = true;
        // However this goes: Esc ends a drag still under way, then the button goes up.
        const auto letGo = qScopeGuard([&] {
            if (!down)
                return;
            if (oleDragIn(view))
                pressKey(VK_ESCAPE);
            pump(200);
            leftButton(false);
            pump(300);
        });
        part.insert(u"held_still"_s, heldStill);
        part.insert(u"pressed_on"_s, QString::fromStdWString(folderview::classChain(view)));
        if (heldStill) {
            pump(300); // held, as a hand rests on a file before the key
            const bool still = !oleDragIn(view) && closeTo(cursor(), from, 2);
            check(still, "the file held still is being dragged already");
            if (!ok)
                return;
            pressDragKey();
        } else {
            for (int step = 1; step <= 10; ++step) { // past the drag rectangle, as a hand starts a drag
                moveTo({from.x + step * 4, from.y + step * 2});
                pump(25);
            }
        }
        const bool dragging = waitFor([&] { return oleDragIn(view); }, 2000);
        part.insert(u"drag_under_way"_s, dragging);
        check(dragging, heldStill ? "the key on a file held still began no drag" : "the file manager did not start dragging the file");
        if (!ok)
            return;
        if (keyHeld) {
            pump(150);
            int shown = 0;
            const auto counting = QObject::connect(pieWindow, &QWindow::visibleChanged, pieWindow, [&](bool on) { shown += on; });
            const POINT rest = cursor();
            dragKey(true);
            for (int ms = 0; ms < 1500; ms += 33) { // the keyboard delay, then 30 a second
                if (ms >= 495)
                    dragKey(true);
                moveTo({rest.x + (ms / 33 % 2), rest.y});
                pump(33);
            }
            dragKey(false);
            pump(100);
            QObject::disconnect(counting);
            part.insert(u"times_shown"_s, shown);
            check(pie->pageCount() > 1, "one page of folders: the pie holds no Tab, nothing shown of a held key");
            check(shown == 1 && pie->revealed(), "its key held down, the pie did not come once and stay");
            return; // the guard ends the drag
        }
        if (!heldStill) {
            pump(150);
            pressDragKey();
        } else {
            pump(150); // the pointer put back where it was pressed
        }
        const POINT rest = cursor();
        int wiggle = 0;
        // OLE asks the window under the pointer as it moves: the pie's, now there.
        const bool revealed = waitFor([&] {
            if (++wiggle % 3 == 0)
                moveTo({rest.x + (wiggle / 3 % 2), rest.y});
            return pie->revealed();
        }, 3000);
        part.insert(u"pie_revealed"_s, revealed);
        check(revealed, "the key under Esc brought no pie");
        if (!ok)
            return;
        part.insert(u"chips"_s, pie->property("sectors").toList().size());
        RECT placed {};
        ::GetWindowRect(reinterpret_cast<HWND>(pieWindow->winId()), &placed);
        const qreal dpr = pieWindow->devicePixelRatio();
        const QPointF star = pie->starRect().center();
        const POINT to {placed.left + static_cast<LONG>(std::lround(star.x() * dpr)),
            placed.top + static_cast<LONG>(std::lround(star.y() * dpr))};
        const POINT start = cursor();
        for (int step = 1; step <= 8; ++step) {
            moveTo({start.x + (to.x - start.x) * step / 8, start.y + (to.y - start.y) * step / 8});
            pump(30);
        }
        wiggle = 0;
        const bool onStar = waitFor([&] {
            if (++wiggle % 3 == 0)
                moveTo({to.x + (wiggle / 3 % 2), to.y});
            return pie->onStar();
        }, 2000);
        part.insert(u"on_star"_s, onStar);
        part.insert(u"star_text"_s, pie->starText());
        part.insert(u"star_filled"_s, pie->starFilled());
        part.insert(u"status"_s, pie->statusVerb());
        check(onStar, "the pointer is not on 收藏");
        check(pie->starFilled() == filled, "收藏 does not show whether the file is a favorite");
        check(!pie->starDisabled(), "收藏 refuses the file");
        if (!picture.isEmpty() && onStar) {
            pump(250); // its look on the pointer settled
            const QPointF centre = pie->centre();
            const QRectF area(QPointF(centre.x() - 300, centre.y() - 250), QPointF(centre.x() + 300, pie->starRect().bottom() + 24));
            saveDrawn(pieWindow, output.filePath(picture),
                QRect(QPointF(area.topLeft() * dpr).toPoint(), QPointF(area.bottomRight() * dpr).toPoint()));
        }
        if (!ok || !closeTo(cursor(), to, 3) || !pie->onStar())
            return; // the guard ends the drag
        leftButton(false);
        down = false;
        const bool changed = waitFor([&] { return favorites.contains(file) != filled; }, 4000);
        part.insert(u"favorites_changed"_s, changed);
        part.insert(u"confirming"_s, pie->confirming());
        check(changed, filled ? "let go on 收藏, the file is still a favorite" : "let go on 收藏, the file is not a favorite");
        part.insert(u"pie_gone"_s, waitFor([&] { return !pie->revealed(); }, 3000));
    };

    if (ok) {
        QJsonObject part;
        check(!favorites.contains(file), "the file is a favorite before the drag");
        dragToStar(part, false, false, u"drop-pie-star.png"_s);
        report.insert(u"add"_s, part);
    }
    if (ok) {
        QJsonObject part;
        dragToStar(part, true, true, QString());
        report.insert(u"remove"_s, part);
    }
    if (ok && pie->pageCount() > 1) {
        QJsonObject part;
        dragToStar(part, false, false, QString(), true);
        report.insert(u"key_held"_s, part);
    }
    const QStringList after = folder.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    report.insert(u"folder_after"_s, QJsonArray::fromStringList(after));
    check(after == held && QFileInfo(file).isFile(), "the file's folder changed");
    report.insert(u"key_left_down"_s, keysOrButtonsDown());
    check(!keysOrButtonsDown(), "a key or a button is left down");
    report.insert(u"passed"_s, ok);
    QFile json(output.filePath(u"drop-pie-live.json"_s));
    const bool saved = json.open(QIODevice::WriteOnly) && json.write(QJsonDocument(report).toJson()) > 0;
    std::fprintf(stderr, "drop pie live: %s\n", ok ? "passed" : "FAILED");
    return ok && saved;
}

} // namespace ws::preview
