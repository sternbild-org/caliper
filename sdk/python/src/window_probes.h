// WindowProbes measures the response of the window and records its visibility.
// The caller owns the window. A request without one throws before dispatch.
#pragma once

#include "protocol/base/thread_safety.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <tuple>
#include <vector>

namespace caliper_py {

// Probe and frame timestamps use the same clock as Python.
uint64_t mono_ns();

// The main thread records window changes. Any thread can request a
// measurement and read the results under the probe mutex.
class WindowProbes {
public:
    WindowProbes();
    ~WindowProbes();

    // Each probe is posted from the calling (any) thread and stamped when the
    // MAIN thread services it, which happens only while it runs the AppKit
    // event loop (poll / wait_events / run_event_loop):
    //   kind 0: a block on the main dispatch queue (the run loop is serviced);
    //   kind 1: a synthetic mouse-move NSEvent at the window centre, stamped in
    //           GLFW's cursor callback (the input path ImGui hover rides on);
    //   kind 2: -[NSWindow performClose:] on the main queue (the close button's
    //           effect: GLFW's should-close flag).
    // probe_results() returns [(kind, posted_ns, handled_ns)] for handled probes.
    void post_probe(GLFWwindow* window, int kind);

    std::vector<std::tuple<int, uint64_t, uint64_t>> probe_results(bool reset);

    // Occlusion transitions of the window, [(mono_ns, visible)], the first entry
    // being the state at open. macOS throttles drawables of an occluded window
    // (the render thread's frame then waits in -nextDrawable), so this tells a
    // throttled window from a slow renderer. Updated only while the main thread
    // runs the event loop (AppKit delivers the notification there).
    std::vector<std::tuple<uint64_t, bool>> occlusion_log();

    void watch_occlusion(GLFWwindow* window);

    void note_mouse_probe();

    void stop_watching();

private:
    void probe_done(int kind, uint64_t posted);

    std::mutex probe_mu_;
    std::deque<uint64_t> probe_mouse_pending_ CALIPER_GUARDED_BY(probe_mu_);
    std::vector<std::tuple<int, uint64_t, uint64_t>> probes_ CALIPER_GUARDED_BY(probe_mu_);
    std::vector<std::tuple<uint64_t, bool>> occlusion_ CALIPER_GUARDED_BY(probe_mu_);
    // Only the main thread starts and stops observation.
    struct Observer;
    std::unique_ptr<Observer> observer_;
};

}  // namespace caliper_py
