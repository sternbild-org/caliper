#pragma once

// The main thread owns the trace and borrows the window and ImGui context.
// Only the native event source supplies an event type and timestamp.
#include "core/platform/mouse_latency.h"

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <array>
#include <cstdio>
#include <unordered_map>

namespace caliper_host::mouse_trace {

enum class EventSource { Native, Glfw };

struct Sample {
    unsigned sequence = 0, event_id = 0;
    int type = 0, imgui_type = 0, button = -1;
    double event = -1, callback = -1, consume_lo = -1, consume = -1;
    double x = 0, y = 0;
    const char* position_source = nullptr;
};

struct Trace {
    EventSource source = EventSource::Native;
    FILE* file = nullptr;
    GLFWwindow* window = nullptr;
    ImGuiContext* context = nullptr;
    GLFWmousebuttonfun button_callback = nullptr;
    GLFWcursorposfun position_callback = nullptr;
    GLFWscrollfun scroll_callback = nullptr;
    ImGuiID pre_hook = 0, post_hook = 0;
    unsigned sequence = 0, lines = 0;
    double consume_lo = -1;
    std::unordered_map<unsigned, Sample> pending;
    std::array<Sample, 3> press{}, first_motion{}, motion{};
    std::array<bool, 3> down{}, changed{};

    static Trace* open(GLFWwindow* window, const char* path);
    void attach(EventSource events = EventSource::Native);
    static void close();
    void line(const char* stage, const Sample& s, double camera = -1);
    Sample begin(int button);
    void queued(Sample s, unsigned first_id);
    void consumed();
};

double uptime();
void read_event(GLFWwindow* window, Sample& s);

} // namespace caliper_host::mouse_trace
