#include "app/platform/desktop.h"
#include "app/platform/folder_picker.h"
#include "protocol/env_gen.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_net_source.h"

#include <GLFW/glfw3.h>
#include <cstdlib>

namespace caliper_host {
// Cocoa sends a press without its position. Record the position before
// the next motion event can change the cursor seen by the frame.
void install_press_callback(GLFWwindow* window, PressCallback callback) {
    glfwSetMouseButtonCallback(window, callback);
}

FolderNotice folder_reveal(bool hidden, FolderNotice notice) {
    return [hidden, notice = std::move(notice)](const std::string& folder) {
        notice(folder);
        if (!hidden) reveal_in_finder(folder);
    };
}

const char* pen_trace_directory() { return std::getenv(caliper_env::kTestBlueprintUiShots); }

bool supports_live_interpretation(CaliperCore* core) {
    auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
    return net && net->programs_ready(nullptr) && net->supports_interpretation();
}
}  // namespace caliper_host
