// The Alive host on a real network stream: a restart of the hub, and the newest step of the run in both bars.
#include "support/gpu_skip.h"
#include "support/live_net_core.h"
#include "support/live_net_producer.h"

#include "app/alive/alive_host.h"
#include "protocol/net/wire.h"
#include "runtime/embed/core_lifecycle.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_net_source.h"
#include "runtime/loading/loading_run.h"

#include <caliper/embed.h>
#include <caliper/live.h>
#include <doctest/doctest.h>

#include <future>
#include <memory>
#include <optional>
#include <string>

using namespace live_net_test;
namespace wire = caliper_net::wire;

TEST_CASE("live/net: an orderly hub restart waits for a new producer") {
    using NetAttachment = caliper_live::NetSource::AttachmentState;
    using Route = caliper_alive::ConnectionRouteState;
    std::string no_gpu;
    CoreGuard guard{net_core(64, 64, &no_gpu)};
    auto* core = guard.core;
    if (!core) CALIPER_SKIP_NO_GPU("no offscreen canvas: " << no_gpu);
    FakeProducer producer;
    caliper_alive::AliveHost host;
    caliper_alive::AliveHostFrameInput in;
    in.live_url = producer.url();
    auto sample = [&] {
        caliper_core_live_poll(core);
        const auto st = status(core);
        in.attached = st.attached != 0;
        in.live_pending = st.pending != 0;
        in.producer_alive = st.client_alive != 0;
        in.live_session = st.session ? st.session : "";
        in.read_network_attachment(core);
        host.sync(in);
        host.show(in);
    };

    auto first_hello = std::make_shared<std::promise<void>>();
    auto first_answer = first_hello->get_future();
    producer.hello_answered = first_hello;
    producer.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, in.live_url.c_str()) == 1, caliper_core_last_error(core));
    first_answer.get();
    REQUIRE(producer.fence(1));
    sample();
    REQUIRE(in.net_attachment == NetAttachment::attached);
    CHECK(host.connection().state == Route::live);

    producer.call([](FakeProducer& peer) { peer.send(wire::Bye{CALIPER_NET_BYE_SHUTDOWN, "hub shutdown"}); });
    REQUIRE(producer.fence(1));
    sample();
    // The hub can restart. Its goodbye says nothing about the producer.
    CHECK(in.net_attachment == NetAttachment::attached);
    CHECK(host.connection().state == Route::live);

    auto announced = std::make_shared<std::promise<void>>();
    auto welcome = announced->get_future();
    producer.call([&](FakeProducer& peer) {
        peer.empty_hub = true;
        peer.hello_answered = announced;
        peer.close(CALIPER_NET_CLOSE_GOING_AWAY);
    });
    welcome.get();
    REQUIRE(producer.fence(2));
    sample();
    CHECK_FALSE(in.live_pending);
    CHECK_FALSE(in.producer_alive);
    CHECK(in.net_problem == "the server holds no live session yet");
    CHECK(in.net_attachment == NetAttachment::reconnecting);
    CHECK(host.heartbeat().run_state == "disconnected");
    CHECK(host.connection().state == Route::reconnecting);

    producer.call([](FakeProducer& peer) {
        peer.id.id = "clp-test-replacement";
        wire::Sessions sessions;
        sessions.sessions.push(wire::SessionInfo{peer.id, CALIPER_NET_SESSION_LIVE, peer.views.size()}.to_json());
        peer.send(sessions);
        peer.replace_views(peer.views);
    });
    REQUIRE(producer.fence(2));
    sample();
    CHECK(in.live_session == "clp-test-replacement");
    CHECK(in.net_attachment == NetAttachment::attached);
    CHECK(host.connection().state == Route::live);

    producer.call([](FakeProducer& peer) {
        wire::Sessions sessions;
        sessions.sessions.push(wire::SessionInfo{peer.id, CALIPER_NET_SESSION_ENDED, peer.views.size()}.to_json());
        peer.send(sessions);
    });
    REQUIRE(producer.fence(2));
    sample();
    CHECK(in.net_attachment == NetAttachment::ended);
    CHECK(host.heartbeat().run_state == "finished");
    CHECK(host.connection().state == Route::ended);
}

TEST_CASE("live/net: the run bar and the status bar show the newest step of the run") {
    // A running script reports its step at most one time each second. In one frame of a live run, the run bar showed
    // step 85 beside a loss of step 96, and the status bar showed step 96 (#445).
    struct OffscreenHost {
        std::unique_ptr<caliper_host::HostRenderer> renderer;
        std::string why;
        bool ok = false;
        OffscreenHost() {
            caliper_host::core_create_ui_context();
            renderer = caliper_host::core_select_renderer(&why);
            ok = renderer && renderer->canvas_init(nullptr, caliper_host::HostRenderer::CANVAS_OFFSCREEN, 64, 64);
            caliper_host::services_set_renderer(renderer.get());
        }
        ~OffscreenHost() {
            caliper_host::services_set_renderer(nullptr);
            if (renderer) renderer->canvas_shutdown();
            renderer.reset();
            caliper_host::core_destroy_ui_context();
        }
    } offscreen;
    if (!offscreen.ok) CALIPER_SKIP_NO_GPU("no offscreen canvas: " << offscreen.why);

    FakeProducer producer;
    producer.script31 = true;
    producer.list_timelines();   // a value has a step stamp only on a listed timeline
    producer.run_step = 85;
    producer.hello_answered = std::make_shared<std::promise<void>>();
    auto hello = producer.hello_answered->get_future();
    producer.start();
    caliper_live::Attachment attachment;
    std::string err;
    REQUIRE_MESSAGE(attachment.attach_url(offscreen.renderer.get(), producer.url(), &err), err);
    hello.get();
    REQUIRE(producer.fence(1));

    // The control report of the script, as the session reads it.
    struct Script final : caliper_builder::RunControl {
        const caliper_live::Attachment& attachment;
        explicit Script(const caliper_live::Attachment& a) : attachment(a) {}
        caliper_builder::RunState state() override {
            caliper_builder::RunState st;
            const auto& controls = attachment.controls()->state();
            st.attached = true;
            st.state = controls.run_state;
            if (controls.has_step) st.step = static_cast<std::int64_t>(controls.step);
            return st;
        }
        caliper_builder::Error set_param(const std::string&, const nlohmann::json&) override { return {}; }
        caliper_builder::Error run_action(const std::string&) override { return {}; }
        caliper_builder::Error pause(caliper_builder::RunPauseOp, std::int64_t) override { return {}; }
    } script(attachment);

    using caliper_host::LoadingRun;
    caliper_alive::AliveHost host;
    caliper_alive::AliveHostFrameInput in;
    in.live = &attachment;
    in.live_url = producer.url();
    const auto status_bar = [&] {
        in.live_step = LoadingRun::step();
        in.live_rate = LoadingRun::rate();
        in.read_network_attachment(attachment.core());
        host.sync(in);
        host.show(in);
        return host.heartbeat().has_step ? std::optional(host.heartbeat().step) : std::nullopt;
    };
    int connection = 1;
    caliper_host::StepRate rate;
    const auto check_step = [&](std::int64_t step) {
        CAPTURE(step);
        REQUIRE(producer.fence(connection));
        attachment.poll();
        const LoadingRun frame(&script, attachment, true, true, {}, {}, &rate);
        const auto* run_bar = LoadingRun::readout();
        REQUIRE(run_bar);
        CHECK(run_bar->step == step);
        CHECK(status_bar() == step);
        CHECK(run_bar->rate == host.heartbeat().rate);
        if (run_bar->loss) CHECK(run_bar->loss->step <= run_bar->step);
        return run_bar->loss ? run_bar->loss->step : std::nullopt;
    };
    CHECK_FALSE(check_step(85));   // the report alone, before the first data

    // Data of a newer step arrives before the next report.
    producer.call([](FakeProducer& f) { f.append({0.5f}, {96}); });
    CHECK(check_step(96) == 96);
    REQUIRE(host.heartbeat().rate);   // of the two steps that arrived
    {
        // The page can show a run that failed before it was attached. The status bar still describes the attached run.
        const LoadingRun frame(&script, attachment, true, true, "failed", "No data folder.");
        CHECK_FALSE(LoadingRun::readout()->step);
        CHECK(status_bar() == 96);
    }
    {
        // A new attachment to the same run gets the data that the script kept, and its report still has step 85 (#477).
        attachment.detach();
        const LoadingRun frame(&script, attachment, true, true);
        CHECK_FALSE(status_bar());
    }
    auto again = std::make_shared<std::promise<void>>();
    auto second_hello = again->get_future();
    producer.call([&](FakeProducer& f) { f.hello_answered = again; });
    REQUIRE_MESSAGE(attachment.attach_url(offscreen.renderer.get(), producer.url(), &err), err);
    second_hello.get();
    connection = 2;
    REQUIRE(producer.fence(connection));   // the subscriptions precede the PONG, and the kept data follows them
    CHECK(check_step(96) == 96);

    // The next report is newer than the data.
    const auto report = [&](std::int64_t step, const char* state) {
        producer.call([&](FakeProducer& f) {
            f.run_step = step;
            f.run_state = state;
            f.send_controls();
        });
    };
    report(97, CALIPER_NET_RUN_PAUSED);
    CHECK(check_step(97) == 96);
    // The final step of a run can have no data.
    report(400, CALIPER_NET_RUN_FINISHED);
    CHECK(check_step(400) == 96);
    CHECK(host.heartbeat().run_state == "finished");
}
