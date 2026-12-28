// The surface preserves the caller state across unwind, refusal and flush.

#include "runtime/interface_engine/ui_vector.h"
#include "runtime/interface_engine/ui_vector_path.h"
#include "support/interface_engine/vector_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <limits>

using vector_test::HeadlessVectorImGui;

TEST_CASE("ui_vector: unwind after the caller popped the clip leaves the clip stack whole and clears the hit") {
    HeadlessVectorImGui env(true);
    ImDrawList* dl = env.begin_window();
    const int base_clip_depth = dl->_ClipRectStack.Size;
    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    ptr.screen_pos = ImVec2(30.0f, 30.0f);
    surface.begin(dl, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);
    caliper_ui::FillOptions fopts;
    fopts.id = "hit_before_unwind";
    CHECK(surface.rect_filled(0.0f, 0.0f, 100.0f, 100.0f, IM_COL32(255, 255, 255, 255), fopts));
    CHECK(surface.live_hit_id() == "hit_before_unwind");

    // UiCheckpoint pops the clip stack of a failed frame before the backend unwinds the surface.
    dl->PopClipRect();
    CHECK(dl->_ClipRectStack.Size == base_clip_depth);
    surface.unwind();
    CHECK_FALSE(surface.active());
    CHECK(surface.live_hit_id().empty());
    CHECK(dl->_ClipRectStack.Size == base_clip_depth);
    env.end_window();
}

TEST_CASE("ui_vector: a refused move_to is an error, drawing goes on after it, and finish clears the live hit") {
    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    ptr.screen_pos = ImVec2(50.0f, 50.0f);
    surface.begin(nullptr, ImVec2(0, 0), ImVec2(800, 600), ImVec2(10, 20), ptr);

    surface.begin_path();
    REQUIRE(surface.move_to(5.0f, 5.0f));
    REQUIRE(surface.line_to(10.0f, 10.0f));
    REQUIRE(surface.line_to(15.0f, 5.0f));
    CHECK_FALSE(surface.move_to(std::numeric_limits<float>::quiet_NaN(), 0.0f));
    CHECK(surface.has_error());

    caliper_ui::FillOptions rec_opts;
    rec_opts.id = "recovered";
    rec_opts.anti_aliased = false;
    CHECK(surface.rect_filled(0.0f, 0.0f, 100.0f, 100.0f, IM_COL32(80, 220, 120, 255), rec_opts));
    CHECK(surface.finish() == "recovered");
    CHECK(surface.live_hit_id().empty());
}

TEST_CASE("ui_vector: flush submits buffered triangles while preserving active surface, clip rect, and transforms") {
    HeadlessVectorImGui env;
    ImDrawList* dl = env.begin_window();
    REQUIRE(dl != nullptr);
    const int clip_base = dl->_ClipRectStack.Size;

    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    surface.begin(dl, ImVec2(0.0f, 0.0f), ImVec2(200.0f, 160.0f), ImVec2(10.0f, 20.0f), ptr);
    REQUIRE(surface.push_transform());
    surface.translate(5.0f, 7.0f);
    surface.scale(2.0f, 2.0f);

    const int vtx_before = dl->VtxBuffer.Size;
    (void)surface.rect_filled(0.0f, 0.0f, 20.0f, 10.0f, IM_COL32(40, 120, 200, 255));
    CHECK_FALSE(surface.has_error());

    surface.flush();
    CHECK(surface.active());
    CHECK(surface.transform_depth() == 1);
    CHECK(dl->_ClipRectStack.Size == clip_base + 1);
    CHECK(dl->VtxBuffer.Size > vtx_before);

    // Calling flush again with an empty batch is a no-op that preserves state.
    const int vtx_after_flush = dl->VtxBuffer.Size;
    surface.flush();
    CHECK(surface.active());
    CHECK(dl->VtxBuffer.Size == vtx_after_flush);

    // Subsequent draw after flush still uses preserved transform and submits cleanly on finish.
    const ImVec2 pt = surface.to_screen(3.0f, 4.0f);
    CHECK(pt.x == doctest::Approx(10.0f + 5.0f + 6.0f));
    CHECK(pt.y == doctest::Approx(20.0f + 7.0f + 8.0f));
    (void)surface.rect_filled(10.0f, 10.0f, 15.0f, 15.0f, IM_COL32(220, 90, 40, 255));
    CHECK_FALSE(surface.has_error());
    surface.finish();
    CHECK_FALSE(surface.active());
    CHECK(dl->_ClipRectStack.Size == clip_base);
    CHECK(dl->VtxBuffer.Size > vtx_after_flush);

    env.end_window();
}
