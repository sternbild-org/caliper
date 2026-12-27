// A shift drag traces a lasso. Alt changes the same drag to a rectangle.
#include "runtime/live/live_panel_gesture.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <vector>

namespace caliper_live_views {

TEST_CASE("a panel keeps distinct lasso points or the two corners of a rectangle") {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {200, 200};
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.ConfigInputTrickleEventQueue = false;
    PanelGesture gesture;
    auto frame = [&](float x, float y, bool down) {
        io.AddMousePosEvent(x, y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Panel", nullptr, ImGuiWindowFlags_NoDecoration);
        ImGui::InvisibleButton("plot", {150, 150});
        const bool released = gesture.track(io.MousePos, true, true);
        ImGui::End();
        ImGui::EndFrame();
        return released;
    };

    frame(20, 20, false);   // The first frame puts the plot under the pointer.
    io.AddKeyEvent(ImGuiMod_Shift, true);
    frame(20, 20, true);
    frame(40, 30, true);
    frame(40, 30, true);
    frame(60, 50, true);
    CHECK(frame(60, 50, false));
    CHECK(gesture.polygon() == std::vector<float>{20, 20, 40, 30, 60, 50});
    gesture.clear_lasso();
    gesture.end_selection();

    io.AddKeyEvent(ImGuiMod_Alt, true);
    frame(20, 20, true);
    frame(40, 30, true);
    frame(60, 50, true);
    CHECK(frame(60, 50, false));
    CHECK(gesture.polygon() == std::vector<float>{20, 20, 60, 20, 60, 50, 20, 50});
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}

}  // namespace caliper_live_views
