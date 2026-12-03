#pragma once

#include <windows.h>

namespace ws::thumbnails {

// WinShunExtract.exe --thumbnails <pipe> (ThumbnailProtocol.h): answers the
// requests on `pipe` until WinShun closes it, then ends the process.
int serve(HANDLE pipe);

} // namespace ws::thumbnails
