// Before main(): built into every official plugin's program (winshun_library_plugin, cmake/Programs.cmake), which
// needs no word of its own for it.
#include "CrashNote.h"

namespace {

[[maybe_unused]] const bool installed = [] {
    wsplugin::crashnote::install();
    return true;
}();

} // namespace
