// The main thread borrows the GLFW window and ImGui context. The shared
// recorder owns the callbacks and stays off if the log cannot open.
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

void read_event(GLFWwindow*, Sample& s) {
    // GLFW has no native timestamp, AppKit type or pressure. A cursor query
    // can see a later position on X11. Negative coordinates are valid.
    s.x = s.y = std::numeric_limits<double>::quiet_NaN();
}

} // namespace mouse_trace

void mouse_latency_start(GLFWwindow* window) {
    auto* trace = mouse_trace::Trace::open(window, std::getenv(caliper_env::kMouseLog));
    if (!trace) return;
    std::fprintf(trace->file, "# uptime_seconds trickle=%d\n", int(ImGui::GetIO().ConfigInputTrickleEventQueue));
    trace->attach();
}

void mouse_latency_stop() {
    mouse_trace::Trace::close();
}

} // namespace caliper_host
