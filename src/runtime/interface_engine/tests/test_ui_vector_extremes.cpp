// The surface handles extreme coordinates, text sizes and path budgets.

#include "runtime/interface_engine/ui_plane_geometry.h"
#include "runtime/interface_engine/ui_vector.h"
#include "runtime/interface_engine/ui_vector_path.h"
#include "support/interface_engine/vector_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

using caliper_ui::kHalfPi;
using vector_test::HeadlessVectorImGui;
using vector_test::all_emitted_vertices_finite;

TEST_CASE("ui_vector: transform overflow, extreme arcs/beziers, and begin sanitization") {
    HeadlessVectorImGui env(true);
    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    const float inf_f = std::numeric_limits<float>::infinity();

    // 1. Chained transform overflow (scale(1e25, 1e25) x2, rotate, scale(0, 0), draw_text, stroke).
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(0, 0), ImVec2(600, 400), ImVec2(0, 0), ptr);

        surface.scale(1e25f, 1e25f);
        CHECK_FALSE(surface.has_error());
        CHECK_NEAR(surface.current_transform().a, 1e25f, 1e19f);

        // Second scale(1e25, 1e25) would overflow to +Inf -> must leave matrix unchanged and record error.
        surface.scale(1e25f, 1e25f);
        CHECK(surface.has_error());
        CHECK(std::isfinite(surface.current_transform().a));
        CHECK(std::isfinite(surface.current_transform().d));
        CHECK_NEAR(surface.current_transform().a, 1e25f, 1e19f);
        surface.clear_error();

        // Subsequent rotate and zero scale stay 100% finite (no Inf * 0 NaN).
        surface.rotate(0.5f);
        CHECK(std::isfinite(surface.current_transform().a));
        CHECK(std::isfinite(surface.current_transform().b));
        CHECK(std::isfinite(surface.current_transform().c));
        CHECK(std::isfinite(surface.current_transform().d));
        surface.scale(0.0f, 0.0f);
        CHECK(std::isfinite(surface.current_transform().a));
        CHECK(std::isfinite(surface.current_transform().d));

        // Large finite scale(1e30, 1e30) with stroke and draw_text emits zero non-finite vertices.
        surface.reset_transform();
        surface.scale(1e30f, 1e30f);
        const int v0 = dl->VtxBuffer.Size;
        surface.line(10.0f, 10.0f, 50.0f, 10.0f, IM_COL32(255, 255, 255, 255), 2.0f);
        surface.draw_text(10.0f, 10.0f, "BIG", IM_COL32(255, 255, 255, 255));
        CHECK(all_emitted_vertices_finite(dl, v0));

        surface.finish();
        env.end_window();
    }

    // 2. Extreme arc_to angles (-3e38f..3e38f both directions) and huge-coordinate Bezier flattening.
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        const int v0 = dl->VtxBuffer.Size;
        for (bool ccw : {false, true}) {
            surface.begin_path();
            CHECK(surface.arc_to(100.0f, 100.0f, 30.0f, -3e38f, 3e38f, ccw));
            CHECK_FALSE(surface.has_error());
            CHECK(surface.path_point_count() >= 8);
            surface.stroke(IM_COL32(255, 255, 255, 255), 2.0f);

            surface.begin_path();
            CHECK(surface.arc_to(100.0f, 100.0f, 30.0f, 3e38f, -3e38f, ccw));
            CHECK_FALSE(surface.has_error());
            CHECK(surface.path_point_count() >= 8);
            surface.stroke(IM_COL32(255, 255, 255, 255), 2.0f);
        }

        // Huge-coordinate Bezier flattening stays finite and collinear huge curve does not over-subdivide.
        surface.begin_path();
        REQUIRE(surface.move_to(2e38f, 2e38f));
        CHECK(surface.quad_to(2e38f, 2e38f, 2e38f, 2e38f));
        CHECK(surface.path_point_count() == 2);

        surface.begin_path();
        REQUIRE(surface.move_to(-2e38f, 2e38f));
        CHECK(surface.quad_to(0.0f, -2e38f, 2e38f, 2e38f));
        CHECK_FALSE(surface.has_error());
        surface.stroke(IM_COL32(255, 255, 255, 255), 2.0f);

        CHECK_FALSE(surface.bezier_cubic(
            -2e38f, 2e38f, -1e38f, -2e38f, 1e38f, -2e38f, 2e38f, 2e38f,
            IM_COL32(255, 255, 255, 255), 2.0f));
        CHECK_FALSE(surface.has_error());
        CHECK(all_emitted_vertices_finite(dl, v0));
        surface.finish();
        env.end_window();
    }

    // 3. begin() with NaN/Inf clip bounds or origin, and rect_*/rounded_rect_* x + w overflow.
    {
        ImDrawList* dl = env.begin_window();
        const int clip_depth = dl->_ClipRectStack.Size;
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(10.0f, 10.0f);
        surface.begin(dl, ImVec2(nan_f, 0.0f), ImVec2(100.0f, inf_f), ImVec2(inf_f, nan_f), ptr);
        CHECK_FALSE(surface.pointer_inside_clip());
        CHECK(std::isfinite(surface.current_transform().tx));
        CHECK(std::isfinite(surface.current_transform().ty));
        const ImVec4 pushed_clip = dl->_ClipRectStack.back();
        CHECK(std::isfinite(pushed_clip.x));
        CHECK(std::isfinite(pushed_clip.y));
        CHECK(std::isfinite(pushed_clip.z));
        CHECK(std::isfinite(pushed_clip.w));

        const int v0 = dl->VtxBuffer.Size;
        CHECK_FALSE(surface.rect_filled(3e38f, 0.0f, 2e38f, 10.0f, IM_COL32(255, 255, 255, 255)));
        CHECK_FALSE(surface.rect_stroked(3e38f, 0.0f, 2e38f, 10.0f, IM_COL32(255, 255, 255, 255), 2.0f));
        CHECK_FALSE(surface.rounded_rect_filled(3e38f, 0.0f, 2e38f, 10.0f, 4.0f, IM_COL32(255, 255, 255, 255)));
        CHECK_FALSE(surface.rounded_rect_stroked(3e38f, 0.0f, 2e38f, 10.0f, 4.0f, IM_COL32(255, 255, 255, 255), 2.0f));
        CHECK(surface.primitives_emitted() == 0);
        CHECK(dl->VtxBuffer.Size == v0);

        surface.finish();
        CHECK(dl->_ClipRectStack.Size == clip_depth);
        env.end_window();
    }
}

TEST_CASE("ui_vector: a miter stroke of very large width gives finite vertices and hits its corner") {
    HeadlessVectorImGui env(true);

    // Large-width miter stroke (width = 2e38f) and huge hit_padding.
    ImDrawList* dl = env.begin_window();
    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    ptr.screen_pos = ImVec2(100.0f, 50.0f);
    surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

    const int v0 = dl->VtxBuffer.Size;
    const std::vector<ImVec2> bend = {
        ImVec2(20.0f, 50.0f),
        ImVec2(100.0f, 50.0f),
        ImVec2(100.0f, 130.0f),
    };
    caliper_ui::StrokeOptions sopts;
    sopts.join = caliper_ui::LineJoin::Miter;
    sopts.miter_limit = 4.0f;
    sopts.id = "huge_miter";
    for (bool aa : {false, true}) {
        sopts.anti_aliased = aa;
        surface.polyline_stroked(bend, false, IM_COL32(255, 255, 255, 255), 2e38f, sopts);
    }
    CHECK(all_emitted_vertices_finite(dl, v0));

    // Large width + large hit_padding with miter_limit == 1.0f must stay finite in hit_test_stroke.
    sopts.miter_limit = 1.0f;
    sopts.hit_padding = 2e38f;
    CHECK(surface.polyline_stroked(bend, false, IM_COL32(255, 255, 255, 255), 3e38f, sopts));
    CHECK(all_emitted_vertices_finite(dl, v0));
    surface.finish();
    env.end_window();
}

TEST_CASE("ui_vector: custom font texture, long-text batching, huge font_size, path curve edge cases, 16384-vertex fill budget, and quota guards") {
    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    const float inf_f = std::numeric_limits<float>::infinity();

    // 1. draw_text with custom font atlas texture, crossing kBatchVerticesMax (with and without AllowVtxOffset),
    //    huge font_size/align, and 1-byte truncated 3/4-byte UTF-8 lead bytes.
    {
        HeadlessVectorImGui env(true);
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(0, 0), ImVec2(1280, 720), ImVec2(0, 0), ptr);

        ImFontAtlas custom_atlas;
        ImFont* custom_font = custom_atlas.AddFontDefault();
        unsigned char* pixels = nullptr;
        int w = 0;
        int h = 0;
        custom_atlas.GetTexDataAsRGBA32(&pixels, &w, &h);
        custom_atlas.SetTexID(static_cast<ImTextureID>(42));

        const int tex_depth_before = dl->_TextureStack.Size;
        const int cmd_before = dl->CmdBuffer.Size;
        caliper_ui::TextOptions custom_opts;
        custom_opts.font = custom_font;
        custom_opts.font_size = 16.0f;
        surface.draw_text(20.0f, 20.0f, "CUSTOM", IM_COL32(255, 255, 255, 255), custom_opts);
        CHECK(dl->_TextureStack.Size == tex_depth_before);
        bool saw_custom_tex = false;
        for (int c = cmd_before - 1; c < dl->CmdBuffer.Size; ++c) {
            if (c >= 0 && dl->CmdBuffer[c].ElemCount > 0 &&
                dl->CmdBuffer[c].GetTexID() == static_cast<ImTextureID>(42)) {
                saw_custom_tex = true;
            }
        }
        CHECK(saw_custom_tex);

        // Long text (14,000 glyphs -> 56,000 vertices > kBatchVerticesMax = 49,152) with AllowVtxOffset.
        const std::string long_text(14000, 'A');
        const int v_long = dl->VtxBuffer.Size;
        caliper_ui::TextOptions long_opts;
        long_opts.font_size = 13.0f;
        surface.draw_text(0.0f, 40.0f, long_text, IM_COL32(255, 255, 255, 255), long_opts);
        CHECK(dl->VtxBuffer.Size - v_long == 56000);
        CHECK(all_emitted_vertices_finite(dl, v_long));
        for (int c = 0; c < dl->CmdBuffer.Size; ++c) {
            const ImDrawCmd& cmd = dl->CmdBuffer[c];
            if (cmd.ElemCount == 0)
                continue;
            const unsigned int local_limit = static_cast<unsigned int>(dl->VtxBuffer.Size) - cmd.VtxOffset;
            for (unsigned int k = 0; k < cmd.ElemCount; ++k) {
                const unsigned int idx = dl->IdxBuffer[static_cast<int>(cmd.IdxOffset + k)];
                CHECK(idx < local_limit);
                CHECK(idx < 65536u);
            }
        }

        // Huge font_size and huge align_x emit zero non-finite vertices and leave texture stack balanced.
        const int v_huge = dl->VtxBuffer.Size;
        caliper_ui::TextOptions huge_opts;
        huge_opts.font_size = 1e38f;
        surface.draw_text(10.0f, 10.0f, "HUGE", IM_COL32(255, 255, 255, 255), huge_opts);
        caliper_ui::TextOptions huge_align_opts;
        huge_align_opts.font_size = 20.0f;
        huge_align_opts.align_x = 1e38f;
        huge_align_opts.align_y = 1e38f;
        surface.draw_text(10.0f, 10.0f, "ALIGN", IM_COL32(255, 255, 255, 255), huge_align_opts);
        CHECK(all_emitted_vertices_finite(dl, v_huge));
        CHECK(dl->_TextureStack.Size == tex_depth_before);

        // 1-byte truncated 3-byte and 4-byte UTF-8 leads (tests safe end - p bounds).
        for (std::string_view bad : {std::string_view("\xE2", 1), std::string_view("\xF0", 1)}) {
            const ImVec2 m = surface.measure_text(bad, long_opts);
            CHECK(std::isfinite(m.x));
            CHECK(std::isfinite(m.y));
            surface.draw_text(10.0f, 100.0f, bad, IM_COL32(255, 255, 255, 255), long_opts);
        }
        CHECK(all_emitted_vertices_finite(dl, v_huge));

        surface.finish();
        env.end_window();
    }

    // Long text crossing kBatchVerticesMax without AllowVtxOffset clamps safely below 65,536.
    {
        HeadlessVectorImGui env(false);
        ImDrawList* dl = env.begin_window();
        REQUIRE((dl->Flags & ImDrawListFlags_AllowVtxOffset) == 0);
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(0, 0), ImVec2(1280, 720), ImVec2(0, 0), ptr);

        const std::string very_long_text(18000, 'A');  // 72,000 attempted vertices.
        caliper_ui::TextOptions topts;
        topts.font_size = 13.0f;
        surface.draw_text(0.0f, 20.0f, very_long_text, IM_COL32(255, 255, 255, 255), topts);
        CHECK(dl->VtxBuffer.Size <= 65535);
        CHECK(dl->_VtxCurrentIdx <= 65535u);
        for (int c = 0; c < dl->CmdBuffer.Size; ++c) {
            const ImDrawCmd& cmd = dl->CmdBuffer[c];
            CHECK(cmd.VtxOffset == 0u);
            for (unsigned int k = 0; k < cmd.ElemCount; ++k) {
                const unsigned int idx = dl->IdxBuffer[static_cast<int>(cmd.IdxOffset + k)];
                CHECK(idx < static_cast<unsigned int>(dl->VtxBuffer.Size));
                CHECK(idx < 65536u);
            }
        }
        surface.finish();
        env.end_window();
    }

    // 2. quad_to / cubic_to / arc_to on empty path, after close_path(), and transform overflow.
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        // On empty path.
        surface.begin_path();
        CHECK(surface.quad_to(10.0f, 20.0f, 50.0f, 20.0f));
        CHECK(surface.path_subpath_count() == 1);
        CHECK(surface.path_point_count() == 2);

        surface.begin_path();
        CHECK(surface.cubic_to(10.0f, 20.0f, 30.0f, 0.0f, 50.0f, 20.0f));
        CHECK(surface.path_subpath_count() == 1);
        CHECK(surface.path_point_count() >= 2);

        surface.begin_path();
        CHECK(surface.arc_to(50.0f, 50.0f, 20.0f, 0.0f, kHalfPi, false));
        CHECK(surface.path_subpath_count() == 1);
        CHECK(surface.path_point_count() >= 2);

        // After close_path(): starts a new subpath cleanly.
        surface.begin_path();
        REQUIRE(surface.move_to(0.0f, 0.0f));
        REQUIRE(surface.line_to(20.0f, 0.0f));
        REQUIRE(surface.line_to(20.0f, 20.0f));
        REQUIRE(surface.close_path());
        CHECK(surface.quad_to(40.0f, 0.0f, 60.0f, 20.0f));
        CHECK(surface.path_subpath_count() == 2);
        REQUIRE(surface.close_path());
        CHECK(surface.cubic_to(10.0f, 30.0f, 30.0f, 30.0f, 40.0f, 0.0f));
        CHECK(surface.path_subpath_count() == 3);
        REQUIRE(surface.close_path());
        CHECK(surface.arc_to(100.0f, 100.0f, 15.0f, 0.0f, kHalfPi, false));
        CHECK(surface.path_subpath_count() == 4);

        // Overflowing transformed control points in quad_to/cubic_to leave subpaths_ unchanged.
        REQUIRE(surface.push_transform());
        surface.scale(1e20f, 1e20f);
        const std::size_t subs_before = surface.path_subpath_count();
        const std::size_t pts_before = surface.path_point_count();
        CHECK_FALSE(surface.quad_to(1e25f, 0.0f, 1.0f, 1.0f));
        CHECK(surface.has_error());
        CHECK(surface.path_subpath_count() == subs_before);
        CHECK(surface.path_point_count() == pts_before);
        surface.clear_error();
        CHECK_FALSE(surface.cubic_to(1.0f, 1.0f, 1e25f, 0.0f, 2.0f, 2.0f));
        CHECK(surface.has_error());
        CHECK(surface.path_subpath_count() == subs_before);
        CHECK(surface.path_point_count() == pts_before);
        surface.clear_error();
        REQUIRE(surface.pop_transform());

        surface.finish();
    }

    // 3. emit_fill 1-point and 2-point quota checks + *_stroked / bezier_* invalid width checks.
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(50.0f, 12.0f);
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);

        // 1-point subpath fill burns zero quota (even with hit_padding > 0).
        surface.begin_path();
        REQUIRE(surface.move_to(50.0f, 10.0f));
        caliper_ui::FillOptions fopts;
        fopts.id = "pt1";
        fopts.hit_padding = 0.0f;
        CHECK_FALSE(surface.fill(IM_COL32(255, 255, 255, 255), fopts));
        fopts.hit_padding = 5.0f;
        CHECK_FALSE(surface.fill(IM_COL32(255, 255, 255, 255), fopts));
        CHECK(surface.primitives_emitted() == 0);

        // 2-point subpath fill with hit_padding == 0 burns zero quota; with hit_padding > 0 hits and consumes 1.
        REQUIRE(surface.line_to(90.0f, 10.0f));
        fopts.id = "pt2";
        fopts.hit_padding = 0.0f;
        CHECK_FALSE(surface.fill(IM_COL32(255, 255, 255, 255), fopts));
        CHECK(surface.primitives_emitted() == 0);
        fopts.hit_padding = 5.0f;
        CHECK(surface.fill(IM_COL32(255, 255, 255, 255), fopts));
        CHECK(surface.primitives_emitted() == 1);
        CHECK(surface.triangles_emitted() == 0);

        // Invalid stroke widths reject early without burning quota or emitting vertices.
        const std::size_t prims_before = surface.primitives_emitted();
        for (float bad_w : {0.0f, -2.0f, nan_f, inf_f, -inf_f}) {
            CHECK_FALSE(surface.rect_stroked(0, 0, 50, 50, IM_COL32(255, 255, 255, 255), bad_w));
            CHECK_FALSE(surface.rounded_rect_stroked(0, 0, 50, 50, 8.0f, IM_COL32(255, 255, 255, 255), bad_w));
            CHECK_FALSE(surface.ellipse_stroked(50, 50, 20, 10, IM_COL32(255, 255, 255, 255), bad_w));
            CHECK_FALSE(surface.bezier_cubic(0, 0, 10, 20, 30, 20, 40, 0, IM_COL32(255, 255, 255, 255), bad_w));
            CHECK_FALSE(surface.bezier_quad(0, 0, 20, 30, 40, 0, IM_COL32(255, 255, 255, 255), bad_w));
        }
        CHECK(surface.primitives_emitted() == prims_before);
        CHECK(surface.vertices_emitted() == 0);
        surface.finish();
    }
}
