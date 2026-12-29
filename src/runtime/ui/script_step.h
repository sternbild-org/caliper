// The words of the steps of both script drivers (live_ui_driver.h, blueprint_ui_driver.h). A step waits for its target
// with no limit of time or frames, because the target can come from another process. Thus a step with a missing word
// can wait without an end, and it must stop the script before it waits.
#pragma once

#include <functional>
#include <map>
#include <sstream>
#include <string>

namespace caliper_ui {

// The words that a step needs. "<id>" is any word, and "none|available" is one of these words. The key is the step,
// or the step with its first word, such as "tab ready".
using StepWords = std::map<std::string, std::string, std::less<>>;

// What is wrong with the words of a step, or "".
inline std::string step_error(const StepWords& table, const std::string& step, const std::string& words) {
    std::istringstream given(words);
    std::string word;
    given >> word;
    auto row = table.find(step + " " + word);
    if (row == table.end()) {
        row = table.find(step);
        given = std::istringstream(words);
    }
    if (row == table.end()) return {};
    std::istringstream needed(row->second);
    for (std::string need; needed >> need;)
        if (!(given >> word) || (need.front() != '<' && ("|" + need + "|").find("|" + word + "|") == std::string::npos))
            return row->first + " takes " + row->second;
    return {};
}

}  // namespace caliper_ui
