#pragma once

#include "LinkPage.h"

#include <QString>

namespace ws::linkpage {

// The page at `address` as linkpage::read finds it, asked for as a browser
// would: no more of it than its head, no cookies, nothing of the user's.
// Blocking: off the GUI thread. `who` names the asker in the log, which has
// neither the address nor anything the page says.
Page fetch(const QString& address, const char* who);

} // namespace ws::linkpage
