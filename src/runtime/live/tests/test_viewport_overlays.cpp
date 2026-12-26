// The draw data must outlive the borrowed note of a scene.
#include "runtime/live/viewport_overlays.h"

#include "compute/gfx/recording_backend.h"
#include "runtime/live/live_scene.h"

#include <doctest/doctest.h>
#include <imgui.h>

TEST_CASE("the frame retains a viewport note after the scene closes") {
    auto* previous = ImGui::GetCurrentContext();
    auto* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(640, 480);
    ImGui::NewFrame();
    {
        caliper_gfx::RecordingBackend backend;
        caliper_live_views::SceneView view(backend, nullptr);
        view.note("missing position column");
        draw_viewport_overlays(ImGui::GetForegroundDrawList(), view, {}, io.DisplaySize, {}, {});
    }
    ImGui::Render();
    CHECK(ImGui::GetDrawData()->TotalIdxCount > 0);
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}
