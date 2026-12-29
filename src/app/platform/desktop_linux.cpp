// Linux keeps the in-app folder chooser and GLFW cursor events. These
// frame-thread hooks have no state and return empty results when unavailable.
#include "app/platform/desktop.h"
#include "app/platform/folder_picker.h"
#include "protocol/env_gen.h"

#include <cstdlib>

namespace caliper_host {
FolderChooser native_folder_chooser(GLFWwindow*, bool) { return {}; }
FolderNotice folder_reveal(bool, FolderNotice) { return {}; }
void install_press_callback(GLFWwindow*, PressCallback) {}
const char* pen_trace_directory() { return std::getenv(caliper_env::kTestBlueprintUiShots); }

// The live demo needs the network source with interactive interpretation.
bool supports_live_interpretation(CaliperCore*) { return false; }
std::string session_link(const std::string&, const std::string&) { return {}; }
}
