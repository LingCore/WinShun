// WinShunModels.exe: winshun.models; its window is in WinShunModelsApp.dll (QtHost.h). Beside Win顺's
// protocol this exe is what .fbx files open with, so without an app folder it falls back to the one it
// is installed in (<root>\library-plugins\winshun.models).
#include "QtHost.h"

#include <string_view>

int wmain(int argc, wchar_t** argv)
{
    bool preview = false;
    std::wstring appDir = ws::qthost::environmentAppDir();
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view argument(argv[i]);
        preview = preview || argument == L"--preview-models";
        if (argument == L"--app-dir" && i + 1 < argc)
            appDir = argv[++i];
    }
    if (appDir.empty()) {
        const std::wstring own = ws::qthost::ownFolder();
        const std::size_t plugins = own.rfind(L"library-plugins\\");
        if (plugins != std::wstring::npos)
            appDir = own.substr(0, plugins);
    }
    return ws::qthost::run("WinShunModels", appDir, L"WinShunModelsApp.dll", "winshunModelsMain", preview ? 1 : 0);
}
