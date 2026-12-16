// WinShunDevTools.exe: winshun.devtools; its window is in WinShunDevToolsApp.dll (QtHost.h).
#include "QtHost.h"

#include <string_view>

int wmain(int argc, wchar_t** argv)
{
    bool preview = false;
    std::wstring appDir = ws::qthost::environmentAppDir();
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view argument(argv[i]);
        preview = preview || argument == L"--preview-devtools";
        if (argument == L"--app-dir" && i + 1 < argc)
            appDir = argv[++i];
    }
    return ws::qthost::run("WinShunDevTools", appDir, L"WinShunDevToolsApp.dll", "winshunDevToolsMain", preview ? 1 : 0);
}
