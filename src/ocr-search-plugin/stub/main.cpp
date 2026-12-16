// WinShunOcrSearch.exe: winshun.ocr-search; its window, and the worker that reads the pictures, are in
// WinShunOcrSearchApp.dll (QtHost.h).
#include "QtHost.h"

#include <string_view>

int wmain(int argc, wchar_t** argv)
{
    int mode = 0;
    std::wstring appDir = ws::qthost::environmentAppDir();
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view argument(argv[i]);
        if (argument == L"--ocr-worker")
            mode = 2;
        else if (argument == L"--preview-ocr-search" && mode == 0)
            mode = 1;
        else if (argument == L"--app-dir" && i + 1 < argc)
            appDir = argv[++i];
    }
    return ws::qthost::run("WinShunOcrSearch", appDir, L"WinShunOcrSearchApp.dll", "winshunOcrSearchMain", mode);
}
