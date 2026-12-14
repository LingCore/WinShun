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

const QString kPlain = u"WinShun #408 粘贴为纯文本 plain"_s;
constexpr char kRichText[] = R"({\rtf1\ansi\deff0{\fonttbl{\f0 Arial;}}\f0\b RICH bold copy\b0\par})";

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

QString clipboardText(bool* rich)
{
    QString text;
    if (!openClipboard())
        return text;
    if (const HANDLE handle = ::GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* data = static_cast<const wchar_t*>(::GlobalLock(handle))) {
            text = QString::fromWCharArray(data);
            ::GlobalUnlock(handle);
        }
    }
    *rich = ::IsClipboardFormatAvailable(::RegisterClipboardFormatW(L"Rich Text Format"))
        || ::IsClipboardFormatAvailable(::RegisterClipboardFormatW(L"HTML Format"));
    ::CloseClipboard();
    return text;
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

bool pastePlainChordFree()
{
    return chordFree(kKey);
}

// --probe-runtime <folder> --paste-plain-check (WINSHUN_TEST_NO_CLIP_HISTORY set)
// The production App beside the Win顺 that runs, 粘贴为纯文本's hotkey set to
// Ctrl+Alt+Shift+F22 (free before it started, its own after). A rich copy is put
// on the clipboard: plain text and RTF that say different things, so that what
// lands shows which was pasted. A RichTextBox of another process is brought to
// the front and the chord pressed for real (SendInput, only while that box is
// in front). Passed: the box got the plain text, not the RTF, and the clipboard
// holds that plain text without its RTF. The clipboard as it was is saved first
// (every format that is memory) and put back after, marked as the test's copies
// are so that no history records it. Into paste-plain.json. Count Windows'
// clipboard history before and after (docs/validation/issue287-20261111/harness/history-count.ps1).
bool checkPastePlain(App&, const QStringList&, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "paste plain: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"paste-plain.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "paste plain: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    check(qEnvironmentVariableIsSet("WINSHUN_TEST_NO_CLIP_HISTORY"), "WINSHUN_TEST_NO_CLIP_HISTORY not set: the paste would be in the histories");
    pump(1500); // started, its hotkeys registered
    const bool ours = chordOurs(kKey);
    report.insert(u"hotkey_registered"_s, ours);
    check(ours, "the hotkey is not registered");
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

    bool changed = false; // the user's clipboard replaced: to be put back
    bool restored = false;
    if (ok) {
        changed = true;
        // A rich copy: its plain text and its RTF say different things.
        const std::wstring plain = kPlain.toStdWString();
        const QByteArray rtf(kRichText);
        check(putOnClipboard({{CF_UNICODETEXT, QByteArray(reinterpret_cast<const char*>(plain.c_str()),
                                    static_cast<qsizetype>((plain.size() + 1) * sizeof(wchar_t)))},
                  {::RegisterClipboardFormatW(L"Rich Text Format"), QByteArray(rtf.constData(), rtf.size() + 1)}}),
            "the rich copy could not be put on the clipboard");
        waitForQuietInput();
        bringToFront(target);
        pump(600);
        const bool front = inFront(target);
        report.insert(u"target_in_front"_s, front);
        check(front, "the target could not be brought to the front (no key sent)");
        if (ok && inFront(target)) // checked again just before the keys
            pressChord();
        limit.restart();
        while (ok && !QFile::exists(resultPath) && limit.elapsed() < 12'000)
            pump(100);
        pump(300);
        QFile result(resultPath);
        const QJsonObject got = result.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(result.readAll()).object() : QJsonObject();
        const QString text = got.value(u"text"_s).toString();
        const QString boxRtf = got.value(u"rtf"_s).toString();
        bool rich = true;
        const QString onClipboard = clipboardText(&rich);
        report.insert(u"target_text"_s, text);
        report.insert(u"target_bold"_s, boxRtf.contains(u"\\b "_s) || boxRtf.contains(u"\\b\\"_s));
        report.insert(u"clipboard_text"_s, onClipboard);
        report.insert(u"clipboard_rich"_s, rich);
        if (ok) {
            check(!got.isEmpty() && !got.value(u"timedOut"_s).toBool(), "nothing was pasted into the target");
            check(text == kPlain, "the target did not get the plain text");
            check(!text.contains(u"RICH"_s), "the RTF was pasted");
            check(onClipboard == kPlain && !rich, "the clipboard does not hold the plain text alone");
        }
        std::fprintf(stderr, "paste plain: target got \"%s\", clipboard \"%s\" %s\n", qPrintable(text), qPrintable(onClipboard),
            rich ? "(still rich)" : "(plain)");
        restored = putOnClipboard(before);
    }
    if (pid > 0) {
        if (const HANDLE process = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid))) {
            if (::WaitForSingleObject(process, 3000) == WAIT_TIMEOUT)
                ::TerminateProcess(process, 1);
            ::CloseHandle(process);
        }
    }
    if (changed && !restored)
        restored = putOnClipboard(before); // once more
    if (changed) {
        bool savedAgain = false;
        report.insert(u"clipboard_restored"_s, restored);
        report.insert(u"clipboard_formats_after"_s, static_cast<int>(saveClipboard(savedAgain).size())); // + the two marks
        check(restored, "the clipboard as it was could not be put back");
    }
    QFile::remove(scriptPath);
    return finish();
}

namespace {
constexpr UINT kEntryKey = VK_F20;
const QString kEntryText = u"WinShun 条目快捷键 entry hotkey 7731"_s;
const QString kNewerText = u"WinShun newer entry, not this one"_s;
} // namespace

bool entryHotkeyChordFree()
{
    return chordFree(kEntryKey);
}

bool seedEntryHotkey(const QString& clipboardFolder)
{
    ClipStore store(clipboardFolder);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!store.open(now))
        return false;
    ClipCapture entry;
    entry.text = kEntryText;
    entry.source = u"Entry hotkey probe"_s;
    const qint64 id = store.add(entry, now - 2000);
    ClipCapture newer = entry;
    newer.text = kNewerText;
    const bool seeded = id != 0 && store.add(newer, now - 1000) != 0 && store.setHotkey(id, QString(kEntryHotkeyProbeChord));
    store.flush();
    return seeded;
}

// What the App holds, for the check (a friend of App).
struct EntryHotkeyProbe {
    static const ClipStore& store(App& app) { return *app.m_clipStore; }
    static bool duplicatesKept(App& app) { return app.m_clipStore->keepsDuplicates(); }
};

// --probe-runtime <folder> --entry-hotkey-check (WINSHUN_TEST_NO_CLIP_HISTORY set)
// The production App beside the Win顺 that runs, its history seeded with two
// entries (seedEntryHotkey), the older one's own shortcut Ctrl+Alt+Shift+F20
// (free before it started, its own after: registered from the history at
// start) and 保留重复项 on. A text box of another process is brought to the
// front and the chord pressed for real (SendInput, only while that box is in
// front). Passed: the box got the older entry's words (not the newer one's),
// and the history still has two entries (a paste from it is no copy, even
// keeping duplicates) with the shortcut on the same one. The clipboard as it
// was is saved first and put back after, marked so that no history records it.
// Into entry-hotkey.json.
bool checkEntryHotkey(App& app, const QStringList&, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "entry hotkey: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"entry-hotkey.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "entry hotkey: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    check(qEnvironmentVariableIsSet("WINSHUN_TEST_NO_CLIP_HISTORY"), "WINSHUN_TEST_NO_CLIP_HISTORY not set: the paste would be in the histories");
    pump(1500); // started, its hotkeys registered
    const bool ours = chordOurs(kEntryKey);
    report.insert(u"hotkey_registered"_s, ours);
    check(ours, "the entry's hotkey is not registered");
    const bool duplicates = EntryHotkeyProbe::duplicatesKept(app);
    report.insert(u"duplicates_kept"_s, duplicates);
    check(duplicates, "保留重复项 is not on in the history");
    const auto entries = [&app] { return static_cast<int>(EntryHotkeyProbe::store(app).clips().size()); };
    report.insert(u"entries_before"_s, entries());
    check(entries() == 2, "the history is not the two seeded entries");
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

    bool changed = false; // the user's clipboard replaced: to be put back
    bool restored = false;
    if (ok) {
        changed = true;
        waitForQuietInput();
        bringToFront(target);
        pump(600);
        const bool front = inFront(target);
        report.insert(u"target_in_front"_s, front);
        check(front, "the target could not be brought to the front (no key sent)");
        if (ok && inFront(target)) // checked again just before the keys
            pressChord(kEntryKey);
        limit.restart();
        while (ok && !QFile::exists(resultPath) && limit.elapsed() < 12'000)
            pump(100);
        pump(800); // the paste's own clipboard change, read back by the history
        QFile result(resultPath);
        const QJsonObject got = result.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(result.readAll()).object() : QJsonObject();
        const QString text = got.value(u"text"_s).toString();
        report.insert(u"target_text"_s, text);
        report.insert(u"entries_after"_s, entries());
        const qint64 holder = EntryHotkeyProbe::store(app).hotkeyEntry(QString(kEntryHotkeyProbeChord));
        const Clip* entry = EntryHotkeyProbe::store(app).clip(holder);
        report.insert(u"hotkey_entry_text"_s, entry ? entry->text : QString());
        if (ok) {
            check(!got.isEmpty() && !got.value(u"timedOut"_s).toBool(), "nothing was pasted into the target");
            check(text == kEntryText, "the target did not get the entry's words");
            check(entries() == 2, "the paste added an entry to the history");
            check(entry && entry->text == kEntryText, "the shortcut is no longer on its entry");
        }
        std::fprintf(stderr, "entry hotkey: target got \"%s\", %d entries\n", qPrintable(text), entries());
        restored = putOnClipboard(before);
    }
    if (pid > 0) {
        if (const HANDLE process = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid))) {
            if (::WaitForSingleObject(process, 3000) == WAIT_TIMEOUT)
                ::TerminateProcess(process, 1);
            ::CloseHandle(process);
        }
    }
    if (changed && !restored)
        restored = putOnClipboard(before); // once more
    if (changed) {
        report.insert(u"clipboard_restored"_s, restored);
        check(restored, "the clipboard as it was could not be put back");
    }
    QFile::remove(scriptPath);
    return finish();
}

namespace {
const QString kRepeatedText = u"WinShun 保留重复项 duplicates 5524"_s;

// A copy as a program makes it, which only the Win顺 under test records
// (ClipboardWatcher::read's test copy; putOnClipboard keeps it from the rest).
bool copyAsProgram(const QString& text)
{
    const QByteArray words(reinterpret_cast<const char*>(text.utf16()), (text.size() + 1) * static_cast<qsizetype>(sizeof(char16_t)));
    return putOnClipboard({{CF_UNICODETEXT, words}, {::RegisterClipboardFormatW(L"WinShun.Test.Copy"), QByteArray(1, '\1')}});
}
} // namespace

// --probe-runtime <folder> --duplicates-check [--keep-place] (WINSHUN_TEST_NO_CLIP_HISTORY set)
// The production App beside the Win顺 that runs, 保留重复项 on (粘贴后保持位置
// too for --keep-place), its history seeded as for --entry-hotkey-check.
// On the real clipboard, read by the App's own watcher at the times they
// come: the same words copied, copied again over a second later (two
// entries), then written twice 150 ms apart (one more, not two: one copy of
// a program that writes twice). The older seeded entry is then pasted into a
// text box of another process by its shortcut, pressed for real (no entry
// added; on top unless its place is kept), and its words copied over a second
// after: an entry of its own on top either way, the pasted one still there.
// The clipboard as it was is put back, nothing of this in any other history.
// Into duplicates.json.
bool checkDuplicates(App& app, const QStringList& args, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "duplicates: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"duplicates.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "duplicates: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    const bool keepPlace = args.contains(u"--keep-place"_s);
    report.insert(u"keep_place"_s, keepPlace);
    check(qEnvironmentVariableIsSet("WINSHUN_TEST_NO_CLIP_HISTORY"), "WINSHUN_TEST_NO_CLIP_HISTORY not set: the copies would be in the histories");
    pump(1500); // started, its hotkeys registered
    check(chordOurs(kEntryKey), "the entry's hotkey is not registered");
    check(EntryHotkeyProbe::duplicatesKept(app), "保留重复项 is not on in the history");
    const ClipStore& store = EntryHotkeyProbe::store(app);
    check(store.keepsPlaceOnPaste() == keepPlace, "粘贴后保持位置 is not as asked");
    const auto entries = [&store] { return static_cast<int>(store.clips().size()); };
    const auto count = [&store](const QString& text) {
        return static_cast<int>(std::ranges::count(store.clips(), text, &Clip::text));
    };
    const auto top = [&store] { return store.clips().empty() ? QString() : store.clips().front().text; };
    // The seeded two, and what was on the clipboard as it started if it is recorded.
    const int seeded = entries();
    report.insert(u"entries_at_start"_s, seeded);
    check(seeded >= 2 && seeded <= 3 && count(kEntryText) == 1 && count(kRepeatedText) == 0, "the history is not the seeded entries");
    if (!ok)
        return finish();

    bool savedOk = false;
    const std::vector<Item> before = saveClipboard(savedOk);
    check(savedOk, "the clipboard could not be read to be put back");
    if (!ok)
        return finish();
    bool restored = false;
    const auto putBack = qScopeGuard([&] {
        if (!restored)
            putOnClipboard(before);
    });

    // Copied, and copied again over a second later: two entries.
    check(copyAsProgram(kRepeatedText), "the first copy could not be written");
    pump(1200);
    report.insert(u"after_first_copy"_s, count(kRepeatedText));
    check(count(kRepeatedText) == 1 && top() == kRepeatedText, "the first copy is not in the history");
    check(copyAsProgram(kRepeatedText), "the second copy could not be written");
    pump(1200);
    report.insert(u"after_second_copy"_s, count(kRepeatedText));
    check(count(kRepeatedText) == 2, "the same words copied twice running are not two entries");
    // Written twice at once: one copy.
    check(copyAsProgram(kRepeatedText), "the third copy could not be written");
    pump(150);
    check(copyAsProgram(kRepeatedText), "the third copy could not be written again");
    pump(1200);
    report.insert(u"after_double_write"_s, count(kRepeatedText));
    check(count(kRepeatedText) == 3, "a copy written twice at once is not one more entry");
    check(entries() == seeded + 3, "the history is not three entries more before the paste");
    if (!ok)
        return finish();

    // The older seeded entry pasted by its shortcut.
    const QString resultPath = output.filePath(u"target.json"_s);
    const QString scriptPath = output.filePath(u"target.ps1"_s);
    QFile::remove(resultPath);
    {
        QFile script(scriptPath);
        check(script.open(QIODevice::WriteOnly) && script.write(kTargetScript) > 0, "the target's script not written");
    }
    const auto scriptGone = qScopeGuard([&] { QFile::remove(scriptPath); });
    qint64 pid = 0;
    const bool started = ok && QProcess::startDetached(u"powershell.exe"_s,
        {u"-NoProfile"_s, u"-STA"_s, u"-ExecutionPolicy"_s, u"Bypass"_s, u"-File"_s, QDir::toNativeSeparators(scriptPath),
            QDir::toNativeSeparators(resultPath)}, {}, &pid);
    check(started, "the target did not start");
    const auto targetGone = qScopeGuard([&] {
        if (pid <= 0)
            return;
        if (const HANDLE process = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid))) {
            if (::WaitForSingleObject(process, 3000) == WAIT_TIMEOUT)
                ::TerminateProcess(process, 1);
            ::CloseHandle(process);
        }
    });
    HWND target = nullptr;
    QElapsedTimer limit;
    limit.start();
    while (started && !(target = findTarget(pid)) && limit.elapsed() < 20'000)
        pump(100);
    check(target, "the target's window never came");
    if (ok) {
        waitForQuietInput();
        bringToFront(target);
        pump(600);
        check(inFront(target), "the target could not be brought to the front (no key sent)");
        if (ok && inFront(target)) // checked again just before the keys
            pressChord(kEntryKey);
        limit.restart();
        while (ok && !QFile::exists(resultPath) && limit.elapsed() < 12'000)
            pump(100);
        pump(1200); // the paste's own clipboard change read back, and past the time of one copy
        QFile result(resultPath);
        const QJsonObject got = result.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(result.readAll()).object() : QJsonObject();
        report.insert(u"target_text"_s, got.value(u"text"_s).toString());
        report.insert(u"entries_after_paste"_s, entries());
        report.insert(u"top_after_paste"_s, top());
        if (ok) {
            check(got.value(u"text"_s).toString() == kEntryText, "the target did not get the entry's words");
            check(entries() == seeded + 3, "the paste added an entry to the history");
            check((top() == kEntryText) != keepPlace, keepPlace ? "the pasted entry left its place" : "the pasted entry is not on top");
        }
    }
    // What was pasted, copied after: an entry of its own, on top.
    if (ok) {
        check(copyAsProgram(kEntryText), "the copy after the paste could not be written");
        pump(1200);
        report.insert(u"pasted_words_entries"_s, count(kEntryText));
        report.insert(u"entries_after_copy"_s, entries());
        check(count(kEntryText) == 2, "what was pasted, copied again, is not an entry of its own");
        check(entries() == seeded + 4 && top() == kEntryText, "the copy after the paste is not on top");
    }
    restored = putOnClipboard(before) || putOnClipboard(before);
    report.insert(u"clipboard_restored"_s, restored);
    check(restored, "the clipboard as it was could not be put back");
    return finish();
}

namespace {
constexpr UINT kCommandKey = VK_F19;
constexpr UINT kCommandSpareKey = VK_F18; // of the command with no keyword: never registered
const QString kCommandPlugin = u"test.keys"_s;
const QString kCapturePlugin = u"winshun.capture"_s;
} // namespace

struct CommandHotkeyProbe {
    static QQuickWindow* window(App& app) { return app.m_window.data(); }
    static FolderMenu* folderMenu(App& app) { return app.m_folderMenu.get(); }
    static QQuickWindow* folderMenuWindow(App& app) { return app.m_folderMenuWindow.data(); }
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
    static qsizetype favoritesRegistered(App& app) { return app.m_favoriteHotkeys.size(); }
    static QString favoriteError(App& app, const QString& path) { return app.m_favoriteHotkeyErrors.value(path.toCaseFolded()); }
    static QString error(App& app, const QString& command) { return app.m_commandHotkeyErrors.value(kCommandPlugin + u'/' + command); }
    // --capture-card-key-check: what goes wrong is read here, never told in a balloon.
    static void quiet(App& app) { app.m_aiApplying = true; }
    static bool captureReported(App& app) { return app.m_pluginHotkeys.contains(kCapturePlugin); }
    static QString captureCardKey(App& app)
    {
        for (const auto& [command, keys] : app.m_settings.pluginConfig(kCapturePlugin).hotkeys) {
            if (command == u"capture")
                return keys;
        }
        return {};
    }
    static void setCaptureCardKey(App& app, const QString& keys)
    {
        app.m_settings.pluginConfig(kCapturePlugin).hotkeys = {{u"capture"_s, keys}};
        app.applyCommandHotkeys();
    }
    static void enableCapture(App& app, bool on)
    {
        app.m_settings.pluginConfig(kCapturePlugin).enabled = on;
        app.applyPlugins();
    }
    static QString panelKeyProblem(App& app, const QString& keys)
    {
        app.m_settings.panelHotkey = keys;
        app.applyHotkey();
        return app.m_applyProblems.value(u"Launcher/PanelHotkey"_s);
    }
    static QString hotkeyProblems(App& app)
    {
        QStringList all = app.m_commandHotkeyErrors.values();
        all += app.m_settingHotkeyErrors.values();
        return all.join(u" | "_s);
    }
};

bool checkCaptureCardKey(App& app, const QDir& output)
{
    // The plugin's own shortcut (capture.ini, --probe-hotkey's default) and another.
    const QString own = u"Ctrl+Alt+Shift+F24"_s;
    const QString other = u"Ctrl+Alt+Shift+F20"_s;
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "capture card key: FAILED: %s\n", what);
        }
        return condition;
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"capture-card-key.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "capture card key: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    const auto waitFor = [](const auto& done) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < 20'000)
            pump(50);
        return done();
    };
    const auto problems = [&](const QString& step) {
        pump(1500); // register_hotkeys answered
        const QString said = CommandHotkeyProbe::hotkeyProblems(app);
        report.insert(step, said);
        return said;
    };
    CommandHotkeyProbe::quiet(app);
    if (!check(waitFor([&] { return CommandHotkeyProbe::captureReported(app); }), "the screenshot plugin never reported its shortcuts"))
        return finish();
    check(problems(u"at_start"_s).isEmpty() && !chordFree(VK_F24), "the plugin's own shortcut is not held");

    // Recorded on the card as well, the plugin up: what the user's picture shows.
    CommandHotkeyProbe::setCaptureCardKey(app, own);
    if (!check(problems(u"card_same"_s).isEmpty(), "the same keys on the card are said to be taken"))
        return finish();

    // The same, the card's read first: Win顺 starting (here the plugin's).
    CommandHotkeyProbe::enableCapture(app, false);
    check(waitFor([&] { return !CommandHotkeyProbe::captureReported(app); }), "the plugin did not stop");
    CommandHotkeyProbe::enableCapture(app, true);
    check(waitFor([&] { return CommandHotkeyProbe::captureReported(app); }), "the plugin did not come back");
    check(problems(u"restarted"_s).isEmpty(), "the same keys, the card's first, are said to be taken");
    report.insert(u"card_key_kept"_s, CommandHotkeyProbe::captureCardKey(app));
    check(CommandHotkeyProbe::captureCardKey(app).isEmpty() && !chordFree(VK_F24), "the card's copy of the plugin's keys is still kept");

    CommandHotkeyProbe::setCaptureCardKey(app, other);
    check(problems(u"card_other"_s).isEmpty() && !chordFree(VK_F20) && !chordFree(VK_F24), "other keys on the card do not work beside the plugin's");
    check(CommandHotkeyProbe::captureCardKey(app) == other, "other keys on the card are not kept");

    const QString panel = CommandHotkeyProbe::panelKeyProblem(app, own);
    report.insert(u"panel_same"_s, panel);
    check(panel.contains(u"截图"_s) && !panel.contains(u"其他程序"_s), "keys the screenshot holds: who has them is not said");
    CommandHotkeyProbe::panelKeyProblem(app, {});
    return finish();
}

bool commandHotkeyChordFree()
{
    return chordFree(kCommandKey) && chordFree(kCommandSpareKey);
}

bool seedCommandHotkey(Settings& settings)
{
    const QString folder = Settings::profile() + u"/plugins/"_s + kCommandPlugin;
    const auto command = [](const QString& id, const QString& keyword) {
        return QJsonObject {{u"id"_s, id}, {u"title"_s, QString(u"按键 "_s + id)}, {u"keyword"_s, keyword},
            {u"run"_s, QJsonObject {{u"url"_s, u"https://example.invalid/?q=%s"_s}}}};
    };
    const QJsonObject plugin {{u"manifest"_s, 1}, {u"id"_s, kCommandPlugin}, {u"version"_s, u"1.0.0"_s},
        {u"name"_s, QJsonObject {{u"zh"_s, u"按键测试"_s}, {u"en"_s, u"Key test"_s}}},
        {u"commands"_s, QJsonArray {command(u"main"_s, u"wsk"_s), command(u"same"_s, u"wso"_s), command(u"bare"_s, u"wst"_s)}}};
    QFile manifest(folder + u"/plugin.json"_s);
    if (!QDir().mkpath(folder) || !manifest.open(QIODevice::WriteOnly) || manifest.write(QJsonDocument(plugin).toJson()) < 0)
        return false;
    PluginConfig& config = settings.pluginConfig(kCommandPlugin);
    config.enabled = true;
    config.keywords = {{u"bare"_s, QString()}}; // the user took its keyword away
    config.hotkeys = {{u"main"_s, QString(kCommandHotkeyProbeChord)}, {u"same"_s, u"ctrl+alt+shift+f19"_s},
        {u"bare"_s, u"Ctrl+Alt+Shift+F18"_s}};
    return true;
}

// --probe-runtime <folder> --command-hotkey-check
// The production App beside the Win顺 that runs, with a plugin of three
// commands that start nothing (seedCommandHotkey): `main` has the shortcut
// Ctrl+Alt+Shift+F19 (free before the App started), `same` the same keys
// spelled otherwise, `bare` keys of its own but no keyword. Passed: only
// main's keys are registered and the other two say why on their rows; the
// chord pressed for real (SendInput, once the keyboard has been quiet)
// brings the launcher up, in front, "wsk " typed; pressed again, it goes.
// Into command-hotkey.json. --task-view: the chord pressed over Task View
// (Win+Tab, opened for real), where no desktop program's window shows: the
// launcher must close it (Esc once the chord's keys are up) and come up in
// front all the same, Task View gone.
bool checkCommandHotkey(App& app, const QStringList& args, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "command hotkey: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"command-hotkey.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "command hotkey: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(50);
        return done();
    };
    QQuickWindow* window = CommandHotkeyProbe::window(app);
    waitFor([&] { return chordOurs(kCommandKey); }, 15'000); // the plugins scanned, their shortcuts registered
    report.insert(u"hotkey_registered"_s, chordOurs(kCommandKey));
    report.insert(u"registered_count"_s, CommandHotkeyProbe::registered(app));
    report.insert(u"same_keys_note"_s, CommandHotkeyProbe::error(app, u"same"_s));
    report.insert(u"no_keyword_note"_s, CommandHotkeyProbe::error(app, u"bare"_s));
    check(chordOurs(kCommandKey), "the command's hotkey is not registered");
    check(CommandHotkeyProbe::registered(app) == 1, "not exactly one command's keys are registered");
    check(CommandHotkeyProbe::error(app, u"main"_s).isEmpty(), "the command whose keys work has a note");
    check(CommandHotkeyProbe::error(app, u"same"_s).contains(u"按键 main"_s), "the command with the same keys does not name who has them");
    check(!CommandHotkeyProbe::error(app, u"bare"_s).isEmpty() && chordFree(kCommandSpareKey),
        "the command with no keyword has its keys registered, or no note");
    check(window && !window->isVisible(), "the launcher is up before any key");
    if (!ok)
        return finish();

    waitForQuietInput();
    // Task View in front, told by its class (Windows 11's, Windows 10's two),
    // not by win::isShellView, which is what is checked.
    const auto taskViewInFront = [] {
        const HWND front = ::GetForegroundWindow();
        wchar_t name[64] {};
        ::GetClassNameW(front, name, static_cast<int>(std::size(name)));
        const std::wstring_view kind(name);
        return kind == L"XamlExplorerHostIslandWindow" || kind == L"MultitaskingViewFrame"
            || kind == L"Windows.UI.Core.CoreWindow";
    };
    const bool overTaskView = args.contains(u"--task-view"_s);
    const auto closeTaskView = qScopeGuard([&] {
        if (overTaskView && taskViewInFront()) { // Esc into Task View only
            pressKey(VK_ESCAPE);
            waitFor([&] { return !taskViewInFront(); }, 1500);
        }
    });
    if (overTaskView) {
        INPUT keys[4] {};
        const WORD order[] {VK_LWIN, VK_TAB};
        for (int i = 0; i < 2; ++i) {
            keys[i].type = keys[3 - i].type = INPUT_KEYBOARD;
            keys[i].ki.wVk = keys[3 - i].ki.wVk = order[i];
            keys[3 - i].ki.dwFlags = KEYEVENTF_KEYUP;
        }
        keys[0].ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        keys[3].ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        ::SendInput(4, keys, sizeof(INPUT));
        const bool opened = waitFor(taskViewInFront, 3000);
        report.insert(u"task_view_opened"_s, opened);
        check(opened, "Task View did not open (Win+Tab)");
        if (!ok)
            return finish();
        pump(700); // its opening
    }
    QElapsedTimer pressed;
    pressed.start();
    pressChord(kCommandKey);
    const bool shown = waitFor([&] { return window->isVisible() && window->isActive(); }, 5000);
    const qint64 shownMs = pressed.elapsed();
    pump(600); // revealed, the caret after the keyword
    report.insert(u"launcher_shown"_s, window->isVisible());
    report.insert(u"launcher_active"_s, window->isActive());
    report.insert(u"launcher_active_ms"_s, shownMs);
    if (overTaskView) {
        report.insert(u"task_view_closed"_s, !taskViewInFront());
        check(!taskViewInFront(), "Task View is still in front");
    }
    report.insert(u"typed"_s, CommandHotkeyProbe::typed(app));
    check(shown, "the launcher did not come to the front on the chord");
    check(CommandHotkeyProbe::typed(app) == u"wsk ", "the command's keyword is not what is typed");
    std::fprintf(stderr, "command hotkey: launcher shown %d active %d, typed \"%s\"\n", window->isVisible(), window->isActive(),
        qPrintable(CommandHotkeyProbe::typed(app)));
    if (ok && window->isActive()) { // only into our own window
        pressChord(kCommandKey);
        const bool gone = waitFor([&] { return !window->isVisible(); }, 5000);
        report.insert(u"closed_by_second_press"_s, gone);
        check(gone, "pressed again with its keyword typed, the launcher stayed");
    }
    if (window->isVisible())
        app.hideLauncher();
    return finish();
}

namespace {
constexpr UINT kFavoriteHotkeyKey = VK_F15;
QString favoriteHotkeyFolder(const QDir& output) { return QDir::toNativeSeparators(output.filePath(u"hotkey-folder"_s)); }
} // namespace

bool favoriteHotkeyChordFree()
{
    return chordFree(kFavoriteHotkeyKey);
}

bool seedFavoriteHotkey(const QString& dataDir, const QDir& output)
{
    // Files of the probe's own, in its output folder: none of the user's.
    const QString folder = favoriteHotkeyFolder(output);
    const QString other = folder + u"\\别的"_s;
    if (!QDir().mkpath(other))
        return false;
    const QDateTime now = QDateTime::currentDateTime();
    // Written oldest name last, so that neither the names nor the order made says which is newest.
    const std::pair<QString, int> files[] {{u"b 最新.txt"_s, 0}, {u"a 最旧.txt"_s, -30}, {u"c 中间.txt"_s, -10}};
    for (const auto& [name, days] : files) {
        QFile file(folder + u'\\' + name);
        if (!file.open(QIODevice::ReadWrite) || file.write("x\n") != 2 || !file.setFileTime(now.addDays(days), QFileDevice::FileModificationTime))
            return false;
    }
    Favorite keyed;
    keyed.kind = Favorite::Kind::Folder;
    keyed.path = folder;
    keyed.name = u"快捷键文件夹"_s;
    keyed.hotkey = QString(kFavoriteHotkeyProbeChord);
    Favorite same = keyed; // the same keys, spelled otherwise: said to be the first one's
    same.path = other;
    same.name = u"别的"_s;
    same.hotkey = u"ctrl+alt+shift+f15"_s;
    QFile file(dataDir + u"/favorites.json"_s);
    const QByteArray json = writeFavoritesFile({keyed, same});
    return QDir().mkpath(dataDir) && file.open(QIODevice::WriteOnly) && file.write(json) == json.size();
}

// --probe-runtime <folder> --favorite-hotkey-check
// The production App beside the Win顺 that runs, with two folder favorites
// (seedFavoriteHotkey): the first has the shortcut Ctrl+Alt+Shift+F15 (free
// before the App started), the second the same keys spelled otherwise.
// Passed: only the first's keys are registered and the second says whose
// they are; the chord pressed for real (SendInput, once the keyboard has
// been quiet) brings the launcher up, in front, in that folder, its newest
// file first while the order its user chose is as it was; out of the folder
// the chosen order is back; pressed again in the folder, the launcher goes.
// Into favorite-hotkey.json.
bool checkFavoriteHotkey(App& app, const QStringList&, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "favorite hotkey: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"favorite-hotkey.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "favorite hotkey: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(50);
        return done();
    };
    const QString folder = favoriteHotkeyFolder(output);
    QQuickWindow* window = CommandHotkeyProbe::window(app);
    Launcher& launcher = CommandHotkeyProbe::launcher(app);
    waitFor([&] { return chordOurs(kFavoriteHotkeyKey); }, 15'000);
    const QString sameNote = CommandHotkeyProbe::favoriteError(app, folder + u"\\别的"_s);
    report.insert(u"hotkey_registered"_s, chordOurs(kFavoriteHotkeyKey));
    report.insert(u"registered_count"_s, CommandHotkeyProbe::favoritesRegistered(app));
    report.insert(u"same_keys_note"_s, sameNote);
    check(chordOurs(kFavoriteHotkeyKey), "the favorite's hotkey is not registered");
    check(CommandHotkeyProbe::favoritesRegistered(app) == 1, "not exactly one favorite's keys are registered");
    check(CommandHotkeyProbe::favoriteError(app, folder).isEmpty(), "the favorite whose keys work has a note");
    check(sameNote.contains(u"快捷键文件夹"_s), "the favorite with the same keys does not name who has them");
    check(window && !window->isVisible(), "the launcher is up before any key");
    if (!ok)
        return finish();

    const Launcher::Sort chosen = launcher.chosenSort();
    waitForQuietInput();
    pressChord(kFavoriteHotkeyKey);
    const bool shown = waitFor([&] { return window->isVisible() && window->isActive(); }, 5000);
    // The folder is not in the probe's index: walked on the disk, its rows come in a moment.
    waitFor([&] { return launcher.results()->count() >= 4; }, 8000);
    pump(400);
    QStringList rows;
    for (int row = 0; row < launcher.results()->count() && row < 6; ++row)
        rows.append(launcher.results()->at(row)->name);
    report.insert(u"launcher_shown"_s, window->isVisible());
    report.insert(u"launcher_active"_s, window->isActive());
    report.insert(u"typed"_s, launcher.query());
    report.insert(u"rows"_s, QJsonArray::fromStringList(rows));
    report.insert(u"sort_in_folder"_s, int(launcher.sort()));
    report.insert(u"sort_chosen"_s, int(launcher.chosenSort()));
    check(shown, "the launcher did not come to the front on the chord");
    check(launcher.query().compare(folder + u'\\', Qt::CaseInsensitive) == 0, "the box is not in the favorite's folder");
    check(launcher.sort() == Launcher::NewestFirst, "the folder is not listed newest first");
    check(launcher.chosenSort() == chosen, "the order its user chose was changed");
    const qsizetype newest = rows.indexOf(u"b 最新.txt"_s), middle = rows.indexOf(u"c 中间.txt"_s), oldest = rows.indexOf(u"a 最旧.txt"_s);
    check(newest >= 0 && newest < middle && middle < oldest, "the files are not listed newest first");
    std::fprintf(stderr, "favorite hotkey: launcher shown %d active %d, typed \"%s\", rows: %s\n", window->isVisible(),
        window->isActive(), qPrintable(launcher.query()), qPrintable(rows.join(u" | "_s)));
    if (ok && window->isActive()) { // only into our own window
        // Typed on inside the folder: still its order. Out of it: the chosen one again.
        launcher.setQuery(folder + u"\\最"_s);
        check(launcher.sort() == Launcher::NewestFirst, "typing inside the folder lost its order");
        launcher.setQuery(u"zqxwvj"_s);
        check(launcher.sort() == chosen, "out of the folder the chosen order did not come back");
        pressChord(kFavoriteHotkeyKey);
        waitFor([&] { return launcher.query().compare(folder + u'\\', Qt::CaseInsensitive) == 0; }, 3000);
        check(window->isVisible() && launcher.sort() == Launcher::NewestFirst, "pressed with other words typed, it did not go into the folder again");
        pump(700);
        pressChord(kFavoriteHotkeyKey);
        const bool gone = waitFor([&] { return !window->isVisible(); }, 5000);
        report.insert(u"closed_by_second_press"_s, gone);
        check(gone, "pressed again in its folder, the launcher stayed");
    }
    if (window->isVisible())
        app.hideLauncher();
    return finish();
}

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

bool withFilesOnClipboard(const QStringList& files, const std::function<void()>& during)
{
    bool saved = false;
    const std::vector<Item> before = saveClipboard(saved);
    if (!saved)
        return false;
    // As Explorer copies files: their names (CF_HDROP), to be copied where they are pasted.
    QByteArray drop(sizeof(DROPFILES), '\0');
    auto* header = reinterpret_cast<DROPFILES*>(drop.data());
    header->pFiles = sizeof(DROPFILES);
    header->fWide = TRUE;
    for (const QString& file : files) {
        const QString native = QDir::toNativeSeparators(file);
        drop.append(reinterpret_cast<const char*>(native.utf16()), (native.size() + 1) * static_cast<qsizetype>(sizeof(char16_t)));
    }
    drop.append(2, '\0');
    const DWORD copy = DROPEFFECT_COPY;
    const bool put = putOnClipboard({{CF_HDROP, drop},
        {::RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT), QByteArray(reinterpret_cast<const char*>(&copy), sizeof copy)}});
    if (put)
        during();
    const bool restored = putOnClipboard(before) || putOnClipboard(before);
    return put && restored;
}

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

// --probe-runtime <folder> --pinned-esc-check
// The production App beside the Win顺 that runs, 打开时钉住 on in its profile,
// its clipboard's hotkey Ctrl+Alt+Shift+F21 and two entries in its history
// (seedFieldFocus). A text box of another process is brought to the front and
// the chord pressed for real: the clipboard opens over it pinned, without the
// focus, its keys routed. Esc, pressed for real, closes it. Opened again, the
// chord once more closes it as well (GitHub #550). Opened a third time and
// its keys given back as a paste gives them (Clipboard::dismiss: it stays up,
// pinned, and Esc would go to the box), the chord still closes it. The box
// keeps the front throughout; every key is sent only while it has it.
// Nothing is pasted. Into pinned-esc.json.
bool checkPinnedEscLive(App&, const QStringList&, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "pinned Esc: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"pinned-esc.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "pinned Esc: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(50);
        return done();
    };
    pump(1500); // started, its hotkeys registered
    const bool ours = chordOurs(kActivationKey);
    report.insert(u"hotkey_registered"_s, ours);
    check(ours, "the clipboard's hotkey is not registered");
    if (!ok)
        return finish();

    const QString scriptPath = output.filePath(u"target.ps1"_s);
    {
        QFile script(scriptPath);
        check(script.open(QIODevice::WriteOnly) && script.write(kTargetScript) > 0, "the target's script not written");
    }
    const auto scriptGone = qScopeGuard([&] { QFile::remove(scriptPath); });
    qint64 pid = 0;
    const bool started = ok && QProcess::startDetached(u"powershell.exe"_s,
        {u"-NoProfile"_s, u"-STA"_s, u"-ExecutionPolicy"_s, u"Bypass"_s, u"-File"_s, QDir::toNativeSeparators(scriptPath),
            QDir::toNativeSeparators(output.filePath(u"target.json"_s))}, {}, &pid);
    check(started, "the target did not start");
    const auto targetGone = qScopeGuard([&] {
        if (pid <= 0)
            return;
        if (const HANDLE process = ::OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid))) {
            ::TerminateProcess(process, 0);
            ::CloseHandle(process);
        }
    });
    HWND target = nullptr;
    QElapsedTimer limit;
    limit.start();
    while (started && !(target = findTarget(pid)) && limit.elapsed() < 20'000)
        pump(100);
    check(target, "the target's window never came");
    if (!ok)
        return finish();

    waitForQuietInput();
    bringToFront(target);
    pump(600);
    QQuickWindow* window = nullptr;
    Clipboard* clipboard = nullptr;
    const auto shown = [&] {
        for (QWindow* candidate : QGuiApplication::topLevelWindows()) {
            if (candidate->isVisible() && QByteArray(candidate->metaObject()->className()).startsWith("ClipboardWindow_"))
                window = qobject_cast<QQuickWindow*>(candidate);
        }
        clipboard = window ? qobject_cast<Clipboard*>(window->property("clipboard").value<QObject*>()) : nullptr;
        return window && window->isVisible() && clipboard;
    };
    // A key only while the box is in front: it goes to nothing else.
    const auto press = [&](const auto& send, const char* what) {
        check(inFront(target), what);
        if (ok)
            send();
        return ok;
    };
    const auto chord = [&] { return press([] { pressChord(kActivationKey); }, "the target lost the front (no chord sent)"); };
    const auto escape = [&] { return press([] { pressKey(VK_ESCAPE); }, "the target lost the front (no Esc sent)"); };
    const auto gone = [&] { return !window->isVisible(); };

    // Opened pinned: Esc closes it.
    if (chord()) {
        check(waitFor(shown, 4000), "the clipboard's window did not open");
        pump(900); // there to be seen
    }
    if (ok) {
        report.insert(u"opened_pinned"_s, clipboard->pinned());
        report.insert(u"opened_keys_routed"_s, clipboard->keysRouted());
        check(clipboard->pinned() && clipboard->keysRouted() && inFront(target),
            "the clipboard did not open pinned over the target with its keys routed");
        window->grabWindow().save(output.filePath(u"pinned-open.png"_s));
    }
    if (ok && escape()) {
        const bool closed = waitFor(gone, 3000);
        report.insert(u"escape_closed"_s, closed);
        check(closed, "Esc did not close the clipboard opened pinned");
        check(inFront(target), "the target is not in front after Esc");
        pump(400);
    }

    // Opened again, its keys routed: the chord closes it, as it opened it.
    const auto reopen = [&](const char* what) {
        if (ok && chord()) {
            check(waitFor([&] { return shown() && clipboard->keysRouted(); }, 4000), what);
            pump(900);
        }
    };
    reopen("the clipboard did not open a second time");
    if (ok && chord()) {
        const bool closed = waitFor(gone, 3000);
        report.insert(u"chord_again_closed"_s, closed);
        check(closed, "the chord again did not close the pinned clipboard");
        check(inFront(target), "the target is not in front after the chord closed it");
        pump(400);
    }

    // Opened a third time, its keys given back as after a paste: still up,
    // pinned, Esc the box's now; the chord closes it all the same.
    reopen("the clipboard did not open a third time");
    if (ok) {
        clipboard->dismiss();
        const bool released = waitFor([&] { return !clipboard->keysRouted(); }, 3000);
        report.insert(u"keys_given_back"_s, released);
        check(released && window->isVisible() && clipboard->pinned() && inFront(target),
            "giving the keys back did not leave it up, pinned, the box in front");
        pump(400);
    }
    if (ok && chord()) {
        const bool closed = waitFor(gone, 3000);
        report.insert(u"chord_closed_after_release"_s, closed);
        check(closed, "the chord did not close the pinned clipboard after its keys were given back");
        check(inFront(target), "the target is not in front at the end");
    }
    if (window && window->isVisible() && clipboard)
        clipboard->close(); // failed on the way: not left up
    return finish();
}

// --probe-runtime <folder> --pin-typing-check --renderer d3d11
// The production App beside the Win顺 that runs, its clipboard's hotkey
// Ctrl+Alt+Shift+F21 and two entries in its history (seedFieldFocus). A text
// box of another process is brought to the front and the chord pressed for
// real: the clipboard opens over it, not pinned, its keys routed. Ctrl+T,
// pressed for real, pins it, and the keys stay: a letter typed next is its
// search (website feedback d1704914: pinning gave the keys back, and nothing
// typed reached the search until it was unpinned). Then its keys given back
// as a paste gives them (Clipboard::dismiss) and its search field clicked for
// real: the keys are its own again, and a letter typed is its search, in
// place of the last one. The box keeps the front throughout; every key is sent only while it has it.
// Nothing is pasted, nothing copied. Into pin-typing.json.
bool checkPinTyping(App&, const QStringList&, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "pin typing: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"pin-typing.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "pin typing: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(50);
        return done();
    };
    pump(1500); // started, its hotkeys registered
    const bool ours = chordOurs(kActivationKey);
    report.insert(u"hotkey_registered"_s, ours);
    check(ours, "the clipboard's hotkey is not registered");
    if (!ok)
        return finish();

    const QString scriptPath = output.filePath(u"target.ps1"_s);
    {
        QFile script(scriptPath);
        check(script.open(QIODevice::WriteOnly) && script.write(kTargetScript) > 0, "the target's script not written");
    }
    const auto scriptGone = qScopeGuard([&] { QFile::remove(scriptPath); });
    qint64 pid = 0;
    const bool started = ok && QProcess::startDetached(u"powershell.exe"_s,
        {u"-NoProfile"_s, u"-STA"_s, u"-ExecutionPolicy"_s, u"Bypass"_s, u"-File"_s, QDir::toNativeSeparators(scriptPath),
            QDir::toNativeSeparators(output.filePath(u"target.json"_s))}, {}, &pid);
    check(started, "the target did not start");
    const auto targetGone = qScopeGuard([&] {
        if (pid <= 0)
            return;
        if (const HANDLE process = ::OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid))) {
            ::TerminateProcess(process, 0);
            ::CloseHandle(process);
        }
    });
    HWND target = nullptr;
    QElapsedTimer limit;
    limit.start();
    while (started && !(target = findTarget(pid)) && limit.elapsed() < 20'000)
        pump(100);
    check(target, "the target's window never came");
    if (!ok)
        return finish();

    waitForQuietInput();
    bringToFront(target);
    pump(600);
    QQuickWindow* window = nullptr;
    Clipboard* clipboard = nullptr;
    const auto shown = [&] {
        for (QWindow* candidate : QGuiApplication::topLevelWindows()) {
            if (candidate->isVisible() && QByteArray(candidate->metaObject()->className()).startsWith("ClipboardWindow_"))
                window = qobject_cast<QQuickWindow*>(candidate);
        }
        clipboard = window ? qobject_cast<Clipboard*>(window->property("clipboard").value<QObject*>()) : nullptr;
        return window && window->isVisible() && clipboard;
    };
    // A key only while the box is in front: it goes to nothing else.
    const auto press = [&](const auto& send, const char* what) {
        check(inFront(target), what);
        if (ok)
            send();
        return ok;
    };

    if (press([] { pressChord(kActivationKey); }, "the target lost the front (no chord sent)")) {
        check(waitFor([&] { return shown() && clipboard->keysRouted(); }, 4000), "the clipboard did not open with its keys routed");
        pump(900); // there to be seen
    }
    if (ok) {
        report.insert(u"opened_pinned"_s, clipboard->pinned());
        check(!clipboard->pinned(), "the clipboard opened pinned (the profile's 打开时钉住 is off)");
    }
    // Pinned by its key: the keys stay, and typing is the search.
    if (ok && press([] { pressCtrl('T'); }, "the target lost the front (no Ctrl+T sent)")) {
        const bool pinned = waitFor([&] { return clipboard->pinned(); }, 3000);
        pump(400); // what pinning does to the keys, done
        report.insert(u"pinned_by_key"_s, pinned);
        report.insert(u"keys_routed_after_pin"_s, clipboard->keysRouted());
        check(pinned, "Ctrl+T did not pin the clipboard");
        check(clipboard->keysRouted() && inFront(target), "pinning took the keys from the clipboard, or the front from the box");
    }
    if (ok && press([] { pressKey('W'); }, "the target lost the front (no letter sent)")) {
        const bool searched = waitFor([&] { return clipboard->query() == u"w"; }, 3000);
        report.insert(u"query_after_pin"_s, clipboard->query());
        check(searched, "a letter typed after pinning is not the search");
        window->grabWindow().save(output.filePath(u"pin-typed.png"_s));
    }
    // Its keys given back as a paste gives them: up still, pinned; a click on
    // the search field takes them again.
    if (ok) {
        clipboard->dismiss();
        const bool released = waitFor([&] { return !clipboard->keysRouted(); }, 3000);
        report.insert(u"keys_given_back"_s, released);
        check(released && window->isVisible() && clipboard->pinned() && inFront(target),
            "giving the keys back did not leave it up, pinned, the box in front");
        pump(400);
    }
    if (ok) {
        auto* field = window->findChild<QQuickItem*>(u"clipboardSearchField"_s);
        check(field, "the clipboard has no search field");
        if (ok) {
            const auto hwnd = reinterpret_cast<HWND>(window->winId());
            const QPointF middle = field->mapToScene(QPointF(field->width() / 2, field->height() / 2)) * window->devicePixelRatio();
            POINT at {qRound(middle.x()), qRound(middle.y())};
            ::ClientToScreen(hwnd, &at);
            {
                // Should the click not be made: the window found there instead. The target's, under the software
                // renderer, which leaves the pinned window's backdrop see-through to the pointer (pitfalls, "Mica
                // 启用条件"): run with --renderer d3d11.
                wchar_t name[128] {};
                ::GetClassNameW(::GetAncestor(::WindowFromPoint(at), GA_ROOT), name, 128);
                report.insert(u"window_at_field"_s, QString::fromWCharArray(name));
            }
            check(clickAt(hwnd, at), "the search field is not under the pointer (no click made)");
            const bool taken = waitFor([&] { return clipboard->keysRouted() || ::GetForegroundWindow() == hwnd; }, 3000);
            report.insert(u"keys_routed_after_click"_s, clipboard->keysRouted());
            report.insert(u"window_in_front_after_click"_s, ::GetForegroundWindow() == hwnd);
            check(taken, "a click on the search field of the pinned clipboard did not take the keys");
            pump(300);
            // To the box while it has the front (the keys routed from it), or to the clipboard's own window: nothing else.
            if (ok && (inFront(target) || ::GetForegroundWindow() == hwnd)) {
                pressKey('S');
                // Its keys back: what is typed replaces the last search (ClipboardPage, onKeysRoutedChanged).
                const bool searched = waitFor([&] { return clipboard->query() == u"s"; }, 3000);
                report.insert(u"query_after_click"_s, clipboard->query());
                check(searched, "a letter typed after the click is not the search");
            }
        }
    }
    if (window && window->isVisible() && clipboard)
        clipboard->close(); // pinned: not left up
    return finish();
}

// --probe-runtime <folder> --full-screen-game-check <window> (WINSHUN_TEST_NO_CLIP_HISTORY set)
// The production App beside the Win顺 that runs, its clipboard's hotkey
// Ctrl+Alt+Shift+F21 and two entries in its history (seedFieldFocus).
// <window> (a number, the HWND) is a game in Direct3D's exclusive full screen
// (docs/validation/issue-452/fsgame.cpp, which takes full screen again each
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
constexpr UINT kFavoriteKey = VK_F17;
constexpr wchar_t kKeysTargetTitle[] = L"WinShun favorite-keys target";
const QString kKeysKeyword = u"wsfavkeys"_s;

// Another process's window that writes down the keys it gets (KeyPreview:
// whatever has its focus), as WinForms names them ("F17, Shift, Control,
// Alt"). A moment after F17 it writes them down and closes; after 30 s it
// closes all the same.
constexpr char kKeysTargetScript[] = R"PS(param([string]$result)
Add-Type -AssemblyName System.Windows.Forms
$form = New-Object System.Windows.Forms.Form
$form.Text = 'WinShun favorite-keys target'
$form.TopMost = $true
$form.StartPosition = 'CenterScreen'
$form.Width = 460
$form.Height = 200
$form.KeyPreview = $true
$box = New-Object System.Windows.Forms.TextBox
$box.Dock = 'Fill'
$box.Multiline = $true
$form.Controls.Add($box)
$script:keys = New-Object System.Collections.Generic.List[string]
$script:after = -1
$form.Add_KeyDown({ param($sender, $e)
    $script:keys.Add($e.KeyData.ToString())
    if ($e.KeyCode -eq [System.Windows.Forms.Keys]::F17 -and $script:after -lt 0) { $script:after = 0 }
})
$timer = New-Object System.Windows.Forms.Timer
$timer.Interval = 250
$script:waited = 0
$timer.Add_Tick({
    $script:waited += 250
    if ($script:after -ge 0) { $script:after += 250 }
    if ($script:after -ge 750 -or $script:waited -ge 30000) {
        $timer.Stop()
        $o = [ordered]@{ keys = @($script:keys); timedOut = ($script:after -lt 0) }
        [IO.File]::WriteAllText($result, ($o | ConvertTo-Json -Compress), (New-Object Text.UTF8Encoding $false))
        $form.Close()
    }
})
$form.Add_Shown({ $form.Activate(); [void]$box.Focus(); $timer.Start() })
[void]$form.ShowDialog()
)PS";
} // namespace

bool favoriteKeysChordFree()
{
    return chordFree(kFavoriteKey);
}

bool seedFavoriteKeys(const QString& dataDir)
{
    Favorite keys;
    keys.kind = Favorite::Kind::Command;
    keys.path = u"winshun-command:favorite-keys-probe"_s;
    keys.name = u"Favorite keys probe"_s;
    keys.keyword = kKeysKeyword;
    keys.command = keychord::command(*keychord::parse(kFavoriteKeysProbeChord));
    QFile file(dataDir + u"/favorites.json"_s);
    const QByteArray json = writeFavoritesFile({keys});
    return QDir().mkpath(dataDir) && file.open(QIODevice::WriteOnly) && file.write(json) == json.size();
}

// --probe-runtime <folder> --favorite-keys-check
// The production App beside the Win顺 that runs, with one favorite: the
// shortcut Ctrl+Alt+Shift+F17 (free before the App started), keyword
// "wsfavkeys" (seedFavoriteKeys). A window of another process that writes
// down its keys is brought to the front, the launcher opened over it with
// the keyword typed (as its hotkey opens it), and Enter pressed for real
// (SendInput, only while the launcher is in front). Passed: the launcher
// went, the window is in front again and got the chord, Enter did not
// reach it, and no key is left down. Into favorite-keys.json.
bool checkFavoriteKeys(App& app, const QStringList&, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "favorite keys: FAILED: %s\n", what);
        }
    };
    const auto finish = [&] {
        report.insert(u"passed"_s, ok);
        QFile file(output.filePath(u"favorite-keys.json"_s));
        const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
        std::fprintf(stderr, "favorite keys: %s\n", ok ? "passed" : "FAILED");
        return ok && saved;
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(50);
        return done();
    };
    QQuickWindow* launcher = CommandHotkeyProbe::window(app);
    check(launcher && !launcher->isVisible(), "the launcher is up before any key");
    pump(1500); // started, the favorites read
    const QString resultPath = output.filePath(u"keys-target.json"_s);
    const QString scriptPath = output.filePath(u"keys-target.ps1"_s);
    QFile::remove(resultPath);
    {
        QFile script(scriptPath);
        check(script.open(QIODevice::WriteOnly) && script.write(kKeysTargetScript) > 0, "the target's script not written");
    }
    qint64 pid = 0;
    const bool started = ok && QProcess::startDetached(u"powershell.exe"_s,
        {u"-NoProfile"_s, u"-STA"_s, u"-ExecutionPolicy"_s, u"Bypass"_s, u"-File"_s, QDir::toNativeSeparators(scriptPath),
            QDir::toNativeSeparators(resultPath)}, {}, &pid);
    check(started, "the target did not start");
    HWND target = nullptr;
    waitFor([&] { return started && (target = findTarget(pid, kKeysTargetTitle)) != nullptr; }, 20'000);
    check(target, "the target's window never came");
    if (ok) {
        waitForQuietInput();
        bringToFront(target);
        pump(600);
        report.insert(u"target_in_front"_s, inFront(target));
        check(inFront(target), "the target could not be brought to the front");
    }
    const auto launcherWindow = launcher ? reinterpret_cast<HWND>(launcher->winId()) : nullptr;
    if (ok) {
        app.showLauncher(kKeysKeyword); // over the window in front, as its hotkey opens it
        const bool up = waitFor([&] { return launcher->isVisible() && ::GetForegroundWindow() == launcherWindow; }, 5000);
        pump(800); // the keyword's row first
        report.insert(u"launcher_in_front"_s, up);
        report.insert(u"typed"_s, CommandHotkeyProbe::typed(app));
        check(up, "the launcher did not come to the front");
        check(CommandHotkeyProbe::typed(app) == kKeysKeyword, "the keyword is not what is typed");
        if (ok)
            launcher->grabWindow().save(output.filePath(u"favorite-keys-launcher.png"_s)); // its row, the Enter hint
    }
    QElapsedTimer pressed;
    if (ok && ::GetForegroundWindow() == launcherWindow) { // checked again just before the key: only into our own window
        pressKey(VK_RETURN);
        pressed.start();
    }
    const bool gone = ok && waitFor([&] { return !launcher->isVisible(); }, 3000);
    const bool back = ok && waitFor([&] { return inFront(target); }, 3000);
    waitFor([&] { return QFile::exists(resultPath); }, ok ? 5000 : 0);
    pump(300);
    QFile result(resultPath);
    const QJsonObject got = result.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(result.readAll()).object() : QJsonObject();
    QStringList keys;
    for (const QJsonValue& key : got.value(u"keys"_s).isArray() ? got.value(u"keys"_s).toArray() : QJsonArray {got.value(u"keys"_s)})
        if (!key.toString().isEmpty())
            keys.append(key.toString());
    const bool chord = keys.contains(u"F17, Shift, Control, Alt"_s);
    const bool enter = std::ranges::any_of(keys, [](const QString& key) { return key.startsWith(u"Return"_s); });
    bool stuck = false;
    for (const int vk : {VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_F17, VK_RETURN})
        stuck = stuck || (::GetAsyncKeyState(vk) & 0x8000) != 0;
    report.insert(u"launcher_hidden"_s, gone);
    report.insert(u"target_back_in_front"_s, back);
    report.insert(u"target_keys"_s, QJsonArray::fromStringList(keys));
    report.insert(u"pressed_ms"_s, pressed.isValid() ? static_cast<double>(pressed.elapsed()) : -1.0);
    report.insert(u"key_left_down"_s, stuck);
    if (ok) {
        check(gone, "the launcher stayed after Enter");
        check(back, "the target did not get the front back");
        check(chord, "the target never got Ctrl+Alt+Shift+F17");
        check(!enter, "Enter reached the target");
        check(!stuck, "a key is left down");
    }
    std::fprintf(stderr, "favorite keys: target got [%s]\n", qPrintable(keys.join(u" | ")));
    if (pid > 0) {
        if (const HANDLE process = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid))) {
            if (::WaitForSingleObject(process, 3000) == WAIT_TIMEOUT)
                ::TerminateProcess(process, 1);
            ::CloseHandle(process);
        }
    }
    if (launcher && launcher->isVisible())
        app.hideLauncher();
    QFile::remove(scriptPath);
    return finish();
}

namespace {
constexpr int kTileFavorites = 30;
} // namespace

bool seedFavoriteTiles(Settings& settings, const QString& dataDir, const QDir& output)
{
    settings.favoritesOnStart = true;
    settings.favoriteTiles = true;
    settings.favoriteTileLines = 3; // the default, as most have it
    // Files of the probe's own, in its output folder: none of the user's.
    const QString folder = output.filePath(u"tile-files"_s);
    if (!QDir().mkpath(folder))
        return false;
    FavoriteList favorites;
    for (int i = 1; i <= kTileFavorites; ++i) {
        Favorite f;
        f.kind = Favorite::Kind::File;
        f.path = QDir::toNativeSeparators(folder + u"/收藏 %1.txt"_s.arg(i, 2, 10, u'0'));
        f.name = u"收藏 %1"_s.arg(i, 2, 10, u'0');
        QFile file(f.path);
        if (!file.open(QIODevice::WriteOnly) || file.write("tile\n") != 5)
            return false;
        favorites.append(f);
    }
    QFile file(dataDir + u"/favorites.json"_s);
    const QByteArray json = writeFavoritesFile(favorites);
    return QDir().mkpath(dataDir) && file.open(QIODevice::WriteOnly) && file.write(json) == json.size();
}

// --probe-runtime <folder> --favorite-tiles-check
// The production App with 30 favorites as icons (seedFavoriteTiles) and
// the launcher opened with nothing typed (feedback 2026-11-28: "only three
// lines"). With the default 3 lines, those three show and the caption says
// how many are out of view; with 10, every line shows (as many as the
// screen leaves room for, the window inside the work area) and there is no
// caption; with 1, one line. Scrolled one line down, the caption counts the
// first line's. Pictures of 3 and 10 lines; into favorite-tiles.json.
// --tiles-low: the launcher's spot low on the screen (state.ini, written
// before the App starts): with 10 lines allowed, fewer show, so that the
// fewest rows still fit below them, the window inside the work area.
bool checkFavoriteTiles(App& app, const QStringList& args, const QDir& output)
{
    const bool low = args.contains(u"--tiles-low"_s);
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "favorite tiles: FAILED: %s\n", what);
        }
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(50);
        return done();
    };
    QQuickWindow* window = CommandHotkeyProbe::window(app);
    Launcher& launcher = CommandHotkeyProbe::launcher(app);
    pump(1500); // started, the favorites read
    app.showLauncher(QString());
    QQuickItem* tiles = nullptr;
    QQuickItem* more = nullptr;
    QQuickItem* addButton = nullptr;
    const bool up = waitFor([&] {
        tiles = window ? window->findChild<QQuickItem*>(u"favoriteTiles"_s) : nullptr; // a Window root: its items are its children
        more = tiles ? tiles->findChild<QQuickItem*>(u"favoriteTilesMore"_s) : nullptr;
        addButton = tiles ? tiles->findChild<QQuickItem*>(u"favoriteTilesAddButton"_s) : nullptr;
        return window && window->isVisible() && tiles && more && addButton && tiles->property("count").toInt() == kTileFavorites;
    }, 8000);
    report.insert(u"window_shown"_s, window && window->isVisible());
    report.insert(u"tiles_found"_s, tiles != nullptr);
    report.insert(u"caption_found"_s, more != nullptr);
    report.insert(u"add_button_found"_s, addButton != nullptr && addButton->isVisible());
    report.insert(u"tile_rows"_s, launcher.tileRows());
    report.insert(u"tiles_count"_s, tiles ? tiles->property("count").toInt() : -1);
    check(up, "the launcher did not show the favorites as tiles");
    check(addButton && addButton->isVisible(), "the favorite tiles header add button is missing");
    const auto state = [&](const QString& name) {
        pump(400); // the window settles at its new height
        const QRect work = window->screen() ? window->screen()->availableGeometry() : QRect();
        QJsonObject s {
            {u"count"_s, tiles->property("count").toInt()},
            {u"columns"_s, tiles->property("columns").toInt()},
            {u"lines"_s, tiles->property("lines").toInt()},
            {u"max_lines"_s, tiles->property("maxLines").toInt()},
            {u"shown_lines"_s, tiles->property("shownLines").toInt()},
            {u"height"_s, tiles->height()},
            {u"more_shown"_s, more->isVisible()},
            {u"more_text"_s, more->property("text").toString()},
            {u"out_of_view"_s, tiles->property("outOfView").toInt()},
            {u"window_bottom"_s, window->geometry().bottom()},
            {u"work_bottom"_s, work.bottom()},
        };
        report.insert(name, s);
        window->grabWindow().save(output.filePath(u"favorite-tiles-%1.png"_s.arg(name)));
        return s;
    };
    if (ok && low) {
        launcher.setFavoriteTileLines(10);
        const QJsonObject ten = state(u"low10"_s);
        const int lines = (kTileFavorites + ten[u"columns"_s].toInt() - 1) / std::max(1, ten[u"columns"_s].toInt());
        const int room = ten[u"work_bottom"_s].toInt() - window->geometry().top();
        report.insert(u"low_room"_s, room);
        check(ten[u"columns"_s].toInt() > 0 && lines > 1, "the tiles have no columns");
        check(ten[u"max_lines"_s].toInt() >= 1 && ten[u"max_lines"_s].toInt() < std::min(10, lines),
            "low on the screen, the lines were not cut to the room left");
        check(ten[u"shown_lines"_s].toInt() == ten[u"max_lines"_s].toInt(), "not as many lines as the room allows");
        check(ten[u"more_shown"_s].toBool() && ten[u"out_of_view"_s].toInt() > 0, "lines cut, the caption does not say so");
        check(ten[u"work_bottom"_s].toInt() > 0 && ten[u"window_bottom"_s].toInt() <= ten[u"work_bottom"_s].toInt(),
            "the window runs past the bottom of the screen");
        launcher.setFavoriteTileLines(3);
        const QJsonObject three = state(u"low3"_s);
        check(three[u"shown_lines"_s].toInt() == std::min(3, ten[u"max_lines"_s].toInt()),
            "three lines asked for: not the fewer of three and the room's");

        // With NoStartList (no recent rows below), the tiles get the freed vertical room.
        launcher.setFavoriteTileLines(10);
        launcher.setStartList(Launcher::NoStartList);
        const QJsonObject noStart = state(u"low_nostart"_s);
        check(noStart[u"max_lines"_s].toInt() >= ten[u"max_lines"_s].toInt(),
            "NoStartList did not reclaim room for favorite tiles");
        check(noStart[u"work_bottom"_s].toInt() > 0 && noStart[u"window_bottom"_s].toInt() <= noStart[u"work_bottom"_s].toInt(),
            "NoStartList favorite tiles ran past the bottom of the screen");
    }
    if (ok && !low) {
        const QJsonObject three = state(u"lines3"_s);
        const int columns = three[u"columns"_s].toInt();
        const int lines = three[u"lines"_s].toInt();
        check(columns > 0 && lines == (kTileFavorites + columns - 1) / columns, "the lines do not follow the columns");
        check(lines > 3, "30 favorites fit in three lines: the window is too wide for this check");
        check(three[u"max_lines"_s].toInt() == 3 && three[u"shown_lines"_s].toInt() == 3, "the default is not three lines");
        const int hidden = kTileFavorites - 3 * columns;
        check(three[u"more_shown"_s].toBool() && three[u"out_of_view"_s].toInt() == hidden
                && three[u"more_text"_s].toString().contains(QString::number(hidden)),
            "the caption does not say how many are out of view");

        // The wheel over the tiles, through the window as a turned wheel comes:
        // a notch down shows the next line, more stop at the last, up goes back.
        const auto wheel = [&](int notches) {
            const QPointF over = tiles->mapToScene(QPointF(tiles->width() / 2, tiles->height() / 2));
            for (int i = 0; i < std::abs(notches); ++i) {
                QWheelEvent event(over, window->mapToGlobal(over), {}, QPoint(0, notches > 0 ? -120 : 120), Qt::NoButton,
                    Qt::NoModifier, Qt::NoScrollPhase, false);
                QCoreApplication::sendEvent(window, &event);
                pump(30);
            }
            pump(100);
            return tiles->property("firstLine").toInt();
        };
        const int downOne = wheel(1);
        const int downOneHidden = tiles->property("outOfView").toInt();
        const int downMany = wheel(8);
        const int backUp = wheel(-9);
        report.insert(u"wheel"_s, QJsonObject {{u"down_1"_s, downOne}, {u"down_1_out_of_view"_s, downOneHidden},
                                     {u"down_9"_s, downMany}, {u"up_9"_s, backUp}});
        check(downOne == 1, "a notch of the wheel did not show the next line");
        check(downOneHidden == kTileFavorites - std::min(kTileFavorites, 4 * columns) + columns,
            "scrolled a line, the caption does not count the first line's");
        check(downMany == lines - 3, "the wheel does not stop at the last line");
        check(backUp == 0, "the wheel up does not go back to the first line");

        // Scroll down, hide, and reopen: scroll resets to top so tile 0 is in view.
        check(wheel(1) == 1, "could not scroll down before reopen");
        app.hideLauncher();
        pump(150);
        app.showLauncher(QString());
        const bool reopened = waitFor([&] { return window && window->isVisible(); }, 3000);
        pump(200);
        const int afterReopen = tiles->property("firstLine").toInt();
        report.insert(u"first_line_after_reopen"_s, afterReopen);
        check(reopened && afterReopen == 0, "reopening the launcher did not reset favorite tiles scroll");

        launcher.setFavoriteTileLines(10);
        const QJsonObject ten = state(u"lines10"_s);
        check(ten[u"max_lines"_s].toInt() >= 1 && ten[u"max_lines"_s].toInt() <= 10, "the lines are out of 1..10");
        check(ten[u"shown_lines"_s].toInt() == std::min(lines, ten[u"max_lines"_s].toInt()), "not as many lines as allowed");
        check(ten[u"shown_lines"_s].toInt() > 3 || ten[u"max_lines"_s].toInt() < 4, "more lines were allowed but three show");
        check(ten[u"more_shown"_s].toBool() == (ten[u"shown_lines"_s].toInt() < lines), "the caption is shown with nothing out of view");
        check(ten[u"height"_s].toDouble() > three[u"height"_s].toDouble() || ten[u"shown_lines"_s].toInt() == 3, "the tiles did not grow");
        check(ten[u"work_bottom"_s].toInt() <= 0 || ten[u"window_bottom"_s].toInt() <= ten[u"work_bottom"_s].toInt(),
            "the window runs past the bottom of the screen");

        launcher.setFavoriteTileLines(1);
        const QJsonObject one = state(u"lines1"_s);
        check(one[u"shown_lines"_s].toInt() == 1 && one[u"more_shown"_s].toBool(), "one line is not one line");
    }
    if (window && window->isVisible())
        app.hideLauncher();
    if (low)
        report.insert(u"low"_s, true);
    report.insert(u"passed"_s, ok);
    QFile file(output.filePath(u"favorite-tiles.json"_s));
    const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
    std::fprintf(stderr, "favorite tiles: %s\n", ok ? "passed" : "FAILED");
    return ok && saved;
}

namespace {
constexpr UINT kFolderMenuKey = VK_F16; // the folder menu's hotkey: so that it is made; never pressed
const QString kNewFolderName = u"Win顺 probe new folder"_s;

QString argAfter(const QStringList& args, const QString& name)
{
    const qsizetype at = args.indexOf(name);
    return at >= 0 && at + 1 < args.size() ? args.at(at + 1) : QString();
}

// The folder menu's row for a favorite named `name`: its action's index.
int menuAction(const QVariantList& entries, const QString& name)
{
    for (const QVariant& value : entries) {
        const QVariantMap row = value.toMap();
        if (row.value(u"text"_s).toString() == name && row.contains(u"action"_s))
            return row.value(u"action"_s).toInt();
        if (const int inside = menuAction(row.value(u"children"_s).toList(), name); inside >= 0)
            return inside;
    }
    return -1;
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

// The keys a target of kKeysTargetScript wrote down, once it has (or after `ms`).
QStringList targetKeys(const QString& resultPath, int ms)
{
    QElapsedTimer waited;
    waited.start();
    while (!QFile::exists(resultPath) && waited.elapsed() < ms)
        pump(50);
    pump(200);
    QFile result(resultPath);
    const QJsonObject got = result.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(result.readAll()).object() : QJsonObject();
    QStringList keys;
    for (const QJsonValue& key : got.value(u"keys"_s).isArray() ? got.value(u"keys"_s).toArray() : QJsonArray {got.value(u"keys"_s)})
        if (!key.toString().isEmpty())
            keys.append(key.toString());
    return keys;
}

void endProcess(qint64 pid)
{
    if (pid <= 0)
        return;
    if (const HANDLE process = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid))) {
        if (::WaitForSingleObject(process, 3000) == WAIT_TIMEOUT)
            ::TerminateProcess(process, 1);
        ::CloseHandle(process);
    }
}
} // namespace

bool liveKeysChordsFree()
{
    return chordFree(kFavoriteKey) && chordFree(kFolderMenuKey);
}

bool seedLiveKeys(Settings& settings, const QString& dataDir)
{
    settings.letterJump = true;
    settings.letterJumpLauncherOnOpen = true; // 打开即直达 (GitHub #508), the launcher's
    settings.favoritesOnStart = true;
    settings.favoriteTiles = false; // rows, which the letters go on
    settings.folderMenu = u"off"_s; // no double click taken: File Explorer's own clicks go by
    settings.folderMenuHotkey = u"Ctrl+Alt+Shift+F16"_s; // so that the menu is made (the probe asks it itself)
    Favorite keys;
    keys.kind = Favorite::Kind::Command;
    keys.path = u"winshun-command:favorite-keys-probe"_s;
    keys.name = u"Favorite keys probe"_s;
    keys.keyword = kKeysKeyword;
    keys.command = keychord::command(*keychord::parse(kFavoriteKeysProbeChord));
    Favorite newFolder;
    newFolder.kind = Favorite::Kind::Command;
    newFolder.path = u"winshun-command:new-folder-probe"_s;
    newFolder.name = kNewFolderName;
    newFolder.keyword = u"wsnewfolder"_s;
    newFolder.command = keychord::command(*keychord::parse(u"Ctrl+Shift+N"_s)); // File Explorer: a new folder
    QFile file(dataDir + u"/favorites.json"_s);
    const QByteArray json = writeFavoritesFile({keys, newFolder});
    return QDir().mkpath(dataDir) && file.open(QIODevice::WriteOnly) && file.write(json) == json.size();
}

// --probe-runtime <folder> --live-keys-check [--explorer-window <hwnd> --explorer-folder <path>]
//     [--elevated-window <hwnd>]
// Today's features by real keys (SendInput), beside the Win顺 that runs:
// 1. 打开即直达 (#508): the launcher opened (as its hotkey opens it) over a
//    window of another process: the letters are on the rows at once, and a
//    real A opens the first row, the favorite Ctrl+Alt+Shift+F17, which that
//    window gets; the A does not reach it.
// 2. Opened so again, Esc closes it (the letters came with the opening).
// 3. A favorite shortcut from the folder menu (收藏夹 › 添加快捷键) over a
//    File Explorer window of a folder of the caller's: Ctrl+Shift+N makes a
//    new folder there.
// 4. Over a window that runs as administrator: refused (journal
//    "favorite-keys", reason "elevated"), no key reaches it.
// Into live-keys.json. 3 and 4 only with their windows given.
bool checkLiveKeys(App& app, const QStringList& args, const QDir& output)
{
    QJsonObject report;
    bool ok = true;
    const auto check = [&](bool condition, const char* what) {
        if (!condition) {
            ok = false;
            std::fprintf(stderr, "live keys: FAILED: %s\n", what);
        }
    };
    const auto waitFor = [](const auto& done, int ms) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < ms)
            pump(20);
        return done();
    };
    QQuickWindow* launcher = CommandHotkeyProbe::window(app);
    const auto launcherWindow = launcher ? reinterpret_cast<HWND>(launcher->winId()) : nullptr;
    QQuickItem* hints = launcher ? launcher->findChild<QQuickItem*>(u"launcherNumberHints"_s) : nullptr;
    check(launcher && hints, "the launcher or its letters not found");
    pump(1500); // started, the favorites read
    {
        QFile script(output.filePath(u"keys-target.ps1"_s));
        check(script.open(QIODevice::WriteOnly) && script.write(kKeysTargetScript) > 0, "the target's script not written");
    }
    const auto startTarget = [&](const QString& name, qint64& pid) -> HWND {
        const QString result = output.filePath(name + u".json"_s);
        QFile::remove(result);
        if (!QProcess::startDetached(u"powershell.exe"_s,
                {u"-NoProfile"_s, u"-STA"_s, u"-ExecutionPolicy"_s, u"Bypass"_s, u"-File"_s,
                    QDir::toNativeSeparators(output.filePath(u"keys-target.ps1"_s)), QDir::toNativeSeparators(result)},
                {}, &pid))
            return nullptr;
        HWND target = nullptr;
        waitFor([&] { return (target = findTarget(pid, kKeysTargetTitle)) != nullptr; }, 20'000);
        if (target) {
            waitForQuietInput();
            bringToFront(target);
            pump(600);
        }
        return target && inFront(target) ? target : nullptr;
    };
    const auto keysLeftDown = [] {
        for (const int vk : {VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_F17, VK_RETURN, VK_ESCAPE, int('A')})
            if (::GetAsyncKeyState(vk) & 0x8000)
                return true;
        return false;
    };
    // Opened as its hotkey opens it, with nothing typed: in front, the letters up.
    const auto openWithLetters = [&](QJsonObject& part) {
        app.showLauncher(QString());
        const bool up = waitFor([&] {
            return launcher->isVisible() && ::GetForegroundWindow() == launcherWindow && hints->property("jumping").toBool();
        }, 5000);
        part.insert(u"in_front_with_letters"_s, up);
        part.insert(u"jumped_on_open"_s, hints->property("jumpedOnOpen").toBool());
        part.insert(u"input_method"_s, inputMethodOf(launcherWindow));
        return up;
    };

    // 1. A real letter.
    if (ok) {
        QJsonObject part;
        qint64 pid = 0;
        const HWND target = startTarget(u"letter-target"_s, pid);
        check(target, "the letter's target did not come to the front");
        if (target && openWithLetters(part)) {
            pump(300); // its rows painted: the picture shows the letters
            launcher->grabWindow().save(output.filePath(u"letter-jump-open.png"_s));
            if (::GetForegroundWindow() == launcherWindow) // checked again just before the key: only into our own window
                pressKey('A');
            part.insert(u"launcher_hidden"_s, waitFor([&] { return !launcher->isVisible(); }, 3000));
            part.insert(u"target_back_in_front"_s, waitFor([&] { return inFront(target); }, 3000));
        }
        const QStringList keys = targetKeys(output.filePath(u"letter-target.json"_s), target ? 5000 : 0);
        part.insert(u"target_keys"_s, QJsonArray::fromStringList(keys));
        part.insert(u"key_left_down"_s, keysLeftDown());
        report.insert(u"letter"_s, part);
        check(part.value(u"in_front_with_letters"_s).toBool(), "opened, the launcher did not show its letters in front");
        check(part.value(u"jumped_on_open"_s).toBool(), "the letters are not counted as come with the opening");
        check(part.value(u"launcher_hidden"_s).toBool(), "A did not open the row: the launcher stayed");
        check(part.value(u"target_back_in_front"_s).toBool(), "the window under it did not get the front back");
        check(keys.contains(u"F17, Shift, Control, Alt"_s), "A did not press the first row's favorite shortcut");
        check(!std::ranges::any_of(keys, [](const QString& k) { return k == u"A"_s || k.startsWith(u"A,"_s); }), "the A reached the window");
        check(!part.value(u"key_left_down"_s).toBool(), "a key is left down");
        endProcess(pid);
    }

    // 2. Esc closes what opened with its letters.
    if (ok) {
        QJsonObject part;
        qint64 pid = 0;
        const HWND target = startTarget(u"esc-target"_s, pid);
        check(target, "Esc's target did not come to the front");
        if (target && openWithLetters(part)) {
            if (::GetForegroundWindow() == launcherWindow)
                pressKey(VK_ESCAPE);
            part.insert(u"launcher_hidden"_s, waitFor([&] { return !launcher->isVisible(); }, 2000));
            part.insert(u"target_back_in_front"_s, waitFor([&] { return inFront(target); }, 2000));
        }
        part.insert(u"key_left_down"_s, keysLeftDown());
        report.insert(u"escape"_s, part);
        check(part.value(u"in_front_with_letters"_s).toBool(), "opened again, no letters in front");
        check(part.value(u"launcher_hidden"_s).toBool(), "Esc did not close the launcher opened with letters");
        check(part.value(u"target_back_in_front"_s).toBool(), "after Esc the window under it is not in front");
        endProcess(pid);
    }

    // 3. The folder menu over File Explorer: a favorite shortcut.
    const auto explorer = reinterpret_cast<HWND>(argAfter(args, u"--explorer-window"_s).toULongLong());
    const QString folder = argAfter(args, u"--explorer-folder"_s);
    if (ok && explorer && !folder.isEmpty()) {
        QJsonObject part;
        FolderMenu* menu = CommandHotkeyProbe::folderMenu(app);
        const auto subfolders = [&] { return QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot); };
        const QStringList before = subfolders();
        waitForQuietInput();
        bringToFront(explorer);
        const bool front = waitFor([&] { return inFront(explorer); }, 3000);
        part.insert(u"explorer_in_front"_s, front);
        check(menu, "the folder menu was not made");
        check(front, "File Explorer did not come to the front");
        int action = -1;
        if (ok) {
            menu->hotkeyPressed(); // as its hotkey asks: for the window in front
            const bool open = waitFor([&] { return menu->isOpen() && menuAction(menu->entries(), kNewFolderName) >= 0; }, 5000);
            action = menuAction(menu->entries(), kNewFolderName);
            part.insert(u"menu_open"_s, open);
            if (QQuickWindow* shown = CommandHotkeyProbe::folderMenuWindow(app); shown && shown->isVisible()) {
                pump(200);
                shown->grabWindow().save(output.filePath(u"folder-menu-keys.png"_s));
            }
            check(open && action >= 0, "the menu did not open with the shortcut favorite in it");
        }
        if (ok) {
            menu->trigger(action); // as its row's click does
            const bool made = waitFor([&] { return subfolders().size() > before.size(); }, 4000);
            QStringList added = subfolders();
            for (const QString& old : before)
                added.removeAll(old);
            part.insert(u"new_folders"_s, QJsonArray::fromStringList(added));
            part.insert(u"explorer_in_front_after"_s, inFront(explorer));
            check(made, "Ctrl+Shift+N from the folder menu made no folder in File Explorer");
            if (made && inFront(explorer)) {
                pump(500);
                if (inFront(explorer)) // only into File Explorer: out of the new name's box
                    pressKey(VK_ESCAPE);
            }
        }
        part.insert(u"key_left_down"_s, keysLeftDown());
        check(!part.value(u"key_left_down"_s).toBool(), "a key is left down after the folder menu");
        report.insert(u"folder_menu"_s, part);
    } else {
        report.insert(u"folder_menu"_s, u"not run: no --explorer-window and --explorer-folder"_s);
    }

    // 4. A window that runs as administrator: refused, said so.
    const auto elevated = reinterpret_cast<HWND>(argAfter(args, u"--elevated-window"_s).toULongLong());
    if (ok && elevated && ::IsWindow(elevated)) {
        QJsonObject part;
        const QString journal = output.filePath(u"journal"_s);
        diagnostics::initialize(journal);
        // Ours in front first (the right to give the front away), then that window's.
        app.showLauncher(QString());
        waitFor([&] { return launcher->isVisible() && ::GetForegroundWindow() == launcherWindow; }, 5000);
        bringToFront(elevated);
        waitFor([&] { return inFront(elevated); }, 2000);
        if (launcher->isVisible())
            app.hideLauncher();
        pump(300);
        if (!inFront(elevated))
            bringToFront(elevated);
        const bool front = waitFor([&] { return inFront(elevated); }, 2000);
        part.insert(u"elevated_in_front"_s, front);
        check(front, "the administrator's window did not come to the front");
        if (ok) {
            app.showLauncher(kKeysKeyword);
            const bool up = waitFor([&] { return launcher->isVisible() && ::GetForegroundWindow() == launcherWindow; }, 5000);
            pump(800); // the keyword's row first
            part.insert(u"launcher_in_front"_s, up);
            if (up && ::GetForegroundWindow() == launcherWindow)
                pressKey(VK_RETURN);
            part.insert(u"launcher_hidden"_s, waitFor([&] { return !launcher->isVisible(); }, 3000));
            QByteArray written;
            waitFor([&] {
                written.clear();
                if (const auto log = diagnostics::current())
                    for (const auto& file : log->snapshot())
                        written += file.bytes;
                return written.contains("\"favorite-keys\"");
            }, 4000);
            const bool refused = written.contains("\"favorite-keys\"") && written.contains("\"elevated\"");
            part.insert(u"journal_says_elevated"_s, refused);
            check(up, "the launcher did not come over the administrator's window");
            check(refused, "no refusal for the administrator's window in the journal");
        }
        part.insert(u"key_left_down"_s, keysLeftDown());
        check(!part.value(u"key_left_down"_s).toBool(), "a key is left down after the refusal");
        report.insert(u"elevated"_s, part);
        diagnostics::initialize(QString());
    } else {
        report.insert(u"elevated"_s, u"not run: no --elevated-window"_s);
    }

    if (launcher && launcher->isVisible())
        app.hideLauncher();
    QFile::remove(output.filePath(u"keys-target.ps1"_s));
    report.insert(u"passed"_s, ok);
    QFile file(output.filePath(u"live-keys.json"_s));
    const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0;
    std::fprintf(stderr, "live keys: %s\n", ok ? "passed" : "FAILED");
    return ok && saved;
}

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
void pressDragKey()
{
    const HKL layout = ::GetKeyboardLayout(::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr));
    INPUT keys[2] {};
    for (int i = 0; i < 2; ++i) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = static_cast<WORD>(::MapVirtualKeyExW(0x29, MAPVK_VSC_TO_VK, layout));
        keys[i].ki.wScan = 0x29;
    }
    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
    ::SendInput(2, keys, sizeof(INPUT));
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
// itself, 收藏 is filled: let go, it is taken out. Whatever fails while the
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
    const auto dragToStar = [&](QJsonObject& part, bool filled, bool heldStill, const QString& picture) {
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
