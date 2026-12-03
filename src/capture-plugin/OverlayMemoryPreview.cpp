// --preview-capture-tools <folder> --overlay-memory: what the real overlays
// hold between captures and how fast they come back, on the real monitors.
// Prewarmed, then captured and closed (Esc) a few times: after each, once
// the drivers' memory is given back (Capture::trimOverlayGraphics), the
// process's commit and its video memory (Task Manager's 专用/共享 GPU 内存)
// are told, and the video memory must be small again. The first frame of
// every capture must be drawn at its monitor's size: an overlay shrunk
// between captures (Capture::shrinkOverlay) drawn first at its old size is
// that frame stretched over the monitor, uncloaked. A capture straight after
// another, before the trim, is timed too, and one after the devices went
// (Capture::setGraphicsKeptFor).
#include "CapturePreview.h"
#include "Capture.h"
#include "CaptureSession.h"
#include "Geometry.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHash>
#include <QMutex>
#include <QQmlApplicationEngine>
#include <QQuickWindow>

#include <windows.h>
#include <pdh.h>
#include <psapi.h>

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#pragma comment(lib, "pdh.lib")

using namespace Qt::StringLiterals;

namespace ws::captureplugin::preview {
namespace {

double commitMb()
{
    PROCESS_MEMORY_COUNTERS_EX counters {};
    counters.cb = sizeof counters;
    ::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters);
    return static_cast<double>(counters.PrivateUsage) / 1048576.0;
}

struct GpuMemory {
    double dedicated = 0;
    double shared = 0;
};

// \GPU Process Memory(pid_<this>_*), every adapter's: empty where the
// counters are not (an old Windows, a remote session).
std::optional<GpuMemory> gpuMemory()
{
    PDH_HQUERY query = nullptr;
    if (::PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS)
        return std::nullopt;
    const std::wstring instance = L"\\GPU Process Memory(pid_" + std::to_wstring(::GetCurrentProcessId()) + L"_*)\\";
    PDH_HCOUNTER dedicated = nullptr;
    PDH_HCOUNTER shared = nullptr;
    const bool added = ::PdhAddEnglishCounterW(query, (instance + L"Dedicated Usage").c_str(), 0, &dedicated) == ERROR_SUCCESS
        && ::PdhAddEnglishCounterW(query, (instance + L"Shared Usage").c_str(), 0, &shared) == ERROR_SUCCESS
        && ::PdhCollectQueryData(query) == ERROR_SUCCESS;
    const auto sum = [](PDH_HCOUNTER counter) -> std::optional<double> {
        DWORD size = 0;
        DWORD count = 0;
        ::PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, nullptr);
        if (!size)
            return std::nullopt;
        std::vector<std::byte> buffer(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (::PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, items) != ERROR_SUCCESS)
            return std::nullopt;
        double total = 0;
        for (DWORD i = 0; i < count; ++i)
            total += static_cast<double>(items[i].FmtValue.largeValue);
        return total / 1048576.0;
    };
    std::optional<GpuMemory> memory;
    if (added) {
        if (const auto d = sum(dedicated), s = sum(shared); d && s)
            memory = GpuMemory {*d, *s};
    }
    ::PdhCloseQuery(query);
    return memory;
}

} // namespace

int runOverlayMemory(const QStringList& args)
{
    using namespace capture;
    Q_UNUSED(args);
    const auto pump = [](int ms) {
        QElapsedTimer clock;
        clock.start();
        do
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        while (clock.elapsed() < ms);
    };
    const auto waitFor = [&](const std::function<bool()>& ready) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < 8000)
            pump(5);
        return ready();
    };
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        note(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    // After the trim: a little more than the devices themselves (22 MB on
    // two monitors, NVIDIA), against the 250 MB and more held before.
    constexpr double kMostDedicatedMb = 64;
    constexpr double kMostSharedMb = 16;
    const auto memory = [&](const QString& label, bool held) {
        pump(500); // the counters lag a little
        const std::optional<GpuMemory> gpu = gpuMemory();
        note(u"%1: commit %2 MB, %3"_s.arg(label).arg(commitMb(), 0, 'f', 1)
                .arg(gpu ? u"GPU dedicated %1 MB, shared %2 MB"_s.arg(gpu->dedicated, 0, 'f', 1).arg(gpu->shared, 0, 'f', 1)
                         : u"no GPU memory counters"_s));
        if (held && gpu)
            check(gpu->dedicated <= kMostDedicatedMb && gpu->shared <= kMostSharedMb,
                u"%1: the drivers' memory given back"_s.arg(label));
    };

    QQmlApplicationEngine engine;
    Capture::Callbacks callbacks;
    callbacks.copy = [](const QImage&, const QByteArray&, const QString&, const Capture::Callbacks::Read&) {};
    bool released = false;
    bool shown = false;
    callbacks.graphicsReleased = [&released] { released = true; };
    callbacks.shown = [&shown] { shown = true; };
    Capture capture(&engine, std::move(callbacks));
    memory(u"before the overlays"_s, false);
    capture.prewarm(std::chrono::milliseconds(0));
    check(waitFor([&] { return released; }), u"prewarmed, then trimmed"_s);
    memory(u"prewarmed"_s, true);

    // The size of each overlay's first frame after the hotkey, as its render
    // thread synchronizes it (the GUI thread waits then: the size is the frame's).
    QMutex sizesLock;
    QHash<QQuickWindow*, QSize> firstFrame;
    bool watching = false;
    for (QWindow* window : QGuiApplication::topLevelWindows()) {
        auto* quick = qobject_cast<QQuickWindow*>(window);
        if (!quick || !quick->property("screenModel").value<CaptureScreen*>())
            continue;
        QObject::connect(quick, &QQuickWindow::afterSynchronizing, quick, [&, quick] {
            const QMutexLocker locker(&sizesLock);
            if (watching && !firstFrame.contains(quick))
                firstFrame.insert(quick, quick->size() * quick->devicePixelRatio());
        }, Qt::DirectConnection);
    }

    const auto shoot = [&](const QString& label, bool thenTrim) {
        {
            const QMutexLocker locker(&sizesLock);
            firstFrame.clear();
            watching = true;
        }
        shown = false;
        released = false;
        QElapsedTimer clock;
        clock.start();
        capture.trigger();
        if (!waitFor([&] { return shown; })) {
            check(false, u"%1: the overlays came up"_s.arg(label));
            return false;
        }
        const qint64 up = clock.elapsed();
        pump(200);
        CaptureSession* session = nullptr;
        int overlays = 0;
        bool sized = true;
        QStringList sizes;
        for (QWindow* window : QGuiApplication::topLevelWindows()) {
            auto* quick = qobject_cast<QQuickWindow*>(window);
            auto* model = quick ? quick->property("screenModel").value<CaptureScreen*>() : nullptr;
            if (!model || !quick->isVisible())
                continue;
            session = quick->property("session").value<CaptureSession*>();
            ++overlays;
            const QSize whole = wholeBufferSize(model->rect().size(), quick->devicePixelRatio());
            const QMutexLocker locker(&sizesLock);
            const QSize first = firstFrame.value(quick);
            sizes.append(u"%1x%2"_s.arg(first.width()).arg(first.height()));
            sized = sized && first == whole;
        }
        {
            const QMutexLocker locker(&sizesLock);
            watching = false;
        }
        note(u"%1: overlay up %2 ms"_s.arg(label).arg(up));
        check(overlays > 0 && sized, u"%1: each first frame at its monitor's size (%2)"_s.arg(label, sizes.join(u", "_s)));
        if (!session) {
            check(false, u"%1: its session"_s.arg(label));
            return false;
        }
        session->act(static_cast<int>(CaptureSession::Action::Cancel));
        if (!waitFor([&] { return !capture.busy(); })) {
            check(false, u"%1: closed"_s.arg(label));
            return false;
        }
        if (thenTrim) {
            check(waitFor([&] { return released; }), u"%1: trimmed once closed"_s.arg(label));
            memory(label + u", closed and trimmed"_s, true);
        }
        return true;
    };

    for (int i = 1; i <= 3; ++i) {
        if (!shoot(u"capture %1"_s.arg(i), false) || !shoot(u"capture %1 again at once"_s.arg(i), true))
            return 4;
    }
    // Unused for long (10 minutes as the plugin runs, 2 s here): the devices
    // go too, and the next capture makes them again.
    capture.setGraphicsKeptFor(std::chrono::seconds(2));
    if (!shoot(u"capture 4"_s, true))
        return 4;
    released = false;
    check(waitFor([&] { return released; }), u"the devices let go of, unused"_s);
    memory(u"devices let go of"_s, true);
    if (!shoot(u"capture after the devices went"_s, true))
        return 4;
    return ok ? 0 : 4;
}

} // namespace ws::captureplugin::preview
