// In place of src/app/probes in the program users get (target WinShunShipped, CMakeLists.txt). The
// switches are still known: passed over, one would start this program as the user's own Win顺, or
// reach the copy that is running.

#include "probes/Preview.h"

#include <cstdio>
#include <cstdlib>

namespace ws::preview {

void prepare(const QStringList&)
{
    std::fputs("This is the program users get: it has no previews or probes. Use the WinShun.exe of the build folder, "
               "or deploy that one with scripts/build.ps1 -DeployDir <folder> -Probes.\n", stderr);
    std::exit(kNotInThisProgram);
}

void note(const QString&) {}

int run(const QStringList&)
{
    return kNotInThisProgram;
}

} // namespace ws::preview
