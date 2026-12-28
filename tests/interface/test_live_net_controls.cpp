// Run controls and evaluation requests over the network stream, between the page, the hub and the script.
#include "../support/failing_metal_device.h"
#include "../support/gpu_skip.h"
#include "../support/live_net_core.h"
#include "../support/live_net_producer.h"
#include "../support/net_hub.h"
#include "../support/scripted_source.h"

#include "compute/live/live_source.h"
#include "protocol/net/net_sender.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws_client.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_net_source.h"

#include <caliper/embed.h>
#include <caliper/live.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace live_net_test;
namespace wire = caliper_net::wire;
using caliper_net::Json;

// Protocol 3.1: the native source announces `controls` and `selection`. A
// script's CONTROLS, its CONTROL_REPLYs and SELECTIONs reach the page's
// RunControls (live_controls.h), and its requests reach the script. The 3.1
// golden frames, sent at any moment, never disturb the stream.
TEST_CASE("live/net: the native source announces controls and selection, and a script's controls reach the page") {
    std::string no_gpu;
    CaliperCore* core = net_core(64, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.welcome_caps = {CALIPER_NET_CAP_EVENTS, CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_SELECTION};
    p.welcome_control = true;
    p.script31 = true;
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    caliper_live::RunControls* rc = caliper_live_controls(core);
    REQUIRE(rc != nullptr);
    REQUIRE(poll_until(core, [&] { return rc->have() && rc->state().run_state == "running"; }));
    CHECK(p.call([](FakeProducer& f) { return f.hello_caps; }) ==
          std::vector<std::string>{CALIPER_NET_CAP_SESSION_ENDS, CALIPER_NET_CAP_CONTROLS,
                                   CALIPER_NET_CAP_SELECTION, CALIPER_NET_CAP_SCENES,
                                   CALIPER_NET_CAP_PROGRAMS, CALIPER_NET_CAP_INTERVENTIONS,
                                   CALIPER_NET_CAP_INTERPRETATION, CALIPER_NET_CAP_TEXT_PARAMS,
                                   CALIPER_NET_CAP_TIMELINES, CALIPER_NET_CAP_RESOURCES, CALIPER_NET_CAP_SCENE_PIECES,
                                   CALIPER_NET_CAP_SESSION_CONTROL, CALIPER_NET_CAP_FINISHED_RUNS});
    CHECK(rc->access().allowed);
    CHECK(rc->why_not(CALIPER_NET_OP_PAUSE).empty());
    REQUIRE(rc->state().params.size() == 1);
    CHECK(rc->state().params[0].name == "lr");
    CHECK(rc->state().params[0].log);
    CHECK(rc->state().params[0].max == doctest::Approx(0.1));
    REQUIRE(rc->state().actions.size() == 1);
    CHECK(rc->state().has_step);
    CHECK(rc->state().step == 7);

    // Pause, then a value above the range (clamped), then an action.
    CHECK(rc->pause());
    REQUIRE(poll_until(core, [&] { return rc->state().run_state == "paused"; }));
    CHECK(rc->set("lr", Json(0.5)));
    CHECK(rc->param_waiting(rc->state().params[0]));
    REQUIRE(poll_until(core, [&] { return !rc->param_waiting(rc->state().params[0]); }));
    CHECK(rc->state().params[0].value.as_double() == doctest::Approx(0.1));
    CHECK(rc->run("save"));
    CHECK(rc->action_busy(rc->state().actions[0]));
    REQUIRE(poll_until(core, [&] { return rc->action_result("save") != nullptr; }));
    CHECK(rc->action_result("save")->text == "saved checkpoint 1");
    CHECK_FALSE(rc->action_result("save")->error);
    CHECK_FALSE(rc->action_busy(rc->state().actions[0]));
    // A refusal is shown and changes nothing.
    CHECK(rc->set("lr", Json("fast")));
    REQUIRE(poll_until(core, [&] { return !rc->notice().text.empty(); }));
    CHECK(rc->notice().text.find("bad_value") != std::string::npos);
    CHECK(rc->state().params[0].value.as_double() == doctest::Approx(0.1));
    const auto in = p.call([](FakeProducer& f) { return f.controls_in; });
    REQUIRE(in.size() == 4);
    CHECK(in[0].op == "pause");
    CHECK(in[1].op == "set");
    CHECK(in[1].value.as_double() == doctest::Approx(0.5));
    CHECK(in[2].op == "run");
    CHECK(*in[2].name == "save");
    CHECK(in[0].request_id != in[1].request_id);

    // The golden frames of 3.1 at any moment: tolerated, the views keep drawing.
    p.call([](FakeProducer& f) {
        for (const char* name : {"controls", "control_reply_queued", "selection", "selection_clear"}) {
            std::ifstream in(std::string(CALIPER_TEST_SOURCE_ROOT) + "/tests/support/fixtures/wire_v3/v3_1/" + name + ".bin",
                             std::ios::binary);
            f.send_raw(std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
        }
        f.heatmap(ramp(8, 4, 1.0f), 4, 8, 0, 0.0, 1.0, CALIPER_NET_SNAP_RAW);
        return 0;
    });
    // The one heatmap above is the only snapshot of this test.
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 1; }));
    REQUIRE(viewer_caught_up(p));   // an ERROR or a close for any frame above would be in by now
    caliper_core_live_poll(core);
    CHECK(status(core).client_alive == 1);
    CHECK(p.call([](FakeProducer& f) { return f.errors.empty() && f.closes.empty() && f.hellos == 1; }));
    CHECK(readback(core, "heat", 8, 4) == map_ref(ramp(8, 4, 1.0f), 8, 4, 0, 0.0f, 1.0f));
    guard.close();
}

// Who may control: a server that does not let this viewer control (WELCOME's
// `control` false, as a hub without --allow-control) or a script without
// `controls` leaves every control off with the reason, and nothing is sent.
TEST_CASE("live/net: without WELCOME's control, or without the script's controls, the page sends no control") {
    std::string no_gpu;
    CaliperCore* core = net_core(64, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    {
        FakeProducer p;
        p.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_SELECTION};
        p.welcome_control = false;
        p.script31 = true;
        p.start();
        REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
        caliper_live::RunControls* rc = caliper_live_controls(core);
        REQUIRE(poll_until(core, [&] { return rc->have(); }));
        CHECK_FALSE(rc->access().allowed);
        CHECK(rc->why_not(CALIPER_NET_OP_PAUSE).find("--allow-control") != std::string::npos);
        CHECK_FALSE(rc->pause());
        CHECK_FALSE(rc->set("lr", Json(0.01)));
        CHECK(rc->notice().text.find("pause") == std::string::npos);   // the last refusal is the set
        CHECK(rc->notice().text.find("set lr") != std::string::npos);
        poll_until(core, [] { return false; }, 200);
        CHECK(p.call([](FakeProducer& f) { return f.controls_in.size(); }) == 0);
        caliper_core_live_detach(core);
    }
    {
        FakeProducer p;   // a 3.1 server whose script registered no controls
        p.welcome_caps = {CALIPER_NET_CAP_SELECTION};
        p.welcome_control = true;
        p.start();
        REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
        caliper_live::RunControls* rc = caliper_live_controls(core);
        REQUIRE(rc != nullptr);
        REQUIRE(poll_until(core, [&] { return view_status(core, "heat").name[0] != 0; }));
        CHECK_FALSE(rc->have());
        CHECK(rc->why_not(CALIPER_NET_OP_SET).find("server takes no controls") != std::string::npos);
        CHECK_FALSE(rc->step());
        poll_until(core, [] { return false; }, 100);
        CHECK(p.call([](FakeProducer& f) { return f.controls_in.size(); }) == 0);
    }
    guard.close();
}

// A hub that allows control forwards the setting of each session in its CONTROLS.
TEST_CASE("live/net: behind a hub the controls are off for the session that refuses control and on for the other one") {
    FailSecondMetalAllocation device;
    if (!device.has_gpu()) CALIPER_SKIP_NO_GPU("no Metal device for the receiver's snapshot slots");
    hub_test::HubOptions options;
    options.allow_control = true;
    hub_test::HubRunner hub(options);
    hub_test::World world;
    auto caps = hub_test::kProducer31;
    caps.push_back(CALIPER_NET_CAP_PROGRAMS);
    const auto tell = [](hub_test::FakeProducer& script, uint64_t step, bool refuses) {
        wire::Controls controls;
        controls.run.set("state", CALIPER_NET_RUN_RUNNING);
        controls.run.set("step", step);
        if (refuses) controls.control = false;
        script.send(controls);
    };
    auto refuses = hub_test::producer(world, hub, "refuses", 1, 1, caps);
    auto allows = hub_test::producer(world, hub, "allows", 2, 2, caps);
    tell(*refuses, 1, true);
    tell(*allows, 1, false);
    hub_test::sync(world, *refuses);
    hub_test::sync(world, *allows);

    std::string error;
    auto off = caliper_live::open_net_source(hub.url() + "&session=refuses", device.get(), &error);
    REQUIRE_MESSAGE(off, error);
    auto on = caliper_live::open_net_source(hub.url() + "&session=allows", device.get(), &error);
    REQUIRE_MESSAGE(on, error);
    const auto at_step = [](caliper_live::NetSource& source, uint64_t step) {
        caliper_live::Controls controls;
        return source.controls(&controls) && controls.step == step;
    };
    REQUIRE(world.until([&] { return at_step(*off, 1) && at_step(*on, 1); }));
    const std::string reason = "the script does not let viewers control the run";
    std::string why;
    CHECK_FALSE(off->control_access().allowed);
    CHECK(off->control_access().why == reason);
    CHECK_FALSE(off->programs_ready(&why));
    CHECK(why == reason);
    CHECK(on->control_access().allowed);
    CHECK(on->programs_ready(&why));

    // The setting of a script can change while the viewer is attached.
    tell(*refuses, 2, false);
    tell(*allows, 2, true);
    REQUIRE(world.until([&] { return at_step(*off, 2) && at_step(*on, 2); }));
    CHECK(off->control_access().allowed);
    CHECK(on->control_access().why == reason);
    CHECK(refuses->controls_in.empty());
}

TEST_CASE("live/net: an open viewer follows the start and the end of the programs of a script, also behind a hub") {
    FailSecondMetalAllocation device;
    if (!device.has_gpu()) CALIPER_SKIP_NO_GPU("no Metal device for the receiver's snapshot slots");
    hub_test::HubOptions options;
    options.allow_control = true;
    hub_test::HubRunner hub(options);
    const std::string identity = R"({"id":"clp-watch","script":"train.py","pid":123,"start_unix_ms":1763200000000})";
    const std::string control_token = "control_token_of_the_script-0123456789";
    caliper_net::NetSender script(0, "watch_token_of_the_script-0123456789", control_token, identity,
                                  R"({"name":"caliper","version":"0"})", {}, 4, 1024, 5000, 30000, 60000);
    script.enable_controls(true);
    script.connect_upstream(hub.url(), identity);
    std::set<caliper_net::ConnId> attached;
    size_t programs = 0;
    const auto listen = [&] {
        for (auto& event : script.wait_control(0)) {
            if (event.kind == "attached") attached.insert(event.conn);
            wire::Message m;
            if (event.kind == "msg" && wire::decode(event.frame.data(), event.frame.size(), &m).ok())
                programs += std::holds_alternative<wire::Program>(m);
        }
    };
    REQUIRE(wait_until([&] { listen(); return attached.size() == 1; }));

    std::string error;
    auto direct = caliper_live::open_net_source(
        "ws://127.0.0.1:" + std::to_string(script.port()) + "/v3/stream?token=" + control_token, device.get(), &error);
    REQUIRE_MESSAGE(direct, error);
    auto behind = caliper_live::open_net_source(hub.url() + "&session=clp-watch", device.get(), &error);
    REQUIRE_MESSAGE(behind, error);
    REQUIRE(wait_until([&] { listen(); return attached.size() == 2; }));

    // The viewers have the step after the session list, because both leave the script in this order.
    uint64_t step = 0;
    const auto next_step = [&] {
        wire::Controls controls;
        controls.run.set("state", CALIPER_NET_RUN_RUNNING);
        controls.run.set("step", ++step);
        script.broadcast_message(controls, CALIPER_NET_CAP_CONTROLS);
        const auto at_step = [&](caliper_live::NetSource& source) {
            caliper_live::Controls seen;
            return source.controls(&seen) && seen.step == step;
        };
        REQUIRE(wait_until([&] { return at_step(*direct) && at_step(*behind); }));
    };
    for (int watch = 0; watch < 2; ++watch) {
        INFO("watch " << watch);
        next_step();
        for (auto* source : {direct.get(), behind.get()}) {
            INFO((source == direct.get() ? "direct" : "behind the hub"));
            std::string why;
            CHECK_FALSE(source->programs_ready(&why));
            CHECK(why == "the script takes no programs (it needs caliper.watch(model, optimizer))");
            CHECK_FALSE(source->takes_pieces());
        }
        script.enable_programs(true, true);
        next_step();
        for (auto* source : {direct.get(), behind.get()}) {
            INFO((source == direct.get() ? "direct" : "behind the hub"));
            std::string why;
            CHECK(source->programs_ready(&why));
            CHECK(why.empty());
            CHECK(source->takes_pieces());
            wire::Program remove;
            remove.op = CALIPER_NET_PROGRAM_REMOVE;
            remove.id = "p";
            const size_t before = programs;
            REQUIRE(source->send_program(remove) != 0);
            REQUIRE(wait_until([&] { listen(); return programs == before + 1; }));
        }
        script.enable_programs(false, false);
    }
    next_step();
    CHECK_FALSE(direct->programs_ready(nullptr));
    CHECK_FALSE(behind->programs_ready(nullptr));
}

TEST_CASE("live/net: malformed replies without an operation resolve their known request") {
    std::string no_gpu;
    CaliperCore* core = net_core(64, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer producer;
    producer.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERPRETATION};
    producer.welcome_control = true;
    producer.script31 = true;
    producer.defer_controls = true;
    producer.start();
    REQUIRE(caliper_core_live_attach_url(core, producer.url().c_str()) == 1);
    auto* controls = caliper_live_controls(core);
    REQUIRE(controls != nullptr);
    REQUIRE(poll_until(core, [&] { return controls->have(); }));
    for (int form = 0; form < 3; ++form) {
        const auto queued = controls->interpret("trace.status", Json::object(), 0);
        REQUIRE(queued.find("request_id"));
        const auto request = uint32_t(queued.find("request_id")->as_double());
        REQUIRE(poll_until(core, [&] {
            return producer.call([&](FakeProducer& f) {
                return !f.controls_in.empty() && f.controls_in.back().request_id == request;
            });
        }));
        producer.call([&](FakeProducer& f) {
            auto meta = Json::object();
            meta.set("request_id", request); meta.set("status", "ok");
            if (form == 1) meta.set("op", 7);
            if (form == 2) meta.set("op", "");
            std::vector<uint8_t> bytes;
            REQUIRE(wire::encode_frame(CALIPER_NET_MSG_CONTROL_REPLY, meta, {}, &bytes));
            f.send_raw(bytes);
            return 0;
        });
        REQUIRE(poll_until(core, [&] {
            return controls->interpret("trace.status", Json::object(), request).find("error") != nullptr;
        }));
        const auto result = controls->interpret("trace.status", Json::object(), request);
        CHECK(result.find("error")->find("code")->as_string() == CALIPER_NET_ERR_BAD_REQUEST);
    }
    guard.close();
}

TEST_CASE("live/net: owned delivery follows the subscription and reserves the terminal control") {
    using Signal = caliper_live::EvaluationEvent;
    FailSecondMetalAllocation device;
    if (!device.has_gpu()) CALIPER_SKIP_NO_GPU("no Metal device for the receiver's snapshot slots");
    REQUIRE(device.get());
    const std::string name = "eval.own1.stroke";
    FakeProducer producer;
    auto offer = producer.views.at(0);
    offer.set("name", name);
    producer.views = Json::array();
    producer.views.push(offer);
    producer.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERPRETATION,
                             CALIPER_NET_CAP_EVAL_FULL_OCCLUDE};
    producer.refuse_subscription = name;
    producer.defer_controls = true;
    producer.start();

    auto sink = std::make_shared<caliper_live::Retention>();
    auto watch = std::make_shared<EvaluationProbe>();
    std::condition_variable changed;
    std::deque<Signal::Kind> routes;
    std::vector<std::pair<uint64_t, bool>> packets;
    sink->evaluation = [&](const Signal& event) {
        if (event.kind == Signal::Packet)
            packets.emplace_back(event.seq, event.snapshot != nullptr);
        else if (event.kind != Signal::Connection) {
            routes.push_back(event.kind);
            changed.notify_all();
        }
        return true;
    };
    sink->evaluation_control = [&](const std::string& view, const std::string& id) {
        return view == name && id == "0123456789abcdef0123456789abcdef" ? watch : nullptr;
    };
    std::string why;
    auto source = caliper_live::open_net_source(producer.url(), device.get(), &why, sink);
    REQUIRE_MESSAGE(source, why);
    const auto expect = [&](Signal::Kind expected) {
        std::unique_lock<std::mutex> lock(sink->mutex);
        changed.wait(lock, [&] { return !routes.empty(); });
        REQUIRE(routes.front() == expected);
        routes.pop_front();
    };
    expect(Signal::Pending);
    expect(Signal::Refused);
    REQUIRE(source->supports_full_occlusion());
    const auto first = producer.call([&](FakeProducer& f) {
        f.replace_views(f.views);
        return f.sub_of.at(name);
    });
    REQUIRE(producer.fence(1));
    producer.call([&](FakeProducer& f) {
        CHECK(f.subscribes.at(name) == 1);
        CHECK(std::count(f.hello_caps.begin(), f.hello_caps.end(), CALIPER_NET_CAP_EVAL_FULL_OCCLUDE) == 1);
        f.refuse_subscription.clear();
        offer.set("id", 2);
        Json next = Json::array();
        next.push(offer);
        f.replace_views(next);
        return 0;
    });
    expect(Signal::Removed);
    expect(Signal::Pending);
    expect(Signal::Open);
    const auto second = producer.call([&](FakeProducer& f) {
        auto snap = f.snap(name, CALIPER_NET_KIND_HEATMAP);
        float values[] = {1, 2, 3, 4};
        snap.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {2, 2}, values, sizeof(values));
        const auto sub = snap.sub;
        snap.sub = first;
        f.send(snap);
        snap.sub = sub;
        for (uint64_t seq : {1, 2, 3}) {
            snap.seq = seq;
            f.send(snap);
        }
        // The codec rejects this rank. The receiver still has the raw section and route.
        Json meta = Json::object();
        meta.set("sub", sub);
        meta.set("view", name);
        meta.set("seq", 4);
        meta.set("stamp_ns", 1);
        meta.set("kind", (int)CALIPER_NET_KIND_HEATMAP);
        meta.set("data_view", Json::object());
        snap.data.shape = {4};
        std::vector<uint8_t> bytes;
        REQUIRE(wire::encode_frame(CALIPER_NET_MSG_SNAPSHOT, meta, {snap.data}, &bytes));
        f.send_raw(bytes);
        wire::Error loss;
        loss.in_reply_to = CALIPER_NET_MSG_SNAPSHOT;
        loss.code = CALIPER_NET_ERR_INTERNAL;
        loss.sub = sub;
        loss.view = "eval.own1.foreign";
        f.send(loss);
        loss.view = name;
        f.send(loss);
        return sub;
    });
    REQUIRE(second != first);
    expect(Signal::Broken);
    {
        std::lock_guard<std::mutex> lock(sink->mutex);
        CHECK(packets == std::vector<std::pair<uint64_t, bool>>{{1, true}, {2, false}, {3, true}, {4, false}});
    }

    // Only new demand repairs the subscription. Exercise both transport forms.
    auto sent = std::make_shared<std::promise<void>>();
    producer.call([&](FakeProducer& f) {
        f.control_received = sent;
        return 0;
    });
    caliper_live::RunControls controls;
    controls.update(source.get(), 0);
    auto params = full_request();
    bool section = false;
    SUBCASE("inline control with an identified error") {}
    SUBCASE("binary control with a successful result") { section = true; }
    if (section) {
        params.erase("data_b64");
        params.set("section", "input");
    }
    const auto queued = section
        ? controls.interpret("run.eval", params, 0, {1, 1, 2, 2}, std::make_shared<std::vector<uint8_t>>(16))
        : controls.interpret("run.eval", params, 0);
    const auto request = request_of(queued);
    sent->get_future().get();
    expect(Signal::Pending);
    expect(Signal::Open);
    REQUIRE(watch->request.load() == request);
    producer.call([&](FakeProducer& f) {
        REQUIRE(f.controls_in.size() == 1);
        CHECK(f.controls_in.front().request_id == request);
        CHECK(f.controls_in.front().eval_section.has_value() == section);
        CHECK(f.sub_of.at(name) != second);
        CHECK(std::count(f.unsubscribed.begin(), f.unsubscribed.end(), second) == 1);
        wire::ControlReply reply;
        reply.op = CALIPER_NET_OP_INTERPRET;
        reply.request_id = request;
        reply.status = CALIPER_NET_STATUS_QUEUED;
        f.send(reply);
        wire::Error refused;
        refused.code = CALIPER_NET_ERR_BAD_REQUEST;
        refused.in_reply_to = CALIPER_NET_MSG_CONTROL;
        refused.request_id = request;
        if (section) {
            reply.status = CALIPER_NET_STATUS_OK;
            reply.result = Json::object();
            reply.result.set("eval_id", "0123456789abcdef0123456789abcdef");
            f.send(reply);
        }
        f.send(refused);
        // Fill the receiver's ordinary kMaxReplies queue before its first drain.
        reply.status = CALIPER_NET_STATUS_QUEUED;
        reply.result = Json();
        for (uint32_t i = 1; i <= 256; ++i) {
            reply.request_id = request + i;
            f.send(reply);
        }
        return 0;
    });
    REQUIRE(producer.fence(1));
    CHECK(watch->terminal.load() == (section ? 1 : -1));
    controls.update(source.get(), 1);
    const auto done = controls.interpret("run.eval", Json::object(), request);
    if (section) {
        REQUIRE(done.find("pending"));
        CHECK_FALSE(done.find("pending")->as_bool());
        CHECK(*done.find("result")->find("eval_id") == *params.find("eval_id"));
    } else {
        REQUIRE(done.find("error"));
        CHECK(done.find("error")->find("code")->as_string() == CALIPER_NET_ERR_BAD_REQUEST);
    }
    CHECK(source->take_control_replies().empty());
    const auto connection = source->control_connection();
    producer.call([&](FakeProducer& f) {
        f.send(wire::Views{});
        f.replace_views(f.views);
        return 0;
    });
    expect(Signal::Pending);
    expect(Signal::Open);
    CHECK(source->control_connection() != connection);
}

TEST_CASE("live/net: read-only connection without WELCOME control still sends run.eval") {
    std::string no_gpu;
    CaliperCore* core = net_core(64, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer producer;
    producer.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERPRETATION};
    producer.welcome_control = false;
    producer.script31 = true;
    producer.defer_controls = true;
    producer.start();
    REQUIRE(caliper_core_live_attach_url(core, producer.url().c_str()) == 1);
    auto* controls = caliper_live_controls(core);
    REQUIRE(controls != nullptr);
    REQUIRE(poll_until(core, [&] { return controls->have(); }));
    CHECK_FALSE(controls->access().allowed);

    Json params = Json::object();
    Json shape = Json::array();
    shape.push(1);
    Json chunks = Json::array();
    chunks.push("AACAPw==");  // little-endian float32 1.0f
    params.set("shape", shape);
    params.set("data_b64", chunks);

    const auto queued = controls->interpret("run.eval", params, 0);
    REQUIRE_FALSE(queued.find("error"));
    REQUIRE(queued.find("request_id"));
    const auto request = static_cast<uint32_t>(queued.find("request_id")->as_double());
    REQUIRE(poll_until(core, [&] {
        return producer.call([&](FakeProducer& f) {
            return !f.controls_in.empty() && f.controls_in.back().request_id == request;
        });
    }));
    const std::string sent_method = producer.call([&](FakeProducer& f) {
        return f.controls_in.back().interpretation.find("method")->as_string();
    });
    CHECK(sent_method == "run.eval");
    guard.close();
}

TEST_CASE("live/net: compact CONTROLS retains session intervention points and clears them on session change") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};

    FakeProducer p;
    p.minor = CALIPER_NET_MINOR_3_2;
    p.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERVENTIONS};
    p.welcome_control = true;
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    caliper_live::Source* src = caliper_live_stream(core);
    REQUIRE(src != nullptr);
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));

    auto make_point = [](const char* name) {
        Json pt = Json::object();
        pt.set("point", name);
        pt.set("module", name);
        pt.set("kind", "module");
        return pt;
    };
    auto make_active = [](const char* name, uint64_t since) {
        Json act = Json::object();
        act.set("point", name);
        act.set("op", "ablate");
        act.set("state", "active");
        act.set("since_step", since);
        return act;
    };

    // 1. Full CONTROLS with 2 points.
    p.call([&](FakeProducer& f) {
        wire::Controls c;
        c.run = Json::object();
        c.run.set("state", CALIPER_NET_RUN_RUNNING);
        c.run.set("step", uint64_t(1));
        c.params = Json::array();
        c.actions = Json::array();
        c.interventions = Json::object();
        Json pts = Json::array();
        pts.push(make_point("conv1"));
        pts.push(make_point("fc1"));
        c.interventions.set("points", pts);
        c.interventions.set("active", Json::array());
        f.send(c);
        return 0;
    });
    caliper_live::Controls st;
    REQUIRE(poll_until(core, [&] { return src->controls(&st) && st.step == 1; }));
    REQUIRE(st.interventions.is_object());
    REQUIRE(st.interventions.find("points") != nullptr);
    CHECK(st.interventions.find("points")->size() == 2);

    // 2. Compact CONTROLS omitting points retains prior points and updates active/step.
    p.call([&](FakeProducer& f) {
        wire::Controls c;
        c.run = Json::object();
        c.run.set("state", CALIPER_NET_RUN_RUNNING);
        c.run.set("step", uint64_t(2));
        c.params = Json::array();
        c.actions = Json::array();
        c.interventions = Json::object();
        Json act = Json::array();
        act.push(make_active("conv1", 2));
        c.interventions.set("active", act);
        f.send(c);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return src->controls(&st) && st.step == 2; }));
    REQUIRE(st.interventions.is_object());
    REQUIRE(st.interventions.find("points") != nullptr);
    CHECK(st.interventions.find("points")->size() == 2);
    CHECK(st.interventions.find("points")->at(0).find("point")->as_string() == "conv1");
    REQUIRE(st.interventions.find("active") != nullptr);
    CHECK(st.interventions.find("active")->size() == 1);

    // 3. Explicit empty points replaces retained points.
    p.call([&](FakeProducer& f) {
        wire::Controls c;
        c.run = Json::object();
        c.run.set("state", CALIPER_NET_RUN_RUNNING);
        c.run.set("step", uint64_t(3));
        c.params = Json::array();
        c.actions = Json::array();
        c.interventions = Json::object();
        c.interventions.set("points", Json::array());
        c.interventions.set("active", Json::array());
        f.send(c);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return src->controls(&st) && st.step == 3; }));
    REQUIRE(st.interventions.is_object());
    REQUIRE(st.interventions.find("points") != nullptr);
    CHECK(st.interventions.find("points")->size() == 0);

    // 4. Populate points again, reconnect to the same session ID, and verify no UI flicker and no stale points.
    p.call([&](FakeProducer& f) {
        wire::Controls c;
        c.run = Json::object();
        c.run.set("state", CALIPER_NET_RUN_RUNNING);
        c.run.set("step", uint64_t(4));
        c.params = Json::array();
        c.actions = Json::array();
        c.interventions = Json::object();
        Json pts = Json::array();
        pts.push(make_point("conv1"));
        c.interventions.set("points", pts);
        c.interventions.set("active", Json::array());
        f.send(c);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return src->controls(&st) && st.step == 4; }));
    REQUIRE(st.interventions.find("points")->size() == 1);

    p.call([](FakeProducer& f) {
        f.close(CALIPER_NET_CLOSE_GOING_AWAY);
        return 0;
    });
    REQUIRE(poll_until(core, [&] {
        return p.call([](FakeProducer& f) { return f.hellos == 2 && f.sub_of.size() == 5; }) &&
               status(core).client_alive == 1;
    }));
    // Before the first post-reconnect CONTROLS arrives, controls remain visible without UI flicker.
    REQUIRE(src->controls(&st));
    REQUIRE(st.interventions.is_object());
    REQUIRE(st.interventions.find("points") != nullptr);
    CHECK(st.interventions.find("points")->size() == 1);

    // If the first post-reconnect CONTROLS omits points, it must not inherit pre-disconnect points.
    p.call([&](FakeProducer& f) {
        wire::Controls c;
        c.run = Json::object();
        c.run.set("state", CALIPER_NET_RUN_RUNNING);
        c.run.set("step", uint64_t(5));
        c.params = Json::array();
        c.actions = Json::array();
        c.interventions = Json::object();
        c.interventions.set("active", Json::array());
        f.send(c);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return src->controls(&st) && st.step == 5; }));
    REQUIRE(st.interventions.is_object());
    REQUIRE(st.interventions.find("points") != nullptr);
    CHECK(st.interventions.find("points")->size() == 0);

    // 5. Repopulate points, then switch sessions via VIEWS: stale points must not carry over.
    p.call([&](FakeProducer& f) {
        wire::Controls c;
        c.run = Json::object();
        c.run.set("state", CALIPER_NET_RUN_RUNNING);
        c.run.set("step", uint64_t(6));
        c.params = Json::array();
        c.actions = Json::array();
        c.interventions = Json::object();
        Json pts = Json::array();
        pts.push(make_point("conv1"));
        c.interventions.set("points", pts);
        c.interventions.set("active", Json::array());
        f.send(c);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return src->controls(&st) && st.step == 6; }));
    REQUIRE(st.interventions.find("points")->size() == 1);

    p.call([&](FakeProducer& f) {
        wire::Views next;
        next.session = "clp-test-next";
        next.views = f.views;
        f.send(next);
        wire::Controls c;
        c.run = Json::object();
        c.run.set("state", CALIPER_NET_RUN_RUNNING);
        c.run.set("step", uint64_t(1));
        c.params = Json::array();
        c.actions = Json::array();
        c.interventions = Json::object();
        c.interventions.set("active", Json::array());
        f.send(c);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return src->controls(&st) && st.step == 1 && st.interventions.is_object(); }));
    REQUIRE(st.interventions.find("points") != nullptr);
    CHECK(st.interventions.find("points")->size() == 0);
    guard.close();
}

TEST_CASE("live/net: NetSender coalescing compact CONTROLS onto unsent full CONTROLS preserves points") {
    const std::string token = "sender_coalesce_token-0123456789";
    caliper_net::NetSender sender(
        0, token, "", R"({"id":"clp-sender-coalesce","script":"train.py","pid":123,"start_unix_ms":1763200000000})",
        R"({"name":"caliper","version":"0"})", {}, 4, 1024, 5000, 30000, 60000);
    sender.enable_controls(true);
    sender.enable_programs(false, true);

    Json views = Json::array();
    {
        Json heat = Json::object();
        heat.set("id", 1);
        heat.set("name", "heat");
        heat.set("kind", (int)CALIPER_NET_KIND_HEATMAP);
        Json src = Json::object();
        src.set("name", "w");
        src.set("dtype", "f32");
        Json dims = Json::array();
        for (const char* d : {"rows", "cols"}) {
            Json e = Json::object();
            e.set("name", d);
            e.set("size", 256);
            dims.push(e);
        }
        src.set("dims", dims);
        Json sources = Json::array();
        sources.push(src);
        heat.set("sources", sources);
        views.push(heat);
    }
    sender.set_views_json(views);

    const std::string url =
        "ws://127.0.0.1:" + std::to_string(sender.port()) + "/v3/stream?token=" + token;

    struct TestViewer {
        caliper_net::Client client;
        bool open = false;
        std::vector<wire::Message> inbox;
        void poll() {
            for (auto& e : client.poll(0)) {
                if (e.type == caliper_net::Event::Type::Open) {
                    open = true;
                } else if (e.type == caliper_net::Event::Type::Message) {
                    wire::Message m;
                    if (wire::decode(e.data.data(), e.data.size(), &m).ok()) inbox.push_back(std::move(m));
                }
            }
        }
        void send(const wire::Message& m) {
            std::vector<uint8_t> b;
            REQUIRE(wire::encode(m, &b));
            client.send(b.data(), b.size());
        }
        size_t count_views() const {
            size_t n = 0;
            for (const auto& m : inbox)
                if (std::holds_alternative<wire::Views>(m)) ++n;
            return n;
        }
        const wire::ControlReply* find_reply(uint32_t rid) const {
            for (const auto& m : inbox)
                if (const auto* r = std::get_if<wire::ControlReply>(&m); r && r->request_id == rid) return r;
            return nullptr;
        }
    };

    auto connect_viewer = [&](TestViewer& tv) {
        std::string err;
        REQUIRE_MESSAGE(tv.client.connect(url, &err), err);
        REQUIRE(wait_until([&] {
            tv.poll();
            return tv.open;
        }));
        wire::Hello hello;
        hello.role = CALIPER_NET_ROLE_VIEWER;
        hello.capabilities = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERVENTIONS};
        tv.send(hello);
        REQUIRE(wait_until([&] {
            tv.poll();
            return tv.count_views() >= 1;
        }));
    };

    // Connect slow before probe so slow_conn < probe_conn; NetSender::loop pumps slow before probe.
    TestViewer slow, probe;
    std::vector<caliper_net::ConnId> attached;
    auto drain_attached = [&] {
        for (auto& c : sender.wait_control(0))
            if (c.kind == "attached") attached.push_back(c.conn);
    };
    connect_viewer(slow);
    REQUIRE(wait_until([&] {
        drain_attached();
        return attached.size() == 1;
    }));
    const caliper_net::ConnId slow_conn = attached[0];

    connect_viewer(probe);
    REQUIRE(wait_until([&] {
        drain_attached();
        return attached.size() == 2;
    }));
    const caliper_net::ConnId probe_conn = attached[1];
    REQUIRE(slow_conn < probe_conn);

    uint32_t fence_id = 0;
    auto probe_fence = [&] {
        wire::ControlReply rep;
        rep.request_id = ++fence_id;
        rep.op = CALIPER_NET_OP_PAUSE;
        rep.status = CALIPER_NET_STATUS_OK;
        REQUIRE(sender.send_message(probe_conn, rep));
        REQUIRE(wait_until([&] {
            probe.poll();
            return probe.find_reply(fence_id) != nullptr;
        }));
    };

    // Stop polling slow and fill its socket queue past kRoom (64 KiB) with 256 KiB snapshots.
    REQUIRE(sender.sub_open_json(slow_conn, 1, "heat", CALIPER_NET_KIND_HEATMAP, 1, Json::object(), 1e9, 0));
    auto make_snap = [](uint64_t seq) {
        auto s = std::make_shared<caliper_net::NetSender::Snap>();
        s->view = "heat";
        s->seq = seq;
        s->stamp_ns = seq;
        s->kind = CALIPER_NET_KIND_HEATMAP;
        s->flags = CALIPER_NET_SNAP_AUTO_VMIN | CALIPER_NET_SNAP_AUTO_VMAX;
        s->stats = {0.0, 0.0};
        s->dtype = CALIPER_NET_DTYPE_F32;
        s->shape = {256, 256};
        s->data.assign(256u * 256u * 4u, 0u);
        return s;
    };
    for (uint64_t seq = 1; seq <= 256; ++seq) {
        sender.publish_snap(1, make_snap(seq));
        probe_fence();
        if (sender.data_pending()) break;
    }
    REQUIRE(sender.data_pending());

    auto make_point = [](const char* name) {
        Json pt = Json::object();
        pt.set("point", name);
        pt.set("module", name);
        pt.set("kind", "module");
        return pt;
    };
    auto encode_controls = [](const wire::Controls& c) {
        std::vector<uint8_t> b;
        REQUIRE(wire::encode(wire::Message(c), &b));
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    };

    // Queue a full CONTROLS via send_after_views, then coalesce a compact CONTROLS via send before drain.
    sender.set_views_json(views);
    wire::Controls full;
    full.run = Json::object();
    full.run.set("state", CALIPER_NET_RUN_RUNNING);
    full.run.set("step", uint64_t(10));
    full.params = Json::array();
    full.actions = Json::array();
    full.interventions = Json::object();
    Json pts = Json::array();
    pts.push(make_point("conv1"));
    pts.push(make_point("fc1"));
    full.interventions.set("points", pts);
    full.interventions.set("active", Json::array());
    const std::string full_frame = encode_controls(full);

    wire::Controls compact;
    compact.run = Json::object();
    compact.run.set("state", CALIPER_NET_RUN_RUNNING);
    compact.run.set("step", uint64_t(11));
    compact.params = Json::array();
    compact.actions = Json::array();
    compact.interventions = Json::object();
    Json act = Json::array();
    Json active_item = Json::object();
    active_item.set("point", "conv1");
    active_item.set("op", "ablate");
    active_item.set("state", "active");
    active_item.set("since_step", uint64_t(11));
    act.push(active_item);
    compact.interventions.set("active", act);
    const std::string compact_frame = encode_controls(compact);

    REQUIRE(sender.send_after_views(slow_conn, full_frame));
    probe_fence();
    REQUIRE(sender.queued(slow_conn) == 1);

    REQUIRE(sender.send(slow_conn, compact_frame));
    probe_fence();
    CHECK(sender.queued(slow_conn) == 1);
    CHECK(sender.control_bytes(slow_conn) > compact_frame.size());

    // Stop streaming snapshots and drain slow; it must receive the merged step-11 CONTROLS with points.
    sender.sub_close(slow_conn, 1);
    const size_t views_before = slow.count_views();
    REQUIRE(wait_until([&] {
        slow.poll();
        for (const auto& m : slow.inbox)
            if (const auto* c = std::get_if<wire::Controls>(&m))
                if (const Json* st = c->run.find("step"); st && st->as_double() == 11.0) return true;
        return false;
    }, 15000));

    std::vector<const wire::Controls*> controls_seen;
    size_t views_seen = 0;
    size_t views2_idx = slow.inbox.size();
    size_t ctl11_idx = slow.inbox.size();
    for (size_t i = 0; i < slow.inbox.size(); ++i) {
        if (std::holds_alternative<wire::Views>(slow.inbox[i])) {
            ++views_seen;
            if (views_seen == views_before + 1) views2_idx = i;
        } else if (const auto* c = std::get_if<wire::Controls>(&slow.inbox[i])) {
            controls_seen.push_back(c);
            if (const Json* st = c->run.find("step"); st && st->as_double() == 11.0) ctl11_idx = i;
        }
    }
    REQUIRE(views2_idx < slow.inbox.size());
    REQUIRE(ctl11_idx < slow.inbox.size());
    CHECK(views2_idx < ctl11_idx);
    REQUIRE(controls_seen.size() == 1);
    REQUIRE(controls_seen[0]->interventions.is_object());
    REQUIRE(controls_seen[0]->interventions.find("points") != nullptr);
    REQUIRE(controls_seen[0]->interventions.find("points")->size() == 2);
    CHECK(controls_seen[0]->interventions.find("points")->at(0).find("point")->as_string() == "conv1");
    CHECK(controls_seen[0]->interventions.find("points")->at(1).find("point")->as_string() == "fc1");
    REQUIRE(controls_seen[0]->interventions.find("active") != nullptr);
    CHECK(controls_seen[0]->interventions.find("active")->size() == 1);

    // Once drained, a standalone compact CONTROLS stays compact without points.
    REQUIRE(wait_until([&] {
        slow.poll();
        return sender.queued(slow_conn) == 0;
    }));
    compact.run.set("step", uint64_t(12));
    REQUIRE(sender.send(slow_conn, encode_controls(compact)));
    REQUIRE(wait_until([&] {
        slow.poll();
        for (const auto& m : slow.inbox)
            if (const auto* c = std::get_if<wire::Controls>(&m))
                if (const Json* st = c->run.find("step"); st && st->as_double() == 12.0) return true;
        return false;
    }));
    const wire::Controls* ctl12 = nullptr;
    for (const auto& m : slow.inbox)
        if (const auto* c = std::get_if<wire::Controls>(&m))
            if (const Json* st = c->run.find("step"); st && st->as_double() == 12.0) ctl12 = c;
    REQUIRE(ctl12 != nullptr);
    REQUIRE(ctl12->interventions.is_object());
    CHECK(ctl12->interventions.find("points") == nullptr);
    sender.close();
}
