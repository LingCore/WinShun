#include "EditorStub.h"

#include "QtHost.h"

#include <shellapi.h>

#include <algorithm>
#include <vector>

namespace gestures {

namespace {

std::vector<std::wstring> commandLine()
{
    std::vector<std::wstring> out;
    int count = 0;
    if (LPWSTR* wide = ::CommandLineToArgvW(::GetCommandLineW(), &count)) {
        out.assign(wide + std::min(count, 1), wide + count);
        ::LocalFree(wide);
    }
    return out;
}

} // namespace

bool editorRequested()
{
    return std::ranges::any_of(commandLine(), [](const std::wstring& argument) { return argument == L"--editor"; });
}

int runEditor()
{
    // Win顺's folder: the plugin host sets WS_APP_DIR; a preview names it.
    std::wstring appDir = ws::qthost::environmentAppDir();
    const std::vector<std::wstring> arguments = commandLine();
    const auto given = std::ranges::find(arguments, L"--app-dir");
    if (given != arguments.end() && given + 1 != arguments.end())
        appDir = *(given + 1);
    return ws::qthost::run("WinShunGestures --editor", appDir, L"WinShunGesturesEditor.dll", "winshunGesturesEditorMain");
}

} // namespace gestures
