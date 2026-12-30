// WinShunCalendar.exe: winshun.calendar; its window is in WinShunCalendarApp.dll (QtHost.h).
#include "QtHost.h"

#include <string_view>

int wmain(int argc, wchar_t** argv)
{
    bool preview = false;
    std::wstring appDir = ws::qthost::environmentAppDir();
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view argument(argv[i]);
        preview = preview || argument == L"--preview-calendar";
        if (argument == L"--app-dir" && i + 1 < argc)
            appDir = argv[++i];
    }
    return ws::qthost::run(
        "WinShunCalendar", appDir, L"WinShunCalendarApp.dll", "winshunCalendarMain", preview ? 1 : 0);
}
