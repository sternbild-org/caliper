// The plot calls of a piece draw complete data, convert coordinates and report the pointer.
#include "runtime/interface_engine/ui_plot_library.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"
#include "../../../../tests/support/interface_engine/piece_display.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using caliper_ui::test::ImGuiErrorCounter;
using caliper_ui::test::PieceDisplay;
using caliper_ui::test::RecordingBackend;

TEST_CASE("plot.line sends only complete coordinate pairs from a series") {
    struct Plot : caliper_ui::test::Backend {
        caliper_ui::UiSeriesData points;
        bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions&) override { return true; }
        void plot_line(std::string_view, const double* x, const double* y, std::size_t count) override {
            points.x.assign(x, x + count);
            points.y.assign(y, y + count);
        }
    } backend;

    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    plot.line("Counts", "samples")
end }
)luau"));
    caliper_ui::UiFrameInput input;
    input.series["samples"] = {{3, 7, 12}, {1, 4}};
    REQUIRE(vm.frame(input, backend).ok());
    CHECK(backend.points.x == std::vector<double>{3, 7});
    CHECK(backend.points.y == input.series.at("samples").y);
}

TEST_CASE("ui_piece: plot interaction, drag tools, coordinate conversion, limits, and plot draw list") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    const std::string src = R"luau(
--!strict
local lx_val: number = 2.0
local ly_val: number = 8.0
local pt_x: number = 3.0
local pt_y: number = 3.0
local rx1: number = 6.0
local ry1: number = 1.0
local rx2: number = 9.0
local ry2: number = 4.0

return {
    draw = function(_ctx: UiContext): ()
        -- Outside plot, query APIs return safe defaults.
        local oc, ox, oy = plot.clicked()
        local odc, _, _ = plot.double_clicked()
        local opx, opy = plot.plot_to_pixels(1.0, 2.0)
        local oqx, oqy = plot.pixels_to_plot(10.0, 20.0)
        local olim = plot.limits()
        if oc or odc or ox ~= 0 or oy ~= 0 or opx ~= 0 or opy ~= 0 or oqx ~= 0 or oqy ~= 0 or olim.x_max ~= 1 then
            error("unexpected outside-plot query defaults")
        end

        if plot.begin("InteractivePlot", {
            width = 360,
            height = 240,
            x_min = 0.0,
            x_max = 10.0,
            y_min = 0.0,
            y_max = 10.0,
            legend = false,
        }) then
            plot.line("ref", { 0.0, 10.0 }, { 0.0, 10.0 })

            local lim = plot.limits()
            if not table.isfrozen(lim) then
                error("plot.limits table must be readonly")
            end

            local p5x, p5y = plot.plot_to_pixels(5.0, 5.0)
            local rt_x, rt_y = plot.pixels_to_plot(p5x, p5y)
            local p2x, p2y = plot.plot_to_pixels(2.0, 5.0)
            local p7x, p7y = plot.plot_to_pixels(7.0, 5.0)
            local p3x, p3y = plot.plot_to_pixels(3.0, 3.0)
            local p8x, p8y = plot.plot_to_pixels(8.0, 7.0)
            local p4x, p4y = plot.plot_to_pixels(4.0, 6.0)
            local ply_x, ply_y = plot.plot_to_pixels(5.0, 8.0)

            -- Draw custom overlay primitives including negative w/h rect.
            plot.draw_line(p2x, p2y, p7x, p7y, theme.accent, 1.5)
            plot.draw_rect(p7x, p7y, p2x - p7x, -20.0, theme.rule, 1.0)
            plot.draw_rect_filled(p7x, p7y, -12.0, -12.0, theme.with_alpha(theme.accent, 96))
            plot.draw_circle(p5x, p5y, 10.0, theme.warning, 1.5)
            plot.draw_circle_filled(p5x, p5y, 4.0, theme.status_run)
            plot.draw_text(p5x + 6, p5y - 6, "center", theme.text, true)

            local next_lx, lx_ch = plot.drag_line_x("vline_a", lx_val, { color = theme.accent, thickness = 2.0, no_fit = true })
            if lx_ch then lx_val = next_lx end
            local next_ly, ly_ch = plot.drag_line_y(11, ly_val, { thickness = 2.0, no_fit = true })
            if ly_ch then ly_val = next_ly end
            local next_px, next_py, pt_ch = plot.drag_point("pt_a", pt_x, pt_y, { size = 6.0, no_fit = true })
            if pt_ch then pt_x = next_px; pt_y = next_py end
            local nrx1, nry1, nrx2, nry2, rc_ch = plot.drag_rect("rc_a", rx1, ry1, rx2, ry2, { no_fit = true })
            if rc_ch then rx1 = nrx1; ry1 = nry1; rx2 = nrx2; ry2 = nry2 end

            local cl, clx, cly = plot.clicked("left")
            local cr, crx, cry = plot.clicked("right")
            local dcl, dclx, dcly = plot.double_clicked(0)

            state.set("plot_snap", {
                lim.x_min, lim.x_max, lim.y_min, lim.y_max,
                rt_x, rt_y,
                p2x, p2y, p7x, p7y,
                p3x, p3y, p8x, p8y,
                p4x, p4y, ply_x, ply_y,
                lx_val, lx_ch and 1 or 0,
                ly_val, ly_ch and 1 or 0,
                pt_x, pt_y, pt_ch and 1 or 0,
                rc_ch and 1 or 0,
                cl and 1 or 0, clx, cly,
                cr and 1 or 0, crx, cry,
                dcl and 1 or 0, dclx, dcly,
            })

            plot.finish()
        end
    end,
}
)luau";

    caliper_ui::UiPanelHost host;
    host.set_piece("prog_plot_interact", "sha256:plot_interact", src);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

    std::uint64_t frame_num = 0;
    auto run_frame = [&]() -> caliper_ui::UiPanelDrawOutput {
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
        ImGui::Begin("Plot Host");
        caliper_ui::UiFrameInput input;
        input.frame = ++frame_num;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(20.0f, 40.0f), ImVec2(600.0f, 440.0f), input, look);
        ImGui::End();
        ui.end_frame();
        REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        REQUIRE(out.state_writes.size() == 1);
        return out;
    };

    auto v = [](const caliper_ui::UiPanelDrawOutput& out, std::size_t idx) -> double {
        return out.state_writes[0].value[idx].get<double>();
    };

    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(5.0f, 5.0f);
    const auto f1 = run_frame();

    // Verify limits and plot_to_pixels <-> pixels_to_plot round-trip + draw primitives.
    CHECK(f1.canvas_primitives_drawn == 6);
    CHECK(v(f1, 0) == doctest::Approx(0.0));
    CHECK(v(f1, 1) == doctest::Approx(10.0));
    CHECK(v(f1, 2) == doctest::Approx(0.0));
    CHECK(v(f1, 3) == doctest::Approx(10.0));
    CHECK(v(f1, 4) == doctest::Approx(5.0).epsilon(1e-3));
    CHECK(v(f1, 5) == doctest::Approx(5.0).epsilon(1e-3));

    const float p2x = static_cast<float>(v(f1, 6));
    const float p2y = static_cast<float>(v(f1, 7));
    const float p7x = static_cast<float>(v(f1, 8));
    const float p3x = static_cast<float>(v(f1, 10));
    const float p3y = static_cast<float>(v(f1, 11));
    const float p8x = static_cast<float>(v(f1, 12));
    const float p8y = static_cast<float>(v(f1, 13));
    const float p4x = static_cast<float>(v(f1, 14));
    const float p4y = static_cast<float>(v(f1, 15));

    // Click inside empty plot space at (4.0, 6.0): left click + double-click + right click.
    io.AddMousePosEvent(p4x, p4y);
    run_frame();  // hover plot

    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    run_frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    const auto fc_left = run_frame();
    CHECK(v(fc_left, 26) == 1.0);  // plot.clicked("left")
    CHECK(v(fc_left, 27) == doctest::Approx(4.0).epsilon(0.15));
    CHECK(v(fc_left, 28) == doctest::Approx(6.0).epsilon(0.15));

    // Double-click at (4.0, 6.0).
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    const auto fdc_left = run_frame();
    CHECK(v(fdc_left, 32) == 1.0);  // plot.double_clicked(0)
    CHECK(v(fdc_left, 33) == doctest::Approx(4.0).epsilon(0.15));
    CHECK(v(fdc_left, 34) == doctest::Approx(6.0).epsilon(0.15));
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    run_frame();

    // Right click at (4.0, 6.0).
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
    run_frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
    const auto fc_right = run_frame();
    CHECK(v(fc_right, 29) == 1.0);  // plot.clicked("right")
    CHECK(v(fc_right, 30) == doctest::Approx(4.0).epsilon(0.15));
    CHECK(v(fc_right, 31) == doctest::Approx(6.0).epsilon(0.15));

    // Drag drag_line_x from x=2.0 to x=7.0 -> changed == true, lx_val ~= 7.0, plot.clicked suppressed.
    io.AddMousePosEvent(p2x, p2y);
    run_frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    run_frame();
    io.AddMousePosEvent(p7x, p2y);
    const auto fdrag_lx = run_frame();
    CHECK(v(fdrag_lx, 19) == 1.0);  // lx_ch
    CHECK(v(fdrag_lx, 18) == doctest::Approx(7.0).epsilon(0.2));
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    const auto fdrag_lx_rel = run_frame();
    CHECK(v(fdrag_lx_rel, 26) == 0.0);  // plot.clicked suppressed on tool release

    // Drag drag_point from (3.0, 3.0) to (8.0, 7.0) -> changed == true, pt ~= (8.0, 7.0).
    io.AddMousePosEvent(p3x, p3y);
    run_frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    run_frame();
    io.AddMousePosEvent(p8x, p8y);
    const auto fdrag_pt = run_frame();
    CHECK(v(fdrag_pt, 24) == 1.0);  // pt_ch
    CHECK(v(fdrag_pt, 22) == doctest::Approx(8.0).epsilon(0.2));
    CHECK(v(fdrag_pt, 23) == doctest::Approx(7.0).epsilon(0.2));
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    run_frame();

    CHECK_MESSAGE(errors.count == 0, errors.first_message);

    SUBCASE("plot drag tools and plot.draw_* outside plot.begin fail with program.ui_error") {
        const char* bad_calls[] = {
            "local _x, _c = plot.drag_line_x(\"a\", 1.0)",
            "local _y, _c = plot.drag_line_y(\"a\", 1.0)",
            "local _x, _y, _c = plot.drag_point(\"a\", 1.0, 2.0)",
            "local _a, _b, _c, _d, _e = plot.drag_rect(\"a\", 0, 0, 1, 1)",
            "plot.draw_line(0, 0, 10, 10, theme.accent)",
            "plot.draw_rect(0, 0, 10, 10, theme.accent)",
            "plot.draw_rect_filled(0, 0, 10, 10, theme.accent)",
            "plot.draw_circle(5, 5, 4, theme.accent)",
            "plot.draw_circle_filled(5, 5, 4, theme.accent)",
            "plot.draw_text(5, 5, \"x\", theme.text)",
        };
        for (const char* stmt : bad_calls) {
            const std::string bad_src =
                "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        " +
                std::string(stmt) + "\n    end,\n}\n";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(bad_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            caliper_ui::UiFrameInput input;
            const caliper_ui::UiFrameResult res = vm.frame(input, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiError);
        }
    }
}

TEST_CASE("ui_piece: plot.heatmap supports TensorData, arrays, colormaps, and validation") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    SUBCASE("renders 10x10 TensorData and raw array heatmaps with magma and rdbu colormaps") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local t = sources.tensor("mat")
        if t == nil then
            error("missing mat tensor")
        end
        -- Standalone TensorData heatmap (auto-opened plot) with magma colormap.
        plot.heatmap("TensorMap", t, { colormap = "magma", scale_min = 0.0, scale_max = 99.0 })

        -- Explicit plot with array heatmap, rdbu colormap, labels, and col_major.
        local vals: { number } = {}
        for i = 1, 16 do
            vals[i] = (i - 8.5) / 8.0
        end
        if plot.begin("ArrayMap", { height = 180, x_min = 0, x_max = 4, y_min = 0, y_max = 4 }) then
            plot.heatmap("grid", vals, 4, 4, {
                colormap = "rdbu",
                scale_min = -1.0,
                scale_max = 1.0,
                label_format = "%.1f",
                col_major = true,
            })
            plot.finish()
        end
    end,
}
)luau";

        caliper_ui::UiPanelHost host;
        host.set_piece("prog_heatmap", "sha256:heatmap", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        caliper_ui::UiTensorData mat;
        mat.shape = {10, 10};
        mat.dtype = "f32";
        mat.values.resize(100);
        for (int i = 0; i < 100; ++i)
            mat.values[static_cast<std::size_t>(i)] = static_cast<double>(i);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(720.0f, 520.0f));
        ImGui::Begin("Heatmap Host");
        caliper_ui::UiFrameInput input;
        input.frame = 1;
        input.tensors["mat"] = std::move(mat);
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(700.0f, 500.0f), input, look);
        ImGui::End();
        ImGui::Render();

        CHECK_FALSE(out.error_card);
        CHECK_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        CHECK(out.plot_points_drawn == 116);
        CHECK(ImGui::GetDrawData() != nullptr);
        CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("unknown colormap and unsafe label_format fail cleanly with program.ui_error") {
        const char* bad_sources[] = {
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n"
            "        plot.heatmap(\"bad_cmap\", { 1, 2, 3, 4 }, 2, 2, { colormap = \"rainbow\" })\n"
            "    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n"
            "        plot.heatmap(\"bad_fmt_s\", { 1, 2, 3, 4 }, 2, 2, { label_format = \"%s\" })\n"
            "    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n"
            "        plot.heatmap(\"bad_fmt_n\", { 1, 2, 3, 4 }, 2, 2, { label_format = \"%n\" })\n"
            "    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n"
            "        plot.heatmap(\"bad_fmt_d\", { 1, 2, 3, 4 }, 2, 2, { label_format = \"%d\" })\n"
            "    end,\n}\n",
        };
        for (const char* bad_src : bad_sources) {
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(bad_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            caliper_ui::UiFrameInput input;
            const caliper_ui::UiFrameResult res = vm.frame(input, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiError);
        }
    }
}
