// On macOS, the mouse recorder traces native events through GLFW and ImGui to the
// first camera change for each press. On other systems it does nothing. The main thread owns the trace. The recorder
// borrows the window and desktop ImGui context until `mouse_latency_stop`
// restores the GLFW callbacks. If the recorder cannot open the log, it stays off.
#pragma once

struct GLFWwindow;

namespace caliper_host {

// CALIPER_MOUSE_LOG records native mouse timestamps, GLFW callbacks, ImGui consumption,
// and the first camera change of each press. Start after the backend installs its callbacks.
// Stop before backend shutdown. All calls use the main thread and the desktop ImGui context.
void mouse_latency_start(GLFWwindow* window);
void mouse_latency_stop();
void mouse_latency_consume();
bool mouse_latency_enabled();
void mouse_latency_camera(int button);

} // namespace caliper_host
