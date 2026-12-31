// Run alongside WinShunDialogReport --sample <directory>. Never ship this fixture.
#include "Events.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <cstdio>

namespace {
// Stall only the fixture's own UI thread, then resume normally.
void CALLBACK stall(HWND, UINT, UINT_PTR timer, DWORD)
{
    KillTimer(nullptr, timer);
    Sleep(750);
}

void CALLBACK closePicker(HWND, UINT, UINT_PTR timer, DWORD)
{
    // Close only this test's top-level picker on this thread, as the
    // native-dialog integration tests do. No cross-process commands.
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
        wchar_t type[32] {};
        GetClassNameW(window, type, static_cast<int>(std::size(type)));
        if (IsWindowVisible(window) && wcscmp(type, L"#32770") == 0) {
            PostMessageW(window, WM_CLOSE, 0, 0);
            return FALSE;
        }
        return TRUE;
    }, 0);
    KillTimer(nullptr, timer);
    std::puts("close requested");
    std::fflush(stdout);
}
}

int wmain(int argc, wchar_t** argv)
{
    SYSTEMTIME t {};
    GetSystemTime(&t);
    char stamp[40] {};
    sprintf_s(stamp, "%04u-%02u-%02uT%02u:%02u:%02u.000Z", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    const std::string prefix = std::string(R"({"time":")") + stamp + R"(","event":")";
    const auto clean = report::eventLine(prefix + R"(dialog-move","details":{"program":"msedge.exe","how":"bar-folder",)"
        R"("name_step":"verify-target-mismatch","name_want":21,"file_step":"SECRET","path":"SECRET","went":false}})",
        report::utc());
    if (clean.find("SECRET") != std::string::npos || clean.find("verify-target-mismatch") == std::string::npos
        || clean.find("\"went\":false") == std::string::npos || clean.find("\"name_want\":21") == std::string::npos
        || !report::eventLine(prefix + R"(app-message","details":{"path":"SECRET"}})", report::utc()).empty()
        || !report::eventLine(prefix + R"(dialog-bar"})", report::utc() + 70000).empty()
        || !report::eventLine("{", report::utc()).empty())
        return 1;
    if (argc == 2 && std::wstring_view(argv[1]) == L"--isolated") {
        // Shell pickers depend on the interactive desktop. Use an isolated
        // Win32 dialog to exercise polling and timeouts without touching it.
        const auto hwnd = CreateWindowExW(0, L"#32770", L"PRIVATE_WINDOW_TITLE", WS_POPUP | WS_VISIBLE,
            50, 50, 640, 420, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hwnd)
            return 6;
        auto parent = hwnd;
        for (const auto* cls : {L"WorkerW", L"ReBarWindow32", L"Address Band Root", L"msctls_progress32"}) {
            WNDCLASSW type {};
            type.hInstance = GetModuleHandleW(nullptr);
            type.lpszClassName = cls;
            type.lpfnWndProc = DefWindowProcW;
            RegisterClassW(&type);
            parent = CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE, 0, 0, 500, 30, parent, nullptr, type.hInstance, nullptr);
            if (!parent)
                return 7;
        }
        CreateWindowExW(0, L"Edit", L"PRIVATE_DRAFT_NAME", WS_CHILD | WS_VISIBLE, 0, 300, 500, 30, hwnd,
            reinterpret_cast<HMENU>(INT_PTR(0x480)), GetModuleHandleW(nullptr), nullptr);
        const auto start = GetTickCount64();
        while (GetTickCount64() - start < 3100) {
            MSG msg {};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
            const auto ms = GetTickCount64() - start;
            Sleep(ms >= 900 && ms < 1650 ? 750 : 5);
        }
        DestroyWindow(hwnd);
        return 0;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 2;
    Microsoft::WRL::ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return 3;
    GUID id {};
    CoCreateGuid(&id);
    dialog->SetClientGuid(id);
    FILEOPENDIALOGOPTIONS options {};
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT);
    dialog->SetTitle(L"PRIVATE_WINDOW_TITLE");
    dialog->SetFileName(L"PRIVATE_DRAFT_NAME.txt");
    std::puts("showing native picker");
    std::fflush(stdout);
    if (!SetTimer(nullptr, 0, 900, stall) || !SetTimer(nullptr, 0, 3100, closePicker))
        return 4;
    const auto hr = dialog->Show(nullptr);
    std::puts("native picker returned");
    std::fflush(stdout);
    dialog->ClearClientData();
    dialog.Reset();
    CoUninitialize();
    return hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? 0 : 5;
}
