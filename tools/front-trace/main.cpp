// WinShunFrontTrace: a stand-alone recorder for "double Ctrl / Shift has a
// problem" reports where the journal cannot say who took the front.
//
// It writes, to a text file beside itself:
//   - every window that comes to the front (class, program, rights, whether a
//     mouse button is down, how long ago the last key and click were);
//   - Win顺's own windows shown, hidden, cloaked and uncloaked (to see a
//     window hidden from outside);
//   - the modifier keys by name, any other key only as "key", mouse buttons;
//   - a key that reads as held down at two modifier releases in a row.
// Nothing typed is kept: no key other than Ctrl, Shift, Alt and Win is named.
//
// Raw Input and WinEvent hooks only (out of context): no low-level hook, so
// it slows no key and changes nothing about who gets the front.
//
// Build (PowerShell, after . .\scripts\devshell.ps1):
//   cl /nologo /std:c++20 /O2 /MT /utf-8 /EHsc /W4 tools\front-trace\main.cpp
//      /Fe:dist\front-trace\WinShunFrontTrace.exe /Fo:build\front-trace\
//      user32.lib advapi32.lib dwmapi.lib shell32.lib

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <dwmapi.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cwchar>
#include <format>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

HANDLE g_log = INVALID_HANDLE_VALUE;
std::wstring g_logPath;
DWORD g_startTick = 0;
SYSTEMTIME g_startWall {};
DWORD g_mainThread = 0;

// What Raw Input last saw, for the lines about the front.
DWORD g_lastKeyDown = 0;
std::wstring g_lastKeyName;
DWORD g_lastButtonDown = 0;
bool g_anyKey = false;
bool g_anyButton = false;

HWND g_lastFront = nullptr;

std::string utf8(const std::wstring& text)
{
    if (text.empty())
        return {};
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

void say(const std::wstring& text)
{
    DWORD written = 0;
    ::WriteConsoleW(::GetStdHandle(STD_OUTPUT_HANDLE), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

// One line: the wall clock, ms since the start, the text.
void line(DWORD tick, const std::wstring& text)
{
    if (g_log == INVALID_HANDLE_VALUE)
        return;
    const auto since = static_cast<std::int32_t>(tick - g_startTick);
    FILETIME start {};
    ::SystemTimeToFileTime(&g_startWall, &start);
    ULARGE_INTEGER at {};
    at.LowPart = start.dwLowDateTime;
    at.HighPart = start.dwHighDateTime;
    at.QuadPart += static_cast<std::int64_t>(since) * 10000;
    FILETIME moved {at.LowPart, at.HighPart};
    SYSTEMTIME wall {};
    ::FileTimeToSystemTime(&moved, &wall);
    const std::string out = utf8(std::format(L"{:02}:{:02}:{:02}.{:03} {:>8} {}\r\n", wall.wHour, wall.wMinute, wall.wSecond,
        wall.wMilliseconds, since, text));
    DWORD written = 0;
    ::WriteFile(g_log, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
}

void line(const std::wstring& text)
{
    line(::GetTickCount(), text);
}

std::wstring baseName(const std::wstring& path)
{
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

struct Program {
    std::wstring name; // "explorer.exe"; "?(错误 5)" when it cannot be asked
    std::wstring rights; // "普通", "管理员", "系统", "低", "读不到(错误 5)"
};

Program programOf(DWORD pid)
{
    Program p;
    if (pid == 0)
        return {L"?(无进程)", L"?"};
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        const DWORD error = ::GetLastError();
        return {std::format(L"?(打不开进程，错误 {})", error), std::format(L"读不到(错误 {})", error)};
    }
    wchar_t path[1024] {};
    DWORD size = static_cast<DWORD>(std::size(path));
    p.name = ::QueryFullProcessImageNameW(process, 0, path, &size) ? baseName(path)
                                                                  : std::format(L"?(错误 {})", ::GetLastError());
    HANDLE token = nullptr;
    if (!::OpenProcessToken(process, TOKEN_QUERY, &token)) {
        p.rights = std::format(L"读不到(错误 {})", ::GetLastError());
    } else {
        std::array<BYTE, 128> buffer {};
        DWORD needed = 0;
        if (::GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), static_cast<DWORD>(buffer.size()), &needed)) {
            const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.data());
            const DWORD rid = *::GetSidSubAuthority(label->Label.Sid, *::GetSidSubAuthorityCount(label->Label.Sid) - 1);
            p.rights = rid >= SECURITY_MANDATORY_SYSTEM_RID ? L"系统"
                : rid >= SECURITY_MANDATORY_HIGH_RID        ? L"管理员"
                : rid >= SECURITY_MANDATORY_MEDIUM_RID      ? L"普通"
                                                            : L"低";
            p.rights += std::format(L"(0x{:X})", rid);
        } else {
            p.rights = std::format(L"读不到(错误 {})", ::GetLastError());
        }
        ::CloseHandle(token);
    }
    ::CloseHandle(process);
    return p;
}

std::wstring classOf(HWND window)
{
    wchar_t name[256] {};
    ::GetClassNameW(window, name, static_cast<int>(std::size(name)));
    return name;
}

// "类名 (程序.exe, 权限, 进程 123)"; the title is left out: it may hold a file's name.
std::wstring describe(HWND window)
{
    if (!window)
        return L"(没有窗口)";
    if (!::IsWindow(window))
        return std::format(L"0x{:X} (窗口已不存在)", reinterpret_cast<std::uintptr_t>(window));
    DWORD pid = 0;
    ::GetWindowThreadProcessId(window, &pid);
    const Program p = programOf(pid);
    BOOL cloaked = FALSE;
    ::DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    return std::format(L"0x{:X} {} ({}, {}, 进程 {}{}{}{})", reinterpret_cast<std::uintptr_t>(window), classOf(window), p.name,
        p.rights, pid, ::IsWindowVisible(window) ? L"" : L", 不可见", cloaked ? L", 隐身" : L"",
        ::IsIconic(window) ? L", 最小化" : L"");
}

bool isWinShun(DWORD pid)
{
    static std::unordered_map<DWORD, bool> known;
    if (const auto it = known.find(pid); it != known.end())
        return it->second;
    std::wstring name = programOf(pid).name;
    std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
    const bool ours = name.starts_with(L"winshun") && !name.starts_with(L"winshunfronttrace");
    if (known.size() > 4096)
        known.clear(); // process ids are used again
    known[pid] = ours;
    return ours;
}

std::wstring ago(bool any, DWORD then, DWORD now)
{
    return any ? std::format(L"{} ms 前", static_cast<std::int32_t>(now - then)) : std::wstring(L"还没见过");
}

// What a line about the front says besides the window: was it a click, a key, or neither.
std::wstring inputFacts(DWORD now)
{
    const bool left = ::GetAsyncKeyState(VK_LBUTTON) & 0x8000;
    const bool right = ::GetAsyncKeyState(VK_RBUTTON) & 0x8000;
    const bool middle = ::GetAsyncKeyState(VK_MBUTTON) & 0x8000;
    std::wstring buttons = left || right || middle
        ? std::format(L"按着{}{}{}", left ? L"左" : L"", right ? L"右" : L"", middle ? L"中" : L"")
        : std::wstring(L"都松着");
    LASTINPUTINFO last {sizeof last};
    const std::wstring system = ::GetLastInputInfo(&last) ? std::format(L"{} ms 前", static_cast<std::int32_t>(now - last.dwTime))
                                                         : std::wstring(L"?");
    POINT pt {};
    ::GetCursorPos(&pt);
    const HWND under = ::GetAncestor(::WindowFromPoint(pt), GA_ROOT);
    return std::format(L"鼠标键{}；上次按键 {}（{}）；上次鼠标按下 {}；系统上次输入 {}；鼠标下面是 {}", buttons,
        ago(g_anyKey, g_lastKeyDown, now), g_lastKeyName.empty() ? L"-" : g_lastKeyName,
        ago(g_anyButton, g_lastButtonDown, now), system, describe(under));
}

void frontChanged(HWND front, DWORD time, const wchar_t* how)
{
    if (front == g_lastFront)
        return;
    g_lastFront = front;
    line(time, std::format(L"前台 → {} [{}] | {}", describe(front), how, inputFacts(time)));
}

void CALLBACK onForeground(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD time)
{
    frontChanged(window, time, L"事件");
    // The event's window and the one in front can differ (a child, or one gone already).
    if (const HWND now = ::GetForegroundWindow(); now != window)
        frontChanged(now, time, L"事件后实际");
}

// Win顺's top-level windows shown, hidden, cloaked, uncloaked.
void CALLBACK onObject(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD time)
{
    if (object != OBJID_WINDOW || child != CHILDID_SELF || !window || ::GetAncestor(window, GA_ROOT) != window)
        return;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(window, &pid);
    if (pid == 0 || !isWinShun(pid))
        return;
    const wchar_t* what = event == EVENT_OBJECT_SHOW ? L"显示"
        : event == EVENT_OBJECT_HIDE                 ? L"隐藏"
        : event == EVENT_OBJECT_CLOAKED              ? L"隐身"
        : event == EVENT_OBJECT_UNCLOAKED            ? L"现身"
                                                     : L"?";
    line(time, std::format(L"Win顺窗口{} {} | 此刻前台 {}", what, describe(window), describe(::GetForegroundWindow())));
}

// ---- keys -------------------------------------------------------------------

struct Modifier {
    const wchar_t* name;
    bool down = false;
    bool clean = false; // nothing else pressed since it went down
    DWORD downAt = 0;
    bool tapped = false; // one clean tap waits for a second
    DWORD tapUpAt = 0;
};
std::array<Modifier, 3> g_modifiers {{{L"Ctrl"}, {L"Shift"}, {L"Alt"}}};
std::set<UINT> g_heldLastTime; // keys that read as down at the modifier release before

// A key that reads as down, its press never let go: at two releases in a row.
void lookForStuckKeys(DWORD time)
{
    std::set<UINT> held;
    for (UINT vk = 0x08; vk <= 0xEF; ++vk) {
        const bool modifier = vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || (vk >= VK_LSHIFT && vk <= VK_RMENU)
            || vk == VK_LWIN || vk == VK_RWIN;
        const bool inputMethod = (vk >= 0x15 && vk <= 0x1F && vk != VK_ESCAPE) || vk == 0xE5 || vk == 0xE7;
        if (!modifier && !inputMethod && (::GetAsyncKeyState(static_cast<int>(vk)) & 0x8000))
            held.insert(vk);
    }
    for (const UINT vk : held) {
        if (g_heldLastTime.contains(vk))
            line(time, std::format(L"!! 有个键一直读成按着：虚拟键码 0x{:02X}（连续两次松开修饰键时都按着）", vk));
    }
    g_heldLastTime = std::move(held);
}

void onKeyboard(const RAWKEYBOARD& key, bool device, DWORD time)
{
    if (key.VKey == 0xFF)
        return; // part of an escaped sequence, not a key
    const bool up = key.Flags & RI_KEY_BREAK;
    const bool e0 = key.Flags & RI_KEY_E0;
    int modifier = -1;
    std::wstring name = L"key";
    switch (key.VKey) {
    case VK_CONTROL:
        modifier = 0;
        name = e0 ? L"RCtrl" : L"LCtrl";
        break;
    case VK_SHIFT:
        modifier = 1;
        name = key.MakeCode == 0x36 ? L"RShift" : L"LShift";
        break;
    case VK_MENU:
        modifier = 2;
        name = e0 ? L"RAlt" : L"LAlt";
        break;
    case VK_LWIN:
    case VK_RWIN:
        name = L"Win";
        break;
    default:
        break;
    }
    // A key held repeats its press: said once.
    static std::array<bool, 256> down {};
    const std::size_t slot = (key.VKey & 0xFF);
    const bool repeat = !up && down[slot];
    down[slot] = !up;
    if (repeat)
        return;
    if (!up) {
        g_lastKeyDown = time;
        g_lastKeyName = name;
        g_anyKey = true;
    }
    line(time, std::format(L"键 {}{}{}", name, up ? L"↑" : L"↓", device ? L"" : L"（程序发的，不是键盘）"));

    for (int i = 0; i < 3; ++i) {
        Modifier& m = g_modifiers[static_cast<std::size_t>(i)];
        if (i != modifier) {
            if (!up) { // another key pressed: no tap of this one
                m.clean = false;
                m.tapped = false;
            }
            continue;
        }
        if (!up) {
            m.down = true;
            m.clean = true;
            m.downAt = time;
            if (m.tapped && static_cast<std::int32_t>(time - m.tapUpAt) > 500)
                m.tapped = false; // too late for a second
            continue;
        }
        if (!m.down)
            continue;
        m.down = false;
        const auto held = static_cast<std::int32_t>(time - m.downAt);
        if (!m.clean || held > 300) {
            m.tapped = false;
            continue;
        }
        if (m.tapped) {
            m.tapped = false;
            line(time, std::format(L"=== 看到一次双击 {}（第二下按了 {} ms）| 此刻前台 {}", m.name, held, describe(::GetForegroundWindow())));
        } else {
            m.tapped = true;
            m.tapUpAt = time;
        }
    }
    if (up && modifier >= 0)
        lookForStuckKeys(time);
}

void onMouse(const RAWMOUSE& mouse, bool device, DWORD time)
{
    const USHORT flags = mouse.usButtonFlags;
    if (flags == 0)
        return; // a move
    std::wstring what;
    const auto add = [&](USHORT bit, const wchar_t* text) {
        if (flags & bit)
            what += text;
    };
    add(RI_MOUSE_LEFT_BUTTON_DOWN, L" 左↓");
    add(RI_MOUSE_LEFT_BUTTON_UP, L" 左↑");
    add(RI_MOUSE_RIGHT_BUTTON_DOWN, L" 右↓");
    add(RI_MOUSE_RIGHT_BUTTON_UP, L" 右↑");
    add(RI_MOUSE_MIDDLE_BUTTON_DOWN, L" 中↓");
    add(RI_MOUSE_MIDDLE_BUTTON_UP, L" 中↑");
    add(RI_MOUSE_BUTTON_4_DOWN, L" 侧键4↓");
    add(RI_MOUSE_BUTTON_4_UP, L" 侧键4↑");
    add(RI_MOUSE_BUTTON_5_DOWN, L" 侧键5↓");
    add(RI_MOUSE_BUTTON_5_UP, L" 侧键5↑");
    add(RI_MOUSE_WHEEL, L" 滚轮");
    add(RI_MOUSE_HWHEEL, L" 横向滚轮");
    constexpr USHORT kDowns = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_DOWN
        | RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN;
    if (flags & kDowns) {
        g_lastButtonDown = time;
        g_anyButton = true;
        for (Modifier& m : g_modifiers) { // a key used with the mouse is no tap
            m.clean = false;
            m.tapped = false;
        }
    }
    POINT pt {};
    ::GetCursorPos(&pt);
    line(time, std::format(L"鼠标{}{} | 鼠标下面是 {}", what, device ? L"" : L"（程序发的，不是鼠标/触摸板）",
        (flags & kDowns) ? describe(::GetAncestor(::WindowFromPoint(pt), GA_ROOT)) : std::wstring(L"-")));
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_INPUT) {
        alignas(8) BYTE buffer[256] {};
        UINT size = sizeof buffer;
        if (::GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buffer, &size, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1)) {
            const auto* input = reinterpret_cast<const RAWINPUT*>(buffer);
            const auto time = static_cast<DWORD>(::GetMessageTime());
            if (input->header.dwType == RIM_TYPEKEYBOARD)
                onKeyboard(input->data.keyboard, input->header.hDevice != nullptr, time);
            else if (input->header.dwType == RIM_TYPEMOUSE)
                onMouse(input->data.mouse, input->header.hDevice != nullptr, time);
        }
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_TIMER) {
        // A change of the front that came with no event.
        frontChanged(::GetForegroundWindow(), ::GetTickCount(), L"无事件，定时看到");
        return 0;
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---- the start of the file ----------------------------------------------------

void writeHeader()
{
    line(L"WinShunFrontTrace 1：记录谁拿走了前台、Win顺 的窗口有没有被藏起来、修饰键和鼠标键。不记打了什么字。");
    {
        using Rtl = LONG(WINAPI*)(OSVERSIONINFOW*);
        OSVERSIONINFOW version {sizeof version};
        if (const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll")) {
            if (const auto get = reinterpret_cast<Rtl>(reinterpret_cast<void*>(::GetProcAddress(ntdll, "RtlGetVersion"))))
                get(&version);
        }
        line(std::format(L"Windows {}.{}.{}；本程序权限 {}；双击间隔上限按 500 ms、单次按住上限按 300 ms 算（只用来在记录里做标记）",
            version.dwMajorVersion, version.dwMinorVersion, version.dwBuildNumber, programOf(::GetCurrentProcessId()).rights));
    }
    std::set<std::wstring> names;
    const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry {sizeof entry};
        for (BOOL more = ::Process32FirstW(snapshot, &entry); more; more = ::Process32NextW(snapshot, &entry)) {
            names.insert(entry.szExeFile);
            std::wstring lower = entry.szExeFile;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
            if (lower.starts_with(L"winshun") && !lower.starts_with(L"winshunfronttrace"))
                line(std::format(L"Win顺 进程：{} 进程 {} 权限 {}", entry.szExeFile, entry.th32ProcessID,
                    programOf(entry.th32ProcessID).rights));
        }
        ::CloseHandle(snapshot);
    }
    std::wstring all;
    for (const std::wstring& name : names)
        all += (all.empty() ? L"" : L", ") + name;
    line(L"正在运行的程序（只有文件名）：" + all);
    line(L"开始时的前台：" + describe(::GetForegroundWindow()));
    line(L"---- 以下每行：时间 | 开始后的毫秒 | 事件 ----");
}

bool openLog()
{
    wchar_t self[1024] {};
    ::GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    std::wstring folder = self;
    folder.erase(folder.find_last_of(L"\\/") + 1);
    wchar_t temp[512] {};
    ::GetTempPathW(static_cast<DWORD>(std::size(temp)), temp);
    for (const std::wstring& where : {folder, std::wstring(temp)}) {
        const std::wstring path = where + L"WinShun-前台记录.txt";
        g_log = ::CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (g_log != INVALID_HANDLE_VALUE) {
            g_logPath = path;
            const BYTE bom[] {0xEF, 0xBB, 0xBF};
            DWORD written = 0;
            ::WriteFile(g_log, bom, sizeof bom, &written, nullptr);
            return true;
        }
    }
    return false;
}

} // namespace

int wmain()
{
    g_mainThread = ::GetCurrentThreadId();
    g_startTick = ::GetTickCount();
    ::GetLocalTime(&g_startWall);
    ::SetConsoleTitleW(L"Win顺 前台记录");
    if (!openLog()) {
        say(L"没法创建记录文件（程序所在文件夹和临时文件夹都写不了）。请把本程序放到桌面再运行。\r\n按回车退出。");
        wchar_t c[8];
        DWORD read = 0;
        ::ReadConsoleW(::GetStdHandle(STD_INPUT_HANDLE), c, 1, &read, nullptr);
        return 1;
    }
    writeHeader();

    WNDCLASSW type {};
    type.lpfnWndProc = wndProc;
    type.hInstance = ::GetModuleHandleW(nullptr);
    type.lpszClassName = L"WinShunFrontTrace";
    ::RegisterClassW(&type);
    const HWND window = ::CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
    const RAWINPUTDEVICE devices[] {
        {0x01, 0x06, RIDEV_INPUTSINK, window}, // keyboards
        {0x01, 0x02, RIDEV_INPUTSINK, window}, // mice, touchpads
    };
    if (!window || !::RegisterRawInputDevices(devices, 2, sizeof(RAWINPUTDEVICE)))
        line(std::format(L"!! 听不到键盘和鼠标（错误 {}）：下面只有窗口的记录", ::GetLastError()));
    const HWINEVENTHOOK front = ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, onForeground, 0, 0,
        WINEVENT_OUTOFCONTEXT);
    const HWINEVENTHOOK shown = ::SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr, onObject, 0, 0,
        WINEVENT_OUTOFCONTEXT);
    const HWINEVENTHOOK cloaked = ::SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, onObject, 0, 0,
        WINEVENT_OUTOFCONTEXT);
    if (!front)
        line(std::format(L"!! 前台变化的通知装不上（错误 {}）：靠定时查看", ::GetLastError()));
    g_lastFront = ::GetForegroundWindow();
    ::SetTimer(window, 1, 30, nullptr);

    say(L"Win顺 前台记录 —— 正在记录，请不要关这个窗口。\r\n\r\n"
        L"请照平时那样做：\r\n"
        L"  1. 点一下别的窗口或桌面，然后双击 Ctrl（或你设的 Shift）呼出搜索框；\r\n"
        L"  2. 出不出问题都多试几次（至少 5 次），在桌面上、在平时常用的软件里各试几次；\r\n"
        L"  3. 试完回到这个窗口，按回车结束。\r\n\r\n"
        L"只记录：哪个窗口到了前台、Ctrl/Shift/Alt/Win 和鼠标键的按下松开。\r\n"
        L"别的键只记“按了一个键”，不记是哪个键，也不记窗口标题和内容。\r\n"
        L"最长记录 10 分钟，到时间自动结束。\r\n\r\n"
        L"试完后按回车…");

    std::thread([] {
        wchar_t c[8];
        DWORD read = 0;
        ::ReadConsoleW(::GetStdHandle(STD_INPUT_HANDLE), c, 1, &read, nullptr);
        ::PostThreadMessageW(g_mainThread, WM_QUIT, 0, 0);
    }).detach();
    std::thread([] {
        ::Sleep(10 * 60 * 1000);
        ::PostThreadMessageW(g_mainThread, WM_QUIT, 1, 0);
    }).detach();

    MSG msg {};
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    line(msg.wParam == 1 ? L"---- 到 10 分钟，结束 ----" : L"---- 按了回车，结束 ----");
    if (front)
        ::UnhookWinEvent(front);
    if (shown)
        ::UnhookWinEvent(shown);
    if (cloaked)
        ::UnhookWinEvent(cloaked);
    ::CloseHandle(g_log);
    g_log = INVALID_HANDLE_VALUE;

    say(L"\r\n\r\n记录好了：\r\n  " + g_logPath + L"\r\n\r\n已在文件夹里选中它，请把这个 txt 文件发回来。\r\n");
    const std::wstring select = L"/select,\"" + g_logPath + L"\"";
    ::ShellExecuteW(nullptr, L"open", L"explorer.exe", select.c_str(), nullptr, SW_SHOWNORMAL);
    ::Sleep(4000);
    return 0;
}
