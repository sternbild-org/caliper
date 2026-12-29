// The loading surfaces of a panel. One bar stands for each view that waits, the project cover takes the place of the bars of its
// panels, and an error replaces the bar.
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_prepare.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/loading/view_loading.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/drawn_text.h"
#include "runtime/blueprint_runtime/tests/headless_draw_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_host;
using namespace blueprint_test;

namespace {

const char* kMetrics = "[[source]]\nid = \"m\"\ncatalog = \"table:run\"";

caliper_ui::UiLookColors blueprint_to_ui_look(const BlueprintLook& l) {
    caliper_ui::UiLookColors out;
    out.ui_font = l.ui;
    out.mono_font = l.mono;
    out.ui_size = l.ui_size;
    out.small_size = l.small_size;
    out.mono_size = l.mono_size;
    out.text_scale = l.text_scale;
    out.ground = l.ground;
    out.deep = l.deep;
    out.plate = l.plate;
    out.plate_hover = l.plate_hover;
    out.rule = l.rule;
    out.rule_faint = l.rule_faint;
    out.text = l.text;
    out.secondary = l.secondary;
    out.faint = l.faint;
    out.accent = l.accent;
    out.line = l.line;
    out.flat_point = l.flat_point;
    return out;
}

// Counts distinct active loading/progress bars inside `region` by grouping solid
// progress-bar fill/activity quads per (ImDrawList, merged y-band). Because
// `draw_load_surface` draws into the panel window and `draw_progress_overlay`
// opens its own `##panel_progress` child CmdList, any stacked duplicate bar
// always counts as 2 even when vertical coordinates overlap.
int count_loading_bars_in_rect(const ImDrawData* dd, const ImRect& region, const BlueprintLook& look) {
    if (!dd) return 0;
    const ImU32 histogram_col = ImGui::GetColorU32(ImGuiCol_PlotHistogram);
    const float max_bar_h = region.GetHeight() * 0.5f;
    int total_bars = 0;
    for (const ImDrawList* list : dd->CmdLists) {
        if (!list) continue;
        std::vector<std::pair<float, float>> y_bands;
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            if (cmd.UserCallback != nullptr || cmd.ElemCount < 6) continue;
            const ImDrawVert* vtx = list->VtxBuffer.Data + cmd.VtxOffset;
            const unsigned int max_vtx =
                static_cast<unsigned int>(list->VtxBuffer.Size) > cmd.VtxOffset
                    ? static_cast<unsigned int>(list->VtxBuffer.Size) - cmd.VtxOffset
                    : 0u;
            const unsigned int end = cmd.IdxOffset + cmd.ElemCount;
            for (unsigned int i = cmd.IdxOffset; i + 5 < end;) {
                const ImDrawIdx* idx = list->IdxBuffer.Data + i;
                if (idx[0] != idx[3] || idx[2] != idx[4]) {
                    i += 3;
                    continue;
                }
                i += 6;
                if (idx[0] >= max_vtx || idx[1] >= max_vtx || idx[2] >= max_vtx || idx[5] >= max_vtx)
                    continue;
                const ImDrawVert& v0 = vtx[idx[0]];
                const ImDrawVert& v1 = vtx[idx[1]];
                const ImDrawVert& v2 = vtx[idx[2]];
                const ImDrawVert& v3 = vtx[idx[5]];
                // Solid white-pixel quads share one UV coordinate across all four vertices.
                if (std::fabs(v1.uv.x - v0.uv.x) > 1e-6f || std::fabs(v2.uv.x - v0.uv.x) > 1e-6f ||
                    std::fabs(v3.uv.x - v0.uv.x) > 1e-6f || std::fabs(v1.uv.y - v0.uv.y) > 1e-6f ||
                    std::fabs(v2.uv.y - v0.uv.y) > 1e-6f || std::fabs(v3.uv.y - v0.uv.y) > 1e-6f)
                    continue;
                if (v1.col != v0.col || v2.col != v0.col || v3.col != v0.col) continue;
                const float x0 = std::max(std::min({v0.pos.x, v1.pos.x, v2.pos.x, v3.pos.x}), cmd.ClipRect.x);
                const float x1 = std::min(std::max({v0.pos.x, v1.pos.x, v2.pos.x, v3.pos.x}), cmd.ClipRect.z);
                const float y0 = std::max(std::min({v0.pos.y, v1.pos.y, v2.pos.y, v3.pos.y}), cmd.ClipRect.y);
                const float y1 = std::min(std::max({v0.pos.y, v1.pos.y, v2.pos.y, v3.pos.y}), cmd.ClipRect.w);
                if (x1 <= x0 || y1 <= y0) continue;
                if (x0 < region.Min.x - 1.0f || x1 > region.Max.x + 1.0f ||
                    y0 < region.Min.y - 1.0f || y1 > region.Max.y + 1.0f)
                    continue;
                const float w = x1 - x0;
                const float h = y1 - y0;
                if (w < 24.0f || h >= max_bar_h) continue;
                const ImU32 col = v0.col;
                const bool is_load_bar =
                    (col == look.accent || col == sternbild::col::bronze) && h >= 4.0f && h <= 10.0f;
                const bool is_recompute_bar =
                    col == sternbild::col::status_wait && h >= 2.0f && h <= 6.0f;
                const bool is_widget_bar =
                    col == histogram_col && h >= 10.0f && h <= 32.0f;
                if (is_load_bar || is_recompute_bar || is_widget_bar)
                    y_bands.emplace_back(y0, y1);
            }
        }
        std::sort(y_bands.begin(), y_bands.end());
        float band_end = -1e9f;
        bool have_band = false;
        for (const auto& band : y_bands) {
            if (!have_band || band.first > band_end + 8.0f) {
                ++total_bars;
                band_end = band.second;
                have_band = true;
            } else {
                band_end = std::max(band_end, band.second);
            }
        }
    }
    return total_bars;
}

}  // namespace

TEST_CASE("draw: one loading bar per view across launch, data wait, scan, refine, reconnect, and error") {
    // Reason-line formatting for run stages placed in the loading surface.
    {
        ViewLoading::PanelRunStage rs;
        rs.stage = {caliper::LoadStageId::python, "Starting model process"};
        rs.elapsed_s = 2.2;
        rs.active_run = true;
        CHECK(format_panel_run_reason(rs) == "Starting model process \xC2\xB7 2.2 s");

        rs.elapsed_s = 59.94;
        CHECK(format_panel_run_reason(rs) == "Starting model process \xC2\xB7 59.9 s");

        rs.elapsed_s = 59.96;
        CHECK(format_panel_run_reason(rs) == "Starting model process \xC2\xB7 1m 00s");

        rs.stage = {caliper::LoadStageId::model, "Loading weights", caliper::LoadUnits{1, 3}};
        rs.elapsed_s = 65.0;
        CHECK(format_panel_run_reason(rs) == "Loading weights, 1 of 3 \xC2\xB7 1m 05s");

        rs.stage = {caliper::LoadStageId::data, "Attribution batches (10/20)", caliper::LoadUnits{10, 20}};
        rs.elapsed_s = 3.5;
        CHECK(format_panel_run_reason(rs) == "Attribution batches (10/20) \xC2\xB7 3.5 s");

        rs.stage = {caliper::LoadStageId::data, "Working", {}, "Custom detail"};
        rs.elapsed_s = -1.0;
        CHECK(format_panel_run_reason(rs) == "Custom detail");
    }

    HeadlessDrawUi ui(640.0f, 400.0f);
    const bool has_house_fonts = sternbild::fonts().ok();
    const std::string expected_launch_reason = has_house_fonts
        ? std::string("Starting model process \xC2\xB7 2.2 s")
        : std::string("Starting model process");

    auto make_launch_progress = [](bool translucent) {
        PanelProgress p;
        p.active = true;
        p.stage = "starting";
        p.label = "Starting model process";
        p.elapsed_s = 2.2;
        p.translucent = translucent;
        return p;
    };

    auto draw_panel = [&](BlueprintPanelView& view) {
        BlueprintPanelFrame frame;
        ui.frame([&](const ImRect& area) {
            ImGui::PushID(view.data.id.c_str());
            frame = draw_blueprint_panel(view, area, ui.look, *ui.textures);
            ImGui::PopID();
        });
        return frame;
    };

    auto make_ready_series = [](const char* id) {
        BlueprintPanelView view;
        view.data.id = id;
        view.data.title = "Loss";
        view.data.primitive = blueprint::Primitive::series;
        SeriesLine line;
        line.name = "loss";
        line.x = {0.0, 1.0, 2.0};
        line.y = {2.0, 1.0, 0.5};
        view.data.series.lines.push_back(line);
        return view;
    };

    // 1. Launch: Primitive::ui (translucent and opaque), Primitive::series (pending gate,
    //    unavailable pre-attach gate, and waiting state), and Primitive::scene (incomplete feed).
    {
        caliper_ui::UiPanelHost host;
        host.set_piece("launch_ui", "launch_ui", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.text("Ready")
    end,
}
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
        caliper_ui::UiFrameInput input;
        input.panel_id = "ui_launch";
        input.bound_sources = {{"loss", "loss", caliper::SourceState::pending, {}}};

        for (const bool translucent : {true, false}) {
            CAPTURE(translucent);
            BlueprintPanelView view;
            view.data.id = translucent ? "ui_launch_t" : "ui_launch_o";
            view.data.title = "Class Separation";
            view.data.primitive = blueprint::Primitive::ui;
            view.progress = make_launch_progress(translucent);
            view.ui = [&](const ImRect& area, const BlueprintLook& look) {
                ++input.frame;
                input.width = area.GetWidth();
                input.height = area.GetHeight();
                host.draw(area.Min, area.Max, input, blueprint_to_ui_look(look));
                return true;
            };
            const BlueprintPanelFrame frame = draw_panel(view);
            const ImDrawData* dd = ImGui::GetDrawData();
            CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 1);
            const std::string text = extract_text_in_rect(dd, frame.content, ui.look);
            CHECK(text.find("View Loading") != std::string::npos);
            CHECK(text.find(expected_launch_reason) != std::string::npos);
            CHECK(text.find("2.2s") == std::string::npos);
            CHECK(text.find('(') == std::string::npos);
        }
    }
    {
        // Stock series with pending source_gate during launch.
        BlueprintPanelView view = make_ready_series("series_launch_pending");
        view.source_gate.total = 2;
        view.source_gate.ready = 0;
        view.source_gate.missing = "loss";
        view.source_gate.sources = {{"loss", caliper::SourceState::pending},
                                    {"acc", caliper::SourceState::pending}};
        view.progress = make_launch_progress(true);
        const BlueprintPanelFrame frame = draw_panel(view);
        const ImDrawData* dd = ImGui::GetDrawData();
        CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 1);
        const std::string text = extract_text_in_rect(dd, frame.content, ui.look);
        CHECK(text.find("View Loading") != std::string::npos);
        CHECK(text.find(expected_launch_reason) != std::string::npos);
        CHECK(text.find("2.2s") == std::string::npos);
        CHECK(text.find('(') == std::string::npos);
    }
    {
        // Stock series with unavailable pre-attach source_gate and PanelStateKind::offline
        // (matching prepare_panel on kResolveUnavailable) during active launch.
        BlueprintPanelView view = make_ready_series("series_launch_preattach");
        view.data.state = {PanelStateKind::offline, "Source offline", "loss"};
        view.source_gate.total = 1;
        view.source_gate.ready = 0;
        view.source_gate.unavailable = true;
        view.source_gate.fault = false;
        view.source_gate.missing = "loss";
        view.source_gate.sources = {{"loss", caliper::SourceState::unavailable}};
        view.progress = make_launch_progress(false);
        const ViewLoading::Reports before = ViewLoading::reports();
        const BlueprintPanelFrame frame = draw_panel(view);
        CHECK(ViewLoading::reports().waits == before.waits + 1);
        const ImDrawData* dd = ImGui::GetDrawData();
        CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 1);
        const std::string text = extract_text_in_rect(dd, frame.content, ui.look);
        CHECK(text.find("View Loading") != std::string::npos);
        CHECK(text.find(expected_launch_reason) != std::string::npos);
        CHECK(text.find("2.2s") == std::string::npos);
        CHECK(text.find('(') == std::string::npos);
    }
    {
        // Stock series in PanelStateKind::waiting during active launch.
        BlueprintPanelView view = make_ready_series("series_launch_waiting");
        view.data.state = {PanelStateKind::waiting, "Waiting for the first frame", ""};
        view.progress = make_launch_progress(true);
        const BlueprintPanelFrame frame = draw_panel(view);
        const ImDrawData* dd = ImGui::GetDrawData();
        CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 1);
        const std::string text = extract_text_in_rect(dd, frame.content, ui.look);
        CHECK(text.find("View Loading") != std::string::npos);
        CHECK(text.find(expected_launch_reason) != std::string::npos);
        CHECK(text.find("2.2s") == std::string::npos);
        CHECK(text.find('(') == std::string::npos);
    }
    {
        // Primitive::scene with incomplete feed calling draw_ui_loading_state during launch.
        for (const bool translucent : {false, true}) {
            CAPTURE(translucent);
            BlueprintPanelView view;
            view.data.id = translucent ? "scene_launch_t" : "scene_launch_o";
            view.data.title = "World";
            view.data.primitive = blueprint::Primitive::scene;
            view.progress = make_launch_progress(translucent);
            view.scene = [&](const ImRect& area) {
                caliper::SourceGate gate;
                gate.total = 2;
                gate.ready = 0;
                gate.missing = "mesh";
                gate.sources = {{"mesh", caliper::SourceState::pending},
                                {"colors", caliper::SourceState::pending}};
                caliper_ui::draw_ui_loading_state(area.Min, area.Max, gate, blueprint_to_ui_look(ui.look));
                return true;
            };
            const BlueprintPanelFrame frame = draw_panel(view);
            const ImDrawData* dd = ImGui::GetDrawData();
            CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 1);
            const std::string text = extract_text_in_rect(dd, frame.content, ui.look);
            CHECK(text.find("View Loading") != std::string::npos);
            CHECK(text.find(expected_launch_reason) != std::string::npos);
            CHECK(text.find("2.2s") == std::string::npos);
            CHECK(text.find('(') == std::string::npos);
        }
    }
    {
        // ViewLoading::project() == true suppresses panel bars and observes the launch stage and gate.
        for (const int mode : {0, 1, 2}) {
            CAPTURE(mode);
            std::optional<caliper::LoadStage> observed;
            bool has_gate = false;
            BlueprintPanelFrame frame;
            ui.frame([&](const ImRect& area) {
                ViewLoading project(true, true);
                if (mode == 0) {
                    BlueprintPanelView view;
                    view.data.id = "proj_ui";
                    view.data.primitive = blueprint::Primitive::ui;
                    view.progress = make_launch_progress(true);
                    view.ui = [&](const ImRect& content_rect, const BlueprintLook& look) {
                        caliper::SourceGate gate;
                        gate.total = 1;
                        gate.missing = "loss";
                        gate.sources = {{"loss", caliper::SourceState::pending}};
                        const caliper::LoadStage waiting{caliper::LoadStageId::frame, "Waiting for the first frame"};
                        caliper_ui::draw_ui_loading_state(
                            content_rect.Min, content_rect.Max, gate, blueprint_to_ui_look(look), &waiting);
                        return true;
                    };
                    ImGui::PushID(view.data.id.c_str());
                    frame = draw_blueprint_panel(view, area, ui.look, *ui.textures);
                    ImGui::PopID();
                } else {
                    BlueprintPanelView view = make_ready_series(mode == 1 ? "proj_series_pending" : "proj_series_pre");
                    if (mode == 2) view.data.state = {PanelStateKind::offline, "Source offline", "loss"};
                    view.source_gate.total = 1;
                    view.source_gate.missing = "loss";
                    view.source_gate.unavailable = (mode == 2);
                    view.source_gate.sources = {
                        {"loss", mode == 2 ? caliper::SourceState::unavailable : caliper::SourceState::pending}};
                    view.progress = make_launch_progress(false);
                    ImGui::PushID(view.data.id.c_str());
                    frame = draw_blueprint_panel(view, area, ui.look, *ui.textures);
                    ImGui::PopID();
                }
                has_gate = (project.gate() != nullptr);
                observed = project.stage();
            });
            CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), frame.content, ui.look) == 0);
            CHECK(has_gate);
            REQUIRE(observed.has_value());
            CHECK(observed->id == caliper::LoadStageId::python);
            CHECK(observed->label == "Starting model process");
        }
        // Without an active launch stage, an unavailable gate keeps project.gate() == nullptr.
        {
            bool has_gate = true;
            std::optional<caliper::LoadStage> observed;
            BlueprintPanelFrame frame;
            ui.frame([&](const ImRect& area) {
                ViewLoading project(true, true);
                BlueprintPanelView view = make_ready_series("proj_series_offline_no_launch");
                view.data.state = {PanelStateKind::offline, "Source offline", "loss"};
                view.source_gate.total = 1;
                view.source_gate.missing = "loss";
                view.source_gate.unavailable = true;
                view.source_gate.sources = {{"loss", caliper::SourceState::unavailable}};
                PanelProgress first_frame;
                first_frame.active = true;
                first_frame.label = "Rendering first frame";
                view.progress = first_frame;
                ImGui::PushID(view.data.id.c_str());
                frame = draw_blueprint_panel(view, area, ui.look, *ui.textures);
                ImGui::PopID();
                has_gate = (project.gate() != nullptr);
                observed = project.stage();
            });
            CHECK_FALSE(has_gate);
            CHECK_FALSE(observed.has_value());
            CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), frame.content, ui.look) == 0);
            CHECK(extract_text_in_rect(ImGui::GetDrawData(), frame.content, ui.look).find("Waiting for Data") !=
                  std::string::npos);
        }
    }

    // 2. Data wait (ready = 1, total = 3, pending) across ui, series, and scene.
    {
        caliper::SourceGate partial;
        partial.ready = 1;
        partial.total = 3;
        partial.missing = "b";
        partial.sources = {{"a", caliper::SourceState::ready},
                           {"b", caliper::SourceState::pending},
                           {"c", caliper::SourceState::pending}};

        {
            caliper_ui::UiPanelHost host;
            host.set_piece("wait_ui", "wait_ui", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.text("Ready")
    end,
}
)luau");
            REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
            caliper_ui::UiFrameInput input;
            input.panel_id = "ui_wait";
            input.bound_sources = {{"a", "a", caliper::SourceState::ready, 1},
                                   {"b", "b", caliper::SourceState::pending, {}},
                                   {"c", "c", caliper::SourceState::pending, {}}};
            BlueprintPanelView view;
            view.data.id = "ui_data_wait";
            view.data.primitive = blueprint::Primitive::ui;
            view.ui = [&](const ImRect& area, const BlueprintLook& look) {
                ++input.frame;
                input.width = area.GetWidth();
                input.height = area.GetHeight();
                host.draw(area.Min, area.Max, input, blueprint_to_ui_look(look));
                return true;
            };
            const BlueprintPanelFrame frame = draw_panel(view);
            const ImDrawData* dd = ImGui::GetDrawData();
            CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 1);
            CHECK(extract_text_in_rect(dd, frame.content, ui.look).find("Receiving sources, 1 of 3") !=
                  std::string::npos);

            view.progress = make_launch_progress(true);
            const BlueprintPanelFrame frame_with_prog = draw_panel(view);
            CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), frame_with_prog.content, ui.look) == 1);
        }
        {
            BlueprintPanelView view = make_ready_series("series_data_wait");
            view.source_gate = partial;
            const BlueprintPanelFrame frame = draw_panel(view);
            CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), frame.content, ui.look) == 1);
        }
        {
            BlueprintPanelView view;
            view.data.id = "scene_data_wait";
            view.data.primitive = blueprint::Primitive::scene;
            view.scene = [&](const ImRect& area) {
                caliper_ui::draw_ui_loading_state(area.Min, area.Max, partial, blueprint_to_ui_look(ui.look));
                return true;
            };
            const BlueprintPanelFrame frame = draw_panel(view);
            CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), frame.content, ui.look) == 1);
        }
    }

    // 3. Scan: initial scan (!kept_last_good_frame) and held-frame scan (draw_ui_recompute_bar)
    //    while PanelProgress is simultaneously active.
    {
        caliper_ui::UiPanelHost host;
        host.set_piece("scan_ui", "scan_ui", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local done = state_typed.int("done", 0)
        local total = state_typed.int("total", 4)
        ui.scan_progress(done, total)
        ui.text("Scanned")
    end,
}
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

        caliper_ui::UiFrameInput input;
        input.panel_id = "ui_scan";
        input.step = 10;
        input.cursor.step = 10;
        input.cursor.latest = 10;
        input.cursor.live = true;
        input.bound_sources = {{"src", "src", caliper::SourceState::ready, 10}};
        caliper_ui::UiPanelDrawOutput last_out;

        BlueprintPanelView view;
        view.data.id = "ui_scan_panel";
        view.data.primitive = blueprint::Primitive::ui;
        view.ui = [&](const ImRect& area, const BlueprintLook& look) {
            ++input.frame;
            input.width = area.GetWidth();
            input.height = area.GetHeight();
            last_out = host.draw(area.Min, area.Max, input, blueprint_to_ui_look(look));
            return true;
        };

        // Initial scan before any complete frame exists.
        input.states = {{"done", 1}, {"total", 4}};
        view.progress = make_launch_progress(true);
        const BlueprintPanelFrame initial_scan = draw_panel(view);
        CHECK(last_out.loading);
        CHECK_FALSE(last_out.kept_last_good_frame);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), initial_scan.content, ui.look) == 1);

        // Complete frame settles last_good_frame with 0 bars.
        input.states = {{"done", 4}, {"total", 4}};
        view.progress.reset();
        BlueprintPanelFrame settled;
        do {
            settled = draw_panel(view);
            REQUIRE_MESSAGE(last_out.error.ok(), last_out.error.message);
        } while (last_out.loading);
        REQUIRE_FALSE(last_out.loading);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), settled.content, ui.look) == 0);

        // Held-frame scan keeps last_good_frame and draws draw_ui_recompute_bar (1 bar only).
        input.states = {{"done", 2}, {"total", 4}};
        view.progress = make_launch_progress(true);
        const BlueprintPanelFrame held_scan = draw_panel(view);
        CHECK(last_out.loading);
        CHECK(last_out.kept_last_good_frame);
        CHECK(last_out.held_mark);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), held_scan.content, ui.look) == 1);
    }

    // 4. Refine: live Primitive::ui calling ui.progress_bar AND stock Primitive::series with
    //    translucent PanelProgress.
    {
        caliper_ui::UiPanelHost host;
        host.set_piece("refine_ui", "refine_ui", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.progress_bar(0.5, "Refining 2/2...")
    end,
}
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

        caliper_ui::UiFrameInput input;
        input.panel_id = "ui_refine";
        caliper_ui::UiPanelDrawOutput last_out;

        PanelProgress refine_prog;
        refine_prog.active = true;
        refine_prog.translucent = true;
        refine_prog.stage = "running";
        refine_prog.label = "Refining 2/2";
        refine_prog.done = 1;
        refine_prog.total = 2;

        BlueprintPanelView view;
        view.data.id = "ui_refine_panel";
        view.data.primitive = blueprint::Primitive::ui;
        view.progress = refine_prog;
        view.ui = [&](const ImRect& area, const BlueprintLook& look) {
            ++input.frame;
            input.width = area.GetWidth();
            input.height = area.GetHeight();
            last_out = host.draw(area.Min, area.Max, input, blueprint_to_ui_look(look));
            return true;
        };
        BlueprintPanelFrame frame;
        do {
            frame = draw_panel(view);
            CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), frame.content, ui.look) == 1);
            REQUIRE_MESSAGE(last_out.error.ok(), last_out.error.message);
        } while (last_out.loading);
        CHECK_FALSE(last_out.loading);
        const bool has_bar_widget = std::any_of(last_out.widgets.begin(), last_out.widgets.end(), [](const auto& w) {
            return w.kind == "progress_bar" && w.label == "Refining 2/2...";
        });
        CHECK(has_bar_widget);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), frame.content, ui.look) == 1);
    }
    {
        // UiPanelHost::Mode::Live runs ImGuiUiBackend::progress_bar on a worker thread off the
        // display thread; both launch before first frame and published ui.progress_bar with active
        // PanelProgress must render 1 loading bar.
        caliper_ui::UiPanelHost live_host(caliper_ui::UiPanelHost::Mode::Live);
        live_host.set_piece("live_refine_ui", "live_refine_ui", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.progress_bar(0.5, "Live refine 1/2")
    end,
}
)luau");

        caliper_ui::UiFrameInput input;
        input.panel_id = "ui_live_refine";
        caliper_ui::UiPanelDrawOutput last_out;

        BlueprintPanelView view;
        view.data.id = "ui_live_panel";
        view.data.title = "Live Panel";
        view.data.primitive = blueprint::Primitive::ui;
        view.progress = make_launch_progress(true);
        view.ui = [&](const ImRect& area, const BlueprintLook& look) {
            ++input.frame;
            input.width = area.GetWidth();
            input.height = area.GetHeight();
            last_out = live_host.draw(area.Min, area.Max, input, blueprint_to_ui_look(look));
            return true;
        };

        // Pre-attach (unavailable) and pending launch before first frame: 1 loading bar each.
        for (const caliper::SourceState src_state :
             {caliper::SourceState::unavailable, caliper::SourceState::pending}) {
            CAPTURE(static_cast<int>(src_state));
            input.bound_sources = {{"loss", "loss", src_state, {}}};
            const BlueprintPanelFrame launch_frame = draw_panel(view);
            const ImDrawData* dd = ImGui::GetDrawData();
            CHECK((src_state == caliper::SourceState::unavailable ? last_out.empty_state : last_out.loading));
            CHECK(count_loading_bars_in_rect(dd, launch_frame.content, ui.look) == 1);
            const std::string text = extract_text_in_rect(dd, launch_frame.content, ui.look);
            CHECK(text.find("View Loading") != std::string::npos);
            CHECK(text.find(expected_launch_reason) != std::string::npos);
            CHECK(text.find("2.2s") == std::string::npos);
            CHECK(text.find('(') == std::string::npos);
        }

        // Source becomes ready; wait for the worker thread to publish ui.progress_bar while
        // non-error PanelProgress remains active.
        input.step = 1;
        input.cursor.step = 1;
        input.cursor.latest = 1;
        input.cursor.live = true;
        input.bound_sources = {{"loss", "loss", caliper::SourceState::ready, 1}};
        PanelProgress live_refine_prog;
        live_refine_prog.active = true;
        live_refine_prog.translucent = true;
        live_refine_prog.stage = "running";
        live_refine_prog.label = "Refining 1/2";
        live_refine_prog.done = 1;
        live_refine_prog.total = 2;
        view.progress = live_refine_prog;

        do {
            const auto live_frame = draw_panel(view);
            REQUIRE_MESSAGE(last_out.error.ok(), last_out.error.message);
            CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), live_frame.content, ui.look) == 1);
        } while (last_out.loading || last_out.frames == 0);
        const bool has_live_bar_widget =
            std::any_of(last_out.widgets.begin(), last_out.widgets.end(), [](const auto& w) {
                return w.kind == "progress_bar" && w.label == "Live refine 1/2";
            });
        CHECK(has_live_bar_widget);

        // Opaque non-error PanelProgress over the published Mode::Live frame still renders 1 bar.
        live_refine_prog.translucent = false;
        view.progress = live_refine_prog;
        const BlueprintPanelFrame opaque_live_frame = draw_panel(view);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), opaque_live_frame.content, ui.look) == 1);
    }
    {
        BlueprintPanelView view = make_ready_series("series_refine");
        // Warm up stock panel_series@1 so its first-frame atlas is ready.
        const BlueprintPanelFrame warmed = draw_panel(view);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), warmed.content, ui.look) == 0);

        PanelProgress prog;
        prog.active = true;
        prog.translucent = true;
        prog.stage = "running";
        prog.label = "Refining 1/2";
        prog.done = 1;
        prog.total = 2;
        view.progress = prog;
        const BlueprintPanelFrame frame = draw_panel(view);
        const ImDrawData* dd = ImGui::GetDrawData();
        CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 1);
        CHECK(extract_text_in_rect(dd, frame.content, ui.look).find("Refining 1/2") != std::string::npos);
    }

    // 5. Reconnect: waiting on pending sources (1 bar) and holding last good live frame (0 overlay bars).
    {
        caliper_ui::UiPanelHost host;
        host.set_piece("reconnect_ui", "reconnect_ui", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.text("Live stream")
    end,
}
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

        caliper_ui::UiFrameInput input;
        input.panel_id = "ui_reconnect";
        input.bound_sources = {{"stream", "stream", caliper::SourceState::pending, {}}};
        caliper_ui::UiPanelDrawOutput last_out;

        BlueprintPanelView view;
        view.data.id = "ui_reconnect_panel";
        view.data.primitive = blueprint::Primitive::ui;
        view.ui = [&](const ImRect& area, const BlueprintLook& look) {
            ++input.frame;
            input.width = area.GetWidth();
            input.height = area.GetHeight();
            last_out = host.draw(area.Min, area.Max, input, blueprint_to_ui_look(look));
            return true;
        };

        // Waiting on pending source during reconnect without and with PanelProgress.
        const BlueprintPanelFrame waiting_no_prog = draw_panel(view);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), waiting_no_prog.content, ui.look) == 1);
        view.progress = make_launch_progress(true);
        const BlueprintPanelFrame waiting_with_prog = draw_panel(view);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), waiting_with_prog.content, ui.look) == 1);

        // Settle a complete frame at step 5.
        view.progress.reset();
        input.step = 5;
        input.cursor.step = 5;
        input.cursor.latest = 5;
        input.cursor.live = true;
        input.bound_sources = {{"stream", "stream", caliper::SourceState::ready, 5}};
        do {
            draw_panel(view);
            REQUIRE_MESSAGE(last_out.error.ok(), last_out.error.message);
        } while (last_out.loading);
        REQUIRE_FALSE(last_out.loading);

        // Source becomes pending during reconnect while holding the last good frame and PanelProgress is active.
        input.bound_sources = {{"stream", "stream", caliper::SourceState::pending, {}}};
        view.progress = make_launch_progress(true);
        const BlueprintPanelFrame held_reconnect = draw_panel(view);
        CHECK(last_out.kept_last_good_frame);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), held_reconnect.content, ui.look) == 0);
    }
    {
        BlueprintPanelView view = make_ready_series("series_reconnect");
        view.source_gate.total = 1;
        view.source_gate.ready = 0;
        view.source_gate.missing = "stream";
        view.source_gate.sources = {{"stream", caliper::SourceState::pending}};
        const BlueprintPanelFrame without_prog = draw_panel(view);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), without_prog.content, ui.look) == 1);
        view.progress = make_launch_progress(true);
        const BlueprintPanelFrame with_prog = draw_panel(view);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), with_prog.content, ui.look) == 1);
    }

    // 6. Error and foreign review: 0 loading bars, error text keeps its place, and non-error
    //    progress overlays never float over error or foreign-review cards.
    {
        PanelProgress err;
        err.active = true;
        err.error = true;
        err.translucent = true;
        err.stage = "error";
        err.label = "Update failed";
        err.detail = "Worker crashed";

        BlueprintPanelView series_err = make_ready_series("series_error_overlay");
        draw_panel(series_err);
        series_err.progress = err;
        const BlueprintPanelFrame sf = draw_panel(series_err);
        CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), sf.content, ui.look) == 0);
        const std::string stext = extract_text_in_rect(ImGui::GetDrawData(), sf.content, ui.look);
        CHECK(stext.find("Update failed") != std::string::npos);
        CHECK(stext.find("Worker crashed") != std::string::npos);

        for (const bool translucent : {true, false}) {
            CAPTURE(translucent);
            caliper_ui::UiPanelHost ok_host;
            ok_host.set_piece("ui_err_overlay", "ui_err_overlay", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.text("Ready")
    end,
}
)luau");
            REQUIRE_MESSAGE(ok_host.diagnostic().ok(), ok_host.diagnostic().message);
            caliper_ui::UiFrameInput input;
            input.panel_id = "ui_err_ov";
            BlueprintPanelView ui_err;
            ui_err.data.id = translucent ? "ui_err_ov_t" : "ui_err_ov_o";
            ui_err.data.primitive = blueprint::Primitive::ui;
            PanelProgress p = err;
            p.translucent = translucent;
            ui_err.progress = p;
            ui_err.ui = [&](const ImRect& area, const BlueprintLook& look) {
                ++input.frame;
                input.width = area.GetWidth();
                input.height = area.GetHeight();
                ok_host.draw(area.Min, area.Max, input, blueprint_to_ui_look(look));
                return true;
            };
            const BlueprintPanelFrame uf = draw_panel(ui_err);
            CHECK(count_loading_bars_in_rect(ImGui::GetDrawData(), uf.content, ui.look) == 0);
            const std::string utext = extract_text_in_rect(ImGui::GetDrawData(), uf.content, ui.look);
            CHECK(utext.find("Update failed") != std::string::npos);
            CHECK(utext.find("Worker crashed") != std::string::npos);
        }
    }
    {
        // UiPanelHost compile error card with non-error PanelProgress active.
        caliper_ui::UiPanelHost broken_host;
        broken_host.set_piece("broken_ui", "broken_ui", "return {{{");
        CHECK_FALSE(broken_host.diagnostic().ok());
        caliper_ui::UiFrameInput input;
        input.panel_id = "ui_broken";
        for (const bool translucent : {true, false}) {
            CAPTURE(translucent);
            BlueprintPanelView view;
            view.data.id = translucent ? "ui_broken_t" : "ui_broken_o";
            view.data.primitive = blueprint::Primitive::ui;
            view.progress = make_launch_progress(translucent);
            view.ui = [&](const ImRect& area, const BlueprintLook& look) {
                ++input.frame;
                input.width = area.GetWidth();
                input.height = area.GetHeight();
                broken_host.draw(area.Min, area.Max, input, blueprint_to_ui_look(look));
                return true;
            };
            const BlueprintPanelFrame frame = draw_panel(view);
            const ImDrawData* dd = ImGui::GetDrawData();
            CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 0);
            const std::string text = extract_text_in_rect(dd, frame.content, ui.look);
            CHECK(text.find("UI piece error") != std::string::npos);
            CHECK(text.find("Starting model process") == std::string::npos);
        }
    }
    {
        // UiPanelHost foreign review card with non-error PanelProgress active.
        caliper_ui::UiPanelHost review_host;
        caliper_ui::UiForeignReviewInfo info;
        info.program_id = "foreign_piece";
        info.origin = "external blueprint";
        info.allow_approve = false;
        review_host.set_foreign_review(std::move(info));
        caliper_ui::UiFrameInput input;
        input.panel_id = "ui_foreign";
        BlueprintPanelView view;
        view.data.id = "ui_foreign_review";
        view.data.primitive = blueprint::Primitive::ui;
        view.progress = make_launch_progress(true);
        view.ui = [&](const ImRect& area, const BlueprintLook& look) {
            ++input.frame;
            input.width = area.GetWidth();
            input.height = area.GetHeight();
            review_host.draw(area.Min, area.Max, input, blueprint_to_ui_look(look));
            return true;
        };
        const BlueprintPanelFrame frame = draw_panel(view);
        const ImDrawData* dd = ImGui::GetDrawData();
        CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 0);
        const std::string text = extract_text_in_rect(dd, frame.content, ui.look);
        CHECK(text.find("Foreign piece requires review") != std::string::npos);
        CHECK(text.find("Starting model process") == std::string::npos);
    }
    {
        // PanelStateKind::error, query_error, mismatch, and too_large keep their error text
        // with 0 loading bars even when non-error PanelProgress (opaque or translucent) is active.
        struct ErrorCase {
            PanelStateKind kind;
            const char* id;
            const char* label;
            const char* detail;
        };
        const ErrorCase cases[] = {
            {PanelStateKind::error, "series_panel_error", "Resolution failed", "source broken"},
            {PanelStateKind::query_error, "series_panel_query_error", "Query error", "timeout"},
            {PanelStateKind::mismatch, "series_panel_mismatch", "Transform error", "bad rank"},
            {PanelStateKind::too_large, "series_panel_too_large", "Data too large", "100M rows"},
        };
        for (const ErrorCase& ec : cases) {
            CAPTURE(ec.id);
            for (const int mode : {0, 1, 2}) {
                CAPTURE(mode);
                BlueprintPanelView view = make_ready_series(ec.id);
                view.data.state = {ec.kind, ec.label, ec.detail};
                if (mode == 1) view.progress = make_launch_progress(false);
                else if (mode == 2) view.progress = make_launch_progress(true);
                const BlueprintPanelFrame frame = draw_panel(view);
                const ImDrawData* dd = ImGui::GetDrawData();
                CHECK(count_loading_bars_in_rect(dd, frame.content, ui.look) == 0);
                const std::string text = extract_text_in_rect(dd, frame.content, ui.look);
                CHECK(text.find(ec.label) != std::string::npos);
                CHECK(text.find(ec.detail) != std::string::npos);
                CHECK(text.find("Starting model process") == std::string::npos);
            }
        }

        // An incomplete source_gate (such as kResolveWaiting fallback to PanelStateKind::error)
        // still receives panel_run_stage inside draw_ui_loading_state.
        BlueprintPanelView waiting_err = make_ready_series("series_resolve_waiting");
        waiting_err.data.state = {PanelStateKind::error, "Data error", "resolve.waiting"};
        waiting_err.source_gate.total = 1;
        waiting_err.source_gate.ready = 0;
        waiting_err.source_gate.missing = "loss";
        waiting_err.source_gate.sources = {{"loss", caliper::SourceState::pending}};
        waiting_err.progress = make_launch_progress(false);
        const BlueprintPanelFrame wf = draw_panel(waiting_err);
        const ImDrawData* wdd = ImGui::GetDrawData();
        CHECK(count_loading_bars_in_rect(wdd, wf.content, ui.look) == 1);
        const std::string wtext = extract_text_in_rect(wdd, wf.content, ui.look);
        CHECK(wtext.find("View Loading") != std::string::npos);
        CHECK(wtext.find(expected_launch_reason) != std::string::npos);
    }
}

TEST_SUITE("gpu") {

TEST_CASE("draw: a waiting panel shows its progress overlay and error state") {
    if (!canvas()) return;
    BlueprintOffscreen* c = canvas();
    const blueprint::Blueprint s = one_panel(kMetrics, "primitive = \"text\"\ntitle = \"Attribution Graph\"\n"
                                             "options = { text = \"The trace is not available.\" }");
    // Determinate bar fills proportional bronze pixels inside the content area.
    {
        BlueprintPanelView view;
        view.data = prepare_panel(s, s.panels[0], data({}, blueprint::Primitive::text));
        PanelProgress p;
        p.active = true;
        p.stage = "attribution";
        p.label = "Attribution batches (10/20)";
        p.done = 10;
        p.total = 20;
        p.elapsed_s = 3.5;
        view.progress = p;
        BlueprintPanelFrame frame;
        const Image img = render(640, 400, [&](const ImRect& area) {
            frame = draw_blueprint_panel(view, area, c->look(), c->textures());
        });
        const int x0 = (int)frame.content.Min.x, y0 = (int)frame.content.Min.y;
        const int x1 = (int)frame.content.Max.x, y1 = (int)frame.content.Max.y;
        CHECK(img.count(near(c->look().accent, 4), x0, y0, x1, y1).n > 200);
        CHECK(img.count(bright, x0, y0, x1, y1).n > 50);
    }
    // An opaque first-frame card holds the project. A terminal source error releases it.
    {
        BlueprintPanelView view;
        view.data.id = "world";
        view.data.primitive = blueprint::Primitive::scene;
        PanelProgress first_frame;
        first_frame.active = true;
        first_frame.label = "Rendering first frame";
        view.progress = first_frame;
        for (const bool unavailable : {false, true}) {
            view.scene = [unavailable](const ImRect& area) {
                if (unavailable) {
                    caliper::SourceGate gate;
                    gate.total = 1;
                    gate.unavailable = true;
                    caliper_ui::draw_ui_loading_state(area.Min, area.Max, gate, caliper_ui::sternbild_ui_look());
                }
                return true;
            };
            render(640, 400, [&](const ImRect& area) {
                ViewLoading project(true);
                draw_blueprint_panel(view, area, c->look(), c->textures());
                CHECK((project.gate() != nullptr) == !unavailable);
            });
        }
        view.data.state = {PanelStateKind::offline, "Source offline", "world"};
        render(640, 400, [&](const ImRect& area) {
            ViewLoading project(true);
            draw_blueprint_panel(view, area, c->look(), c->textures());
            CHECK_FALSE(project.gate());
        });
    }
    // A standalone held gate observes the stage without drawing another card.
    {
        BlueprintPanelView view;
        view.data.id = "held";
        view.data.primitive = blueprint::Primitive::scene;
        int loading_vertices = -1;
        view.scene = [&loading_vertices](const ImRect& area) {
            caliper::SourceGate gate;
            gate.total = 1;
            gate.missing = "next";
            gate.sources["next"] = caliper::SourceState::pending;
            auto* dl = ImGui::GetWindowDrawList();
            const int before = dl->VtxBuffer.Size;
            caliper_ui::draw_ui_loading_state(area.Min, area.Max, gate, caliper_ui::sternbild_ui_look(), nullptr, true);
            loading_vertices = dl->VtxBuffer.Size - before;
            return true;
        };
        render(640, 400, [&](const ImRect& area) {
            ViewLoading loading(true);
            const ViewLoading::Reports before = ViewLoading::reports();
            draw_blueprint_panel(view, area, c->look(), c->textures());
            CHECK(ViewLoading::reports().holds > before.holds);
            CHECK(ViewLoading::reports().waits == before.waits);
            CHECK(loading_vertices == 0);
        });
    }
    // Indeterminate bar animates a bronze segment even without counts.
    {
        BlueprintPanelView view;
        view.data = prepare_panel(s, s.panels[0], data({}, blueprint::Primitive::text));
        PanelProgress p;
        p.active = true;
        p.stage = "weights";
        p.label = "Loading model weights (stage 1/3)";
        p.elapsed_s = 1.2;
        view.progress = p;
        BlueprintPanelFrame frame;
        const Image img = render(640, 400, [&](const ImRect& area) {
            frame = draw_blueprint_panel(view, area, c->look(), c->textures());
        });
        const int x0 = (int)frame.content.Min.x, y0 = (int)frame.content.Min.y;
        const int x1 = (int)frame.content.Max.x, y1 = (int)frame.content.Max.y;
        CHECK(img.count(near(c->look().accent, 4), x0, y0, x1, y1).n > 100);
    }
    // Error overlay renders error ink and never leaves the panel blank.
    {
        BlueprintPanelView view;
        view.data = prepare_panel(s, s.panels[0], data({}, blueprint::Primitive::text));
        PanelProgress p;
        p.active = true;
        p.error = true;
        p.stage = "error";
        p.label = "Trace failed";
        p.detail = "Out of memory during attribution";
        view.progress = p;
        BlueprintPanelFrame frame;
        const Image img = render(640, 400, [&](const ImRect& area) {
            frame = draw_blueprint_panel(view, area, c->look(), c->textures());
        });
        const int x0 = (int)frame.content.Min.x, y0 = (int)frame.content.Min.y;
        const int x1 = (int)frame.content.Max.x, y1 = (int)frame.content.Max.y;
        CHECK(img.count(near(sternbild::col::status_error, 8), x0, y0, x1, y1).n > 200);
        CHECK(img.count([](uint32_t px) { return (px & 0xff) > 100; }, x0, y0, x1, y1).n > 250);
    }
}

}  // TEST_SUITE("gpu")
