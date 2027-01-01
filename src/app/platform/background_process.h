#pragma once
// ============================================================================
// Desktop startup and background processes. On macOS a process that draws without a visible
// window, such as `caliper shot` or a test binary that opens hidden GLFW
// windows, must not show a Dock icon or a menu bar, and must never take the
// focus from the user's own work.
//
// use_background_activation_policy() creates the shared NSApplication if it
// does not exist and sets its activation policy to
// NSApplicationActivationPolicyProhibited: the process has no Dock icon and no
// menu bar, and AppKit never activates it. Call it before the first window
// exists, and again after any library call that may change the policy:
// glfwInit() sets NSApplicationActivationPolicyRegular unless the init hint
// GLFW_COCOA_MENUBAR is false (third_party/glfw/src/cocoa_init.m).
// disable_background_menu() sets this hint before glfwInit().
//
// background_activation_policy_active() reports whether the policy holds, for
// the tests that check it.
//
// has_window_server() is false on macOS when the process has no session of the window server,
// for example over SSH while nobody is logged in at the screen. glfwInit() then waits for a
// launch notification that never comes, thus a program calls this function first.
// On Linux the check looks for a display address for a platform in this
// GLFW build. Only glfwInit() establishes whether the connection works.
// On Windows the check always returns true. On failure, a non-null error
// receives a static diagnostic for the caller.
//
// Off macOS a process has no Dock icon or menu bar to suppress: a hidden
// window has no taskbar button on Windows. The policy and menu calls do
// nothing there, and background_activation_policy_active() returns true.
// ============================================================================

namespace caliper_host {

void use_background_activation_policy();
void disable_background_menu();
bool background_activation_policy_active();
bool has_window_server(const char** error = nullptr);

} // namespace caliper_host
