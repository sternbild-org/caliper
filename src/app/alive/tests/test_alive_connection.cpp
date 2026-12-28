// The host tracks the connection across launch, attachment and loss of the producer.

#include "app/alive/alive_host.h"
#include "app/alive/connection_pill.h"
#include "app/alive/load_log.h"
#include "app/alive/tab_activity.h"
#include "compute/live/live_source.h"
#include "core/platform/device_query.h"
#include "core/session/program_host.h"
#include "runtime/blueprint_runtime/view_header_format.h"
#include "runtime/live/live_net_source.h"
#include "support/alive/host_frame.h"
#include "support/alive/log_files.h"
#include "support/alive/time_units.h"
#include <caliper/services/device_v1.h>

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <string>
#include <system_error>

using namespace caliper_alive;
using namespace alive_test;
using NetAttachment = caliper_live::NetSource::AttachmentState;

TEST_CASE("AliveHost: launch lifecycle, reconnect endpoint, tab marks, and reset") {
    AliveHost& host = alive_host();
    host.reset();

    const fs::path tmp = fresh_test_dir("alive_host_wiring");
    const fs::path bp_a = tmp / "tab_a.blueprint.toml";
    const fs::path bp_b = tmp / "tab_b.blueprint.toml";
    {
        std::ofstream f(bp_a);
        f << "caliper_blueprint = 4\n"
             "[instrument]\n"
             "title = \"Tab A\"\n"
             "[[source]]\n"
             "id = \"loss\"\n"
             "catalog = \"live:loss\"\n"
             "history = 64\n"
             "[[panel]]\n"
             "id = \"loss_panel\"\n"
             "primitive = \"series\"\n"
             "bind = { y = \"loss\" }\n";
    }
    {
        std::ofstream f(bp_b);
        f << "caliper_blueprint = 4\n"
             "[instrument]\n"
             "title = \"Tab B\"\n"
             "[[source]]\n"
             "id = \"probe\"\n"
             "catalog = \"live:probe.logits\"\n"
             "history = 64\n"
             "[[panel]]\n"
             "id = \"probe_panel\"\n"
             "primitive = \"series\"\n"
             "bind = { y = \"probe\" }\n";
    }

    caliper_host::DeviceInfo mac_dev;
    mac_dev.kind = CALIPER_DEV_METAL;
    mac_dev.name = "Apple M4 Max";

    // 1. Launch starting: status bar must show starting, connection pill must not say offline.
    AliveHostFrameInput in;
    in.steady_now_ns = 10 * kNsPerSec;
    in.wall_now_ns = 1'765'000'000LL * kNsPerSec;
    in.renderer_name = "metal";
    in.device = &mac_dev;
    in.managed_run_id = "run-1";
    in.app_launch_owns_managed_run = true;
    in.managed_run_state = "starting";
    in.live_url = "ws://127.0.0.1:43210/v3/stream?token=secret_token_value_123456";
    in.attached = true;
    in.live_pending = true;
    in.producer_alive = false;
    in.tabs = {{"tab_a", bp_a.string()}, {"tab_b", bp_b.string()}};
    {
        caliper_builder::ProgramStatus p1;
        p1.id = "p1";
        p1.state = "compiled";
        caliper_builder::ProgramStatus p2;
        p2.id = "p2";
        p2.state = "waiting";
        in.program_statuses = {p1, p2};
    }
    turn(host, in);

    CHECK(host.heartbeat().run_state == "starting");
    CHECK(host.heartbeat().summary_text.find("idle") == std::string::npos);
    CHECK(host.connection().state == ConnectionRouteState::starting);
    CHECK(host.connection().text == "Mac \xC2\xB7 Metal \xC2\xB7 starting");
    CHECK(host.launch_log().should_show_content_bar());
    CHECK(host.launch_log().stage(LaunchStageKey::gpu_programs).detail == "1 / 2");

    // 2. First step arrives: launch content bar leaves immediately; a tab counts new data + #351 loss.
    in.steady_now_ns = 13 * kNsPerSec;
    in.wall_now_ns += 3 * kNsPerSec;
    in.app_launch_owns_managed_run = false;
    in.managed_run_state = "running";
    in.live_pending = false;
    in.producer_alive = true;
    in.live_run_state = "running";
    in.attached_managed_run_id = "run-1";
    in.live_step = 0;
    turn(host, in);
    CHECK_FALSE(host.launch_log().first_step_arrived());
    in.live_step = 1;
    in.live_views = {
        ObservedLiveView{"loss", 1, 1, 0, std::nullopt},
        ObservedLiveView{"probe.logits", 1, 1, 0, std::nullopt},
    };
    turn(host, in);

    CHECK(host.launch_log().first_step_arrived());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
    CHECK(host.heartbeat().run_state == "running");
    CHECK(host.connection().state == ConnectionRouteState::local);
    CHECK(host.connection().text == "Mac \xC2\xB7 Metal \xC2\xB7 local");
    CHECK(host_tab_activity("tab_b").data_version == 0);

    // Advance the source of the tab and report a #351 drop.
    in.steady_now_ns = 14 * kNsPerSec;
    in.wall_now_ns += 1 * kNsPerSec;
    in.live_step = 4;
    in.live_views = {
        ObservedLiveView{"loss", 4, 4, 0, std::nullopt},
        ObservedLiveView{"probe.logits", 2, 4, 2, caliper_live::SnapshotLoss{1u, 99u}},
    };
    turn(host, in);

    const TabActivity activity = host_tab_activity("tab_b");
    CHECK(activity.data_version > 0);
    CHECK(activity.loss.find("2 snapshots lost") != std::string::npos);
    CHECK(activity.loss.find("step ") == std::string::npos);
    CHECK(activity.loss.find("99") == std::string::npos);

    // Run Again after mnist-1 finished ignores the step and the end state of the dead stream of mnist-1.
    in.steady_now_ns = 15 * kNsPerSec;
    in.wall_now_ns += 1 * kNsPerSec;
    in.attached = true;
    in.producer_alive = false;
    in.live_step = 4;
    in.live_run_state = "finished";
    in.managed_run_id = "mnist-1";
    in.managed_run_state = "finished";
    turn(host, in);
    CHECK(host.heartbeat().run_state == "finished");
    CHECK(host.heartbeat().step == 4);

    // Frame N: the first frame after the press names mnist-2. Its launch.tsv does not exist yet, and the
    // stream of mnist-1 is still attached.
    const fs::path mnist2_launch_tsv = tmp / "mnist2_launch.tsv";
    in.steady_now_ns = 16 * kNsPerSec;
    in.wall_now_ns += 1 * kNsPerSec;
    in.managed_run_id = "mnist-2";
    in.app_launch_owns_managed_run = true;
    in.managed_run_state = "starting";
    in.load_log_path = mnist2_launch_tsv.string();
    turn(host, in);
    const std::int64_t rerun_launch_start_ns = host.launch_log().launch_start_ns();
    CHECK(host.launch_log().has_launch());
    CHECK_FALSE(host.launch_log().first_step_arrived());
    CHECK(host.launch_log().should_show_content_bar());
    CHECK(host.heartbeat().run_state == "starting");
    CHECK(host.connection().state == ConnectionRouteState::starting);
    CHECK(host.connection().text == "Mac \xC2\xB7 Metal \xC2\xB7 starting");

    // Frame N+1: the rows of launch.tsv enter the active launch log without a reset.
    write_bytes(mnist2_launch_tsv, "launch.python\tready\t17500000000\t17800000000\t-1\t100\t1\n");
    in.steady_now_ns = 18 * kNsPerSec;
    in.wall_now_ns += 1 * kNsPerSec;
    turn(host, in);
    CHECK(host.launch_log().has_launch());
    CHECK_FALSE(host.launch_log().first_step_arrived());
    CHECK(host.launch_log().should_show_content_bar());
    CHECK(host.launch_log().launch_start_ns() == rerun_launch_start_ns);
    CHECK(host.launch_log().stage(LaunchStageKey::python).state == LaunchStageState::done);
    CHECK(host.heartbeat().run_state == "starting");
    CHECK(host.connection().state == ConnectionRouteState::starting);
    CHECK(host.connection().text == "Mac \xC2\xB7 Metal \xC2\xB7 starting");

    // Frame N+2: mnist-2 remains starting while the old dead mnist-1 stream is still
    // attached; stale step/finished state from mnist-1 must not flip the pill back to ended.
    in.steady_now_ns = 19 * kNsPerSec;
    in.wall_now_ns += 1 * kNsPerSec;
    turn(host, in);
    CHECK(host.launch_log().has_launch());
    CHECK_FALSE(host.launch_log().first_step_arrived());
    CHECK(host.launch_log().should_show_content_bar());
    CHECK(host.heartbeat().run_state == "starting");
    CHECK(host.connection().state == ConnectionRouteState::starting);
    CHECK(host.connection().text == "Mac \xC2\xB7 Metal \xC2\xB7 starting");

    // 3. Unmanaged remote streams (SSH loopback tunnel and direct host) clear stale local
    // launch records, omit local viewer hardware without renaming the label, put host:port
    // in the reconnect tooltip without token, and clear prior-disconnect view stamps on reconnect.
    auto check_remote_pill_clean = [](const ConnectionPillModel& pill) {
        CHECK(pill.device_short.empty());
        CHECK(pill.backend_short.empty());
        for (const std::string* field : {&pill.text, &pill.tooltip}) {
            CHECK(field->find("Mac") == std::string::npos);
            CHECK(field->find("Metal") == std::string::npos);
            CHECK(field->find("Host") == std::string::npos);
            CHECK(field->find("CPU") == std::string::npos);
            CHECK(field->find("Remote") == std::string::npos);
            CHECK(field->find("Stream") == std::string::npos);
            CHECK(field->find("token") == std::string::npos);
        }
    };

    const fs::path stale_launch_tsv = tmp / "stale_local_launch.tsv";
    write_bytes(stale_launch_tsv, "launch.python\tready\t10000000000\t10150000000\t-1\t100\t1\n");

    REQUIRE(host.launch_log().has_launch());
    AliveHostFrameInput ssh_remote;
    ssh_remote.steady_now_ns = 20 * kNsPerSec;
    ssh_remote.wall_now_ns = in.wall_now_ns + 1 * kNsPerSec;
    ssh_remote.renderer_name = "metal";
    ssh_remote.device = &mac_dev;
    ssh_remote.load_log_path = stale_launch_tsv.string();
    ssh_remote.live_url = "ws://127.0.0.1:8765/v3/stream?token=secret1";
    ssh_remote.live_session = "ssh-remote-sess-1";
    ssh_remote.attached = true;
    ssh_remote.net_attachment = NetAttachment::pending;
    ssh_remote.producer_alive = false;
    ssh_remote.program_statuses = in.program_statuses;
    turn(host, ssh_remote);

    CHECK_FALSE(host.launch_log().has_launch());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
    CHECK(host.heartbeat().run_state == "starting");
    CHECK(host.connection().state == ConnectionRouteState::starting);
    CHECK(host.connection().text == "starting");
    CHECK(host.connection().tooltip == "starting remote stream");
    check_remote_pill_clean(host.connection());

    ssh_remote.steady_now_ns = 21 * kNsPerSec;
    ssh_remote.wall_now_ns += 1 * kNsPerSec;
    ssh_remote.net_attachment = NetAttachment::attached;
    ssh_remote.producer_alive = true;
    ssh_remote.live_run_state = "running";
    ssh_remote.live_step = 5;
    ssh_remote.live_views = {ObservedLiveView{"loss", 5, 5, 0, std::nullopt}};
    turn(host, ssh_remote);

    CHECK_FALSE(host.launch_log().has_launch());
    CHECK(host.heartbeat().run_state == "running");
    CHECK(host.connection().state == ConnectionRouteState::live);
    CHECK(host.connection().text == "live");
    CHECK(host.connection().tooltip == "remote live stream");
    check_remote_pill_clean(host.connection());

    AliveHostFrameInput remote;
    remote.steady_now_ns = 22 * kNsPerSec;
    remote.wall_now_ns = ssh_remote.wall_now_ns + 4 * kNsPerSec;
    remote.renderer_name = "metal";
    remote.device = &mac_dev;
    remote.load_log_path = stale_launch_tsv.string();
    remote.live_url = "ws://gb10-spark:8765/v3/stream?token=super_secret_token_999999";
    remote.live_session = "remote-sess-1";
    remote.attached = true;
    remote.producer_alive = true;
    remote.live_run_state = "running";
    remote.live_step = 20;
    remote.live_views = {ObservedLiveView{"loss", 10, 20, 0, std::nullopt}};
    remote.program_statuses = in.program_statuses;
    turn(host, remote);

    CHECK_FALSE(host.launch_log().has_launch());
    CHECK(host.connection().state == ConnectionRouteState::live);
    CHECK(host.connection().text == "live");
    CHECK(host.connection().tooltip == "remote live stream");
    check_remote_pill_clean(host.connection());
    CHECK(host.freshness().evaluate("live:loss", remote.wall_now_ns).has_data);

    remote.steady_now_ns = 23 * kNsPerSec;
    remote.wall_now_ns += 1 * kNsPerSec;
    remote.producer_alive = false;
    remote.net_attachment = NetAttachment::reconnecting;
    remote.net_problem = "reconnecting to server";
    turn(host, remote);

    CHECK_FALSE(host.launch_log().has_launch());
    CHECK(host.connection().state == ConnectionRouteState::reconnecting);
    CHECK(host.connection().text == "reconnecting\xE2\x80\xA6");
    CHECK(host.connection().tooltip == "Reconnecting to gb10-spark:8765");
    check_remote_pill_clean(host.connection());

    remote.steady_now_ns = 24 * kNsPerSec;
    remote.wall_now_ns += 1 * kNsPerSec;
    remote.producer_alive = true;
    remote.net_attachment = NetAttachment::attached;
    remote.net_problem.clear();
    remote.live_step = std::nullopt;
    remote.live_views.clear();
    turn(host, remote);

    CHECK_FALSE(host.launch_log().has_launch());
    CHECK(host.connection().state == ConnectionRouteState::live);
    CHECK(host.connection().text == "live");
    CHECK(host.connection().tooltip == "remote live stream");
    check_remote_pill_clean(host.connection());
    CHECK_FALSE(host.freshness().evaluate("live:loss", remote.wall_now_ns).has_data);

    // Loopback host-boundary and direct-caller isolation: hosts starting with "localhost" or
    // "127.0.0.1" (such as localhost.example.com or 127.0.0.10) are remote streams even when a
    // direct caller still passes a stale managed_run_id and managed_run_state.
    AliveHostFrameInput lookalike_remote;
    lookalike_remote.steady_now_ns = 25 * kNsPerSec;
    lookalike_remote.wall_now_ns = remote.wall_now_ns + 1 * kNsPerSec;
    lookalike_remote.renderer_name = "metal";
    lookalike_remote.device = &mac_dev;
    lookalike_remote.live_url = "ws://localhost.example.com:8765/v3/stream";
    lookalike_remote.live_session = "lookalike-remote-sess-1";
    lookalike_remote.attached = true;
    lookalike_remote.producer_alive = true;
    lookalike_remote.managed_run_id = "stale-local";
    lookalike_remote.managed_run_state = "finished";
    lookalike_remote.load_log_path = stale_launch_tsv.string();
    turn(host, lookalike_remote);

    CHECK_FALSE(host.launch_log().has_launch());
    CHECK(host.heartbeat().run_state == "idle");
    CHECK(host.connection().state == ConnectionRouteState::live);
    CHECK(host.connection().text == "live");
    CHECK(host.connection().tooltip == "remote live stream");
    check_remote_pill_clean(host.connection());

    AliveHostFrameInput lookalike_ip_ended;
    lookalike_ip_ended.steady_now_ns = 26 * kNsPerSec;
    lookalike_ip_ended.wall_now_ns = lookalike_remote.wall_now_ns + 1 * kNsPerSec;
    lookalike_ip_ended.renderer_name = "metal";
    lookalike_ip_ended.device = &mac_dev;
    lookalike_ip_ended.live_url = "ws://127.0.0.10:8765/v3/stream";
    lookalike_ip_ended.live_session = "lookalike-ip-sess-1";
    lookalike_ip_ended.attached = true;
    lookalike_ip_ended.producer_alive = false;
    lookalike_ip_ended.managed_run_id = "stale-local";
    lookalike_ip_ended.managed_run_state = "starting";
    turn(host, lookalike_ip_ended);

    CHECK_FALSE(host.launch_log().has_launch());
    CHECK(host.heartbeat().run_state == "disconnected");
    CHECK(host.connection().state == ConnectionRouteState::ended);
    CHECK(host.connection().text == "ended");
    check_remote_pill_clean(host.connection());

    // 4. Static non-run workspace open never enters phantom starting state.
    host.reset();
    AliveHostFrameInput static_open;
    static_open.steady_now_ns = 30 * kNsPerSec;
    static_open.wall_now_ns = lookalike_ip_ended.wall_now_ns + 8 * kNsPerSec;
    static_open.renderer_name = "metal";
    static_open.device = &mac_dev;
    turn(host, static_open);
    CHECK_FALSE(host.launch_log().has_launch());
    CHECK(host.heartbeat().run_state == "idle");
    CHECK(host.connection().state == ConnectionRouteState::disconnected);

    // 4. Reset detaches panel freshness hook cleanly.
    host.reset();
    CHECK_FALSE(query_panel_header_freshness("loss_panel").has_value());
    CHECK_FALSE(host.has_synced());

    std::error_code ec;
    fs::remove_all(tmp, ec);
}

TEST_CASE("AliveHost: external local attachment leaves the next managed launch independent") {
    AliveHost host;
    AliveHostFrameInput in;
    in.attached = true;
    in.live_pending = true;
    in.live_session = "local-script";
    turn(host, in);
    CHECK(host.heartbeat().run_state == "starting");
    CHECK(host.connection().state == ConnectionRouteState::starting);
    CHECK_FALSE(host.launch_log().has_launch());

    in.live_pending = false;
    in.producer_alive = true;
    in.live_views = {ObservedLiveView{"loss", 1, 9, 0, std::nullopt}};
    in.live_step = 9;
    turn(host, in);
    CHECK(host.connection().state == ConnectionRouteState::local);
    CHECK(host.heartbeat().step == 9);
    CHECK_FALSE(host.launch_log().should_show_content_bar());

    in.attached = false;
    in.producer_alive = false;
    in.live_session.clear();
    in.live_views.clear();
    in.live_step.reset();
    turn(host, in);
    CHECK(host.connection().state == ConnectionRouteState::disconnected);
    CHECK_FALSE(host.launch_log().has_launch());

    in.app_launch_owns_managed_run = true;
    in.managed_run_id = "managed-child";
    in.managed_run_state = "starting";
    turn(host, in);
    REQUIRE(host.launch_log().should_show_content_bar());
    in.managed_run_state = "running";
    in.attached_managed_run_id = in.managed_run_id;
    in.attached = true;
    in.producer_alive = true;
    in.live_session = "managed-session";
    in.live_step = 9;
    turn(host, in);
    CHECK_FALSE(host.launch_log().first_step_arrived());
    CHECK(host.launch_log().should_show_content_bar());

    in.live_step = 10;
    turn(host, in);
    CHECK(host.launch_log().first_step_arrived());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
}

TEST_CASE("AliveHost: network pending and retry follow the producer attachment") {
    AliveHost host;
    AliveHostFrameInput in;
    in.live_url = "ws://example.test:8765/v3/stream?token=private";
    in.attached = true;
    in.producer_alive = true;
    in.live_pending = true;
    in.net_attachment = NetAttachment::pending;
    in.live_session = "external";
    in.net_problem = "the server holds no live session yet";
    turn(host, in);
    CHECK(host.heartbeat().run_state == "starting");
    CHECK(host.connection().state == ConnectionRouteState::starting);
    CHECK_FALSE(host.launch_log().has_launch());

    SUBCASE("A terminal failure ends the initial wait") {
        in.producer_alive = false;
        in.live_pending = false;
        in.net_attachment = NetAttachment::ended;
        in.net_problem = "the stream connection failed";
        turn(host, in);
        CHECK(host.heartbeat().run_state == "finished");
        CHECK(host.connection().state == ConnectionRouteState::ended);
        CHECK_FALSE(host.launch_log().has_launch());
    }
    SUBCASE("The first view attaches and a lost connection can retry") {
        in.live_pending = false;
        in.net_attachment = NetAttachment::attached;
        in.net_problem.clear();
        in.live_views = {ObservedLiveView{"loss", 7, 9, 0, std::nullopt}};
        turn(host, in);
        CHECK(host.heartbeat().run_state == "running");
        CHECK(host.connection().state == ConnectionRouteState::live);
        CHECK(host.freshness().evaluate("live:loss", host.wall_now_ns()).has_data);

        in.producer_alive = false;
        in.net_attachment = NetAttachment::reconnecting;
        in.net_problem = "disconnected; reconnecting";
        in.live_views.clear();
        turn(host, in);
        CHECK(host.heartbeat().run_state == "disconnected");
        CHECK(host.connection().state == ConnectionRouteState::reconnecting);
        CHECK(host.connection().tooltip == "Reconnecting to example.test:8765");

        // The new hub can answer with no sessions before admitting another producer.
        in.net_problem = "the server holds no live session yet";
        turn(host, in);
        CHECK(host.heartbeat().run_state == "disconnected");
        CHECK(host.connection().state == ConnectionRouteState::reconnecting);
        CHECK(host.connection().tooltip == "Reconnecting to example.test:8765");

        in.producer_alive = true;
        in.net_attachment = NetAttachment::attached;
        in.live_session = "replacement";
        in.net_problem.clear();
        turn(host, in);
        CHECK(host.heartbeat().run_state == "idle");
        CHECK(host.connection().state == ConnectionRouteState::live);
        CHECK_FALSE(host.freshness().evaluate("live:loss", host.wall_now_ns()).has_data);

        in.live_views = {ObservedLiveView{"loss", 1, 10, 0, std::nullopt}};
        in.live_step = 10;
        turn(host, in);
        CHECK(host.heartbeat().run_state == "running");
        CHECK(host.heartbeat().step == 10);
        CHECK(host.freshness().evaluate("live:loss", host.wall_now_ns()).has_data);

        in.producer_alive = false;
        in.net_attachment = NetAttachment::ended;
        in.live_views.clear();
        SUBCASE("The source closes without a retry") {
            in.net_problem = "the server closed the connection";
        }
        SUBCASE("An explicit terminal takes priority over retry") {
            in.net_problem = "disconnected; reconnecting";
            in.live_run_state = "finished";
        }
        turn(host, in);
        CHECK(host.heartbeat().run_state == "finished");
        CHECK(host.connection().state == ConnectionRouteState::ended);
        CHECK_FALSE(host.launch_log().has_launch());
    }
    SUBCASE("A finished managed model keeps its live connection until exit") {
        caliper_host::DeviceInfo device;
        device.kind = CALIPER_DEV_METAL;
        device.name = "Apple M4 Max";
        in.device = &device;
        in.live_url = "ws://127.0.0.1:8765/v3/stream";
        in.live_session = "managed-session";
        in.managed_run_id = in.attached_managed_run_id = "child";
        in.managed_run_state = in.live_run_state = "running";
        in.live_pending = false;
        in.net_attachment = NetAttachment::attached;
        in.net_problem.clear();
        in.live_step = 9;
        turn(host, in);
        CHECK(host.heartbeat().run_state == "running");
        CHECK(host.connection().state == ConnectionRouteState::local);

        in.live_step = 10;
        turn(host, in);
        REQUIRE(host.launch_log().first_step_arrived());
        in.managed_run_state = in.live_run_state = "finished";
        turn(host, in);
        CHECK(host.heartbeat().run_state == "finished");
        CHECK(host.heartbeat().step == 10);
        CHECK(host.connection().state == ConnectionRouteState::local);

        in.producer_alive = false;
        in.net_attachment = NetAttachment::ended;
        turn(host, in);
        CHECK(host.heartbeat().run_state == "finished");
        CHECK(host.heartbeat().step == 10);
        CHECK(host.connection().state == ConnectionRouteState::ended);
    }
}
