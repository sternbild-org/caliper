// Unread tabs refer to the data that each window last displayed.
#include "app/alive/alive_host.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/instrument_actions.h"
#include "app/builder/save_prompt.h"
#include "app/pages/workspace_tabs.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/session/page_tab.h"
#include "core/session/session.h"
#include "runtime/catalog_providers/live_catalog.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "support/builder/page_session.h"

#include <caliper/live.h>
#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_instrument;
using blueprint_test::write_live_panel;

TEST_CASE("tab row: a dot marks the data that the app window did not show") {
    namespace fs = std::filesystem;
    const fs::path ws = blueprint_test::fresh_dir("tab-dot-arrival");
    write_live_panel(ws, "loss");
    write_instrument(ws, "meter", "Meter");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& app = fixture.app;
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((fs::path(app.workspace()) / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("board");
    prompt.instruments.mark_tabs(app, true, {});
    fixture.finish_jobs();

    caliper_alive::AliveHostFrameInput in;
    in.workspace_dir = app.workspace();
    in.tabs = {{"board", (ws / "instruments/board/board.blueprint.toml").string()},
               {"meter", (ws / "instruments/meter/meter.blueprint.toml").string()}};
    in.attached = in.producer_alive = true;
    in.live_session = "run";
    // One frame of the app: the providers copied `updates` arrivals of the source of the board, and the window draws them.
    bool page_drawn = true;
    const auto frame = [&](std::uint64_t updates) {
        in.live_views = {{"loss", updates, static_cast<std::int64_t>(updates)}};
        caliper_alive::alive_host().sync(in);
        prompt.instruments.mark_tabs(app, page_drawn, {});
        app.session()->publish_frame();
        caliper_alive::alive_host().show(in);
        ui.frame([&] { fixture.page.draw(app, "headless", nullptr, false, &prompt); });
    };
    // The width of a tab has the room of its marks. ImGui measures a name in one draw and lays it out in the next.
    const auto width = [&](std::uint64_t updates) {
        for (int i = 0; i < 3; ++i) frame(updates);
        float rect[4] = {};
        REQUIRE(fixture.page.item_rect("tab:board", rect));
        return rect[2];
    };
    // Whether the list for each window of the person says that the board has newer data.
    const auto unread = [&] {
        const auto& tabs = prompt.instruments.tabs.list();
        return std::find_if(tabs.begin(), tabs.end(), [](const auto& tab) { return tab.id == "board"; })->unread;
    };
    const float plain = width(1);
    CHECK(width(2) == plain);   // the board is open

    // The last data arrives, and the person leaves the tab in the next frame.
    frame(3);
    fixture.open("meter");
    CHECK(width(3) == plain);
    CHECK_FALSE(unread());
    CHECK(width(4) > plain);   // data that the window did not draw
    CHECK(unread());

    // The dot goes when the window shows the board, and only later data brings it back. Home shows no instrument.
    fixture.open("board");
    CHECK(width(4) == plain);
    CHECK_FALSE(unread());
    page_drawn = false;
    frame(5);
    CHECK(unread());
    page_drawn = true;
    frame(5);
    CHECK_FALSE(unread());

    // A new run counts from the start.
    fixture.open("meter");
    frame(6);
    CHECK(unread());
    in.live_session = "run-2";
    frame(1);
    CHECK_FALSE(unread());
    frame(2);
    CHECK(unread());
    caliper_alive::alive_host().reset();
}

TEST_CASE("tab row: the marks in an answer to a browser page belong to the data that it holds") {
    namespace fs = std::filesystem;
    const fs::path ws = blueprint_test::fresh_dir("tab-dot-answer");
    write_live_panel(ws, "loss");
    write_instrument(ws, "meter", "Meter");
    PageSession fixture(ws);
    auto& app = fixture.app;
    auto& session = *app.session();
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((fs::path(app.workspace()) / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("board");
    prompt.instruments.mark_tabs(app, true, {});
    fixture.finish_jobs();
    const auto live = std::make_shared<LiveCatalog>();
    REQUIRE(session.data_sources().set(caliper_builder::CatalogKind::live, live));

    caliper_alive::AliveHostFrameInput in;
    in.workspace_dir = app.workspace();
    in.tabs = {{"board", (ws / "instruments/board/board.blueprint.toml").string()},
               {"meter", (ws / "instruments/meter/meter.blueprint.toml").string()}};
    in.attached = in.producer_alive = true;
    in.live_session = "run";
    // The poll of a frame claims the data. The providers copy it later in the frame, and the marks follow the copies.
    const auto poll = [&](std::uint64_t updates) {
        in.live_views = {{"loss", updates, static_cast<std::int64_t>(4 * updates)}};
    };
    const auto rest_of_frame = [&] {
        const auto& view = in.live_views.front();
        const float value = static_cast<float>(view.step);
        LiveCatalog::ViewFrame data;
        data.name = view.name;
        data.kind = CALIPER_LIVE_KIND_HEATMAP;
        data.updates = view.updates;
        data.has_payload = true;
        data.dtype = caliper_builder::DType::f32;
        data.shape = {1};
        data.data = reinterpret_cast<const std::uint8_t*>(&value);
        data.payload_bytes = sizeof value;
        data.step = view.step;
        live->apply(true, "run", {data});
        caliper_alive::alive_host().sync(in);
        prompt.instruments.mark_tabs(app, true, {});
        session.publish_frame();
        caliper_alive::alive_host().show(in);
    };
    struct Answer {
        std::int64_t step;
        bool unread;
        bool operator==(const Answer& o) const { return step == o.step && unread == o.unread; }
    };
    const auto answer = [&] {
        caliper_builder::CommandInvocation request;
        request.name = "page.snapshot";
        request.args = {{"instrument", "board"}, {"window", "w"}};
        request.origin = caliper_builder::CommandOrigin::ui;
        request.client = request.connection = "browser";
        const auto result = session.invoke(std::move(request));
        REQUIRE_MESSAGE(result.ok, result.error.message);
        const auto page = nlohmann::json::parse(caliper_builder::command_result_value(result).dump());
        return Answer{page.at("frame").at("panels").at(0).at("slots").at(0).at("snapshot_step").get<std::int64_t>(),
                      page.at("tabs").at(0).value("unread", false)};
    };
    poll(1);
    rest_of_frame();
    CHECK(answer() == Answer{4, false});
    fixture.open("meter");   // a browser window keeps the board
    rest_of_frame();

    poll(2);
    CHECK(answer() == Answer{4, false});   // the request comes between the poll and the copies
    rest_of_frame();
    CHECK(answer() == Answer{8, true});
    caliper_alive::alive_host().reset();
}
