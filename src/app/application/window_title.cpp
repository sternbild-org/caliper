// Format the window title for a page.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/window_title.h"
#include "core/names_gen.h"
#include <string>

std::string app_window_title(const std::string& detail) {
    std::string title(caliper_names::kProductAppTitle);
    if (!detail.empty()) {
        title += " - ";
        title += detail;
    }
    return title;
}
