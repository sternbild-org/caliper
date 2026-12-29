// The panel clips the draw list without a change to the canvas coordinates.
#include "runtime/interface_engine/ui_imgui_canvas.h"

#include <doctest/doctest.h>
#include <imgui.h>

TEST_CASE("a canvas keeps its full bounds and numbers images across open calls") {
    auto* previous = ImGui::GetCurrentContext();
    auto* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(640, 480);
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImVec2(360, 240));
    ImGui::Begin("canvas");
    caliper_ui::ImGuiCanvas canvas;
    CHECK(canvas.draw_list() == nullptr);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImRect panel(pos.x + 5, pos.y, pos.x + 40, pos.y + 30);
    const ImRect item = canvas.open("first", 80, 60, panel);
    CHECK(item.GetWidth() == 80);
    CHECK(canvas.bounds().GetHeight() == 60);
    CHECK(canvas.clip().Min.x == panel.Min.x);
    CHECK(canvas.clip().Max.y == panel.Max.y);
    CHECK(canvas.draw_list() == ImGui::GetWindowDrawList());
    CHECK(canvas.next_image() == 0);
    canvas.close();
    CHECK(canvas.draw_list() == nullptr);
    canvas.open("below panel", 80, 60, panel);
    CHECK(canvas.draw_list() == nullptr);
    CHECK(canvas.next_image() == 1);
    canvas.close();
    ImGui::End();
    ImGui::EndFrame();
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}
