// Pass window input to the frame owner and keep AppKit on the main thread.
#include "embedded_window.h"

#include "glfw_input.h"
#include "render_owner.h"
#include "window_probes.h"

#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3native.h>
#include <imgui.h>
#include <nanobind/nanobind.h>

#import <Cocoa/Cocoa.h>
#include <algorithm>
#include <chrono>
#include <pthread.h>
#include <stdexcept>

namespace caliper_py {
namespace nb = nanobind;

struct EmbeddedWindow::Activity {
    id<NSObject> token = nil;
};

EmbeddedWindow::EmbeddedWindow(CaliperCore* const& core, const UiContexts& ui, RenderOwner& owner,
               WindowProbes& probes)
    : core_(core), ui_contexts_(ui), owner_(owner), probes_(probes) {}

EmbeddedWindow::~EmbeddedWindow() = default;

void EmbeddedWindow::open_window(int width, int height, const std::string& title, bool activate) {
    if (attached_) throw std::runtime_error("a canvas is already attached (one per core)");
    if (width <= 0 || height <= 0) throw std::invalid_argument("window size must be positive");
    // Direct Core callers can bypass the Python canvas setup.
    require_desktop_session();
    @autoreleasepool {
        ScopedUiContexts contexts(ui_contexts_);
        glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE);
        if (!glfwInit()) throw std::runtime_error("glfwInit failed");
        glfw_inited_ = true;
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
        glfwWindowHint(GLFW_SCALE_FRAMEBUFFER, GLFW_TRUE);
        glfwWindowHint(GLFW_FOCUSED, activate ? GLFW_TRUE : GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUS_ON_SHOW, activate ? GLFW_TRUE : GLFW_FALSE);
        win_ = glfwCreateWindow(width, height, title.c_str(), nullptr, nullptr);
        if (!win_) throw std::runtime_error("glfwCreateWindow failed");
        glfwSetWindowUserPointer(win_, this);

        id view = glfwGetCocoaView(win_);
        if (!view) {
            NSWindow* nsw = (NSWindow*)glfwGetCocoaWindow(win_);
            view = nsw.contentView;
        }
        int fbw = 0, fbh = 0;
        glfwGetFramebufferSize(win_, &fbw, &fbh);
        float sx = 1.f, sy = 1.f;
        glfwGetWindowContentScale(win_, &sx, &sy);
        scale_ = sx > 0 ? sx : 1.f;

        CaliperCanvasDesc c{};
        c.struct_size = sizeof c;
        c.mode = CALIPER_CANVAS_WINDOW;
        c.width = fbw;
        c.height = fbh;
        c.content_scale = scale_;
        if (!caliper_core_attach_canvas(core_, (__bridge void*)view, &c)) {
            std::string err = caliper_core_last_error(core_);
            glfwDestroyWindow(win_);
            win_ = nullptr;
            throw std::runtime_error("attach_canvas(window) failed: " + err);
        }
        width_ = fbw;
        height_ = fbh;
        attached_ = true;
        offscreen_ = false;
        install_callbacks();
        probes_.watch_occlusion(win_);
        // Opening a window makes this process an AppKit app, and macOS
        // naps an app whose windows are all occluded while its main thread
        // idles in the event loop (caliper.run): timers coalesce and EVERY
        // thread is throttled, the training thread included (measured:
        // render 9 fps, training -40 %). A training script is user work.
        if (!activity_) activity_ = std::make_unique<Activity>();
        if (!activity_->token)
            activity_->token = [[NSProcessInfo processInfo]
                beginActivityWithOptions:(NSActivityUserInitiatedAllowingIdleSystemSleep |
                                          NSActivityLatencyCritical)
                                  reason:@"caliper: live view of a training run"];
        if (activate) {
            NSApplication* app = [NSApplication sharedApplication];
            [app activateIgnoringOtherApps:YES];
            glfwFocusWindow(win_);
        }
    }
}

void EmbeddedWindow::open_offscreen(int width, int height) {
    if (attached_) throw std::runtime_error("a canvas is already attached (one per core)");
    CaliperCanvasDesc c{};
    c.struct_size = sizeof c;
    c.mode = CALIPER_CANVAS_OFFSCREEN;
    c.width = width;
    c.height = height;
    c.content_scale = 1.0f;
    int ok;
    @autoreleasepool {
        ScopedUiContexts contexts(ui_contexts_);
        ok = caliper_core_attach_canvas(core_, nullptr, &c);
    }
    if (!ok)
        throw std::runtime_error(std::string("attach_canvas(offscreen) failed: ") +
                                 caliper_core_last_error(core_));
    width_ = width;
    height_ = height;
    scale_ = 1.f;
    attached_ = true;
    offscreen_ = true;
}

void EmbeddedWindow::poll() {
    if (!win_) return;
    require_main_thread("poll");
    nb::gil_scoped_release nogil;
    glfwPollEvents();
}

void EmbeddedWindow::wait_events(double timeout) {
    if (!win_) return;
    require_main_thread("wait_events");
    nb::gil_scoped_release nogil;
    glfwWaitEventsTimeout(timeout > 0 ? timeout : 0.0);
}

bool EmbeddedWindow::run_event_loop(double signal_check, double timeout) {
    if (!win_) throw std::runtime_error("run_event_loop needs a window");
    require_main_thread("run_event_loop");
    loop_stop_.store(false);
    // Longer intervals reduce interpreter wakeups but delay Python signal checks.
    constexpr double kDefaultSignalCheckSeconds = 0.1;
    const double dt = signal_check > 0 ? signal_check : kDefaultSignalCheckSeconds;
    const double deadline = timeout >= 0 ? now_ms() + timeout * 1e3 : -1.0;
    for (;;) {
        {
            nb::gil_scoped_release nogil;
            double until = now_ms() + dt * 1e3;
            if (deadline >= 0) until = std::min(until, deadline);
            while (!loop_stop_.load() && !glfwWindowShouldClose(win_)) {
                const double left = (until - now_ms()) * 1e-3;
                if (left <= 0) break;
                glfwWaitEventsTimeout(left);
            }
        }
        if (PyErr_CheckSignals() != 0) throw nb::python_error();
        if (glfwWindowShouldClose(win_)) return true;
        if (loop_stop_.load()) return false;
        if (deadline >= 0 && now_ms() >= deadline) return false;
    }
}

void EmbeddedWindow::stop_event_loop() {
    loop_stop_.store(true);
    if (win_) glfwPostEmptyEvent();
}

bool EmbeddedWindow::should_close() const {
    return win_ ? glfwWindowShouldClose(win_) != 0 : false;
}

int64_t EmbeddedWindow::window_number() const {
    if (!win_) return -1;
    NSWindow* w = (NSWindow*)glfwGetCocoaWindow(win_);
    return (int64_t)w.windowNumber;
}

void EmbeddedWindow::set_window_pos(int x, int y) {
    if (!win_) return;
    require_main_thread("set_window_pos");
    glfwSetWindowPos(win_, x, y);
}

void EmbeddedWindow::post_probe(int kind) {
    probes_.post_probe(win_, kind);
}

void EmbeddedWindow::close() {
    probes_.stop_watching();
    if (activity_ && activity_->token)
        [[NSProcessInfo processInfo] endActivity:activity_->token];
    activity_.reset();
    if (win_) {
        glfwDestroyWindow(win_);
        win_ = nullptr;
    }
    if (glfw_inited_) {
        // Pump once so AppKit actually removes the window from screen.
        glfwPollEvents();
        glfwTerminate();
        glfw_inited_ = false;
    }
    attached_ = false;
}

void EmbeddedWindow::send(CaliperInputEvent ev) {
    if (!core_) return;
    ev.struct_size = sizeof ev;
    if (owner_.rendering()) {
        owner_.enqueue_input(ev);
        return;
    }
    ScopedUiContexts contexts(ui_contexts_);
    caliper_core_event(core_, &ev);
}

EmbeddedWindow* EmbeddedWindow::self(GLFWwindow* w) {
    return static_cast<EmbeddedWindow*>(glfwGetWindowUserPointer(w));
}

void EmbeddedWindow::install_callbacks() {
    glfwSetCursorPosCallback(win_, [](GLFWwindow* w, double x, double y) {
        EmbeddedWindow* c = self(w);
        c->probes_.note_mouse_probe();
        CaliperInputEvent ev{};
        ev.type = CALIPER_EVENT_MOUSE_MOVE;
        ev.x = (float)(x * c->scale_);
        ev.y = (float)(y * c->scale_);
        c->send(ev);
    });
    glfwSetMouseButtonCallback(win_, [](GLFWwindow* w, int button, int action, int) {
        if (button > 2) return;
        CaliperInputEvent ev{};
        ev.type = CALIPER_EVENT_MOUSE_BUTTON;
        ev.button = button;  // GLFW left/right/middle == 0/1/2
        ev.down = action == GLFW_PRESS;
        self(w)->send(ev);
    });
    glfwSetScrollCallback(win_, [](GLFWwindow* w, double dx, double dy) {
        CaliperInputEvent ev{};
        ev.type = CALIPER_EVENT_MOUSE_SCROLL;
        ev.dx = (float)dx;
        ev.dy = (float)dy;
        self(w)->send(ev);
    });
    glfwSetKeyCallback(win_, [](GLFWwindow* w, int key, int, int action, int mods) {
        if (action == GLFW_REPEAT) action = GLFW_PRESS;
        const int k = glfw_to_imgui_key(key);
        if (k == ImGuiKey_None) return;
        CaliperInputEvent ev{};
        ev.type = CALIPER_EVENT_KEY;
        ev.key = k;
        ev.down = action == GLFW_PRESS;
        ev.mods = glfw_mods_to_caliper(mods);
        self(w)->send(ev);
    });
    glfwSetCharCallback(win_, [](GLFWwindow* w, unsigned int cp) {
        CaliperInputEvent ev{};
        ev.type = CALIPER_EVENT_TEXT;
        ev.codepoint = cp;
        self(w)->send(ev);
    });
    glfwSetFramebufferSizeCallback(win_, [](GLFWwindow* w, int fw, int fh) {
        EmbeddedWindow* c = self(w);
        if (fw <= 0 || fh <= 0) return;  // minimized
        c->width_ = fw;
        c->height_ = fh;
        CaliperInputEvent ev{};
        ev.type = CALIPER_EVENT_RESIZE;
        ev.width = fw;
        ev.height = fh;
        c->send(ev);
    });
    glfwSetWindowContentScaleCallback(win_, [](GLFWwindow* w, float sx, float) {
        EmbeddedWindow* c = self(w);
        if (sx <= 0) return;
        c->scale_ = sx;
        CaliperInputEvent ev{};
        ev.type = CALIPER_EVENT_CONTENT_SCALE;
        ev.scale = sx;
        c->send(ev);
    });
    glfwSetWindowFocusCallback(win_, [](GLFWwindow* w, int focused) {
        CaliperInputEvent ev{};
        ev.type = CALIPER_EVENT_FOCUS;
        ev.focused = focused;
        self(w)->send(ev);
    });
    // Live resize: AppKit runs a nested loop while the user drags the
    // corner; GLFW reports refresh requests from inside it, so render there
    // to keep the canvas live during the drag. With the render thread
    // running it repaints on its own; rendering here would race it.
    glfwSetWindowRefreshCallback(win_, [](GLFWwindow* w) {
        EmbeddedWindow* c = self(w);
        if (c->core_ && !c->owner_.rendering()) {
            @autoreleasepool {
                ScopedUiContexts contexts(c->ui_contexts_);
                caliper_core_frame(c->core_);
            }
        }
    });
}

double now_ms() {
    using clk = std::chrono::steady_clock;
    return std::chrono::duration<double, std::milli>(clk::now().time_since_epoch()).count();
}

void require_main_thread(const char* what) {
    if (!pthread_main_np())
        throw std::runtime_error(std::string("caliper: ") + what +
                                 " must be called from the main thread (AppKit/GLFW)");
}

// Without a desktop session, GLFW can wait for an AppKit launch notification
// that macOS cannot deliver. The session query does not start AppKit.
void require_desktop_session() {
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (!session)
        throw std::runtime_error("A native window requires a macOS desktop session. "
                                 "Use caliper.offscreen() to draw without a window.");
    CFRelease(session);
}

}  // namespace caliper_py
