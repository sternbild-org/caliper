// EmbeddedWindow attaches a canvas and handles its main thread events.
// Core owns the handle and UI contexts. RenderOwner draws periodic frames.
// Failed attachments and invalid event loop requests raise exceptions.
#pragma once

#include <caliper/embed.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace caliper_py {

class RenderOwner;
struct UiContexts;
class WindowProbes;

// The main thread owns the window and its callbacks. Any thread can ask
// the loop to stop. Core clears the handle before the last event pump.
class EmbeddedWindow {
public:
    EmbeddedWindow(CaliperCore* const& core, const UiContexts& ui, RenderOwner& owner,
                   WindowProbes& probes);
    ~EmbeddedWindow();

    // activate=False keeps the script's terminal frontmost (no app activation,
    // no key focus); the window is still shown.
    void open_window(int width, int height, const std::string& title, bool activate);

    void open_offscreen(int width, int height);

    // --- main-thread event pumping ------------------------------------------
    void poll();

    // Block in the AppKit event loop up to `timeout` seconds (returns early on
    // an event). The GIL is released while waiting.
    void wait_events(double timeout);

    // Run the AppKit event loop on the main thread until stop_event_loop() is
    // called (from any thread), the window is closed, `timeout` seconds passed
    // (< 0: no limit) or a Python signal handler raises (KeyboardInterrupt).
    // The GIL is held only for a signal check every `signal_check` seconds, so
    // a training loop on another Python thread runs at full speed. Returns True
    // if the window was closed.
    bool run_event_loop(double signal_check, double timeout);

    // Any thread: make run_event_loop() return.
    void stop_event_loop();

    bool should_close() const;

    int64_t window_number() const;

    void set_window_pos(int x, int y);

    void post_probe(int kind);

    void close();

    bool attached() const { return attached_; }
    bool is_offscreen() const { return offscreen_; }
    bool has_window() const { return win_ != nullptr; }
    int width() const { return width_; }
    int height() const { return height_; }
    float content_scale() const { return scale_; }

private:
    // Input from GLFW callbacks (main thread): straight into the core in the
    // synchronous mode, queued for the render thread otherwise.
    void send(CaliperInputEvent ev);

    static EmbeddedWindow* self(GLFWwindow* w);

    void install_callbacks();

    // Core owns these references until the window closes.
    CaliperCore* const& core_;
    const UiContexts& ui_contexts_;
    RenderOwner& owner_;
    WindowProbes& probes_;
    GLFWwindow* win_ = nullptr;
    bool glfw_inited_ = false;
    bool attached_ = false;
    bool offscreen_ = false;
    int width_ = 0, height_ = 0;
    float scale_ = 1.f;
    std::atomic<bool> loop_stop_{false};
    struct Activity;
    std::unique_ptr<Activity> activity_;
};

double now_ms();
void require_main_thread(const char* what);
void require_desktop_session();

}  // namespace caliper_py
