#include "Brightness.h"

#include <objbase.h>
#include <oleauto.h>
// After objbase.h: these need COM's types under WIN32_LEAN_AND_MEAN.
#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <wbemidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cwchar>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace gestures {

namespace {

using Microsoft::WRL::ComPtr;

struct Bstr {
    explicit Bstr(const wchar_t* text) : value(::SysAllocString(text)) {}
    ~Bstr() { ::SysFreeString(value); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    BSTR value;
};

// Whether `monitor` is the computer's own panel (a laptop's, a tablet's):
// the one WMI's brightness is for.
bool builtIn(HMONITOR monitor)
{
    MONITORINFOEXW info {};
    info.cbSize = sizeof info;
    if (!::GetMonitorInfoW(monitor, &info))
        return false;
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
        return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (::QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
        return false;
    paths.resize(pathCount);
    for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source {};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof source, path.sourceInfo.adapterId, path.sourceInfo.id};
        if (::DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || std::wcscmp(source.viewGdiDeviceName, info.szDevice) != 0)
            continue;
        switch (path.targetInfo.outputTechnology) {
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS:
            return true;
        default:
            break;
        }
    }
    return false;
}

// The computer's own panel, through WMI.
// What a screen last said and was set to. Notches that follow each other
// within kTrustMs go on from what was set last, not from what the screen
// says: asked right after a change, a monitor (DDC/CI) and a laptop's panel
// (WMI) alike may still tell the level before it, and the notch would be
// lost (measured 2026-12-05: 15 quick notches down and 15 up ended 10 to 50
// away from where they began). After that long the monitor's own buttons, the
// brightness keys or Windows may have changed it: asked again.
struct Known {
    bool answered = false; // ever
    DWORD least = 0;
    DWORD most = 0;
    DWORD current = 0;
    ULONGLONG at = 0; // when `current` was read or set (GetTickCount64); 0: to be read again
    bool trusted() const { return answered && at != 0 && ::GetTickCount64() - at < kTrustMs; }
    static constexpr ULONGLONG kTrustMs = 2000;
};
// The first object a query gives; null when there is none.
ComPtr<IWbemClassObject> firstOf(IWbemServices* wmi, const wchar_t* query)
{
    ComPtr<IEnumWbemClassObject> rows;
    ComPtr<IWbemClassObject> row;
    ULONG got = 0;
    if (FAILED(wmi->ExecQuery(Bstr(L"WQL").value, Bstr(query).value, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &rows))
        || rows->Next(2000, 1, &row, &got) != S_OK || got != 1)
        return nullptr;
    return row;
}

std::optional<int> stepPanel(int delta, Known& known)
{
    ComPtr<IWbemLocator> locator;
    ComPtr<IWbemServices> wmi;
    if (FAILED(::CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator)))
        || FAILED(locator->ConnectServer(Bstr(L"ROOT\\WMI").value, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &wmi)))
        return std::nullopt;
    ::CoSetProxyBlanket(wmi.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr, EOAC_NONE);
    // What it is now, and the object that sets it, by the path WMI itself
    // names it with (written by hand, with the key in single quotes, WMI
    // does not find it: measured 2026-12-05).
    const ComPtr<IWbemClassObject> state = firstOf(wmi.Get(), L"SELECT CurrentBrightness, Level FROM WmiMonitorBrightness WHERE Active = TRUE");
    const ComPtr<IWbemClassObject> setter = firstOf(wmi.Get(), L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active = TRUE");
    VARIANT current {};
    VARIANT levelsVar {};
    VARIANT path {};
    std::optional<int> result;
    if (state && setter && SUCCEEDED(state->Get(L"CurrentBrightness", 0, &current, nullptr, nullptr))
        && SUCCEEDED(::VariantChangeType(&current, &current, 0, VT_I4)) && SUCCEEDED(setter->Get(L"__RELPATH", 0, &path, nullptr, nullptr))
        && path.vt == VT_BSTR && path.bstrVal) {
        std::vector<int> levels;
        if (SUCCEEDED(state->Get(L"Level", 0, &levelsVar, nullptr, nullptr))
            && (levelsVar.vt == (VT_ARRAY | VT_UI1)) && levelsVar.parray) {
            LONG lower = 0, upper = -1;
            if (SUCCEEDED(::SafeArrayGetLBound(levelsVar.parray, 1, &lower))
                && SUCCEEDED(::SafeArrayGetUBound(levelsVar.parray, 1, &upper)) && upper >= lower) {
                const BYTE* data = nullptr;
                if (SUCCEEDED(::SafeArrayAccessData(levelsVar.parray, reinterpret_cast<void**>(const_cast<BYTE**>(&data)))) && data) {
                    levels.reserve(static_cast<std::size_t>(upper - lower + 1));
                    for (LONG i = 0; i <= upper - lower; ++i)
                        levels.push_back(static_cast<int>(data[i]));
                    ::SafeArrayUnaccessData(levelsVar.parray);
                }
            }
        }
        if (known.trusted())
            current.lVal = static_cast<LONG>(known.current);
        const int next = nextDiscreteBrightness(static_cast<int>(current.lVal), delta, levels);
        ComPtr<IWbemClassObject> methods;
        ComPtr<IWbemClassObject> signature;
        ComPtr<IWbemClassObject> arguments;
        VARIANT timeout {};
        timeout.vt = VT_I4;
        timeout.lVal = 0;
        VARIANT level {};
        level.vt = VT_UI1;
        level.bVal = static_cast<BYTE>(next);
        if (next == current.lVal) {
            result = next; // at its end already
        } else if (SUCCEEDED(wmi->GetObject(Bstr(L"WmiMonitorBrightnessMethods").value, 0, nullptr, &methods, nullptr))
            && SUCCEEDED(methods->GetMethod(L"WmiSetBrightness", 0, &signature, nullptr)) && signature
            && SUCCEEDED(signature->SpawnInstance(0, &arguments)) && SUCCEEDED(arguments->Put(L"Timeout", 0, &timeout, 0))
            && SUCCEEDED(arguments->Put(L"Brightness", 0, &level, 0))
            && SUCCEEDED(wmi->ExecMethod(path.bstrVal, Bstr(L"WmiSetBrightness").value, 0, nullptr, arguments.Get(), nullptr, nullptr))) {
            result = next;
        }
    }
    known.answered = known.answered || result.has_value();
    known.current = static_cast<DWORD>(result.value_or(0));
    known.at = result ? ::GetTickCount64() : 0;
    ::VariantClear(&current);
    ::VariantClear(&levelsVar);
    ::VariantClear(&path);
    return result;
}
// A monitor's answer over DDC/CI that is broken, not "no": a monitor still
// busy with the last change answers so now and then (measured 2026-12-05 on
// a 4K monitor: ERROR_GRAPHICS_DDCCI_INVALID_MESSAGE_COMMAND to about one
// call in ten right after a change, and fine 60 ms later).
bool garbled(DWORD error)
{
    switch (static_cast<HRESULT>(error)) {
    case ERROR_GRAPHICS_DDCCI_INVALID_DATA:
    case ERROR_GRAPHICS_DDCCI_MONITOR_RETURNED_INVALID_TIMING_STATUS_BYTE:
    case ERROR_GRAPHICS_DDCCI_INVALID_MESSAGE_COMMAND:
    case ERROR_GRAPHICS_DDCCI_INVALID_MESSAGE_LENGTH:
    case ERROR_GRAPHICS_DDCCI_INVALID_MESSAGE_CHECKSUM:
    case ERROR_GRAPHICS_I2C_ERROR_RECEIVING_DATA:
        return true;
    default:
        return false;
    }
}

constexpr DWORD kSettleMs = 60; // DDC/CI: 50 ms after a change before the next message

// A DDC/CI call, made again after a failure, a moment later, three more
// times at most: after any failure for a monitor that has answered before,
// only after a broken answer for one never heard. A screen without DDC/CI (a
// laptop's own panel: it cannot be sent to) says no once and is not waited for.
bool again(bool answered, auto call)
{
    constexpr int kTries = 4;
    for (int tries = 0; tries < kTries; ++tries) {
        if (call())
            return true;
        if (!answered && !garbled(::GetLastError()))
            return false;
        ::Sleep(kSettleMs);
    }
    return false;
}

// The physical monitors behind a screen (several when the picture is
// duplicated), let go of when done.
struct Physical {
    explicit Physical(HMONITOR monitor)
    {
        DWORD count = 0;
        if (::GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) && count != 0) {
            list.resize(count);
            if (!::GetPhysicalMonitorsFromHMONITOR(monitor, count, list.data()))
                list.clear();
        }
    }
    ~Physical()
    {
        if (!list.empty())
            ::DestroyPhysicalMonitors(static_cast<DWORD>(list.size()), list.data());
    }
    Physical(const Physical&) = delete;
    Physical& operator=(const Physical&) = delete;
    std::vector<PHYSICAL_MONITOR> list;
};

// A monitor that listens on its cable (DDC/CI). Going on from what was set
// last (Known) is also half the messages. The first of several is the one
// kept track of, the others follow it.
std::optional<int> stepMonitor(HMONITOR monitor, int delta, Known& known)
{
    const Physical physical(monitor);
    if (physical.list.empty())
        return std::nullopt;
    const HANDLE first = physical.list.front().hPhysicalMonitor;
    std::optional<int> result;
    if (known.trusted()
        || (again(known.answered, [&] { return ::GetMonitorBrightness(first, &known.least, &known.current, &known.most) != FALSE; })
            && known.most > known.least)) {
        known.answered = true;
        const double range = static_cast<double>(known.most - known.least);
        const DWORD value = nextMonitorValue(known.current, known.least, known.most, delta);
        const int next = static_cast<int>(std::lround((value - known.least) * 100.0 / range));
        bool set = value == known.current;
        for (const PHYSICAL_MONITOR& m : physical.list) {
            if (value != known.current && again(true, [&] { return ::SetMonitorBrightness(m.hPhysicalMonitor, value) != FALSE; }))
                set = true;
        }
        if (set) {
            const bool changed = value != known.current;
            known.current = value;
            known.at = ::GetTickCount64();
            result = next;
            if (changed)
                ::Sleep(kSettleMs); // before the next notch sends it another
        } else {
            known.at = 0; // not known what it is now
        }
    } else {
        known.at = 0;
    }
    return result;
}

// The wheel has stopped: is the monitor where it was last set to? One busy
// with a change now and then takes the next one without doing it (measured
// 2026-12-05: of five bursts of 30 quick notches, two ended one or two
// notches off). Asked once things are quiet, and set again when it differs.
void confirmMonitor(HMONITOR monitor, Known& known)
{
    if (!known.answered || known.at == 0)
        return;
    const Physical physical(monitor);
    if (physical.list.empty())
        return;
    const HANDLE first = physical.list.front().hPhysicalMonitor;
    for (int round = 0; round < 2; ++round) {
        DWORD least = 0;
        DWORD current = 0;
        DWORD most = 0;
        if (!again(true, [&] { return ::GetMonitorBrightness(first, &least, &current, &most) != FALSE; }) || current == known.current)
            return;
        for (const PHYSICAL_MONITOR& m : physical.list)
            again(true, [&] { return ::SetMonitorBrightness(m.hPhysicalMonitor, known.current) != FALSE; });
        known.at = ::GetTickCount64();
        ::Sleep(3 * kSettleMs);
    }
}

} // namespace

struct Brightness::Impl {
    static constexpr int kQuietMs = 250; // no notch for this long: the turn of the wheel is over
    Told told;
    std::mutex mutex;
    std::condition_variable wake;
    std::thread thread;
    // Under mutex.
    bool stopping = false;
    int pending = 0; // asked for and not done yet, added up
    POINT at {};
    // The brightness thread's: what each screen said and was set to, the panel's through WMI and the monitors' over DDC/CI.
    Known panel;
    std::map<HMONITOR, Known> monitors;

    void run()
    {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            int delta = 0;
            POINT where {};
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [&] { return stopping || pending != 0; });
                if (stopping)
                    break;
                delta = std::exchange(pending, 0);
                where = at;
            }
            const HMONITOR monitor = ::MonitorFromPoint(where, MONITOR_DEFAULTTONEAREST);
            std::optional<int> percent = builtIn(monitor) ? stepPanel(delta, panel) : std::nullopt;
            const bool overCable = !percent;
            if (overCable)
                percent = stepMonitor(monitor, delta, monitors[monitor]);
            if (told)
                told(where, percent);
            if (overCable && percent) {
                // Nothing more asked for a moment: the wheel has stopped.
                std::unique_lock lock(mutex);
                if (!wake.wait_for(lock, std::chrono::milliseconds(kQuietMs), [&] { return stopping || pending != 0; })) {
                    lock.unlock();
                    confirmMonitor(monitor, monitors[monitor]);
                }
            }
        }
        if (SUCCEEDED(com))
            ::CoUninitialize();
    }
};

Brightness::Brightness(Told told) : d(std::make_unique<Impl>())
{
    d->told = std::move(told);
}

Brightness::~Brightness()
{
    {
        const std::lock_guard lock(d->mutex);
        d->stopping = true;
    }
    d->wake.notify_all();
    if (d->thread.joinable())
        d->thread.join();
}

void Brightness::step(POINT at, int delta)
{
    {
        const std::lock_guard lock(d->mutex);
        d->pending += delta;
        d->at = at;
        if (!d->thread.joinable()) // started when first used: most never set a brightness
            d->thread = std::thread([this] { d->run(); });
    }
    d->wake.notify_one();
}

} // namespace gestures
