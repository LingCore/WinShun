#include "FixtureIme.h"
#include "FakeFileDialog.h"
#include "FakeCustomFileDialog.h"
#include "FakePathBoxDialog.h"
#include "FakePulsePickerDialog.h"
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
#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>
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
int pickerFixture(std::string_view owner, bool dedicatedClass)
{
    registerClass(L"Window Class");
    registerClass(L"tessoa.picker");
    HWND parent = nullptr;
    if (owner == "self")
        parent = ::CreateWindowExW(0, L"Window Class", L"Tessoa", WS_OVERLAPPED, 0, 0, 200, 100,
            nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    else
        parent = reinterpret_cast<HWND>(static_cast<quintptr>(std::strtoull(owner.data(), nullptr, 10)));
    const HWND window = ::CreateWindowExW(0, dedicatedClass ? L"tessoa.picker" : L"Window Class", L"另存为",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 0, 400, 300, parent, nullptr, ::GetModuleHandleW(nullptr), nullptr);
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

// A cross-process stand-in for a frozen/white-screened Open dialog: creates
// FakeFileDialog, prints its handle, then blocks on stdin without pumping
// messages until the parent closes stdin; drains queued messages on wake and
// reports whether goByName ever accepted IDOK or changed the draft file name.
int stalledDialogFixture(const QString& startFolder, bool hasBox)
{
    fakedialog::OpenDialog dialog(startFolder.toStdWString(),
        hasBox ? fakedialog::AddressBox::Hidden : fakedialog::AddressBox::ShownByClick);
    if (!dialog.valid())
        return 1;
    dialog.enableNameFallback();
    dialog.setFileName(L"keep-me.cdr");
    std::printf("%llu\n", static_cast<unsigned long long>(reinterpret_cast<quintptr>(dialog.handle())));
    std::fflush(stdout);
    char buffer[64];
    while (std::fread(buffer, 1, sizeof buffer, stdin) > 0) {
    }
    MSG msg {};
    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    const QByteArray name = QString::fromStdWString(dialog.fileName()).toUtf8();
    std::printf("%d\n%s\n", dialog.nameAccepted(), name.constData());
    std::fflush(stdout);
    return 0;
}

// Runs pickerFixture in "program" and hands back its window.
struct PickerFixture {
    QProcess process;
    HWND window = nullptr;
    PickerFixture(const QString& program, const QString& owner, bool dedicatedClass = false)
    {
        process.start(program, {QStringLiteral("--tessoa-picker-fixture"), owner, QString::number(dedicatedClass)});
        if (!process.waitForStarted(5000))
            return;
        QElapsedTimer waited;
        waited.start();
        while (!process.canReadLine() && waited.elapsed() < 5000)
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

int openSelectionFixture(const QStringList& args)
{
    if (FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 1;
    const auto uninit = qScopeGuard([] { ::CoUninitialize(); });
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    Microsoft::WRL::ComPtr<IShellItem> folder;
    if (FAILED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))
        || FAILED(::SHCreateItemFromParsingName(reinterpret_cast<LPCWSTR>(args[2].utf16()), nullptr, IID_PPV_ARGS(&folder))))
        return 2;
    GUID client {};
    ::CoCreateGuid(&client);
    dialog->SetClientGuid(client);
    const auto clear = qScopeGuard([&] { dialog->ClearClientData(); });
    FILEOPENDIALOGOPTIONS options {};
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_DONTADDTORECENT | FOS_NOCHANGEDIR | FOS_ALLOWMULTISELECT);
    dialog->SetTitle(reinterpret_cast<LPCWSTR>(args[3].utf16()));
    dialog->SetFolder(folder.Get());
    dialog->Show(nullptr);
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
        // The title is set before Show. As in selectionInOpenAndSaveDialogs,
        // hand off the foreground only once the native picker is visible.
        QTRY_VERIFY_WITH_TIMEOUT((window = ::FindWindowW(L"#32770", reinterpret_cast<LPCWSTR>(title.utf16()))) != nullptr
                && ::IsWindowVisible(window) && fd::kind(window) == Kind::Save,
            6000);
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

    // Tessoa's own Open and Save window: API 3 (0.33.1+) uses dedicated class
    // tessoa.picker (Kind::Tessoa); older versions share "Window Class" with a
    // cross-process owner (Kind::None, copy-only). Win32 dialog helpers never
    // type into or accept either one directly.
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
        for (const auto& owner : {callerHandle, QStringLiteral("0")}) {
            PickerFixture picker(tessoa, owner, true);
            QVERIFY(picker.window);
            QVERIFY(fd::isTessoaPicker(picker.window));
            QCOMPARE(fd::kind(picker.window), Kind::Tessoa);
            QVERIFY(!fd::opensFiles(picker.window, fd::kind(picker.window)));
            QVERIFY(!fd::goTo(picker.window, QDir::tempPath().toStdWString()));
            QVERIFY(!fd::revealFile(picker.window, (QDir::tempPath() + QStringLiteral("\\unused.txt")).toStdWString()));
            QVERIFY(!fd::setFileName(picker.window, L"unused.txt"));
            QVERIFY(!fd::accept(picker.window)); // selecting a search result must not confirm Open or Save
        }
        {
            PickerFixture other(QCoreApplication::applicationFilePath(), callerHandle, true);
            QVERIFY(other.window);
            QVERIFY(!fd::isTessoaPicker(other.window)); // the class alone does not identify Tessoa
            QCOMPARE(fd::kind(other.window), Kind::None);
        }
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

    // Known folders (Desktop, Documents...) often appear in the breadcrumb bar
    // by their localized display name ("地址: 桌面") without a drive letter.
    void knownFolderAddress()
    {
        // Query Desktop / This PC display names on a helper thread that owns its own COM apartment,
        // leaving the test thread without COM initialized so fd::currentFolder() must initialize it itself.
        std::wstring display;
        std::wstring expected;
        std::wstring pcDisplay;
        bool gotDesktop = false;
        std::thread([&] {
            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            const auto uninit = qScopeGuard([com] {
                if (SUCCEEDED(com))
                    ::CoUninitialize();
            });
            PIDLIST_ABSOLUTE pidl = nullptr;
            PWSTR name = nullptr;
            PWSTR path = nullptr;
            if (SUCCEEDED(::SHGetKnownFolderIDList(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr, &pidl)) && pidl) {
                const auto freePidl = qScopeGuard([&] { ::ILFree(pidl); });
                if (SUCCEEDED(::SHGetNameFromIDList(pidl, SIGDN_NORMALDISPLAY, &name)) && name) {
                    display = name;
                    ::CoTaskMemFree(name);
                }
            }
            if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr, &path)) && path) {
                expected = path;
                ::CoTaskMemFree(path);
            }
            gotDesktop = !display.empty() && !expected.empty();

            PIDLIST_ABSOLUTE pcPidl = nullptr;
            PWSTR pcName = nullptr;
            if (SUCCEEDED(::SHGetKnownFolderIDList(FOLDERID_ComputerFolder, KF_FLAG_DEFAULT, nullptr, &pcPidl)) && pcPidl) {
                const auto freePc = qScopeGuard([&] { ::ILFree(pcPidl); });
                if (SUCCEEDED(::SHGetNameFromIDList(pcPidl, SIGDN_NORMALDISPLAY, &pcName)) && pcName) {
                    pcDisplay = pcName;
                    ::CoTaskMemFree(pcName);
                }
            }
        }).join();
        QVERIFY(gotDesktop);

        fakedialog::OpenDialog desktopDialog(display);
        QVERIFY(desktopDialog.valid());
        const QString want = QDir::toNativeSeparators(QString::fromStdWString(expected)).toLower();
        QCOMPARE(QString::fromStdWString(fd::currentFolder(desktopDialog.handle())).toLower(), want);

        // Non-filesystem places ("此电脑" / "This PC") still return empty.
        if (!pcDisplay.empty()) {
            fakedialog::OpenDialog pcDialog(pcDisplay);
            QVERIFY(pcDialog.valid());
            QCOMPARE(fd::currentFolder(pcDialog.handle()), std::wstring());
        }
    }

    // GitHub #845: reading the selected file or folder from real Windows Open
    // and Save dialogs (IFileOpenDialog / IFileSaveDialog) for Space preview.
    void selectionInOpenAndSaveDialogs()
    {
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QString dir = QDir::toNativeSeparators(fixture.path());
        const QString mdPath = QDir::toNativeSeparators(fixture.filePath(QStringLiteral("alpha-notes.md")));
        const QString txtPath = QDir::toNativeSeparators(fixture.filePath(QStringLiteral("beta-summary.txt")));
        const QString subPath = QDir::toNativeSeparators(fixture.filePath(QStringLiteral("project-docs")));
        {
            QFile md(mdPath);
            QVERIFY(md.open(QIODevice::WriteOnly));
            md.write("# Notes\n");
            QFile txt(txtPath);
            QVERIFY(txt.open(QIODevice::WriteOnly));
            txt.write("Summary\n");
            QVERIFY(QDir().mkdir(subPath));
        }

        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const auto uninit = qScopeGuard([&] { if (SUCCEEDED(com)) ::CoUninitialize(); });
        Microsoft::WRL::ComPtr<IUIAutomation> uia;
        QVERIFY(SUCCEEDED(::CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia)))
            || SUCCEEDED(::CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))));

        const auto selectInDialog = [&](HWND dialog, const QString& path) -> bool {
            SHFILEINFOW info {};
            if (!::SHGetFileInfoW(reinterpret_cast<LPCWSTR>(path.utf16()), 0, &info, sizeof(info), SHGFI_DISPLAYNAME))
                return false;
            HWND defView = nullptr;
            ::EnumChildWindows(dialog, [](HWND child, LPARAM data) -> BOOL {
                wchar_t cls[32] {};
                if (::GetClassNameW(child, cls, 32) > 0 && std::wcscmp(cls, L"SHELLDLL_DefView") == 0 && ::IsWindowVisible(child)) {
                    *reinterpret_cast<HWND*>(data) = child;
                    return FALSE;
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&defView));
            if (!defView)
                return false;
            Microsoft::WRL::ComPtr<IUIAutomationElement> root, list, item;
            if (FAILED(uia->ElementFromHandle(defView, &root)) || !root)
                return false;
            VARIANT avail {};
            avail.vt = VT_BOOL;
            avail.boolVal = VARIANT_TRUE;
            Microsoft::WRL::ComPtr<IUIAutomationCondition> cond;
            Microsoft::WRL::ComPtr<IUIAutomationItemContainerPattern> container;
            if (FAILED(uia->CreatePropertyCondition(UIA_IsItemContainerPatternAvailablePropertyId, avail, &cond))
                || FAILED(root->FindFirst(TreeScope_Subtree, cond.Get(), &list)) || !list
                || FAILED(list->GetCurrentPatternAs(UIA_ItemContainerPatternId, IID_PPV_ARGS(&container))) || !container)
                return false;
            VARIANT name {};
            name.vt = VT_BSTR;
            name.bstrVal = ::SysAllocString(info.szDisplayName);
            const auto clear = qScopeGuard([&] { ::VariantClear(&name); });
            if (!name.bstrVal || FAILED(container->FindItemByProperty(nullptr, UIA_NamePropertyId, name, &item)) || !item)
                return false;
            Microsoft::WRL::ComPtr<IUIAutomationSelectionItemPattern> pick;
            return SUCCEEDED(item->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&pick))) && pick
                && SUCCEEDED(pick->Select());
        };

        const auto findView = [](HWND dialog) -> HWND {
            HWND view = nullptr;
            ::EnumChildWindows(dialog, [](HWND child, LPARAM data) -> BOOL {
                wchar_t cls[32] {};
                if (::GetClassNameW(child, cls, 32) > 0 && std::wcscmp(cls, L"SHELLDLL_DefView") == 0 && ::IsWindowVisible(child)) {
                    HWND items = ::FindWindowExW(child, nullptr, L"DirectUIHWND", nullptr);
                    if (!items)
                        items = ::FindWindowExW(child, nullptr, L"SysListView32", nullptr);
                    if (items) {
                        *reinterpret_cast<HWND*>(data) = items;
                        return FALSE;
                    }
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&view));
            return view;
        };

        // 1. Real IFileOpenDialog: empty selection -> file -> folder -> another file.
        {
            const QString title = QUuid::createUuid().toString();
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(),
                {QStringLiteral("--open-selection-fixture"), dir, title});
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
            QTRY_VERIFY_WITH_TIMEOUT((window = ::FindWindowW(L"#32770", reinterpret_cast<LPCWSTR>(title.utf16()))) != nullptr
                    && ::IsWindowVisible(window) && fd::kind(window) == Kind::Open,
                6000);
            focusFixture(window);
            QVERIFY(fd::waitForFront(window));
            QVERIFY(fd::waitForLocation(window));
            HWND view = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((view = findView(window)) != nullptr, 3000);

            fd::SelectionReader reader;
            QVERIFY(!reader.read(window, view).has_value());
            QVERIFY(!reader.unanswered());

            QTRY_VERIFY_WITH_TIMEOUT(selectInDialog(window, mdPath), 3000);
            std::optional<fd::SelectedItem> got;
            QTRY_VERIFY_WITH_TIMEOUT((got = reader.read(window, view)).has_value()
                    && QString::fromStdWString(got->path).compare(mdPath, Qt::CaseInsensitive) == 0,
                3000);
            QVERIFY(!got->folder);
            QVERIFY(!got->name.empty());

            QTRY_VERIFY_WITH_TIMEOUT(selectInDialog(window, subPath), 3000);
            QTRY_VERIFY_WITH_TIMEOUT((got = reader.read(window, view)).has_value()
                    && QString::fromStdWString(got->path).compare(subPath, Qt::CaseInsensitive) == 0,
                3000);
            QVERIFY(got->folder);

            QTRY_VERIFY_WITH_TIMEOUT(selectInDialog(window, txtPath), 3000);
            QTRY_VERIFY_WITH_TIMEOUT((got = reader.read(window, view)).has_value()
                    && QString::fromStdWString(got->path).compare(txtPath, Qt::CaseInsensitive) == 0,
                3000);
            QVERIFY(!got->folder);
        }

        // 2. Real IFileSaveDialog (filtered to *.txt): selects beta-summary.txt.
        {
            const QString title = QUuid::createUuid().toString();
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(),
                {QStringLiteral("--keep-name-fixture"), dir, title, QStringLiteral("draft.txt")});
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
            QTRY_VERIFY_WITH_TIMEOUT((window = ::FindWindowW(L"#32770", reinterpret_cast<LPCWSTR>(title.utf16()))) != nullptr
                    && ::IsWindowVisible(window) && fd::kind(window) == Kind::Save,
                6000);
            focusFixture(window);
            QVERIFY(fd::waitForFront(window));
            QVERIFY(fd::waitForLocation(window));
            HWND view = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((view = findView(window)) != nullptr, 3000);

            fd::SelectionReader reader;
            QTRY_VERIFY_WITH_TIMEOUT(selectInDialog(window, txtPath), 3000);
            std::optional<fd::SelectedItem> got;
            QTRY_VERIFY_WITH_TIMEOUT((got = reader.read(window, view)).has_value()
                    && QString::fromStdWString(got->path).compare(txtPath, Qt::CaseInsensitive) == 0,
                3000);
            QVERIFY(!got->folder);
        }
    }

    void pulsePickerResilience_data()
    {
        QTest::addColumn<bool>("stealFocus");
        QTest::addColumn<unsigned>("asyncHideMs");
        QTest::newRow("startup focus race") << true << 0u;
        QTest::newRow("async address hide") << false << 30u;
    }

    void pulsePickerResilience()
    {
        QFETCH(bool, stealFocus);
        QFETCH(unsigned, asyncHideMs);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString target = QDir::toNativeSeparators(root.filePath(QStringLiteral("目标 文件夹")));
        QVERIFY(QDir().mkdir(target));

        fakepulse::PickerDialog dialog(fakepulse::Options {
            .draft = L"1224-01.pdf",
            .stealFocusOnFirstSetText = stealFocus,
            .asyncHideMs = asyncHideMs,
        });
        QVERIFY(dialog.valid());
        QVERIFY(fd::isPulsePicker(dialog.handle()));
        QCOMPARE(fd::kind(dialog.handle()), Kind::Folder);
        focusFixture(dialog.handle());
        if (::GetForegroundWindow() != dialog.handle())
            QSKIP("could not bring synthetic Pulse picker to the foreground");

        auto going = std::async(std::launch::async,
            [&] { return fd::goTo(dialog.handle(), target.toStdWString()); });
        while (going.wait_for(0ms) != std::future_status::ready)
            QTest::qWait(5);
        QVERIFY(going.get());
        QCOMPARE(dialog.entered().size(), std::size_t(1));
        QCOMPARE(QString::fromStdWString(dialog.entered().front()), target + QLatin1Char('\\'));
        QCOMPARE(dialog.nameAccepted(), 0);
        QCOMPARE(QString::fromStdWString(dialog.fileName()), QStringLiteral("1224-01.pdf"));
        QVERIFY(!::IsWindowVisible(dialog.addressEdit()));
    }

    // A responsive dialog whose address bar rejects the text still falls back
    // to the file name box; an unresponsive dialog (stalled UI thread, e.g.
    // white-screened during Shell init) must abort without falling back to
    // goByName (which would waste another 2 s and queue OK clicks).
    void unresponsiveDialogSkipsFileNameFallback()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString base = QDir::toNativeSeparators(root.path());
        const QString target = base + QLatin1Char('\\') + QStringLiteral("target");
        QVERIFY(QDir(root.path()).mkdir(QStringLiteral("target")));

        // 1. Responsive dialog with rejecting address bar: falls back to goByName.
        {
            fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
            QVERIFY(dialog.valid());
            dialog.enableNameFallback();
            dialog.setFileName(L"draft.cdr");
            dialog.setRejectAddressText(true);
            QVERIFY(fd::goTo(dialog.handle(), target.toStdWString()));
            QCOMPARE(dialog.nameAccepted(), 1);
            QCOMPARE(QString::fromStdWString(fd::currentFolder(dialog.handle())), target);
            QCOMPARE(QString::fromStdWString(dialog.fileName()), QStringLiteral("draft.cdr"));
            // A responsive window can still take a full path when navigation fails.
            const std::wstring path = target.toStdWString() + L"\\missing\\draft.cdr";
            QVERIFY(fd::goToFile(dialog.handle(), path, false));
            QCOMPARE(dialog.fileName(), path);
        }

        // 2. Unresponsive cross-process dialog (both with an existing hidden
        //    address box and before the box is created): must abort without
        //    falling back to goByName (saving the extra 2 s timeout and never
        //    queueing IDOK or overwriting the draft name).
        for (const bool hasBox : {true, false}) {
            QCoreApplication::processEvents();
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(),
                {QStringLiteral("--stalled-dialog-fixture"), base + QStringLiteral("\\start"),
                    QString::number(hasBox ? 1 : 0)});
            QVERIFY(child.waitForStarted(5000));
            QElapsedTimer waitStart;
            waitStart.start();
            while (!child.canReadLine() && waitStart.elapsed() < 5000)
                child.waitForReadyRead(100);
            const HWND hwnd = reinterpret_cast<HWND>(static_cast<quintptr>(child.readLine().trimmed().toULongLong()));
            QVERIFY(hwnd != nullptr);

            QElapsedTimer elapsed;
            elapsed.start();
            // The file action calls goTo first. A timeout there must stop the
            // whole action, including the full-path fallback and Open (#932).
            const bool went = fd::goToFile(hwnd, target.toStdWString() + L"\\new.cdr", hasBox);
            const qint64 tookMs = elapsed.elapsed();
            qInfo() << "Unresponsive dialog: address box" << hasBox << "elapsed" << tookMs << "ms";

            child.closeWriteChannel();
            QVERIFY(child.waitForFinished(5000));
            const QList<QByteArray> out = child.readAllStandardOutput().trimmed().split('\n');
            QVERIFY2(out.size() >= 2, out.join(" | ").constData());
            const int accepted = out[0].trimmed().toInt();
            const QString finalDraft = QString::fromUtf8(out[1].trimmed());

            QVERIFY(!went);
            const fd::MoveTrace trace = fd::lastMoveTrace();
            QCOMPARE(QByteArray(trace.address.stage),
                QByteArray(hasBox ? "set-send-fail" : "no-box-unresponsive"));
            QCOMPARE(QByteArray(trace.name.stage), QByteArray(""));
            QVERIFY2(!*trace.file.stage,
                qPrintable(QStringLiteral("File fallback after timeout: %1 (%2 ms)")
                               .arg(QString::fromLatin1(trace.file.stage)).arg(tookMs)));
            QCOMPARE(accepted, 0);
            QCOMPARE(finalDraft, QStringLiteral("keep-me.cdr"));
            const qint64 limitMs = hasBox ? 3200 : 2200;
            QVERIFY2(tookMs < limitMs,
                qPrintable(QStringLiteral("Unresponsive goToFile (hasBox=%1) took %2 ms")
                               .arg(hasBox).arg(tookMs)));
        }
    }

    // waitForLocation returns true for XP-style Legacy dialogs (which have no
    // breadcrumb bar to wait on) and false for modern dialogs whose breadcrumb
    // bar never populates (still initializing / white-screened).
    void waitForLocationHandlesLegacyAndUnready()
    {
        // Legacy XP-style dialog: SHELLDLL_DefView + fileNameBox + IDOK, no crumbBar.
        {
            registerClass(L"SHELLDLL_DefView");
            const Window dialog(L"#32770");
            const Window view(L"SHELLDLL_DefView", dialog.handle);
            const HWND combo = ::CreateWindowExW(0, L"ComboBox", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWN,
                0, 0, 100, 24, dialog.handle, reinterpret_cast<HMENU>(static_cast<INT_PTR>(0x47C)),
                ::GetModuleHandleW(nullptr), nullptr);
            const HWND ok = ::CreateWindowExW(0, L"Button", L"OK", WS_CHILD | WS_VISIBLE,
                0, 30, 60, 24, dialog.handle, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)),
                ::GetModuleHandleW(nullptr), nullptr);
            QVERIFY(dialog.handle && view.handle && combo && ok);
            QCOMPARE(fd::kind(dialog.handle), Kind::Legacy);
            QVERIFY(fd::waitForLocation(dialog.handle));
        }

        // Modern dialog whose breadcrumb caption is still empty (uninitialized):
        // waitForLocation must report false instead of claiming ready.
        {
            fakedialog::OpenDialog unready(L"");
            QVERIFY(unready.valid());
            ::SetWindowTextW(unready.crumbs(), L"");
            QCOMPARE(fd::kind(unready.handle()), Kind::Open);
            QVERIFY(!fd::waitForLocation(unready.handle()));
        }
        QCoreApplication::processEvents();
    }

    // Privacy-safe failure diagnostics (GitHub #932): record which step failed,
    // WM_SETTEXT LRESULT, and length/shape of readback mismatches without
    // storing any paths or file names.
    void moveTraceRecordsAddressAndNameFailures()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString base = QDir::toNativeSeparators(root.path());
        const QString target = base + QLatin1Char('\\') + QStringLiteral("target");
        QVERIFY(QDir(root.path()).mkdir(QStringLiteral("target")));
        const std::wstring targetW = target.toStdWString();
        const int wantFolderLen = static_cast<int>(targetW.size() + 1); // trailing backslash

        // 1. Both address bar and file name box silently ignore WM_SETTEXT.
        {
            fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
            QVERIFY(dialog.valid());
            dialog.enableNameFallback();
            dialog.setFileName(L"draft.pdf");
            dialog.setRejectAddressText(true);
            dialog.setRejectNameText(true);
            QVERIFY(!fd::goTo(dialog.handle(), targetW));
            const fd::MoveTrace trace = fd::lastMoveTrace();
            QCOMPARE(QByteArray(trace.address.stage), QByteArray("text-mismatch"));
            QCOMPARE(trace.address.setResult, 1LL);
            QCOMPARE(trace.address.wantLen, wantFolderLen);
            QVERIFY(trace.address.wantAscii);
            QCOMPARE(trace.address.gotLen, 0);
            QCOMPARE(QByteArray(trace.address.diff), QByteArray("empty"));
            QVERIFY(trace.address.hadBox);
            QVERIFY(trace.address.boxUnicode);
            QVERIFY(!trace.address.boxReadOnly);
            QVERIFY(!trace.address.boxDisabled);
            QVERIFY(trace.address.boxLimit > 0);
            QCOMPARE(QByteArray(trace.name.stage), QByteArray("verify-target-mismatch"));
            QCOMPARE(trace.name.setResult, 1LL);
            QCOMPARE(trace.name.wantLen, wantFolderLen);
            QVERIFY(trace.name.wantAscii);
            QCOMPARE(trace.name.beforeLen, 9);
            QCOMPARE(trace.name.gotLen, 9); // "draft.pdf" left unchanged
            QCOMPARE(QByteArray(trace.name.diff), QByteArray("unchanged"));
            QVERIFY(trace.name.boxUnicode);
            QVERIFY(trace.name.boxLimit > 0);
        }

        // 2. Address bar truncates text; file name box navigates, then refuses
        //    restoring the draft name (WM_SETTEXT returns FALSE).
        {
            fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
            QVERIFY(dialog.valid());
            dialog.enableNameFallback();
            dialog.setFileName(L"1.pdf");
            dialog.setTruncateAddressChars(5);
            dialog.setRejectNameRestore(true);
            QVERIFY(!fd::goTo(dialog.handle(), targetW));
            QCOMPARE(QString::fromStdWString(fd::currentFolder(dialog.handle())), target);
            const fd::MoveTrace trace = fd::lastMoveTrace();
            QCOMPARE(QByteArray(trace.address.stage), QByteArray("text-mismatch"));
            QCOMPARE(trace.address.gotLen, 5);
            QCOMPARE(QByteArray(trace.address.diff), QByteArray("truncated"));
            QCOMPARE(QByteArray(trace.name.stage), QByteArray("restore-verify-mismatch"));
            QCOMPARE(trace.name.setResult, 0LL);
            QCOMPARE(trace.name.wantLen, 5); // "1.pdf"
            QVERIFY(trace.name.wantAscii);
            QCOMPARE(trace.name.gotLen, 0);
            QCOMPARE(QByteArray(trace.name.diff), QByteArray("empty"));
        }

        // 3. setFileName failure records file trace.
        {
            fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
            QVERIFY(dialog.valid());
            dialog.setFileName(L"old.txt");
            dialog.setRejectNameText(true);
            QVERIFY(!fd::setFileName(dialog.handle(), L"new.txt"));
            const fd::MoveTrace trace = fd::lastMoveTrace();
            QCOMPARE(QByteArray(trace.file.stage), QByteArray("verify-mismatch"));
            QCOMPARE(trace.file.setResult, 1LL);
            QCOMPARE(trace.file.wantLen, 7);
            QVERIFY(trace.file.wantAscii);
            QCOMPARE(trace.file.gotLen, 7);
            QCOMPARE(QByteArray(trace.file.diff), QByteArray("other"));
        }

        // 4. Already-there, missing-folder, and non-ASCII fallback success traces.
        {
            const QString cjkTarget = base + QLatin1Char('\\') + QStringLiteral("展会");
            QVERIFY(QDir(root.path()).mkdir(QStringLiteral("展会")));
            const std::wstring cjkW = cjkTarget.toStdWString();
            fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
            QVERIFY(dialog.valid());
            dialog.enableNameFallback();
            dialog.setFileName(L"1.pdf");
            dialog.setRejectAddressText(true);
            QVERIFY(fd::goTo(dialog.handle(), cjkW));
            const fd::MoveTrace fallbackTrace = fd::lastMoveTrace();
            QCOMPARE(QByteArray(fallbackTrace.address.stage), QByteArray("text-mismatch"));
            QVERIFY(!fallbackTrace.address.wantAscii);
            QCOMPARE(QByteArray(fallbackTrace.name.stage), QByteArray("went"));
            QCOMPARE(fallbackTrace.name.wantLen, static_cast<int>(cjkW.size() + 1));
            QVERIFY(!fallbackTrace.name.wantAscii);

            // Second call to the same folder short-circuits with stage "same".
            QVERIFY(fd::goTo(dialog.handle(), cjkW));
            const fd::MoveTrace sameTrace = fd::lastMoveTrace();
            QCOMPARE(QByteArray(sameTrace.address.stage), QByteArray("same"));
            QVERIFY(!sameTrace.address.wantAscii);

            // Non-existent folder records stage "not-folder".
            QVERIFY(!fd::goTo(dialog.handle(), (base + QStringLiteral("\\no-such-dir")).toStdWString()));
            const fd::MoveTrace missingTrace = fd::lastMoveTrace();
            QCOMPARE(QByteArray(missingTrace.address.stage), QByteArray("not-folder"));
            QVERIFY(missingTrace.address.win32Error != 0);
        }
    }

    // Regression for #932: in a Vista+ dialog, goByName must wait for the
    // dialog's post-navigation clear of the file name box before restoring the
    // draft name, otherwise the delayed clear wipes the restored name right
    // after crumbs change.
    void nameFallbackWaitsForDelayedBoxClear()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString base = QDir::toNativeSeparators(root.path());
        const QString target = base + QLatin1Char('\\') + QStringLiteral("target");
        QVERIFY(QDir(root.path()).mkdir(QStringLiteral("target")));
        const std::wstring targetW = target.toStdWString();

        fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
        QVERIFY(dialog.valid());
        dialog.enableNameFallback();
        dialog.setRejectAddressText(true);
        dialog.setDelayNameClearMs(50);
        dialog.setFileName(L"1.pdf");

        auto future = std::async(std::launch::async, [hwnd = dialog.handle(), targetW] {
            return fd::goTo(hwnd, targetW);
        });
        while (future.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready)
            QCoreApplication::processEvents();
        QVERIFY(future.get());
        // Let any still-pending clear timer fire before checking the restored name.
        QTest::qWait(80);
        QCOMPARE(QString::fromStdWString(fd::currentFolder(dialog.handle())), target);
        QCOMPARE(QString::fromStdWString(dialog.fileName()), QStringLiteral("1.pdf"));
    }

};

int main(int argc, char** argv)
{
    disableFixtureIme();
    if (argc == 4 && std::string_view(argv[1]) == "--tessoa-picker-fixture")
        return pickerFixture(argv[2], std::string_view(argv[3]) == "1");
    if (argc == 4 && std::string_view(argv[1]) == "--stalled-dialog-fixture")
        return stalledDialogFixture(QString::fromLocal8Bit(argv[2]), std::string_view(argv[3]) == "1");
    QCoreApplication app(argc, argv);
    if (argc == 5 && std::string_view(argv[1]) == "--keep-name-fixture")
        return saveFixture(app.arguments());
    if (argc == 4 && std::string_view(argv[1]) == "--open-selection-fixture")
        return openSelectionFixture(app.arguments());
    TestFileDialog test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_filedialog.moc"
