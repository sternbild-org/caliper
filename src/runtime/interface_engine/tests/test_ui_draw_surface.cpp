// A widget can close a reserved canvas before the script reads the hit.
#include "runtime/interface_engine/ui_draw_surface.h"

#include "runtime/interface_engine/ui_imgui_canvas.h"
#include "runtime/interface_engine/ui_vector_path.h"

#include <doctest/doctest.h>
#include <imgui.h>

TEST_CASE("an interrupted canvas returns its last hit once") {
    using namespace caliper_ui;
    ImGuiCanvas canvas;
    UiDrawSurface surface;
    VectorPointerScreen pointer;
    pointer.screen_pos = ImVec2(3, 4);
    surface.prepare({}, true);
    surface.open(UiDrawSurface::Kind::Canvas, nullptr, {0, 0}, {10, 10}, {0, 0}, pointer);
    FillOptions fill;
    fill.id = "mark";
    REQUIRE(surface.rect_filled(0, 0, 8, 8, IM_COL32_WHITE, fill));
    surface.finish_open_canvas_for_imgui();
    CHECK_FALSE(surface.active());
    CHECK(surface.canvas_hit() == "mark");
    CHECK(surface.canvas_finish(canvas) == "mark");
    CHECK(surface.canvas_hit().empty());
}
