// Panel gestures use the input of the current ImGui item or ImPlot plot.
#include "runtime/live/live_panel_gesture.h"

#include <imgui.h>
#include <implot.h>

#include <cmath>

namespace caliper_live_views {

namespace {

constexpr float  kClickSlop = 3.0f;              // px a press may move and still be a click

}  // namespace

// A press, the drag and the release of a gesture on the item drawn just
// before (an InvisibleButton). Returns true on the release frame. In a view
// whose drag moves a camera (`camera`), a press that is not a selection is a
// camera press (camera_drag.h), which the view drives and which says whether
// it was a drag; others are drags past kClickSlop.
bool PanelGesture::track(ImVec2 mouse, bool may_select, bool camera) {
    Gesture& g = state_;
    ImGuiIO& io = ImGui::GetIO();
    g.pressed = false;
    if (ImGui::IsItemActivated()) {
        g = Gesture{};
        g.down = true;
        g.pressed = true;
        g.button = ImGui::IsMouseClicked(ImGuiMouseButton_Right) ? 1
                   : ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ? 2 : 0;
        g.shift = io.KeyShift;
        g.alt = io.KeyAlt;
        g.ctrl = io.KeyCtrl || io.KeySuper;
        g.x0 = g.lx = mouse.x;
        g.y0 = g.ly = mouse.y;
        g.selecting = may_select && g.shift && g.button == 0;
        g.rect = g.alt;
    }
    // Shift bypasses the camera. Use its remapped ImGui origin until a selection drag starts.
    if (camera && g.down && g.selecting && !g.moved) {
        const ImVec2 origin = io.MouseClickedPos[g.button];
        if ((io.MouseDown[g.button] || io.MouseReleased[g.button]) && ImGui::IsMousePosValid(&origin)) {
            g.x0 = origin.x;
            g.y0 = origin.y;
            if (g.lasso.size() == 2) {
                g.lasso[0] = g.x0;
                g.lasso[1] = g.y0;
            }
        }
    }
    if (g.down && !(camera && !g.selecting) && !g.moved && std::hypot(mouse.x - g.x0, mouse.y - g.y0) > kClickSlop)
        g.moved = true;
    if (g.down && ImGui::IsItemDeactivated()) {
        g.down = false;
        return true;
    }
    if (camera && g.down && g.selecting) trace(mouse);
    return false;
}

// The lasso follows distinct pointer positions. A rectangle keeps only its two corners.
void PanelGesture::trace(ImVec2 mouse) {
    Gesture& g = state_;
    if (g.rect) g.lasso = {g.x0, g.y0, mouse.x, mouse.y};
    else if (g.lasso.empty()) g.lasso = {g.x0, g.y0};
    else if (g.moved && (mouse.x != g.lasso[g.lasso.size() - 2] || mouse.y != g.lasso.back()))
        g.lasso.insert(g.lasso.end(), {mouse.x, mouse.y});
}

std::vector<float> PanelGesture::polygon() const {
    const auto& p = state_.lasso;
    if (!state_.rect || p.size() < 4) return p;
    return {p[0], p[1], p[2], p[1], p[2], p[3], p[0], p[3]};
}

void PanelGesture::remember(ImVec2 mouse) {
    state_.lx = mouse.x;
    state_.ly = mouse.y;
}

void PanelGesture::track_cells(double x, double y) {
    if (state_.pressed) {
        state_.d0x = x;
        state_.d0y = y;
    }
    state_.d1x = x;
    state_.d1y = y;
}

bool PanelGesture::track_plot(double mx) {
    Gesture& g = state_;
    ImGuiIO& io = ImGui::GetIO();
    if (!g.down && ImPlot::IsPlotHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        g = Gesture{};
        g.down = true;
        g.shift = io.KeyShift;
        g.selecting = g.shift;
        g.x0 = g.lx = io.MousePos.x;
        g.y0 = g.ly = io.MousePos.y;
        g.d0x = g.d1x = mx;
    }
    if (!g.down) return false;
    if (!g.moved && std::hypot(io.MousePos.x - g.x0, io.MousePos.y - g.y0) > kClickSlop) g.moved = true;
    g.d1x = mx;
    return true;
}

bool PanelGesture::release_plot() {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) return false;
    state_.down = false;
    return true;
}

}  // namespace caliper_live_views
