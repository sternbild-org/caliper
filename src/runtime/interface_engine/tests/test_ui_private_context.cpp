// Each panel draws in private contexts, and the display shows only the complete frames of its script.
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_live.h"
#include "runtime/interface_engine/ui_snapshot_filter.h"
#include "runtime/ui/sternbild_theme.h"
#include "../../../../tests/support/interface_engine/panel_surface.h"
#include "../../../../tests/support/interface_engine/test_tooltip_output.h"

#include <doctest/doctest.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

using caliper_ui::test::draw_live_until;
using caliper_ui::test::drew_color;
using caliper_ui::test::PanelSurface;
using caliper_ui::test::popup_clip;
using caliper_ui::test::wrote;

TEST_CASE("ui_piece: empty and failed private frames preserve neighboring output") {
    PanelSurface surface;
    auto* const host_imgui = ImGui::GetCurrentContext();
    auto* const host_plot = ImPlot::GetCurrentContext();
    auto* const host_plot3d = ImPlot3D::GetCurrentContext();
    caliper_ui::UiPanelHost first, second;
    const std::string first_source = R"luau(
return { draw = function(ctx: UiContext)
    if ctx.frame == 2 then return end
    ui.area("part", 0, 0, 1, 1, function()
        canvas.begin("ink", 90, 90)
        canvas.rect_filled(0, 0, 60, 60, 0xFF228844)
        if ctx.frame == 3 then error("private draw failed") end
        canvas.finish()
    end)
end }
)luau";
    first.set_piece("first", "first", first_source);
    second.set_piece("second", "second", R"luau(
return { draw = function(_ctx: UiContext)
    canvas.begin("ink", 90, 90)
    canvas.rect_filled(0, 0, 60, 60, 0xFF4455AA)
    canvas.finish()
end }
)luau");
    REQUIRE_MESSAGE(first.diagnostic().ok(), first.diagnostic().message);
    REQUIRE_MESSAGE(second.diagnostic().ok(), second.diagnostic().message);

    caliper_ui::UiFrameInput input;
    for (input.frame = 1; input.frame <= 5; ++input.frame) {
        // Script errors latch. A replacement source can publish a new frame.
        if (input.frame == 5)
            first.set_piece("first", "first-replacement", first_source);
        surface.begin({3, 3}, false);
        const auto left = first.draw({12, 12}, {220, 220}, input, {});
        CHECK(ImGui::GetCurrentContext() == host_imgui);
        CHECK(ImPlot::GetCurrentContext() == host_plot);
        CHECK(ImPlot3D::GetCurrentContext() == host_plot3d);
        const auto right = second.draw({240, 12}, {480, 220}, input, {});
        surface.end();
        CHECK(right.error.ok());
        CHECK(left.error_card == (input.frame == 3 || input.frame == 4));
        CHECK(drew_color(0xFF228844u) == (input.frame == 1 || input.frame == 5));
        CHECK(drew_color(0xFF4455AAu));
    }
}

TEST_CASE("ui_piece: an empty private frame permits the same-frame guard retry") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host;
    host.set_piece("guard", "guard", R"luau(
return { draw = function(ctx: UiContext)
    if ctx.frame == 1 then return end
    local _big = buffer.create(65 * 1024 * 1024)
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    const auto draw = [&] {
        surface.begin({3, 3}, false);
        ++input.frame;
        const auto out = host.draw({12, 12}, {240, 220}, input, {});
        surface.end();
        return out;
    };
    const auto empty = draw();
    REQUIRE_MESSAGE(empty.error.ok(), empty.error.message);
    CHECK_FALSE(empty.loading);
    CHECK_FALSE(empty.partial_frame);
    const auto failed = draw();
    CHECK(failed.error.code == caliper_codes::kProgramUiOverMemory);
    CHECK(failed.retried_after_gc);
    CHECK_FALSE(failed.kept_last_good_frame);
    CHECK(failed.error_card);
}

static constexpr char kScrollSource[] = R"luau(
local function rows()
    for i = 1, 40 do ui.text("Line " .. tostring(i)) end
end
return { draw = function(_ctx: UiContext)
    if state.get("nested") then
        if state.get("overlap") then
            ui.area("behind", 0, 0, 0.5, 0.5, { interactive = false }, function() end)
        end
        ui.area("nested", 0.1, 0.1, 0.55, 0.65, { scroll = true }, function()
            if state.get("clipped") then
                canvas.reserve("clipped", 40, 40)
                canvas.rect_filled(-60, -60, 10, 10, 0xFF228844)
                canvas.finish()
            elseif not state.get("empty") then
                rows()
            end
        end)
        if state.get("paint") then
            canvas.reserve("paint", 220, 110)
            canvas.rect_filled(state.get("x") :: number, state.get("y") :: number, 2, 2, 0xFF228844)
            canvas.finish()
        end
        ui.dummy(1, 400)
    elseif not state.get("empty") then
        ui.button("Visible Content")
        rows()
    end
end }
)luau";

TEST_CASE("ui_piece: a scrollbar cannot retain an empty frame for a new bound source") {
    enum class Case { Outer, ParentList, ChildList, Clipped, Paint };
    Case example = Case::Outer;
    SUBCASE("the wheel scrolls the outer body") { example = Case::Outer; }
    SUBCASE("the wheel scrolls an area with its bar on the parent list") { example = Case::ParentList; }
    SUBCASE("an overlapping sibling keeps the wheel target's bar on the child list") { example = Case::ChildList; }
    SUBCASE("the canvas clip excludes the entire rectangle") { example = Case::Clipped; }
    SUBCASE("the parent paints inside the child track") { example = Case::Paint; }

    PanelSurface surface;
    caliper_ui::UiPanelHost host;
    host.set_piece("scroll source", "scroll source", kScrollSource);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    const bool nested = example != Case::Outer;
    const bool wheel = example != Case::Clipped && example != Case::Paint;
    input.states["nested"] = nested;
    input.states["overlap"] = example == Case::ChildList;
    const auto draw = [&] {
        surface.begin({80, 60}, false);
        ++input.frame;
        const auto result = host.draw({12, 12}, {280, 162}, input, {});
        surface.end();
        REQUIRE_MESSAGE(result.error.ok(), result.error.message);
        return result;
    };

    draw();
    draw();
    if (wheel) ImGui::GetIO().AddMouseWheelEvent(0, -1);
    input.bound_sources = {{"slot", "input", caliper::SourceState::ready, 1}};
    const auto shown = draw();
    REQUIRE_FALSE(shown.partial_frame);
    REQUIRE(shown.shown_step == 1);
    REQUIRE_FALSE(shown.widgets.empty());

    const auto check_bar = [&] {
        const caliper_ui::UiPieceContextScope scope(host);
        ImGuiWindow* target = nullptr;
        for (auto* window : ImGui::GetCurrentContext()->Windows) {
            const std::string_view name(window->Name);
            if (window->Active && name.find(nested ? "##area_nested" : "##ui_piece_body") != name.npos)
                target = window;
        }
        REQUIRE(target);
        REQUIRE(target->ScrollbarY);
        auto* outer = nested ? target->ParentWindow : target;
        REQUIRE(outer->ScrollbarY);
        const ImRect track = ImGui::GetWindowScrollbarRect(target, ImGuiAxis_Y);
        const auto has_track = [&](const ImDrawList* list) {
            for (const auto& v : list->VtxBuffer)
                if (v.col == ImGui::GetColorU32(ImGuiCol_ScrollbarBg) && track.Contains(v.pos)) return true;
            return false;
        };
        REQUIRE(has_track(example == Case::ChildList ? target->DrawList : outer->DrawList));
        if (wheel) CHECK(target->Scroll.y > 0);
        return track;
    };
    const auto track = check_bar();
    input.states["empty"] = true;
    input.states["clipped"] = example == Case::Clipped;
    input.states["paint"] = example == Case::Paint;
    input.states["x"] = track.GetCenter().x - 1;
    input.states["y"] = track.GetCenter().y - 1;
    input.bound_sources.front().step = 2;
    const auto next = draw();
    const auto current = check_bar();
    if (!wheel) {
        const caliper_ui::UiPieceContextScope scope(host);
        bool found = false;
        for (const auto* list : ImGui::GetDrawData()->CmdLists) {
            for (const auto& cmd : list->CmdBuffer) {
                const ImRect clip(cmd.ClipRect);
                for (unsigned i = 0; i < cmd.ElemCount; ++i) {
                    const auto& v = list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + i]];
                    if (v.col != 0xFF228844u) continue;
                    found = true;
                    REQUIRE(clip.GetWidth() > 0);
                    REQUIRE(clip.GetHeight() > 0);
                    if (example == Case::Paint) {
                        CHECK(clip.Contains(v.pos));
                        CHECK(current.Contains(v.pos));
                    } else {
                        CHECK(v.pos.x < clip.Min.x);
                        CHECK(v.pos.y < clip.Min.y);
                    }
                }
            }
        }
        REQUIRE(found);
    }
    if (example == Case::Paint) {
        CHECK_FALSE(next.partial_frame);
        CHECK(next.shown_step == 2);
        CHECK(drew_color(0xFF228844u));
    } else {
        CHECK(next.partial_frame);
        CHECK(next.source_gate.unavailable);
        CHECK(next.source_gate.missing == "View Frame Cache Unavailable");
        CHECK(next.shown_step != 2);
    }
}

TEST_CASE("ui_piece: overlay-only output cannot retain a new bound source") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host;
    host.set_piece("overlay source", "overlay source", R"luau(
return { draw = function(_ctx: UiContext)
    if state.get("bound") and not sources.tensor("image") then return end
    canvas.reserve("hover", 100, 60)
    canvas.finish()
    ui.tooltip("Hover surface")
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.flush_padding = true;
    const auto draw = [&](ImVec2 pointer) {
        surface.begin(pointer, false);
        ++input.frame;
        const auto output = host.draw({12, 12}, {280, 162}, input, {});
        surface.end();
        REQUIRE_MESSAGE(output.error.ok(), output.error.message);
        return output;
    };
    const auto check_overlay_only = [&] {
        const caliper_ui::UiPieceContextScope scope(host);
        const auto& lists = ImGui::GetDrawData()->CmdLists;
        REQUIRE(std::any_of(lists.begin(), lists.end(), caliper_test::tooltip_paints));
        const auto& windows = ImGui::GetCurrentContext()->Windows;
        const auto body = std::find_if(windows.begin(), windows.end(), [](const ImGuiWindow* window) {
            return window->Active && std::string_view(window->Name).find("##ui_piece_body") != std::string_view::npos;
        });
        REQUIRE(body != windows.end());
        const auto& commands = (*body)->DrawList->CmdBuffer;
        REQUIRE(std::none_of(commands.begin(), commands.end(), [](const ImDrawCmd& command) {
            return command.ElemCount != 0 || command.UserCallback != nullptr;
        }));
    };

    draw({3, 3});
    const ImVec2 at_hover{50, 50};
    // ImGui measures the tooltip before it paints it.
    draw(at_hover);
    const auto immediate = draw(at_hover);
    REQUIRE_FALSE(immediate.loading);
    REQUIRE_FALSE(immediate.partial_frame);
    check_overlay_only();
    const auto& visible = ImGui::GetDrawData()->CmdLists;
    REQUIRE(std::any_of(visible.begin(), visible.end(), caliper_test::tooltip_paints));

    input.states["bound"] = true;
    input.source_revision = 1;
    input.bound_sources = {{"slot", "image", caliper::SourceState::ready, 1}};
    input.tensors["image"] = {{1, 1}, "f64", {0.5}};
    const auto bound = draw(at_hover);
    check_overlay_only();
    CHECK(bound.partial_frame);
    CHECK(bound.source_gate.unavailable);
    CHECK(bound.source_gate.missing == "View Frame Cache Unavailable");
}

TEST_CASE("ui_piece: a same-frame guard retry drops the failed tooltip") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host;
    host.set_piece("retry", "retry", R"luau(
local attempts = 0
return { draw = function(ctx: UiContext)
    if ctx.frame == 4 then
        attempts += 1
        if attempts == 2 then
            canvas.begin("recovered", 100, 60)
            canvas.rect_filled(0, 0, 48, 48, 0xFF228844)
            canvas.finish()
            return
        end
    end
    ui.button("Target", 100, 40)
    ui.tooltip("Discard this tooltip")
    if ctx.frame == 4 then
        if plot.begin("Checkpoint", { width = 120, height = 80 }) then plot.finish() end
        local _big = buffer.create(65 * 1024 * 1024)
    end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    bool failed_attempt_painted_tooltip = false;
    input.plot_overlay_hook = [&] {
        const auto* tooltip = ImGui::FindWindowByName("##Tooltip_00");
        failed_attempt_painted_tooltip = tooltip && tooltip->Active && !tooltip->Hidden &&
            !tooltip->DrawList->IdxBuffer.empty();
    };
    const auto draw = [&](ImVec2 pointer) {
        surface.begin(pointer, false);
        ++input.frame;
        const auto out = host.draw({12, 12}, {310, 285}, input, {});
        surface.end();
        return out;
    };
    const auto initial = draw({3, 3});
    REQUIRE(initial.widgets.size() == 1);
    const auto& button = initial.widgets.front().rect;
    const ImVec2 at_button(button[0] + button[2] / 2, button[1] + button[3] / 2);
    draw(at_button);
    draw(at_button);
    host.reset_frames();

    const auto recovered = draw(at_button);
    CHECK(failed_attempt_painted_tooltip);
    CHECK(recovered.retried_after_gc);
    CHECK(recovered.recovered_after_gc);
    CHECK(drew_color(0xFF228844u));
    for (const auto* list : ImGui::GetDrawData()->CmdLists) {
        if (list->_OwnerName && std::string_view(list->_OwnerName) == "##Tooltip_00")
            CHECK(list->IdxBuffer.empty());
    }
}

TEST_CASE("ui_piece: a pending image frame rebuilds when its destination closes") {
    caliper_ui::UiPanelHost host;
    caliper_ui::UiFrameInput input;
    input.bound_sources = {{"input", "image", caliper::SourceState::ready, 1}};
    input.tensors["image"] = {{256, 256}, "f64", std::vector<double>(256 * 256, 0.5)};
    const auto draw = [&](PanelSurface& surface, bool upload) {
        surface.begin({3, 3}, false);
        ++input.frame;
        const auto out = host.draw({12, 12}, {310, 300}, input, {});
        surface.end(upload);
        return out;
    };
    {
        PanelSurface previous;
        host.set_piece("pending", "pending", R"luau(
return { draw = function(ctx: UiContext)
    local image = sources.tensor("image")
    if image then ui.image("Image", image, { width = 256, height = 256, min = 0, max = 1 }) end
    state.set("frame", ctx.frame)
end }
)luau");
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
        CHECK(draw(previous, false).loading);
    }
    PanelSurface current;
    CHECK(draw(current, true).loading);
    const auto rebuilt = draw(current, true);
    REQUIRE_MESSAGE(rebuilt.error.ok(), rebuilt.error.message);
    CHECK_FALSE(rebuilt.loading);
    REQUIRE(rebuilt.state_writes.size() == 1);
    CHECK(rebuilt.state_writes.front().value == 2);
}

TEST_CASE("ui_piece: simultaneous cold contexts draw text and plots") {
    std::promise<void> start;
    const auto go = start.get_future().share();
    const auto draw = [&](std::promise<void>& ready) {
        ready.set_value();
        go.wait();
        PanelSurface surface(false);
        surface.begin({3, 3}, false);
        ImGui::TextUnformatted("Cold fallback atlas");
        constexpr double samples[] = {0.0, 1.0};
        const bool plot = ImPlot::BeginPlot("Two axes", {180, 110});
        if (plot) {
            ImPlot::PlotScatter("Points", samples, samples, 2);
            ImPlot::EndPlot();
        }
        const bool plot3d = ImPlot3D::BeginPlot("Three axes", {180, 110});
        if (plot3d) {
            ImPlot3D::PlotScatter("Points", samples, samples, samples, 2);
            ImPlot3D::EndPlot();
        }
        surface.end();
        return plot && plot3d && ImGui::GetDrawData()->TotalVtxCount > 0;
    };

    std::promise<void> first_ready, second_ready;
    auto first = std::async(std::launch::async, [&] { return draw(first_ready); });
    auto second = std::async(std::launch::async, [&] { return draw(second_ready); });
    first_ready.get_future().wait();
    second_ready.get_future().wait();
    start.set_value();
    CHECK(first.get());
    CHECK(second.get());
}

TEST_CASE("ui_piece: live publication preserves newer state edits") {
    using namespace caliper_ui;
    PanelSurface surface;
    UiPanelHost host{UiPanelHost::Mode::Live};
    // Without a quality budget the display does not wait for a draw, so an
    // edit can arrive between the submission and the collection.
    UiFrameLimits limits;
    limits.quality_frame_ms = 0;
    host.set_piece("probe", "probe", R"luau(
return { draw = function(_ctx: UiContext)
    local x = state.get("probe_x") :: number
    local y = state.get("probe_y") :: number
    local w = state.get("cover_width") :: number
    local h = state.get("cover_height") :: number
    ui.text("Probe")
    state.set("cover_width", w)
    state.set("cover_height", h)
    state.set("probe_x", x)
    state.set("probe_y", y)
    state.set("score_case", y * (29 - w) + x + 1)
    state.set("positions", (29 - w) * (29 - h))
end }
)luau", limits);
    UiFrameInput input;
    input.states = {{"probe_x", 9}, {"probe_y", 21}, {"cover_width", 6}, {"cover_height", 6}};
    const auto draw = [&] {
        surface.begin({3, 3}, false);
        ++input.frame;
        auto out = host.draw({12, 12}, {300, 250}, input, {});
        surface.end();
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return out;
    };
    const auto publish = [&] {
        auto out = draw_live_until(draw, [](const auto& frame) { return frame.published; });
        for (const auto& write : out.state_writes) input.states[write.id] = write.value;
        return out;
    };

    publish();
    REQUIRE(input.states["score_case"] == 493);
    REQUIRE(input.states["positions"] == 529);
    // The next draw takes the old coordinates. Edit only x before collection.
    // All non-scan writes from the stale frame drop together so related keys cannot mix.
    REQUIRE_FALSE(draw().published);
    input.states["probe_x"] = 10;
    const auto previous = publish();
    CHECK_FALSE(wrote(previous, "probe_x"));
    CHECK_FALSE(wrote(previous, "probe_y"));
    CHECK_FALSE(wrote(previous, "score_case"));
    CHECK(previous.state_writes.empty());
    CHECK(input.states["probe_x"] == 10);
    publish();
    CHECK(input.states["score_case"] == 494);

    REQUIRE_FALSE(draw().published);
    input.states["cover_width"] = 9;
    input.states["cover_height"] = 5;
    publish();
    CHECK(input.states["cover_width"] == 9);
    CHECK(input.states["cover_height"] == 5);
    publish();
    CHECK(input.states["positions"] == 480);
}

TEST_CASE("ui_piece: a live panel shows each complete draw although a newer snapshot arrived") {
    using namespace caliper_ui;
    PanelSurface surface;
    UiPanelHost host{UiPanelHost::Mode::Live};
    // Without a quality budget the display does not wait for a draw, thus a snapshot can arrive during it.
    UiFrameLimits limits;
    limits.quality_frame_ms = 0;
    host.set_piece("slow", "slow", R"luau(
local draws = 0
return { draw = function(ctx: UiContext)
    draws += 1
    local value = sources.tensor("value")
    ui.button(string.format("Draw %d Data %d Label %d Cursor %d", draws, if value then value.values[1] else -1,
        ctx.step or -1, cursor.get().step))
end }
)luau", limits);
    UiFrameInput input;
    input.cursor.has_history = true;
    // The window asks for the next step, and the snapshot of that step arrives later.
    const auto ask = [&](std::int64_t step) {
        input.page_cursor = input.cursor;
        input.page_cursor->step = step;
    };
    const auto reply = [&](std::int64_t step) {
        input.page_cursor.reset();
        input.cursor = {step, 1, 9, /*live=*/false};
        input.cursor.has_history = true;
        input.bound_sources = {{"value", "value", caliper::SourceState::ready, step}};
        input.tensors["value"] = {{1}, "f64", {static_cast<double>(step)}};
        input.step = step;
        ++input.source_revision;
    };
    const auto draw = [&] {
        surface.begin({3, 3}, false);
        ++input.frame;
        auto out = host.draw({12, 12}, {300, 250}, input, {});
        surface.end();
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return out;
    };
    const auto check = [&](int number, std::int64_t step) {
        const auto out = draw_live_until(draw, [](const auto& frame) { return frame.published; });
        REQUIRE(out.widgets.size() == 1);
        const auto text = std::to_string(step);
        CHECK(out.widgets.front().label ==
              "Draw " + std::to_string(number) + " Data " + text + " Label " + text + " Cursor " + text);
        CHECK(out.shown_step == step);
    };
    reply(1);
    check(1, 1);
    for (int number = 2; number < 6; ++number) {
        ask(number);
        REQUIRE_FALSE(draw().published);
        reply(number);
        check(number, number - 1);
    }
    check(6, 5);
}

TEST_CASE("ui_piece: a panel marks a complete frame of another step in each mode") {
    using namespace caliper_ui;
    // The browser page and a panel that draws in the frame of the window share the first path. The app has live panels.
    for (const auto mode : {UiPanelHost::Mode::Synchronous, UiPanelHost::Mode::Live}) {
        CAPTURE(mode == UiPanelHost::Mode::Live);
        PanelSurface surface;
        UiPanelHost host{mode};
        host.set_piece("steps", "steps", R"luau(
return { draw = function(_ctx: UiContext) ui.button("Step " .. tostring(cursor.get().step)) end }
)luau", {});
        UiFrameInput input;
        const auto reply = [&](std::int64_t step, caliper::SourceState state = caliper::SourceState::ready) {
            input.page_cursor.reset();
            input.cursor = {step, 1, 9, /*live=*/false};
            input.cursor.has_history = true;
            input.bound_sources = {{"value", "value", state,
                                    state == caliper::SourceState::ready ? std::optional(step) : std::nullopt}};
            input.step = step;
            ++input.source_revision;
        };
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, sternbild_ui_look());
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        // A draw that runs has its own control. Each other frame has the mark or not, also the first one.
        const auto check = [&](std::int64_t shown, bool marked) {
            const auto out = draw_live_until(draw, [&](const auto& frame) {
                if (!frame.running && frame.shown_step == shown) {
                    CHECK(frame.held_mark == marked);
                    CHECK(drew_color(sternbild::col::status_wait) == marked);
                }
                return !frame.running && frame.shown_step == shown;
            });
            return out.held_stage;
        };
        reply(2);
        // The first draw of a live panel compiles the script behind a running control.
        draw_live_until(draw, [](const auto& frame) { return frame.shown_step.has_value(); });
        check(2, false);
        // The window asks for step 1, and the frame has the complete data of step 2.
        input.page_cursor = input.cursor;
        input.page_cursor->step = 1;
        auto stage = check(2, true);
        CHECK(stage.id == caliper::LoadStageId::sources);
        CHECK(stage.label == "Receiving sources");
        // The frame has the cursor of step 3, and its data is not complete.
        reply(3, caliper::SourceState::pending);
        stage = check(2, true);
        CHECK(stage.id == caliper::LoadStageId::sources);
        reply(3);
        check(3, false);
        // The frame of cursor step 5 has no mark when the source has no newer step than 3.
        reply(5);
        input.bound_sources.front().step = 3;
        draw_live_until(draw, [](const auto& frame) { return frame.widgets.front().label == "Step 5"; });
        check(3, false);
        // A followed run has no step to wait for.
        reply(4, caliper::SourceState::pending);
        input.cursor.live = true;
        check(3, false);
    }
}

TEST_CASE("ui_piece: a panel draws the data of a later step while a step back waits") {
    using namespace caliper_ui;
    for (const auto mode : {UiPanelHost::Mode::Synchronous, UiPanelHost::Mode::Live}) {
        CAPTURE(mode == UiPanelHost::Mode::Live);
        PanelSurface surface;
        UiPanelHost host{mode};
        host.set_piece("back", "back", R"luau(
local draws = 0
return { draw = function(_ctx: UiContext)
  draws += 1
  state.set("drawn", { cursor.get().step, draws })
  ui.button("Step")
end }
)luau", {});
        UiFrameInput input;
        // The slot keeps the data of a later step until the data of the cursor is there.
        const auto reply = [&](std::int64_t cursor, std::int64_t data) {
            input.cursor = {cursor, 1, 9, /*live=*/false};
            input.cursor.has_history = true;
            input.bound_sources = {{"value", "value", cursor == data ? caliper::SourceState::ready
                                                                     : caliper::SourceState::pending, data}};
            input.step = data;
            ++input.source_revision;
        };
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, sternbild_ui_look());
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            // A draw of the kept data does not hide that the data of the cursor is complete.
            if (input.bound_sources.front().state == caliper::SourceState::ready) REQUIRE(out.source_gate.complete());
            return out;
        };
        // Each complete draw writes the step that its script read.
        const auto draw_step = [&](std::int64_t step) {
            draw_live_until(draw, [&](const auto& out) {
                return std::any_of(out.state_writes.begin(), out.state_writes.end(),
                                   [&](const auto& write) { return write.id == "drawn" && write.value.at(0) == step; });
            });
        };
        reply(3, 3);
        draw_step(3);
        // A draw is at work when the data of step 2 arrives.
        reply(2, 3);
        draw();
        reply(2, 2);
        draw_step(2);
        // The controls of the frame of step 2 work while step 1 waits.
        reply(1, 2);
        draw_step(2);
        draw_step(2);
        reply(1, 1);
        draw_step(1);
    }
}

TEST_CASE("ui_piece: a panel shows its waiting state alone when its data is gone") {
    using namespace caliper_ui;
    enum class Panel { Page, Live, Linked };
    for (const auto panel : {Panel::Page, Panel::Live, Panel::Linked}) {
        CAPTURE(static_cast<int>(panel));
        PanelSurface surface;
        UiPanelHost host{panel == Panel::Page ? UiPanelHost::Mode::Synchronous : UiPanelHost::Mode::Live};
        host.set_piece("gone", "gone", R"luau(
return { draw = function(_ctx: UiContext)
  ui.button("Step " .. tostring(cursor.get().step))
  canvas.begin("mark", 60, 40)
  canvas.rect_filled(0, 0, 50, 30, 0xFF228844)
  canvas.finish()
end }
)luau", {});
        const auto look = sternbild_ui_look();
        UiFrameInput input;
        const auto reply = [&](std::int64_t step, caliper::SourceState state) {
            input.cursor = {step, 1, 9, /*live=*/false};
            input.bound_sources = {{"value", "value", state,
                                    state == caliper::SourceState::ready ? std::optional(step) : std::nullopt}};
            ++input.source_revision;
        };
        std::uint64_t pair = 0;  // The revision that a linked panel shows.
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            UiPanelDrawOutput out;
            if (panel == Panel::Linked) {
                UiLivePanel::Placement place;
                place.current = pair;
                out = UiLivePanel::draw_linked(host, {12, 12}, {300, 250}, input, look, place);
                if (place.ready(input.source_revision)) pair = input.source_revision;
                place.stage(pair);
                place.commit(out, input);
            } else {
                out = host.draw({12, 12}, {300, 250}, input, look);
            }
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        const auto shows = [](std::int64_t step) { return [step](const auto& out) { return out.shown_step == step; }; };
        reply(2, caliper::SourceState::ready);
        draw_live_until(draw, shows(2));
        CHECK(drew_color(0xFF228844u));
        // A detach takes the data away, and no draw runs.
        reply(2, caliper::SourceState::unavailable);
        const auto gone = draw_live_until(draw, [](const auto& out) { return !out.running; });
        CHECK(gone.empty_state);
        CHECK_FALSE(gone.kept_last_good_frame);
        CHECK_FALSE(gone.shown_step.has_value());
        CHECK(gone.widgets.empty());
        CHECK_FALSE(drew_color(0xFF228844u));
        // The next run draws its first frame.
        reply(1, caliper::SourceState::ready);
        const auto back = draw_live_until(draw, shows(1));
        CHECK_FALSE(back.empty_state);
        CHECK(back.widgets.front().label == "Step 1");
    }
}

TEST_CASE("ui_piece: a live nested scrollbar preserves the last complete bound body") {
    using namespace caliper_ui;
    PanelSurface surface;
    UiPanelHost host{UiPanelHost::Mode::Live};
    host.set_piece("live scroll", "live scroll", kScrollSource);
    UiFrameInput input;
    input.states["nested"] = true;
    UiLookColors look;
    look.text = 0xFF12AB34u;
    const auto collect = [&] {
        return draw_live_until([&] {
            surface.begin({80, 60}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {280, 162}, input, look);
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        }, [](const auto& out) { return out.published || out.partial_frame; });
    };

    REQUIRE(collect().published);
    input.bound_sources = {{"slot", "input", caliper::SourceState::ready, 1}};
    const auto shown = collect();
    REQUIRE(shown.published);
    REQUIRE(shown.shown_step == 1);
    REQUIRE(drew_color(look.text));
    REQUIRE(drew_color(ImGui::GetColorU32(ImGuiCol_ScrollbarBg)));
    input.states["empty"] = true;
    input.bound_sources.front().step = 2;
    const auto refused = collect();
    CHECK(refused.source_gate.missing == "View Frame Cache Unavailable");
    CHECK_FALSE(refused.published);
    CHECK(refused.kept_last_good_frame);
    CHECK_FALSE(refused.empty_state);
    CHECK(refused.shown_step == 1);
    CHECK(drew_color(look.text));
}

TEST_CASE("ui_piece: native Stop retains output and Restart starts a new VM") {
    using namespace caliper_ui;
    PanelSurface surface;
    struct LoopScene final : UiSceneProvider {
        std::promise<std::thread::id> began;
        std::atomic<unsigned> calls{0};

        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
                                   const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override {
            if (calls.fetch_add(1) == 0)
                began.set_value(std::this_thread::get_id());
            return {true, {}};
        }
        void stage_points(std::string_view, const UiScenePoints&) override {}
        void stage_lines(std::string_view, const UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    } provider;
    auto began = provider.began.get_future();
    UiPanelHost host{UiPanelHost::Mode::Live};
    host.set_scene_provider(&provider);
    host.set_piece("live_stop", "live_stop", R"luau(
local first = true
return { draw = function(_ctx: UiContext)
    ui.combo("Mode", 1, {"One", "Two", "Three"})
    if ui.button("Loop", 120, 36) or state.get("loop_with_popup") then
        state.set("uncommitted", true)
        if scene.begin("attempt", 120, 60) then scene.finish() end
        while true do end
    end
    if first then
        state.set("fresh", true)
        first = false
    end
    canvas.begin("mark", 60, 40)
    canvas.rect_filled(0, 0, 50, 30, 0xFF228844)
    canvas.finish()
end }
)luau");

    UiFrameInput input;
    ImVec2 pointer{3, 3};
    const auto draw = [&](bool down = false) {
        surface.begin(pointer, down);
        ++input.frame;
        host.control_press();
        auto output = host.draw({12, 12}, {300, 250}, input, {});
        surface.end();
        REQUIRE_MESSAGE(output.error.ok(), output.error.message);
        CHECK_FALSE(wrote(output, "uncommitted"));
        return output;
    };
    const auto first = draw_live_until(draw, [](const auto& out) { return out.published; });
    CHECK(wrote(first, "fresh"));
    const auto widget_point = [](const auto& out, std::string_view label) {
        const auto item = std::find_if(out.widgets.begin(), out.widgets.end(),
            [&](const auto& widget) { return widget.label == label; });
        REQUIRE(item != out.widgets.end());
        const auto& rect = item->rect;
        return ImVec2{rect[0] + rect[2] / 2, rect[1] + rect[3] / 2};
    };
    bool popup_open = false;
    SUBCASE("a short press and release reaches the live widget in order") {
        pointer = widget_point(first, "Loop");
        draw();
        draw(true);
        draw();
    }
    SUBCASE("the held popup keeps its pixels and yields to Stop") {
        pointer = widget_point(first, "Mode");
        draw();
        draw(true);
        draw();
        draw_live_until(draw, [](const auto&) { return popup_clip().GetHeight() > 0; });
        popup_open = true;
        input.states["loop_with_popup"] = true;
    }

    const auto held = draw_live_until(draw, [&](const auto& out) {
        return out.running && provider.calls.load() != 0;
    });
    CHECK(began.get() == std::this_thread::get_id());
    CHECK(held.kept_last_good_frame);
    CHECK(drew_color(0xFF228844u));
    if (popup_open)
        CHECK(popup_clip().GetHeight() > 0);

    pointer = widget_point(held, "Stop");
    const auto stopped = draw(true);
    REQUIRE(stopped.stopped);
    CHECK(stopped.kept_last_good_frame);
    CHECK(stopped.state_writes.empty());
    CHECK(drew_color(0xFF228844u));
    CHECK(popup_clip().GetHeight() == 0);
    draw();

    input.states.erase("loop_with_popup");
    pointer = widget_point(stopped, "Restart");
    REQUIRE_FALSE(draw(true).stopped);   // a panel that stays stopped never publishes the fresh frame
    draw();
    const auto fresh = draw_live_until(draw, [](const auto& out) { return out.published; });
    CHECK(wrote(fresh, "fresh"));
    CHECK_FALSE(fresh.stopped);
    CHECK(drew_color(0xFF228844u));
    CHECK(provider.calls.load() == 1);
}

TEST_CASE("ui_piece: native Stop reaches the first-load cover") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host{caliper_ui::UiPanelHost::Mode::Live};
    host.set_piece("first_load", "first_load", R"luau(
while true do end
return { draw = function(_ctx: UiContext) ui.text("Unreachable") end }
)luau");
    caliper_ui::UiFrameInput input;
    input.held_mark_in_chrome = false;
    ImVec2 pointer{3, 3};
    caliper_ui::UiLookColors look;
    look.accent = 0xFF319462u;
    ImDrawList* menu_list = nullptr;
    ImRect row;
    bool clicked = false;
    const auto draw = [&](bool down = false, bool open_menu = false) {
        surface.begin(pointer, down);
        ++input.frame;
        host.control_press();
        const auto out = host.draw({12, 12}, {300, 250}, input, look);
        // The page submits its panel menu after it draws all the panels.
        if (open_menu) ImGui::OpenPopup("##panel.menu");
        if (ImGui::IsPopupOpen("##panel.menu"))
            ImGui::SetNextWindowPos({pointer.x - 12, pointer.y - 8});
        if (ImGui::BeginPopup("##panel.menu")) {
            menu_list = ImGui::GetWindowDrawList();
            if (ImGui::InvisibleButton("Remove panel", {160, 26})) {
                clicked = true;
                ImGui::CloseCurrentPopup();
            }
            row = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            menu_list->AddText(row.Min, IM_COL32_WHITE, "Remove panel");
            ImGui::EndPopup();
        }
        surface.end();
        CHECK_MESSAGE(out.error.ok(), out.error.message);
        CHECK_FALSE(out.published);
        CHECK_FALSE(out.kept_last_good_frame);
        return out;
    };
    draw();
    const auto held = draw();
    REQUIRE(held.running);
    REQUIRE(held.loading);
    const auto stop = std::find_if(held.widgets.begin(), held.widgets.end(),
        [](const auto& widget) { return widget.label == "Stop"; });
    REQUIRE(stop != held.widgets.end());
    const auto& rect = stop->rect;
    pointer = {rect[0] + rect[2] / 2, rect[1] + rect[3] / 2};
    SUBCASE("Stop on the uncovered chip") {}
    SUBCASE("the host menu paints above Stop and owns the overlapping press") {
        draw(false, true);
        const auto visible = draw();
        REQUIRE(visible.running);
        REQUIRE_FALSE(visible.widgets.empty());
        REQUIRE(visible.widgets.back().label == "Stop");
        const auto& button = visible.widgets.back().rect;
        REQUIRE(ImRect(button[0], button[1], button[0] + button[2], button[1] + button[3]).Contains(pointer));
        REQUIRE(row.Contains(pointer));
        const auto& lists = ImGui::GetDrawData()->CmdLists;
        const auto menu = std::find(lists.begin(), lists.end(), menu_list);
        REQUIRE(menu != lists.end());
        const auto chip = std::find_if(lists.begin(), lists.end(), [&](const ImDrawList* list) {
            return std::any_of(list->VtxBuffer.begin(), list->VtxBuffer.end(),
                [&](const ImDrawVert& vertex) { return vertex.col == look.accent; });
        });
        REQUIRE(chip != lists.end());
        CHECK(chip < menu);
        CHECK(draw(true).running);
        CHECK(draw().running);
        REQUIRE(clicked);
        draw();
    }
    const auto stopped = draw(true);
    CHECK(stopped.stopped);
    CHECK_FALSE(stopped.running);
    CHECK_FALSE(stopped.loading);
}

TEST_CASE("ui_piece: live pick writes compare against dispatch snapshot and guard key masks") {
    using namespace caliper_ui;
    PanelSurface surface;
    struct MaskScene final : UiSceneProvider {
        int commits = 0;
        int rollbacks = 0;
        std::set<std::string> skipped;
        std::optional<UiPickData> emit_pick;

        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
                                   const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override {
            return {true, {}};
        }
        void stage_points(std::string_view, const UiScenePoints&) override {}
        void stage_lines(std::string_view, const UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        UiSceneInput finish_viewport(ImDrawList*) override {
            UiSceneInput out;
            out.pick = emit_pick;
            return out;
        }
        void abort_viewport() override {}
        void finish_key_mask_frame(bool commit) override {
            if (commit) ++commits;
            else ++rollbacks;
        }
        void skip_key_mask_merge(const std::set<std::string>& spaces) override {
            skipped.insert(spaces.begin(), spaces.end());
        }
    } scene;

    auto make_pick = [](std::string space, std::int64_t key) {
        UiPickData pk;
        pk.space = std::move(space);
        pk.key = UiPickKey::from_int(key);
        pk.keys = {*pk.key};
        pk.index = key;
        return pk;
    };

    SUBCASE("explicit picks.select drops on external edit to target space and keeps uncontested writes") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        host.set_scene_provider(&scene);
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_pick_select", "live_pick_select", R"luau(
return { draw = function(_ctx: UiContext)
    ui.text("Pick")
    if state.get("do_select") then
        picks.select({ space = "items", key = 2 })
    end
end }
)luau", limits);
        UiFrameInput input;
        input.panel_id = "panel_a";
        input.states = {{"do_select", false}};
        input.key_spaces["items"].selection = make_pick("items", 0);
        input.key_spaces["items"].selection_seq = 1;
        input.key_spaces["other"].selection = make_pick("other", 10);
        input.key_spaces["other"].selection_seq = 1;

        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        const auto publish = [&] {
            return draw_live_until(draw, [](const auto& frame) { return frame.published; });
        };

        REQUIRE(publish().published);

        // Dispatch a frame that writes picks.select("items", 2), then externally edit "items" to key 1.
        input.states["do_select"] = true;
        REQUIRE_FALSE(draw().published);
        input.key_spaces["items"].selection = make_pick("items", 1);
        input.key_spaces["items"].selection_seq = 2;
        scene.skipped.clear();
        const int rollbacks_before = scene.rollbacks;
        const auto contested = publish();
        CHECK(contested.pick_writes.empty());
        CHECK_FALSE(contested.pick_write.has_value());
        CHECK(scene.rollbacks == rollbacks_before + 1);
        CHECK(scene.skipped.count("items") == 1);

        // An uncontested pick write survives even if an unrelated space changes and "items" is hovered.
        REQUIRE_FALSE(draw().published);
        input.key_spaces["other"].selection = make_pick("other", 11);
        input.key_spaces["other"].selection_seq = 2;
        input.key_spaces["items"].hovered = make_pick("items", 99);
        input.key_spaces["items"].hover_seq = 5;
        input.key_spaces["items"].version = 9;
        scene.skipped.clear();
        const int commits_before = scene.commits;
        const auto uncontested = publish();
        REQUIRE(uncontested.pick_writes.size() == 1);
        REQUIRE(uncontested.pick_write.has_value());
        CHECK(uncontested.pick_writes.front().space == "items");
        CHECK(uncontested.pick_writes.front().fields["key"] == 2);
        CHECK(uncontested.pick_write->space == "items");
        CHECK(uncontested.pick_write->fields["key"] == 2);
        CHECK(scene.commits == commits_before + 1);
        CHECK(scene.skipped.count("other") == 1);
        CHECK(scene.skipped.count("items") == 0);
    }

    SUBCASE("clear-all pick write drops when any space changes externally") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_pick_clear_all", "live_pick_clear_all", R"luau(
return { draw = function(_ctx: UiContext)
    ui.text("Clear")
    if state.get("do_clear") then
        picks.select(nil)
    end
end }
)luau", limits);
        UiFrameInput input;
        input.panel_id = "panel_a";
        input.states = {{"do_clear", false}};
        input.key_spaces["other"].selection = make_pick("other", 10);
        input.key_spaces["other"].selection_seq = 1;

        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        const auto publish = [&] {
            return draw_live_until(draw, [](const auto& frame) { return frame.published; });
        };

        REQUIRE(publish().published);

        input.states["do_clear"] = true;
        REQUIRE_FALSE(draw().published);
        input.key_spaces["other"].selection = make_pick("other", 11);
        input.key_spaces["other"].selection_seq = 2;
        const auto dropped = publish();
        CHECK(dropped.pick_writes.empty());
        CHECK_FALSE(dropped.pick_write.has_value());

        // Without an external selection edit, clear-all publishes normally.
        REQUIRE_FALSE(draw().published);
        const auto kept = publish();
        REQUIRE(kept.pick_writes.size() == 1);
        REQUIRE(kept.pick_write.has_value());
        CHECK(kept.pick_writes.front().clear);
        CHECK(kept.pick_writes.front().space.empty());
        CHECK(kept.pick_write->clear);
    }

    SUBCASE("implicit mark pick from scene drops on external edit to target space") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        host.set_scene_provider(&scene);
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_mark_pick", "live_mark_pick", R"luau(
return { draw = function(_ctx: UiContext)
    if scene.begin("vp", 120, 60) then
        scene.finish()
    end
    ui.text("Scene")
end }
)luau", limits);
        UiFrameInput input;
        input.panel_id = "panel_a";
        input.key_spaces["items"].selection = make_pick("items", 0);
        input.key_spaces["items"].selection_seq = 1;

        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        const auto publish = [&] {
            return draw_live_until(draw, [](const auto& frame) { return frame.published; });
        };

        REQUIRE(publish().published);

        scene.emit_pick = make_pick("items", 7);
        REQUIRE_FALSE(draw().published);
        input.key_spaces["items"].selection = make_pick("items", 4);
        input.key_spaces["items"].selection_seq = 2;
        scene.skipped.clear();
        const int rollbacks_before = scene.rollbacks;
        const auto stale_mark = publish();
        CHECK(stale_mark.pick_writes.empty());
        CHECK_FALSE(stale_mark.pick_write.has_value());
        CHECK(scene.rollbacks == rollbacks_before + 1);
        CHECK(scene.skipped.count("items") == 1);

        // Next frame with no external edit publishes the implicit mark pick.
        REQUIRE_FALSE(draw().published);
        const auto fresh_mark = publish();
        REQUIRE(fresh_mark.pick_writes.size() == 1);
        REQUIRE(fresh_mark.pick_write.has_value());
        CHECK(fresh_mark.pick_writes.front().space == "items");
        CHECK(fresh_mark.pick_writes.front().fields["key"] == 7);
        CHECK(fresh_mark.pick_write->fields["key"] == 7);
    }

    SUBCASE("GPU mask selection edit drops stale pick write and paired state write atomically") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        host.set_scene_provider(&scene);
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_mask_pick", "live_mask_pick", R"luau(
return { draw = function(_ctx: UiContext)
    local _c = picks.count("items")
    ui.text("Mask")
    if state.get("do_write") then
        picks.select({ space = "items", key = 2 })
        picks.select({ space = "extra", key = 3 })
        state.set("derived_from_pick", 123)
    end
end }
)luau", limits);
        auto make_mask = [](std::uint32_t bit_mask, std::uint32_t count, std::uint64_t version) {
            auto m = std::make_shared<caliper_pick::MaskSnapshot>();
            m->count = count;
            m->capacity = 32;
            m->version = version;
            m->bits = {bit_mask};
            return m;
        };
        UiFrameInput input;
        input.panel_id = "panel_a";
        input.states = {{"do_write", false}};
        input.key_spaces["items"].mask = make_mask(1u << 5, 1, 1);

        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        const auto publish = [&] {
            return draw_live_until(draw, [](const auto& frame) { return frame.published; });
        };

        REQUIRE(publish().published);

        // Mutate only the GPU mask selection bits mid-flight (key 5 -> keys 5 and 6).
        input.states["do_write"] = true;
        REQUIRE_FALSE(draw().published);
        input.key_spaces["items"].mask = make_mask((1u << 5) | (1u << 6), 2, 2);
        scene.skipped.clear();
        const int rollbacks_before = scene.rollbacks;
        const auto dropped = publish();
        CHECK(dropped.pick_writes.empty());
        CHECK_FALSE(dropped.pick_write.has_value());
        CHECK(dropped.state_writes.empty());
        CHECK(scene.rollbacks == rollbacks_before + 1);
        CHECK(scene.skipped.count("items") == 1);
        CHECK(scene.skipped.count("extra") == 1);

        // Hover-only change on the GPU mask does not drop writes.
        REQUIRE_FALSE(draw().published);
        auto hover_only = make_mask((1u << 5) | (1u << 6), 2, 3);
        hover_only->hovered = 9;
        input.key_spaces["items"].mask = hover_only;
        const auto kept = publish();
        REQUIRE(kept.pick_writes.size() == 2);
        REQUIRE(kept.pick_write.has_value());
        CHECK(kept.pick_write->space == "extra");
        CHECK(kept.pick_write->fields["key"] == 3);
        CHECK(wrote(kept, "derived_from_pick"));
    }
}

TEST_CASE("ui_piece: live cmd.run commands respect dispatch snapshot") {
    using namespace caliper_ui;
    PanelSurface surface;
    UiPanelHost host{UiPanelHost::Mode::Live};
    UiFrameLimits limits;
    limits.quality_frame_ms = 0;
    host.set_piece("live_cmd_snapshot", "live_cmd_snapshot", R"luau(
return { draw = function(_ctx: UiContext)
    local x = state.get("probe_x") :: number
    local sel = picks.selection("items")
    ui.text("Cmd")
    if state.get("emit") then
        cmd.run("run.set_param", { x = x, sel = if sel and sel.key then sel.key else -1 })
    end
end }
)luau", limits);

    auto make_pick = [](std::string space, std::int64_t key) {
        UiPickData pk;
        pk.space = std::move(space);
        pk.key = UiPickKey::from_int(key);
        pk.keys = {*pk.key};
        pk.index = key;
        return pk;
    };

    UiFrameInput input;
    input.panel_id = "cmd_panel";
    input.states = {{"probe_x", 9}, {"emit", false}, {"other_k", 1}};
    input.key_spaces["items"].selection = make_pick("items", 3);
    input.key_spaces["items"].selection_seq = 1;
    input.key_spaces["other_space"].selection = make_pick("other_space", 10);
    input.key_spaces["other_space"].selection_seq = 1;

    const auto draw = [&] {
        surface.begin({3, 3}, false);
        ++input.frame;
        auto out = host.draw({12, 12}, {300, 250}, input, {});
        surface.end();
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return out;
    };
    const auto publish = [&] {
        return draw_live_until(draw, [](const auto& frame) { return frame.published; });
    };

    REQUIRE(publish().published);

    // Editing read state key probe_x mid-flight drops cmd.run.
    input.states["emit"] = true;
    REQUIRE_FALSE(draw().published);
    input.states["probe_x"] = 10;
    const auto stale_state = publish();
    CHECK(stale_state.commands.empty());
    CHECK(stale_state.commands_queued == 0);

    // Editing read key space "items" mid-flight drops cmd.run.
    REQUIRE_FALSE(draw().published);
    input.key_spaces["items"].selection = make_pick("items", 4);
    input.key_spaces["items"].selection_seq = 2;
    const auto stale_pick = publish();
    CHECK(stale_pick.commands.empty());
    CHECK(stale_pick.commands_queued == 0);

    // Editing an unrelated unread state key and unrelated key space preserves cmd.run.
    REQUIRE_FALSE(draw().published);
    input.states["other_k"] = 99;
    input.key_spaces["other_space"].selection = make_pick("other_space", 20);
    input.key_spaces["other_space"].selection_seq = 2;
    const auto preserved = publish();
    REQUIRE(preserved.commands.size() == 1);
    CHECK(preserved.commands_queued == 1);
    CHECK(preserved.commands.front().name == "run.set_param");
    CHECK(preserved.commands.front().args["x"] == 10);
    CHECK(preserved.commands.front().args["sel"] == 4);
}

TEST_CASE("ui_piece: live scan commands keep private progress on unrelated edits and drop stale evaluations") {
    using namespace caliper_ui;
    PanelSurface surface;
    const char* kScanSource = R"luau(
return { draw = function(_ctx: UiContext)
    local active = state.get("scan_active") :: boolean
    local x = state.get("probe_x") :: number
    if not active then
        ui.text("Idle")
        return
    end
    local stage = (state.get("scan_stage") :: number?) or 0
    if stage < 2 then
        state.set("scan_stage", stage + 1)
        cmd.run("run.eval", { x = x, stage = stage })
        ui.scan_progress(stage, 2)
        return
    end
    state.set("scan_result", x * 10 + stage)
    ui.text("Done")
end }
)luau";

    auto setup = [&](UiPanelHost& host, UiFrameInput& input) {
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_scan_cmd", "live_scan_cmd", kScanSource, limits);
        input.panel_id = "scan_panel";
        input.run = "run_a";
        input.cursor.live = false;
        input.cursor.step = 5;
        input.states = {{"scan_active", false}, {"probe_x", 9}, {"other_k", 0}};
    };

    SUBCASE("unrelated external edits preserve scan progress and run.eval commands") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameInput input;
        setup(host, input);
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };

        REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

        // Stage 0: edit unrelated key mid-stage.
        input.states["scan_active"] = true;
        REQUIRE_FALSE(draw().published);
        input.states["other_k"] = 1;
        const auto stage0 = draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        });
        REQUIRE(stage0.commands.size() == 1);
        CHECK(stage0.commands_queued == 1);
        CHECK(stage0.commands.front().name == "run.eval");
        CHECK(stage0.commands.front().args["x"] == 9);
        CHECK(stage0.commands.front().args["stage"] == 0);

        // Stage 1 is already dispatched at the end of stage0's draw; edit unrelated key again.
        input.states["other_k"] = 2;
        const auto stage1 = draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        });
        REQUIRE(stage1.commands.size() == 1);
        CHECK(stage1.commands.front().args["x"] == 9);
        CHECK(stage1.commands.front().args["stage"] == 1);

        // Final publish: edit unrelated key again; both private scan_stage and scan_result publish.
        input.states["other_k"] = 3;
        const auto done = draw_live_until(draw, [](const auto& f) { return f.published; });
        CHECK(wrote(done, "scan_stage"));
        CHECK(wrote(done, "scan_result"));
        for (const auto& w : done.state_writes) {
            if (w.id == "scan_stage") CHECK(w.value == 2);
            if (w.id == "scan_result") CHECK(w.value == 92);
        }
    }

    SUBCASE("editing a read non-scan key mid-scan drops stale run.eval") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameInput input;
        setup(host, input);
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };

        REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

        input.states["scan_active"] = true;
        REQUIRE_FALSE(draw().published);
        input.states["probe_x"] = 10;
        const auto dropped = draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        });
        CHECK(dropped.commands.empty());
        CHECK(dropped.commands_queued == 0);

        // Next stage runs against probe_x == 10 and emits stage 0 with x == 10.
        const auto fresh = draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        });
        REQUIRE(fresh.commands.size() == 1);
        CHECK(fresh.commands.front().args["x"] == 10);
        CHECK(fresh.commands.front().args["stage"] == 0);
    }

    SUBCASE("changing run or cursor step mid-scan drops stale run.eval") {
        for (const bool change_run : {true, false}) {
            CAPTURE(change_run);
            UiPanelHost host{UiPanelHost::Mode::Live};
            UiFrameInput input;
            setup(host, input);
            const auto draw = [&] {
                surface.begin({3, 3}, false);
                ++input.frame;
                auto out = host.draw({12, 12}, {300, 250}, input, {});
                surface.end();
                REQUIRE_MESSAGE(out.error.ok(), out.error.message);
                return out;
            };

            REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

            input.states["scan_active"] = true;
            REQUIRE_FALSE(draw().published);
            if (change_run) input.run = "run_b";
            else input.cursor.step = 6;
            const auto dropped = draw_live_until(draw, [](const auto& f) {
                return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
            });
            CHECK(dropped.commands.empty());
            CHECK(dropped.commands_queued == 0);
        }
    }
}

TEST_CASE("ui_piece: live state writes drop atomically without mixing related keys and keep scan keys") {
    using namespace caliper_ui;
    PanelSurface surface;

    SUBCASE("paired writes (k1, k2) never mix when k1 changes externally") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_paired_writes", "live_paired_writes", R"luau(
return { draw = function(_ctx: UiContext)
    ui.text("Paired")
    if state.get("write_pair") then
        state.set("k1", 2)
        state.set("k2", 20)
    end
end }
)luau", limits);
        UiFrameInput input;
        input.states = {{"write_pair", false}, {"k1", 1}, {"k2", 10}, {"unrelated", 0}};
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        const auto publish = [&] {
            return draw_live_until(draw, [](const auto& f) { return f.published; });
        };

        REQUIRE(publish().published);

        input.states["write_pair"] = true;
        REQUIRE_FALSE(draw().published);
        input.states["k1"] = 3;
        const auto mixed_attempt = publish();
        CHECK(mixed_attempt.state_writes.empty());
        CHECK(input.states["k1"] == 3);
        CHECK(input.states["k2"] == 10);

        // Editing only an unrelated unread/unwritten key preserves the paired writes.
        REQUIRE_FALSE(draw().published);
        input.states["unrelated"] = 42;
        const auto clean = publish();
        CHECK(wrote(clean, "k1"));
        CHECK(wrote(clean, "k2"));
    }

    SUBCASE("read-then-write drops derived write and preserves private scan keys") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_derived_and_scan", "live_derived_and_scan", R"luau(
return { draw = function(_ctx: UiContext)
    local active = state.get("active") :: boolean
    if not active then
        ui.text("Idle")
        return
    end
    local acc = state.get("scan_acc") :: number?
    if not acc then
        state.set("scan_acc", 7)
        ui.scan_progress(1, 2)
        return
    end
    local k1 = state.get("k1") :: number
    state.set("k2", k1 * 10 + acc)
    ui.text("Published")
end }
)luau", limits);
        UiFrameInput input;
        input.states = {{"active", false}, {"k1", 1}, {"k2", 10}};
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };

        REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

        input.states["active"] = true;
        REQUIRE_FALSE(draw().published);
        // Wait for scan stage to complete; that draw dispatches the final frame with k1 = 1, scan_acc = 7.
        REQUIRE(draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        }).held_mark);
        // Edit k1 externally before the final frame publishes.
        input.states["k1"] = 3;
        const auto out = draw_live_until(draw, [](const auto& f) { return f.published; });
        CHECK_FALSE(wrote(out, "k2"));
        REQUIRE(wrote(out, "scan_acc"));
        for (const auto& w : out.state_writes) {
            if (w.id == "scan_acc") CHECK(w.value == 7);
        }
    }
}

TEST_CASE("ui_piece: live stage-1 scan invalidation clears scan state and restarts cleanly (F1)") {
    using namespace caliper_ui;
    PanelSurface surface;

    auto make_pick = [](std::string space, std::int64_t key) {
        UiPickData pk;
        pk.space = std::move(space);
        pk.key = UiPickKey::from_int(key);
        pk.keys = {*pk.key};
        pk.index = key;
        return pk;
    };

    SUBCASE("editing probe_x, run, cursor step, param, or key space during stage 1 resets stage 0 scan keys") {
        const char* kMultiStageScan = R"luau(
return { draw = function(ctx: UiContext)
    local active = state.get("scan_active") :: boolean
    if not active then
        ui.text("Idle")
        return
    end
    local stage = (state.get("scan_stage") :: number?) or 0
    if stage == 0 then
        local x = state.get("probe_x") :: number
        local gain = params.get("gain") or 1
        local sel = picks.selection("items")
        local sel_key = if sel and sel.key then sel.key :: number else -1
        state.set("scan_stage", 1)
        state.set("scan_tag", x * 100 + gain * 10 + sel_key)
        cmd.run("run.eval", { run = ctx.run, stage = 0, x = x, gain = gain, sel = sel_key })
        ui.scan_progress(0, 2)
        return
    elseif stage == 1 then
        -- Stage 1 deliberately reads only scan_stage and scan_tag (not probe_x/gain/items)
        -- to verify accumulated scan read dependencies from stage 0 invalidate stage 1.
        local tag = (state.get("scan_tag") :: number?) or -1
        state.set("scan_stage", 2)
        cmd.run("run.eval", { run = ctx.run, stage = 1, tag = tag })
        ui.scan_progress(1, 2)
        return
    end
    local tag = (state.get("scan_tag") :: number?) or -1
    state.set("scan_final_tag", tag)
    ui.text("Done")
end }
)luau";

        // Modes: 0 = probe_x, 1 = run, 2 = cursor_step, 3 = param, 4 = key_space
        for (const int mode : {0, 1, 2, 3, 4}) {
            CAPTURE(mode);
            UiPanelHost host{UiPanelHost::Mode::Live};
            UiFrameLimits limits;
            limits.quality_frame_ms = 0;
            host.set_piece("live_stage1_inval", "live_stage1_inval", kMultiStageScan, limits);

            UiFrameInput input;
            input.panel_id = "scan_panel";
            input.run = "run_a";
            input.cursor.live = false;
            input.cursor.step = 5;
            input.states = {{"scan_active", false}, {"probe_x", 9}};
            input.params = {{"gain", 2.0}};
            input.key_spaces["items"].selection = make_pick("items", 3);
            input.key_spaces["items"].selection_seq = 1;

            const auto draw = [&] {
                surface.begin({3, 3}, false);
                ++input.frame;
                auto out = host.draw({12, 12}, {300, 250}, input, {});
                surface.end();
                REQUIRE_MESSAGE(out.error.ok(), out.error.message);
                return out;
            };

            REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

            // Complete Stage 0 cleanly so scan_ holds scan_stage = 1 and scan_tag = 923.
            input.states["scan_active"] = true;
            REQUIRE_FALSE(draw().published);
            const auto stage0 = draw_live_until(draw, [](const auto& f) {
                return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
            });
            REQUIRE(stage0.commands.size() == 1);
            CHECK(stage0.commands.front().args["stage"] == 0);
            CHECK(stage0.commands.front().args["x"] == 9);

            // Stage 1 is now in flight with Stage 0's scan_ overlaid. Inject an external edit.
            if (mode == 0) input.states["probe_x"] = 4;
            else if (mode == 1) input.run = "run_b";
            else if (mode == 2) input.cursor.step = 6;
            else if (mode == 3) input.params["gain"] = 5.0;
            else {
                input.key_spaces["items"].selection = make_pick("items", 7);
                input.key_spaces["items"].selection_seq = 2;
            }

            const auto dropped_stage1 = draw_live_until(draw, [](const auto& f) {
                return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
            });
            CHECK(dropped_stage1.commands.empty());
            CHECK(dropped_stage1.commands_queued == 0);

            // Next scan stage must restart cleanly from Stage 0 with the new inputs (not Stage 1 with old scan_tag).
            const auto restarted_stage0 = draw_live_until(draw, [](const auto& f) {
                return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
            });
            REQUIRE(restarted_stage0.commands.size() == 1);
            CHECK(restarted_stage0.commands.front().args["stage"] == 0);
            if (mode == 0) CHECK(restarted_stage0.commands.front().args["x"] == 4);
            else if (mode == 1) CHECK(restarted_stage0.commands.front().args["run"] == "run_b");
            else if (mode == 3) CHECK(restarted_stage0.commands.front().args["gain"] == 5.0);
            else if (mode == 4) CHECK(restarted_stage0.commands.front().args["sel"] == 7);

            // Stage 1 and final frame must carry the recomputed tag, never Stage 0's stale 923.
            const auto restarted_stage1 = draw_live_until(draw, [](const auto& f) {
                return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
            });
            REQUIRE(restarted_stage1.commands.size() == 1);
            CHECK(restarted_stage1.commands.front().args["stage"] == 1);
            const double expected_tag =
                (mode == 0 ? 4 : 9) * 100 + (mode == 3 ? 5 : 2) * 10 + (mode == 4 ? 7 : 3);
            CHECK(restarted_stage1.commands.front().args["tag"] == expected_tag);

            const auto done = draw_live_until(draw, [](const auto& f) { return f.published; });
            REQUIRE(wrote(done, "scan_final_tag"));
            for (const auto& w : done.state_writes) {
                if (w.id == "scan_final_tag") CHECK(w.value == expected_tag);
            }
        }
    }

    SUBCASE("discarding a post-scan candidate on run or cursor change clears scan state") {
        struct UploadGateScene final : UiSceneProvider {
            bool ready = true;
            bool upload_requested = false;
            std::function<bool()> end_panel_frame() override {
                upload_requested = true;
                return [this] { return ready; };
            }
            BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
                                       const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override {
                return {true, {}};
            }
            void stage_points(std::string_view, const UiScenePoints&) override {}
            void stage_lines(std::string_view, const UiSceneLines&) override {}
            std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
            std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
            UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
            void abort_viewport() override {}
        } scene;

        for (const bool change_run : {true, false}) {
            CAPTURE(change_run);
            scene.ready = true;
            scene.upload_requested = false;
            UiPanelHost host{UiPanelHost::Mode::Live};
            host.set_scene_provider(&scene);
            UiFrameLimits limits;
            limits.quality_frame_ms = 0;
            host.set_piece("live_postscan_stale", "live_postscan_stale", R"luau(
return { draw = function(ctx: UiContext)
    local active = state.get("active") :: boolean
    if not active then
        ui.text("Idle")
        return
    end
    local tag = state.get("scan_tag") :: string?
    if not tag then
        state.set("scan_tag", (ctx.run or "") .. ":" .. tostring(cursor.get().step))
        ui.scan_progress(1, 2)
        return
    end
    state.set("published_tag", tag)
    ui.text("Done " .. tag)
end }
)luau", limits);

            UiFrameInput input;
            input.panel_id = "postscan_panel";
            input.run = "run_a";
            input.cursor.live = false;
            input.cursor.step = 5;
            input.states = {{"active", false}};

            const auto draw = [&] {
                surface.begin({3, 3}, false);
                ++input.frame;
                auto out = host.draw({12, 12}, {300, 250}, input, {});
                surface.end();
                REQUIRE_MESSAGE(out.error.ok(), out.error.message);
                return out;
            };

            REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

            // Stage 0 completes with scan_tag = "run_a:5", and holds final frame upload.
            scene.upload_requested = false;
            input.states["active"] = true;
            scene.ready = false;
            REQUIRE_FALSE(draw().published);
            REQUIRE(draw_live_until(draw, [](const auto& f) {
                return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
            }).held_mark);

            // Wait deterministically until candidate_ is captured and blocked on scene.ready == false.
            const auto waiting = draw_live_until(draw, [&](const auto&) { return scene.upload_requested; });
            REQUIRE_FALSE(waiting.published);

            // Another run discards the complete candidate. Another step shows it without its writes, and the scan starts again.
            if (change_run) input.run = "run_b";
            else input.cursor.step = 6;
            scene.ready = true;

            auto done = draw_live_until(draw, [](const auto& f) { return f.published; });
            if (!change_run) {
                CHECK(done.state_writes.empty());
                done = draw_live_until(draw, [](const auto& f) { return f.published; });
            }
            const std::string expected = change_run ? "run_b:5" : "run_a:6";
            REQUIRE(wrote(done, "published_tag"));
            for (const auto& w : done.state_writes) {
                if (w.id == "published_tag") CHECK(w.value == expected);
                if (w.id == "scan_tag") CHECK(w.value == expected);
            }
        }
    }
}

TEST_CASE("ui_piece: the stages of a scan read one step when the data arrives between them") {
    using namespace caliper_ui;
    for (const auto mode : {UiPanelHost::Mode::Synchronous, UiPanelHost::Mode::Live}) {
        CAPTURE(mode == UiPanelHost::Mode::Live);
        PanelSurface surface;
        UiPanelHost host{mode};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("scan_steps", "scan_steps", R"luau(
return { draw = function(_ctx: UiContext)
    if not state.get("active") then
        ui.text("Idle")
        return
    end
    local first = state.get("first") :: number?
    if not first then
        state.set("first", cursor.get().step)
        ui.scan_progress(1, 2)
        return
    end
    state.set("steps", tostring(first) .. " " .. tostring(cursor.get().step))
    ui.text("Done")
end }
)luau", limits);
        UiFrameInput input;
        input.panel_id = "scan_steps_panel";
        input.run = "run_a";
        input.states = {{"active", false}};
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        input.cursor.live = false;
        input.cursor.step = 5;
        draw_live_until(draw, [&](const auto& frame) {
            return frame.published || mode == UiPanelHost::Mode::Synchronous;
        });
        // The page asks for step 6. The first stage still reads the data of step 5.
        input.states["active"] = true;
        input.page_cursor = input.cursor;
        input.page_cursor->step = 6;
        REQUIRE(draw().state_writes.empty());
        draw_live_until([&] { return host.busy(); }, [](bool busy) { return !busy; });
        input.cursor.step = 6;
        input.page_cursor.reset();
        const auto done = draw_live_until(draw, [](const auto& frame) { return wrote(frame, "steps"); });
        for (const auto& write : done.state_writes)
            if (write.id == "steps") CHECK(write.value == "6 6");
    }
}

TEST_CASE("ui_piece: live mask rollback covers clear-all drops and GPU region gestures (F2, F3)") {
    using namespace caliper_ui;
    PanelSurface surface;
    struct RegionMaskScene final : UiSceneProvider {
        int commits = 0;
        int rollbacks = 0;
        std::set<std::string> skipped;
        std::set<std::string> mutated_spaces;

        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
                                   const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override {
            return {true, {}};
        }
        void stage_points(std::string_view, const UiScenePoints&) override {}
        void stage_lines(std::string_view, const UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
        void finish_key_mask_frame(bool commit) override {
            if (commit) ++commits;
            else ++rollbacks;
        }
        void skip_key_mask_merge(const std::set<std::string>& spaces) override {
            skipped.insert(spaces.begin(), spaces.end());
        }
        std::set<std::string> mutated_key_mask_spaces() const override { return mutated_spaces; }
    } scene;

    auto make_mask = [](std::uint32_t bits, std::uint32_t count, std::uint64_t version) {
        auto m = std::make_shared<caliper_pick::MaskSnapshot>();
        m->count = count;
        m->capacity = 32;
        m->version = version;
        m->bits = {bits};
        return m;
    };

    SUBCASE("dropped clear-all pick write triggers rollback and empty-string skip-all marker (F2)") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        host.set_scene_provider(&scene);
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_clear_all_mask", "live_clear_all_mask", R"luau(
return { draw = function(_ctx: UiContext)
    local k1 = state.get("k1") :: number
    ui.text("Clear " .. tostring(k1))
    if state.get("do_clear") then
        picks.select(nil)
    end
end }
)luau", limits);

        UiFrameInput input;
        input.panel_id = "clear_panel";
        input.states = {{"do_clear", false}, {"k1", 1}};
        input.key_spaces["items"].mask = make_mask(1u << 2, 1, 1);

        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        const auto publish = [&] {
            return draw_live_until(draw, [](const auto& f) { return f.published; });
        };

        REQUIRE(publish().published);

        // External edit hits only k1 (selection spaces unchanged) while frame emits picks.select(nil).
        input.states["do_clear"] = true;
        REQUIRE_FALSE(draw().published);
        input.states["k1"] = 2;
        scene.skipped.clear();
        const int rollbacks_before = scene.rollbacks;
        const auto dropped = publish();
        CHECK(dropped.pick_writes.empty());
        CHECK_FALSE(dropped.pick_write.has_value());
        CHECK(scene.rollbacks == rollbacks_before + 1);
        CHECK(scene.skipped.count("") == 1);
    }

    SUBCASE("GPU region gesture rolls back on read state change and on external mask conflict (F3)") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        host.set_scene_provider(&scene);
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_region_mask", "live_region_mask", R"luau(
return { draw = function(_ctx: UiContext)
    local k1 = state.get("k1") :: number
    if scene.begin("vp", 120, 60) then
        scene.finish()
    end
    if state.get("emit_state") then
        state.set("derived", k1 * 10)
    end
    ui.text("Region")
end }
)luau", limits);

        UiFrameInput input;
        input.panel_id = "region_panel";
        input.states = {{"k1", 1}, {"emit_state", false}};
        input.key_spaces["items"].mask = make_mask(1u << 1, 1, 1);
        input.key_spaces["other"].mask = make_mask(1u << 4, 1, 1);

        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        const auto publish = [&] {
            return draw_live_until(draw, [](const auto& f) { return f.published; });
        };

        REQUIRE(publish().published);

        // Case 1: GPU region gesture mutates "items" (pick_writes empty) and read k1 changes externally.
        scene.mutated_spaces = {"items"};
        input.states["emit_state"] = true;
        REQUIRE_FALSE(draw().published);
        input.states["k1"] = 2;
        scene.skipped.clear();
        int rollbacks_before = scene.rollbacks;
        const auto state_stale = publish();
        CHECK(state_stale.state_writes.empty());
        CHECK(scene.rollbacks == rollbacks_before + 1);
        CHECK(scene.skipped.count("items") == 1);

        // Case 2: GPU region gesture mutates "items" (pick_writes empty) and external GPU edit changes "items".
        REQUIRE_FALSE(draw().published);
        input.key_spaces["items"].mask = make_mask((1u << 1) | (1u << 2), 2, 2);
        scene.skipped.clear();
        rollbacks_before = scene.rollbacks;
        const auto mask_conflict = publish();
        CHECK(mask_conflict.state_writes.empty());
        CHECK(scene.rollbacks == rollbacks_before + 1);
        CHECK(scene.skipped.count("items") == 1);

        // Case 3: External edit hits only unrelated space "other" -> gesture + state write commit,
        // while "other" is skipped from mask merge.
        REQUIRE_FALSE(draw().published);
        input.key_spaces["other"].mask = make_mask(1u << 5, 1, 2);
        scene.skipped.clear();
        const int commits_before = scene.commits;
        const auto uncontested = publish();
        CHECK(wrote(uncontested, "derived"));
        CHECK(scene.commits == commits_before + 1);
        CHECK(scene.skipped.count("other") == 1);
        CHECK(scene.skipped.count("items") == 0);
    }
}

TEST_CASE("ui_piece: live scan keys separate final-frame overwrites, scan reads, and external edits (F4)") {
    using namespace caliper_ui;
    PanelSurface surface;

    SUBCASE("stale final-frame overwrite of a scan key drops while uncorrupted staged value survives") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_scan_overwrite", "live_scan_overwrite", R"luau(
return { draw = function(_ctx: UiContext)
    local active = state.get("active") :: boolean
    if not active then
        ui.text("Idle")
        return
    end
    local acc = state.get("scan_acc") :: number?
    if not acc then
        state.set("scan_acc", 7)
        ui.scan_progress(1, 2)
        return
    end
    local k1 = state.get("k1") :: number
    state.set("scan_acc", k1 * 100)
    state.set("k2", k1 * 10 + acc)
    ui.text("Done")
end }
)luau", limits);

        UiFrameInput input;
        input.states = {{"active", false}, {"k1", 1}, {"k2", 0}};
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };

        REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

        input.states["active"] = true;
        REQUIRE_FALSE(draw().published);
        REQUIRE(draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        }).held_mark);

        // Edit k1 externally before the final frame publishes: final-frame writes (scan_acc=100, k2=17)
        // must both drop, leaving only Stage 0's uncorrupted staged scan_acc=7.
        input.states["k1"] = 3;
        const auto out = draw_live_until(draw, [](const auto& f) { return f.published; });
        CHECK_FALSE(wrote(out, "k2"));
        REQUIRE(out.state_writes.size() == 1);
        CHECK(out.state_writes.front().id == "scan_acc");
        CHECK(out.state_writes.front().value == 7);
    }

    SUBCASE("external edit to a key read during the scan stage drops staged scan keys too") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_scan_read_dep", "live_scan_read_dep", R"luau(
return { draw = function(_ctx: UiContext)
    local active = state.get("active") :: boolean
    if not active then
        ui.text("Idle")
        return
    end
    local acc = state.get("scan_acc") :: number?
    if not acc then
        local k1 = state.get("k1") :: number
        state.set("scan_acc", k1 * 7)
        ui.scan_progress(1, 2)
        return
    end
    state.set("k2", acc + 1)
    ui.text("Done")
end }
)luau", limits);

        UiFrameInput input;
        input.states = {{"active", false}, {"k1", 1}, {"k2", 0}};
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };

        REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

        input.states["active"] = true;
        REQUIRE_FALSE(draw().published);
        REQUIRE(draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        }).held_mark);

        // k1 was read in Stage 0; editing k1 before final publication must drop both k2 and scan_acc.
        input.states["k1"] = 3;
        const auto out = draw_live_until(draw, [](const auto& f) { return f.published; });
        CHECK(out.state_writes.empty());
    }

    SUBCASE("external display edit to a scan key wins over staged scan writes") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_scan_ext_edit", "live_scan_ext_edit", R"luau(
return { draw = function(_ctx: UiContext)
    local active = state.get("active") :: boolean
    if not active then
        ui.text("Idle")
        return
    end
    local acc = state.get("scan_acc") :: number?
    if not acc then
        state.set("scan_acc", 7)
        ui.scan_progress(1, 2)
        return
    end
    state.set("observed_acc", acc)
    ui.text("Done " .. tostring(acc))
end }
)luau", limits);

        UiFrameInput input;
        input.states = {{"active", false}};
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };

        REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

        input.states["active"] = true;
        REQUIRE_FALSE(draw().published);
        REQUIRE(draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        }).held_mark);

        // External display edit sets scan_acc = 99 before publication.
        input.states["scan_acc"] = 99;
        const auto dropped = draw_live_until(draw, [](const auto& f) { return f.published; });
        CHECK(dropped.state_writes.empty());

        // Next draw must observe display's scan_acc = 99 with no stale scan_ overlay.
        const auto fresh = draw_live_until(draw, [](const auto& f) { return f.published; });
        REQUIRE(wrote(fresh, "observed_acc"));
        for (const auto& w : fresh.state_writes) {
            if (w.id == "observed_acc") CHECK(w.value == 99);
        }
    }
}

TEST_CASE("ui_piece: live params.get reads and cursor_writes drop atomically (F6, F7)") {
    using namespace caliper_ui;
    PanelSurface surface;

    SUBCASE("external edit to read param drops state_writes, cursor_writes, and commands atomically") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_param_cursor", "live_param_cursor", R"luau(
return { draw = function(_ctx: UiContext)
    local gain = params.get("gain") or 0
    ui.text("Gain " .. tostring(gain))
    if state.get("emit") then
        state.set("scaled", gain * 10)
        cursor.set({ step = 7 })
        cmd.run("run.set_param", { gain = gain })
    end
end }
)luau", limits);

        UiFrameInput input;
        input.panel_id = "param_panel";
        input.states = {{"emit", false}};
        input.params = {{"gain", 2.0}, {"unused", 1.0}};
        input.cursor.has_history = true;
        input.cursor.steps = {1, 5, 7, 10};
        input.cursor.step = 5;
        input.cursor.live = false;

        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        const auto publish = [&] {
            return draw_live_until(draw, [](const auto& f) { return f.published; });
        };

        REQUIRE(publish().published);

        // Mutate read param "gain" mid-flight: state_writes, cursor_writes, and commands all drop.
        input.states["emit"] = true;
        REQUIRE_FALSE(draw().published);
        input.params["gain"] = 3.0;
        const auto dropped = publish();
        CHECK(dropped.state_writes.empty());
        CHECK(dropped.cursor_writes.empty());
        CHECK(dropped.commands.empty());
        CHECK(dropped.commands_queued == 0);

        // Mutate only unread param "unused": all outputs survive.
        REQUIRE_FALSE(draw().published);
        input.params["unused"] = 99.0;
        const auto kept = publish();
        CHECK(wrote(kept, "scaled"));
        REQUIRE(kept.cursor_writes.size() == 1);
        CHECK(kept.cursor_writes.front().step == 7);
        REQUIRE(kept.commands.size() == 1);
        CHECK(kept.commands.front().args["gain"] == 3.0);
    }

    SUBCASE("stop and restart cancel active scan cleanly without leaking pending scan state (F7)") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_cancel_scan", "live_cancel_scan", R"luau(
return { draw = function(_ctx: UiContext)
    local active = state.get("active") :: boolean
    if not active then
        ui.text("Idle")
        return
    end
    local stage = (state.get("scan_stage") :: number?) or 0
    if stage < 2 then
        state.set("scan_stage", stage + 1)
        cmd.run("run.eval", { stage = stage })
        ui.scan_progress(stage, 2)
        return
    end
    state.set("done_stage", stage)
    ui.text("Done")
end }
)luau", limits);

        UiFrameInput input;
        input.states = {{"active", false}};
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };

        REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

        // Complete Stage 0 (scan_stage = 1 staged) and start Stage 1.
        input.states["active"] = true;
        REQUIRE_FALSE(draw().published);
        const auto s0 = draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        });
        REQUIRE(s0.commands.size() == 1);
        CHECK(s0.commands.front().args["stage"] == 0);

        // Stop and restart while Stage 1 is in flight; scan_ and pending_scan_ must clear cleanly.
        host.stop();
        host.restart();

        const auto after_restart = draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan;
        });
        REQUIRE(after_restart.commands.size() == 1);
        CHECK(after_restart.commands.front().args["stage"] == 0);
    }
}

TEST_CASE("ui_piece: live multi-stage scan records per-dependency first-touch baselines without false reset (R2-F2)") {
    using namespace caliper_ui;
    PanelSurface surface;

    auto make_pick = [](std::string space, std::int64_t key) {
        UiPickData pk;
        pk.space = std::move(space);
        pk.key = UiPickKey::from_int(key);
        pk.keys = {*pk.key};
        pk.index = key;
        return pk;
    };

    SUBCASE("changes to untouched key, param, and key space between Stage 0 and Stage 1 complete without reset") {
        UiPanelHost host{UiPanelHost::Mode::Live};
        UiFrameLimits limits;
        limits.quality_frame_ms = 0;
        host.set_piece("live_multistage_baseline", "live_multistage_baseline", R"luau(
return { draw = function(_ctx: UiContext)
    local active = state.get("active") :: boolean
    if not active then
        ui.text("Idle")
        return
    end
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
)luau", limits);

        UiFrameInput input;
        input.panel_id = "live_scan_baseline_panel";
        input.run = "run_a";
        input.states = {{"active", false}, {"k_a", 1}, {"k_b", 10}};
        input.params = {{"p_b", 1.0}};
        input.key_spaces["ks_b"].selection = make_pick("ks_b", 1);
        input.key_spaces["ks_b"].selection_seq = 1;

        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };

        REQUIRE(draw_live_until(draw, [](const auto& f) { return f.published; }).published);

        // Dispatch Stage 0 with k_b=10, p_b=1.0, ks_b=1.
        input.states["active"] = true;
        REQUIRE_FALSE(draw().published);

        // Before Stage 0 finishes (so Stage 1 will be dispatched with the updated values),
        // update k_b, p_b, and ks_b externally. Stage 0 never touched any of them.
        input.states["k_b"] = 20;
        input.params["p_b"] = 2.0;
        input.key_spaces["ks_b"].selection = make_pick("ks_b", 3);
        input.key_spaces["ks_b"].selection_seq = 2;

        // Stage 0 completes and immediately dispatches Stage 1 with k_b=20, p_b=2.0, ks_b=3.
        const auto s0 = draw_live_until(draw, [](const auto& f) {
            return f.held_mark && f.held_stage.id == caliper::LoadStageId::scan && !f.commands.empty();
        });
        REQUIRE(s0.commands.size() == 1);
        CHECK(s0.commands.front().args["stage"] == 0);

        // Stage 1 completes, records first-touch baselines (20, 2.0, 3), and dispatches Final without resetting!
        int stage0_count = 1;
        int stage1_count = 0;
        const auto done = draw_live_until(draw, [&](const auto& f) {
            for (const auto& cmd : f.commands) {
                if (cmd.name == "run.eval") {
                    if (cmd.args["stage"] == 0) ++stage0_count;
                    if (cmd.args["stage"] == 1) ++stage1_count;
                }
            }
            return f.published;
        });
        CHECK(stage0_count == 1);
        CHECK(stage1_count == 1);
        REQUIRE(wrote(done, "summary"));
        for (const auto& w : done.state_writes) {
            if (w.id == "seen_b") CHECK(w.value == 20);
            if (w.id == "seen_p") CHECK(w.value == 2.0);
            if (w.id == "seen_ks") CHECK(w.value == 3);
            if (w.id == "summary") CHECK(w.value == 1000 + 200 + 2 + 3);
        }
    }

    SUBCASE("editing a Stage-1 first-touch dependency after Stage 1 invalidates the scan cleanly") {
        UiStagedScan scan;
        UiFrameInput stage0_in;
        stage0_in.run = "run_a";
        stage0_in.states = {{"k_a", 1}, {"k_b", 10}};
        stage0_in.params = {{"p_b", 1.0}};
        stage0_in.key_spaces["ks_b"].selection = make_pick("ks_b", 1);
        stage0_in.key_spaces["ks_b"].selection_seq = 1;

        scan.record_stage(make_dispatch_snapshot(stage0_in), {"k_a"}, {}, {}, {{"stage", 1}});

        // Edit k_b, p_b, ks_b between Stage 0 and Stage 1 before Stage 1 touches them.
        UiFrameInput stage1_in = stage0_in;
        stage1_in.states["k_b"] = 20;
        stage1_in.params["p_b"] = 2.0;
        stage1_in.key_spaces["ks_b"].selection = make_pick("ks_b", 3);
        stage1_in.key_spaces["ks_b"].selection_seq = 2;

        CHECK_FALSE(staged_scan_stale(scan, make_dispatch_snapshot(stage1_in)));
        scan.record_stage(make_dispatch_snapshot(stage1_in), {"k_b"}, {"p_b"}, {"ks_b"}, {{"stage", 2}, {"seen_b", 20}});
        CHECK_FALSE(staged_scan_stale(scan, make_dispatch_snapshot(stage1_in)));

        // Mutating k_b after Stage 1 read it must invalidate.
        UiFrameInput after_kb = stage1_in;
        after_kb.states["k_b"] = 30;
        CHECK(staged_scan_stale(scan, make_dispatch_snapshot(after_kb)));

        // Mutating p_b after Stage 1 read it must invalidate.
        UiFrameInput after_pb = stage1_in;
        after_pb.params["p_b"] = 3.0;
        CHECK(staged_scan_stale(scan, make_dispatch_snapshot(after_pb)));

        // Mutating ks_b after Stage 1 read it must invalidate with key_space_conflict.
        UiFrameInput after_ks = stage1_in;
        after_ks.key_spaces["ks_b"].selection = make_pick("ks_b", 4);
        after_ks.key_spaces["ks_b"].selection_seq = 3;
        bool ks_conflict = false;
        std::set<std::string> changed;
        CHECK(staged_scan_stale(scan, make_dispatch_snapshot(after_ks), &ks_conflict, &changed));
        CHECK(ks_conflict);
        CHECK(changed.count("ks_b") == 1);
    }
}

TEST_CASE("ui_piece: completed live draw preserves read-only run.eval across sibling display state edits") {
    using namespace caliper_ui;
    PanelSurface surface;
    UiPanelHost host{UiPanelHost::Mode::Live};
    UiFrameLimits limits;
    limits.quality_frame_ms = 0;
    host.set_piece("live_stateful_run_eval", "live_stateful_run_eval", R"luau(
local pending_tag: number? = nil
local completed_digits = 0

return { draw = function(_ctx: UiContext)
    local reply_tag = (state.get("reply_tag") :: number?) or 0
    if pending_tag ~= nil and reply_tag == pending_tag then
        completed_digits = 512
        pending_tag = nil
    end
    if completed_digits == 0 and pending_tag == nil and state.get("start_scan") then
        pending_tag = 77
        cmd.run("run.eval", { key = "scan", tag = 77 })
        cmd.run("run.set_param", { lr = 0.05 })
    end
    local land_done = state.get("sr_land_done") :: number
    state.set("sr_scan_digits", completed_digits)
    state.set("seen_land_done", land_done)
    ui.text(string.format("digits=%d land=%d", completed_digits, land_done))
end }
)luau", limits);

    UiFrameInput input;
    input.panel_id = "probe_scores";
    input.run = "run_a";
    input.cursor.live = true;
    input.states = {{"start_scan", false}, {"sr_land_done", 0}, {"reply_tag", 0}};

    const auto draw = [&] {
        surface.begin({3, 3}, false);
        ++input.frame;
        auto out = host.draw({12, 12}, {300, 250}, input, {});
        surface.end();
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return out;
    };
    const auto publish = [&] {
        return draw_live_until(draw, [](const auto& frame) { return frame.published; });
    };

    REQUIRE(publish().published);

    // Dispatch a completed worker draw that commits pending_tag = 77 in VM state,
    // emits run.eval + run.set_param, and reads sibling display state sr_land_done.
    input.states["start_scan"] = true;
    REQUIRE_FALSE(draw().published);
    // Sibling panel updates sr_land_done before probe_scores publishes.
    input.states["sr_land_done"] = 13;
    const auto first_pub = publish();
    CHECK(first_pub.state_writes.empty());
    REQUIRE(first_pub.commands.size() == 1);
    CHECK(first_pub.commands_queued == 1);
    CHECK(first_pub.commands.front().name == "run.eval");
    CHECK(first_pub.commands.front().args["key"] == "scan");
    CHECK(first_pub.commands.front().args["tag"] == 77);

    // Deliver the evaluation reply for tag 77: the piece completes 512 digits without stalling.
    input.states["reply_tag"] = 77;
    REQUIRE_FALSE(draw().published);
    const auto finished_pub = publish();
    bool saw_completed = false;
    for (const auto& w : finished_pub.state_writes) {
        if (w.id == "sr_scan_digits") {
            CHECK(w.value == 512);
            saw_completed = true;
        }
    }
    CHECK(saw_completed);

    // Changing run or cursor step in filter_published_outputs still drops run.eval.
    for (const bool change_run : {true, false}) {
        UiFrameInput before_in;
        before_in.run = "run_a";
        before_in.cursor.live = false;
        before_in.cursor.step = 40;
        before_in.states = {{"sr_land_done", 0}};
        UiFrameInput now_in = before_in;
        if (change_run) now_in.run = "run_b";
        else now_in.cursor.step = 41;

        std::vector<UiStateWrite> writes = {{"sr_scan_digits", 512}};
        std::vector<UiPickWrite> pick_writes;
        std::optional<UiPickWrite> pick_write;
        std::vector<UiCursorWrite> cursor_writes;
        std::vector<UiCommandCall> commands;
        UiCommandCall eval_cmd;
        eval_cmd.name = "run.eval";
        eval_cmd.args = {{"key", "scan"}, {"tag", 77}};
        commands.push_back(eval_cmd);
        std::size_t queued = commands.size();

        const auto res = filter_published_outputs(
            make_dispatch_snapshot(before_in),
            make_dispatch_snapshot(now_in),
            {"sr_land_done"}, {}, {}, nullptr,
            writes, pick_writes, pick_write, cursor_writes, commands, queued);
        CHECK(res.dropped_effects);
        CHECK(commands.empty());
        CHECK(queued == 0);
    }
}
