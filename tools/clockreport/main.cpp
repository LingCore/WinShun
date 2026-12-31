// A single support exe. Never attach a second XAML diagnostics site to Explorer.
#include "Report.h"
#include "calendar-plugin/ClockLink.h"

#include <ole2.h>
#include <uiautomation.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>

namespace {
namespace fs = std::filesystem;
namespace link = ws::calendar::link;
using clockreport::hexCode;
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;

using clockreport::ascii;

std::string version(const fs::path& path)
{
    DWORD unused {};
    const auto size = GetFileVersionInfoSizeW(path.c_str(), &unused);
    if (!size || size > 1024 * 1024)
        return "?";
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* info {};
    UINT length {};
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())
        || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || length < sizeof(*info))
        return "?";
    return std::to_string(HIWORD(info->dwFileVersionMS)) + "." + std::to_string(LOWORD(info->dwFileVersionMS)) + "."
        + std::to_string(HIWORD(info->dwFileVersionLS)) + "." + std::to_string(LOWORD(info->dwFileVersionLS));
}

DWORD pid(HWND window)
{
    DWORD id {};
    if (window)
        GetWindowThreadProcessId(window, &id);
    return id;
}

fs::path imagePath(DWORD id)
{
    std::wstring path(32768, 0);
    DWORD len = DWORD(path.size());
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (!process)
        return {};
    const bool ok = QueryFullProcessImageNameW(process, 0, path.data(), &len);
    CloseHandle(process);
    path.resize(ok ? len : 0);
    return path;
}

std::string utc(SYSTEMTIME t)
{
    char stamp[32] {};
    std::snprintf(stamp, sizeof(stamp), "%04u-%02u-%02uT%02u:%02u:%02uZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
        t.wSecond);
    return stamp;
}

std::string started(DWORD id)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (!process)
        return "?";
    FILETIME created {}, exitTime {}, kernel {}, user {};
    SYSTEMTIME t {};
    const bool ok = GetProcessTimes(process, &created, &exitTime, &kernel, &user) && FileTimeToSystemTime(&created, &t);
    CloseHandle(process);
    return ok ? utc(t) : "?";
}

HWND clockReceiver()
{
    auto receiver = FindWindowExW(HWND_MESSAGE, nullptr, link::receiver, nullptr);
    // Reports also need to work on installations running 1.4.0.
    return receiver ? receiver : FindWindowExW(HWND_MESSAGE, nullptr, L"WinShun.Clock.Xaml.12", nullptr);
}

// Explorer retains old copies until sign-out. Compare the receiver's backing file
// with the installed copy, never load either DLL or include paths in the report.
const char* sameFace(const fs::path& cached)
{
    const auto exe = imagePath(pid(FindWindowW(link::sender, nullptr)));
    if (_wcsicmp(exe.filename().c_str(), L"WinShunCalendar.exe") != 0)
        return "unknown";
    std::ifstream a(cached, std::ios::binary | std::ios::ate);
    std::ifstream b(exe.parent_path() / L"WinShunCalendarFace.dll", std::ios::binary | std::ios::ate);
    if (!a || !b || a.tellg() <= 0 || b.tellg() <= 0 || a.tellg() > 8 * 1024 * 1024)
        return "unknown";
    if (a.tellg() != b.tellg())
        return "different";
    const auto length = static_cast<size_t>(a.tellg());
    std::string left(length, 0), right(length, 0);
    if (!a.seekg(0).read(left.data(), length) || !b.seekg(0).read(right.data(), length))
        return "unknown";
    return left == right ? "same" : "different";
}

void environment(std::ostream& out, DWORD shell)
{
    const auto reg = [&](HKEY root, const wchar_t* sub, const wchar_t* key) {
        DWORD value {}, size = sizeof(value);
        auto status = RegGetValueW(root, sub, key, RRF_RT_REG_DWORD, nullptr, &value, &size);
        out << ascii(key) << "="
            << (status == ERROR_SUCCESS                 ? std::to_string(value)
                       : status == ERROR_FILE_NOT_FOUND ? "unset"
                                                        : "error-" + std::to_string(status))
            << "\n";
    };
    SYSTEMTIME now {};
    GetSystemTime(&now);
    out << "collected=" << utc(now) << " shell_started=" << started(shell) << "\n";
    constexpr auto windows = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    wchar_t build[16] {};
    DWORD length = sizeof(build);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, windows, L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, build, &length)
            == ERROR_SUCCESS
        && std::wstring_view(build).find_first_not_of(L"0123456789") == std::wstring_view::npos)
        out << "Windows.build=" << ascii(build) << "\n";
    wchar_t system[MAX_PATH] {};
    GetSystemDirectoryW(system, MAX_PATH);
    out << "Windows (kernel)=" << version(fs::path(system) / L"ntoskrnl.exe")
        << " explorer=" << version(imagePath(shell)) << " monitors=" << GetSystemMetrics(SM_CMONITORS)
        << " remote=" << !!GetSystemMetrics(SM_REMOTESESSION) << "\n";
    reg(HKEY_LOCAL_MACHINE, windows, L"UBR");
    for (const auto key : {L"HideSystrayDateTimeValueName", L"ShowClock", L"ShowSecondsInSystemClock",
             L"ShowShortenedDateTime", L"MMTaskbarEnabled", L"TaskbarSi", L"TaskbarAl"})
        reg(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", key);
    for (auto root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        out << (root == HKEY_CURRENT_USER ? "user." : "machine.");
        reg(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer", L"HideClock");
    }
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W proc {};
        proc.dwSize = sizeof(proc);
        DWORD session {};
        ProcessIdToSessionId(GetCurrentProcessId(), &session);
        for (BOOL ok = Process32FirstW(list, &proc); ok; ok = Process32NextW(list, &proc)) {
            for (const auto name : {L"WinShun.exe", L"WinShunCalendar.exe", L"Windhawk.exe", L"ElevenClock.exe",
                     L"StartAllBackCfg.exe", L"Start11.exe"}) {
                DWORD other {};
                if (!_wcsicmp(proc.szExeFile, name) && ProcessIdToSessionId(proc.th32ProcessID, &other)
                    && other == session)
                    out << "running " << ascii(name) << " " << version(imagePath(proc.th32ProcessID)) << "\n";
            }
        }
        CloseHandle(list);
    } else
        out << "processes.error=" << GetLastError() << "\n";
    if (!shell)
        return;
    list = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, shell);
    if (list == INVALID_HANDLE_VALUE) {
        out << "modules.error=" << GetLastError() << "\n";
        return;
    }
    const auto receiver = clockReceiver();
    const auto instance = pid(receiver) == shell ? GetWindowLongPtrW(receiver, GWLP_HINSTANCE) : 0;
    int copies = 0;
    const char* comparison = "unknown";
    MODULEENTRY32W mod {};
    mod.dwSize = sizeof(mod);
    for (BOOL ok = Module32FirstW(list, &mod); ok; ok = Module32NextW(list, &mod)) {
        if (!_wcsicmp(mod.szModule, L"WinShunCalendarFace.dll")) {
            ++copies;
            if (instance && instance == reinterpret_cast<LONG_PTR>(mod.hModule))
                comparison = sameFace(mod.szExePath);
        }
        for (const auto name : {L"Windows.UI.Xaml.dll", L"Microsoft.UI.Xaml.dll", L"Taskbar.View.dll", L"Taskbar.dll",
                 L"SystemTray.dll", L"ExplorerExtensions.dll", L"StartAllBackX64.dll", L"ExplorerPatcher.dll",
                 L"ep_taskbar.dll", L"windhawk.dll", L"windhawk64.dll"})
            if (!_wcsicmp(mod.szModule, name))
                out << "shell.module " << ascii(name) << " " << version(mod.szExePath) << " bytes=" << mod.modBaseSize
                    << "\n";
    }
    CloseHandle(list);
    out << "WinShunCalendarFace.copies=" << copies << " receiver_file_vs_installed=" << comparison << "\n";
}

// Resolve the live instance's store, including portable and relocated plugins.
// Do not search other profiles, read planner settings or copy raw log lines.
void history(std::ostream& out, HWND sender)
{
    const auto exe = imagePath(pid(sender));
    if (_wcsicmp(exe.filename().c_str(), L"WinShunCalendar.exe") != 0) {
        out << "calendar.events=sender-unavailable\n";
        return;
    }
    out << "calendar.started=" << started(pid(sender)) << "\n";
    const auto folder = exe.parent_path();
    const auto readTail = [](const fs::path& path, int limit) {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file)
            return std::string();
        auto length = std::clamp<std::streamoff>(file.tellg(), 0, limit);
        file.seekg(-length, std::ios::end);
        std::string bytes(size_t(length), 0);
        file.read(bytes.data(), length);
        bytes.resize(size_t(file.gcount()));
        return bytes;
    };
    if (auto manifest = ws::plugin::json::parse(readTail(folder / L"plugin.json", 65536))) {
        const auto& v = (*manifest)["version"].toString();
        if (v.size() <= 24 && v.find_first_not_of("0123456789.") == v.npos)
            out << "calendar.version=" << v << "\n";
    }
    const auto logs = folder.parent_path() / L"winshun.calendar.data" / L"diagnostics";
    std::string recent;
    for (auto name : {L"events.1.jsonl", L"events.jsonl"})
        recent += readTail(logs / name, 256 * 1024) + "\n";
    const auto rows = clockreport::events(recent);
    out << "calendar.events (UTC)\n" << (rows.empty() ? "no-readable-clock-events\n" : rows);
}

void rect(std::ostream& out, const RECT& r)
{
    out << r.left << "," << r.top << ".." << r.right << "," << r.bottom;
}

std::vector<HWND> taskbars(DWORD shell)
{
    std::vector<HWND> bars;
    if (shell)
        for (auto cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
            HWND w {};
            while (bars.size() < 16 && (w = FindWindowExW(nullptr, w, cls, nullptr)))
                if (pid(w) == shell)
                    bars.push_back(w);
        }
    return bars;
}

void snapshot(std::ostream& out, DWORD shell, const std::vector<HWND>& bars)
{
    const auto receiver = clockReceiver();
    const auto primary = FindWindowW(L"Shell_TrayWnd", nullptr);
    const auto sender = FindWindowW(link::sender, nullptr);
    const bool owned = shell && pid(receiver) == shell;
    out << "primary=" << !!primary << " shell_match=" << (shell && pid(primary) == shell) << " sender=" << !!sender
        << " receiver=" << (receiver ? link::named(receiver, link::receiver) ? ascii(link::receiver) : "WinShun.Clock.Xaml.12" : "absent")
        << " receiver_in_shell=" << owned;
    if (owned) {
        DWORD_PTR reply {};
        out << " primary_thread="
            << (GetWindowThreadProcessId(receiver, nullptr) == GetWindowThreadProcessId(primary, nullptr));
        SetLastError(0);
        if (SendMessageTimeoutW(receiver, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 300, &reply))
            out << " ping=ok";
        else
            out << " ping_error=" << GetLastError();
    }
    out << "\n";
    for (auto w : bars) {
        RECT r {};
        GetWindowRect(w, &r);
        auto notify = FindWindowExW(w, nullptr, L"TrayNotifyWnd", nullptr);
        auto classic = notify ? FindWindowExW(notify, nullptr, L"TrayClockWClass", nullptr) : nullptr;
        out << (w == primary ? "primary" : "secondary") << " visible=" << !!IsWindowVisible(w)
            << " dpi=" << GetDpiForWindow(w)
            << " classic_clock=" << (classic ? IsWindowVisible(classic) ? "visible" : "hidden" : "absent") << " rect=";
        rect(out, r);
        out << "\n";
    }
}

// Cache only structural properties. Never request UIA Name, Value or HelpText.
struct Tree {
    std::ostringstream report;
    int seen {}, matches {}, errors {}, times {}, dates {};
    void visit(IUIAutomationElement* node, int depth)
    {
        if (!node || depth > 40 || seen >= 1500)
            return;
        ++seen;
        BSTR cls {}, id {};
        node->get_CachedClassName(&cls);
        node->get_CachedAutomationId(&id);
        const auto kind = clockreport::label(cls ? cls : L"");
        const auto token = clockreport::label(id ? id : L"");
        SysFreeString(cls);
        SysFreeString(id);
        times += token == "TimeInnerTextBlock";
        dates += token == "DateInnerTextBlock";
        const auto relevant = [](const std::string& hint) {
            return !hint.empty() && hint != "TextBlock" && hint != "IconView" && hint != "Taskbar";
        };
        if (relevant(kind) || relevant(token)) {
            ++matches;
            RECT r {};
            BOOL hidden {};
            CONTROLTYPEID type {};
            node->get_CachedControlType(&type);
            report << "  depth=" << depth << " type=" << type << " class_hint=" << kind << " id_hint=" << token;
            if (SUCCEEDED(node->get_CachedIsOffscreen(&hidden)))
                report << " offscreen=" << !!hidden;
            if (SUCCEEDED(node->get_CachedBoundingRectangle(&r))) {
                report << " rect=";
                rect(report, r);
            }
            report << "\n";
        }
        ComPtr<IUIAutomationElementArray> children;
        if (FAILED(node->GetCachedChildren(&children))) {
            ++errors;
            return;
        }
        int n {};
        if (children)
            children->get_Length(&n);
        for (int i = 0; i < n && seen < 1500; ++i) {
            ComPtr<IUIAutomationElement> child;
            if (SUCCEEDED(children->GetElement(i, &child)))
                visit(child.Get(), depth + 1);
        }
    }
};

std::string inspect(const std::vector<HWND>& bars)
{
    ComPtr<IUIAutomation> uia;
    ComPtr<IUIAutomationCacheRequest> cache;
    ComPtr<IUIAutomationCondition> raw;
    HRESULT hr = CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    if (SUCCEEDED(hr))
        hr = uia->CreateCacheRequest(&cache);
    if (SUCCEEDED(hr))
        hr = uia->get_RawViewCondition(&raw);
    if (SUCCEEDED(hr))
        hr = cache->put_TreeFilter(raw.Get());
    if (SUCCEEDED(hr))
        hr = cache->put_TreeScope(TreeScope_Subtree);
    for (auto property : {UIA_ClassNamePropertyId, UIA_AutomationIdPropertyId, UIA_ControlTypePropertyId,
             UIA_IsOffscreenPropertyId, UIA_BoundingRectanglePropertyId})
        if (SUCCEEDED(hr))
            hr = cache->AddProperty(property);
    if (FAILED(hr))
        return "UIA.setup=" + hexCode(hr) + "\n";
    std::ostringstream out;
    for (HWND w : bars) {
        ComPtr<IUIAutomationElement> root;
        hr = uia->ElementFromHandleBuildCache(w, cache.Get(), &root);
        out << "UIA.bar=" << (link::named(w, L"Shell_TrayWnd") ? "primary" : "secondary") << " hr=" << hexCode(hr);
        Tree tree;
        if (SUCCEEDED(hr))
            tree.visit(root.Get(), 0);
        out << " nodes=" << tree.seen << " matches=" << tree.matches << " errors=" << tree.errors
            << " time_ids=" << tree.times << " date_ids=" << tree.dates << "\n"
            << tree.report.str();
    }
    return out.str();
}

void collect(std::ostream& out)
{
    const auto start = GetTickCount64();
    const DWORD shell = pid(GetShellWindow());
    const auto bars = taskbars(shell);
    out << "WinShunClockReport v1 | 只读时钟诊断\n"
        << "UIA 是辅助功能视图，无法据此断定内部 XAML 节点是否存在。\n\n";
    environment(out, shell);
    out << "\n[begin]\n";
    snapshot(out, shell, bars);
    // Shell providers can stall. The worker owns its data and has no output file handle.
    std::promise<std::string> result;
    auto future = result.get_future();
    std::thread worker([bars, result = std::move(result)]() mutable noexcept {
        try {
            auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(hr)) {
                result.set_value("UIA.COM=" + hexCode(hr) + "\n");
                return;
            }
            auto report = inspect(bars);
            CoUninitialize();
            result.set_value(std::move(report));
        } catch (...) {
            try {
                result.set_value("UIA.exception\n");
            } catch (...) {
            }
        }
    });
    if (future.wait_for(8s) == std::future_status::ready) {
        worker.join();
        out << future.get();
    } else {
        worker.detach();
        out << "UIA.timeout_ms=8000\n";
    }
    const auto elapsed = GetTickCount64() - start;
    if (elapsed < 5500)
        Sleep(DWORD(5500 - elapsed));
    const auto now = pid(GetShellWindow());
    out << "\n[end] elapsed_ms=" << GetTickCount64() - start << " shell_changed=" << (shell != now) << "\n";
    snapshot(out, now, taskbars(now));
    history(out, FindWindowW(link::sender, nullptr));
}

fs::path save(const fs::path& dir, const std::string& content)
{
    if (dir.empty())
        return {};
    SYSTEMTIME t {};
    GetLocalTime(&t);
    wchar_t name[96] {};
    swprintf_s(name, L"WinShun-clock-%04u%02u%02u-%02u%02u%02u-%lu.txt", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
        t.wSecond, GetCurrentProcessId());
    auto path = dir / name;
    auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    DWORD written {};
    bool ok = WriteFile(file, content.data(), DWORD(content.size()), &written, nullptr) && written == content.size();
    CloseHandle(file);
    return ok ? path : fs::path();
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    const bool quiet = argc == 3 && std::wstring_view(argv[1]) == L"--output-dir";
    if (argc != 1 && !quiet)
        return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        constexpr wchar_t intro[] = L"正在检查任务栏时钟，请保持插件开启，约需 6–10 秒。\r\n"
                                    L"仅读取系统和任务栏信息、时钟诊断事件，不会上传报告。\r\n";
        if (!quiet)
            WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), intro, DWORD(std::size(intro) - 1), nullptr, nullptr);
        std::ostringstream out;
        out << "\xef\xbb\xbf";
        collect(out);
        fs::path file;
        if (quiet)
            file = save(argv[2], out.str());
        else {
            for (auto folder : {&FOLDERID_Desktop, &FOLDERID_Downloads}) {
                PWSTR location {};
                if (SUCCEEDED(SHGetKnownFolderPath(*folder, KF_FLAG_DEFAULT, nullptr, &location)))
                    file = save(location, out.str());
                CoTaskMemFree(location);
                if (!file.empty())
                    break;
            }
        }
        if (!file.empty()) {
            if (!quiet) {
                const auto message = L"已生成报告，请检查后将这个文件发给开发者。\n\n" + file.wstring();
                MessageBoxW(nullptr, message.c_str(), L"Win顺 · 时钟诊断", MB_OK | MB_ICONINFORMATION);
            }
            return 0;
        }
    } catch (...) {
        if (!quiet)
            MessageBoxW(nullptr,
                L"收集异常。请在 Win顺 设置 › 常规 › 诊断日志导出 WinShun-diagnostics.zip 发给开发者。",
                L"Win顺 · 时钟诊断", MB_ICONWARNING);
        return 1;
    }
    if (!quiet)
        MessageBoxW(nullptr, L"报告写入失败，请检查桌面或下载文件夹的写入权限和剩余空间。", L"Win顺 · 时钟诊断",
            MB_ICONWARNING);
    return 1;
}
