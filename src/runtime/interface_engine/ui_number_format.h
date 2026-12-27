// The format checks accept at most one conversion for the supplied numeric type.
// Each call reads only the input text and returns false for an unsafe format. No call formats a value.
#pragma once

#include <string_view>

namespace caliper_ui {

bool validate_ui_numeric_format(std::string_view fmt);
bool validate_ui_int_format(std::string_view fmt);

}  // namespace caliper_ui
