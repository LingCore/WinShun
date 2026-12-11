// Resolve Qt from the host, as the capture plugin does: nothing of Qt is
// copied into this library plugin, and no DLL is loaded from PATH/the CWD.
// Beside Win顺's protocol this exe is what .fbx files open with, so without
// an app folder it falls back to the one the exe is installed in
// (<root>\library-plugins\winshun.models).
#include <windows.h>
#include <cstdio>
#include <string>
#include <string_view>

int wmain(int argc, wchar_t** argv)
{
    bool preview = false;
    std::wstring appDir;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view argument(argv[i]);
        if (argument == L"--preview-models")
            preview = true;
        if (argument == L"--app-dir" && i + 1 < argc)
            appDir = argv[++i];
    }
    if (appDir.empty()) {
        appDir.resize(32768);
        const DWORD length = ::GetEnvironmentVariableW(L"WS_APP_DIR", appDir.data(), DWORD(appDir.size()));
        if (!length || length >= appDir.size())
            appDir.clear();
        else
            appDir.resize(length);
    }
    if (appDir.empty()) {
        std::wstring path(32768, L'\0');
        const DWORD length = ::GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        if (!length || length >= path.size()) {
            std::fputs("The app folder is unknown; pass --app-dir\n", stderr);
            return 2;
        }
        path.resize(length);
        path.resize(path.find_last_of(L"\\/") + 1);
        const std::wstring::size_type plugins = path.rfind(L"library-plugins\\");
        if (plugins == std::wstring::npos || plugins == 0) {
            std::fputs("The app folder is unknown; pass --app-dir\n", stderr);
            return 2;
        }
        appDir = path.substr(0, plugins);
    }
    ::SetEnvironmentVariableW(L"WS_APP_DIR", appDir.c_str());
    if (!::SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) || !::AddDllDirectory(appDir.c_str()))
        return 3;
    std::wstring path(32768, L'\0');
    const DWORD length = ::GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!length || length >= path.size())
        return 4;
    path.resize(length);
    path.resize(path.find_last_of(L"\\/") + 1);
    path += L"WinShunModelsApp.dll";
    const HMODULE module
        = ::LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
    if (!module) {
        std::fprintf(stderr, "Cannot load WinShunModelsApp.dll: %lu\n", ::GetLastError());
        return 5;
    }
    using Main = int(__cdecl*)(const wchar_t*, int);
    const auto entry = reinterpret_cast<Main>(::GetProcAddress(module, "winshunModelsMain"));
    return entry ? entry(appDir.c_str(), preview ? 1 : 0) : 6;
}
