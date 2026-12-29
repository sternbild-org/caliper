// Check the vertex spans of a child without a background or border.
#include "runtime/interface_engine/ui_piece_body.h"

#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>

TEST_CASE("a piece body counts only the spans between a resume and a pause") {
    caliper_ui::test::ImGuiFrame frame;
    caliper_ui::UiPieceBody body;
    ImGui::BeginChild("body", {160, 120}, 0, ImGuiWindowFlags_NoBackground);
    auto* window = ImGui::GetCurrentWindow();
    body.start(*window);
    body.pause();
    CHECK(body.bytes() == 0);
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 end(origin.x + 12, origin.y + 12);
    window->DrawList->AddRectFilled(origin, end, IM_COL32_WHITE);
    body.resume();
    body.pause();
    CHECK(body.bytes() == 0);
    body.resume();
    window->DrawList->AddRectFilled(origin, end, IM_COL32_WHITE);
    body.pause();
    const auto bytes = body.bytes();
    CHECK(bytes > 0);
    body.resume();
    window->DrawList->AddRectFilled(origin, end, IM_COL32_WHITE);
    body.pause();
    CHECK(body.bytes() == 2 * bytes);
    ImGui::EndChild();
}
