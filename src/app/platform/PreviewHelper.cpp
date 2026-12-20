#include "PreviewHelper.h"

#include "PreviewHost.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QIODevice>
#include <QWinEventNotifier>

#include <chrono>
#include <cstring>
#include <utility>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr wchar_t kInboxClass[] = L"WinShun.PreviewAnswers"; // Win顺's end
constexpr wchar_t kHelperClass[] = L"WinShun.PreviewHelper"; // the helper's
constexpr auto kSwitch = "--preview-helper"_L1;

// Posted to the helper. Its show() is a WM_COPYDATA, as it has a path.
constexpr UINT kMove = WM_APP + 1; // the rectangle, two numbers in each of wParam and lParam
constexpr UINT kHide = WM_APP + 2;
constexpr UINT kEnd = WM_APP + 3;
// Posted to Win顺.
constexpr UINT kReady = WM_APP + 4; // lParam: the helper's window
constexpr UINT kShown = WM_APP + 5; // wParam: the ticket; lParam: the popup
constexpr UINT kFailed = WM_APP + 6; // wParam: the ticket; lParam: the step and the error
constexpr UINT kFallback = WM_APP + 7; // wParam/lParam: 128-bit GUID of the alternate handler used for the next kShown
constexpr UINT kScroll = WM_APP + 8; // wParam: PreviewHost::Scroll action (#795)

static_assert(sizeof(WPARAM) == 8 && sizeof(LPARAM) == 8 && sizeof(GUID) == 16);

constexpr ULONG_PTR kShowData = 0x57535056; // "WSPV"

// How long the handlers' programs get to let go when the helper ends. No
// longer: Win顺 may have gone for an update, which waits for the file.
constexpr auto kLetGo = 2s;

constexpr quint64 pair(long first, long second)
{
    return quint64(quint32(first)) | (quint64(quint32(second)) << 32);
}
constexpr long firstOf(quint64 both) { return long(quint32(both)); }
constexpr long secondOf(quint64 both) { return long(quint32(both >> 32)); }
static_assert(firstOf(pair(-4000, 7)) == -4000 && secondOf(pair(7, -4000)) == -4000);

HWND messageWindow(const wchar_t* name, WNDPROC proc)
{
    WNDCLASSEXW wc {sizeof wc};
    wc.lpfnWndProc = proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = name;
    ::RegisterClassExW(&wc); // there already the second time
    return ::CreateWindowExW(0, name, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
}

QByteArray packed(const PreviewHelper::Request& r)
{
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out << r.ticket << r.path << r.handler << pair(r.rect.left, r.rect.top) << pair(r.rect.right, r.rect.bottom)
        << quint64(reinterpret_cast<quintptr>(r.window)) << r.dark;
    return bytes;
}

bool unpack(const QByteArray& bytes, PreviewHelper::Request& r)
{
    QDataStream in(bytes);
    quint64 corner = 0, opposite = 0, window = 0;
    in >> r.ticket >> r.path >> r.handler >> corner >> opposite >> window >> r.dark;
    r.rect = {firstOf(corner), secondOf(corner), firstOf(opposite), secondOf(opposite)};
    r.window = reinterpret_cast<HWND>(static_cast<quintptr>(window));
    return in.status() == QDataStream::Ok;
}

// The helper's end: a PreviewHost as Win顺 has when it is not an administrator's.
struct Served {
    PreviewHost host {};
    HWND answers = nullptr;

    void hear(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message) {
        case WM_COPYDATA: {
            const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            PreviewHelper::Request r;
            if (data && data->dwData == kShowData
                && unpack(QByteArray(static_cast<const char*>(data->lpData), qsizetype(data->cbData)), r))
                host.show(r.ticket, r.path, r.handler, r.rect.left, r.rect.top, r.rect.right, r.rect.bottom, r.window, r.dark);
            break;
        }
        case kMove:
            host.move(firstOf(wParam), secondOf(wParam), firstOf(quint64(lParam)), secondOf(quint64(lParam)));
            break;
        case kScroll:
            host.scroll(static_cast<PreviewHost::Scroll>(wParam));
            break;
        case kHide:
            host.hide();
            break;
        case kEnd:
            QCoreApplication::quit();
            break;
        default:
            break;
        }
    }
};

LRESULT CALLBACK helperProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (auto* served = reinterpret_cast<Served*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        served && (message == WM_COPYDATA || message >= WM_APP)) {
        served->hear(message, wParam, lParam);
        return TRUE;
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

LRESULT CALLBACK PreviewHelper::inboxProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (auto* self = reinterpret_cast<PreviewHelper*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA)); self && message >= WM_APP) {
        self->hear(message, wParam, lParam);
        return 0;
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

std::unique_ptr<PreviewHelper> PreviewHelper::make(const Start& start)
{
    if (!start)
        return nullptr;
    const HWND inbox = messageWindow(kInboxClass, &PreviewHelper::inboxProc);
    if (!inbox)
        return nullptr;
    win32::UniqueHandle process
        = start(u"%1 %2 %3"_s.arg(kSwitch).arg(::GetCurrentProcessId()).arg(reinterpret_cast<quintptr>(inbox)));
    if (!process.valid()) {
        ::DestroyWindow(inbox);
        return nullptr;
    }
    return std::unique_ptr<PreviewHelper>(new PreviewHelper(inbox, std::move(process)));
}

PreviewHelper::PreviewHelper(HWND inbox, win32::UniqueHandle process)
    : m_inbox(inbox)
    , m_process(std::move(process))
    , m_ended(std::make_unique<QWinEventNotifier>(m_process.get()))
{
    ::SetWindowLongPtrW(m_inbox, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    for (const UINT message : {kReady, kShown, kFailed, kFallback}) // from a program with fewer rights
        ::ChangeWindowMessageFilterEx(m_inbox, message, MSGFLT_ALLOW, nullptr);
    connect(m_ended.get(), &QWinEventNotifier::activated, this, [this] {
        m_ended->setEnabled(false);
        emit gone();
    });
}

PreviewHelper::~PreviewHelper()
{
    ::DestroyWindow(m_inbox);
    if (m_window)
        ::PostMessageW(m_window, kEnd, 0, 0);
    else
        kill(); // it never got as far as listening
}

void PreviewHelper::kill()
{
    ::TerminateProcess(m_process.get(), 1);
}

bool PreviewHelper::ours(HWND window) const
{
    DWORD process = 0;
    return window && ::GetWindowThreadProcessId(window, &process) && process == ::GetProcessId(m_process.get());
}

void PreviewHelper::hear(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case kReady:
        if (const auto window = reinterpret_cast<HWND>(lParam); !m_window && ours(window)) {
            m_window = window;
            send();
        }
        break;
    case kFallback: {
        GUID guid {};
        const quint64 lo = static_cast<quint64>(wParam);
        const quint64 hi = static_cast<quint64>(lParam);
        std::memcpy(&guid, &lo, 8);
        std::memcpy(reinterpret_cast<char*>(&guid) + 8, &hi, 8);
        m_lastFallback = QUuid(guid);
        break;
    }
    case kShown: {
        const QUuid used = std::exchange(m_lastFallback, QUuid());
        if (const auto popup = reinterpret_cast<HWND>(lParam); ours(popup))
            emit shown(wParam, popup, used);
        break;
    }
    case kFailed: {
        m_lastFallback = {};
        const long packed = firstOf(quint64(lParam));
        emit failed(wParam, packed & 0xFF, unsigned((packed >> 8) & 0xFFFF), secondOf(quint64(lParam)));
        break;
    }
    default:
        break;
    }
}

void PreviewHelper::send()
{
    if (!m_window || m_request.isEmpty())
        return;
    // Its thread that listens never runs a handler, so it answers at once.
    COPYDATASTRUCT data {kShowData, DWORD(m_request.size()), m_request.data()};
    DWORD_PTR result = 0;
    ::SendMessageTimeoutW(m_window, WM_COPYDATA, reinterpret_cast<WPARAM>(m_inbox), reinterpret_cast<LPARAM>(&data),
        SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &result); // not taken: PreviewHost's watchdog
    m_request.clear();
}

void PreviewHelper::show(const Request& request)
{
    m_request = packed(request);
    send();
}

void PreviewHelper::move(const RECT& rect)
{
    if (m_window)
        ::PostMessageW(m_window, kMove, pair(rect.left, rect.top), LPARAM(pair(rect.right, rect.bottom)));
}

void PreviewHelper::scroll(int action)
{
    if (m_window)
        ::PostMessageW(m_window, kScroll, static_cast<WPARAM>(action), 0);
}

void PreviewHelper::hide()
{
    m_request.clear();
    if (m_window)
        ::PostMessageW(m_window, kHide, 0, 0);
}

int runPreviewHelper(const QStringList& arguments)
{
    const qsizetype at = arguments.indexOf(kSwitch);
    if (at < 0 || at + 2 >= arguments.size())
        return 1;
    const win32::UniqueHandle parent(::OpenProcess(SYNCHRONIZE, FALSE, arguments[at + 1].toUInt()));
    const auto answers = reinterpret_cast<HWND>(static_cast<quintptr>(arguments[at + 2].toULongLong()));
    if (!parent.valid() || !answers)
        return 2;

    Served served {.answers = answers};
    QObject::connect(&served.host, &PreviewHost::fallbackUsed, &served.host,
        [&served](const QString&, const QUuid&, const QUuid& alternate) {
            const GUID guid = static_cast<GUID>(alternate);
            quint64 lo = 0, hi = 0;
            std::memcpy(&lo, &guid, 8);
            std::memcpy(&hi, reinterpret_cast<const char*>(&guid) + 8, 8);
            ::PostMessageW(served.answers, kFallback, static_cast<WPARAM>(lo), static_cast<LPARAM>(hi));
        });
    QObject::connect(&served.host, &PreviewHost::shown, &served.host, [&served](quint64 ticket) {
        ::PostMessageW(served.answers, kShown, ticket, reinterpret_cast<LPARAM>(served.host.popup()));
    });
    QObject::connect(&served.host, &PreviewHost::failed, &served.host, [&served](quint64 ticket) {
        const PreviewHost::Failure why = served.host.failure();
        const long packed = (int(why.step) & 0xFF) | (int(why.detail & 0xFFFFu) << 8);
        ::PostMessageW(served.answers, kFailed, ticket, LPARAM(pair(packed, why.error)));
    });
    const HWND window = messageWindow(kHelperClass, helperProc);
    if (!window)
        return 3;
    ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&served));
    QWinEventNotifier parentGone(parent.get());
    QObject::connect(&parentGone, &QWinEventNotifier::activated, qApp, &QCoreApplication::quit);
    ::PostMessageW(answers, kReady, 0, reinterpret_cast<LPARAM>(window));
    QCoreApplication::exec();
    ::DestroyWindow(window);
    served.host.finish(kLetGo);
    return 0;
}

} // namespace ws

#include "moc_PreviewHelper.cpp"