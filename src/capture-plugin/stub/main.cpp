// WinShunCapture.exe: the program of the plugin winshun.capture (GitHub #138), which is in
// WinShunCaptureApp.dll (QtHost.h): the plugin itself, the process that records the screen for it, or a
// preview (--preview-…, CapturePreview.h), which takes Win顺's folder as --app-dir <folder>.
#include "QtHost.h"

#include <string_view>

int wmain(int argc, wchar_t** argv)
{
    bool preview = false;
    bool recordingWorker = false;
    std::wstring givenAppDir;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view argument(argv[i]);
        preview = preview || argument.starts_with(L"--preview-");
        recordingWorker = recordingWorker || argument == L"--recording-worker";
        if (argument == L"--app-dir" && i + 1 < argc)
            givenAppDir = argv[i + 1];
    }
    const bool given = (preview || recordingWorker) && !givenAppDir.empty();
    return ws::qthost::run("WinShunCapture", given ? givenAppDir : ws::qthost::environmentAppDir(), L"WinShunCaptureApp.dll",
        recordingWorker ? "winshunCaptureWorker" : preview ? "winshunCapturePreview" : "winshunCaptureMain");
}
