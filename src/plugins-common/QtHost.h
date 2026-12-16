#pragma once

// The starter of a plugin whose window is built on Qt. Win顺 has Qt where it is
// installed, and the plugin uses that copy rather than bring its own (some
// 40 MB more to download, and code pages not shared with Win顺's process). The
// plugin's exe, without Qt and with the C runtime linked in, adds Win顺's folder
// (WS_APP_DIR, set by the plugin host) to the folders DLLs are looked for in and
// loads the plugin's DLL from its own folder: that one imports Qt, which the
// loader then finds there. Nothing else is searched (no PATH, no current
// folder): the application's folder, System32 and Win顺's.

#include <windows.h>

#include <cstdio>
#include <string>

namespace ws::qthost {

// stderr goes to plugins.log; stdout is the protocol's alone.
inline int fail(const char* program, int code, const char* what, DWORD error = 0)
{
    if (error)
        std::fprintf(stderr, "%s: %s (error %lu)\n", program, what, error);
    else
        std::fprintf(stderr, "%s: %s\n", program, what);
    return code;
}

inline std::wstring environmentAppDir()
{
    std::wstring folder(32768, L'\0');
    const DWORD length = ::GetEnvironmentVariableW(L"WS_APP_DIR", folder.data(), static_cast<DWORD>(folder.size()));
    folder.resize(length < folder.size() ? length : 0);
    return folder;
}

// The folder this program lies in, with its last backslash; empty when unknown.
inline std::wstring ownFolder()
{
    std::wstring path(32768, L'\0');
    const DWORD length = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
        return {};
    path.resize(length);
    path.resize(path.find_last_of(L"\\/") + 1);
    return path;
}

// Loads `dll` from this program's folder on the Qt in `appDir` and calls its
// `entry`, an extern "C" int(const wchar_t* appDir, Args...).
template <typename... Args>
int run(const char* program, const std::wstring& appDir, const wchar_t* dll, const char* entry, Args... args)
{
    if (appDir.empty())
        return fail(program, 2, "WS_APP_DIR is not set: Win顺 starts this plugin (a preview takes --app-dir)");
    if (::GetFileAttributesW((appDir + L"\\Qt6Core.dll").c_str()) == INVALID_FILE_ATTRIBUTES)
        return fail(program, 3, "no Qt6Core.dll in WS_APP_DIR: this Win顺 cannot run the plugin");
    // For the plugin's own processes too, when --app-dir gave the folder.
    if (!::SetEnvironmentVariableW(L"WS_APP_DIR", appDir.c_str()))
        return fail(program, 3, "WS_APP_DIR could not be passed on", ::GetLastError());
    const std::wstring own = ownFolder();
    if (own.empty())
        return fail(program, 4, "own path unknown", ::GetLastError());
    if (!::SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) || !::AddDllDirectory(appDir.c_str()))
        return fail(program, 5, "DLL folders not set", ::GetLastError());
    const HMODULE module
        = ::LoadLibraryExW((own + dll).c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
    if (!module)
        return fail(program, 6, "its DLL could not be loaded (a Win顺 with another Qt?)", ::GetLastError());
    using Entry = int(__cdecl*)(const wchar_t*, Args...);
    const auto start = reinterpret_cast<Entry>(::GetProcAddress(module, entry));
    if (!start)
        return fail(program, 7, entry, ::GetLastError());
    return start(appDir.c_str(), args...);
}

} // namespace ws::qthost
