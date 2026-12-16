#include "IdleOpenProbe.h"

#include "App.h"
#include "DialogBar.h"
#include "IndexService.h"
#include "Launcher.h"
#include "platform/HardFaults.h"
#include "platform/HotPages.h"
#include "platform/IdleTrim.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickWindow>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <utility>
#include <vector>

#include <windows.h>
#include <dwmapi.h>
#include <psapi.h>

using namespace Qt::StringLiterals;

namespace ws::preview {

// --probe-runtime <folder> --idle-open-check [--with-clipboard] [--with-dialog-bar] [--renderer d3d11]
//     [--idle-open-index <folder;folder>] [--idle-open-query <text>]
//     [--idle-open-start-list opened|modified] [--idle-open-cycles 8]
//     [--idle-open-after-use 3000] [--idle-open-rest 0] [--idle-open-pressure <folder>]
//     [--idle-open-taken] [--idle-open-no-hold] [--idle-open-kept <MB>]
//     [--idle-open-memory-load <percent>]
// The production App beside the Win顺 that runs, its windows opened the way a
// hotkey opens them (beginTrigger, then the toggle), each opening timed from
// that call until the window is there to be seen (uncloaked after its first
// frame), with the page faults it took and the memory held just before.
// First of all, once the memory was given back for the first time since the
// start (waited for):
//   first    each window's first opening
// Then each cycle, for the launcher and then the clipboard: opened once and
// closed (in use), then
//   idle     after IdleTrim gave the memory back by itself (`trimmed`; waited
//            for: --idle-open-after-use after the last use instead of 20 s,
//            so that many openings can be timed), or found too little to;
//            then left alone for --idle-open-rest more. With
//            --idle-open-pressure, Windows is then short of memory
//            (`pressed`): what was given back is no longer in memory and
//            comes from the disk. An elevated helper does that
//            (tests/live/idle-memory/purge-standby.ps1), asked through
//            <folder>\purge.request and answering with purge.done: it writes
//            the modified pages out and empties the standby list. With
//            --idle-open-taken as well, Windows first took what Win顺 had
//            kept too (`taken`), as it does from a program left unused for
//            hours while memory is short (GitHub #564): all that is not
//            locked in memory leaves the working set before that.
//   warm    opened again a moment after that one closed
// With --with-dialog-bar, the same three for the bar under file dialogs (window
// `bar`), under a window of the probe's own standing in for a dialog: it
// comes as a dialog comes to the front (App::barComing, DialogBar::setDialog),
// timed until it is there to be seen (GitHub #564).
// and at the end, three times each:
//   windows  after Windows emptied the working set (EmptyWorkingSet, untold)
// --idle-open-no-hold: as before GitHub #564, to compare with: what stays
// while Windows is short of memory is not held in memory, and the bar has no
// pages of its own kept or read back ahead.
// --idle-open-kept: at most so much stays when the memory is given back,
// instead of what Win顺 keeps (HotPages::keptBytes()): what an opening costs with less kept.
// --idle-open-memory-load: IdleTrim reads Windows' memory as this much in use
// (IdleTrim::kShortOfMemoryLoad and up: the hot pages and the file index's
// names stay, the rest is given back), with --idle-open-memory-available <GB>
// of it left for the programs (IdleTrim::kShortOfMemoryBelow and up: not
// short after all; none without it).
// `cpu` is how busy the whole machine was from a second before the opening
// until it was seen, 0 to 1: other work under way spoils a time.
// --idle-open-query: typed into the launcher once it is up, at each `use`,
// `idle` and `warm` opening; `search_ms` from then until its rows are there, of it
// `search_engine_ms` searching, with the page faults it took (GitHub #471:
// the first search after the memory went back, while Windows was short).
// `hard_faults`, `search_hard_faults`: of those, the ones read from the disk.
// `touched_mb` (`first` and `idle` rows): what came into the working set
// between the press and the window seen, by what it is (kinds() below): the
// file index, program files (Win顺's own, Qt's, graphics, system), mapped
// files, the rest of the private memory, and the largest of those by name or
// by allocation size; what the hot pages (HotPages) left out, to keep next.
// Into idle-open.json. Nothing is typed and no input is sent; each opening
// waits until the keyboard and mouse were left alone for three seconds, as
// the launcher takes the keyboard while it is up (about half a second).
struct IdleOpenProbe {
    static void pump(int ms)
    {
        QElapsedTimer timer;
        timer.start();
        do
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        while (timer.elapsed() < ms);
    }

    // This process's hard page faults so far, those read from the disk; 0: not told.
    static ULONG hardFaults() { return static_cast<ULONG>(std::max<std::int64_t>(memory::hardFaults(), 0)); }

    static PROCESS_MEMORY_COUNTERS_EX2 counters()
    {
        PROCESS_MEMORY_COUNTERS_EX2 c {};
        c.cb = sizeof c;
        ::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof c);
        return c;
    }

    struct MachineTime {
        quint64 idle = 0;
        quint64 all = 0;
    };
    static MachineTime machineTime()
    {
        FILETIME idle {}, kernel {}, user {}; // kernel time includes the idle time
        ::GetSystemTimes(&idle, &kernel, &user);
        const auto ticks = [](const FILETIME& t) { return (static_cast<quint64>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        return {ticks(idle), ticks(kernel) + ticks(user)};
    }

    static void waitForQuietInput()
    {
        QElapsedTimer waited;
        waited.start();
        for (;;) {
            LASTINPUTINFO last {};
            last.cbSize = sizeof last;
            if (!::GetLastInputInfo(&last) || ::GetTickCount() - last.dwTime >= 3000 || waited.elapsed() > 120'000)
                return;
            pump(200);
        }
    }

    static bool seen(const App& app, bool clipboard)
    {
        return clipboard ? app.m_clipRevealedAt.has_value() : app.m_launcherRevealedAt.has_value();
    }

    static double megabytes(std::size_t bytes) { return std::round(static_cast<double>(bytes) / 1048576.0 * 10) / 10; }

    // What these pages are, in MB: the file index's blocks, program files by
    // whose they are (`own` Win顺's, `qt`, `graphics` Direct3D's and the
    // driver's, `system` all others), files mapped, and the rest of the
    // private memory (heaps: the windows' objects, QML's, the driver's own).
    // `largest`: the program files and the private allocations with the most
    // of them, an allocation by its size (a heap's segment is 1 or 16 MB).
    // Only asks Windows what is where (VirtualQuery); reads no page.
    static QJsonObject kinds(const App& app, const PageSet& pages)
    {
        PageSet rest = pages;
        std::size_t fileIndex = 0;
        if (const std::shared_ptr<FileIndex> index = app.m_index ? app.m_index->index() : nullptr) {
            const auto lock = index->longReadLock();
            const PageSet inIndex = pages.intersected(PageSet::within(index->memoryBlocks()));
            fileIndex = inIndex.bytes();
            rest = pages.without(inIndex);
        }
        const auto moduleName = [](void* base) {
            wchar_t path[MAX_PATH] {};
            const DWORD length = ::GetModuleFileNameW(static_cast<HMODULE>(base), path, MAX_PATH);
            const QString name = QString::fromWCharArray(path, static_cast<qsizetype>(length));
            return name.mid(name.lastIndexOf(u'\\') + 1).toLower();
        };
        const auto kindOf = [](const QString& name) {
            static constexpr QLatin1StringView graphics[] {"d3d"_L1, "dxgi"_L1, "dcomp"_L1, "dwrite"_L1, "d2d"_L1, "dxcore"_L1,
                "nv"_L1, "ig"_L1, "amd"_L1, "ati"_L1, "vulkan"_L1, "opengl"_L1};
            if (name.startsWith("winshun"_L1))
                return u"own"_s;
            if (name.startsWith("qt6"_L1) || name.startsWith('q'_L1) && name.endsWith("plugin.dll"_L1))
                return u"qt"_s;
            for (const QLatin1StringView prefix : graphics) {
                if (name.startsWith(prefix))
                    return u"graphics"_s;
            }
            return u"system"_s;
        };
        std::map<QString, std::size_t> files; // program files, by name
        std::map<std::uintptr_t, std::size_t> allocations; // private memory, by where its allocation starts
        std::map<QString, std::size_t> sums;
        for (const PageSet::Range& range : rest.ranges()) {
            for (std::uintptr_t at = range.start; at < range.end();) {
                MEMORY_BASIC_INFORMATION info {};
                if (!::VirtualQuery(reinterpret_cast<const void*>(at), &info, sizeof info))
                    break;
                const std::uintptr_t end = std::min<std::uintptr_t>(range.end(), reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize);
                if (end <= at)
                    break;
                const std::size_t bytes = end - at;
                if (info.State == MEM_COMMIT && info.Type == MEM_IMAGE) {
                    const QString name = moduleName(info.AllocationBase);
                    files[name] += bytes;
                    sums[kindOf(name)] += bytes;
                } else if (info.State == MEM_COMMIT && info.Type == MEM_MAPPED) {
                    sums[u"mapped"_s] += bytes;
                } else if (info.State == MEM_COMMIT) {
                    allocations[reinterpret_cast<std::uintptr_t>(info.AllocationBase)] += bytes;
                    sums[u"private"_s] += bytes;
                }
                at = end;
            }
        }
        QJsonObject out {{u"all"_s, megabytes(pages.bytes())}, {u"file_index"_s, megabytes(fileIndex)}};
        for (const auto& [kind, bytes] : sums)
            out.insert(kind, megabytes(bytes));
        // The size of the allocation at `base`, reserved and committed alike.
        const auto allocationBytes = [](std::uintptr_t base) {
            std::size_t bytes = 0;
            MEMORY_BASIC_INFORMATION info {};
            for (std::uintptr_t at = base; ::VirtualQuery(reinterpret_cast<const void*>(at), &info, sizeof info)
                 && reinterpret_cast<std::uintptr_t>(info.AllocationBase) == base;
                 at += info.RegionSize)
                bytes += info.RegionSize;
            return bytes;
        };
        std::vector<std::pair<std::size_t, QString>> largest;
        for (const auto& [name, bytes] : files)
            largest.emplace_back(bytes, name);
        std::map<std::size_t, std::pair<std::size_t, int>> bySize; // an allocation's size: bytes touched, how many such
        for (const auto& [base, bytes] : allocations) {
            auto& sum = bySize[allocationBytes(base)];
            sum.first += bytes;
            ++sum.second;
        }
        for (const auto& [size, sum] : bySize)
            largest.emplace_back(sum.first, u"%1 x private %2 MB"_s.arg(sum.second).arg(megabytes(size)));
        std::ranges::sort(largest, std::greater<>());
        QJsonArray named;
        for (std::size_t i = 0; i < largest.size() && i < 14; ++i)
            named.append(u"%1 %2"_s.arg(megabytes(largest[i].first)).arg(largest[i].second));
        out.insert(u"largest"_s, named);
        return out;
    }

    static QJsonObject open(App& app, bool clipboard, const char* kind, const QString& setQuery = {})
    {
        waitForQuietInput();
        const MachineTime machineBefore = machineTime();
        pump(1'000);
        // What an opening after the memory went back brings into it again
        // (`touched`): the working set before and once the window is seen.
        const bool look = std::strcmp(kind, "idle") == 0 || std::strcmp(kind, "first") == 0;
        const PageSet residentBefore = look ? PageSet::resident() : PageSet();
        const ULONG hardBefore = hardFaults();
        const PROCESS_MEMORY_COUNTERS_EX2 before = counters();
        LARGE_INTEGER frequency {}, from {}, to {};
        ::QueryPerformanceFrequency(&frequency);
        const auto since = [&] {
            ::QueryPerformanceCounter(&to);
            return std::round(10'000.0 * static_cast<double>(to.QuadPart - from.QuadPart) / static_cast<double>(frequency.QuadPart)) / 10;
        };
        ::QueryPerformanceCounter(&from);
        const std::uint64_t pressedAt = ::GetTickCount64();
        app.beginTrigger(clipboard ? TriggerSource::ClipboardHotkey : TriggerSource::Hotkey, pressedAt);
        const double beginMs = since();
        if (clipboard)
            app.toggleClipboard(pressedAt);
        else
            app.toggleLauncher(true, pressedAt);
        const double callMs = since();
        QElapsedTimer limit;
        limit.start();
        while (!seen(app, clipboard) && limit.elapsed() < 10'000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        const double seenMs = since();
        const bool came = seen(app, clipboard);
        const PROCESS_MEMORY_COUNTERS_EX2 after = counters();
        const ULONG hardSeen = hardFaults();
        const MachineTime machineAfter = machineTime();
        const QJsonObject touched = look ? kinds(app, PageSet::resident().without(residentBefore)) : QJsonObject();
        // The search typed once it is up: from the words set until their rows
        // are there, and how much of that the engine spent searching. Words
        // still in the box from before are taken out first (the list of
        // recent items comes), or no search would run.
        QJsonObject search;
        if (!clipboard && !setQuery.isEmpty() && app.m_launcher) {
            const auto namesIn = [&app](int ms) {
                QElapsedTimer waited;
                waited.start();
                while (app.m_launcher->waitingForNames() && waited.elapsed() < ms)
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
                return !app.m_launcher->waitingForNames();
            };
            if (app.m_launcher->query() == setQuery) {
                app.m_launcher->setQuery(QString());
                namesIn(5'000);
            }
            const ULONG hardTyped = hardFaults();
            const PROCESS_MEMORY_COUNTERS_EX2 typed = counters();
            ::QueryPerformanceCounter(&from);
            app.m_launcher->setQuery(setQuery);
            const bool answered = namesIn(30'000);
            const double searchMs = since();
            const PROCESS_MEMORY_COUNTERS_EX2 answeredCounters = counters();
            search = {
                {u"search_ms"_s, searchMs},
                {u"search_answered"_s, answered},
                {u"search_engine_ms"_s, std::round(static_cast<double>(app.m_launcher->elapsedUs()) / 100.0) / 10},
                {u"search_faults"_s, static_cast<qint64>(answeredCounters.PageFaultCount - typed.PageFaultCount)},
                {u"search_hard_faults"_s, static_cast<qint64>(hardFaults() - hardTyped)},
            };
        }
        pump(400); // up for a moment, as when used
        const PROCESS_MEMORY_COUNTERS_EX2 settled = counters();
        if (clipboard)
            app.hideClipboard(false);
        else
            app.hideLauncher();
        pump(600); // the way out, and what closing sets going
        const quint64 all = machineAfter.all - machineBefore.all;
        QJsonObject row {
            {u"window"_s, clipboard ? u"clipboard"_s : u"launcher"_s},
            {u"kind"_s, QString::fromLatin1(kind)},
            {u"came"_s, came},
            {u"seen_ms"_s, seenMs},
            {u"begin_ms"_s, beginMs}, // beginTrigger alone: the working set looked at, the read-ahead started
            {u"call_ms"_s, callMs},
            {u"faults"_s, static_cast<qint64>(after.PageFaultCount - before.PageFaultCount)},
            {u"hard_faults"_s, static_cast<qint64>(hardSeen - hardBefore)}, // from the disk
            {u"private_mb_before"_s, megabytes(before.PrivateWorkingSetSize)},
            {u"working_mb_before"_s, megabytes(before.WorkingSetSize)},
            {u"private_mb_up"_s, megabytes(settled.PrivateWorkingSetSize)},
            {u"hot_mb"_s, megabytes((clipboard ? app.m_clipPages : app.m_launcherPages)->bytes())},
            {u"use_mb"_s, megabytes(app.m_usePages->bytes())}, // the launcher's use past its opening; stays while memory is short
            {u"cpu"_s, all ? std::round(100.0 * (1.0 - static_cast<double>(machineAfter.idle - machineBefore.idle) / static_cast<double>(all))) / 100 : 0.0},
        };
        if (look)
            row.insert(u"touched_mb"_s, touched);
        if (!clipboard && app.m_launcher && !app.m_launcher->query().isEmpty())
            row.insert(u"query"_s, app.m_launcher->query());
        for (auto it = search.constBegin(); it != search.constEnd(); ++it)
            row.insert(it.key(), it.value());
        return row;
    }

    static bool barSeen(const App& app)
    {
        if (!app.m_barWindow || !app.m_barWindow->isVisible())
            return false;
        const HWND hwnd = reinterpret_cast<HWND>(app.m_barWindow->winId());
        DWORD cloaked = 1;
        return ::IsWindowVisible(hwnd) && SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked))
            && cloaked == 0;
    }

    // The bar, shown the way a file dialog coming to the front shows it.
    static QJsonObject openBar(App& app, QWindow& dialog, const char* kind, bool hold)
    {
        waitForQuietInput();
        const MachineTime machineBefore = machineTime();
        pump(1'000);
        const ULONG hardBefore = hardFaults();
        const PROCESS_MEMORY_COUNTERS_EX2 before = counters();
        LARGE_INTEGER frequency {}, from {}, to {};
        ::QueryPerformanceFrequency(&frequency);
        ::QueryPerformanceCounter(&from);
        bool came = false;
        if (app.m_dialogBar && (app.m_barWindow || app.createBarWindow())) {
            if (hold)
                app.barComing();
            app.m_dialogBar->setDialog(reinterpret_cast<HWND>(dialog.winId()));
            QElapsedTimer limit;
            limit.start();
            while (!barSeen(app) && limit.elapsed() < 10'000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
            came = barSeen(app);
        }
        ::QueryPerformanceCounter(&to);
        const double seenMs = std::round(10'000.0 * static_cast<double>(to.QuadPart - from.QuadPart) / static_cast<double>(frequency.QuadPart)) / 10;
        const PROCESS_MEMORY_COUNTERS_EX2 after = counters();
        const ULONG hardSeen = hardFaults();
        const MachineTime machineAfter = machineTime();
        pump(400);
        if (app.m_dialogBar)
            app.m_dialogBar->setDialog(nullptr);
        pump(600);
        const quint64 all = machineAfter.all - machineBefore.all;
        return {
            {u"window"_s, u"bar"_s},
            {u"kind"_s, QString::fromLatin1(kind)},
            {u"came"_s, came},
            {u"seen_ms"_s, seenMs},
            {u"faults"_s, static_cast<qint64>(after.PageFaultCount - before.PageFaultCount)},
            {u"hard_faults"_s, static_cast<qint64>(hardSeen - hardBefore)},
            {u"private_mb_before"_s, megabytes(before.PrivateWorkingSetSize)},
            {u"working_mb_before"_s, megabytes(before.WorkingSetSize)},
            {u"hot_mb"_s, megabytes(app.m_barPages->bytes())},
            {u"cpu"_s, all ? std::round(100.0 * (1.0 - static_cast<double>(machineAfter.idle - machineBefore.idle) / static_cast<double>(all))) / 100 : 0.0},
        };
    }

    // IdleTrim's own giving back, a while after the last use and whenever
    // its rechecks find enough: the one after `since`, if one comes.
    static bool waitForIdleTrim(App& app, qint64 since, int ms)
    {
        QElapsedTimer waited;
        waited.start();
        while (app.m_idleTrim->lastTrim().atMs <= since && waited.elapsed() < ms)
            pump(100);
        const bool trimmed = app.m_idleTrim->lastTrim().atMs > since;
        pump(1'500); // what it sets going has ended
        return trimmed;
    }

    static bool run(App& app, const QStringList& args, const QDir& output)
    {
        const auto number = [&args](QStringView flag, int fallback) {
            const qsizetype at = args.indexOf(flag);
            return at >= 0 && at + 1 < args.size() ? args[at + 1].toInt() : fallback;
        };
        const int cycles = std::clamp(number(u"--idle-open-cycles", 8), 1, 100);
        const int afterUse = std::clamp(number(u"--idle-open-after-use", 3'000), 1'000, 20'000);
        const int rest = std::clamp(number(u"--idle-open-rest", 0), 0, 600'000);
        const qsizetype queryAt = args.indexOf(u"--idle-open-query"_s);
        const QString query = queryAt >= 0 && queryAt + 1 < args.size() ? args[queryAt + 1] : QString();
        const qsizetype startListAt = args.indexOf(u"--idle-open-start-list"_s);
        if (startListAt >= 0 && startListAt + 1 < args.size() && args[startListAt + 1] == u"modified" && app.m_launcher)
            app.m_launcher->setStartList(Launcher::RecentlyModified);
        QElapsedTimer loading;
        loading.start();
        while (app.m_index->state() != IndexService::State::Ready && loading.elapsed() < 900'000)
            pump(250);
        if (app.m_index->state() != IndexService::State::Ready)
            return false;
        const qint64 loadedMs = loading.elapsed();
        app.m_idleTrim->setAfterUse(afterUse);
        if (const int kept = number(u"--idle-open-kept", -1); kept >= 0)
            app.m_keptMost = static_cast<std::size_t>(std::min(kept, 1024)) << 20;
        const int memoryLoad = std::clamp(number(u"--idle-open-memory-load", -1), -1, 100);
        const int availableGb = std::clamp(number(u"--idle-open-memory-available", 0), 0, 1024);
        if (memoryLoad >= 0) {
            app.m_idleTrim->setMemory([memoryLoad, availableGb] {
                return IdleTrim::Memory {memoryLoad, static_cast<std::uint64_t>(availableGb) << 30};
            });
        }
        const bool hold = !args.contains(u"--idle-open-no-hold"_s);
        if (!hold)
            app.m_idleTrim->setPinnedMost(0);
        std::vector<bool> windows {false};
        if (app.m_settings.clipboard)
            windows.push_back(true);
        QJsonArray rows;
        const auto add = [&rows](QJsonObject row, std::optional<bool> trimmed = {}) {
            if (trimmed)
                row.insert(u"trimmed"_s, *trimmed);
            std::fprintf(stderr, "%s\n", QJsonDocument(row).toJson(QJsonDocument::Compact).constData());
            rows.append(row);
        };
        const qsizetype pressureAt = args.indexOf(u"--idle-open-pressure"_s);
        const QDir pressure(pressureAt >= 0 && pressureAt + 1 < args.size() ? args[pressureAt + 1] : QString());
        const bool taken = pressureAt >= 0 && args.contains(u"--idle-open-taken"_s);
        const auto press = [&pressure, taken] {
            if (taken)
                ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
            QFile::remove(pressure.filePath(u"purge.done"_s));
            QFile request(pressure.filePath(u"purge.request"_s));
            if (!request.open(QIODevice::WriteOnly))
                return false;
            request.close();
            QElapsedTimer waited;
            waited.start();
            while (!QFile::exists(pressure.filePath(u"purge.done"_s)) && waited.elapsed() < 30'000)
                pump(50);
            pump(500);
            return QFile::remove(pressure.filePath(u"purge.done"_s));
        };
        // A window standing in for a file dialog, for the bar to come under.
        QWindow dialog;
        if (args.contains(u"--with-dialog-bar"_s) && !app.m_dialogBar) {
            app.m_settings.dialogBar = true; // not by the probe's settings: those set a file dialog's own probe up
            app.applyDialogs();
        }
        const bool bar = app.m_dialogBar != nullptr;
        if (bar) {
            dialog.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
            dialog.setGeometry(240, 160, 720, 420);
            dialog.setProperty("_q_showWithoutActivating", true);
            dialog.show();
        }
        const auto pressedRow = [&](QJsonObject row, std::optional<bool> pressed) {
            if (pressed)
                row.insert(u"pressed"_s, *pressed);
            if (taken)
                row.insert(u"taken"_s, true);
            return row;
        };
        {
            const bool trimmed = waitForIdleTrim(app, 0, 40'000);
            pump(4'000); // what the App does about it has ended
            for (const bool clipboard : windows) {
                const std::optional<bool> pressed = pressureAt >= 0 ? std::optional(press()) : std::nullopt;
                QJsonObject row = open(app, clipboard, "first");
                if (pressed)
                    row.insert(u"pressed"_s, *pressed);
                add(row, trimmed);
            }
            if (bar) {
                const std::optional<bool> pressed = pressureAt >= 0 ? std::optional(press()) : std::nullopt;
                add(pressedRow(openBar(app, dialog, "first", hold), pressed), trimmed);
            }
        }
        for (int i = 0; i < cycles; ++i) {
            for (const bool clipboard : windows) {
                open(app, clipboard, "use", clipboard ? QString() : query);
                const bool trimmed = waitForIdleTrim(app, app.m_idleTrim->lastTrim().atMs, afterUse + 6'000);
                pump(rest);
                const std::optional<bool> pressed = pressureAt >= 0 ? std::optional(press()) : std::nullopt;
                QJsonObject row = open(app, clipboard, "idle", clipboard ? QString() : query);
                if (pressed)
                    row.insert(u"pressed"_s, *pressed);
                if (taken)
                    row.insert(u"taken"_s, true);
                add(row, trimmed);
                add(open(app, clipboard, "warm", clipboard ? QString() : query));
            }
            if (bar) {
                openBar(app, dialog, "use", hold);
                const bool trimmed = waitForIdleTrim(app, app.m_idleTrim->lastTrim().atMs, afterUse + 6'000);
                pump(rest);
                const std::optional<bool> pressed = pressureAt >= 0 ? std::optional(press()) : std::nullopt;
                add(pressedRow(openBar(app, dialog, "idle", hold), pressed), trimmed);
                add(openBar(app, dialog, "warm", hold));
            }
        }
        for (int i = 0; i < 3; ++i) {
            for (const bool clipboard : windows) {
                open(app, clipboard, "use");
                ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
                add(open(app, clipboard, "windows"));
            }
        }
        waitForIdleTrim(app, app.m_idleTrim->lastTrim().atMs, afterUse + 6'000);
        pump(10'000);
        const PROCESS_MEMORY_COUNTERS_EX2 idle = counters();
        bool passed = true;
        for (const QJsonValue row : std::as_const(rows))
            passed = passed && row[u"came"_s].toBool();
        QJsonObject report {
            {u"passed"_s, passed},
            {u"entries"_s, static_cast<qint64>(app.m_index->index() ? app.m_index->index()->liveCount() : 0)},
            {u"index_ready_ms"_s, loadedMs},
            {u"idle_private_mb"_s, megabytes(idle.PrivateWorkingSetSize)},
            {u"idle_working_mb"_s, megabytes(idle.WorkingSetSize)},
            {u"kept_most_mb"_s, megabytes(app.m_keptMost.load())},
            {u"memory_load"_s, memoryLoad >= 0 ? memoryLoad : IdleTrim::memoryLoad()},
            {u"memory_available_gb"_s, memoryLoad >= 0 ? availableGb : static_cast<int>(IdleTrim::memory().available >> 30)},
            {u"short_of_memory"_s, app.m_idleTrim->shortOfMemory()},
            {u"held"_s, hold}, // what stays is held in memory while Windows is short of it
            {u"pinned_mb"_s, megabytes(app.m_idleTrim->pinnedBytes())},
            {u"openings"_s, rows},
        };
        QFile file(output.filePath(u"idle-open.json"_s));
        return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson()) > 0 && passed;
    }
};

bool checkIdleOpen(App& app, const QStringList& args, const QDir& output)
{
    return IdleOpenProbe::run(app, args, output);
}

} // namespace ws::preview
