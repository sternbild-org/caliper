// Saved tabs retain observations for the correct source and evaluation.

#include "app/alive/alive_host.h"
#include "compute/live/live_source.h"
#include "core/session/evaluation_scope.h"
#include "support/alive/host_frame.h"
#include "support/alive/log_files.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

using namespace caliper_alive;
using namespace alive_test;

TEST_CASE("AliveHost: Detach resets tab observations while Home preserves them") {
    AliveHost host;
    const fs::path tmp = fresh_test_dir("alive_detach_tab");
    const fs::path blueprint = tmp / "loss.blueprint.toml";
    write_bytes(blueprint, R"toml(caliper_blueprint = 4
[instrument]
title = "Loss"
[[source]]
id = "loss"
catalog = "live:loss"
history = 64
[[panel]]
id = "chart"
primitive = "series"
bind = { y = "loss" }
)toml");
    AliveHostFrameInput in;
    in.workspace_dir = tmp.string();
    in.tabs = {{"loss_tab", blueprint.string()}};
    in.attached = in.producer_alive = true;
    in.live_session = "session-a";
    in.live_views = {ObservedLiveView{"loss", 20, 20, 1, caliper_live::SnapshotLoss{1u, 75u}}};
    turn(host, in);
    CHECK(host.tabs().activity("loss_tab").data_version == 0);
    CHECK_FALSE(host.tabs().activity("loss_tab").loss.empty());

    turn(host, in);   // Home keeps the core, thus the host gets the same input there.
    CHECK_FALSE(host.tabs().activity("loss_tab").loss.empty());
    CHECK(host.freshness().evaluate("live:loss", host.wall_now_ns()).has_data);

    in.attached = in.producer_alive = false;
    in.live_session.clear();
    in.live_views.clear();
    turn(host, in);
    CHECK(host.tabs().activity("loss_tab").loss.empty());
    CHECK_FALSE(host.freshness().evaluate("live:loss", host.wall_now_ns()).has_data);

    in.tabs.clear(); // Exercise the preserved binding with no repeat of the tab metadata.
    in.attached = in.producer_alive = true;
    in.live_session = "session-b";
    in.live_views = {ObservedLiveView{"loss", 1, 1, 0, std::nullopt}};
    turn(host, in);
    CHECK(host.tabs().activity("loss_tab").loss.empty());
    CHECK(host.tabs().activity("loss_tab").data_version == 0);

    in.live_views[0].updates = 2;
    in.live_views[0].step = 2;
    turn(host, in);
    CHECK(host.tabs().activity("loss_tab").data_version > 0);
    CHECK(host.tabs().activity("loss_tab").loss.empty());
    fs::remove_all(tmp);
}

TEST_CASE("AliveHost: saved tabs isolate owned evaluation revisions and losses") {
    AliveHost host;
    const fs::path tmp = fresh_test_dir("alive_owned_tabs");
    const fs::path blueprint = tmp / "scan.blueprint.toml";
    write_bytes(blueprint, R"toml(caliper_blueprint = 4
[instrument]
title = "Scan"
[[source]]
id = "scan"
catalog = "live:eval.reply.scan"
history = 64
[[panel]]
id = "scan_panel"
primitive = "series"
bind = { y = "scan" }
)toml");
    AliveHostFrameInput in;
    in.workspace_dir = (tmp / ".").u8string();
    // Share the saved text and mtime to exercise the instrument identity in the cache.
    in.tabs = {{"scan_a", blueprint.string()}, {"scan_b", blueprint.string()}};
    in.attached = in.producer_alive = true;
    in.live_session = "scan-session";
    const auto wire = [&](const std::string& tab) {
        const auto owner = fs::canonical(tmp).u8string() + '\0' + "saved:" + tab;
        return "eval.owned." + caliper_builder::evaluation_lane(owner, "scan", true);
    };
    const std::string a = wire("scan_a"), b = wire("scan_b");
    REQUIRE(a != b);
    in.live_views = {ObservedLiveView{a, 1, 9, 0, std::nullopt},
                     ObservedLiveView{b, 1, 9, 0, std::nullopt}};
    turn(host, in);
    CHECK(host.tabs().activity("scan_a").data_version == 0);
    CHECK(host.tabs().activity("scan_b").data_version == 0);

    SUBCASE("First tab receives a revision and second tab receives the loss") {
        in.live_views = {ObservedLiveView{a, 2, 10, 0, std::nullopt}};
        turn(host, in);
        CHECK(host.tabs().activity("scan_a").data_version > 0);
        CHECK(host.tabs().activity("scan_b").data_version == 0);

        in.live_views = {ObservedLiveView{b, 1, 9, 1, caliper_live::SnapshotLoss{1u, 75u}}};
        turn(host, in);
        CHECK(host.tabs().activity("scan_b").data_version == 0);
        CHECK(host.tabs().activity("scan_a").loss.empty());
        CHECK_FALSE(host.tabs().activity("scan_b").loss.empty());
    }
    SUBCASE("Second tab receives a revision and first tab receives the loss") {
        in.live_views = {ObservedLiveView{b, 2, 10, 0, std::nullopt}};
        turn(host, in);
        CHECK(host.tabs().activity("scan_b").data_version > 0);
        CHECK(host.tabs().activity("scan_a").data_version == 0);

        in.live_views = {ObservedLiveView{a, 1, 9, 1, caliper_live::SnapshotLoss{1u, 75u}}};
        turn(host, in);
        CHECK(host.tabs().activity("scan_a").data_version == 0);
        CHECK(host.tabs().activity("scan_b").loss.empty());
        CHECK_FALSE(host.tabs().activity("scan_a").loss.empty());
    }
    fs::remove_all(tmp);
}
