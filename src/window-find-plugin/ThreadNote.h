#pragma once

#ifdef WINSHUN_WITH_CRASHNOTE
#include "CrashNote.h"
#endif

namespace winfind::threadnote {

inline void guardThread() noexcept
{
#ifdef WINSHUN_WITH_CRASHNOTE
    wsplugin::crashnote::guardThread();
#endif
}

inline void doing(const char* what) noexcept
{
#ifdef WINSHUN_WITH_CRASHNOTE
    wsplugin::crashnote::doing(what);
#else
    (void)what;
#endif
}

} // namespace winfind::threadnote
