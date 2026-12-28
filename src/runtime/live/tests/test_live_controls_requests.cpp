// The interpretation requests of RunControls on a scripted source: replies, errors and the lanes of run.eval.
#include "../../../../tests/support/scripted_source.h"

#include "compute/live/live_source.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/net/sha1.h"
#include "runtime/live/live_controls.h"

#include <doctest/doctest.h>

#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace live_net_test;
using caliper_net::Json;

TEST_CASE("live/controls: interpretation final replies survive late queued and duplicate replies") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    for (const bool refused : {false, true}) {
        auto result = controls.interpret("feature.dictionary", Json::object(), 0);
        REQUIRE(result.find("request_id"));
        const auto request = static_cast<uint32_t>(result.find("request_id")->as_double());
        source.reply(request, refused ? "error" : "ok", Json(), refused ? "interpret.missing_dictionary" : "");
        source.replies.back().result = Json::object();
        source.replies.back().result.set("metadata", "fixture");
        controls.update(&source, 1);
        const auto final = controls.interpret("feature.dictionary", Json::object(), request).dump();
        source.reply(request, "queued");
        source.reply(request, refused ? "ok" : "error", Json(), "interpret.closed");
        controls.update(&source, 2);
        CHECK(controls.interpret("feature.dictionary", Json::object(), request).dump() == final);
        if (refused) {
            CHECK(controls.interpret("feature.dictionary", Json::object(), request)
                      .find("error")->find("code")->as_string() == "interpret.missing_dictionary");
        } else {
            CHECK_FALSE(controls.interpret("feature.dictionary", Json::object(), request).find("pending")->as_bool());
        }
    }
}

TEST_CASE("live/controls: malformed interpretation text never reaches the source") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    std::string multibyte;
    for (unsigned i = 0; i < 2048; ++i) multibyte += "\xc3\xa9";
    for (const auto& prompt : {std::string("a\0b", 3), multibyte + "\xc3\xa9", std::string("\xc3\x28", 2)}) {
        Json params = Json::object();
        params.set("prompt", prompt);
        const auto result = controls.interpret("trace.run", params, 0);
        REQUIRE(result.find("error"));
        CHECK(result.find("error")->find("code")->as_string() == "command.invalid_args");
        CHECK(result.find("error")->find("message")->as_string().size() <= CALIPER_NET_TEXT_MAX);
        CHECK(source.sent.empty());
    }
    Json params = Json::object(); params.set("prompt", multibyte);
    CHECK(controls.interpret("trace.run", params, 0).find("request_id"));
    CHECK(source.sent.size() == 1);
}

TEST_CASE("live/controls: send failures retain a bounded transport error") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    source.send_failure = "The connection is closed.";
    SUBCASE("queue refusal") { source.send_failure = "Too many controls wait to be sent."; }
    SUBCASE("long UTF-8 reason") { source.send_failure = std::string(1023, 'x') + "\xc3\xa9"; }
    const auto result = controls.interpret("trace.status", Json::object(), 0);
    REQUIRE(result.find("error"));
    CHECK(result.find("error")->find("code")->as_string() == "interpret.refused");
    const auto& reason = result.find("error")->find("message")->as_string();
    CHECK_FALSE(reason.empty());
    CHECK(reason.size() <= CALIPER_NET_TEXT_MAX);
    CHECK(caliper_net::valid_utf8(reason.data(), reason.size()));
    CHECK(source.sent.empty());
}

TEST_CASE("live/controls: interpretation capability refusal preserves completed replies") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    const auto queued = controls.interpret("trace.status", Json::object(), 0);
    REQUIRE(queued.find("request_id"));
    const auto id = static_cast<uint32_t>(queued.find("request_id")->as_double());
    source.reply(id, "ok");
    source.replies.back().result = Json::object();
    controls.update(&source, 1);
    const auto completed = controls.interpret("trace.status", Json::object(), id);
    source.interpretation = false;
    const auto refused = controls.interpret("trace.status", Json::object(), 0);
    REQUIRE(refused.find("error"));
    CHECK(refused.find("error")->find("code")->as_string() == "interpret.unsupported");
    CHECK(source.sent.size() == 1);
    CHECK(controls.interpret("trace.status", Json::object(), id) == completed);
}

TEST_CASE("live/controls: protocol errors complete interpretation requests by ID") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    const auto result = controls.interpret("trace.status", Json::object(), 0);
    const auto id = static_cast<uint32_t>(result.find("request_id")->as_double());
    source.reply(id, "error", Json(), "bad_request");
    source.replies.back().op.clear(); // ERROR identifies CONTROL and request ID, without an operation.
    controls.update(&source, 1);
    const auto final = controls.interpret("trace.status", Json::object(), id);
    REQUIRE(final.find("error"));
    CHECK(final.find("error")->find("code")->as_string() == "bad_request");
    source.reply(id, "queued");
    controls.update(&source, 2);
    CHECK(controls.interpret("trace.status", Json::object(), id) == final);
}

TEST_CASE("live/controls: reply queries stay within their admitted method and run") {
    ScriptedSource source, other;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    Json params = Json::object(); params.set("prompt", "fixture");
    const auto queued = controls.interpret("trace.run", params, 0);
    const auto id = static_cast<uint32_t>(queued.find("request_id")->as_double());
    const auto code = [](const Json& result) { return result.find("error")->find("code")->as_string(); };
    CHECK(code(controls.interpret("trace.run", Json::object(), id + 1)) == "interpret.unknown_request");
    CHECK(code(controls.interpret("trace.validate", Json::object(), id)) == "interpret.unknown_request");
    CHECK(code(controls.interpret("trace.run", params, id)) == "command.invalid_args");
    CHECK(controls.interpret("trace.run", Json::object(), id).find("pending")->as_bool());
    CHECK(source.sent.size() == 1);
    SUBCASE("different source") { controls.update(&other, 1); }
    SUBCASE("new run on the same source") { ++source.started; controls.update(&source, 1); }
    SUBCASE("different session with the same start and process") { source.session = "other"; controls.update(&source, 1); }
    CHECK(code(controls.interpret("trace.run", Json::object(), id)) == "interpret.unknown_request");
    CHECK(source.sent.size() == 1);
    CHECK(other.sent.empty());
}

TEST_CASE("live/controls: completed replies require the same concrete session") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    const auto queued = controls.interpret("trace.status", Json::object(), 0);
    const auto id = static_cast<uint32_t>(queued.find("request_id")->as_double());
    source.reply(id, "ok");
    source.replies.back().result = Json::object();
    controls.update(&source, 1);
    const auto final = controls.interpret("trace.status", Json::object(), id);
    REQUIRE_FALSE(final.find("pending")->as_bool());
    controls.update(&source, 2);
    CHECK(controls.interpret("trace.status", Json::object(), id) == final);
    SUBCASE("session switch before update") { source.session = "other"; }
    SUBCASE("unknown session before update") { source.session.clear(); }
    SUBCASE("session switch after update") { source.session = "other"; controls.update(&source, 3); }
    const auto result = controls.interpret("trace.status", Json::object(), id);
    CHECK(result.find("error")->find("code")->as_string() == "interpret.unknown_request");
    CHECK(source.sent.size() == 1);
}

TEST_CASE("live/controls: only interpretation errors without IDs end queued interpretation requests") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    const auto finished = controls.interpret("trace.status", Json::object(), 0);
    const auto first = static_cast<uint32_t>(finished.find("request_id")->as_double());
    source.reply(first, "ok");
    source.replies.back().result = Json::object();
    controls.update(&source, 1);
    const auto final = controls.interpret("trace.status", Json::object(), first);
    const auto waiting = controls.interpret("trace.status", Json::object(), 0);
    const auto second = static_cast<uint32_t>(waiting.find("request_id")->as_double());
    const auto another = controls.interpret("feature.dictionary", Json::object(), 0);
    const auto third = static_cast<uint32_t>(another.find("request_id")->as_double());
    caliper_live::ControlReply error;
    error.status = CALIPER_NET_STATUS_ERROR;
    error.error_code = CALIPER_NET_ERR_BAD_REQUEST;
    error.error_message = "The producer decoder refused a message.";
    source.replies.push_back(error);
    controls.update(&source, 2);
    CHECK(controls.interpret("trace.status", Json::object(), first) == final);
    CHECK(controls.interpret("trace.status", Json::object(), second) == waiting);
    CHECK(controls.interpret("feature.dictionary", Json::object(), third) == another);
    error.op = CALIPER_NET_OP_INTERPRET;
    source.replies.push_back(error);
    controls.update(&source, 3);
    const auto result = controls.interpret("trace.status", Json::object(), second);
    REQUIRE(result.find("error"));
    CHECK(result.find("error")->find("code")->as_string() == CALIPER_NET_ERR_BAD_REQUEST);
    CHECK(controls.interpret("feature.dictionary", Json::object(), third) == result);
    source.reply(second, "queued");
    controls.update(&source, 3);
    CHECK(controls.interpret("trace.status", Json::object(), second) == result);
}

TEST_CASE("live/controls: session exit ends pending queries and retains final replies") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    const auto completed = controls.interpret("trace.status", Json::object(), 0);
    const auto first = static_cast<uint32_t>(completed.find("request_id")->as_double());
    const auto pending = controls.interpret("feature.dictionary", Json::object(), 0);
    const auto second = static_cast<uint32_t>(pending.find("request_id")->as_double());
    source.reply(first, "ok");
    source.replies.back().result = Json::object();
    source.alive = false;
    SUBCASE("frame update") { controls.update(&source, 1); }
    SUBCASE("direct query") {}
    const auto final = controls.interpret("trace.status", Json::object(), first);
    REQUIRE(final.find("pending"));
    CHECK_FALSE(final.find("pending")->as_bool());
    const auto closed = controls.interpret("feature.dictionary", Json::object(), second);
    REQUIRE(closed.find("error"));
    CHECK(closed.find("error")->find("code")->as_string() == CALIPER_NET_ERR_NOT_ATTACHED);
    CHECK(controls.interpret("trace.status", Json::object(), 0).find("error"));
    source.alive = true;
    source.reply(second, "queued");
    controls.update(&source, 2);
    CHECK(controls.interpret("feature.dictionary", Json::object(), second) == closed);
}

TEST_CASE("live/controls: run.eval coalesces rapid calls latest-wins without interpret.busy") {
    auto eval_params = [](float value) {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, 4);
        const uint8_t raw[4] = {uint8_t(bits & 0xffu), uint8_t((bits >> 8) & 0xffu),
                                uint8_t((bits >> 16) & 0xffu), uint8_t((bits >> 24) & 0xffu)};
        Json params = Json::object();
        Json shape = Json::array();
        shape.push(1);
        Json chunks = Json::array();
        chunks.push(caliper_net::base64_encode(raw, 4));
        params.set("shape", shape);
        params.set("data_b64", chunks);
        return params;
    };

    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);

    // First call dispatches immediately onto the wire.
    const Json p0 = eval_params(0.0f);
    const auto first = controls.interpret("run.eval", p0, 0);
    REQUIRE(first.find("request_id"));
    CHECK(first.find("pending")->as_bool());
    const auto wire_id_1 = static_cast<uint32_t>(first.find("request_id")->as_double());
    REQUIRE(source.sent.size() == 1);

    // A queued wire acknowledgement keeps request 1 in flight.
    source.reply(wire_id_1, CALIPER_NET_STATUS_QUEUED);
    controls.update(&source, 1);
    CHECK(source.sent.size() == 1);

    // 1,000 rapid frames coalesce into a single pending slot with zero extra wire frames and zero interpret.busy.
    uint32_t prev_alias = 0;
    uint32_t last_alias = 0;
    Json last_params;
    for (int i = 1; i <= 1000; ++i) {
        last_params = eval_params(static_cast<float>(i));
        const auto res = controls.interpret("run.eval", last_params, 0);
        REQUIRE_FALSE(res.find("error"));
        REQUIRE(res.find("request_id"));
        CHECK(res.find("pending")->as_bool());
        if (i == 999) prev_alias = static_cast<uint32_t>(res.find("request_id")->as_double());
        last_alias = static_cast<uint32_t>(res.find("request_id")->as_double());
    }
    CHECK(source.sent.size() == 1);
    // Polling the aliased IDs reports pending before wire_id_1 finishes.
    const auto polled_prev = controls.interpret("run.eval", Json::object(), prev_alias);
    REQUIRE(polled_prev.find("pending"));
    CHECK(polled_prev.find("pending")->as_bool());
    CHECK(static_cast<uint32_t>(polled_prev.find("request_id")->as_double()) == last_alias);
    // Wrong method cannot poll an eval alias.
    CHECK(controls.interpret("feature.dictionary", Json::object(), last_alias)
              .find("error")->find("code")->as_string() == "interpret.unknown_request");

    // Completing wire_id_1 immediately dispatches the latest pending payload (frame 1000) onto the wire.
    source.reply(wire_id_1, CALIPER_NET_STATUS_OK);
    source.replies.back().result = Json::object();
    source.replies.back().result.set("frame", 0);
    controls.update(&source, 2);
    REQUIRE(source.sent.size() == 2);
    CHECK(*source.sent.back().value.find("params") == last_params);

    const auto polled_after_dispatch = controls.interpret("run.eval", Json::object(), last_alias);
    REQUIRE(polled_after_dispatch.find("request_id"));
    CHECK(polled_after_dispatch.find("pending")->as_bool());
    const auto wire_id_2 = static_cast<uint32_t>(polled_after_dispatch.find("request_id")->as_double());
    CHECK(wire_id_2 != wire_id_1);
    CHECK(static_cast<uint32_t>(
              controls.interpret("run.eval", Json::object(), prev_alias).find("request_id")->as_double()) == wire_id_2);

    // Completing wire_id_2 resolves both the wire ID and aliased IDs with the latest result.
    source.reply(wire_id_2, CALIPER_NET_STATUS_OK);
    source.replies.back().result = Json::object();
    source.replies.back().result.set("frame", 1000);
    controls.update(&source, 3);
    const auto final_last = controls.interpret("run.eval", Json::object(), last_alias);
    REQUIRE_FALSE(final_last.find("error"));
    CHECK_FALSE(final_last.find("pending")->as_bool());
    CHECK(final_last.find("result")->find("frame")->as_double() == 1000.0);
    CHECK(controls.interpret("run.eval", Json::object(), prev_alias) == final_last);
    CHECK(controls.interpret("run.eval", Json::object(), wire_id_2) == final_last);

    // After wire_id_2 completes, the next run.eval dispatches immediately as frame 3.
    const auto next = controls.interpret("run.eval", eval_params(2000.0f), 0);
    REQUIRE_FALSE(next.find("error"));
    CHECK(source.sent.size() == 3);
}

TEST_CASE("live/controls: eval eviction prefers failed alias keys over completed wire entries") {
    auto eval_params = [](float value) {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, 4);
        const uint8_t raw[4] = {uint8_t(bits & 0xffu), uint8_t((bits >> 8) & 0xffu),
                                uint8_t((bits >> 16) & 0xffu), uint8_t((bits >> 24) & 0xffu)};
        Json params = Json::object();
        Json shape = Json::array();
        shape.push(1);
        Json chunks = Json::array();
        chunks.push(caliper_net::base64_encode(raw, 4));
        params.set("shape", shape);
        params.set("data_b64", chunks);
        return params;
    };

    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);

    // Trigger a failed pending eval so a >= 0x80000000u alias entry is stored alongside wire_id_1.
    const auto first = controls.interpret("run.eval", eval_params(1.0f), 0);
    const auto wire_id_1 = static_cast<uint32_t>(first.find("request_id")->as_double());
    const auto aliased = controls.interpret("run.eval", eval_params(2.0f), 0);
    const auto alias_id = static_cast<uint32_t>(aliased.find("request_id")->as_double());
    REQUIRE(alias_id >= 0x80000000u);

    source.send_failure = "temporary send failure";
    source.reply(wire_id_1, CALIPER_NET_STATUS_OK);
    source.replies.back().result = Json::object();
    source.replies.back().result.set("frame", 1);
    controls.update(&source, 1);
    REQUIRE(controls.interpret("run.eval", Json::object(), alias_id).find("error") != nullptr);

    // Fill the remaining 62 slots with completed wire entries (64 total: wire 1..63 + alias_id).
    source.send_failure.clear();
    for (int i = 0; i < 62; ++i) {
        const auto res = controls.interpret("feature.dictionary", Json::object(), 0);
        REQUIRE_FALSE(res.find("error"));
        const auto wid = static_cast<uint32_t>(res.find("request_id")->as_double());
        source.reply(wid, CALIPER_NET_STATUS_OK);
        source.replies.back().result = Json::object();
        controls.update(&source, static_cast<uint64_t>(2 + i));
    }

    // The 65th request must evict the failed alias entry (>= 0x80000000u) before wire_id_1.
    const auto extra = controls.interpret("run.eval", eval_params(3.0f), 0);
    REQUIRE_FALSE(extra.find("error"));
    CHECK(controls.interpret("run.eval", Json::object(), alias_id)
              .find("error")->find("code")->as_string() == "interpret.unknown_request");
    const auto kept = controls.interpret("run.eval", Json::object(), wire_id_1);
    REQUIRE_FALSE(kept.find("error"));
    CHECK(kept.find("result")->find("frame")->as_double() == 1.0);
}

TEST_CASE("live/controls: run.eval keeps one request in flight and one waiting for each key") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);

    // Two keys go on the wire at once: neither waits behind the other.
    const uint32_t a1 = request_of(controls.interpret("run.eval", eval_of(1, "scores", "a"), 0));
    const uint32_t b1 = request_of(controls.interpret("run.eval", eval_of(2, "scores", "b"), 0));
    REQUIRE(source.sent.size() == 2);
    CHECK(a1 == 1);
    CHECK(b1 == 2);

    // A newer request of key a replaces the waiting request of key a only.
    const auto waiting_a = controls.interpret("run.eval", eval_of(3, "scores", "a"), 0);
    CHECK(waiting_a.find("pending")->as_bool());
    const uint32_t a2 = request_of(waiting_a);
    const uint32_t b2 = request_of(controls.interpret("run.eval", eval_of(4, "scores", "b"), 0));
    const uint32_t a3 = request_of(controls.interpret("run.eval", eval_of(5, "scores", "a"), 0));
    CHECK(source.sent.size() == 2);
    CHECK(request_of(controls.interpret("run.eval", Json::object(), a2)) == a3);
    CHECK(request_of(controls.interpret("run.eval", Json::object(), b2)) == b2);

    // The reply of key b sends the waiting request of key b, and the reply of key a the newest of key a.
    finish(source, b1, 2);
    controls.update(&source, 1);
    REQUIRE(source.sent.size() == 3);
    CHECK(*source.sent.back().value.find("params") == eval_of(4, "scores", "b"));
    finish(source, a1, 1);
    controls.update(&source, 2);
    REQUIRE(source.sent.size() == 4);
    CHECK(*source.sent.back().value.find("params") == eval_of(5, "scores", "a"));

    // The alias of a replaced request resolves to the newer request of its own key, never to another key.
    CHECK(request_of(controls.interpret("run.eval", Json::object(), a2)) == 4);
    CHECK(request_of(controls.interpret("run.eval", Json::object(), a3)) == 4);
    CHECK(request_of(controls.interpret("run.eval", Json::object(), b2)) == 3);
    finish(source, 3, 40);
    finish(source, 4, 50);
    controls.update(&source, 3);
    for (const auto& [alias, frame] : {std::pair{a2, 50.0}, {a3, 50.0}, {b2, 40.0}}) {
        const auto done = controls.interpret("run.eval", Json::object(), alias);
        REQUIRE_FALSE(done.find("error"));
        CHECK_FALSE(done.find("pending")->as_bool());
        CHECK(done.find("result")->find("frame")->as_double() == frame);
    }
    // Each key is free again: its next request goes on the wire at once.
    request_of(controls.interpret("run.eval", eval_of(6, "scores", "b"), 0));
    CHECK(source.sent.size() == 5);
}

TEST_CASE("live/controls: full occlusion checks support and the deferred watch at dispatch") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    source.connection = 7;
    controls.update(&source, 0);
    const auto unsupported = controls.interpret("run.eval", full_request(), 0);
    REQUIRE(unsupported.find("error"));
    CHECK(unsupported.find("error")->find("code")->as_string() == "program.resources_unavailable");
    CHECK(unsupported.find("error")->find("message")->as_string() ==
          "This model cannot show live stroke evidence. Your drawing is still here.");
    REQUIRE(source.sent.empty());
    source.occlusion = true;
    auto previous = eval_of(1, "full", "stroke");
    previous.set("eval_id", std::string(32, 'b'));
    const auto first = request_of(controls.interpret("run.eval", previous, 0));
    const auto alias = request_of(controls.interpret("run.eval", full_request(), 0));
    REQUIRE(source.sent.size() == 1);
    SUBCASE("revoked worker") { source.evaluation->live = false; }
    SUBCASE("withdrawn capability") { source.occlusion = false; }
    SUBCASE("withdrawn interpretation support") { source.interpretation = false; source.occlusion = false; }
    SUBCASE("reconnected session with unchanged metadata") { ++source.connection; }
    SUBCASE("dispatch uses the actual control ID and retains the reply until poll") {
        finish(source, first, 1);
        controls.update(&source, 1);
        REQUIRE(source.sent.size() == 2);
        const auto id = source.sent.back().id;
        CHECK(id != alias);
        CHECK(request_of(controls.interpret("run.eval", Json::object(), alias)) == id);
        source.reply(id, CALIPER_NET_STATUS_QUEUED);
        controls.update(&source, 2);
        CHECK(source.evaluation->terminal.load() == 0);
        source.reply(id, CALIPER_NET_STATUS_ERROR, {}, CALIPER_NET_ERR_BAD_REQUEST);
        source.replies.back().op.clear();
        controls.update(&source, 3);
        CHECK(source.evaluation->terminal.load() == -1);
        for (std::size_t i = 0; i < caliper_live::kMaxInterpretations; ++i) {
            const auto other = request_of(controls.interpret("trace.status", Json::object(), 0));
            finish(source, other, 2);
            controls.update(&source, 4 + i);
        }
        const auto result = controls.interpret("run.eval", Json::object(), alias);
        REQUIRE(result.find("error"));
        CHECK(result.find("error")->find("code")->as_string() == CALIPER_NET_ERR_BAD_REQUEST);
        return;
    }
    finish(source, first, 1);
    source.replies.back().connection = 7;
    controls.update(&source, 1);
    CHECK(source.sent.size() == 1);
    const auto failed = controls.interpret("run.eval", Json::object(), alias);
    REQUIRE(failed.find("error"));
    if (!source.occlusion) CHECK(*failed.find("error") == *unsupported.find("error"));
    CHECK(source.evaluation->terminal.load() == -1);
}

TEST_CASE("live/controls: a retired display still drains its wire request before the next issue") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    source.occlusion = true;
    source.connection = 4;
    controls.update(&source, 0);
    const auto first = request_of(controls.interpret("run.eval", full_request(), 0));
    source.evaluation->live = false;
    auto next = full_request();
    next.set("eval_id", std::string(32, 'b'));
    source.evaluation = std::make_shared<EvaluationProbe>();
    const auto alias = request_of(controls.interpret("run.eval", next, 0));
    caliper_live::ControlReply stale;
    stale.connection = 3;
    stale.status = CALIPER_NET_STATUS_ERROR;
    stale.op = CALIPER_NET_OP_INTERPRET;
    source.replies.push_back(stale);
    source.reply(first, CALIPER_NET_STATUS_QUEUED);
    controls.update(&source, 1);
    CHECK(source.sent.size() == 1);
    finish(source, first, 1);
    controls.update(&source, 2);
    REQUIRE(source.sent.size() == 2);
    CHECK(*source.sent.back().value.find("params") == next);
    CHECK(request_of(controls.interpret("run.eval", Json::object(), alias)) == source.sent.back().id);
}

TEST_CASE("live/controls: an owned evaluation poll reports a refusal after acknowledgment") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);

    Json params = eval_of(1, "full", "canvas");
    params.set("eval_id", std::string(32, 'a'));
    const auto submitted = controls.interpret("run.eval", params, 0);
    const auto request = request_of(submitted);
    CHECK(submitted.find("pending")->as_bool());
    REQUIRE(source.sent.size() == 1);

    // A producer that accepts the transport request can still refuse its evaluation.
    source.reply(request, CALIPER_NET_STATUS_ERROR);
    source.replies.back().op = CALIPER_NET_OP_INTERPRET;
    source.replies.back().error_code = caliper_codes::kInterpretBadRequest;
    source.replies.back().error_message = "The producer does not support this evaluation format.";
    controls.update(&source, 1);
    const auto polled = controls.interpret("run.eval", Json::object(), request);
    REQUIRE(polled.find("error"));
    CHECK(polled.find("error")->find("code")->as_string() == caliper_codes::kInterpretBadRequest);
    CHECK(source.sent.size() == 1);

    Json evidence = eval_of(1, "scores", "evidence");
    evidence.set("eval_id", std::string(32, 'b'));
    evidence.set("parent_eval_id", std::string(32, 'a'));
    const auto scored = controls.interpret("run.eval", evidence, 0);
    REQUIRE_FALSE(scored.find("error"));
    CHECK(scored.find("pending")->as_bool());
    REQUIRE(source.sent.size() == 2);
    CHECK(*source.sent.back().value.find("params") == evidence);
}

TEST_CASE("live/controls: an unkeyed run.eval and a keyed run.eval do not replace each other") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);

    // Draw's full form, unkeyed, and a keyed scores request are in flight together.
    const uint32_t draw1 = request_of(controls.interpret("run.eval", eval_of(1), 0));
    const uint32_t scan1 = request_of(controls.interpret("run.eval", eval_of(2, "scores", "scan"), 0));
    REQUIRE(source.sent.size() == 2);
    const uint32_t draw2 = request_of(controls.interpret("run.eval", eval_of(3), 0));
    const uint32_t scan2 = request_of(controls.interpret("run.eval", eval_of(4, "scores", "scan"), 0));
    // Without a key, a scores request is the requester of the full form, as before keys: it replaces draw2.
    const uint32_t draw3 = request_of(controls.interpret("run.eval", eval_of(5, "scores"), 0));
    CHECK(source.sent.size() == 2);
    CHECK(request_of(controls.interpret("run.eval", Json::object(), draw2)) == draw3);
    CHECK(request_of(controls.interpret("run.eval", Json::object(), scan2)) == scan2);

    finish(source, draw1, 1);
    controls.update(&source, 1);
    REQUIRE(source.sent.size() == 3);
    CHECK(*source.sent.back().value.find("params") == eval_of(5, "scores"));
    finish(source, scan1, 2);
    controls.update(&source, 2);
    REQUIRE(source.sent.size() == 4);
    CHECK(*source.sent.back().value.find("params") == eval_of(4, "scores", "scan"));
    CHECK(request_of(controls.interpret("run.eval", Json::object(), draw2)) == 3);
    CHECK(request_of(controls.interpret("run.eval", Json::object(), scan2)) == 4);
}

TEST_CASE("live/controls: the keys of run.eval in flight keep the bound of retained requests") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    // live_eval_aliases_max: 64 keys are in flight, and each holds one retained request.
    for (int i = 0; i < 64; ++i) {
        const std::string key = "k" + std::to_string(i);
        request_of(controls.interpret("run.eval", eval_of(float(i), "scores", key.c_str()), 0));
    }
    REQUIRE(source.sent.size() == 64);
    // A new key gets the busy refusal; a key in flight still waits with its newer request.
    const auto busy = controls.interpret("run.eval", eval_of(64, "scores", "k64"), 0);
    REQUIRE(busy.find("error"));
    CHECK(busy.find("error")->find("code")->as_string() == "interpret.busy");
    CHECK(controls.interpret("run.eval", eval_of(65, "scores", "k0"), 0).find("pending")->as_bool());
    CHECK(source.sent.size() == 64);
    // When key k0 is answered, its waiting request goes out, and a new key fits only after another key ends.
    finish(source, 1, 0);
    controls.update(&source, 1);
    REQUIRE(source.sent.size() == 65);
    CHECK(*source.sent.back().value.find("params") == eval_of(65, "scores", "k0"));
    CHECK(controls.interpret("run.eval", eval_of(66, "scores", "k64"), 0).find("error"));
    finish(source, 2, 0);
    controls.update(&source, 2);
    request_of(controls.interpret("run.eval", eval_of(67, "scores", "k64"), 0));
    CHECK(source.sent.size() == 66);
}

namespace {

// The error code of a polled run.eval request, "" when it has none.
std::string eval_error(caliper_live::RunControls& controls, uint32_t id) {
    const auto out = controls.interpret("run.eval", Json::object(), id);
    const Json* error = out.find("error");
    return error ? error->find("code")->as_string() : std::string();
}

// `lanes` keys in flight, each with a waiting request; returns the wire IDs and the waiting aliases.
std::pair<std::vector<uint32_t>, std::vector<uint32_t>> lanes_in_flight(caliper_live::RunControls& controls, int lanes) {
    std::vector<uint32_t> wire, waiting;
    for (int i = 0; i < lanes; ++i) {
        const std::string key = "k" + std::to_string(i);
        wire.push_back(request_of(controls.interpret("run.eval", eval_of(float(i), "scores", key.c_str()), 0)));
    }
    for (int i = 0; i < lanes; ++i) {
        const std::string key = "k" + std::to_string(i);
        waiting.push_back(request_of(controls.interpret("run.eval", eval_of(float(100 + i), "scores", key.c_str()), 0)));
    }
    return {wire, waiting};
}

}  // namespace

TEST_CASE("live/controls: a closed connection ends the requests of every key with an error each can read") {
    // Two keys, and 64 keys, which fill the 64 retained requests: no failure may evict another.
    for (const int lanes : {2, 64}) {
        INFO("lanes " << lanes);
        ScriptedSource source;
        caliper_live::RunControls controls;
        controls.update(&source, 0);
        const auto [wire, waiting] = lanes_in_flight(controls, lanes);
        REQUIRE(source.sent.size() == size_t(lanes));
        source.alive = false;
        controls.update(&source, 1);
        for (int i = 0; i < lanes; ++i) {
            INFO("key k" << i);
            CHECK(eval_error(controls, wire[size_t(i)]) == CALIPER_NET_ERR_NOT_ATTACHED);
            CHECK(eval_error(controls, waiting[size_t(i)]) == CALIPER_NET_ERR_NOT_ATTACHED);
        }
    }
}

TEST_CASE("live/controls: an interpretation error without an ID ends the requests of every key with that error") {
    for (const int lanes : {2, 64}) {
        INFO("lanes " << lanes);
        ScriptedSource source;
        caliper_live::RunControls controls;
        controls.update(&source, 0);
        const auto [wire, waiting] = lanes_in_flight(controls, lanes);
        caliper_live::ControlReply error;
        error.op = CALIPER_NET_OP_INTERPRET;
        error.status = CALIPER_NET_STATUS_ERROR;
        error.error_code = CALIPER_NET_ERR_BAD_REQUEST;
        error.error_message = "The producer decoder refused a message.";
        source.replies.push_back(error);
        controls.update(&source, 1);
        for (int i = 0; i < lanes; ++i) {
            INFO("key k" << i);
            CHECK(eval_error(controls, wire[size_t(i)]) == CALIPER_NET_ERR_BAD_REQUEST);
            CHECK(eval_error(controls, waiting[size_t(i)]) == CALIPER_NET_ERR_BAD_REQUEST);
        }
        // Every key is free again.
        request_of(controls.interpret("run.eval", eval_of(1, "scores", "k0"), 0));
        CHECK(source.sent.size() == size_t(lanes) + 1);
    }
}

TEST_CASE("live/controls: the aliases of all keys share one table of the newest 64") {
    ScriptedSource source;
    caliper_live::RunControls controls;
    controls.update(&source, 0);
    request_of(controls.interpret("run.eval", eval_of(1, "scores", "a"), 0));
    const uint32_t b_wire = request_of(controls.interpret("run.eval", eval_of(2, "scores", "b"), 0));
    const uint32_t b1 = request_of(controls.interpret("run.eval", eval_of(3, "scores", "b"), 0));
    const uint32_t b2 = request_of(controls.interpret("run.eval", eval_of(4, "scores", "b"), 0));
    CHECK(request_of(controls.interpret("run.eval", Json::object(), b1)) == b2);
    // 65 replacements of key a fill the table with newer aliases of key a.
    for (int i = 0; i < 66; ++i) request_of(controls.interpret("run.eval", eval_of(float(10 + i), "scores", "a"), 0));
    // The waiting request of key b stays readable; its replaced alias is past the newest 64, as one key's
    // alias is today when 64 newer aliases follow it.
    CHECK(request_of(controls.interpret("run.eval", Json::object(), b2)) == b2);
    CHECK(eval_error(controls, b1) == "interpret.unknown_request");
    finish(source, b_wire, 2);
    controls.update(&source, 1);
    REQUIRE(source.sent.size() == 3);
    CHECK(*source.sent.back().value.find("params") == eval_of(4, "scores", "b"));
    CHECK(request_of(controls.interpret("run.eval", Json::object(), b2)) == 3);
}
