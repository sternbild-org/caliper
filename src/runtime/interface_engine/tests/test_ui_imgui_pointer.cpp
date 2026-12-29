// Check the pointer path at release and after a return to the press position.
#include "runtime/interface_engine/ui_imgui_pointer.h"

#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>
#include <imgui.h>

TEST_CASE("a return to the press position preserves a drag at the threshold") {
    caliper_ui::test::ImGuiFrame frame;
    auto& io = ImGui::GetIO();
    constexpr int button = ImGuiMouseButton_Left;
    io.MouseDragThreshold = 5.0f;
    io.MouseClickedPos[button] = ImVec2(12, 16);
    io.MouseDragMaxDistanceSqr[button] = 0;
    io.MousePos = ImVec2(15, 19);
    CHECK_FALSE(caliper_ui::imgui_mouse_dragged_before_release(io, button));
    io.MousePos = ImVec2(15, 20);
    CHECK(caliper_ui::imgui_mouse_dragged_before_release(io, button));
    io.MouseDragMaxDistanceSqr[button] = 25;
    io.MousePos = io.MouseClickedPos[button];
    CHECK(caliper_ui::imgui_mouse_dragged_before_release(io, button));
}
