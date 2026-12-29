// The surface measures and draws text from bounded slices.

#include "runtime/interface_engine/ui_vector.h"
#include "support/interface_engine/vector_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <limits>
#include <string_view>
#include <vector>

using vector_test::Bounds2D;
using vector_test::HeadlessVectorImGui;
using vector_test::all_emitted_vertices_finite;
using vector_test::emitted_vertex_bounds;

TEST_CASE("ui_vector: text null context/font, empty quota, non-finite align, non-NUL slices, and UTF-8 / ImWchar") {
    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    const float inf_f = std::numeric_limits<float>::infinity();

    // 1. Null ImGui context and null ImFont* work safely with fallback metrics and hit-testing.
    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(20.0f, 25.0f);
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);

        caliper_ui::TextOptions topts;
        topts.font = nullptr;
        topts.font_size = 16.0f;
        const ImVec2 sz = surface.measure_text("Hello", topts);
        CHECK(std::isfinite(sz.x));
        CHECK(std::isfinite(sz.y));
        CHECK_NEAR(sz.x, 5.0f * 16.0f * 0.6f, 1e-3f);
        CHECK_NEAR(sz.y, 16.0f, 1e-3f);
        CHECK(surface.measure_text("", topts).x == 0.0f);
        CHECK(surface.measure_text("", topts).y == 0.0f);

        topts.id = "null_ctx_txt";
        CHECK_FALSE(surface.draw_text(10.0f, 20.0f, "", IM_COL32(255, 255, 255, 255), topts));
        CHECK_FALSE(surface.draw_text(nan_f, 20.0f, "Hello", IM_COL32(255, 255, 255, 255), topts));
        CHECK(surface.primitives_emitted() == 0);

        CHECK(surface.draw_text(10.0f, 20.0f, "Hello", IM_COL32(255, 255, 255, 255), topts));
        CHECK(surface.primitives_emitted() == 1);
        CHECK(surface.finish() == "null_ctx_txt");
    }

    // 2. Active ImGui context: empty string quota, non-finite align, non-NUL slices, and UTF-8 / 16-bit ImWchar.
    HeadlessVectorImGui env(true);
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(30.0f, 28.0f);
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 300), ImVec2(0, 0), ptr);

        caliper_ui::TextOptions empty_opts;
        empty_opts.font = nullptr;
        empty_opts.font_size = 18.0f;
        empty_opts.id = "empty_txt";
        CHECK_FALSE(surface.draw_text(20.0f, 20.0f, "", IM_COL32(255, 255, 255, 255), empty_opts));
        CHECK(surface.primitives_emitted() == 0);

        // Baseline align (0, 0) vs non-finite align_x / align_y (NaN, +Inf, -Inf) must match cleanly.
        caliper_ui::TextOptions base_opts;
        base_opts.font_size = 18.0f;
        base_opts.align_x = 0.0f;
        base_opts.align_y = 0.0f;
        base_opts.id = "aligned_txt";
        const int v_base = dl->VtxBuffer.Size;
        CHECK(surface.draw_text(20.0f, 20.0f, "ABC", IM_COL32(255, 255, 255, 255), base_opts));
        const Bounds2D b_base = emitted_vertex_bounds(dl, v_base);
        CHECK(b_base.count == 12);

        for (float bad : {nan_f, inf_f, -inf_f}) {
            caliper_ui::TextOptions bad_opts = base_opts;
            bad_opts.align_x = bad;
            bad_opts.align_y = bad;
            const int v_bad = dl->VtxBuffer.Size;
            CHECK(surface.draw_text(20.0f, 20.0f, "ABC", IM_COL32(255, 255, 255, 255), bad_opts));
            CHECK(all_emitted_vertices_finite(dl, v_bad));
            const Bounds2D b_bad = emitted_vertex_bounds(dl, v_bad);
            CHECK(b_bad.count == b_base.count);
            CHECK_NEAR(b_bad.min_x, b_base.min_x, 1e-3f);
            CHECK_NEAR(b_bad.min_y, b_base.min_y, 1e-3f);
            CHECK_NEAR(b_bad.max_x, b_base.max_x, 1e-3f);
            CHECK_NEAR(b_bad.max_y, b_base.max_y, 1e-3f);
        }

        // Non-NUL-terminated string_view slice must not read past slice length.
        const std::vector<char> raw_chars = {'A', 'B', 'C', 'Z', 'Z', 'Z'};
        const std::string_view slice(raw_chars.data(), 3);
        const std::vector<char> exact_chars = {'A', 'B', 'C'};
        const std::string_view exact_sv(exact_chars.data(), exact_chars.size());
        const ImVec2 sz_abc = surface.measure_text("ABC", base_opts);
        const ImVec2 sz_slice = surface.measure_text(slice, base_opts);
        const ImVec2 sz_exact = surface.measure_text(exact_sv, base_opts);
        const ImVec2 sz_full = surface.measure_text(
            std::string_view(raw_chars.data(), raw_chars.size()), base_opts);
        CHECK_NEAR(sz_slice.x, sz_abc.x, 1e-3f);
        CHECK_NEAR(sz_exact.x, sz_abc.x, 1e-3f);
        CHECK(sz_slice.x < sz_full.x);

        const int v_slice = dl->VtxBuffer.Size;
        surface.draw_text(20.0f, 20.0f, slice, IM_COL32(255, 255, 255, 255), base_opts);
        const Bounds2D b_slice = emitted_vertex_bounds(dl, v_slice);
        CHECK(b_slice.count == b_base.count);
        CHECK_NEAR(b_slice.max_x, b_base.max_x, 1e-3f);

        // Invalid, truncated, and 4-byte UTF-8 sequences must stay finite and map > 0xFFFF to U+FFFD on 16-bit ImWchar.
        const std::string_view utf8_cases[] = {
            std::string_view("\xC3", 1),                // truncated 2-byte
            std::string_view("\xE2\x82", 2),            // truncated 3-byte
            std::string_view("\xF0\x9F\x98", 3),        // truncated 4-byte
            std::string_view("\x80\xBF", 2),            // stray continuations
            std::string_view("\xC0\xAF", 2),            // overlong
            std::string_view("\xED\xA0\x80", 3),        // UTF-16 surrogate
            std::string_view("\xFF", 1),                // invalid lead byte
            std::string_view("\xF0\x9F\x98\x80", 4),    // U+1F600 (4-byte UTF-8)
        };
        for (std::string_view sample : utf8_cases) {
            const ImVec2 m = surface.measure_text(sample, base_opts);
            CHECK(std::isfinite(m.x));
            CHECK(std::isfinite(m.y));
            CHECK(m.x > 0.0f);
            const int v_utf = dl->VtxBuffer.Size;
            surface.draw_text(20.0f, 60.0f, sample, IM_COL32(255, 255, 255, 255), base_opts);
            CHECK(all_emitted_vertices_finite(dl, v_utf));
        }

        if constexpr (sizeof(ImWchar) == 2) {
            // U+10041 ("\xF0\x90\x81\x81") has low 16 bits == 'A' (0x0041); must map to U+FFFD, not 'A'.
            const std::string_view cp_10041("\xF0\x90\x81\x81", 4);
            const std::string_view cp_emoji("\xF0\x9F\x98\x80", 4);
            const std::string_view cp_fffd("\xEF\xBF\xBD", 3);
            const ImVec2 m_10041 = surface.measure_text(cp_10041, base_opts);
            const ImVec2 m_emoji = surface.measure_text(cp_emoji, base_opts);
            const ImVec2 m_fffd = surface.measure_text(cp_fffd, base_opts);
            CHECK_NEAR(m_10041.x, m_fffd.x, 1e-3f);
            CHECK_NEAR(m_emoji.x, m_fffd.x, 1e-3f);

            const int v_a = dl->VtxBuffer.Size;
            surface.draw_text(20.0f, 100.0f, "A", IM_COL32(255, 255, 255, 255), base_opts);
            const int v_fffd = dl->VtxBuffer.Size;
            surface.draw_text(20.0f, 100.0f, cp_fffd, IM_COL32(255, 255, 255, 255), base_opts);
            const int v_supp = dl->VtxBuffer.Size;
            surface.draw_text(20.0f, 100.0f, cp_10041, IM_COL32(255, 255, 255, 255), base_opts);
            REQUIRE(dl->VtxBuffer.Size >= v_supp + 4);
            REQUIRE(v_fffd >= v_a + 4);
            REQUIRE(v_supp >= v_fffd + 4);
            CHECK_NEAR(dl->VtxBuffer[v_supp].uv.x, dl->VtxBuffer[v_fffd].uv.x, 1e-5f);
            CHECK_NEAR(dl->VtxBuffer[v_supp].uv.y, dl->VtxBuffer[v_fffd].uv.y, 1e-5f);
            const bool uv_matches_a =
                std::fabs(dl->VtxBuffer[v_supp].uv.x - dl->VtxBuffer[v_a].uv.x) < 1e-5f &&
                std::fabs(dl->VtxBuffer[v_supp].uv.y - dl->VtxBuffer[v_a].uv.y) < 1e-5f;
            CHECK_FALSE(uv_matches_a);
        }

        surface.finish();
        env.end_window();
    }
}
