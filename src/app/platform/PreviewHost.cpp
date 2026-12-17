#include "PreviewHost.h"

#include "WindowEffects.h"

#include <QPointer>
#include <QScopeGuard>

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <wchar.h>

#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

namespace ws {

namespace {

// Word, Excel and PowerPoint start their program the first time (3–6 s
// measured); a handler still busy after this counts as failed.
constexpr auto kTimeout = 10s;
constexpr UINT kShow = WM_APP + 1;
constexpr UINT kMove = WM_APP + 2;
constexpr UINT kHide = WM_APP + 3;
constexpr UINT kQuit = WM_APP + 4;
constexpr UINT_PTR kWaitChild = 1; // timer: the handler's window has not come yet
constexpr UINT_PTR kIdle = 2; // timer: no preview for a while, the class factories go
constexpr UINT_PTR kWake = 3; // timer: the wheel's wake-up (wakeWheel) once more, when the handler has drawn
constexpr UINT kWakeMs = 500;
constexpr UINT kWaitChildMs = 50;
constexpr int kWaitChildTimes = 60; // 3 s: then shown as it is
constexpr UINT kIdleMs = 60'000;
// With the helper (PreviewHelper): its process has this much longer to start,
// and goes once the programs it kept have been let go (kIdleMs).
constexpr auto kHelperStart = 5s;
constexpr auto kHelperIdle = 70s;
constexpr wchar_t kClass[] = L"WinShun.PreviewHost";

// The popup put just over `window`, the preview's (and so under what is just
// above that one: the launcher), at `rect` or where it is. Two calls: in the
// helper (PreviewHelper) the window above may be an administrator's, which
// Windows does not let it go behind (Win顺 does that, at shown), and a call that
// asks for both gets neither: the popup was there with no size.
void placeOver(HWND popup, HWND window, const RECT* rect, UINT more = 0)
{
    if (rect)
        ::SetWindowPos(popup, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
            SWP_NOZORDER | SWP_NOACTIVATE | more);
    const HWND after = window ? ::GetWindow(window, GW_HWNDPREV) : nullptr;
    if (after != popup) // not there already
        ::SetWindowPos(popup, after ? after : HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | more);
}

// On the window the popup lies over. A press on its title bar or an edge
// brings it in front without moving it (GitHub #718), and the popup, which no
// window owns (see the class), would stay behind: put over it again. Asked of
// the popup's thread without waiting for it. The reference data: the popup.
LRESULT CALLBACK keepPopupOver(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR popup)
{
    if (message == WM_WINDOWPOSCHANGED && !(reinterpret_cast<const WINDOWPOS*>(lParam)->flags & SWP_NOZORDER))
        placeOver(reinterpret_cast<HWND>(popup), window, nullptr, SWP_ASYNCWINDOWPOS);
    else if (message == WM_NCDESTROY)
        ::RemoveWindowSubclass(window, &keepPopupOver, id);
    return ::DefSubclassProc(window, message, wParam, lParam);
}

// How many times a handler did not answer in time since it last did. Given up
// on after twice, for as long as Win顺 runs (the MAPI mail handler without
// Outlook never returns from CreateInstance); not after once, which Word
// starting for the first time on a slow disk can be.
constexpr int kGiveUpAfter = 2;
std::mutex g_hungMutex;
std::map<QUuid, int> g_hung;

// IPreviewHandler's shellex key as Explorer finds it: the type's ProgID (the
// user's choice) first, then the extension, its perceived type,
// SystemFileAssociations, the user's own handlers (HKCU) among them.
std::optional<QUuid> registeredHandler(const QString& path)
{
    const qsizetype dot = path.lastIndexOf(u'.');
    if (dot < 0 || path.indexOf(u'\\', dot) >= 0 || path.indexOf(u'/', dot) >= 0)
        return std::nullopt;
    const std::wstring extension = path.mid(dot).toStdWString();
    wchar_t clsid[64] {};
    DWORD length = 64;
    if (::AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_SHELLEXTENSION, extension.c_str(),
            L"{8895b1c6-b41f-4c1c-a562-0d564250836f}", clsid, &length)
        != S_OK)
        return std::nullopt;
    GUID guid;
    if (FAILED(::CLSIDFromString(clsid, &guid)))
        return std::nullopt;
    return QUuid(guid);
}

bool givenUp(const QUuid& handler)
{
    std::lock_guard lock(g_hungMutex);
    const auto it = g_hung.find(handler);
    return it != g_hung.end() && it->second >= kGiveUpAfter;
}

// The host's side of the handler (IPreviewHandlerFrame), what Word asks for:
// no accelerators of ours (the keys stay in the launcher anyway: the popup
// is never active).
class Frame final : public IPreviewHandlerFrame {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (!out)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPreviewHandlerFrame) {
            *out = static_cast<IPreviewHandlerFrame*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --m_refs;
        if (left == 0)
            delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE GetWindowContext(PREVIEWHANDLERFRAMEINFO* info) override
    {
        if (!info)
            return E_POINTER;
        info->haccel = nullptr;
        info->cAccelEntries = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE TranslateAccelerator(MSG*) override { return S_FALSE; }

private:
    std::atomic<ULONG> m_refs {1};
};

QString registryText(const std::wstring& key, const wchar_t* value)
{
    wchar_t text[MAX_PATH * 2] {};
    DWORD size = sizeof text;
    if (::RegGetValueW(HKEY_CLASSES_ROOT, key.c_str(), value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, text, &size)
        != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(text);
}

// Excel's previewer (its window is of a class EXCEL9, with an EXCEL7 grid in
// it) takes the mouse wheel only once its window believes it has the focus: in
// the popup, which is never active, the sheet did not move under the wheel
// though a click or a key moved it (GitHub #674). IPreviewHandler::SetFocus does
// nothing there; a posted WM_SETFOCUS to the handler's window does it, with no
// change of the real focus (the launcher keeps the keys), and it stays so
// through resizing. Measured with real wheel input: without it 0 pixels moved,
// with it the sheet scrolls. Word's and PowerPoint's need none.
void wakeWheel(HWND popup)
{
    const HWND child = popup ? ::GetWindow(popup, GW_CHILD) : nullptr;
    if (!child)
        return;
    wchar_t name[16] {};
    ::GetClassNameW(child, name, 16);
    if (::_wcsnicmp(name, L"EXCEL", 5) == 0)
        ::PostMessageW(child, WM_SETFOCUS, 0, 0);
}

// The file name of the program that serves the handler (lower case): its
// LocalServer32 ("WINWORD.EXE" -Embedding), else the surrogate its AppID
// names (prevhost.exe), else COM's own surrogate.
QString serverProgram(const QUuid& handler)
{
    const std::wstring clsid = L"CLSID\\" + handler.toString(QUuid::WithBraces).toStdWString();
    QString command = registryText(clsid + L"\\LocalServer32", nullptr);
    if (command.isEmpty()) {
        const QString appId = registryText(clsid, L"AppID");
        if (!appId.isEmpty())
            command = registryText(L"AppID\\" + appId.toStdWString(), L"DllSurrogate");
        if (command.isEmpty())
            command = u"dllhost.exe"_s;
    }
    command.remove(u'"');
    const qsizetype exe = command.indexOf(u".exe"_s, 0, Qt::CaseInsensitive);
    if (exe >= 0)
        command.truncate(exe + 4);
    command = command.mid(command.lastIndexOf(u'\\') + 1);
    return command.trimmed().toLower();
}

// The call did not reach the handler's program, or it went while in it.
bool programGone(HRESULT hr)
{
    return hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) || hr == HRESULT_FROM_WIN32(RPC_S_CALL_FAILED)
        || hr == HRESULT_FROM_WIN32(RPC_S_CALL_FAILED_DNE) || hr == RPC_E_DISCONNECTED || hr == RPC_E_SERVER_DIED
        || hr == RPC_E_SERVER_DIED_DNE || hr == CO_E_OBJNOTCONNECTED || hr == CO_E_SERVER_STOPPING;
}

const char* nameOf(PreviewHost::Failure::Step step)
{
    switch (step) {
    case PreviewHost::Failure::Starting: return "starting it";
    case PreviewHost::Failure::Making: return "making the handler";
    case PreviewHost::Failure::Giving: return "giving it the file";
    case PreviewHost::Failure::Drawing: return "drawing it";
    case PreviewHost::Failure::NoAnswer: break;
    }
    return "no answer";
}

QString programOf(HWND window)
{
    DWORD process = 0;
    ::GetWindowThreadProcessId(window, &process);
    const HANDLE handle = process ? ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process) : nullptr;
    if (!handle)
        return {};
    wchar_t path[MAX_PATH * 2] {};
    DWORD length = MAX_PATH * 2;
    const BOOL ok = ::QueryFullProcessImageNameW(handle, 0, path, &length);
    ::CloseHandle(handle);
    if (!ok)
        return {};
    const QString full = QString::fromWCharArray(path, static_cast<qsizetype>(length));
    return full.mid(full.lastIndexOf(u'\\') + 1).toLower();
}

} // namespace

// The thread, its popup and the handler in it. Shared with the thread, which
// may outlive the PreviewHost (a handler that hangs, the program exiting).
struct PreviewHost::Worker {
    using Request = PreviewHelper::Request;

    QPointer<PreviewHost> owner; // the results go to it, queued
    std::mutex mutex;
    std::optional<Request> pending; // the latest show() not taken up yet
    std::optional<RECT> moveTo;
    bool hideWanted = false;
    std::atomic<HWND> popup {nullptr};
    win32::UniqueHandle ready {::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    win32::UniqueHandle ended {::CreateEventW(nullptr, TRUE, FALSE, nullptr)}; // the thread is done, all let go

    // On the thread.
    ComPtr<IPreviewHandler> handler;
    ComPtr<Frame> frame;
    std::map<QUuid, ComPtr<IClassFactory>> factories; // kept (locked) while previews come: Word stays up
    HWND above = nullptr; // the preview window, which the popup goes just above
    bool busy = false; // inside a call to the handler: COM's loop may bring our messages meanwhile
    bool quitWanted = false; // kQuit came then
    COLORREF background = RGB(249, 249, 249);
    quint64 shownTicket = 0; // waiting for the handler's window (kWaitChild)
    int waits = 0;

    void post(UINT message)
    {
        if (const HWND hwnd = popup.load())
            ::PostMessageW(hwnd, message, 0, 0);
    }

    // To the GUI thread: how a request ended.
    void report(quint64 ticket, std::optional<Failure> why)
    {
        QPointer<PreviewHost> to;
        {
            std::lock_guard lock(mutex);
            to = owner;
        }
        if (!to)
            return;
        QMetaObject::invokeMethod(to, [to, ticket, why] {
            if (!to)
                return;
            if (why)
                to->fail(ticket, *why);
            else
                to->answered(ticket);
        }, Qt::QueuedConnection);
    }

    void unload()
    {
        const HWND hwnd = popup.load();
        ::KillTimer(hwnd, kWaitChild);
        ::KillTimer(hwnd, kWake);
        shownTicket = 0;
        if (!handler)
            return;
        busy = true;
        handler->Unload();
        if (ComPtr<IObjectWithSite> site; SUCCEEDED(handler.As(&site)))
            site->SetSite(nullptr);
        busy = false;
        handler.Reset();
    }

    void doShow()
    {
        if (busy)
            return; // a call to the handler is under way (COM's loop dispatched this): after it
        std::optional<Request> request;
        {
            std::lock_guard lock(mutex);
            request.swap(pending);
            hideWanted = false;
        }
        if (!request)
            return;
        const HWND hwnd = popup.load();
        ::KillTimer(hwnd, kIdle);
        ::ShowWindow(hwnd, SW_HIDE);
        unload();
        background = request->dark ? RGB(32, 32, 32) : RGB(249, 249, 249);
        if (const std::optional<Failure> why = start(*request, hwnd)) {
            unload();
            report(request->ticket, why);
        } else {
            // Shown once the handler's window is there (Edge's PDF handler
            // returns at once and draws a moment later): until then the
            // preview window says it is reading, not an empty box.
            shownTicket = request->ticket;
            waits = 0;
            ::SetTimer(hwnd, kWaitChild, kWaitChildMs, nullptr);
            waitChild();
        }
        // What came in meanwhile.
        quitIfAsked();
        std::lock_guard lock(mutex);
        if (pending)
            ::PostMessageW(hwnd, kShow, 0, 0);
        else if (hideWanted)
            ::PostMessageW(hwnd, kHide, 0, 0);
        else if (moveTo)
            ::PostMessageW(hwnd, kMove, 0, 0);
    }

    void waitChild()
    {
        const HWND hwnd = popup.load();
        if (!shownTicket)
            return;
        const HWND child = ::GetWindow(hwnd, GW_CHILD);
        if (!child && ++waits < kWaitChildTimes)
            return;
        ::KillTimer(hwnd, kWaitChild);
        if (child) {
            // Once now and once the handler has drawn (its window is there first, its grid a little later).
            wakeWheel(hwnd);
            ::SetTimer(hwnd, kWake, kWakeMs, nullptr);
        }
        ::ShowWindow(hwnd, SW_SHOWNA);
        report(std::exchange(shownTicket, 0), {});
    }

    // The class factory kept for the handler, else one from its program,
    // started if need be.
    HRESULT factory(const GUID& clsid, ComPtr<IClassFactory>& out)
    {
        const QUuid key(clsid);
        if (const auto at = factories.find(key); at != factories.end()) {
            out = at->second;
            return S_OK;
        }
        // Out of process, as Explorer has them: in the surrogate the handler's
        // AppID names (prevhost.exe), or the program that serves it (WINWORD.EXE);
        // never inside Win顺, where one that crashes would take it along.
        const HRESULT hr = ::CoGetClassObject(clsid, CLSCTX_LOCAL_SERVER, nullptr, IID_PPV_ARGS(&out));
        if (FAILED(hr))
            return hr;
        out->LockServer(TRUE);
        factories.emplace(key, out);
        return S_OK;
    }

    void forgetFactory(const GUID& clsid)
    {
        if (const auto at = factories.find(QUuid(clsid)); at != factories.end()) {
            busy = true;
            at->second->LockServer(FALSE); // nothing, to a program that has gone
            factories.erase(at);
            busy = false;
        }
    }

    // The file shown by its handler, or why not. A factory kept from an earlier
    // file may be of a program that has gone since (Word closed, crashed or
    // updated; prevhost.exe ended): every call to it fails from then on, so
    // it is let go and the program started afresh, once.
    std::optional<Failure> start(const Request& r, HWND hwnd)
    {
        const bool kept = factories.contains(r.handler);
        Failure::Step step = Failure::Starting;
        HRESULT hr = open(r, hwnd, step);
        if (FAILED(hr) && (kept || programGone(hr))) {
            qInfo("Preview: asking %s again, afresh (%s failed, 0x%08lX)", qUtf8Printable(serverProgram(r.handler)),
                nameOf(step), static_cast<unsigned long>(hr));
            unload();
            forgetFactory(static_cast<GUID>(r.handler));
            hr = open(r, hwnd, step);
        }
        if (FAILED(hr))
            return Failure {step, hr};
        return std::nullopt;
    }

    // One try: the handler made, given the file and told to draw it. `step`:
    // where it stopped.
    HRESULT open(const Request& r, HWND hwnd, Failure::Step& step)
    {
        busy = true;
        const auto done = qScopeGuard([this] { busy = false; });
        step = Failure::Starting;
        ComPtr<IClassFactory> source;
        HRESULT hr = factory(static_cast<GUID>(r.handler), source);
        if (FAILED(hr))
            return hr;
        step = Failure::Making;
        ComPtr<IPreviewHandler> made;
        hr = source->CreateInstance(nullptr, IID_PPV_ARGS(&made));
        if (FAILED(hr))
            return hr;
        if (!frame)
            frame.Attach(new Frame);
        if (ComPtr<IObjectWithSite> site; SUCCEEDED(made.As(&site)))
            site->SetSite(frame.Get());
        step = Failure::Giving;
        hr = initialize(made, QString(r.path).replace(u'/', u'\\').toStdWString());
        if (FAILED(hr)) {
            if (ComPtr<IObjectWithSite> site; SUCCEEDED(made.As(&site)))
                site->SetSite(nullptr);
            return hr;
        }
        // The theme's colours, for the few that take them (PowerPoint's);
        // the popup's own background is the theme's too.
        if (ComPtr<IPreviewHandlerVisuals> visuals; SUCCEEDED(made.As(&visuals))) {
            visuals->SetBackgroundColor(background);
            visuals->SetTextColor(r.dark ? RGB(243, 243, 243) : RGB(27, 27, 27));
        }
        above = r.window;
        placeOver(hwnd, r.window, &r.rect); // still hidden
        handler = made;
        // Physical pixels, the popup's client area; never empty (PowerToys'
        // handlers put off DoPreview until it is not).
        RECT client {0, 0, std::max(1L, r.rect.right - r.rect.left), std::max(1L, r.rect.bottom - r.rect.top)};
        step = Failure::Drawing;
        hr = handler->SetWindow(hwnd, &client);
        if (SUCCEEDED(hr))
            hr = handler->DoPreview();
        // Word's handler, started as another goes that showed the file at its
        // own size (the preview window's, handed to the search panel's 预览
        // tab), may lay the page out for that one's: its top cut off (GitHub
        // #224). A size it did not have makes it lay out for this one; the
        // popup is still hidden.
        if (SUCCEEDED(hr)) {
            RECT other = client;
            ++other.bottom;
            handler->SetRect(&other);
            handler->SetRect(&client);
        }
        return hr;
    }

    // Stream, file, item: whichever it takes (Word, Excel, PowerPoint and
    // Edge's PDF handler a path, the text and Adobe's PDF handlers a stream).
    static HRESULT initialize(const ComPtr<IPreviewHandler>& made, const std::wstring& path)
    {
        HRESULT hr = E_NOINTERFACE;
        if (ComPtr<IInitializeWithStream> init; SUCCEEDED(made.As(&init))) {
            ComPtr<IStream> stream;
            hr = ::SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE | STGM_FAILIFTHERE,
                FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream);
            if (SUCCEEDED(hr))
                hr = init->Initialize(stream.Get(), STGM_READ);
        }
        if (FAILED(hr)) {
            if (ComPtr<IInitializeWithFile> init; SUCCEEDED(made.As(&init)))
                hr = init->Initialize(path.c_str(), STGM_READ);
        }
        if (FAILED(hr)) {
            if (ComPtr<IInitializeWithItem> init; SUCCEEDED(made.As(&init))) {
                ComPtr<IShellItem> item;
                hr = ::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item));
                if (SUCCEEDED(hr))
                    hr = init->Initialize(item.Get(), STGM_READ);
            }
        }
        return hr;
    }

    void doMove()
    {
        if (busy)
            return; // taken up after the call (doShow)
        std::optional<RECT> rect;
        {
            std::lock_guard lock(mutex);
            rect.swap(moveTo);
        }
        const HWND hwnd = popup.load();
        if (!rect)
            return;
        placeOver(hwnd, above, &*rect);
        if (handler) {
            RECT client {0, 0, std::max(1L, rect->right - rect->left), std::max(1L, rect->bottom - rect->top)};
            busy = true;
            handler->SetRect(&client);
            busy = false;
            quitIfAsked();
        }
    }

    void doHide()
    {
        if (busy) {
            std::lock_guard lock(mutex);
            hideWanted = true;
            return;
        }
        const HWND hwnd = popup.load();
        ::ShowWindow(hwnd, SW_HIDE);
        unload();
        ::SetTimer(hwnd, kIdle, kIdleMs, nullptr);
        quitIfAsked();
    }

    void releaseFactories()
    {
        if (busy || handler)
            return;
        ::KillTimer(popup.load(), kIdle);
        busy = true;
        for (auto& [clsid, f] : factories)
            f->LockServer(FALSE);
        factories.clear();
        busy = false;
        quitIfAsked();
    }

    void quitIfAsked() // kQuit, taken up after the call it came in
    {
        if (std::exchange(quitWanted, false))
            post(kQuit);
    }

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<Worker*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (message) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE; // a click in it leaves the launcher in front
        case WM_ERASEBKGND:
            if (self) {
                RECT r;
                ::GetClientRect(hwnd, &r);
                const HBRUSH brush = ::CreateSolidBrush(self->background);
                ::FillRect(reinterpret_cast<HDC>(wParam), &r, brush);
                ::DeleteObject(brush);
                return 1;
            }
            break;
        case WM_TIMER:
            if (self && wParam == kWaitChild)
                self->waitChild();
            else if (self && wParam == kIdle)
                self->releaseFactories();
            else if (wParam == kWake) {
                ::KillTimer(hwnd, kWake);
                wakeWheel(hwnd);
            }
            return 0;
        case kShow:
            if (self)
                self->doShow();
            return 0;
        case kMove:
            if (self)
                self->doMove();
            return 0;
        case kHide:
            if (self)
                self->doHide();
            return 0;
        case kQuit:
            if (self && self->busy) {
                self->quitWanted = true; // after the call, should it ever come back (quitIfAsked)
            } else if (self) {
                self->unload();
                self->frame.Reset();
                self->releaseFactories();
                ::DestroyWindow(hwnd);
            }
            return 0;
        case WM_DESTROY:
            ::PostQuitMessage(0);
            return 0;
        default:
            break;
        }
        return ::DefWindowProcW(hwnd, message, wParam, lParam);
    }

    static void run(std::shared_ptr<Worker> self)
    {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        // Per monitor, as the rest of Win顺; the handler's window (another
        // process, often system DPI aware) is a child of it all the same.
        ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        ::SetThreadDpiHostingBehavior(DPI_HOSTING_BEHAVIOR_MIXED);
        static const ATOM atom = [] {
            WNDCLASSEXW wc {sizeof wc};
            wc.lpfnWndProc = windowProc;
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kClass;
            return ::RegisterClassExW(&wc);
        }();
        // No owner, no parent: either would join this thread's input to the
        // launcher's (see the class).
        const HWND hwnd = atom ? ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, kClass, L"",
                                     WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr)
                               : nullptr;
        if (hwnd) {
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self.get()));
            win::setWindowCorners(hwnd, true); // a page inside the preview window
            self->popup.store(hwnd);
        }
        ::SetEvent(self->ready.get());
        if (hwnd) {
            MSG msg;
            while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
                ::TranslateMessage(&msg);
                ::DispatchMessageW(&msg);
            }
        }
        self->popup.store(nullptr);
        if (SUCCEEDED(com))
            ::CoUninitialize();
        ::SetEvent(self->ended.get());
    }
};

PreviewHost::PreviewHost(PreviewHelper::Start startHelper)
    : m_startHelper(std::move(startHelper))
{
    m_watchdog.setSingleShot(true);
    connect(&m_watchdog, &QTimer::timeout, this, &PreviewHost::timedOut);
    m_helperIdle.setSingleShot(true);
    m_helperIdle.setInterval(kHelperIdle);
    connect(&m_helperIdle, &QTimer::timeout, this, &PreviewHost::dropHelper);
}

void PreviewHost::timedOut()
{
    // Still inside the handler: given up on, thread and all (a call
    // into a server that hangs cannot even be released); the next file
    // gets a new thread. Its popup goes out of sight without waiting.
    const quint64 ticket = m_waiting;
    if (const HWND hwnd = popup())
        ::ShowWindowAsync(hwnd, SW_HIDE);
    if (m_helper) {
        // It keeps a watch of its own, shorter: it never started, or hangs itself.
        const bool started = m_helper->answered();
        qWarning("Preview: its own process %s", started ? "hangs" : "did not start");
        m_helper->kill();
        dropHelper();
        if (!started) { // the handlers are this process's then, as good as that goes
            m_startHelper = {};
            m_watchdog.start(kTimeout);
            showHere(m_request);
            return;
        }
    }
    lieOver(nullptr, nullptr);
    if (m_worker) {
        {
            std::lock_guard lock(m_worker->mutex);
            m_worker->owner = nullptr;
            m_worker->pending.reset();
        }
        m_worker->post(kQuit); // taken up once (if ever) the handler returns
        m_worker.reset();
    }
    fail(ticket, {Failure::NoAnswer, 0});
}

void PreviewHost::answered(quint64 ticket)
{
    if (m_waiting != ticket)
        return;
    m_watchdog.stop();
    m_waiting = 0;
    { // it answers: an earlier time-out is forgotten
        std::lock_guard lock(g_hungMutex);
        g_hung.erase(m_handler);
    }
    emit shown(ticket);
}

void PreviewHost::fail(quint64 ticket, Failure why)
{
    if (m_waiting != ticket || ticket == 0)
        return;
    m_watchdog.stop();
    m_waiting = 0;
    m_failure = why;
    if (why.step == Failure::NoAnswer) {
        qWarning("Preview: %s did not answer in %lld s", qUtf8Printable(m_server), static_cast<long long>(kTimeout.count()));
        std::lock_guard lock(g_hungMutex);
        ++g_hung[m_handler];
    } else {
        // The kind of file, never its name.
        qWarning("Preview: %s could not show a .%s file (%s, 0x%08lX)", qUtf8Printable(m_server),
            qUtf8Printable(m_request.path.mid(m_request.path.lastIndexOf(u'.') + 1).toLower()), nameOf(why.step),
            static_cast<unsigned long>(why.error));
    }
    emit failed(ticket);
}

// Whether the next file goes to the helper's process: there already, or
// started now. Asked each time: whether one is needed depends on the desktop,
// which at logon may come after Win顺.
bool PreviewHost::useHelper()
{
    m_helperIdle.stop();
    if (m_helper)
        return true;
    m_helper = PreviewHelper::make(m_startHelper);
    if (!m_helper)
        return false;
    connect(m_helper.get(), &PreviewHelper::shown, this, [this](quint64 ticket, HWND popup) {
        m_helperPopup = popup;
        if (m_waiting != ticket) {
            if (m_waiting == 0)
                ::ShowWindowAsync(popup, SW_HIDE); // hidden meanwhile
            return;
        }
        // Over the preview from here too (placeOver): that may also have been
        // raised while the helper was at it, and only now is it watched for that.
        lieOver(m_request.window, popup);
        if (m_request.window)
            placeOver(popup, m_request.window, nullptr, SWP_ASYNCWINDOWPOS);
        answered(ticket);
    });
    connect(m_helper.get(), &PreviewHelper::failed, this, [this](quint64 ticket, int step, long error) {
        fail(ticket, {static_cast<Failure::Step>(std::clamp(step, int(Failure::Starting), int(Failure::NoAnswer))), error});
    });
    // Queued: the helper goes in it, which is not to be in its own signal.
    connect(m_helper.get(), &PreviewHelper::gone, this, [this, which = m_helper.get()] {
        if (m_helper.get() != which)
            return;
        qWarning("Preview: its own process ended");
        const bool started = m_helper->answered();
        dropHelper();
        if (started) {
            fail(m_waiting, {Failure::Starting, long(HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED))});
            return;
        }
        m_startHelper = {}; // it cannot run here: the handlers are this process's
        if (m_waiting) {
            m_watchdog.start(kTimeout);
            showHere(m_request);
        }
    }, Qt::QueuedConnection);
    return true;
}

void PreviewHost::dropHelper()
{
    m_helperIdle.stop();
    m_helper.reset();
    m_helperPopup = nullptr;
}

void PreviewHost::finish(std::chrono::milliseconds atMost)
{
    hide();
    if (!m_worker)
        return;
    {
        std::lock_guard lock(m_worker->mutex);
        m_worker->owner = nullptr;
    }
    m_worker->post(kQuit);
    ::WaitForSingleObject(m_worker->ended.get(), DWORD(atMost.count()));
    m_worker.reset();
}

PreviewHost::~PreviewHost()
{
    lieOver(nullptr, nullptr);
    if (m_worker) {
        {
            std::lock_guard lock(m_worker->mutex);
            m_worker->owner = nullptr;
        }
        m_worker->post(kQuit); // not waited for
    }
}

std::shared_ptr<PreviewHost::Worker> PreviewHost::worker()
{
    if (m_worker && m_worker->popup.load())
        return m_worker;
    auto made = std::make_shared<Worker>();
    made->owner = this;
    std::thread(&Worker::run, made).detach();
    ::WaitForSingleObject(made->ready.get(), 2000); // a window made, no more
    if (!made->popup.load())
        return nullptr;
    m_worker = made;
    return m_worker;
}

std::optional<QUuid> PreviewHost::handlerFor(const QString& path)
{
    const std::optional<QUuid> handler = registeredHandler(path);
    return handler && !givenUp(*handler) ? handler : std::nullopt;
}

bool PreviewHost::gaveUpOn(const QString& path)
{
    const std::optional<QUuid> handler = registeredHandler(path);
    return handler && givenUp(*handler);
}

void PreviewHost::tryAgain(const QString& path)
{
    if (const std::optional<QUuid> handler = registeredHandler(path)) {
        std::lock_guard lock(g_hungMutex);
        g_hung.erase(*handler);
    }
}

void PreviewHost::show(quint64 ticket, const QString& path, const QUuid& handler, int left, int top, int right,
    int bottom, HWND window, bool dark)
{
    m_request = {ticket, path, handler, RECT {left, top, right, bottom}, window, dark};
    m_waiting = ticket;
    m_handler = handler;
    m_since.start();
    m_server = serverProgram(handler);
    if (useHelper()) {
        m_watchdog.start(kTimeout + kHelperStart);
        m_helper->show(m_request);
    } else {
        m_watchdog.start(kTimeout);
        showHere(m_request);
    }
}

void PreviewHost::showHere(const PreviewHelper::Request& request)
{
    const std::shared_ptr<Worker> w = worker();
    if (!w) {
        QMetaObject::invokeMethod(this, [this, ticket = request.ticket] {
            fail(ticket, {Failure::Starting, E_OUTOFMEMORY});
        }, Qt::QueuedConnection);
        return;
    }
    {
        std::lock_guard lock(w->mutex);
        w->pending = request;
        w->moveTo.reset();
    }
    lieOver(request.window, w->popup.load());
    w->post(kShow);
}

void PreviewHost::lieOver(HWND window, HWND popup)
{
    const auto id = reinterpret_cast<UINT_PTR>(this);
    if (m_over && m_over != window)
        ::RemoveWindowSubclass(m_over, &keepPopupOver, id);
    m_over = window && ::SetWindowSubclass(window, &keepPopupOver, id, reinterpret_cast<DWORD_PTR>(popup)) ? window : nullptr;
}

void PreviewHost::move(int left, int top, int right, int bottom)
{
    if (m_helper) {
        m_request.rect = RECT {left, top, right, bottom};
        if (m_helper->answered())
            m_helper->move(m_request.rect);
        else if (m_waiting)
            m_helper->show(m_request); // still to be sent: there, then
        return;
    }
    if (!m_worker)
        return;
    {
        std::lock_guard lock(m_worker->mutex);
        if (m_worker->pending) { // not shown yet: there, when it is
            m_worker->pending->rect = RECT {left, top, right, bottom};
            return;
        }
        m_worker->moveTo = RECT {left, top, right, bottom};
    }
    m_worker->post(kMove);
}

void PreviewHost::hide()
{
    if (const HWND popup = this->popup(); popup && (m_waiting || ::IsWindowVisible(popup)))
        m_front.keep(popup);
    m_watchdog.stop();
    m_waiting = 0;
    lieOver(nullptr, nullptr);
    if (m_helper) {
        if (m_helperPopup)
            ::ShowWindowAsync(m_helperPopup, SW_HIDE);
        m_helper->hide();
        m_helperIdle.start();
        return;
    }
    if (!m_worker)
        return;
    {
        std::lock_guard lock(m_worker->mutex);
        m_worker->pending.reset();
        m_worker->moveTo.reset();
    }
    if (const HWND hwnd = m_worker->popup.load())
        ::ShowWindowAsync(hwnd, SW_HIDE); // at once, whatever the thread is doing
    m_worker->post(kHide);
}

HWND PreviewHost::popup() const
{
    return m_helper ? m_helperPopup : m_worker ? m_worker->popup.load() : nullptr;
}

std::optional<QRect> PreviewHost::visibleRect() const
{
    const HWND popup = this->popup();
    RECT rect {};
    if (!popup || !::IsWindowVisible(popup) || !::GetWindowRect(popup, &rect)) return {};
    return QRect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
}

bool PreviewHost::owns(HWND window) const
{
    if (!window || !(m_worker || m_helper))
        return false;
    const HWND popup = this->popup();
    if (popup && (window == popup || ::GetAncestor(window, GA_ROOT) == popup))
        return true;
    // A window of the handler's program in front just after a file was
    // given to it (Word, say, taking the focus as it starts): the preview's
    // too. Not later: the user's own Word window, clicked, is Word's.
    if (!m_since.isValid() || m_since.elapsed() > 8000)
        return false;
    // (The process its page is in: prevhost.exe, WINWORD.EXE…)
    const HWND page = popup ? ::GetWindow(popup, GW_CHILD) : nullptr;
    DWORD process = 0;
    DWORD pages = 0;
    ::GetWindowThreadProcessId(window, &process);
    if (page && ::GetWindowThreadProcessId(page, &pages) && process != 0 && process == pages)
        return true;
    // Before its window is there (Excel shows its own for a moment as it
    // starts): by the program's name.
    return !m_server.isEmpty() && programOf(window) == m_server;
}

} // namespace ws

#include "moc_PreviewHost.cpp"
