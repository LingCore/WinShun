#pragma once

#include <windows.h>
#include <shellapi.h>

namespace ws::calendar {

// True when a full-screen application (game, video, slide show), presentation
// mode, or Windows Focus Assist / Do Not Disturb is active. Due reminders wait
// in the planner's persisted queue and surface as soon as quiet time ends.
inline bool quietTimeActive()
{
    QUERY_USER_NOTIFICATION_STATE state {};
    if (SUCCEEDED(::SHQueryUserNotificationState(&state))) {
        if (state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE)
            return true;
    }
    using QueryWnf = LONG(NTAPI*)(const unsigned long long*, const void*, const void*, ULONG*, void*, ULONG*);
    static const auto query = reinterpret_cast<QueryWnf>(
        reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "NtQueryWnfStateData")));
    if (!query)
        return false;
    constexpr unsigned long long kQuietHoursProfile = 0x0D83063EA3BF1C75ull; // WNF_SHEL_QUIETHOURS_ACTIVE_PROFILE_CHANGED
    ULONG stamp = 0;
    DWORD profile = 0;
    ULONG size = sizeof profile;
    if (query(&kQuietHoursProfile, nullptr, nullptr, &stamp, &profile, &size) >= 0 && size == sizeof profile)
        return profile == 1 || profile == 2;
    return false;
}

} // namespace ws::calendar
