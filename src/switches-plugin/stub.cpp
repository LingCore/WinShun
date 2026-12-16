// WinShunSwitches.exe: winshun.switches on its own, when Win顺 keeps plugins
// apart (WINSHUN_PLUGINS_APART=1); it otherwise runs inside the plugin host
// (src/plugin/runner/InProcess.cpp).
#include "QtHost.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    return ws::qthost::run("WinShunSwitches", ws::qthost::environmentAppDir(), L"WinShunSwitchesApp.dll", "winshunSwitchesMain");
}
