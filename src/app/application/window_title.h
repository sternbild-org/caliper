// Format the window title for a page.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

#include <string>

std::string app_window_title(const std::string& detail = {});
