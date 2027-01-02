#include "Clock.h"

#include "DiagnosticLog.h"
#include "OwnInput.h"
#include "Planner.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QOperatingSystemVersion>
#include <QPointer>
#include <QScopeGuard>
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

bool hasClassicTaskbarClock()
{
    const HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray)
        return false;
    const HWND notify = FindWindowExW(tray, nullptr, L"TrayNotifyWnd", nullptr);
    if (!notify)
        return false;
    const HWND clock = FindWindowExW(notify, nullptr, L"TrayClockWClass", nullptr);
    return clock && IsWindowVisible(clock);
}

bool hasOtherStyler()
{
    const auto list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE)
        return true;
    PROCESSENTRY32W item {};
    item.dwSize = sizeof(item);
    bool conflict = false;
    // TranslucentTB and ExplorerBlurMica only style the taskbar background, not
    // DateTimeIconContent. Only Windhawk may directly hook the clock itself.
    for (BOOL ok = Process32FirstW(list, &item); ok; ok = Process32NextW(list, &item)) {
        if (!_wcsicmp(item.szExeFile, L"Windhawk.exe")) {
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
    const auto rootDir = base + u"/clock"_s;
    const auto dir = rootDir + u'/' + QString::fromLatin1(id);
    const auto target = dir + u'/' + name;
    if (!QDir().mkpath(dir))
        return {};
    // Best-effort cleanup of stale cached copies from earlier plugin versions
    // (never recursive: delete only the known DLL and empty hash folder).
    QDir clockCache(rootDir);
    const auto currentId = QString::fromLatin1(id);
    for (const auto& entry : clockCache.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (entry == currentId)
            continue;
        QFile::remove(clockCache.filePath(entry + u'/' + name));
        clockCache.rmdir(entry);
    }
    if (!QFile::exists(target) && !QFile::copy(source, target))
        return {};
    return digest(target) == id ? QDir::toNativeSeparators(target) : QString();
}

link::ConnectOutcome connectClock(DWORD pid)
{
    if (!pid)
        return {HRESULT_FROM_WIN32(ERROR_NOT_READY), false, 0};
    if (endpoint(pid))
        return {S_OK, false, 0};
    if (hasClassicTaskbarClock())
        return {HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), false, 0};
    if (hasOtherStyler())
        return {HRESULT_FROM_WIN32(ERROR_BUSY), false, 0};
    const auto path = extension().toStdWString();
    if (path.empty())
        return {HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), false, 0};
    const auto xaml = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!xaml)
        return {HRESULT_FROM_WIN32(GetLastError()), false, 0};
    const auto freeXaml = qScopeGuard([xaml] { FreeLibrary(xaml); });
    const auto initialize
        = reinterpret_cast<decltype(&InitializeXamlDiagnosticsEx)>(GetProcAddress(xaml, "InitializeXamlDiagnosticsEx"));
    if (!initialize)
        return {E_NOTIMPL, false, 0};
    HRESULT result = E_FAIL;
    bool touched = false;
    // Each XAML island has its own diagnostics endpoint. Only the site on
    // the primary taskbar's UI thread publishes a clock receiver. Scan up to 16
    // slots because multi-monitor setups and shell extensions can create
    // additional XAML islands before the taskbar.
    for (int index = 1; index <= 16 && taskbarProcess() == pid; ++index) {
        if (endpoint(pid))
            return {S_OK, touched, index};
        const auto name = L"VisualDiagConnection" + std::to_wstring(index);
        touched = true;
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
            if (endpoint(pid))
                return {S_OK, touched, index};
        }
        if (result == E_ACCESSDENIED)
            break;
    }
    return {endpoint(pid) ? S_OK : FAILED(result) ? result : HRESULT_FROM_WIN32(ERROR_NOT_FOUND), touched, 0};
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

Clock::Clock(Hooks h)
    : hooks(std::move(h))
{
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    connect(&timer, &QTimer::timeout, this, &Clock::tick);
    hoverTimer.setSingleShot(true);
    hoverTimer.setInterval(75);
    connect(&hoverTimer, &QTimer::timeout, this, [this] {
        if (hovering)
            emit approached();
    });
}

Clock::~Clock()
{
    clear();
    if (sender)
        DestroyWindow(sender);
}

void Clock::stop()
{
    clear();
}

void Clock::clear(bool notifyReceiver)
{
    timer.stop();
    hoverTimer.stop();
    hovering = false;
    activeLogged = false;
    if (notifyReceiver && receiver) {
        if (hooks.send)
            hooks.send(sender, receiver, nullptr);
        else if (processOf(receiver) == shell)
            send(sender, receiver, nullptr);
    }
    receiver = nullptr;
    unavailableSince.reset();
    watchdog.reset();
    lastRefreshIntervalMs = 0;
}

DWORD Clock::currentShell() const
{
    return hooks.taskbarProcess ? hooks.taskbarProcess() : taskbarProcess();
}

HWND Clock::currentEndpoint(DWORD pid) const
{
    return hooks.endpoint ? hooks.endpoint(pid) : endpoint(pid);
}

ULONGLONG Clock::currentTimeMs() const
{
    return hooks.now ? hooks.now() : GetTickCount64();
}

void Clock::apply(QVariantMap settings)
{
    prefs = std::move(settings);
    if (!prefs.value(u"enabled"_s).toBool()) {
        clear();
        rescanPending = false;
        guard.onUserApplied(false);
        report({});
        return;
    }
    guard.onUserApplied(true);
    rescanPending = false;
    if (!sender) {
        WNDCLASSW wc {};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = receive;
        wc.lpszClassName = link::sender;
        RegisterClassW(&wc);
        // A hidden top-level window rather than HWND_MESSAGE: message-only windows
        // never receive TaskbarCreated, WM_TIMECHANGE or WM_POWERBROADCAST.
        sender = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, link::sender, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
            nullptr, wc.hInstance, this);
        if (sender) {
            taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
            const UINT allowed[]
                = {taskbarCreated, link::clicked, link::status, link::tipStatus, link::approach, link::layoutInfo};
            for (const UINT message : allowed) {
                if (message)
                    ChangeWindowMessageFilterEx(sender, message, MSGFLT_ALLOW, nullptr);
            }
        }
    }
    tick();
}

void Clock::handleTaskbarCreated()
{
    diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"taskbar-created"_s}});
    if (!prefs.value(u"enabled"_s).toBool())
        return;
    if (!guard.onTaskbarCreated())
        return;
    if (starting) {
        rescanPending = true;
        return;
    }
    const DWORD pid = currentShell();
    const HWND ep = pid ? currentEndpoint(pid) : nullptr;
    if (pid != shell || !ep || ep != receiver)
        clear(false);
    timer.start(hooks.taskbarSettleMs);
}

void Clock::report(const QString& reason, HRESULT code, const char* phase)
{
    if (issue == reason)
        return;
    issue = reason;
    if (!issue.isEmpty()) {
        qWarning("calendar: native clock %s (0x%08lx)", phase, static_cast<unsigned long>(code));
        diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"native"_s}, {u"phase"_s, QString::fromLatin1(phase)},
            {u"code"_s, int(code)}, {u"fallback"_s, true}});
    }
    emit availability(issue);
}

void Clock::nativeStatus(WPARAM packed, HRESULT hr)
{
    watchdog.acked();
    const auto count = LOWORD(packed);
    if (count) {
        unavailableSince.reset();
        if (!activeLogged) {
            activeLogged = true;
            diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"active"_s}, {u"count"_s, int(count)}});
        }
        report({});
        return;
    }
    // Reusing a resident receiver skips connectClock entirely. Measure the
    // outage from its first negative reply, independently of crash protection.
    activeLogged = false;
    const auto now = currentTimeMs();
    const char* phase = "status";
    QString reason;
    switch (static_cast<link::Stage>(HIWORD(packed))) {
    case link::Stage::Subscribe:
        phase = "subscribe";
        reason = tr("无法监听任务栏时钟");
        break;
    case link::Stage::Find:
        phase = "find";
        reason = FAILED(hr) ? tr("读取任务栏时钟出错") : tr("未找到时钟，请确认任务栏已显示时间");
        break;
    case link::Stage::Detached:
        phase = "detached";
        reason = tr("时钟控件尚未就绪");
        break;
    case link::Stage::Apply:
        phase = "apply";
        reason = tr("无法应用时钟样式");
        break;
    default:
        reason = tr("任务栏时钟不可用");
        break;
    }
    if (!unavailableSince) {
        unavailableSince = now;
        if (FAILED(hr) && hr != E_PENDING)
            diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"retry"_s}, {u"phase"_s, QString::fromLatin1(phase)},
                {u"code"_s, int(hr)}});
    }
    // A retry may still be in flight at the end of the normal grace period.
    if (now - *unavailableSince < (hr == E_PENDING ? 10000u : 5000u)) {
        if (!timer.isActive() || timer.remainingTime() > 1000)
            timer.start(1000);
        return;
    }
    if (FAILED(hr))
        reason += u" (0x%1)"_s.arg(QString::number(ULONG(hr), 16).rightJustified(8, u'0').toUpper());
    report(tr("%1。可搜索 cal 打开日历。请尝试重启 Windows 资源管理器，若仍异常，请到设置 › 常规 › 诊断日志导出 WinShun-diagnostics.zip。").arg(reason),
        hr, phase);
}

void Clock::tick()
{
    if (starting || guard.blocked || !prefs.value(u"enabled"_s).toBool())
        return;
    if (!sender || QOperatingSystemVersion::current().microVersion() < 22621) {
        report(tr("原生时钟需要 Windows 11 22H2 或更高版本，可搜索 cal 打开日历。"), E_NOTIMPL);
        return;
    }
    const auto pid = currentShell();
    if (!pid) {
        clear(false);
        timer.start(3000);
        return;
    }
    const auto now = currentTimeMs();
    if (shell && shell != pid) {
        if (!guard.onShellChanged(now)) {
            clear(false);
            shell = pid;
            report(tr("任务栏刚刚重启，已保留系统时钟。可搜索 cal 打开日历。"), E_ABORT);
            return;
        }
        clear(false);
    }
    shell = pid;
    const auto ep = currentEndpoint(pid);
    if (receiver && receiver != ep)
        clear(false);
    receiver = ep;
    if (!receiver) {
        starting = true;
        guard.startedAt = now;
        activeLogged = false;
        auto connectFn = hooks.connect;
        QThreadPool::globalInstance()->start([self = QPointer<Clock>(this), pid, connectFn = std::move(connectFn)] {
            link::ConnectOutcome out;
            try {
                out = connectFn ? connectFn(pid) : connectClock(pid);
            } catch (...) {
                out = {E_FAIL, false, 0};
            }
            QMetaObject::invokeMethod(
                qApp,
                [self, pid, out] {
                    if (!self)
                        return;
                    self->starting = false;
                    if (!self->prefs.value(u"enabled"_s).toBool()) {
                        self->rescanPending = false;
                        return;
                    }
                    if (self->rescanPending) {
                        self->rescanPending = false;
                        if (out.touchedShell && pid == self->shell)
                            self->guard.touchedLastShell = true;
                        self->timer.start(self->hooks.taskbarSettleMs);
                        return;
                    }
                    const HWND ep = self->currentEndpoint(self->shell);
                    const HRESULT hr = FAILED(out.hr) ? out.hr : ep ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                    if (FAILED(hr)) {
                        const int delay = self->guard.onConnectFailed(hr, out.touchedShell);
                        if (delay > 0) {
                            const int waitMs = self->hooks.retryDelayMs
                                ? self->hooks.retryDelayMs(self->guard.transientRetries - 1)
                                : delay;
                            diagnostics::record(u"calendar-clock"_s,
                                {{u"stage"_s, u"retry"_s}, {u"code"_s, int(hr)},
                                    {u"attempt"_s, self->guard.transientRetries}, {u"wait_ms"_s, waitMs}});
                            self->timer.start(waitMs);
                            return;
                        }
                        const QString message = hr == HRESULT_FROM_WIN32(ERROR_BUSY)
                            ? tr("其他工具正在调整任务栏，已保留系统时钟。可搜索 cal 打开日历。")
                            : hr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)
                            ? tr("当前为经典样式任务栏，原生时钟仅支持 Windows 11 任务栏。可搜索 cal 打开日历。")
                            : tr("系统时钟未改动，可搜索 cal 打开日历。请导出 WinShun-diagnostics.zip（%1）")
                                  .arg(QString::number(ULONG(hr), 16));
                        self->report(message, hr);
                        return;
                    }
                    self->guard.onConnected(out.touchedShell);
                    diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"connected"_s}, {u"slot"_s, out.slot}});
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
    face.align = prefs.value(u"align"_s).toInt();
    if (time.isEmpty() || time.size() >= 96 || date.size() >= 96) {
        clear();
        report(tr("时钟文字过长或为空，请缩短格式。"), E_INVALIDARG);
        return;
    }
    time.toWCharArray(face.time);
    date.toWCharArray(face.date);
    const bool delivered = hooks.send ? hooks.send(sender, receiver, &face) : send(sender, receiver, &face);
    if (watchdog.timedOut(now) || !delivered) {
        clear();
        report(tr("任务栏未响应，保留系统时钟并稍后重试。"), HRESULT_FROM_WIN32(ERROR_TIMEOUT), "timeout");
        timer.start(5000);
        return;
    }
    watchdog.sent(now);
    const int interval = Planner::clockRefreshIntervalMs(top, bottom);
    lastRefreshIntervalMs = interval;
    timer.start(interval - int(current.toMSecsSinceEpoch() % interval));
}

bool Clock::underPointer() const
{
    return hovering;
}

LRESULT CALLBACK Clock::receive(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(
            w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto self = reinterpret_cast<Clock*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (self) {
        if (self->taskbarCreated && msg == self->taskbarCreated) {
            QMetaObject::invokeMethod(self, [self] { self->handleTaskbarCreated(); }, Qt::QueuedConnection);
            return 0;
        }
        if (msg == WM_POWERBROADCAST && wp == PBT_APMSUSPEND) {
            self->watchdog.reset();
            return TRUE;
        }
        if (msg == WM_TIMECHANGE || (msg == WM_POWERBROADCAST && wp == PBT_APMRESUMEAUTOMATIC)) {
            self->watchdog.reset();
            QMetaObject::invokeMethod(
                self,
                [self] {
                    emit self->systemTimeChanged();
                    self->tick();
                },
                Qt::QueuedConnection);
            return msg == WM_POWERBROADCAST ? TRUE : 0;
        }
    }
    if (self && self->receiver) {
        if (msg == link::approach) {
            const bool inside = wp != 0;
            if (inside && !self->hoverSeen) {
                diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"first-hover"_s}});
                self->hoverSeen = true;
            }
            QMetaObject::invokeMethod(
                self,
                [self, inside] {
                    self->hovering = inside;
                    if (inside)
                        self->hoverTimer.start();
                    else
                        self->hoverTimer.stop();
                },
                Qt::QueuedConnection);
            return 0;
        }
        if (msg == link::clicked) {
            QMetaObject::invokeMethod(
                self,
                [self, wp] {
                    if (wp > static_cast<WPARAM>(link::Gesture::NotificationCenter))
                        return;
                    diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"gesture"_s}, {u"kind"_s, int(wp)}});
                    const auto kind = static_cast<link::Gesture>(wp);
                    if (kind == link::Gesture::NotificationCenter) {
                        emit self->notificationCenterRequested();
                        const WORD winScan = static_cast<WORD>(MapVirtualKeyW(VK_LWIN, MAPVK_VK_TO_VSC));
                        const WORD nScan = static_cast<WORD>(MapVirtualKeyW('N', MAPVK_VK_TO_VSC));
                        INPUT keys[4] {};
                        keys[0].type = keys[1].type = keys[2].type = keys[3].type = INPUT_KEYBOARD;
                        keys[0].ki = {VK_LWIN, winScan, KEYEVENTF_EXTENDEDKEY, 0, ws::kOwnInput};
                        keys[1].ki = {'N', nScan, 0, 0, ws::kOwnInput};
                        keys[2].ki = {'N', nScan, KEYEVENTF_KEYUP, 0, ws::kOwnInput};
                        keys[3].ki = {VK_LWIN, winScan, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP, 0, ws::kOwnInput};
                        SendInput(4, keys, sizeof(INPUT));
                        return;
                    }
                    emit self->pressed(kind == link::Gesture::Context);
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
        if (msg == link::layoutInfo) {
            const bool vertical = (wp & 1u) != 0;
            const bool hasDate = (wp & 2u) != 0;
            const int xamlW = int((wp >> 2) & 0x3FFFu);
            const int xamlH = int((wp >> 16) & 0x3FFFu);
            const int surfaceW = int(lp & 0xFFFF);
            const int surfaceH = int((lp >> 16) & 0xFFFF);
            diagnostics::record(u"calendar-clock"_s,
                {{u"stage"_s, u"layout"_s}, {u"vertical"_s, vertical}, {u"has_date"_s, hasDate}, {u"xaml_w"_s, xamlW},
                    {u"xaml_h"_s, xamlH}, {u"surface_w"_s, surfaceW}, {u"surface_h"_s, surfaceH}});
            return 0;
        }
        if (msg == link::status) {
            self->nativeStatus(wp, HRESULT(lp));
            return 0;
        }
    }
    return DefWindowProcW(w, msg, wp, lp);
}
} // namespace ws::calendar
