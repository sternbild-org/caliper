// Check viewport coordinates and the draw channel after a scene abort.
#include "runtime/interface_engine/ui_imgui_scene.h"

#include "runtime/interface_engine/ui_imgui.h"

#include <doctest/doctest.h>
#include <imgui.h>

TEST_CASE("the fallback camera uses local pixels and abort restores the viewport clip") {
    auto* previous = ImGui::GetCurrentContext();
    auto* ui = ImGui::CreateContext();
    ImGui::SetCurrentContext(ui);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(640, 480);
    ImGui::NewFrame();
    ImGui::Begin("Scene");
    auto* list = ImGui::GetWindowDrawList();
    const int depth = list->_ClipRectStack.Size;
    caliper_ui::ImGuiScene scene;
    caliper_ui::UiSceneOpts opts;
    opts.center_x = 10;
    opts.center_y = 20;
    opts.half_height = 5;
    opts.y_down = true;
    const bool open = scene.begin({30, 40, 230, 140}, {50, 20, 300, 120}, opts, {}, nullptr, "", "", {});
    CHECK(open);
    if (open) {
        CHECK(scene.clip().Min.x == 50);
        CHECK(scene.clip().Max.y == 120);
        CHECK(list->_ClipRectStack.Size == depth + 1);
        const auto [px, py] = scene.world_to_pixels(15, 22);
        CHECK(px == 150);
        CHECK(py == 70);
        const auto [x, y, z] = scene.pixels_to_world(px, py, 7);
        CHECK(x == 15);
        CHECK(y == 22);
        CHECK(z == 7);
        scene.abort(nullptr);
        CHECK_FALSE(scene.open());
        CHECK(list->_ClipRectStack.Size == depth);
    }
    ImGui::End();
    ImGui::EndFrame();
    ImGui::DestroyContext(ui);
    ImGui::SetCurrentContext(previous);
}
