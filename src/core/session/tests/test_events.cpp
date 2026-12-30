// The event ring, its readers and the session feeds for blueprint edits and approvals.
#include "core/session/tests/helpers.h"

#include <core/session/events.h>
#include <core/commands/journal.h>
#include <core/session/program_host.h>
#include <core/session/session.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <regex>
#include <thread>

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

using Clock = std::chrono::steady_clock;

Event make(EventKind kind, std::string panel = {}, std::string view = {}) {
    Event e;
    e.kind = kind;
    e.panel = std::move(panel);
    e.view = std::move(view);
    return e;
}

std::vector<std::uint64_t> seqs(const EventRead& r) {
    std::vector<std::uint64_t> out;
    for (const Event& e : r.events) out.push_back(e.seq);
    return out;
}

// The events of one kind in the session's ring, in the command table's form.
std::vector<json> ring_events(Session& s, EventKind kind) {
    std::vector<json> out;
    for (const Event& e : s.events().read(0, EventFilter{{kind}, {}}, EventRing::kCapacity).events)
        out.push_back(event_json(e));
    return out;
}

CommandInvocation wait_call(json args) {
    CommandInvocation inv;
    inv.name = "events.wait";
    inv.args = std::move(args);
    inv.origin = CommandOrigin::api;
    return inv;
}

}  // namespace

TEST_CASE("the event kinds have stable names and the ring keeps 1024 events") {
    for (const char* name : kEventKinds) {
        const auto kind = event_kind_from_name(name);
        REQUIRE(kind);
        CHECK(std::string(event_kind_name(*kind)) == name);
    }
    CHECK_FALSE(event_kind_from_name("hover"));
    CHECK(EventRing::kCapacity == 1024);
}

TEST_CASE("events: the ring numbers events from 1, stamps their time and gives the six common keys") {
    EventRing ring;
    CHECK(ring.latest() == 0);
    Event e = make(EventKind::pick, "", "scene");
    e.seq = 99;   // the ring sets seq and time
    e.fields = {{"entity", "modules"}, {"index", 3}, {"seq", "not this"}};
    CHECK(ring.push(e) == 1);
    CHECK(ring.push(make(EventKind::control, "lr")) == 2);
    CHECK(ring.latest() == 2);

    const EventRead r = ring.read(0, {}, 64);
    REQUIRE(r.events.size() == 2);
    const json j = event_json(r.events[0]);
    CHECK(j["seq"] == 1);
    CHECK(std::regex_match(j["time"].get<std::string>(),
                           std::regex(R"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z)")));
    CHECK(j["kind"] == "pick");
    CHECK(j["panel"].is_null());
    CHECK(j["view"] == "scene");
    CHECK(j["origin"] == "ui");
    CHECK(j["entity"] == "modules");
    CHECK(j["index"] == 3);
    const json k = event_json(r.events[1]);
    CHECK(k["panel"] == "lr");
    CHECK(k["view"].is_null());

    // Only the keys of the kind leave the ring, and a cleared selection has
    // an empty list of entities.
    Event sel = make(EventKind::select, "", "scene");
    sel.fields = {{"space", "tokens"}, {"items", {1, 2}}};
    ring.push(sel);
    const json cleared = event_json(ring.read(2, {}, 1).events.at(0));
    CHECK(cleared["entities"] == json::array());
    CHECK_FALSE(cleared.contains("space"));
    CHECK(j.size() == 8);   // the six common keys, entity and index
    // A change of the side chat's conversation carries its state and stamp,
    // never its text, because every origin that reads the ring sees it.
    EventRing chats;
    Event chat = make(EventKind::chat);
    chat.fields = {{"state", "running"}, {"stamp", 12}, {"text", "the person's message"}};
    chats.push(chat);
    const json c = event_json(chats.read(0, {}, 1).events.at(0));
    CHECK(c["kind"] == "chat");
    CHECK(c["state"] == "running");
    CHECK(c["stamp"] == 12);
    CHECK_FALSE(c.contains("text"));
    CHECK(c.size() == 8);   // the six common keys, state and stamp

    ring.close();
    CHECK(ring.push(make(EventKind::pick)) == 0);   // later pushes are dropped
    CHECK(ring.latest() == 3);
}

TEST_CASE("events: the ring keeps the newest events and reports the events it dropped after a cursor") {
    EventRing ring;
    const auto first = ring.push(make(EventKind::run));
    // One extra pick forces one eviction. The run keeps its own history.
    for (std::size_t i = 0; i <= EventRing::kCapacity; ++i) ring.push(make(EventKind::pick));
    auto r = ring.read(0, {}, EventRing::kCapacity + 1);
    REQUIRE(r.events.size() == EventRing::kCapacity + 1);
    CHECK(r.events.front().seq == first);
    CHECK(r.lost == first + 1);
    CHECK(ring.read(first, {}, 1).lost == 1);
    CHECK(ring.read(first + 1, {}, 1).lost == 0);
    CHECK(ring.read(0, EventFilter{{EventKind::run}, {}}, 1).lost == 0);

    EventRing small(4);
    for (int i = 0; i < 6; ++i) small.push(make(EventKind::pick));
    r = small.read(1, {}, 64);
    CHECK(seqs(r) == std::vector<std::uint64_t>{3, 4, 5, 6});
    CHECK(r.lost == 1);
}

TEST_CASE("events: a read after a cursor filters by kind and panel and moves the cursor past what it looked at") {
    EventRing ring;
    ring.push(make(EventKind::pick, "world", "model"));   // 1
    ring.push(make(EventKind::control, "lr"));            // 2
    ring.push(make(EventKind::pick, "", "model"));        // 3: a live view outside a blueprint
    ring.push(make(EventKind::blueprint));                     // 4
    ring.push(make(EventKind::pick, "other", "model"));   // 5

    EventRead r = ring.read(0, EventFilter{{EventKind::pick}, {}}, 64);
    CHECK(seqs(r) == std::vector<std::uint64_t>{1, 3, 5});
    CHECK(r.cursor == 5);
    CHECK_FALSE(r.more);

    // A filter of panels never matches an event without a panel.
    r = ring.read(0, EventFilter{{}, {"world", "lr"}}, 64);
    CHECK(seqs(r) == std::vector<std::uint64_t>{1, 2});
    CHECK(r.cursor == 5);   // past the events that did not match too

    r = ring.read(1, EventFilter{{EventKind::pick}, {"world"}}, 64);
    CHECK(r.events.empty());
    CHECK(r.cursor == 5);

    // The limit: more says that matching events wait, and the cursor stops
    // before the first one not returned.
    r = ring.read(0, EventFilter{{EventKind::pick}, {}}, 2);
    CHECK(seqs(r) == std::vector<std::uint64_t>{1, 3});
    CHECK(r.more);
    CHECK(r.cursor == 4);
    r = ring.read(r.cursor, EventFilter{{EventKind::pick}, {}}, 2);
    CHECK(seqs(r) == std::vector<std::uint64_t>{5});
    CHECK_FALSE(r.more);

    // Nothing after the cursor; a cursor beyond the newest event (from a ring
    // before this one) reads from the oldest event kept.
    r = ring.read(5, {}, 64);
    CHECK(r.events.empty());
    CHECK(r.cursor == 5);
    r = ring.read(40, {}, 64);
    CHECK(r.events.size() == 5);
    CHECK(r.cursor == 5);
    CHECK(EventRing().read(0, {}, 64).cursor == 0);
}

TEST_CASE("events: a waiter wakes for a matching event, not for another, and close() wakes it") {
    EventRing ring;
    ring.push(make(EventKind::run));
    const EventFilter picks{{EventKind::pick}, {}};
    CHECK(ring.wait(0, EventFilter{{EventKind::run}, {}}, Clock::now()));   // one waits already
    CHECK_FALSE(ring.wait(0, picks, Clock::now()));

    auto waiter = std::async(std::launch::async, [&] { return ring.wait(1, picks); });
    while (ring.waiting(EventKind::pick) == 0) std::this_thread::yield();

    ring.push(make(EventKind::control, "lr"));
    CHECK(ring.waiting(EventKind::pick) == 1);
    ring.push(make(EventKind::pick, "", "model"));
    CHECK(waiter.get());

    auto closed = std::async(std::launch::async, [&] {
        return ring.wait(ring.latest(), picks);
    });
    while (ring.waiting(EventKind::pick) == 0) std::this_thread::yield();
    ring.close();
    CHECK_FALSE(closed.get());
}

TEST_CASE("events: events.wait answers with the events after the cursor in the command table's form") {
    auto s = open_session(fresh_dir("events-wait") + "/workspace");
    Event pick = make(EventKind::pick, "world", "model");
    pick.fields = {{"entity", "modules"}, {"primitive", "points"}, {"index", 2}, {"row_id", 2},
                   {"position", {0.5, 1.0, -2.0}}};
    s->events().push(pick);
    s->events().push(make(EventKind::control, "lr"));

    json r = ok(*s, "events.wait", {{"timeout_s", 0}});
    REQUIRE(r["events"].size() == 2);
    CHECK(r["events"][0]["entity"] == "modules");
    CHECK(r["events"][0]["panel"] == "world");
    CHECK(r["cursor"] == 2);
    CHECK(r["lost"] == 0);
    CHECK(r["more"] == false);

    r = ok(*s, "events.wait", {{"kinds", {"control"}}, {"panels", {"lr"}}, {"timeout_s", 0}});
    REQUIRE(r["events"].size() == 1);
    CHECK(r["events"][0]["kind"] == "control");

    r = ok(*s, "events.wait", {{"limit", 1}, {"timeout_s", 0}});
    CHECK(r["events"].size() == 1);
    CHECK(r["more"] == true);
    CHECK(r["cursor"] == 1);

    // The handler never waits, whatever timeout_s says.
    r = ok(*s, "events.wait", {{"cursor", 2}, {"session", r.at("session")}, {"timeout_s", 60}});
    CHECK(r["events"].empty());
    CHECK(r["cursor"] == 2);
    CHECK(err(*s, "events.wait", {{"timeout_s", 61}}) == "command.invalid_args");
}

TEST_CASE("events: wait_for_events holds its caller, not the frame thread, until a matching event comes") {
    auto s = open_session(fresh_dir("events-long-poll") + "/workspace");
    s->queue().start_headless();
    s->events().push(make(EventKind::pick, "", "model"));   // 1

    // A matching event waits: the answer comes at once.
    CommandResult r = wait_for_events(s->queue(), s->events(), wait_call({{"follow", true}}));
    REQUIRE(r.ok);
    CHECK(r.result()["events"].size() == 1);

    const auto session = r.result().at("session");
    // The queue owner must answer another command while the pick reader waits.
    auto held = std::async(std::launch::async, [&] {
        return wait_for_events(s->queue(), s->events(),
                               wait_call({{"cursor", 1}, {"session", session}, {"kinds", {"pick"}}, {"follow", true}}));
    });
    while (s->events().waiting(EventKind::pick) == 0) std::this_thread::yield();
    s->events().push(make(EventKind::control, "lr"));
    const auto control = s->queue().submit(wait_call({{"cursor", 1}, {"session", session}, {"kinds", {"control"}}})).get();
    CHECK(control.ok);
    CHECK(s->events().waiting(EventKind::pick) == 1);
    s->events().push(make(EventKind::pick, "world", "model"));
    REQUIRE(control.result().at("events").size() == 1);
    CHECK(control.result().at("events").front().at("seq") == 2);
    r = held.get();
    REQUIRE(r.ok);
    REQUIRE(r.result()["events"].size() == 1);
    CHECK(r.result()["events"][0]["seq"] == 3);
    CHECK(r.result()["cursor"] == 3);

    // A zero timeout requests the current page without a wait.
    r = wait_for_events(s->queue(), s->events(), wait_call({{"cursor", 3}, {"session", session}, {"timeout_s", 0}}));
    REQUIRE(r.ok);
    CHECK(r.result()["events"].empty());
    CHECK(r.result()["cursor"] == 3);
}

TEST_CASE("events: a hold taken before a thread starts keeps the session's close waiting until it goes") {
    auto s = open_session(fresh_dir("events-hold") + "/workspace");
    auto hold = std::make_unique<EventWaitHold>(s->events());
    auto closed = std::async(std::launch::async, [&] { s->close(); });
    // The session publishes its end before it joins the readers.
    CHECK(s->events().wait(0, EventFilter{{EventKind::session}, {}}));
    CHECK(closed.wait_for(std::chrono::seconds(0)) == std::future_status::timeout);
    hold.reset();
    closed.get();
}

TEST_CASE("events: the ring counts the callers it holds, by the kinds their filters take") {
    EventRing ring;
    CHECK(ring.waiting() == 0);
    EventFilter picks;
    picks.kinds = {EventKind::pick};
    auto held = std::async(std::launch::async, [&] { return ring.wait(0, picks); });
    while (ring.waiting() == 0) std::this_thread::yield();   // the waiter is held
    CHECK(ring.waiting(EventKind::pick) == 1);
    CHECK(ring.waiting(EventKind::run) == 0);
    Event e;
    e.kind = EventKind::pick;
    ring.push(e);
    CHECK(held.get());
    CHECK(ring.waiting() == 0);
}

TEST_CASE("events: session close joins an API reader after its first empty page") {
    auto s = open_session(fresh_dir("events-close") + "/workspace");
    auto held = s->events().read_async(s->queue(), wait_call({{"follow", true}}),
                                       std::make_shared<std::atomic<bool>>(false));
    s->queue().wait_for_work();
    REQUIRE(s->queue().drain() == 1);
    s->close();
    CHECK(s->events().waiting() == 0);
    s.reset();
    const auto got = command_result_from_json(json::parse(held.get())).result;
    REQUIRE_MESSAGE(got.ok, got.error.message);
    REQUIRE(got.result().at("events").size() == 1);
    CHECK(got.result().at("events").front().at("kind") == "session");
    CHECK(got.result().at("events").front().at("end") == "shutdown");
}

TEST_CASE("events: a reader that wakes before the statement of the session end still reads that end") {
    auto s = open_session(fresh_dir("events-close-wake") + "/workspace");
    auto held = s->events().read_async(s->queue(), wait_call({{"kinds", {"session"}}, {"follow", true}}),
                                       std::make_shared<std::atomic<bool>>(false));
    s->queue().wait_for_work();
    REQUIRE(s->queue().drain() == 1);
    while (s->events().waiting() == 0) std::this_thread::yield();   // the reader is held
    auto& steps = s->queue().close_steps();
    steps.ended = [&, publish = std::move(steps.ended)](const DrainToken& token, const End& end) {
        // An event of another kind wakes the reader while the ring has no end.
        s->events().push(make(EventKind::pick));
        // The queue is shut down only after this step. In the opposite order
        // the reader can leave now, and the end waits until it has its answer.
        if (s->queue().is_shut_down()) held.wait();
        publish(token, end);
    };
    s->close();
    const auto got = command_result_from_json(json::parse(held.get())).result;
    REQUIRE_MESSAGE(got.ok, got.error.message);
    REQUIRE(got.result().at("events").size() == 1);
    CHECK(got.result().at("events").front().at("kind") == "session");
}

TEST_CASE("events: a close on another thread keeps the session end that the owner states") {
    auto s = open_session(fresh_dir("events-close-foreign") + "/workspace");
    std::future<void> closed;
    auto& steps = s->queue().close_steps();
    steps.ended = [&, publish = std::move(steps.ended)](const DrainToken& token, const End& end) {
        closed = std::async(std::launch::async, [&] { s->close(); });
        // The queue is shut down only after this step. In the opposite order
        // the other thread can close the ring now, and it then takes no event.
        if (s->queue().is_shut_down()) closed.wait();
        publish(token, end);
    };
    s->queue().shutdown(End(EndReason::normal, "The person closed the workspace."));
    closed.get();
    const auto ends = ring_events(*s, EventKind::session);
    REQUIRE(ends.size() == 1);
    CHECK(ends.front().at("reason") == "The person closed the workspace.");
}

TEST_CASE("events: wait_for_events holds at most kMaxEventWaits calls and answers one more at once") {
    auto s = open_session(fresh_dir("events-bound") + "/workspace");
    s->queue().start_headless();

    // Before the pick, only a full ring can answer a follow request. Any caller can be the one it refuses.
    std::promise<std::size_t> first;
    std::once_flag answered;
    std::vector<std::future<CommandResult>> calls;
    for (std::size_t i = 0; i <= kMaxEventWaits; ++i)
        calls.push_back(std::async(std::launch::async, [&, i] {
            auto reply = wait_for_events(s->queue(), s->events(), wait_call({{"follow", true}}));
            std::call_once(answered, [&] { first.set_value(i); });
            return reply;
        }));
    const auto refused = first.get_future().get();
    const auto over = calls[refused].get();
    const auto now = wait_for_events(s->queue(), s->events(), wait_call({{"timeout_s", 0}}));
    CHECK(s->events().waiting() == kMaxEventWaits);
    s->events().push(make(EventKind::pick));
    for (std::size_t i = 0; i < calls.size(); ++i) {
        if (i == refused) continue;
        const auto reply = calls[i].get();
        REQUIRE_MESSAGE(reply.ok, reply.error.message);
        REQUIRE(reply.result().at("events").size() == 1);
        CHECK(reply.result().at("events").front().at("kind") == "pick");
    }
    REQUIRE_FALSE(over.ok);
    CHECK(over.error.code == kEventsTooManyWaits);
    CHECK(over.error.where == "timeout_s");
    CHECK(now.ok);
    CHECK(s->events().waiting() == 0);
}

TEST_CASE("events: the session feeds blueprint events from its journal") {
    auto s = open_session(fresh_dir("events-blueprint") + "/workspace");
    write_text(s->workspace() + "/data/metrics.csv", "step,loss\n0,1.0\n1,0.5\n");
    ok(*s, "data.import", {{"paths", {"data/metrics.csv"}}});
    ok(*s, "blueprint.new");
    ok(*s, "instrument.save", {{"id", "dash"}});
    ok(*s, "source.add", {{"id", "m"}, {"catalog", "table:metrics"}});
    ok(*s, "panel.create", {{"id", "loss"}, {"primitive", "series"}, {"bind", {{"x", "m.step"}, {"y", "m.loss"}}}},
       CommandOrigin::api);
    ok(*s, "panel.patch", {{"id", "loss"}, {"patch", {{"title", "Loss"}}}, {"dry_run", true}});   // no change
    ok(*s, "history.undo");
    CHECK(err(*s, "panel.remove", {{"id", "none"}}) != "");   // a failed edit changes nothing

    const std::vector<json> blueprint = ring_events(*s, EventKind::blueprint);
    REQUIRE(blueprint.size() == 4);
    CHECK(blueprint[0]["command"] == "blueprint.new");
    CHECK(blueprint[0]["event"] == "do");
    CHECK(blueprint[0]["panel"].is_null());
    CHECK_FALSE(blueprint[0].contains("instrument"));
    for (std::size_t i = 1; i < blueprint.size(); ++i) CHECK(blueprint[i]["instrument"] == "dash");
    CHECK(blueprint[1]["command"] == "source.add");
    CHECK(blueprint[2]["command"] == "panel.create");
    CHECK(blueprint[2]["panel"] == "loss");
    CHECK(blueprint[2]["origin"] == "api");
    CHECK(blueprint[3]["command"] == "history.undo");
    CHECK(blueprint[3]["event"] == "undo");
    CHECK(blueprint[3]["origin"] == "ui");
}

TEST_CASE("events: consent ends the request before execution starts") {
    auto session = open_session(fresh_dir("consent") + "/workspace");
    auto& registry = session->registry();
    registry.set_approval_policy([](const auto&, const auto&) { return ApprovalDecision::ask; });
    bool saw_consent = false;
    REQUIRE(registry.bind("review.status", [&](const CommandContext&) {
        const auto events = ring_events(*session, EventKind::approval);
        saw_consent = events.size() == 2 && events.back().at("state") == "allowed" &&
                      session->events().snapshot({{EventKind::approval}, {}}).events.empty();
        return CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, "The operation failed."));
    }).ok());
    CommandInvocation call;
    call.name = "review.status";
    const auto request = registry.invoke(call);
    REQUIRE_FALSE(request.approval.empty());
    CHECK_FALSE(registry.approve(request.approval).ok);
    CHECK(saw_consent);
    CHECK(ring_events(*session, EventKind::approval).size() == 2);
}

TEST_CASE("events: release of an unanswered card withdraws its publication") {
    auto ring = std::make_shared<EventRing>();
    auto card = ring->request_approval({"ap-1", "source.add", ApprovalState::Requested, {}, {}, {}}, CommandOrigin::api);
    const auto open = ring->snapshot();
    REQUIRE(open.events.size() == 1);
    card.reset();
    CHECK(ring->snapshot().events.empty());
    const auto end = ring->read(open.cursor, {}, EventRing::kCapacity);
    REQUIRE(end.events.size() == 1);
    CHECK(end.events.front().fields.at("state") == "cancelled");
}

TEST_CASE("events: an approval ID links a late snapshot to one answer and the command result") {
    auto s = open_session(fresh_dir("approval-answers") + "/workspace");
    ok(*s, "blueprint.new");
    s->set_review(CommandOrigin::mcp, true);
    CommandInvocation edit;
    edit.name = "source.add";
    edit.id = "change";
    edit.group = "turn-9";
    edit.origin = CommandOrigin::mcp;
    edit.connection = "first";
    edit.args = {{"id", "one"}, {"sql", "SELECT 1 AS one"}};
    auto call = s->queue().submit(edit);
    s->queue().drain();
    const auto request = call.get();
    REQUIRE(request.error.code == "command.needs_approval");
    REQUIRE_FALSE(request.approval.empty());
    const auto& id = request.approval;
    const json snapshot{{"snapshot", true}, {"kinds", {"approval"}}};
    const json pending = ok(*s, "events.wait", snapshot, CommandOrigin::api);
    REQUIRE(pending["events"].size() == 1);
    CHECK(pending["events"][0]["approval"] == id);
    CHECK(pending["events"][0]["state"] == "requested");
    CHECK_FALSE(s->queue().approval_outcome(id));

    // Before the decision, the caller and the person learn that the card waits. No other caller learns it.
    const auto read = [&](CommandOrigin origin, const std::string& connection, const std::string& approval) {
        CommandInvocation call;
        call.name = "approval.result";
        call.args = {{"approval", approval}};
        call.origin = origin;
        call.connection = connection;
        return s->invoke(std::move(call));
    };
    for (const auto& early : {read(edit.origin, edit.connection, id), read(CommandOrigin::ui, "", id)}) {
        CHECK(early.error.code == "command.needs_approval");
        CHECK(early.approval == id);
    }
    CHECK(read(edit.origin, "second", id).error.code == "command.not_allowed");
    CHECK(read(CommandOrigin::api, "", id).error.code == "command.not_allowed");
    CHECK(read(edit.origin, edit.connection, "ap-999").error.code == "command.unknown_approval");
    CHECK(s->registry().pending_approvals().size() == 1);

    std::string state, code;
    std::future<CommandResult> answer;
    SUBCASE("allow") {
        state = "allowed";
        answer = s->queue().approve(id);
    }
    SUBCASE("deny") {
        state = "denied";
        code = "command.denied";
        answer = s->queue().deny(id);
    }
    SUBCASE("cancel the command") {
        state = "cancelled";
        code = "command.cancelled";
        CommandInvocation cancel;
        cancel.name = "approval.cancel";
        cancel.args = {{"approval", id}};
        // A second connection of the same origin is another caller, as is a
        // request that no connection identifies.
        cancel.origin = edit.origin;
        for (const char* connection : {"second", ""}) {
            cancel.connection = connection;
            auto other = s->queue().submit(cancel);
            s->queue().drain();
            CHECK(other.get().error.code == "command.not_allowed");
        }
        CHECK(s->events().snapshot({{EventKind::approval}, {}}).events.size() == 1);
        SUBCASE("the caller withdraws the request") { cancel.connection = edit.connection; }
        SUBCASE("the person withdraws the request") { cancel.origin = CommandOrigin::ui; }
        answer = s->queue().submit(cancel);
    }
    SUBCASE("end the session") {
        state = "cancelled";
        code = "command.shutdown";
        s->close();
    }
    if (answer.valid()) {
        s->queue().drain();
        const auto decision = answer.get();
        if (state == "cancelled") {
            REQUIRE(decision.ok);
            CHECK(decision.result().at("approval") == id);
        } else CHECK(decision.error.code == code);
        auto duplicate = s->queue().deny(id);
        s->queue().drain();
        CHECK(duplicate.get().error.code == "command.unknown_approval");
        const json page = ok(*s, "events.wait", {{"cursor", pending["cursor"]}, {"session", pending["session"]}, {"kinds", {"approval"}}},
                             CommandOrigin::api);
        REQUIRE(page["events"].size() == 1);
        CHECK(page["events"][0]["state"] == state);
        auto response_for = [&](const std::string& connection) {
            CommandInvocation call;
            call.name = "approval.result";
            call.args = {{"approval", id}};
            call.origin = CommandOrigin::mcp;
            call.connection = connection;
            return s->invoke(std::move(call));
        };
        const auto own = response_for(edit.connection);
        REQUIRE(own.ok);
        const auto& reply = own.result().at("response");
        CHECK(response_for("second").error.code == "command.not_allowed");
        CHECK(response_for("").error.code == "command.not_allowed");
        CHECK(reply == command_result_to_json(*s->queue().approval_outcome(id)));
        CHECK(ok(*s, "approval.result", {{"approval", id}}, CommandOrigin::ui).at("response") == reply);
        CHECK(err(*s, "approval.result", {{"approval", id}}, CommandOrigin::api) == "command.not_allowed");
        CHECK(ok(*s, "events.wait", snapshot, CommandOrigin::api)["events"].empty());
    }
    const auto outcome = s->queue().approval_outcome(id);
    REQUIRE(outcome);
    CHECK(outcome->id == edit.id);
    CHECK(outcome->ok == code.empty());
    CHECK(outcome->error.code == code);
    const auto events = ring_events(*s, EventKind::approval);
    REQUIRE(events.size() == 2);
    CHECK(events.back()["approval"] == id);
    CHECK(events.back()["state"] == state);
    if (!code.empty()) CHECK(events.back()["reason"] == outcome->error.message);
    CHECK(s->events().snapshot({{EventKind::approval}, {}}).events.empty());
    CHECK(s->open_blueprint()->blueprint.sources.empty() == !code.empty());
    const auto journal = read_journal(s->workspace() + "/journal/commands.jsonl");
    REQUIRE_FALSE(journal.events.empty());
    if (state == "cancelled") {
        // Cancellation applies no change and records no permission decision.
        CHECK(journal.events.back().group != edit.group);
    } else {
        CHECK(journal.events.back().group == edit.group);
        CHECK(journal.events.back().origin == edit.origin);
        CHECK(journal.events.back().error == code);
    }
}

TEST_CASE("events: the session feeds approval events when a card asks and when the person decides") {
    auto s = open_session(fresh_dir("events-approval") + "/workspace");
    write_text(s->workspace() + "/data/metrics.csv", "step,loss\n0,1.0\n1,0.5\n");
    ok(*s, "data.import", {{"paths", {"data/metrics.csv"}}});
    ok(*s, "blueprint.new");
    ok(*s, "source.add", {{"id", "m"}, {"catalog", "table:metrics"}});

    // A run command from caliper-mcp asks; approving it runs it (the session
    // has no run control here, so it then answers command.not_available).
    CommandResult r = invoke(*s, "run.set_param", {{"name", "lr"}, {"value", 0.01}}, CommandOrigin::mcp);
    REQUIRE(r.error.code == "command.needs_approval");
    const std::string first = r.approval;
    std::vector<json> a = ring_events(*s, EventKind::approval);
    REQUIRE(a.size() == 1);
    CHECK(a[0]["approval"] == first);
    CHECK(a[0]["command"] == "run.set_param");
    CHECK(a[0]["target"] == "lr");
    CHECK(a[0]["state"] == "requested");
    CHECK(a[0]["origin"] == "mcp");
    s->registry().approve(first);
    a = ring_events(*s, EventKind::approval);
    REQUIRE(a.size() == 2);
    CHECK(a[1]["approval"] == first);
    CHECK(a[1]["state"] == "allowed");
    CHECK(a[1]["origin"] == "ui");

    // A blueprint edit under review: a denial and a withdrawal.
    s->set_review(CommandOrigin::mcp, true);
    const json panel = {{"id", "loss"}, {"primitive", "series"}, {"bind", {{"x", "m.step"}, {"y", "m.loss"}}}};
    r = invoke(*s, "panel.create", panel, CommandOrigin::mcp);
    REQUIRE(r.error.code == "command.needs_approval");
    const std::string second = r.approval;
    CHECK(second != first);
    s->registry().deny(second);
    r = invoke(*s, "panel.create", panel, CommandOrigin::mcp);
    REQUIRE(r.error.code == "command.needs_approval");
    const std::string third = r.approval;
    s->registry().cancel_approval(third);

    a = ring_events(*s, EventKind::approval);
    REQUIRE(a.size() == 6);
    CHECK(a[2]["approval"] == second);
    CHECK(a[2]["state"] == "requested");
    CHECK(a[2]["target"] == "");
    CHECK(a[3]["approval"] == second);
    CHECK(a[3]["state"] == "denied");
    CHECK(a[3]["command"] == "panel.create");
    CHECK(a[4]["approval"] == third);
    CHECK(a[5]["approval"] == third);
    CHECK(a[5]["state"] == "cancelled");
    CHECK(a[5]["origin"] == "mcp");
    // A run command that the person denies gives its approval event too,
    // although the journal does not record it.
    r = invoke(*s, "run.action", {{"name", "save"}}, CommandOrigin::mcp);
    REQUIRE(r.error.code == "command.needs_approval");
    s->registry().deny(r.approval);
    a = ring_events(*s, EventKind::approval);
    REQUIRE(a.size() == 8);
    CHECK(a[7]["approval"] == r.approval);
    CHECK(a[7]["command"] == "run.action");
    CHECK(a[7]["target"] == "save");
    CHECK(a[7]["state"] == "denied");
    CHECK(a[7]["origin"] == "ui");
    // The approval events are readable through events.wait.
    const json w = ok(*s, "events.wait", {{"kinds", {"approval"}}, {"timeout_s", 0}});
    CHECK(w["events"].size() == 8);
}

TEST_CASE("events: a program event that a host pushes reaches events.wait in the command table's form") {
    auto s = open_session(fresh_dir("events-program") + "/workspace");
    ProgramStatus stopped;
    stopped.id = "rows";
    stopped.kind = "geometry";
    stopped.host = "script";
    stopped.state = "stopped";
    stopped.panel = "world";
    stopped.error = ProgramError{"program.device_lost", "The GPU device was lost.", 0, 0};
    push_program_event(s->events(), stopped, "stopped");
    ProgramStatus compiled;
    compiled.id = "world/programs/rows/material";
    compiled.kind = "material";
    compiled.host = "viewer";
    compiled.panel = "world";
    push_program_event(s->events(), compiled, "compiled");
    s->events().push(make(EventKind::control, "lr"));

    // The registry checks every result against the table's schema.
    json r = ok(*s, "events.wait", {{"kinds", {"program"}}, {"timeout_s", 0}});
    REQUIRE(r["events"].size() == 2);
    const json& e = r["events"][0];
    CHECK(e["kind"] == "program");
    CHECK(e["program"] == "rows");
    CHECK(e["change"] == "stopped");
    CHECK(e["host"] == "script");
    CHECK(e["code"] == "program.device_lost");
    CHECK(e["panel"] == "world");
    CHECK(r["events"][1]["change"] == "compiled");
    CHECK(r["events"][1]["host"] == "viewer");
    CHECK_FALSE(r["events"][1].contains("code"));
    r = ok(*s, "events.wait", {{"kinds", {"program"}}, {"panels", {"other"}}, {"timeout_s", 0}});
    CHECK(r["events"].empty());
}

TEST_CASE("events.wait identifies a cursor from another workspace") {
    auto first = open_session(fresh_dir("events-first") + "/workspace");
    first->events().push(make(EventKind::control));
    const auto page = ok(*first, "events.wait", {{"timeout_s", 0}});
    REQUIRE(page.at("cursor") == 1);
    const auto session = page.value("session", "");
    // A workspace session uses 16 random bytes in hexadecimal.
    CHECK(std::regex_match(session, std::regex("[0-9a-f]{32}")));
    first.reset();

    auto second = open_session(fresh_dir("events-second") + "/workspace");
    second->events().push(make(EventKind::control));
    second->events().push(make(EventKind::control));
    json query{{"cursor", page.at("cursor")}, {"timeout_s", 0}};
    if (page.contains("session")) query["session"] = session;
    const auto refused = command_result_to_json(invoke(*second, "events.wait", query));
    INFO(refused.dump());
    REQUIRE_FALSE(refused.at("ok").get<bool>());
    CHECK(refused.at("error").at("code") == "events.other_session");

    const auto restart = ok(*second, "events.wait", {{"timeout_s", 0}});
    CHECK(restart.at("session") != session);
    CHECK(restart.at("session") == refused.at("error").at("session"));
    REQUIRE(restart.at("events").size() == 2);
    CHECK(restart.at("events").front().at("seq") == 1);
    query.erase("session");
    CHECK(command_result_to_json(invoke(*second, "events.wait", query)).at("error") == refused.at("error"));
    query["session"] = restart.at("session");
    const auto next = ok(*second, "events.wait", query);
    CHECK(next.at("session") == restart.at("session"));
    REQUIRE(next.at("events").size() == 1);
    CHECK(next.at("events").front().at("seq") == 2);
}
