// RunControls (runtime/live/live_controls.h) on a scripted source: the run state, the parameters and the actions.
#include "../../../../tests/support/scripted_source.h"

#include "compute/live/live_source.h"
#include "runtime/live/live_controls.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>

using namespace live_net_test;
using caliper_net::Json;

TEST_CASE("live/controls: no control is on in the update that takes a refusal of the session") {
    // The network thread stores CONTROLS between two reads of the frame thread.
    struct Arriving : ScriptedSource {
        bool controls(caliper_live::Controls* out) override {
            access = {false, "refused"};
            return ScriptedSource::controls(out);
        }
    } source;
    source.controls_now(CALIPER_NET_RUN_RUNNING, 0.1);
    source.access = {true, ""};
    caliper_live::RunControls controls;
    controls.update(&source, kMs);
    CHECK(controls.why_not(CALIPER_NET_OP_SET) == "refused");
    CHECK_FALSE(controls.access().allowed);
}

TEST_CASE("live/controls: why a control is off, and what a checkpoint unlocks") {
    ScriptedSource src;
    caliper_live::RunControls rc;
    rc.update(nullptr, 0);
    CHECK(rc.why_not(CALIPER_NET_OP_SET) == "not attached to a session");
    src.access = {false, "the session has ended"};
    src.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    rc.update(&src, 1);
    CHECK(rc.why_not(CALIPER_NET_OP_PAUSE) == "the session has ended");
    CHECK_FALSE(rc.set("lr", Json(0.01)));
    CHECK(rc.notice().text == "set lr: the session has ended");
    CHECK(src.sent.empty());
    src.access = {true, ""};
    src.have = false;
    rc.update(&src, 2);
    CHECK(rc.why_not(CALIPER_NET_OP_PAUSE) == "the script has sent no controls");
    src.have = true;
    src.controls_now(CALIPER_NET_RUN_NONE, 0.001);
    rc.update(&src, 3);
    // Before the first checkpoint: pause, step and actions wait for it, a value may be set.
    CHECK(rc.why_not(CALIPER_NET_OP_PAUSE) == "the script has called no checkpoint yet");
    CHECK(rc.why_not(CALIPER_NET_OP_STEP) == "the script has called no checkpoint yet");
    CHECK(rc.why_not(CALIPER_NET_OP_RUN) == "the script has called no checkpoint yet");
    CHECK(rc.why_not(CALIPER_NET_OP_SET).empty());
    src.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    rc.update(&src, 4);
    for (const char* op : {"pause", "resume", "step", "set", "run"}) CHECK(rc.why_not(op).empty());
    src.controls_now(CALIPER_NET_RUN_FINISHED, 0.001);
    rc.update(&src, 5);
    const std::string finished = "The run finished. Start a new run.";
    for (const char* op : {"pause", "resume", "step", "set", "intervene", "interpret"}) {
        CHECK(rc.why_not(op) == finished);
    }
    CHECK(rc.why_not(CALIPER_NET_OP_RUN, "save") == finished);
    CHECK(rc.why_not(CALIPER_NET_OP_RUN, "caliper.checkpoint").empty());
    CHECK(rc.why_not(CALIPER_NET_OP_RUN, "caliper.stop").empty());
    const auto log = rc.take_log();
    CHECK(std::find(log.begin(), log.end(), "controls off: the session has ended") != log.end());
    CHECK(std::find(log.begin(), log.end(), "controls on") != log.end());
    CHECK(std::find(log.begin(), log.end(), "run running") != log.end());
}

// The run object's `step` is the script's step where the state last changed
// (wire protocol 3.1, controls), not its current step: a loop that calls
// caliper.step(step) up to 1,999 sends {"state": "running", "step": 0} once
// and no CONTROLS after it. The bar and the log name a step for a paused or
// finished run, which stands at that step.
TEST_CASE("live/controls: Stop cancels a pending pause and waits for the producer reply") {
    ScriptedSource source;
    source.ctl.run_state = CALIPER_NET_RUN_PAUSING;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    REQUIRE(controls.resume());
    REQUIRE(source.sent.size() == 1);
    CHECK(source.sent[0].op == CALIPER_NET_OP_RESUME);
    CHECK(controls.notice().text == "Stop requested.");
    source.reply(1, CALIPER_NET_STATUS_QUEUED);
    controls.update(&source, 0);
    CHECK_FALSE(controls.why_not(CALIPER_NET_OP_RESUME).empty());
    CHECK_FALSE(controls.why_not(CALIPER_NET_OP_STEP).empty());
    CHECK_FALSE(controls.resume());
    CHECK_FALSE(controls.step(1));
    CHECK_FALSE(controls.pause());
    CHECK(source.sent.size() == 1);
    CHECK(controls.notice().text == "Stop requested.");
    source.reply(1, CALIPER_NET_STATUS_OK);
    controls.update(&source, 0);
    CHECK(controls.notice().text == "Stopped.");
    CHECK(controls.why_not(CALIPER_NET_OP_RESUME).empty());
    REQUIRE(controls.resume());
    source.session = "another-session";
    controls.update(&source, 0);
    CHECK(controls.notice().text.empty());
    source.reply(2, CALIPER_NET_STATUS_OK);
    controls.update(&source, 0);
    CHECK(controls.notice().text.empty());
}

TEST_CASE("live/controls: the run state names a step where a paused or finished run stands") {
    caliper_live::Controls c;
    c.run_state = CALIPER_NET_RUN_RUNNING;
    c.has_step = true;
    c.step = 0;
    CHECK(caliper_live::run_state_text(c) == "running");
    c.step = 1500;   // resumed at step 1,500
    CHECK(caliper_live::run_state_text(c) == "running");
    c.run_state = CALIPER_NET_RUN_PAUSING;   // still the step of the last change
    CHECK(caliper_live::run_state_text(c) == "Waiting for data before pause.");
    c.run_state = CALIPER_NET_RUN_PAUSED;
    c.step = 1999;
    CHECK(caliper_live::run_state_text(c) == "paused at step 1999");
    c.has_step = false;
    CHECK(caliper_live::run_state_text(c) == "paused");
    c.run_state = CALIPER_NET_RUN_FINISHED;
    c.has_step = true;
    CHECK(caliper_live::run_state_text(c) == "finished at step 1999");
    c.run_state = CALIPER_NET_RUN_STEPPING;
    c.has_step = true;
    c.steps_left = 3;
    CHECK(caliper_live::run_state_text(c) == "stepping, 3 left");
    c.run_state = CALIPER_NET_RUN_NONE;
    CHECK(caliper_live::run_state_text(c) == "no checkpoint yet");

    // The page through 2,000 frames of a run whose only CONTROLS says running at step 0.
    ScriptedSource src;
    caliper_live::RunControls rc;
    src.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    src.ctl.has_step = true;
    src.ctl.step = 0;
    for (uint64_t frame = 1; frame <= 2000; ++frame) rc.update(&src, frame * kMs);
    CHECK(caliper_live::run_state_text(rc.state()) == "running");
    src.controls_now(CALIPER_NET_RUN_PAUSED, 0.001);
    src.ctl.step = 1999;
    rc.update(&src, 2001 * kMs);
    CHECK(caliper_live::run_state_text(rc.state()) == "paused at step 1999");
    const auto log = rc.take_log();
    CHECK(std::find(log.begin(), log.end(), "run running") != log.end());
    CHECK(std::find(log.begin(), log.end(), "run paused at step 1999") != log.end());
}

TEST_CASE("live/controls: set goes out at most 30 times a second, and the value where a drag stops goes last") {
    ScriptedSource src;
    src.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    caliper_live::RunControls rc;
    // A drag: a new value every millisecond for 100 ms.
    double v = 0.0;
    for (uint64_t t = 0; t < 100; ++t) {
        src.clock_ns = t * kMs;
        rc.update(&src, src.clock_ns);
        v = 0.001 + 0.0001 * (double)t;
        CHECK(rc.set("lr", Json(v)));
    }
    // Then nothing for 50 ms: the last value goes out when its turn comes.
    for (uint64_t t = 100; t < 150; ++t) {
        src.clock_ns = t * kMs;
        rc.update(&src, src.clock_ns);
    }
    REQUIRE(src.sent.size() >= 2);
    CHECK(src.sent.size() <= 5);
    for (size_t i = 1; i < src.sent.size(); ++i)
        CHECK(src.sent[i].at_ns - src.sent[i - 1].at_ns >= 1000000000ull / CALIPER_NET_CONTROL_RATE_HZ);
    CHECK(src.sent.back().value.as_double() == doctest::Approx(v));
    CHECK(rc.counts().sets == src.sent.size());
}

TEST_CASE("live/controls: a value set here is pending until a CONTROLS after its reply confirms it") {
    ScriptedSource src;
    src.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    caliper_live::RunControls rc;
    rc.update(&src, 0);
    CHECK(rc.set("lr", Json(0.02)));
    REQUIRE(src.sent.size() == 1);
    const caliper_live::ControlParam* lr = &rc.state().params[0];
    CHECK(rc.shown_value(*lr).as_double() == doctest::Approx(0.02));
    CHECK(rc.param_waiting(*lr));
    // A CONTROLS that crossed the request changes nothing yet.
    src.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    rc.update(&src, 100 * kMs);
    lr = &rc.state().params[0];
    CHECK(rc.param_waiting(*lr));
    CHECK(rc.shown_value(*lr).as_double() == doctest::Approx(0.02));
    // The reply, then the CONTROLS that follows it with the script's pending value.
    src.reply(1, CALIPER_NET_STATUS_OK, Json(0.02));
    rc.update(&src, 200 * kMs);
    lr = &rc.state().params[0];
    CHECK(rc.param_waiting(*lr));
    src.controls_now(CALIPER_NET_RUN_RUNNING, 0.001, Json(0.02));
    rc.update(&src, 300 * kMs);
    lr = &rc.state().params[0];
    CHECK_FALSE(rc.param_waiting(*lr));
    CHECK(rc.param_pending(*lr));
    CHECK(rc.shown_value(*lr).as_double() == doctest::Approx(0.02));
    // The value the control already shows is not sent again.
    CHECK(rc.set("lr", Json(0.02)));
    CHECK(src.sent.size() == 1);
    // Clamped: the reply's value shows until confirmed.
    CHECK(rc.set("lr", Json(0.5)));
    src.reply(2, CALIPER_NET_STATUS_OK, Json(0.1));
    rc.update(&src, 400 * kMs);
    lr = &rc.state().params[0];
    CHECK(rc.shown_value(*lr).as_double() == doctest::Approx(0.1));
    // Refused: dropped, the script's value shows again, and the reason.
    src.controls_now(CALIPER_NET_RUN_RUNNING, 0.1);
    rc.update(&src, 500 * kMs);
    CHECK(rc.set("lr", Json("fast")));
    src.reply(3, CALIPER_NET_STATUS_ERROR, Json(), CALIPER_NET_ERR_BAD_VALUE);
    rc.update(&src, 600 * kMs);
    lr = &rc.state().params[0];
    CHECK_FALSE(rc.param_waiting(*lr));
    CHECK(rc.shown_value(*lr).as_double() == doctest::Approx(0.1));
    CHECK(rc.notice().text == "set lr: bad_value: refused");
    CHECK(rc.notice().error);
}

TEST_CASE("live/controls: an action is busy until its final reply and keeps its result; a refused pause is shown") {
    ScriptedSource src;
    src.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    caliper_live::RunControls rc;
    rc.update(&src, 0);
    CHECK(rc.run("save"));
    CHECK(rc.action_busy(rc.state().actions[0]));
    src.reply(1, CALIPER_NET_STATUS_QUEUED);
    rc.update(&src, 1);
    CHECK(rc.action_busy(rc.state().actions[0]));
    CHECK(rc.action_result("save") == nullptr);
    src.reply(1, CALIPER_NET_STATUS_OK, Json(), "", "saved at step 9");
    rc.update(&src, 2);
    CHECK_FALSE(rc.action_busy(rc.state().actions[0]));
    REQUIRE(rc.action_result("save") != nullptr);
    CHECK(rc.action_result("save")->text == "saved at step 9");
    // The script says it runs: busy again, without a request of ours.
    src.ctl.actions[0].running = true;
    ++src.ctl.version;
    rc.update(&src, 3);
    CHECK(rc.action_busy(rc.state().actions[0]));
    src.ctl.actions[0].running = false;
    ++src.ctl.version;
    CHECK(rc.run("save"));
    src.reply(2, CALIPER_NET_STATUS_ERROR, Json(), CALIPER_NET_ERR_ACTION_FAILED);
    rc.update(&src, 4);
    REQUIRE(rc.action_result("save") != nullptr);
    CHECK(rc.action_result("save")->error);
    CHECK(rc.action_result("save")->text == "action_failed: refused");
    CHECK(rc.pause());
    src.reply(3, CALIPER_NET_STATUS_ERROR, Json(), CALIPER_NET_ERR_FORBIDDEN);
    rc.update(&src, 5);
    CHECK(rc.notice().text == "pause: forbidden: refused");
    CHECK(rc.counts().refused == 2);
}

TEST_CASE("live/controls: the details shown are those of the selection that changed last") {
    ScriptedSource src;
    caliper_live::RunControls rc;
    caliper_live::LinkedSelection a;
    a.space = "samples";
    a.view = "emb";
    a.items = {1, 2};
    a.details = Json::object();
    a.seq = 1;
    src.sel = {a};
    src.sel_version = 1;
    rc.update(&src, 0);
    REQUIRE(rc.details() != nullptr);
    CHECK(rc.details()->space == "samples");
    caliper_live::LinkedSelection b;
    b.space = "step";
    b.items = {3};
    b.seq = 2;
    src.sel = {a, b};
    src.sel_version = 2;
    rc.update(&src, 1);
    CHECK(rc.details() == nullptr);   // "step" changed last and has none
    b.details_error = "the details function timed out";
    b.seq = 3;
    src.sel = {a, b};
    src.sel_version = 3;
    rc.update(&src, 2);
    REQUIRE(rc.details() != nullptr);
    CHECK(rc.details()->space == "step");
    const auto log = rc.take_log();
    CHECK(std::find(log.begin(), log.end(), "selection samples: 2 items, with details") != log.end());
    CHECK(std::find(log.begin(), log.end(), "selection step: 1 item, details failed") != log.end());
}

TEST_CASE("live/controls: protocol errors complete parameter and action requests by ID") {
    ScriptedSource source;
    source.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    REQUIRE(controls.set("lr", Json(0.02)));
    REQUIRE(controls.run("save"));
    const auto queued = controls.interpret("trace.status", Json::object(), 0);
    const auto interpretation_id = static_cast<uint32_t>(queued.find("request_id")->as_double());
    source.reply(2, CALIPER_NET_STATUS_QUEUED);
    controls.update(&source, 1);
    REQUIRE(controls.param_waiting(controls.state().params[0]));
    REQUIRE(controls.action_busy(controls.state().actions[0]));
    source.reply(2, CALIPER_NET_STATUS_ERROR, Json(), CALIPER_NET_ERR_ACTION_FAILED);
    source.replies.back().op.clear();
    source.replies.back().name.clear();
    controls.update(&source, 2);
    CHECK_FALSE(controls.action_busy(controls.state().actions[0]));
    REQUIRE(controls.action_result("save"));
    CHECK(controls.action_result("save")->error);
    CHECK(controls.action_result("save")->text == "action_failed: refused");
    CHECK(controls.param_waiting(controls.state().params[0]));
    CHECK(controls.interpret("trace.status", Json::object(), interpretation_id) == queued);
    source.reply(1, CALIPER_NET_STATUS_ERROR, Json(), CALIPER_NET_ERR_BAD_VALUE);
    source.replies.back().op.clear();
    source.replies.back().name.clear();
    controls.update(&source, 3);
    CHECK_FALSE(controls.param_waiting(controls.state().params[0]));
    CHECK(controls.shown_value(controls.state().params[0]).as_double() == 0.001);
    CHECK(controls.notice().text == "set lr: bad_value: refused");
    CHECK(controls.counts().replies == 3);
    CHECK(controls.counts().refused == 2);
    CHECK(controls.interpret("trace.status", Json::object(), interpretation_id) == queued);
}

TEST_CASE("live/controls: protocol errors preserve newer parameter edits") {
    ScriptedSource source;
    source.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    REQUIRE(controls.set("lr", Json(0.02)));
    controls.update(&source, kMs);
    REQUIRE(controls.set("lr", Json(0.03)));
    REQUIRE(source.sent.size() == 1);
    source.reply(1, CALIPER_NET_STATUS_ERROR, Json(), CALIPER_NET_ERR_BAD_VALUE);
    source.replies.back().op.clear();
    controls.update(&source, 2 * kMs);
    CHECK(controls.param_waiting(controls.state().params[0]));
    CHECK(controls.shown_value(controls.state().params[0]).as_double() == 0.03);
    controls.update(&source, 40 * kMs);
    REQUIRE(source.sent.size() == 2);
    CHECK(source.sent.back().value.as_double() == 0.03);
    source.reply(1, CALIPER_NET_STATUS_ERROR, Json(), CALIPER_NET_ERR_BAD_VALUE);
    source.replies.back().op.clear();
    controls.update(&source, 41 * kMs);
    CHECK(controls.param_waiting(controls.state().params[0]));
    source.reply(2, CALIPER_NET_STATUS_OK, Json(0.03));
    controls.update(&source, 42 * kMs);
    source.controls_now(CALIPER_NET_RUN_RUNNING, 0.03);
    controls.update(&source, 43 * kMs);
    CHECK_FALSE(controls.param_waiting(controls.state().params[0]));
    CHECK(controls.shown_value(controls.state().params[0]).as_double() == 0.03);
}

TEST_CASE("live/controls: protocol errors retain transport operation names") {
    ScriptedSource source;
    source.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    REQUIRE(controls.pause());
    REQUIRE(controls.resume());
    REQUIRE(controls.step(1));
    Json body = Json::object();
    body.set("clear", "head");
    REQUIRE(controls.intervene(body));
    const char* expected[] = {"pause", "resume", "step", "intervene head"};
    for (uint32_t id = 1; id <= 4; ++id) {
        source.reply(id, CALIPER_NET_STATUS_ERROR, Json(), CALIPER_NET_ERR_FORBIDDEN);
        source.replies.back().op.clear();
        controls.update(&source, id);
        CHECK(controls.notice().text == std::string(expected[id - 1]) + ": forbidden: refused");
        CHECK(controls.notice().error);
    }
    CHECK(controls.counts().refused == 4);
}

TEST_CASE("live/controls: a local send refusal returns failure without a pending value") {
    ScriptedSource source;
    source.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    source.send_failure = "queue full";
    caliper_live::RunControls controls;
    controls.update(&source, kMs);
    CHECK_FALSE(controls.set("lr", Json(0.02)));
    CHECK_FALSE(controls.param_waiting(controls.state().params.front()));
    CHECK(controls.param_error("lr") == "set lr: queue full");
}
