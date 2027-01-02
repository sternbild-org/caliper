// The page records the published frame and command refusal of a piece.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "blueprint_test_data.h"
#include "blueprint_test_workspace.h"
#include "compute/programs/pieces.h"
#include "core/blueprint/blueprint.h"
#include "core/blueprint/format.h"
#include "core/session/frame_snapshot.h"
#include "core/session/history.h"
#include "core/session/page_snapshot.h"
#include "core/session/session.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/catalog_providers/live_catalog.h"
#include "runtime/interface_engine/ui_clock.h"
#include "support/builder/page_session.h"
#include "support/interface_engine/test_clock.h"

#include "core/commands/queue.h"
#include "runtime/interface_engine/ui_live.h"
#include <imgui.h>
#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_instrument;

// A workspace with the instrument "board", which has one ui panel "main" with this script. `data` has its sources and
// states, and `bind` their names in the panel.
static std::filesystem::path script_panel_workspace(const char* name, const char* script, const std::string& data,
                                                    const std::string& bind = "{}") {
    namespace blueprint = caliper_builder::blueprint;
    blueprint::Piece piece;
    piece.name = "script_panel";
    piece.version = 1;
    piece.ui = blueprint::Ui{16.0};
    piece.files["ui.luau"] = script;
    piece.hash = caliper_builder::programs::piece_hash(piece);
    auto parsed = blueprint::parse_toml("caliper_blueprint = 4\n" + data + R"(
[[panel]]
id = "main"
primitive = "ui"
bind = )" + bind + "\n");
    REQUIRE(parsed.ok());
    auto& board = parsed.blueprint;
    board.pieces.push_back(piece);
    blueprint::Program program;
    program.id = "p_main";
    program.panel = "main";
    program.piece = blueprint::PieceRef{piece.name, piece.version, piece.hash, blueprint::PieceFrom::inline_piece};
    board.programs.push_back(program);
    const std::filesystem::path ws = blueprint_test::fresh_dir(name);
    write_instrument(ws, "board", "Board");
    std::ofstream(ws / "instruments/board/board.blueprint.toml") << blueprint::to_toml(board);
    return ws;
}

TEST_CASE("blueprint page: a value that a piece writes does not end the refusal of its command") {
    const auto ws = script_panel_workspace("page-piece-notice", R"luau(
--!strict
local draws = 0
return {
    draw = function(_ctx: UiContext): ()
        draws += 1
        if draws == 1 then
            cmd.run("panel.data", { panel = "nowhere" })
        end
        state.set("draws", draws)
    end,
}
)luau", R"([[state]]
id = "draws"
type = "integer"
default = 0)");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    auto& page = fixture.page;
    const auto draw = [&] {
        fixture.app.frame();
        ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
        return fixture.app.session()->frame_snapshot()->page->states.at("draws").get<int>();
    };
    // The queue refuses the command of the first draw before it takes the values of the later draws.
    while (draw() < 10) {}
    CHECK(page.stroke_runtime()->panel_notice("main").find("panel.data was refused") == 0);
}

TEST_CASE("blueprint page: the frame log names a new frame of another step") {
    const auto ws = script_panel_workspace("page-frame-log", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local value = sources.tensor("value")
        ui.text(if value then tostring(value.values[1]) else "No value")
    end,
}
)luau", R"([[source]]
id = "value"
catalog = "live:value"
history = 8)", R"({ value = "value" })");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    auto& session = *fixture.app.session();
    REQUIRE(session.data_sources().set(caliper_builder::CatalogKind::live, std::make_shared<LiveCatalog>()));
    for (const int step : {4, 8})
        session.history().append_view("live:value", step, blueprint_test::f32("", "", {1}, {float(step)}).tensor);
    const auto draw = [&](int step) {
        blueprint_test::ok(session, "cursor.set", {{"step", step}});
        fixture.app.frame();
        ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
        return nlohmann::json::parse(fixture.page.source_frame_json()).value("main", nlohmann::json::object());
    };
    const auto published = [&] {
        const auto out = fixture.page.stroke_runtime()->ui_panel_output("main");
        return out && out->published;
    };
    // The frame does not wait for the worker, thus the cursor moves on during each draw.
    caliper_ui::UiLiveWaitClock no_wait;
    no_wait.on_await = [](auto) { return false; };
    caliper_ui::UiLiveWaitClock::current() = &no_wait;
    int step = 8;
    nlohmann::json shown;
    do shown = draw(step = 12 - step);
    while (!published() || shown.at("shown_step") == shown.at("cursor_step"));
    CHECK(shown.at("marked_other_step") == true);
    CHECK(shown.at("held") == false);
    do shown = draw(step);
    while (shown.at("shown_step") != step);
    CHECK(shown.at("marked_other_step") == false);
    caliper_ui::UiLiveWaitClock::current() = nullptr;
}

TEST_CASE("blueprint page: capture.frame names a UI panel until it shows the current inputs") {
    namespace cb = caliper_builder;
    constexpr ImU32 kOldColor = 0xFF228844u;
    constexpr ImU32 kNewColor = 0xFF4455AAu;
    const auto ws = script_panel_workspace("capture-held-ui-state", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local phase = state.get("phase")
        local drawn = state.get("drawn")
        if phase == 1 and scene.begin("hold", 80, 40) then
            scene.points("pts", { xs = { 0 }, ys = { 0 } })
            local _ = scene.finish()
        end
        local _ = canvas.begin("swatch", 80, 40)
        canvas.rect_filled(0, 0, 60, 30, if phase == 1 then 0xFF4455AA else 0xFF228844)
        canvas.finish()
        if drawn ~= phase then
            state.set("drawn", phase)
        end
    end,
}
)luau", R"([[state]]
id = "phase"
type = "integer"
default = 0
[[state]]
id = "drawn"
type = "integer"
default = -1)");

    HeadlessPageUi ui;
    std::optional<caliper_api::CaptureContent> requested;
    AppSession::Hooks hooks;
    hooks.request_capture = [&](auto content) { requested = content; };
    hooks.encode_png = [](const std::uint8_t*, std::uint32_t w, std::uint32_t h, std::string* png) {
        *png = "PNG:" + std::to_string(w) + "x" + std::to_string(h);
        return true;
    };
    PageSession fixture(ws, {}, std::move(hooks));
    fixture.open("board");
    auto& session = *fixture.app.session();

    const auto has_color = [](ImU32 color) {
        const ImDrawData* data = ImGui::GetDrawData();
        if (!data) return false;
        for (const ImDrawList* list : data->CmdLists)
            for (const ImDrawVert& v : list->VtxBuffer)
                if (v.col == color) return true;
        return false;
    };
    const auto draw_frame = [&] {
        fixture.app.frame();
        ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
        if (const auto out = fixture.page.stroke_runtime()->ui_panel_output("main"))
            REQUIRE_MESSAGE(out->error.ok(), out->error.code << ": " << out->error.message);
    };
    const auto settled_on = [&](int expected) {
        const auto out = fixture.page.stroke_runtime()->ui_panel_output("main");
        const auto* host = fixture.page.stroke_runtime()->ui_panel_host("main");
        const auto snap = session.frame_snapshot();
        return out && out->published && host && !host->busy() && !host->has_ready_live_frame() &&
               snap && snap->page && snap->page->states.at("drawn") == expected;
    };

    bool first_picture = false;
    SUBCASE("The panel awaits its first picture") {
        first_picture = true;
    }
    SUBCASE("The panel holds a picture from an earlier state") {
        while (!settled_on(0)) draw_frame();
        REQUIRE(has_color(kOldColor));
        REQUIRE_FALSE(has_color(kNewColor));
    }

    // Change state to phase = 1 while the UI panel's ShownPanel data phase stays settled.
    blueprint_test::ok(session, "state.set", {{"id", "phase"}, {"value", 1}});
    const auto updated = session.publish_frame();
    REQUIRE(updated);
    REQUIRE(updated->page);
    REQUIRE(updated->page->states.at("phase") == 1);
    const cb::ShownPanel* shown = cb::shown_panel(*updated->page, "main");
    REQUIRE(shown != nullptr);
    REQUIRE(shown->phase() == cb::ShownPanel::Phase::settled);

    // The scene needs several service calls. A draw without a wait cannot finish it.
    cb::CommandInvocation first_req;
    first_req.origin = cb::CommandOrigin::mcp;
    first_req.name = "capture.frame";
    auto first_capture = session.queue().submit(std::move(first_req));
    fixture.frames_until([&] { return requested.has_value(); });
    requested.reset();

    {
        ScopedLiveWaitClock no_wait;
        no_wait.clock.on_await = [](auto) { return false; };

        ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
        const auto held = fixture.page.stroke_runtime()->ui_panel_output("main");
        const auto* host = fixture.page.stroke_runtime()->ui_panel_host("main");
        REQUIRE(held.has_value());
        REQUIRE_MESSAGE(held->error.ok(), held->error.code << ": " << held->error.message);
        REQUIRE(host != nullptr);
        REQUIRE_FALSE(held->published);
        if (first_picture) {
            REQUIRE(held->loading);
            REQUIRE_FALSE(held->kept_last_good_frame);
            REQUIRE_FALSE(has_color(kOldColor));
        } else {
            REQUIRE(held->kept_last_good_frame);
            REQUIRE(host->busy());
            REQUIRE(has_color(kOldColor));
        }
        CHECK(held->input_changed);
        REQUIRE_FALSE(has_color(kNewColor));
        fixture.app.capture_drawn(true, fixture.page.changed_ui_inputs());
        fixture.app.capture_ready(1, 1, {0, 0, 0, 255});
    }

    const cb::CommandResult first_reply = fixture.answer(first_capture);
    REQUIRE_MESSAGE(first_reply.ok, first_reply.error.message);
    const nlohmann::json first_result = cb::command_result_value(first_reply);
    CHECK(first_result.at("unsettled") == nlohmann::json::array({"main"}));

    // Once the worker completes phase = 1, the drawn frame shows the new state and unsettled is empty.
    while (!settled_on(1)) draw_frame();
    REQUIRE(has_color(kNewColor));
    REQUIRE_FALSE(has_color(kOldColor));

    cb::CommandInvocation second_req;
    second_req.origin = cb::CommandOrigin::mcp;
    second_req.name = "capture.frame";
    auto second_capture = session.queue().submit(std::move(second_req));
    fixture.frames_until([&] { return requested.has_value(); });
    requested.reset();
    // With identical input a second busy draw replays the right picture.
    {
        ScopedLiveWaitClock no_wait;
        no_wait.clock.on_await = [](auto) { return false; };
        ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
        const auto replay = fixture.page.stroke_runtime()->ui_panel_output("main");
        REQUIRE(replay);
        REQUIRE(replay->kept_last_good_frame);
        CHECK_FALSE(replay->input_changed);
    }
    REQUIRE(has_color(kNewColor));
    fixture.app.capture_drawn(true, fixture.page.changed_ui_inputs());
    fixture.app.capture_ready(1, 1, {0, 0, 0, 255});
    const cb::CommandResult second_reply = fixture.answer(second_capture);
    REQUIRE_MESSAGE(second_reply.ok, second_reply.error.message);
    CHECK(cb::command_result_value(second_reply).at("unsettled") == nlohmann::json::array());
}

TEST_CASE("blueprint page: capture.frame names a slider handle ahead of its data") {
    namespace cb = caliper_builder;
    constexpr ImU32 handle_color = IM_COL32(247, 11, 211, 255);
    const auto ws = script_panel_workspace("capture-slider-ahead-of-data", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local value = state.get("value")
        local next, changed = ui.slider_int("Value", value, 1, 9)
        local _ = canvas.begin("Data", 80, 40)
        canvas.rect_filled(0, 0, 60, 30, if value == 5 then 0xFF228844 else 0xFF4455AA)
        canvas.finish()
        if changed then
            state.set("value", next)
            if scene.begin("hold", 80, 40) then
                scene.points("hold", { xs = { 0 }, ys = { 0 } })
                local _ = scene.finish()
            end
        end
    end,
}
)luau", R"([[state]]
id = "value"
type = "integer"
default = 5)");

    HeadlessPageUi ui;
    auto& style = ImGui::GetStyle();
    style.Colors[ImGuiCol_SliderGrab] = ImGui::ColorConvertU32ToFloat4(handle_color);
    style.Colors[ImGuiCol_SliderGrabActive] = ImGui::ColorConvertU32ToFloat4(handle_color);
    style.GrabRounding = 0;
    std::optional<caliper_api::CaptureContent> requested;
    AppSession::Hooks hooks;
    hooks.request_capture = [&](auto content) { requested = content; };
    hooks.encode_png = [](const std::uint8_t*, std::uint32_t w, std::uint32_t h, std::string* png) {
        *png = "PNG:" + std::to_string(w) + "x" + std::to_string(h);
        return true;
    };
    PageSession fixture(ws, {}, std::move(hooks));
    fixture.open("board");
    auto& session = *fixture.app.session();
    const auto draw = [&] {
        fixture.app.frame();
        ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
        const auto out = fixture.page.stroke_runtime()->ui_panel_output("main");
        REQUIRE(out);
        REQUIRE_MESSAGE(out->error.ok(), out->error.code << ": " << out->error.message);
        return *out;
    };
    const auto publish = [&] {
        auto out = draw();
        const auto* host = fixture.page.stroke_runtime()->ui_panel_host("main");
        REQUIRE(host);
        while (!out.published || host->busy() || host->has_ready_live_frame()) out = draw();
        return out;
    };
    const auto initial = publish();
    ImRect track;
    bool has_track = false;
    for (const auto& widget : initial.widgets) {
        const auto& r = widget.rect;
        if (widget.label == "Value") {
            track = ImRect(r[0], r[1], r[0] + r[2], r[1] + r[3]);
            has_track = true;
        }
    }
    REQUIRE(has_track);
    const auto shows_five = [] {
        for (const auto* list : ImGui::GetDrawData()->CmdLists)
            for (const auto& vertex : list->VtxBuffer)
                if (vertex.col == 0xFF228844u) return true;
        return false;
    };
    const auto handle = [&] {
        ImRect rect;
        bool found = false;
        for (const auto* list : ImGui::GetDrawData()->CmdLists) {
            for (const auto& vertex : list->VtxBuffer) {
                if (vertex.col != handle_color || !track.Contains(vertex.pos)) continue;
                if (!found) rect = ImRect(vertex.pos, vertex.pos);
                else rect.Add(vertex.pos);
                found = true;
            }
        }
        REQUIRE(found);
        return rect;
    };
    const auto old_handle = handle();
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(old_handle.GetCenter().x, old_handle.GetCenter().y);
    publish();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    publish();
    REQUIRE(shows_five());

    cb::CommandInvocation capture_req;
    capture_req.origin = cb::CommandOrigin::mcp;
    capture_req.name = "capture.frame";
    auto capture = session.queue().submit(std::move(capture_req));
    fixture.frames_until([&] { return requested.has_value(); });
    requested.reset();

    struct ScopedNoWait {
        caliper_ui::UiLiveWaitClock clock;
        caliper_ui::UiLiveWaitClock* prev = caliper_ui::UiLiveWaitClock::current();
        ScopedNoWait() {
            clock.on_await = [](auto) { return false; };
            caliper_ui::UiLiveWaitClock::current() = &clock;
        }
        ~ScopedNoWait() { caliper_ui::UiLiveWaitClock::current() = prev; }
    } no_wait;
    // Dear ImGui reserves two pixels and half a grab at each end of the track.
    const float first = track.Min.x + 2 + old_handle.GetWidth() / 2;
    const float last = track.Max.x - 2 - old_handle.GetWidth() / 2;
    const float target = first + (last - first) * 7 / 8;
    io.AddMousePosEvent(target, track.GetCenter().y);
    const auto held = draw();
    const auto* host = fixture.page.stroke_runtime()->ui_panel_host("main");
    REQUIRE(host);
    REQUIRE(host->busy());
    REQUIRE_FALSE(held.published);
    REQUIRE(held.kept_last_good_frame);
    CHECK(handle().GetCenter().x == doctest::Approx(target));
    CHECK(shows_five());
    CHECK(session.frame_snapshot()->page->states.at("value") == 5);
    CHECK(held.input_changed);
    CHECK(fixture.page.changed_ui_inputs() == std::vector<std::string>{"main"});
    fixture.app.capture_drawn(true, fixture.page.changed_ui_inputs());
    fixture.app.capture_ready(1, 1, {0, 0, 0, 255});
    const auto reply = fixture.answer(capture);
    REQUIRE_MESSAGE(reply.ok, reply.error.message);
    CHECK(cb::command_result_value(reply).at("unsettled") == nlohmann::json::array({"main"}));
}
