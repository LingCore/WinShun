// PreviewHost, which shows a Word file, a PDF… through its preview handler,
// with a handler of the test's own: this program started again with --serve,
// the way WINWORD.EXE or prevhost.exe serves a real one.
#include "platform/PreviewHost.h"

#include <QCoreApplication>
#include <QProcess>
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

using namespace Qt::StringLiterals;

namespace {

// A class only a running server registers: nothing in the registry.
const QUuid kHandler(u"{7d0c4c7e-5a1b-4a55-9a63-2f6a0d9c1b44}"_s);

class FakeHandler final : public IPreviewHandler, public IInitializeWithFile {
public:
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
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DoPreview() override
    {
        m_page = ::CreateWindowExW(0, L"STATIC", L"page", WS_CHILD | WS_VISIBLE, 0, 0, m_rect.right, m_rect.bottom,
            m_parent, nullptr, ::GetModuleHandleW(nullptr), nullptr);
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
    HWND m_parent = nullptr;
    HWND m_page = nullptr;
    RECT m_rect {};
};

class FakeFactory final : public IClassFactory {
public:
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
        made.Attach(new FakeHandler);
        return made->QueryInterface(riid, out);
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }
};

int serve(const char* readyEvent)
{
    if (FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 1;
    static FakeFactory factory;
    DWORD cookie = 0;
    if (FAILED(::CoRegisterClassObject(static_cast<GUID>(kHandler), &factory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &cookie)))
        return 2;
    const HANDLE ready = ::OpenEventA(EVENT_MODIFY_STATE, FALSE, readyEvent);
    if (!ready)
        return 3;
    ::SetEvent(ready);
    ::CloseHandle(ready);
    ::SetTimer(nullptr, 0, 60'000, nullptr); // never left behind by a test that died
    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0 && !(msg.message == WM_TIMER && !msg.hwnd))
        ::DispatchMessageW(&msg);
    ::CoRevokeClassObject(cookie);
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

// The host's window on the screen with the handler's page in it.
bool pageShown()
{
    HWND popup = nullptr;
    while ((popup = ::FindWindowExW(nullptr, popup, L"WinShun.PreviewHost", nullptr))) {
        DWORD process = 0;
        ::GetWindowThreadProcessId(popup, &process);
        if (process == ::GetCurrentProcessId() && ::IsWindowVisible(popup) && ::GetWindow(popup, GW_CHILD))
            return true;
    }
    return false;
}

} // namespace

class TestPreviewHost : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(m_file.open());
    }

    // The second preview of a document came up without its formatting: Word,
    // kept from the first, had gone meanwhile (closed, crashed, updated), and
    // the host went on asking the one that was no longer there.
    void aHandlerWhoseProgramWentIsStartedAgain()
    {
        ws::PreviewHost host;
        QSignalSpy failed(&host, &ws::PreviewHost::failed);

        auto server = std::make_unique<Server>();
        QVERIFY(server->ready());
        show(host, 1);
        QTRY_VERIFY_WITH_TIMEOUT(pageShown() || !failed.isEmpty(), 15'000);
        QCOMPARE(failed.size(), 0);
        host.hide();
        QTRY_VERIFY(!pageShown());

        for (quint64 ticket = 2; ticket <= 3; ++ticket) { // every time it goes, not only once
            server->end();
            server = std::make_unique<Server>(); // as Windows starts it again when asked
            QVERIFY(server->ready());
            show(host, ticket);
            QTRY_VERIFY_WITH_TIMEOUT(pageShown() || !failed.isEmpty(), 15'000);
            QCOMPARE(failed.size(), 0);
            host.hide();
            QTRY_VERIFY(!pageShown());
        }
    }

    // Nothing to start again: said once, and no going round.
    void oneThatCannotBeStartedFails()
    {
        ws::PreviewHost host;
        QSignalSpy failed(&host, &ws::PreviewHost::failed);

        Server server;
        QVERIFY(server.ready());
        show(host, 1);
        QTRY_VERIFY_WITH_TIMEOUT(pageShown() || !failed.isEmpty(), 15'000);
        QCOMPARE(failed.size(), 0);
        host.hide();
        server.end();

        show(host, 2);
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 15'000);
        QCOMPARE(failed.first().first().toULongLong(), 2ULL);
        QTest::qWait(300);
        QCOMPARE(failed.size(), 1);
    }

private:
    void show(ws::PreviewHost& host, quint64 ticket)
    {
        // Off the screen: nothing flashes up while the test runs.
        host.show(ticket, m_file.fileName(), kHandler, -4000, 100, -3600, 500, nullptr, false);
    }

    QTemporaryFile m_file;
};

int main(int argc, char** argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--serve") == 0)
        return serve(argv[2]);
    QCoreApplication app(argc, argv);
    TestPreviewHost test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_previewhost.moc"
