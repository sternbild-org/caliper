// AppKit supplies native event times and pressure on the main thread.
// An unavailable log leaves the recorder off.
#include "protocol/env_gen.h"

#import <AppKit/AppKit.h>
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include "core/platform/mouse_latency_recorder.h"
#include <imgui_internal.h>

#include <cstdlib>

namespace caliper_host {
namespace mouse_trace {

double uptime() { return NSProcessInfo.processInfo.systemUptime; }

void read_event(GLFWwindow* window, Sample& s) {
    NSEvent* event = NSApp.currentEvent;
    NSWindow* native = glfwGetCocoaWindow(window);
    if (event && event.windowNumber == native.windowNumber) {
        switch (event.type) {
        case NSEventTypeLeftMouseDown: case NSEventTypeLeftMouseUp: case NSEventTypeLeftMouseDragged:
            s.button = 0; break;
        case NSEventTypeRightMouseDown: case NSEventTypeRightMouseUp: case NSEventTypeRightMouseDragged:
            s.button = 1; break;
        case NSEventTypeOtherMouseDown: case NSEventTypeOtherMouseUp: case NSEventTypeOtherMouseDragged:
            s.button = int(event.buttonNumber); break;
        case NSEventTypeMouseMoved: case NSEventTypeScrollWheel: break;
        default: return;
        }
        s.type = int(event.type);
        s.event = event.timestamp;
        s.x = event.locationInWindow.x;
        s.y = native.contentView.bounds.size.height - event.locationInWindow.y;
    }
}

} // namespace mouse_trace

using namespace mouse_trace;

static id pressure_monitor = nil;

void mouse_latency_start(GLFWwindow* window) {
    auto* trace = Trace::open(window, std::getenv(caliper_env::kMouseLog));
    if (!trace) return;
    NSView* view = ((NSWindow*)glfwGetCocoaWindow(window)).contentView;
    std::fprintf(trace->file, "# uptime_seconds pressure=%ld recognizers=%lu key=%d trickle=%d\n",
                 view.pressureConfiguration ? long(view.pressureConfiguration.pressureBehavior) : -1L,
                 (unsigned long)view.gestureRecognizers.count, int(view.window.isKeyWindow),
                 int(trace->context->IO.ConfigInputTrickleEventQueue));
    trace->attach();
    // GLFW does not forward pressure events. Keep their native behavior in the trace
    // to distinguish the device's effective configuration from a nil view property.
    pressure_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskPressure
        handler:^NSEvent*(NSEvent* event) {
            if (mouse_latency_enabled() && event.window == glfwGetCocoaWindow(window)) {
                const double now = uptime();
                std::fprintf(trace->file, "# pressure event_s=%.9f delivery_s=%.9f behavior=%ld stage=%ld\n",
                             event.timestamp, now, long(event.pressureBehavior), long(event.stage));
                ++trace->lines;
            }
            return event;
        }];
}

void mouse_latency_stop() {
    if (pressure_monitor) [NSEvent removeMonitor:pressure_monitor];
    pressure_monitor = nil;
    Trace::close();
}

} // namespace caliper_host
