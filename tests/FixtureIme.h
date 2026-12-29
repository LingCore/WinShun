#pragma once

#include <windows.h>
#include <imm.h>

#pragma comment(lib, "imm32")

// These window fixtures never compose input. On a hidden desktop the last
// window can block in MSCTF waiting for the local input monitor to exit.
// Limit the opt-out to the fixture process, before its first window.
inline void disableFixtureIme()
{
    ::ImmDisableIME(static_cast<DWORD>(-1));
}
