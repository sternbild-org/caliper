// Native event tap timestamps are available only with the Cocoa backend.
#include "core/platform/mouse_latency.h"
namespace caliper_host {
void mouse_latency_start(GLFWwindow*) {}
void mouse_latency_stop() {}
void mouse_latency_consume() {}
bool mouse_latency_enabled() { return false; }
void mouse_latency_camera(int) {}
}
