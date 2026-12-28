// The host reports the run step and the arrival of data in a published frame.

#include "app/alive/alive_host.h"
#include "core/commands/command.h"
#include "core/session/history.h"
#include "core/session/late_panel.h"
#include "core/session/session.h"
#include "runtime/interface_engine/luau_checks.h"
#include "support/alive/evaluation_packet.h"
#include "support/alive/host_frame.h"
#include "support/alive/log_files.h"
#include "support/alive/time_units.h"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

using namespace caliper_alive;
using namespace alive_test;

namespace {

// An instrument with one plot of the live series `id`.
void write_live_plot(const fs::path& workspace, const std::string& id) {
    write_bytes(workspace / "instruments" / id / (id + ".caliper.toml"),
                "[instrument]\nid = \"ai.caliperapp." + id + "\"\nname = \"" + id +
                    "\"\nversion = \"0.1.0\"\nsummary = \"A plot.\"\nkind = \"blueprint\"\nblueprint = \"" + id +
                    ".blueprint.toml\"\n");
    write_bytes(workspace / "instruments" / id / (id + ".blueprint.toml"),
                "caliper_blueprint = 4\n[instrument]\ntitle = \"" + id + "\"\n[[source]]\nid = \"values\"\ncatalog = \"live:" +
                    id + "\"\nhistory = 64\n[[panel]]\nid = \"chart\"\nprimitive = \"series\"\nbind = { y = \"values\" }\n");
}

}  // namespace

TEST_CASE("AliveHost: the status bar shows the step of the run and not the newest kept step") {
    // Digit Occlusion keeps steps 0 to 399 of a run that ends at step 400 (#421). A kept step can also be newer than
    // the step of the run bar in the same frame (#445).
    const fs::path tmp = fresh_test_dir("alive_final_step");
    write_bytes(tmp / "caliper.toml", "[workspace]\ntitle = \"Final Step\"\n");
    write_live_plot(tmp, "loss");
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), tmp.string(), {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    caliper_builder::CommandInvocation open;
    open.name = "instrument.open";
    open.args = {{"id", "loss"}};
    open.origin = caliper_builder::CommandOrigin::ui;
    const auto shown = opened.session->invoke(std::move(open));
    REQUIRE_MESSAGE(shown.ok, shown.error.message);
    opened.session->history().select_run("child");

    AliveHost host;
    AliveHostFrameInput in;
    in.session = opened.session.get();
    in.workspace_dir = tmp.string();
    in.attached = in.producer_alive = true;
    in.live_session = in.managed_run_id = in.attached_managed_run_id = "child";
    in.managed_run_state = in.live_run_state = "running";
    in.live_step = 398;
    turn(host, in);
    opened.session->history().append_view("live:loss", 399, evaluation_packet('a', 399, false, {"reply"}));
    turn(host, in);
    CHECK(host.heartbeat().step == 398);

    // The report of a step can come before its data.
    in.live_step = 400;
    turn(host, in);
    CHECK(host.heartbeat().step == 400);
    in.live_run_state = "paused";
    turn(host, in);
    CHECK(host.heartbeat().step == 400);

    SUBCASE("The script reports the end and stays connected") { in.live_run_state = "finished"; }
    SUBCASE("The runner reports the end first") { in.managed_run_state = "stopped"; }
    turn(host, in);
    CHECK(host.heartbeat().step == 400);

    opened.session.reset();
    fs::remove_all(tmp);
}

TEST_CASE("AliveHost: the late panels of a browser page have the time of their data") {
    const fs::path tmp = fresh_test_dir("alive_late_pages");
    write_bytes(tmp / "caliper.toml", "[workspace]\ntitle = \"Late Pages\"\n");
    for (const char* id : {"loss", "accuracy"}) write_live_plot(tmp, id);
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), tmp.string(), {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    auto& session = *opened.session;
    caliper_builder::CommandInvocation open;
    open.name = "instrument.open";
    open.args = {{"id", "loss"}};
    open.origin = caliper_builder::CommandOrigin::ui;
    REQUIRE(session.invoke(open).ok);
    session.history().select_run("child");

    AliveHost host;
    AliveHostFrameInput in;
    in.session = &session;
    in.workspace_dir = tmp.string();
    in.steady_now_ns = 50 * kNsPerSec;
    in.wall_now_ns = 1'765'500'000LL * kNsPerSec;
    in.attached = in.producer_alive = true;
    in.live_session = in.managed_run_id = in.attached_managed_run_id = "child";
    in.managed_run_state = in.live_run_state = "running";
    in.live_step = 10;
    in.live_views = {ObservedLiveView{"loss", 1, 10, 0, std::nullopt}, ObservedLiveView{"accuracy", 1, 10, 0, std::nullopt}};
    turn(host, in);
    in.live_step = 20;   // the data of both stays behind
    in.wall_now_ns += 5 * kNsPerSec;
    turn(host, in);
    CHECK(host.panel_header_freshness("chart")->is_behind);
    // The thread that receives the stream keeps step 16 before the app copies its view. The panel still shows step 10.
    session.history().append_view("live:loss", 16, evaluation_packet('a', 16, false, {"reply"}));
    session.publish_frame();
    turn(host, in);
    CHECK(host.panel_header_freshness("chart")->is_behind);
    CHECK(host.panel_header_freshness("chart")->step_text == "step 10");
    CHECK(host.late_panels().empty());   // no browser page

    in.browser_page = true;
    const auto before = std::chrono::steady_clock::now();
    turn(host, in);
    REQUIRE(host.late_panels().count("loss") == 1);
    const auto late = host.late_panels().at("loss").at("chart");
    CHECK(late.step == 10);
    CHECK(late.arrived >= before - std::chrono::seconds(5));
    CHECK(late.arrived <= std::chrono::steady_clock::now() - std::chrono::seconds(5));
    // The time of one arrival stays, thus the page gets no new frame while the data gets older.
    in.wall_now_ns += kNsPerSec;
    turn(host, in);
    CHECK(host.late_panels().at("loss").at("chart").arrived == late.arrived);

    // The page shows the instrument that the app window opens next.
    open.args = {{"id", "accuracy"}};
    REQUIRE(session.invoke(open).ok);
    session.publish_frame();
    turn(host, in);   // The host knows the panels of a page after its first publication.
    turn(host, in);
    CHECK(host.late_panels().count("loss") == 0);
    CHECK(host.late_panels().at("accuracy").at("chart").step == 10);
    in.live_views[1] = ObservedLiveView{"accuracy", 2, 20, 0, std::nullopt};
    turn(host, in);
    CHECK(host.late_panels().empty());

    opened.session.reset();
    fs::remove_all(tmp);
}
