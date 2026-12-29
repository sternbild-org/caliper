// The panels of one accepted result. Each linked panel shows the same evaluation, and the group changes in one frame.
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_live.h"

#include "runtime/blueprint_runtime/tests/stroke_test_data.h"
#include "runtime/blueprint_runtime/tests/stroke_test_pen.h"
#include "runtime/blueprint_runtime/tests/stroke_test_surface.h"

#include <core/session/history.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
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

namespace {
using namespace caliper_host::stroke;
using namespace caliper_ui;
using namespace stroke_test;
namespace cb = caliper_builder;
using nlohmann::json;

struct Upload final : UiSceneProvider {
    bool ready = false, visited = false;
    int commits = 0, rollbacks = 0;
    std::set<std::string> skipped;
    void finish_key_mask_frame(bool commit) override {
        if (commit) ++commits;
        else ++rollbacks;
    }
    void skip_key_mask_merge(const std::set<std::string>& spaces) override {
        skipped.insert(spaces.begin(), spaces.end());
    }
    std::function<bool()> end_panel_frame() override {
        return [this] { visited = true; return ready; };
    }
    BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
        const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override { return {}; }
    void stage_points(std::string_view, const UiScenePoints&) override {}
    void stage_lines(std::string_view, const UiSceneLines&) override {}
    std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
    std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
    UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
    void abort_viewport() override {}
};

TEST_CASE("Live Stroke Evidence dispatches the last edit on the first shared replay") {
    Surface surface;
    Pen p(true);
    auto& pen = *p.control;
    const auto& group = p.group;
    Upload upload;
    UiPanelHost pad{UiPanelHost::Mode::Live}, evidence{UiPanelHost::Mode::Live};
    evidence.set_scene_provider(&upload);
    const auto script = R"luau(
return { draw = function(ctx: UiContext)
    canvas.begin("marker", 120, 90)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
end }
)luau";
    pad.set_piece(group.pad, group.pad, script);
    evidence.set_piece(group.evidence, group.evidence, script);
    p.begin();
    p.edit('a', .25f);
    pen.accept_input(false);
    auto request = pen.submit(group.pad);
    REQUIRE(request);
    auto watch = std::make_shared<Watch>();
    pen.admitted(watch);
    auto first = full(id('a'), 0, 0, {}, false, 6);
    p.history.append_view(group.full.catalog, 0, first);
    watch->outcome.frame = first;
    watch->outcome.stamp = 0;
    *request->receipt = true;
    auto input = [&](const std::string& panel) {
        auto frame = p.input(panel);
        frame.frame = ImGui::GetFrameCount();
        return frame;
    };
    auto draw = [&] {
        p.begin();
        Controller::Placements places;
        auto& slow = places[group.evidence];
        slow.current = pen.current;
        auto map = UiLivePanel::draw_linked(evidence, {270, 12}, {490, 210}, input(group.evidence), {}, slow);
        auto& fast = places[group.pad];
        fast.current = pen.current;
        fast.draw_previous = !pen.ready(places);
        fast.controls = [&](auto& frame, const auto*) { pen.prepare(frame, true); };
        auto ink = UiLivePanel::draw_linked(pad, {12, 12}, {232, 210}, input(group.pad), {}, fast);
        pen.stage(places);
        slow.commit(map, input(group.evidence));
        fast.commit(ink, input(group.pad));
        REQUIRE_MESSAGE(map.error.ok(), map.error.message);
        REQUIRE_MESSAGE(ink.error.ok(), ink.error.message);
        if (pen.displayed_id().empty()) {
            CHECK_FALSE(watch->retired);
            CHECK_FALSE(pen.submit(group.pad));
            CHECK_FALSE(map.published);
            return !upload.ready && upload.visited && ink.published;
        }
        REQUIRE(upload.ready);
        REQUIRE(map.published);
        REQUIRE(ink.published);
        CHECK(watch->retired);
        CHECK(pen.displayed_id() == id('a'));
        for (auto* panel : {&pad, &evidence}) {
            const auto* shown = UiLivePanel::linked_frame(*panel, ImGui::GetFrameCount());
            REQUIRE(shown);
            REQUIRE_FALSE(shown->bound_sources.empty());
            for (const auto& source : shown->bound_sources) CHECK(source.evaluation_id == id('a'));
        }
        auto next = pen.submit(group.pad);
        REQUIRE(next);
        CHECK(next->command.evaluation_id == id('c'));
        CHECK(pen.active_revision() == 3);
        return true;
    };
    while (!surface.frame(draw)) std::this_thread::yield();
    p.edit('b', .5f);
    pen.accept_input(false);
    p.edit('c', .75f, "release");
    pen.accept_input(false);
    while (!surface.frame(draw)) std::this_thread::yield();
    CHECK(pen.waiting_revision() == 3);
    upload.ready = true;
    while (!surface.frame(draw)) std::this_thread::yield();
}

TEST_CASE("Stroke Evidence preserves Previous on a published redraw before replacement") {
    Surface surface;
    Pen p(true);
    p.history.select_run("run");
    auto& pen = *p.control;
    const auto& group = p.group;
    UiPanelHost panel{UiPanelHost::Mode::Live};
    bool titled = true;
    SUBCASE("The title owns the Previous label") {}
    SUBCASE("The titleless body owns the Previous label") { titled = false; }
    panel.set_piece(group.evidence, group.evidence, R"luau(
return { draw = function(ctx: UiContext)
    canvas.begin("marker", 120, 90)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
end }
)luau");

    constexpr ImU32 body_mark = IM_COL32(23, 191, 137, 255);
    auto show = [&](int square, int rendered_square, const std::string& evaluation, int step,
                    bool previous) {
        auto draw = [&] {
            p.begin(square);
            REQUIRE(pen.problem().empty());
            auto frame = p.input(group.evidence);
            frame.frame = ImGui::GetFrameCount();
            frame.states["square_size"] = square;
            frame.held_mark_in_chrome = titled;
            Controller::Placements places;
            auto& place = places[group.evidence];
            place.current = pen.current;
            auto out = UiLivePanel::draw_linked(panel, {12, 44}, {500, 305}, frame, {}, place);
            pen.stage(places);
            auto* list = ImGui::GetWindowDrawList();
            ImGui::PushStyleColor(ImGuiCol_FrameBg, body_mark);
            place.commit(out, frame);
            ImGui::PopStyleColor();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            REQUIRE_FALSE(out.stopped);
            if (!out.published) return false;
            CHECK_FALSE(out.kept_last_good_frame);
            CHECK(out.shown_step == step);
            CHECK(out.held_mark == previous);
            CHECK((out.held_stage.label == "Previous") == previous);
            CHECK(pen.displayed_id() == evaluation);
            const auto* linked = UiLivePanel::linked_frame(panel, ImGui::GetFrameCount());
            REQUIRE(linked);
            REQUIRE_FALSE(linked->bound_sources.empty());
            for (const auto& source : linked->bound_sources) CHECK(source.evaluation_id == evaluation);
            CHECK(linked->raw_sources.at("eval_reply").shape.front() ==
                  1 + (29 - rendered_square) * (29 - rendered_square));
            // Use the same held-title renderer as the deferred native header.
            caliper_host::BlueprintLook look;
            const ImRect strip({12, 12}, {500, 38});
            const int title_begin = list->VtxBuffer.Size;
            if (titled && out.held_mark && !out.running)
                caliper_host::draw_blueprint_held_title(list, strip, "Stroke Evidence", out, look);
            std::vector<ImVec2> ink;
            for (int i = title_begin; i < list->VtxBuffer.Size; ++i) {
                const auto& vertex = list->VtxBuffer[i];
                if (vertex.col != look.accent) continue;
                CHECK(strip.Contains(vertex.pos));
                ink.push_back(vertex.uv);
            }
            const std::u16string_view expected = previous && titled ? u"Step 9  \u00b7  Previous" : u"";
            auto* font = ImGui::GetFont()->GetFontBaked(look.mono_size);
            REQUIRE(font);
            std::size_t offset = 0;
            for (const auto character : expected) {
                if (character == u' ') continue;
                const auto* glyph = font->FindGlyph(character);
                REQUIRE(glyph);
                REQUIRE(offset < ink.size());
                CHECK(ink[offset].x == glyph->U0);
                CHECK(ink[offset].y == glyph->V0);
                offset += 4;
            }
            CHECK(ink.size() == offset);
            return true;
        };
        while (!surface.frame(draw)) std::this_thread::yield();
        CHECK(surface.drew(body_mark) == (previous && !titled));
    };

    auto reply = [&](const Request& request, int square, int step) {
        auto watch = std::make_shared<Watch>();
        pen.admitted(watch);
        std::vector<float> input(784);
        const auto& bytes = *request.command.buffers.at("values");
        REQUIRE(bytes.size() == input.size() * sizeof(float));
        std::memcpy(input.data(), bytes.data(), bytes.size());
        watch->outcome.frame = full(request.command.evaluation_id, step, 0, input, false, square);
        watch->outcome.stamp = step;
        *request.receipt = true;
        return watch;
    };

    p.begin();
    p.edit('a', .25f);
    pen.accept_input(false);
    const auto first = pen.submit(group.pad);
    REQUIRE(first);
    auto initial = reply(*first, 6, 9);
    show(6, 6, first->command.evaluation_id, 9, false);
    CHECK(initial->retired);

    UiPanelDrawOutput edit;
    edit.state_writes = {{"square_size", 1.0}};
    pen.intake(p.input(group.evidence, true), edit, -1);
    REQUIRE(pen.writes.size() == 1);
    CHECK(pen.writes.front().value == 1);
    show(1, 6, first->command.evaluation_id, 9, true);

    UiPanelDrawOutput pad;
    auto next = Pen::request('b');
    next.args = first->command.args;
    next.args["expand"]["occlude"]["size"] = 1;
    next.buffers["values"] = Pen::buffer(.25f);
    next.evaluation_run = p.history.run();
    pad.commands.push_back(std::move(next));
    pen.intake(p.input(group.pad), pad, -1);
    const auto replacement = pen.submit(group.pad);
    REQUIRE(replacement);
    CHECK(replacement->command.evaluation_id != first->command.evaluation_id);
    auto accepted = reply(*replacement, 1, 10);
    show(1, 1, replacement->command.evaluation_id, 10, false);
    CHECK(accepted->retired);
}

TEST_CASE("Stroke Evidence follows the cursor while the pad retains its stopped body") {
    Surface surface;
    Pen p;
    auto& pen = *p.control;
    const auto& group = p.group;
    p.history.append_view(group.full.catalog, 5, full('a', 5));
    p.history.append_view(group.scores.catalog, 10, scores('c', 'a', 10));
    p.history.append_view(group.full.catalog, 20, full('b', 20));
    p.history.append_view(group.scores.catalog, 20, scores('d', 'b', 20));
    Upload upload;
    UiPanelHost evidence{UiPanelHost::Mode::Live};
    evidence.set_scene_provider(&upload);
    evidence.set_piece(group.evidence, "evidence", R"luau(
return { draw = function(ctx: UiContext)
    local pen = ctx.props and ctx.props.stroke
    if not pen then return end
    ui.text(if pen.missing then "Previous" else "Evidence")
end }
)luau");
    bool stopped = false;
    auto display = [&](std::optional<int> step, int scores_step, bool missing = false) {
        auto cursor = p.history.cursor();
        cursor.live = !step;
        if (step) cursor.step = *step;
        p.history.set_cursor(cursor);
        upload.ready = upload.visited = false;
        std::optional<std::uint64_t> revision;
        surface.until([&] {
            pen.begin(nullptr, 6, true, stopped, false, 0);
            if (!revision) revision = pen.wanted;
            REQUIRE(pen.wanted == *revision);
            auto frame = p.input(group.evidence);
            REQUIRE(frame.raw_sources.at("eval_reply").step == scores_step);
            CHECK(frame.props["stroke"]["missing"] == missing);
            CHECK_FALSE(frame.props["stroke"].contains("work"));
            CHECK(p.input(group.pad).props["stroke"]["request_full"] == false);
            frame.frame = ImGui::GetFrameCount();
            Controller::Placements places;
            auto& place = places[group.evidence];
            place.current = pen.current;
            auto out = UiLivePanel::draw_linked(evidence, {12, 12}, {500, 305}, frame, {}, place);
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            pen.stage(places);
            place.commit(out, frame);
            CHECK_FALSE(pen.submit(group.pad));
            CHECK_FALSE(pen.submit(group.evidence));
            upload.ready = upload.visited;
            if (out.published && !missing) CHECK(out.shown_step == scores_step);
            return out.published;
        });
        CHECK(pen.current == *revision);
    };

    display(std::nullopt, 20);
    p.edit('e', 0.5f);
    pen.accept_input(false);
    auto pending = pen.submit(group.pad);
    REQUIRE(pending);
    SUBCASE("Stop at Live") {
        stopped = true;
        display(std::nullopt, 20);
        display(10, 10);
    }
    SUBCASE("Stop on the older pair") {
        display(10, 10);
        stopped = true;
        display(10, 10);
    }
    p.history.append_view(group.full.catalog, 30, full('e', 30));
    *pending->receipt = true;
    display(5, 10, true);
    display(std::nullopt, 20);
    CHECK(pen.work_id().empty());
    p.begin();
    auto pad = p.input(group.pad);
    CHECK(pad.props["stroke"]["pixels"][0] == 0.5);
    CHECK(pad.props["stroke"]["request_full"] == true);
}

TEST_CASE("Stroke Evidence holds both replays through a delayed sibling upload in either order") {
    Surface surface;
    Pen p;
    Upload upload, maps_upload;
    maps_upload.ready = true;
    UiPanelHost fast{UiPanelHost::Mode::Live}, slow{UiPanelHost::Mode::Live};
    fast.set_scene_provider(&maps_upload);
    slow.set_scene_provider(&upload);
    const auto script = R"luau(
return { draw = function(ctx: UiContext)
    local step = sources.tensor_step("eval_result")
    if state.get("emit") then
        if not state.get("progress") then
            state.set("progress", 1)
            cmd.run("run.eval", { stage = 1 })
            ui.scan_progress(1, 2)
            return
        end
        local gain = params.get("gain") or 0
        state.set("progress", 2)
        state.set("scaled", gain * 10)
        picks.select({ space = "items", key = 2 })
        cursor.set({ step = 10 })
        cmd.run("run.set_param", { gain = gain })
    end
    canvas.begin("marker", 120, 90)
    canvas.rect_filled(10, 10, 80, 40, if step == 10 then 0xFF228844 else 0xFF3366AA)
    canvas.finish()
    ui.button("Inspect")
end }
)luau";
    fast.set_piece("maps", "maps", script);
    slow.set_piece("detail", "detail", script);
    auto& pen = *p.control;
    bool reverse = false, omit_slow = false, rejoining = false, titled = false;
    constexpr ImU32 previous_fill = IM_COL32(23, 191, 137, 255);
    constexpr float detail_x = 270;
    ImVec2 inspect;
    bool emit = false;
    double gain = 2;
    int scans = 0;
    UiPanelDrawOutput maps;
    auto input = [&](const std::string& panel) {
        auto frame = p.input(panel);
        frame.frame = ImGui::GetFrameCount();
        frame.states["emit"] = emit && panel == "maps";
        frame.params["gain"] = gain;
        frame.cursor.has_history = true;
        frame.cursor.steps = {10, 12, 20};
        frame.held_mark_in_chrome = titled && panel == "detail";
        return frame;
    };
    auto draw = [&](int previous, int wanted, bool miss = false) {
        p.begin();
        Controller::Placements places;
        std::map<std::string, UiPanelDrawOutput> outputs;
        for (bool second : {reverse, !reverse}) {
            if (second && omit_slow) continue;
            const std::string panel = second ? "detail" : "maps";
            auto frame = input(panel);
            auto& place = places[panel];
            place.current = pen.current;
            const float x = second ? detail_x : 12;
            outputs[panel] = UiLivePanel::draw_linked(second ? slow : fast, {x, 12}, {x + 220, 210},
                                                        frame, {}, place);
        }
        const bool fast_ready = places.at("maps").ready(pen.wanted);
        pen.stage(places);
        for (auto& [panel, place] : places) {
            auto& out = outputs.at(panel);
            const bool held_detail = rejoining && panel == "detail" && place.mark_previous && !place.publishing();
            if (held_detail) {
                // The final placement supplies the retained step even without the early output.
                out.shown_step.reset();
                out.kept_last_good_frame = false;
                ImGui::PushStyleColor(ImGuiCol_FrameBg, previous_fill);
            }
            place.commit(out, input(panel));
            if (held_detail) ImGui::PopStyleColor();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            if (miss || out.published) {
                const auto* shown = UiLivePanel::linked_frame(panel == "detail" ? slow : fast, ImGui::GetFrameCount());
                REQUIRE(shown);
                CHECK(shown->props.at("stroke").at("missing") == (miss && out.published));
            }
            if (miss && !out.published) {
                CHECK(out.held_mark);
                CHECK(std::any_of(out.widgets.begin(), out.widgets.end(),
                                  [](const auto& widget) { return widget.label == "Inspect"; }));
            }
            if (!rejoining) CHECK((out.held_stage.label == "Previous") == (miss && !out.published));
            if (panel == "maps") {
                maps = out;
                if (!out.published) {
                    CHECK(out.state_writes.empty());
                    CHECK(out.pick_writes.empty());
                    CHECK(out.cursor_writes.empty());
                    if (!out.commands.empty()) {
                        REQUIRE(out.commands.size() == 1);
                        CHECK(out.commands.front().name == "run.eval");
                        ++scans;
                    }
                }
            }
            if (panel == "detail" && out.published) {
                const auto button = std::find_if(out.widgets.begin(), out.widgets.end(),
                    [](const auto& widget) { return widget.label == "Inspect"; });
                REQUIRE(button != out.widgets.end());
                const auto& rect = button->rect;
                inspect = {rect[0] + rect[2] / 2, rect[1] + rect[3] / 2};
            }
            if (panel == "detail" && slow.stopped()) {
                CHECK_FALSE(place.active());
                CHECK(out.stopped);
                CHECK(out.kept_last_good_frame);
                CHECK_FALSE(out.published);
                CHECK(out.shown_step == previous);
                CHECK(std::any_of(out.widgets.begin(), out.widgets.end(),
                                  [](const auto& widget) { return widget.label == "Restart"; }));
            } else if (rejoining) {
                CHECK_FALSE(out.stopped);
                CHECK_FALSE(out.loading);
                CHECK_FALSE(out.empty_state);
                if (panel == "maps") {
                    CHECK(out.shown_step == wanted);
                } else if (out.published) {
                    CHECK(upload.ready);
                    CHECK(maps_upload.ready);
                    CHECK(out.shown_step == wanted);
                    CHECK_FALSE(out.held_mark);
                    CHECK_FALSE(out.kept_last_good_frame);
                } else {
                    CHECK(out.kept_last_good_frame);
                    CHECK(out.shown_step == previous);
                    CHECK(out.held_mark);
                    CHECK(out.held_stage.label == "Previous");
                    CHECK_FALSE(place.pending());
                    CHECK_FALSE(slow.piece_input().body_hovered(*ImGui::GetCurrentContext()));
                    CHECK(std::all_of(out.widgets.begin(), out.widgets.end(),
                                      [](const auto& widget) { return widget.label == "Stop"; }));
                }
            } else if (upload.ready || omit_slow || slow.stopped()) {
                CHECK(out.published);
                CHECK(out.shown_step == wanted);
            } else if (previous) {
                CHECK(out.kept_last_good_frame);
                CHECK_FALSE(out.loading);
                CHECK_FALSE(out.empty_state);
                CHECK(out.shown_step == previous);
            } else {
                CHECK_FALSE(out.shown_step);
                CHECK_FALSE(out.published);
                if (panel == "detail") CHECK(out.loading);
            }
        }
        if (!maps_upload.ready) return maps_upload.visited && places.at("detail").ready(pen.wanted);
        if (rejoining) return upload.ready ? outputs.at("detail").published : upload.visited;
        return fast_ready && (upload.visited || slow.stopped());
    };
    p.history.append_view(p.group.full.catalog, 10, full('a', 10));
    p.history.append_view(p.group.scores.catalog, 12, scores('c', 'a', 12));
    surface.until([&] { return draw(0, 10); });
    upload.ready = true;
    surface.until([&] { return draw(0, 10); });
    REQUIRE(surface.drew(0xFF228844));
    reverse = true;
    upload.ready = upload.visited = false;
    p.history.append_view(p.group.full.catalog, 20, full('b', 20));
    p.history.append_view(p.group.scores.catalog, 20, scores('d', 'b', 20));
    bool conflict = false;
    SUBCASE("A read parameter changes after the maps finish") {
        reverse = false;
        emit = conflict = true;
    }
    SUBCASE("The dispatch inputs still match at the delayed vote") { emit = true; }
    const int commits = maps_upload.commits, rollbacks = maps_upload.rollbacks;
    surface.until([&] { return draw(10, 20); });
    CHECK(surface.drew(0xFF228844));
    CHECK_FALSE(surface.drew(0xFF3366AA));
    if (emit) {
        REQUIRE(scans == 1);
        CHECK(maps_upload.commits == commits);
        CHECK(maps_upload.rollbacks == rollbacks + 1); // Only the scan rolled back.
        if (conflict) gain = 3;
        surface.until([&] { return draw(10, 20); });
        CHECK(maps_upload.commits == commits);
        CHECK(maps_upload.rollbacks == rollbacks + 1);
        upload.ready = true;
    }
    SUBCASE("All visible members change together") { upload.ready = true; }
    SUBCASE("A hidden sibling returns before the group can publish the held selection") {
        SUBCASE("A title owns the Previous indication") { titled = true; }
        SUBCASE("A titleless panel draws the Previous indication in its body") {}
        omit_slow = true;
        surface.until([&] { return draw(10, 20); });
        CHECK_FALSE(surface.drew(0xFF228844));
        CHECK(surface.drew(0xFF3366AA));
        omit_slow = false;
        rejoining = true;
        p.scrub(20);
        upload.ready = true;
        maps_upload.ready = maps_upload.visited = false;
        surface.until([&] { return draw(10, 20); });
        CHECK(surface.drew(0xFF228844, detail_x));
        CHECK_FALSE(surface.drew(0xFF3366AA, detail_x));
        CHECK(surface.drew(previous_fill, detail_x) == !titled);
        maps_upload.ready = true;
    }
    SUBCASE("A stopped sibling keeps its body and rejoins at the current result") {
        slow.stop();
        REQUIRE(slow.stopped());
        upload.visited = false;
        surface.until([&] { return draw(10, 20); });
        CHECK_FALSE(slow.busy());
        CHECK_FALSE(upload.visited);
        CHECK(surface.drew(0xFF228844, detail_x));
        CHECK(surface.drew(0xFF3366AA));
        slow.restart();
        rejoining = true;
        ImGui::GetIO().AddMousePosEvent(inspect.x, inspect.y);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        surface.until([&] { return draw(10, 20); });
        CHECK(surface.drew(0xFF228844, detail_x));
        CHECK(surface.drew(0xFF3366AA));
        CHECK_FALSE(surface.drew(0xFF3366AA, detail_x));
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        upload.ready = true;
    }
    SUBCASE("A miss marks the previous pair from the first held frame") {
        const auto prior = pen.current;
        p.scrub(10); // The first scores belong to step 12.
        upload.visited = false;
        surface.until([&] { return draw(10, 10, true); });
        CHECK(pen.current == prior);
        CHECK(surface.drew(0xFF228844, detail_x));
        CHECK_FALSE(surface.drew(0xFF3366AA));
        upload.ready = true;
        surface.until([&] { return draw(10, 10, true); });
        REQUIRE(pen.current == pen.wanted);
        auto cursor = p.history.cursor();
        cursor.live = true;
        p.history.set_cursor(cursor);
        upload.ready = upload.visited = false;
        surface.until([&] { return draw(10, 20); });
        upload.ready = true;
    }
    surface.until([&] { return draw(10, 20); });
    CHECK_FALSE(surface.drew(0xFF228844));
    CHECK(surface.drew(0xFF3366AA));
    CHECK(surface.drew(0xFF3366AA, detail_x));
    if (emit) {
        REQUIRE(maps.published);
        const std::size_t effects = conflict ? 0 : 1;
        CHECK(maps_upload.commits == commits + (conflict ? 0 : 1));
        CHECK(maps_upload.rollbacks == rollbacks + (conflict ? 2 : 1));
        CHECK(maps_upload.skipped.count("") == conflict);
        CHECK(maps_upload.skipped.count("items") == conflict);
        REQUIRE(maps.state_writes.size() == 1 + effects);
        CHECK(maps.state_writes.front().id == "progress");
        CHECK(maps.state_writes.front().value == (conflict ? 1 : 2));
        CHECK(maps.pick_write.has_value() == !conflict);
        CHECK(maps.pick_writes.size() == effects);
        CHECK(maps.cursor_writes.size() == effects);
        CHECK(maps.commands_queued == effects);
        REQUIRE(maps.commands.size() == effects);
        if (!conflict) CHECK(maps.commands.front().name == "run.set_param");

        // Replaying the accepted body while both new uploads wait has no effects.
        emit = false;
        maps_upload.ready = upload.ready = false;
        surface.until([&] { draw(20, 20); return true; });
        CHECK(maps.kept_last_good_frame);
        CHECK_FALSE(maps.published);
        CHECK(maps.commands.empty());
        CHECK(scans == 1);
        CHECK(maps_upload.commits == commits + (conflict ? 0 : 1));
        CHECK(maps_upload.rollbacks == rollbacks + (conflict ? 2 : 1));
    }
}

TEST_CASE("Stroke Evidence keeps the visible channel choice through a delayed pair change") {
    Surface surface;
    Pen p;
    auto& pen = *p.control;
    const std::string maps = "conv_layers", detail = "pool_inspector";
    std::string writer;
    json states = {{"selected_layer", "conv1"}, {"selected_channel", 0}};
    SUBCASE("Maps select a channel in Conv2") { writer = maps; }
    SUBCASE("Maps switch layers at the same channel") {
        writer = maps;
        states["selected_channel"] = 7;
    }
    SUBCASE("Detail changes the channel with its own upload on hold") {
        writer = detail;
        states["selected_layer"] = "conv2";
    }
    const auto& reader = writer == maps ? detail : maps;
    Upload click, sibling;
    click.ready = sibling.ready = true;
    UiPanelHost control{UiPanelHost::Mode::Live}, peer{UiPanelHost::Mode::Live};
    control.set_scene_provider(&click);
    peer.set_scene_provider(&sibling);
    const auto script = R"luau(
return { draw = function(ctx: UiContext)
    local step = sources.tensor_step("eval_result")
    local layer = state_typed.str("selected_layer", "conv1")
    local channel = state_typed.int("selected_channel", 0)
    if ui.button("Select", 120, 36) then
        if layer ~= "conv2" then state.set("selected_layer", "conv2") end
        state.set("selected_channel", if step == 10 then 7 else 9)
    end
    canvas.begin("marker", 120, 90)
    local color = if step == 10 then 0xFF228844
        elseif layer == "conv2" and channel == 7 then 0xFF3366AA else 0xFFBB1122
    canvas.rect_filled(10, 10, 80, 40, color)
    canvas.finish()
end }
)luau";
    control.set_piece(writer, writer, script);
    peer.set_piece(reader, reader, script);
    std::map<std::string, UiPanelDrawOutput> outputs;
    int changes = 0;
    auto input = [&](const auto& panel) {
        auto frame = p.input(panel);
        frame.frame = ImGui::GetFrameCount();
        frame.states = states;
        return frame;
    };
    auto draw = [&] {
        p.begin();
        Controller::Placements places;
        // Keep the service and publication order fixed as the writer changes sides.
        for (const auto& panel : {maps, detail}) {
            auto& place = places[panel];
            place.current = pen.current;
            place.controls = [&](auto& frame, const auto*) { pen.prepare(frame, true); };
            place.intake = [&](const auto& frame, auto& out) { return pen.intake(frame, out, -1); };
            const float x = panel == maps ? 12 : 270;
            outputs[panel] = UiLivePanel::draw_linked(panel == writer ? control : peer,
                {x, 12}, {x + 220, 210}, input(panel), {}, place);
        }
        const bool prepared = places.at(reader).ready(pen.wanted);
        pen.stage(places);
        for (const auto& panel : {maps, detail}) {
            auto& out = outputs.at(panel);
            places.at(panel).commit(out, input(panel));
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            CHECK(out.commands.empty());
            if (!out.state_writes.empty()) {
                CHECK(panel == writer);
                CHECK(out.shown_step == 10);
                ++changes;
                for (const auto& write : out.state_writes) states[write.id] = write.value;
            }
            if (out.shown_step == 20) {
                const auto* shown = UiLivePanel::linked_frame(panel == writer ? control : peer, ImGui::GetFrameCount());
                REQUIRE(shown);
                CHECK(shown->states.at("selected_layer") == "conv2");
                CHECK(shown->states.at("selected_channel") == 7);
            }
        }
        CHECK(outputs.at(maps).shown_step == outputs.at(detail).shown_step);
        return prepared;
    };
    p.history.append_view(p.group.full.catalog, 10, full('a', 10));
    p.history.append_view(p.group.scores.catalog, 10, scores('c', 'a', 10));
    surface.until([&] { draw(); return outputs.at(writer).published; });
    const auto& widgets = outputs.at(writer).widgets;
    const auto button = std::find_if(widgets.begin(), widgets.end(),
                                     [](const auto& w) { return w.label == "Select"; });
    REQUIRE(button != widgets.end());
    const auto r = button->rect;

    // The sibling has a complete B before the press reaches A.
    click.ready = click.visited = false;
    p.history.append_view(p.group.full.catalog, 20, full('b', 20));
    p.history.append_view(p.group.scores.catalog, 20, scores('d', 'b', 20));
    surface.until([&] { return draw() && click.visited; });
    REQUIRE(outputs.at(reader).shown_step == 10);
    const int rollbacks = sibling.rollbacks;
    ImGui::GetIO().AddMousePosEvent(r[0] + r[2] / 2, r[1] + r[3] / 2);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    click.ready = true;
    surface.until([&] { draw(); return outputs.at(writer).published; });
    REQUIRE(outputs.at(writer).shown_step == 10);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    if (writer == detail) {
        click.ready = click.visited = false;
        surface.until([&] { draw(); return click.visited; });
        CHECK(changes == 0);
        click.ready = true;
    }
    surface.until([&] { draw(); return outputs.at(writer).published; });
    REQUIRE(changes == 1);
    REQUIRE(states.at("selected_layer") == "conv2");
    REQUIRE(states.at("selected_channel") == 7);
    REQUIRE(sibling.rollbacks == rollbacks);
    CHECK(surface.drew(0xFF228844));
    // The next vote must reject the old selection before either B replay appears.
    surface.until([&] { draw(); return outputs.at(reader).shown_step == 20; });
    CHECK(changes == 1);
    CHECK(sibling.rollbacks == rollbacks + 1);
    CHECK_FALSE(surface.drew(0xFF228844));
    CHECK_FALSE(surface.drew(0xFFBB1122));
    CHECK(surface.drew(0xFF3366AA, 270));
}

TEST_CASE("Stroke Evidence takes the local edit before a refused body and releases only on publication") {
    Surface surface;
    Pen p;
    UiPanelHost host{UiPanelHost::Mode::Live};
    host.set_piece("pad", "pad", R"luau(
return { draw = function(ctx: UiContext)
    local pen = ctx.props and ctx.props.stroke
    if not pen then return end
    if pen.revision == 0 then
        local raw = buffer.create(784 * 4)
        buffer.writef32(raw, 0, 0.5)
        cmd.run("stroke.edit", {revision = 1, gesture = 1, action = "ink", raw = raw})
        cmd.run("run.eval", {shape = {1,1,28,28}, values = buffer.create(784 * 4)})
        return
    end
    if pen.pixels[1] == 0.5 then
        ui.text("Restored ink")
        cmd.run("run.set_param", { gain = 2 })
    end
end }
)luau");
    auto& pen = *p.control;
    const auto& pad = p.group.pad;
    bool refused = false;
    surface.until([&] {
        p.begin();
        auto input = p.input(pad);
        input.frame = ImGui::GetFrameCount();
        Controller::Placements places;
        auto& place = places[pad];
        place.current = pen.current;
        place.intake = [&](const auto& frame, auto& out) { return pen.intake(frame, out, -1); };
        auto out = UiLivePanel::draw_linked(host, {12, 12}, {300, 220}, input, {}, place);
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        pen.accept_input(false);
        pen.stage(places);
        place.commit(out, input);
        if (!out.published) CHECK(out.commands.empty());
        if (out.partial_frame) {
            CHECK_FALSE(out.published);
            CHECK(p.input(pad).props["stroke"]["pixels"][0] == 0.5);
            refused = true;
        }
        if (!out.published) return false;
        CHECK(refused);
        REQUIRE(out.commands.size() == 1);
        CHECK(out.commands.front().name == "run.set_param");
        auto command = pen.submit(pad);
        REQUIRE(command);
        CHECK(command->command.name == "run.eval");
        CHECK_FALSE(pen.submit(pad));
        return true;
    });
}

}  // namespace
