#include "CommandLaunch.h"
#include "PathText.h"
#include "platform/ComCallLimit.h"
#include "platform/Integrity.h"
#include "platform/FileManagers.h"
#include "platform/OneCommanderTabs.h"
#include "platform/FolderViewHit.h"
#include "platform/Shell.h"
#include "platform/FileDialog.h"
#include "platform/TessoaQuery.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QProcess>
#include <QTimer>
#include <QUuid>
#include <QXmlStreamReader>

#include <objbase.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
// After shlobj.h: exdisp.h needs what it brings in (docobj.h) under WIN32_LEAN_AND_MEAN.
#include <exdisp.h>
#include <tlhelp32.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <thread>
#include <future>
#include <vector>

using namespace Qt::StringLiterals;

namespace {
constexpr UINT kXYplorerReloadMsg = WM_APP + 1;

struct XYplorerFixtureState {
    QString stateFile;
    HWND main = nullptr;
    HWND addrBox = nullptr;
    HWND addrEdit = nullptr;
    HWND filterEdit = nullptr;
    HWND hiddenEdit = nullptr;

    QJsonObject read() const
    {
        QFile file(stateFile);
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    }

    void apply() const
    {
        const QJsonObject state = read();
        ::SetWindowTextW(main, state.value(u"title"_s).toString().toStdWString().c_str());
        const bool showAddr = state.value(u"showAddr"_s).toBool(true);
        ::ShowWindow(addrBox, showAddr ? SW_SHOWNA : SW_HIDE);
        ::ShowWindow(addrEdit, showAddr ? SW_SHOWNA : SW_HIDE);
        ::SetWindowTextW(addrEdit, state.value(u"addr"_s).toString().toStdWString().c_str());
        ::SetWindowTextW(filterEdit, state.value(u"filter"_s).toString().toStdWString().c_str());
        ::SetWindowTextW(hiddenEdit, state.value(u"hidden"_s).toString().toStdWString().c_str());
    }
};

LRESULT CALLBACK xyplorerFixtureProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* fixture = reinterpret_cast<XYplorerFixtureState*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == kXYplorerReloadMsg && fixture) {
        fixture->apply();
        return 1;
    }
    if (msg == WM_COPYDATA && fixture) {
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        if (cds && cds->dwData == 0x00400001) {
            const QString reply = fixture->read().value(u"reply"_s).toString();
            const HWND sender = reinterpret_cast<HWND>(wParam);
            if (!reply.isEmpty() && sender && ::IsWindow(sender)) {
                const std::wstring wide = reply.toStdWString();
                COPYDATASTRUCT answer {};
                answer.dwData = 0x00400000;
                answer.cbData = static_cast<DWORD>(wide.size() * sizeof(wchar_t));
                answer.lpData = const_cast<wchar_t*>(wide.data());
                ::SendMessageW(sender, WM_COPYDATA, reinterpret_cast<WPARAM>(hwnd), reinterpret_cast<LPARAM>(&answer));
            }
            return TRUE;
        }
    }
    if (msg == WM_DESTROY)
        ::PostQuitMessage(0);
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

int xyplorerFixture(const QString& ready, const QString& stateFile)
{
    const HINSTANCE instance = ::GetModuleHandleW(nullptr);
    auto reg = [instance](const wchar_t* name, WNDPROC proc) {
        WNDCLASSEXW wc {sizeof(WNDCLASSEXW)};
        wc.lpfnWndProc = proc;
        wc.hInstance = instance;
        wc.lpszClassName = name;
        return ::RegisterClassExW(&wc) != 0 || ::GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    };
    if (!reg(L"ThunderRT6Main", ::DefWindowProcW) || !reg(L"ThunderRT6FormDC", xyplorerFixtureProc)
        || !reg(L"ThunderRT6PictureBoxDC", ::DefWindowProcW))
        return 1;

    XYplorerFixtureState state;
    state.stateFile = stateFile;
    const QJsonObject initial = state.read();
    const std::wstring runtimeTitle = initial.value(u"runtimeTitle"_s).toString(u"XYplorer"_s).toStdWString();
    const HWND runtime = ::CreateWindowExW(WS_EX_TOOLWINDOW, L"ThunderRT6Main", runtimeTitle.c_str(),
        WS_POPUP | WS_VISIBLE, -20000, -20000, 10, 10, nullptr, nullptr, instance, nullptr);
    state.main = ::CreateWindowExW(WS_EX_NOACTIVATE, L"ThunderRT6FormDC", L"",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE, -20000, -20000, 900, 600, runtime, nullptr, instance, nullptr);
    const HWND ownedDialog = ::CreateWindowExW(WS_EX_NOACTIVATE, L"ThunderRT6FormDC", L"XYplorer Trial Version",
        WS_POPUP | WS_VISIBLE, -20000, -20000, 300, 200, state.main, nullptr, instance, nullptr);
    state.addrBox = ::CreateWindowExW(0, L"ThunderRT6PictureBoxDC", L"",
        WS_CHILD | WS_VISIBLE, 10, 10, 500, 24, state.main, nullptr, instance, nullptr);
    state.addrEdit = ::CreateWindowExW(0, L"Edit", L"",
        WS_CHILD | WS_VISIBLE, 0, 0, 500, 24, state.addrBox, nullptr, instance, nullptr);
    const HWND filterBox = ::CreateWindowExW(0, L"ThunderRT6PictureBoxDC", L"",
        WS_CHILD | WS_VISIBLE, 530, 10, 180, 24, state.main, nullptr, instance, nullptr);
    state.filterEdit = ::CreateWindowExW(0, L"Edit", L"",
        WS_CHILD | WS_VISIBLE, 0, 0, 180, 24, filterBox, nullptr, instance, nullptr);
    const HWND hiddenBox = ::CreateWindowExW(0, L"ThunderRT6PictureBoxDC", L"",
        WS_CHILD, 10, 40, 700, 24, state.main, nullptr, instance, nullptr);
    state.hiddenEdit = ::CreateWindowExW(0, L"Edit", L"",
        WS_CHILD, 0, 0, 700, 24, hiddenBox, nullptr, instance, nullptr);
    if (!runtime || !state.main || !ownedDialog || !state.addrBox || !state.addrEdit || !filterBox || !state.filterEdit
        || !hiddenBox || !state.hiddenEdit)
        return 2;
    ::SetWindowLongPtrW(state.main, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));
    state.apply();

    const QJsonObject handles {
        {u"main"_s, static_cast<qint64>(reinterpret_cast<quintptr>(state.main))},
        {u"dialog"_s, static_cast<qint64>(reinterpret_cast<quintptr>(ownedDialog))},
        {u"runtime"_s, static_cast<qint64>(reinterpret_cast<quintptr>(runtime))},
    };
    QFile signal(ready);
    if (!signal.open(QIODevice::WriteOnly))
        return 3;
    signal.write(QJsonDocument(handles).toJson(QJsonDocument::Compact));
    signal.close();

    MSG msg {};
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    ::DestroyWindow(runtime);
    return 0;
}

int tessoaFixture(const QString& ready, const QString& folderFile)
{
    const HWND window = ::CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"Tessoa fixture", WS_OVERLAPPED,
        0, 0, 100, 100, nullptr, nullptr, nullptr, nullptr);
    if (!window) return 1;
    const auto destroy = qScopeGuard([&] { ::DestroyWindow(window); });
    const std::wstring name = L"\\\\.\\pipe\\tessoa.q." + std::to_wstring(::GetCurrentProcessId());
    ws::win32::UniqueHandle pipe(::CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, nullptr));
    if (!pipe.valid()) return 2;
    QFile signal(ready);
    if (!signal.open(QIODevice::WriteOnly)) return 3;
    signal.write(QByteArray::number(reinterpret_cast<quintptr>(window)));
    signal.close();
    for (int i = 0; i < 2; ++i) {
        if (!::ConnectNamedPipe(pipe.get(), nullptr) && ::GetLastError() != ERROR_PIPE_CONNECTED) return 4;
        quint32 length = 0;
        DWORD done = 0;
        if (!::ReadFile(pipe.get(), &length, 4, &done, nullptr) || done != 4 || length > 256) return 5;
        QByteArray request(length, Qt::Uninitialized);
        if (!::ReadFile(pipe.get(), request.data(), length, &done, nullptr) || done != length) return 6;
        if (request != QByteArray("v 1\nop query-cwd\nhwnd ") + QByteArray::number(reinterpret_cast<quintptr>(window)) + '\n') return 7;
        QFile content(folderFile);
        if (!content.open(QIODevice::ReadOnly)) return 8;
        const QByteArray answer = content.readAll();
        length = static_cast<quint32>(answer.size());
        if (!::WriteFile(pipe.get(), &length, 4, &done, nullptr)) return 9;
        if (length && !::WriteFile(pipe.get(), answer.data(), length, &done, nullptr)) return 10;
        ::FlushFileBuffers(pipe.get());
        ::DisconnectNamedPipe(pipe.get());
    }
    return 0;
}

// Rustyfiles (GitHub #549) as WinShun sees it: a main window of GPUI's class
// (a normal window of its own), a popup of the same class (a tool window),
// and its state pipe as its crates/rf-win/src/statepipe.rs serves it, named
// here as it names it: answers `stateFile`'s text to each of three clients,
// then is gone (its switch turned off), the windows staying until closed.
int rustyfilesFixture(const QString& ready, const QString& stateFile)
{
    WNDCLASSEXW wc {sizeof wc};
    wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
        if (msg == WM_DESTROY)
            ::PostQuitMessage(0);
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    };
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"Zed::Window";
    if (!::RegisterClassExW(&wc))
        return 1;
    // Out of sight, shown (only a shown window counts), not activated.
    const HWND window = ::CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"Rustyfiles fixture",
        WS_OVERLAPPEDWINDOW, -32000, -32000, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
    const HWND popup = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, wc.lpszClassName, L"",
        WS_POPUP, -32000, -32000, 10, 10, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window || !popup)
        return 2;
    ::ShowWindow(window, SW_SHOWNOACTIVATE);
    ::ShowWindow(popup, SW_SHOWNOACTIVATE);
    DWORD session = 0;
    ::ProcessIdToSessionId(::GetCurrentProcessId(), &session);
    const std::wstring name = L"\\\\.\\pipe\\rustyfiles-state-" + qEnvironmentVariable("USERNAME").toLower().toStdWString()
        + L'-' + std::to_wstring(session);
    ws::win32::UniqueHandle pipe(::CreateNamedPipeW(name.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, 1 << 20, 0, 0, nullptr));
    if (!pipe.valid())
        return 3;
    QFile signal(ready);
    if (!signal.open(QIODevice::WriteOnly))
        return 4;
    signal.write(QJsonDocument(QJsonObject {{u"main"_s, static_cast<qint64>(reinterpret_cast<quintptr>(window))},
                                   {u"popup"_s, static_cast<qint64>(reinterpret_cast<quintptr>(popup))}})
            .toJson(QJsonDocument::Compact));
    signal.close();
    for (int i = 0; i < 3; ++i) {
        if (!::ConnectNamedPipe(pipe.get(), nullptr) && ::GetLastError() != ERROR_PIPE_CONNECTED)
            return 5;
        QFile content(stateFile);
        if (!content.open(QIODevice::ReadOnly))
            return 6;
        const QByteArray answer = content.readAll();
        DWORD done = 0;
        if (!::WriteFile(pipe.get(), answer.data(), static_cast<DWORD>(answer.size()), &done, nullptr))
            return 7;
        ::FlushFileBuffers(pipe.get());
        ::DisconnectNamedPipe(pipe.get());
    }
    pipe.reset();
    MSG msg {};
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
        ::DispatchMessageW(&msg);
    return 0;
}

int pickerProbe()
{
    QTemporaryDir fixture;
    if (!fixture.isValid())
        return 1;
    const QString target = fixture.filePath(u"选择文件夹"_s);
    if (!QDir().mkpath(target))
        return 2;
    const QString native = QDir::toNativeSeparators(target);
    const QString title = u"WinShun picker probe"_s;
    const DWORD guiThread = ::GetCurrentThreadId();
    int ticks = 0;
    bool navigated = false, separate = false;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        ++ticks;
        struct Find { const QString& title; HWND window = nullptr; } found {title};
        ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
            auto& found = *reinterpret_cast<Find*>(data);
            DWORD process = 0;
            ::GetWindowThreadProcessId(window, &process);
            wchar_t text[128] {};
            ::GetWindowTextW(window, text, 128);
            if (process == ::GetCurrentProcessId() && found.title == QString::fromWCharArray(text)
                && ::IsWindowVisible(window)) {
                found.window = window;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&found));
        if (!found.window || ws::filedialog::kind(found.window) == ws::filedialog::Kind::None)
            return;
        separate = ::GetWindowThreadProcessId(found.window, nullptr) != guiThread;
        if (!navigated) {
            navigated = ws::filedialog::goTo(found.window, native.toStdWString());
            return;
        }
        if (ticks >= 4 && ws::filedialog::currentFolder(found.window) == native.toStdWString())
            ::PostMessageW(found.window, WM_CLOSE, 0, 0);
    });
    timer.start(50);
    const QString selected = ws::shell::pickFolder(nullptr, title);
    return selected.isEmpty() && separate && navigated && ticks >= 4 ? 0 : 3;
}

QString parentProgram()
{
    const ws::win32::UniqueHandle snapshot(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry {sizeof entry};
    DWORD parent = 0;
    if (::Process32FirstW(snapshot.get(), &entry)) {
        do {
            if (entry.th32ProcessID == ::GetCurrentProcessId()) {
                parent = entry.th32ParentProcessID;
                break;
            }
        } while (::Process32NextW(snapshot.get(), &entry));
    }
    const ws::win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent));
    wchar_t path[32768] {};
    DWORD size = static_cast<DWORD>(std::size(path));
    return process.valid() && ::QueryFullProcessImageNameW(process.get(), 0, path, &size)
        ? QString::fromWCharArray(path, size) : QString();
}

// The Explorer tab that shows `folder`, in whichever window (the Explorer
// tabs plugin may merge a window of the test's into another). Needs COM.
HWND explorerTabShowing(const QString& folder)
{
    for (HWND frame = ::FindWindowExW(nullptr, nullptr, L"CabinetWClass", nullptr); frame;
        frame = ::FindWindowExW(nullptr, frame, L"CabinetWClass", nullptr)) {
        for (HWND tab = ::FindWindowExW(frame, nullptr, L"ShellTabWindowClass", nullptr); tab;
            tab = ::FindWindowExW(frame, tab, L"ShellTabWindowClass", nullptr)) {
            if (QDir::fromNativeSeparators(QString::fromStdWString(ws::filemanager::explorerFolder(tab)))
                    .compare(folder, Qt::CaseInsensitive) == 0)
                return tab;
        }
    }
    return nullptr;
}

// The one item selected in an Explorer tab, as UI Automation sees it: its
// name (with or without its extension, as Explorer shows names) and whether
// it is scrolled out of sight. No name: none selected, or several.
struct ExplorerSelection {
    QString name;
    bool outOfSight = true;
};

ExplorerSelection explorerSelection(HWND tab)
{
    Microsoft::WRL::ComPtr<IUIAutomation> automation;
    Microsoft::WRL::ComPtr<IUIAutomationElement> root, list, item;
    Microsoft::WRL::ComPtr<IUIAutomationCondition> isList;
    Microsoft::WRL::ComPtr<IUIAutomationSelectionPattern> selection;
    Microsoft::WRL::ComPtr<IUIAutomationElementArray> chosen;
    VARIANT className {};
    className.vt = VT_BSTR;
    className.bstrVal = ::SysAllocString(L"UIItemsView");
    const auto clear = qScopeGuard([&className] { ::VariantClear(&className); });
    int count = 0;
    BSTR name = nullptr;
    BOOL offscreen = TRUE;
    if (FAILED(::CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))
        || FAILED(automation->ElementFromHandle(tab, &root)) || !root
        || FAILED(automation->CreatePropertyCondition(UIA_ClassNamePropertyId, className, &isList))
        || FAILED(root->FindFirst(TreeScope_Descendants, isList.Get(), &list)) || !list
        || FAILED(list->GetCurrentPatternAs(UIA_SelectionPatternId, IID_PPV_ARGS(&selection))) || !selection
        || FAILED(selection->GetCurrentSelection(&chosen)) || !chosen || FAILED(chosen->get_Length(&count))
        || count != 1 || FAILED(chosen->GetElement(0, &item)) || !item || FAILED(item->get_CurrentName(&name))
        || FAILED(item->get_CurrentIsOffscreen(&offscreen)))
        return {};
    const QString text = QString::fromWCharArray(name, static_cast<int>(::SysStringLen(name)));
    ::SysFreeString(name);
    return {text, offscreen != FALSE};
}

// The program file of the process `window` belongs to.
QString programOfWindow(HWND window)
{
    DWORD pid = 0;
    ::GetWindowThreadProcessId(window, &pid);
    const ws::win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    wchar_t path[32768] {};
    DWORD size = static_cast<DWORD>(std::size(path));
    return process.valid() && ::QueryFullProcessImageNameW(process.get(), 0, path, &size)
        ? QString::fromWCharArray(path, static_cast<int>(size)) : QString();
}

// The main windows of the XYplorers running `exe` (all of them when empty),
// shown or not.
std::vector<HWND> xyplorerMains(const QString& exe = {})
{
    std::vector<HWND> found;
    for (HWND window = ::FindWindowExW(nullptr, nullptr, L"ThunderRT6FormDC", nullptr); window;
        window = ::FindWindowExW(nullptr, window, L"ThunderRT6FormDC", nullptr)) {
        const HWND owner = ::GetWindow(window, GW_OWNER);
        wchar_t ownerClass[32] {};
        if (owner && (::GetClassNameW(owner, ownerClass, 32) == 0 || ::wcscmp(ownerClass, L"ThunderRT6Main") != 0))
            continue; // one of its dialogs
        const QString program = programOfWindow(window);
        if (QFileInfo(program).fileName().startsWith(u"XYplorer"_s, Qt::CaseInsensitive)
            && (exe.isEmpty() || QFileInfo(program) == QFileInfo(exe)))
            found.push_back(window);
    }
    return found;
}

HWND shownXYplorer(const QString& exe = {})
{
    for (const HWND window : xyplorerMains(exe)) {
        if (::IsWindowVisible(window))
            return window;
    }
    return nullptr;
}

LRESULT CALLBACK xyplorerReplyProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg != WM_COPYDATA)
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
    if (auto* reply = reinterpret_cast<QString*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA)); reply && data && data->lpData)
        reply->append(QString::fromWCharArray(static_cast<const wchar_t*>(data->lpData),
            static_cast<int>(data->cbData / sizeof(wchar_t))).remove(QChar(u'\0')));
    return TRUE;
}

// Runs `script` in XYplorer's main window `window`, as Win顺 does; what the
// script sends back with copydata to %1 (a window of the test's).
QString askXYplorer(HWND window, const QString& script)
{
    static const bool registered = [] {
        WNDCLASSEXW wc {sizeof(WNDCLASSEXW)};
        wc.lpfnWndProc = xyplorerReplyProc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = L"tst_shelllaunch.XYplorerReply";
        return ::RegisterClassExW(&wc) != 0;
    }();
    QString reply;
    const HWND ours = registered ? ::CreateWindowExW(0, L"tst_shelllaunch.XYplorerReply", L"", 0, 0, 0, 0, 0,
                                       HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr)
                                 : nullptr;
    if (!ours)
        return reply;
    ::SetWindowLongPtrW(ours, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&reply));
    std::wstring text = QString(script).replace(u"%1"_s, QString::number(HandleToULong(ours))).toStdWString();
    COPYDATASTRUCT data {};
    data.dwData = 0x00400001; // a script
    data.cbData = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    data.lpData = text.data();
    DWORD_PTR result = 0;
    ::SendMessageTimeoutW(window, WM_COPYDATA, reinterpret_cast<WPARAM>(ours), reinterpret_cast<LPARAM>(&data),
        SMTO_ABORTIFHUNG, 5000, &result);
    ::DestroyWindow(ours);
    return reply;
}

// XYplorer's list in the active pane: the folder it shows, its first row in
// sight, how many rows are in sight, the focused item's row (1 = the top)
// and the names selected.
struct XYplorerList {
    QString folder;
    int top = 0;
    int rows = 0;
    int focused = 0;
    QStringList selected;

    bool inSight(int row) const { return row >= top && row < top + rows; }
};

XYplorerList xyplorerList(HWND window)
{
    const QStringList parts = askXYplorer(window,
        u"::copydata %1, get('path') . '|' . topindex() . '|' . get('RowCountView') . '|' . get('FocusedPos')"
        u" . '|' . get('SelectedItemsNames', '/'), 0;"_s)
                                  .split(u'|');
    if (parts.size() != 5)
        return {};
    return {parts[0], parts[1].toInt(), parts[2].toInt(), parts[3].toInt(), parts[4].split(u'/', Qt::SkipEmptyParts)};
}

// Total Commander's file list in the panel with the focus (its interface for
// other programs, WM_USER+50 with 3), a list box: its first row in sight, how
// many rows are, the cursor's row (0: ".." in a folder below a drive).
struct TotalCommanderList {
    int top = 0;
    int rows = 0;
    int cursor = -1;

    bool inSight(int row) const { return row >= top && row < top + rows; }
};

TotalCommanderList totalCommanderList(HWND window)
{
    DWORD_PTR list = 0;
    if (!::SendMessageTimeoutW(window, WM_USER + 50, 3, 0, SMTO_ABORTIFHUNG, 1000, &list) || !list)
        return {};
    const HWND box = reinterpret_cast<HWND>(list);
    const auto ask = [box](UINT msg) {
        DWORD_PTR answer = 0;
        ::SendMessageTimeoutW(box, msg, 0, 0, SMTO_ABORTIFHUNG, 1000, &answer);
        return static_cast<int>(answer);
    };
    // Its size in its own pixels, as its rows are (the test may be DPI unaware).
    RECT client {};
    const DPI_AWARENESS_CONTEXT was = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ::GetClientRect(box, &client);
    ::SetThreadDpiAwarenessContext(was);
    const int height = ask(LB_GETITEMHEIGHT);
    return {ask(LB_GETTOPINDEX), height > 0 ? (client.bottom - client.top) / height : 0, ask(LB_GETCARETINDEX)};
}

// Its tabs, both sides together (a side with one tab may show no tab bar).
int totalCommanderTabs(HWND window)
{
    int tabs = 0;
    ::EnumChildWindows(
        window,
        [](HWND child, LPARAM param) -> BOOL {
            wchar_t name[32] {};
            if (::GetClassNameW(child, name, 32) && ::wcscmp(name, WC_TABCONTROLW) == 0)
                *reinterpret_cast<int*>(param) += static_cast<int>(::SendMessageW(child, TCM_GETITEMCOUNT, 0, 0));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&tabs));
    return tabs;
}

// Total Commander, unregistered, waits as it starts for the button with the
// number it shows to be pressed: pressed. Whether it was there.
bool pressTotalCommanderNag(DWORD pid)
{
    struct Find {
        DWORD pid;
        HWND nag = nullptr;
    } find {pid};
    ::EnumWindows(
        [](HWND window, LPARAM param) -> BOOL {
            auto* find = reinterpret_cast<Find*>(param);
            DWORD owner = 0;
            wchar_t name[32] {};
            ::GetWindowThreadProcessId(window, &owner);
            if (owner == find->pid && ::GetClassNameW(window, name, 32) && ::wcscmp(name, L"TNASTYNAGSCREEN") == 0)
                find->nag = window;
            return !find->nag;
        },
        reinterpret_cast<LPARAM>(&find));
    if (!find.nag)
        return false;
    std::vector<std::pair<QString, HWND>> children; // class + text, window
    ::EnumChildWindows(
        find.nag,
        [](HWND child, LPARAM param) -> BOOL {
            wchar_t name[32] {};
            wchar_t text[64] {};
            ::GetClassNameW(child, name, 32);
            ::GetWindowTextW(child, text, 64);
            reinterpret_cast<std::vector<std::pair<QString, HWND>>*>(param)->emplace_back(
                QString::fromWCharArray(name) + u'|' + QString::fromWCharArray(text), child);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&children));
    const auto digit = std::ranges::find_if(children, [](const auto& c) {
        const QString text = c.first.section(u'|', 1);
        return c.first.startsWith(u"Window|"_s) && text.size() == 1 && text.front().isDigit();
    });
    if (digit == children.end())
        return true;
    const QString wanted = u"Button|&"_s + digit->first.section(u'|', 1);
    if (const auto button = std::ranges::find_if(children, [&](const auto& c) { return c.first == wanted; });
        button != children.end())
        ::PostMessageW(button->second, BM_CLICK, 0, 0);
    return true;
}

// Directory Opus's windows (listers).
std::vector<HWND> opusListers()
{
    std::vector<HWND> found;
    for (HWND window = ::FindWindowExW(nullptr, nullptr, L"dopus.lister", nullptr); window;
        window = ::FindWindowExW(nullptr, window, L"dopus.lister", nullptr))
        found.push_back(window);
    return found;
}

// Runs dopusrt.exe (`rt`) with `arguments` and waits for it.
void runDopusrt(const QString& rt, const QString& arguments)
{
    QProcess process;
    process.setProgram(rt);
    process.setNativeArguments(arguments);
    process.start();
    process.waitForFinished(5000);
}

// What Opus answers to dopusrt /info <file>,`what` (its documented XML).
QByteArray opusInfo(const QString& rt, const QString& what)
{
    QTemporaryDir dir;
    const QString file = QDir::toNativeSeparators(dir.filePath(u"info.xml"_s));
    runDopusrt(rt, u"/info \"%1\",%2"_s.arg(file, what));
    QFile answer(file);
    return answer.open(QIODevice::ReadOnly) ? answer.readAll() : QByteArray();
}

// The names selected in an Opus tab (its handle, as `paths` gives it; 0: the
// tab in front in the window used last).
QStringList opusSelected(const QString& rt, quintptr tab)
{
    QXmlStreamReader xml(opusInfo(rt, u"listsel,0x%1"_s.arg(tab, 0, 16)));
    QStringList names;
    while (!xml.atEnd()) {
        if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == u"item"_s)
            names.append(xml.attributes().value(u"name"_s).toString());
    }
    return names;
}

// The tab of Opus's window `lister` that shows `folder`; 0 when none does.
quintptr opusTabShowing(const QString& rt, HWND lister, const QString& folder)
{
    for (const ws::pathtext::OpusTab& tab : ws::pathtext::opusTabs(opusInfo(rt, u"paths"_s))) {
        if (tab.lister == reinterpret_cast<quintptr>(lister) && ws::pathtext::sameFolder(tab.path, folder))
            return tab.tab;
    }
    return 0;
}

// The mandatory integrity level of `process` (SECURITY_MANDATORY_*_RID), ended
// or not; none when its token cannot be read.
std::optional<DWORD> integrityLevel(HANDLE process)
{
    HANDLE token = nullptr;
    if (!::OpenProcessToken(process, TOKEN_QUERY, &token))
        return std::nullopt;
    const ws::win32::UniqueHandle owned(token);
    alignas(TOKEN_MANDATORY_LABEL) BYTE label[128] {}; // the label and its SID
    DWORD size = 0;
    if (!::GetTokenInformation(token, TokenIntegrityLevel, label, sizeof label, &size))
        return std::nullopt;
    const PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(label)->Label.Sid;
    return *::GetSidSubAuthority(sid, *::GetSidSubAuthorityCount(sid) - 1);
}
// What Arke puts in the shell's window list for a pane in a cloud folder
// (GitHub #679, its crates/platform/src/windows/folder_visit.rs): a window of
// its own with a browser behind it that names the folder the pane shows, a
// tab behind the one on top included.
class AnnouncedBrowser final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDispatch,
          IServiceProvider, Microsoft::WRL::ChainInterfaces<IShellBrowser, IOleWindow>> {
public:
    AnnouncedBrowser(HWND window, Microsoft::WRL::ComPtr<IShellView> view)
        : m_window(window)
        , m_view(std::move(view))
    {
    }

    IFACEMETHODIMP GetTypeInfoCount(UINT* count) override { *count = 0; return S_OK; }
    IFACEMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    IFACEMETHODIMP Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }

    IFACEMETHODIMP QueryService(REFGUID service, REFIID iid, void** object) override
    {
        return service == SID_STopLevelBrowser ? QueryInterface(iid, object) : E_NOINTERFACE;
    }

    IFACEMETHODIMP GetWindow(HWND* window) override { *window = m_window; return S_OK; }
    IFACEMETHODIMP ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }
    IFACEMETHODIMP QueryActiveShellView(IShellView** view) override { return m_view.CopyTo(view); }
    IFACEMETHODIMP InsertMenusSB(HMENU, LPOLEMENUGROUPWIDTHS) override { return E_NOTIMPL; }
    IFACEMETHODIMP SetMenuSB(HMENU, HOLEMENU, HWND) override { return E_NOTIMPL; }
    IFACEMETHODIMP RemoveMenusSB(HMENU) override { return E_NOTIMPL; }
    IFACEMETHODIMP SetStatusTextSB(LPCWSTR) override { return E_NOTIMPL; }
    IFACEMETHODIMP EnableModelessSB(BOOL) override { return E_NOTIMPL; }
    IFACEMETHODIMP TranslateAcceleratorSB(MSG*, WORD) override { return E_NOTIMPL; }
    IFACEMETHODIMP BrowseObject(PCUIDLIST_RELATIVE, UINT) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetViewStateStream(DWORD, IStream**) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetControlWindow(UINT, HWND*) override { return E_NOTIMPL; }
    IFACEMETHODIMP SendControlMsg(UINT, UINT, WPARAM, LPARAM, LRESULT*) override { return E_NOTIMPL; }
    IFACEMETHODIMP OnViewWindowActive(IShellView*) override { return S_OK; }
    IFACEMETHODIMP SetToolbarItems(LPTBBUTTONSB, UINT, UINT) override { return E_NOTIMPL; }

private:
    HWND m_window;
    Microsoft::WRL::ComPtr<IShellView> m_view;
};

} // namespace

class TestShellLaunch : public QObject {
    Q_OBJECT

    // A copy of this test as `exe` in `folder`, with its Qt DLLs beside it:
    // Explorer and the desktop shell's token have their own PATH, not
    // CTest's Qt PATH. `console`: its PE subsystem word made the console's.
    static void stage(const QTemporaryDir& folder, const QString& exe, bool console)
    {
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), exe));
        if (console) {
            QFile file(exe);
            QVERIFY(file.open(QIODevice::ReadWrite) && file.seek(0x3c));
            quint32 header = 0;
            QCOMPARE(file.read(reinterpret_cast<char*>(&header), 4), 4);
            const quint16 subsystem = IMAGE_SUBSYSTEM_WINDOWS_CUI; // after "PE\0\0" and the file header, 68 bytes in
            QVERIFY(file.seek(header + 4 + 20 + 68));
            QCOMPARE(file.write(reinterpret_cast<const char*>(&subsystem), 2), 2);
        }
        QCOMPARE(ws::commandlaunch::kindOf(exe), console ? ws::commandlaunch::Kind::Console : ws::commandlaunch::Kind::Gui);
        const QDir qtBin(QLibraryInfo::path(QLibraryInfo::BinariesPath));
        for (const auto* module : {"Core", "Gui", "Sql", "Test"}) {
            const QString dll = u"Qt6"_s + QString::fromLatin1(module)
                + (QLibraryInfo::isDebugBuild() ? u"d.dll"_s : u".dll"_s);
            if (!QFile::exists(folder.filePath(dll)))
                QVERIFY(QFile::copy(qtBin.filePath(dll), folder.filePath(dll)));
        }
    }

    // `folder` made with 400 empty files in it, far more than any window lists
    // at once; their paths in name order. Empty when they could not be made.
    static QStringList longFolder(const QString& folder)
    {
        if (!QDir().mkpath(folder))
            return {};
        QStringList files;
        for (int i = 1; i <= 400; ++i) {
            files.append(folder + u"/报告 %1.txt"_s.arg(i, 3, 10, u'0'));
            if (!QFile(files.last()).open(QIODevice::WriteOnly))
                return {};
        }
        return files;
    }

    // A Total Commander of the test's own (its settings file in `folder`),
    // both panels at `start`: `window` once it can be used. Failing, the test
    // has failed (QTest::currentTestFailed).
    static void startTotalCommander(const QString& exe, const QDir& folder, const QString& start, qint64* pid, HWND* window)
    {
        const QString ini = QDir::toNativeSeparators(folder.filePath(u"wincmd.ini"_s));
        {
            QFile settings(ini);
            QVERIFY(settings.open(QIODevice::WriteOnly));
            settings.write("[Configuration]\r\nFirstTime=0\r\nFirstTimeIconLib=0\r\nUseIniInProgramDir=0\r\n");
        }
        QProcess process;
        process.setProgram(exe);
        process.setNativeArguments(u"/i=\"%1\" /f=\"%2\" /L=\"%3\" /R=\"%3\""_s.arg(
            ini, QDir::toNativeSeparators(folder.filePath(u"wcx_ftp.ini"_s)), start));
        QVERIFY(process.startDetached(pid));
        QTRY_VERIFY_WITH_TIMEOUT((*window = ::FindWindowW(L"TTOTAL_CMD", nullptr)) != nullptr, 15000);
        QTest::qWait(1000);
        pressTotalCommanderNag(static_cast<DWORD>(*pid));
        QTRY_VERIFY_WITH_TIMEOUT(::IsWindowEnabled(*window), 5000);
    }

    // That one closed, as its user closes it; ended if it does not go.
    static void closeTotalCommander(qint64 pid)
    {
        if (pid <= 0)
            return;
        const ws::win32::UniqueHandle running(::OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid)));
        for (HWND window = ::FindWindowW(L"TTOTAL_CMD", nullptr); window; window = ::FindWindowExW(nullptr, window, L"TTOTAL_CMD", nullptr)) {
            DWORD owner = 0;
            ::GetWindowThreadProcessId(window, &owner);
            if (owner == static_cast<DWORD>(pid))
                ::PostMessageW(window, WM_CLOSE, 0, 0);
        }
        if (running.valid() && ::WaitForSingleObject(running.get(), 30000) == WAIT_TIMEOUT)
            ::TerminateProcess(running.get(), 1);
    }

    // Explorer's own "close tab" (Ctrl+W); the window goes with its last tab.
    static void closeExplorerTab(HWND tab)
    {
        DWORD_PTR result = 0;
        if (::IsWindow(tab))
            ::SendMessageTimeoutW(tab, WM_COMMAND, 0xA021, 1, SMTO_ABORTIFHUNG, 2000, &result);
    }

    // `path` is the one item selected in `tab`, in sight in its list: soon,
    // and still after Explorer has had a moment to settle.
    static void verifySelectedInSight(HWND tab, const QString& path)
    {
        const QString name = QFileInfo(path).completeBaseName(); // shown with or without its extension
        const auto inSight = [&] {
            const ExplorerSelection selected = explorerSelection(tab);
            return selected.name.startsWith(name) && !selected.outOfSight;
        };
        QTRY_VERIFY_WITH_TIMEOUT(inSight(), 3000);
        QTest::qWait(500);
        const ExplorerSelection selected = explorerSelection(tab);
        QVERIFY2(selected.name.startsWith(name) && !selected.outOfSight,
            qPrintable(u"%1 selected, %2"_s.arg(selected.name, selected.outOfSight ? u"out of sight"_s : u"in sight"_s)));
    }

private slots:
    // GitHub #582: a line typed after ">" that only a command prompt reads
    // (a redirection, cmd's own "echo") reaches cmd.exe whole, quotes and
    // all, through the way programs are started here. The line ends the
    // prompt itself ("& exit"): as typed by a user it would stay open.
    void runLineReachesThePromptWhole()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString out = QDir::toNativeSeparators(dir.filePath(u"run line.txt"_s)); // a space: the quotes must arrive
        std::atomic<int> started {-1};
        ws::shell::runLine(u"echo ws-run-line> \"%1\" & exit"_s.arg(out), false, [&](bool ok) { started = ok ? 1 : 0; });
        QTRY_VERIFY_WITH_TIMEOUT(started.load() >= 0, 15'000);
        QCOMPARE(started.load(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(out).size() > 0, 15'000);
        QFile file(out);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll().trimmed(), QByteArray("ws-run-line"));
    }

    // GitHub #582: a shortcut in a folder of PATH starts by its name, as from
    // the Run box. A real shortcut, to a batch file that leaves a mark.
    void runLineStartsAShortcutOnThePath()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = QDir::toNativeSeparators(dir.path());
        QFile script(dir.filePath(u"mark.cmd"_s));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("@echo ws-582-shortcut> \"%~dp0mark.txt\"\r\n");
        script.close();
        QVERIFY(QFile::link(script.fileName(), dir.filePath(u"ws582run.lnk"_s)));
        const QString before = qEnvironmentVariable("PATH");
        const auto setPath = [](const QString& value) { ::SetEnvironmentVariableW(L"PATH", reinterpret_cast<const wchar_t*>(value.utf16())); };
        const auto restore = qScopeGuard([&] { setPath(before); });
        setPath(before + u';' + folder);
        std::atomic<int> started {-1};
        ws::shell::runLine(u"ws582run"_s, false, [&](bool ok) { started = ok ? 1 : 0; });
        QTRY_VERIFY_WITH_TIMEOUT(started.load() >= 0, 15'000);
        QCOMPARE(started.load(), 1);
        const QString mark = dir.filePath(u"mark.txt"_s);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(mark).size() > 0, 15'000);
        QFile file(mark);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll().trimmed(), QByteArray("ws-582-shortcut"));
    }

    // GitHub #626: a run line given a working directory executes inside it,
    // not in %USERPROFILE%, and refuses to fall back silently when an explicit
    // directory does not exist.
    void runLineUsesWorkingDirectory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = QDir::toNativeSeparators(dir.path());
        std::atomic<int> started {-1};
        ws::shell::runLine(u"mkdir ws626dir & echo ws-626-ok> ws626dir\\mark.txt & exit"_s, false,
            [&](bool ok) { started = ok ? 1 : 0; }, folder);
        QTRY_VERIFY_WITH_TIMEOUT(started.load() >= 0, 15'000);
        QCOMPARE(started.load(), 1);
        const QString mark = dir.filePath(u"ws626dir/mark.txt"_s);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(mark).size() > 0, 15'000);
        QFile file(mark);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll().trimmed(), QByteArray("ws-626-ok"));

        std::atomic<int> missingStarted {-1};
        ws::shell::runLine(u"echo nope & exit"_s, false, [&](bool ok) { missingStarted = ok ? 1 : 0; },
            QDir::toNativeSeparators(dir.filePath(u"does-not-exist-626"_s)));
        QTRY_VERIFY_WITH_TIMEOUT(missingStarted.load() >= 0, 15'000);
        QCOMPARE(missingStarted.load(), 0);
    }

    // A mouse gesture's 运行命令 (the run_line tool): run hidden, the prompt
    // ends by itself, and the text selected arrives where {query} was; words
    // cmd.exe would read as its own run nothing.
    void gestureCommandRunsHiddenWithTheWords()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString out = QDir::toNativeSeparators(dir.filePath(u"gesture run.txt"_s));
        std::atomic<int> result {-1};
        const auto done = [&](ws::shell::LineResult r) { result = static_cast<int>(r); };
        ws::shell::runCommandLine(u"echo {query}> \"%1\""_s.arg(out), u"ws-gesture"_s, true, false, done);
        QTRY_VERIFY_WITH_TIMEOUT(result.load() >= 0, 15'000);
        QCOMPARE(result.load(), static_cast<int>(ws::shell::LineResult::Started));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(out).size() > 0, 15'000);
        QFile file(out);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll().trimmed(), QByteArray("ws-gesture"));
        file.close();

        const QString never = QDir::toNativeSeparators(dir.filePath(u"never.txt"_s));
        result = -1;
        ws::shell::runCommandLine(u"echo {query}> \"%1\""_s.arg(never), u"a & echo b"_s, true, false, done);
        QTRY_VERIFY_WITH_TIMEOUT(result.load() >= 0, 15'000);
        QCOMPARE(result.load(), static_cast<int>(ws::shell::LineResult::WordsRefused));
        QVERIFY(!QFileInfo::exists(never));
    }

    // GitHub #568: a file manager that takes folders over without
    // administrator rights registers its COM class under HKCU alone, which
    // Windows keeps from elevated processes. Told by the registry, on a class
    // of this test's own: the user's Folder class is not touched.
    void verbHandlerOfTheUserAlone()
    {
        const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString shellClass = u"WinShun.Test568."_s + id;
        const QString handler = QUuid::createUuid().toString(QUuid::WithBraces).toUpper();
        const QString classes = u"HKEY_CURRENT_USER\\Software\\Classes"_s;
        const auto cleanup = qScopeGuard([&] {
            QSettings registry(classes, QSettings::NativeFormat);
            registry.remove(shellClass);
            registry.remove(u"CLSID/"_s + handler);
        });
        const auto setHandler = [&](const QString& clsid) {
            QSettings registry(classes, QSettings::NativeFormat);
            registry.setValue(shellClass + u"/shell/open/command/DelegateExecute"_s, clsid);
            registry.sync();
        };
        const std::wstring name = shellClass.toStdWString();
        QVERIFY2(!ws::shell::perUserVerbHandler(name), "a class nobody registered");
        {
            QSettings registry(classes, QSettings::NativeFormat);
            registry.setValue(shellClass + u"/shell/open/command/."_s, u"\"C:\\Windows\\notepad.exe\" \"%1\""_s);
        }
        QVERIFY2(!ws::shell::perUserVerbHandler(name), "a verb that is a command line starts in any process");
        setHandler(u"{00021401-0000-0000-C000-000000000046}"_s); // CLSID_ShellLink: the machine's
        QVERIFY2(!ws::shell::perUserVerbHandler(name), "a class registered for the machine is within an elevated process's reach");
        setHandler(handler);
        QVERIFY2(!ws::shell::perUserVerbHandler(name), "a class registered nowhere is not the user's own");
        {
            QSettings registry(classes, QSettings::NativeFormat);
            registry.setValue(u"CLSID/"_s + handler + u"/LocalServer32/."_s, u"C:\\ws568-missing\\handler.exe"_s);
        }
        QVERIFY2(ws::shell::perUserVerbHandler(name), "a class registered for this user alone");
    }

    // A call into a COM object whose thread has stopped answering (as a File
    // Explorer window that is busy) waits for as long as that takes: with a
    // limit it comes back failed soon after the limit, from a worker's
    // single-threaded apartment and from the multithreaded one.
    void comCallLimit_data()
    {
        QTest::addColumn<bool>("singleThreaded");
        QTest::newRow("single-threaded apartment") << true;
        QTest::newRow("multithreaded apartment") << false;
    }

    void comCallLimit()
    {
        QFETCH(bool, singleThreaded);
        struct Object : IPersist {
            std::atomic<ULONG> references {1};
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override
            {
                if (iid != IID_IUnknown && iid != IID_IPersist) {
                    *out = nullptr;
                    return E_NOINTERFACE;
                }
                *out = static_cast<IPersist*>(this);
                AddRef();
                return S_OK;
            }
            ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
            ULONG STDMETHODCALLTYPE Release() override { return --references; }
            HRESULT STDMETHODCALLTYPE GetClassID(CLSID* id) override
            {
                *id = CLSID_NULL;
                return S_OK;
            }
        };
        // The object's thread: answers, then stops answering until let go, then answers again.
        std::promise<IStream*> marshaled;
        std::atomic<bool> stop {false}, hung {false}, done {false};
        const HANDLE letGo = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::thread server([&] {
            if (FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
                marshaled.set_value(nullptr);
                return;
            }
            Object object;
            IStream* stream = nullptr;
            ::CoMarshalInterThreadInterfaceInStream(IID_IPersist, &object, &stream);
            marshaled.set_value(stream);
            const auto answer = [&](const std::atomic<bool>& until) {
                while (!until.load()) {
                    MSG message;
                    while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                        ::DispatchMessageW(&message);
                    ::Sleep(2);
                }
            };
            answer(stop);
            hung = true;
            ::WaitForSingleObject(letGo, 20'000); // no messages taken: no call answered
            answer(done);
            ::CoDisconnectObject(&object, 0);
            ::CoUninitialize();
        });
        HRESULT before = E_FAIL, limited = S_OK;
        qint64 took = -1;
        bool passed = false;
        std::thread client([&] {
            IStream* stream = marshaled.get_future().get();
            if (!stream || FAILED(::CoInitializeEx(nullptr, singleThreaded ? COINIT_APARTMENTTHREADED : COINIT_MULTITHREADED)))
                return;
            IPersist* object = nullptr;
            if (SUCCEEDED(::CoGetInterfaceAndReleaseStream(stream, IID_PPV_ARGS(&object))) && object) {
                CLSID id {};
                before = object->GetClassID(&id);
                stop = true;
                while (!hung.load())
                    ::Sleep(2);
                QElapsedTimer timer;
                timer.start();
                {
                    const ws::ComCallLimit limit(std::chrono::milliseconds(300));
                    limited = object->GetClassID(&id);
                    took = timer.elapsed();
                    passed = limit.passed();
                }
                ::SetEvent(letGo);
                object->Release(); // answered again by now
            }
            ::CoUninitialize();
        });
        client.join();
        ::SetEvent(letGo);
        done = true;
        server.join();
        ::CloseHandle(letGo);
        QCOMPARE(before, S_OK);
        QVERIFY2(FAILED(limited), "the call was answered by a thread that takes no messages");
        qInfo("given up after %lld ms with 0x%08lx", took, static_cast<unsigned long>(limited));
        QVERIFY(passed);
        QVERIFY2(took >= 250 && took < 5000, qPrintable(u"%1 ms"_s.arg(took)));
    }

    // A File Explorer window the shell's list of windows does not tell of
    // (a Windows 10 user's diagnostics: Ctrl+G and the return from Explorer
    // did nothing, and no move was ever tried): its folder is read from its
    // address bar, whose crumbs name it ("Address: <folder>", as a file
    // dialog's). This PC and the like name no folder; a hidden window is none.
    void explorerWindowTheShellDoesNotList()
    {
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QString shown = QDir::toNativeSeparators(fixture.filePath(u"新建文件夹 (2)"_s));
        QVERIFY(QDir().mkpath(shown));
        for (const wchar_t* name : {L"CabinetWClass", L"WorkerW", L"ReBarWindow32", L"Address Band Root",
                 L"msctls_progress32", L"Breadcrumb Parent", L"ToolbarWindow32"}) {
            WNDCLASSW wc {};
            wc.lpfnWndProc = ::DefWindowProcW;
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.lpszClassName = name;
            ::RegisterClassW(&wc); // this module's, before another of the same name
        }
        const HWND frame = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"CabinetWClass", L"", WS_POPUP,
            -32000, -32000, 0, 0, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(frame);
        const auto destroy = qScopeGuard([&] { ::DestroyWindow(frame); });
        HWND crumbs = frame;
        for (const wchar_t* name : {L"WorkerW", L"ReBarWindow32", L"Address Band Root", L"msctls_progress32",
                 L"Breadcrumb Parent", L"ToolbarWindow32"}) {
            crumbs = ::CreateWindowExW(0, name, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, crumbs, nullptr,
                ::GetModuleHandleW(nullptr), nullptr);
            QVERIFY(crumbs);
        }
        const auto told = [&] {
            for (const ws::filemanager::Folder& folder : ws::filemanager::openFolders()) {
                if (folder.shownIn == ws::filemanager::Kind::Explorer && QString::fromStdWString(folder.path) == shown)
                    return true;
            }
            return false;
        };
        ::SetWindowTextW(crumbs, (u"地址: "_s + shown).toStdWString().c_str());
        QVERIFY(!told()); // not shown: no window of the user's
        ::ShowWindow(frame, SW_SHOWNOACTIVATE);
        QVERIFY(ws::filemanager::kindOf(frame) == ws::filemanager::Kind::Explorer);
        QVERIFY(told());
        QCOMPARE(QString::fromStdWString(ws::filemanager::explorerAddressFolder(frame)), shown);
        ::SetWindowTextW(crumbs, L"地址: 此电脑");
        QVERIFY(!told());
        ::SetWindowTextW(crumbs, (u"Address: "_s + shown + u"\\gone"_s).toStdWString().c_str());
        QVERIFY(!told()); // no folder on disk
    }

    // Clover 3.5.6, as measured: each tab is a holder (Clover_WidgetWin_1, a
    // child window) with a File Explorer window in it that has no WS_CHILD.
    // The shown tab's holder is in Clover's window (Clover_WidgetWin_0), the
    // others are taken out to the desktop, hidden. The folder to go to is the
    // shown tab's, not the first one opened (a Windows 10 user's Ctrl+G always
    // went to the first tab). Stand-ins here, which the shell's list does not
    // tell of: read from their address bars.
    void cloverShownTabIsGoneTo()
    {
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QStringList folders {QDir::toNativeSeparators(fixture.filePath(u"first"_s)),
            QDir::toNativeSeparators(fixture.filePath(u"second"_s))};
        for (const QString& folder : folders)
            QVERIFY(QDir().mkpath(folder));
        const HINSTANCE module = ::GetModuleHandleW(nullptr);
        for (const wchar_t* name : {L"Clover_WidgetWin_0", L"Clover_WidgetWin_1", L"CabinetWClass", L"WorkerW",
                 L"ReBarWindow32", L"Address Band Root", L"msctls_progress32", L"Breadcrumb Parent", L"ToolbarWindow32"}) {
            WNDCLASSW wc {};
            wc.lpfnWndProc = ::DefWindowProcW;
            wc.hInstance = module;
            wc.lpszClassName = name;
            ::RegisterClassW(&wc);
        }
        const HWND clover = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Clover_WidgetWin_0", L"",
            WS_POPUP, -32000, -32000, 0, 0, nullptr, nullptr, module, nullptr);
        QVERIFY(clover);
        const auto destroy = qScopeGuard([&] { ::DestroyWindow(clover); });
        std::vector<HWND> holders;
        std::vector<HWND> tabs;
        const auto closeTabs = qScopeGuard([&] {
            for (const HWND holder : holders)
                ::DestroyWindow(holder); // those taken out are not Clover's children any more
        });
        for (qsizetype i = 0; i < folders.size(); ++i) {
            const HWND holder = ::CreateWindowExW(0, L"Clover_WidgetWin_1", L"", WS_CHILD, 0, 0, 10, 10, clover,
                nullptr, module, nullptr);
            QVERIFY(holder);
            holders.push_back(holder);
            const HWND tab = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"CabinetWClass", L"", WS_POPUP,
                -32000, -32000, 0, 0, nullptr, nullptr, module, nullptr);
            QVERIFY(tab);
            tabs.push_back(tab);
            ::SetParent(tab, holder); // no WS_CHILD added, as Clover does it
            HWND crumbs = tab;
            for (const wchar_t* name : {L"WorkerW", L"ReBarWindow32", L"Address Band Root", L"msctls_progress32",
                     L"Breadcrumb Parent", L"ToolbarWindow32"}) {
                crumbs = ::CreateWindowExW(0, name, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, crumbs, nullptr, module, nullptr);
                QVERIFY(crumbs);
            }
            ::SetWindowTextW(crumbs, (u"地址: "_s + folders[i]).toStdWString().c_str());
        }
        // Which of the two comes first among the folders (others may be open).
        const auto goneTo = [&] {
            for (const ws::filemanager::Folder& folder : ws::filemanager::openFolders()) {
                if (folders.contains(QString::fromStdWString(folder.path)))
                    return QString::fromStdWString(folder.path);
            }
            return QString();
        };
        const auto show = [&](int shown) { // as a click on that tab does
            const int other = 1 - shown;
            ::ShowWindow(tabs[other], SW_HIDE);
            ::ShowWindow(holders[other], SW_HIDE);
            ::SetParent(holders[other], nullptr);
            ::SetParent(holders[shown], clover);
            ::ShowWindow(holders[shown], SW_SHOWNA);
            ::ShowWindow(tabs[shown], SW_SHOWNA);
        };
        show(1);
        ::ShowWindow(clover, SW_SHOWNOACTIVATE);
        QCOMPARE(goneTo(), folders[1]);
        show(0);
        QCOMPARE(goneTo(), folders[0]);
        show(1);
        QCOMPARE(goneTo(), folders[1]);
        // A holder taken out is not a Clover window of its own, wherever it
        // is among the windows.
        ::SetWindowPos(holders[0], HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        QCOMPARE(goneTo(), folders[1]);
        QVERIFY(ws::filemanager::cloverShownTab(clover) == tabs[1]);
        QVERIFY(!ws::filemanager::cloverShownTab(holders[0]));
        QVERIFY(!ws::filemanager::cloverShownTab(tabs[1]));
        // Minimized, Clover hides the shown tab too, in its place.
        ::ShowWindow(clover, SW_SHOWMINNOACTIVE);
        ::ShowWindow(tabs[1], SW_HIDE);
        ::ShowWindow(holders[1], SW_HIDE);
        QVERIFY(ws::filemanager::cloverShownTab(clover) == tabs[1]);
    }

    // Windows' own Open dialog, in another process, taken to a folder through
    // its address bar. After it the keyboard focus is back in the file name
    // box it was in (the address bar's is given back) ...
    // ... and a focus the user has put into the dialog meanwhile is theirs:
    // a click on a file while a slow folder was being listed lost the focus
    // to the file name box again, under the pointer ("after Ctrl+G a file
    // needs several clicks", a report from the feedback page).
    void realDialogFocusAfterGoingToAFolder_data()
    {
        QTest::addColumn<bool>("userMoves");
        QTest::newRow("left alone") << false;
        QTest::newRow("the user goes into the list meanwhile") << true;
    }

    void realDialogFocusAfterGoingToAFolder()
    {
        QFETCH(bool, userMoves);
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QString start = QDir::toNativeSeparators(fixture.filePath(u"起点"_s));
        const QString target = QDir::toNativeSeparators(fixture.filePath(u"目标 文件夹"_s));
        QVERIFY(QDir().mkpath(start) && QDir().mkpath(target));
        QFile script(fixture.filePath(u"dialog.ps1"_s));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("param([string]$start)\n"
                     "Add-Type -AssemblyName System.Windows.Forms\n"
                     "$d = New-Object System.Windows.Forms.OpenFileDialog\n"
                     "$d.Title = 'WinShun focus probe dialog'\n"
                     "$d.InitialDirectory = $start\n"
                     "[void]$d.ShowDialog()\n");
        script.close();
        QProcess program;
        program.start(u"powershell.exe"_s, {u"-NoProfile"_s, u"-STA"_s, u"-ExecutionPolicy"_s, u"Bypass"_s, u"-File"_s,
            QDir::toNativeSeparators(script.fileName()), start});
        const auto stop = qScopeGuard([&] {
            program.kill(); // this test's own dialog only
            program.waitForFinished(3000);
        });
        QVERIFY(program.waitForStarted(10'000));
        HWND dialog = nullptr;
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < 30'000) {
            dialog = ::FindWindowW(L"#32770", L"WinShun focus probe dialog");
            DWORD pid = 0;
            if (dialog && ::GetWindowThreadProcessId(dialog, &pid) && pid == static_cast<DWORD>(program.processId())
                && ws::filedialog::kind(dialog) == ws::filedialog::Kind::Open)
                break;
            dialog = nullptr;
            QTest::qWait(100);
        }
        QVERIFY2(dialog, "the Open dialog never came");
        const auto focused = [dialog] {
            GUITHREADINFO info {sizeof(GUITHREADINFO)};
            return ::GetGUIThreadInfo(::GetWindowThreadProcessId(dialog, nullptr), &info) ? info.hwndFocus : nullptr;
        };
        const auto front = [dialog] {
            if (::GetForegroundWindow() == dialog)
                return true;
            INPUT nothing {};
            nothing.type = INPUT_MOUSE; // no move, no button: the last input is this process's, which may then hand the front on
            ::SendInput(1, &nothing, sizeof nothing);
            const DWORD theirs = ::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr);
            const bool attached = theirs && ::AttachThreadInput(::GetCurrentThreadId(), theirs, TRUE);
            ::SetForegroundWindow(dialog);
            if (attached)
                ::AttachThreadInput(::GetCurrentThreadId(), theirs, FALSE);
            return ws::filedialog::waitForFront(dialog);
        };
        bool inFront = false; // Windows may refuse for a moment (another window just closed, a key held)
        for (int attempt = 0; attempt < 5 && !inFront; ++attempt)
            inFront = front() && ws::filedialog::waitForFront(dialog);
        if (!inFront)
            QSKIP("the dialog could not be brought to the front here");
        QVERIFY(ws::filedialog::waitForLocation(dialog));
        const HWND nameBox = focused();
        wchar_t name[32] {};
        ::GetClassNameW(nameBox, name, 32);
        QCOMPARE(QString::fromWCharArray(name), u"Edit"_s); // the file name box, where an Open dialog starts

        if (!userMoves) {
            QVERIFY(ws::filedialog::goTo(dialog, target.toStdWString()));
            QCOMPARE(QString::fromStdWString(ws::filedialog::currentFolder(dialog)), target);
            if (::GetForegroundWindow() != dialog)
                QSKIP("another window came to the front meanwhile");
            QCOMPARE(focused(), nameBox);
            return;
        }

        // The user in the list of files while the dialog is still waited for:
        // as a click there does. Taken to the folder it is in under another
        // spelling, the dialog shows nothing new and the wait for its address
        // to change runs its full second and a half, as with a folder slow
        // to list. The focus stays where it was put meanwhile.
        // The items view is the DirectUIHWND under SHELLDLL_DefView. The
        // dialog builds it after its address shows the folder: at once mostly,
        // some 5 s later now and then (Windows 11 26200, CPU load or not), and
        // it may build it anew just after (the one found first was gone). So
        // it is waited for until the same one has been there 300 ms.
        const auto findView = [dialog] {
            HWND found = nullptr;
            ::EnumChildWindows(dialog, [](HWND child, LPARAM data) -> BOOL {
                wchar_t name[32] {};
                ::GetClassNameW(child, name, 32);
                wchar_t parent[32] {};
                ::GetClassNameW(::GetParent(child), parent, 32);
                if (::wcscmp(name, L"DirectUIHWND") != 0 || ::wcscmp(parent, L"SHELLDLL_DefView") != 0 || !::IsWindowVisible(child))
                    return TRUE;
                *reinterpret_cast<HWND*>(data) = child;
                return FALSE;
            }, reinterpret_cast<LPARAM>(&found));
            return found;
        };
        HWND view = nullptr;
        QElapsedTimer viewFor;
        const auto viewSettled = [&] {
            if (const HWND now = findView(); now != view) {
                view = now;
                viewFor.start();
            }
            return view && viewFor.elapsed() >= 300;
        };
        QTRY_VERIFY2_WITH_TIMEOUT(viewSettled(), "the dialog's list of files was not found", 15000);
        const QString again = target + u"\\..\\"_s + QFileInfo(start).fileName();
        std::atomic<bool> going {true};
        auto moved = std::async(std::launch::async, [&] {
            const auto addressBoxHasFocus = [&] {
                const HWND at = focused();
                wchar_t name[32] {};
                ::GetClassNameW(at, name, 32);
                return at != nameBox && ::wcscmp(name, L"Edit") == 0;
            };
            while (going.load() && !addressBoxHasFocus()) // made by the click: the move is under way
                ::Sleep(1);
            QElapsedTimer typed;
            typed.start();
            while (going.load() && addressBoxHasFocus() && typed.elapsed() < 400) // Enter taken, the box closed
                ::Sleep(1);
            ::Sleep(150);
            // The list as it is now: going there (the same folder too), the
            // dialog builds its list window anew (Windows 11 26200: the one
            // found before was gone, and the focus sent there went nowhere).
            HWND list = nullptr;
            QElapsedTimer listed;
            listed.start();
            while (going.load() && !(list = findView()) && listed.elapsed() < 800)
                ::Sleep(5);
            if (!going.load() || !list)
                return false;
            ::SendMessageTimeoutW(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(list), TRUE, SMTO_ABORTIFHUNG, 1000, nullptr);
            const HWND at = focused();
            return at == list || ::IsChild(list, at); // in the list for real, or the case is not made here
        });
        QElapsedTimer took;
        took.start();
        const bool went = ws::filedialog::goTo(dialog, again.toStdWString());
        const qint64 tookMs = took.elapsed();
        going = false;
        const bool userMoved = moved.get();
        QVERIFY(went);
        if (!userMoved || tookMs < 1000 || ::GetForegroundWindow() != dialog)
            QSKIP("the focus could not be moved into the list while the dialog was waited for here");
        QVERIFY2(focused() != nameBox, "the focus was taken back from where the user had put it");
    }

    void xyplorerDiscoveryAndFallbacks()
    {
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QString folderA = QDir::toNativeSeparators(fixture.filePath(u"项目 甲"_s));
        const QString folderB = QDir::toNativeSeparators(fixture.filePath(u"Work - 2026"_s));
        const QString folderC = QDir::toNativeSeparators(fixture.filePath(u"子目录 C"_s));
        QVERIFY(QDir().mkpath(folderA));
        QVERIFY(QDir().mkpath(folderB));
        QVERIFY(QDir().mkpath(folderC));

        const auto writeState = [](const QString& file, const QJsonObject& obj) {
            QFile out(file);
            return out.open(QIODevice::WriteOnly | QIODevice::Truncate)
                && out.write(QJsonDocument(obj).toJson(QJsonDocument::Compact)) > 0;
        };

        // 1. XYplorerFree.exe with non-default ThunderRT6Main title, covering all 3 tiers.
        const QString xyFreeExe = fixture.filePath(u"XYplorerFree.exe"_s);
        stage(fixture, xyFreeExe, false);
        const QString ready = fixture.filePath(u"xy-ready.json"_s);
        const QString stateFile = fixture.filePath(u"xy-state.json"_s);
        QVERIFY(writeState(stateFile, {
            {u"runtimeTitle"_s, u"XYplorerFree"_s},
            {u"title"_s, folderA + u" - XYplorerFree 17.40"_s},
            {u"showAddr"_s, true},
            {u"addr"_s, folderB},
            {u"filter"_s, folderC},
            {u"hidden"_s, folderC},
            {u"reply"_s, u"1\r\n|"_s + folderA + u"|"_s + folderB + u"\r\n|"_s + folderC},
        }));
        QProcess child;
        const auto stop = qScopeGuard([&] {
            if (child.state() != QProcess::NotRunning) {
                child.kill();
                child.waitForFinished();
            }
        });
        child.start(xyFreeExe, {u"--xyplorer-fixture"_s, ready, stateFile});
        QVERIFY(child.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(ready).size() > 0, 5000);
        QFile handshake(ready);
        QVERIFY(handshake.open(QIODevice::ReadOnly));
        const QJsonObject handles = QJsonDocument::fromJson(handshake.readAll()).object();
        const HWND mainWnd = reinterpret_cast<HWND>(static_cast<quintptr>(handles.value(u"main"_s).toInteger()));
        const HWND ownedDlg = reinterpret_cast<HWND>(static_cast<quintptr>(handles.value(u"dialog"_s).toInteger()));
        QVERIFY(mainWnd && ownedDlg);

        QCOMPARE(ws::filemanager::kindOf(mainWnd), std::optional(ws::filemanager::Kind::XYplorer));
        QVERIFY(!ws::filemanager::kindOf(ownedDlg)); // owned XYplorer dialog is never the main window

        // Tier 1: WM_COPYDATA script returns active + inactive + background tabs.
        QCOMPARE(QString::fromStdWString(ws::filemanager::frontFolder(mainWnd)), folderA);
        {
            // Concurrent queries (as DialogBar::lookAround + DialogJump::autoJump do on open)
            // are serialized by askXYplorer without corrupting replies.
            auto other = std::async(std::launch::async, [mainWnd] { return ws::filemanager::frontFolder(mainWnd); });
            const auto folders = ws::filemanager::openFolders();
            QCOMPARE(QString::fromStdWString(other.get()), folderA);
            const auto hasXY = [&](const QString& target) {
                return std::ranges::any_of(folders, [&](const ws::filemanager::Folder& f) {
                    return f.shownIn == ws::filemanager::Kind::XYplorer
                        && QString::fromStdWString(f.path).compare(target, Qt::CaseInsensitive) == 0;
                });
            };
            QVERIFY(hasXY(folderA));
            QVERIFY(hasXY(folderB));
            QVERIFY(hasXY(folderC));
        }

        // Tier 2: scripting unanswered (XYplorerFree / modal) -> visible wide address bar beats narrower filter and hidden box.
        QVERIFY(writeState(stateFile, {
            {u"title"_s, u"此电脑 - XYplorerFree 17.40"_s},
            {u"showAddr"_s, true},
            {u"addr"_s, folderB + u"?*.xlsx"_s},
            {u"filter"_s, folderC},
            {u"hidden"_s, folderA},
            {u"reply"_s, u""_s},
        }));
        QCOMPARE(::SendMessageW(mainWnd, kXYplorerReloadMsg, 0, 0), LRESULT(1));
        QCOMPARE(QString::fromStdWString(ws::filemanager::frontFolder(mainWnd)), folderB);

        // Tier 2b: special folder alias ("Documents") in primary address bar resolves to real known folder.
        {
            PWSTR docs = nullptr;
            const bool haveDocs = SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &docs)) && docs;
            const QString docsPath = haveDocs ? QString::fromWCharArray(docs) : QString();
            ::CoTaskMemFree(docs);
            if (!docsPath.isEmpty() && QDir(docsPath).exists()) {
                QVERIFY(writeState(stateFile, {
                    {u"title"_s, u"Documents - XYplorerFree 17.40"_s},
                    {u"showAddr"_s, true},
                    {u"addr"_s, u"Documents"_s},
                    {u"filter"_s, u""_s},
                    {u"hidden"_s, folderA},
                    {u"reply"_s, u""_s},
                }));
                QCOMPARE(::SendMessageW(mainWnd, kXYplorerReloadMsg, 0, 0), LRESULT(1));
                QCOMPARE(QString::fromStdWString(ws::filemanager::frontFolder(mainWnd)).toLower(), docsPath.toLower());
            }
        }

        // Tier 3: scripting unanswered & address bar hidden -> window title fallback (works across UIPI too).
        QVERIFY(writeState(stateFile, {
            {u"title"_s, folderC + u" - XYplorer 28.50 - (Academic)"_s},
            {u"showAddr"_s, false},
            {u"addr"_s, folderA},
            {u"filter"_s, u""_s},
            {u"hidden"_s, folderA},
            {u"reply"_s, u""_s},
        }));
        QCOMPARE(::SendMessageW(mainWnd, kXYplorerReloadMsg, 0, 0), LRESULT(1));
        QCOMPARE(QString::fromStdWString(ws::filemanager::frontFolder(mainWnd)), folderC);

        // Tier 3b: reversed "App Name First" title format.
        QVERIFY(writeState(stateFile, {
            {u"title"_s, u"XYplorer 28.50 - (Academic) - "_s + folderB},
            {u"showAddr"_s, false},
            {u"addr"_s, u""_s},
            {u"filter"_s, u""_s},
            {u"hidden"_s, folderA},
            {u"reply"_s, u""_s},
        }));
        QCOMPARE(::SendMessageW(mainWnd, kXYplorerReloadMsg, 0, 0), LRESULT(1));
        QCOMPARE(QString::fromStdWString(ws::filemanager::frontFolder(mainWnd)), folderB);

        // Virtual location (This PC): none of the tiers fabricates a stale/hidden folder,
        // and a known-folder word ("文档") typed in the narrower live-filter box is ignored.
        QVERIFY(writeState(stateFile, {
            {u"title"_s, u"此电脑 - XYplorer 28.50 - (Academic)"_s},
            {u"showAddr"_s, true},
            {u"addr"_s, u"此电脑"_s},
            {u"filter"_s, u"文档"_s},
            {u"hidden"_s, folderA},
            {u"reply"_s, u"0\r\n|此电脑\r\n|"_s},
        }));
        QCOMPARE(::SendMessageW(mainWnd, kXYplorerReloadMsg, 0, 0), LRESULT(1));
        QVERIFY(ws::filemanager::frontFolder(mainWnd).empty());

        ::PostMessageW(mainWnd, WM_CLOSE, 0, 0);
        QVERIFY(child.waitForFinished(5000));

        // 2. Helper binary XYcopy.exe must never be misidentified as XYplorer.
        const QString xyCopyExe = fixture.filePath(u"XYcopy.exe"_s);
        stage(fixture, xyCopyExe, false);
        const QString copyReady = fixture.filePath(u"xycopy-ready.json"_s);
        QProcess helper;
        const auto stopHelper = qScopeGuard([&] {
            if (helper.state() != QProcess::NotRunning) {
                helper.kill();
                helper.waitForFinished();
            }
        });
        helper.start(xyCopyExe, {u"--xyplorer-fixture"_s, copyReady, stateFile});
        QVERIFY(helper.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(copyReady).size() > 0, 5000);
        QFile copyHandshake(copyReady);
        QVERIFY(copyHandshake.open(QIODevice::ReadOnly));
        const HWND copyMain = reinterpret_cast<HWND>(
            static_cast<quintptr>(QJsonDocument::fromJson(copyHandshake.readAll()).object().value(u"main"_s).toInteger()));
        QVERIFY(copyMain);
        QVERIFY(!ws::filemanager::kindOf(copyMain));
        ::PostMessageW(copyMain, WM_CLOSE, 0, 0);
        QVERIFY(helper.waitForFinished(5000));
    }

    void tessoaProductionDiscovery()
    {
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QString executable = fixture.filePath(u"tessoa.exe"_s);
        stage(fixture, executable, false);
        const QString ready = fixture.filePath(u"ready"_s);
        const QString path = fixture.filePath(u"path"_s);
        const QString folder = QDir::toNativeSeparators(fixture.filePath(u"中文 空格"_s));
        QVERIFY(QDir().mkpath(folder));
        QFile state(path);
        QVERIFY(state.open(QIODevice::WriteOnly));
        state.write(folder.toUtf8());
        state.close();
        QProcess child;
        const auto stop = qScopeGuard([&] { if (child.state() != QProcess::NotRunning) { child.kill(); child.waitForFinished(); } });
        child.start(executable, {u"--tessoa-fixture"_s, ready, path});
        QVERIFY(child.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(ready).size() > 0, 5000);
        QFile handshake(ready);
        QVERIFY(handshake.open(QIODevice::ReadOnly));
        const HWND window = reinterpret_cast<HWND>(handshake.readAll().toULongLong());
        QVERIFY(ws::filemanager::kindOf(window) == ws::filemanager::Kind::Tessoa);
        QCOMPARE(QString::fromStdWString(ws::filemanager::frontFolder(window)), folder);
        QVERIFY(state.open(QIODevice::WriteOnly | QIODevice::Truncate));
        state.close(); // Tessoa's next active tab is a virtual page.
        QVERIFY(ws::filemanager::frontFolder(window).empty());
        QVERIFY(child.waitForFinished(5000));
        QCOMPARE(child.exitCode(), 0);
    }

    // Rustyfiles (GitHub #549): its main window known, its popups not; what its
    // state pipe tells taken for the window in front, Ctrl+G and the bar; the
    // pipe turned off told (filemanager::setRustyfilesOff), and nothing read.
    void rustyfilesStatePipe()
    {
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QString executable = fixture.filePath(u"rustyfiles.exe"_s);
        stage(fixture, executable, false);
        const QString ready = fixture.filePath(u"ready"_s);
        const QString statePath = fixture.filePath(u"state.json"_s);
        const QString front = QDir::toNativeSeparators(fixture.filePath(u"中文 空格"_s));
        const QString behind = QDir::toNativeSeparators(fixture.filePath(u"behind"_s));
        QVERIFY(QDir().mkpath(front) && QDir().mkpath(behind));
        const auto writeState = [&](const QByteArray& text) {
            QFile state(statePath);
            return state.open(QIODevice::WriteOnly | QIODevice::Truncate) && state.write(text) == text.size();
        };
        const QJsonObject shown {{u"version"_s, 1},
            {u"windows"_s, QJsonArray {QJsonObject {{u"active"_s, false}, {u"active_tab"_s, 1},
                               {u"tabs"_s, QJsonArray {QJsonObject {{u"path"_s, behind}, {u"kind"_s, u"folder"_s}},
                                               QJsonObject {{u"path"_s, front}, {u"kind"_s, u"folder"_s},
                                                   {u"selection"_s, QJsonArray {front + u"\\a.txt"_s}}}}}}}}};
        QVERIFY(writeState(QJsonDocument(shown).toJson(QJsonDocument::Compact)));
        std::atomic<int> told {0};
        ws::filemanager::setRustyfilesOff([&told] { ++told; });
        const auto forget = qScopeGuard([] { ws::filemanager::setRustyfilesOff({}); });
        QProcess child;
        const auto stop = qScopeGuard([&] { if (child.state() != QProcess::NotRunning) { child.kill(); child.waitForFinished(); } });
        child.start(executable, {u"--rustyfiles-fixture"_s, ready, statePath});
        QVERIFY(child.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(ready).size() > 0, 5000);
        QFile handshake(ready);
        QVERIFY(handshake.open(QIODevice::ReadOnly));
        const QJsonObject handles = QJsonDocument::fromJson(handshake.readAll()).object();
        const HWND window = reinterpret_cast<HWND>(static_cast<quintptr>(handles.value(u"main"_s).toInteger()));
        const HWND popup = reinterpret_cast<HWND>(static_cast<quintptr>(handles.value(u"popup"_s).toInteger()));
        QVERIFY(ws::filemanager::kindOf(window) == ws::filemanager::Kind::Rustyfiles);
        QVERIFY(!ws::filemanager::kindOf(popup));

        // Its only window, without the keyboard: still that one.
        QCOMPARE(QString::fromStdWString(ws::filemanager::frontFolder(window)), front);
        const std::vector<ws::filemanager::Folder> folders = ws::filemanager::openFolders();
        const auto at = [&](const QString& path) {
            return std::ranges::find_if(folders, [&](const ws::filemanager::Folder& f) {
                return f.shownIn == ws::filemanager::Kind::Rustyfiles && QString::fromStdWString(f.path) == path;
            });
        };
        QVERIFY(at(front) != folders.end());
        QVERIFY(at(behind) != folders.end());
        QVERIFY(at(front) < at(behind)); // the tab in front first
        QCOMPARE(told.load(), 0);

        // Its switch turned off again, then the pipe gone: nothing, and told so.
        QVERIFY(writeState(R"({"version":1,"enabled":false})"));
        QVERIFY(ws::filemanager::frontFolder(window).empty());
        QCOMPARE(told.load(), 1);
        QTRY_VERIFY_WITH_TIMEOUT((ws::filemanager::frontFolder(window).empty() && told.load() >= 2), 5000);

        ::PostMessageW(window, WM_CLOSE, 0, 0);
        QVERIFY(child.waitForFinished(5000));
        QCOMPARE(child.exitCode(), 0);
    }

    void tessoaProtocol_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<int>("mode"); // 1: partial header, 2: stall, 3: oversized
        QTest::addColumn<QString>("expected");
        QTest::newRow("unicode-fragmented") << QStringLiteral("C:\\项目 资料\\2026").toUtf8() << 0 << QStringLiteral("C:\\项目 资料\\2026");
        QTest::newRow("unc") << QByteArray("\\\\nas\\team") << 0 << QStringLiteral("\\\\nas\\team");
        QTest::newRow("virtual-page") << QByteArray() << 0 << QString();
        QTest::newRow("relative") << QByteArray("previous-folder") << 0 << QString();
        QTest::newRow("invalid-utf8") << QByteArray("C:\\\xff", 4) << 0 << QString();
        QTest::newRow("incomplete-utf8") << QByteArray("C:\\\xc3", 4) << 0 << QString();
        QTest::newRow("embedded-nul") << QByteArray("C:\\good\0bad", 11) << 0 << QString();
        QTest::newRow("partial-header") << QByteArray() << 1 << QString();
        QTest::newRow("stalled-server") << QByteArray() << 2 << QString();
        QTest::newRow("oversized") << QByteArray() << 3 << QString();
    }

    void tessoaProtocol()
    {
        QFETCH(QByteArray, answer);
        QFETCH(int, mode);
        QFETCH(QString, expected);
        const HWND window = ::CreateWindowExW(0, L"STATIC", L"WinShun Tessoa protocol fixture", 0,
            0, 0, 10, 10, HWND_MESSAGE, nullptr, nullptr, nullptr);
        QVERIFY(window);
        const auto destroy = qScopeGuard([&] { ::DestroyWindow(window); });
        const std::wstring name = L"\\\\.\\pipe\\tessoa.q." + std::to_wstring(::GetCurrentProcessId());
        ws::win32::UniqueHandle server(::CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, nullptr));
        QVERIFY(server.valid());
        auto worker = std::async(std::launch::async, [&] {
            QByteArray received;
            if (!::ConnectNamedPipe(server.get(), nullptr) && ::GetLastError() != ERROR_PIPE_CONNECTED) return received;
            DWORD got = 0;
            quint32 length = 0;
            if (!::ReadFile(server.get(), &length, 4, &got, nullptr) || got != 4 || length > 256) return received;
            received.resize(length);
            if (!::ReadFile(server.get(), received.data(), length, &got, nullptr) || got != length) return QByteArray();
            if (mode == 2) { ::Sleep(750); return received; }
            length = mode == 3 ? (1u << 20) + 1 : static_cast<quint32>(answer.size());
            QByteArray packet(reinterpret_cast<const char*>(&length), mode == 1 ? 2 : 4);
            if (mode == 0) packet += answer;
            for (const char byte : packet) {
                if (!::WriteFile(server.get(), &byte, 1, &got, nullptr)) break;
            }
            // Let the client consume the complete response before closing.
            if (mode == 1) ::DisconnectNamedPipe(server.get());
            return received;
        });
        QElapsedTimer clock;
        clock.start();
        QCOMPARE(ws::tessoa::currentFolder(window), expected);
        QVERIFY2(clock.elapsed() < 1500, "Tessoa must not block the folder worker indefinitely");
        QCOMPARE(worker.get(), QByteArray("v 1\nop query-cwd\nhwnd ")
            + QByteArray::number(reinterpret_cast<quintptr>(window)) + '\n');
    }

    void tessoaAbsentAndLookalike()
    {
        const HWND window = ::CreateWindowExW(0, L"STATIC", L"Tessoa", 0,
            0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
        QVERIFY(window);
        const auto destroy = qScopeGuard([&] { ::DestroyWindow(window); });
        QVERIFY(!ws::filemanager::kindOf(window)); // title alone never identifies the executable
        QVERIFY(ws::tessoa::currentFolder(window).isEmpty());
        QVERIFY(ws::tessoa::currentFolder(nullptr).isEmpty());
    }

    void nativePickerNavigation()
    {
        std::wstring name = (u"WinShun-picker-"_s + QUuid::createUuid().toString(QUuid::Id128)).toStdWString();
        const HDESK desktop = ::CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        QVERIFY(desktop);
        const auto close = qScopeGuard([&] { ::CloseDesktop(desktop); });
        QProcess child;
        child.setCreateProcessArgumentsModifier([&](QProcess::CreateProcessArguments* args) {
            args->startupInfo->lpDesktop = name.data();
            args->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
            args->startupInfo->wShowWindow = SW_HIDE;
        });
        child.start(QCoreApplication::applicationFilePath(), {u"--picker-probe"_s});
        QVERIFY(child.waitForStarted());
        if (!child.waitForFinished(20000)) {
            child.kill(); // only this test's child, on its isolated desktop
            child.waitForFinished();
            QFAIL("Native picker did not navigate and cancel within 20 seconds");
        }
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);
    }

    void oneCommanderLookalike()
    {
        // WPF's window class is shared by unrelated apps. Even a matching
        // assembly name and title must not be enough to identify a manager.
        constexpr const wchar_t* name = L"HwndWrapper[OneCommander.exe;;WinShunTest]";
        WNDCLASSW wc {};
        wc.lpfnWndProc = ::DefWindowProcW;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = name;
        QVERIFY(::RegisterClassW(&wc));
        auto unregister = qScopeGuard([&] { ::UnregisterClassW(name, wc.hInstance); });
        const HWND window = ::CreateWindowExW(
            0, name, L"OneCommander", WS_OVERLAPPED, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
        QVERIFY(window);
        auto destroy = qScopeGuard([&] { ::DestroyWindow(window); });
        QVERIFY(!ws::filemanager::kindOf(window));
        QVERIFY(!ws::filemanager::kindOf(nullptr));
    }

    // Opt-in against a disposable portable Arke opened on a test folder with a file.
    // The driver moves focus (list, row, rename, sidebar) before each invocation.
    void arkeTypingLive()
    {
        const HWND window = reinterpret_cast<HWND>(qEnvironmentVariable("WINSHUN_ARKE_WINDOW").toULongLong());
        if (!window)
            QSKIP("Needs an isolated Arke window");
        QCOMPARE(::GetForegroundWindow(), window);
        QVERIFY(SUCCEEDED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
        const auto uninit = qScopeGuard([] { ::CoUninitialize(); });
        const QString expected = qEnvironmentVariable("WINSHUN_ARKE_LIST");
        const auto typing = ws::filemanager::arkeTyping(window);
        QCOMPARE(typing.has_value(), !expected.isEmpty());
        if (typing) {
            QCOMPARE(QString::fromStdWString(typing->folder), QDir::toNativeSeparators(expected));
            QVERIFY(!::IsRectEmpty(&typing->list));
        }
    }

    // Arke (GitHub #542), by a window of this test that answers as its
    // docs/integration.md says: JSON by WM_COPYDATA marked "ARKE", answered
    // to the asking window while the message is being sent. What its
    // windows show is read, and folders are shown in it by "open".
    void arkeInterface()
    {
        using ws::filemanager::Kind;
        constexpr const wchar_t* kClass = L"ArkeWindow";
        if (::FindWindowW(kClass, nullptr))
            QSKIP("Arke is running on this PC");
        ws::filemanager::setProgramMemory({});
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        QVERIFY(SUCCEEDED(com));
        auto uninitialize = qScopeGuard([] { ::CoUninitialize(); });
        QTemporaryDir temporary(QDir::tempPath() + u"/WinShun Arke-XXXXXX"_s);
        QVERIFY(temporary.isValid());
        const auto native = [](const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); };
        const QString front = temporary.filePath(u"中文 空格 John's"_s);
        const QString side = temporary.filePath(u"另一栏"_s);
        const QString behind = temporary.filePath(u"后面的标签"_s);
        for (const QString& folder : {front, side, behind})
            QVERIFY(QDir().mkpath(folder));
        for (const QString& file : {front + u"/报告.txt"_s, front + u"/a b.txt"_s, side + u"/c.txt"_s}) {
            QFile made(file);
            QVERIFY(made.open(QIODevice::WriteOnly));
        }

        struct Fake {
            bool answers = true; // false: an Arke older than the interface
            QStringList shown; // the active pane, the tab's other pane, a tab behind
            QList<QJsonObject> requests;
        } fake {true, {front, side, behind}, {}};
        WNDCLASSW wc {};
        wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
            auto* fake = reinterpret_cast<Fake*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            if (msg != WM_COPYDATA || !fake)
                return ::DefWindowProcW(hwnd, msg, wParam, lParam);
            if (!data || data->dwData != 0x454B5241 || !fake->answers)
                return FALSE;
            const QJsonObject request
                = QJsonDocument::fromJson(QByteArray(static_cast<const char*>(data->lpData), data->cbData)).object();
            fake->requests.append(request);
            const auto pane = [&](int i, bool active) {
                return QJsonObject {{u"active"_s, active},
                    {u"location"_s, QJsonObject {{u"kind"_s, u"folder"_s}, {u"path"_s, QDir::toNativeSeparators(fake->shown[i])}}}};
            };
            QJsonObject reply {{u"v"_s, 1}};
            if (request.value(u"cmd").toString() == u"state") {
                const QJsonObject home {{u"active"_s, true}, {u"location"_s, QJsonObject {{u"kind"_s, u"home"_s}}}};
                const QJsonArray tabs {QJsonObject {{u"active"_s, false}, {u"panes"_s, QJsonArray {pane(2, true)}}},
                    QJsonObject {{u"active"_s, true}, {u"panes"_s, QJsonArray {pane(1, false), pane(0, true)}}},
                    QJsonObject {{u"active"_s, false}, {u"panes"_s, QJsonArray {home}}}};
                reply.insert(u"windows"_s,
                    QJsonArray {QJsonObject {{u"hwnd"_s, u"0x"_s + QString::number(reinterpret_cast<quintptr>(hwnd), 16).toUpper()},
                        {u"active"_s, true}, {u"tabs"_s, tabs}}});
            } else {
                reply.insert(u"ok"_s, true);
            }
            const QByteArray text = QJsonDocument(reply).toJson(QJsonDocument::Compact);
            COPYDATASTRUCT answer {};
            answer.dwData = 0x454B5241;
            answer.cbData = static_cast<DWORD>(text.size()); // no terminating NUL, as Arke sends it
            answer.lpData = const_cast<char*>(text.constData());
            ::SendMessageW(reinterpret_cast<HWND>(wParam), WM_COPYDATA, reinterpret_cast<WPARAM>(hwnd),
                reinterpret_cast<LPARAM>(&answer));
            return TRUE;
        };
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = kClass;
        QVERIFY(::RegisterClassW(&wc));
        auto unregister = qScopeGuard([&] { ::UnregisterClassW(kClass, wc.hInstance); });
        // Shown, as the folders of a window in the notification area are not asked for:
        // off the screen, with no size, never in front.
        const HWND window = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"Arke", WS_POPUP, -32000, -32000,
            0, 0, nullptr, nullptr, wc.hInstance, nullptr);
        QVERIFY(window);
        auto destroy = qScopeGuard([&] { ::DestroyWindow(window); });
        ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&fake));
        ::ShowWindow(window, SW_SHOWNOACTIVATE);

        QVERIFY(ws::filemanager::kindOf(window) == Kind::Arke);
        QVERIFY(ws::filemanager::installed(Kind::Arke)); // running: this program stands for it
        QCOMPARE(ws::filemanager::frontFolder(window), native(front));
        QCOMPARE(fake.requests.constLast().value(u"selection").toBool(true), false); // never its selected items

        // Arke is also in the shell's window list, for a cloud folder a pane
        // of it shows, here the one of the tab behind (GitHub #679: Ctrl+G
        // went there whatever tab was on top). That is no Explorer window:
        // Arke's own answer says what it shows.
        Microsoft::WRL::ComPtr<IShellItem> cloudItem;
        Microsoft::WRL::ComPtr<IShellFolder> cloudFolder;
        Microsoft::WRL::ComPtr<IShellView> cloudView;
        QVERIFY(SUCCEEDED(::SHCreateItemFromParsingName(native(behind).c_str(), nullptr, IID_PPV_ARGS(&cloudItem))));
        QVERIFY(SUCCEEDED(cloudItem->BindToHandler(nullptr, BHID_SFObject, IID_PPV_ARGS(&cloudFolder))));
        QVERIFY(SUCCEEDED(cloudFolder->CreateViewObject(window, IID_PPV_ARGS(&cloudView))));
        const auto announced = Microsoft::WRL::Make<AnnouncedBrowser>(window, cloudView);
        Microsoft::WRL::ComPtr<IShellWindows> shellWindows;
        QVERIFY(SUCCEEDED(::CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&shellWindows))));
        long cookie = 0;
        QVERIFY(SUCCEEDED(shellWindows->Register(static_cast<IDispatch*>(announced.Get()),
            static_cast<long>(reinterpret_cast<INT_PTR>(window)), SWC_BROWSER, &cookie)));
        auto revoke = qScopeGuard([&] { shellWindows->Revoke(cookie); });

        const std::vector<ws::filemanager::Folder> folders = ws::filemanager::openFolders();
        const QString mine = QDir::toNativeSeparators(temporary.path());
        QStringList told; // those of this test, in the order they are gone to
        for (const ws::filemanager::Folder& folder : folders) {
            if (const QString path = QString::fromStdWString(folder.path); path.startsWith(mine, Qt::CaseInsensitive)) {
                QVERIFY2(folder.shownIn == Kind::Arke, qPrintable(path + u" taken for another program's"_s));
                told.append(path);
            }
        }
        QCOMPARE(told.value(0), QDir::toNativeSeparators(front));
        // Nor is it a tab to show a file's place in.
        QVERIFY(!ws::filemanager::revealInExplorerTab(native(behind), {native(behind + u"/无.txt"_s)}));

        QStringList inArke;
        for (const ws::filemanager::Folder& folder : folders) {
            if (folder.shownIn == Kind::Arke)
                inArke.append(QString::fromStdWString(folder.path));
        }
        // The active pane, then the same tab's other pane, then the tab behind; Home is no folder.
        QCOMPARE(inArke, QStringList({QDir::toNativeSeparators(front), QDir::toNativeSeparators(side), QDir::toNativeSeparators(behind)}));

        const auto opened = [&](const QString& folder, bool newTab, const QStringList& select) {
            const QJsonObject& request = fake.requests.constLast();
            return request.value(u"cmd").toString() == u"open" && request.value(u"v").toInt() == 1
                && request.value(u"path").toString() == QDir::toNativeSeparators(folder)
                && request.value(u"new_tab").toBool(!newTab) == newTab
                && request.value(u"select").toVariant().toStringList() == select;
        };
        QVERIFY(ws::filemanager::goToInArkeWindow(window, native(front), native(front + u"/报告.txt"_s)));
        QVERIFY(opened(front, false, {u"报告.txt"_s}));
        QVERIFY(ws::filemanager::goToInFront(Kind::Arke, native(side))); // the folder menu: where its user looks
        QVERIFY(opened(side, false, {}));
        QVERIFY(ws::filemanager::openFolder(Kind::Arke, native(behind)));
        QVERIFY(opened(behind, true, {}));
        // Each folder once with all of its items, in the order the folders come up; a drive is opened.
        fake.requests.clear();
        QVERIFY(ws::filemanager::reveal(Kind::Arke,
            {native(front + u"/报告.txt"_s), native(side + u"/c.txt"_s), native(front + u"/a b.txt"_s), L"C:\\"}));
        QCOMPARE(fake.requests.size(), 3);
        QVERIFY(opened(u"C:\\"_s, true, {}));
        fake.requests.removeLast();
        QVERIFY(opened(side, true, {u"c.txt"_s}));
        fake.requests.removeLast();
        QVERIFY(opened(front, true, {u"报告.txt"_s, u"a b.txt"_s}));

        // An Arke that takes no requests (before 0.11): nothing is told.
        fake.answers = false;
        QVERIFY(ws::filemanager::frontFolder(window).empty());
        // Its menus and other popups are no file manager windows.
        constexpr const wchar_t* kPopup = L"ArkeWindow.Popup";
        wc.lpfnWndProc = ::DefWindowProcW;
        wc.lpszClassName = kPopup;
        QVERIFY(::RegisterClassW(&wc));
        auto unregisterPopup = qScopeGuard([&] { ::UnregisterClassW(kPopup, wc.hInstance); });
        const HWND popup = ::CreateWindowExW(0, kPopup, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
        QVERIFY(popup);
        auto destroyPopup = qScopeGuard([&] { ::DestroyWindow(popup); });
        QVERIFY(!ws::filemanager::kindOf(popup));
    }

    // Opt-in, against the real Arke (0.11 or newer) with a window open:
    // WINSHUN_ARKE_TEST_ROOT is a folder made for it, holding 甲 (with 报告.txt
    // and "a b.txt") and "乙 空格". Arke's tabs are changed and it is closed
    // and started again: never with the user's own Arke at work.
    void arkeLive()
    {
        using ws::filemanager::Kind;
        const QString root = qEnvironmentVariable("WINSHUN_ARKE_TEST_ROOT");
        if (root.isEmpty())
            QSKIP("Set WINSHUN_ARKE_TEST_ROOT to a prepared folder, with a test copy of Arke open");
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        QVERIFY(SUCCEEDED(com));
        auto uninitialize = qScopeGuard([] { ::CoUninitialize(); });
        QTemporaryDir stateDir;
        QVERIFY(stateDir.isValid());
        ws::filemanager::setProgramMemory(stateDir.filePath(u"state.ini"_s));
        const auto forget = qScopeGuard([] { ws::filemanager::setProgramMemory({}); });
        const auto native = [](const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); };
        const QString first = QDir(root).filePath(u"甲"_s);
        const QString second = QDir(root).filePath(u"乙 空格"_s);
        const auto arke = [] {
            for (HWND hwnd = nullptr; (hwnd = ::FindWindowExW(nullptr, hwnd, L"ArkeWindow", nullptr));) {
                if (::IsWindowVisible(hwnd))
                    return hwnd;
            }
            return HWND(nullptr);
        };
        const auto shows = [&](const QString& folder) {
            const HWND window = arke();
            return window && ws::filemanager::frontFolder(window) == native(folder);
        };
        QVERIFY(arke());
        QVERIFY(ws::filemanager::kindOf(arke()) == Kind::Arke);
        const QString exe = QString::fromStdWString(ws::filemanager::program(Kind::Arke));
        QVERIFY(QFileInfo(exe).isFile());
        // What its own command line says is selected in the active pane.
        const auto selected = [&]() -> QStringList {
            QProcess ask;
            ask.start(exe, {u"--api"_s, u"-"_s});
            ask.write(R"({"v":1,"cmd":"state"})");
            ask.closeWriteChannel();
            if (!ask.waitForFinished(5000))
                return {u"<no answer>"_s};
            const QJsonArray windows = QJsonDocument::fromJson(ask.readAllStandardOutput()).object().value(u"windows").toArray();
            for (const QJsonValue& w : windows) {
                if (!w.toObject().value(u"active").toBool())
                    continue;
                for (const QJsonValue& t : w.toObject().value(u"tabs").toArray()) {
                    if (!t.toObject().value(u"active").toBool())
                        continue;
                    for (const QJsonValue& p : t.toObject().value(u"panes").toArray()) {
                        if (p.toObject().value(u"active").toBool())
                            return p.toObject().value(u"selection").toVariant().toStringList();
                    }
                }
            }
            return {};
        };

        QVERIFY(ws::filemanager::goToInFront(Kind::Arke, native(first)));
        QTRY_VERIFY_WITH_TIMEOUT(shows(first), 5000);
        QVERIFY(ws::filemanager::openFolder(Kind::Arke, native(second))); // a new tab: the first one is behind now
        QTRY_VERIFY_WITH_TIMEOUT(shows(second), 5000);
        QStringList inArke;
        for (const ws::filemanager::Folder& folder : ws::filemanager::openFolders()) {
            if (folder.shownIn == Kind::Arke)
                inArke.append(QString::fromStdWString(folder.path));
        }
        QVERIFY2(!inArke.isEmpty() && inArke.first() == QDir::toNativeSeparators(second), qPrintable(inArke.join(u'\n')));
        QVERIFY2(inArke.contains(QDir::toNativeSeparators(first)), qPrintable(inArke.join(u'\n')));

        const QStringList files {QDir::toNativeSeparators(first + u"/报告.txt"_s), QDir::toNativeSeparators(first + u"/a b.txt"_s)};
        QVERIFY(ws::filemanager::reveal(Kind::Arke, {files[0].toStdWString(), files[1].toStdWString()}));
        QTRY_VERIFY_WITH_TIMEOUT(shows(first), 5000);
        QTRY_VERIFY2_WITH_TIMEOUT([&] { QStringList s = selected(); s.sort(); QStringList f = files; f.sort(); return s == f; }(),
            qPrintable(selected().join(u'\n')), 5000);

        // Closed: known still (seen running), started on the folder, the item selected once its window is there.
        QCOMPARE(QProcess::execute(exe, {u"--quit"_s}), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!::FindWindowW(L"ArkeWindow", nullptr), 10000);
        QVERIFY(ws::filemanager::installed(Kind::Arke));
        QVERIFY(ws::filemanager::reveal(Kind::Arke, {files[0].toStdWString()}));
        QTRY_VERIFY_WITH_TIMEOUT(shows(first), 10000);
        QTRY_VERIFY2_WITH_TIMEOUT(selected() == QStringList {files[0]}, qPrintable(selected().join(u'\n')), 5000);
    }

    // A portable Total Commander leaves nothing in the registry: once seen
    // running it is known when closed too, as long as its file is there
    // (a chat report, 2026-11-27).
    void portableTotalCommanderIsRemembered()
    {
        using ws::filemanager::Kind;
        ws::filemanager::setProgramMemory({});
        if (::FindWindowW(L"TTOTAL_CMD", nullptr))
            QSKIP("Total Commander is running on this PC");
        // Installed here (the registry names it): what is seen running is still kept, the rest cannot be told apart.
        const bool inRegistry = ws::filemanager::installed(Kind::TotalCommander);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString state = dir.filePath(u"state.ini"_s);
        ws::filemanager::setProgramMemory(state);
        const auto forget = qScopeGuard([] { ws::filemanager::setProgramMemory({}); });
        QCOMPARE(ws::filemanager::installed(Kind::TotalCommander), inRegistry);
        constexpr const wchar_t* name = L"TTOTAL_CMD";
        WNDCLASSW wc {};
        wc.lpfnWndProc = ::DefWindowProcW;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = name;
        QVERIFY(::RegisterClassW(&wc));
        auto unregister = qScopeGuard([&] { ::UnregisterClassW(name, wc.hInstance); });
        const HWND window = ::CreateWindowExW(
            0, name, L"Total Commander", WS_OVERLAPPED, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
        QVERIFY(window);
        QVERIFY(ws::filemanager::installed(Kind::TotalCommander)); // running: this program stands for it
        ::DestroyWindow(window);
        QVERIFY(!::FindWindowW(name, nullptr));
        QVERIFY(ws::filemanager::installed(Kind::TotalCommander)); // closed: remembered
        const QString kept = QSettings(state, QSettings::IniFormat).value(u"FileManagers/TotalCommander"_s).toString();
        QCOMPARE(QFileInfo(kept), QFileInfo(QCoreApplication::applicationFilePath()));
        // Another run reads it back; a program that is gone is not offered.
        ws::filemanager::setProgramMemory(state);
        QVERIFY(ws::filemanager::installed(Kind::TotalCommander));
        {
            QSettings edit(state, QSettings::IniFormat);
            edit.setValue(u"FileManagers/TotalCommander"_s, dir.filePath(u"gone\\TOTALCMD64.EXE"_s));
        }
        ws::filemanager::setProgramMemory(state);
        QCOMPARE(ws::filemanager::installed(Kind::TotalCommander), inRegistry);
        if (inRegistry)
            QSKIP("Total Commander is installed on this PC: only the keeping of the program seen running was checked");
    }

    void oneCommanderNavigation_data()
    {
        QTest::addColumn<int>("model");
        QTest::newRow("production-STA") << int(COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        QTest::newRow("MTA") << int(COINIT_MULTITHREADED);
    }

    void oneCommanderSessionTabs()
    {
        using ws::onecommander::TabState;
        using ws::onecommander::sessionTabs;
        const auto json = [](const QStringList& paths) {
            QJsonArray tabs;
            for (const QString& path : paths)
                tabs.append(QJsonObject {{u"FullPath"_s, path}, {u"IsFolder"_s, true}});
            return QJsonDocument(tabs).toJson();
        };
        const QString a = u"C:\\工作 目录\\A"_s;
        const QString b = u"C:\\工作 目录\\John's B"_s;
        const QString c = u"\\\\server\\share\\资料"_s;
        const QString d = u"D:\\Other"_s;
        const std::array<QByteArray, 2> panes {json({a, b}), json({c, d})};
        std::array<TabState, 2> state {{{2, 1}, {2, 0}}};
        const auto tabs = sessionTabs(panes, state, b);
        QVERIFY(tabs);
        QCOMPARE(tabs->size(), 4);
        QCOMPARE(tabs->at(0).path, a);
        QCOMPARE(tabs->at(0).state, 0);
        QCOMPARE(tabs->at(1).path, b);
        QCOMPARE(tabs->at(1).state, 1);
        QCOMPARE(tabs->at(2).state, 2);
        QCOMPARE(tabs->at(3).state, 0);
        state[1].visible = false;
        QCOMPARE(sessionTabs(panes, state, b)->size(), 2);
        state[0].count = 1;
        QVERIFY(!sessionTabs(panes, state, b)); // saved data predates a tab closing
        state[0] = {2, 0};
        QVERIFY(!sessionTabs(panes, state, b)); // selection no longer agrees
        state[0] = {2, 1};
        QVERIFY(!sessionTabs({QByteArray("{"), panes[1]}, state, b));
        QVERIFY(!sessionTabs(panes, state, u"C:\\elsewhere"_s));
        QVERIFY(!sessionTabs(panes, std::span<const TabState>(), b));
        QCOMPARE(sessionTabs({panes[0], {}}, state, b)->size(), 2); // untouched second pane
        const QByteArray virtualTabs = R"([{"FullPath":"::{ThisPC}","IsFolder":true},{"FullPath":"C:\\Work","IsFolder":false}])";
        QVERIFY(!sessionTabs({virtualTabs, {}}, state, b));
    }

    // Chains from the focused element up to the main window, as UI
    // Automation gave them on OneCommander 3.108 (2026-11-20).
    void oneCommanderTypingFocus()
    {
        using ws::onecommander::FocusStep;
        using ws::onecommander::TypingFocus;
        using ws::onecommander::typingFocus;
        constexpr long custom = 50025, group = 50026, pane = 50033, edit = 50004, listItem = 50007, list = 50008,
                       window = 50032;
        const FocusStep top {window, L"thisWindow", L"Window"};
        const FocusStep columns {custom, L"columnsSingle", L"ColumnsUserControlSingle"};
        const FocusStep browser {custom, L"BrowserUC", L"LayoutVertical"};
        const FocusStep holder {custom, L"", L"BrowserHolderViewMultipanel"};
        const FocusStep files {list, L"flb", L"ListBox"};
        const FocusStep item {listItem, L"", L"ListBoxItem"};

        const std::vector<FocusStep> onList {files, columns, browser, holder, top};
        QCOMPARE(typingFocus(onList), TypingFocus::FileList);
        const std::vector<FocusStep> onItem {item, files, columns, browser, holder, top};
        QCOMPARE(typingFocus(onItem), TypingFocus::FileList);
        const std::vector<FocusStep> onWindow {top};
        QCOMPARE(typingFocus(onWindow), TypingFocus::Window);

        // The sidebar's drives, the tabs, an edit field, a popup's list: theirs.
        const std::vector<FocusStep> drive {item, {list, L"driveslistbox", L"ListBox"}, {group, L"", L"Expander"},
            {pane, L"sidebarScrollViewer", L"ScrollViewer"}, top};
        QCOMPARE(typingFocus(drive), TypingFocus::Other);
        const std::vector<FocusStep> tab {item, {list, L"tabs", L"ListBox"}, browser, holder, top};
        QCOMPARE(typingFocus(tab), TypingFocus::Other);
        const std::vector<FocusStep> address {{edit, L"PathEditTextBox", L"TextBox"}, {custom, L"", L"PathEdit2"},
            {window, L"", L"Popup"}, top};
        QCOMPARE(typingFocus(address), TypingFocus::Other);
        const std::vector<FocusStep> popupList {item, {list, L"flb", L"ListBox"}, {window, L"", L"Popup"}, top};
        QCOMPARE(typingFocus(popupList), TypingFocus::FileList); // a list named flb is one wherever it is
        const std::vector<FocusStep> deep {{custom, L"", L"TextBlock"}, item, files, columns, top};
        QCOMPARE(typingFocus(deep), TypingFocus::Other); // inside an item: not the list's own keys
        // Not up to the window (the walk stopped): nothing.
        const std::vector<FocusStep> cut {item, files, columns};
        QCOMPARE(typingFocus(cut), TypingFocus::Other);
        QCOMPARE(typingFocus({}), TypingFocus::Other);
    }

    void oneCommanderOpenTabs()
    {
        const QString root = qEnvironmentVariable("WINSHUN_ONECOMMANDER_TABS_ROOT");
        if (root.isEmpty())
            QSKIP("Set WINSHUN_ONECOMMANDER_TABS_ROOT to an isolated prepared tab fixture");
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        QVERIFY(SUCCEEDED(com));
        auto uninitialize = qScopeGuard([] { ::CoUninitialize(); });
        const DWORD clipboard = ::GetClipboardSequenceNumber();
        const HWND foreground = ::GetForegroundWindow();
        QStringList paths;
        for (const auto& folder : ws::filemanager::openFolders()) {
            if (folder.shownIn == ws::filemanager::Kind::OneCommander)
                paths.append(QDir::fromNativeSeparators(QString::fromStdWString(folder.path)));
        }
        const QDir fixtures(root);
        QVERIFY2(paths.contains(fixtures.filePath(u"Hidden-B"_s)), qPrintable(paths.join(u'\n')));
        QVERIFY2(paths.contains(fixtures.filePath(u"Current-A"_s)), qPrintable(paths.join(u'\n')));
        QVERIFY(!paths.contains(fixtures.filePath(u"Other-Pane-C"_s))); // closed, but still in RecentFolders
        QCOMPARE(paths.count(fixtures.filePath(u"Hidden-B"_s)), 1);
        QCOMPARE(::GetClipboardSequenceNumber(), clipboard);
        QCOMPARE(::GetForegroundWindow(), foreground);
    }

    // Opt-in: the HWND must belong to an isolated OneCommander copy. Uses
    // the same live active-pane query as Ctrl+G and the dialog suggestions.
    void oneCommanderNavigation()
    {
        bool valid = false;
        const qulonglong handle = qEnvironmentVariable("WINSHUN_ONECOMMANDER_TEST_WINDOW").toULongLong(&valid);
        if (!valid || !handle)
            QSKIP("Set WINSHUN_ONECOMMANDER_TEST_WINDOW to an isolated OneCommander main window");
        const HWND window = reinterpret_cast<HWND>(static_cast<quintptr>(handle));
        QVERIFY(ws::filemanager::kindOf(window) == ws::filemanager::Kind::OneCommander);
        QFETCH(int, model);
        const HRESULT com = ::CoInitializeEx(nullptr, static_cast<DWORD>(model));
        QVERIFY(SUCCEEDED(com));
        auto uninitialize = qScopeGuard([] { ::CoUninitialize(); });
        const std::wstring original = ws::filemanager::frontFolder(window);
        QVERIFY(!original.empty());
        QTemporaryDir temporary(QDir::tempPath() + u"/WinShun OneCommander-XXXXXX"_s);
        QVERIFY(temporary.isValid());
        const QString child = temporary.filePath(u"中文 空格 John's 文件夹"_s);
        QVERIFY(QDir().mkpath(child));
        const auto native = [](const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); };
        const auto shows = [&](const std::wstring& path) {
            return QDir::fromNativeSeparators(QString::fromStdWString(ws::filemanager::frontFolder(window)))
                == QDir::fromNativeSeparators(QString::fromStdWString(path));
        };
        auto restore
            = qScopeGuard([&] { ws::filemanager::goToInFront(ws::filemanager::Kind::OneCommander, original); });
        QVERIFY(ws::filemanager::installed(ws::filemanager::Kind::OneCommander));
        QVERIFY(ws::filemanager::goToInFront(ws::filemanager::Kind::OneCommander, native(child)));
        QTRY_VERIFY_WITH_TIMEOUT(shows(native(child)), 5000);
        const DWORD clipboard = ::GetClipboardSequenceNumber();
        const auto folders = ws::filemanager::openFolders();
        QCOMPARE(::GetClipboardSequenceNumber(), clipboard);
        const auto found = std::ranges::find_if(folders, [&](const ws::filemanager::Folder& folder) {
            return folder.shownIn == ws::filemanager::Kind::OneCommander && folder.path == native(child);
        });
        QVERIFY(found != folders.end());
        QCOMPARE(folders.front().path, native(child));
        QCOMPARE(std::ranges::count_if(
                     folders, [&](const ws::filemanager::Folder& folder) { return folder.path == found->path; }),
            1);

        QFile file(temporary.filePath(u"选中 中文.txt"_s));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::OneCommander, {native(file.fileName())}));
        QTRY_VERIFY_WITH_TIMEOUT(shows(native(temporary.path())), 5000);
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::OneCommander, {native(child)}));
        QTRY_VERIFY_WITH_TIMEOUT(shows(native(temporary.path())), 5000);
        QFile nested(child + u"/另一个.txt"_s);
        QVERIFY(nested.open(QIODevice::WriteOnly));
        nested.close();
        QVERIFY(ws::filemanager::reveal(
            ws::filemanager::Kind::OneCommander, {native(file.fileName()), native(nested.fileName())}));
        QTRY_VERIFY_WITH_TIMEOUT(shows(native(child)), 5000);
        QVERIFY(ws::filemanager::openFolder(ws::filemanager::Kind::OneCommander, native(child)));
        QTRY_VERIFY_WITH_TIMEOUT(shows(native(child)), 5000);
        QVERIFY(ws::filemanager::goToInFront(ws::filemanager::Kind::OneCommander, L"C:\\"));
        QTRY_VERIFY_WITH_TIMEOUT(shows(L"C:\\"), 5000);
        QVERIFY(ws::filemanager::goToInFront(ws::filemanager::Kind::OneCommander, original));
        QTRY_VERIFY_WITH_TIMEOUT(shows(original), 5000);
        restore.dismiss();
    }

    // Opt-in live check only: the operator must focus an Opus file display
    // already showing this isolated fixture folder. Never moves a user folder
    // or changes Opus's preferences; restores the original location on exit.
    void opusTypingNavigation()
    {
        const QString source = qEnvironmentVariable("WINSHUN_OPUS_TEST_FOLDER");
        if (source.isEmpty())
            QSKIP("Set WINSHUN_OPUS_TEST_FOLDER to an isolated folder and focus its Opus file display");
        const HWND root = ::GetForegroundWindow();
        GUITHREADINFO focus {sizeof focus};
        QVERIFY(::GetGUIThreadInfo(::GetWindowThreadProcessId(root, nullptr), &focus));
        const HWND view = focus.hwndFocus;
        QVERIFY(ws::folderview::isOpusFileDisplay(root, view));
        const QString original = QString::fromStdWString(ws::filemanager::opusFolder(view));
        QCOMPARE(QDir::fromNativeSeparators(original), QDir::fromNativeSeparators(source));
        QTemporaryDir temporary(QDir(source).filePath(u"WinShun-opus-test-XXXXXX"_s));
        QVERIFY(temporary.isValid());
        const QString child = temporary.filePath(u"child"_s);
        QVERIFY(QDir().mkpath(child));
        QFile fixture(temporary.filePath(u"probe.txt"_s));
        QVERIFY(fixture.open(QIODevice::WriteOnly));
        fixture.write("Opus navigation fixture");
        fixture.close();
        const auto go = [&](const QString& folder, const QString& select = {}) {
            return ws::filemanager::goToInOpusView(root, view, QDir::toNativeSeparators(folder).toStdWString(),
                QDir::toNativeSeparators(select).toStdWString());
        };
        auto restore = qScopeGuard([&] { go(original); });
        QVERIFY(go(child));
        QCOMPARE(QDir::fromNativeSeparators(QString::fromStdWString(ws::filemanager::opusFolder(view))), child);
        QVERIFY(go(temporary.path(), fixture.fileName()));
        QCOMPARE(
            QDir::fromNativeSeparators(QString::fromStdWString(ws::filemanager::opusFolder(view))), temporary.path());
        // This PC has no folder on disk: the tab is known, its folder empty
        // (the whole PC is searched from there, GitHub #82). The wait for a
        // folder to show cannot come true, so the call says false.
        QVERIFY(!ws::filemanager::goToInOpusView(root, view, L"/mycomputer"));
        QCOMPARE(ws::filemanager::opusPlace(view), std::optional<std::wstring>(std::wstring()));
        QVERIFY(ws::filemanager::opusFolder(view).empty());
        QVERIFY(!ws::filemanager::opusPlace(root)); // the lister itself is no file display
        QVERIFY(go(original));
        restore.dismiss();
    }

    // Only a shell that cannot start what opens folders is passed by (GitHub
    // #689): a failure after the window was made must not open it again.
    void openingAgainOnlyWhenNothingCouldStart()
    {
        for (const HRESULT nothingOpened : {REGDB_E_CLASSNOTREG, CO_E_SERVER_EXEC_FAILURE, CO_E_APPNOTFOUND, E_ACCESSDENIED,
                 HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION)})
            QVERIFY2(ws::shell::cannotStartOpener(nothingOpened), qPrintable(QString::number(nothingOpened, 16)));
        // What a window taken over by another program comes back as, and a success.
        for (const HRESULT opened : {E_FAIL, E_ABORT, S_OK, S_FALSE, HRESULT_FROM_WIN32(ERROR_TIMEOUT)})
            QVERIFY2(!ws::shell::cannotStartOpener(opened), qPrintable(QString::number(opened, 16)));
    }

    // Opt-in live check (GitHub #689): the folder opens once and the file is
    // selected in it, also where a tab bar such as QTTabBar takes the window
    // the shell opens into a tab of a window already there; stood in for here
    // by closing each new window of the folder at once and taking the window
    // there instead.
    void revealOpensTheFolderOnce_data()
    {
        QTest::addColumn<bool>("takeOver");
        QTest::newRow("the shell's window left alone") << false;
        QTest::newRow("taken into a tab bar") << true;
    }

    void revealOpensTheFolderOnce()
    {
        QFETCH(bool, takeOver);
        if (qEnvironmentVariableIntValue("WINSHUN_EXPLORER_TABS_TEST") != 1)
            QSKIP("Set WINSHUN_EXPLORER_TABS_TEST=1: opens a File Explorer window for a moment");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString host = temporary.filePath(u"ws689host"_s);
        const QString target = temporary.filePath(u"ws689target"_s);
        const QString file = target + u"/报告.txt"_s;
        QVERIFY(QDir().mkpath(host) && QDir().mkpath(target));
        QVERIFY(QFile(file).open(QIODevice::WriteOnly));
        const bool com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const auto uninit = qScopeGuard([com] {
            if (com)
                ::CoUninitialize();
        });
        QVERIFY(QProcess::startDetached(u"explorer.exe"_s, {QDir::toNativeSeparators(host)}));
        HWND tab = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tab = explorerTabShowing(host)) != nullptr, 10000);
        const auto close = qScopeGuard([tab] { closeExplorerTab(tab); });
        const HWND frame = ::GetAncestor(tab, GA_ROOT);

        std::atomic<int> opened {0}; // new windows of the folder
        std::jthread tabBar([&](std::stop_token stop) {
            const bool own = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
            std::vector<HWND> seen;
            while (!stop.stop_requested()) {
                for (HWND w = ::FindWindowExW(nullptr, nullptr, L"CabinetWClass", nullptr); w;
                    w = ::FindWindowExW(nullptr, w, L"CabinetWClass", nullptr)) {
                    wchar_t title[MAX_PATH] {};
                    ::GetWindowTextW(w, title, MAX_PATH);
                    if (w == frame || std::ranges::find(seen, w) != seen.end() || !::wcsstr(title, L"ws689target"))
                        continue;
                    seen.push_back(w);
                    ++opened;
                    if (takeOver) {
                        ::PostMessageW(w, WM_CLOSE, 0, 0);
                        ws::filemanager::goTo(tab, QDir::toNativeSeparators(target).toStdWString());
                    }
                }
                ::Sleep(5);
            }
            if (own)
                ::CoUninitialize();
        });

        ws::shell::reveal(QDir::toNativeSeparators(file));
        QTRY_VERIFY_WITH_TIMEOUT(opened.load() == 1, 10000);
        HWND shown = tab;
        if (!takeOver)
            QTRY_VERIFY_WITH_TIMEOUT((shown = explorerTabShowing(target)) != nullptr, 10000);
        const auto closeOpened = qScopeGuard([shown, tab] {
            if (shown != tab)
                closeExplorerTab(shown);
        });
        verifySelectedInSight(shown, file);
        if (QTest::currentTestFailed())
            return;
        QTest::qWait(3000);
        QCOMPARE(opened.load(), 1); // nothing opened it again
    }

    // Opt-in live check (it opens a real Explorer window, on folders of its
    // own, and closes the tabs it made): a folder shown in a tab behind
    // another one is where "open file location" selects, with that tab brought
    // on top (GitHub #437; Windows' own way leaves the other tab showing, or
    // opens one more window).
    void revealInBackgroundExplorerTab()
    {
        if (qEnvironmentVariableIntValue("WINSHUN_EXPLORER_TABS_TEST") != 1)
            QSKIP("Set WINSHUN_EXPLORER_TABS_TEST=1: opens a File Explorer window for a moment");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString parent = temporary.filePath(u"ws437 上级"_s);
        const QString other = temporary.filePath(u"ws437 别处"_s);
        const QString target = parent + u"/要找的文件夹"_s;
        const QString second = parent + u"/第二项.txt"_s;
        QVERIFY(QDir().mkpath(target) && QDir().mkpath(other));
        QVERIFY(QFile(second).open(QIODevice::WriteOnly));
        const auto native = [](const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); };
        const bool com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const auto uninit = qScopeGuard([com] {
            if (com)
                ::CoUninitialize();
        });
        const auto activeTab = [](HWND frame) { return ::FindWindowExW(frame, nullptr, L"ShellTabWindowClass", nullptr); };
        const auto shows = [&](HWND tab, const QString& folder) {
            return QDir::fromNativeSeparators(QString::fromStdWString(ws::filemanager::explorerFolder(tab)))
                .compare(folder, Qt::CaseInsensitive) == 0;
        };
        // The tab that shows `folder`, in whichever window (the Explorer tabs plugin may merge ours into another).
        const auto tabShowing = [&](const QString& folder) -> HWND {
            for (HWND frame = ::FindWindowExW(nullptr, nullptr, L"CabinetWClass", nullptr); frame;
                frame = ::FindWindowExW(nullptr, frame, L"CabinetWClass", nullptr)) {
                for (HWND tab = activeTab(frame); tab; tab = ::FindWindowExW(frame, tab, L"ShellTabWindowClass", nullptr)) {
                    if (shows(tab, folder))
                        return tab;
                }
            }
            return nullptr;
        };
        std::vector<HWND> made;
        const auto close = qScopeGuard([&] {
            for (const HWND tab : made) {
                DWORD_PTR result = 0;
                if (::IsWindow(tab)) // Explorer's own "close tab" (Ctrl+W)
                    ::SendMessageTimeoutW(tab, WM_COMMAND, 0xA021, 1, SMTO_ABORTIFHUNG, 2000, &result);
            }
        });
        QVERIFY(QProcess::startDetached(u"explorer.exe"_s, {QDir::toNativeSeparators(parent)}));
        HWND behind = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((behind = tabShowing(parent)) != nullptr, 10000);
        made.push_back(behind);
        const HWND frame = ::GetAncestor(behind, GA_ROOT);
        QTRY_COMPARE_WITH_TIMEOUT(activeTab(frame), behind, 5000);
        DWORD_PTR result = 0;
        ::SendMessageTimeoutW(behind, WM_COMMAND, 0xA21B, 0, SMTO_ABORTIFHUNG, 2000, &result); // Explorer's "new tab" (Ctrl+T)
        HWND front = nullptr;
        if (!QTest::qWaitFor([&] { return (front = activeTab(frame)) != behind; }, 5000))
            QSKIP("This Windows has no tabs in File Explorer");
        made.push_back(front);
        QTRY_VERIFY_WITH_TIMEOUT(ws::filemanager::goTo(front, native(other)), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(shows(front, other), 5000);
        QCOMPARE(activeTab(frame), front);

        QVERIFY(ws::filemanager::revealInExplorerTab(native(parent), {native(target), native(second)}));
        QTRY_COMPARE_WITH_TIMEOUT(activeTab(frame), behind, 2000);
        QCOMPARE(::GetAncestor(tabShowing(parent), GA_ROOT), frame); // no further window for it
        // Both are selected there.
        Microsoft::WRL::ComPtr<IShellWindows> windows;
        QVERIFY(SUCCEEDED(::CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))));
        long count = 0;
        QVERIFY(SUCCEEDED(windows->get_Count(&count)));
        int selected = -1;
        for (long i = 0; i < count; ++i) {
            VARIANT index {};
            index.vt = VT_I4;
            index.lVal = i;
            Microsoft::WRL::ComPtr<IDispatch> item;
            Microsoft::WRL::ComPtr<IServiceProvider> services;
            Microsoft::WRL::ComPtr<IShellBrowser> browser;
            Microsoft::WRL::ComPtr<IShellView> view;
            Microsoft::WRL::ComPtr<IFolderView> folderView;
            HWND tab = nullptr;
            if (windows->Item(index, &item) == S_OK && item && SUCCEEDED(item.As(&services))
                && SUCCEEDED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser)))
                && SUCCEEDED(browser->GetWindow(&tab)) && tab == behind && SUCCEEDED(browser->QueryActiveShellView(&view))
                && SUCCEEDED(view.As(&folderView)))
                folderView->ItemCount(SVGIO_SELECTION, &selected);
        }
        QCOMPARE(selected, 2);
        // Nothing shows the other folder's parent: Windows' own way is left to it.
        QVERIFY(!ws::filemanager::revealInExplorerTab(native(temporary.path()), {native(parent)}));
    }

    // Opt-in live checks, as the one above, of where "open file location"
    // selects in a tab already open: the item comes into sight, far down a
    // long folder too, not left for the user to scroll to.
    // Typed in a folder's window, Ctrl+Enter on a file elsewhere (在原窗口定位,
    // GitHub #182) takes that tab to the file's folder and selects it there.
    void locateInTypingExplorerTab()
    {
        if (qEnvironmentVariableIntValue("WINSHUN_EXPLORER_TABS_TEST") != 1)
            QSKIP("Set WINSHUN_EXPLORER_TABS_TEST=1: opens a File Explorer window for a moment");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString start = temporary.filePath(u"起点"_s);
        QVERIFY(QDir().mkpath(start));
        const QStringList files = longFolder(temporary.filePath(u"定位测试"_s));
        QVERIFY(!files.isEmpty());
        const bool com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const auto uninit = qScopeGuard([com] {
            if (com)
                ::CoUninitialize();
        });
        QVERIFY(QProcess::startDetached(u"explorer.exe"_s, {QDir::toNativeSeparators(start)}));
        HWND tab = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tab = explorerTabShowing(start)) != nullptr, 10000);
        const auto close = qScopeGuard([tab] { closeExplorerTab(tab); });

        const QString last = QDir::toNativeSeparators(files.last());
        QVERIFY(ws::filemanager::goToKeepingFocus(
            tab, QDir::toNativeSeparators(QFileInfo(last).absolutePath()).toStdWString(), last.toStdWString()));
        verifySelectedInSight(tab, last);
    }

    // The folder shown in a minimized window: selected while the window is
    // down, the item must still be in sight once it is back.
    void revealInMinimizedExplorerWindow()
    {
        if (qEnvironmentVariableIntValue("WINSHUN_EXPLORER_TABS_TEST") != 1)
            QSKIP("Set WINSHUN_EXPLORER_TABS_TEST=1: opens a File Explorer window for a moment");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString folder = temporary.filePath(u"定位测试"_s);
        const QStringList files = longFolder(folder);
        QVERIFY(!files.isEmpty());
        const auto native = [](const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); };
        const bool com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const auto uninit = qScopeGuard([com] {
            if (com)
                ::CoUninitialize();
        });
        QVERIFY(QProcess::startDetached(u"explorer.exe"_s, {QDir::toNativeSeparators(folder)}));
        HWND tab = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tab = explorerTabShowing(folder)) != nullptr, 10000);
        const HWND frame = ::GetAncestor(tab, GA_ROOT);
        const auto close = qScopeGuard([tab, frame] {
            if (::IsIconic(frame))
                ::ShowWindowAsync(frame, SW_RESTORE);
            closeExplorerTab(tab);
        });
        // Only a window of the test's own is minimized (the Explorer tabs
        // plugin may have put the folder into one of the user's).
        if (::FindWindowExW(frame, tab, L"ShellTabWindowClass", nullptr)
            || ::FindWindowExW(frame, nullptr, L"ShellTabWindowClass", nullptr) != tab)
            QSKIP("The folder opened as a tab of a window with other tabs");
        // The first file selected: the list at its top.
        QTRY_VERIFY_WITH_TIMEOUT(ws::filemanager::revealInExplorerTab(native(folder), {native(files.first())}), 5000);
        verifySelectedInSight(tab, files.first());

        ::ShowWindow(frame, SW_MINIMIZE);
        QTRY_VERIFY_WITH_TIMEOUT(::IsIconic(frame), 3000);
        QVERIFY(ws::filemanager::revealInExplorerTab(native(folder), {native(files.last())}));
        QTRY_VERIFY_WITH_TIMEOUT(!::IsIconic(frame), 3000);
        verifySelectedInSight(tab, files.last());
    }

    // Opt-in live check (WINSHUN_PERUSER_FOLDER_TEST=1, run elevated; GitHub
    // #568). For its duration the user's own Folder class gets an "open" verb
    // whose COM class is registered under HKCU alone, as Arke's "open folders
    // with Arke" writes it: an elevated process cannot start it, and
    // SHOpenFolderAndSelectItems then failed behind a message box named after
    // the program ("没有注册类"). "Open file location" shows the file in File
    // Explorer all the same, and no box. Not run where Folder has such a verb
    // of the user's already. Ended before its cleanup, it leaves
    // HKCU\Software\Classes\Folder\shell\open behind: delete that key.
    void revealPastFolderHandlerOfTheUserAlone()
    {
        if (qEnvironmentVariableIntValue("WINSHUN_PERUSER_FOLDER_TEST") != 1)
            QSKIP("Set WINSHUN_PERUSER_FOLDER_TEST=1 and run elevated: changes how folders open for some seconds");
        if (!ws::integrity::processElevated())
            QSKIP("Only an elevated process is kept from the user's own COM classes: run this test elevated.");
        const QString classes = u"HKEY_CURRENT_USER\\Software\\Classes"_s;
        if (QSettings(classes + u"\\Folder\\shell"_s, QSettings::NativeFormat).childGroups().contains(u"open"_s, Qt::CaseInsensitive))
            QSKIP("Folder has an open verb of the user's own here: left alone");
        const QString handler = QUuid::createUuid().toString(QUuid::WithBraces).toUpper();
        const auto unregister = qScopeGuard([&] {
            QSettings registry(classes, QSettings::NativeFormat);
            registry.remove(u"Folder/shell/open"_s);
            registry.remove(u"CLSID/"_s + handler);
        });
        {
            QSettings registry(classes, QSettings::NativeFormat);
            registry.setValue(u"CLSID/"_s + handler + u"/InprocServer32/."_s, u"C:\\ws568-missing\\handler.dll"_s);
            registry.setValue(u"Folder/shell/open/command/DelegateExecute"_s, handler);
        }
        QVERIFY(ws::shell::perUserVerbHandler(L"Folder"));

        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString folder = temporary.filePath(u"定位测试"_s);
        const QStringList files = longFolder(folder);
        QVERIFY(!files.isEmpty());
        const bool com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const auto uninit = qScopeGuard([com] {
            if (com)
                ::CoUninitialize();
        });
        // A message box of this process, shown or not: closed, and told.
        const auto ownBox = [] {
            struct Found {
                DWORD process;
                HWND box;
            } found {::GetCurrentProcessId(), nullptr};
            ::EnumWindows(
                [](HWND window, LPARAM param) -> BOOL {
                    auto* found = reinterpret_cast<Found*>(param);
                    DWORD process = 0;
                    wchar_t name[32] {};
                    ::GetWindowThreadProcessId(window, &process);
                    ::GetClassNameW(window, name, 32);
                    if (process != found->process || ::wcscmp(name, L"#32770") != 0)
                        return TRUE;
                    found->box = window;
                    return FALSE;
                },
                reinterpret_cast<LPARAM>(&found));
            if (found.box)
                ::PostMessageW(found.box, WM_CLOSE, 0, 0);
            return found.box != nullptr;
        };
        ws::shell::revealInExplorer(files.last());
        HWND tab = nullptr;
        bool box = false;
        QTRY_VERIFY_WITH_TIMEOUT((box = ownBox()) || (tab = explorerTabShowing(folder)) != nullptr, 15000);
        const auto close = qScopeGuard([&tab] {
            if (tab)
                closeExplorerTab(tab);
        });
        QVERIFY2(!box, "the shell's own message box came up");
        verifySelectedInSight(tab, files.last());
        QVERIFY2(!ownBox(), "the shell's own message box came up afterwards");
    }

    // Opt-in live check (WINSHUN_XYPLORER_TEST: the path of an XYplorer.exe,
    // 23.00 or later, that the test may start and close: a portable copy of
    // its own). "Open file location" in XYplorer brings the file into sight,
    // in the middle of the list, far down a long folder too: XYplorer's
    // selectitems and /select= selected it out of sight, and the user had to
    // scroll to it. In a new tab, in the tab that shows the folder already,
    // with two files, with XYplorer not shown (started with /select=), and
    // with none running.
    void revealInXYplorerInSight()
    {
        const QString exe = qEnvironmentVariable("WINSHUN_XYPLORER_TEST");
        if (exe.isEmpty())
            QSKIP("Set WINSHUN_XYPLORER_TEST to an XYplorer.exe the test may start and close");
        QVERIFY2(QFileInfo(exe).isFile(), qUtf8Printable(exe));
        if (!xyplorerMains().empty())
            QSKIP("An XYplorer runs already: the test reveals only in one of its own");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString start = temporary.filePath(u"起点"_s);
        QVERIFY(QDir().mkpath(start));
        const QStringList files = longFolder(temporary.filePath(u"定位测试"_s));
        QVERIFY(!files.isEmpty());
        const QString folder = QDir::toNativeSeparators(QFileInfo(files.first()).absolutePath());
        const auto native = [](const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); };
        const auto row = [&](const QString& file) { return static_cast<int>(files.indexOf(file)) + 1; };

        // The program that runs is remembered, as Win顺 does (here in a file
        // of the test's own): closed, it is started from there.
        ws::filemanager::setProgramMemory(temporary.filePath(u"state.ini"_s));
        const auto forget = qScopeGuard([] { ws::filemanager::setProgramMemory({}); });

        QVERIFY(QProcess::startDetached(exe, {QDir::toNativeSeparators(start)}));
        // Closed as the user would; it may take a while saving its settings,
        // and what is left of the test's own copy then is ended. The tabs on
        // the test's folders are closed first (right to left): they go with
        // them, and are not to come back each time the copy starts.
        const QString closeTabs = u"::$d = %1; $i = tab('get', 'c'); while ($i > 0) {"
                                  u" if (strpos(recase(tab('get', 'path', $i)), $d) == 0) { tab('close', 0, $i); } $i--; }"_s.arg(
            ws::pathtext::xyplorerQuoted(QDir::toNativeSeparators(temporary.path()).toLower()));
        const auto closeAll = [&exe, &closeTabs] {
            std::vector<ws::win32::UniqueHandle> processes;
            for (const HWND window : xyplorerMains(exe)) {
                askXYplorer(window, closeTabs);
                DWORD pid = 0;
                ::GetWindowThreadProcessId(window, &pid);
                processes.emplace_back(::OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid));
                ::PostMessageW(window, WM_CLOSE, 0, 0);
            }
            for (const ws::win32::UniqueHandle& process : processes) {
                if (process.valid() && ::WaitForSingleObject(process.get(), 30000) == WAIT_TIMEOUT)
                    ::TerminateProcess(process.get(), 1);
            }
        };
        const auto close = qScopeGuard(closeAll);
        HWND window = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((window = shownXYplorer(exe)) != nullptr, 15000);
        // Ready for scripts (it answers), in the details view.
        QTRY_COMPARE_WITH_TIMEOUT(xyplorerList(window).folder, QDir::toNativeSeparators(start), 10000);
        askXYplorer(window, u"::view(0);"_s);

        // A new tab: the folder is not shown yet. The file comes to the middle.
        const QString deep = files[349];
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::XYplorer, {native(deep)}));
        QTRY_COMPARE_WITH_TIMEOUT(xyplorerList(window).folder, folder, 5000);
        XYplorerList list = xyplorerList(window);
        QCOMPARE(list.selected, QStringList {QFileInfo(deep).fileName()});
        QCOMPARE(list.focused, row(deep));
        QVERIFY2(list.inSight(row(deep)) && list.focused - list.top >= list.rows / 2 - 1,
            qPrintable(u"top %1, %2 rows"_s.arg(list.top).arg(list.rows)));

        // The tab that shows it already, its list at the top.
        askXYplorer(window, u"::selectitems '%1', , 1; topindex(1);"_s.arg(QFileInfo(files.first()).fileName()));
        QTRY_COMPARE_WITH_TIMEOUT(xyplorerList(window).top, 1, 3000);
        const QString middle = files[199];
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::XYplorer, {native(middle)}));
        QTRY_COMPARE_WITH_TIMEOUT(xyplorerList(window).focused, row(middle), 5000);
        list = xyplorerList(window);
        QVERIFY2(list.inSight(row(middle)), qPrintable(u"top %1, %2 rows"_s.arg(list.top).arg(list.rows)));
        // In sight already: the list stays where it is.
        const int top = list.top;
        const QString nearby = files[201];
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::XYplorer, {native(nearby)}));
        QTRY_COMPARE_WITH_TIMEOUT(xyplorerList(window).focused, row(nearby), 5000);
        QCOMPARE(xyplorerList(window).top, top);

        // Two files: both stay selected, the first in sight (another view,
        // where XYplorer's own keys scroll to it).
        askXYplorer(window, u"::view(4); selectitems '%1', , 1; topindex(1);"_s.arg(QFileInfo(files.first()).fileName()));
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::XYplorer, {native(files[299]), native(files[301])}));
        QTRY_COMPARE_WITH_TIMEOUT(xyplorerList(window).selected.size(), 2, 5000);
        QCOMPARE(xyplorerList(window).focused, row(files[299]));
        askXYplorer(window, u"::view(0);"_s);

        // None shown: Win顺 starts the program with /select= and a script of
        // its own. XYplorer hands them to the one running (or a second one
        // starts, as it may be set to): where the file is selected, it is in
        // sight.
        askXYplorer(window, u"::selectitems '%1', , 1; topindex(1);"_s.arg(QFileInfo(files.first()).fileName()));
        ::ShowWindow(window, SW_HIDE);
        QTRY_VERIFY_WITH_TIMEOUT(!shownXYplorer(exe), 3000);
        const QString last = files.last();
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::XYplorer, {native(last)}));
        const auto revealed = [&]() -> std::optional<XYplorerList> {
            for (const HWND main : xyplorerMains(exe)) {
                if (XYplorerList shown = xyplorerList(main); shown.focused == row(last))
                    return shown;
            }
            return std::nullopt;
        };
        QTRY_VERIFY_WITH_TIMEOUT(revealed().has_value(), 15000);
        list = *revealed();
        QVERIFY2(list.inSight(row(last)), qPrintable(u"top %1, %2 rows"_s.arg(list.top).arg(list.rows)));
        ::ShowWindow(window, SW_SHOW);

        // None runs: Win顺 starts it, the script on its command line between
        // | (/script=|…|), which takes none of its own. Only the test's copy:
        // one installed on this computer is started before it, and is not
        // the test's to start.
        closeAll();
        QVERIFY(xyplorerMains(exe).empty());
        const QString started = QString::fromStdWString(ws::filemanager::program(ws::filemanager::Kind::XYplorer));
        if (QFileInfo(started).canonicalFilePath().compare(QFileInfo(exe).canonicalFilePath(), Qt::CaseInsensitive) != 0)
            QSKIP(qUtf8Printable(u"With none running, Win顺 would start %1, not the test's copy"_s.arg(QDir::toNativeSeparators(started))));
        const QString cold = files[249];
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::XYplorer, {native(cold)}));
        QTRY_VERIFY_WITH_TIMEOUT((window = shownXYplorer(exe)) != nullptr, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(xyplorerList(window).focused, row(cold), 10000);
        list = xyplorerList(window);
        QCOMPARE(list.selected, QStringList {QFileInfo(cold).fileName()});
        QVERIFY2(list.inSight(row(cold)), qPrintable(u"top %1, %2 rows"_s.arg(list.top).arg(list.rows)));
    }

    // Opt-in live check (WINSHUN_TOTALCMD_TEST: the path of a Total
    // Commander the test may start and close, with a settings file of the
    // test's own). "Open file location" puts the cursor on the file, in sight,
    // in a new tab; where the panel with the focus shows that folder already,
    // in that tab: it opened one more tab of the same folder each time.
    void revealInTotalCommanderReusesTab()
    {
        const QString exe = qEnvironmentVariable("WINSHUN_TOTALCMD_TEST");
        if (exe.isEmpty())
            QSKIP("Set WINSHUN_TOTALCMD_TEST to a TOTALCMD64.EXE the test may start and close");
        QVERIFY2(QFileInfo(exe).isFile(), qUtf8Printable(exe));
        if (::FindWindowW(L"TTOTAL_CMD", nullptr))
            QSKIP("A Total Commander runs already: the test reveals only in one of its own");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString start = QDir::toNativeSeparators(temporary.filePath(u"起点"_s));
        QVERIFY(QDir().mkpath(start));
        const QStringList files = longFolder(temporary.filePath(u"定位测试"_s));
        QVERIFY(!files.isEmpty());
        const auto native = [](const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); };
        const auto row = [&](const QString& file) { return static_cast<int>(files.indexOf(file)) + 1; }; // ".." first
        qint64 pid = 0;
        const auto close = qScopeGuard([&pid] { closeTotalCommander(pid); });
        HWND window = nullptr;
        startTotalCommander(exe, QDir(temporary.path()), start, &pid, &window);
        if (QTest::currentTestFailed())
            return;

        // A new tab: the cursor on the file, in sight.
        const int tabs = totalCommanderTabs(window);
        const QString deep = files[349];
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::TotalCommander, {native(deep)}));
        QTRY_COMPARE_WITH_TIMEOUT(totalCommanderList(window).cursor, row(deep), 5000);
        TotalCommanderList list = totalCommanderList(window);
        QVERIFY2(list.inSight(row(deep)), qPrintable(u"top %1, %2 rows"_s.arg(list.top).arg(list.rows)));
        const int opened = totalCommanderTabs(window);
        QVERIFY2(opened > tabs, qPrintable(u"%1 tabs, then %2"_s.arg(tabs).arg(opened)));

        // The same folder again, its list at the top: that tab, no second one.
        const QString second = files[1];
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::TotalCommander, {native(second)}));
        QTRY_COMPARE_WITH_TIMEOUT(totalCommanderList(window).cursor, row(second), 5000);
        const QString middle = files[299];
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::TotalCommander, {native(middle)}));
        QTRY_COMPARE_WITH_TIMEOUT(totalCommanderList(window).cursor, row(middle), 5000);
        list = totalCommanderList(window);
        QVERIFY2(list.inSight(row(middle)), qPrintable(u"top %1, %2 rows"_s.arg(list.top).arg(list.rows)));
        QCOMPARE(totalCommanderTabs(window), opened);
    }

    // Opt-in live check (WINSHUN_TOTALCMD_TEST as above). Ctrl+Enter on a
    // FOLDER result: the folder above in the panel with the cursor on it (/P),
    // not the folder itself entered.
    void revealFolderInTotalCommanderShowsItsParent()
    {
        const QString exe = qEnvironmentVariable("WINSHUN_TOTALCMD_TEST");
        if (exe.isEmpty())
            QSKIP("Set WINSHUN_TOTALCMD_TEST to a TOTALCMD64.EXE the test may start and close");
        QVERIFY2(QFileInfo(exe).isFile(), qUtf8Printable(exe));
        if (::FindWindowW(L"TTOTAL_CMD", nullptr))
            QSKIP("A Total Commander runs already: the test reveals only in one of its own");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString start = QDir::toNativeSeparators(temporary.filePath(u"起点"_s));
        const QString parent = QDir::toNativeSeparators(temporary.filePath(u"上一级"_s));
        const QString child = QDir::toNativeSeparators(parent + u"/目标 文件夹"_s);
        QVERIFY(QDir().mkpath(start) && QDir().mkpath(child));
        for (int i = 0; i < 5; ++i) {
            QFile file(QDir(parent).filePath(u"文件%1.txt"_s.arg(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        qint64 pid = 0;
        const auto close = qScopeGuard([&pid] { closeTotalCommander(pid); });
        HWND window = nullptr;
        startTotalCommander(exe, QDir(temporary.path()), start, &pid, &window);
        if (QTest::currentTestFailed())
            return;
        const auto shows = [&](const QString& folder) {
            return QDir::fromNativeSeparators(QString::fromStdWString(ws::filemanager::frontFolder(window)))
                == QDir::fromNativeSeparators(folder);
        };
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::TotalCommander, {child.toStdWString()}));
        QTRY_VERIFY_WITH_TIMEOUT(shows(parent), 5000);
        // ".." is row 0 and folders come before files: the folder is row 1.
        QTRY_COMPARE_WITH_TIMEOUT(totalCommanderList(window).cursor, 1, 5000);
        QVERIFY(!shows(child));
    }

    // Opt-in live check (WINSHUN_TOTALCMD_TEST as above; it opens a File
    // Explorer window for a moment too). A file dialog goes to the folder of
    // the file manager window used last (Ctrl+G, back from it by itself):
    // Total Commander's, also once it is minimized, which puts it behind the
    // Explorer window, and once it is hidden, as in the notification area
    // (GitHub #561: the dialog went to Explorer's folder, or nowhere).
    void totalCommanderUsedLastComesFirstPutAway()
    {
        const QString exe = qEnvironmentVariable("WINSHUN_TOTALCMD_TEST");
        if (exe.isEmpty())
            QSKIP("Set WINSHUN_TOTALCMD_TEST to a TOTALCMD64.EXE the test may start and close");
        QVERIFY2(QFileInfo(exe).isFile(), qUtf8Printable(exe));
        if (::FindWindowW(L"TTOTAL_CMD", nullptr))
            QSKIP("A Total Commander runs already: the test asks only one of its own");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString inCommander = QDir::toNativeSeparators(temporary.filePath(u"合同"_s));
        const QString inExplorer = QDir::toNativeSeparators(temporary.filePath(u"下载"_s));
        QVERIFY(QDir().mkpath(inCommander) && QDir().mkpath(inExplorer));
        const bool com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const auto uninit = qScopeGuard([com] {
            if (com)
                ::CoUninitialize();
        });
        const auto forget = qScopeGuard([] { ws::filemanager::noteUsed(nullptr); });

        qint64 pid = 0;
        const auto close = qScopeGuard([&pid] { closeTotalCommander(pid); });
        HWND commander = nullptr;
        startTotalCommander(exe, QDir(temporary.path()), inCommander, &pid, &commander);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(QProcess::startDetached(u"explorer.exe"_s, {inExplorer}));
        HWND tab = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tab = explorerTabShowing(QDir::fromNativeSeparators(inExplorer))) != nullptr, 10000);
        const auto closeTab = qScopeGuard([tab] { closeExplorerTab(tab); });

        const auto front = [] {
            const std::vector<ws::filemanager::Folder> folders = ws::filemanager::openFolders();
            return folders.empty() ? QString() : QString::fromStdWString(folders.front().path);
        };
        const auto same = [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) == 0; };
        const auto among = [&](const QString& wanted) {
            return std::ranges::any_of(ws::filemanager::openFolders(),
                [&](const ws::filemanager::Folder& folder) { return same(QString::fromStdWString(folder.path), wanted); });
        };

        // Minimized: behind the Explorer window, whose folder would come first.
        ::ShowWindow(commander, SW_MINIMIZE);
        QTRY_VERIFY_WITH_TIMEOUT(::IsIconic(commander), 5000);
        ws::filemanager::noteUsed(nullptr);
        QTRY_VERIFY2_WITH_TIMEOUT(same(front(), inExplorer), qPrintable(front()), 5000); // by the order of the windows alone
        ws::filemanager::noteUsed(commander);
        QVERIFY2(same(front(), inCommander), qPrintable(front()));
        QVERIFY(among(inExplorer)); // still there, after it (Ctrl+G pressed again)

        // Hidden, as in the notification area: not among the windows at all.
        ::ShowWindow(commander, SW_HIDE);
        QTRY_VERIFY_WITH_TIMEOUT(!::IsWindowVisible(commander), 5000);
        QVERIFY2(same(front(), inCommander), qPrintable(front()));

        // Another window used since: that one's folder.
        ws::filemanager::noteUsed(::GetAncestor(tab, GA_ROOT));
        QVERIFY2(same(front(), inExplorer), qPrintable(front()));

        // Back on the screen behind the Explorer window, noted as used last
        // though it is not in front (a window only opened in front is not
        // always told): the order of the windows decides, Explorer's.
        ::ShowWindow(commander, SW_SHOWNOACTIVATE);
        ::ShowWindow(commander, SW_SHOWNOACTIVATE); // the first shows it as it was hidden: minimized
        QTRY_VERIFY_WITH_TIMEOUT(::IsWindowVisible(commander) && !::IsIconic(commander), 5000);
        ::SetWindowPos(commander, ::GetAncestor(tab, GA_ROOT), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ws::filemanager::noteUsed(commander);
        QVERIFY2(same(front(), inExplorer), qPrintable(front()));
        QVERIFY(among(inCommander));

        // Closed: nothing of it is told any more.
        ws::filemanager::noteUsed(commander);
        closeTotalCommander(std::exchange(pid, 0));
        QTRY_VERIFY_WITH_TIMEOUT(!::IsWindow(commander), 10000);
        QVERIFY2(same(front(), inExplorer), qPrintable(front()));
        QVERIFY(!among(inCommander));
    }

    // Opt-in live check (WINSHUN_OPUS_TEST=1, with Directory Opus installed:
    // the test opens a window of Opus's own and closes it, Opus too if it did
    // not run). "Open file location" selects the file alone, in sight, also
    // in a tab that shows its folder with another file selected: Opus kept
    // that one selected too, out of sight maybe, for the next Delete to take.
    // Keep off Opus while it runs: its commands go to the window used last.
    void revealInOpusSelectsAlone()
    {
        if (qEnvironmentVariable("WINSHUN_OPUS_TEST") != u"1"_s)
            QSKIP("Set WINSHUN_OPUS_TEST=1 to let the test open a window of Directory Opus");
        if (ws::integrity::processElevated())
            QSKIP("Opus does not answer dopusrt run as administrator");
        const QString rt = QString::fromStdWString(ws::filemanager::program(ws::filemanager::Kind::DirectoryOpus));
        if (rt.isEmpty())
            QSKIP("Directory Opus is not installed");
        const bool ran = ws::filemanager::opusRunning();
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString start = QDir::toNativeSeparators(temporary.filePath(u"起点"_s));
        QVERIFY(QDir().mkpath(start));
        for (const QString& name : {u"起点 1.txt"_s, u"起点 2.txt"_s}) {
            QFile file(start + u'\\' + name);
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        const QStringList files = longFolder(temporary.filePath(u"定位测试"_s));
        QVERIFY(!files.isEmpty());
        const QString folder = QDir::toNativeSeparators(QFileInfo(files.first()).absolutePath());
        const auto native = [](const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); };
        const auto name = [](const QString& file) { return QFileInfo(file).fileName(); };

        // A window of the test's own, on 起点 with a file selected there.
        const std::vector<HWND> before = opusListers();
        runDopusrt(rt, u"/acmd Go \"%1\" NEW"_s.arg(start));
        HWND lister = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((lister = [&]() -> HWND {
            for (const HWND window : opusListers()) {
                if (std::ranges::find(before, window) == before.end())
                    return window;
            }
            return nullptr;
        }()) != nullptr, 15000);
        const auto close = qScopeGuard([&] {
            if (lister)
                ::PostMessageW(lister, WM_CLOSE, 0, 0); // that window only: no prompt for its tabs
            if (!ran) {
                for (int i = 0; i < 50 && lister && ::IsWindow(lister); ++i)
                    QTest::qWait(100);
                runDopusrt(rt, u"/acmd Close PROGRAM"_s);
            }
        });
        quintptr startTab = 0;
        QTRY_VERIFY_WITH_TIMEOUT((startTab = opusTabShowing(rt, lister, start)) != 0, 10000);
        // Listed (Opus reads a folder after showing its tab), then selected in.
        QTRY_VERIFY_WITH_TIMEOUT(opusInfo(rt, u"list,0x%1"_s.arg(startTab, 0, 16)).count("<item ") == 2, 10000);
        runDopusrt(rt, u"/acmd Select \"起点 1.txt\" EXACT DESELECTNOMATCH"_s);
        QTRY_COMPARE_WITH_TIMEOUT(opusSelected(rt, startTab), QStringList {u"起点 1.txt"_s}, 5000);

        // A new tab.
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::DirectoryOpus, {native(files[349])}));
        QTRY_COMPARE_WITH_TIMEOUT(opusSelected(rt, 0), QStringList {name(files[349])}, 5000);
        QVERIFY(opusTabShowing(rt, lister, folder) != 0); // in the test's window

        // That tab again, with another file selected too: the file alone.
        runDopusrt(rt, u"/acmd Select \"%1\" EXACT"_s.arg(name(files.first())));
        QTRY_COMPARE_WITH_TIMEOUT(opusSelected(rt, 0).size(), 2, 5000);
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::DirectoryOpus, {native(files[199])}));
        QTRY_COMPARE_WITH_TIMEOUT(opusSelected(rt, 0), QStringList {name(files[199])}, 5000);

        // Two files of the folder: both.
        QVERIFY(ws::filemanager::reveal(ws::filemanager::Kind::DirectoryOpus, {native(files[10]), native(files[20])}));
        QTRY_COMPARE_WITH_TIMEOUT(opusSelected(rt, 0), (QStringList {name(files[10]), name(files[20])}), 5000);

        // The other tab keeps its own.
        QCOMPARE(opusSelected(rt, startTab), QStringList {u"起点 1.txt"_s});
    }

    // Opt-in live check (WINSHUN_OPUS_TEST=1, as above: a window of Opus's
    // own, closed after). In every one of Opus's views the window with the
    // keyboard is one of its files' (typing there searches), its folder is
    // known and its bounds are the lister's file lists: 列表, 图标, 平铺 and
    // 缩略图 show the files in another window than 详细信息 does, and typing
    // in those brought no search (GitHub #621).
    void opusFilesInEveryView()
    {
        if (qEnvironmentVariable("WINSHUN_OPUS_TEST") != u"1"_s)
            QSKIP("Set WINSHUN_OPUS_TEST=1 to let the test open a window of Directory Opus");
        if (ws::integrity::processElevated())
            QSKIP("Opus does not answer dopusrt run as administrator");
        const QString rt = QString::fromStdWString(ws::filemanager::program(ws::filemanager::Kind::DirectoryOpus));
        if (rt.isEmpty())
            QSKIP("Directory Opus is not installed");
        const bool ran = ws::filemanager::opusRunning();
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString folder = QDir::toNativeSeparators(temporary.filePath(u"各种视图"_s));
        QVERIFY(QDir().mkpath(folder));
        for (const QString& name : {u"一.txt"_s, u"二.txt"_s, u"三.txt"_s}) {
            QFile file(folder + u'\\' + name);
            QVERIFY(file.open(QIODevice::WriteOnly));
        }

        const std::vector<HWND> before = opusListers();
        runDopusrt(rt, u"/acmd Go \"%1\" NEW"_s.arg(folder));
        HWND lister = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((lister = [&]() -> HWND {
            for (const HWND window : opusListers()) {
                if (std::ranges::find(before, window) == before.end())
                    return window;
            }
            return nullptr;
        }()) != nullptr, 15000);
        const auto focused = [&]() -> HWND {
            GUITHREADINFO info {sizeof info};
            return ::GetGUIThreadInfo(::GetWindowThreadProcessId(lister, nullptr), &info) ? info.hwndFocus : nullptr;
        };
        const auto className = [](HWND window) {
            wchar_t name[64] {};
            ::GetClassNameW(window, name, int(std::size(name)));
            return QString::fromWCharArray(name);
        };
        QTRY_VERIFY_WITH_TIMEOUT(opusTabShowing(rt, lister, folder) != 0, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(ws::folderview::isOpusFileDisplay(lister, focused()), 10000);
        // The view it opened in comes back before it closes: Opus may keep the window's state for the next.
        const bool openedInIcons = className(focused()) == u"dopus.iconfiledisplay";
        const auto close = qScopeGuard([&] {
            runDopusrt(rt, openedInIcons ? u"/acmd Set VIEW=LargeIcons"_s : u"/acmd Set VIEW=Details"_s);
            ::PostMessageW(lister, WM_CLOSE, 0, 0); // that window only: no prompt for its tabs
            if (!ran) {
                for (int i = 0; i < 50 && ::IsWindow(lister); ++i)
                    QTest::qWait(100);
                runDopusrt(rt, u"/acmd Close PROGRAM"_s);
            }
        });

        QStringList classes;
        for (const QString& mode : {u"Details"_s, u"Power"_s, u"List"_s, u"SmallIcons"_s, u"LargeIcons"_s, u"Tiles"_s, u"Thumbnails"_s}) {
            runDopusrt(rt, u"/acmd Set VIEW=%1"_s.arg(mode));
            QTest::qWait(600); // the other window takes the keyboard a moment after the command
            HWND view = nullptr;
            QTRY_VERIFY2_WITH_TIMEOUT(ws::folderview::isOpusFileDisplay(lister, view = focused()),
                qPrintable(mode + u": the keyboard is in "_s + className(focused())), 5000);
            classes.append(className(view));
            if (::GetForegroundWindow() == lister) // a window in front only is typed in
                QVERIFY2(ws::folderview::opusTypingView(lister) == view, qPrintable(mode));
            QVERIFY2(QDir::toNativeSeparators(QString::fromStdWString(ws::filemanager::opusFolder(view))) == folder, qPrintable(mode));
            RECT bounds {};
            QVERIFY(::GetWindowRect(view, &bounds));
            const RECT lists = ws::folderview::opusFileLists(lister);
            QVERIFY2(lists.left <= bounds.left && lists.top <= bounds.top && lists.right >= bounds.right && lists.bottom >= bounds.bottom
                    && bounds.right > bounds.left,
                qPrintable(mode));
        }
        qInfo().noquote() << "the keyboard's window, view by view:" << classes.join(u", "_s);
        QVERIFY(classes.contains(u"dopus.filedisplay"_s));
        QVERIFY(classes.contains(u"dopus.iconfiledisplay"_s)); // else this Opus has changed, and the check proves nothing
    }

    // A program starts through Explorer, a console program not: one whose
    // parent is explorer.exe takes it for a double-click in a folder window,
    // and Go tools built with cobra then quit (GitHub #139). The console one
    // is this probe with its PE subsystem word made the console's.
    void customCommand_data()
    {
        QTest::addColumn<bool>("console");
        QTest::newRow("program, via Explorer") << false;
        QTest::newRow("console program, not via Explorer") << true;
    }

    void customCommand()
    {
        QFETCH(bool, console);
        if (!::GetShellWindow())
            QSKIP("No desktop shell in this test session");
        QTemporaryDir temporary(QDir::tempPath() + u"/WinShun launch-XXXXXX"_s);
        QVERIFY(temporary.isValid());
        const QString helper = temporary.filePath(u"launch-probe.exe"_s);
        stage(temporary, helper, console);
        if (QTest::currentTestFailed())
            return;
        const QString working = temporary.filePath(u"工作 folder"_s);
        QVERIFY(QDir().mkpath(working));
        const QString output = temporary.filePath(u"result.json"_s);
        const QString query = u"中文 \"引号\" C:\\末尾\\ {query} %TEMP% & text"_s;
        const QString command = u'"' + helper
            + u"\" --probe \""_s + output + u"\" {query}"_s;
        const auto done = std::make_shared<std::atomic<int>>(-1);
        ws::shell::runCustom(command, working, query, [done](bool ok) { done->store(ok ? 1 : 0); });
        QTRY_VERIFY_WITH_TIMEOUT(done->load() >= 0, 10000);
        QCOMPARE(done->load(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(output), 10000);
        QFile file(output);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject result = QJsonDocument::fromJson(file.readAll()).object();
        // Through rundll32, which has often quit already: no parent to name.
        QVERIFY2(result.value(u"parent"_s).toString().endsWith(u"\\explorer.exe", Qt::CaseInsensitive) == !console,
            qPrintable(result.value(u"parent"_s).toString()));
        QVERIFY(!result.value(u"elevated"_s).toBool());
        QCOMPARE(QDir::cleanPath(result.value(u"cwd"_s).toString()), QDir::cleanPath(working));
        QCOMPARE(result.value(u"arguments"_s).toArray().last().toString(), query);
        qInfo() << "Launched by" << result.value(u"parent"_s).toString() << "with the requested arguments and folder";
    }

    // Elevated, with Secondary Logon off (WINSHUN_TEST_NO_SECLOGON), a silent
    // custom command is created with the desktop shell as the parent: a
    // console program must still not see explorer.exe there (#139), and
    // gets no console. The staged runner (this test) asks for it, and is the
    // helper in between (hiddenHelper), as WinShun.exe is.
    void silentConsoleWithoutSecondaryLogon()
    {
        if (!ws::integrity::processElevated())
            QSKIP("Only an elevated Win顺 starts with the desktop shell's token: run this test elevated.");
        if (!::GetShellWindow())
            QSKIP("No desktop shell in this test session");
        QTemporaryDir temporary(QDir::tempPath() + u"/WinShun launch-XXXXXX"_s);
        QVERIFY(temporary.isValid());
        const QString runner = temporary.filePath(u"runner.exe"_s);
        const QString probe = temporary.filePath(u"launch-probe.exe"_s);
        stage(temporary, runner, false);
        stage(temporary, probe, true);
        if (QTest::currentTestFailed())
            return;
        const QString output = temporary.filePath(u"result.json"_s);
        QProcess child;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(u"WINSHUN_TEST_NO_SECLOGON"_s, u"1"_s);
        child.setProcessEnvironment(environment);
        const QString command = u'"' + probe + u"\" --probe \""_s + output + u"\" silent"_s;
        child.start(runner, {u"--run-silent"_s, command, temporary.path()});
        QVERIFY(child.waitForFinished(15000));
        QCOMPARE(child.exitCode(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(output), 10000);
        QFile file(output);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject result = QJsonDocument::fromJson(file.readAll()).object();
        // The helper has often quit already: no parent to name, but never Explorer.
        const QString parent = result.value(u"parent"_s).toString();
        QVERIFY2(!parent.endsWith(u"\\explorer.exe"_s, Qt::CaseInsensitive), qPrintable(parent));
        QVERIFY(!result.value(u"elevated"_s).toBool());
        QVERIFY(!result.value(u"console"_s).toBool()); // CREATE_NO_WINDOW: none made
        QCOMPARE(QDir::cleanPath(result.value(u"cwd"_s).toString()), QDir::cleanPath(temporary.path()));
        qInfo() << "Launched by" << parent;
    }

    // The application catalog supplies an AppsFolder ID, not an .exe path.
    // Exercise the same executeUnelevated path with Windows' own console app,
    // passing only a command that writes to our temporary directory and exits.
    void appsFolderConsole_data()
    {
        QTest::addColumn<bool>("explicitDirectory");
        QTest::newRow("explicit working directory") << true;
        QTest::newRow("default target directory") << false;
    }

    void appsFolderConsole()
    {
        QFETCH(bool, explicitDirectory);
        if (!::GetShellWindow())
            QSKIP("No desktop shell in this test session");
        // Windows PowerShell's Start entry may be gone (removed with its
        // shortcut): launched anyway, Windows shows its "cannot find" message
        // box on the desktop of whoever runs the test.
        IShellItem* entry = nullptr;
        if (FAILED(::SHCreateItemFromParsingName(
                L"shell:AppsFolder\\{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\\WindowsPowerShell\\v1.0\\powershell.exe",
                nullptr, IID_PPV_ARGS(&entry))))
            QSKIP("Windows PowerShell has no Start entry on this PC");
        entry->Release();
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString output = temporary.filePath(u"app-console.json"_s);
        QString quotedOutput = QDir::toNativeSeparators(output);
        quotedOutput.replace(u'\'', u"''"_s);
        const QString script = u"$p=(Get-CimInstance Win32_Process -Filter ('ProcessId='+$PID)).ParentProcessId; "_s
            + u"$v=@{parent_pid=$p; parent=(Get-Process -Id $p -ErrorAction SilentlyContinue).ProcessName; cwd=(Get-Location).Path}; "_s
            + u"[IO.File]::WriteAllText('"_s + quotedOutput
            + u"',($v|ConvertTo-Json -Compress),[Text.UTF8Encoding]::new($false))"_s;
        const QString command = u"\"shell:AppsFolder\\{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\\WindowsPowerShell\\v1.0\\powershell.exe\" "_s
            + u"-NoProfile -NonInteractive -Command \""_s + script + u'"';
        const auto done = std::make_shared<std::atomic<int>>(-1);
        ws::shell::runCustom(command, explicitDirectory ? temporary.path() : QString(), {},
            [done](bool ok) { done->store(ok ? 1 : 0); });
        QTRY_COMPARE_WITH_TIMEOUT(done->load(), 1, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(output), 15000);
        QFile file(output);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonParseError error;
        const QJsonObject result = QJsonDocument::fromJson(file.readAll(), &error).object();
        QCOMPARE(error.error, QJsonParseError::NoError);
        QVERIFY(result.value(u"parent_pid"_s).toInteger() > 0);
        QVERIFY(result.value(u"parent"_s).toString().compare(u"explorer"_s, Qt::CaseInsensitive) != 0);
        wchar_t system[MAX_PATH];
        const UINT length = ::GetSystemDirectoryW(system, MAX_PATH);
        QVERIFY(length > 0 && length < MAX_PATH);
        const QString expected = explicitDirectory ? temporary.path()
            : QString::fromWCharArray(system, static_cast<qsizetype>(length)) + u"/WindowsPowerShell/v1.0"_s;
        QCOMPARE(QDir::cleanPath(result.value(u"cwd"_s).toString()).toLower(), QDir::cleanPath(expected).toLower());
    }

    // A console program run for what it writes (the Skill is installed so): both
    // streams, the exit code, no window of its own.
    void capturesWhatAProgramWrites()
    {
        const std::wstring cmd = qEnvironmentVariable("ComSpec").toStdWString();
        QVERIFY(!cmd.empty());
        const auto run = ws::shell::runUnelevatedCaptured(cmd, L"/d /c \"echo out& echo err 1>&2& exit /b 3\"", 15000);
        QVERIFY(run.started);
        QVERIFY(!run.timedOut);
        QCOMPARE(run.exitCode, 3ul);
        const QString text = QString::fromLatin1(run.output.data(), static_cast<qsizetype>(run.output.size()));
        QVERIFY2(text.contains(u"out"_s) && text.contains(u"err"_s), qPrintable(text));
        // Nothing on standard input to wait for: it ends at once.
        const auto reads = ws::shell::runUnelevatedCaptured(cmd, L"/d /c \"set /p x=& echo done\"", 15000);
        QVERIFY(reads.started && !reads.timedOut);
        QVERIFY(QString::fromLatin1(reads.output.data(), static_cast<qsizetype>(reads.output.size())).contains(u"done"_s));
        // A program that does not exist does not start.
        QVERIFY(!ws::shell::runUnelevatedCaptured(L"C:\\wstest\\nothing\\not-there.exe", {}, 1000).started);
    }

    // What did not start says which step failed and Windows' error (GitHub
    // #172: the drop pie's helper failed with nothing in the log).
    void startUnelevatedSaysWhyNot()
    {
        const QTemporaryDir folder;
        const std::wstring missing = QDir::toNativeSeparators(folder.filePath(u"not-there.exe"_s)).toStdWString();
        ws::shell::StartFailure failure;
        QVERIFY(!ws::shell::startUnelevated(missing, {}, {}, &failure).valid());
        QVERIFY(failure.step);
        QCOMPARE(QByteArray(failure.step),
            ws::integrity::processElevated() ? QByteArray("CreateProcessWithTokenW") : QByteArray("CreateProcessW"));
        QCOMPARE(failure.error, static_cast<unsigned long>(ERROR_FILE_NOT_FOUND));
        failure = {};
        QVERIFY(!ws::shell::startUnelevated(L"C:\\wstest\\a\"quote.exe", {}, {}, &failure).valid());
        QCOMPARE(QByteArray(failure.step), QByteArray("quote in the path"));
        // One that starts: with the user's rights, never elevated.
        const std::wstring cmd = qEnvironmentVariable("ComSpec").toStdWString();
        failure = {};
        const ws::win32::UniqueHandle started = ws::shell::startUnelevated(cmd, L"/d /c exit 7", {}, &failure);
        QVERIFY2(started.valid(), failure.step);
        QCOMPARE(::WaitForSingleObject(started.get(), 15000), DWORD(WAIT_OBJECT_0));
        DWORD code = 0;
        QVERIFY(::GetExitCodeProcess(started.get(), &code));
        QCOMPARE(code, 7ul);
    }

    // A program of ours with "以管理员身份运行此程序" ticked in its properties
    // (error 740 for every start with normal rights) starts all the same, as
    // the invoker; someone else's program so set is left to say 740 (GitHub
    // #111: the drop pie's helper of such a copy never started).
    void startsOurOwnProgramSetToRunAsAdministrator()
    {
        const QString comSpec = qEnvironmentVariable("ComSpec");
        const QString ours = QDir(QCoreApplication::applicationDirPath())
            .filePath(u"ws-invoker-%1.exe"_s.arg(QUuid::createUuid().toString(QUuid::Id128).left(8)));
        const QTemporaryDir elsewhere;
        const QString theirs = elsewhere.filePath(u"theirs.exe"_s);
        QVERIFY(QFile::copy(comSpec, ours));
        QVERIFY(QFile::copy(comSpec, theirs));
        const wchar_t* const layers = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers";
        HKEY key = nullptr;
        QCOMPARE(::RegCreateKeyExW(HKEY_CURRENT_USER, layers, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr),
            LSTATUS(ERROR_SUCCESS));
        const std::wstring ourPath = QDir::toNativeSeparators(ours).toStdWString();
        const std::wstring theirPath = QDir::toNativeSeparators(theirs).toStdWString();
        const auto cleanup = qScopeGuard([&] {
            ::RegDeleteValueW(key, ourPath.c_str());
            ::RegDeleteValueW(key, theirPath.c_str());
            ::RegCloseKey(key);
            QFile::remove(ours);
        });
        const wchar_t flag[] = L"~ RUNASADMIN";
        for (const std::wstring& path : {ourPath, theirPath})
            QCOMPARE(::RegSetValueExW(key, path.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(flag), sizeof flag),
                LSTATUS(ERROR_SUCCESS));

        // 7: started with the marker dropInvokerLayer looks for (the layer itself Windows
        // hands on with the flag after it, "RunAsInvoker RunAsAdmin"), ending at once: a
        // console program started with a compatibility layer just after another one of this
        // test's ended was now and then ended by Windows while it ran on (0xC000013A, Windows
        // 11 26200: with whoami | find in it, 7 runs in 20 after startUnelevatedSaysWhyNot;
        // a second later, or ending at once, never). The programs of Win顺's started this way
        // (WinShun.exe, WinShunSearch.exe) have no console. Its rights are read here instead.
        const std::wstring says = L"/d /c if %WINSHUN_AS_INVOKER%==1 exit 7";
        ws::shell::StartFailure failure;
        const ws::win32::UniqueHandle started = ws::shell::startUnelevated(ourPath, says, {}, &failure);
        QVERIFY2(started.valid(), qPrintable(u"%1, error %2"_s.arg(QLatin1StringView(failure.step)).arg(failure.error)));
        // Not with an administrator's rights (the high integrity level), also when this test has them.
        const std::optional<DWORD> level = integrityLevel(started.get());
        QVERIFY(level);
        QVERIFY2(*level < SECURITY_MANDATORY_HIGH_RID, qPrintable(QString::number(*level, 16)));
        QCOMPARE(::WaitForSingleObject(started.get(), 15000), DWORD(WAIT_OBJECT_0));
        DWORD code = 0;
        QVERIFY(::GetExitCodeProcess(started.get(), &code));
        QCOMPARE(code, 7ul);

        failure = {};
        QVERIFY(!ws::shell::startUnelevated(theirPath, says, {}, &failure).valid());
        QCOMPARE(failure.error, static_cast<unsigned long>(ERROR_ELEVATION_REQUIRED));

        // What the program then does first: both gone, so that what it starts can ask for rights.
        qputenv("WINSHUN_AS_INVOKER", "1");
        qputenv("__COMPAT_LAYER", "RunAsInvoker");
        ws::shell::dropInvokerLayer();
        QVERIFY(!qEnvironmentVariableIsSet("WINSHUN_AS_INVOKER"));
        QVERIFY(!qEnvironmentVariableIsSet("__COMPAT_LAYER"));
        // Not ours to take out: a layer the user set themselves.
        qputenv("__COMPAT_LAYER", "RunAsInvoker");
        ws::shell::dropInvokerLayer();
        QCOMPARE(qEnvironmentVariable("__COMPAT_LAYER"), u"RunAsInvoker"_s);
        qunsetenv("__COMPAT_LAYER");
    }

    // The program gets the user's environment as the registry has it now, not the one this
    // process started with: a variable set (setx) after Win顺 started is seen by ws.
    void getsTheUsersEnvironmentAsTheRegistryHasIt()
    {
        const std::wstring cmd = qEnvironmentVariable("ComSpec").toStdWString();
        const QString name = u"WS_TEST_ENV_"_s + QUuid::createUuid().toString(QUuid::Id128).left(12);
        HKEY key = nullptr;
        QCOMPARE(::RegCreateKeyExW(HKEY_CURRENT_USER, L"Environment", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr), LSTATUS(ERROR_SUCCESS));
        const std::wstring value = L"from the registry";
        QCOMPARE(::RegSetValueExW(key, name.toStdWString().c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                     static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))),
            LSTATUS(ERROR_SUCCESS));
        const auto remove = qScopeGuard([&] {
            ::RegDeleteValueW(key, name.toStdWString().c_str());
            ::RegCloseKey(key);
            _wputenv_s(L"WS_TEST_ONLY_HERE", L"");
        });
        _wputenv_s(L"WS_TEST_ONLY_HERE", L"set by a parent");
        const auto run = ws::shell::runUnelevatedCaptured(cmd, (L"/d /c \"echo [%" + name.toStdWString() + L"%] [%WS_TEST_ONLY_HERE%]\"").c_str(), 15000);
        QVERIFY(run.started && !run.timedOut);
        const QString text = QString::fromLatin1(run.output.data(), static_cast<qsizetype>(run.output.size()));
        QVERIFY2(text.contains(u"[from the registry]"_s), qPrintable(text));
        // Over this process's own variables (the user's account): what a parent set stays.
        if (!ws::integrity::processElevated())
            QVERIFY2(text.contains(u"[set by a parent]"_s), qPrintable(text));
        // The shell's account, which this one is (the tests run as the user).
        QVERIFY(ws::shell::runsAsShellUser());
    }

    void endsAProgramThatTakesTooLong()
    {
        const std::wstring cmd = qEnvironmentVariable("ComSpec").toStdWString();
        QElapsedTimer timer;
        timer.start();
        const auto run = ws::shell::runUnelevatedCaptured(cmd, L"/d /c \"ping -n 30 127.0.0.1 >nul\"", 400);
        QVERIFY(run.started);
        QVERIFY(run.timedOut);
        QVERIFY2(timer.elapsed() < 5000, qPrintable(QString::number(timer.elapsed())));
    }

    void prepareRecyclePathsDedupsAndPrunesNested()
    {
        const QStringList input {
            u"C:/Work/Sub/child.txt"_s,
            u"C:\\Work\\Sub\\"_s,
            u"c:\\work\\sub\\child.txt"_s,
            u"C:\\Work\\Sub2\\sibling.txt"_s,
            u"D:\\Other\\note.md"_s,
            u"D:/Other/note.md"_s,
            u""_s,
            u"\\\\nas\\share\\dir\\deep\\file.pdf"_s,
            u"\\\\NAS\\Share\\dir\\"_s,
            u"\\\\nas\\share\\dir2\\keep.pdf"_s,
        };
        const QStringList out = ws::shell::prepareRecyclePaths(input);
        const QStringList expected {
            u"C:\\Work\\Sub"_s,
            u"C:\\Work\\Sub2\\sibling.txt"_s,
            u"D:\\Other\\note.md"_s,
            u"\\\\NAS\\Share\\dir"_s,
            u"\\\\nas\\share\\dir2\\keep.pdf"_s,
        };
        QCOMPARE(out, expected);

        // Sibling prefix must never be treated as a parent folder.
        const QStringList siblings {u"C:\\Dir"_s, u"C:\\DirExtra\\a.txt"_s};
        QCOMPARE(ws::shell::prepareRecyclePaths(siblings), siblings);

        // Drive root retains its trailing backslash while child inside it is pruned if both passed.
        const QStringList withRoot {u"C:\\"_s, u"C:\\a.txt"_s};
        QCOMPARE(ws::shell::prepareRecyclePaths(withRoot), QStringList {u"C:\\"_s});
    }
};

int main(int argc, char** argv)
{
    // "--run-hidden <command line>": the helper in between, as in WinShun.exe.
    if (const int hidden = ws::shell::hiddenHelper(); hidden >= 0)
        return hidden;
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() == 4 && args[1] == u"--xyplorer-fixture")
        return xyplorerFixture(args[2], args[3]);
    if (args.size() == 4 && args[1] == u"--tessoa-fixture")
        return tessoaFixture(args[2], args[3]);
    if (args.size() == 4 && args[1] == u"--rustyfiles-fixture")
        return rustyfilesFixture(args[2], args[3]);
    if (args.contains(u"--picker-probe"_s))
        return pickerProbe();
    if (args.size() >= 4 && args[1] == u"--run-silent") { // a silent custom command, then its answer
        std::atomic<int> done {-1};
        ws::shell::runCustom(args[2], args[3], {}, [&done](bool ok) { done = ok ? 1 : 0; }, {.silent = true});
        for (int waited = 0; done < 0 && waited < 10000; waited += 20)
            ::Sleep(20);
        return done == 1 ? 0 : 1;
    }
    if (args.size() >= 4 && args[1] == u"--probe") {
        const QJsonObject result {
            {u"parent"_s, parentProgram()}, {u"cwd"_s, QDir::currentPath()},
            {u"elevated"_s, ws::integrity::processElevated()}, {u"console"_s, ::GetConsoleWindow() != nullptr},
            {u"arguments"_s, QJsonArray::fromStringList(args)},
        };
        QFile file(args[2]);
        return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(result).toJson()) > 0 ? 0 : 1;
    }
    TestShellLaunch test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_shelllaunch.moc"
