// PreviewHost, which shows a Word file, a PDF… through its preview handler,
// with a handler of the test's own: this program started again with --serve,
// the way WINWORD.EXE or prevhost.exe serves a real one. Each way it works,
// in this process and in the helper's (PreviewHelper: this program again).
#include "platform/FrontKeeper.h"
#include "platform/PreviewHelper.h"
#include "platform/PreviewHost.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryFile>
#include <QtTest>

#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace {

// A class only a running server registers: nothing in the registry.
const QUuid kHandler(u"{7d0c4c7e-5a1b-4a55-9a63-2f6a0d9c1b44}"_s);
// The same, drawing a window like Excel's previewer (class EXCEL9…), which wants the focus told to it.
const QUuid kExcelLike(u"{7d0c4c7e-5a1b-4a55-9a63-2f6a0d9c1b45}"_s);

// The page of the Excel-like handler: its title says whether it was told it has
// the focus, or the cumulative wheel delta posted to it by PreviewHost::scroll (#795).
LRESULT CALLBACK excelLikeProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_SETFOCUS) {
        ::SetWindowTextW(window, L"focused");
        return 0;
    }
    if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) {
        const auto delta = static_cast<LONG_PTR>(GET_WHEEL_DELTA_WPARAM(wParam));
        const LONG_PTR total = ::GetWindowLongPtrW(window, GWLP_USERDATA) + delta;
        ::SetWindowLongPtrW(window, GWLP_USERDATA, total);
        const std::wstring text = (message == WM_MOUSEWHEEL ? L"wheel:" : L"hwheel:") + std::to_wstring(total);
        ::SetWindowTextW(window, text.c_str());
        return 0;
    }
    return ::DefWindowProcW(window, message, wParam, lParam);
}

class FakeHandler final : public IPreviewHandler, public IInitializeWithFile {
public:
    explicit FakeHandler(bool excelLike = false)
        : m_excelLike(excelLike)
    {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (riid == IID_IUnknown || riid == __uuidof(IPreviewHandler))
            *out = static_cast<IPreviewHandler*>(this);
        else if (riid == __uuidof(IInitializeWithFile))
            *out = static_cast<IInitializeWithFile*>(this);
        else {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --m_refs;
        if (left == 0)
            delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE Initialize(LPCWSTR, DWORD) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE SetWindow(HWND parent, const RECT* rect) override
    {
        m_parent = parent;
        m_rect = *rect;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetRect(const RECT* rect) override
    {
        m_rect = *rect;
        if (m_page && !m_excelLike)
            ::SetWindowLongPtrW(m_page, GWLP_USERDATA, ++m_resizes);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DoPreview() override
    {
        if (m_excelLike) {
            static const ATOM atom = [] {
                WNDCLASSW wc {};
                wc.lpfnWndProc = excelLikeProc;
                wc.hInstance = ::GetModuleHandleW(nullptr);
                wc.lpszClassName = L"EXCEL9Probe";
                return ::RegisterClassW(&wc);
            }();
            if (!atom)
                return E_FAIL;
        }
        m_page = ::CreateWindowExW(0, m_excelLike ? L"EXCEL9Probe" : L"STATIC", L"page", WS_CHILD | WS_VISIBLE, 0, 0,
            m_rect.right, m_rect.bottom, m_parent, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        return m_page ? S_OK : E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE Unload() override
    {
        if (m_page)
            ::DestroyWindow(m_page);
        m_page = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE QueryFocus(HWND*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE TranslateAccelerator(MSG*) override { return S_FALSE; }

private:
    std::atomic<ULONG> m_refs {1};
    const bool m_excelLike;
    HWND m_parent = nullptr;
    HWND m_page = nullptr;
    LONG_PTR m_resizes = 0;
    RECT m_rect {};
};

class FakeFactory final : public IClassFactory {
public:
    explicit FakeFactory(bool excelLike = false)
        : m_excelLike(excelLike)
    {
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (riid != IID_IUnknown && riid != IID_IClassFactory) {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        *out = static_cast<IClassFactory*>(this);
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; } // lives as long as the server
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown*, REFIID riid, void** out) override
    {
        Microsoft::WRL::ComPtr<FakeHandler> made;
        made.Attach(new FakeHandler(m_excelLike));
        return made->QueryInterface(riid, out);
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }

private:
    const bool m_excelLike;
};

// `readyEvent`: null when Windows started it (the class is registered).
int serve(const char* readyEvent)
{
    if (FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 1;
    static FakeFactory factory;
    static FakeFactory excelFactory(true);
    DWORD cookie = 0;
    DWORD excelCookie = 0;
    if (FAILED(::CoRegisterClassObject(static_cast<GUID>(kHandler), &factory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &cookie))
        || FAILED(::CoRegisterClassObject(static_cast<GUID>(kExcelLike), &excelFactory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE,
            &excelCookie)))
        return 2;
    if (readyEvent) {
        const HANDLE ready = ::OpenEventA(EVENT_MODIFY_STATE, FALSE, readyEvent);
        if (!ready)
            return 3;
        ::SetEvent(ready);
        ::CloseHandle(ready);
    }
    ::SetTimer(nullptr, 0, 60'000, nullptr); // never left behind by a test that died
    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0 && !(msg.message == WM_TIMER && !msg.hwnd))
        ::DispatchMessageW(&msg);
    ::CoRevokeClassObject(cookie);
    ::CoRevokeClassObject(excelCookie);
    ::CoUninitialize();
    return 0;
}

// The handler's program, running until end() or the end of the test.
class Server {
public:
    Server()
    {
        static int count = 0;
        const QByteArray name = "WinShun.test.previewhost."
            + QByteArray::number(::GetCurrentProcessId()) + '.' + QByteArray::number(++count);
        const HANDLE ready = ::CreateEventA(nullptr, TRUE, FALSE, name.constData());
        m_process.start(QCoreApplication::applicationFilePath(), {u"--serve"_s, QString::fromLatin1(name)});
        m_ready = ::WaitForSingleObject(ready, 10'000) == WAIT_OBJECT_0;
        ::CloseHandle(ready);
    }
    ~Server() { end(); }
    bool ready() const { return m_ready; }
    void end()
    {
        if (m_process.state() == QProcess::NotRunning)
            return;
        m_process.kill();
        m_process.waitForFinished(10'000);
    }

private:
    QProcess m_process;
    bool m_ready = false;
};

// The helper processes started, as Win顺 starts one but with the test's own
// rights: `token` gives them others.
std::vector<DWORD> g_helpers;

ws::win32::UniqueHandle startHelper(const QString& arguments, HANDLE token = nullptr)
{
    const std::wstring program = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
    std::wstring command = L'"' + program + L"\" " + arguments.toStdWString();
    STARTUPINFOW startup {sizeof startup};
    PROCESS_INFORMATION started {};
    const BOOL ok = token
        ? ::CreateProcessWithTokenW(token, 0, nullptr, command.data(), CREATE_NO_WINDOW, nullptr, nullptr, &startup, &started)
        : ::CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &started);
    if (!ok)
        return {};
    ::CloseHandle(started.hThread);
    g_helpers.push_back(started.dwProcessId);
    return ws::win32::UniqueHandle(started.hProcess);
}

// Where the host under test has its handlers, by the data row.
ws::PreviewHelper::Start way()
{
    QFETCH_GLOBAL(bool, helper);
    if (!helper)
        return {};
    return [](const QString& arguments) { return startHelper(arguments); };
}

// The handler's page in the host's window on the screen, if it is there.
HWND shownPage(const ws::PreviewHost& host)
{
    const HWND popup = host.popup();
    return popup && ::IsWindowVisible(popup) ? ::GetWindow(popup, GW_CHILD) : nullptr;
}

bool ended(DWORD process)
{
    const ws::win32::UniqueHandle handle(::OpenProcess(SYNCHRONIZE, FALSE, process));
    return !handle.valid() || ::WaitForSingleObject(handle.get(), 0) == WAIT_OBJECT_0;
}

// The desktop shell's token, when it has fewer rights than this process;
// invalid otherwise (the usual run of the tests).
ws::win32::UniqueHandle lesserShellToken()
{
    const auto elevated = [](HANDLE token) {
        TOKEN_ELEVATION elevation {};
        DWORD size = 0;
        return ::GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size) && elevation.TokenIsElevated;
    };
    DWORD pid = 0;
    ::GetWindowThreadProcessId(::GetShellWindow(), &pid);
    const ws::win32::UniqueHandle shell(pid ? ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr);
    HANDLE own = nullptr;
    HANDLE theirs = nullptr;
    HANDLE primary = nullptr;
    if (!shell.valid() || !::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &own))
        return {};
    const ws::win32::UniqueHandle ownToken(own);
    if (!elevated(own) || !::OpenProcessToken(shell.get(), TOKEN_DUPLICATE | TOKEN_QUERY, &theirs))
        return {};
    const ws::win32::UniqueHandle shellToken(theirs);
    if (elevated(theirs)
        || !::DuplicateTokenEx(theirs, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
            nullptr, SecurityImpersonation, TokenPrimary, &primary))
        return {};
    return ws::win32::UniqueHandle(primary);
}

// A handler registered for the user alone, as WPS registers its own: this
// program, started by Windows.
class UsersOwnClass {
public:
    explicit UsersOwnClass(const QUuid& handler)
        : m_key(L"Software\\Classes\\CLSID\\" + handler.toString(QUuid::WithBraces).toStdWString())
    {
        const std::wstring command = L'"' + QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString() + L"\" --serve";
        m_ok = ::RegSetKeyValueW(HKEY_CURRENT_USER, (m_key + L"\\LocalServer32").c_str(), nullptr, REG_SZ, command.c_str(),
                   DWORD((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    }
    ~UsersOwnClass() { ::RegDeleteTreeW(HKEY_CURRENT_USER, m_key.c_str()); }
    bool ok() const { return m_ok; }

private:
    std::wstring m_key;
    bool m_ok = false;
};

// Whether `upper` is somewhere over `lower` on the screen.
bool isOver(HWND upper, HWND lower)
{
    for (HWND w = ::GetWindow(lower, GW_HWNDPREV); w; w = ::GetWindow(w, GW_HWNDPREV)) {
        if (w == upper)
            return true;
    }
    return false;
}

// A window as the preview's: on top, never active, off the screen.
struct HostWindow {
    HWND handle = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, L"STATIC", L"preview",
        WS_POPUP | WS_THICKFRAME | WS_VISIBLE, -4000, 100, 400, 400, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    ~HostWindow() { ::DestroyWindow(handle); }
};

// A window's title as its own program has it (the page is in the server's process).
QString titleOf(HWND window)
{
    wchar_t text[32] {};
    DWORD_PTR length = 0;
    if (!::SendMessageTimeoutW(window, WM_GETTEXT, 32, reinterpret_cast<LPARAM>(text), SMTO_ABORTIFHUNG, 1000, &length))
        return {};
    return QString::fromWCharArray(text);
}

} // namespace

class TestPreviewHost : public QObject {
    Q_OBJECT

private slots:
    void initTestCase_data()
    {
        QTest::addColumn<bool>("helper");
        QTest::newRow("here") << false;
        QTest::newRow("helper") << true;
    }

    void initTestCase()
    {
        QVERIFY(m_file.open());
    }

    void cleanup() // whatever a test did, its helpers end with their host
    {
        for (const DWORD helper : std::exchange(g_helpers, {}))
            QTRY_VERIFY_WITH_TIMEOUT(ended(helper), 5'000);
    }

    // The second preview of a document came up without its formatting: Word,
    // kept from the first, had gone meanwhile (closed, crashed, updated), and
    // the host went on asking the one that was no longer there.
    void aHandlerWhoseProgramWentIsStartedAgain()
    {
        ws::PreviewHost host(way());
        QSignalSpy failed(&host, &ws::PreviewHost::failed);

        auto server = std::make_unique<Server>();
        QVERIFY(server->ready());
        show(host, 1);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
        QCOMPARE(failed.size(), 0);
        host.hide();
        QTRY_VERIFY(!shownPage(host));

        for (quint64 ticket = 2; ticket <= 3; ++ticket) { // every time it goes, not only once
            server->end();
            server = std::make_unique<Server>(); // as Windows starts it again when asked
            QVERIFY(server->ready());
            show(host, ticket);
            QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
            QCOMPARE(failed.size(), 0);
            host.hide();
            QTRY_VERIFY(!shownPage(host));
        }
    }

    // SetWindow already gave the handler its size. PowerPoint redraws on
    // each SetRect, even when only the position of the popup changed.
    void onlyAResizeRelaysANewSize()
    {
        ws::PreviewHost host(way());
        Server server;
        QVERIFY(server.ready());
        show(host, 1);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host), 10'000);
        const HWND page = shownPage(host);
        const auto resizes = [page] { return ::GetWindowLongPtrW(page, GWLP_USERDATA); };
        QCOMPARE(resizes(), 0);
        host.move(-3900, 100, -3500, 500);
        QTRY_COMPARE(host.visibleRect().value_or(QRect()), QRect(-3900, 100, 400, 400));
        host.move(-3900, 100, -3500, 501);
        QTRY_COMPARE(host.visibleRect().value_or(QRect()), QRect(-3900, 100, 400, 401));
        QTRY_COMPARE(resizes(), 1);
        host.hide();
        QTRY_VERIFY(!shownPage(host));
    }

    // Nothing to start again: said once, and no going round.
    void oneThatCannotBeStartedFails()
    {
        ws::PreviewHost host(way());
        QSignalSpy failed(&host, &ws::PreviewHost::failed);

        Server server;
        QVERIFY(server.ready());
        show(host, 1);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
        QCOMPARE(failed.size(), 0);
        host.hide();
        server.end();

        show(host, 2);
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 15'000);
        QCOMPARE(failed.first().first().toULongLong(), 2ULL);
        QCOMPARE(host.failure().step, ws::PreviewHost::Failure::Starting);
        QCOMPARE(host.failure().error, REGDB_E_CLASSNOTREG);
        QFETCH_GLOBAL(bool, helper);
        QCOMPARE(host.failure().viaHelper, helper);
        QTest::qWait(300);
        QCOMPARE(failed.size(), 1);
    }

    // With Win顺 run as administrator every WPS document was its bare text: its
    // previewer is registered for the user alone, which Windows does not let such
    // a program use. The helper, with the user's rights, shows it. Only where
    // this can be seen: run as administrator, on a desktop that is not.
    void aHandlerOfTheUserAloneForAnAdministrator()
    {
        const ws::win32::UniqueHandle token = lesserShellToken();
        if (!token.valid())
            QSKIP("only when run as administrator on a desktop that is not");
        QFETCH_GLOBAL(bool, helper);
        const UsersOwnClass registered(kHandler);
        QVERIFY(registered.ok());
        ws::PreviewHost host(helper
                ? ws::PreviewHelper::Start([&token](const QString& arguments) { return startHelper(arguments, token.get()); })
                : ws::PreviewHelper::Start());
        QSignalSpy failed(&host, &ws::PreviewHost::failed);
        HostWindow window;
        // Right over it another window of the administrator's: the helper may
        // not put its popup behind that one, and is to have its size all the same.
        HostWindow above;
        host.show(1, m_file.fileName(), kHandler, -4000, 140, -3600, 500, window.handle, false);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
        if (!helper) {
            QCOMPARE(failed.size(), 1);
            QCOMPARE(host.failure().error, REGDB_E_CLASSNOTREG);
            return;
        }
        QCOMPARE(failed.size(), 0);
        QCOMPARE(host.visibleRect().value_or(QRect()), QRect(-4000, 140, 400, 360));
        QTRY_VERIFY(isOver(host.popup(), window.handle));
        QVERIFY(isOver(above.handle, host.popup()));
        // Raised by a press: an administrator's window, the popup of one that is not.
        ::SetWindowPos(window.handle, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        QTRY_VERIFY(isOver(host.popup(), window.handle));
        host.move(-4000, 140, -3500, 600);
        QTRY_COMPARE(host.visibleRect().value_or(QRect()), QRect(-4000, 140, 500, 460));
        host.hide();
        QTRY_VERIFY(!shownPage(host));
    }

    // The end with a page up, as the helper's is when Win顺 quits: the handler is
    // unloaded and its program let go, not left behind for the time allowed.
    void theEndLetsGoOfTheHandler()
    {
        ws::PreviewHost host;
        QSignalSpy failed(&host, &ws::PreviewHost::failed);
        Server server;
        QVERIFY(server.ready());
        show(host, 1);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
        QCOMPARE(failed.size(), 0);
        const HWND page = shownPage(host);
        QElapsedTimer timer;
        timer.start();
        host.finish(std::chrono::seconds(10));
        QVERIFY2(timer.elapsed() < 5'000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(!::IsWindow(page));
    }

    // The helper cannot run on this PC: as it was without one.
    void aHelperThatEndsAtOnceIsDoneWithout()
    {
        int starts = 0;
        ws::PreviewHost host([&starts](const QString&) { ++starts; return startHelper(u"--nothing"_s); });
        QSignalSpy failed(&host, &ws::PreviewHost::failed);
        Server server;
        QVERIFY(server.ready());
        for (quint64 ticket = 1; ticket <= 2; ++ticket) {
            show(host, ticket);
            QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
            QCOMPARE(failed.size(), 0);
            host.hide();
            QTRY_VERIFY(!shownPage(host));
        }
        QCOMPARE(starts, 1);
    }

    // It went (crashed, was ended) between two files: another one for the next.
    void aHelperThatWentIsStartedAgain()
    {
        ws::PreviewHost host([](const QString& arguments) { return startHelper(arguments); });
        QSignalSpy failed(&host, &ws::PreviewHost::failed);
        Server server;
        QVERIFY(server.ready());
        for (quint64 ticket = 1; ticket <= 2; ++ticket) {
            show(host, ticket);
            QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
            QCOMPARE(failed.size(), 0);
            const ws::win32::UniqueHandle helper(::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, g_helpers.back()));
            QVERIFY(::TerminateProcess(helper.get(), 1));
            QTRY_VERIFY(!host.popup());
        }
        QCOMPARE(g_helpers.size(), 2U);
    }

    // GitHub #674: Excel's previewer does not scroll under the wheel until its
    // window believes it has the focus (a click or a key tells it so; in the
    // popup, which is never active, neither comes). The host tells it, once the
    // page is there, and tells no other handler's page.
    void anExcelPageIsToldItHasTheFocus()
    {
        ws::PreviewHost host(way());
        QSignalSpy failed(&host, &ws::PreviewHost::failed);
        Server server;
        QVERIFY(server.ready());
        show(host, 1, kExcelLike);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
        QCOMPARE(failed.size(), 0);
        const HWND page = shownPage(host);
        QVERIFY(page);
        QTRY_COMPARE_WITH_TIMEOUT(titleOf(page), u"focused"_s, 5'000);
        host.hide();
        QTRY_VERIFY(!shownPage(host));
    }

    void otherPagesAreLeftAlone()
    {
        ws::PreviewHost host(way());
        QSignalSpy failed(&host, &ws::PreviewHost::failed);
        Server server;
        QVERIFY(server.ready());
        show(host, 1, kHandler);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
        QCOMPARE(failed.size(), 0);
        const HWND page = shownPage(host);
        QVERIFY(page);
        QTest::qWait(1200); // past the second try
        QCOMPARE(titleOf(page), u"page"_s);
        host.hide();
        QTRY_VERIFY(!shownPage(host));
    }

    // GitHub #718: a press on the preview window's title bar (or an edge) brings
    // it in front without moving it. The document, in a window of its own over
    // it, went behind: the preview said it was opening it, for good.
    void thePageStaysOverItsWindowRaisedByAPress()
    {
        ws::PreviewHost host(way());
        QSignalSpy failed(&host, &ws::PreviewHost::failed);
        Server server;
        QVERIFY(server.ready());
        HostWindow window;
        QVERIFY(window.handle);
        host.show(1, m_file.fileName(), kHandler, -4000, 140, -3600, 500, window.handle, false);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
        QCOMPARE(failed.size(), 0);
        const HWND popup = ::GetParent(shownPage(host));
        QVERIFY(popup);
        QTRY_VERIFY(isOver(popup, window.handle));

        // What a window that takes no focus does with such a press
        // (WindowFrame): straight to Windows' move loop, ended here at once.
        ::PostMessageW(window.handle, WM_LBUTTONUP, 0, 0);
        ::SendMessageW(window.handle, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, 0);
        QTest::qWait(300);
        QVERIFY(isOver(popup, window.handle));

        // Raised any other way, too; and it is left alone once hidden.
        ::SetWindowPos(window.handle, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        QTRY_VERIFY(isOver(popup, window.handle));
        host.hide();
        QTRY_VERIFY(!shownPage(host));
        ::SetWindowPos(window.handle, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        QTest::qWait(200);
        QVERIFY(!shownPage(host));
    }

    // GitHub #750: an Office file's preview closed, WPS activated a window it never shows, and as that one
    // went Windows brought another program's up over the folder. What gets the front back, and what does not.
    void theFrontStaysAsThePreviewerGoes()
    {
        using ws::FrontStep;
        using ws::FrontTaken;
        using ws::frontStep;
        constexpr FrontTaken wps {.inFront = true, .previewers = true, .keptIsThere = true};
        QCOMPARE(frontStep(wps), FrontStep::GiveBack);
        const auto but = [&](auto change) {
            FrontTaken now = wps;
            change(now);
            return frontStep(now);
        };
        QCOMPARE(but([](FrontTaken& now) { now.userWentOn = true; }), FrontStep::Stop);
        QCOMPARE(but([](FrontTaken& now) { now.inFront = false; }), FrontStep::Leave); // Windows refused it
        QCOMPARE(but([](FrontTaken& now) { now.visible = true; }), FrontStep::Follow);
        QCOMPARE(but([](FrontTaken& now) { now.previewers = false; }), FrontStep::Leave); // Explorer's copying, not shown yet
        QCOMPARE(but([](FrontTaken& now) { now.keptIsThere = false; }), FrontStep::Leave);
        QCOMPARE(but([](FrontTaken& now) { now.keptIsOurs = true; }), FrontStep::Leave); // the search box sees to it
    }

    // GitHub #764: preview failures record privacy-safe handler metadata and
    // explain what failed instead of a bare "could not open it".
    void inspectAndExplainFailures()
    {
        QFETCH_GLOBAL(bool, helper);
        if (helper)
            return; // pure inspection / formatting, run once

        const QUuid missingClsid(u"{7d0c4c7e-5a1b-4a55-9a63-2f6a0d9c1b99}"_s);
        const ws::PreviewHost::HandlerInfo missing = ws::PreviewHost::inspect(u"C:\\secret\\report.docx"_s, missingClsid, true);
        QCOMPARE(missing.extension, u".docx"_s);
        QCOMPARE(missing.clsid, missingClsid);
        QCOMPARE(missing.scope, u"missing"_s);
        QVERIFY(missing.server.isEmpty()); // missing CLSID must not fabricate "dllhost.exe"

        // Register a temporary HKCU class with InprocServer32 + AppID + DllSurrogate.
        const QUuid probeClsid(u"{7d0c4c7e-5a1b-4a55-9a63-2f6a0d9c1b98}"_s);
        const QUuid probeAppId(u"{7d0c4c7e-5a1b-4a55-9a63-2f6a0d9c1b97}"_s);
        const std::wstring clsidPath = L"Software\\Classes\\CLSID\\" + probeClsid.toString(QUuid::WithBraces).toStdWString();
        const std::wstring appIdPath = L"Software\\Classes\\AppID\\" + probeAppId.toString(QUuid::WithBraces).toStdWString();
        const auto regWrite = [](const std::wstring& subKey, const wchar_t* value, const std::wstring& data) {
            return ::RegSetKeyValueW(HKEY_CURRENT_USER, subKey.c_str(), value, REG_SZ, data.c_str(),
                       DWORD((data.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
        };
        const auto cleanupReg = qScopeGuard([&] {
            ::RegDeleteTreeW(HKEY_CURRENT_USER, clsidPath.c_str());
            ::RegDeleteTreeW(HKEY_CURRENT_USER, appIdPath.c_str());
        });
        const std::wstring appIdStr = probeAppId.toString(QUuid::WithBraces).toStdWString();
        const std::wstring existingExe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
        QVERIFY(regWrite(clsidPath, nullptr, L"Test Word Previewer"));
        QVERIFY(regWrite(clsidPath + L"\\InprocServer32", nullptr, existingExe));
        QVERIFY(regWrite(clsidPath, L"AppID", appIdStr));
        QVERIFY(regWrite(appIdPath, L"DllSurrogate", L"%SystemRoot%\\system32\\prevhost.exe"));

        const ws::PreviewHost::HandlerInfo found = ws::PreviewHost::inspect(u"D:\\private\\季度财报.docx"_s, probeClsid, true);
        QVERIFY(found.scope.contains(u"hkcu"_s));
        QCOMPARE(found.name, u"Test Word Previewer"_s);
        QCOMPARE(found.surrogate, u"prevhost.exe"_s);
        QCOMPARE(found.server, u"prevhost.exe"_s);
        QCOMPARE(found.inproc, QFileInfo(QCoreApplication::applicationFilePath()).fileName().toLower());
        QCOMPARE(found.serverFileExists, std::optional<bool>(true));

        // Empty DllSurrogate maps to COM's default dllhost.exe; a nonexistent local path sets serverFileExists=false.
        QVERIFY(regWrite(appIdPath, L"DllSurrogate", L""));
        QVERIFY(regWrite(clsidPath + L"\\LocalServer32", nullptr, L"\"C:\\NoSuchWinShunDir\\fakeword.exe\" -Embedding"));
        const ws::PreviewHost::HandlerInfo broken = ws::PreviewHost::inspect(u".docx"_s, probeClsid, true);
        QCOMPARE(broken.surrogate, u"dllhost.exe"_s);
        QCOMPARE(broken.localServer, u"fakeword.exe"_s);
        QCOMPARE(broken.server, u"fakeword.exe"_s);
        QCOMPARE(broken.serverFileExists, std::optional<bool>(false));

        // JSON payload never contains user paths or file names.
        ws::PreviewHost::Failure drawFail;
        drawFail.step = ws::PreviewHost::Failure::Drawing;
        drawFail.error = E_FAIL;
        drawFail.detail = ws::PreviewHost::Failure::TriedStream | ws::PreviewHost::Failure::TriedFile
            | ws::PreviewHost::Failure::Retried | ws::PreviewHost::Failure::TriedAlternate;
        drawFail.viaHelper = true;
        const QJsonObject json = ws::PreviewHost::failureJson(drawFail, found, true);
        const QString serialized = QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact));
        QVERIFY(!serialized.contains(u"private"_s));
        QVERIFY(!serialized.contains(u"季度财报"_s));
        QVERIFY(!serialized.contains(u":\\"_s));
        QCOMPARE(json[u"step"_s].toString(), u"do_preview"_s);
        QCOMPARE(json[u"hresult"_s].toString(), u"0x80004005"_s);
        QCOMPARE(json[u"via_helper"_s].toBool(), true);
        QCOMPARE(json[u"retried"_s].toBool(), true);
        QCOMPARE(json[u"tried_alternate"_s].toBool(), true);
        QCOMPARE(json[u"init"_s].toArray().size(), 2);

        // Distinct human-readable failure messages by cause.
        const QString msgGeneric = ws::PreviewHost::failureMessage(drawFail, found);
        QVERIFY(msgGeneric.contains(u"Test Word Previewer"_s));
        QVERIFY(msgGeneric.contains(u"渲染页面"_s));
        QVERIFY(msgGeneric.contains(u"0x80004005"_s));
        QVERIFY(msgGeneric.contains(u"Alt+P"_s));
        QVERIFY(msgGeneric.contains(u"诊断包"_s));

        ws::PreviewHost::Failure setWinFail = drawFail;
        setWinFail.step = ws::PreviewHost::Failure::SettingWindow;
        QVERIFY(ws::PreviewHost::failureMessage(setWinFail, found).contains(u"绑定窗口"_s));

        ws::PreviewHost::Failure timeoutFail;
        timeoutFail.step = ws::PreviewHost::Failure::NoAnswer;
        QVERIFY(ws::PreviewHost::failureMessage(timeoutFail, found).contains(u"长时间没有响应"_s));
        QVERIFY(ws::PreviewHost::failureMessage(timeoutFail, found, true).contains(u"之前多次没有响应"_s));

        ws::PreviewHost::Failure areaFail;
        areaFail.step = ws::PreviewHost::Failure::AreaNotReady;
        QVERIFY(ws::PreviewHost::failureMessage(areaFail, found).contains(u"预览区域还没准备好"_s));

        ws::PreviewHost::Failure notReg;
        notReg.step = ws::PreviewHost::Failure::Starting;
        notReg.error = REGDB_E_CLASSNOTREG;
        QVERIFY(ws::PreviewHost::missingRegistration(notReg));
        QVERIFY(!ws::PreviewHost::missingRegistration({ws::PreviewHost::Failure::Drawing, REGDB_E_CLASSNOTREG}));
        QVERIFY(!ws::PreviewHost::missingRegistration({ws::PreviewHost::Failure::Starting, E_ACCESSDENIED}));

        const auto checkWps = [&](const QString& extension, const QString& progId) {
            ws::PreviewHost::HandlerInfo info;
            info.extension = extension;
            info.progId = progId;
            info.clsid = missingClsid;
            const QString hint = ws::PreviewHost::failureMessage(notReg, info);
            QVERIFY(hint.contains(u"0x80040154"_s));
            const auto settings = hint.indexOf(u"系统预览窗格设置");
            QVERIFY(settings >= 0 && hint.indexOf(u"重新注册组件") > settings);
        };
        checkWps(u".docx"_s, u"KWPS.Document.12"_s);
        checkWps(u".xlsm"_s, u"ET.Xlsm.6"_s);
        checkWps(u".et"_s, u"KET.Workbook.9"_s);

        // Presentation formats explain that built-in slide layout preview is not supported
        // alongside WPS / Office repair guidance across failure and missing-handler paths.
        const auto checkWpsPpt = [&](const QString& extension, const QString& progId) {
            ws::PreviewHost::HandlerInfo info;
            info.extension = extension;
            info.progId = progId;
            info.clsid = missingClsid;
            const QString failedHint = ws::PreviewHost::failureMessage(notReg, info);
            QVERIFY(failedHint.contains(u"0x80040154"_s));
            QVERIFY(failedHint.contains(u"暂不支持内置幻灯片排版预览"_s));
            const auto settings = failedHint.indexOf(u"系统预览窗格设置"_s);
            QVERIFY(settings >= 0 && failedHint.indexOf(u"重新注册组件"_s) > settings);

            const QString noHandlerHint = ws::PreviewHost::noHandlerMessage(info);
            QVERIFY(noHandlerHint.contains(u"暂不支持内置幻灯片排版预览"_s));
            QVERIFY(noHandlerHint.contains(u"系统预览窗格设置"_s));
            QVERIFY(noHandlerHint.contains(u"重新注册组件"_s));
        };
        checkWpsPpt(u".pptx"_s, u"WPP.PPTX.6"_s);
        checkWpsPpt(u".dps"_s, u"KWPP.Presentation.12"_s);

        ws::PreviewHost::HandlerInfo msPptInfo;
        msPptInfo.extension = u".ppsx"_s;
        msPptInfo.progId = u"PowerPoint.SlideShow.12"_s;
        msPptInfo.clsid = missingClsid;
        const QString msPptFail = ws::PreviewHost::failureMessage(notReg, msPptInfo);
        QVERIFY(msPptFail.contains(u"暂不支持内置幻灯片排版预览"_s) && msPptFail.contains(u"快速修复"_s));
        const QString msPptNoHandler = ws::PreviewHost::noHandlerMessage(msPptInfo);
        QVERIFY(msPptNoHandler.contains(u"暂不支持内置幻灯片排版预览"_s) && msPptNoHandler.contains(u"快速修复"_s));

        ws::PreviewHost::HandlerInfo genericPptInfo;
        genericPptInfo.extension = u".potx"_s;
        genericPptInfo.clsid = missingClsid;
        QVERIFY(ws::PreviewHost::failureMessage(notReg, genericPptInfo).contains(u"暂不支持内置幻灯片排版预览"_s));
        QVERIFY(ws::PreviewHost::noHandlerMessage(genericPptInfo).contains(u"Microsoft Office"_s));

        ws::PreviewHost::HandlerInfo dpsNoSuite;
        dpsNoSuite.extension = u".dps"_s;
        const QString dpsHint = ws::PreviewHost::noHandlerMessage(dpsNoSuite);
        QVERIFY(dpsHint.contains(u"暂不支持内置幻灯片排版预览"_s) && dpsHint.contains(u"WPS Office"_s));

        ws::PreviewHost::HandlerInfo docxNoSuite;
        docxNoSuite.extension = u".docx"_s;
        QVERIFY(ws::PreviewHost::noHandlerMessage(docxNoSuite).isEmpty());

        ws::PreviewHost::HandlerInfo msOfficeInfo;
        msOfficeInfo.extension = u".docx"_s;
        msOfficeInfo.progId = u"Word.Document.12"_s;
        msOfficeInfo.clsid = missingClsid;
        const QString msNotReg = ws::PreviewHost::failureMessage(notReg, msOfficeInfo);
        QVERIFY(msNotReg.contains(u"Microsoft Office"_s) && msNotReg.contains(u"快速修复"_s) && msNotReg.contains(u"0x80040154"_s));

        ws::PreviewHost::HandlerInfo msOfficeByClsid;
        msOfficeByClsid.extension = u".xlsx"_s;
        msOfficeByClsid.progId = u"ET.Xlsx.6"_s; // The default app need not own the chosen preview handler.
        msOfficeByClsid.clsid = QUuid(u"{00020827-0000-0000-C000-000000000046}"_s);
        QVERIFY(!msOfficeByClsid.isWps());
        QVERIFY(ws::PreviewHost::failureMessage(notReg, msOfficeByClsid).contains(u"Microsoft Office"_s));

        ws::PreviewHost::HandlerInfo genericOfficeInfo;
        genericOfficeInfo.extension = u".docx"_s;
        genericOfficeInfo.clsid = missingClsid;
        const QString officeNotReg = ws::PreviewHost::failureMessage(notReg, genericOfficeInfo);
        QVERIFY(officeNotReg.contains(u"Office / WPS"_s) && officeNotReg.contains(u"0x80040154"_s));

        ws::PreviewHost::HandlerInfo pdfInfo;
        pdfInfo.extension = u".pdf"_s;
        pdfInfo.clsid = missingClsid;
        const QString pdfNotReg = ws::PreviewHost::failureMessage(notReg, pdfInfo);
        QVERIFY(!pdfNotReg.contains(u"Office / WPS"_s) && pdfNotReg.contains(u"对应软件"_s));

        ws::PreviewHost::Failure locked;
        locked.step = ws::PreviewHost::Failure::Giving;
        locked.error = HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION);
        QVERIFY(ws::PreviewHost::failureMessage(locked, found).contains(u"占用"_s));

        ws::PreviewHost::Failure denied;
        denied.step = ws::PreviewHost::Failure::Starting;
        denied.error = E_ACCESSDENIED;
        QVERIFY(ws::PreviewHost::failureMessage(denied, found).contains(u"没有权限"_s));
    }

    // GitHub #764: when the default preview handler fails with missing COM registration
    // (common with dual-installed WPS + Microsoft Office), automatically fall back to a
    // healthy alternate registered for the same extension and remember it until tryAgain().
    void missingPrimaryFallsBackToHealthyAlternate()
    {
        const QUuid brokenPrimary(u"{7d0c4c7e-5a1b-4a55-9a63-2f6a0d9c1b90}"_s);
        constexpr wchar_t kIid[] = L"{8895b1c6-b41f-4c1c-a562-0d564250836f}";
        const std::wstring extKey = L"Software\\Classes\\.wsalt";
        const std::wstring brokenProgKey = L"Software\\Classes\\WinShun.TestBroken.1";
        const std::wstring altProgKey = L"Software\\Classes\\WinShun.TestAlt.1";
        const auto regWrite = [](const std::wstring& subKey, const wchar_t* value, const std::wstring& data) {
            return ::RegSetKeyValueW(HKEY_CURRENT_USER, subKey.c_str(), value, REG_SZ, data.c_str(),
                       DWORD((data.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
        };

        QTemporaryFile altFile(QDir::tempPath() + u"/wsalt_XXXXXX.wsalt"_s);
        QVERIFY(altFile.open());
        const UsersOwnClass registeredAlt(kHandler);
        QVERIFY(registeredAlt.ok());
        const auto cleanupReg = qScopeGuard([&] {
            ws::PreviewHost::tryAgain(altFile.fileName());
            ::RegDeleteTreeW(HKEY_CURRENT_USER, extKey.c_str());
            ::RegDeleteTreeW(HKEY_CURRENT_USER, brokenProgKey.c_str());
            ::RegDeleteTreeW(HKEY_CURRENT_USER, altProgKey.c_str());
        });

        const std::wstring primaryStr = brokenPrimary.toString(QUuid::WithBraces).toStdWString();
        const std::wstring altStr = kHandler.toString(QUuid::WithBraces).toStdWString();
        QVERIFY(regWrite(extKey, nullptr, L"WinShun.TestBroken.1"));
        QVERIFY(regWrite(extKey + L"\\shellex\\" + kIid, nullptr, primaryStr));
        QVERIFY(regWrite(brokenProgKey + L"\\shellex\\" + kIid, nullptr, primaryStr));
        QVERIFY(regWrite(extKey + L"\\OpenWithProgids", L"WinShun.TestAlt.1", L""));
        QVERIFY(regWrite(altProgKey + L"\\shellex\\" + kIid, nullptr, altStr));

        const ws::PreviewHost::HandlerInfo inspected = ws::PreviewHost::inspect(altFile.fileName(), {}, true);
        QCOMPARE(inspected.clsid, brokenPrimary);
        QCOMPARE(inspected.hkcuShellex.toLower(), brokenPrimary.toString(QUuid::WithBraces).toLower());
        QCOMPARE(ws::PreviewHost::handlerFor(altFile.fileName()), std::optional<QUuid>(brokenPrimary));
        const QList<QUuid> alts = ws::PreviewHost::alternateHandlers(altFile.fileName(), brokenPrimary, true);
        QVERIFY(alts.contains(kHandler));

        ws::PreviewHost host(way());
        QSignalSpy failed(&host, &ws::PreviewHost::failed);
        QSignalSpy fallback(&host, &ws::PreviewHost::fallbackUsed);
        Server server;
        QVERIFY(server.ready());

        host.show(1, altFile.fileName(), brokenPrimary, -4000, 100, -3600, 500, nullptr, false);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host) || !failed.isEmpty(), 15'000);
        QCOMPARE(failed.size(), 0);
        QVERIFY(shownPage(host));
        QCOMPARE(fallback.size(), 1);
        QCOMPARE(fallback.first().at(1).toUuid(), brokenPrimary);
        QCOMPARE(fallback.first().at(2).toUuid(), kHandler);
        QCOMPARE(host.lastHandler(), kHandler);
        QCOMPARE(ws::PreviewHost::handlerFor(altFile.fileName()), std::optional<QUuid>(kHandler));

        host.hide();
        QTRY_VERIFY(!shownPage(host));

        ws::PreviewHost::tryAgain(altFile.fileName());
        QCOMPARE(ws::PreviewHost::handlerFor(altFile.fileName()), std::optional<QUuid>(brokenPrimary));
    }

    void registeredPreviewersListsHkcuEntries()
    {
        QFETCH_GLOBAL(bool, helper);
        if (helper)
            return; // pure registry inspection
        const QUuid probeClsid = QUuid::createUuid();
        const std::wstring clsidText = probeClsid.toString(QUuid::WithBraces).toStdWString();
        static constexpr wchar_t kKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers";
        HKEY key = nullptr;
        QCOMPARE(::RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr),
            ERROR_SUCCESS);
        const auto cleanup = qScopeGuard([&] {
            ::RegDeleteValueW(key, clsidText.c_str());
            ::RegCloseKey(key);
        });
        static constexpr wchar_t kLabel[] = L"WinShun Test Previewer";
        QCOMPARE(::RegSetValueExW(key, clsidText.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(kLabel), sizeof kLabel),
            ERROR_SUCCESS);
        const QJsonArray list = ws::PreviewHost::registeredPreviewers();
        bool found = false;
        for (const QJsonValue& item : list) {
            const QJsonObject o = item.toObject();
            if (o.value(u"clsid"_s).toString().compare(probeClsid.toString(QUuid::WithBraces), Qt::CaseInsensitive) == 0
                && o.value(u"hive"_s).toString() == u"hkcu"_s) {
                QCOMPARE(o.value(u"name"_s).toString(), u"WinShun Test Previewer"_s);
                found = true;
                break;
            }
        }
        QVERIFY(found);
    }

    // GitHub #896: Windows registers its legacy white-background TXT Previewer
    // ({1531d583-...}) on every PerceivedType=text extension (.asm, .s, .inc, ...).
    // PreviewHost must not hand plain-text files over to that legacy handler so
    // WinShun's own theme-consistent text preview handles them instead.
    void ignoresWindowsPlainTextPreviewer()
    {
        QFETCH_GLOBAL(bool, helper);
        if (helper)
            return;
        const QUuid winTxt(u"{1531d583-8375-4d3f-b5fb-d23bbd169f22}"_s);
        const QUuid word(u"{84F66100-FF7C-4fb4-B0C0-02CD7FB668FE}"_s);
        QVERIFY(ws::PreviewHost::isPlainTextHandler(winTxt));
        QVERIFY(!ws::PreviewHost::isPlainTextHandler(word));
        QVERIFY(!ws::PreviewHost::isPlainTextHandler({}));
        for (const QString& name : {u"startup.asm"_s, u"vectors.s"_s, u"defs.inc"_s, u"notes.txt"_s}) {
            const std::optional<QUuid> got = ws::PreviewHost::handlerFor(name);
            QVERIFY2(!got || *got != winTxt, qUtf8Printable(name + u" resolved to Windows TXT Previewer"_s));
        }
    }

    // GitHub #795: PreviewHost::scroll delivers wheel scrolling to the hosted
    // handler window without taking focus, both in-process and via PreviewHelper.
    void scrollsHostedHandler()
    {
        ws::PreviewHost host(way());
        QVERIFY(!host.scroll(ws::PreviewHost::Scroll::LineDown)); // hidden: nothing to scroll
        Server server;
        QVERIFY(server.ready());

        show(host, 1, kExcelLike);
        QTRY_VERIFY_WITH_TIMEOUT(shownPage(host), 10'000);
        const HWND page = shownPage(host);
        QVERIFY(page);
        const auto title = [page] {
            wchar_t text[64] {};
            ::GetWindowTextW(page, text, static_cast<int>(std::size(text)));
            return QString::fromWCharArray(text);
        };
        QTRY_COMPARE(title(), u"focused"_s);

        QVERIFY(host.scroll(ws::PreviewHost::Scroll::LineDown));
        QTRY_COMPARE(title(), u"wheel:-120"_s);
        QVERIFY(host.scroll(ws::PreviewHost::Scroll::PageDown)); // 400px tall -> 3 notches = -360
        QTRY_COMPARE(title(), u"wheel:-480"_s);
        QVERIFY(host.scroll(ws::PreviewHost::Scroll::LineUp));
        QTRY_COMPARE(title(), u"wheel:-360"_s);
        QVERIFY(host.scroll(ws::PreviewHost::Scroll::LineRight));
        QTRY_COMPARE(title(), u"hwheel:-240"_s);

        host.hide();
        QTRY_VERIFY(!shownPage(host));
        QVERIFY(!host.scroll(ws::PreviewHost::Scroll::LineDown));
    }

private:
    void show(ws::PreviewHost& host, quint64 ticket, const QUuid& handler = kHandler)
    {
        // Off the screen: nothing flashes up while the test runs.
        host.show(ticket, m_file.fileName(), handler, -4000, 100, -3600, 500, nullptr, false);
    }

    QTemporaryFile m_file;
};

int main(int argc, char** argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--serve") == 0) // by Windows: "-Embedding"
        return serve(std::strcmp(argv[2], "-Embedding") == 0 ? nullptr : argv[2]);
    if (argc == 2 && std::strcmp(argv[1], "--nothing") == 0)
        return 1;
    QCoreApplication app(argc, argv);
    if (argc > 1 && std::strcmp(argv[1], "--preview-helper") == 0)
        return ws::runPreviewHelper(QCoreApplication::arguments());
    ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); // as Win顺: the popup's real pixels
    TestPreviewHost test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_previewhost.moc"
