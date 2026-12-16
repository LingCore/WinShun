// How the previews wait, and what keeps a window off the screen drawing. The only file that needs Qt's private headers.
#include "Preview.h"

#include <private/qabstractanimation_p.h>
#include <private/qeventdispatcher_win_p.h>
#include <private/qwindow_p.h>

#include <QElapsedTimer>
#include <QExposeEvent>
#include <QHash>
#include <QQuickWindow>

#include <windows.h>

namespace ws::preview {

namespace {

// Processor time, in cycles, of the other threads and of the programs started: those of the job each test runs in.
quint64 workOfOthers()
{
    ULONG64 all = 0;
    ULONG64 own = 0;
    ::QueryProcessCycleTime(::GetCurrentProcess(), &all);
    ::QueryThreadCycleTime(::GetCurrentThread(), &own);
    quint64 work = all - own;
    struct : JOBOBJECT_BASIC_PROCESS_ID_LIST {
        ULONG_PTR more[63];
    } job {};
    if (::QueryInformationJobObject(nullptr, JobObjectBasicProcessIdList, &job, sizeof job, nullptr)) {
        static QHash<ULONG_PTR, HANDLE> programs;
        for (DWORD i = 0; i < job.NumberOfProcessIdsInList; ++i) {
            const ULONG_PTR id = job.ProcessIdList[i];
            if (id == ::GetCurrentProcessId())
                continue;
            if (!programs.contains(id))
                programs.insert(id, ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(id)));
            ULONG64 cycles = 0;
            if (::QueryProcessCycleTime(programs.value(id), &cycles))
                work += cycles;
        }
    }
    return work;
}
// Is something moving, or does a timer of this thread fire within `ms`?
bool changesWithin(qint64 ms)
{
    auto* dispatcher = static_cast<QEventDispatcherWin32*>(QAbstractEventDispatcher::instance());
    const auto* d = static_cast<QEventDispatcherWin32Private*>(QObjectPrivate::get(dispatcher));
    bool moving = QUnifiedTimer::instance()->runningAnimationCount() > 0;
    for (const WinTimerInfo* timer : d->timerDict) {
        if (dispatcher->remainingTime(Qt::TimerId(timer->timerId)) <= std::chrono::milliseconds(ms))
            return true;
        if (timer->obj == QUnifiedTimer::instance())
            moving = false; // QML's Timers count as animations; its own timer runs while there is nothing else
    }
    return moving;
}
} // namespace

void hurryAnimations()
{
    QUnifiedTimer::instance()->setSpeedModifier(4); // Qt has it for "reducing execution time of auto tests"
}

void turnEvents(int ms)
{
    if (!QAbstractEventDispatcher::instance()->processEvents(QEventLoop::AllEvents) && ms > 0)
        ::MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(ms), QS_ALLINPUT, MWMO_ALERTABLE | MWMO_INPUTAVAILABLE);
}

void pump(int ms)
{
    constexpr int kQuietMs = 20; // more than a frame
    constexpr quint64 kIdleCycles = 400'000; // between two looks: a tenth of a millisecond
    QElapsedTimer time;
    QElapsedTimer quiet;
    time.start();
    quiet.start();
    quint64 work = workOfOthers();
    do {
        const qint64 left = ms - time.elapsed();
        const bool handled = QAbstractEventDispatcher::instance()->processEvents(QEventLoop::AllEvents);
        const quint64 now = workOfOthers();
        if (handled || now - work > kIdleCycles) // less, too: a program has ended
            quiet.start();
        work = now;
        if (quiet.elapsed() >= kQuietMs && !changesWithin(left))
            return;
        if (!handled && left > 0)
            ::MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(std::min<qint64>(left, 5)), QS_ALLINPUT, MWMO_ALERTABLE | MWMO_INPUTAVAILABLE);
    } while (time.elapsed() < ms);
}

namespace {

void expose(QWindow* window)
{
    QWindowPrivate::get(window)->exposed = true;
    QExposeEvent event(QRect(QPoint(), window->size()));
    QCoreApplication::sendEvent(window, &event);
}

class Exposed : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        auto* window = static_cast<QWindow*>(watched);
        if (event->type() == QEvent::Resize && window->isExposed())
            QMetaObject::invokeMethod(window, [window] { expose(window); }, Qt::QueuedConnection);
        return false;
    }
};

} // namespace

void keepRendering(QQuickWindow* window)
{
    if (!window->isVisible() || window->isExposed())
        return;
    expose(window);
    if (window->property("keepsRendering").isNull()) {
        window->setProperty("keepsRendering", true);
        window->installEventFilter(new Exposed(window));
    }
}

} // namespace ws::preview
