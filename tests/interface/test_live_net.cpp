// The connection of the native viewer of wire protocol v3 (runtime/live/live_net_source.h) in one process:
// attachment by URL, refusals, the end of a run, a lost link and the text of the log. A fake producer on its
// own thread answers an offscreen embed core. GPU cases skip without a device (../support/gpu_skip.h).
#include "../support/gpu_skip.h"
#include "../support/live_host_frame.h"
#include "../support/live_net_core.h"
#include "../support/live_net_producer.h"

#include "compute/live/live_source.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws_client.h"
#include "protocol/net/ws_server.h"
#include "runtime/embed/core_lifecycle.h"
#include "runtime/embed/embed_core.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_net_source.h"

#include <caliper/embed.h>
#include <caliper/live.h>
#include <caliper/live_views.h>
#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace live_net_test;
namespace wire = caliper_net::wire;
using caliper_net::Json;

TEST_CASE("live/net: refusals and bad links fail the attach with the reason") {
    std::string no_gpu;
    CaliperCore* core = net_core(64, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.start();
    const std::string port = std::to_string(p.port());
    auto refused = [&](const std::string& url) {
        CAPTURE(url);
        const int ok = caliper_core_live_attach_url(core, url.c_str());
        const std::string why = caliper_core_last_error(core);
        if (ok) caliper_core_live_detach(core);
        return ok ? std::string() : why;
    };
    std::string why = refused("ws://127.0.0.1:" + port + "/v3/stream?token=wrong-token-0123456789abc");
    CHECK(why.find("403") != std::string::npos);
    CHECK(why.find("wrong-token") == std::string::npos);   // the token is never repeated
    // Nothing listens on a port the producer's server gave back.
    uint16_t dead = 0;
    {
        caliper_net::Server s;
        std::string err;
        REQUIRE(s.listen(0, &err));
        dead = s.port();
    }
    why = refused("ws://127.0.0.1:" + std::to_string(dead) + "/v3/stream?token=" + p.token);
    CHECK(why.find("cannot connect") != std::string::npos);
    CHECK(why.find("Connection refused") != std::string::npos);
    CHECK(why.find(p.token) == std::string::npos);
    why = refused("ws://192.168.1.2:" + port + "/v3/stream?token=" + p.token);
    CHECK(why.find("loopback") != std::string::npos);
    why = refused("ws://127.0.0.1:" + port + "/v3/stream?token=short");
    CHECK(why.find("token") != std::string::npos);
    // What the app's attach pane and caliper-viewer print for a bad link
    // (caliper_core_last_error) never repeats its token.
    for (const std::string bad : {std::string("ws:///v3/stream?token="), std::string("ws://127.0.0.1:99999/v3/stream?token="),
                                  "ftp://127.0.0.1:" + port + "/v3/stream?token=", std::string("ws://[::1]:9/v3/stream?token=")}) {
        why = refused(bad + p.token);
        CHECK_FALSE(why.empty());
        CHECK(why.find(p.token) == std::string::npos);
    }
    CHECK(caliper_core_live_attach_url(core, nullptr) == 0);
    CHECK(caliper_core_live_poll(core) == -1);   // nothing attached

    // The page link that caliper.serve() prints attaches as well.
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, ("http://127.0.0.1:" + port + "/?token=" + p.token).c_str()) == 1,
                    caliper_core_last_error(core));
    CHECK(poll_until(core, [&] { return status(core).views == 5; }));   // listed from the first poll
    caliper_core_live_detach(core);
    // Detaching says goodbye before it closes.
    REQUIRE(poll_until(core, [&] {
        return p.call([](FakeProducer& f) { return f.byes.size() == 1 && f.conn == 0; });
    }));
    CHECK(p.call([](FakeProducer& f) { return f.byes[0]; }) == CALIPER_NET_BYE_NORMAL);

    // A named session is attached with ATTACH when the server does not attach by itself.
    p.call([](FakeProducer& f) {
        f.auto_attach = false;
        return 0;
    });
    REQUIRE_MESSAGE(caliper_core_live_attach_url(
                        core, (p.url() + "&session=" + p.id.id).c_str()) == 1, caliper_core_last_error(core));
    CHECK(status(core).pending == 0);
    CHECK(status(core).session == p.id.id);
    CHECK(poll_until(core, [&] { return status(core).views == 5; }));
    guard.close();
}

TEST_CASE("live/net: stream diagnostics keep private link data out of the core log") {
    std::string no_gpu;
    LogLines log;
    FakeProducer p;
    p.auto_attach = false;
    CaliperCore* core = net_core(640, 480, &no_gpu, &log);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};

    SUBCASE("a malformed upgrade reports the local cause and endpoint") {
        p.malformed_upgrade = true;
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 0);
        const std::string why = caliper_core_last_error(core);
        CHECK(why.find(p.url().substr(0, p.url().find('?')) + ": malformed upgrade response") != std::string::npos);
        CHECK(log.has(why));
    }
    SUBCASE("the connection drops after HELLO without a close frame") {
        p.drop_on_hello = true;
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 0);
        const std::string why = caliper_core_last_error(core);
        CHECK(why.find("without a close frame") != std::string::npos);
        CHECK(why.find("the server closed") == std::string::npos);
        CHECK(log.has(why));
    }
    SUBCASE("a local WELCOME timeout survives an incomplete peer close") {
        // Destruction also releases the producer if an assertion fails.
        std::promise<void> release_peer;
        p.allow_welcome = [release = release_peer.get_future().share()] {
            release.wait();
            return false;
        };
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 1);
        do {
            caliper_core_live_poll(core);
            std::this_thread::yield();
        } while (status(core).client_alive);

        CHECK(log.has("The peer did not complete the handshake."));
        CHECK(log.has("WebSocket close code 1006"));
        CHECK(log.has("the peer did not complete the close"));
        release_peer.set_value();
    }
    SUBCASE("the peer quotes the request target before attachment") {
        p.close_on_hello = "refused /v3/stream?token=" + p.token;
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 0);
        CHECK(caliper_live_stream(core) == nullptr);
        const std::string why = caliper_core_last_error(core);
        CHECK(why.find("code 1008") != std::string::npos);
        CHECK(why.find("the server closed") != std::string::npos);
        CHECK(why.find("without a close frame") == std::string::npos);
        CHECK(why.find(p.token) == std::string::npos);
        CHECK(log.has(why));
    }
    SUBCASE("a peer close reason that resembles a socket error stays private") {
        p.close_on_hello = "recv: synthetic peer text";
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 0);
        const std::string why = caliper_core_last_error(core);
        CHECK(why.find("code 1008") != std::string::npos);
        CHECK(why.find("the server closed") != std::string::npos);
        CHECK(why.find("without a close frame") == std::string::npos);
        CHECK(why.find("synthetic peer text") == std::string::npos);
        CHECK_FALSE(log.has("synthetic peer text"));
    }
    SUBCASE("control results retain literal query markers while the App filters its log") {
        p.auto_attach = true;
        p.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERPRETATION};
        p.welcome_control = true;
        p.script31 = true;
        p.defer_controls = true;
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 1);
        auto* rc = caliper_live_controls(core);
        REQUIRE(rc != nullptr);
        REQUIRE(poll_until(core, [&] { return rc->have(); }));
        REQUIRE(rc->pause());
        REQUIRE(rc->step(1));
        REQUIRE(rc->run("save"));
        const auto queued = rc->interpret("trace.status", Json::object(), 0);
        REQUIRE(queued.find("request_id"));
        const auto request = uint32_t(queued.find("request_id")->as_double());
        REQUIRE(wait_until([&] { return p.call([](FakeProducer& f) { return f.controls_in.size() == 4; }); }));
        const std::string saved = "saved the example with the literal ?token=";
        const auto error = Json::object_of({{"code", "missing&token="}, {"message", "expected the label ?token="}});
        p.call([&](FakeProducer& f) {
            wire::ControlReply pause;
            pause.request_id = f.controls_in[0].request_id;
            pause.op = CALIPER_NET_OP_PAUSE;
            pause.status = CALIPER_NET_STATUS_ERROR;
            pause.error = Json::object();
            pause.error.set("code", CALIPER_NET_ERR_FORBIDDEN);
            pause.error.set("message", "cannot pause " + f.url());
            f.send(pause);

            wire::Error step;
            step.in_reply_to = CALIPER_NET_MSG_CONTROL;
            step.request_id = f.controls_in[1].request_id;
            step.code = f.token;
            step.message = "cannot step " + f.url();
            f.send(step);

            wire::ControlReply trace;
            trace.request_id = f.controls_in[3].request_id;
            trace.op = CALIPER_NET_OP_INTERPRET;
            trace.status = CALIPER_NET_STATUS_ERROR;
            trace.error = error;
            f.send(trace);

            wire::ControlReply save;
            save.request_id = f.controls_in[2].request_id;
            save.op = CALIPER_NET_OP_RUN;
            save.status = CALIPER_NET_STATUS_OK;
            save.message = saved;
            f.send(save);
        });
        REQUIRE(poll_until(core, [&] { return rc->action_result("save") != nullptr; }));
        CHECK(rc->counts().refused == 2);
        CHECK(rc->notice().text == "step: " + p.token + ": cannot step " + p.url());
        CHECK_FALSE(rc->action_result("save")->error);
        CHECK(rc->action_result("save")->text == saved);
        const auto result = rc->interpret("trace.status", Json::object(), request);
        REQUIRE(result.find("error"));
        CHECK(*result.find("error") == error);

        const auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
        REQUIRE(net != nullptr);
        auto lines = rc->take_log();
        CHECK(std::count(lines.begin(), lines.end(), "refused pause: forbidden: cannot pause " + p.url()) == 1);
        CHECK(std::count(lines.begin(), lines.end(), "refused " + rc->notice().text) == 1);
        CHECK(std::count(lines.begin(), lines.end(), "save: " + saved) == 1);
        for (auto& line : lines) line = net->display_text(line, "control update (private)");
        CHECK(std::count(lines.begin(), lines.end(), "control update (private)") == 3);
        for (const auto& line : lines) {
            CHECK(line.find(p.token) == std::string::npos);
            CHECK(line.find("?token=") == std::string::npos);
        }
    }
    SUBCASE("selection details and program refusals retain literal query markers") {
        p.auto_attach = true;
        p.welcome_caps = {CALIPER_NET_CAP_SELECTION, CALIPER_NET_CAP_PROGRAMS};
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 1);
        auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
        auto* rc = caliper_live_controls(core);
        REQUIRE(net != nullptr);
        REQUIRE(rc != nullptr);
        wire::Error refusal;
        refusal.in_reply_to = CALIPER_NET_MSG_PROGRAM;
        refusal.request_id = 1;
        refusal.code = "unknown&token=";
        refusal.message = "unknown label ?token=";
        p.call([&](FakeProducer& f) {
            f.send(refusal);
            wire::Selection selection;
            selection.space = "samples";
            selection.items.push(1);
            selection.details_error = "no details for the label ?token=";
            f.send(selection);
        });
        REQUIRE(poll_until(core, [&] { return rc->details() != nullptr; }));
        CHECK(rc->details()->details_error == "no details for the label ?token=");
        const auto answers = net->take_program_answers();
        REQUIRE(answers.size() == 1);
        CHECK(answers.front().request_id == refusal.request_id);
        CHECK(answers.front().error_code == refusal.code);
        CHECK(answers.front().error_message == refusal.message);
    }
    SUBCASE("text controls keep their values while the App omits private log text") {
        p.auto_attach = true;
        p.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_TEXT_PARAMS};
        p.welcome_control = true;
        p.defer_controls = true;
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 1);
        auto* rc = caliper_live_controls(core);
        REQUIRE(rc != nullptr);
        const std::string current = "run-" + p.token;
        const std::string pending = "next&token=another-synthetic-marker";
        p.call([&](FakeProducer& f) {
            wire::Controls c;
            c.run.set("state", CALIPER_NET_RUN_RUNNING);
            Json param = Json::object();
            param.set("name", "prompt");
            param.set("type", CALIPER_NET_PARAM_TEXT);
            param.set("value", current);
            param.set("pending", pending);
            c.params.push(param);
            param.set("name", "caption");
            param.set("value", "ordinary text");
            param.set("pending", "next caption");
            c.params.push(param);
            f.send(c);
        });
        REQUIRE(poll_until(core, [&] { return rc->have(); }));
        REQUIRE(rc->state().params.size() == 2);
        CHECK(rc->state().params.front().value == Json(current));
        CHECK(rc->state().params.front().pending == Json(pending));
        REQUIRE(rc->set("prompt", Json("new text")));
        REQUIRE(rc->set("caption", Json("new caption")));
        REQUIRE(wait_until([&] { return p.call([](FakeProducer& f) { return f.controls_in.size() == 2; }); }));
        p.call([](FakeProducer& f) {
            for (const auto& request : f.controls_in) {
                wire::ControlReply reply;
                reply.request_id = request.request_id;
                reply.op = request.op;
                reply.status = CALIPER_NET_STATUS_OK;
                reply.value = request.name == "prompt" ? Json(f.url()) : request.value;
                f.send(reply);
            }
        });
        REQUIRE(poll_until(core, [&] { return rc->counts().replies == 2; }));
        CHECK(rc->shown_value(rc->state().params.front()) == Json(p.url()));

        const auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
        REQUIRE(net != nullptr);
        auto lines = rc->take_log();
        for (auto& line : lines) line = net->display_text(line, "control update (private)");
        CHECK(std::count(lines.begin(), lines.end(), "control update (private)") == 3);
        CHECK(std::count(lines.begin(), lines.end(), "param caption = ordinary text") == 1);
        CHECK(std::count(lines.begin(), lines.end(), "param caption pending next caption") == 1);
        CHECK(std::count(lines.begin(), lines.end(), "set caption = new caption") == 1);
        for (const auto& line : lines) {
            CHECK(line.find(p.token) == std::string::npos);
            CHECK(line.find("token=") == std::string::npos);
        }
    }
    SUBCASE("the requested session is absent and the server quotes it in an error") {
        const std::string missing = "private-missing-run";
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, (p.url() + "&session=" + missing).c_str()) == 1);
        REQUIRE(poll_until(core, [&] { return log.has("the server does not have the requested session"); }));
        CHECK(status(core).pending == 1);
        wire::Error e;
        e.in_reply_to = CALIPER_NET_MSG_ATTACH;
        e.code = CALIPER_NET_ERR_UNKNOWN_SESSION;
        e.message = "no session '" + missing + "'";
        p.call([&](FakeProducer& f) { f.send(e); });
        REQUIRE(poll_until(core, [&] { return log.has(CALIPER_NET_ERR_UNKNOWN_SESSION); }));
        e.code = missing;   // Even the code can contain peer text.
        p.call([&](FakeProducer& f) { f.send(e); });
        REQUIRE(poll_until(core, [&] { return log.has("the server reported a stream error"); }));
        CHECK_FALSE(log.has(missing));
    }
    SUBCASE("the name of a view contains the token") {
        const std::string name = "view-" + p.token;
        add_host_view(core, name);   // the core refuses the scene and logs the reason
        p.auto_attach = true;
        p.views = Json::array();
        p.add_scene(name);
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 1);
        REQUIRE(poll_until(core, [&] {
            return std::string(view_status(core, name).error).find("taken") != std::string::npos;
        }));
        CHECK(log.has("live: message (private)"));
    }
    SUBCASE("session status and display names through Detach") {
        std::string logged_id, app_name;
        SUBCASE("the selected session ID contains the token") {
            p.id.id = "run-" + p.token + "-1";
            p.id.script = p.id.id + ".py";
            logged_id = app_name = p.url().substr(0, p.url().find('?'));
        }
        SUBCASE("ordinary session and script names stay visible") {
            logged_id = p.id.id;
            app_name = p.id.script;
        }
        // Only an ATTACH with the exact ID makes this producer send VIEWS.
        p.views = Json::array();
        p.start();
        REQUIRE(caliper_core_live_attach_url(core, (p.url() + "&session=" + p.id.id).c_str()) == 1);
        REQUIRE(poll_until(core, [&] { return !status(core).pending; }));
        const auto st = status(core);
        CHECK(st.session == p.id.id);
        CHECK(st.script == p.id.script);

        const auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
        REQUIRE(net != nullptr);
        CHECK(net->display_text(st.script, st.session) == app_name);
        CHECK(net->display_text("", st.session) == logged_id);
        CHECK(log.has("attached to the stream of session '" + logged_id + "'"));

        // The API detach is silent. Draw the status controls on the offscreen
        // canvas and press Detach to exercise the core's detach log.
        core->canvas_mode = caliper_host::HostRenderer::CANVAS_WINDOW;
        caliper_core_frame(core);
        auto* window = ImGui::FindWindowByName("live###caliper.live.status");
        REQUIRE(window != nullptr);
        ImGui::ActivateItemByID(window->GetID("Detach"));
        caliper_core_frame(core);
        core->canvas_mode = caliper_host::HostRenderer::CANVAS_OFFSCREEN;
        CHECK(status(core).session == p.id.id);
        REQUIRE(caliper_core_live_poll(core) == -1);
        CHECK(status(core).attached == 0);
        CHECK(std::string(status(core).session).empty());
        CHECK(log.has("detached from session '" + logged_id + "'"));
    }
    CHECK_FALSE(log.has(p.token));
    CHECK_FALSE(log.has("?token="));
}

TEST_CASE("live/net: round-trip time uses matching replies on the current connection") {
    std::string no_gpu;
    CaliperCore* core = net_core(64, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.answer_pings = false;
    p.start();
    auto first_ping = p.next_ping(1);
    REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 1);
    const auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
    REQUIRE(net != nullptr);
    while (!p.call([](FakeProducer& f) { return f.sub_of.count("loss") != 0; })) {
        REQUIRE(caliper_core_live_poll(core) >= 0);
        REQUIRE(status(core).client_alive);
        caliper_core_frame(core);
        std::this_thread::yield();
    }
    const auto first_reply = first_ping.get();
    REQUIRE(first_reply.has_value());
    const uint32_t first = *first_reply;
    CHECK_FALSE(caliper_live_rtt_ms(core).has_value());

    p.call([&](FakeProducer& f) {
        f.send(wire::Pong{first + 1});
        const float value = 1.0f;
        f.series.push_back(value);
        wire::Series series;
        series.sub = f.sub_of.at("loss");
        series.view = "loss";
        series.total = 1;
        series.stamp_ns = 1000;   // A producer clock with a different origin.
        series.values = wire::Section::make("values", CALIPER_NET_DTYPE_F32, {1}, &value, sizeof value);
        f.send(series);
    });
    REQUIRE(p.fence(1));
    caliper_core_live_poll(core);
    caliper_core_frame(core);
    CHECK(view_status(core, "loss").updates == 1);
    CHECK_FALSE(caliper_live_rtt_ms(core).has_value());
    CHECK(view_info(core, "loss").updates == 1);
    CHECK(view_info(core, "loss").stamp_ns == 0);
    CHECK(view_info(core, "loss").latency_ms == 0.0);
    CHECK(view_status(core, "loss").latency_ms_last == 0.0);
    const auto st = status(core);
    CHECK(st.latency_samples == 0);
    CHECK(st.latency_ms_median == 0.0);
    CHECK(st.latency_ms_p95 == 0.0);
    CHECK(st.latency_ms_max == 0.0);
    CHECK(caliper_core_live_window_latencies(core, nullptr, nullptr, 0) == 0);

    p.call([&](FakeProducer& f) { f.send(wire::Pong{first}); });
    REQUIRE(p.fence(1));
    const auto sample = caliper_live_rtt_ms(core);
    REQUIRE(sample.has_value());
    p.call([&](FakeProducer& f) { f.send(wire::Pong{first}); });
    REQUIRE(p.fence(1));
    CHECK(caliper_live_rtt_ms(core) == sample);

    auto reconnected_ping = p.next_ping(2);
    REQUIRE(p.call([](FakeProducer& f) {
        if (!f.conn) return false;
        f.close(CALIPER_NET_CLOSE_GOING_AWAY);
        return true;
    }));
    // The peer can settle the wait once it sees the second request. Until
    // then, the viewer may report the deliberate close or a new failure.
    const std::string expected_close = "disconnected (code " + std::to_string(CALIPER_NET_CLOSE_GOING_AWAY) +
                                       "); reconnecting";
    while (reconnected_ping.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        REQUIRE(caliper_core_live_poll(core) >= 0);
        const std::string problem = net->problem();
        REQUIRE_MESSAGE((problem.empty() || problem == expected_close), problem);
        std::this_thread::yield();
    }
    const auto next_reply = reconnected_ping.get();
    REQUIRE(next_reply.has_value());
    const uint32_t next = *next_reply;
    CHECK(next != first);
    CHECK_FALSE(caliper_live_rtt_ms(core).has_value());
    p.call([&](FakeProducer& f) { f.send(wire::Pong{first}); });
    REQUIRE(p.fence(2));
    CHECK_FALSE(caliper_live_rtt_ms(core).has_value());
    p.call([&](FakeProducer& f) { f.send(wire::Pong{next}); });
    REQUIRE(p.fence(2));
    CHECK(caliper_live_rtt_ms(core).has_value());
    caliper_core_live_detach(core);
    CHECK_FALSE(caliper_live_rtt_ms(core).has_value());
}

TEST_CASE("live/net: a complete run end needs a goodbye and its matching close") {
    FakeProducer peer;
    std::promise<void> views, exited;
    std::string no_gpu;
    // The offscreen canvas only needs to hold the fake producer's heatmap.
    constexpr int width = 8, height = 4;
    CoreGuard guard{net_core(width, height, &no_gpu)};
    auto* core = guard.core;
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    // Wait for the receiver thread to finish its reconnect decision.
    core->live_retention = std::make_shared<caliper_live::Retention>();
    core->live_retention->session = [&](const auto&, auto, const auto&) {
        exited.set_value_at_thread_exit();
        views.set_value();
    };
    peer.start();
    REQUIRE(caliper_core_live_attach_url(core, peer.url().c_str()) == 1);
    views.get_future().get();
    REQUIRE(peer.fence(1));  // The subscriptions precede the PONG.
    const auto* net = dynamic_cast<const caliper_live::NetSource*>(caliper_live_stream(core));
    REQUIRE(net);
    REQUIRE(net->attachment_state() == caliper_live::NetSource::AttachmentState::attached);

    const auto heat = ramp(width, height, 1.0f);
    const std::vector<float> loss{1.0f, 0.5f};
    peer.call([&](FakeProducer& f) {
        // Refuse any further upgrade. Even a viewer that reconnects must exit.
        f.token.clear();
        f.heatmap(heat, height, width, CALIPER_NET_COLORMAP_VIRIDIS, 0.0, 1.0, CALIPER_NET_SNAP_RAW);
        f.append(loss);
    });
    bool completed = false;
    SUBCASE("the producer finishes") {
        completed = true;
        peer.call([](FakeProducer& f) {
            f.send(wire::Bye{CALIPER_NET_BYE_NORMAL, "finished"});
            f.close(CALIPER_NET_CLOSE_NORMAL);
        });
    }
    SUBCASE("a stop ends the run") {
        completed = true;
        peer.call([](FakeProducer& f) {
            f.send(wire::Bye{CALIPER_NET_BYE_CANCELLED, "stopped"});
            f.close(CALIPER_NET_CLOSE_GOING_AWAY);
        });
    }
    SUBCASE("a fault ends the run") {
        completed = true;
        peer.call([](FakeProducer& f) {
            f.send(wire::Bye{CALIPER_NET_BYE_ERROR, "failed"});
            f.close(CALIPER_NET_CLOSE_GOING_AWAY);
        });
    }
    SUBCASE("code 1000 without a goodbye") {
        peer.call([](FakeProducer& f) { f.close(CALIPER_NET_CLOSE_NORMAL); });
    }
    SUBCASE("a replacement also uses code 1000") {
        peer.call([](FakeProducer& f) {
            f.send(wire::Bye{CALIPER_NET_BYE_REPLACED, "replaced"});
            f.close(CALIPER_NET_CLOSE_NORMAL);
        });
    }
    SUBCASE("the producer crashes before or after its goodbye") {
        SUBCASE("no goodbye") {}
        SUBCASE("normal goodbye without a close frame") {
            peer.call([](FakeProducer& f) { f.send(wire::Bye{CALIPER_NET_BYE_NORMAL, "finished"}); });
        }
        REQUIRE(peer.fence(1));  // Deliver all data before the socket loss (1006).
        peer.restart_after_crash();
    }
    exited.get_future().get();
    // Only an incomplete end needs a second connection.
    CHECK(peer.call([](FakeProducer& f) { return f.attempts(); }) == (completed ? 1 : 2));
    if (completed) {
        CHECK(net->problem().empty());
        CHECK(net->attachment_state() == caliper_live::NetSource::AttachmentState::ended);
        REQUIRE(caliper_core_live_poll(core) >= 0);
        caliper_core_frame(core);
        CHECK(status(core).attached);
        CHECK_FALSE(status(core).client_alive);
        CHECK(values(core, "loss") == loss);
        CHECK(readback(core, "heat", width, height) ==
              map_ref(heat, width, height, CALIPER_NET_COLORMAP_VIRIDIS, 0.0f, 1.0f));
    }
}

TEST_CASE("live/net: after a dropped connection the stream reconnects; views and the series continue") {
    std::string no_gpu;
    CaliperCore* core = net_core(64, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));
    const std::vector<float> first = {1, 2, 3, 4, 5};
    p.call([&](FakeProducer& f) {
        f.append(first);
        f.heatmap(ramp(8, 4, 1.0f), 4, 8, 0, 0.0, 1.0, CALIPER_NET_SNAP_RAW);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return values(core, "loss").size() == 5 && view_status(core, "heat").updates == 1; }));

    // The connection drops without a goodbye; the producer keeps appending.
    p.call([](FakeProducer& f) {
        f.close(CALIPER_NET_CLOSE_GOING_AWAY);
        f.series.insert(f.series.end(), {6, 7, 8});
        return 0;
    });
    // The viewer is without a producer only until it connects again (its first wait is 250 ms), thus
    // a slow frame can miss that state. The second HELLO is the lasting proof of the new connection.
    REQUIRE(poll_until(core, [&] {
        return p.call([](FakeProducer& f) { return f.hellos == 2 && f.sub_of.size() == 5; }) &&
               status(core).client_alive == 1;
    }));
    // The backfill of the new subscription overlaps what the view holds and adds what it missed.
    REQUIRE(poll_until(core, [&] { return values(core, "loss").size() == 8; }));
    CHECK(values(core, "loss") == std::vector<float>{1, 2, 3, 4, 5, 6, 7, 8});
    // Same session: the views kept their identity (no rebuild) and update again.
    CHECK(status(core).views == 5);
    CHECK(caliper_core_live_view_count(core) == 2);   // the two that received data
    p.call([&](FakeProducer& f) {
        f.heatmap(ramp(8, 4, 0.5f), 4, 8, 0, 0.0, 1.0, CALIPER_NET_SNAP_RAW);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 2; }));
    CHECK(view_info(core, "heat").creates == 1);
    CHECK(readback(core, "heat", 8, 4) == map_ref(ramp(8, 4, 0.5f), 8, 4, 0, 0.0f, 1.0f));
    guard.close();
}

TEST_CASE("live/net: a bad frame closes with the decoder's code, a bad message is answered with ERROR") {
    std::string no_gpu;
    LogLines log;
    CaliperCore* core = net_core(64, 64, &no_gpu, &log);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));

    // A snapshot without its data section: well formed, invalid -> ERROR bad_request.
    p.call([](FakeProducer& f) {
        Json meta = Json::object();
        meta.set("sub", f.sub_of.at("heat"));
        meta.set("view", "heat");
        meta.set("seq", 1);
        meta.set("stamp_ns", 1);
        meta.set("kind", 1);
        meta.set("data_view", Json::object());
        std::vector<uint8_t> b;
        wire::encode_frame(CALIPER_NET_MSG_SNAPSHOT, meta, {}, &b);
        f.send_raw(b);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.errors.size(); }) == 1; }));
    CHECK(p.call([](FakeProducer& f) { return f.errors[0]; }) == CALIPER_NET_ERR_BAD_REQUEST);
    CHECK(status(core).client_alive == 1);   // the connection stays

    // A frame with another major version: the viewer closes with 4001 and
    // does not come back (the server speaks another protocol).
    p.call([](FakeProducer& f) {
        std::vector<uint8_t> b;
        wire::encode(wire::Ping{1}, &b);
        b[4] = 4;
        f.send_raw(b);
        return 0;
    });
    REQUIRE(poll_until(core, [&] {
        return p.call([](FakeProducer& f) { return !f.closes.empty(); });
    }));
    CHECK(p.call([](FakeProducer& f) { return f.closes.back(); }) == CALIPER_NET_CLOSE_UNSUPPORTED_MAJOR);
    REQUIRE(poll_until(core, [&] { return status(core).client_alive == 0; }));
    // The source gave up for good: it says why, and its thread then ends
    // without another attempt, whatever its back-off.
    REQUIRE(poll_until(core, [&] { return log.has("live: the server speaks another major version of the protocol"); }));
    const auto* net = dynamic_cast<const caliper_live::NetSource*>(caliper_live_stream(core));
    REQUIRE(net);
    CHECK(net->attachment_state() == caliper_live::NetSource::AttachmentState::ended);
    CHECK(p.call([](FakeProducer& f) { return f.hellos; }) == 1);   // no reconnect

    // A text message closes with 1003.
    caliper_core_live_detach(core);
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    p.call([](FakeProducer& f) {
        f.send_raw({'h', 'i'}, /*binary=*/false);
        return 0;
    });
    REQUIRE(poll_until(core, [&] {
        return p.call([](FakeProducer& f) { return f.closes.size() >= 2; });
    }));
    CHECK(p.call([](FakeProducer& f) { return f.closes.back(); }) == CALIPER_NET_CLOSE_UNSUPPORTED_DATA);
    guard.close();
}

TEST_CASE("live/app: Attachment::attach_url through a hosted core, as the Caliper app attaches") {
    caliper_host::core_create_ui_context();
    std::unique_ptr<caliper_host::HostRenderer> renderer = caliper_host::make_metal_renderer();
    const bool ok = !caliper_test::force_no_gpu() && renderer &&
                    renderer->canvas_init(nullptr, caliper_host::HostRenderer::CANVAS_OFFSCREEN, 320, 240);
    caliper_host::services_set_renderer(renderer.get());
    struct Cleanup {
        std::unique_ptr<caliper_host::HostRenderer>& r;
        ~Cleanup() {
            caliper_host::services_set_renderer(nullptr);
            if (r) r->canvas_shutdown();
            r.reset();
            caliper_host::core_destroy_ui_context();
        }
    } cleanup{renderer};
    if (!ok) CALIPER_SKIP_NO_GPU("no Metal device for the host's offscreen canvas");

    FakeProducer p;
    p.start();
    caliper_live::Attachment a;
    std::string err;
    CHECK_FALSE(a.attach_url(renderer.get(), "ws://127.0.0.1:" + std::to_string(p.port()) +
                                                 "/v3/stream?token=wrong-token-0123456789abc", &err));
    CHECK(err.find("403") != std::string::npos);
    CHECK_FALSE(a.attached());
    REQUIRE_MESSAGE(a.attach_url(renderer.get(), p.url(), &err), err);
    CHECK(a.status().attached);
    CHECK(a.status().session == "clp-test-4242");
    CHECK(a.status().script == "fake_train.py");
    p.call([&](FakeProducer& f) {
        f.append({3.0f, 2.0f, 1.0f});
        return 0;
    });
    bool got = false;
    for (int i = 0; i < 2000 && !got; ++i) {
        a.poll();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        io.DisplaySize = ImVec2(320.0f, 240.0f);
        io.DeltaTime = 1.0f / 60.0f;
        renderer->canvas_new_frame();
        a.draw(0.0f, 0.0f, 320.0f, 240.0f, 1.0f);
        renderer->canvas_render();
        got = values(a.core(), "loss") == std::vector<float>{3.0f, 2.0f, 1.0f};
        if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(got);
    CHECK(a.status().views == 5);
    a.detach();
    CHECK_FALSE(a.attached());
}

TEST_CASE("live/net: a lost link cannot publish an exit while the producer reconnects") {
    HostFrame host;
    if (!host.ok) CALIPER_SKIP_NO_GPU("no Metal device for the offscreen canvas");
    using Event = caliper_live::Attachment::Event;
    std::promise<void> hello, resume, exited;
    auto retention = std::make_shared<caliper_live::Retention>();
    retention->session = [&, first = true](const auto&, auto, const auto&) mutable {
        if (first) exited.set_value_at_thread_exit();
        first = false;
    };
    FakeProducer peer;
    peer.start();
    caliper_live::Attachment a;
    a.set_retention(retention);
    std::string error;
    REQUIRE_MESSAGE(a.attach_url(host.renderer.get(), peer.url(), &error), error);
    REQUIRE(peer.fence(1));
    peer.call([](FakeProducer& f) { f.append({1.0f, 2.0f}); });
    REQUIRE(peer.fence(1));
    a.poll();
    const std::vector<float> first{1.0f, 2.0f};
    REQUIRE(values(a.core(), "loss") == first);
    REQUIRE(a.take_events() == std::vector<Event>{Event::Attached});

    peer.call([&](FakeProducer& f) {
        f.allow_welcome = [&] {
            hello.set_value();
            resume.get_future().get();
            return true;
        };
        f.close(CALIPER_NET_CLOSE_GOING_AWAY);
    });
    hello.get_future().get();
    a.poll();
    CHECK_FALSE(a.status().alive);
    CHECK(values(a.core(), "loss") == first);
    CHECK(a.take_events().empty());
    resume.set_value();
    REQUIRE(peer.fence(2));
    a.poll();
    CHECK(a.status().alive);
    CHECK(a.take_events().empty());

    peer.call([](FakeProducer& f) {
        f.send(wire::Bye{CALIPER_NET_BYE_NORMAL, "finished"});
        f.close(CALIPER_NET_CLOSE_NORMAL);
    });
    exited.get_future().get();
    a.poll();
    a.poll();
    CHECK(a.take_events() == std::vector<Event>{Event::Ended});
}

TEST_CASE("live/net: after the process of its producer ends, the stream does not connect to the next listener on the port") {
    HostFrame host;
    if (!host.ok) CALIPER_SKIP_NO_GPU("no Metal device for the offscreen canvas");
    using Event = caliper_live::Attachment::Event;
    FakeProducer p;
    p.start();
    std::atomic<bool> runs{true};
    const auto producer_runs = [&] { return runs.load(); };
    caliper_live::Attachment a;
    std::string error;
    REQUIRE_MESSAGE(a.attach_url(host.renderer.get(), p.url(), &error, producer_runs), error);
    REQUIRE(p.fence(1));
    p.call([](FakeProducer& f) { f.append({1.0f, 2.0f}); });
    REQUIRE(p.fence(1));
    a.poll();
    CHECK(a.take_events() == std::vector<Event>{Event::Attached});

    // The process ends without a goodbye, and another process listens on its port.
    runs = false;
    p.restart_after_crash();
    std::vector<Event> events;
    while (events.empty()) {   // each pass is a frame of the app
        std::this_thread::yield();
        a.poll();
        events = a.take_events();
    }
    CHECK(events == std::vector<Event>{Event::Ended});
    CHECK_FALSE(a.status().alive);
    CHECK(values(a.core(), "loss") == std::vector<float>{1.0f, 2.0f});   // the last frames stay
    a.detach();
    CHECK_FALSE(a.attach_url(host.renderer.get(), p.url(), &error, producer_runs));
    CHECK(error == "the process of the script has ended");

    // Both network threads have ended. The listener takes the connections in their order, thus an earlier one would
    // count before this one.
    caliper_net::Client next;
    REQUIRE_MESSAGE(next.connect(p.url(), &error), error);
    std::vector<caliper_net::Event> opened;
    while (opened.empty()) opened = next.poll(-1);
    CHECK(opened.front().type == caliper_net::Event::Type::Open);
    CHECK(p.call([](FakeProducer& f) { return f.attempts(); }) == 2);
}
