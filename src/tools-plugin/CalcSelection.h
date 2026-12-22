#pragma once

// Sums selected in another program, answered where they stand: "128*7+35="
// becomes "128*7+35=931" (the calc-selection command of winshun.tools).

#include "CalcHistory.h"

#include <optional>
#include <string>
#include <vector>

namespace tools::calc {

struct Answered {
    std::string text; // what was selected, with the results in it
    std::vector<Record> sums; // each of them (`when` left to the caller)
};

// One sum a line, with or without the "=" after it; an old result there is
// replaced, blanks and empty lines stay. None when any other line is no sum:
// text with something else in it is not written over.
std::optional<Answered> answer(const std::string& selected);

} // namespace tools::calc
