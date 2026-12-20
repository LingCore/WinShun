// --preview-capture-tools <folder> --overlay-latency --renderer d3d11
// [--rounds 5] (on the screen for some 40 seconds, the overlay coming and
// going): how long the hotkey takes to the overlay, by what was kept since
// the last capture. The real overlays, as the plugin makes them.
//   at once          a capture straight after another
//   kept             the graphics devices kept, the working set emptied (IdleTrim)
//   released         the devices gone, the empty one in their place
//                    (Capture::releaseOverlayGraphics): after a while without a capture
//   short of memory  that one gone too, and the graphics driver with it
// With what is held meanwhile. To be run before and after a change to what
// the capture keeps, or for how long.
#include "CapturePreview.h"
#include "Capture.h"
#include "CaptureSession.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>

#include <windows.h>
#include <pdh.h>
#include <psapi.h>

#include <algorithm>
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

PROCESS_MEMORY_COUNTERS_EX memory()
{
    PROCESS_MEMORY_COUNTERS_EX counters {};
    counters.cb = sizeof counters;
    ::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters);
    return counters;
}

// Task Manager's 专用 GPU 内存 of this process, every adapter's; empty where
// the counter is not (an old Windows, a remote session).
std::optional<double> videoMb()
{
    PDH_HQUERY query = nullptr;
    if (::PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS)
        return std::nullopt;
    const std::wstring path = L"\\GPU Process Memory(pid_" + std::to_wstring(::GetCurrentProcessId()) + L"_*)\\Dedicated Usage";
    std::optional<double> total;
    PDH_HCOUNTER counter = nullptr;
    if (::PdhAddEnglishCounterW(query, path.c_str(), 0, &counter) == ERROR_SUCCESS && ::PdhCollectQueryData(query) == ERROR_SUCCESS) {
        DWORD size = 0;
        DWORD count = 0;
        ::PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, nullptr);
        std::vector<std::byte> buffer(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (size && ::PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, items) == ERROR_SUCCESS) {
            total = 0;
            for (DWORD i = 0; i < count; ++i)
                *total += static_cast<double>(items[i].FmtValue.largeValue) / 1048576.0;
        }
    }
    ::PdhCloseQuery(query);
    return total;
}

} // namespace

int runOverlayLatency(const QStringList& args)
{
    using namespace capture;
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
        while (!ready() && clock.elapsed() < 10000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        return ready();
    };
    const auto at = args.indexOf(u"--rounds"_s);
    const int rounds = at >= 0 && at + 1 < args.size() ? std::clamp(args[at + 1].toInt(), 1, 50) : 5;

    if (qEnvironmentVariable("QT_QUICK_BACKEND") == u"software"_s) { // as preview::prepare() sets it
        note(u"nothing to measure: the software renderer has no graphics devices (--renderer d3d11)"_s);
        return 2;
    }
    QQmlApplicationEngine engine;
    Capture::Callbacks callbacks;
    callbacks.copy = [](const QImage&, const QByteArray&, const QString&, const Capture::Callbacks::Read&) {};
    int released = 0;
    bool shown = false;
    bool memoryShort = false;
    callbacks.memoryShort = [&memoryShort] { return memoryShort; };
    callbacks.graphicsReleased = [&released] { ++released; };
    callbacks.shown = [&shown] { shown = true; };
    Capture capture(&engine, std::move(callbacks));
    capture.setGraphicsKeptFor(std::chrono::hours(1));
    capture.prewarm(std::chrono::milliseconds(0));
    if (!waitFor([&] { return released > 0; })) {
        note(u"FAIL: not prewarmed"_s);
        return 4;
    }

    const auto shoot = [&]() -> std::optional<double> {
        shown = false;
        QElapsedTimer clock;
        clock.start();
        capture.trigger();
        if (!waitFor([&] { return shown; }))
            return std::nullopt;
        const double up = double(clock.nsecsElapsed()) / 1e6;
        pump(60);
        for (QWindow* window : QGuiApplication::topLevelWindows()) {
            auto* quick = qobject_cast<QQuickWindow*>(window);
            auto* session = quick && quick->isVisible() ? quick->property("session").value<CaptureSession*>() : nullptr;
            if (session) {
                session->act(static_cast<int>(CaptureSession::Action::Cancel));
                break;
            }
        }
        return waitFor([&] { return !capture.busy(); }) ? std::optional(up) : std::nullopt;
    };
    enum class Since { AtOnce, Kept, Released, ShortOfMemory };
    const auto measure = [&](Since since, const QString& name) {
        std::vector<double> times;
        double commit = 0;
        double video = 0;
        double resident = 0;
        memoryShort = since == Since::ShortOfMemory;
        const bool gone = since == Since::Released || memoryShort;
        for (int i = 0; i < rounds; ++i) {
            if (since != Since::AtOnce) {
                // The trim 1.5 s after a capture, then the devices' release.
                capture.setGraphicsKeptFor(gone ? std::chrono::milliseconds(100) : std::chrono::hours(1));
                const int before = released;
                const int wanted = gone ? 2 : 1;
                if (!shoot() || !waitFor([&] { return released >= before + wanted; })) {
                    note(u"FAIL: %1: not given back"_s.arg(name));
                    return false;
                }
                pump(400);
                commit += double(memory().PrivateUsage) / 1048576.0 / rounds;
                video += videoMb().value_or(0) / rounds;
                ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1), 0); // as IdleTrim
                pump(300);
                resident += double(memory().WorkingSetSize) / 1048576.0 / rounds;
            }
            const auto up = shoot();
            if (!up) {
                note(u"FAIL: %1: no overlay"_s.arg(name));
                return false;
            }
            times.push_back(*up);
            pump(50);
        }
        QStringList all;
        for (const double t : times)
            all.append(QString::number(t, 'f', 0));
        std::ranges::sort(times);
        note(u"%1: median %2 ms (%3)%4"_s.arg(name).arg(times[times.size() / 2], 0, 'f', 0).arg(all.join(u' '))
                .arg(since == Since::AtOnce ? QString() : u"; held meanwhile: commit %1 MB, video memory %2 MB, in memory %3 MB"_s.arg(commit, 0, 'f', 0).arg(video, 0, 'f', 0).arg(resident, 0, 'f', 0)));
        return true;
    };
    if (!shoot())
        return 4;
    return measure(Since::AtOnce, u"at once"_s) && measure(Since::Kept, u"kept"_s) && measure(Since::Released, u"released"_s)
            && measure(Since::ShortOfMemory, u"short of memory"_s)
        ? 0
        : 4;
}

} // namespace ws::captureplugin::preview
