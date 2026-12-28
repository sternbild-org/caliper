// The surface resolves overlapping hits, clipping and padding in draw order.

#include "runtime/interface_engine/ui_vector.h"
#include "runtime/interface_engine/ui_vector_path.h"
#include "support/interface_engine/vector_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <limits>
#include <utility>
#include <vector>

using vector_test::Bounds2D;
using vector_test::HeadlessVectorImGui;
using vector_test::emitted_vertex_bounds;

TEST_CASE("ui_vector: painter's-order overlapping hit-testing, clip exclusion, and idempotent unwind()") {
    HeadlessVectorImGui env(true);

    // 1. Overlapping rects: "top" drawn after "bottom" wins at overlap point (60, 60).
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(60.0f, 60.0f);
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);

        caliper_ui::FillOptions bottom_opts;
        bottom_opts.id = "bottom";
        CHECK(surface.rect_filled(10.0f, 10.0f, 80.0f, 80.0f, IM_COL32(255, 0, 0, 255), bottom_opts));
        CHECK(surface.live_hit_id() == "bottom");

        caliper_ui::FillOptions top_opts;
        top_opts.id = "top";
        CHECK(surface.rect_filled(40.0f, 40.0f, 80.0f, 80.0f, IM_COL32(0, 255, 0, 255), top_opts));
        CHECK(surface.live_hit_id() == "top");
        CHECK(surface.finish() == "top");
    }

    // 2. Pointer outside clip_rect does NOT hit a shape drawn at the pointer's coordinates.
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(150.0f, 150.0f);  // Outside [0, 100]^2 clip rect!
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(100, 100), ImVec2(0, 0), ptr);
        CHECK_FALSE(surface.pointer_inside_clip());

        caliper_ui::FillOptions opts;
        opts.id = "clipped_out";
        CHECK_FALSE(surface.rect_filled(120.0f, 120.0f, 60.0f, 60.0f, IM_COL32(255, 255, 0, 255), opts));
        CHECK(surface.finish().empty());
    }

    // 3. unwind() safely restores ImDrawList clip stack, clears nested transforms/paths, and is idempotent.
    {
        ImDrawList* dl = env.begin_window();
        const int clip_depth_before = dl->_ClipRectStack.Size;

        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(10, 10), ImVec2(300, 200), ImVec2(10, 10), ptr);
        CHECK(dl->_ClipRectStack.Size == clip_depth_before + 1);
        REQUIRE(surface.push_transform());
        surface.translate(25.0f, 25.0f);
        REQUIRE(surface.push_transform());
        surface.begin_path();
        surface.move_to(0.0f, 0.0f);
        surface.line_to(10.0f, 10.0f);

        // Simulate mid-frame fault recovery via unwind() called twice.
        surface.unwind();
        CHECK_FALSE(surface.active());
        CHECK(dl->_ClipRectStack.Size == clip_depth_before);
        CHECK(surface.transform_depth() == 0);
        CHECK(surface.path_subpath_count() == 0);

        surface.unwind();
        CHECK(dl->_ClipRectStack.Size == clip_depth_before);
        env.end_window();
    }

    // 4. Convenience shapes (rounded_rect, circle, ellipse), hit_padding, screen_space_width, and path limits.
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(102.5f, 50.0f);  // 2.5 px right of [0, 100] rect.
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        caliper_ui::FillOptions fopts;
        fopts.id = "rrect";
        fopts.hit_padding = 0.0f;
        CHECK_FALSE(surface.rounded_rect_filled(0.0f, 0.0f, 100.0f, 100.0f, 12.0f, IM_COL32(255, 255, 255, 255), fopts));
        fopts.hit_padding = 4.0f;
        CHECK(surface.rounded_rect_filled(0.0f, 0.0f, 100.0f, 100.0f, 12.0f, IM_COL32(255, 255, 255, 255), fopts));

        // Verify screen_space_width vs scaled stroke width under scale(4, 4).
        surface.push_transform();
        surface.scale(4.0f, 4.0f);
        const int v_scaled = dl->VtxBuffer.Size;
        caliper_ui::StrokeOptions sopts;
        sopts.anti_aliased = false;
        sopts.screen_space_width = false;
        surface.line(10.0f, 20.0f, 30.0f, 20.0f, IM_COL32(255, 255, 255, 255), 2.0f, sopts);
        const Bounds2D b_scaled = emitted_vertex_bounds(dl, v_scaled);
        CHECK_NEAR(b_scaled.max_y - b_scaled.min_y, 8.0f, 0.1f);

        const int v_screen = dl->VtxBuffer.Size;
        sopts.screen_space_width = true;
        surface.line(10.0f, 40.0f, 30.0f, 40.0f, IM_COL32(255, 255, 255, 255), 2.0f, sopts);
        const Bounds2D b_screen = emitted_vertex_bounds(dl, v_screen);
        CHECK_NEAR(b_screen.max_y - b_screen.min_y, 2.0f, 0.1f);
        surface.pop_transform();

        // Exercise circle, ellipse, and rounded_rect_stroked.
        surface.circle_filled(200.0f, 200.0f, 25.0f, IM_COL32(200, 120, 255, 255));
        surface.circle_stroked(200.0f, 200.0f, 25.0f, IM_COL32(255, 255, 255, 255), 2.0f);
        surface.ellipse_filled(300.0f, 200.0f, 30.0f, 15.0f, IM_COL32(120, 255, 200, 255));
        surface.ellipse_stroked(300.0f, 200.0f, 30.0f, 15.0f, IM_COL32(255, 255, 255, 255), 2.0f);
        surface.rounded_rect_stroked(10.0f, 10.0f, 60.0f, 40.0f, 8.0f, IM_COL32(255, 255, 255, 255), 2.0f);

        surface.finish();
        env.end_window();
    }
}

TEST_CASE("ui_vector: hit_enabled=false and inverted clip bounds suppress each hit") {
    // 1. hit_enabled = false suppresses all fill, stroke, and text hits.
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(50.0f, 50.0f);
        ptr.hit_enabled = false;
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);
        CHECK_FALSE(surface.pointer_inside_clip());

        caliper_ui::FillOptions fopts;
        fopts.id = "rect";
        CHECK_FALSE(surface.rect_filled(20.0f, 20.0f, 60.0f, 60.0f, IM_COL32(255, 255, 255, 255), fopts));
        caliper_ui::StrokeOptions sopts;
        sopts.id = "line";
        CHECK_FALSE(surface.line(20.0f, 50.0f, 80.0f, 50.0f, IM_COL32(255, 255, 255, 255), 10.0f, sopts));
        caliper_ui::TextOptions topts;
        topts.id = "txt";
        CHECK_FALSE(surface.draw_text(40.0f, 45.0f, "HIT", IM_COL32(255, 255, 255, 255), topts));
        CHECK(surface.finish().empty());
    }

    // 2. Inverted and zero-area clip bounds disable hits and unwind cleanly on a live ImDrawList.
    {
        HeadlessVectorImGui env(true);
        const std::pair<ImVec2, ImVec2> bad_clips[] = {
            {ImVec2(100.0f, 0.0f), ImVec2(0.0f, 100.0f)},
            {ImVec2(0.0f, 100.0f), ImVec2(100.0f, 0.0f)},
            {ImVec2(50.0f, 50.0f), ImVec2(50.0f, 50.0f)},
        };
        for (const auto& [cmin, cmax] : bad_clips) {
            ImDrawList* dl = env.begin_window();
            const int clip_depth = dl->_ClipRectStack.Size;
            caliper_ui::VectorSurface surface;
            caliper_ui::VectorPointerScreen ptr;
            ptr.screen_pos = ImVec2(50.0f, 50.0f);
            surface.begin(dl, cmin, cmax, ImVec2(0, 0), ptr);
            CHECK_FALSE(surface.pointer_inside_clip());

            caliper_ui::FillOptions fopts;
            fopts.id = "rect";
            CHECK_FALSE(surface.rect_filled(0.0f, 0.0f, 100.0f, 100.0f, IM_COL32(255, 255, 255, 255), fopts));
            CHECK(surface.finish().empty());
            CHECK(dl->_ClipRectStack.Size == clip_depth);
            env.end_window();
        }
    }
}

TEST_CASE("ui_vector: a padding that is negative or not finite counts as zero, and each cap and a bevel join keep their padded edge") {
    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    const float inf_f = std::numeric_limits<float>::infinity();

    // 1. Non-finite and negative hit_padding sanitize to 0.0f (including miter_limit=1.0f with +Inf).
    for (float bad_pad : {nan_f, inf_f, -inf_f, -5.0f}) {
        // Outside shape by 3 px: misses when bad_pad sanitizes to 0.
        {
            caliper_ui::VectorSurface surface;
            caliper_ui::VectorPointerScreen ptr;
            ptr.screen_pos = ImVec2(83.0f, 50.0f);
            surface.begin(nullptr, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);

            caliper_ui::FillOptions fopts;
            fopts.id = "box";
            fopts.hit_padding = bad_pad;
            CHECK_FALSE(surface.rect_filled(20.0f, 20.0f, 60.0f, 60.0f, IM_COL32(255, 255, 255, 255), fopts));

            caliper_ui::StrokeOptions sopts;
            sopts.id = "seg";
            sopts.join = caliper_ui::LineJoin::Miter;
            sopts.cap = caliper_ui::LineCap::Butt;
            sopts.miter_limit = 1.0f;
            sopts.hit_padding = bad_pad;
            CHECK_FALSE(surface.line(20.0f, 50.0f, 80.0f, 50.0f, IM_COL32(255, 255, 255, 255), 10.0f, sopts));
            CHECK(surface.finish().empty());
        }
        // Inside shape: still hits cleanly even with bad_pad.
        {
            caliper_ui::VectorSurface surface;
            caliper_ui::VectorPointerScreen ptr;
            ptr.screen_pos = ImVec2(50.0f, 50.0f);
            surface.begin(nullptr, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);

            caliper_ui::FillOptions fopts;
            fopts.id = "box";
            fopts.hit_padding = bad_pad;
            CHECK(surface.rect_filled(20.0f, 20.0f, 60.0f, 60.0f, IM_COL32(255, 255, 255, 255), fopts));

            caliper_ui::StrokeOptions sopts;
            sopts.id = "seg";
            sopts.join = caliper_ui::LineJoin::Miter;
            sopts.miter_limit = 1.0f;
            sopts.hit_padding = bad_pad;
            CHECK(surface.line(20.0f, 50.0f, 80.0f, 50.0f, IM_COL32(255, 255, 255, 255), 10.0f, sopts));
            CHECK(surface.finish() == "seg");
        }
    }

    // 2. Padded Butt, Square, and Round stroke caps + padded Bevel join (open and closed).
    auto probe_cap = [](caliper_ui::LineCap cap, float pad, ImVec2 pos) -> bool {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = pos;
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);
        caliper_ui::StrokeOptions sopts;
        sopts.cap = cap;
        sopts.hit_padding = pad;
        sopts.id = "cap";
        const bool hit = surface.line(20.0f, 50.0f, 80.0f, 50.0f, IM_COL32(255, 255, 255, 255), 10.0f, sopts);
        surface.finish();
        return hit;
    };

    // Butt cap with pad=4 around [20,80] x [45,55]: (83,50) hits, (85,50) misses, far corner (83,58) misses.
    CHECK(probe_cap(caliper_ui::LineCap::Butt, 4.0f, ImVec2(83.0f, 50.0f)));
    CHECK_FALSE(probe_cap(caliper_ui::LineCap::Butt, 4.0f, ImVec2(85.0f, 50.0f)));
    CHECK_FALSE(probe_cap(caliper_ui::LineCap::Butt, 4.0f, ImVec2(83.0f, 58.0f)));

    // Square cap with pad=4 (r=9): extends to x=89, y in [41,59]: corner (88,58) hits, (90,50) misses.
    CHECK(probe_cap(caliper_ui::LineCap::Square, 4.0f, ImVec2(88.0f, 58.0f)));
    CHECK_FALSE(probe_cap(caliper_ui::LineCap::Square, 4.0f, ImVec2(90.0f, 50.0f)));

    // Round cap with pad=4 (r=9): (88,50) (dist=8<=9) hits, corner (87,57) (dist=9.9>9) misses.
    CHECK(probe_cap(caliper_ui::LineCap::Round, 4.0f, ImVec2(88.0f, 50.0f)));
    CHECK_FALSE(probe_cap(caliper_ui::LineCap::Round, 4.0f, ImVec2(87.0f, 57.0f)));

    // Padded Bevel join on 90-deg corner (20,50)->(100,50)->(100,130), width=10 (bevel (100,45)-(105,50)).
    const std::vector<ImVec2> corner90 = {
        ImVec2(20.0f, 50.0f),
        ImVec2(100.0f, 50.0f),
        ImVec2(100.0f, 130.0f),
    };
    const std::vector<ImVec2> closed_box = {
        ImVec2(20.0f, 50.0f),
        ImVec2(100.0f, 50.0f),
        ImVec2(100.0f, 130.0f),
        ImVec2(20.0f, 130.0f),
    };
    auto probe_bevel = [](const std::vector<ImVec2>& pts, bool closed, float pad, ImVec2 pos) -> bool {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = pos;
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);
        caliper_ui::StrokeOptions sopts;
        sopts.join = caliper_ui::LineJoin::Bevel;
        sopts.cap = caliper_ui::LineCap::Butt;
        sopts.hit_padding = pad;
        sopts.id = "bevel";
        const bool hit = surface.polyline_stroked(pts, closed, IM_COL32(255, 255, 255, 255), 10.0f, sopts);
        surface.finish();
        return hit;
    };
    // (103.5, 46.5) is 1.414 px outside bevel diagonal: misses at pad=0, hits at pad=3.
    CHECK_FALSE(probe_bevel(corner90, false, 0.0f, ImVec2(103.5f, 46.5f)));
    CHECK(probe_bevel(corner90, false, 3.0f, ImVec2(103.5f, 46.5f)));
    // Miter tip (105, 45) is 3.535 px outside bevel diagonal: still misses at pad=3.
    CHECK_FALSE(probe_bevel(corner90, false, 3.0f, ImVec2(105.0f, 45.0f)));
    // Same behavior for closed Bevel contour.
    CHECK_FALSE(probe_bevel(closed_box, true, 0.0f, ImVec2(103.5f, 46.5f)));
    CHECK(probe_bevel(closed_box, true, 3.0f, ImVec2(103.5f, 46.5f)));
    CHECK_FALSE(probe_bevel(closed_box, true, 3.0f, ImVec2(105.0f, 45.0f)));
}
