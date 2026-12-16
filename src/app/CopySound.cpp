#include "CopySound.h"

#include <windows.h>
// mmsystem.h after windows.h
#include <mmsystem.h>

namespace ws {

std::chrono::milliseconds CopySound::userIdle()
{
    LASTINPUTINFO last {sizeof last, 0};
    return std::chrono::milliseconds(::GetLastInputInfo(&last) ? ::GetTickCount() - last.dwTime : 0);
}

void CopySound::play()
{
    // From the exe's resources (COPYSOUND, src/app/CMakeLists.txt). SND_SYSTEM: as loud as Windows' own
    // sounds, so the volume mixer's 系统声音 turns it down or off.
    ::PlaySoundW(L"COPYSOUND", ::GetModuleHandleW(nullptr), SND_RESOURCE | SND_ASYNC | SND_NODEFAULT | SND_SYSTEM);
}

} // namespace ws
