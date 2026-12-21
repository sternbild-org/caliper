// The caller owns the title. An empty detail gives the product name.
// This function uses no mutable shared state.
#pragma once

#include <string>

std::string app_window_title(const std::string& detail = {});
