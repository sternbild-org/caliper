#include "runtime/embed/core_lifecycle.h"

#include <imgui.h>
#include <implot.h>
#include <implot3d.h>

namespace caliper_host {

void core_create_ui_context() {
    // Host-owned ImGui/ImPlot contexts must exist before the renderer
    // initializes its ImGui backends. None of these touch the GPU.
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImPlot3D::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // Docking (ImGui docking branch): the instrument page hosts a docked
    // desktop — instrument windows tile into a central node + side column.
    // Persisted per-window/dockspace layout lives in imgui.ini (host-owned).
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
}

void core_destroy_ui_context() {
    ImPlot3D::DestroyContext();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
}

}  // namespace caliper_host
