#pragma once

#include "Matcher.h"

namespace deskbox {

struct SmartRequest {
    const char* name;
    winshun::Json arguments;
};

SmartRequest smartRequest(const Tab& tab);
std::vector<FileEntry> smartEntries(const Tab& tab, const winshun::Json& answer, std::int64_t nowSec);

} // namespace deskbox
