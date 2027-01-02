// GLFW supplies window coordinates but does not expose the X11 or Wayland event clock.
#include "core/platform/mouse_latency_recorder.h"
#include "protocol/env_gen.h"

#include <chrono>
#include <cstdlib>
#include <limits>

namespace caliper_host {
namespace mouse_trace {

double uptime() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

void read_event(GLFWwindow* window, Sample& s) {
    if (s.button >= 0) {
        // A warp need not produce a motion callback. X11 queries the cursor
        // at delivery, while Wayland returns the last compositor position.
        glfwGetCursorPos(window, &s.x, &s.y);
        s.position_source = glfwGetPlatform() == GLFW_PLATFORM_WAYLAND ? "last_position" : "cursor_query";
    } else {
        // A scroll callback carries offsets, not a position.
        s.x = s.y = std::numeric_limits<double>::quiet_NaN();
        s.position_source = "unavailable";
    }
}

} // namespace mouse_trace

void mouse_latency_start(GLFWwindow* window) {
    auto* trace = mouse_trace::Trace::open(window, std::getenv(caliper_env::kMouseLog));
    if (!trace) return;
    std::fprintf(trace->file, "# steady_clock seconds trickle=%d event_s unavailable because GLFW omits native event time\n",
                 int(ImGui::GetIO().ConfigInputTrickleEventQueue));
    trace->attach(mouse_trace::EventSource::Glfw);
}

void mouse_latency_stop() {
    mouse_trace::Trace::close();
}

} // namespace caliper_host
