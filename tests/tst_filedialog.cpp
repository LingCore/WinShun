#include "FakeFileDialog.h"
#include "FakeCustomFileDialog.h"
#include "FakePathBoxDialog.h"
#include "platform/FileDialog.h"
#include "platform/BlenderFileDialog.h"
#include "Win32Util.h"

#include <QTest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUuid>

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <string_view>

using ws::filedialog::Kind;
namespace fd = ws::filedialog;
using namespace std::chrono_literals;

namespace {
void registerClass(const wchar_t* name, const wchar_t* base = nullptr)
{
    WNDCLASSW wc {};
    if (base)
        ::GetClassInfoW(nullptr, base, &wc);
    else
        wc.lpfnWndProc = ::DefWindowProcW;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = name;
    ::RegisterClassW(&wc);
}

struct Window {
    HWND handle = nullptr;
    Window(const wchar_t* type, HWND parent = nullptr, DWORD extra = 0)
        : handle(::CreateWindowExW(0, type, L"", (parent ? WS_CHILD : WS_POPUP) | WS_VISIBLE | extra,
            -20000, -20000, 200, 100, parent, nullptr, ::GetModuleHandleW(nullptr), nullptr))
    {
    }
    ~Window() { if (handle) ::DestroyWindow(handle); }
};

struct FixtureWindow {
    HANDLE job;
    HWND window = nullptr;
    bool owns(HWND candidate) const
    {
        DWORD pid = 0;
        ::GetWindowThreadProcessId(candidate, &pid);
        const ws::win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        BOOL belongs = FALSE;
        return process.valid() && ::IsProcessInJob(process.get(), job, &belongs) && belongs;
    }
};

// A stand-in for Tessoa's own Open and Save window, run from a copy of this
// test named tessoa.exe: a hidden window of Tessoa's class owned by the
// window "owner" names (a handle, "0" for none, or "self" for one of its
// own, as Tessoa's settings windows are). It prints its handle, then waits
// for its standard input to close.
int pickerFixture(std::string_view owner)
{
    registerClass(L"Window Class");
    HWND parent = nullptr;
    if (owner == "self")
        parent = ::CreateWindowExW(0, L"Window Class", L"Tessoa", WS_OVERLAPPED, 0, 0, 200, 100,
            nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    else
        parent = reinterpret_cast<HWND>(static_cast<quintptr>(std::strtoull(owner.data(), nullptr, 10)));
    const HWND window = ::CreateWindowExW(0, L"Window Class", L"另存为", WS_POPUP | WS_CAPTION | WS_SYSMENU,
        0, 0, 400, 300, parent, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!window)
        return 1;
    std::printf("%llu\n", static_cast<unsigned long long>(reinterpret_cast<quintptr>(window)));
    std::fflush(stdout);
    char buffer[64];
    while (std::fread(buffer, 1, sizeof buffer, stdin) > 0) {
    }
    ::DestroyWindow(window);
    return 0;
}

// Runs pickerFixture in "program" and hands back its window.
struct PickerFixture {
    QProcess process;
    HWND window = nullptr;
    PickerFixture(const QString& program, const QString& owner)
    {
        process.start(program, {QStringLiteral("--tessoa-picker-fixture"), owner});
        if (!process.waitForStarted(5000))
            return;
        for (QElapsedTimer waited; !process.canReadLine() && waited.elapsed() < 5000;)
            process.waitForReadyRead(100);
        window = reinterpret_cast<HWND>(static_cast<quintptr>(process.readLine().trimmed().toULongLong()));
    }
    ~PickerFixture()
    {
        process.closeWriteChannel();
        if (!process.waitForFinished(5000))
            process.kill();
        process.waitForFinished();
    }
};

// Report the native dialog's folder and file name, then the path returned
// by Save. This separate STA process never writes the resulting file.
IFileSaveDialog* fixtureDialog;
QByteArray lastState;

QString itemPath(IShellItem* item)
{
    PWSTR name = nullptr;
    if (!item || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)))
        return {};
    const QString path = QString::fromWCharArray(name);
    ::CoTaskMemFree(name);
    return path;
}

void CALLBACK reportSaveState(HWND, UINT, UINT_PTR, DWORD)
{
    Microsoft::WRL::ComPtr<IShellItem> folder;
    fixtureDialog->GetFolder(&folder);
    PWSTR name = nullptr;
    fixtureDialog->GetFileName(&name);
    const QJsonObject state {{QStringLiteral("folder"), itemPath(folder.Get())}, {QStringLiteral("name"), QString::fromWCharArray(name)}};
    ::CoTaskMemFree(name);
    const QByteArray json = QJsonDocument(state).toJson(QJsonDocument::Compact);
    if (json != lastState) {
        lastState = json;
        std::puts(json.constData());
        std::fflush(stdout);
    }
}

int saveFixture(const QStringList& args)
{
    if (FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 1;
    const auto uninit = qScopeGuard([] { ::CoUninitialize(); });
    Microsoft::WRL::ComPtr<IFileSaveDialog> dialog;
    Microsoft::WRL::ComPtr<IShellItem> folder;
    if (FAILED(::CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))
        || FAILED(::SHCreateItemFromParsingName(reinterpret_cast<LPCWSTR>(args[2].utf16()), nullptr, IID_PPV_ARGS(&folder))))
        return 2;
    GUID client {};
    ::CoCreateGuid(&client);
    dialog->SetClientGuid(client);
    const auto clear = qScopeGuard([&] { dialog->ClearClientData(); });
    FILEOPENDIALOGOPTIONS options {};
    dialog->GetOptions(&options);
    dialog->SetOptions((options | FOS_DONTADDTORECENT | FOS_NOCHANGEDIR) & ~FOS_OVERWRITEPROMPT);
    COMDLG_FILTERSPEC filter {L"Text", L"*.txt"};
    dialog->SetFileTypes(1, &filter);
    dialog->SetTitle(reinterpret_cast<LPCWSTR>(args[3].utf16()));
    dialog->SetFolder(folder.Get());
    dialog->SetFileName(reinterpret_cast<LPCWSTR>(args[4].utf16()));
    fixtureDialog = dialog.Get();
    const UINT_PTR timer = ::SetTimer(nullptr, 0, 80, reportSaveState);
    const HRESULT result = dialog->Show(nullptr);
    ::KillTimer(nullptr, timer);
    Microsoft::WRL::ComPtr<IShellItem> saved;
    if (SUCCEEDED(result) && SUCCEEDED(dialog->GetResult(&saved)))
        std::puts(QJsonDocument(QJsonObject {{QStringLiteral("saved"), itemPath(saved.Get())}})
                      .toJson(QJsonDocument::Compact).constData());
    return 0;
}

// Match the production foreground handoff without a key or mouse movement.
// Windows may otherwise refuse a noninteractive test's SetForegroundWindow.
void focusFixture(HWND window)
{
    INPUT nothing {};
    nothing.type = INPUT_MOUSE;
    ::SendInput(1, &nothing, sizeof nothing);
    ::SetForegroundWindow(window);
}
} // namespace

class TestFileDialog : public QObject {
    Q_OBJECT
private slots:
    void pulseDialog_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("open") << QStringLiteral("file");
        QTest::newRow("save") << QStringLiteral("save");
    }

    void pulseDialog()
    {
        const QString exe = qEnvironmentVariable("WINSHUN_TEST_PULSE_EXE");
        if (exe.isEmpty())
            QSKIP("Set WINSHUN_TEST_PULSE_EXE to a Pulse executable with --picker-live");
        QFETCH(QString, mode);
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QString start = QDir::toNativeSeparators(fixture.filePath(QStringLiteral("原始目录")));
        const QString target = QDir::toNativeSeparators(fixture.filePath(QStringLiteral("目标 文件夹.txt")));
        const QString draft = mode == QStringLiteral("save") ? QStringLiteral("保留这个文件名.txt") : QString();
        QVERIFY(QDir().mkdir(start));
        QVERIFY(QDir().mkdir(target));

        auto env = QProcessEnvironment::systemEnvironment();
        for (const QString& key : {QStringLiteral("LOCALAPPDATA"), QStringLiteral("APPDATA"),
                 QStringLiteral("PULSE_TEST_DATA_DIR"), QStringLiteral("TEMP"), QStringLiteral("TMP")})
            env.insert(key, QDir::toNativeSeparators(fixture.path()));
        QProcess pulse;
        pulse.setWorkingDirectory(QFileInfo(exe).absolutePath());
        pulse.setProcessEnvironment(env);
        pulse.start(exe, {QStringLiteral("--picker-live"), mode, QStringLiteral("--init"), start,
                             QStringLiteral("--filename"), draft, QStringLiteral("--out"), fixture.filePath(QStringLiteral("result.txt"))});
        QVERIFY(pulse.waitForStarted());
        const auto cleanup = qScopeGuard([&] {
            pulse.kill();
            pulse.waitForFinished();
        });
        struct Picker {
            DWORD pid;
            HWND window = nullptr;
        } picker {static_cast<DWORD>(pulse.processId())};
        const auto findPicker = [&] {
            ::EnumWindows([](HWND window, LPARAM context) -> BOOL {
                auto& result = *reinterpret_cast<Picker*>(context);
                DWORD pid = 0;
                ::GetWindowThreadProcessId(window, &pid);
                wchar_t name[64] {};
                if (pid == result.pid && ::IsWindowVisible(window) && ::GetClassNameW(window, name, std::size(name))
                    && std::wstring_view(name) == L"PulseFolderPickerWindow") {
                    result.window = window;
                    return FALSE;
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&picker));
            return picker.window != nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(findPicker(), 5000);
        const HWND dialog = picker.window;
        const HWND address = ::GetDlgItem(dialog, 101);
        const HWND name = ::GetDlgItem(dialog, 102);
        const auto text = [](HWND edit) {
            wchar_t value[512] {};
            DWORD_PTR copied = 0;
            if (!::SendMessageTimeoutW(edit, WM_GETTEXT, std::size(value), reinterpret_cast<LPARAM>(value),
                    SMTO_ABORTIFHUNG, 500, &copied))
                return QString();
            return QString::fromWCharArray(value, static_cast<qsizetype>(copied));
        };
        // The surface appears before its first layout and initial directory are ready.
        QTRY_VERIFY(::IsWindowVisible(name));
        focusFixture(dialog);
        QTRY_COMPARE(::GetForegroundWindow(), dialog);
        QCOMPARE(text(name), draft);
        QCOMPARE(fd::kind(dialog), Kind::Folder);
        QVERIFY(!fd::goTo(dialog, fixture.filePath(QStringLiteral("missing")).toStdWString()));
        QVERIFY(!::IsWindowVisible(address));
        QVERIFY(fd::goTo(dialog, target.toStdWString()));
        QVERIFY(!fd::opensFiles(dialog, fd::kind(dialog)));
        QVERIFY(!fd::setFileName(dialog, L"other.txt"));
        QVERIFY(!fd::accept(dialog));
        QTest::qWait(500); // Pulse validates typed paths asynchronously
        QVERIFY(::IsWindowVisible(dialog));
        QVERIFY(!::IsWindowVisible(address));
        QCOMPARE(text(name), draft);
        QVERIFY(::PostMessageW(dialog, WM_KEYDOWN, VK_F4, 1));
        QTRY_VERIFY(::IsWindowVisible(address));
        QCOMPARE(QDir::cleanPath(QDir::fromNativeSeparators(text(address))),
            QDir::cleanPath(QDir::fromNativeSeparators(target)));
        QVERIFY(::PostMessageW(dialog, WM_CLOSE, 0, 0));
        QVERIFY(pulse.waitForFinished(3000));
    }

    void revealInSaveDialog_data()
    {
        QTest::addColumn<QString>("draft");
        QTest::addColumn<bool>("sameFolder");
        QTest::addColumn<bool>("visible");
        QTest::addColumn<QString>("folderName"); // set: the row marked is a folder of that name, not a file
        QTest::newRow("another folder") << QStringLiteral("我的 新文件.txt") << false << true << QString();
        QTest::newRow("already there") << QStringLiteral("my draft.txt") << true << true << QString();
        QTest::newRow("empty field") << QString() << false << true << QString();
        QTest::newRow("file type filtered") << QStringLiteral("keep.txt") << false << false << QString();
        QTest::newRow("filtered shortcut with a visible namesake") << QStringLiteral("稿件.txt") << true << false << QString();
        // Ctrl+Enter on a folder in the bar: the folder above, this one marked in it.
        QTest::newRow("a folder") << QStringLiteral("我的 新文件.txt") << false << true << QStringLiteral("定位文件夹");
        QTest::newRow("a folder with a dot in its name") << QStringLiteral("my draft.txt") << false << true << QStringLiteral("版本 2.2");
    }

    void revealInSaveDialog()
    {
        QFETCH(QString, draft);
        QFETCH(bool, sameFolder);
        QFETCH(bool, visible);
        QFETCH(QString, folderName);
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QString target = QDir::toNativeSeparators(fixture.filePath(QStringLiteral("目标 文件夹")));
        QVERIFY(QDir().mkdir(target));
        const QString leaf = !folderName.isEmpty() ? folderName
            : visible ? QStringLiteral("定位参照.txt")
            : sameFolder ? QStringLiteral("定位参照.txt.lnk") : QStringLiteral("定位参照.bin");
        if (!visible && sameFolder) {
            QFile namesake(QDir(target).filePath(QStringLiteral("定位参照.txt")));
            QVERIFY(namesake.open(QIODevice::WriteOnly));
        }
        const QString file = QDir::toNativeSeparators(QDir(target).filePath(leaf));
        if (!folderName.isEmpty()) {
            QVERIFY(QDir().mkdir(file));
        } else {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        if (sameFolder && visible) { // the requested row starts outside the visible part of the Shell list
            for (int i = 0; i < 90; ++i) {
                QFile sibling(QDir(target).filePath(QStringLiteral("000-%1.txt").arg(i)));
                QVERIFY(sibling.open(QIODevice::WriteOnly));
            }
        }
        const QString title = QUuid::createUuid().toString();
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--keep-name-fixture"),
            sameFolder ? target : QDir::toNativeSeparators(fixture.path()), title, draft});
        QVERIFY(child.waitForStarted());
        HWND window = nullptr;
        const auto stop = qScopeGuard([&] {
            if (child.state() == QProcess::NotRunning)
                return;
            DWORD owner = 0;
            if (window && ::GetWindowThreadProcessId(window, &owner) && owner == DWORD(child.processId()))
                ::PostMessageW(window, WM_CLOSE, 0, 0);
            if (!child.waitForFinished(2000)) {
                child.kill();
                child.waitForFinished();
            }
        });
        QTRY_VERIFY_WITH_TIMEOUT((window = ::FindWindowW(L"#32770", reinterpret_cast<LPCWSTR>(title.utf16()))) != nullptr, 6000);
        DWORD pid = 0;
        ::GetWindowThreadProcessId(window, &pid);
        QCOMPARE(pid, DWORD(child.processId()));
        focusFixture(window);
        QVERIFY(fd::waitForFront(window));
        QVERIFY(fd::waitForLocation(window));
        QJsonObject state;
        const auto read = [&] {
            while (child.canReadLine())
                state = QJsonDocument::fromJson(child.readLine()).object();
            return state;
        };
        QTRY_VERIFY_WITH_TIMEOUT(read().contains(QStringLiteral("name"))
            && state.value(QStringLiteral("name")).toString() == draft, 3000);
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const auto uninit = qScopeGuard([&] { if (SUCCEEDED(com)) ::CoUninitialize(); });
        // A folder is revealed by Ctrl+Enter or Ctrl+click: Ctrl is still down
        // as the row is found, and let go afterwards (GitHub #730).
        const bool gesture = !folderName.isEmpty() && visible;
        const auto key = [](WORD vk, DWORD flags) {
            INPUT in {};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.dwFlags = flags;
            ::SendInput(1, &in, sizeof(in));
        };
        const auto letGo = qScopeGuard([&] {
            if (gesture && (::GetAsyncKeyState(VK_CONTROL) & 0x8000))
                key(VK_CONTROL, KEYEVENTF_KEYUP);
        });
        if (gesture)
            key(VK_CONTROL, 0);
        QVERIFY(fd::revealFile(window, file.toStdWString()));
        QTRY_COMPARE_WITH_TIMEOUT(read().value(QStringLiteral("folder")).toString(), target, 3000);
        const auto marker = [] { return ::FindWindowW(L"WinShun.DialogFileHighlight", nullptr); };
        if (visible) {
            QTRY_VERIFY_WITH_TIMEOUT(marker() != nullptr, 1500);
            RECT bounds {};
            QVERIFY(::GetWindowRect(marker(), &bounds));
            QVERIFY(::GetWindowLongPtrW(marker(), GWL_EXSTYLE) & WS_EX_TRANSPARENT);
            QCOMPARE(::GetForegroundWindow(), window);
            // Ask the Shell which UI item is underneath the frame, independently
            // of the name lookup used by revealFile().
            Microsoft::WRL::ComPtr<IUIAutomation> uia;
            QVERIFY(SUCCEEDED(::CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))));
            Microsoft::WRL::ComPtr<IUIAutomationElement> element;
            const POINT at {bounds.left + 8, (bounds.top + bounds.bottom) / 2};
            QVERIFY(SUCCEEDED(uia->ElementFromPoint(at, &element)));
            Microsoft::WRL::ComPtr<IUIAutomationTreeWalker> walker;
            QVERIFY(SUCCEEDED(uia->get_ControlViewWalker(&walker)));
            QString highlighted;
            while (element) {
                CONTROLTYPEID type = 0;
                element->get_CurrentControlType(&type);
                if (type == UIA_ListItemControlTypeId) {
                    BSTR name = nullptr;
                    element->get_CurrentName(&name);
                    highlighted = QString::fromWCharArray(name);
                    ::SysFreeString(name);
                    // Only framed, a folder too: selected, Save would go into it instead of saving.
                    Microsoft::WRL::ComPtr<IUIAutomationSelectionItemPattern> pick;
                    BOOL selected = FALSE;
                    if (SUCCEEDED(element->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&pick))) && pick)
                        pick->get_CurrentIsSelected(&selected);
                    QVERIFY(!selected);
                    break;
                }
                Microsoft::WRL::ComPtr<IUIAutomationElement> parent;
                walker->GetParentElement(element.Get(), &parent);
                element = std::move(parent);
            }
            SHFILEINFOW info {};
            QVERIFY(::SHGetFileInfoW(reinterpret_cast<LPCWSTR>(file.utf16()), 0, &info, sizeof(info), SHGFI_DISPLAYNAME));
            QCOMPARE(highlighted, QString::fromWCharArray(info.szDisplayName));
        } else {
            QTest::qWait(150);
            QVERIFY(!marker());
        }
        QCOMPARE(read().value(QStringLiteral("name")).toString(), draft);
        QVERIFY(::IsWindowVisible(window));
        // A folder's frame stays until the next press (at most 8 s), a file's
        // goes after 1.5 s. Letting go of the gesture's keys and moving the
        // pointer are not a press.
        if (gesture) {
            key(VK_CONTROL, KEYEVENTF_KEYUP);
            QTest::qWait(300);
            QVERIFY2(marker() != nullptr, "the frame went with the gesture's own Ctrl let go");
            for (const LONG step : {3L, -3L}) {
                INPUT move {};
                move.type = INPUT_MOUSE;
                move.mi.dx = step;
                move.mi.dwFlags = MOUSEEVENTF_MOVE;
                ::SendInput(1, &move, sizeof(move));
                QTest::qWait(120);
            }
            QTest::qWait(2000);
            QVERIFY2(marker() != nullptr, "the frame went with the pointer moved");
            key(VK_F13, 0); // the next thing done
            key(VK_F13, KEYEVENTF_KEYUP);
            QTRY_VERIFY_WITH_TIMEOUT(!marker(), 1000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(!marker(), 2200);
        if (!draft.isEmpty()) {
            // Now the test user clicks Save. The dialog returns a path without creating it.
            QVERIFY(::PostMessageW(window, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED),
                reinterpret_cast<LPARAM>(::GetDlgItem(window, IDOK))));
            QVERIFY(child.waitForFinished(5000));
            QCOMPARE(read().value(QStringLiteral("saved")).toString(), QDir::toNativeSeparators(QDir(target).filePath(draft)));
        }
    }

    // Explicit opt-in: only an independently started factory-settings fixture,
    // never an existing Blender instance or its possibly unsaved scene.
    void realBlenderFileView()
    {
        const QString stateFile = qEnvironmentVariable("WINSHUN_TEST_BLENDER_STATE");
        const DWORD expectedPid = qEnvironmentVariableIntValue("WINSHUN_TEST_BLENDER_PID");
        if (stateFile.isEmpty() || !expectedPid)
            QSKIP("Set WINSHUN_TEST_BLENDER_STATE/PID to an isolated Blender fixture");
        const auto state = [&] {
            QFile file(stateFile);
            return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
        };
        const QJsonObject initial = state();
        QCOMPARE(initial.value(QStringLiteral("pid")).toInteger(), qint64(expectedPid));
        HWND window = nullptr;
        HWND main = nullptr;
        for (const QJsonValue& value : initial.value(QStringLiteral("windows")).toArray()) {
            const QJsonObject item = value.toObject();
            if (!item.value(QStringLiteral("visible")).toBool() || item.value(QStringLiteral("class")).toString() != QStringLiteral("GHOST_WindowClass"))
                continue;
            const HWND candidate = reinterpret_cast<HWND>(static_cast<quintptr>(item.value(QStringLiteral("hwnd")).toInteger()));
            DWORD pid = 0;
            ::GetWindowThreadProcessId(candidate, &pid);
            QCOMPARE(pid, expectedPid);
            if (ws::blenderdialog::isOne(candidate))
                window = candidate;
            else if (!item.value(QStringLiteral("owner")).toInteger())
                main = candidate;
        }
        QVERIFY(window);
        QCOMPARE(fd::kind(window), Kind::Open);
        QVERIFY(main);
        const auto command = [&](const QJsonObject& action) {
            const QString path = QFileInfo(stateFile).dir().filePath(QStringLiteral("blender-command.json"));
            QElapsedTimer wait;
            wait.start();
            while (QFile::exists(path) && wait.elapsed() < 5000)
                QTest::qWait(20);
            QSaveFile file(path);
            return !QFile::exists(path) && file.open(QIODevice::WriteOnly)
                && file.write(QJsonDocument(action).toJson()) > 0 && file.commit();
        };
        QCOMPARE(fd::kind(main), Kind::None);
        QVERIFY(!ws::blenderdialog::goTo(main, L"C:\\"));
        QVERIFY(!fd::accept(main));
        QVERIFY(!fd::goTo(window, L"C:\\WinShun-143-nonexistent-36fd27b5"));
        QVERIFY(command({{QStringLiteral("extension"), QStringLiteral("off")}}));
        QTRY_COMPARE_WITH_TIMEOUT(fd::kind(window), Kind::None, 4000);
        QVERIFY(!fd::goTo(window, QDir::tempPath().toStdWString()));
        QVERIFY(!fd::accept(window));
        QVERIFY(command({{QStringLiteral("extension"), QStringLiteral("on")}}));
        QTRY_COMPARE_WITH_TIMEOUT(fd::kind(window), Kind::Open, 4000);
        focusFixture(window);
        QTRY_COMPARE(::GetForegroundWindow(), window);
        const auto browser = [&] { const QJsonArray views = state().value(QStringLiteral("browsers")).toArray(); return views.isEmpty() ? QJsonObject() : views.first().toObject(); };
        const QString oldName = browser().value(QStringLiteral("filename")).toString();
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString leaf = QStringLiteral("目标 图纸.dwg");
        QVERIFY(QDir(root.path()).mkdir(leaf));
        const QString target = QDir::toNativeSeparators(root.path() + QLatin1Char('/') + leaf);
        focusFixture(window);
        QVERIFY(fd::waitForFront(window));
        QVERIFY(fd::goTo(window, target.toStdWString()));
        const auto shown = [&] {
            return QDir::toNativeSeparators(QDir::cleanPath(browser().value(QStringLiteral("directory")).toString()));
        };
        QTRY_COMPARE_WITH_TIMEOUT(shown(), target, 4000);
        QCOMPARE(browser().value(QStringLiteral("filename")).toString(), oldName);
        QVERIFY(::IsWindowVisible(window));
        const QString name = QStringLiteral("选中的文件.blend");
        const QString selected = target + QLatin1Char('\\') + name;
        QVERIFY(QFile::copy(initial.value(QStringLiteral("sample")).toString(), selected));
        focusFixture(window);
        QVERIFY(fd::waitForFront(window));
        QVERIFY(fd::setFileName(window, name.toStdWString()));
        QTRY_COMPARE_WITH_TIMEOUT(browser().value(QStringLiteral("filename")).toString(), name, 4000);
        QCOMPARE(shown(), target);
        QVERIFY(::IsWindowVisible(window));
        focusFixture(window);
        QVERIFY(fd::waitForFront(window));
        QVERIFY(fd::accept(window));
        QTRY_VERIFY_WITH_TIMEOUT(!::IsWindow(window), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(QDir::toNativeSeparators(state().value(QStringLiteral("filepath")).toString()), selected, 5000);
        QVERIFY(command({{QStringLiteral("save_as"), true}}));
        HWND save = nullptr;
        const auto findSave = [&] {
            for (const QJsonValue& value : state().value(QStringLiteral("windows")).toArray()) {
                const HWND candidate = reinterpret_cast<HWND>(static_cast<quintptr>(value.toObject().value(QStringLiteral("hwnd")).toInteger()));
                DWORD pid = 0;
                ::GetWindowThreadProcessId(candidate, &pid);
                if (pid == expectedPid && ws::blenderdialog::isOne(candidate) && fd::kind(candidate) == Kind::Save)
                    save = candidate;
            }
            return save != nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(findSave(), 5000);
        focusFixture(save);
        QTRY_COMPARE(::GetForegroundWindow(), save);
        QVERIFY(fd::goTo(save, target.toStdWString()));
        QVERIFY(fd::setFileName(save, selected.toStdWString()));
        QVERIFY(!fd::accept(save)); // Save/Export is always confirmed in Blender
        QVERIFY(::IsWindow(save));
        QVERIFY(command({{QStringLiteral("cancel"), true}}));
        QTRY_VERIFY_WITH_TIMEOUT(!::IsWindow(save), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(state().value(QStringLiteral("browsers")).toArray().isEmpty(), 5000);
    }


    void customNavigation_data()
    {
        QTest::addColumn<QString>("leaf");
        QTest::newRow("folder") << QStringLiteral("target");
        QTest::newRow("file-like folder") << QStringLiteral("target.dwg");
        QTest::newRow("unicode and spaces") << QStringLiteral("图纸 项目");
    }

    void customNavigation()
    {
        if (QFileInfo(QCoreApplication::applicationFilePath()).fileName().compare(QStringLiteral("acad.exe"), Qt::CaseInsensitive))
            QSKIP("Run ctest -R tst_filedialog: the CAD cases use its isolated acad.exe fixture");
        QFETCH(QString, leaf);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir(leaf));
        const std::wstring target = QDir::toNativeSeparators(root.path() + QLatin1Char('/') + leaf).toStdWString();
        fakedialog::CustomFileDialog dialog;
        QVERIFY(dialog.valid());
        QCOMPARE(fd::kind(dialog.handle()), Kind::Legacy);
        QCOMPARE(fd::fileType(dialog.handle()), std::wstring(L"Drawing (*.dwg)"));
        // Ctrl+Enter opens a file only where its button opens one (#353).
        QVERIFY(!fd::opensFiles(dialog.handle(), Kind::Legacy));
        dialog.setAcceptText(L"打开(&O)");
        QVERIFY(fd::opensFiles(dialog.handle(), Kind::Legacy));
        dialog.setAcceptText(L"&Open");
        QVERIFY(fd::opensFiles(dialog.handle(), Kind::Legacy));
        dialog.setAcceptText(L"保存(&S)");
        QVERIFY(!fd::opensFiles(dialog.handle(), Kind::Legacy));
        QVERIFY(!fd::opensFiles(dialog.handle(), Kind::Save));
        QVERIFY(fd::goTo(dialog.handle(), target));
        QCOMPARE(dialog.entered(), std::vector<std::wstring> {target + L'\\'});
        QCOMPARE(dialog.fileName(), std::wstring(L"keep-name.dwg"));
        QVERIFY(dialog.notifications() >= 2); // path and restored name reached the owner's model
        QVERIFY(!dialog.accepted());
        QVERIFY(::IsWindow(dialog.handle()));
        QVERIFY(fd::setFileName(dialog.handle(), L"selected.dwg"));
        QCOMPARE(dialog.fileName(), std::wstring(L"selected.dwg"));
        QVERIFY(fd::accept(dialog.handle()));
        QTRY_VERIFY(dialog.accepted());
    }

    void customRejectsAmbiguity_data()
    {
        QTest::addColumn<int>("missing");
        QTest::newRow("file type missing") << 0;
        QTest::newRow("file list missing") << 1;
        QTest::newRow("cancel missing") << 2;
        QTest::newRow("multiple editable combos") << 3;
    }

    void customRejectsAmbiguity()
    {
        if (QFileInfo(QCoreApplication::applicationFilePath()).fileName().compare(QStringLiteral("acad.exe"), Qt::CaseInsensitive))
            QSKIP("Run ctest -R tst_filedialog: the CAD cases use its isolated acad.exe fixture");
        QFETCH(int, missing);
        fakedialog::CustomFileDialog dialog;
        QVERIFY(dialog.valid());
        switch (missing) {
        case 0: dialog.withoutType(); break;
        case 1: dialog.withoutList(); break;
        case 2: dialog.withoutCancel(); break;
        case 3: dialog.ambiguousName(); break;
        }
        QCOMPARE(fd::kind(dialog.handle()), Kind::None);
        QVERIFY(!fd::goTo(dialog.handle(), L"C:\\"));
        QCOMPARE(dialog.fileName(), std::wstring(L"keep-name.dwg"));
        QCOMPARE(dialog.notifications(), 0);
        QVERIFY(!dialog.accepted());
    }

    void customRejectsMissingFolder()
    {
        if (QFileInfo(QCoreApplication::applicationFilePath()).fileName().compare(QStringLiteral("acad.exe"), Qt::CaseInsensitive))
            QSKIP("Run ctest -R tst_filedialog: the CAD cases use its isolated acad.exe fixture");
        fakedialog::CustomFileDialog dialog;
        QVERIFY(dialog.valid());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const std::wstring target = QDir::toNativeSeparators(root.path() + QStringLiteral("/gone")).toStdWString();
        QVERIFY(!fd::goTo(dialog.handle(), target));
        QCOMPARE(dialog.fileName(), std::wstring(L"keep-name.dwg"));
        QCOMPARE(dialog.notifications(), 0);
        QVERIFY(!dialog.accepted());
    }

    void customRejectsOtherProgram()
    {
        if (!QFileInfo(QCoreApplication::applicationFilePath()).fileName().compare(QStringLiteral("acad.exe"), Qt::CaseInsensitive))
            QSKIP("This negative case runs separately with the unmodified test executable name");
        fakedialog::CustomFileDialog dialog;
        QVERIFY(dialog.valid());
        QCOMPARE(fd::kind(dialog.handle()), Kind::None);
        QVERIFY(!fd::goTo(dialog.handle(), QDir::tempPath().toStdWString()));
        QCOMPARE(dialog.fileName(), std::wstring(L"keep-name.dwg"));
        QCOMPARE(dialog.notifications(), 0);
        QVERIFY(!dialog.accepted());
    }

    // Tessoa's own Open and Save window (its 接管打开 / 另存为窗口): a window
    // of tessoa.exe owned by one of the calling program's. It is named, never
    // driven: no kind(), so nothing is typed into it.
    void tessoaPicker()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const QString tessoa = folder.filePath(QStringLiteral("tessoa.exe"));
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), tessoa));
        registerClass(L"WsPickerCaller");
        const Window caller(L"WsPickerCaller");
        QVERIFY(caller.handle);
        const QString callerHandle = QString::number(reinterpret_cast<quintptr>(caller.handle));
        {
            PickerFixture picker(tessoa, callerHandle);
            QVERIFY(picker.window);
            QVERIFY(fd::isTessoaPicker(picker.window));
            QCOMPARE(fd::kind(picker.window), Kind::None);
            QVERIFY(!fd::goTo(picker.window, QDir::tempPath().toStdWString()));
            QVERIFY(!fd::setFileName(picker.window, L"unused.txt"));
        }
        {
            PickerFixture mainWindow(tessoa, QStringLiteral("0")); // Tessoa's own windows
            QVERIFY(mainWindow.window);
            QVERIFY(!fd::isTessoaPicker(mainWindow.window));
        }
        {
            PickerFixture settings(tessoa, QStringLiteral("self"));
            QVERIFY(settings.window);
            QVERIFY(!fd::isTessoaPicker(settings.window));
        }
        {
            PickerFixture other(QCoreApplication::applicationFilePath(), callerHandle); // another program
            QVERIFY(other.window);
            QVERIFY(!fd::isTessoaPicker(other.window));
        }
        const Window ownedHere(L"WsPickerCaller");
        ::SetWindowLongPtrW(ownedHere.handle, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(caller.handle));
        QVERIFY(!fd::isTessoaPicker(ownedHere.handle));
        QVERIFY(!fd::isTessoaPicker(nullptr));
    }

    void initTestCase()
    {
        for (const auto* name : {L"TSelectFolderForm", L"TSelectDirDlg", L"TFolderTreeView", L"TStartMenuFolderTreeView"})
            registerClass(name);
        for (const auto* name : {L"TNewPathEdit", L"TNewEdit", L"TEdit"})
            registerClass(name, L"Edit");
    }

    void innoFolder_data()
    {
        QTest::addColumn<QString>("form");
        QTest::addColumn<QString>("edit");
        QTest::newRow("current") << QStringLiteral("TSelectFolderForm") << QStringLiteral("TNewPathEdit");
        QTest::newRow("inno6") << QStringLiteral("TSelectDirDlg") << QStringLiteral("TNewEdit");
        QTest::newRow("old-edit") << QStringLiteral("TSelectDirDlg") << QStringLiteral("TEdit");
    }

    void innoFolder()
    {
        QFETCH(QString, form);
        QFETCH(QString, edit);
        Window dialog(form.toStdWString().c_str());
        Window tree(L"TFolderTreeView", dialog.handle);
        Window box(edit.toStdWString().c_str(), dialog.handle);
        QVERIFY(dialog.handle && tree.handle && box.handle);
        QCOMPARE(fd::kind(dialog.handle), Kind::Folder);
        for (const auto* path : {L"D:\\", L"D:\\新 项目\\软件", L"\\\\server\\share\\工具"}) {
            QVERIFY(fd::goTo(dialog.handle, path));
            QCOMPARE(fd::currentFolder(dialog.handle), std::wstring(path));
            QVERIFY(::IsWindow(dialog.handle));
        }
        QVERIFY(!fd::setFileName(dialog.handle, L"unwanted.exe"));
        QVERIFY(!fd::accept(dialog.handle));
        ::EnableWindow(box.handle, FALSE);
        QCOMPARE(fd::kind(dialog.handle), Kind::None);
        ::EnableWindow(box.handle, TRUE);
        ::ShowWindow(box.handle, SW_HIDE);
        QCOMPARE(fd::kind(dialog.handle), Kind::None);
    }

    // A window that takes a folder in a box of its own (pathbox, Bandizip's
    // kind): a folder picker whose place is what the box holds. Going there
    // writes the box and confirms nothing; there is no file name to give it.
    // Known once, it stays one while the user types in its box.
    void pathBoxFolder()
    {
        fakepathbox::TreeBoxDialog dialog;
        QVERIFY(dialog.valid());
        QCOMPARE(fd::kind(dialog.handle()), Kind::Folder);
        QCOMPARE(fd::currentFolder(dialog.handle()), std::wstring(L"C:\\Users"));
        QVERIFY(fd::waitForLocation(dialog.handle()));
        for (const auto* path : {L"D:\\", L"D:\\新 项目\\软件.zip", L"\\\\server\\share\\工具"}) {
            QVERIFY(fd::goTo(dialog.handle(), path));
            QCOMPARE(fd::currentFolder(dialog.handle()), std::wstring(path));
            QTRY_COMPARE(dialog.shown(), std::wstring(path)); // told of the edit: posted
        }
        QVERIFY(!fd::setFileName(dialog.handle(), L"unwanted.exe"));
        QVERIFY(!fd::accept(dialog.handle()));
        QVERIFY(dialog.answers().empty());
        QCOMPARE(fd::fileType(dialog.handle()), std::wstring());
        ::SetWindowTextW(dialog.edit(), L"");
        QCOMPARE(fd::kind(dialog.handle()), Kind::Folder);
        ::EnableWindow(dialog.combo(), FALSE);
        QCOMPARE(fd::kind(dialog.handle()), Kind::None);

        fakepathbox::TreeBoxDialog search(L"type to search");
        QCOMPARE(fd::kind(search.handle()), Kind::None);
        QVERIFY(!fd::goTo(search.handle(), QDir::tempPath().toStdWString()));
        QCOMPARE(search.path(), std::wstring(L"type to search"));
    }

    void rejectLookalikes()
    {
        Window dialog(L"TSelectFolderForm");
        Window tree(L"TStartMenuFolderTreeView", dialog.handle);
        Window box(L"TNewPathEdit", dialog.handle);
        QCOMPARE(fd::kind(dialog.handle), Kind::None);
        Window other(L"#32770");
        Window otherTree(L"TFolderTreeView", other.handle);
        Window otherEdit(L"TNewPathEdit", other.handle);
        QCOMPARE(fd::kind(other.handle), Kind::None);
        Window readonlyDialog(L"TSelectFolderForm");
        Window readonlyTree(L"TFolderTreeView", readonlyDialog.handle);
        Window readonlyEdit(L"TNewPathEdit", readonlyDialog.handle, ES_READONLY);
        QCOMPARE(fd::kind(readonlyDialog.handle), Kind::None);
    }

    // The address bar gets the folder with a trailing backslash, so it can
    // only resolve a folder ("a.txt" too), and the file name box nothing.
    void addressBar_data()
    {
        QTest::addColumn<QString>("leaf"); // under a temporary folder; empty: that drive's root
        QTest::addColumn<bool>("slash"); // asked for with the backslash already
        QTest::newRow("folder") << QStringLiteral("target") << false;
        QTest::newRow("with backslash") << QStringLiteral("target") << true;
        QTest::newRow("named like a file") << QStringLiteral("a.txt") << false;
        QTest::newRow("non-ascii, space") << QStringLiteral("目标 文件夹") << false;
        QTest::newRow("drive root") << QString() << false;
    }

    void addressBar()
    {
        QFETCH(QString, leaf);
        QFETCH(bool, slash);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString base = QDir::toNativeSeparators(root.path());
        if (!leaf.isEmpty())
            QVERIFY(QDir(root.path()).mkdir(leaf));
        QString folder = leaf.isEmpty() ? base.left(3) : base + QLatin1Char('\\') + leaf; // "C:\"
        if (slash)
            folder += QLatin1Char('\\');
        fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
        QVERIFY(dialog.valid());
        QCOMPARE(fd::kind(dialog.handle()), Kind::Open);
        QVERIFY(fd::goTo(dialog.handle(), folder.toStdWString()));
        QCOMPARE(dialog.entered().size(), std::size_t(1));
        const QString typed = folder.endsWith(QLatin1Char('\\')) ? folder : folder + QLatin1Char('\\');
        QCOMPARE(QString::fromStdWString(dialog.entered().front()), typed);
        QCOMPARE(QString::fromStdWString(fd::currentFolder(dialog.handle())),
            QDir::toNativeSeparators(QDir::cleanPath(folder)));
        QCOMPARE(QString::fromStdWString(dialog.fileName()), QString());
    }

    // No text box yet: one click on the crumbs makes it. A dialog that is
    // not DPI aware never shows the one it makes, which is used all the same
    // (not the file name box and OK).
    void addressBarByClick_data()
    {
        QTest::addColumn<bool>("shown");
        QTest::newRow("shown") << true;
        QTest::newRow("left hidden (not DPI aware)") << false;
    }

    void addressBarByClick()
    {
        QFETCH(bool, shown);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir(QStringLiteral("target")));
        const QString base = QDir::toNativeSeparators(root.path());
        const QString folder = base + QStringLiteral("\\target");
        fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString(),
            shown ? fakedialog::AddressBox::ShownByClick : fakedialog::AddressBox::HiddenByClick);
        QVERIFY(dialog.valid());
        // From another thread, as by the app's worker: this one takes the
        // posted click (and the messages sent) meanwhile, and must till it is
        // done: GetWindowText among them waits on these windows with no timeout.
        auto going = std::async(std::launch::async, [&] { return fd::goTo(dialog.handle(), folder.toStdWString()); });
        while (going.wait_for(0ms) != std::future_status::ready)
            QTest::qWait(5);
        QVERIFY(going.get());
        QVERIFY(dialog.clicks() >= 1); // one, but another if this thread was held up past 300 ms
        QCOMPARE(dialog.entered().size(), std::size_t(1));
        QCOMPARE(QString::fromStdWString(dialog.entered().front()), folder + QLatin1Char('\\'));
        QCOMPARE(QString::fromStdWString(fd::currentFolder(dialog.handle())), folder);
        QCOMPARE(QString::fromStdWString(dialog.fileName()), QString());
    }

    // A folder gone by the time the dialog would go there, or a file: nothing
    // is typed anywhere (the file name box and OK would get an error box).
    void addressBarGone()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString base = QDir::toNativeSeparators(root.path());
        QFile file(root.filePath(QStringLiteral("note.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
        QVERIFY(dialog.valid());
        const std::wstring before = dialog.address();
        for (const QString& gone : {base + QStringLiteral("\\gone"), base + QStringLiteral("\\note.txt")}) {
            QVERIFY(!fd::goTo(dialog.handle(), gone.toStdWString()));
            QVERIFY(dialog.entered().empty());
            QCOMPARE(QString::fromStdWString(dialog.fileName()), QString());
            QCOMPARE(QString::fromStdWString(dialog.address()), QString::fromStdWString(before));
        }
    }

    void realInnoPicker()
    {
        const QString setup = qEnvironmentVariable("WINSHUN_TEST_INNO_SETUP");
        if (setup.isEmpty())
            QSKIP("Set WINSHUN_TEST_INNO_SETUP to the compiled tests/fixtures/inno-folder.iss");
        // Separate desktop: no focus, clicks or windows on the user's desktop.
        std::wstring desktopName = (QStringLiteral("WinShunDialogTest-")
            + QUuid::createUuid().toString(QUuid::Id128)).toStdWString();
        HDESK desktop = ::CreateDesktopW(desktopName.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        QVERIFY(desktop);
        const auto closeDesktop = qScopeGuard([&] { ::CloseDesktop(desktop); });
        const ws::win32::UniqueHandle job(::CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        QVERIFY(::SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof limits));
        STARTUPINFOW startup {sizeof startup};
        startup.lpDesktop = desktopName.data();
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_SHOWNOACTIVATE;
        PROCESS_INFORMATION info {};
        std::wstring command = L"\"" + setup.toStdWString() + L"\" /SP- /LOG=\"" + setup.toStdWString() + L".log\"";
        QVERIFY(::CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED,
            nullptr, nullptr, &startup, &info));
        const ws::win32::UniqueHandle process(info.hProcess), thread(info.hThread);
        QVERIFY(::AssignProcessToJobObject(job.get(), process.get()));
        QVERIFY(::ResumeThread(thread.get()) != static_cast<DWORD>(-1));
        FixtureWindow browse {job.get()};
        const auto findBrowse = [&] {
            ::EnumDesktopWindows(desktop, [](HWND window, LPARAM context) -> BOOL {
                auto& found = *reinterpret_cast<FixtureWindow*>(context);
                if (!found.owns(window))
                    return TRUE;
                wchar_t name[64] {};
                ::GetClassNameW(window, name, 64);
                if (std::wcscmp(name, L"TWizardForm") != 0)
                    return TRUE;
                ::EnumChildWindows(window, [](HWND child, LPARAM out) -> BOOL {
                    wchar_t title[128] {}, name[64] {};
                    ::GetWindowTextW(child, title, 128);
                    ::GetClassNameW(child, name, 64);
                    const QString caption = QString::fromWCharArray(title).remove(u'&');
                    if (::IsWindowVisible(child) && caption.startsWith(QStringLiteral("Browse"))
                        && caption.size() < 20) {
                        qInfo() << "Browse button:" << QString::fromWCharArray(name) << caption;
                        reinterpret_cast<FixtureWindow*>(out)->window = child;
                    }
                    return TRUE;
                }, context);
                return TRUE;
            }, reinterpret_cast<LPARAM>(&browse));
            return browse.window != nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(findBrowse(), 10000);
        QVERIFY(::PostMessageW(::GetParent(browse.window), WM_COMMAND,
            MAKEWPARAM(::GetDlgCtrlID(browse.window), BN_CLICKED), reinterpret_cast<LPARAM>(browse.window)));
        FixtureWindow picker {job.get()};
        const auto findPicker = [&] {
            ::EnumDesktopWindows(desktop, [](HWND window, LPARAM context) -> BOOL {
                auto& found = *reinterpret_cast<FixtureWindow*>(context);
                if (!found.owns(window))
                    return TRUE;
                wchar_t name[64] {};
                ::GetClassNameW(window, name, 64);
                if (std::wcscmp(name, L"TSelectFolderForm") == 0 || std::wcscmp(name, L"TSelectDirDlg") == 0)
                    found.window = window;
                return TRUE;
            }, reinterpret_cast<LPARAM>(&picker));
            return picker.window != nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(findPicker(), 10000);
        const HWND dialog = picker.window;
        wchar_t actualClass[64] {};
        ::GetClassNameW(dialog, actualClass, 64);
        qInfo() << "Real Inno picker:" << QString::fromWCharArray(actualClass);
        QTRY_COMPARE_WITH_TIMEOUT(fd::kind(dialog), Kind::Folder, 5000);
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const std::wstring target = QDir::toNativeSeparators(folder.path()).toStdWString();
        QVERIFY(fd::goTo(dialog, target));
        QCOMPARE(fd::currentFolder(dialog), target);
        QTest::qWait(200);
        QVERIFY(::IsWindowVisible(dialog)); // navigation never accepts the dialog
        QVERIFY(!fd::accept(dialog));
        QVERIFY(!fd::setFileName(dialog, L"unused.exe"));
    }
};

int main(int argc, char** argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--tessoa-picker-fixture")
        return pickerFixture(argv[2]);
    QCoreApplication app(argc, argv);
    if (argc == 5 && std::string_view(argv[1]) == "--keep-name-fixture")
        return saveFixture(app.arguments());
    TestFileDialog test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_filedialog.moc"
