// The live panels of one page share the time of a display frame: idle workers run in parallel, and a panel with input or a
// ready frame goes first.
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/interface_engine/luau_checks.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_input.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_source.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"
#include "runtime/blueprint_runtime/tests/inline_ui_piece.h"
#include "../../../../tests/support/interface_engine/test_clock.h"

#include <core/blueprint/format.h>
#include <core/session/session.h>
#include <core/session/values.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace blueprint_test;
using caliper_host::BlueprintRuntime;

namespace {

// The display owns publication. It can wait here only for workers that
// need no further renderer request, while it holds a different panel.
bool ready_before_publication(const caliper_ui::UiPanelHost* host) {
    if (!host) return false;
    while (host->busy()) std::this_thread::yield();
    return host->has_ready_live_frame();
}

}  // namespace

TEST_CASE("live blueprint runtime: multi-panel page shares display budget, overlaps idle workers, and keeps interactive writes") {
    const std::string writer_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local g = state.get("gain") :: number
        if ui.button("Bump") then
            state.set("gain", g + 0.25)
        end
        ui.text(string.format("writer 0123456789 frame=%d gain=%.2f", ctx.frame, g))
        if state.get("use_scene") :: boolean then
            if scene.begin("hold", 64, 32) then
                scene.finish()
            end
        end
    end,
}
)luau";
    const std::string reader_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local g = state.get("gain") :: number
        ui.text(string.format("reader 0123456789 frame=%d gain=%.2f", ctx.frame, g))
        state.set("seen", g)
    end,
}
)luau";

    const std::string ws = fresh_dir("live-multi-panel-budget");
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), ws, {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    std::unique_ptr<caliper_builder::Session> ses = std::move(opened.session);

    blueprint::Blueprint bp = parse(R"(caliper_blueprint = 4
[[state]]
id = "gain"
type = "number"
default = 0.25
min = 0.0
max = 2.0

[[state]]
id = "seen"
type = "number"
default = 0.0
min = 0.0
max = 2.0

[[state]]
id = "use_scene"
type = "boolean"
default = false

[[panel]]
id = "p0"
primitive = "ui"
title = "Writer"

[[panel]]
id = "p1"
primitive = "ui"
title = "Reader 1"

[[panel]]
id = "p2"
primitive = "ui"
title = "Reader 2"

[[panel]]
id = "p3"
primitive = "ui"
title = "Reader 3"
)");
    const blueprint::Piece writer_piece = make_inline_ui_piece("live_writer_panel", writer_src);
    const blueprint::Piece reader_piece = make_inline_ui_piece("live_reader_panel", reader_src);
    bp.pieces.push_back(writer_piece);
    bp.pieces.push_back(reader_piece);
    for (int i = 0; i < 4; ++i) {
        blueprint::Program prog;
        prog.id = "prog_p" + std::to_string(i);
        prog.panel = "p" + std::to_string(i);
        const blueprint::Piece& piece = (i == 0) ? writer_piece : reader_piece;
        prog.piece = blueprint::PieceRef{piece.name, piece.version, piece.hash, blueprint::PieceFrom::inline_piece};
        bp.programs.push_back(std::move(prog));
    }

    ok(*ses, "blueprint.new");
    ok(*ses, "blueprint.set_text", {{"text", blueprint::to_toml(bp)}});
    const blueprint::Blueprint open_bp = ses->open_blueprint()->blueprint;

    struct ScopedImGuiContexts {
        ImGuiContext* imgui = ImGui::CreateContext();
        ImPlotContext* plot = ImPlot::CreateContext();
        ImPlot3DContext* plot3d = ImPlot3D::CreateContext();

        ~ScopedImGuiContexts() {
            ImPlot3D::DestroyContext(plot3d);
            ImPlot::DestroyContext(plot);
            ImGui::DestroyContext(imgui);
        }
    };
    ScopedLiveWaitClock wait_clock;
    // Declared before BlueprintRuntime so rt destructs before the ImGui contexts on every exit path.
    ScopedImGuiContexts contexts;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(960.0f, 540.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;

    caliper_host::BlueprintTextures textures;
    caliper_host::SessionPanelSource source(*ses);
    BlueprintRuntime rt(textures, /*live_pieces=*/true);
    rt.set_source(&source);
    rt.set_instruments(&ses->events(), ses->run_control());
    rt.set_instrument_state(&ses->values(), &ses->history());
    rt.set_blueprint(open_bp);

    std::map<std::string, int> reserve_calls;
    rt.set_reserve([&](const caliper_host::BlueprintPanelFrame& frame) -> float {
        ++reserve_calls[frame.id];
        return 0.0f;
    });

    auto draw_frame = [&](ImVec2 mouse = ImVec2(-1.0f, -1.0f), bool set_button = false, bool down = false) {
        reserve_calls.clear();
        if (mouse.x >= 0.0f && mouse.y >= 0.0f) {
            io.AddMousePosEvent(mouse.x, mouse.y);
            if (set_button) io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        }
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##live_multi_panel_test", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        rt.draw(ImRect(ImVec2(0.0f, 0.0f), io.DisplaySize), caliper_host::BlueprintLook{});
        ImGui::End();
        ImGui::Render();
        for (auto* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate ||
                texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(reinterpret_cast<ImTextureID>(texture));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    };

    auto wait_until = [&](auto pred) {
        while (!pred()) draw_frame();
    };

    // Warm up until all four live panels have published at least 2 frames and are Idle.
    wait_until([&] {
        for (int i = 0; i < 4; ++i) {
            const std::string id = "p" + std::to_string(i);
            const auto out = rt.ui_panel_output(id);
            const auto* host = rt.ui_panel_host(id);
            if (!out || !out->error.ok() || out->frames < 2 || !host || host->busy() || host->has_ready_live_frame())
                return false;
        }
        return true;
    });

    // 1. Verify multi-panel worker overlap, shared display-frame budget capping, and single reserve_() per panel.
    // A renderer-service request gate keeps p0 deterministically in Generation::Drawing until UiLivePanel::draw
    // polls/awaits it, independent of CPU speed or OS thread scheduling.
    auto set_use_scene = [&](bool enabled) {
        const auto err = ses->values().set_state(
            "use_scene", nlohmann::json(enabled), "test", caliper_builder::CommandOrigin::ui, nullptr);
        REQUIRE_MESSAGE(err.ok(), err.message);
    };
    {
        set_use_scene(true);
        int await_calls = 0;
        double first_budget_ms = 0.0;
        bool siblings_ready_during_p0 = false;
        wait_clock.clock.on_await = [&](std::chrono::steady_clock::duration remaining) {
            ++await_calls;
            first_budget_ms = std::chrono::duration<double, std::milli>(remaining).count();
            siblings_ready_during_p0 = ready_before_publication(rt.ui_panel_host("p1")) &&
                                       ready_before_publication(rt.ui_panel_host("p2")) &&
                                       ready_before_publication(rt.ui_panel_host("p3"));
            // Burn the entire 16 ms shared display-frame budget in p0.
            wait_clock.advance(remaining);
            return false;
        };
        draw_frame();
        wait_clock.clock.on_await = nullptr;

        CHECK(await_calls == 1);
        CHECK(first_budget_ms == doctest::Approx(caliper_ui::limits::kQualityFrameMs));
        CHECK(siblings_ready_during_p0);
        CHECK_FALSE(rt.ui_panel_output("p0")->published);
        // Siblings p1..p3 were kicked in parallel before p0 waited and publish on this exact frame
        // even though 0 ms of the shared display budget remained.
        for (int i = 1; i < 4; ++i) {
            const auto out = rt.ui_panel_output("p" + std::to_string(i));
            REQUIRE(out.has_value());
            CHECK(out->published);
        }
        // reserve_() must run at most once per panel per display frame (F9).
        for (int i = 0; i < 4; ++i) CHECK(reserve_calls["p" + std::to_string(i)] == 1);

        // Drain p0 cleanly back to Idle before resetting read scene-gate state.
        wait_until([&] {
            const auto* h0 = rt.ui_panel_host("p0");
            return h0 && !h0->busy() && !h0->has_ready_live_frame();
        });
        set_use_scene(false);
    }

    // 2. Interactive click on p0: verify exact same-frame propagation to siblings (no retry loop).
    const auto p0_out = rt.ui_panel_output("p0");
    REQUIRE(p0_out.has_value());
    ImVec2 bump_center{0.0f, 0.0f};
    bool found_bump = false;
    for (const auto& w : p0_out->widgets) {
        if (w.kind == "button" && w.label == "Bump") {
            bump_center = ImVec2(w.rect[0] + w.rect[2] * 0.5f, w.rect[1] + w.rect[3] * 0.5f);
            found_bump = true;
            break;
        }
    }
    REQUIRE(found_bump);

    blueprint::Reference gain_ref;
    gain_ref.kind = blueprint::Reference::Kind::state;
    gain_ref.target = "gain";
    blueprint::Reference seen_ref;
    seen_ref.kind = blueprint::Reference::Kind::state;
    seen_ref.target = "seen";

    draw_frame(bump_center, /*set_button=*/true, /*down=*/true);
    REQUIRE(rt.ui_panel_output("p0")->published);

    draw_frame(bump_center, /*set_button=*/true, /*down=*/false);
    CHECK(rt.ui_panel_output("p0")->published);
    CHECK(ses->values().value(gain_ref) == doctest::Approx(0.5));
    CHECK(ses->values().value(seen_ref) == doctest::Approx(0.5));

    // 3. Non-text keyboard activation on focused p0 while stationary mouse rests on sibling p1 (F2):
    // keyboard_owner must take priority over passive hover so p0 writes and siblings see it on the same frame.
    REQUIRE(caliper_ui::UiPieceInput::keyboard_owner(*contexts.imgui) == &rt.ui_panel_host("p0")->piece_input());
    const ImRect p1_rect = rt.last_draw_links().panel_rects.at("p1");
    const ImVec2 p1_center((p1_rect.Min.x + p1_rect.Max.x) * 0.5f, (p1_rect.Min.y + p1_rect.Max.y) * 0.5f);
    draw_frame(p1_center, /*set_button=*/false, /*down=*/false);
    draw_frame();  // Stationary mouse over p1 (MouseDelta == 0).

    // Make the navigation cursor visible inside focused p0 using DownArrow, then activate Bump with Space.
    io.AddKeyEvent(ImGuiKey_DownArrow, true);
    draw_frame();
    io.AddKeyEvent(ImGuiKey_DownArrow, false);
    draw_frame();

    io.AddKeyEvent(ImGuiKey_Space, true);
    draw_frame();
    const bool space_on_press = std::abs(ses->values().value(gain_ref).get<double>() - 0.75) < 1e-6;
    if (space_on_press) {
        CHECK(ses->values().value(seen_ref) == doctest::Approx(0.75));
    }
    io.AddKeyEvent(ImGuiKey_Space, false);
    draw_frame();
    CHECK(ses->values().value(gain_ref) == doctest::Approx(0.75));
    CHECK(ses->values().value(seen_ref) == doctest::Approx(0.75));

    // 4. Delayed-write completion (F7): p0 exceeds its budget on the click frame, finishes in the
    // background, and on the next idle frame publishes BEFORE siblings p1..p3 are kicked.
    draw_frame(bump_center, /*set_button=*/true, /*down=*/true);
    REQUIRE(rt.ui_panel_output("p0")->published);
    {
        int await_calls = 0;
        wait_clock.clock.on_await = [&](std::chrono::steady_clock::duration) {
            ++await_calls;
            if (await_calls == 1) {
                // Pause p0 mid-draw (spend 10 ms, leaving 6 ms so p1..p3 still finish and return to Idle).
                wait_clock.advance(10);
                return false;
            }
            return true;
        };
        draw_frame(bump_center, /*set_button=*/true, /*down=*/false);
        wait_clock.clock.on_await = nullptr;
    }
    CHECK_FALSE(rt.ui_panel_output("p0")->published);
    CHECK(ses->values().value(gain_ref) == doctest::Approx(0.75));
    CHECK(ses->values().value(seen_ref) == doctest::Approx(0.75));

    // Wait until p0's worker finishes its delayed click frame in the background while p1..p3 are Idle.
    REQUIRE(ready_before_publication(rt.ui_panel_host("p0")));
    for (int i = 1; i < 4; ++i) {
        const auto* sibling = rt.ui_panel_host("p" + std::to_string(i));
        REQUIRE(sibling != nullptr);
        CHECK_FALSE(sibling->busy());
        CHECK_FALSE(sibling->has_ready_live_frame());
    }

    // One idle display frame (zero user input): p0 must publish gain=1.0 BEFORE p1..p3 kick,
    // so seen==1.0 propagates on that exact frame with no stale sibling dispatch.
    draw_frame();
    CHECK(rt.ui_panel_output("p0")->published);
    CHECK(ses->values().value(gain_ref) == doctest::Approx(1.0));
    CHECK(ses->values().value(seen_ref) == doctest::Approx(1.0));
    for (int i = 0; i < 4; ++i) {
        const auto out = rt.ui_panel_output("p" + std::to_string(i));
        REQUIRE(out.has_value());
        CHECK(out->error.ok());
    }
}

TEST_CASE("live blueprint runtime: idle text focus yields to hover and overlap, control hover keeps keyboard priority, and ready panels preempt passive hover") {
    const std::string text_panel_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local cur = state.get("note") :: string
        local next_text, changed = ui.input_text("Note", cur)
        if changed then
            state.set("note", next_text)
        end
        local hovered = state.get("p1_hovered") :: number
        state.set("p0_saw_hover", hovered)
        ui.text(string.format("0123456789 QZ note=%s hover=%d frame=%d", next_text, hovered, ctx.frame))
        if state.get("use_scene") :: boolean then
            if scene.begin("hold", 64, 32) then
                scene.finish()
            end
        end
    end,
}
)luau";
    const std::string hover_panel_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local clicks = state.get("p1_clicks") :: number
        if ui.button("HoverTarget", 140, 32) then
            clicks += 1
            state.set("p1_clicks", clicks)
        end
        local hovered = if ui.item_hovered() then 1 else 0
        state.set("p1_hovered", hovered)
        local cur = state.get("note") :: string
        state.set("note_seen", cur)
        ui.text(string.format("0123456789 QZ seen=%s clicks=%d hov=%d frame=%d", cur, clicks, hovered, ctx.frame))
    end,
}
)luau";
    const std::string sibling_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local cur = state.get("note") :: string
        state.set("p2_saw_note", cur)
        ui.text(string.format("0123456789 QZ sib=%s frame=%d", cur, ctx.frame))
    end,
}
)luau";

    const std::string ws = fresh_dir("live-input-priority-r2");
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), ws, {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    std::unique_ptr<caliper_builder::Session> ses = std::move(opened.session);

    blueprint::Blueprint bp = parse(R"(caliper_blueprint = 4
[[state]]
id = "ctrl_val"
type = "number"
default = 0.5
min = 0.0
max = 1.0

[[state]]
id = "note"
type = "text"
default = ""

[[state]]
id = "note_seen"
type = "text"
default = ""

[[state]]
id = "p2_saw_note"
type = "text"
default = ""

[[state]]
id = "p1_hovered"
type = "integer"
default = 0
min = 0
max = 10

[[state]]
id = "p0_saw_hover"
type = "integer"
default = 0
min = 0
max = 10

[[state]]
id = "p1_clicks"
type = "integer"
default = 0
min = 0
max = 10

[[state]]
id = "use_scene"
type = "boolean"
default = false

[[panel]]
id = "p0"
primitive = "ui"
title = "Editor"

[[panel]]
id = "p1"
primitive = "ui"
title = "Hover"

[[panel]]
id = "p2"
primitive = "ui"
title = "Sibling"

[[control]]
id = "ctrl"
kind = "slider"
title = "Control"
bind = "state:ctrl_val"
options = { min = 0.0, max = 1.0 }
)");
    const blueprint::Piece text_piece = make_inline_ui_piece("live_text_focus_panel", text_panel_src);
    const blueprint::Piece hover_piece = make_inline_ui_piece("live_hover_priority_panel", hover_panel_src);
    const blueprint::Piece sib_piece = make_inline_ui_piece("live_sibling_priority_panel", sibling_src);
    bp.pieces.push_back(text_piece);
    bp.pieces.push_back(hover_piece);
    bp.pieces.push_back(sib_piece);
    const std::array<std::pair<const char*, const blueprint::Piece*>, 3> panel_pieces = {{
        {"p0", &text_piece},
        {"p1", &hover_piece},
        {"p2", &sib_piece},
    }};
    for (const auto& [pid, piece] : panel_pieces) {
        blueprint::Program prog;
        prog.id = std::string("prog_") + pid;
        prog.panel = pid;
        prog.piece = blueprint::PieceRef{piece->name, piece->version, piece->hash, blueprint::PieceFrom::inline_piece};
        bp.programs.push_back(std::move(prog));
    }

    ok(*ses, "blueprint.new");
    ok(*ses, "blueprint.set_text", {{"text", blueprint::to_toml(bp)}});
    const blueprint::Blueprint open_bp = ses->open_blueprint()->blueprint;

    struct ScopedImGuiContexts {
        ImGuiContext* imgui = ImGui::CreateContext();
        ImPlotContext* plot = ImPlot::CreateContext();
        ImPlot3DContext* plot3d = ImPlot3D::CreateContext();

        ~ScopedImGuiContexts() {
            ImPlot3D::DestroyContext(plot3d);
            ImPlot::DestroyContext(plot);
            ImGui::DestroyContext(imgui);
        }
    };
    ScopedLiveWaitClock wait_clock;
    ScopedImGuiContexts contexts;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(960.0f, 540.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;

    caliper_host::BlueprintTextures textures;
    caliper_host::SessionPanelSource source(*ses);
    BlueprintRuntime rt(textures, /*live_pieces=*/true);
    rt.set_source(&source);
    rt.set_instruments(&ses->events(), ses->run_control());
    rt.set_instrument_state(&ses->values(), &ses->history());
    rt.set_blueprint(open_bp);

    const ImRect bp_area(ImVec2(0.0f, 0.0f), ImVec2(900.0f, 500.0f));
    const ImVec2 outside_pos(930.0f, 520.0f);

    auto draw_frame = [&](ImVec2 mouse = ImVec2(-1.0f, -1.0f), bool set_button = false, bool down = false) {
        if (mouse.x >= 0.0f && mouse.y >= 0.0f) {
            io.AddMousePosEvent(mouse.x, mouse.y);
            if (set_button) io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        }
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##live_r2_priority_test", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        rt.draw(bp_area, caliper_host::BlueprintLook{});
        ImGui::End();
        ImGui::Render();
        for (auto* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate ||
                texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(reinterpret_cast<ImTextureID>(texture));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    };

    auto wait_until = [&](auto pred) {
        while (!pred()) draw_frame();
    };

    auto state_ref = [](const char* id) {
        blueprint::Reference ref;
        ref.kind = blueprint::Reference::Kind::state;
        ref.target = id;
        return ref;
    };

    draw_frame(outside_pos, false, false);
    wait_until([&] {
        for (const char* id : {"p0", "p1", "p2"}) {
            const auto out = rt.ui_panel_output(id);
            const auto* host = rt.ui_panel_host(id);
            if (!out || !out->error.ok() || out->frames < 2 || !host || host->busy() || host->has_ready_live_frame())
                return false;
        }
        return rt.last_draw_links().control_rects.count("ctrl") == 1;
    });

    // Locate p0's input_text, p1's HoverTarget button, and ctrl's slider rect.
    const auto p0_out = rt.ui_panel_output("p0");
    REQUIRE(p0_out.has_value());
    REQUIRE_FALSE(p0_out->widgets.empty());
    const auto& field = p0_out->widgets.front().rect;
    const ImVec2 field_pos(field[0] + field[2] * 0.25f, field[1] + field[3] * 0.5f);

    const auto p1_out = rt.ui_panel_output("p1");
    REQUIRE(p1_out.has_value());
    ImVec2 hover_btn(0.0f, 0.0f);
    bool found_hover_btn = false;
    for (const auto& w : p1_out->widgets) {
        if (w.kind == "button" && w.label == "HoverTarget") {
            hover_btn = ImVec2(w.rect[0] + w.rect[2] * 0.5f, w.rect[1] + w.rect[3] * 0.5f);
            found_hover_btn = true;
            break;
        }
    }
    REQUIRE(found_hover_btn);

    const ImRect ctrl_rect = rt.last_draw_links().control_rects.at("ctrl");
    const ImVec2 ctrl_center((ctrl_rect.Min.x + ctrl_rect.Max.x) * 0.5f, (ctrl_rect.Min.y + ctrl_rect.Max.y) * 0.5f);

    // Focus p0's ui.input_text widget via click.
    draw_frame(field_pos, true, true);
    draw_frame(field_pos, true, false);
    draw_frame();
    REQUIRE(caliper_ui::UiPieceInput::keyboard_captured(*contexts.imgui));
    REQUIRE(caliper_ui::UiPieceInput::keyboard_owner(*contexts.imgui) == &rt.ui_panel_host("p0")->piece_input());
    CHECK_FALSE(caliper_ui::UiPieceInput::has_pending_input(*contexts.imgui));

    // A (R2-F1): On an idle frame while p0 holds active text focus, siblings p1 and p2 must still
    // kick in parallel before p0 awaits (zero serial fallback).
    {
        const auto err = ses->values().set_state(
            "use_scene", nlohmann::json(true), "test", caliper_builder::CommandOrigin::ui, nullptr);
        REQUIRE_MESSAGE(err.ok(), err.message);
        int await_calls = 0;
        bool siblings_ready_during_p0 = false;
        wait_clock.clock.on_await = [&](std::chrono::steady_clock::duration remaining) {
            ++await_calls;
            siblings_ready_during_p0 = ready_before_publication(rt.ui_panel_host("p1")) &&
                                       ready_before_publication(rt.ui_panel_host("p2"));
            wait_clock.advance(remaining);
            return false;
        };
        draw_frame();
        wait_clock.clock.on_await = nullptr;

        CHECK(await_calls == 1);
        CHECK(siblings_ready_during_p0);
        CHECK_FALSE(rt.ui_panel_output("p0")->published);
        CHECK(rt.ui_panel_output("p1")->published);
        CHECK(rt.ui_panel_output("p2")->published);
        wait_until([&] {
            const auto* h0 = rt.ui_panel_host("p0");
            return h0 && !h0->busy() && !h0->has_ready_live_frame();
        });
        REQUIRE_MESSAGE(
            ses->values().set_state("use_scene", nlohmann::json(false), "test",
                                    caliper_builder::CommandOrigin::ui, nullptr).ok(),
            "clear use_scene");
    }

    // B (R2-F1): Moving the mouse onto sibling p1 while p0 holds idle text focus must prioritize p1
    // so p1's hover write reaches p0 on the exact same frame.
    REQUIRE(caliper_ui::UiPieceInput::keyboard_captured(*contexts.imgui));
    draw_frame(hover_btn, false, false);
    CHECK(ses->values().value(state_ref("p1_hovered")).get<int>() == 1);
    CHECK(ses->values().value(state_ref("p0_saw_hover")).get<int>() == 1);
    CHECK(caliper_ui::UiPieceInput::keyboard_captured(*contexts.imgui));

    // C (R2-F2): Resting the mouse passively over Pass-0 control leaf `ctrl` must NOT suppress
    // keyboard priority when typing or pressing keys into focused p0.
    draw_frame(ctrl_center, false, false);
    draw_frame();  // Stationary passive hover over control leaf.
    REQUIRE(caliper_ui::UiPieceInput::keyboard_captured(*contexts.imgui));
    REQUIRE(caliper_ui::UiPieceInput::keyboard_owner(*contexts.imgui) == &rt.ui_panel_host("p0")->piece_input());

    io.AddInputCharacter('Q');
    draw_frame();
    CHECK(ses->values().value(state_ref("note")).get<std::string>() == "Q");
    CHECK(ses->values().value(state_ref("note_seen")).get<std::string>() == "Q");
    CHECK(ses->values().value(state_ref("p2_saw_note")).get<std::string>() == "Q");

    // Non-character key (Backspace) while mouse rests passively over `ctrl` also propagates same-frame.
    io.AddKeyEvent(ImGuiKey_Backspace, true);
    draw_frame();
    const bool erased_on_press = ses->values().value(state_ref("note")).get<std::string>().empty();
    if (erased_on_press) {
        CHECK(ses->values().value(state_ref("note_seen")).get<std::string>().empty());
        CHECK(ses->values().value(state_ref("p2_saw_note")).get<std::string>().empty());
    }
    io.AddKeyEvent(ImGuiKey_Backspace, false);
    draw_frame();
    CHECK(ses->values().value(state_ref("note")).get<std::string>().empty());
    CHECK(ses->values().value(state_ref("note_seen")).get<std::string>().empty());
    CHECK(ses->values().value(state_ref("p2_saw_note")).get<std::string>().empty());

    // D (R2-F4): While the mouse rests passively over p1 (idle hover, MouseDelta == 0), a completed
    // delayed write in p0 must partition ahead of passively hovered p1 so p1 sees the write on that frame.
    draw_frame(hover_btn, false, false);
    draw_frame();  // Stationary passive hover over p1 (MouseDelta == 0).
    REQUIRE(caliper_ui::UiPieceInput::keyboard_owner(*contexts.imgui) == &rt.ui_panel_host("p0")->piece_input());
    {
        int await_calls = 0;
        wait_clock.clock.on_await = [&](std::chrono::steady_clock::duration) {
            ++await_calls;
            if (await_calls == 1) {
                wait_clock.advance(10);
                return false;
            }
            return true;
        };
        io.AddInputCharacter('Z');
        draw_frame();
        wait_clock.clock.on_await = nullptr;
    }
    CHECK_FALSE(rt.ui_panel_output("p0")->published);
    CHECK(ses->values().value(state_ref("note")).get<std::string>().empty());
    CHECK(ses->values().value(state_ref("note_seen")).get<std::string>().empty());

    REQUIRE(ready_before_publication(rt.ui_panel_host("p0")));
    REQUIRE_FALSE(rt.ui_panel_host("p1")->busy());
    REQUIRE_FALSE(rt.ui_panel_host("p1")->has_ready_live_frame());

    // Idle frame with mouse still resting passively over p1: ready p0 must partition to index 0
    // ahead of passively hovered p1, publishing "Z" before p1 and p2 kick.
    draw_frame();
    CHECK(rt.ui_panel_output("p0")->published);
    CHECK(ses->values().value(state_ref("note")).get<std::string>() == "Z");
    CHECK(ses->values().value(state_ref("note_seen")).get<std::string>() == "Z");
    CHECK(ses->values().value(state_ref("p2_saw_note")).get<std::string>() == "Z");

    // E (R2-F2): Single-frame enter + click + leave on p1 ending outside all panels leaves
    // priority_ui_panel empty and drag_hold false, yet defer_first_kick + unrouted MouseButton
    // guard must preserve the click without prematurely kicking p1 before observe().
    draw_frame(outside_pos, false, false);
    draw_frame();
    io.ConfigInputTrickleEventQueue = false;
    io.AddMousePosEvent(hover_btn.x, hover_btn.y);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    io.AddMousePosEvent(outside_pos.x, outside_pos.y);
    {
        ImGui::NewFrame();
        // Restore trickling after NewFrame() so p1's private context steps press then release cleanly
        // while the host InputEventsTrail holds all four events from the single host frame.
        io.ConfigInputTrickleEventQueue = true;
        CHECK(io.MousePos.x == doctest::Approx(outside_pos.x));
        CHECK(io.MousePos.y == doctest::Approx(outside_pos.y));
        CHECK_FALSE(io.MouseDown[ImGuiMouseButton_Left]);
        CHECK_FALSE(io.MouseClicked[ImGuiMouseButton_Left]);
        CHECK_FALSE(io.MouseReleased[ImGuiMouseButton_Left]);
        CHECK_FALSE(caliper_ui::UiPieceInput::has_pending_keyboard_input(*contexts.imgui));
        CHECK(caliper_ui::UiPieceInput::has_pending_input(*contexts.imgui));
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##live_r2_priority_test", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        rt.draw(bp_area, caliper_host::BlueprintLook{});
        ImGui::End();
        ImGui::Render();
        for (auto* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate ||
                texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(reinterpret_cast<ImTextureID>(texture));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }
    if (ses->values().value(state_ref("p1_clicks")).get<int>() == 0) {
        // Private context trickles down and up across two private frames.
        draw_frame();
    }
    CHECK(ses->values().value(state_ref("p1_clicks")).get<int>() == 1);
}

TEST_CASE("live blueprint runtime: queued action batches propagate before sibling kicks and non-UI motion keeps idle focus parallel") {
    const std::string p0_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local cur = state.get("note") :: string
        local next_text, changed = ui.input_text("Note", cur)
        if changed then
            state.set("note", next_text)
        end
        local p1_clicks = state.get("p1_clicks") :: number
        state.set("p0_saw_p1_clicks", p1_clicks)
        local p1_out = state.get("p1_out_tag") :: number
        state.set("p0_saw_tag", p1_out)
        ui.text(string.format("0123456789 RB note=%s p1c=%d tag=%d frame=%d", next_text, p1_clicks, p1_out, ctx.frame))
        local scene_steps = state.get("p0_scene_steps") :: number
        if scene_steps > 0 then
            if scene.begin("hold_p0", 64, 32) then
                for i = 1, scene_steps do
                    scene.points("pts_" .. tostring(i), {xs = {i}, ys = {i}})
                end
                scene.finish()
            end
        end
    end,
}
)luau";
    const std::string p1_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local clicks = state.get("p1_clicks") :: number
        if ui.button("BumpP1", 140, 32) then
            clicks += 1
            state.set("p1_clicks", clicks)
        end
        local cur = state.get("note") :: string
        state.set("p1_saw_note", cur)
        local tag = state.get("p1_tag") :: number
        state.set("p1_out_tag", tag)
        ui.text(string.format("0123456789 RB seen=%s clicks=%d tag=%d frame=%d", cur, clicks, tag, ctx.frame))
    end,
}
)luau";
    const std::string p2_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local cur = state.get("note") :: string
        state.set("p2_saw_note", cur)
        local p1_clicks = state.get("p1_clicks") :: number
        state.set("p2_saw_p1_clicks", p1_clicks)
        ui.text(string.format("0123456789 RB sib=%s p1c=%d frame=%d", cur, p1_clicks, ctx.frame))
    end,
}
)luau";

    const std::string ws = fresh_dir("live-queued-batches-r4");
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), ws, {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    std::unique_ptr<caliper_builder::Session> ses = std::move(opened.session);

    blueprint::Blueprint bp = parse(R"(caliper_blueprint = 4
[[state]]
id = "note"
type = "text"
default = ""

[[state]]
id = "p1_saw_note"
type = "text"
default = ""

[[state]]
id = "p2_saw_note"
type = "text"
default = ""

[[state]]
id = "p1_clicks"
type = "integer"
default = 0
min = 0
max = 20

[[state]]
id = "p0_saw_p1_clicks"
type = "integer"
default = 0
min = 0
max = 20

[[state]]
id = "p2_saw_p1_clicks"
type = "integer"
default = 0
min = 0
max = 20

[[state]]
id = "p1_tag"
type = "integer"
default = 0
min = 0
max = 100

[[state]]
id = "p1_out_tag"
type = "integer"
default = 0
min = 0
max = 100

[[state]]
id = "p0_saw_tag"
type = "integer"
default = 0
min = 0
max = 100

[[state]]
id = "p0_scene_steps"
type = "integer"
default = 0
min = 0
max = 10

[[panel]]
id = "p0"
primitive = "ui"
title = "Editor"

[[panel]]
id = "p1"
primitive = "ui"
title = "Action"

[[panel]]
id = "p2"
primitive = "ui"
title = "Reader"
)");
    const blueprint::Piece p0_piece = make_inline_ui_piece("live_r4_p0", p0_src);
    const blueprint::Piece p1_piece = make_inline_ui_piece("live_r4_p1", p1_src);
    const blueprint::Piece p2_piece = make_inline_ui_piece("live_r4_p2", p2_src);
    bp.pieces.push_back(p0_piece);
    bp.pieces.push_back(p1_piece);
    bp.pieces.push_back(p2_piece);
    const std::array<std::pair<const char*, const blueprint::Piece*>, 3> panel_pieces = {{
        {"p0", &p0_piece},
        {"p1", &p1_piece},
        {"p2", &p2_piece},
    }};
    for (const auto& [pid, piece] : panel_pieces) {
        blueprint::Program prog;
        prog.id = std::string("prog_") + pid;
        prog.panel = pid;
        prog.piece = blueprint::PieceRef{piece->name, piece->version, piece->hash, blueprint::PieceFrom::inline_piece};
        bp.programs.push_back(std::move(prog));
    }

    ok(*ses, "blueprint.new");
    ok(*ses, "blueprint.set_text", {{"text", blueprint::to_toml(bp)}});
    const blueprint::Blueprint open_bp = ses->open_blueprint()->blueprint;

    struct ScopedImGuiContexts {
        ImGuiContext* imgui = ImGui::CreateContext();
        ImPlotContext* plot = ImPlot::CreateContext();
        ImPlot3DContext* plot3d = ImPlot3D::CreateContext();

        ~ScopedImGuiContexts() {
            ImPlot3D::DestroyContext(plot3d);
            ImPlot::DestroyContext(plot);
            ImGui::DestroyContext(imgui);
        }
    };
    ScopedLiveWaitClock wait_clock;
    ScopedImGuiContexts contexts;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(960.0f, 540.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;

    caliper_host::BlueprintTextures textures;
    caliper_host::SessionPanelSource source(*ses);
    BlueprintRuntime rt(textures, /*live_pieces=*/true);
    rt.set_source(&source);
    rt.set_instruments(&ses->events(), ses->run_control());
    rt.set_instrument_state(&ses->values(), &ses->history());
    rt.set_blueprint(open_bp);

    const ImRect bp_area(ImVec2(0.0f, 0.0f), ImVec2(900.0f, 500.0f));
    const ImVec2 outside_a(915.0f, 515.0f);
    const ImVec2 outside_b(945.0f, 530.0f);

    auto draw_frame = [&](ImVec2 mouse = ImVec2(-1.0f, -1.0f), bool set_button = false, bool down = false,
                          const std::function<void()>& before_draw = nullptr) {
        if (mouse.x >= 0.0f && mouse.y >= 0.0f) {
            io.AddMousePosEvent(mouse.x, mouse.y);
            if (set_button) io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        }
        ImGui::NewFrame();
        if (before_draw) before_draw();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##live_r4_test", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        rt.draw(bp_area, caliper_host::BlueprintLook{});
        ImGui::End();
        ImGui::Render();
        for (auto* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate ||
                texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(reinterpret_cast<ImTextureID>(texture));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    };

    auto wait_until = [&](auto pred) {
        while (!pred()) draw_frame();
    };

    auto state_ref = [](const char* id) {
        blueprint::Reference ref;
        ref.kind = blueprint::Reference::Kind::state;
        ref.target = id;
        return ref;
    };

    auto set_state = [&](const char* id, nlohmann::json value) {
        const auto err = ses->values().set_state(
            id, std::move(value), "test", caliper_builder::CommandOrigin::ui, nullptr);
        REQUIRE_MESSAGE(err.ok(), err.message);
    };

    auto prepare_ready_panel = [&](const std::string& target_id, ImVec2 pointer) {
        CAPTURE(target_id);
        bool paused_target = false;
        // Decline the first wait for this panel. Its worker needs no renderer
        // calls, thus it can finish before the next display pass publishes it.
        wait_clock.clock.on_await = [&](std::chrono::steady_clock::duration) {
            if (paused_target) return true;
            paused_target = true;
            return false;
        };
        // Pointer input gives the target the first draw. The display cannot
        // start it early as an idle sibling and publish it before the gate.
        draw_frame(pointer, false, false);
        wait_clock.clock.on_await = nullptr;
        REQUIRE(paused_target);
        REQUIRE(ready_before_publication(rt.ui_panel_host(target_id)));
        for (const char* oid : {"p0", "p1", "p2"}) {
            if (target_id == oid) continue;
            const auto* oh = rt.ui_panel_host(oid);
            REQUIRE(oh != nullptr);
            CHECK_FALSE(oh->busy());
            CHECK_FALSE(oh->has_ready_live_frame());
        }
    };

    draw_frame(outside_a, false, false);
    wait_until([&] {
        for (const char* id : {"p0", "p1", "p2"}) {
            const auto out = rt.ui_panel_output(id);
            const auto* host = rt.ui_panel_host(id);
            if (!out || !out->error.ok() || out->frames < 2 || !host || host->busy() || host->has_ready_live_frame())
                return false;
        }
        return true;
    });

    const auto p0_out = rt.ui_panel_output("p0");
    REQUIRE(p0_out.has_value());
    REQUIRE_FALSE(p0_out->widgets.empty());
    const auto& field = p0_out->widgets.front().rect;
    const ImVec2 field_pos(field[0] + field[2] * 0.25f, field[1] + field[3] * 0.5f);

    const auto p1_out = rt.ui_panel_output("p1");
    REQUIRE(p1_out.has_value());
    ImVec2 p1_btn(0.0f, 0.0f);
    bool found_p1_btn = false;
    for (const auto& w : p1_out->widgets) {
        if (w.kind == "button" && w.label == "BumpP1") {
            p1_btn = ImVec2(w.rect[0] + w.rect[2] * 0.5f, w.rect[1] + w.rect[3] * 0.5f);
            found_p1_btn = true;
            break;
        }
    }
    REQUIRE(found_p1_btn);

    // 1 (R3-F1): p0 queues a character during a delayed-publish frame (N). On frame N+1 with zero
    // new host events, p0 must consume its queued batch and propagate the write before siblings kick.
    draw_frame(field_pos, true, true);
    draw_frame(field_pos, true, false);
    draw_frame(outside_a, false, false);
    draw_frame();
    REQUIRE(caliper_ui::UiPieceInput::keyboard_captured(*contexts.imgui));
    REQUIRE(caliper_ui::UiPieceInput::keyboard_owner(*contexts.imgui) == &rt.ui_panel_host("p0")->piece_input());

    prepare_ready_panel("p0", field_pos);

    // Frame N: publish p0's prior ready frame while typing 'R' into p0.
    io.AddInputCharacter('R');
    draw_frame();
    CHECK(rt.ui_panel_output("p0")->published);
    CHECK(ses->values().value(state_ref("note")).get<std::string>().empty());
    CHECK_FALSE(rt.ui_panel_host("p0")->busy());
    CHECK_FALSE(rt.ui_panel_host("p0")->has_ready_live_frame());
    CHECK(rt.ui_panel_host("p0")->piece_input().has_queued_action_batch());

    // Frame N+1 (zero new host events): p0 consumes 'R' and propagates to p1 and p2 on this frame.
    draw_frame(ImVec2(-1.0f, -1.0f), false, false, [&] {
        CHECK(caliper_ui::UiPieceInput::has_pending_keyboard_input(*contexts.imgui));
        CHECK(caliper_ui::UiPieceInput::has_pending_input(*contexts.imgui));
    });
    CHECK(rt.ui_panel_output("p0")->published);
    CHECK(ses->values().value(state_ref("note")).get<std::string>() == "R");
    CHECK(ses->values().value(state_ref("p1_saw_note")).get<std::string>() == "R");
    CHECK(ses->values().value(state_ref("p2_saw_note")).get<std::string>() == "R");

    // 2 (R3-F1): p1 at layout index 1 queues a click release during a delayed-publish frame (N)
    // while the pointer ends outside all panels. On frame N+1 with zero new host events, p1 must
    // run first, consume its queued click, and propagate p1_clicks == 1 to p0 and p2.
    draw_frame(p1_btn, true, true);
    REQUIRE(rt.ui_panel_output("p1")->published);
    prepare_ready_panel("p1", p1_btn);

    // Frame N: release BumpP1 and move pointer outside all panels in one host frame while p1 publishes.
    io.ConfigInputTrickleEventQueue = false;
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    io.AddMousePosEvent(outside_a.x, outside_a.y);
    draw_frame(ImVec2(-1.0f, -1.0f), false, false, [&] { io.ConfigInputTrickleEventQueue = true; });
    CHECK(rt.ui_panel_output("p1")->published);
    CHECK(ses->values().value(state_ref("p1_clicks")).get<int>() == 0);
    CHECK_FALSE(rt.ui_panel_host("p1")->busy());
    CHECK_FALSE(rt.ui_panel_host("p1")->has_ready_live_frame());
    CHECK(rt.ui_panel_host("p1")->piece_input().has_queued_action_batch());
    CHECK_FALSE(rt.ui_panel_host("p0")->piece_input().has_queued_action_batch());

    // Frame N+1 (zero new host events, mouse outside all panels): p1 consumes its click before p0 and p2 kick.
    draw_frame(ImVec2(-1.0f, -1.0f), false, false, [&] {
        CHECK(io.MousePos.x == doctest::Approx(outside_a.x));
        CHECK(io.MousePos.y == doctest::Approx(outside_a.y));
        CHECK_FALSE(caliper_ui::UiPieceInput::has_pending_keyboard_input(*contexts.imgui));
        CHECK(caliper_ui::UiPieceInput::has_pending_input(*contexts.imgui));
    });
    CHECK(rt.ui_panel_output("p1")->published);
    CHECK(ses->values().value(state_ref("p1_clicks")).get<int>() == 1);
    CHECK(ses->values().value(state_ref("p0_saw_p1_clicks")).get<int>() == 1);
    CHECK(ses->values().value(state_ref("p2_saw_p1_clicks")).get<int>() == 1);

    // 3 (R3-F1 busy guard): A mid-draw busy() slow p0 holding a queued batch (not ready_to_publish)
    // must NOT starve fast idle siblings p1 and p2; once p0 finishes and becomes idle, its queued
    // batch is consumed and propagated on the next frame.
    set_state("note", "");
    draw_frame(field_pos, true, true);
    draw_frame(field_pos, true, false);
    draw_frame(outside_a, false, false);
    draw_frame();
    REQUIRE(caliper_ui::UiPieceInput::keyboard_captured(*contexts.imgui));
    REQUIRE(caliper_ui::UiPieceInput::keyboard_owner(*contexts.imgui) == &rt.ui_panel_host("p0")->piece_input());
    REQUIRE(ses->values().value(state_ref("note")).get<std::string>().empty());

    // Start a 5-request slow draw on p0 and keep p0 in Generation::Drawing across three display frames
    // while retaining wait_left_ budget for Frame N+1's on_await overlap check.
    set_state("p0_scene_steps", 3);
    {
        int await_calls = 0;
        wait_clock.clock.on_await = [&](std::chrono::steady_clock::duration) {
            ++await_calls;
            if (await_calls == 1) {
                wait_clock.advance(4);
                return false;
            }
            return true;
        };
        draw_frame();
        wait_clock.clock.on_await = nullptr;
    }
    REQUIRE(rt.ui_panel_host("p0")->busy());
    REQUIRE_FALSE(rt.ui_panel_host("p0")->has_ready_live_frame());

    // Frame N: queue character 'B' into busy p0 while p0 stays in Generation::Drawing and p1/p2 stay idle.
    {
        int await_calls = 0;
        wait_clock.clock.on_await = [&](std::chrono::steady_clock::duration) {
            ++await_calls;
            if (await_calls == 1) {
                wait_clock.advance(4);
                return false;
            }
            return true;
        };
        io.AddInputCharacter('B');
        draw_frame();
        wait_clock.clock.on_await = nullptr;
    }
    REQUIRE(rt.ui_panel_host("p0")->busy());
    REQUIRE_FALSE(rt.ui_panel_host("p0")->has_ready_live_frame());
    REQUIRE(rt.ui_panel_host("p0")->piece_input().has_queued_action_batch());
    REQUIRE_FALSE(rt.ui_panel_host("p1")->busy());
    REQUIRE_FALSE(rt.ui_panel_host("p2")->busy());

    // Frame N+1 (zero new host events): busy p0 holds a queued batch, yet fast siblings p1 and p2
    // must still kick in parallel before p0 waits and publish on frame N+1.
    {
        int await_calls = 0;
        bool siblings_ready_during_p0 = false;
        wait_clock.clock.on_await = [&](std::chrono::steady_clock::duration remaining) {
            ++await_calls;
            siblings_ready_during_p0 = ready_before_publication(rt.ui_panel_host("p1")) &&
                                       ready_before_publication(rt.ui_panel_host("p2"));
            wait_clock.advance(remaining);
            return false;
        };
        draw_frame();
        wait_clock.clock.on_await = nullptr;

        CHECK(await_calls == 1);
        CHECK(siblings_ready_during_p0);
        CHECK_FALSE(rt.ui_panel_output("p0")->published);
        CHECK(rt.ui_panel_output("p1")->published);
        CHECK(rt.ui_panel_output("p2")->published);
    }

    // Let p0 finish its slow frame cleanly; the queued 'B' remains pending until p0 is idle,
    // then consumes and propagates "B" to p1 and p2 on the next frame.
    wait_until([&] {
        const auto* h0 = rt.ui_panel_host("p0");
        return rt.ui_panel_output("p0")->published && h0 && !h0->busy() && !h0->has_ready_live_frame();
    });
    CHECK(ses->values().value(state_ref("note")).get<std::string>().empty());
    CHECK_FALSE(rt.ui_panel_host("p0")->busy());
    CHECK(rt.ui_panel_host("p0")->piece_input().has_queued_action_batch());
    set_state("p0_scene_steps", 0);

    draw_frame();
    CHECK(rt.ui_panel_output("p0")->published);
    CHECK(ses->values().value(state_ref("note")).get<std::string>() == "B");
    CHECK(ses->values().value(state_ref("p1_saw_note")).get<std::string>() == "B");
    CHECK(ses->values().value(state_ref("p2_saw_note")).get<std::string>() == "B");

    // 4 (R3-F2): While p0 holds idle text focus and the pointer moves across blank margin outside
    // every UI panel (io.MouseDelta != 0), idle panels must still overlap in parallel and ready
    // siblings must still partition to index 0 ahead of idle p0.
    REQUIRE(caliper_ui::UiPieceInput::keyboard_captured(*contexts.imgui));
    REQUIRE(caliper_ui::UiPieceInput::keyboard_owner(*contexts.imgui) == &rt.ui_panel_host("p0")->piece_input());
    REQUIRE_FALSE(caliper_ui::UiPieceInput::has_pending_input(*contexts.imgui));

    // 4a: Parallel worker overlap under non-UI pointer motion.
    set_state("p0_scene_steps", 1);
    {
        int await_calls = 0;
        bool siblings_ready_during_p0 = false;
        wait_clock.clock.on_await = [&](std::chrono::steady_clock::duration remaining) {
            ++await_calls;
            siblings_ready_during_p0 = ready_before_publication(rt.ui_panel_host("p1")) &&
                                       ready_before_publication(rt.ui_panel_host("p2"));
            wait_clock.advance(remaining);
            return false;
        };
        draw_frame(outside_b, false, false, [&] {
            CHECK(io.MouseDelta.x != 0.0f);
            CHECK(io.MouseDelta.y != 0.0f);
            CHECK_FALSE(caliper_ui::UiPieceInput::has_pending_keyboard_input(*contexts.imgui));
        });
        wait_clock.clock.on_await = nullptr;

        CHECK(await_calls == 1);
        CHECK(siblings_ready_during_p0);
        CHECK_FALSE(rt.ui_panel_output("p0")->published);
        CHECK(rt.ui_panel_output("p1")->published);
        CHECK(rt.ui_panel_output("p2")->published);
        wait_until([&] {
            const auto* h0 = rt.ui_panel_host("p0");
            return h0 && !h0->busy() && !h0->has_ready_live_frame();
        });
        set_state("p0_scene_steps", 0);
    }

    // 4b: Ready sibling p1 partitions to index 0 ahead of idle focused p0 under non-UI pointer motion.
    REQUIRE(caliper_ui::UiPieceInput::keyboard_captured(*contexts.imgui));
    REQUIRE(caliper_ui::UiPieceInput::keyboard_owner(*contexts.imgui) == &rt.ui_panel_host("p0")->piece_input());
    set_state("p1_tag", 42);
    prepare_ready_panel("p1", p1_btn);
    CHECK(ses->values().value(state_ref("p1_out_tag")).get<int>() == 0);
    CHECK(ses->values().value(state_ref("p0_saw_tag")).get<int>() == 0);

    draw_frame(outside_a, false, false, [&] {
        CHECK(io.MouseDelta.x != 0.0f);
        CHECK(io.MouseDelta.y != 0.0f);
        CHECK(caliper_ui::UiPieceInput::keyboard_captured(*contexts.imgui));
        CHECK_FALSE(caliper_ui::UiPieceInput::has_pending_keyboard_input(*contexts.imgui));
    });
    CHECK(rt.ui_panel_output("p1")->published);
    CHECK(ses->values().value(state_ref("p1_out_tag")).get<int>() == 42);
    CHECK(ses->values().value(state_ref("p0_saw_tag")).get<int>() == 42);
}
