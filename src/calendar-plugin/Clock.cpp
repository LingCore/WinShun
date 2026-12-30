#include "Clock.h"

#include "DiagnosticLog.h"
#include "Planner.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QOperatingSystemVersion>
#include <QPointer>
#include <QStandardPaths>
#include <QThreadPool>
#include <tlhelp32.h>
#include <ole2.h>
#include <xamlOM.h>
#include <thread>

using namespace Qt::StringLiterals;
namespace ws::calendar {
namespace {
DWORD processOf(HWND w)
{
    DWORD id = 0;
    if (w)
        GetWindowThreadProcessId(w, &id);
    return id;
}

// Only the current desktop's actual shell, never an arbitrary window or
// process supplied by a command, plugin setting or other caller.
DWORD taskbarProcess()
{
    const auto pid = processOf(GetShellWindow());
    if (!pid || pid != processOf(FindWindowW(L"Shell_TrayWnd", nullptr)))
        return 0;
    return pid;
}

HWND endpoint(DWORD pid)
{
    HWND w = FindWindowExW(HWND_MESSAGE, nullptr, link::receiver, nullptr);
    return w && processOf(w) == pid ? w : nullptr;
}

bool hasOtherStyler()
{
    const auto list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE)
        return true;
    PROCESSENTRY32W item {};
    item.dwSize = sizeof(item);
    bool conflict = false;
    for (BOOL ok = Process32FirstW(list, &item); ok; ok = Process32NextW(list, &item)) {
        if (!_wcsicmp(item.szExeFile, L"TranslucentTB.exe") || !_wcsicmp(item.szExeFile, L"Windhawk.exe")
            || !_wcsicmp(item.szExeFile, L"ExplorerBlurMica.exe")) {
            conflict = true;
            break;
        }
    }
    CloseHandle(list);
    return conflict;
}

// Explorer holds the XAML extension until sign-out. Keep it off the plugin
// update path and verify the cached copy against the shipped module.
QString extension()
{
    const QString name = u"WinShunCalendarFace.dll"_s;
    const auto source = QCoreApplication::applicationDirPath() + u'/' + name;
    const auto digest = [](const QString& path) {
        QFile file(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
            return QByteArray();
        return hash.result().toHex();
    };
    const auto id = digest(source);
    const auto base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (id.isEmpty() || base.isEmpty())
        return {};
    const auto dir = base + u"/clock/"_s + QString::fromLatin1(id);
    const auto target = dir + u'/' + name;
    if (!QDir().mkpath(dir))
        return {};
    if (!QFile::exists(target) && !QFile::copy(source, target))
        return {};
    return digest(target) == id ? QDir::toNativeSeparators(target) : QString();
}

HRESULT connectClock()
{
    const DWORD pid = taskbarProcess();
    if (!pid)
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);
    if (endpoint(pid))
        return S_OK;
    if (hasOtherStyler())
        return HRESULT_FROM_WIN32(ERROR_BUSY);
    const auto path = extension().toStdWString();
    if (path.empty())
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    const auto xaml = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!xaml)
        return HRESULT_FROM_WIN32(GetLastError());
    const auto initialize
        = reinterpret_cast<decltype(&InitializeXamlDiagnosticsEx)>(GetProcAddress(xaml, "InitializeXamlDiagnosticsEx"));
    if (!initialize)
        return E_NOTIMPL;
    HRESULT result = E_FAIL;
    // Each XAML island has its own diagnostics endpoint. Only the site on
    // the primary taskbar's UI thread publishes a clock receiver.
    for (int index = 1; index <= 8 && taskbarProcess() == pid; ++index) {
        if (endpoint(pid))
            return S_OK;
        const auto name = L"VisualDiagConnection" + std::to_wstring(index);
        std::jthread([&]() noexcept {
            try {
                result = initialize(name.c_str(), pid, nullptr, path.c_str(), link::clockClass, nullptr);
            } catch (...) {
                result = E_FAIL;
            }
        }).join();
        if (SUCCEEDED(result)) {
            for (int n = 0; n < 10 && !endpoint(pid); ++n)
                Sleep(30);
        }
        if (result == E_ACCESSDENIED)
            break;
    }
    return endpoint(pid) ? S_OK : FAILED(result) ? result : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

bool send(HWND from, HWND to, link::Face* face)
{
    COPYDATASTRUCT message {link::format, face ? DWORD(sizeof(*face)) : 0, face};
    DWORD_PTR answer {};
    return SendMessageTimeoutW(to, WM_COPYDATA, reinterpret_cast<WPARAM>(from), reinterpret_cast<LPARAM>(&message),
               SMTO_ABORTIFHUNG | SMTO_BLOCK, 100, &answer)
        && answer;
}
} // namespace

Clock::Clock()
{
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    connect(&timer, &QTimer::timeout, this, &Clock::tick);
}

Clock::~Clock()
{
    clear();
    if (sender)
        DestroyWindow(sender);
}

void Clock::clear()
{
    timer.stop();
    if (receiver && processOf(receiver) == shell)
        send(sender, receiver, nullptr);
    receiver = nullptr;
    acknowledged = 0;
}

void Clock::apply(QVariantMap settings)
{
    prefs = std::move(settings);
    if (!prefs.value(u"enabled"_s).toBool()) {
        clear();
        blocked = false;
        report({});
        return;
    }
    if (!sender) {
        WNDCLASSW wc {};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = receive;
        wc.lpszClassName = link::sender;
        RegisterClassW(&wc);
        sender = CreateWindowExW(0, link::sender, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
    }
    tick();
}

void Clock::report(const QString& reason, HRESULT code)
{
    if (issue == reason)
        return;
    issue = reason;
    if (!issue.isEmpty()) {
        qWarning("calendar: native clock unavailable (0x%08lx)", static_cast<unsigned long>(code));
        diagnostics::record(
            u"calendar-clock"_s, {{u"stage"_s, u"native"_s}, {u"code"_s, int(code)}, {u"fallback"_s, true}});
    }
    emit availability(issue);
}

void Clock::tick()
{
    if (starting || blocked || !prefs.value(u"enabled"_s).toBool())
        return;
    if (!sender || QOperatingSystemVersion::current().microVersion() < 22621) {
        report(tr("原生时钟需要 Windows 11 22H2 或更高版本，可搜索 cal 打开日历。"), E_NOTIMPL);
        return;
    }
    const auto pid = taskbarProcess();
    if (!pid) {
        clear();
        timer.start(3000);
        return;
    }
    const auto now = GetTickCount64();
    if (shell && shell != pid && started && now - started < 60000) {
        clear();
        blocked = true;
        report(tr("任务栏刚刚重启，已保留系统时钟。可搜索 cal 打开日历。"), E_ABORT);
        return;
    }
    shell = pid;
    receiver = endpoint(pid);
    if (!receiver) {
        starting = true;
        started = now;
        QThreadPool::globalInstance()->start([self = QPointer<Clock>(this)] {
            HRESULT hr = E_FAIL;
            try {
                hr = connectClock();
            } catch (...) {
                hr = E_FAIL;
            }
            QMetaObject::invokeMethod(
                qApp,
                [self, hr] {
                    if (!self)
                        return;
                    self->starting = false;
                    if (!self->prefs.value(u"enabled"_s).toBool())
                        return;
                    if (FAILED(hr) || !endpoint(self->shell)) {
                        self->blocked = true;
                        self->report(hr == HRESULT_FROM_WIN32(ERROR_BUSY)
                                ? tr("其他工具正在调整任务栏，已保留系统时钟。可搜索 cal 打开日历。")
                                : tr("系统时钟未改动，可搜索 cal 打开日历。请导出 WinShun-diagnostics.zip（%1）")
                                      .arg(QString::number(ULONG(hr), 16)),
                            hr);
                        return;
                    }
                    self->tick();
                },
                Qt::QueuedConnection);
        });
        return;
    }
    const auto current = QDateTime::currentDateTime();
    const auto top = prefs.value(u"top"_s).toString(), bottom = prefs.value(u"bottom"_s).toString();
    link::Face face;
    const auto time = Planner::clockText(current, top), date = Planner::clockText(current, bottom);
    face.font = prefs.value(u"font"_s).toInt();
    face.tone = prefs.value(u"tone"_s).toInt();
    if (time.isEmpty() || time.size() >= 96 || date.size() >= 96) {
        clear();
        report(tr("时钟文字过长或为空，请缩短格式。"), E_INVALIDARG);
        return;
    }
    time.toWCharArray(face.time);
    date.toWCharArray(face.date);
    if (!send(sender, receiver, &face) || (acknowledged && now - acknowledged > 10000)) {
        clear();
        report(tr("任务栏未响应，保留系统时钟并稍后重试。"), HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        timer.start(5000);
        return;
    }
    if (!acknowledged)
        acknowledged = now;
    const int interval = (top + bottom).contains(u's') ? 1000 : 30000;
    timer.start(interval - int(current.toMSecsSinceEpoch() % interval));
}

bool Clock::underPointer() const
{
    POINT point {};
    GetCursorPos(&point);
    const auto root = GetAncestor(WindowFromPoint(point), GA_ROOT);
    return root && (link::named(root, L"Shell_TrayWnd") || link::named(root, L"Shell_SecondaryTrayWnd"));
}

LRESULT CALLBACK Clock::receive(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(
            w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto self = reinterpret_cast<Clock*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (self && self->receiver) {
        if (msg == link::approach) {
            if (!self->hoverSeen) {
                diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"first-hover"_s}});
                self->hoverSeen = true;
            }
            QMetaObject::invokeMethod(self, [self] { emit self->approached(); }, Qt::QueuedConnection);
            return 0;
        }
        if (msg == link::clicked) {
            QMetaObject::invokeMethod(
                self,
                [self, wp] {
                    if (wp > static_cast<WPARAM>(link::Gesture::DoubleTap))
                        return;
                    diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"gesture"_s}, {u"kind"_s, int(wp)}});
                    emit self->pressed(static_cast<link::Gesture>(wp) == link::Gesture::Context);
                },
                Qt::QueuedConnection);
            return 0;
        }
        if (msg == link::tipStatus) {
            const auto stage = wp == 3 ? u"flyout-closed"_s
                : wp == 2              ? u"popup-closed"_s
                : wp == 1              ? u"popup-collapsed"_s
                                       : u"tooltip-property"_s;
            diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, stage}, {u"ok"_s, lp != 0}});
            return 0;
        }
        if (msg == link::status) {
            self->acknowledged = GetTickCount64();
            if (wp)
                self->report({});
            else if (self->acknowledged - self->started > 5000)
                self->report(tr("未识别系统时钟，已保留原样。可搜索 cal 打开日历。"), HRESULT(lp));
            return 0;
        }
    }
    return DefWindowProcW(w, msg, wp, lp);
}
} // namespace ws::calendar
