// The always-on-top plugin (src/topmost-plugin): which windows count for the
// list and for the shortcut (Pins: listed, pinnable, resolveForeground), the
// switch itself (setPinned), the line round a window on top (Border), pill
// placement and rendering (Note), and end-to-end JSON-RPC behavior of
// WinShunTopmost.exe against real cross-process off-screen test windows.

#include "Border.h"
#include "Note.h"
#include "Pins.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTest>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Qt::StringLiterals;

using namespace topmost;

namespace {

// A top-level window of this process. Positioned off-screen when shown so tests
// never flash over the user's desktop.
struct TestWindow {
    HWND hwnd = nullptr;
    explicit TestWindow(const wchar_t* title, DWORD exStyle = 0, HWND owner = nullptr, bool showOffscreen = false,
        DWORD style = WS_OVERLAPPEDWINDOW, int w = 200, int h = 120)
        : hwnd(::CreateWindowExW(exStyle, L"STATIC", title, style,
              showOffscreen ? -12000 : 0, showOffscreen ? -12000 : 0, w, h, owner, nullptr,
              ::GetModuleHandleW(nullptr), nullptr))
    {
        if (hwnd && showOffscreen)
            ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        // Drain messages on the appless test thread so Windows never flags our
        // own TestWindow as hung on slower machines.
        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            ::DispatchMessageW(&msg);
    }
    ~TestWindow()
    {
        if (hwnd)
            ::DestroyWindow(hwnd);
    }
};

// Child process mode ("--window-fixture"): creates real off-screen windows of
// every relevant Win32 shape in a separate OS process (so f.ours == false from
// tst_topmost's perspective), prints their handles as one JSON object line on
// stdout, pumps Win32 messages, and handles simple move/minimize/restore/top
// commands from stdin until EOF.
int runWindowFixture()
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HINSTANCE inst = ::GetModuleHandleW(nullptr);
    std::vector<HWND> ownedCleanup;
    const auto make = [&](const wchar_t* cls, const wchar_t* title, DWORD style, DWORD exStyle,
                          int x, int y, int w, int h, HWND parentOrOwner, bool show) -> HWND {
        const HWND hw = ::CreateWindowExW(exStyle, cls, title, style, x, y, w, h, parentOrOwner, nullptr, inst, nullptr);
        if (hw) {
            ownedCleanup.push_back(hw);
            if (show)
                ::ShowWindow(hw, SW_SHOWNOACTIVATE);
        }
        return hw;
    };

    // Keep off-screen yet well within Win32 coordinate limits so DWM/MonitorFromWindow work cleanly.
    const HWND normal = make(L"STATIC", L"FixtureNormal_7741", WS_OVERLAPPEDWINDOW, 0, -12000, -12000, 420, 260, nullptr, true);
    const HWND childCtrl = make(L"STATIC", L"Child", WS_CHILD | WS_VISIBLE, 0, 10, 10, 80, 24, normal, true);
    const HWND cover = make(L"STATIC", L"FixtureCover_7741", WS_OVERLAPPEDWINDOW, 0, -11950, -11950, 300, 200, nullptr, true);

    const HWND hiddenOwner = make(L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, -12000, -12000, 100, 100, nullptr, false);
    const HWND hiddenOwned = make(L"STATIC", L"FixtureHiddenOwner_7741", WS_OVERLAPPEDWINDOW, 0, -11900, -12000, 320, 200, hiddenOwner, true);

    const HWND visibleOwner = make(L"STATIC", L"FixtureVisibleOwner_7741", WS_OVERLAPPEDWINDOW, 0, -11800, -12000, 360, 240, nullptr, true);
    const HWND modelessOwned = make(L"STATIC", L"FixtureModeless_7741", WS_OVERLAPPEDWINDOW, 0, -11780, -11980, 240, 160, visibleOwner, true);

    const HWND modalOwner = make(L"STATIC", L"FixtureModalOwner_7741", WS_OVERLAPPEDWINDOW, 0, -11700, -12000, 360, 240, nullptr, true);
    const HWND modalDialog = make(L"STATIC", L"FixtureModalDialog_7741", WS_OVERLAPPEDWINDOW, 0, -11680, -11980, 240, 160, modalOwner, true);
    ::EnableWindow(modalOwner, FALSE);

    const HWND toolWin = make(L"STATIC", L"FixtureTool_7741", WS_OVERLAPPEDWINDOW, WS_EX_TOOLWINDOW, -11600, -12000, 240, 140, nullptr, true);
    const HWND untitledWin = make(L"STATIC", L"", WS_POPUP, 0, -11500, -12000, 300, 200, nullptr, true);
    const HWND zeroWin = make(L"STATIC", L"FixtureZero_7741", WS_POPUP, 0, -11400, -12000, 0, 0, nullptr, true);
    const HWND noActWin = make(L"STATIC", L"FixtureNoAct_7741", WS_POPUP, WS_EX_NOACTIVATE, -11300, -12000, 200, 120, nullptr, true);
    const HWND minimizedWin = make(L"STATIC", L"FixtureMinimized_7741", WS_OVERLAPPEDWINDOW, 0, -11200, -12000, 300, 200, nullptr, true);
    ::ShowWindow(minimizedWin, SW_MINIMIZE);
    const HWND transientOwned = make(L"ComboLBox", L"", WS_POPUP, WS_EX_TOOLWINDOW, -11980, -11980, 140, 80, normal, true);

    WNDCLASSEXW uwpClass {sizeof uwpClass};
    uwpClass.lpfnWndProc = ::DefWindowProcW;
    uwpClass.hInstance = inst;
    uwpClass.lpszClassName = L"ApplicationFrameWindow";
    ::RegisterClassExW(&uwpClass);
    const HWND uwpFrame = make(L"ApplicationFrameWindow", L"FixtureUwpFrame_7741", WS_OVERLAPPEDWINDOW, 0, -11100, -12000, 320, 220, nullptr, true);

    auto hex = [](HWND h) { return std::to_string(reinterpret_cast<std::uintptr_t>(h)); };
    std::ostringstream out;
    out << "{"
        << "\"pid\":" << ::GetCurrentProcessId() << ","
        << "\"normal\":" << hex(normal) << ","
        << "\"childCtrl\":" << hex(childCtrl) << ","
        << "\"cover\":" << hex(cover) << ","
        << "\"hiddenOwner\":" << hex(hiddenOwner) << ","
        << "\"hiddenOwned\":" << hex(hiddenOwned) << ","
        << "\"visibleOwner\":" << hex(visibleOwner) << ","
        << "\"modelessOwned\":" << hex(modelessOwned) << ","
        << "\"modalOwner\":" << hex(modalOwner) << ","
        << "\"modalDialog\":" << hex(modalDialog) << ","
        << "\"toolWin\":" << hex(toolWin) << ","
        << "\"untitledWin\":" << hex(untitledWin) << ","
        << "\"zeroWin\":" << hex(zeroWin) << ","
        << "\"noActWin\":" << hex(noActWin) << ","
        << "\"minimizedWin\":" << hex(minimizedWin) << ","
        << "\"transientOwned\":" << hex(transientOwned) << ","
        << "\"uwpFrame\":" << hex(uwpFrame)
        << "}\n";
    const std::string line = out.str();
    DWORD written = 0;
    ::WriteFile(::GetStdHandle(STD_OUTPUT_HANDLE), line.data(), static_cast<DWORD>(line.size()), &written, nullptr);

    const DWORD mainThreadId = ::GetCurrentThreadId();
    std::mutex cmdMutex;
    std::deque<std::string> cmds;
    std::thread reader([&] {
        std::string buf;
        char chunk[512];
        DWORD got = 0;
        const HANDLE in = ::GetStdHandle(STD_INPUT_HANDLE);
        while (::ReadFile(in, chunk, sizeof chunk, &got, nullptr) && got > 0) {
            buf.append(chunk, got);
            for (std::size_t nl = buf.find('\n'); nl != std::string::npos; nl = buf.find('\n')) {
                {
                    const std::lock_guard lock(cmdMutex);
                    cmds.push_back(buf.substr(0, nl));
                }
                buf.erase(0, nl + 1);
                ::PostThreadMessageW(mainThreadId, WM_APP + 10, 0, 0);
            }
        }
        ::PostThreadMessageW(mainThreadId, WM_QUIT, 0, 0);
    });

    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_APP + 10) {
            for (;;) {
                std::string cmd;
                {
                    const std::lock_guard lock(cmdMutex);
                    if (cmds.empty())
                        break;
                    cmd = std::move(cmds.front());
                    cmds.pop_front();
                }
                std::istringstream is(cmd);
                std::string op;
                std::uintptr_t raw = 0;
                is >> op >> raw;
                const HWND target = reinterpret_cast<HWND>(raw);
                if (op == "move") {
                    int x = 0, y = 0, w = 0, h = 0;
                    is >> x >> y >> w >> h;
                    ::SetWindowPos(target, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
                } else if (op == "minimize") {
                    ::ShowWindow(target, SW_MINIMIZE);
                } else if (op == "restore") {
                    ::ShowWindow(target, SW_SHOWNOACTIVATE);
                    if (::IsIconic(target))
                        ::ShowWindow(target, SW_RESTORE);
                } else if (op == "top") {
                    ::SetWindowPos(target, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                } else if (op == "raise") {
                    ::SetWindowPos(target, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                } else if (op == "untop") {
                    ::SetWindowPos(target, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                } else if (op == "destroy") {
                    ::DestroyWindow(target);
                }
                const char ack[] = "ok\n";
                DWORD aw = 0;
                ::WriteFile(::GetStdHandle(STD_OUTPUT_HANDLE), ack, sizeof(ack) - 1, &aw, nullptr);
            }
            continue;
        }
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    reader.join();
    ::EnableWindow(modalOwner, TRUE);
    for (auto it = ownedCleanup.rbegin(); it != ownedCleanup.rend(); ++it) {
        if (::IsWindow(*it))
            ::DestroyWindow(*it);
    }
    return 0;
}

class FixtureProcess {
public:
    bool start()
    {
        wchar_t exe[MAX_PATH] {};
        if (!::GetModuleFileNameW(nullptr, exe, MAX_PATH))
            return false;
        SECURITY_ATTRIBUTES sa {sizeof sa, nullptr, TRUE};
        HANDLE childIn = nullptr;
        HANDLE childOut = nullptr;
        if (!::CreatePipe(&childIn, &m_inWrite, &sa, 0))
            return false;
        if (!::CreatePipe(&m_outRead, &childOut, &sa, 0)) {
            ::CloseHandle(childIn);
            return false;
        }
        ::SetHandleInformation(m_inWrite, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(m_outRead, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si {sizeof si};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = childIn;
        si.hStdOutput = childOut;
        si.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
        std::wstring cmd = std::wstring(L"\"") + exe + L"\" --window-fixture";
        const BOOL ok = ::CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &m_pi);
        ::CloseHandle(childIn);
        ::CloseHandle(childOut);
        if (!ok)
            return false;
        m_reader = std::thread([this] { readLoop(); });
        const std::string line = nextLine(5000);
        const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(line));
        if (!doc.isObject())
            return false;
        const QJsonObject o = doc.object();
        pid = static_cast<DWORD>(o.value(u"pid"_s).toInteger());
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (it.key() != u"pid")
                handles[it.key().toStdString()] = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(it.value().toInteger()));
        }
        return pid != 0 && !handles.empty();
    }

    ~FixtureProcess()
    {
        if (m_inWrite) {
            ::CloseHandle(m_inWrite);
            m_inWrite = nullptr;
        }
        if (m_pi.hProcess) {
            if (::WaitForSingleObject(m_pi.hProcess, 3000) == WAIT_TIMEOUT)
                ::TerminateProcess(m_pi.hProcess, 1);
            ::CloseHandle(m_pi.hProcess);
            ::CloseHandle(m_pi.hThread);
        }
        if (m_outRead) {
            ::CancelIoEx(m_outRead, nullptr);
            ::CloseHandle(m_outRead);
            m_outRead = nullptr;
        }
        if (m_reader.joinable())
            m_reader.join();
    }

    HWND get(const char* name) const
    {
        const auto it = handles.find(name);
        return it == handles.end() ? nullptr : it->second;
    }

    bool command(const std::string& cmd)
    {
        if (!m_inWrite)
            return false;
        const std::string line = cmd + "\n";
        DWORD written = 0;
        if (!::WriteFile(m_inWrite, line.data(), static_cast<DWORD>(line.size()), &written, nullptr))
            return false;
        return nextLine(3000) == "ok";
    }

    DWORD pid = 0;
    std::map<std::string, HWND> handles;

private:
    void readLoop()
    {
        std::string buf;
        char chunk[1024];
        DWORD got = 0;
        while (m_outRead && ::ReadFile(m_outRead, chunk, sizeof chunk, &got, nullptr) && got > 0) {
            buf.append(chunk, got);
            for (std::size_t nl = buf.find('\n'); nl != std::string::npos; nl = buf.find('\n')) {
                {
                    const std::lock_guard lock(m_mutex);
                    m_lines.push_back(buf.substr(0, nl));
                }
                buf.erase(0, nl + 1);
            }
        }
    }

    std::string nextLine(int timeoutMs)
    {
        const ULONGLONG until = ::GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
        while (::GetTickCount64() < until) {
            {
                const std::lock_guard lock(m_mutex);
                if (!m_lines.empty()) {
                    std::string s = std::move(m_lines.front());
                    m_lines.pop_front();
                    return s;
                }
            }
            ::Sleep(10);
        }
        return {};
    }

    PROCESS_INFORMATION m_pi {};
    HANDLE m_inWrite = nullptr;
    HANDLE m_outRead = nullptr;
    std::thread m_reader;
    std::mutex m_mutex;
    std::deque<std::string> m_lines;
};

// All WinShunTopmostBorder windows belonging to `pid` (optionally visible only).
std::vector<HWND> borderStripsOf(DWORD pid, bool visibleOnly)
{
    struct Ctx {
        DWORD pid;
        bool visibleOnly;
        std::vector<HWND> out;
    } ctx {pid, visibleOnly, {}};
    ::EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD owner = 0;
            ::GetWindowThreadProcessId(hwnd, &owner);
            wchar_t name[64] {};
            ::GetClassNameW(hwnd, name, 64);
            if (owner == c->pid && std::wstring_view(name) == L"WinShunTopmostBorder"
                && (!c->visibleOnly || ::IsWindowVisible(hwnd)))
                c->out.push_back(hwnd);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.out;
}

int stripWindows()
{
    return static_cast<int>(borderStripsOf(::GetCurrentProcessId(), false).size());
}

HWND findNoteWindow(DWORD pid)
{
    struct Ctx {
        DWORD pid;
        HWND found = nullptr;
    } ctx {pid};
    ::EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD owner = 0;
            ::GetWindowThreadProcessId(hwnd, &owner);
            wchar_t name[64] {};
            ::GetClassNameW(hwnd, name, 64);
            if (owner == c->pid && std::wstring_view(name) == L"WinShunTopmostNote") {
                c->found = hwnd;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

// True when `top` appears strictly above `bottom` in Z-order.
bool isAboveInZOrder(HWND top, HWND bottom)
{
    for (HWND cur = ::GetWindow(bottom, GW_HWNDPREV); cur; cur = ::GetWindow(cur, GW_HWNDPREV)) {
        if (cur == top)
            return true;
    }
    return false;
}

// A window 800 x 600 at (100, 50) on a 1920 x 1080 monitor.
Shape plain()
{
    Shape s;
    s.frame = {100, 50, 900, 650};
    s.monitor = {0, 0, 1920, 1080};
    s.work = {0, 0, 1920, 1040};
    s.shown = true;
    s.framed = true;
    s.roundsCorners = true;
    return s;
}

bool same(const RECT& a, const RECT& b)
{
    return ::EqualRect(&a, &b) != FALSE;
}

Facts ordinary()
{
    Facts f;
    f.visible = true;
    f.titled = true;
    f.sized = true;
    return f;
}

// Drives WinShunTopmost.exe over stdio pipes with a reader thread so waiting
// for answers never blocks on a stuck pipe.
class PluginSession {
public:
    bool start(const wchar_t* exe)
    {
        SECURITY_ATTRIBUTES sa {sizeof sa, nullptr, TRUE};
        HANDLE childIn = nullptr;
        HANDLE childOut = nullptr;
        if (!::CreatePipe(&childIn, &m_inWrite, &sa, 0))
            return false;
        if (!::CreatePipe(&m_outRead, &childOut, &sa, 0)) {
            ::CloseHandle(childIn);
            return false;
        }
        ::SetHandleInformation(m_inWrite, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(m_outRead, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si {sizeof si};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = childIn;
        si.hStdOutput = childOut;
        si.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
        std::wstring cmd = L"\"";
        cmd += exe;
        cmd += L"\"";
        const BOOL ok = ::CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &m_pi);
        ::CloseHandle(childIn);
        ::CloseHandle(childOut);
        if (!ok)
            return false;
        m_reader = std::thread([this] { readLoop(); });
        return true;
    }

    ~PluginSession()
    {
        closeInput();
        if (m_pi.hProcess) {
            if (::WaitForSingleObject(m_pi.hProcess, 3000) == WAIT_TIMEOUT)
                ::TerminateProcess(m_pi.hProcess, 1);
            ::CloseHandle(m_pi.hProcess);
            ::CloseHandle(m_pi.hThread);
        }
        if (m_outRead) {
            ::CancelIoEx(m_outRead, nullptr);
            ::CloseHandle(m_outRead);
            m_outRead = nullptr;
        }
        if (m_reader.joinable())
            m_reader.join();
    }

    DWORD pid() const { return m_pi.dwProcessId; }

    void closeInput()
    {
        if (m_inWrite) {
            ::CloseHandle(m_inWrite);
            m_inWrite = nullptr;
        }
    }

    bool send(QJsonObject msg)
    {
        if (!m_inWrite)
            return false;
        msg.insert(u"jsonrpc"_s, u"2.0"_s);
        const QByteArray bytes = QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n';
        DWORD written = 0;
        return ::WriteFile(m_inWrite, bytes.constData(), static_cast<DWORD>(bytes.size()), &written, nullptr) != FALSE
            && written == static_cast<DWORD>(bytes.size());
    }

    QJsonObject request(int id, const QString& method, const QJsonObject& params = {}, int timeoutMs = 4000)
    {
        if (!send({{u"id"_s, id}, {u"method"_s, method}, {u"params"_s, params}}))
            return {};
        const ULONGLONG until = ::GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
        while (::GetTickCount64() < until) {
            QJsonObject line = popLine();
            if (line.isEmpty()) {
                MSG msg;
                while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    ::TranslateMessage(&msg);
                    ::DispatchMessageW(&msg);
                }
                ::Sleep(10);
                continue;
            }
            handleAsync(line);
            if (line.value(u"id"_s).toInt(-1) == id && !line.contains(u"method"_s))
                return line;
        }
        return {};
    }

    void drain(int ms)
    {
        const ULONGLONG until = ::GetTickCount64() + static_cast<ULONGLONG>(ms);
        while (::GetTickCount64() < until) {
            QJsonObject line = popLine();
            if (!line.isEmpty())
                handleAsync(line);
            else
                ::Sleep(10);
        }
    }

    DWORD waitExit(DWORD timeoutMs = 3000)
    {
        if (!m_pi.hProcess || ::WaitForSingleObject(m_pi.hProcess, timeoutMs) != WAIT_OBJECT_0)
            return static_cast<DWORD>(-1);
        DWORD code = static_cast<DWORD>(-1);
        ::GetExitCodeProcess(m_pi.hProcess, &code);
        return code;
    }

    QJsonObject hotkeyErrors;
    std::vector<QString> logs;
    std::vector<QJsonObject> seen;

private:
    QJsonObject popLine()
    {
        const std::lock_guard lock(m_mutex);
        if (m_lines.empty())
            return {};
        QJsonObject line = m_lines.front();
        m_lines.pop_front();
        return line;
    }

    void handleAsync(const QJsonObject& line)
    {
        seen.push_back(line);
        const QString method = line.value(u"method"_s).toString();
        if (method == u"winshun/tool") {
            const QString tool = line.value(u"params"_s).toObject().value(u"name"_s).toString();
            send({{u"id"_s, line.value(u"id"_s)},
                {u"result"_s, tool == u"register_hotkeys" ? QJsonObject {{u"errors"_s, hotkeyErrors}} : QJsonObject {}}});
        } else if (method == u"winshun/log") {
            logs.push_back(line.value(u"params"_s).toObject().value(u"text"_s).toString());
        }
    }

    void readLoop()
    {
        std::string buffer;
        char chunk[4096];
        DWORD got = 0;
        while (m_outRead && ::ReadFile(m_outRead, chunk, sizeof chunk, &got, nullptr) && got > 0) {
            buffer.append(chunk, got);
            for (std::size_t nl = buffer.find('\n'); nl != std::string::npos; nl = buffer.find('\n')) {
                const QByteArray raw(buffer.data(), static_cast<qsizetype>(nl));
                buffer.erase(0, nl + 1);
                const QJsonDocument doc = QJsonDocument::fromJson(raw);
                if (doc.isObject()) {
                    const std::lock_guard lock(m_mutex);
                    m_lines.push_back(doc.object());
                }
            }
        }
    }

    PROCESS_INFORMATION m_pi {};
    HANDLE m_inWrite = nullptr;
    HANDLE m_outRead = nullptr;
    std::thread m_reader;
    std::mutex m_mutex;
    std::deque<QJsonObject> m_lines;
};

} // namespace

class TopmostTest : public QObject {
    Q_OBJECT

private slots:
    // As Alt+Tab lists them: seen, titled, no dialog of a visible window or
    // tool window unless it says it belongs on the taskbar. Windows owned by a
    // hidden dummy owner (Delphi, WeChat, QQ, Qt/Electron) count as standalone.
    void whichWindowsCount()
    {
        QVERIFY(listed(ordinary()));
        Facts f = ordinary();
        f.visible = false;
        QVERIFY(!listed(f));
        f = ordinary();
        f.cloaked = true; // on another virtual desktop
        QVERIFY(!listed(f));
        f = ordinary();
        f.titled = false;
        QVERIFY(!listed(f));
        f = ordinary();
        f.shell = true; // the desktop, a taskbar, Start
        QVERIFY(!listed(f));
        f = ordinary();
        f.transient = true; // popup menu, tooltip, XAML flyout, WinShun tool popup
        QVERIFY(!listed(f));
        f = ordinary();
        f.ours = true; // the plugin's own note
        QVERIFY(!listed(f));
        f = ordinary();
        f.noActivate = true; // an overlay
        QVERIFY(!listed(f));
        f = ordinary();
        f.toolWindow = true;
        QVERIFY(!listed(f));
        f.appWindow = true;
        QVERIFY(listed(f));
        // Owned by a visible window (a dialog): not listed unless WS_EX_APPWINDOW.
        f = ordinary();
        f.owned = true;
        f.ownerVisible = true;
        QVERIFY(!listed(f));
        f.appWindow = true;
        QVERIFY(listed(f));
        f.noActivate = true;
        QVERIFY(!listed(f));
        // Owned by a hidden dummy / tray-minimized owner: listed as a standalone app window.
        f = ordinary();
        f.owned = true;
        f.ownerVisible = false;
        QVERIFY(listed(f));
        f.toolWindow = true;
        QVERIFY(!listed(f));
    }

    // Foreground windows the shortcut may keep on top: broader than Alt+Tab so
    // floating tool windows, popped-out owned windows, and untitled frameless
    // windows are never rejected with "前面没有可以置顶的窗口".
    void whichForegroundWindowsCanPin()
    {
        QVERIFY(pinnable(ordinary()));

        Facts f = ordinary();
        f.owned = true;
        f.ownerVisible = false; // hidden-owner app (WeChat, QQ, Delphi, Qt)
        QVERIFY(pinnable(f));

        f = ordinary();
        f.owned = true;
        f.ownerVisible = true; // popped-out chat, PiP, floating dialog
        QVERIFY(pinnable(f));

        f = ordinary();
        f.toolWindow = true; // sticky note, mini player, floating tool
        QVERIFY(pinnable(f));

        f = ordinary();
        f.titled = false; // frameless custom-drawn app / media viewer
        QVERIFY(pinnable(f));

        f = ordinary();
        f.sized = false; // 0x0 helper window
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.iconic = true; // minimized
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.visible = false;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.cloaked = true;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.shell = true;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.transient = true;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.noActivate = true;
        QVERIFY(!pinnable(f));

        f = ordinary();
        f.ours = true;
        QVERIFY(!pinnable(f));
    }

    void factsOfARealWindow()
    {
        const TestWindow window(L"置顶测试窗口");
        QVERIFY(window.hwnd);
        Facts f = factsOf(window.hwnd);
        QVERIFY(!f.visible && f.titled && f.sized && !f.owned && !f.ownerVisible && !f.toolWindow && !f.shell && !f.transient && f.ours);
        QVERIFY(!isElevatedWindow(window.hwnd));

        // Diagnostic facts must not leak the window title.
        const std::string diag = describeFacts(window.hwnd);
        QVERIFY(diag.find("class=Static") != std::string::npos);
        QVERIFY(diag.find("置顶测试窗口") == std::string::npos);
        QCOMPARE(QString::fromStdString(describeFacts(nullptr)), u"hwnd=null"_s);

        const TestWindow tool(L"工具窗口", WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        f = factsOf(tool.hwnd);
        QVERIFY(f.toolWindow && f.noActivate);

        const TestWindow untitled(L"");
        QVERIFY(!factsOf(untitled.hwnd).titled);

        // Owned by a hidden owner vs visible owner vs disabled visible owner (modal).
        const TestWindow hiddenOwner(L"");
        const TestWindow standaloneOwned(L"独立子窗", 0, hiddenOwner.hwnd);
        f = factsOf(standaloneOwned.hwnd);
        QVERIFY(f.owned && !f.ownerVisible && !f.ownerDisabled);

        const TestWindow visibleOwner(L"主窗口", 0, nullptr, true);
        const TestWindow dialogOwned(L"对话框", 0, visibleOwner.hwnd, true);
        f = factsOf(dialogOwned.hwnd);
        QVERIFY(f.owned && f.ownerVisible && !f.ownerDisabled);
        ::EnableWindow(visibleOwner.hwnd, FALSE);
        f = factsOf(dialogOwned.hwnd);
        QVERIFY(f.owned && f.ownerVisible && f.ownerDisabled);
        ::EnableWindow(visibleOwner.hwnd, TRUE);

        QVERIFY(factsOf(::GetShellWindow()).shell || !::GetShellWindow());
        QVERIFY(!listed(factsOf(nullptr)));
        QVERIFY(!pinnable(factsOf(nullptr)));
    }

    // Real cross-process resolution of every window shape (separate OS process
    // so f.ours == false, pumping a live Win32 message loop).
    void crossProcessForegroundResolution()
    {
        FixtureProcess fx;
        QVERIFY(fx.start());

        const HWND normal = fx.get("normal");
        const HWND childCtrl = fx.get("childCtrl");
        const HWND hiddenOwned = fx.get("hiddenOwned");
        const HWND modelessOwned = fx.get("modelessOwned");
        const HWND modalOwner = fx.get("modalOwner");
        const HWND modalDialog = fx.get("modalDialog");
        const HWND toolWin = fx.get("toolWin");
        const HWND untitledWin = fx.get("untitledWin");
        const HWND zeroWin = fx.get("zeroWin");
        const HWND noActWin = fx.get("noActWin");
        const HWND minimizedWin = fx.get("minimizedWin");
        const HWND transientOwned = fx.get("transientOwned");
        QVERIFY(normal && childCtrl && hiddenOwned && modelessOwned && modalOwner && modalDialog && toolWin && untitledWin
            && zeroWin && noActWin && minimizedWin && transientOwned);

        // Normal window and child control inside it.
        QCOMPARE(resolveForeground(normal), normal);
        QCOMPARE(resolveForeground(childCtrl), normal);

        // Hidden-owner standalone window (WeChat/QQ/Delphi/Qt): BOTH listed and pinnable!
        QVERIFY(listed(factsOf(hiddenOwned)));
        QCOMPARE(resolveForeground(hiddenOwned), hiddenOwned);

        // Modeless owned secondary window (popped-out chat, PiP, Find): pins itself!
        QVERIFY(!listed(factsOf(modelessOwned)));
        QCOMPARE(resolveForeground(modelessOwned), modelessOwned);

        // Modal dialog disabling its visible owner: resolves to its owner!
        QCOMPARE(resolveForeground(modalDialog), modalOwner);

        // Floating tool window and untitled frameless window: pinnable by shortcut!
        QVERIFY(!listed(factsOf(toolWin)));
        QCOMPARE(resolveForeground(toolWin), toolWin);
        QVERIFY(!listed(factsOf(untitledWin)));
        QCOMPARE(resolveForeground(untitledWin), untitledWin);

        // Transient dropdown owned by normal window: walks owner chain to normal!
        QCOMPARE(resolveForeground(transientOwned), normal);

        // Non-pinnable windows: 0x0 helper, WS_EX_NOACTIVATE overlay, minimized.
        QCOMPARE(resolveForeground(zeroWin), HWND(nullptr));
        QCOMPARE(resolveForeground(noActWin), HWND(nullptr));
        QCOMPARE(resolveForeground(minimizedWin), HWND(nullptr));

        // Fallback on transient null foreground: used only if fallback is still usable.
        QCOMPARE(resolveForeground(nullptr, normal), normal);
        QCOMPARE(resolveForeground(nullptr, minimizedWin), HWND(nullptr));
        QCOMPARE(resolveForeground(nullptr, nullptr), HWND(nullptr));

        // Cross-process pinning actually toggles WS_EX_TOPMOST on hidden-owner,
        // modeless owned, tool, and untitled windows.
        for (const HWND target : {normal, hiddenOwned, modelessOwned, toolWin, untitledWin}) {
            QCOMPARE(setPinned(target, true), Result::Done);
            QVERIFY(pinned(target));
            QCOMPARE(setPinned(target, false), Result::Done);
            QVERIFY(!pinned(target));
        }

        // Pinning an owner window keeps its visible owned dialog in the same
        // topmost band so dialogs are never buried behind their owner.
        const HWND visibleOwner = fx.get("visibleOwner");
        QVERIFY(visibleOwner);
        QCOMPARE(setPinned(visibleOwner, true), Result::Done);
        QVERIFY(pinned(visibleOwner));
        QTRY_VERIFY(pinned(modelessOwned));
        QCOMPARE(setPinned(visibleOwner, false), Result::Done);
        QVERIFY(!pinned(visibleOwner));
        QTRY_VERIFY(!pinned(modelessOwned));

        // UWP ApplicationFrameWindow resolves its inner child window's PID for
        // program/icon display while keeping w.pid equal to the frame's own PID.
        // Create and destroy the child on a short-lived thread with a message
        // pump so cross-process SetParent never leaves unread messages on the
        // appless test main thread (which would make IsHungAppWindow true).
        const HWND uwpFrame = fx.get("uwpFrame");
        QVERIFY(uwpFrame);
        QCOMPARE(contentPidOf(normal, fx.pid), fx.pid);
        QCOMPARE(contentPidOf(uwpFrame, fx.pid), fx.pid); // no different-PID child yet
        {
            std::promise<HWND> ready;
            std::promise<void> done;
            auto doneFuture = done.get_future();
            std::thread childThread([&] {
                const HWND inner = ::CreateWindowExW(0, L"STATIC", L"Core", WS_POPUP, -11100, -12000, 100, 80, nullptr, nullptr,
                    ::GetModuleHandleW(nullptr), nullptr);
                if (inner)
                    ::SetParent(inner, uwpFrame);
                ready.set_value(inner);
                while (doneFuture.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready) {
                    MSG msg;
                    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                        ::DispatchMessageW(&msg);
                }
                if (inner) {
                    ::SetParent(inner, nullptr);
                    ::DestroyWindow(inner);
                }
            });
            const HWND inner = ready.get_future().get();
            const auto finishThread = qScopeGuard([&] {
                done.set_value();
                childThread.join();
            });
            QVERIFY(inner);
            QCOMPARE(contentPidOf(uwpFrame, fx.pid), ::GetCurrentProcessId());
            const Window described = describe(uwpFrame);
            QCOMPARE(described.pid, fx.pid); // preserved for stale-handle checks
            QCOMPARE(QString::fromStdWString(described.program).toLower(), u"tst_topmost.exe"_s);
        }

        // ownProcessElevated() matches TokenElevation on this process.
        HANDLE token = nullptr;
        QVERIFY(::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token));
        TOKEN_ELEVATION elev {};
        DWORD size = 0;
        QVERIFY(::GetTokenInformation(token, TokenElevation, &elev, sizeof elev, &size));
        ::CloseHandle(token);
        QCOMPARE(ownProcessElevated(), elev.TokenIsElevated != 0);
    }

    // The switch: on, off, asked twice, owned windows, and a window that has gone.
    void onTopAndOff()
    {
        HWND gone = nullptr;
        {
            const TestWindow window(L"置顶测试窗口");
            QVERIFY(window.hwnd);
            gone = window.hwnd;
            QVERIFY(!pinned(window.hwnd));
            QCOMPARE(setPinned(window.hwnd, true), Result::Done);
            QVERIFY(pinned(window.hwnd));
            QVERIFY(::GetWindowLongPtrW(window.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST);
            QCOMPARE(setPinned(window.hwnd, true), Result::Done); // as it is already
            QVERIFY(pinned(window.hwnd));
            QVERIFY(!::IsWindowVisible(window.hwnd)); // changed, never shown or activated
            QCOMPARE(setPinned(window.hwnd, false), Result::Done);
            QVERIFY(!pinned(window.hwnd));
        }
        QCOMPARE(setPinned(gone, true), Result::Gone);
        QCOMPARE(setPinned(nullptr, true), Result::Gone);

        // Owned window with hidden owner pins and unpins cleanly on its own.
        const TestWindow hiddenOwner(L"");
        const TestWindow owned(L"弹出窗口", 0, hiddenOwner.hwnd, true);
        QCOMPARE(setPinned(owned.hwnd, true), Result::Done);
        QVERIFY(pinned(owned.hwnd));
        QVERIFY(!pinned(hiddenOwner.hwnd));
        QCOMPARE(setPinned(owned.hwnd, false), Result::Done);
        QVERIFY(!pinned(owned.hwnd));
    }

    void describedAndFound()
    {
        const TestWindow window(L"季度报告 Report.docx");
        const Window w = describe(window.hwnd);
        QCOMPARE(QString::fromStdWString(w.title), u"季度报告 Report.docx"_s);
        QCOMPARE(w.pid, ::GetCurrentProcessId());
        QCOMPARE(QString::fromStdWString(w.program).toLower(), u"tst_topmost.exe"_s);
        QVERIFY(QString::fromStdWString(w.path).endsWith(u"tst_topmost.exe"_s, Qt::CaseInsensitive));
        QVERIFY(!w.pinned);
        QVERIFY(matches(w, L""));
        QVERIFY(matches(w, lowered(L"REPORT")));
        QVERIFY(matches(w, L"季度"));
        QVERIFY(matches(w, L"tst_top"));
        QVERIFY(!matches(w, L"合同"));
    }

    // The user's windows as they are now: every one counts by the rule, none
    // is this test's (hidden).
    void theWindowsThereAre()
    {
        const TestWindow window(L"置顶测试窗口");
        for (const Window& w : windows()) {
            QVERIFY(w.hwnd != window.hwnd);
            QVERIFY(listed(factsOf(w.hwnd)) || !::IsWindow(w.hwnd)); // unless it closed meanwhile
            QVERIFY(w.pid != ::GetCurrentProcessId());
        }
    }

    // Which window gets a line, how thick and how round, by the scale and by
    // the corners Windows gives it. Floating windows expand outward by
    // thickness (with concentric outer corners) so clicking the title bar never
    // occludes the line; edges flush with the work area stay inside `work`.
    void theLineOfAWindow()
    {
        const auto at100 = outlineFor(plain());
        QVERIFY(at100);
        QVERIFY(same(at100->frame, RECT {98, 48, 902, 652}));
        QCOMPARE(at100->thickness, 2);
        QCOMPARE(at100->radius, 10); // 8 + 2 concentric outer radius

        Shape s = plain();
        s.scale = 1.5f;
        QVERIFY(same(outlineFor(s)->frame, RECT {97, 47, 903, 653}));
        QCOMPARE(outlineFor(s)->thickness, 3);
        QCOMPARE(outlineFor(s)->radius, 15); // 12 + 3
        s.scale = 1.25f;
        QVERIFY(same(outlineFor(s)->frame, RECT {97, 47, 903, 653}));
        QCOMPARE(outlineFor(s)->thickness, 3);
        QCOMPARE(outlineFor(s)->radius, 13); // 10 + 3
        s.scale = 1.75f;
        QVERIFY(same(outlineFor(s)->frame, RECT {96, 46, 904, 654}));
        QCOMPARE(outlineFor(s)->thickness, 4);
        QCOMPARE(outlineFor(s)->radius, 18); // 14 + 4

        s = plain();
        s.corners = Corners::Small;
        QCOMPARE(outlineFor(s)->radius, 6); // 4 + 2
        s.corners = Corners::Square;
        QCOMPARE(outlineFor(s)->radius, 0);
        s.corners = Corners::Round;
        s.framed = false;
        QCOMPARE(outlineFor(s)->radius, 10); // 8 + 2
        s.corners = Corners::Default; // no frame: Windows 11 leaves it square
        QCOMPARE(outlineFor(s)->radius, 0);
        s = plain();
        s.roundsCorners = false; // Windows 10
        QCOMPARE(outlineFor(s)->radius, 0);

        // Snapped to left/top/bottom of work area: flush edges stay inside
        // `work` (never clipped off-screen or bleeding onto another monitor),
        // while the free right edge still expands outward.
        s = plain();
        s.frame = {0, 0, 960, 1040};
        const auto snapped = outlineFor(s);
        QVERIFY(snapped);
        QVERIFY(same(snapped->frame, RECT {0, 0, 962, 1040}));
        QCOMPARE(snapped->radius, 8);

        // Straddling a monitor boundary or partially off-screen: edges already
        // past `work` expand naturally instead of being clipped back to `work`.
        s = plain();
        s.frame = {1700, 100, 2100, 400};
        const auto straddle = outlineFor(s);
        QVERIFY(straddle);
        QVERIFY(same(straddle->frame, RECT {1698, 98, 2102, 402}));
        QCOMPARE(straddle->radius, 10);

        s = plain();
        s.shown = false; // minimized, hidden, on another desktop
        QVERIFY(!outlineFor(s));
        s = plain();
        s.frame = {};
        QVERIFY(!outlineFor(s));
        s = plain();
        s.frame = s.monitor; // full screen
        QVERIFY(!outlineFor(s));
        s.frame = {-1, -1, 1921, 1081};
        QVERIFY(!outlineFor(s));

        // Maximized: square, cut to the work area (the frame reaches past
        // it, a pixel under the taskbar included).
        s = plain();
        s.maximized = true;
        s.frame = {-8, -8, 1928, 1041};
        const auto maximized = outlineFor(s);
        QVERIFY(maximized);
        QVERIFY(same(maximized->frame, RECT {0, 0, 1920, 1040}));
        QCOMPARE(maximized->radius, 0);
        s.frame = s.monitor; // maximized and over a visible taskbar: full screen
        QVERIFY(!outlineFor(s));
        s.work = s.monitor; // auto-hide taskbar (work == monitor): maximized keeps its line
        QVERIFY(outlineFor(s));
        QVERIFY(same(outlineFor(s)->frame, s.monitor));
        // Auto-hide taskbar with a 2 px reveal strip at the bottom: still keeps its line.
        s.work = {0, 0, 1920, 1078};
        const auto autoHide = outlineFor(s);
        QVERIFY(autoHide);
        QVERIFY(same(autoHide->frame, s.work));
        s.maximized = false; // not maximized + fills monitor: full screen
        QVERIFY(!outlineFor(s));
    }

    // Four pieces that make the whole edge and never overlap.
    void thePiecesOfTheLine()
    {
        Outline o;
        o.frame = {100, 50, 900, 650};
        o.thickness = 3;
        o.radius = 12;
        auto strips = stripsOf(o);
        QVERIFY(same(strips[Top], RECT {100, 50, 900, 62}));
        QVERIFY(same(strips[Bottom], RECT {100, 638, 900, 650}));
        QVERIFY(same(strips[Left], RECT {100, 62, 103, 638}));
        QVERIFY(same(strips[Right], RECT {897, 62, 900, 638}));

        o.radius = 0; // square: the top and bottom are as thin as the sides
        strips = stripsOf(o);
        QVERIFY(same(strips[Top], RECT {100, 50, 900, 53}));
        QVERIFY(same(strips[Left], RECT {100, 53, 103, 647}));

        o.radius = 12; // a window lower than two corners: no sides
        o.frame = {0, 0, 300, 20};
        strips = stripsOf(o);
        QVERIFY(same(strips[Top], RECT {0, 0, 300, 10}));
        QVERIFY(same(strips[Bottom], RECT {0, 10, 300, 20}));
        QVERIFY(::IsRectEmpty(&strips[Left]) && ::IsRectEmpty(&strips[Right]));
    }

    void shapeOfARealWindow()
    {
        const TestWindow window(L"置顶测试窗口");
        const Shape s = shapeOf(window.hwnd);
        QVERIFY(!s.shown && s.framed && !s.maximized);
        QVERIFY(s.scale >= 1 && !::IsRectEmpty(&s.monitor) && !::IsRectEmpty(&s.work) && !::IsRectEmpty(&s.frame));
        QVERIFY(!outlineFor(s)); // not shown: no line
        QVERIFY(!shapeOf(nullptr).shown);
    }

    // Pill colour parsing, placement math, and live Direct2D/DirectWrite layered
    // window rendering (including minimized-window work-area centring).
    void noteColoursAndPlacement()
    {
        QCOMPARE(argbOf("#0f6cbd"), std::uint32_t(0xFF0F6CBD));
        QCOMPARE(argbOf("#33ffffff"), std::uint32_t(0x33FFFFFF));
        QCOMPARE(argbOf("0f6cbd"), std::uint32_t(0));
        QCOMPARE(argbOf("#12345"), std::uint32_t(0));
        QCOMPARE(argbOf("#zzzzzz"), std::uint32_t(0));

        const RECT work {0, 0, 1920, 1040};
        const SIZE pill {200, 32};
        const POINT p1 = notePosition({100, 50, 900, 650}, true, work, pill, 1.f);
        QCOMPARE(p1.x, 400);
        QCOMPARE(p1.y, 62);
        const POINT p2 = notePosition({100, 50, 900, 650}, true, work, {300, 48}, 1.5f);
        QCOMPARE(p2.x, 350);
        QCOMPARE(p2.y, 68);
        const POINT p3 = notePosition({-180, 10, 80, 300}, true, work, pill, 1.f);
        QCOMPARE(p3.x, 0);
        QCOMPARE(p3.y, 22);
        const POINT p4 = notePosition({-32000, -32000, -31840, -31972}, false, work, pill, 1.f);
        QCOMPARE(p4.x, 860);
        QCOMPARE(p4.y, 12);

        // Live Note rendering on a minimized window: must appear visible,
        // click-through, non-activating, and centred inside work area (NOT (0,0)).
        FixtureProcess fx;
        QVERIFY(fx.start());
        const HWND minimized = fx.get("minimizedWin");
        QVERIFY(minimized && ::IsIconic(minimized));
        {
            Note note;
            Look look;
            look.dark = true;
            look.rounded = true;
            note.setLook(look);
            note.show(minimized, Tone::On, L"已置顶");
            HWND noteHwnd = nullptr;
            QTRY_VERIFY((noteHwnd = findNoteWindow(::GetCurrentProcessId())) != nullptr && ::IsWindowVisible(noteHwnd));
            const LONG_PTR ex = ::GetWindowLongPtrW(noteHwnd, GWL_EXSTYLE);
            QVERIFY((ex & (WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT))
                == (WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT));
            RECT nr {};
            QVERIFY(::GetWindowRect(noteHwnd, &nr));
            QVERIFY(nr.right - nr.left > 40 && nr.bottom - nr.top >= 30);
            MONITORINFO mi {sizeof mi};
            QVERIFY(::GetMonitorInfoW(::MonitorFromWindow(minimized, MONITOR_DEFAULTTONEAREST), &mi));
            QVERIFY2(nr.left > mi.rcWork.left + 100, "Minimized-window pill must centre on monitor, not jam at (0,0)");
            QVERIFY(nr.top > mi.rcWork.top);
        }
        QCOMPARE(findNoteWindow(::GetCurrentProcessId()), HWND(nullptr));
    }

    // Live cross-process border tracking: exact strip rects, movement + resize
    // via WinEventHook, staying under a covering topmost window, hiding on
    // minimize, returning on restore, colour updates, and removal on unpin.
    void borderTrackingAndZOrder()
    {
        FixtureProcess fx;
        QVERIFY(fx.start());
        const HWND normal = fx.get("normal");
        const HWND cover = fx.get("cover");
        QVERIFY(normal && cover);

        const auto rectsMatchTarget = [&](DWORD pid) {
            const auto expectedOutline = outlineFor(shapeOf(normal));
            if (!expectedOutline)
                return false;
            const auto expected = stripsOf(*expectedOutline);
            const auto live = borderStripsOf(pid, true);
            if (live.size() != 4)
                return false;
            std::vector<RECT> got;
            for (const HWND s : live) {
                RECT r {};
                ::GetWindowRect(s, &r);
                got.push_back(r);
            }
            for (const RECT& e : expected) {
                if (!std::ranges::any_of(got, [&](const RECT& g) { return same(g, e); }))
                    return false;
            }
            return true;
        };

        Borders borders;
        borders.setColour(0xFF005FB8);
        QCOMPARE(setPinned(normal, true), Result::Done);
        borders.add(normal);
        QTRY_VERIFY(rectsMatchTarget(::GetCurrentProcessId()));
        for (const HWND s : borderStripsOf(::GetCurrentProcessId(), true))
            QVERIFY(isAboveInZOrder(s, normal));

        // Raising the pinned window to HWND_TOP (as clicking its title bar does
        // even when already foreground) must restack all strips above `normal`
        // immediately via EVENT_OBJECT_REORDER — well under the 250 ms timer.
        QVERIFY(fx.command("raise " + std::to_string(reinterpret_cast<std::uintptr_t>(normal))));
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const auto live = borderStripsOf(::GetCurrentProcessId(), true);
            return live.size() == 4 && std::ranges::all_of(live, [&](HWND s) { return isAboveInZOrder(s, normal); });
        }(), 80);

        // Move and resize the target in the fixture process: strips follow automatically.
        QVERIFY(fx.command("move " + std::to_string(reinterpret_cast<std::uintptr_t>(normal)) + " -11500 -11400 540 310"));
        QTRY_VERIFY(rectsMatchTarget(::GetCurrentProcessId()));

        // Place another visible topmost window above `normal`: strips stay
        // strictly below `cover` and strictly above `normal`.
        QVERIFY(fx.command("top " + std::to_string(reinterpret_cast<std::uintptr_t>(cover))));
        QTRY_VERIFY([&] {
            const auto live = borderStripsOf(::GetCurrentProcessId(), true);
            return live.size() == 4 && std::ranges::all_of(live, [&](HWND s) {
                return isAboveInZOrder(cover, s) && isAboveInZOrder(s, normal);
            });
        }());

        // Minimize hides strips; restore brings them back.
        QVERIFY(fx.command("minimize " + std::to_string(reinterpret_cast<std::uintptr_t>(normal))));
        QTRY_COMPARE(borderStripsOf(::GetCurrentProcessId(), true).size(), std::size_t(0));
        QVERIFY(fx.command("restore " + std::to_string(reinterpret_cast<std::uintptr_t>(normal))));
        QTRY_VERIFY(rectsMatchTarget(::GetCurrentProcessId()));

        // Colour change redraws without losing strips.
        borders.setColour(0xFF107C10);
        QTest::qWait(80);
        QVERIFY(rectsMatchTarget(::GetCurrentProcessId()));

        // Unpinning `normal` destroys all strips automatically.
        QCOMPARE(setPinned(normal, false), Result::Done);
        QTRY_COMPARE(stripWindows(), 0);
    }

    // A line lives as long as its window is on top: it goes when asked, when
    // the window comes off the top by another hand, and when it closes.
    void linesComeAndGo()
    {
        QCOMPARE(stripWindows(), 0);
        {
            Borders borders;
            const TestWindow first(L"置顶测试窗口 一");
            const TestWindow second(L"置顶测试窗口 二");
            borders.add(first.hwnd); // not on top: none
            QTest::qWait(100);
            QCOMPARE(stripWindows(), 0);

            QCOMPARE(setPinned(first.hwnd, true), Result::Done);
            QCOMPARE(setPinned(second.hwnd, true), Result::Done);
            borders.add(first.hwnd);
            borders.add(second.hwnd);
            borders.add(first.hwnd); // twice: still one line
            QTRY_COMPARE(stripWindows(), 8);
            borders.remove(second.hwnd);
            QTRY_COMPARE(stripWindows(), 4);
            borders.add(second.hwnd);
            QTRY_COMPARE(stripWindows(), 8);

            QCOMPARE(setPinned(first.hwnd, false), Result::Done); // by anyone
            QTRY_COMPARE(stripWindows(), 4);
            {
                const TestWindow third(L"置顶测试窗口 三");
                QCOMPARE(setPinned(third.hwnd, true), Result::Done);
                borders.add(third.hwnd);
                QTRY_COMPARE(stripWindows(), 8);
            } // closed
            QTRY_COMPARE(stripWindows(), 4);
            borders.clear();
            QTRY_COMPARE(stripWindows(), 0);
            borders.add(second.hwnd);
            QTRY_COMPARE(stripWindows(), 4);
        } // the lines go with their owner
        QCOMPARE(stripWindows(), 0);
    }

    // Drive the real WinShunTopmost.exe over JSON-RPC stdio against real
    // cross-process off-screen windows: initialize + register_hotkeys, normal &
    // hidden-owner & minimized windows, live border toggle via settingsChanged,
    // hotkey conflict logging, hotkey no-window diagnostic logging, unpin-all,
    // stale-PID & non-default-action guards, appearance change, and shutdown.
    void protocolEndToEnd()
    {
        const QString exe = QString::fromUtf8(WINSHUN_TOPMOST_EXE);
        QVERIFY2(QFile::exists(exe), qPrintable(exe));

        FixtureProcess fx;
        QVERIFY(fx.start());
        const HWND normal = fx.get("normal");
        const HWND hiddenOwned = fx.get("hiddenOwned");
        const HWND minimized = fx.get("minimizedWin");
        QVERIFY(normal && hiddenOwned && minimized);

        PluginSession session;
        QVERIFY(session.start(reinterpret_cast<const wchar_t*>(exe.utf16())));

        const QJsonObject init = session.request(1, u"initialize"_s,
            {{u"protocolVersion"_s, u"1"_s},
             {u"capabilities"_s, QJsonObject {{u"hostHotkeys"_s, true}}},
             {u"locale"_s, u"zh"_s},
             {u"theme"_s, u"dark"_s},
             {u"settings"_s, QJsonObject {{u"hotkey"_s, u"Win+Ctrl+T"_s}, {u"border"_s, true}}}});
        QCOMPARE(init.value(u"result"_s).toObject().value(u"name"_s).toString(), u"winshun.topmost"_s);

        // Query finds normal, hidden-owner standalone, and minimized windows
        // (and excludes unpinned tool/untitled windows), each with unique id.
        const QJsonObject q1 = session.request(2, u"query"_s,
            {{u"queryId"_s, 1}, {u"command"_s, u"topmost"_s}, {u"text"_s, u"7741"_s}});
        const QJsonArray items1 = q1.value(u"result"_s).toObject().value(u"items"_s).toArray();
        QJsonObject normalRow, ownedRow, minRow;
        bool sawTool = false;
        for (const QJsonValue& v : items1) {
            const QJsonObject item = v.toObject();
            const QString title = item.value(u"title"_s).toString();
            QVERIFY(item.value(u"id"_s).toString().startsWith(u"window:"_s));
            if (title == u"FixtureNormal_7741")
                normalRow = item;
            else if (title == u"FixtureHiddenOwner_7741")
                ownedRow = item;
            else if (title == u"FixtureMinimized_7741")
                minRow = item;
            else if (title == u"FixtureTool_7741")
                sawTool = true;
        }
        QVERIFY(!normalRow.isEmpty());
        QVERIFY(!ownedRow.isEmpty());
        QVERIFY(!minRow.isEmpty());
        QVERIFY(!sawTool);
        QVERIFY(normalRow.value(u"id"_s).toString() != ownedRow.value(u"id"_s).toString());

        // register_hotkeys was invoked with Win+Ctrl+T during initialized().
        QVERIFY(std::ranges::any_of(session.seen, [](const QJsonObject& m) {
            return m.value(u"method"_s).toString() == u"winshun/tool"
                && m.value(u"params"_s).toObject().value(u"name"_s).toString() == u"register_hotkeys";
        }));

        // Before any window has been activated in this desktop, hotkey logs
        // non-private diagnostic facts (never leaking window titles).
        if (!::GetForegroundWindow()) {
            session.send({{u"method"_s, u"hotkey"_s}, {u"params"_s, QJsonObject {{u"key"_s, u"Win+Ctrl+T"_s}}}});
            QTRY_VERIFY([&] {
                session.drain(10);
                return std::ranges::any_of(session.logs, [](const QString& t) {
                    return t.contains(u"hotkey: no pinnable window") && !t.contains(u"7741");
                });
            }());
        }

        // Unexpected action id must be ignored and leave the window unpinned.
        const QJsonObject noop = session.request(3, u"action"_s,
            {{u"command"_s, u"topmost"_s}, {u"action"_s, u"noop"_s}, {u"item"_s, normalRow}});
        QVERIFY(noop.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());
        QVERIFY(!pinned(normal));

        // Pin normal and hidden-owner windows; live border strips appear in WinShunTopmost.exe.
        session.request(4, u"action"_s, {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, normalRow}});
        QVERIFY(pinned(normal));
        QTRY_COMPARE(borderStripsOf(session.pid(), true).size(), std::size_t(4));

        session.request(5, u"action"_s, {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, ownedRow}});
        QVERIFY(pinned(hiddenOwned));
        QTRY_COMPARE(borderStripsOf(session.pid(), true).size(), std::size_t(8));

        // Turning border off hides all 8 strips while keeping both windows pinned;
        // turning it back on restores all 8 strips.
        session.send({{u"method"_s, u"settingsChanged"_s},
            {u"params"_s, QJsonObject {{u"settings"_s, QJsonObject {{u"hotkey"_s, u"Win+Ctrl+T"_s}, {u"border"_s, false}}}}}});
        QTRY_COMPARE(borderStripsOf(session.pid(), false).size(), std::size_t(0));
        QVERIFY(pinned(normal) && pinned(hiddenOwned));

        session.send({{u"method"_s, u"settingsChanged"_s},
            {u"params"_s, QJsonObject {{u"settings"_s, QJsonObject {{u"hotkey"_s, u"Win+Ctrl+T"_s}, {u"border"_s, true}}}}}});
        QTRY_COMPARE(borderStripsOf(session.pid(), true).size(), std::size_t(8));

        // Pinning a minimized window from the list restores it AND pins it.
        QVERIFY(::IsIconic(minimized));
        session.request(6, u"action"_s, {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, minRow}});
        QVERIFY(pinned(minimized));
        QTRY_VERIFY(!::IsIconic(minimized));

        // Appearance change works cleanly without dropping borders.
        session.send({{u"method"_s, u"appearance"_s},
            {u"params"_s, QJsonObject {{u"locale"_s, u"zh"_s}, {u"theme"_s, u"light"_s}, {u"corners"_s, u"round"_s},
                {u"nativeLook"_s, QJsonObject {{u"dark"_s, false}, {u"accent"_s, u"#ff107c10"_s}}}}}});
        session.drain(100);
        QVERIFY(borderStripsOf(session.pid(), true).size() >= 8);

        // Hotkey conflict (1409) is logged cleanly.
        session.hotkeyErrors = QJsonObject {{u"Ctrl+Alt+F9"_s, 1409}};
        session.send({{u"method"_s, u"settingsChanged"_s},
            {u"params"_s, QJsonObject {{u"settings"_s, QJsonObject {{u"hotkey"_s, u"Ctrl+Alt+F9"_s}, {u"border"_s, true}}}}}});
        QTRY_VERIFY([&] {
            session.drain(10);
            return std::ranges::any_of(session.logs, [](const QString& t) {
                return t.contains(u"Ctrl+Alt+F9") && t.contains(u"1409");
            });
        }());

        // Stale PID row must not unpin the window.
        QJsonObject stale = normalRow;
        QJsonObject staleData = stale.value(u"data"_s).toObject();
        staleData.insert(u"pid"_s, 4);
        staleData.insert(u"on"_s, false);
        stale.insert(u"data"_s, staleData);
        session.request(7, u"action"_s, {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, stale}});
        QVERIFY(pinned(normal));

        // Unfiltered query lists pinned windows first and offers "none" (favoritable).
        const QJsonObject q2 = session.request(8, u"query"_s,
            {{u"queryId"_s, 2}, {u"command"_s, u"topmost"_s}, {u"text"_s, u""_s}});
        const QJsonArray items2 = q2.value(u"result"_s).toObject().value(u"items"_s).toArray();
        QJsonObject noneRow;
        for (const QJsonValue& v : items2) {
            if (v.toObject().value(u"id"_s).toString() == u"none")
                noneRow = v.toObject();
        }
        QVERIFY(!noneRow.isEmpty());
        QVERIFY(noneRow.value(u"favorite"_s).toBool());

        // "none" unpins all three and removes all borders; running it again with 0 pinned is clean.
        session.request(9, u"action"_s, {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, noneRow}});
        QVERIFY(!pinned(normal) && !pinned(hiddenOwned) && !pinned(minimized));
        QTRY_COMPARE(borderStripsOf(session.pid(), false).size(), std::size_t(0));
        const QJsonObject noneAgain = session.request(10, u"action"_s,
            {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, noneRow}});
        QCOMPARE(noneAgain.value(u"result"_s).toObject().value(u"effects"_s).toArray().size(), 1);

        // Pin one again, then shutdown: plugin unpins it and exits cleanly with 0.
        session.request(11, u"action"_s, {{u"command"_s, u"topmost"_s}, {u"action"_s, u"default"_s}, {u"item"_s, normalRow}});
        QVERIFY(pinned(normal));
        const QJsonObject shut = session.request(12, u"shutdown"_s);
        QVERIFY(shut.contains(u"result"_s));
        QVERIFY(!pinned(normal));
        session.closeInput();
        QCOMPARE(session.waitExit(), DWORD(0));
    }
};

int main(int argc, char** argv)
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--window-fixture") == 0)
            return runWindowFixture();
    }
    TopmostTest tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_topmost.moc"
