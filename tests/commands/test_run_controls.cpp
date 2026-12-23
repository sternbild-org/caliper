// Run bar commands through a headless session and an in-process hub.
// The test thread owns the session and both peers. The producer records
// each request, and a refusal must leave its inbox empty.
#include "core/session/run_control.h"
#include "core/session/tests/helpers.h"
#include "../support/net_hub.h"

namespace {

using namespace hub_test;
using namespace caliper_builder;

// The session needs a RunControl for its viewer. Read the parameter and
// action that FakeProducer advertises and send requests on that same link.
struct HubRun final : RunControl {
    Peer& link;
    uint32_t request = 0;

    explicit HubRun(Peer& viewer) : link(viewer) {}

    RunState state() override {
        const auto& controls = *link.last<wire::Controls>();
        RunState run;
        run.attached = true;
        run.control = link.last<wire::Welcome>()->control.value_or(false);
        REQUIRE(controls.run.find("state"));
        run.state = controls.run.find("state")->as_string();
        int64_t step;
        REQUIRE(controls.run.find("step"));
        REQUIRE(controls.run.find("step")->get_i64(&step));
        run.step = step;
        const auto& param = controls.params.at(0);
        REQUIRE(param.find("name"));
        REQUIRE(param.find("type"));
        REQUIRE(param.find("value"));
        REQUIRE(controls.actions.at(0).find("name"));
        run.params.push_back({param.find("name")->as_string(), param.find("type")->as_string(),
                              param.find("value")->as_double()});
        run.actions.push_back({controls.actions.at(0).find("name")->as_string()});
        return run;
    }

    Error pause(RunPauseOp op, int64_t count) override {
        wire::Control c;
        c.request_id = ++request;
        c.op = op == RunPauseOp::pause ? CALIPER_NET_OP_PAUSE
             : op == RunPauseOp::step ? CALIPER_NET_OP_STEP : CALIPER_NET_OP_RESUME;
        if (op == RunPauseOp::step) c.count = count;
        link.send(c);
        return {};
    }

    Error set_param(const std::string& name, const nlohmann::json& value) override {
        link.control(++request, CALIPER_NET_OP_SET, name, Json(value.get<double>()));
        return {};
    }

    Error run_action(const std::string& name) override {
        link.control(++request, CALIPER_NET_OP_RUN, name);
        return {};
    }
};

}  // namespace

TEST_CASE("run bar commands reach the script through the hub") {
    HubOptions options;
    options.allow_control = true;
    HubRunner hub(options);
    World world;
    auto script = producer(world, hub, "training", 1, 1, kProducer31);
    script->send_controls(CALIPER_NET_RUN_RUNNING, 0.001, 0);
    auto client = viewer(world, hub, kCaps31);
    world.until([&] { return client->last<wire::Controls>() || client->closed || script->closed; });
    REQUIRE(client->last<wire::Controls>());
    HubRun run(*client);
    auto session = session_test::open_session(session_test::fresh_dir("hub-controls"));
    session->set_run_control(&run);

    // Each subcase sends one command. A reply identifies the request even
    // when the hub assigns a different request ID on the producer link.
    const auto reply = [&]() {
        world.until([&] { return !client->control_replies(run.request).empty() || client->closed || script->closed; });
        REQUIRE(client->control_replies(run.request).size() == 1);
        REQUIRE(script->controls_in.size() == 1);
        return client->control_replies(run.request).front();
    };

    SUBCASE("Pause stops the script at the next checkpoint") {
        const auto receipt = session_test::ok(*session, "run.pause", {{"op", "pause"}});
        CHECK(receipt.at("state") == CALIPER_NET_RUN_RUNNING);
        REQUIRE(reply()->status == CALIPER_NET_STATUS_OK);
        CHECK(script->controls_in.front().op == CALIPER_NET_OP_PAUSE);
        script->send_controls(CALIPER_NET_RUN_PAUSED, 0.001, 1);
        world.until([&] { return client->count<wire::Controls>() == 2 || client->closed || script->closed; });
        CHECK(run.state().state == CALIPER_NET_RUN_PAUSED);
        CHECK(session_test::ok(*session, "run.state").at("step") == 1);
    }
    SUBCASE("The script receives the new learning rate") {
        const auto receipt = session_test::ok(*session, "run.set_param", {{"name", "lr"}, {"value", 0.02}});
        CHECK(receipt.at("pending") == true);
        const auto* accepted = reply();
        CHECK(accepted->status == CALIPER_NET_STATUS_OK);
        CHECK(accepted->value.as_double() == 0.02);
        const auto& sent = script->controls_in.front();
        CHECK(sent.op == CALIPER_NET_OP_SET);
        CHECK(sent.name == "lr");
        CHECK(sent.value.as_double() == 0.02);
    }
    SUBCASE("Save returns its result to the viewer") {
        const auto receipt = session_test::ok(*session, "run.action", {{"name", "save"}});
        CHECK(receipt.at("queued") == true);
        REQUIRE(reply()->status == CALIPER_NET_STATUS_QUEUED);
        const auto& sent = script->controls_in.front();
        CHECK(sent.op == CALIPER_NET_OP_RUN);
        CHECK(sent.name == "save");
        script->finish_run(sent.request_id, "saved at step 7");
        world.until([&] { return client->control_replies(run.request).size() >= 2 || client->closed || script->closed; });
        REQUIRE(client->control_replies(run.request).size() == 2);
        const auto* result = client->control_replies(run.request).back();
        CHECK(result->status == CALIPER_NET_STATUS_OK);
        CHECK(result->message == "saved at step 7");
    }
}

TEST_CASE("a read-only run bar sends no controls to the script") {
    HubRunner hub;
    World world;
    auto script = producer(world, hub, "read-only", 1, 1, kProducer31);
    script->send_controls(CALIPER_NET_RUN_RUNNING, 0.001, 0);
    auto client = viewer(world, hub, kCaps31);
    world.until([&] { return client->last<wire::Controls>() || client->closed || script->closed; });
    REQUIRE(client->last<wire::Controls>());
    HubRun run(*client);
    auto session = session_test::open_session(session_test::fresh_dir("read-only-controls"));
    session->set_run_control(&run);
    CHECK(session_test::ok(*session, "run.state").at("control") == false);
    CHECK(session_test::err(*session, "run.pause", {{"op", "pause"}}) == kRunControlNotAllowed);
    CHECK(session_test::err(*session, "run.pause", {{"op", "step"}}) == kRunControlNotAllowed);
    CHECK(session_test::err(*session, "run.set_param", {{"name", "lr"}, {"value", 0.02}}) == kRunControlNotAllowed);
    CHECK(session_test::err(*session, "run.action", {{"name", "save"}}) == kRunControlNotAllowed);
    // Flush both directions before the negative check.
    sync(world, *client);
    sync(world, *script);
    CHECK(run.request == 0);
    CHECK(script->controls_in.empty());
}
