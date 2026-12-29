// A headless session reads the real job system through events.wait. The test
// thread drains its queue. Each worker signals completion through the ring and
// holds no session pointer. The command registry checks every result schema.
#include "core/events_json.gen.h"
#include "core/commands/command_table.h"
#include "core/commands/journal.h"
#include "core/jobs/job_system.h"
#include "core/workspace/workspace_files.h"
#include "core/session/tests/helpers.h"

#include <functional>
#include <future>
#include <stdexcept>
#include <system_error>

using namespace caliper_builder;
using nlohmann::json;

namespace {

// Events as a client that does not own their job reads them: the answer of
// the command, its result or its error, is absent, and the label is the name
// of the command alone.
json without_answer(json events) {
    for (auto& event : events) {
        for (const char* key : {"result", "code", "reason", "where"}) event.erase(key);
        event["label"] = event.at("command");
    }
    return events;
}

struct Bench {
    std::shared_ptr<EventRing> ring;
    std::unique_ptr<Session> session;
    caliper_host::JobSystem jobs;
    using Worker = std::function<void(std::function<void()>)>;

    // The system has no thread left for the worker.
    static void refuse(std::function<void()>) {
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
    }

    // Without a worker of the test, the session runs the jobs on its own thread.
    explicit Bench(const std::string& name, std::size_t capacity = EventRing::kCapacity, Worker worker = {})
        : ring(std::make_shared<EventRing>(capacity)) {
        jobs.set_events(ring);
        SessionOptions options;
        options.events = ring;
        options.job_worker = std::move(worker);
        session = session_test::open_session(session_test::fresh_dir(name), std::move(options));
    }

    // A caller of events.wait. The person reads in the local window, with
    // the origin ui and no client or connection.
    static CommandInvocation reader(CommandOrigin origin, std::string client = {}, std::string connection = {}) {
        CommandInvocation call;
        call.name = "events.wait";
        call.origin = origin;
        call.client = std::move(client);
        call.connection = std::move(connection);
        return call;
    }

    // Submits a command that starts a job, and returns its receipt.
    CommandResult start(CommandInvocation caller, const char* name, json args) {
        caller.name = name;
        caller.args = std::move(args);
        auto submitted = session->queue().submit(std::move(caller));
        REQUIRE(session->queue().drain(1) == 1);
        auto receipt = submitted.get();
        REQUIRE_MESSAGE(receipt.ok, receipt.error.message);
        return receipt;
    }

    json read(json args, CommandInvocation call = reader(CommandOrigin::api)) {
        call.args = std::move(args);
        auto answer = session->queue().submit(std::move(call));
        session->queue().drain();
        auto result = answer.get();
        REQUIRE_MESSAGE(result.ok, result.error.message);
        const auto wire = json::parse(command_result_text(result));
        REQUIRE(wire.at("ok") == true);
        return wire.at("result");
    }

    // One drain can only accept the job. The worker cannot publish an end
    // until the drain takes its reply. Both readers use the same cursor.
    CommandResult job(const std::string& name, json args, bool cancel = false) {
        auto& queue = session->queue();
        CommandInvocation call;
        call.name = name;
        call.args = std::move(args);
        call.origin = CommandOrigin::ui;
        // A real scan holds the single worker behind the workspace lock.
        // Thus cancellation precedes even a write with no interruptible I/O.
        std::unique_ptr<caliper_workspace::WorkspaceLock> hold;
        if (cancel) {
            std::error_code ec;
            hold = std::make_unique<caliper_workspace::WorkspaceLock>(session->workspace(), ec);
            REQUIRE_FALSE(ec);
            CommandInvocation scan;
            scan.name = "instrument.list";
            scan.origin = CommandOrigin::ui;
            REQUIRE(session->invoke(std::move(scan)).ok);
        }
        const auto cursor = ring->latest();
        auto response = queue.submit(std::move(call));
        REQUIRE(queue.drain(1) == 1);
        auto receipt = response.get();
        REQUIRE_MESSAGE(receipt.ok, receipt.error.message);
        REQUIRE(receipt.result().size() == 1);
        const auto id = receipt.result().at("job").get<std::uint64_t>();
        const auto snapshot = ring->snapshot({{EventKind::job}, {}, id});
        REQUIRE_FALSE(snapshot.events.empty());
        const auto& state = snapshot.events.back().fields;
        CHECK(state.at("job") == id);
        CHECK_FALSE(state.contains("result"));
        if (cancel) {
            const auto stop = session_test::ok(*session, "job.cancel", {{"job", id}});
            REQUIRE(stop.at("requested") == true);
            // A fast query can post a reply before cancellation. Hold the
            // worker for every command so the test covers a queued cancellation.
            const auto stopped = ring->snapshot({{EventKind::job}, {}, id});
            REQUIRE_FALSE(stopped.events.empty());
            CHECK(stopped.events.back().fields.at("state") == "cancelled");
            hold.reset();
        }
        const auto result = session->follow_job(receipt);
        const json filter{{"job", id}, {"cursor", cursor}, {"session", ring->session()}, {"kinds", {"job"}}, {"follow", true}};
        // The person submitted the job in the local window, thus the person
        // reads its answer. Another client reads the same events without it.
        const auto events = read(filter, reader(CommandOrigin::ui)).at("events");
        CHECK(read(filter, reader(CommandOrigin::mcp)).at("events") == without_answer(events));
        REQUIRE_FALSE(events.empty());
        CHECK(events.front().at("state") == "accepted");
        std::size_t ends = 0;
        for (const auto& event : events) {
            CHECK(event.at("job") == id);
            CHECK(event.at("command") == name);
            const auto phase = event.at("state");
            if (phase == "done" || phase == "failed" || phase == "cancelled") ++ends;
            else CHECK_FALSE(event.contains("result"));
        }
        REQUIRE(ends == 1);
        const auto& end = events.back();
        CHECK(end.at("state") == (cancel ? "cancelled" : result.ok ? "done" : "failed"));
        // The end reason says who ended the job: its work, a client or a fault.
        CHECK(end.at("end") == (cancel ? "cancelled" : result.ok ? "normal" : "error"));
        for (const auto& event : events)
            if (&event != &end) CHECK(event.at("end") == "");
        if (result.ok) CHECK(end.at("result") == result.result());
        else {
            CHECK_FALSE(end.at("reason").get<std::string>().empty());
            CHECK(end.at("code") == result.error.code);
            CHECK(end.at("reason") == result.error.message);
            CHECK_FALSE(end.contains("result"));
        }
        return result;
    }

    // Advance only on matching publications. A batch can contain several
    // transitions because the worker and the command drain run independently.
    std::vector<JobEvent> through_end(std::uint64_t id, std::uint64_t cursor = 0) {
        std::vector<JobEvent> states;
        const EventFilter filter{{EventKind::job}, {}};
        do {
            REQUIRE(ring->wait(cursor, filter));
            const auto reply = read({{"cursor", cursor}, {"session", ring->session()},
                                     {"kinds", {event_kind_name(EventKind::job)}}});
            REQUIRE(reply.at("lost") == 0);
            REQUIRE_FALSE(reply.at("events").empty());
            for (const auto& event : reply.at("events")) {
                auto job = event.get<JobEvent>();
                REQUIRE(job.job == id);
                states.push_back(std::move(job));
            }
            cursor = reply.at("cursor");
        } while (states.back().state == JobState::Accepted || states.back().state == JobState::Started ||
                 states.back().state == JobState::Progress);
        return states;
    }
};

}  // namespace

TEST_CASE("the Jobs tray clears finished command jobs on the drain and reports the removal") {
    Bench bench("clear-command-jobs");
    auto& session = *bench.session;
    const auto receipt = bench.start(Bench::reader(CommandOrigin::ui), "data.query", {{"sql", "SELECT 1"}});
    REQUIRE(session.follow_job(receipt).ok);
    const auto id = receipt.result().at("job").get<std::uint64_t>();
    const auto cursor = bench.ring->latest();
    session.request_clear_finished_jobs();
    REQUIRE(session.publish_frame()->jobs->size() == 1);
    const auto events = bench.read({{"cursor", cursor}, {"session", bench.ring->session()},
                                    {"kinds", {"job", "window"}}, {"follow", true}},
                                   Bench::reader(CommandOrigin::api, "", "observer")).at("events");
    REQUIRE(events.size() == 2);
    CHECK(events[0].at("job") == id);
    CHECK(events[0].at("state") == "removed");
    CHECK(events[1].at("command") == "window.clear_jobs");
    CHECK(session.publish_frame()->jobs->empty());
    const auto journal = read_journal(session.workspace() + "/journal/commands.jsonl");
    REQUIRE_FALSE(journal.events.empty());
    CHECK(journal.events.back().name == "window.clear_jobs");
    CHECK(journal.events.back().ok);
}

TEST_CASE("data.query publishes its page, SQL failure or cancellation on the job end") {
    Bench bench("query-end");
    const json page{{"sql", "SELECT 42 AS answer"}};
    SUBCASE("page") {
        const auto reply = bench.job("data.query", page);
        REQUIRE(reply.ok);
        CHECK(reply.result().at("rows") == json::array({json::array({42})}));
        CHECK(reply.result().at("columns").front().at("name") == "answer");
        CHECK(reply.result().at("total_rows") == 1);
        CHECK(reply.result().at("next_cursor").is_null());
        CHECK(reply.result().at("truncated") == false);
        CHECK(reply.result().contains("elapsed_ms"));
    }
    SUBCASE("failure") {
        CHECK(bench.job("data.query", {{"sql", "SELECT * FROM missing"}}).error.code == "data.sql_error");
    }
    SUBCASE("cancel") { CHECK(bench.job("data.query", page, true).error.code == "command.cancelled"); }
}

TEST_CASE("the queue follower and the event record share the query result") {
    Bench bench("query-follower");
    auto& queue = bench.session->queue();
    CommandInvocation query;
    query.name = "data.query";
    query.args = {{"sql", "SELECT 42 AS answer"}};
    auto future = queue.submit_following(std::move(query));
    while (future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        queue.wait_for_work();
        queue.drain();
    }
    const auto answer = future.get();
    REQUIRE_MESSAGE(answer.ok, answer.error.message);
    const auto read = bench.ring->snapshot({{EventKind::job}, {}, 0});
    REQUIRE(read.events.size() == 1);
    const auto& end = read.events.front().end;
    REQUIRE(end);
    CHECK(&answer.result() == &end->result());
    const auto held_jobs = bench.session->publish_frame()->jobs;
    REQUIRE(held_jobs->size() == 1);
    auto call = Bench::reader(CommandOrigin::ui);
    call.args = {{"kinds", {"job"}}, {"snapshot", true}};
    auto events = queue.submit(std::move(call));
    queue.drain();
    const auto held = events.get();
    REQUIRE(held.deferred);
    bench.session->request_clear_finished_jobs();
    queue.drain();
    CHECK(bench.session->publish_frame()->jobs->empty());
    CHECK(held_jobs->front().state == JobState::Done);
    const auto wire = json::parse(command_result_text(held));
    CHECK(wire.at("result").at("events").front().at("result") == answer.result());
    CHECK(&answer.result_text() == &end->result_text());
    CHECK(answer.result().at("rows") == json::array({json::array({42})}));
}

TEST_CASE("a job end gives its answer only to the submitting connection and the person, live and in a late snapshot") {
    Bench bench("job-owner");
    const auto person = Bench::reader(CommandOrigin::ui);
    // Two connections of one origin with one client name. The last one is a
    // side chat that restarted: its agent has a new token, thus a new
    // connection.
    CommandOrigin origin = CommandOrigin::mcp;
    std::string client;
    SUBCASE("outside agents") {}
    SUBCASE("browser pages") { origin = CommandOrigin::ui; client = "browser"; }
    SUBCASE("programs of the person") { origin = CommandOrigin::api; }
    SUBCASE("a side chat before and after a restart") { origin = CommandOrigin::agent; client = "chat"; }
    const auto first = Bench::reader(origin, client, "first");
    const auto second = Bench::reader(origin, client, "second");
    // The third one sends no identity, as a client of the shared token does.
    const auto shared = Bench::reader(CommandOrigin::mcp);
    // A page of rows, then a failure whose reason quotes the query.
    for (const char* sql : {"SELECT 42 AS answer", "SELECT * FROM missing"}) {
        CAPTURE(sql);
        for (const auto* owner : {&first, &second, &shared}) {
            CAPTURE(owner->connection);
            const auto cursor = bench.ring->latest();
            const auto receipt = bench.start(*owner, "data.query", {{"sql", sql}});
            const auto job = receipt.result().at("job");
            const auto end = bench.session->follow_job(receipt);
            // The last event of each read is the end. A late reader that
            // replays the record of the job gets the same end as a live reader.
            auto read_end = [&](const CommandInvocation& reader) {
                const auto live = bench.read({{"job", job}, {"cursor", cursor}, {"session", bench.ring->session()}},
                                             reader).at("events");
                const auto late = bench.read({{"job", job}, {"snapshot", true}}, reader).at("events");
                REQUIRE_FALSE(live.empty());
                REQUIRE(late.size() == 1);
                CHECK(late.back() == live.back());
                return live.back();
            };
            const json answered = read_end(person);
            if (end.ok) {
                CHECK(answered.at("state") == "done");
                CHECK(answered.at("result") == end.result());
            } else {
                CHECK(answered.at("state") == "failed");
                CHECK(answered.at("code") == end.error.code);
                CHECK(answered.at("reason") == end.error.message);
            }
            const json hidden = without_answer(json::array({answered})).front();
            for (const auto* reader : {&first, &second, &shared}) {
                CAPTURE(reader->connection);
                CHECK(read_end(*reader) == (reader == owner && owner != &shared ? answered : hidden));
            }
        }
    }
}

TEST_CASE("only the submitting connection and the person cancel a command job") {
    Bench bench("job-cancel-owner");
    const auto first = Bench::reader(CommandOrigin::mcp, {}, "first");
    const auto second = Bench::reader(CommandOrigin::mcp, {}, "second");
    // The lock of the workspace holds the worker, thus the job stays open
    // until this test cancels it.
    std::error_code ec;
    auto hold = std::make_unique<caliper_workspace::WorkspaceLock>(bench.session->workspace(), ec);
    REQUIRE_FALSE(ec);
    const auto scan = bench.start(first, "instrument.list", json::object());
    const auto receipt = bench.start(first, "data.query", {{"sql", "SELECT 42 AS answer"}});
    const auto job = receipt.result().at("job").get<std::uint64_t>();
    auto cancel = [&](CommandInvocation caller) {
        caller.name = "job.cancel";
        caller.args = {{"job", job}};
        return bench.session->invoke(std::move(caller));
    };
    for (const auto& other : {second, Bench::reader(CommandOrigin::mcp), Bench::reader(CommandOrigin::ui, "browser", "page")})
        CHECK(cancel(other).error.code == "command.not_allowed");
    CommandInvocation caller = first;
    SUBCASE("the submitter") {}
    SUBCASE("the person") { caller = Bench::reader(CommandOrigin::ui); }
    const auto stopped = cancel(caller);
    REQUIRE_MESSAGE(stopped.ok, stopped.error.message);
    CHECK(stopped.result().at("requested") == true);
    hold.reset();
    CHECK(bench.session->follow_job(receipt).error.code == "command.cancelled");
    CHECK(bench.session->follow_job(scan).ok);
}

TEST_CASE("the label of a command job names its argument only to the submitter and the person") {
    Bench bench("job-label");
    // A loader run of an agent waits for a card, and one of a browser page does not.
    const auto owner = Bench::reader(CommandOrigin::ui, "browser", "first");
    const auto receipt = bench.start(owner, "loader.run", {{"id", "private_name"}});
    bench.session->follow_job(receipt);
    auto labels = [&](const CommandInvocation& reader) {
        std::vector<std::string> out;
        const json page = bench.read({{"job", receipt.result().at("job")}}, reader);
        for (const auto& event : page.at("events")) out.push_back(event.at("label"));
        REQUIRE_FALSE(out.empty());
        return out;
    };
    for (const auto& label : labels(owner)) CHECK(label == "loader.run private_name");
    for (const auto& label : labels(Bench::reader(CommandOrigin::ui))) CHECK(label == "loader.run private_name");
    for (const auto& label : labels(Bench::reader(CommandOrigin::ui, "browser", "second"))) CHECK(label == "loader.run");
}

TEST_CASE("each job descriptor starts a job for its example") {
    // Refuse work after admission to exercise every handler without writing example files.
    Bench bench("declared-jobs", EventRing::kCapacity, Bench::refuse);
    session_test::ok(*bench.session, "blueprint.new");
    for (const auto& row : command_table()) {
        if (row.job != JobUse::always) continue;
        CAPTURE(row.name);
        CommandInvocation inv;
        inv.name = row.name;
        inv.args = row.examples.front();
        auto receipt = bench.session->invoke(std::move(inv));
        REQUIRE_MESSAGE(receipt.ok, receipt.error.message);
        REQUIRE(receipt.result().contains("job"));
        CHECK_FALSE(bench.session->follow_job(receipt).ok);
    }
}

TEST_CASE("a refused worker fails each job with one end and leaves the session usable") {
    bool refused = false;
    const auto worker = [&](std::function<void()> leg) {
        if (refused) Bench::refuse(leg);
        leg();
    };
    Bench bench("refused-worker", EventRing::kCapacity, worker);
    Session& session = *bench.session;
    session_test::ok(session, "blueprint.new", {{"title", "Draft"}});

    SUBCASE("a job of the person") {
        refused = true;
        CHECK(bench.job("instrument.save", {{"id", "unsaved"}}).error.code == "command.failed");
        CHECK(bench.job("piece.list", {{"from", "workspace"}}).error.code == "command.failed");
        session_test::ok(session, "blueprint.get");
        CHECK_FALSE(std::filesystem::exists(session.workspace() + "/instruments/unsaved"));
        refused = false;
        CHECK(bench.job("piece.list", {{"from", "workspace"}}).ok);
    }
    SUBCASE("an approved job") {
        REQUIRE(bench.job("instrument.save", {{"id", "draft"}}).ok);
        CommandInvocation save;
        save.name = "instrument.save";
        save.id = "approved-save";
        save.args = {{"id", "draft"}, {"overwrite", true}};
        save.origin = CommandOrigin::mcp;
        auto asked = session.queue().submit(std::move(save));
        session.queue().drain();
        const auto request = asked.get();
        REQUIRE(request.error.code == "command.needs_approval");
        refused = true;
        auto decide = session.queue().approve(request.approval, true);
        session.queue().drain();
        const auto decision = decide.get();
        CHECK(decision.id == "approved-save");
        CHECK(decision.error.code == "command.failed");
        CHECK(session.registry().pending_approvals().empty());
        const auto outcome = session.queue().approval_outcome(request.approval);
        REQUIRE(outcome);
        REQUIRE(outcome->ok);
        CHECK(outcome->result().contains("job"));
        session_test::ok(session, "blueprint.get");
    }
}

TEST_CASE("an immediate write and a history move get command.busy and a job waits, without a loss of history") {
    Bench bench("job-reservations");
    Session& session = *bench.session;
    auto submit = [&](std::string name, json args = json::object()) {
        CommandInvocation inv;
        inv.name = std::move(name);
        inv.args = std::move(args);
        return session.invoke(std::move(inv));
    };
    const json file{{"id", "draft"}};
    const json import{{"paths", {"points.csv"}}};
    session_test::write_text(session.workspace() + "/points.csv", "x\n1\n");
    session_test::ok(session, "blueprint.new");
    session_test::ok(session, "instrument.save", file);
    session_test::ok(session, "instrument.copy", {{"from", "draft"}, {"id", "copy"}});
    const auto loader = session_test::ok(session, "data.import", import).at("loaders").front().at("id");
    session_test::ok(session, "history.undo"); // The file copy and the loader import now flank the cursor.

    // Keep the scan in the worker and the import behind it until both checks finish.
    std::error_code error;
    auto lock = std::make_unique<caliper_workspace::WorkspaceLock>(session.workspace(), error);
    REQUIRE_FALSE(error);
    const auto scan = submit("instrument.list");
    REQUIRE(scan.ok);
    const auto id = scan.result().at("job").get<std::uint64_t>();
    const auto snapshot = bench.ring->snapshot({{EventKind::job}, {}, id});
    REQUIRE_FALSE(snapshot.events.empty());
    if (snapshot.events.front().fields.at("state") == "accepted")
        REQUIRE(bench.ring->wait(snapshot.cursor, {{EventKind::job}, {}, id}));
    const auto writer = submit("data.import", import);
    REQUIRE(writer.ok);
    auto refused = [](const CommandResult& result, const CommandResult& holder) {
        CHECK(result.error.code == "command.busy");
        const auto parsed = command_result_from_json(command_result_to_json(result));
        REQUIRE_FALSE(parsed.error);
        CHECK(parsed.result.error.job == holder.result().at("job").get<std::uint64_t>());
    };
    refused(submit("piece.copy", {{"as", "glow_points"}, {"name", "points"}}), scan);
    refused(submit("history.undo"), scan);
    // The deletion is a job, and it waits behind the import for the store writer.
    const auto removal = submit("loader.delete", {{"id", loader}});
    REQUIRE(removal.ok);
    REQUIRE(removal.result().contains("job"));
    // A job that waits for its claims ends in the turn of its cancellation.
    for (const auto* waiting : {&removal, &writer}) {
        REQUIRE(submit("job.cancel", waiting->result()).ok);
        CHECK(session.follow_job(*waiting).error.code == "command.cancelled");
    }
    lock.reset();
    REQUIRE(session.follow_job(scan).ok);
    CHECK(session.registry().history_state().can_undo);
    CHECK(session.registry().history_state().can_redo);
}

TEST_CASE("the headless follower drains a marker before the worker can finish the scan") {
    Bench bench("job-follow-order");
    Session& session = *bench.session;
    auto& queue = session.queue();
    std::error_code error;
    auto hold = std::make_unique<caliper_workspace::WorkspaceLock>(session.workspace(), error);
    REQUIRE_FALSE(error);
    const auto receipt = bench.start(Bench::reader(CommandOrigin::ui), "instrument.list", json::object());
    const auto id = receipt.result().at("job").get<std::uint64_t>();
    const EventFilter filter{{EventKind::job}, {}, id};
    const auto page = bench.ring->snapshot(filter);
    REQUIRE(page.events.size() == 1);
    if (page.events.front().fields.at("state") == "accepted") REQUIRE(bench.ring->wait(page.cursor, filter));

    CommandInvocation marker;
    marker.origin = CommandOrigin::ui;
    SUBCASE("success") {
        marker.name = "history.list";
        marker.args = json::object();
    }
    SUBCASE("cancellation after pickup") {
        marker.name = "job.cancel";
        marker.args = receipt.result();
    }
    const bool cancel = marker.name == "job.cancel";
    auto answer = queue.submit(std::move(marker));
    // Only follow pumps these two items. The scan needs the workspace
    // lock, so even cancellation must leave its end to the worker reply.
    queue.post_reply([&] {
        const auto result = answer.get();
        CHECK(result.ok);
        if (cancel) CHECK(result.result().at("requested") == true);
        const auto current = bench.ring->snapshot(filter);
        REQUIRE(current.events.size() == 1);
        CHECK(current.events.front().fields.at("state") == "started");
        CHECK_FALSE(current.events.front().end);
        hold.reset();
    });
    const auto followed = session.follow_job(receipt);
    CHECK(followed.ok == !cancel);
    if (cancel) CHECK(followed.error.code == "command.cancelled");
    const auto events = bench.ring->read(0, filter, EventRing::kCapacity).events;
    REQUIRE(events.size() == 3);
    CHECK(events[0].fields.at("state") == "accepted");
    CHECK(events[1].fields.at("state") == "started");
    const auto& terminal = events.back();
    CHECK(terminal.fields.at("state") == (cancel ? "cancelled" : "done"));
    REQUIRE(terminal.end);
    CHECK(command_result_to_json(*terminal.end) == command_result_to_json(followed));
}

TEST_CASE("only the headless owner outside a drain can follow a job receipt") {
    Bench bench("job-follow-owner");
    Session& session = *bench.session;
    const auto receipt = bench.start(Bench::reader(CommandOrigin::ui), "instrument.list", json::object());
    REQUIRE(session.follow_job(receipt).ok);
    auto foreign = std::async(std::launch::async, [&] {
        // Zero cannot name a job. A table lookup would report a missing job.
        const auto missing = CommandResult::success(receipt.id, {{"job", 0}});
        return std::make_pair(session.follow_job(receipt), session.follow_job(missing));
    });
    const auto [known, missing] = foreign.get();
    CHECK(known.error.code == "command.wrong_thread");
    CHECK(missing.error.code == "command.wrong_thread");
    session.queue().post_reply([&] {
        CHECK(session.follow_job(receipt).error.code == "command.wrong_thread");
    });
    REQUIRE(session.queue().drain() == 1);
    session.queue().bind_to_current_thread([](auto) { return true; });
    CHECK(session.follow_job(receipt).error.code == "command.wrong_thread");
}

TEST_CASE("a foreign close waits for the owner to publish a job end") {
    // The refusal posts a reply before the close request.
    Bench bench("foreign-close", EventRing::kCapacity, Bench::refuse);
    auto& queue = bench.session->queue();
    CommandInvocation query;
    query.name = "data.query";
    query.args = {{"sql", "SELECT 1"}};
    auto result = queue.submit_following(std::move(query));
    REQUIRE(queue.drain(1) == 1);
    std::thread closer([&] { queue.shutdown(End(EndReason::shutdown, "The test closed the queue.")); });
    while (!queue.is_shut_down()) {
        queue.wait_for_work();
        queue.drain();
    }
    closer.join();
    const auto end = result.get();
    const auto page = bench.ring->snapshot({{EventKind::job}});
    REQUIRE(page.events.size() == 1);
    CHECK(page.events.front().fields.at("code") == end.error.code);
}

TEST_CASE("a close before the reply of a refused worker gives the job one end") {
    Bench bench("refused-close", EventRing::kCapacity, Bench::refuse);
    auto& queue = bench.session->queue();
    CommandInvocation query;
    query.name = "data.query";
    query.args = {{"sql", "SELECT 1"}};
    auto end = queue.submit_following(std::move(query));
    REQUIRE(queue.drain(1) == 1);  // The refusal waits in the queue as a reply.
    queue.shutdown(End(EndReason::shutdown, "The test closed the queue."));  // The close goes before it.
    const auto result = end.get();
    CHECK(result.error.code == "command.cancelled");
    CHECK(result.error.message == "The test closed the queue.");
    const auto page = bench.ring->snapshot({{EventKind::job}});
    REQUIRE(page.events.size() == 1);
    CHECK(page.events.front().fields.at("code") == result.error.code);
}

TEST_CASE("shutdown resolves a local follower and publishes the same query cancellation") {
    Bench bench("query-shutdown");
    auto& queue = bench.session->queue();
    CommandInvocation query;
    query.name = "data.query";
    query.origin = CommandOrigin::ui;
    query.args = {{"sql", "SELECT 42"}};
    auto end = queue.submit_following(std::move(query));
    REQUIRE(queue.drain(1) == 1);
    queue.wait_for_work();  // The worker posted its reply. Only the final drain can commit it.
    queue.shutdown(End(EndReason::shutdown, "The test closed the queue."));
    const auto result = end.get();
    REQUIRE(result.error.code == "command.cancelled");
    const auto snapshot = bench.ring->snapshot({{EventKind::job}, {}});
    REQUIRE(snapshot.events.size() == 1);
    CHECK(snapshot.events.front().fields.at("state") == "cancelled");
    // The close ended the job, and the job event carries the statement of the close.
    CHECK(snapshot.events.front().fields.at("end") == "shutdown");
    CHECK(result.error.message == "The test closed the queue.");
    REQUIRE(snapshot.events.front().end);
    CHECK(snapshot.events.front().end->error.message == result.error.message);
}

TEST_CASE("a reader that waits at the close of the session reads the end of its job, and the session states its end last") {
    Bench bench("close-reader");
    auto& queue = bench.session->queue();
    // A scan holds the single worker behind the workspace lock, thus each
    // query waits for the worker and the close finds jobs of both kinds.
    std::error_code ec;
    auto hold = std::make_unique<caliper_workspace::WorkspaceLock>(bench.session->workspace(), ec);
    REQUIRE_FALSE(ec);
    auto submit = [&](const std::string& name, json args = json::object()) {
        CommandInvocation call;
        call.name = name;
        call.args = std::move(args);
        call.origin = CommandOrigin::ui;
        auto answer = queue.submit(std::move(call));
        queue.drain();
        return answer.get();
    };
    const auto scan = submit("instrument.list");
    REQUIRE(scan.ok);
    // The close ends the scan first, and the worker is then free while the
    // drain ends the queries one after another. The reader follows the last.
    for (int i = 0; i < 8; ++i) REQUIRE(submit("data.query", {{"sql", "SELECT 1"}}).ok);
    const auto query = submit("data.query", {{"sql", "SELECT 42"}});
    REQUIRE(query.ok);
    const auto id = query.result().at("job").get<std::uint64_t>();

    // The reader follows the query. Its first read finds no event, thus it
    // waits in the ring, or it enters the wait after the close. Both orders
    // give the same answer, because the wait starts at its cursor.
    auto call = Bench::reader(CommandOrigin::ui);
    call.args = {{"job", id}, {"cursor", bench.ring->latest()}, {"session", bench.ring->session()}, {"follow", true}};
    auto held = std::async(std::launch::async, [&] { return wait_for_events(queue, *bench.ring, call); });
    queue.wait_for_work();
    REQUIRE(queue.drain() == 1);

    REQUIRE(submit("session.close").result().at("closing") == true);
    // The scan can already be done. Admission stays closed in either state.
    CHECK(submit("history.list").error.code == "command.shutdown");
    const auto read = held.get();
    REQUIRE_MESSAGE(read.ok, read.error.message);
    REQUIRE(read.result().at("events").size() == 1);
    const auto& end = read.result().at("events").front();
    CHECK(end.at("state") == "cancelled");
    CHECK(end.at("end") == "shutdown");
    CHECK(end.at("reason") == "The person closed the workspace.");

    // Keep the file lock until the scan returns. Cancellation must wake the
    // worker even if the other owner never releases its lock.
    while (!queue.is_shut_down()) {
        queue.wait_for_work();
        queue.drain();
    }
    hold.reset();
    const auto scanned = bench.ring->snapshot({{EventKind::job}, {}, scan.result().at("job").get<std::uint64_t>()});
    REQUIRE_FALSE(scanned.events.empty());
    CHECK(scanned.events.back().fields.at("end") == "shutdown");
    const auto all = bench.ring->read(0, {}, 1000);
    REQUIRE_FALSE(all.events.empty());
    CHECK(all.events.back().kind == EventKind::session);
    CHECK(all.events.back().fields.at("end") == "normal");
    for (const auto& event : all.events)
        if (event.fields.value("state", "") == "started") CHECK(event.fields.at("job") == scan.result().at("job"));
    CHECK(submit("history.list").error.code == "command.shutdown");
}

TEST_CASE("instrument.list publishes its scan, workspace failure or cancellation") {
    Bench bench("instrument-scan");
    const json args{{"include_occupied", true}};
    SUBCASE("empty workspace") {
        const auto reply = bench.job("instrument.list", args);
        REQUIRE(reply.ok);
        CHECK(reply.result() == json{{"instruments", json::array()}, {"occupied_ids", json::array()}});
    }
    SUBCASE("unreadable folder") {
        const auto folder = bench.session->workspace() + "/instruments";
        std::filesystem::rename(folder, folder + ".original");
        session_test::write_text(folder, "not a directory");
        CHECK_FALSE(bench.job("instrument.list", args).ok);
    }
    SUBCASE("cancel") { CHECK_FALSE(bench.job("instrument.list", args, true).ok); }
}

TEST_CASE("piece.list publishes its workspace entries, refusal or cancellation") {
    Bench bench("piece-scan");
    const json args{{"from", "workspace"}};
    SUBCASE("empty workspace") {
        const auto reply = bench.job("piece.list", args);
        REQUIRE(reply.ok);
        CHECK(reply.result().at("pieces").empty());
        CHECK(reply.result().at("modules").is_array());
    }
    SUBCASE("refusal") {
        Bench refused("piece-scan-refused", EventRing::kCapacity, Bench::refuse);
        CHECK(refused.job("piece.list", args).error.code == "command.failed");
    }
    SUBCASE("cancel") { CHECK_FALSE(bench.job("piece.list", args, true).ok); }
}

TEST_CASE("piece.remove reports the detached version, missing version or cancellation") {
    Bench bench("piece-removal");
    const json args{{"name", "chart"}, {"version", 1}};
    const auto folder = bench.session->workspace() + "/pieces/chart/1";
    std::filesystem::create_directories(folder);
    SUBCASE("remove") {
        auto removed = bench.job("piece.remove", args);
        REQUIRE(removed.ok);
        CHECK(removed.result() == json{{"name", "chart"}, {"version", 1}, {"removed", true}});
        CHECK_FALSE(std::filesystem::exists(folder));
    }
    SUBCASE("missing version") {
        CHECK(bench.job("piece.remove", {{"name", "chart"}, {"version", 2}}).error.code == "piece.not_found");
    }
    SUBCASE("cancel") {
        CHECK_FALSE(bench.job("piece.remove", args, true).ok);
        CHECK(std::filesystem::exists(folder));
    }
}

TEST_CASE("piece.remove deletes a fork but preserves the version of a saved instrument after an update") {
    Bench bench("piece-fork-removal");
    auto& session = *bench.session;
    using session_test::ok;
    const json piece{{"name", "glow"},
                     {"draw", {{"camera", "none"}, {"passes", {{{"kind", "render"}, {"fragment", "shade"}}}}}},
                     {"files", {{"draw", "@fragment fn shade() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }"}}}};
    const auto original = ok(session, "piece.update", {{"piece", piece}});
    const json pin{{"from", "workspace"}, {"name", "glow"}, {"version", original.at("version")}};
    ok(session, "blueprint.new");
    ok(session, "panel.create", {{"id", "world"}, {"primitive", "scene"}, {"bind", {{"scene", "live:model"}}}});
    ok(session, "program.create", {{"id", "field"}, {"panel", "world"}, {"piece", pin}});
    ok(session, "instrument.save", {{"id", "original"}});
    ok(session, "instrument.open", {{"id", "original"}});

    auto copy = pin;
    copy["as"] = "glow_local";
    const auto fork = ok(session, "piece.copy", copy);
    const auto removed = bench.job("piece.remove", {{"name", fork.at("name")}, {"version", fork.at("version")}});
    REQUIRE(removed.ok);
    CHECK(removed.result().at("removed") == true);
    const std::filesystem::path workspace(session.workspace());
    CHECK_FALSE(std::filesystem::exists(workspace / fork.at("path").get<std::string>()));

    // The open program moves to the next version. The saved instrument still pins the first.
    const auto next = ok(session, "piece.update", {{"piece", piece}, {"base_version", pin.at("version")}});
    REQUIRE(next.at("version") != pin.at("version"));
    const auto refused = bench.job("piece.remove", pin);
    CHECK(refused.error.code == "piece.in_use");
    const auto listed = bench.job("piece.list", {{"from", "workspace"}});
    REQUIRE(listed.ok);
    const auto& versions = listed.result().at("pieces");
    REQUIRE(versions.size() == 2);
    CHECK(versions.at(0).at("instruments") == json::array({"original"}));
    CHECK(versions.at(0).at("pinned_by").empty());
    CHECK(versions.at(1).at("pinned_by") == json::array({"field"}));
    for (const auto& version : {original, next}) {
        const auto file = workspace / version.at("path").get<std::string>() / "draw.wgsl";
        CHECK(session_test::read_text(file.string()) == piece.at("files").at("draw"));
    }
}

TEST_CASE("data.import reports recipes, rejected paths, refusal or cancellation") {
    Bench bench("import-end");
    session_test::write_text(bench.session->workspace() + "/points.csv", "x\n1\n");
    const json args{{"paths", {"points.csv", "missing.csv"}}};
    SUBCASE("one readable path") {
        const auto reply = bench.job("data.import", args);
        REQUIRE(reply.ok);
        CHECK(reply.result().at("loaders").front().at("ran") == true);
        CHECK(reply.result().at("refused").front().at("path") == "missing.csv");
    }
    SUBCASE("refusal") {
        Bench refused("import-refused", EventRing::kCapacity, Bench::refuse);
        CHECK(refused.job("data.import", args).error.code == "command.failed");
    }
    SUBCASE("cancel") {
        CHECK_FALSE(bench.job("data.import", args, true).ok);
        CHECK(bench.session->store().list().empty());
    }
}

TEST_CASE("loader.run reports the committed sources, missing loader or cancellation") {
    Bench bench("loader-run-end");
    const json args{{"id", "points"}};
    session_test::write_text(bench.session->workspace() + "/points.csv", "x\n1\n");
    session_test::ok(*bench.session, "data.import", {{"paths", {"points.csv"}}, {"run", false}});
    SUBCASE("run") {
        const auto reply = bench.job("loader.run", args);
        REQUIRE(reply.ok);
        CHECK(reply.result().at("outputs").front().at("id") == "table:points");
        CHECK(reply.result().at("id") == "points");
        CHECK(reply.result().contains("elapsed_ms"));
    }
    SUBCASE("missing loader") {
        CHECK(bench.job("loader.run", {{"id", "missing"}}).error.code == "loader.not_found");
    }
    SUBCASE("cancel") {
        CHECK_FALSE(bench.job("loader.run", args, true).ok);
        CHECK(bench.session->store().sources().empty());
    }
}

const std::string points_recipe =
    R"(caliper_loader = 0
[loader]
id = "points"
[input]
path = "points.csv"
[[output]]
name = "points"
)";

TEST_CASE("loader.create reports the new recipe, parse error or cancellation") {
    Bench bench("loader-create-end");
    const json args{{"text", points_recipe}};
    SUBCASE("create") {
        const auto reply = bench.job("loader.create", args);
        REQUIRE(reply.ok);
        CHECK(reply.result() == json{{"id", "points"}, {"outputs", json::array()}});
    }
    SUBCASE("invalid text") {
        CHECK(bench.job("loader.create", {{"text", "invalid"}}).error.code == "loader.invalid");
    }
    SUBCASE("cancel") {
        CHECK_FALSE(bench.job("loader.create", args, true).ok);
        CHECK(bench.session->store().list().empty());
    }
}

TEST_CASE("loader.update reports the saved recipe, missing loader or cancellation") {
    Bench bench("loader-update-end");
    const json args{{"id", "points"}, {"text", points_recipe}};
    SUBCASE("update") {
        session_test::ok(*bench.session, "loader.create", {{"text", points_recipe}});
        const auto reply = bench.job("loader.update", args);
        REQUIRE(reply.ok);
        CHECK(reply.result() == json{{"id", "points"}, {"outputs", json::array()}});
    }
    SUBCASE("missing loader") { CHECK(bench.job("loader.update", args).error.code == "loader.not_found"); }
    SUBCASE("cancel") { CHECK_FALSE(bench.job("loader.update", args, true).ok); }
}

TEST_CASE("instrument.save reports published paths, conflict or cancellation") {
    Bench bench("instrument-save");
    session_test::ok(*bench.session, "blueprint.new", {{"title", "Draft"}});
    const json args{{"id", "draft"}};
    SUBCASE("save") {
        const auto saved = bench.job("instrument.save", args);
        REQUIRE(saved.ok);
        CHECK(saved.result() == json{{"id", "draft"}, {"manifest", "instruments/draft/draft.caliper.toml"},
                                   {"blueprint", "instruments/draft/draft.blueprint.toml"}});
    }
    SUBCASE("already saved") {
        session_test::ok(*bench.session, "instrument.save", args);
        CHECK(bench.job("instrument.save", args).error.code == "instrument.exists");
    }
    SUBCASE("cancel") {
        CHECK_FALSE(bench.job("instrument.save", args, true).ok);
        CHECK(bench.session->open_blueprint()->dirty);
    }
}

TEST_CASE("instrument.copy reports the affected instrument, missing files or cancellation") {
    Bench bench("instrument-copy");
    session_test::ok(*bench.session, "blueprint.new", {{"title", "Draft"}});
    session_test::ok(*bench.session, "instrument.save", {{"id", "draft"}});
    const json args{{"from", "draft"}, {"id", "another"}};
    SUBCASE("copy") {
        const auto changed = bench.job("instrument.copy", args);
        REQUIRE(changed.ok);
        CHECK(changed.result() == json{{"id", "another"}});
    }
    SUBCASE("another writer takes the destination after the scan") {
        const auto scan = bench.job("instrument.list", {{"include_occupied", true}});
        REQUIRE(scan.ok);
        REQUIRE(scan.result().at("occupied_ids") == json::array({"draft"}));
        const auto folder = bench.session->workspace() + "/instruments/another";
        REQUIRE(std::filesystem::create_directory(folder));
        CHECK(bench.job("instrument.copy", args).error.code == "instrument.exists");
        CHECK(std::filesystem::is_empty(folder));
    }
    SUBCASE("missing source") { CHECK_FALSE(bench.job("instrument.copy", {{"from", "missing"}, {"id", "another"}}).ok); }
    SUBCASE("cancel") {
        CHECK_FALSE(bench.job("instrument.copy", args, true).ok);
        CHECK(std::filesystem::exists(bench.session->workspace() + "/instruments/draft"));
        CHECK_FALSE(std::filesystem::exists(bench.session->workspace() + "/instruments/another"));
    }
}

TEST_CASE("instrument.rename reports the affected instrument, missing files or cancellation") {
    Bench bench("instrument-rename");
    session_test::ok(*bench.session, "blueprint.new", {{"title", "Draft"}});
    session_test::ok(*bench.session, "instrument.save", {{"id", "draft"}});
    const json args{{"id", "draft"}, {"to", "another"}};
    SUBCASE("rename") {
        const auto changed = bench.job("instrument.rename", args);
        REQUIRE(changed.ok);
        CHECK(changed.result() == json{{"id", "another"}});
    }
    SUBCASE("missing source") { CHECK_FALSE(bench.job("instrument.rename", {{"id", "missing"}, {"to", "another"}}).ok); }
    SUBCASE("cancel") {
        CHECK_FALSE(bench.job("instrument.rename", args, true).ok);
        CHECK(std::filesystem::exists(bench.session->workspace() + "/instruments/draft"));
        CHECK_FALSE(std::filesystem::exists(bench.session->workspace() + "/instruments/another"));
    }
}

TEST_CASE("instrument.remove reports the affected instrument, missing files or cancellation") {
    Bench bench("instrument-remove");
    session_test::ok(*bench.session, "blueprint.new", {{"title", "Draft"}});
    session_test::ok(*bench.session, "instrument.save", {{"id", "draft"}});
    const json args{{"id", "draft"}};
    SUBCASE("remove") {
        const auto changed = bench.job("instrument.remove", args);
        REQUIRE(changed.ok);
        CHECK(changed.result() == json{{"id", "draft"}});
    }
    SUBCASE("missing source") { CHECK_FALSE(bench.job("instrument.remove", {{"id", "missing"}}).ok); }
    SUBCASE("cancel") {
        CHECK_FALSE(bench.job("instrument.remove", args, true).ok);
        CHECK(std::filesystem::exists(bench.session->workspace() + "/instruments/draft"));
        CHECK_FALSE(std::filesystem::exists(bench.session->workspace() + "/instruments/another"));
    }
}

TEST_CASE("events.wait reports an ordered job with one result even after the worker exits") {
    Bench bench("job-result");
    std::promise<void> exited;
    auto id = bench.jobs.submit("export", [](void* user, const CaliperJobControl* control) {
        static_cast<std::promise<void>*>(user)->set_value_at_thread_exit();
        control->progress(control, 1.0f, "written");
    }, &exited);
    REQUIRE(id);
    const auto states = bench.through_end(id);
    exited.get_future().wait();
    // A final read after thread exit also catches any second end.
    CHECK(bench.read(json::object()).at("events").size() == states.size());
    REQUIRE(states.size() == 4);  // Acceptance, start, one report, one end.
    CHECK(states[0].state == JobState::Accepted);
    CHECK(states[1].state == JobState::Started);
    CHECK(states[2].state == JobState::Progress);
    CHECK(states[2].message == "written");
    CHECK(states[3].state == JobState::Done);
    CHECK(states[3].message == "written");
    const auto before_clear = bench.ring->latest();
    bench.jobs.clear_finished();
    const auto changes = bench.read({{"cursor", before_clear}, {"session", bench.ring->session()}});
    REQUIRE(changes.at("events").size() == 1);
    CHECK(changes.at("events")[0].get<JobEvent>().state == JobState::Removed);
    CHECK(bench.read({{"snapshot", true}}).at("events").empty());
}

TEST_CASE("a late reader receives current state after rollover and resumes at the same cursor") {
    // One job slot forces the start to replace acceptance in history.
    Bench bench("job-late", 1);
    const AppEvent app{AppPage::Live, "demo", {}, true, "source", "run-id"};
    bench.ring->publish_frame(app);
    std::promise<void> entered;
    std::promise<void> release;
    auto submitted = bench.jobs.submit("held", [&entered, resume = release.get_future().share()] {
        entered.set_value();
        resume.wait();
    });
    REQUIRE(submitted.refusal.empty());
    entered.get_future().wait();
    const auto snapshot = bench.read({{"snapshot", true}});
    release.set_value();
    REQUIRE(snapshot.at("events").size() == 2);  // One app and one job.
    CHECK(snapshot.at("events")[0].get<AppEvent>().attachment == app.attachment);
    CHECK(snapshot.at("events")[1].get<JobEvent>().state == JobState::Started);
    const auto rest = bench.through_end(submitted.id, snapshot.at("cursor"));
    REQUIRE(rest.size() == 1);
    CHECK(rest.front().state == JobState::Done);
}

TEST_CASE("events.wait reports cancellation only after the callback returns") {
    Bench bench("job-cancel");
    std::promise<void> release;
    auto resume = release.get_future();
    const auto id = bench.jobs.submit("cancel", [](void* user, const CaliperJobControl* ctl) {
        static_cast<std::future<void>*>(user)->wait();
        ctl->cancelled(ctl);
    }, &resume);
    REQUIRE(id);
    bench.jobs.request_cancel(id);
    const auto pending = bench.read({{"snapshot", true}});
    release.set_value();
    const auto before = pending.at("events").at(0).get<JobEvent>();
    CHECK((before.state == JobState::Accepted || before.state == JobState::Started));
    const auto states = bench.through_end(id);
    REQUIRE(states.size() == 3);  // No progress reports before the end.
    CHECK(states.back().state == JobState::Cancelled);
    CHECK_FALSE(states.back().reason.empty());
}

TEST_CASE("a host job reports the first request that cancelled it") {
    Bench bench("host-job-end");
    std::promise<void> release;
    auto resume = release.get_future();
    const auto id = bench.jobs.submit("worker", [](void* data, const CaliperJobControl* ctl) {
        static_cast<std::future<void>*>(data)->wait();
        ctl->cancelled(ctl);
    }, &resume);
    REQUIRE(id);
    std::string expected = "shutdown";
    SUBCASE("the session closes first") { bench.jobs.cancel_all(); }
    SUBCASE("a client cancels first") {
        bench.jobs.request_cancel(id);
        expected = "cancelled";
    }
    bench.jobs.cancel_all();
    release.set_value();
    const auto states = bench.through_end(id);
    REQUIRE(states.back().state == JobState::Cancelled);
    const auto events = bench.read(json::object()).at("events");
    CHECK(events.back().at("end") == expected);
}

TEST_CASE("events.wait carries the worker failure reason") {
    Bench bench("job-failed");
    auto submitted = bench.jobs.submit("read", [] { throw std::runtime_error("Missing input"); });
    REQUIRE(submitted.refusal.empty());
    const auto states = bench.through_end(submitted.id);
    REQUIRE(states.size() == 3);  // No progress reports before the end.
    CHECK(states.back().state == JobState::Failed);
    CHECK(states.back().reason.find("Missing input") != std::string::npos);
    const auto late = bench.read({{"snapshot", true}});
    REQUIRE(late.at("events").size() == 1);
    CHECK(late.at("events")[0].get<JobEvent>().reason == states.back().reason);
}

TEST_CASE("the frame boundary replaces the entire attachment and repeated frames add no change") {
    Bench bench("app-change");
    AppEvent app{AppPage::Blueprint, "demo", "model", true, "source", "run-id"};
    bench.ring->publish_frame(app);
    const auto initial = bench.read({{"snapshot", true}});
    bench.ring->publish_frame(app);
    bench.ring->publish_frame(AppEvent{AppPage::Landing, "demo", {}, false, {}, {}});
    const auto changes = bench.read({{"cursor", initial.at("cursor")}, {"session", initial.at("session")},
                                     {"kinds", {event_kind_name(EventKind::app)}}});
    REQUIRE(changes.at("events").size() == 1);
    const auto after = changes.at("events")[0].get<AppEvent>();
    CHECK(after.page == AppPage::Landing);
    CHECK_FALSE(after.attached);
    CHECK(after.attachment.empty());
    CHECK(after.run.empty());
    CHECK(after.instrument.empty());
}

TEST_CASE("a child job can send its final progress and result together") {
    Bench bench("job-child-result");
    caliper_host::JobSystem::JobView view;
    view.label = "worker";
    view.running = true;
    const auto id = bench.jobs.add_remote_view(view, bench.jobs.workspace()).id;
    REQUIRE(id);
    view.progress = 1.0f;  // The child finished all the work before its next update.
    view.message = "complete";
    view.running = false;
    bench.jobs.update_remote_view(id, view);
    const auto states = bench.through_end(id);
    REQUIRE(states.size() == 4);  // Acceptance, start, last progress and result.
    CHECK(states[2].state == JobState::Progress);
    CHECK(states[2].progress == view.progress);
    CHECK(states[3].state == JobState::Done);
    CHECK(states[3].message == view.message);
}

TEST_CASE("a child job confirms cancellation once even if its process disconnects") {
    Bench bench("job-child");
    caliper_host::JobSystem::JobView view;
    view.label = "worker";
    view.running = true;
    const auto id = bench.jobs.add_remote_view(view, bench.jobs.workspace()).id;
    REQUIRE(id);
    bench.jobs.request_cancel(id);
    REQUIRE(bench.jobs.update_remote_view(id, view));
    view.running = false;
    view.cancelled = true;
    bench.jobs.update_remote_view(id, view);
    bench.jobs.disconnect_remote_view(id);
    const auto states = bench.through_end(id);
    REQUIRE(states.size() == 3);  // An unchanged status request adds no progress.
    CHECK(states.back().state == JobState::Cancelled);
}

TEST_CASE("a failed open leaves the job stream available") {
    Bench bench("busy-owner");
    SessionOptions options;
    options.events = bench.ring;
    const auto busy = Session::open(caliper_test::format_checks, bench.session->workspace(), std::move(options));
    REQUIRE(busy.error.code == caliper_codes::kSessionStateOwned);
    std::promise<void> exited;
    const auto job = bench.jobs.submit("scan", [&] { exited.set_value_at_thread_exit(); });
    REQUIRE(job.refusal.empty());
    exited.get_future().wait();
    const auto snapshot = bench.read({{"snapshot", true}});
    REQUIRE(snapshot.at("events").size() == 1);
    CHECK(snapshot.at("events")[0].get<JobEvent>().state == JobState::Done);
}

TEST_CASE("a progress flood retains the latest value and leaves an approval readable") {
    // Acceptance, start, one progress value and one end must fit.
    constexpr std::size_t slots = 4;
    Bench bench("progress", slots);
    const auto card = session_test::invoke(*bench.session, "run.set_param", {{"name", "lr"}, {"value", 0.01}},
                                           CommandOrigin::mcp);
    REQUIRE_FALSE(card.approval.empty());
    std::promise<void> exited;
    const auto id = bench.jobs.submit("batches", [](void* user, const CaliperJobControl* ctl) {
        static_cast<std::promise<void>*>(user)->set_value_at_thread_exit();
        // More reports than slots would evict even the start without replacement.
        for (std::size_t i = 0; i <= slots; ++i)
            ctl->progress(ctl, static_cast<float>(i) / slots, nullptr);
    }, &exited);
    REQUIRE(id);
    exited.get_future().wait();
    const auto reply = bench.read(json::object());
    CHECK(reply.at("lost") == 0);
    const auto& events = reply.at("events");
    REQUIRE(events.size() == slots + 1);
    CHECK(events.front().at("approval") == card.approval);
    CHECK(events[3].get<JobEvent>().state == JobState::Progress);
    CHECK(events[3].get<JobEvent>().progress == 1.0f);
}

TEST_CASE("a cancel request that crosses success cannot replace the worker end") {
    Bench bench("late-cancel");
    std::promise<void> complete, release;
    const auto job = bench.jobs.submit("export", [&complete, resume = release.get_future().share()] {
        complete.set_value();
        resume.wait();
    });
    REQUIRE(job.refusal.empty());
    complete.get_future().wait();
    bench.jobs.request_cancel(job.id);
    release.set_value();
    CHECK(bench.through_end(job.id).back().state == JobState::Done);
}

TEST_CASE("follow through the command queue returns the frame or releases a disconnected reader") {
    Bench bench("follow");
    std::atomic<bool> disconnected{false};
    auto& queue = bench.session->queue();
    auto pending = std::async(std::launch::async, [&] {
        CommandInvocation call;
        call.origin = CommandOrigin::api;
        call.name = "events.wait";
        call.args = {{"follow", true}, {"kinds", {"app"}}};
        return wait_for_events(queue, *bench.ring, std::move(call), &disconnected);
    });
    queue.wait_for_work();
    queue.drain();
    // Publication and disconnect both persist across entry into the wait.
    // The first drain proves that the initial read saw no frame.
    SUBCASE("frame publication") {
        bench.ring->publish_frame({AppPage::Live, "demo", {}, true, "live", {}});
        queue.wait_for_work();
        queue.drain();
        const auto result = pending.get();
        REQUIRE(result.ok);
        CHECK(result.result().at("events").at(0).get<AppEvent>().attachment == "live");
    }
    SUBCASE("disconnect") {
        bench.ring->cancel_wait(disconnected);
        CHECK(pending.get().ok);
    }
    CHECK(bench.ring->waiting() == 0);
}

TEST_CASE("Home stops only the workers of the instrument that owns the page") {
    caliper_host::JobSystem jobs;
    auto page = std::make_shared<caliper_host::JobOwner>();
    struct Worker {
        std::promise<void> started, release, returned;
        bool cancelled = false;
    } instrument, unrelated;
    auto fn = [](void* data, const CaliperJobControl* ctl) {
        auto& worker = *static_cast<Worker*>(data);
        worker.returned.set_value_at_thread_exit();
        worker.started.set_value();
        worker.release.get_future().get();
        worker.cancelled = ctl->cancelled(ctl);
    };
    {
        caliper_host::JobOwnerScope scope(page);
        REQUIRE(jobs.submit_guarded("page", fn, &instrument));
    }
    instrument.started.get_future().get();
    CHECK_FALSE(jobs.close_owner(page));
    {
        caliper_host::JobOwnerScope scope(page);
        CHECK_FALSE(jobs.submit_guarded("late", [](void*, const CaliperJobControl*) {}, nullptr));
    }
    const auto host = jobs.submit("workspace", fn, &unrelated);
    instrument.release.set_value();
    instrument.returned.get_future().get();
    CHECK(jobs.close_owner(page));
    CHECK(instrument.cancelled);
    REQUIRE(host);
    unrelated.started.get_future().get();
    CHECK(jobs.is_running(host));
    unrelated.release.set_value();
    unrelated.returned.get_future().get();
    jobs.reap_finished();
    CHECK_FALSE(unrelated.cancelled);
}

TEST_CASE("a shutdown request cannot publish a worker end before its return") {
    Bench bench("held");
    caliper_host::JobSystem jobs;
    jobs.set_events(bench.ring);
    std::promise<void> entered, release, exited;
    auto job = jobs.submit("held", [&, resume = release.get_future().share()] {
        exited.set_value_at_thread_exit();
        entered.set_value();
        resume.wait();
    });
    REQUIRE(job.refusal.empty());
    entered.get_future().wait();
    jobs.cancel_all();
    CHECK(jobs.workers_pending());
    const auto before_exit = bench.ring->latest();
    release.set_value();
    exited.get_future().wait();
    CHECK_FALSE(jobs.workers_pending());
    CHECK(bench.ring->latest() > before_exit);
    jobs.cancel_all_and_join();
    const auto events = bench.read(json::object()).at("events");
    REQUIRE(events.size() == 4);  // Acceptance, start, return and removal.
    // The callback did not observe the request. Its return was successful.
    CHECK(events[2].get<JobEvent>().state == JobState::Done);
    CHECK(events.back().get<JobEvent>().state == JobState::Removed);
}
