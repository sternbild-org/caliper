// Linux startup has no activation policy to set. These checks keep no
// state and allow GLFW to initialize.
#include "app/platform/background_process.h"

namespace caliper_host {
// Only AppKit needs an activation policy to keep a hidden process out of the Dock.
void use_background_activation_policy() {}
void disable_background_menu() {}
bool background_activation_policy_active() { return true; }
bool has_window_server(const char**) { return true; }
}
