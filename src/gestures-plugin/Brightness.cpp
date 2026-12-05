#include "Brightness.h"

#include <objbase.h>
#include <oleauto.h>
// After objbase.h: these need COM's types under WIN32_LEAN_AND_MEAN.
#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <wbemidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cwchar>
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

std::optional<int> stepPanel(int delta)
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
    const ComPtr<IWbemClassObject> state = firstOf(wmi.Get(), L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active = TRUE");
    const ComPtr<IWbemClassObject> setter = firstOf(wmi.Get(), L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active = TRUE");
    VARIANT current {};
    VARIANT path {};
    std::optional<int> result;
    if (state && setter && SUCCEEDED(state->Get(L"CurrentBrightness", 0, &current, nullptr, nullptr))
        && SUCCEEDED(::VariantChangeType(&current, &current, 0, VT_I4)) && SUCCEEDED(setter->Get(L"__RELPATH", 0, &path, nullptr, nullptr))
        && path.vt == VT_BSTR && path.bstrVal) {
        const int next = brightnessAfter(static_cast<int>(current.lVal), delta);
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
    ::VariantClear(&current);
    ::VariantClear(&path);
    return result;
}
// A monitor that listens on its cable (DDC/CI).
std::optional<int> stepMonitor(HMONITOR monitor, int delta)
{
    DWORD count = 0;
    if (!::GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || count == 0)
        return std::nullopt;
    std::vector<PHYSICAL_MONITOR> physical(count);
    if (!::GetPhysicalMonitorsFromHMONITOR(monitor, count, physical.data()))
        return std::nullopt;
    std::optional<int> result;
    for (const PHYSICAL_MONITOR& m : physical) { // (several when the picture is duplicated: each its own)
        DWORD least = 0;
        DWORD current = 0;
        DWORD most = 0;
        if (!::GetMonitorBrightness(m.hPhysicalMonitor, &least, &current, &most) || most <= least)
            continue;
        const double range = static_cast<double>(most - least);
        const int next = brightnessAfter(static_cast<int>(std::lround((current - least) * 100.0 / range)), delta);
        const DWORD value = least + static_cast<DWORD>(std::lround(next * range / 100.0));
        if (value == current || ::SetMonitorBrightness(m.hPhysicalMonitor, value))
            result = result ? std::max(*result, next) : next;
    }
    ::DestroyPhysicalMonitors(count, physical.data());
    return result;
}

} // namespace

struct Brightness::Impl {
    Told told;
    std::mutex mutex;
    std::condition_variable wake;
    std::thread thread;
    // Under mutex.
    bool stopping = false;
    int pending = 0; // asked for and not done yet, added up
    POINT at {};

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
            std::optional<int> percent = builtIn(monitor) ? stepPanel(delta) : std::nullopt;
            if (!percent)
                percent = stepMonitor(monitor, delta);
            if (told)
                told(where, percent);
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
