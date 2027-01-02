// The main thread matches GLFW callbacks to ImGui event IDs. Each press
// records at most one camera change. Stop restores the borrowed callbacks.
#include "core/platform/mouse_latency_recorder.h"

#include <imgui_internal.h>
#include <memory>
#include <optional>

namespace caliper_host {
namespace mouse_trace {

static std::unique_ptr<Trace> trace;
constexpr unsigned kLineLimit = 60000;

Trace* Trace::open(GLFWwindow* window, const char* path) {
    if (trace || !path || !*path || !ImGui::GetCurrentContext()) return nullptr;
    FILE* file = std::fopen(path, "a");
    if (!file) return nullptr;
    trace = std::make_unique<Trace>();
    trace->file = file;
    trace->window = window;
    trace->context = ImGui::GetCurrentContext();
    return trace.get();
}

// NewFrame starts the consumption interval on the adapter's clock.
// A camera widget can consume adjacent motion after the NewFrame hook.
void Trace::line(const char* stage, const Sample& s, double camera) {
    if (!file || lines >= kLineLimit) return;
    if (source == EventSource::Glfw) {
        std::fprintf(file, "%s\t%u\t%u\t%d\t%d\t%.9f\t%.9f\t%.9f\t%.9f\t%d\t%.3f\t%.3f\t%s\n",
                     stage, s.sequence, s.event_id, s.imgui_type, s.button, s.callback, s.consume_lo,
                     s.consume, camera, context->FrameCount, s.x, s.y, s.position_source);
    } else {
        std::fprintf(file, "%s\t%u\t%u\t%d\t%d\t%d\t%.9f\t%.9f\t%.9f\t%.9f\t%.9f\t%d\t%.3f\t%.3f\n",
                     stage, s.sequence, s.event_id, s.type, s.imgui_type, s.button, s.event, s.callback,
                     s.consume_lo, s.consume, camera, context->FrameCount, s.x, s.y);
    }
    if (++lines == kLineLimit) std::fputs("# trace limit reached\n", file);
}

Sample Trace::begin(int button) {
    Sample s;
    s.callback = uptime();
    s.sequence = ++sequence;
    s.button = button;
    read_event(window, s);
    return s;
}

void Trace::queued(Sample s, unsigned first_id) {
    line("callback", s);
    // A button callback can add a press position and modifier events before the button.
    // Match IDs, never coordinates, because a fast drag can revisit the same point.
    for (const ImGuiInputEvent& e : context->InputEventsQueue) {
        if (e.EventId < first_id) continue;
        if (e.Type != ImGuiInputEventType_MousePos && e.Type != ImGuiInputEventType_MouseButton &&
            e.Type != ImGuiInputEventType_MouseWheel) continue;
        s.event_id = e.EventId;
        s.imgui_type = int(e.Type);
        pending.emplace(e.EventId, s);
    }
    if (pending.size() > 4096) {
        std::fputs("# pending event limit reached; unmatched events discarded\n", file);
        pending.clear();
    }
}

void Trace::consumed() {
    const double now = uptime();
    for (const ImGuiInputEvent& e : context->InputEventsTrail) {
        auto it = pending.find(e.EventId);
        if (it == pending.end()) continue;
        Sample s = it->second;
        pending.erase(it);
        s.consume_lo = consume_lo;
        s.consume = now;
        line("consume", s);
        if (e.Type == ImGuiInputEventType_MouseButton && e.MouseButton.Button < 3) {
            const int b = e.MouseButton.Button;
            down[b] = e.MouseButton.Down;
            if (down[b]) {
                press[b] = s;
                first_motion[b] = {};
                motion[b] = {};
                changed[b] = false;
            }
        } else if (e.Type == ImGuiInputEventType_MousePos) {
            for (int b = 0; b < 3; ++b) {
                if (!down[b]) continue;
                if (!first_motion[b].sequence) first_motion[b] = s;
                motion[b] = s;
            }
        }
    }
    // Flush after timestamps to limit disk work during a drag.
    if (context->FrameCount % 60 == 0) std::fflush(file);
}

struct CursorPosition { double x, y; };

// The previous callback queues the ImGui events. It must still run after
// the log reaches its limit.
template<class Callback, class... Args>
static void forward_input(int button, std::optional<CursorPosition> cursor, Callback callback, Args... args) {
    Trace& t = *trace;
    if (t.lines >= kLineLimit) {
        if (callback) callback(args...);
        return;
    }
    Sample s = t.begin(button);
    if (cursor && t.source == EventSource::Glfw) {
        s.x = cursor->x;
        s.y = cursor->y;
        s.position_source = "motion";
    }
    const unsigned first = t.context->InputEventsNextEventId;
    if (callback) callback(args...);
    t.queued(s, first);
}

void Trace::attach(EventSource events) {
    source = events;
    if (source == EventSource::Glfw) {
        std::fputs("stage\tsequence\tevent_id\timgui_type\tbutton\tcallback_s\tconsume_lo_s\tconsume_s\tcamera_s\tframe\tx\ty\tposition_source\n", file);
    } else {
        std::fputs("stage\tsequence\tevent_id\tns_type\timgui_type\tbutton\tevent_s\tcallback_s\tconsume_lo_s\tconsume_s\tcamera_s\tframe\tx\ty\n", file);
    }
    button_callback = glfwSetMouseButtonCallback(window, [](GLFWwindow* w, int b, int action, int mods) {
        forward_input(b, std::nullopt, trace->button_callback, w, b, action, mods);
    });
    position_callback = glfwSetCursorPosCallback(window, [](GLFWwindow* w, double x, double y) {
        forward_input(-1, CursorPosition{x, y}, trace->position_callback, w, x, y);
    });
    scroll_callback = glfwSetScrollCallback(window, [](GLFWwindow* w, double x, double y) {
        forward_input(-1, std::nullopt, trace->scroll_callback, w, x, y);
    });
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_NewFramePre;
    hook.Callback = [](ImGuiContext*, ImGuiContextHook*) { trace->consume_lo = uptime(); };
    pre_hook = ImGui::AddContextHook(context, &hook);
    hook.Type = ImGuiContextHookType_NewFramePost;
    hook.Callback = [](ImGuiContext*, ImGuiContextHook*) { trace->consumed(); };
    post_hook = ImGui::AddContextHook(context, &hook);
}

void Trace::close() {
    if (!trace) return;
    Trace& t = *trace;
    glfwSetMouseButtonCallback(t.window, t.button_callback);
    glfwSetCursorPosCallback(t.window, t.position_callback);
    glfwSetScrollCallback(t.window, t.scroll_callback);
    ImGui::RemoveContextHook(t.context, t.pre_hook);
    ImGui::RemoveContextHook(t.context, t.post_hook);
    std::fclose(t.file);
    trace.reset();
}

} // namespace mouse_trace

using namespace mouse_trace;

bool mouse_latency_enabled() { return trace && trace->lines < kLineLimit; }

void mouse_latency_consume() {
    if (mouse_latency_enabled()) trace->consumed();
}

void mouse_latency_camera(int button) {
    if (!mouse_latency_enabled() || button < 0 || button >= 3) return;
    Trace& t = *trace;
    if (t.changed[button] || !t.press[button].sequence || !t.motion[button].sequence) return;
    const double now = uptime();
    t.changed[button] = true;
    t.line("camera_press", t.press[button], now);
    t.line("camera_first_motion", t.first_motion[button], now);
    t.line("camera_motion", t.motion[button], now);
}

} // namespace caliper_host
