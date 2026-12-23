#include "SwitchKeepAwake.h"

#include <QDebug>
#include <QTimer>

#include <windows.h>
#include <powrprof.h>

#include <utility>

namespace ws {

// The power request, made with the system required, and the display as the
// setting says. Cleared and closed with it, whichever way it goes (ended,
// replaced, Win顺 exits).
struct SwitchKeepAwake::Request {
    HANDLE handle = nullptr;

    Request() = default;
    Request(const Request&) = delete;
    Request& operator=(const Request&) = delete;
    ~Request()
    {
        if (!handle)
            return;
        ::PowerClearRequest(handle, PowerRequestSystemRequired);
        ::PowerClearRequest(handle, PowerRequestDisplayRequired);
        ::CloseHandle(handle);
    }

    // The screen kept on too, or left to Windows. False (and logged) when
    // Windows does not take it.
    bool holdScreen(bool on) const
    {
        const BOOL done = on ? ::PowerSetRequest(handle, PowerRequestDisplayRequired)
                             : ::PowerClearRequest(handle, PowerRequestDisplayRequired);
        if (!done)
            qWarning() << "SwitchKeepAwake: the screen's request" << on << ::GetLastError();
        return done;
    }

    // Null (and logged) when Windows does not take it.
    static std::unique_ptr<Request> make(bool screenOn)
    {
        static wchar_t reason[] = L"Win顺：保持唤醒"; // shown by powercfg /requests
        REASON_CONTEXT context {};
        context.Version = POWER_REQUEST_CONTEXT_VERSION;
        context.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
        context.Reason.SimpleReasonString = reason;
        auto request = std::make_unique<Request>();
        request->handle = ::PowerCreateRequest(&context);
        if (request->handle == INVALID_HANDLE_VALUE) {
            request->handle = nullptr;
            qWarning() << "SwitchKeepAwake: PowerCreateRequest failed" << ::GetLastError();
            return nullptr;
        }
        if (!::PowerSetRequest(request->handle, PowerRequestSystemRequired)) {
            qWarning() << "SwitchKeepAwake: PowerSetRequest failed" << ::GetLastError();
            return nullptr; // ~Request clears and closes
        }
        if (screenOn && !request->holdScreen(true))
            return nullptr;
        return request;
    }
};

bool SwitchKeepAwake::modernStandbyOnBattery()
{
    SYSTEM_POWER_CAPABILITIES capabilities {};
    SYSTEM_POWER_STATUS power {};
    return ::GetPwrCapabilities(&capabilities) && capabilities.AoAc && ::GetSystemPowerStatus(&power)
        && power.ACLineStatus == 0;
}

SwitchKeepAwake::SwitchKeepAwake(Clock now, std::unique_ptr<LidOverride> lid, SleepsAnyway sleepsAnyway)
    : m_now(std::move(now)), m_lid(std::move(lid)), m_sleepsAnyway(std::move(sleepsAnyway))
{
}

SwitchKeepAwake::~SwitchKeepAwake() = default; // the request, the lid and the timer go with it

QStringList SwitchKeepAwake::ids() const
{
    return {kId.toString()};
}

void SwitchKeepAwake::watch(Notify changed)
{
    m_changed = std::move(changed);
    m_timer = std::make_unique<QTimer>();
    m_timer->setSingleShot(true);
    m_timer->setTimerType(Qt::PreciseTimer); // one wake-up at the end; the coarse timer is 5 % off
    QObject::connect(m_timer.get(), &QTimer::timeout, m_timer.get(), [this] { checkEnd(); });
}

bool SwitchKeepAwake::endedLocked(const QDateTime& now)
{
    if (!m_request || !m_until.isValid() || now < m_until)
        return false;
    letGoLocked();
    return true;
}

void SwitchKeepAwake::letGoLocked()
{
    if (m_lid)
        m_lid->release();
    m_lidOutcome.reset();
    m_request.reset();
    m_until = {};
}

void SwitchKeepAwake::holdLidLocked()
{
    if (m_lid && m_lidWanted && m_request)
        m_lidOutcome = m_lid->hold();
}

SwitchState SwitchKeepAwake::stateLocked(const QDateTime& now) const
{
    SwitchState state;
    state.availability = SwitchState::Availability::Ready;
    state.on = m_request ? SwitchState::Value::On : SwitchState::Value::Off;
    state.until = m_until;
    if (m_request)
        state.note = noteOf(m_until, now);
    else if (m_lid && !m_lid->lidPresent())
        state.note = m_screenOn ? tr("电脑不睡眠、屏幕不关") : tr("电脑不睡眠，屏幕照常熄灭");
    else if (m_lid && m_lidWanted)
        state.note = m_screenOn ? tr("电脑不睡眠、屏幕不关，合盖也不睡眠") : tr("电脑不睡眠，屏幕照常熄灭，合盖也不睡眠");
    else
        state.note = m_screenOn ? tr("电脑不睡眠、屏幕不关；合盖仍会睡眠") : tr("电脑不睡眠，屏幕照常熄灭；合盖仍会睡眠");
    // Kept awake, but not as far as asked: said in red on the row.
    if (m_request && m_lidOutcome == LidOverride::Outcome::ByPolicy)
        state.error = tr("合盖仍会睡眠：合盖的动作由管理员统一设定");
    else if (m_request && m_lidOutcome == LidOverride::Outcome::Failed)
        state.error = tr("合盖仍会睡眠：Windows 没让改合盖的动作");
    else if (m_request && !m_screenOn && m_sleepsAnyway())
        state.error = tr("用电池时，熄屏一阵后这台电脑仍会睡眠");
    return state;
}

SwitchState SwitchKeepAwake::read(const QString&)
{
    const QDateTime now = m_now();
    std::lock_guard lock(m_mutex);
    endedLocked(now); // the computer slept past the end time, or the timer is late
    if (m_request && m_lid && m_lid->held())
        m_lidOutcome = m_lid->follow(); // another power plan chosen (Service tells Switches)
    return stateLocked(now);
}

SwitchWrite SwitchKeepAwake::write(const QString&, const SwitchIntent& intent)
{
    using Kind = SwitchIntent::Kind;
    SwitchWrite result;
    const QDateTime now = m_now();
    std::lock_guard lock(m_mutex);
    endedLocked(now);
    result.after = stateLocked(now);

    QDateTime until; // what this asks of the end time
    switch (intent.kind) {
    case Kind::Off:
        result.ok = true;
        if (m_request) {
            letGoLocked();
            result.wrote = true;
        }
        result.after = stateLocked(now);
        return result;
    case Kind::On: // keeps an end time already set
        until = m_until;
        break;
    case Kind::AwakeFor:
    case Kind::AwakeUntil:
        until = endOf(intent, now);
        break;
    default:
        qWarning() << "SwitchKeepAwake: not for keep awake:" << static_cast<int>(intent.kind);
        return result;
    }

    if (!m_request) {
        std::unique_ptr<Request> request = Request::make(m_screenOn);
        if (!request) {
            result.error = tr("没能保持唤醒：Windows 没有接受请求");
            return result;
        }
        m_request = std::move(request);
        result.wrote = true;
    }
    if (m_lid && !m_lid->held())
        holdLidLocked(); // new, or once more after it failed
    if (m_until != until) {
        m_until = until;
        result.wrote = true;
    }
    result.ok = true;
    result.after = stateLocked(now);
    return result;
}

void SwitchKeepAwake::written(const QString&)
{
    arm();
}

void SwitchKeepAwake::arm()
{
    if (!m_timer)
        return;
    QDateTime until;
    {
        std::lock_guard lock(m_mutex);
        if (m_request)
            until = m_until;
    }
    if (until.isValid())
        m_timer->start(msUntil(until, m_now()));
    else
        m_timer->stop();
}

void SwitchKeepAwake::checkEnd()
{
    bool ended = false;
    {
        std::lock_guard lock(m_mutex);
        ended = endedLocked(m_now());
    }
    if (ended) {
        if (m_timer)
            m_timer->stop();
        if (m_changed)
            m_changed(kId.toString());
        return;
    }
    arm(); // early (a timer that fired before the wall clock got there): once more
}

void SwitchKeepAwake::configure(const QJsonObject& settings)
{
    const bool lidWanted = settings.value(kLidSetting).toBool(false);
    const bool screenOn = settings.value(kScreenSetting).toBool(true);
    const bool onStart = settings.value(kOnStartSetting).toBool(false);
    bool changed = false;
    {
        std::lock_guard lock(m_mutex);
        const bool first = !std::exchange(m_configured, true);
        const bool lidChanged = lidWanted != std::exchange(m_lidWanted, lidWanted);
        const bool screenChanged = screenOn != std::exchange(m_screenOn, screenOn);
        const bool hadRequest = m_request != nullptr;
        bool started = false;
        if (first && onStart && !m_request) {
            if (std::unique_ptr<Request> request = Request::make(m_screenOn)) {
                m_request = std::move(request);
                holdLidLocked();
                started = true;
            }
        }
        if (hadRequest && screenChanged)
            m_request->holdScreen(screenOn);
        if (hadRequest && lidChanged) {
            if (lidWanted)
                holdLidLocked();
            else {
                if (m_lid)
                    m_lid->release();
                m_lidOutcome.reset();
            }
        }
        changed = started || lidChanged || screenChanged;
    }
    if (changed && m_changed)
        m_changed(kId.toString()); // the state or the note (screen / lid) changed
}

void SwitchKeepAwake::close()
{
    std::lock_guard lock(m_mutex);
    letGoLocked(); // Win顺 is exiting: the computer may sleep again, and the lid does what it did
}

bool SwitchKeepAwake::held() const
{
    std::lock_guard lock(m_mutex);
    return m_request != nullptr;
}

bool SwitchKeepAwake::timerActive() const
{
    return m_timer && m_timer->isActive();
}

bool SwitchKeepAwake::lidHeld() const
{
    std::lock_guard lock(m_mutex);
    return m_lid && m_lid->held();
}

} // namespace ws
