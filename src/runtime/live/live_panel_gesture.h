// PanelGesture tracks a panel press through camera motion, selection and release.
#pragma once

#include "core/platform/mouse_latency.h"
#include "runtime/live/camera_drag.h"
#include "runtime/live/camera_input.h"
#include "runtime/scene/camera.h"

#include <imgui.h>

#include <optional>
#include <vector>

namespace caliper_live_views {

// The pointer gesture on a view while a host listens for events: the browser
// element's rule (sdk/js/views/interact.ts), except for the camera presses
// below, which the browser element does not follow yet. A shift-drag selects; a drag
// without shift pans or orbits; a press and release that moved at most
// kClickSlop pixels is a click (a pick), and with shift it also clears the
// selection. In a view with a camera (a scene, points), a press without shift
// moves the camera from its first point of motion, and it is a click when the
// pointer stayed within kCameraClickTolerance points of the press all along
// (camera_drag.h): the camera then goes back to the camera of the press.
// What a camera press keeps (camera_drag.h): the view's camera and its moved() (a scene view's;
// false for the points view, which has none).
struct SceneCameraState {
    caliper_scene::ViewCamera camera;
    bool moved = false;
};

struct Gesture {
    bool down = false, moved = false, selecting = false;
    bool pressed = false;            // the press came in this frame
    bool shift = false, alt = false, ctrl = false;
    int button = 0;                  // ImGuiMouseButton of the press
    float x0 = 0.0f, y0 = 0.0f;      // press position (screen)
    float lx = 0.0f, ly = 0.0f;      // the pointer when the drag last moved the view
    CameraPress<SceneCameraState> press;   // a camera press (a scene's, the points view's)
    double d0x = 0.0, d0y = 0.0, d1x = 0.0, d1y = 0.0;   // drag ends in data coordinates
    std::vector<float> lasso;        // points: the lasso (x, y pairs, screen)
    bool rect = false;               // points: shift + alt selects a rectangle
};

// The frame thread drives one gesture per panel. The panel reads its state
// to draw the drag and report the selection before it ends the gesture.
class PanelGesture {
public:
    const Gesture& state() const { return state_; }
    bool track(ImVec2 mouse, bool may_select, bool camera = false);
    bool track_plot(double x);
    bool release_plot();
    void remember(ImVec2 mouse);
    void track_cells(double x, double y);
    std::vector<float> polygon() const;
    void clear_lasso() { state_.lasso.clear(); }
    void end_selection() { state_.selecting = false; }

    template <class V>
    void drive_camera(V& view, bool released) {
        Gesture& g = state_;
        if (g.selecting) return;
        if (g.pressed) camera_press_begin(g.press, view, g.x0, g.y0);
        if (!g.down && !released) return;
        const auto before = caliper_host::mouse_latency_enabled()
                                ? std::optional<caliper_scene::ViewCamera>(view.state().camera) : std::nullopt;
        camera_press_input(g.press, view, g.button, released);
        if (before && !same_camera(*before, view.state().camera)) caliper_host::mouse_latency_camera(g.button);
        g.moved = !g.press.click();
    }

    template <class V, class F>
    void change_camera(V& view, F&& change) {
        camera_press_change(state_.press, view, change);
    }

private:
    Gesture state_;
    void trace(ImVec2 mouse);
};

}  // namespace caliper_live_views
