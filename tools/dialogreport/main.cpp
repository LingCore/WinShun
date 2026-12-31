// Read-only, time-limited observation of the file picker and its companion.
// No hooks, no input simulation, no capture of control text and no upload.
#include "Events.h"

#include <dwmapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <conio.h>

#include <atomic>
#include <filesystem>
#include <sstream>
#include <set>
#include <vector>

namespace {
namespace fs = std::filesystem;
using report::Object;
using report::Value;
using ws::plugin::json::write;

std::atomic<bool> interrupted = false;
std::atomic<bool> finished = false;

BOOL WINAPI stop(DWORD reason)
{
    interrupted = true;
    if (reason == CTRL_CLOSE_EVENT) {
        for (int i = 0; i < 80 && !finished.load(); ++i)
            Sleep(40);
    }
    return TRUE;
}

struct Handle {
    HANDLE h;
    ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

fs::path known(REFKNOWNFOLDERID id)
{
    PWSTR name = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &name)))
        return {};
    fs::path path(name);
    CoTaskMemFree(name);
    return path;
}

std::string version(const fs::path& path)
{
    if (path.empty() || path.native().starts_with(L"\\\\") || GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED)
        return "?";
    DWORD ignored {};
    const auto size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size || size > 4 * 1024 * 1024)
        return "?";
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* info {};
    UINT bytes {};
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())
        || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &bytes) || bytes < sizeof(*info))
        return "?";
    return std::to_string(HIWORD(info->dwFileVersionMS)) + "." + std::to_string(LOWORD(info->dwFileVersionMS))
        + "." + std::to_string(HIWORD(info->dwFileVersionLS)) + "." + std::to_string(LOWORD(info->dwFileVersionLS));
}

DWORD pidOf(HWND hwnd)
{
    DWORD id {};
    GetWindowThreadProcessId(hwnd, &id);
    return id;
}

const char* role(std::wstring_view exe)
{
    for (const auto& [file, label] : {std::pair {L"WinShun.exe", "winshun"}, {L"msedge.exe", "edge"},
             {L"rustyfiles.exe", "rustyfiles"}, {L"WinShunDialogFixture.exe", "fixture"}, {L"Pulse.exe", "pulse"},
             {L"Listary.exe", "listary"}, {L"explorer.exe", "explorer"}, {L"chrome.exe", "chrome"}})
        if (CompareStringOrdinal(exe.data(), static_cast<int>(exe.size()), file, -1, TRUE) == CSTR_EQUAL)
            return label;
    return "other";
}

fs::path imageOf(DWORD pid)
{
    Handle process {OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    wchar_t path[2048] {};
    DWORD size = static_cast<DWORD>(std::size(path));
    return process.h && QueryFullProcessImageNameW(process.h, 0, path, &size) ? path : L"";
}

int elevated(DWORD pid)
{
    Handle process {OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    Handle token {};
    TOKEN_ELEVATION elevation {};
    DWORD size {};
    if (!process.h || !OpenProcessToken(process.h, TOKEN_QUERY, &token.h)
        || !GetTokenInformation(token.h, TokenElevation, &elevation, sizeof elevation, &size))
        return -1;
    return elevation.TokenIsElevated != 0;
}

DWORD rustyPipe()
{
    // Check availability only. Opening the single-client pipe would compete with Ctrl+G.
    wchar_t user[256] {};
    const DWORD n = GetEnvironmentVariableW(L"USERNAME", user, static_cast<DWORD>(std::size(user)));
    DWORD session {};
    if (!n || n >= std::size(user) || !ProcessIdToSessionId(GetCurrentProcessId(), &session))
        return ERROR_INVALID_DATA;
    CharLowerBuffW(user, n);
    const auto name = std::wstring(L"\\\\.\\pipe\\rustyfiles-state-") + user + L'-' + std::to_wstring(session);
    return WaitNamedPipeW(name.c_str(), NMPWAIT_NOWAIT) ? ERROR_SUCCESS : GetLastError();
}

struct Environment {
    std::map<DWORD, std::string> roles;
    std::set<fs::path> profiles;
    std::string app(HWND window) const
    {
        const auto it = roles.find(pidOf(window));
        return it == roles.end() ? "other" : it->second;
    }

    void scan(std::ostream& out, bool refresh = false)
    {
        Handle snapshot {CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
        PROCESSENTRY32W pe {sizeof pe};
        if (!Process32FirstW(snapshot.h, &pe)) {
            out << "process_snapshot_error=" << GetLastError() << '\n';
            return;
        }
        DWORD session {};
        ProcessIdToSessionId(GetCurrentProcessId(), &session);
        roles.clear();
        std::set<std::string> seen;
        do {
            const std::string label = role(pe.szExeFile);
            DWORD other {};
            if (label == "other" || !ProcessIdToSessionId(pe.th32ProcessID, &other) || other != session)
                continue;
            roles.emplace(pe.th32ProcessID, label);
            if (refresh || (!seen.insert(label).second && label != "winshun"))
                continue;
            const auto path = imageOf(pe.th32ProcessID);
            out << label << " version=" << version(path) << " elevated=" << elevated(pe.th32ProcessID) << '\n';
            if (label == "winshun" && !path.empty() && !path.native().starts_with(L"\\\\")
                && GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED)
                profiles.insert(path.parent_path() / L"data");
        } while (Process32NextW(snapshot.h, &pe));
    }
};

std::wstring windowClass(HWND window)
{
    wchar_t type[128] {};
    if (window)
        GetClassNameW(window, type, static_cast<int>(std::size(type)));
    return type;
}

HWND child(HWND window, std::initializer_list<const wchar_t*> classes)
{
    for (const auto type : classes) {
        if (!window)
            break;
        window = FindWindowExW(window, nullptr, type, nullptr);
    }
    return window;
}

HWND nameBox(HWND window)
{
    const HWND combo = GetDlgItem(window, 0x47c);
    if (auto edit = child(combo, {L"Edit"}))
        return edit;
    if (auto edit = child(combo, {L"ComboBox", L"Edit"}))
        return edit;
    if (auto view = child(window, {L"DUIViewWndClassName", L"DirectUIHWND"})) {
        for (HWND sink = FindWindowExW(view, nullptr, L"FloatNotifySink", nullptr); sink;
             sink = FindWindowExW(view, sink, L"FloatNotifySink", nullptr))
            if (auto edit = child(sink, {L"ComboBox", L"Edit"}))
                return edit;
    }
    return GetDlgItem(window, 0x480);
}

Value rect(const RECT& r)
{
    return Value::Array {int(r.left), int(r.top), int(r.right), int(r.bottom)};
}

Object windowState(HWND window)
{
    RECT r {};
    GetWindowRect(window, &r);
    DWORD cloak {};
    const HRESULT result = DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloak, sizeof cloak);
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    Object state {{"rect", rect(r)}, {"dpi", int(GetDpiForWindow(window))}, {"visible", IsWindowVisible(window) != FALSE},
        {"iconic", IsIconic(window) != FALSE}, {"screen", MonitorFromRect(&r, MONITOR_DEFAULTTONULL) != nullptr},
        {"cloak", SUCCEEDED(result) ? static_cast<int>(cloak) : -1},
        {"topmost", (style & WS_EX_TOPMOST) != 0}, {"no_activate", (style & WS_EX_NOACTIVATE) != 0},
        {"transparent", (style & WS_EX_TRANSPARENT) != 0}, {"enabled", IsWindowEnabled(window) != FALSE},
        {"front", GetForegroundWindow() == window}, {"hung", IsHungAppWindow(window) != FALSE}};
    BYTE alpha {};
    DWORD flags {};
    if ((style & WS_EX_LAYERED) && GetLayeredWindowAttributes(window, nullptr, &alpha, &flags) && (flags & LWA_ALPHA))
        state["alpha"] = int(alpha);
    return state;
}

Value editState(HWND edit)
{
    if (!edit)
        return {};
    return Object {{"visible", IsWindowVisible(edit) != FALSE}, {"enabled", IsWindowEnabled(edit) != FALSE},
        {"readonly", (GetWindowLongPtrW(edit, GWL_STYLE) & ES_READONLY) != 0}, {"unicode", IsWindowUnicode(edit) != FALSE}};
}

struct Windows {
    const Environment& env;
    std::vector<HWND> dialogs;
    std::vector<HWND> tools;
    bool failed = false;

    static BOOL CALLBACK visit(HWND window, LPARAM param)
    {
        auto& self = *reinterpret_cast<Windows*>(param);
        try {
            if (self.env.app(window) == "winshun" && (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
                && windowClass(window).starts_with(L"Qt")) {
                self.tools.push_back(window);
            } else if (IsWindowVisible(window) && windowClass(window) == L"#32770"
                && (self.env.app(window) == "edge" || child(window, {L"WorkerW", L"ReBarWindow32", L"Address Band Root"}))) {
                self.dialogs.push_back(window);
            }
        } catch (...) {
            self.failed = true;
            return FALSE;
        }
        return TRUE;
    }
};

// A generic "Win顺" window title is shared by several tools. Report candidates,
// not a guessed identity. Three hit tests distinguish coverage from cloaking.
Value candidates(const Windows& windows, HWND picker)
{
    Value::Array result;
    RECT dialog {};
    GetWindowRect(picker, &dialog);
    for (const HWND bar : windows.tools) {
        RECT r {};
        if (!GetWindowRect(bar, &r) || r.right - r.left < 220 || r.bottom - r.top < 20)
            continue;
        const bool nearby = r.right >= dialog.left - 100 && r.left <= dialog.right + 100
            && r.bottom >= dialog.top - 100 && r.top <= dialog.bottom + 100;
        if (!nearby && !IsWindowVisible(bar))
            continue;
        auto state = windowState(bar);
        state["near"] = nearby;
        state["elevated"] = elevated(pidOf(bar));
        Value::Array hits;
        for (int i : {1, 5, 9}) {
            POINT p {r.left + (r.right - r.left) * i / 10, r.top + std::min<LONG>(25, (r.bottom - r.top) / 2)};
            const HWND hit = GetAncestor(WindowFromPoint(p), GA_ROOT);
            hits.emplace_back(hit == bar ? "self" : hit == picker ? "dialog" : windows.env.app(hit));
        }
        state["hits"] = hits;
        result.emplace_back(state);
        if (result.size() == 8)
            break;
    }
    return result;
}

Object describe(HWND picker, const Windows& windows)
{
    const HWND band = child(picker, {L"WorkerW", L"ReBarWindow32", L"Address Band Root", L"msctls_progress32"});
    const HWND crumbs = child(band, {L"Breadcrumb Parent", L"ToolbarWindow32"});
    const HWND address = child(band, {L"ComboBoxEx32", L"ComboBox", L"Edit"});
    const HWND name = nameBox(picker);
    auto info = windowState(picker);
    info["host"] = windows.env.app(picker);
    info["host_elevated"] = elevated(pidOf(picker));
    info["foreground"] = windows.env.app(GetForegroundWindow());
    info["name"] = editState(name);
    info["address"] = editState(address);
    info["band"] = band != nullptr;
    info["crumbs"] = crumbs && IsWindowVisible(crumbs);
    info["crumbs_populated"] = crumbs && GetWindowTextLengthW(crumbs) > 0;
    info["ok_enabled"] = IsWindowEnabled(GetDlgItem(picker, IDOK)) != FALSE;
    info["candidates"] = candidates(windows, picker);
    GUITHREADINFO thread {sizeof thread};
    const DWORD id = GetWindowThreadProcessId(picker, nullptr);
    if (id && GetGUIThreadInfo(id, &thread)) {
        const HWND focus = thread.hwndFocus;
        info["focus"] = !focus ? "none" : focus == name ? "name" : focus == address ? "address"
            : focus == crumbs ? "crumbs" : IsChild(picker, focus) ? "child" : "outside";
        info["capture"] = thread.hwndCapture != nullptr;
        info["menu"] = (thread.flags & GUI_INMENUMODE) != 0;
    }
    return info;
}

struct Track {
    unsigned number = 0;
    ULONGLONG nextProbe = 0;
    std::string previous;
};

void sample(Track& track, HWND picker, const Windows& windows, ULONGLONG now, std::ostream& out)
{
    const auto state = write(describe(picker, windows));
    if (state != track.previous) {
        out << now << " #" << track.number << ' ' << state << '\n';
        track.previous = state;
    }
    if (now < track.nextProbe)
        return;
    // Check the OS hung flag against an actual bounded response. Never send
    // text, click, Enter, or OK, even if the dialog answers.
    const auto begin = GetTickCount64();
    DWORD_PTR ignored {};
    SetLastError(0);
    const bool answered = SendMessageTimeoutW(picker, WM_NULL, 0, 0, SMTO_BLOCK | SMTO_ERRORONEXIT, 80, &ignored) != 0;
    const auto error = answered ? 0UL : GetLastError();
    const auto elapsed = GetTickCount64() - begin;
    const auto reply = write(Object {{"answered", answered}, {"error", error}, {"hung_after", IsHungAppWindow(picker) != FALSE},
        {"rusty_pipe_error", rustyPipe()}, {"slow", elapsed >= 30}});
    out << now << " #" << track.number << " ping_ms=" << elapsed << ' ' << reply << '\n';
    track.nextProbe = now + (answered ? 400 : 1000);
}

void journal(std::ostream& out, const fs::path& path, unsigned long long start, int& count)
{
    Handle f {CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (f.h == INVALID_HANDLE_VALUE) {
        const auto code = GetLastError();
        if (code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND)
            out << "journal_open_error=" << code << '\n';
        return;
    }
    LARGE_INTEGER length {};
    if (GetFileType(f.h) != FILE_TYPE_DISK || !GetFileSizeEx(f.h, &length))
        return;
    LARGE_INTEGER offset {};
    offset.QuadPart = std::max<LONGLONG>(0, length.QuadPart - 2 * 1024 * 1024);
    if (!SetFilePointerEx(f.h, offset, nullptr, FILE_BEGIN))
        return;
    std::string bytes(static_cast<size_t>(length.QuadPart - offset.QuadPart), '\0');
    DWORD read {};
    if (!ReadFile(f.h, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr)) {
        out << "journal_read_error=" << GetLastError() << '\n';
        return;
    }
    bytes.resize(read);
    out << "journal_read=1\n";
    std::istringstream lines(std::move(bytes));
    std::string line;
    while (std::getline(lines, line) && count < 200) {
        if (line.size() > 65536 || (line.find("dialog-") == std::string::npos && line.find("rustyfiles-state") == std::string::npos))
            continue;
        const auto safe = report::eventLine(line, start);
        if (!safe.empty()) {
            out << safe << '\n';
            ++count;
        }
    }
}

void settings(std::ostream& out, const fs::path& ini)
{
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES)
        return;
    const auto read = [&](const wchar_t* key) {
        wchar_t buf[2048] {};
        GetPrivateProfileStringW(L"Launcher", key, L"", buf, static_cast<DWORD>(std::size(buf)), ini.c_str());
        return std::wstring(buf);
    };
    Object flags;
    for (const auto& [key, field] : {std::pair {L"DialogBar", "bar"}, {L"DialogJump", "jump"},
             {L"DialogAutoJump", "auto"}, {L"DialogRememberFolder", "remember"}, {L"DialogTyping", "typing"}}) {
        const auto value = read(key);
        if (value == L"true" || value == L"false")
            flags[field] = value == L"true";
    }
    auto excluded = read(L"DialogBarExcludedApps");
    CharLowerBuffW(excluded.data(), static_cast<DWORD>(excluded.size()));
    flags["edge_listed"] = excluded.find(L"msedge.exe") != std::wstring::npos;
    const auto when = read(L"DialogAutoJumpWhen");
    flags["auto_when"] = when == L"back" ? "back" : when == L"open" ? "open" : "default/unknown";
    const auto shortcut = read(L"DialogJumpHotkey");
    if (!shortcut.empty())
        flags["default_shortcut"] = _wcsicmp(shortcut.c_str(), L"Ctrl+G") == 0;
    const auto place = read(L"DialogBarPlace");
    flags["place"] = place == L"below" ? "below" : place == L"left" ? "left" : place == L"right" ? "right" : "auto/unknown";
    out << "settings " << write(flags) << '\n';
}

BOOL CALLBACK monitor(HMONITOR id, HDC, LPRECT, LPARAM data)
{
    MONITORINFO info {sizeof info};
    if (GetMonitorInfoW(id, &info)) {
        try {
            *reinterpret_cast<std::ostream*>(data) << "screen=" << write(rect(info.rcMonitor))
                << " work=" << write(rect(info.rcWork)) << '\n';
        } catch (...) {
            return FALSE;
        }
    }
    return TRUE;
}

void say(const wchar_t* line)
{
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), line, static_cast<DWORD>(wcslen(line)), nullptr, nullptr);
}

std::string collect(bool test, const fs::path& testDir, bool& found)
{
    Environment env;
    std::ostringstream out;
    out << "\xef\xbb\xbfWinShunDialogReport 1 | 时间为启动后毫秒，负值为此前一分钟的相关日志\n";
    wchar_t sys[MAX_PATH] {};
    GetSystemDirectoryW(sys, MAX_PATH);
    out << "windows=" << version(fs::path(sys) / L"user32.dll") << " reporter_elevated=" << elevated(GetCurrentProcessId())
        << " rusty_pipe_error=" << rustyPipe() << '\n';
    EnumDisplayMonitors(nullptr, nullptr, monitor, reinterpret_cast<LPARAM>(static_cast<std::ostream*>(&out)));
    env.scan(out);
    const auto start = report::utc();
    const auto begin = GetTickCount64();
    std::map<HWND, Track> active;
    unsigned serial = 0;
    ULONGLONG lastSeen = 0;
    ULONGLONG nextScan = 3000;
    while (true) {
        const auto now = GetTickCount64() - begin;
        if (interrupted || now >= (test ? 5000u : 90000u) || (!test && _kbhit() && _getch() == '\r'))
            break;
        if (now >= nextScan) {
            env.scan(out, true);
            nextScan = now + 5000;
        }
        Windows windows {env, {}, {}};
        SetLastError(0);
        const BOOL enumerated = EnumWindows(Windows::visit, reinterpret_cast<LPARAM>(&windows));
        const DWORD error = GetLastError();
        if (windows.failed || (!enumerated && error && error != ERROR_NO_MORE_FILES)) {
            out << now << " enumeration_error=" << error << '\n';
            break;
        }
        std::erase_if(active, [&](const auto& entry) {
            if (std::ranges::find(windows.dialogs, entry.first) != windows.dialogs.end())
                return false;
            out << now << " #" << entry.second.number << " hidden_or_closed\n";
            return true;
        });
        for (HWND picker : windows.dialogs) {
            auto& track = active[picker];
            if (!track.number) {
                track.number = ++serial;
                if (!env.roles.contains(pidOf(picker)))
                    env.scan(out, true);
                if (!test)
                    say(L"已检测到窗口。请照常操作，完成后回到这里按回车。\r\n");
            }
            sample(track, picker, windows, now, out);
            lastSeen = now;
        }
        if (serial && now > lastSeen + 5000)
            break;
        if (out.tellp() > 2 * 1024 * 1024) {
            out << "sample_limit=1\n";
            break;
        }
        Sleep(active.empty() ? 110 : 65);
    }
    found = serial > 0;
    out << "duration_ms=" << GetTickCount64() - begin << " windows=" << serial << "\nend_snapshot\n";
    if (!interrupted)
        env.scan(out);
    if (test)
        env.profiles = {testDir};
    else {
        for (const auto folder : {&FOLDERID_LocalAppData, &FOLDERID_RoamingAppData}) {
            const auto path = known(*folder);
            if (!path.empty() && GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED)
                env.profiles.insert(path / L"WinShun");
        }
    }
    int count = 0;
    for (const auto& profile : env.profiles) {
        settings(out, profile / L"WinShun.ini");
        settings(out, profile / L"WinShun" / L"WinShun.ini");
        for (const auto file : {L"events.1.jsonl", L"events.jsonl"})
            journal(out, profile / L"diagnostics" / file, start, count);
    }
    out << "matching_events=" << count << '\n';
    return out.str();
}

fs::path save(const fs::path& folder, const std::string& data)
{
    if (folder.empty())
        return {};
    SYSTEMTIME t {};
    GetLocalTime(&t);
    wchar_t file[112] {};
    swprintf_s(file, L"WinShun-dialog-%04u%02u%02u-%02u%02u%02u-%lu.txt", t.wYear, t.wMonth, t.wDay,
        t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId());
    const auto path = folder / file;
    Handle f {CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (f.h == INVALID_HANDLE_VALUE)
        return {};
    DWORD written {};
    if (!WriteFile(f.h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) || written != data.size())
        return {};
    return path;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    const bool test = argc == 3 && std::wstring_view(argv[1]) == L"--sample";
    if (argc != 1 && !test)
        return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!test)
        SetConsoleCtrlHandler(stop, TRUE);
    try {
        if (!test)
            say(L"Win顺 · 文件对话框诊断（90 秒内自动结束）\r\n\r\n"
                L"保持 Win顺 运行，现在去 Edge 打开“另存为”。\r\n"
                L"搜索条出现就选一次文件夹。再按一次 Ctrl+G 对照，不用保存文件。\r\n"
                L"取消对话框后等 5 秒，或回到这里按回车结束。\r\n\r\n"
                L"只记录窗口状态和跳转诊断，不记录文件名、路径或输入内容，不自动上传。\r\n");
        bool found = false;
        const fs::path dir = test ? fs::path(argv[2]) : fs::path();
        const auto data = collect(test, dir, found);
        auto file = save(test ? dir : known(FOLDERID_Desktop), data);
        if (!test && file.empty())
            file = save(known(FOLDERID_Downloads), data);
        finished = true;
        if (!file.empty()) {
            if (!test && !interrupted) {
                const auto message = std::wstring(found ? L"诊断已完成。" : L"未检测到标准对话框，已保留可用的环境和跳转记录。")
                    + L"请检查后把这一份文件发到原反馈里。\n\n" + file.wstring();
                MessageBoxW(nullptr, message.c_str(), L"Win顺 · 文件对话框诊断", MB_OK | MB_ICONINFORMATION);
            }
            return 0;
        }
    } catch (...) {
        if (test)
            return 3;
    }
    if (!test)
        MessageBoxW(nullptr, L"报告未能保存。请检查桌面、下载文件夹的写入权限和剩余空间。如果仍有问题，请从 Win顺 设置 › 常规 › 诊断日志导出诊断包。",
            L"Win顺 · 文件对话框诊断", MB_OK | MB_ICONWARNING);
    return 1;
}
