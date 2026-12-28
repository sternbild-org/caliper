// A piece runs through the complete interface engine: the checker, the VM, the libraries, the panel host and ImGui.
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_piece_check.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"
#include "../../../../tests/support/interface_engine/piece_display.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot_internal.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using caliper_ui::test::ImGuiErrorCounter;
using caliper_ui::test::PieceDisplay;
using caliper_ui::test::RecordingBackend;

TEST_CASE("ui_piece: valid strict script exercises all widgets, plots, state, params, and series") {
    const std::string source = R"luau(
--!strict
local draw_count: number = 0

return {
    draw = function(ctx: UiContext): ()
        draw_count += 1
        ui.text(string.format("frame=%d draws=%d", ctx.frame, draw_count))
        ui.text_muted(ctx.viewer_only and "viewer" or "interactive")
        local step_val = ctx.step or 0
        ui.text_mono(string.format("step=%d", step_val))

        local gain_param = params.get("gain") or 1.0
        local raw_alpha = state.get("alpha")
        local alpha: number = if type(raw_alpha) == "number" then raw_alpha else gain_param
        local next_alpha, alpha_changed = ui.slider("Alpha", alpha, 0.0, 2.0)
        if alpha_changed then
            state.set("alpha", next_alpha)
        end

        local raw_flag = state.get("enabled")
        local enabled: boolean = if type(raw_flag) == "boolean" then raw_flag else false
        local next_flag, flag_changed = ui.checkbox("Enabled", enabled)
        if flag_changed then
            state.set("enabled", next_flag)
        end

        if ui.button("Apply", 120, 24) then
            local updated = state.get("alpha")
            state.set("applied_alpha", if type(updated) == "number" then updated else alpha)
        end

        -- Standalone 1-array plot.line (auto-wrapped in plot_begin/plot_finish)
        plot.line("AutoLine", { 1.0, 2.0, 3.0 })

        -- Explicit plot.begin / plot.line (2-array) / plot.finish using sources.series
        local s = sources.series("signal")
        if s and plot.begin("Signal", { height = 200, x_label = "step", y_label = "val" }) then
            plot.line("series_a", s.x, s.y)
            plot.finish()
        end
    end,
}
)luau";

    const caliper_ui::UiCheckResult checked = caliper_ui::check_and_compile_ui_piece(source);
    CHECK_MESSAGE(checked.ok(), checked.diagnostic.code << ": " << checked.diagnostic.message);
    CHECK_FALSE(checked.bytecode.empty());

    // The manifest supplies a piece name and the engine's source budget.
    const auto named = caliper_ui::check_and_compile_ui_piece(source, caliper_ui::limits::kSourceBytesMax, "widgets");
    CHECK_MESSAGE(named.ok(), named.diagnostic.message);
    CHECK_FALSE(named.bytecode.empty());

    caliper_ui::UiVm vm;
    REQUIRE(vm.load(source));
    CHECK(vm.ready());
    CHECK(vm.current_memory_bytes() > 0);

    RecordingBackend backend;
    backend.next_slider_changed = true;
    backend.next_slider_value = 0.75;
    backend.next_checkbox_changed = true;
    backend.next_checkbox_value = true;
    backend.next_button_click = true;

    caliper_ui::UiFrameInput input;
    input.width = 480.0f;
    input.height = 360.0f;
    input.dt = 1.0f / 60.0f;
    input.frame = 7;
    input.step = 42;
    input.viewer_only = false;
    input.params["gain"] = 0.25;
    input.states = nlohmann::json::object({{"enabled", false}});
    input.series["signal"] = caliper_ui::UiSeriesData{{10.0, 20.0}, {0.5, 1.5}};

    const caliper_ui::UiFrameResult res = vm.frame(input, backend);
    REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
    CHECK(res.widgets_drawn == 8);
    CHECK(res.plot_points_drawn == 5);

    // Three state writes: alpha -> 0.75, enabled -> true, applied_alpha -> 0.75 (in-frame read-back).
    REQUIRE(res.state_writes.size() == 3);
    CHECK(res.state_writes[0].id == "alpha");
    CHECK(res.state_writes[0].value.get<double>() == doctest::Approx(0.75));
    CHECK(res.state_writes[1].id == "enabled");
    CHECK(res.state_writes[1].value.get<bool>() == true);
    CHECK(res.state_writes[2].id == "applied_alpha");
    CHECK(res.state_writes[2].value.get<double>() == doctest::Approx(0.75));

    // Verify backend call sequence including auto-wrapped plot.line and explicit plot.begin/finish.
    REQUIRE(backend.calls.size() == 12);
    CHECK(backend.calls[0].kind == "text");
    CHECK(backend.calls[0].label == "frame=7 draws=1");
    CHECK_FALSE(backend.calls[0].muted);
    CHECK_FALSE(backend.calls[0].mono);

    CHECK(backend.calls[1].kind == "text");
    CHECK(backend.calls[1].label == "interactive");
    CHECK(backend.calls[1].muted);

    CHECK(backend.calls[2].kind == "text");
    CHECK(backend.calls[2].label == "step=42");
    CHECK(backend.calls[2].mono);

    CHECK(backend.calls[3].kind == "slider");
    CHECK(backend.calls[3].value == doctest::Approx(0.25));

    CHECK(backend.calls[4].kind == "checkbox");
    CHECK(backend.calls[4].bool_value == false);

    CHECK(backend.calls[5].kind == "button");
    CHECK(backend.calls[5].label == "Apply");

    // Standalone plot.line auto-wrapped with 0..n-1 x coordinates.
    CHECK(backend.calls[6].kind == "plot_begin");
    CHECK(backend.calls[6].label == "AutoLine");
    CHECK(backend.calls[7].kind == "plot_line");
    CHECK(backend.calls[7].xs == std::vector<double>({0.0, 1.0, 2.0}));
    CHECK(backend.calls[7].ys == std::vector<double>({1.0, 2.0, 3.0}));
    CHECK(backend.calls[8].kind == "plot_finish");

    // Explicit plot.begin / plot.line / plot.finish with series.
    CHECK(backend.calls[9].kind == "plot_begin");
    CHECK(backend.calls[9].label == "Signal");
    CHECK(backend.calls[9].plot_opts.height == doctest::Approx(200.0f));
    CHECK(backend.calls[9].plot_opts.x_label == "step");
    CHECK(backend.calls[9].plot_opts.y_label == "val");
    CHECK(backend.calls[10].kind == "plot_line");
    CHECK(backend.calls[10].xs == std::vector<double>({10.0, 20.0}));
    CHECK(backend.calls[10].ys == std::vector<double>({0.5, 1.5}));
    CHECK(backend.calls[11].kind == "plot_finish");

    // Second frame confirms module-local state persists across frames.
    backend.calls.clear();
    backend.next_slider_changed = false;
    backend.next_checkbox_changed = false;
    backend.next_button_click = false;
    input.frame = 8;
    const caliper_ui::UiFrameResult res2 = vm.frame(input, backend);
    REQUIRE(res2.ok());
    CHECK(backend.calls[0].label == "frame=8 draws=2");
}

TEST_CASE("ui_piece: UiPanelHost recovers mid-plot fault via UiCheckpoint and draws error card") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;

    caliper_ui::UiPanelHost host;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    SUBCASE("valid UI piece renders widgets and records widget rects") {
        const std::string ok_src = R"luau(
return {
    draw = function(ctx: UiContext): ()
        ui.text("Header")
        local _clicked = ui.button("Run", 100, 24)
        local _v, _c = ui.slider("Scale", 0.5, 0.0, 1.0)
        local _b, _bc = ui.checkbox("Active", true)
        if plot.begin("Loss", { height = 160 }) then
            plot.line("train", { 0.0, 1.0, 2.0 }, { 1.0, 0.5, 0.25 })
            plot.finish()
        end
    end,
}
)luau";
        host.set_piece("prog_ok", "sha256:ok", ok_src);
        CHECK(host.diagnostic().ok());

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Panel Host");
        caliper_ui::UiFrameInput input;
        input.frame = 1;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(580.0f, 460.0f), input, look);
        ImGui::End();
        ui.end_frame();

        CHECK_FALSE(out.error_card);
        CHECK(out.error.ok());
        CHECK(out.frames == 1);
        CHECK(out.widgets.size() == 4);
        CHECK(out.widgets[0].kind == "button");
        CHECK(out.widgets[1].kind == "slider");
        CHECK(out.widgets[2].kind == "checkbox");
        CHECK(out.widgets[3].kind == "plot");
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("error mid-BeginPlot unwinds ImPlot and ImGui cleanly and renders error card") {
        const std::string broken_src = R"luau(
return {
    draw = function(ctx: UiContext): ()
        if plot.begin("Broken", { height = 180 }) then
            plot.line("s", { 1.0, 2.0 })
            error("boom")
        end
    end,
}
)luau";
        host.set_piece("prog_broken", "sha256:broken", broken_src);
        REQUIRE(host.diagnostic().ok());

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Panel Host");

        caliper_ui::UiFrameInput input;
        input.frame = 1;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(580.0f, 460.0f), input, look);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const int vtx_count = dl ? dl->VtxBuffer.Size : 0;

        ImGui::End();
        ui.end_frame();

        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramUiError);
        CHECK(out.error.line == 6);
        CHECK(vtx_count > 0);
        CHECK(ui.implot->CurrentPlot == nullptr);
        CHECK(ui.implot->ColorModifiers.Size == 0);
        CHECK(ui.implot->StyleModifiers.Size == 0);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);

        // Next frame runs cleanly on the same ImGui and ImPlot contexts.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Next Frame");
        static const double xs[] = {0.0, 1.0};
        if (ImPlot::BeginPlot("AfterRecovery", ImVec2(300.0f, 160.0f))) {
            ImPlot::PlotLine("ok", xs, xs, 2);
            ImPlot::EndPlot();
        }
        ImGui::End();
        ui.end_frame();
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("refused piece renders error card without loading VM") {
        caliper_ui::UiDiagnostic refusal;
        refusal.code = caliper_codes::kProgramNeedsReview;
        refusal.message = "Foreign UI piece requires review before execution.";
        host.set_refused("prog_foreign", refusal);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Panel Host");
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(580.0f, 460.0f), input, look);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const int vtx_count = dl ? dl->VtxBuffer.Size : 0;
        ImGui::End();
        ui.end_frame();

        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramNeedsReview);
        CHECK(vtx_count > 0);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }
}

TEST_CASE("ui_piece: ImPlot series, clipped 2-D canvas, and theme tokens and colormaps") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;

    caliper_ui::UiPanelHost host;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    SUBCASE("all ImPlot series, clipped canvas primitives, and theme tokens/colormaps succeed") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        -- Verify all 17 theme color tokens and all 7 theme metric tokens.
        local color_tokens: { number } = {
            theme.ground,
            theme.deep,
            theme.plate,
            theme.plate_hover,
            theme.rule,
            theme.rule_faint,
            theme.text,
            theme.secondary,
            theme.faint,
            theme.accent,
            theme.line,
            theme.flat_point,
            theme.warning,
            theme.status_error,
            theme.error_text,
            theme.status_run,
            theme.status_wait,
        }
        for i = 1, #color_tokens do
            if color_tokens[i] == 0 then
                error("zero theme color token at index " .. tostring(i))
            end
        end

        local metric_tokens: { number } = {
            theme.ui_size,
            theme.small_size,
            theme.mono_size,
            theme.text_scale,
            theme.row_height,
            theme.pad,
            theme.gap,
        }
        for i = 1, #metric_tokens do
            if metric_tokens[i] <= 0 then
                error("non-positive theme metric token at index " .. tostring(i))
            end
        end

        local rgba_alpha = theme.rgba(64, 128, 192, 200)
        local rgba_opaque = theme.rgba(64, 128, 192)
        local faded = theme.with_alpha(theme.accent, 128)
        if rgba_alpha == 0 or rgba_opaque == 0 or faded == 0 or faded == theme.accent then
            error("unexpected theme color helper result")
        end

        local colormaps: { string } = {
            "viridis", "magma", "rdbu", "greys",
            "cividis", "inferno", "plasma", "turbo",
            "twilight", "coolwarm", "batlow", "vik",
            "roma", "oslo", "lajolla", "berlin",
        }
        for i = 1, #colormaps do
            local c0 = theme.colormap(colormaps[i], 0.0)
            local c1 = theme.colormap(colormaps[i], 0.5)
            local c2 = theme.colormap(colormaps[i], 1.0)
            if c0 == 0 or c1 == 0 or c2 == 0 then
                error("zero colormap sample for " .. colormaps[i])
            end
        end

        local xs: { number } = { 0.0, 1.0, 2.0, 3.0 }
        local ys: { number } = { 1.0, 2.2, 1.4, 2.8 }
        local ys_lo: { number } = { 0.6, 1.6, 1.0, 2.2 }
        local ys_hi: { number } = { 1.4, 2.8, 1.8, 3.4 }
        local bars1: { number } = { 0.5, 1.2, 0.9, 1.6 }
        local vcuts: { number } = { 1.0, 2.5 }

        if plot.begin("FullPlot", {
            height = 200,
            x_label = "x",
            y_label = "y",
            x_min = -0.5,
            x_max = 3.5,
            y_min = 0.0,
            y_max = 4.0,
            legend = true,
        }) then
            plot.line("line", xs, ys, { color = theme.accent, line_weight = 2.0 })
            plot.scatter("pts", xs, ys, { color = theme.warning, marker = "circle", marker_size = 4.0 })
            plot.bars("bars1", bars1, { color = theme.status_run, bar_size = 0.5 })
            plot.bars("bars2", xs, bars1, { color = theme.status_wait, bar_size = 0.3 })
            plot.shaded("shade_ref", xs, ys, 0.0, { fill_color = theme.accent, fill_alpha = 0.2 })
            plot.shaded("shade_band", xs, ys_lo, ys_hi, { fill_color = theme.status_run, fill_alpha = 0.25 })
            plot.vline("vcuts", vcuts, { color = theme.rule })
            plot.hline("href", 1.5, { color = theme.secondary })
            local _hov = plot.hovered()
            local _mx, _my = plot.mouse_pos()
            plot.finish()
        end

        local rect = canvas.reserve("pad", 180, 90)
        canvas.rect_filled(rect.x, rect.y, rect.w, rect.h, theme.deep)
        canvas.rect(rect.x, rect.y, rect.w, rect.h, theme.rule, 1.0)
        canvas.line(rect.x + 4, rect.y + 4, rect.x + rect.w - 4, rect.y + rect.h - 4, theme.accent, 1.5)
        canvas.circle(rect.x + 45, rect.y + 45, 18, theme.warning, 1.5)
        canvas.circle_filled(rect.x + 120, rect.y + 45, 14, theme.with_alpha(theme.status_run, 192))

        local poly_pairs: { { number } } = {
            { rect.x + 10, rect.y + 70 },
            { rect.x + 50, rect.y + 20 },
            { rect.x + 90, rect.y + 75 },
        }
        canvas.polyline(poly_pairs, theme.line, true, 1.5)

        local poly_flat: { number } = {
            rect.x + 95, rect.y + 20,
            rect.x + 140, rect.y + 65,
            rect.x + 170, rect.y + 25,
        }
        canvas.polyline(poly_flat, theme.colormap("viridis", 0.7), false, 1.2)

        canvas.text(rect.x + 6, rect.y + 6, "clipped", theme.text, false)
        canvas.text(rect.x + 6, rect.y + 24, "mono", theme.secondary, true)

        -- Submit geometry far outside panel bounds to verify strict clip rect clamping.
        canvas.rect_filled(-500, -500, 5500, 5500, rgba_alpha)
        canvas.line(-500, -500, 5000, 5000, theme.status_error, 2.0)
        canvas.circle_filled(5000, 5000, 200, theme.warning)
    end,
}
)luau";

        const ImVec2 content_min(20.0f, 40.0f);
        const ImVec2 content_max(760.0f, 560.0f);

        host.set_piece("prog_graphics", "sha256:graphics", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(820.0f, 600.0f));
        ImGui::Begin("Panel Host");
        caliper_ui::UiFrameInput input;
        input.frame = 1;
        const caliper_ui::UiPanelDrawOutput out = host.draw(content_min, content_max, input, look);
        ImGui::End();
        ImGui::Render();

        CHECK_FALSE(out.error_card);
        CHECK_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        CHECK(out.plot_points_drawn > 0);
        // Each canvas draw call of the script counts one primitive.
        CHECK(out.canvas_primitives_drawn == 12);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);

        const ImDrawData* dd = ImGui::GetDrawData();
        REQUIRE(dd != nullptr);
        int body_lists = 0;
        int checked_cmds = 0;
        for (int i = 0; i < dd->CmdLists.Size; ++i) {
            const ImDrawList* dl = dd->CmdLists[i];
            if (!dl || !dl->_OwnerName ||
                std::string_view(dl->_OwnerName).find("##ui_piece_body") == std::string_view::npos) {
                continue;
            }
            ++body_lists;
            CHECK(dl->VtxBuffer.Size > 0);
            for (int ci = 0; ci < dl->CmdBuffer.Size; ++ci) {
                const ImDrawCmd& cmd = dl->CmdBuffer[ci];
                if (cmd.ElemCount == 0)
                    continue;
                ++checked_cmds;
                // The margin of 1e-3 px covers float rounding.
                CHECK(cmd.ClipRect.x >= content_min.x - 1e-3f);
                CHECK(cmd.ClipRect.y >= content_min.y - 1e-3f);
                CHECK(cmd.ClipRect.z <= content_max.x + 1e-3f);
                CHECK(cmd.ClipRect.w <= content_max.y + 1e-3f);
            }
        }
        CHECK(body_lists > 0);
        CHECK(checked_cmds > 0);
    }

    SUBCASE("mutating readonly theme triggers program.ui_error") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        theme.accent = 0
    end,
}
)luau";
        host.set_piece("prog_theme_mut", "sha256:theme_mut", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Panel Host");
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(580.0f, 460.0f), input, look);
        ImGui::End();
        ui.end_frame();

        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramUiError);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("unknown colormap triggers program.ui_error") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local _c = theme.colormap("rainbow", 0.5)
    end,
}
)luau";
        host.set_piece("prog_bad_cmap", "sha256:bad_cmap", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Panel Host");
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(580.0f, 460.0f), input, look);
        ImGui::End();
        ui.end_frame();

        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramUiError);
        CHECK(out.error.message.find("Valid names: viridis, magma, rdbu, greys") != std::string::npos);
        CHECK(out.error.message.find("berlin") != std::string::npos);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("canvas draw before canvas.reserve triggers program.ui_error") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        canvas.line(0, 0, 20, 20, theme.accent, 1.0)
    end,
}
)luau";
        host.set_piece("prog_no_reserve", "sha256:no_reserve", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Panel Host");
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(580.0f, 460.0f), input, look);
        ImGui::End();
        ui.end_frame();

        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramUiError);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }
}

TEST_CASE("ui_piece: mid-scope faults unwind cleanly via UiCheckpoint") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;

    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    struct FaultCase {
        const char* name;
        const char* source;
    };

    const FaultCase cases[] = {
        {
            "row",
            R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        ui.row(function(): ()
            ui.text("before")
            error("boom")
        end)
    end,
}
)luau",
        },
        {
            "scroll",
            R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        ui.scroll("sc_fault", 240, 100, function(): ()
            ui.text("inside scroll")
            error("boom")
        end)
    end,
}
)luau",
        },
        {
            "table",
            R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        if ui.begin_table("tbl_fault", 2, { borders = true }) then
            ui.table_next_row()
            ui.table_next_column()
            ui.text("cell")
            error("boom")
        end
    end,
}
)luau",
        },
        {
            "tab_bar_and_item",
            R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        if ui.begin_tab_bar("tb_fault") then
            if ui.begin_tab_item("TabA") then
                ui.text("inside tab")
                error("boom")
            end
        end
    end,
}
)luau",
        },
        {
            "canvas_and_plot",
            R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local r = canvas.reserve("c_fault", 160, 60)
        canvas.rect_filled(r.x, r.y, r.w, r.h, theme.plate)
        if plot.begin("p_fault", { height = 140 }) then
            plot.line("s", { 1.0, 2.0, 3.0 })
            error("boom")
        end
    end,
}
)luau",
        },
    };

    for (const FaultCase& fc : cases) {
        CAPTURE(fc.name);
        caliper_ui::UiPanelHost host;
        host.set_piece(std::string("prog_fault_") + fc.name, std::string("sha256:fault_") + fc.name, fc.source);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Panel Host");
        caliper_ui::UiFrameInput input;
        input.frame = 1;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(580.0f, 460.0f), input, look);
        ImGui::End();
        ui.end_frame();

        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramUiError);
        CHECK(ui.implot->CurrentPlot == nullptr);
        CHECK(ui.implot->ColorModifiers.Size == 0);
        CHECK(ui.implot->StyleModifiers.Size == 0);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);

        // Verify the shared ImGui and ImPlot contexts remain healthy on the next frame.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Recovery Check");
        static const double xs[] = {0.0, 1.0};
        if (ImPlot::BeginPlot("RecoveredPlot", ImVec2(280.0f, 140.0f))) {
            ImPlot::PlotLine("ok", xs, xs, 2);
            ImPlot::EndPlot();
        }
        ImGui::End();
        ui.end_frame();
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }
}

TEST_CASE("ui_piece: UiPanelHost::set_foreign_review renders Sternbild review card and approve button gate") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    auto make_info = [](bool allow_approve) {
        caliper_ui::UiForeignReviewInfo info;
        info.program_id = "foreign_inspector";
        info.piece_pin = "loss_inspector@1";
        info.piece_from = "inline";
        info.piece_hash = "sha256:" + std::string(64, 'a');
        info.origin = "external blueprint";
        info.frame_ms = 4.0;
        info.limits_summary = "4.0 ms frame, 8 MiB heap, 100,000 steps";
        info.source_preview = "--!strict\nreturn { draw = function(_ctx: UiContext): () ui.text(\"hi\") end }\n";
        info.allow_approve = allow_approve;
        return info;
    };

    auto has_approve_button = [](const std::vector<caliper_ui::UiWidgetRect>& widgets) -> bool {
        for (const auto& w : widgets) {
            if (w.kind == "button" && w.label == "Approve piece" && w.rect[2] > 0.0f && w.rect[3] > 0.0f)
                return true;
        }
        return false;
    };

    SUBCASE("allow_approve = true records Approve piece button rect") {
        caliper_ui::UiPanelHost host;
        host.set_foreign_review(make_info(true));

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(720.0f, 520.0f));
        ImGui::Begin("Foreign Review Host");
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(12.0f, 32.0f), ImVec2(700.0f, 500.0f), input, look);
        ImGui::End();
        ui.end_frame();

        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramNeedsReview);
        CHECK_FALSE(out.foreign_approved);
        CHECK(has_approve_button(out.widgets));
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("allow_approve = false omits Approve piece button") {
        caliper_ui::UiPanelHost host;
        host.set_foreign_review(make_info(false));

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(720.0f, 520.0f));
        ImGui::Begin("Foreign Review Host ReadOnly");
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(12.0f, 32.0f), ImVec2(700.0f, 500.0f), input, look);
        ImGui::End();
        ui.end_frame();

        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramNeedsReview);
        CHECK_FALSE(out.foreign_approved);
        CHECK_FALSE(has_approve_button(out.widgets));
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }
}

TEST_CASE("ui_piece: ui.image and canvas.image render small tensors, report tex_x/tex_y, and draw large images") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    SUBCASE("rasterizes [28,28], [1,28,28], [4,4,3], [3,4,4], and [3,6,6] CHW cleanly and tracks tex_x/tex_y") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local t28 = sources.tensor("t28")
        local t128 = sources.tensor("t128")
        local thwc = sources.tensor("thwc")
        local t344 = sources.tensor("t344")
        local tchw = sources.tensor("tchw")
        if not t28 or not t128 or not thwc or not t344 or not tchw then
            error("missing image tensors")
        end

        local inp = ui.image("digit", t28, { width = 112, height = 112, colormap = "greys", min = 0.0, max = 1.0 })
        if not table.isfrozen(inp) or not table.isfrozen(inp.buttons_down) or
           not table.isfrozen(inp.buttons_clicked) or not table.isfrozen(inp.buttons_double_clicked) or
           not table.isfrozen(inp.buttons_released) or not table.isfrozen(inp.mods) then
            error("ImageInput tables must be readonly")
        end
        if type(inp.down) ~= "boolean" or type(inp.clicked) ~= "boolean" or
           type(inp.double_clicked) ~= "boolean" or type(inp.released) ~= "boolean" then
            error("ImageInput primary mouse fields must be booleans")
        end
        local _i2 = ui.image("digit_1hw", t128, { width = 56, height = 56, colormap = "viridis" })
        local _i3 = ui.image("rgb_hwc", thwc, { width = 32, height = 32 })
        local _i4 = ui.image("t_344", t344, { width = 32, height = 24 })
        local _i5 = ui.image("rgb_chw", tchw, { width = 36, height = 36 })

        local r = canvas.reserve("img_canvas", 140, 80)
        canvas.image(r.x + 4, r.y + 4, 48, 48, t28, { colormap = "magma", border = true })
        canvas.image(r.x + 60, r.y + 4, 48, 48, tchw, { border = false })
        canvas.image(r.x + 112, r.y + 4, 24, 24, { 0.0, 0.5, 0.5, 1.0 }, 2, 2, { colormap = "viridis" })

        local b_down = 0
        if inp.down then b_down = 1 end
        local b_clicked = 0
        if inp.clicked then b_clicked = 1 end
        local b_dbl = 0
        if inp.double_clicked then b_dbl = 1 end
        local b_rel = 0
        if inp.released then b_rel = 1 end
        state.set("img_hover", {
            inp.hovered and 1 or 0,
            inp.tex_x ~= nil and inp.tex_x or -1,
            inp.tex_y ~= nil and inp.tex_y or -1,
            b_down,
            b_clicked,
            b_dbl,
            b_rel,
            inp.buttons_down.left and 1 or 0,
            inp.buttons_clicked.left and 1 or 0,
            inp.buttons_double_clicked.left and 1 or 0,
            inp.buttons_released.left and 1 or 0,
            inp.buttons_clicked.right and 1 or 0,
            inp.buttons_clicked.middle and 1 or 0,
        })
    end,
}
)luau";

        caliper_ui::UiPanelHost host;
        caliper_ui::UiFrameLimits lim;
        host.set_piece("prog_images", "sha256:images", src, lim);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        caliper_ui::UiFrameInput base_input;
        {
            caliper_ui::UiTensorData t28;
            t28.shape = {28, 28};
            t28.dtype = "f32";
            t28.values.resize(28 * 28);
            for (int r = 0; r < 28; ++r) {
                for (int c = 0; c < 28; ++c)
                    t28.values[static_cast<std::size_t>(r * 28 + c)] = static_cast<double>(c) / 27.0;
            }
            caliper_ui::UiTensorData t128 = t28;
            t128.shape = {1, 28, 28};
            base_input.tensors["t28"] = std::move(t28);
            base_input.tensors["t128"] = std::move(t128);

            caliper_ui::UiTensorData thwc;
            thwc.shape = {4, 4, 3};
            thwc.dtype = "f32";
            thwc.values.assign(4 * 4 * 3, 0.5);
            base_input.tensors["thwc"] = std::move(thwc);

            caliper_ui::UiTensorData t344;
            t344.shape = {3, 4, 4};
            t344.dtype = "f32";
            t344.values.assign(3 * 4 * 4, 0.75);
            base_input.tensors["t344"] = std::move(t344);

            caliper_ui::UiTensorData tchw;
            tchw.shape = {3, 6, 6};
            tchw.dtype = "f32";
            tchw.values.assign(3 * 6 * 6, 0.25);
            base_input.tensors["tchw"] = std::move(tchw);
        }

        std::uint64_t frame_num = 0;
        auto run_frame = [&]() -> caliper_ui::UiPanelDrawOutput {
            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(720.0f, 520.0f));
            ImGui::Begin("Image Host");
            caliper_ui::UiFrameInput input = base_input;
            input.frame = ++frame_num;
            const caliper_ui::UiPanelDrawOutput out =
                host.draw(ImVec2(10.0f, 30.0f), ImVec2(700.0f, 500.0f), input, look);
            ImGui::End();
            ImGui::Render();
            REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
            return out;
        };

        ImGuiIO& io = ImGui::GetIO();

        // Frame 1: not hovered -> tex_x and tex_y are nil (reported as -1).
        io.AddMousePosEvent(5.0f, 5.0f);
        const auto f1 = run_frame();
        REQUIRE(!f1.widgets.empty());
        CHECK(f1.widgets[0].kind == "image");
        CHECK(f1.widgets[0].label == "digit");
        CHECK(f1.widgets[0].rect[2] == doctest::Approx(112.0f));
        CHECK(f1.widgets[0].rect[3] == doctest::Approx(112.0f));
        CHECK(f1.state_writes[0].value[0].get<double>() == 0.0);
        CHECK(f1.state_writes[0].value[1].get<double>() == -1.0);
        CHECK(f1.state_writes[0].value[2].get<double>() == -1.0);
        CHECK(f1.state_writes[0].value[3].get<double>() == 0.0);  // down (idle -> false)
        CHECK(f1.state_writes[0].value[4].get<double>() == 0.0);  // clicked (idle -> false)
        CHECK(f1.state_writes[0].value[5].get<double>() == 0.0);  // double_clicked (idle -> false)
        CHECK(f1.state_writes[0].value[6].get<double>() == 0.0);  // released (idle -> false)
        CHECK(ImGui::GetDrawData() != nullptr);
        CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);

        // Frame 2: hover over texel (10, 15) inside the 112x112 (4x scaled) 28x28 image.
        const float ix = f1.widgets[0].rect[0] + 10.0f * 4.0f + 2.0f;
        const float iy = f1.widgets[0].rect[1] + 15.0f * 4.0f + 2.0f;
        io.AddMousePosEvent(ix, iy);
        const auto f2 = run_frame();
        CHECK(f2.state_writes[0].value[0].get<double>() == 1.0);
        CHECK(f2.state_writes[0].value[1].get<double>() == 10.0);
        CHECK(f2.state_writes[0].value[2].get<double>() == 15.0);
        CHECK(f2.state_writes[0].value[3].get<double>() == 0.0);  // down (idle -> false)
        CHECK(f2.state_writes[0].value[4].get<double>() == 0.0);  // clicked (idle -> false)
        CHECK(f2.state_writes[0].value[5].get<double>() == 0.0);  // double_clicked (idle -> false)
        CHECK(f2.state_writes[0].value[6].get<double>() == 0.0);  // released (idle -> false)

        // Frame 3-5: left press, release (click), and second press (double-click) on ImageInput.
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        const auto f3 = run_frame();
        REQUIRE(!f3.state_writes.empty());
        CHECK(f3.state_writes[0].value[3].get<double>() == 1.0);  // down
        CHECK(f3.state_writes[0].value[4].get<double>() == 0.0);  // clicked
        CHECK(f3.state_writes[0].value[7].get<double>() == 1.0);  // buttons_down.left

        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        const auto f4 = run_frame();
        REQUIRE(!f4.state_writes.empty());
        CHECK(f4.state_writes[0].value[4].get<double>() == 1.0);  // clicked
        CHECK(f4.state_writes[0].value[6].get<double>() == 1.0);  // released
        CHECK(f4.state_writes[0].value[8].get<double>() == 1.0);  // buttons_clicked.left
        CHECK(f4.state_writes[0].value[10].get<double>() == 1.0);  // buttons_released.left

        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        const auto f5 = run_frame();
        REQUIRE(!f5.state_writes.empty());
        CHECK(f5.state_writes[0].value[5].get<double>() == 1.0);  // double_clicked
        CHECK(f5.state_writes[0].value[9].get<double>() == 1.0);  // buttons_double_clicked.left
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        run_frame();

        // Right click: buttons_clicked.right triggers while primary booleans stay false.
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        const auto f_right_down = run_frame();
        REQUIRE(!f_right_down.state_writes.empty());
        CHECK(f_right_down.state_writes[0].value[3].get<double>() == 0.0);  // down (left) stays false
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        const auto f_right = run_frame();
        REQUIRE(!f_right.state_writes.empty());
        CHECK(f_right.state_writes[0].value[4].get<double>() == 0.0);   // clicked (left) stays false
        CHECK(f_right.state_writes[0].value[6].get<double>() == 0.0);   // released (left) stays false
        CHECK(f_right.state_writes[0].value[11].get<double>() == 1.0);  // buttons_clicked.right

        // Middle click: buttons_clicked.middle triggers while primary booleans stay false.
        io.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
        const auto f_mid_down = run_frame();
        REQUIRE(!f_mid_down.state_writes.empty());
        CHECK(f_mid_down.state_writes[0].value[3].get<double>() == 0.0);  // down (left) stays false
        io.AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
        const auto f_mid = run_frame();
        REQUIRE(!f_mid.state_writes.empty());
        CHECK(f_mid.state_writes[0].value[4].get<double>() == 0.0);   // clicked (left) stays false
        CHECK(f_mid.state_writes[0].value[6].get<double>() == 0.0);   // released (left) stays false
        CHECK(f_mid.state_writes[0].value[12].get<double>() == 1.0);  // buttons_clicked.middle

        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("rasterizer produces exact RGBA8 pixels for scalar, HWC RGB, CHW RGB, and NaN inputs") {
        struct ImageCaptureBackend final : public RecordingBackend {
            struct Captured {
                int w = 0;
                int h = 0;
                std::vector<std::uint32_t> rgba;
            };
            std::vector<Captured> images;

            caliper_ui::UiCanvasInput image(
                std::string_view /*id*/,
                int img_w,
                int img_h,
                const std::uint32_t* rgba_pixels,
                float /*disp_w*/,
                float /*disp_h*/,
                bool /*border*/) override {
                Captured c;
                c.w = img_w;
                c.h = img_h;
                if (rgba_pixels && img_w > 0 && img_h > 0) {
                    c.rgba.assign(
                        rgba_pixels,
                        rgba_pixels + static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h));
                }
                images.push_back(std::move(c));
                return caliper_ui::UiCanvasInput{};
            }
        };

        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local hwc = sources.tensor("hwc")
        local chw = sources.tensor("chw")
        local sc = sources.tensor("sc")
        if hwc and chw and sc then
            local _a = ui.image("hwc", hwc)
            local _b = ui.image("chw", chw)
            local _c = ui.image("sc", sc, { colormap = "greys", min = 0.0, max = 10.0 })
        end
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);

        caliper_ui::UiFrameInput in;
        // 2x2x3 HWC RGB in [0, 1]: pixel 0 = red, pixel 1 = green, pixel 2 = blue, pixel 3 = white.
        in.tensors["hwc"] = caliper_ui::UiTensorData{
            {2, 2, 3},
            "f32",
            {
                1.0, 0.0, 0.0,
                0.0, 1.0, 0.0,
                0.0, 0.0, 1.0,
                1.0, 1.0, 1.0,
            },
            false,
        };
        // 3x2x5 CHW RGB in [0, 255] (W=5 > 4): plane 0 = R, plane 1 = G, plane 2 = B.
        {
            caliper_ui::UiTensorData chw;
            chw.shape = {3, 2, 5};
            chw.dtype = "f32";
            chw.values.assign(3 * 2 * 5, 0.0);
            // Pixel 0: (200, 100, 50)
            chw.values[0] = 200.0;
            chw.values[10] = 100.0;
            chw.values[20] = 50.0;
            in.tensors["chw"] = std::move(chw);
        }
        // 1x3 scalar greys with [0, 10]: 0.0 -> 0, 10.0 -> 255, NaN -> 0.
        in.tensors["sc"] = caliper_ui::UiTensorData{
            {1, 3},
            "f32",
            {0.0, 10.0, std::numeric_limits<double>::quiet_NaN()},
            false,
        };

        ImageCaptureBackend backend;
        const caliper_ui::UiFrameResult res = vm.frame(in, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        REQUIRE(backend.images.size() == 3);

        CHECK(backend.images[0].w == 2);
        CHECK(backend.images[0].h == 2);
        CHECK(backend.images[0].rgba[0] == 0xff0000ffu);  // R=255, G=0, B=0, A=255
        CHECK(backend.images[0].rgba[1] == 0xff00ff00u);  // R=0, G=255, B=0, A=255
        CHECK(backend.images[0].rgba[2] == 0xffff0000u);  // R=0, G=0, B=255, A=255
        CHECK(backend.images[0].rgba[3] == 0xffffffffu);  // R=255, G=255, B=255, A=255

        CHECK(backend.images[1].w == 5);
        CHECK(backend.images[1].h == 2);
        CHECK(backend.images[1].rgba[0] == (200u | (100u << 8) | (50u << 16) | (255u << 24)));

        CHECK(backend.images[2].w == 3);
        CHECK(backend.images[2].h == 1);
        CHECK(backend.images[2].rgba[0] == 0xff000000u);
        CHECK(backend.images[2].rgba[1] == 0xffffffffu);
        CHECK(backend.images[2].rgba[2] == 0xff000000u);
    }

    SUBCASE("ui.image refuses a shape whose texture would pass the frame host budget before it allocates") {
        // 32,768 x 32,768 pixels reserve 4 GiB of texture, which also wraps a 32-bit size_t.
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local _inp = ui.image("huge", { shape = { 32768, 32768, 4 }, dtype = "f32", values = { 0.5 } })
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        const caliper_ui::UiFrameResult res = vm.frame(caliper_ui::UiFrameInput{}, backend);
        CHECK_FALSE(res.ok());
        CHECK(res.error.code == caliper_codes::kProgramUiOverMemory);
        CHECK(res.error.message.find("native memory limit") != std::string::npos);
        CHECK(res.peak_memory_bytes < caliper_ui::limits::kMemoryBytesMax);
    }

    SUBCASE("ui.image draws 128x128 and larger images with no pixel count guard") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local t = sources.tensor("img")
        if t ~= nil then
            local _inp = ui.image("cap_img", t)
        end
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);

        RecordingBackend backend;

        // 128x128 = 16,384 pixels draws.
        caliper_ui::UiFrameInput ok_in;
        caliper_ui::UiTensorData exact_img;
        exact_img.shape = {128, 128};
        exact_img.dtype = "f32";
        exact_img.values.assign(128 * 128, 0.5);
        ok_in.tensors["img"] = std::move(exact_img);
        const caliper_ui::UiFrameResult ok_res = vm.frame(ok_in, backend);
        CHECK_MESSAGE(ok_res.ok(), ok_res.error.code << ": " << ok_res.error.message);

        // 129x128 = 16,512 pixels also draws: no per-frame pixel count refuses an image.
        caliper_ui::UiFrameInput over_in;
        caliper_ui::UiTensorData big_img;
        big_img.shape = {129, 128};
        big_img.dtype = "f32";
        big_img.values.assign(129 * 128, 0.5);
        over_in.tensors["img"] = std::move(big_img);
        const caliper_ui::UiFrameResult over_res = vm.frame(over_in, backend);
        CHECK_MESSAGE(over_res.ok(), over_res.error.code << ": " << over_res.error.message);
        CHECK(over_res.image_pixels_drawn == 129u * 128u);
    }
}

TEST_CASE("ui_piece: M15 props, flush_padding, Sternbild theme tokens, control helpers, and scalar array state.set") {
    SUBCASE("ctx.props is nil when unset and deeply frozen when set") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        if ctx.props == nil then
            ui.text("no_props")
            return
        end
        local p = ctx.props
        ui.text(tostring(p.title) .. ":" .. tostring(p.nested.count))
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE(vm.load(src));
        RecordingBackend backend;

        caliper_ui::UiFrameInput in_nil;
        in_nil.width = 200.0f;
        in_nil.height = 40.0f;
        const caliper_ui::UiFrameResult r_nil = vm.frame(in_nil, backend);
        REQUIRE(r_nil.ok());
        REQUIRE(backend.calls.size() == 1);
        CHECK(backend.calls[0].label == "no_props");

        backend.calls.clear();
        caliper_ui::UiFrameInput in_props;
        in_props.width = 200.0f;
        in_props.height = 40.0f;
        in_props.props = nlohmann::json{{"title", "Gain"}, {"nested", {{"count", 3}}}};
        const caliper_ui::UiFrameResult r_props = vm.frame(in_props, backend);
        REQUIRE(r_props.ok());
        REQUIRE(backend.calls.size() == 1);
        CHECK(backend.calls[0].label == "Gain:3");

        // Mutating frozen ctx.props fails at runtime.
        const std::string mutate_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        if ctx.props ~= nil then
            (ctx.props :: any).title = "mutated"
        end
    end,
}
)luau";
        caliper_ui::UiVm mut_vm;
        REQUIRE(mut_vm.load(mutate_src));
        const caliper_ui::UiFrameResult r_mut = mut_vm.frame(in_props, backend);
        CHECK_FALSE(r_mut.ok());
        CHECK(r_mut.error.code == caliper_codes::kProgramUiError);
    }

    SUBCASE("theme focus, space_1..3, rule_width, and series_color tokens") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local f: number = theme.focus
        local s1: number = theme.space_1
        local s2: number = theme.space_2
        local s3: number = theme.space_3
        local rw: number = theme.rule_width
        local c1: number = theme.series_color(1)
        local c5: number = theme.series_color(5)
        local c6: number = theme.series_color(6)
        local c22: number = theme.series_color(22)
        if f <= 0 or s1 <= 0 or s2 <= s1 or s3 <= s2 or rw <= 0 then
            error("bad theme metrics")
        end
        if c1 == c5 or c6 ~= c22 then
            error("bad series_color wrap")
        end
        ui.text(string.format("%.0f:%.0f:%.0f:%.0f", s1, s2, s3, rw))
    end,
}
)luau";
        PieceDisplay imgui;
        imgui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(400, 100));
        ImGui::Begin("##theme_tokens_test");
        caliper_ui::UiPanelHost host;
        host.set_piece("tokens", "sha256:test", src);
        caliper_ui::UiFrameInput input;
        input.width = 400.0f;
        input.height = 100.0f;
        caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
        look.text_scale = 2.0f;
        const caliper_ui::UiPanelDrawOutput out = host.draw(ImVec2(0, 0), ImVec2(400, 100), input, look);
        ImGui::End();
        imgui.end_frame();
        CHECK_MESSAGE(out.error.ok(), out.error.message);
        CHECK_FALSE(out.error_card);
    }

    SUBCASE("ui.disabled unwinds cleanly on runtime error and flush_padding renders edge-to-edge") {
        const std::string err_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.disabled(true, function(): ()
            ui.text("inside")
            error("boom inside disabled")
        end)
    end,
}
)luau";
        PieceDisplay imgui;
        ImGuiErrorCounter errors;
        imgui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(400, 60));
        ImGui::Begin("##disabled_unwind");
        caliper_ui::UiPanelHost host;
        host.set_piece("disabled_err", "sha256:err", err_src);
        caliper_ui::UiFrameInput in;
        in.width = 400.0f;
        in.height = 30.0f;
        in.flush_padding = true;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(0, 0), ImVec2(400, 30), in, caliper_ui::sternbild_ui_look());
        ImGui::End();
        imgui.end_frame();
        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramUiError);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);

        // Flush padding + control helpers: set_cursor_pos, set_next_width, text_width,
        // frame_height, text_line_height, item_hovered, item_deactivated_after_edit, slider_int opts.
        const std::string ok_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local fh: number = ui.frame_height()
        local lh: number = ui.text_line_height()
        local tw: number = ui.text_width("Gain")
        local tmw: number = ui.text_width("Gain", true)
        if fh <= 0 or lh <= 0 or tw <= 0 or tmw <= 0 then
            error("bad layout metrics")
        end
        ui.set_cursor_pos(0, math.floor((ctx.height - lh) * 0.5))
        ui.text_muted("Gain")
        ui.set_cursor_pos(80, math.floor((ctx.height - fh) * 0.5))
        ui.set_next_width(ctx.width - 80)
        ui.disabled(false, function(): ()
            local _v, _ch = ui.slider_int("##i", 4, 0, 12, { format = "%d" })
            local _hov: boolean = ui.item_hovered(true)
            local _done: boolean = ui.item_deactivated_after_edit()
        end)
    end,
}
)luau";
        imgui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(400, 60));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("##flush_ok", nullptr, ImGuiWindowFlags_NoDecoration);
        ImGui::PopStyleVar();
        caliper_ui::UiPanelHost ok_host;
        ok_host.set_piece("flush_ok", "sha256:ok", ok_src);
        const caliper_ui::UiPanelDrawOutput ok_out =
            ok_host.draw(ImVec2(0, 0), ImVec2(400, 30), in, caliper_ui::sternbild_ui_look());
        ImGui::End();
        imgui.end_frame();
        CHECK_MESSAGE(ok_out.error.ok(), ok_out.error.message);
        CHECK_MESSAGE(ok_out.clipped_text.empty(), (ok_out.clipped_text.empty() ? std::string() : ok_out.clipped_text.front()));
        CHECK_MESSAGE(ok_out.overlapping_text.empty(),
                      (ok_out.overlapping_text.empty() ? std::string() : ok_out.overlapping_text.front()));
        REQUIRE(ok_out.widgets.size() == 1);
        CHECK(ok_out.widgets[0].kind == "slider_int");
        CHECK(ok_out.widgets[0].rect[0] == doctest::Approx(80.0f));
        CHECK(ok_out.widgets[0].rect[2] == doctest::Approx(320.0f));
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("state.set accepts string, boolean, and mixed scalar arrays") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local nums: { number } = { 1, 2.5 }
        local strs: { string } = { "a", "b" }
        local bools: { boolean } = { true, false }
        local mixed: { number | string | boolean } = { "x", 3, true }
        state.set("nums", nums)
        state.set("strs", strs)
        state.set("bools", bools)
        state.set("mixed", mixed)
        ui.text("ok")
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE(vm.load(src));
        RecordingBackend backend;
        caliper_ui::UiFrameInput in;
        const caliper_ui::UiFrameResult res = vm.frame(in, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.message);
        REQUIRE(res.state_writes.size() == 4);
        CHECK(res.state_writes[0].value == nlohmann::json::array({1.0, 2.5}));
        CHECK(res.state_writes[1].value == nlohmann::json::array({"a", "b"}));
        CHECK(res.state_writes[2].value == nlohmann::json::array({true, false}));
        CHECK(res.state_writes[3].value == nlohmann::json::array({"x", 3.0, true}));
    }
}
