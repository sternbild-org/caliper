// The host assigns each launch result and log to the run that owns it.

#include "app/alive/alive_host.h"
#include "app/alive/load_log.h"
#include "support/alive/host_frame.h"
#include "support/alive/time_units.h"

#include <doctest/doctest.h>

using namespace caliper_alive;
using namespace alive_test;

TEST_CASE("AliveHost: terminal outcomes belong to the current launch") {
    AliveHost host;
    AliveHostFrameInput in;
    in.steady_now_ns = 10 * kNsPerSec;
    in.app_launch_without_child = "Cannot open the demo workspace.";
    turn(host, in);
    CHECK(host.launch_log().ended());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
    CHECK(host.launch_log().stage(LaunchStageKey::first_step).detail == *in.app_launch_without_child);

    in.app_launch_without_child.reset();
    in.app_launch_owns_managed_run = true;
    in.managed_run_id = "old";
    in.managed_run_state = "starting";
    in.steady_now_ns = 12 * kNsPerSec;
    turn(host, in);
    CHECK_FALSE(host.launch_log().ended());
    CHECK(host.launch_log().should_show_content_bar());

    // The next launch starts no child. Its reason replaces the launch of "old", and a run that another
    // client started does not take it.
    in.app_launch_owns_managed_run = false;
    in.managed_run_id = "unrelated";
    in.managed_run_state = "running";
    in.app_launch_without_child = "No Python interpreter was found.";
    in.steady_now_ns = 13 * kNsPerSec;
    turn(host, in);
    CHECK(host.launch_log().ended());
    CHECK(host.launch_log().stage(LaunchStageKey::first_step).detail == *in.app_launch_without_child);
    CHECK(host.launch_log().launch_start_ns() == 13 * kNsPerSec);

    // This child exits before the app has a frame in which it reports starting.
    in.app_launch_without_child.reset();
    in.app_launch_owns_managed_run = true;
    in.managed_run_id = "new";
    in.managed_run_state = "failed";
    in.managed_run_error = "The script ended with exit code 1.";
    in.attached = true;
    in.producer_alive = true;
    in.attached_managed_run_id = "old";
    in.live_step = 92;
    in.steady_now_ns = 14 * kNsPerSec;
    turn(host, in);
    CHECK(host.launch_log().ended());
    CHECK_FALSE(host.launch_log().first_step_arrived());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
    CHECK(host.launch_log().stage(LaunchStageKey::first_step).detail == in.managed_run_error);
}

TEST_CASE("AliveHost: the launch log belongs to the run that the person started") {
    AliveHost host;
    AliveHostFrameInput in;
    in.workspace_dir = "/workspace/demo";
    in.managed_run_id = "existing";
    in.managed_run_state = "running";
    in.app_launch_without_child = "";
    in.steady_now_ns = 10 * kNsPerSec;
    turn(host, in);
    CHECK_FALSE(host.launch_log().has_launch());
    CHECK_FALSE(host.launch_log().ended());

    in.app_launch_without_child.reset();
    in.steady_now_ns = 11 * kNsPerSec;
    turn(host, in);
    CHECK(host.launch_log().launch_start_ns() == 11 * kNsPerSec);

    in.workspace_dir = "/workspace/other";
    in.managed_run_id.clear();
    in.managed_run_state.clear();
    in.steady_now_ns = 12 * kNsPerSec;
    turn(host, in);
    CHECK_FALSE(host.launch_log().has_launch());
    CHECK_FALSE(host.launch_log().ended());

    in.app_launch_owns_managed_run = true;
    in.managed_run_id = "created";
    in.managed_run_state = "starting";
    in.steady_now_ns = 13 * kNsPerSec;
    turn(host, in);
    REQUIRE(host.launch_log().should_show_content_bar());
    CHECK(host.launch_log().launch_start_ns() == 13 * kNsPerSec);
}

TEST_CASE("AliveHost: a workspace change retires a launch before the first step") {
    AliveHost host;
    AliveHostFrameInput in;
    in.workspace_dir = "/workspace/first";
    in.steady_now_ns = 10 * kNsPerSec;
    in.app_launch_owns_managed_run = true;
    in.managed_run_id = "train";
    in.managed_run_state = "starting";
    turn(host, in);
    in.attached_managed_run_id = "train";
    in.managed_run_state = "running";
    in.live_step = 50;
    in.attached = in.producer_alive = true;
    turn(host, in);
    REQUIRE(host.launch_log().should_show_content_bar());
    CHECK(host.launch_log().launch_start_ns() == 10 * kNsPerSec);
    CHECK_FALSE(host.launch_log().first_step_arrived());

    in.workspace_dir = "/workspace/destination";
    in.steady_now_ns = 11 * kNsPerSec;
    in.app_launch_owns_managed_run = false;
    in.managed_run_id.clear();
    in.managed_run_state.clear();
    in.attached_managed_run_id.clear();
    in.attached = in.producer_alive = false;
    in.live_step.reset();
    in.app_launch_without_child = "";
    turn(host, in);
    CHECK_FALSE(host.launch_log().has_launch());
    CHECK_FALSE(host.launch_log().ended());

    in.app_launch_without_child.reset();
    in.steady_now_ns = 12 * kNsPerSec;
    in.app_launch_owns_managed_run = true;
    in.managed_run_id = "train";
    in.managed_run_state = "starting";
    turn(host, in);
    in.attached_managed_run_id = "train";
    in.managed_run_state = "running";
    in.live_step = 7;
    in.attached = in.producer_alive = true;
    turn(host, in);
    CHECK_FALSE(host.launch_log().first_step_arrived());
    in.live_step = 8;
    turn(host, in);
    CHECK(host.launch_log().first_step_arrived());
    CHECK(host.launch_log().launch_start_ns() == 12 * kNsPerSec);
}
