// A panel recovers from a failed guard and shows only complete frames.
#include "protocol/caliper_codes.gen.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/headless_imgui.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"
#include "../../../../tests/support/interface_engine/test_clock.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

using caliper_ui::test::draw_data_has_color;
using caliper_ui::test::draw_memory_frame;
using caliper_ui::test::HeadlessImGui;
using caliper_ui::test::ImGuiErrorCounter;

namespace {

bool draw_data_has_color_near(const ImDrawData* dd, ImU32 color, float min_x, float min_y) {
    if (!dd)
        return false;
    for (int i = 0; i < dd->CmdListsCount; ++i) {
        const ImDrawList* dl = dd->CmdLists[i];
        if (!dl)
            continue;
        for (int v = 0; v < dl->VtxBuffer.Size; ++v) {
            const ImDrawVert& vert = dl->VtxBuffer[v];
            if (vert.col == color && vert.pos.x >= min_x && vert.pos.y >= min_y)
                return true;
        }
    }
    return false;
}

struct VisibleColorOrder {
    bool found = false;
    std::size_t first_tri = 0;
    std::size_t last_tri = 0;
};

VisibleColorOrder draw_data_visible_color_order(const ImDrawData* dd, ImU32 color) {
    VisibleColorOrder res;
    if (!dd)
        return res;
    std::size_t seq = 0;
    for (int i = 0; i < dd->CmdListsCount; ++i) {
        const ImDrawList* dl = dd->CmdLists[i];
        if (!dl)
            continue;
        for (int c = 0; c < dl->CmdBuffer.Size; ++c) {
            const ImDrawCmd& cmd = dl->CmdBuffer[c];
            if (cmd.UserCallback != nullptr || cmd.ElemCount == 0)
                continue;
            for (unsigned int k = 0; k + 2 < cmd.ElemCount; k += 3) {
                ++seq;
                const ImDrawVert& v0 = dl->VtxBuffer[cmd.VtxOffset + dl->IdxBuffer[cmd.IdxOffset + k]];
                const ImDrawVert& v1 = dl->VtxBuffer[cmd.VtxOffset + dl->IdxBuffer[cmd.IdxOffset + k + 1]];
                const ImDrawVert& v2 = dl->VtxBuffer[cmd.VtxOffset + dl->IdxBuffer[cmd.IdxOffset + k + 2]];
                if (v0.col != color || v1.col != color || v2.col != color)
                    continue;
                const float x0 = std::max(cmd.ClipRect.x, std::min({v0.pos.x, v1.pos.x, v2.pos.x}));
                const float y0 = std::max(cmd.ClipRect.y, std::min({v0.pos.y, v1.pos.y, v2.pos.y}));
                const float x1 = std::min(cmd.ClipRect.z, std::max({v0.pos.x, v1.pos.x, v2.pos.x}));
                const float y1 = std::min(cmd.ClipRect.w, std::max({v0.pos.y, v1.pos.y, v2.pos.y}));
                if (x1 <= x0 || y1 <= y0)
                    continue;
                if (!res.found)
                    res.first_tri = seq;
                res.last_tri = seq;
                res.found = true;
            }
        }
    }
    return res;
}

}  // namespace

TEST_CASE("ui_piece: runaway guard unwinds partial draw, keeps last good frame, retries after GC, and shows error card on persistent fault") {
    HeadlessImGui ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    SUBCASE("transient single-frame guard spike unwinds partial output, holds relocated last good frame, and recovers next frame") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        if ctx.frame == 2 then
            canvas.begin("bad", 200, 120)
            canvas.rect_filled(10, 10, 80, 40, 0xFF0000FF)
            -- Trip the per-VM memory guard mid-canvas on frame 2 only.
            local _big = buffer.create(65 * 1024 * 1024)
            canvas.finish()
            return
        end
        canvas.begin("good", 200, 120)
        canvas.rect_filled(12, 14, 60, 30, 0xFF228844)
        canvas.finish()
        ui.text("Healthy frame " .. tostring(ctx.frame))
    end,
}
)luau";

        caliper_ui::UiFrameLimits lim;

        caliper_ui::UiPanelHost host;
        host.set_piece("prog_transient_spike", "sha256:transient_spike", src, lim);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        // Frame 1: healthy, populates last good frame cache.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
        ImGui::Begin("Recovery Host");
        caliper_ui::UiFrameInput in1;
        in1.panel_id = "p_rec";
        in1.frame = 1;
        const auto out1 = host.draw(ImVec2(20.0f, 30.0f), ImVec2(320.0f, 260.0f), in1, look);
        ImGui::End();
        ui.end_frame();

        CHECK_MESSAGE(out1.error.ok(), out1.error.code << ": " << out1.error.message);
        CHECK_FALSE(out1.error_card);
        CHECK_FALSE(out1.kept_last_good_frame);
        CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));

        // Frame 2: shifts panel origin and trips the memory guard mid-canvas.
        // Expect: bogus red rect unwound, GC runs, relocated green last-good frame held, zero error card.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
        ImGui::Begin("Recovery Host");
        caliper_ui::UiFrameInput in2;
        in2.panel_id = "p_rec";
        in2.frame = 2;
        const auto out2 = host.draw(ImVec2(120.0f, 90.0f), ImVec2(420.0f, 320.0f), in2, look);
        ImGui::End();
        ui.end_frame();

        CHECK_FALSE(out2.retried_after_gc);
        CHECK(out2.kept_last_good_frame);
        CHECK_FALSE(out2.error_card);
        CHECK(out2.error.code == caliper_codes::kProgramUiOverMemory);
        CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF0000FFu));
        CHECK(draw_data_has_color_near(ImGui::GetDrawData(), 0xFF228844u, 120.0f, 90.0f));

        // Frame 3: healthy again, resumes live drawing with zero error card.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
        ImGui::Begin("Recovery Host");
        caliper_ui::UiFrameInput in3;
        in3.panel_id = "p_rec";
        in3.frame = 3;
        const auto out3 = host.draw(ImVec2(120.0f, 90.0f), ImVec2(420.0f, 320.0f), in3, look);
        ImGui::End();
        ui.end_frame();

        CHECK_MESSAGE(out3.error.ok(), out3.error.code << ": " << out3.error.message);
        CHECK_FALSE(out3.error_card);
        CHECK_FALSE(out3.kept_last_good_frame);
        CHECK(draw_data_has_color_near(ImGui::GetDrawData(), 0xFF228844u, 120.0f, 90.0f));
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("post-GC retry restores memory-limited content") {
        // Allow 768 KiB above the loaded VM heap, which includes the host modules.
        // One 32,768-slot array (512 KiB) fits, but two arrays exceed the cap before GC.
        // UiPanelHost collects dead_junk after frame 2, then retries on frame 3.
        const std::string src = R"luau(
--!strict
local dead_junk: { number }? = nil
return {
    draw = function(ctx: UiContext): ()
        if ctx.frame == 1 then
            dead_junk = table.create(32768, 1.0)
            ui.text("Warmup")
            return
        end
        dead_junk = nil
        local burst = table.create(32768, 2.0)
        ui.text("Recovered " .. tostring(#burst))
    end,
}
)luau";

        caliper_ui::UiFrameLimits lim;

        caliper_ui::UiPanelHost host;
        host.set_piece("prog_gc_recover", "sha256:gc_recover", src, lim);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);
        const std::size_t loaded_heap = host.current_memory_bytes();
        MESSAGE("GC recovery loaded heap: " << loaded_heap << " bytes");
        lim.max_memory_bytes = loaded_heap + 768 * 1024;
        host.set_piece("prog_gc_recover", "sha256:gc_recover", src, lim);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        // Frame 1: builds stash under budget.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
        ImGui::Begin("GC Recover Host");
        caliper_ui::UiFrameInput in1;
        in1.frame = 1;
        const auto out1 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(450.0f, 320.0f), in1, look);
        ImGui::End();
        ui.end_frame();
        REQUIRE_MESSAGE(out1.error.ok(), out1.error.code << ": " << out1.error.message);
        CHECK_FALSE(out1.retried_after_gc);

        // Frame 2: trips the memory guard, collects dead_junk, and holds the last good frame.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
        ImGui::Begin("GC Recover Host");
        caliper_ui::UiFrameInput in2;
        in2.frame = 2;
        auto out2 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(450.0f, 320.0f), in2, look);
        ImGui::End();
        ui.end_frame();

        CHECK(out2.error.code == caliper_codes::kProgramUiOverMemory);
        CHECK(out2.kept_last_good_frame);
        CHECK_FALSE(out2.error_card);
        CHECK_FALSE(out2.retried_after_gc);
        // Frame 3: retries after collection and restores the content.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(480, 360));
        ImGui::Begin("Deferred Memory Retry");
        in2.frame = 3;
        out2 = host.draw(ImVec2(10, 20), ImVec2(450, 320), in2, look);
        ImGui::End();
        ui.end_frame();

        CHECK_MESSAGE(out2.error.ok(), out2.error.code << ": " << out2.error.message);
        CHECK_FALSE(out2.error_card);
        CHECK(out2.retried_after_gc);
        CHECK(out2.recovered_after_gc);
        CHECK_FALSE(out2.kept_last_good_frame);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("persistent runaway shows error card after holding last good frame and post-GC retry") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        if ctx.frame >= 2 then
            local _big = buffer.create(65 * 1024 * 1024)
        end
        canvas.begin("ok", 180, 80)
        canvas.rect_filled(4, 4, 40, 20, 0xFF3377AA)
        canvas.finish()
    end,
}
)luau";

        caliper_ui::UiFrameLimits lim;

        caliper_ui::UiPanelHost host;
        host.set_piece("prog_persistent", "sha256:persistent", src, lim);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        // Frame 1: good frame.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
        ImGui::Begin("Persistent Host");
        caliper_ui::UiFrameInput in1;
        in1.frame = 1;
        const auto out1 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(450.0f, 320.0f), in1, look);
        ImGui::End();
        ui.end_frame();
        CHECK(out1.error.ok());
        CHECK_FALSE(out1.error_card);

        // Frame 2: first runaway breach keeps the last good frame and collects.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
        ImGui::Begin("Persistent Host");
        caliper_ui::UiFrameInput in2;
        in2.frame = 2;
        const auto out2 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(450.0f, 320.0f), in2, look);
        ImGui::End();
        ui.end_frame();
        CHECK_FALSE(out2.retried_after_gc);
        CHECK(out2.kept_last_good_frame);
        CHECK_FALSE(out2.error_card);
        CHECK(out2.error.code == caliper_codes::kProgramUiOverMemory);

        // Frame 3: still runaway after post-GC retry -> shows error card and latches.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
        ImGui::Begin("Persistent Host");
        caliper_ui::UiFrameInput in3;
        in3.frame = 3;
        const auto out3 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(450.0f, 320.0f), in3, look);
        ImGui::End();
        ui.end_frame();
        CHECK(out3.retried_after_gc);
        CHECK_FALSE(out3.kept_last_good_frame);
        CHECK(out3.error_card);
        CHECK(out3.error.code == caliper_codes::kProgramUiOverMemory);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("frame above the 16 ms quality rule keeps drawing and shows slow-frame mark") {
        // The default quality rule is the 16 ms frame budget; it marks a slow frame and never stops it.
        const caliper_ui::UiFrameLimits defaults;
        CHECK(defaults.quality_frame_ms == doctest::Approx(16.0));

        ScopedUiClock clock(10);
        const std::string slow_src = R"luau(
return { draw = function(_ctx: UiContext): ()
    ui.text("Slow frame")
end }
)luau";

        caliper_ui::UiFrameLimits lim;
        lim.quality_frame_ms = 16.0;

        caliper_ui::UiPanelHost host;
        host.set_piece("prog_slow_ok", "sha256:slow_ok", slow_src, lim);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
        ImGui::Begin("Slow Frame Host");
        caliper_ui::UiFrameInput in;
        in.frame = 1;
        auto out = host.draw(ImVec2(10.0f, 20.0f), ImVec2(450.0f, 320.0f), in, look);
        ImGui::End();
        ui.end_frame();

        CHECK_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        CHECK_FALSE(out.error_card);
        CHECK(out.slow_frame);
        CHECK(out.overlapping_text.empty());
        CHECK(draw_data_has_color(ImGui::GetDrawData(), sternbild::col::warning));
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("scrolled child content survives deferred GC recovery") {
        const std::string src = R"luau(
--!strict
local dead_junk: { number }? = nil
return {
    draw = function(ctx: UiContext): ()
        if ctx.frame == 1 then
            dead_junk = table.create(32768, 1.0)
            ui.text("Warmup")
            return
        end
        ui.scroll("scroll_box", 280, 120, function(): ()
            canvas.begin("sc_canvas", 240, 60)
            canvas.rect_filled(4, 4, 80, 30, 0xFF44CC88)
            canvas.finish()
            dead_junk = nil
            local burst = table.create(32768, 2.0)
            ui.text("Scrolled recovered " .. tostring(#burst))
        end)
        if ui.begin_table("scroll_tbl", 1, { scroll_y = true, height = 60 }) then
            ui.table_setup_column("Col", 0)
            ui.table_next_row()
            ui.table_next_column()
            canvas.begin("tbl_canvas", 120, 24)
            canvas.rect_filled(2, 2, 40, 16, 0xFF8844CC)
            canvas.finish()
            ui.end_table()
        end
    end,
}
)luau";

        caliper_ui::UiFrameLimits lim;

        caliper_ui::UiPanelHost host;
        host.set_piece("prog_scroll_gc", "sha256:scroll_gc", src, lim);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);
        const std::size_t loaded_heap = host.current_memory_bytes();
        MESSAGE("Scrolled GC recovery loaded heap: " << loaded_heap << " bytes");
        // One 512 KiB array fits above the module baseline, but two arrays exceed the cap.
        lim.max_memory_bytes = loaded_heap + 768 * 1024;
        host.set_piece("prog_scroll_gc", "sha256:scroll_gc", src, lim);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
        ImGui::Begin("Scroll GC Host");
        caliper_ui::UiFrameInput in1;
        in1.frame = 1;
        const auto out1 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(450.0f, 320.0f), in1, look);
        ImGui::End();
        ui.end_frame();
        REQUIRE_MESSAGE(out1.error.ok(), out1.error.code << ": " << out1.error.message);
        CHECK_FALSE(out1.retried_after_gc);

        // Frame 2: trips the memory guard inside ui.scroll, restores child window state, and collects garbage.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
        ImGui::Begin("Scroll GC Host");
        caliper_ui::UiFrameInput in2;
        in2.frame = 2;
        auto out2 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(450.0f, 320.0f), in2, look);
        ImGui::End();
        ui.end_frame();

        CHECK(out2.error.code == caliper_codes::kProgramUiOverMemory);
        CHECK(out2.kept_last_good_frame);
        CHECK_FALSE(out2.error_card);
        CHECK_FALSE(out2.retried_after_gc);
        // Frame 3: retries ui.scroll after collection and restores the content.
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(480, 360));
        ImGui::Begin("Deferred Memory Retry");
        in2.frame = 3;
        out2 = host.draw(ImVec2(10, 20), ImVec2(450, 320), in2, look);
        ImGui::End();
        ui.end_frame();

        CHECK_MESSAGE(out2.error.ok(), out2.error.code << ": " << out2.error.message);
        CHECK(out2.retried_after_gc);
        CHECK(out2.recovered_after_gc);
        CHECK_FALSE(out2.error_card);
        CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF44CC88u));
        CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF8844CCu));
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

}

TEST_CASE("ui_piece: live native draws keep their state beyond the synchronous step bound") {
    // The loop exceeds the existing synchronous step bound without relying on a timing threshold.
    HeadlessImGui ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    const std::string src = R"luau(
--!strict
local frames = 0
return {
    draw = function(_ctx: UiContext): ()
        local acc = 0
        for _i = 1, 300000000 do
            acc += 1
        end
        frames += 1
        state.set("acc", acc)
        state.set("frames", frames)
        canvas.begin("slow", 180, 80)
        canvas.rect_filled(4, 4, 40, 20, 0xFF3377AA)
        canvas.finish()
    end,
}
)luau";

    caliper_ui::UiPanelHost host{caliper_ui::UiPanelHost::Mode::Live};
    host.set_piece("prog_slow_luau", "sha256:slow_luau", src);

    caliper_ui::UiFrameInput in;
    const auto draw = [&] {
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
        ImGui::Begin("Slow Luau Host");
        ++in.frame;
        const auto out = host.draw(ImVec2(10.0f, 20.0f), ImVec2(450.0f, 320.0f), in, look);
        ImGui::End();
        ui.end_frame();
        REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        REQUIRE_FALSE(out.error_card);
        return out;
    };
    for (std::uint64_t frame = 1; frame <= 2; ++frame) {
        CAPTURE(frame);
        auto out = draw();
        while (!out.published) {
            // The worker signals completion. Only a draw can publish the completed frame.
            while (host.busy() && !host.has_ready_live_frame()) std::this_thread::yield();
            out = draw();
        }
        CHECK_FALSE(out.kept_last_good_frame);
        CHECK_FALSE(out.retried_after_gc);
        CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF3377AAu));
        nlohmann::json acc;
        nlohmann::json frames;
        for (const auto& w : out.state_writes) {
            if (w.id == "acc") acc = w.value;
            if (w.id == "frames") frames = w.value;
        }
        CHECK(acc == 300000000);
        CHECK(frames == frame);
    }
    CHECK(host.diagnostic().ok());
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

TEST_CASE("ui_piece: without a kept frame, a memory breach retries once in the same frame and then shows the error card") {
    HeadlessImGui ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local _big = buffer.create(65 * 1024 * 1024)
    end,
}
)luau";
    caliper_ui::UiPanelHost host;
    host.set_piece("prog_retry", "sha256:retry", src);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

    const auto out1 = draw_memory_frame(ui, host, 1, look);
    CHECK(out1.error.code == caliper_codes::kProgramUiOverMemory);
    CHECK(out1.retried_after_gc);
    CHECK_FALSE(out1.recovered_after_gc);
    CHECK_FALSE(out1.kept_last_good_frame);
    CHECK(out1.error_card);
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

TEST_CASE("ui_piece: source and array guards are cumulative and survive pcall") {
    HeadlessImGui ui;
    for (const std::string operation : {
             "sources.tensor('x')", "sources.table('x')", "sources.resource('x')",
             "cmd.run('run.eval', {values={1,2}})"}) {
        CAPTURE(operation);
        caliper_ui::UiFrameLimits limits;
        limits.max_tensor_values = 3;
        limits.max_table_rows = 3;
        limits.max_resource_elements = 3;
        limits.max_cmd_array_values = 3;
        caliper_ui::UiPanelHost host;
        host.set_piece("cumulative", "h", "return {draw=function(ctx: UiContext) "
            "if ctx.frame > 1 then pcall(function() " + operation + "; " + operation +
            " end) end ui.text('Good frame') end}", limits);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
        for (std::uint64_t frame = 1; frame <= 3; ++frame) {
            ui.new_frame();
            ImGui::SetNextWindowSize(ImVec2(480, 360));
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::Begin("Cumulative Guards");
            caliper_ui::UiFrameInput input;
            input.frame = frame;
            input.tensors["x"].values = {1, 2};
            input.tensors["x"].shape = {2};
            input.tables["x"].columns = {"value"};
            input.tables["x"].rows = {{1}, {2}};
            input.resources["x"].values = {1, 2};
            const auto out = host.draw(ImVec2(10, 20), ImVec2(450, 320), input, {});
            ImGui::End();
            ui.end_frame();
            if (frame == 1) REQUIRE(out.error.ok());
            else {
                CHECK(out.error.code == caliper_codes::kProgramUiOverLimits);
                CHECK(out.kept_last_good_frame == (frame == 2));
                CHECK(out.error_card == (frame == 3));
                CHECK(out.retried_after_gc == (frame == 3));
                const char* key = operation.find("sources.tensor") == 0 ? "tensor_values" :
                    operation.find("sources.table") == 0 ? "table_rows" :
                    operation.find("sources.resource") == 0 ? "resource_elements" :
                    operation.find("cmd.run") == 0 ? "cmd_array_values" : nullptr;
                if (key) {
                    REQUIRE(out.guard_usage.count(key) == 1);
                    CHECK(out.guard_usage.at(key).used == 4);
                    CHECK(out.guard_usage.at(key).ratio > 1.0);
                }
            }
        }
    }
}

TEST_CASE("ui_piece: 256x256 map and 100,000-point script scene draw with zero refusal") {
    HeadlessImGui ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    SUBCASE("256x256 heatmap and 256x256 ui.image draw cleanly from bound tensor") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local t = sources.tensor("map256")
        if t == nil then
            ui.text("missing")
            return
        end
        if plot.begin("heat256", { width = 260, height = 260 }) then
            plot.heatmap("cells", t, { colormap = "viridis", scale_min = 0.0, scale_max = 1.0 })
            plot.finish()
        end
        ui.image("img256", t, { width = 256, height = 256, colormap = "magma", min = 0.0, max = 1.0 })
    end,
}
)luau";

        caliper_ui::UiPanelHost host;
        host.set_piece("prog_map_256", "sha256:map_256", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        caliper_ui::UiTensorData td;
        td.shape = {256, 256};
        td.dtype = "f32";
        td.values.resize(256u * 256u);
        for (int y = 0; y < 256; ++y) {
            for (int x = 0; x < 256; ++x) {
                td.values[static_cast<std::size_t>(y) * 256u + static_cast<std::size_t>(x)] =
                    static_cast<double>(x + y) / 510.0;
            }
        }

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(640.0f, 640.0f));
        ImGui::Begin("Map256 Host");
        caliper_ui::UiFrameInput in;
        in.panel_id = "p_map256";
        in.frame = 1;
        in.tensors["map256"] = std::move(td);
        const auto out = host.draw(ImVec2(8.0f, 8.0f), ImVec2(620.0f, 620.0f), in, look);
        ImGui::End();
        ui.end_frame();

        CHECK_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        CHECK_FALSE(out.error_card);
        REQUIRE(out.guard_usage.count("tensor_values") == 1);
        CHECK(out.guard_usage.at("tensor_values").used == 65536u);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("100,000-point Luau script scene.points draws with zero refusal") {
        const std::string src = R"luau(
--!strict
local N = 100000
local xs: { number } = table.create(N, 0.0)
local ys: { number } = table.create(N, 0.0)
local built = false

return {
    draw = function(_ctx: UiContext): ()
        if not built then
            for i = 1, N do
                local t = (i - 1) / (N - 1)
                xs[i] = -0.8 + 1.6 * ((i * 2654435761 % 65536) / 65535.0)
                ys[i] = -0.8 + 1.6 * t
            end
            built = true
        end
        if scene.begin("cloud100k", 380, 320, { center_x = 0.0, center_y = 0.0, half_height = 1.0, interactive = false }) then
            scene.points("pts", {
                xs = xs,
                ys = ys,
                color = theme.accent,
                size = 2.0,
            })
            scene.finish()
        end
    end,
}
)luau";

        caliper_ui::UiPanelHost host;
        host.set_piece("prog_scene_100k", "sha256:scene_100k", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
        ImGui::Begin("Scene100k Host");
        caliper_ui::UiFrameInput in;
        in.panel_id = "p_scene100k";
        in.frame = 1;
        const auto out = host.draw(ImVec2(8.0f, 8.0f), ImVec2(620.0f, 460.0f), in, look);
        ImGui::End();
        ui.end_frame();

        CHECK_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        CHECK_FALSE(out.error_card);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }
}

TEST_CASE("ui_piece: last good frame includes nested areas in overlap order") {
    ScopedUiClock clock(1);
    HeadlessImGui ui;
    ImGuiErrorCounter errors;
    caliper_ui::UiFrameLimits lim;
    lim.quality_frame_ms = 0.000001;
    caliper_ui::UiPanelHost host;
    host.set_piece("area_cache", "h", R"luau(
return {draw = function(ctx: UiContext)
    ui.area('under', 0, 0, 1, 1, {order=0, padding=0}, function()
        canvas.begin('c', 200, 120)
        canvas.rect_filled(0, 0, 160, 100, 0xFF228844)
        canvas.finish()
    end)
    ui.area('over', 0, 0, 1, 1, {order=1, padding=0}, function()
        canvas.begin('c', 200, 120)
        canvas.rect_filled(0, 0, 80, 60, 0xFF886622)
        canvas.finish()
    end)
    if ctx.frame == 2 then
        local _big = buffer.create(65 * 1024 * 1024)
    end
end}
)luau", lim);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    for (std::uint64_t frame = 1; frame <= 2; ++frame) {
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(640, 480));
        ImGui::Begin("Area Cache");
        caliper_ui::UiFrameInput input;
        input.frame = frame;
        const auto out = host.draw(ImVec2(20, 30), ImVec2(320, 260), input, {});
        ImGui::End();
        ui.end_frame();
        if (frame == 2) {
            CHECK(out.kept_last_good_frame);
            CHECK_FALSE(out.error_card);
        }
        if (frame == 1) {
            CHECK(out.slow_frame);
            REQUIRE(ImGui::GetDrawData()->CmdListsCount > 0);
            const ImDrawList* top = ImGui::GetDrawData()->CmdLists.back();
            bool has_warning = false;
            for (const ImDrawVert& vertex : top->VtxBuffer)
                has_warning = has_warning || vertex.col == sternbild::col::warning;
            CHECK(has_warning);
        }
        CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844));
        CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF886622));
        std::vector<ImU32> colors;
        for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
            for (const ImDrawVert& vertex : list->VtxBuffer)
                if ((vertex.col == 0xFF228844 || vertex.col == 0xFF886622) &&
                    (colors.empty() || colors.back() != vertex.col))
                    colors.push_back(vertex.col);
        REQUIRE(colors.size() == 2);
        CHECK(colors.front() == 0xFF228844);
        CHECK(colors.back() == 0xFF886622);
    }
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

TEST_CASE("ui_piece: control chrome restores style stacks after guard recovery") {
    HeadlessImGui ui;
    ImGuiErrorCounter errors;
    auto look = caliper_ui::sternbild_ui_look();
    look.ui_font = ImGui::GetIO().Fonts->Fonts[0];
    caliper_ui::UiPanelHost host;
    host.set_piece("control", "control", R"luau(
return {draw = function(ctx: UiContext)
    ui.text("First")
    if ctx.frame > 1 then local _big = buffer.create(65 * 1024 * 1024) end
end}
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    for (int frame = 1; frame <= 3; ++frame) {
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(480, 360));
        ImGui::Begin("Control Host");
        const int colors = GImGui->ColorStack.Size;
        const int styles = GImGui->StyleVarStack.Size;
        const int fonts = GImGui->FontStack.Size;
        caliper_ui::UiFrameInput input;
        input.control_chrome = true;
        input.frame = frame;
        const auto out = host.draw(ImVec2(20, 40), ImVec2(440, 320), input, look);
        CHECK(GImGui->ColorStack.Size == colors);
        CHECK(GImGui->StyleVarStack.Size == styles);
        CHECK(GImGui->FontStack.Size == fonts);
        if (frame == 1) CHECK(out.error.ok());
        if (frame == 2) CHECK(out.kept_last_good_frame);
        if (frame == 3) CHECK(out.error_card);
        ImGui::End();
        ui.end_frame();
    }
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

TEST_CASE("ui_piece: loading gate hides partial sources and swaps complete steps") {
    struct ExternalSources final : caliper_ui::UiSceneProvider {
        struct Snapshot : SourceSnapshot {
            std::vector<caliper::BoundSource> sources;
        };
        std::vector<caliper::BoundSource> sources;
        std::shared_ptr<const Snapshot> retained;
        bool borrowed = false;
        std::vector<caliper::BoundSource> panel_sources(std::string_view) const override {
            return borrowed ? std::vector<caliper::BoundSource>{} : sources;
        }
        std::vector<caliper::BoundSource> frame_sources() const override { return retained ? retained->sources : sources; }
        std::vector<caliper::BoundSource> current_sources(std::shared_ptr<const SourceSnapshot>) const override {
            return sources;
        }
        void begin_panel_frame() override { retained.reset(); }
        std::shared_ptr<const SourceSnapshot> snapshot_sources(std::string_view) const override {
            auto out = std::make_shared<Snapshot>();
            out->sources = frame_sources();
            return out;
        }
        void use_source_snapshot(std::shared_ptr<const SourceSnapshot> value) override {
            retained = std::static_pointer_cast<const Snapshot>(std::move(value));
        }
        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
            const caliper_ui::UiSceneOpts&, const caliper_ui::UiCanvasInput&,
            const caliper_ui::UiLookColors&) override { return {}; }
        void stage_points(std::string_view, const caliper_ui::UiScenePoints&) override {}
        void stage_lines(std::string_view, const caliper_ui::UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        caliper_ui::UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    } provider;
    bool external = false;
    SUBCASE("panel sources") {}
    SUBCASE("external program sources") { external = true; }
    SUBCASE("borrowed program sources") { external = true; provider.borrowed = true; }
    HeadlessImGui ui;
    caliper_ui::UiPanelHost host;
    if (external) host.set_scene_provider(&provider);
    host.set_piece("loading", "loading", R"luau(
--!strict
return { draw = function(ctx: UiContext): ()
    canvas.begin("step", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, if ctx.step == 2 then 0xFF2266CC else 0xFF228844)
    canvas.finish()
    state.set("visible_step", ctx.step or 0)
    if ui.button("Resume") then cmd.run("run.pause", { op = "resume" }) end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.panel_id = "main";
    input.bound_sources = {{"left", "left", caliper::SourceState::ready, 1},
                           {"right", "right", caliper::SourceState::pending, {}}};
    auto draw = [&] {
        provider.sources = input.bound_sources;
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(640, 480));
        ImGui::Begin("Gate Host");
        auto frame_input = input;
        if (external) frame_input.bound_sources.clear();
        auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), frame_input, caliper_ui::sternbild_ui_look());
        ImGui::End();
        ui.end_frame();
        return out;
    };
    auto out = draw();
    CHECK(out.loading);
    CHECK(out.source_gate.ready == 1);
    CHECK(out.source_gate.total == 2);
    CHECK(out.state_writes.empty());
    CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    input.bound_sources[1] = {"right", "right", caliper::SourceState::ready, 1};
    input.step = 1;
    out = draw();
    CHECK_FALSE(out.loading);
    CHECK(out.shown_step == 1);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    input.bound_sources[0].step = 2;
    input.bound_sources[1] = {"right", "right", caliper::SourceState::pending, {}};
    input.step = 2;
    out = draw();
    CHECK(out.loading);
    CHECK(out.kept_last_good_frame);
    CHECK(out.shown_step == 1);
    REQUIRE(out.state_writes.size() == 1);
    CHECK(out.state_writes.front().value == 1);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF2266CCu));
    const auto button = std::find_if(out.widgets.begin(), out.widgets.end(),
        [](const auto& widget) { return widget.label == "Resume"; });
    REQUIRE(button != out.widgets.end());
    ImGui::GetIO().AddMousePosEvent(button->rect[0] + button->rect[2] * 0.5f,
                                  button->rect[1] + button->rect[3] * 0.5f);
    draw();
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    draw();
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    out = draw();
    REQUIRE(out.commands.size() == 1);
    CHECK(out.commands.front().name == "run.pause");
    CHECK(out.commands.front().args["op"] == "resume");
    CHECK(out.shown_step == 1);
    // Own cadence: left@2 with right@1 swaps cleanly to shown_step 2.
    input.bound_sources[1] = {"right", "right", caliper::SourceState::ready, 1};
    out = draw();
    CHECK_FALSE(out.loading);
    CHECK(out.shown_step == 2);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF2266CCu));
    CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    input.bound_sources[1].step = 2;
    out = draw();
    CHECK_FALSE(out.loading);
    CHECK(out.shown_step == 2);
    // A backward cursor keeps the complete step 2 frame while step 1 arrives.
    input.cursor.live = false;
    input.cursor.step = 1;
    out = draw();
    CHECK(out.loading);
    CHECK(out.kept_last_good_frame);
    CHECK(out.shown_step == 2);
    // The kept frame says that it shows step 2 from this first held frame.
    CHECK(out.held_mark);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), sternbild::col::status_wait));
    // The step 1 data arrives: the panel shows step 1 and the plate goes.
    const auto step_two = input.bound_sources;
    input.bound_sources = {{"left", "left", caliper::SourceState::ready, 1},
                           {"right", "right", caliper::SourceState::ready, 1}};
    out = draw();
    CHECK(out.shown_step == 1);
    CHECK_FALSE(out.held_mark);
    CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), sternbild::col::status_wait));
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    // Back at step 2, the plate is absent in the frame that shows the cursor's step.
    input.bound_sources = step_two;
    input.cursor.step = 2;
    out = draw();
    CHECK(out.shown_step == 2);
    CHECK_FALSE(out.held_mark);
    CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), sternbild::col::status_wait));
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF2266CCu));
    input.cursor.live = true;
    input.bound_sources[1].state = caliper::SourceState::unavailable;
    out = draw();
    CHECK(out.empty_state);
    CHECK(out.source_gate.missing == "right");
    CHECK_FALSE(out.kept_last_good_frame);
    CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF2266CCu));
}

TEST_CASE("ui_piece: on-demand bound source returns nil without empty state and emits run.eval") {
    HeadlessImGui ui;
    caliper_ui::UiPanelHost host;
    host.set_piece("on_demand", "on_demand", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    canvas.begin("eval_canvas", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    local probs = sources.tensor("eval_probs")
    ui.text(if probs then "Evaluated" else "Pending Eval")
    state.set("shown_reply", if probs then probs.values[1] else -1)
    if probs == nil then
        cmd.run("run.eval", { input = { 1.0, 0.0 } })
    end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.panel_id = "draw";
    input.bound_sources = {{"eval_probs", "eval_probs", caliper::SourceState::unavailable, {}, true}};
    ui.new_frame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(640, 480));
    ImGui::Begin("On-Demand Gate");
    const auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
    ImGui::End();
    ui.end_frame();
    CHECK_FALSE(out.empty_state);
    CHECK_FALSE(out.loading);
    CHECK(out.source_gate.complete());
    CHECK(out.missing_sources.empty());
    CHECK(out.empty_sources == std::vector<std::string>{"eval_probs"});
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    REQUIRE(out.commands.size() == 1);
    CHECK(out.commands.front().name == "run.eval");
    auto draw = [&] {
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(640, 480));
        ImGui::Begin("On-Demand Gate");
        auto frame = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
        ImGui::End();
        ui.end_frame();
        return frame;
    };
    auto shown_reply = [](const caliper_ui::UiPanelDrawOutput& frame) {
        for (const auto& write : frame.state_writes)
            if (write.id == "shown_reply") return write.value.get<double>();
        return -2.0;
    };
    // What the host gives the evaluation slot. The run stands at step 30, and a reply carries the step
    // of the model that answered it, so every reply here is stamped 30.
    auto serve = [&](bool reply) {
        if (reply) {
            input.bound_sources = {{"eval_probs", "eval_probs", caliper::SourceState::ready, 30, true}};
            input.tensors["eval_probs"] = {{1}, "f64", {30.0}};
        } else {
            input.bound_sources = {{"eval_probs", "eval_probs", caliper::SourceState::unavailable, {}, true}};
            input.tensors.erase("eval_probs");
        }
    };
    // While the cursor follows the run, the nil-gated piece asks once, and the reply replaces the nil.
    input.cursor.live = true;
    input.cursor.step = 30;
    serve(false);
    const auto asked = draw();
    CHECK(shown_reply(asked) == -1.0);
    REQUIRE(asked.commands.size() == 1);
    CHECK(asked.commands.front().name == "run.eval");
    serve(true);
    const auto answered = draw();
    CHECK(shown_reply(answered) == 30.0);
    CHECK(answered.commands.empty());
    // At a held cursor before step 30 the host gives the slot the newest reply, because an evaluation
    // source that states no history reads its newest reply at any cursor; at a held cursor the reply
    // gives the gate no step (test_resolve.cpp, "a held cursor reads the newest evaluation reply ...").
    // This test checks the piece side: the piece shows that reply, asks nothing, and its frame is
    // neither loading nor marked as held.
    for (const std::int64_t step : {10, 1}) {
        CAPTURE(step);
        input.cursor.live = false;
        input.cursor.step = step;
        for (int frame = 0; frame < 2; ++frame) {
            CAPTURE(frame);
            input.bound_sources = {{"eval_probs", "eval_probs", caliper::SourceState::ready, {}, true}};
            input.tensors["eval_probs"] = {{1}, "f64", {30.0}};
            const auto held = draw();
            CHECK(shown_reply(held) == 30.0);
            CHECK(held.commands.empty());
            CHECK_FALSE(held.loading);
            CHECK_FALSE(held.held_mark);
        }
    }
}

TEST_CASE("ui_piece: dynamic missing source cannot expose candidate pixels") {
    HeadlessImGui ui;
    caliper_ui::UiPanelHost host;
    host.set_piece("dynamic", "dynamic", R"luau(
--!strict
return { draw = function(ctx: UiContext): ()
    canvas.begin("partial", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    local value = sources.tensor("undeclared")
    ui.text(if value then "Present" else "Absent")
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    ui.new_frame();
    ImGui::Begin("Dynamic Gate");
    const auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), {}, caliper_ui::sternbild_ui_look());
    ImGui::End();
    ui.end_frame();
    CHECK(out.empty_state);
    CHECK_FALSE(out.missing_sources.empty());
    CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
}

TEST_CASE("ui_piece: a held upload preserves newer state edits at publication") {
    struct UploadProvider final : caliper_ui::UiSceneProvider {
        bool complete = false;
        std::function<bool()> end_panel_frame() override { return [this] { return complete; }; }
        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
            const caliper_ui::UiSceneOpts&, const caliper_ui::UiCanvasInput&,
            const caliper_ui::UiLookColors&) override { return {}; }
        void stage_points(std::string_view, const caliper_ui::UiScenePoints&) override {}
        void stage_lines(std::string_view, const caliper_ui::UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        caliper_ui::UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    } provider;
    HeadlessImGui ui;
    caliper_ui::UiPanelHost host;
    host.set_scene_provider(&provider);
    host.set_piece("echo", "echo", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    state.set("probe_x", state.get("probe_x"))
    state.set("probe_y", state.get("probe_y"))
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
    input.states = {{"probe_x", 9}, {"probe_y", 21}};
    auto draw = [&] {
        ui.new_frame();
        ImGui::Begin("Upload Edit");
        auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
        ImGui::End();
        ui.end_frame();
        return out;
    };
    // The script runs once with x 9 and its frame waits for the upload.
    const auto waiting = draw();
    REQUIRE(waiting.loading);
    REQUIRE(waiting.state_writes.empty());
    input.states["probe_x"] = 10;
    provider.complete = true;
    const auto out = draw();
    REQUIRE_FALSE(out.loading);
    REQUIRE(host.frames_drawn() == 1);
    // probe_x and probe_y were written together in the stale frame; drop both so related keys cannot mix.
    CHECK(out.state_writes.empty());
}

TEST_CASE("ui_piece: upload completion precedes whole-frame publication") {
    struct UploadProvider final : caliper_ui::UiSceneProvider {
        bool complete = false;
        std::function<bool()> end_panel_frame() override { return [this] { return complete; }; }
        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
            const caliper_ui::UiSceneOpts&, const caliper_ui::UiCanvasInput&,
            const caliper_ui::UiLookColors&) override { return {}; }
        void stage_points(std::string_view, const caliper_ui::UiScenePoints&) override {}
        void stage_lines(std::string_view, const caliper_ui::UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        caliper_ui::UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    } provider;
    HeadlessImGui ui;
    caliper_ui::UiPanelHost host;
    host.set_scene_provider(&provider);
    host.set_piece("upload", "upload", R"luau(
--!strict
return { draw = function(ctx: UiContext): ()
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, if ctx.step == 5 then 0xFF2266CC else 0xFF228844)
    canvas.text(190, 70, "Clipped Candidate Label", theme.text)
    canvas.finish()
    state.set("visible_step", ctx.step or 0)
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
    auto draw = [&] {
        ui.new_frame();
        ImGui::Begin("Upload Gate");
        auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
        ImGui::End();
        ui.end_frame();
        return out;
    };
    for (int frame = 0; frame < 3; ++frame) {
        const auto out = draw();
        CHECK(out.loading);
        CHECK(out.state_writes.empty());
        CHECK(host.frames_drawn() == 0);
        CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    }
    provider.complete = true;
    const auto out = draw();
    CHECK_FALSE(out.loading);
    CHECK(out.shown_step == 4);
    CHECK(out.state_writes.size() == 1);
    CHECK(host.frames_drawn() == 1);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    CHECK_FALSE(out.clipped_text.empty());
    provider.complete = false;
    input.bound_sources.front().step = 5;
    CHECK(draw().loading);
    // The cursor returns to the resident step during the upload. The frame of step 5 still comes first, because its
    // script read the input that arrived before it.
    input.bound_sources.front().step = 4;
    CHECK(draw().shown_step == 4);
    provider.complete = true;
    const auto late = draw();
    CHECK(late.shown_step == 5);
    REQUIRE(late.state_writes.size() == 1);
    CHECK(late.state_writes.front().value == 5);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF2266CCu));
    const auto scrub = draw();
    CHECK_FALSE(scrub.loading);
    CHECK_FALSE(scrub.kept_last_good_frame);
    CHECK(scrub.shown_step == 4);
    REQUIRE(scrub.state_writes.size() == 1);
    CHECK(scrub.state_writes.front().value == 4);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF2266CCu));
}

// A browser page moves its own cursor before the reply for the new step arrives. The script then runs on the last
// complete snapshot with the cursor of that snapshot, and the slider keeps the step of the person.
TEST_CASE("ui_piece: a slider keeps its step while the script runs on the shown snapshot") {
    HeadlessImGui ui;
    caliper_ui::UiPanelHost host;
    host.set_piece("scrub", "scrub", R"luau(
--!strict
return { draw = function(ctx: UiContext): ()
    local left = sources.tensor("left")
    state.set("cursor", cursor.get().step)
    local step, changed = ui.slider_int("##step", cursor.get().step, 1, 9)
    if changed then cursor.set(step) end
    state.set("handle", step)
    state.set("label", ctx.step or -1)
    state.set("data", if left then left.values[1] else -1)
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    std::int64_t spacing = 1;   // between the steps that the run keeps
    std::int64_t page = 5;
    const auto ask = [&](std::int64_t step) {
        page = step / spacing * spacing;
        input.page_cursor.reset();
        if (page == input.cursor.step) return;
        input.page_cursor = input.cursor;
        input.page_cursor->step = page;
    };
    const auto reply = [&](std::int64_t step, caliper::SourceState state = caliper::SourceState::ready) {
        input.cursor = {step, 1, 9, /*live=*/false};
        input.cursor.has_history = true;
        input.bound_sources = {{"left", "left", state, state == caliper::SourceState::ready ? std::optional(step) : std::nullopt}};
        input.tensors["left"] = {{1}, "f64", {static_cast<double>(step)}};
        input.step = step;
        ++input.source_revision;
        ask(page);
    };
    const auto draw = [&] {
        ui.new_frame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({640, 480});
        ImGui::Begin("Scrub");
        const auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
        ImGui::End();
        ui.end_frame();
        for (const auto& write : out.cursor_writes) ask(*write.step);
        return out;
    };
    const auto check = [&](std::int64_t handle, std::int64_t data, std::optional<std::int64_t> wanted = std::nullopt) {
        const bool waits = input.page_cursor.has_value();
        const auto out = draw();
        REQUIRE(out.state_writes.size() == 4);
        for (const auto& write : out.state_writes) {
            CAPTURE(write.id);
            CHECK(write.value == (write.id == "handle" ? handle : data));
        }
        CHECK(out.shown_step == data);
        CHECK(page == wanted.value_or(handle));
        CHECK(out.held_mark == waits);
    };
    reply(5);
    const auto first = draw();
    REQUIRE(first.widgets.size() == 1);
    const auto rect = first.widgets.front().rect;
    const auto point = [&](std::int64_t step) {
        ImGui::GetIO().AddMousePosEvent(rect[0] + rect[2] * (static_cast<float>(step) - 0.5f) / 9.0f, rect[1] + rect[3] / 2);
    };
    point(5);
    check(5, 5);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    check(5, 5);
    // The pointer moves to both sides of the snapshot, and no reply arrives.
    for (const std::int64_t step : {2, 9, 3}) {
        point(step);
        check(step, 5);
        check(step, 5);
    }
    // The reply for step 9 replaces the data, although the pointer is now at step 3. Its sources arrive one frame later.
    reply(9, caliper::SourceState::pending);
    check(3, 5);
    reply(9);
    check(3, 9);
    // The slider does not go back to the data after the release.
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    check(3, 9);
    check(3, 9);
    reply(3);
    check(3, 3);

    SUBCASE("another control moves the cursor") {
        point(7);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        check(7, 3);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        check(7, 3);
        ask(4);
        const auto out = draw();
        for (const auto& write : out.state_writes) CHECK(write.value == 3);
        CHECK(page == 4);
    }

    // The run keeps each third step. The slider shows the step of the data as soon as the reply arrives.
    SUBCASE("the run does not keep the step of the slider") {
        spacing = 3;
        point(8);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        check(8, 3, 6);
        check(8, 3, 6);
        reply(6);
        check(6, 6);
    }
}

// An evaluation source that states no history reads its newest reply at any cursor, so the resolver
// gives it no gate step at any cursor (test_resolve.cpp, "a held cursor reads the newest evaluation
// reply ..."). Its content does not depend on the cursor: when the cursor holds, the panel makes no new
// frame for it, and its shown frame carries no held mark, also while an upload is still pending.
TEST_CASE("ui_piece: a newest evaluation reply keeps its frame unmarked when the cursor holds") {
    struct UploadProvider final : caliper_ui::UiSceneProvider {
        bool complete = true;
        std::function<bool()> end_panel_frame() override { return [this] { return complete; }; }
        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
            const caliper_ui::UiSceneOpts&, const caliper_ui::UiCanvasInput&,
            const caliper_ui::UiLookColors&) override { return {}; }
        void stage_points(std::string_view, const caliper_ui::UiScenePoints&) override {}
        void stage_lines(std::string_view, const caliper_ui::UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        caliper_ui::UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    } provider;
    HeadlessImGui ui;
    caliper_ui::UiPanelHost host;
    host.set_scene_provider(&provider);
    host.set_piece("newest", "newest", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local probs = sources.tensor("probs")
    canvas.begin("reply", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, if probs and probs.values[1] == 2 then 0xFF2266CC else 0xFF228844)
    canvas.finish()
    state.set("shown_reply", if probs then probs.values[1] else -1)
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    // The reply that answered at step 48, as the resolver gives it: ready, on demand, no gate step.
    input.bound_sources = {{"eval_reply", "probs", caliper::SourceState::ready, {}, true}};
    input.tensors["probs"] = {{1}, "f64", {1.0}};
    input.source_revision = 1;
    input.cursor.live = true;
    input.cursor.step = 48;
    auto draw = [&] {
        ui.new_frame();
        ImGui::Begin("Newest Reply");
        auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
        ImGui::End();
        ui.end_frame();
        return out;
    };
    // The first frame is published in the second draw.
    draw();
    auto live = draw();
    REQUIRE_FALSE(live.loading);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    // The cursor holds at step 20 while an upload of the scene provider is still pending.
    provider.complete = false;
    input.cursor.live = false;
    input.cursor.step = 20;
    for (int frame = 0; frame < 3; ++frame) {
        CAPTURE(frame);
        const auto held = draw();
        CHECK_FALSE(held.held_mark);
        CHECK_FALSE(held.loading);
        CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    }
    // A new reply at the held cursor makes a new frame; while it uploads, the shown frame stays unmarked.
    input.tensors["probs"] = {{1}, "f64", {2.0}};
    input.source_revision = 2;
    const auto arriving = draw();
    CHECK_FALSE(arriving.held_mark);
    provider.complete = true;
    const auto answered = draw();
    CHECK_FALSE(answered.loading);
    CHECK_FALSE(answered.held_mark);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF2266CCu));
}

// A panel that mixes a timed source with a newest evaluation reply takes its gate step from the timed
// source. A move of the cursor to another step of that source is a real step change: while the new
// frame uploads, the panel keeps its frame and marks it with the step it shows.
TEST_CASE("ui_piece: a panel that mixes a timed source with a newest reply holds on a real step change") {
    struct UploadProvider final : caliper_ui::UiSceneProvider {
        bool complete = true;
        std::function<bool()> end_panel_frame() override { return [this] { return complete; }; }
        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
            const caliper_ui::UiSceneOpts&, const caliper_ui::UiCanvasInput&,
            const caliper_ui::UiLookColors&) override { return {}; }
        void stage_points(std::string_view, const caliper_ui::UiScenePoints&) override {}
        void stage_lines(std::string_view, const caliper_ui::UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        caliper_ui::UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    } provider;
    HeadlessImGui ui;
    caliper_ui::UiPanelHost host;
    host.set_scene_provider(&provider);
    host.set_piece("mixed", "mixed", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local left = sources.tensor("left")
    local probs = sources.tensor("probs")
    canvas.begin("mixed", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, if left and left.values[1] == 20 then 0xFF2266CC else 0xFF228844)
    canvas.finish()
    state.set("shown_reply", if probs then probs.values[1] else -1)
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.bound_sources = {{"left", "left", caliper::SourceState::ready, 48},
                           {"eval_reply", "probs", caliper::SourceState::ready, {}, true}};
    input.tensors["left"] = {{1}, "f64", {48.0}};
    input.tensors["probs"] = {{1}, "f64", {1.0}};
    input.source_revision = 1;
    input.cursor.live = true;
    input.cursor.step = 48;
    auto draw = [&] {
        ui.new_frame();
        ImGui::Begin("Mixed Panel");
        auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
        ImGui::End();
        ui.end_frame();
        return out;
    };
    auto live = draw();
    REQUIRE_FALSE(live.loading);
    CHECK(live.shown_step == 48);
    // The cursor holds at step 20, where the timed source has another value, while an upload is pending.
    provider.complete = false;
    input.cursor.live = false;
    input.cursor.step = 20;
    input.bound_sources[0].step = 20;
    input.tensors["left"] = {{1}, "f64", {20.0}};
    input.source_revision = 2;
    const auto held = draw();
    CHECK(held.loading);
    CHECK(held.kept_last_good_frame);
    CHECK(held.held_mark);
    CHECK(held.shown_step == 48);
    provider.complete = true;
    const auto shown = draw();
    CHECK_FALSE(shown.loading);
    CHECK_FALSE(shown.held_mark);
    CHECK(shown.shown_step == 20);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF2266CCu));
}

TEST_CASE("ui_piece: ui.scan_progress keeps the last good frame and draws a thin recompute bar above cached content") {
    for (const bool flush_padding : {false, true}) {
        CAPTURE(flush_padding);
        HeadlessImGui ui;
        caliper_ui::UiPanelHost host;
        host.set_piece("scan_recompute", "scan_recompute", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local done = state_typed.int("done", 0)
        local total = state_typed.int("total", 4)
        local color = state_typed.int("color", 0xFF228844)
        ui.scan_progress(done, total)
        local w, h = ui.avail_size()
        canvas.begin("stage", w, h)
        canvas.rect_filled(0, 0, w, h, color)
        canvas.finish()
    end,
}
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

        caliper_ui::UiFrameInput input;
        input.panel_id = "scan_panel";
        input.width = 292.0f;
        input.height = 172.0f;
        input.flush_padding = flush_padding;
        input.step = 10;
        input.cursor.step = 10;
        input.cursor.latest = 10;
        input.cursor.live = true;
        input.bound_sources = {{"src", "src", caliper::SourceState::ready, 10}};

        auto draw = [&]() {
            ++input.frame;
            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(320.0f, 200.0f));
            ImGui::Begin("ScanProgressHost");
            const auto out = host.draw(ImVec2(8.0f, 8.0f), ImVec2(300.0f, 180.0f), input, caliper_ui::sternbild_ui_look());
            ImGui::End();
            ui.end_frame();
            return out;
        };

        // First load before any complete frame exists: shows the loading surface, not the partial draw.
        input.states = {{"done", 0}, {"total", 4}, {"color", 0xFF228844u}};
        auto out = draw();
        CHECK(out.loading);
        CHECK_FALSE(out.kept_last_good_frame);
        CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));

        // Complete initial frame: shows the complete color with no recompute mark.
        input.states = {{"done", 4}, {"total", 4}, {"color", 0xFF228844u}};
        out = draw();
        CHECK_FALSE(out.loading);
        CHECK_FALSE(out.kept_last_good_frame);
        CHECK_FALSE(out.held_mark);
        CHECK(draw_data_visible_color_order(ImGui::GetDrawData(), 0xFF228844u).found);
        CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), sternbild::col::status_wait));

        // Recompute in flight: keeps the last good frame on screen, rejects the partial color,
        // and draws an unclipped thin status_wait bar strictly after the cached frame in ImDrawData order.
        input.states = {{"done", 1}, {"total", 4}, {"color", 0xFFAA3311u}};
        out = draw();
        CHECK(out.loading);
        CHECK(out.kept_last_good_frame);
        CHECK(out.held_mark);
        CHECK(out.held_stage.id == caliper::LoadStageId::scan);
        REQUIRE(out.held_stage.units.has_value());
        CHECK(out.held_stage.units->done == 1);
        CHECK(out.held_stage.units->total == 4);
        CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFFAA3311u));
        const auto cached_order = draw_data_visible_color_order(ImGui::GetDrawData(), 0xFF228844u);
        const auto bar_order = draw_data_visible_color_order(ImGui::GetDrawData(), sternbild::col::status_wait);
        REQUIRE(cached_order.found);
        REQUIRE(bar_order.found);
        CHECK(bar_order.first_tri > cached_order.last_tri);

        // Recompute complete: swaps in one frame to the new complete color and clears the recompute bar.
        input.states = {{"done", 4}, {"total", 4}, {"color", 0xFF2266CCu}};
        out = draw();
        CHECK_FALSE(out.loading);
        CHECK_FALSE(out.kept_last_good_frame);
        CHECK_FALSE(out.held_mark);
        CHECK(draw_data_visible_color_order(ImGui::GetDrawData(), 0xFF2266CCu).found);
        CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
        CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), sternbild::col::status_wait));
    }
}

TEST_CASE("ui_piece: a held upload filters stale pick writes, commands, and paired state writes") {
    struct UploadProvider final : caliper_ui::UiSceneProvider {
        bool complete = false;
        std::function<bool()> end_panel_frame() override { return [this] { return complete; }; }
        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
            const caliper_ui::UiSceneOpts&, const caliper_ui::UiCanvasInput&,
            const caliper_ui::UiLookColors&) override { return {}; }
        void stage_points(std::string_view, const caliper_ui::UiScenePoints&) override {}
        void stage_lines(std::string_view, const caliper_ui::UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        caliper_ui::UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    };

    auto make_pick = [](std::string space, std::int64_t key) {
        caliper_ui::UiPickData pk;
        pk.space = std::move(space);
        pk.key = caliper_ui::UiPickKey::from_int(key);
        pk.keys = {*pk.key};
        pk.index = key;
        return pk;
    };

    SUBCASE("pick writes drop on external edit to target space and survive when uncontested") {
        UploadProvider provider;
        HeadlessImGui ui;
        caliper_ui::UiPanelHost host;
        host.set_scene_provider(&provider);
        host.set_piece("upload_pick", "upload_pick", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    picks.select({ space = "items", key = 2 })
end }
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
        caliper_ui::UiFrameInput input;
        input.panel_id = "upload_panel";
        input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
        input.key_spaces["items"].selection = make_pick("items", 0);
        input.key_spaces["items"].selection_seq = 1;
        input.key_spaces["other"].selection = make_pick("other", 10);
        input.key_spaces["other"].selection_seq = 1;
        auto draw = [&] {
            ui.new_frame();
            ImGui::Begin("Upload Pick");
            auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
            ImGui::End();
            ui.end_frame();
            return out;
        };

        const auto waiting = draw();
        REQUIRE(waiting.loading);
        REQUIRE(waiting.pick_writes.empty());
        input.key_spaces["items"].selection = make_pick("items", 1);
        input.key_spaces["items"].selection_seq = 2;
        provider.complete = true;
        const auto dropped = draw();
        REQUIRE_FALSE(dropped.loading);
        CHECK(dropped.pick_writes.empty());
        CHECK_FALSE(dropped.pick_write.has_value());

        // Trigger a new held upload on a new revision; edit only an unrelated space while waiting.
        provider.complete = false;
        input.source_revision = 2;
        const auto waiting2 = draw();
        REQUIRE(waiting2.loading);
        input.key_spaces["other"].selection = make_pick("other", 11);
        input.key_spaces["other"].selection_seq = 2;
        provider.complete = true;
        const auto kept = draw();
        REQUIRE_FALSE(kept.loading);
        REQUIRE(kept.pick_writes.size() == 1);
        REQUIRE(kept.pick_write.has_value());
        CHECK(kept.pick_writes.front().space == "items");
        CHECK(kept.pick_writes.front().fields["key"] == 2);
        CHECK(kept.pick_write->fields["key"] == 2);
    }

    SUBCASE("clear-all pick write drops when any space or legacy selection changes") {
        UploadProvider provider;
        HeadlessImGui ui;
        caliper_ui::UiPanelHost host;
        host.set_scene_provider(&provider);
        host.set_piece("upload_clear_all", "upload_clear_all", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    picks.select(nil)
end }
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
        caliper_ui::UiFrameInput input;
        input.panel_id = "upload_panel";
        input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
        input.selections = {{"other_panel", {{"space", "items"}, {"key", 1}}}};
        auto draw = [&] {
            ui.new_frame();
            ImGui::Begin("Upload Clear");
            auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
            ImGui::End();
            ui.end_frame();
            return out;
        };

        REQUIRE(draw().loading);
        input.selections["other_panel"]["key"] = 2;
        provider.complete = true;
        const auto out = draw();
        REQUIRE_FALSE(out.loading);
        CHECK(out.pick_writes.empty());
        CHECK_FALSE(out.pick_write.has_value());
    }

    SUBCASE("cmd.run commands drop when read state, selection, or run changes before promotion") {
        for (const int mode : {0, 1, 2, 3}) {
            CAPTURE(mode);
            UploadProvider provider;
            HeadlessImGui ui;
            caliper_ui::UiPanelHost host;
            host.set_scene_provider(&provider);
            host.set_piece("upload_cmd", "upload_cmd", R"luau(
--!strict
return { draw = function(ctx: UiContext): ()
    local x = state.get("probe_x") :: number
    local sel = picks.selection("items")
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, if ctx.run == "run_b" then 0xFF2266CC else 0xFF228844)
    canvas.finish()
    if ctx.run == "run_a" then
        cmd.run("run.set_param", { x = x, sel = if sel and sel.key then sel.key else -1 })
    end
end }
)luau");
            REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
            caliper_ui::UiFrameInput input;
            input.panel_id = "upload_cmd_panel";
            input.run = "run_a";
            input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
            input.states = {{"probe_x", 9}, {"other_k", 1}};
            input.key_spaces["items"].selection = make_pick("items", 5);
            input.key_spaces["items"].selection_seq = 1;
            auto draw = [&] {
                ui.new_frame();
                ImGui::Begin("Upload Cmd");
                auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
                ImGui::End();
                ui.end_frame();
                return out;
            };

            const auto waiting = draw();
            REQUIRE(waiting.loading);
            REQUIRE(waiting.commands.empty());
            if (mode == 0) input.states["probe_x"] = 10;
            else if (mode == 1) {
                input.key_spaces["items"].selection = make_pick("items", 6);
                input.key_spaces["items"].selection_seq = 2;
            } else if (mode == 2) input.run = "run_b";
            else input.states["other_k"] = 99;  // unrelated unread key

            provider.complete = true;
            const auto out = draw();
            REQUIRE_FALSE(out.loading);
            if (mode == 3) {
                REQUIRE(out.commands.size() == 1);
                CHECK(out.commands_queued == 1);
                CHECK(out.commands.front().args["x"] == 9);
                CHECK(out.commands.front().args["sel"] == 5);
            } else {
                CHECK(out.commands.empty());
                CHECK(out.commands_queued == 0);
                if (mode == 2) {
                    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF2266CCu));
                    CHECK_FALSE(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
                }
            }
        }
    }

    SUBCASE("paired state writes drop atomically while private scan keys survive") {
        UploadProvider provider;
        HeadlessImGui ui;
        caliper_ui::UiPanelHost host;
        host.set_scene_provider(&provider);
        host.set_piece("upload_scan_atomic", "upload_scan_atomic", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local acc = state.get("scan_acc") :: number?
    if not acc then
        state.set("scan_acc", 7)
        ui.scan_progress(1, 2)
        return
    end
    local k1 = state.get("k1") :: number
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    state.set("k1", k1 + 1)
    state.set("k2", k1 * 10 + acc)
end }
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
        caliper_ui::UiFrameInput input;
        input.panel_id = "upload_atomic_panel";
        input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
        input.states = {{"k1", 1}, {"k2", 10}};
        auto draw = [&] {
            ui.new_frame();
            ImGui::Begin("Upload Atomic");
            auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
            ImGui::End();
            ui.end_frame();
            return out;
        };

        // Frame 1: scan stage privately stages scan_acc = 7.
        const auto scan = draw();
        REQUIRE(scan.loading);
        REQUIRE(scan.state_writes.empty());

        // Frame 2: final frame completes scan and waits for GPU upload with k1=1, writing k1=2, k2=17.
        const auto waiting = draw();
        REQUIRE(waiting.loading);
        REQUIRE(waiting.state_writes.empty());

        // External edit changes k1 -> 3 while upload waits.
        input.states["k1"] = 3;
        provider.complete = true;
        const auto out = draw();
        REQUIRE_FALSE(out.loading);
        // Non-scan k1 and k2 drop together; private scan_acc is preserved.
        REQUIRE(out.state_writes.size() == 1);
        CHECK(out.state_writes.front().id == "scan_acc");
        CHECK(out.state_writes.front().value == 7);
    }

    SUBCASE("held upload closes key-mask frame immediately on shared host and promotes or discards captures (R2-F1, R3-F1)") {
        struct SharedMaskUploadProvider final : caliper_ui::UiSceneProvider {
            bool complete = false;
            bool frame_active = false;
            int begins = 0;
            int commits = 0;
            int rollbacks = 0;
            std::set<std::string> skipped;
            std::set<std::string> next_mutated_spaces;
            std::map<std::string, std::shared_ptr<const int>> captures;
            std::map<std::string, int> applied_captures;

            std::function<bool()> end_panel_frame() override { return [this] { return complete; }; }
            BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
                const caliper_ui::UiSceneOpts&, const caliper_ui::UiCanvasInput&,
                const caliper_ui::UiLookColors&) override { return {}; }
            void stage_points(std::string_view, const caliper_ui::UiScenePoints&) override {}
            void stage_lines(std::string_view, const caliper_ui::UiSceneLines&) override {}
            std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
            std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
            caliper_ui::UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
            void abort_viewport() override {}
            bool begin_key_mask_frame() override {
                if (frame_active) return false;
                frame_active = true;
                ++begins;
                return true;
            }
            void finish_key_mask_frame(bool commit) override {
                frame_active = false;
                if (commit) ++commits;
                else ++rollbacks;
            }
            void skip_key_mask_merge(const std::set<std::string>& spaces) override {
                skipped.insert(spaces.begin(), spaces.end());
            }
            std::set<std::string> mutated_key_mask_spaces() const override { return next_mutated_spaces; }
            std::shared_ptr<const void> capture_key_mask_selection(const std::string& space) override {
                const auto it = captures.find(space);
                return it == captures.end() ? nullptr : it->second;
            }
            void apply_captured_key_mask(const std::string& space,
                                         const std::shared_ptr<const void>& capture) override {
                if (capture) applied_captures[space] = *static_cast<const int*>(capture.get());
            }
        };

        // 1) Shared synchronous host: Panel A enters wait_for_sources with NO mutated GPU masks;
        //    frame unconditionally rolls back immediately so mirrored CPU picks never leak, and
        //    sibling Panel B draws cleanly with no error card.
        {
            SharedMaskUploadProvider provider;
            HeadlessImGui ui;
            caliper_ui::UiPanelHost panel_a;
            caliper_ui::UiPanelHost panel_b;
            panel_a.set_scene_provider(&provider);
            panel_b.set_scene_provider(&provider);
            panel_a.set_piece("shared_a_nomask", "shared_a_nomask", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local gain = params.get("gain") or 0
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    state.set("y", gain * 2)
    cursor.set({ step = 7 })
end }
)luau");
            panel_b.set_piece("shared_b", "shared_b", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    ui.text("Sibling B")
    state.set("b_ok", 1)
end }
)luau");
            caliper_ui::UiFrameInput input_a;
            input_a.panel_id = "panel_a";
            input_a.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
            input_a.params = {{"gain", 2.0}, {"other", 1.0}};
            input_a.cursor.has_history = true;
            input_a.cursor.steps = {4, 7};
            input_a.cursor.step = 4;
            input_a.cursor.live = false;

            caliper_ui::UiFrameInput input_b;
            input_b.panel_id = "panel_b";

            ui.new_frame();
            ImGui::Begin("Shared No Mask");
            const auto wait_a = panel_a.draw(ImVec2(20, 30), ImVec2(300, 220), input_a, caliper_ui::sternbild_ui_look());
            CHECK(wait_a.loading);
            CHECK_FALSE(provider.frame_active);
            CHECK(provider.begins == 1);
            CHECK(provider.commits == 0);
            CHECK(provider.rollbacks == 1);
            const auto draw_b = panel_b.draw(ImVec2(320, 30), ImVec2(600, 220), input_b, caliper_ui::sternbild_ui_look());
            ImGui::End();
            ui.end_frame();
            CHECK(draw_b.error.ok());
            CHECK_FALSE(draw_b.error_card);
            CHECK_FALSE(provider.frame_active);
            CHECK(provider.commits == 1);
            CHECK(provider.rollbacks == 1);
            REQUIRE(draw_b.state_writes.size() == 1);
            CHECK(draw_b.state_writes.front().id == "b_ok");

            input_a.params["other"] = 9.0;
            provider.complete = true;
            ui.new_frame();
            ImGui::Begin("Shared No Mask Promote");
            const auto promoted = panel_a.draw(ImVec2(20, 30), ImVec2(300, 220), input_a, caliper_ui::sternbild_ui_look());
            ImGui::End();
            ui.end_frame();
            REQUIRE_FALSE(promoted.loading);
            CHECK(promoted.state_writes.size() == 1);
            REQUIRE(promoted.cursor_writes.size() == 1);
            CHECK(promoted.cursor_writes.front().step == 7);
            CHECK(provider.applied_captures.empty());
        }

        // 2) Shared synchronous host: Panel A mutates GPU mask "items" during wait_for_sources.
        //    Mask rolls back immediately on Frame 1 so Panel B draws cleanly; clean promotion re-applies capture.
        {
            SharedMaskUploadProvider provider;
            provider.next_mutated_spaces = {"items"};
            provider.captures["items"] = std::make_shared<const int>(5);
            HeadlessImGui ui;
            caliper_ui::UiPanelHost panel_a;
            caliper_ui::UiPanelHost panel_b;
            panel_a.set_scene_provider(&provider);
            panel_b.set_scene_provider(&provider);
            panel_a.set_piece("shared_a_mask_ok", "shared_a_mask_ok", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    state.set("from_a", 1)
end }
)luau");
            panel_b.set_piece("shared_b_mask", "shared_b_mask", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    ui.text("Sibling B")
end }
)luau");
            caliper_ui::UiFrameInput input_a;
            input_a.panel_id = "panel_a";
            input_a.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
            caliper_ui::UiFrameInput input_b;
            input_b.panel_id = "panel_b";

            ui.new_frame();
            ImGui::Begin("Shared Mutated Promote");
            const auto wait_a = panel_a.draw(ImVec2(20, 30), ImVec2(300, 220), input_a, caliper_ui::sternbild_ui_look());
            CHECK(wait_a.loading);
            CHECK_FALSE(provider.frame_active);
            CHECK(provider.commits == 0);
            CHECK(provider.rollbacks == 1);
            provider.next_mutated_spaces.clear();
            const auto draw_b = panel_b.draw(ImVec2(320, 30), ImVec2(600, 220), input_b, caliper_ui::sternbild_ui_look());
            ImGui::End();
            ui.end_frame();
            CHECK(draw_b.error.ok());
            CHECK_FALSE(draw_b.error_card);
            CHECK(provider.commits == 1);

            // Clean promotion re-applies the captured post-gesture selection for "items".
            provider.complete = true;
            ui.new_frame();
            ImGui::Begin("Shared Mutated Promote 2");
            const auto promoted = panel_a.draw(ImVec2(20, 30), ImVec2(300, 220), input_a, caliper_ui::sternbild_ui_look());
            ImGui::End();
            ui.end_frame();
            REQUIRE_FALSE(promoted.loading);
            CHECK(promoted.state_writes.size() == 1);
            REQUIRE(provider.applied_captures.count("items") == 1);
            CHECK(provider.applied_captures["items"] == 5);
            CHECK(provider.captures["items"].use_count() == 1);
        }

        // 3) Stale promotion discards pending mask capture without modifying provider or setting skip-all.
        {
            SharedMaskUploadProvider provider;
            provider.next_mutated_spaces = {"items"};
            provider.captures["items"] = std::make_shared<const int>(5);
            HeadlessImGui ui;
            caliper_ui::UiPanelHost host;
            host.set_scene_provider(&provider);
            host.set_piece("upload_mask_stale", "upload_mask_stale", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local gain = params.get("gain") or 0
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    state.set("y", gain * 2)
    cursor.set({ step = 7 })
    cmd.run("run.set_param", { gain = gain })
end }
)luau");
            REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
            caliper_ui::UiFrameInput input;
            input.panel_id = "mask_panel";
            input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
            input.params = {{"gain", 2.0}};
            input.cursor.has_history = true;
            input.cursor.steps = {4, 7};
            input.cursor.step = 4;
            input.cursor.live = false;
            auto draw = [&] {
                ui.new_frame();
                ImGui::Begin("Mask Stale");
                auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
                ImGui::End();
                ui.end_frame();
                return out;
            };

            const auto waiting = draw();
            REQUIRE(waiting.loading);
            CHECK_FALSE(provider.frame_active);
            CHECK(provider.begins == 1);
            CHECK(provider.commits == 0);
            CHECK(provider.rollbacks == 1);
            CHECK(provider.captures["items"].use_count() == 2);

            // External edit to read param "gain" while upload waits.
            input.params["gain"] = 5.0;
            provider.complete = true;
            const auto promoted = draw();
            REQUIRE_FALSE(promoted.loading);
            CHECK(promoted.state_writes.empty());
            CHECK(promoted.cursor_writes.empty());
            CHECK(promoted.commands.empty());
            CHECK(promoted.commands_queued == 0);
            CHECK(provider.applied_captures.empty());
            CHECK(provider.captures["items"].use_count() == 1);
            CHECK(provider.skipped.count("") == 0);
        }

        // 4) set_scene_provider(nullptr) or swap during a held upload discards the pending frame and capture.
        {
            SharedMaskUploadProvider old_provider;
            SharedMaskUploadProvider new_provider;
            old_provider.next_mutated_spaces = {"items"};
            old_provider.captures["items"] = std::make_shared<const int>(5);
            new_provider.complete = true;
            HeadlessImGui ui;
            caliper_ui::UiPanelHost host;
            host.set_scene_provider(&old_provider);
            host.set_piece("upload_swap_provider", "upload_swap_provider", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local tag = state.get("tag") :: number
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    state.set("out_tag", tag)
end }
)luau");
            caliper_ui::UiFrameInput input;
            input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
            input.states = {{"tag", 1}};

            auto draw = [&] {
                ui.new_frame();
                ImGui::Begin("Swap Provider");
                auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
                ImGui::End();
                ui.end_frame();
                return out;
            };

            const auto waiting = draw();
            REQUIRE(waiting.loading);
            CHECK_FALSE(old_provider.frame_active);
            CHECK(old_provider.rollbacks == 1);
            CHECK(old_provider.captures["items"].use_count() == 2);

            // Detach provider while upload is held; pending frame & mask capture must be cleared.
            host.set_scene_provider(nullptr);
            CHECK(old_provider.captures["items"].use_count() == 1);
            host.set_scene_provider(&new_provider);
            input.states["tag"] = 2;
            const auto fresh = draw();
            REQUIRE_FALSE(fresh.loading);
            CHECK(new_provider.applied_captures.empty());
            REQUIRE(fresh.state_writes.size() == 1);
            CHECK(fresh.state_writes.front().id == "out_tag");
            CHECK(fresh.state_writes.front().value == 2);
        }

        // 5) Teardown/reset paths (reset_frames, set_piece, set_refused, set_foreign_review, ~UiPanelHost)
        //    never leave an open key-mask frame on the provider and release held captures.
        for (const int teardown : {0, 1, 2, 3, 4}) {
            CAPTURE(teardown);
            SharedMaskUploadProvider provider;
            provider.next_mutated_spaces = {"items"};
            provider.captures["items"] = std::make_shared<const int>(5);
            HeadlessImGui ui;
            {
                caliper_ui::UiPanelHost host;
                host.set_scene_provider(&provider);
                host.set_piece("upload_teardown", "upload_teardown", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
end }
)luau");
                caliper_ui::UiFrameInput input;
                input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
                ui.new_frame();
                ImGui::Begin("Teardown");
                const auto waiting = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
                ImGui::End();
                ui.end_frame();
                REQUIRE(waiting.loading);
                CHECK_FALSE(provider.frame_active);
                CHECK(provider.commits == 0);
                CHECK(provider.rollbacks == 1);

                if (teardown == 0) host.reset_frames();
                else if (teardown == 1) host.set_piece("other", "other", "return { draw = function(_ctx: UiContext) end }");
                else if (teardown == 2) host.set_refused("refused", {"E_REFUSED", "Refused"});
                else if (teardown == 3) {
                    caliper_ui::UiForeignReviewInfo info;
                    info.program_id = "foreign";
                    host.set_foreign_review(std::move(info));
                }
            }
            CHECK_FALSE(provider.frame_active);
            CHECK(provider.commits == 0);
            CHECK(provider.rollbacks == 1);
            CHECK(provider.applied_captures.empty());
            CHECK(provider.captures["items"].use_count() == 1);
        }
    }

    SUBCASE("synchronous multi-stage scan uses first-touch per-dependency baselines without false reset (R2-F2)") {
        HeadlessImGui ui;
        caliper_ui::UiPanelHost host;
        host.set_piece("sync_multistage_baseline", "sync_multistage_baseline", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local stage = (state.get("scan_stage") :: number?) or 0
    if stage == 0 then
        local ka = state.get("k_a") :: number
        state.set("scan_stage", 1)
        state.set("seen_a", ka)
        cmd.run("run.eval", { stage = 0 })
        ui.scan_progress(1, 3)
        return
    elseif stage == 1 then
        local kb = state.get("k_b") :: number
        local pb = params.get("p_b") or 0
        local sel = picks.selection("ks_b")
        local sel_key = if sel and sel.key then sel.key else -1
        state.set("scan_stage", 2)
        state.set("seen_b", kb)
        state.set("seen_p", pb)
        state.set("seen_ks", sel_key)
        cmd.run("run.eval", { stage = 1 })
        ui.scan_progress(2, 3)
        return
    end
    local seen_a = state.get("seen_a") :: number
    local seen_b = state.get("seen_b") :: number
    local seen_p = state.get("seen_p") :: number
    local seen_ks = state.get("seen_ks") :: number
    state.set("summary", seen_a * 1000 + seen_b * 10 + seen_p + seen_ks)
    ui.text("Done")
end }
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

        caliper_ui::UiFrameInput input;
        input.panel_id = "sync_scan_panel";
        input.run = "run_a";
        input.states = {{"k_a", 1}, {"k_b", 10}};
        input.params = {{"p_b", 1.0}};
        input.key_spaces["ks_b"].selection = make_pick("ks_b", 1);
        input.key_spaces["ks_b"].selection_seq = 1;

        auto draw = [&] {
            ui.new_frame();
            ImGui::Begin("Sync MultiStage");
            auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
            ImGui::End();
            ui.end_frame();
            return out;
        };

        // Stage 0 reads only k_a (not k_b, p_b, or ks_b).
        const auto s0 = draw();
        REQUIRE(s0.loading);
        REQUIRE(s0.commands.size() == 1);
        CHECK(s0.commands.front().args["stage"] == 0);

        // Between Stage 0 and Stage 1, edit k_b, p_b, and ks_b externally before Stage 1 touches them.
        input.states["k_b"] = 20;
        input.params["p_b"] = 2.0;
        input.key_spaces["ks_b"].selection = make_pick("ks_b", 3);
        input.key_spaces["ks_b"].selection_seq = 2;

        // Stage 1 reads k_b=20, p_b=2.0, ks_b=3 and must record those as first-touch baselines.
        const auto s1 = draw();
        REQUIRE(s1.loading);
        REQUIRE(s1.commands.size() == 1);
        CHECK(s1.commands.front().args["stage"] == 1);

        // Stage 2 completes cleanly without falsely resetting back to Stage 0.
        const auto done = draw();
        REQUIRE_FALSE(done.loading);
        bool saw_summary = false;
        for (const auto& w : done.state_writes) {
            if (w.id == "seen_b") CHECK(w.value == 20);
            if (w.id == "seen_p") CHECK(w.value == 2.0);
            if (w.id == "seen_ks") CHECK(w.value == 3);
            if (w.id == "summary") {
                saw_summary = true;
                CHECK(w.value == 1000 + 200 + 2 + 3);
            }
        }
        CHECK(saw_summary);

        // Now verify that changing k_b AFTER Stage 1 touched it DOES invalidate before Stage 2.
        const auto s0_b = draw();
        REQUIRE(s0_b.loading);
        REQUIRE(s0_b.commands.size() == 1);
        CHECK(s0_b.commands.front().args["stage"] == 0);

        input.states["k_b"] = 25;
        const auto s1_b = draw();
        REQUIRE(s1_b.loading);
        REQUIRE(s1_b.commands.size() == 1);
        CHECK(s1_b.commands.front().args["stage"] == 1);

        // External edit to k_b after Stage 1 read it must reset back to Stage 0.
        input.states["k_b"] = 30;
        const auto restarted = draw();
        REQUIRE(restarted.loading);
        REQUIRE(restarted.commands.size() == 1);
        CHECK(restarted.commands.front().args["stage"] == 0);
    }

    SUBCASE("held upload cross-run scan invalidation, final-frame overwrite, and external scan edit (F4)") {
        // 1) Cross-run switch invalidates held frame and clears staged scan keys (zero leak into run_b).
        {
            UploadProvider provider;
            HeadlessImGui ui;
            caliper_ui::UiPanelHost host;
            host.set_scene_provider(&provider);
            host.set_piece("upload_cross_run_scan", "upload_cross_run_scan", R"luau(
--!strict
return { draw = function(ctx: UiContext): ()
    local acc = state.get("scan_acc") :: string?
    if not acc then
        state.set("scan_acc", (ctx.run or "") .. "_staged")
        ui.scan_progress(1, 2)
        return
    end
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, if ctx.run == "run_b" then 0xFF2266CC else 0xFF228844)
    canvas.finish()
    state.set("published_acc", acc)
end }
)luau");
            REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
            caliper_ui::UiFrameInput input;
            input.run = "run_a";
            input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
            auto draw = [&] {
                ui.new_frame();
                ImGui::Begin("Cross Run Scan");
                auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
                ImGui::End();
                ui.end_frame();
                return out;
            };

            REQUIRE(draw().loading);   // Stage 0 on run_a stages scan_acc = "run_a_staged".
            REQUIRE(draw().loading);   // Final frame on run_a waits for upload.

            // Switch to run_b before upload completes: pending frame invalidates and scan clears.
            input.run = "run_b";
            provider.complete = true;
            const auto stage0_b = draw();
            REQUIRE(stage0_b.loading);
            CHECK(stage0_b.state_writes.empty());

            // Next draw completes run_b cleanly with "run_b_staged" (never "run_a_staged").
            const auto done_b = draw();
            REQUIRE_FALSE(done_b.loading);
            bool saw_scan = false;
            bool saw_pub = false;
            for (const auto& w : done_b.state_writes) {
                if (w.id == "scan_acc") {
                    saw_scan = true;
                    CHECK(w.value == "run_b_staged");
                }
                if (w.id == "published_acc") {
                    saw_pub = true;
                    CHECK(w.value == "run_b_staged");
                }
            }
            CHECK(saw_scan);
            CHECK(saw_pub);
        }

        // 2) Stale final-frame overwrite of a scan key drops; only uncorrupted staged value survives.
        {
            UploadProvider provider;
            HeadlessImGui ui;
            caliper_ui::UiPanelHost host;
            host.set_scene_provider(&provider);
            host.set_piece("upload_scan_overwrite", "upload_scan_overwrite", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local acc = state.get("scan_acc") :: number?
    if not acc then
        state.set("scan_acc", 7)
        ui.scan_progress(1, 2)
        return
    end
    local k1 = state.get("k1") :: number
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    state.set("scan_acc", k1 * 100)
    state.set("k2", k1 * 10 + acc)
end }
)luau");
            caliper_ui::UiFrameInput input;
            input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
            input.states = {{"k1", 1}, {"k2", 0}};
            auto draw = [&] {
                ui.new_frame();
                ImGui::Begin("Scan Overwrite");
                auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
                ImGui::End();
                ui.end_frame();
                return out;
            };

            REQUIRE(draw().loading);  // Stage 0 stages scan_acc = 7.
            REQUIRE(draw().loading);  // Final frame waits with k1 = 1, writing scan_acc = 100, k2 = 17.
            input.states["k1"] = 3;
            provider.complete = true;
            const auto out = draw();
            REQUIRE_FALSE(out.loading);
            REQUIRE(out.state_writes.size() == 1);
            CHECK(out.state_writes.front().id == "scan_acc");
            CHECK(out.state_writes.front().value == 7);
        }

        // 3) External display edit to scan_acc while upload waits wins over staged scan_acc.
        {
            UploadProvider provider;
            HeadlessImGui ui;
            caliper_ui::UiPanelHost host;
            host.set_scene_provider(&provider);
            host.set_piece("upload_scan_ext_edit", "upload_scan_ext_edit", R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local acc = state.get("scan_acc") :: number?
    if not acc then
        state.set("scan_acc", 7)
        ui.scan_progress(1, 2)
        return
    end
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
    state.set("derived", acc * 2)
end }
)luau");
            caliper_ui::UiFrameInput input;
            input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
            auto draw = [&] {
                ui.new_frame();
                ImGui::Begin("Scan Ext Edit");
                auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
                ImGui::End();
                ui.end_frame();
                return out;
            };

            REQUIRE(draw().loading);  // Stage 0 stages scan_acc = 7.
            REQUIRE(draw().loading);  // Final frame waits for upload.
            input.states["scan_acc"] = 99;
            provider.complete = true;
            const auto out = draw();
            REQUIRE_FALSE(out.loading);
            CHECK(out.state_writes.empty());
        }
    }
}
