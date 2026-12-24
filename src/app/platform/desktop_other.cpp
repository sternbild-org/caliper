#include "app/platform/desktop.h"
#include "app/platform/desktop_menu.h"
#include "app/platform/folder_picker.h"

namespace caliper_host {
// These hosts have no native menu or folder sheet. GLFW already supplies
// the pointer position. The pen trace requires Metal window readback.
struct DesktopMenu::Impl {};
DesktopMenu::DesktopMenu(GLFWwindow*, Enabled) {}
DesktopMenu::~DesktopMenu() = default;
void DesktopMenu::dispatch() {}
FolderChooser native_folder_chooser(GLFWwindow*, bool) { return {}; }
FolderNotice folder_reveal(bool, FolderNotice) { return {}; }
void install_press_callback(GLFWwindow*, PressCallback) {}
const char* pen_trace_directory() { return nullptr; }
std::int64_t process_cpu_us() { return -1; }

// The live demo needs the network source with interactive interpretation.
bool supports_live_interpretation(CaliperCore*) { return false; }
std::string session_link(const std::string&, const std::string&) { return {}; }
std::string stream_display_text(CaliperCore*, const std::string& text, const std::string& fallback) {
    return text.empty() ? fallback : text;
}
}
