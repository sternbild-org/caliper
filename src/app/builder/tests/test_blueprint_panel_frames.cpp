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

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>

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
