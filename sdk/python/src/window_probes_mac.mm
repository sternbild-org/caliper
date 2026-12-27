// The window callbacks stamp requests when the main thread handles them.
#include "window_probes.h"

#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3native.h>

#import <Cocoa/Cocoa.h>
#include <stdexcept>
#include <time.h>

namespace caliper_py {

// Same clock as Python's time.monotonic_ns() on macOS (mach_absolute_time).
uint64_t mono_ns() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

struct WindowProbes::Observer {
    id token = nil;
};

WindowProbes::WindowProbes() = default;
WindowProbes::~WindowProbes() = default;

void WindowProbes::post_probe(GLFWwindow* window, int kind) {
    if (!window) throw std::runtime_error("post_probe needs a window");
    const uint64_t t0 = mono_ns();
    NSWindow* w = (NSWindow*)glfwGetCocoaWindow(window);
    WindowProbes* self = this;
    if (kind == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{ self->probe_done(0, t0); });
    } else if (kind == 1) {
        {
            std::lock_guard<std::mutex> lk(probe_mu_);
            probe_mouse_pending_.push_back(t0);
        }
        const NSRect r = w.contentView.bounds;
        NSEvent* ev = [NSEvent mouseEventWithType:NSEventTypeMouseMoved
                                         location:NSMakePoint(NSMidX(r), NSMidY(r))
                                    modifierFlags:0
                                        timestamp:[[NSProcessInfo processInfo] systemUptime]
                                     windowNumber:w.windowNumber
                                          context:nil
                                      eventNumber:0
                                       clickCount:0
                                         pressure:0];
        [NSApp postEvent:ev atStart:NO];   // documented as callable from subthreads
    } else if (kind == 2) {
        dispatch_async(dispatch_get_main_queue(), ^{
            [w performClose:nil];
            self->probe_done(2, t0);
        });
    } else {
        throw std::invalid_argument("post_probe: kind must be 0, 1 or 2");
    }
}

std::vector<std::tuple<int, uint64_t, uint64_t>> WindowProbes::probe_results(bool reset) {
    std::lock_guard<std::mutex> lk(probe_mu_);
    auto r = probes_;
    if (reset) probes_.clear();
    return r;
}

std::vector<std::tuple<uint64_t, bool>> WindowProbes::occlusion_log() {
    std::lock_guard<std::mutex> lk(probe_mu_);
    return occlusion_;
}

void WindowProbes::watch_occlusion(GLFWwindow* window) {
    NSWindow* nsw = (NSWindow*)glfwGetCocoaWindow(window);
    WindowProbes* self = this;
    {
        std::lock_guard<std::mutex> lk(probe_mu_);
        occlusion_.clear();
        occlusion_.emplace_back(mono_ns(), ([nsw occlusionState] & NSWindowOcclusionStateVisible) != 0);
    }
    observer_ = std::make_unique<Observer>();
    observer_->token = [[NSNotificationCenter defaultCenter]
        addObserverForName:NSWindowDidChangeOcclusionStateNotification
                    object:nsw
                     queue:nil
                usingBlock:^(NSNotification*) {
                    const bool vis = ([nsw occlusionState] & NSWindowOcclusionStateVisible) != 0;
                    std::lock_guard<std::mutex> lk(self->probe_mu_);
                    self->occlusion_.emplace_back(mono_ns(), vis);
                }];
}

void WindowProbes::note_mouse_probe() {
    std::lock_guard<std::mutex> lk(probe_mu_);
    if (probe_mouse_pending_.empty()) return;
    probes_.emplace_back(1, probe_mouse_pending_.front(), mono_ns());
    probe_mouse_pending_.pop_front();
}

void WindowProbes::stop_watching() {
    if (observer_) {
        [[NSNotificationCenter defaultCenter] removeObserver:observer_->token];
        observer_.reset();
    }
}

void WindowProbes::probe_done(int kind, uint64_t posted) {
    std::lock_guard<std::mutex> lk(probe_mu_);
    probes_.emplace_back(kind, posted, mono_ns());
}

}  // namespace caliper_py
