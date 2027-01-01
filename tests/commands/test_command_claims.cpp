// Resource claims of the command path, on a headless session. The test thread
// is the drain. A manual worker holds each worker leg until the test runs it,
// so each test fixes its interleaving and waits for no time. A drain that
// returns while a leg is still held proves that the drain did not wait for
// the worker.
#include "core/session/tests/helpers.h"
#include "protocol/caliper_codes.gen.h"
#include <core/session/frame_snapshot.h>
#include <core/session/shown_panel.h>
#include "../support/builder/panel.h"

#include <chrono>
#include <deque>
#include <functional>
#include <future>
#include <vector>

using namespace caliper_builder;
using nlohmann::json;

namespace {

const std::string points_recipe =
    R"(caliper_loader = 0
[loader]
id = "points"
[input]
path = "points.csv"
[[output]]
name = "points"
)";

struct Bench {
    std::deque<std::function<void()>> legs;
    std::shared_ptr<EventRing> ring = std::make_shared<EventRing>();
    std::unique_ptr<Session> session;

    explicit Bench(const std::string& name) {
        SessionOptions options;
        options.events = ring;
        options.job_worker = [this](std::function<void()> leg) { legs.push_back(std::move(leg)); };
        session = session_test::open_session(session_test::fresh_dir(name), std::move(options));
        session_test::write_text(session->workspace() + "/points.csv", "x\n1\n");
    }

    // One command through the queue. The drain runs on this thread and
    // returns the immediate result or the receipt of a job.
    CommandResult submit(const std::string& name, json args = json::object(), const std::string& group = {}) {
        CommandInvocation call;
        call.name = name;
        call.args = std::move(args);
        call.origin = CommandOrigin::ui;
        call.group = group;
        auto answer = session->queue().submit(std::move(call));
        session->queue().drain();
        return answer.get();
    }

    std::uint64_t job(const std::string& name, json args = json::object(), const std::string& group = {}) {
        const auto receipt = submit(name, std::move(args), group);
        REQUIRE_MESSAGE(receipt.ok, receipt.error.message);
        REQUIRE(receipt.result().contains("job"));
        return receipt.result().at("job").get<std::uint64_t>();
    }

    // The states of one job that the ring published, oldest first.
    std::vector<std::string> states(std::uint64_t id) {
        std::vector<std::string> out;
        for (const auto& event : ring->read(0, {{EventKind::job}, {}, id}, 1000).events)
            out.push_back(event.fields.at("state").get<std::string>());
        return out;
    }

    // Runs the oldest held leg as the worker would, then applies its reply.
    void run_leg() {
        REQUIRE_FALSE(legs.empty());
        auto leg = std::move(legs.front());
        legs.pop_front();
        leg();
        session->queue().drain();
    }

    // The end of a job whose last reply the drain applied.
    CommandResult end(std::uint64_t id) {
        const auto snapshot = ring->snapshot({{EventKind::job}, {}, id});
        REQUIRE_FALSE(snapshot.events.empty());
        REQUIRE(snapshot.events.back().end);
        return *snapshot.events.back().end;
    }

    json history() { return session_test::ok(*session, "history.list"); }
};

}  // namespace

TEST_CASE("an immediate command that needs a resource of an open job gets command.busy with the job ID") {
    Bench bench("claims-busy");
    const auto scan = bench.job("instrument.list");
    REQUIRE(bench.legs.size() == 1);
    // The scan holds the workspace files. The drain answers the write in its
    // own turn, while the leg of the scan is still held.
    const json copy{{"name", "points"}, {"as", "glow_points"}};
    const auto refused = bench.submit("piece.copy", copy);
    REQUIRE_FALSE(refused.ok);
    CHECK(refused.error.code == "command.busy");
    CHECK(refused.error.job == scan);
    CHECK(command_result_to_json(refused).at("error").at("job") == scan);
    CHECK(bench.legs.size() == 1);
    // A read that claims nothing runs beside the job.
    CHECK(bench.submit("history.list").ok);
    bench.run_leg();
    CHECK(bench.end(scan).ok);
    // After the end of the holder, the same command passes the claim table.
    const auto copied = bench.submit("piece.copy", copy);
    CHECK_MESSAGE(copied.ok, copied.error.message);
}

TEST_CASE("two write jobs on the loader store run in the order of their admission") {
    Bench bench("claims-order");
    const auto first = bench.job("loader.create", {{"text", points_recipe}});
    const auto second = bench.job("loader.run", {{"id", "points"}});
    // Only the first job has a leg. The second waits on the drain for the writer.
    REQUIRE(bench.legs.size() == 1);
    CHECK(bench.states(second) == std::vector<std::string>{"accepted"});
    bench.run_leg();
    CHECK(bench.end(first).ok);
    // The reply of the first job granted the writer to the second.
    REQUIRE(bench.legs.size() == 1);
    bench.run_leg();
    const auto ran = bench.end(second);
    REQUIRE_MESSAGE(ran.ok, ran.error.message);
    // The run saw the loader that the first job committed.
    CHECK(ran.result().at("outputs").front().at("id") == "table:points");
    CHECK(bench.states(second) == std::vector<std::string>{"accepted", "started", "done"});
}

TEST_CASE("a job that is cancelled before its start ends on the drain at once") {
    Bench bench("claims-cancel");
    const auto receipt = bench.submit("loader.create", {{"text", points_recipe}});
    REQUIRE(receipt.ok);
    const auto first = receipt.result().at("job").get<std::uint64_t>();
    const auto second = bench.job("loader.run", {{"id", "points"}});
    SUBCASE("while it waits for its claims") {
        CHECK(bench.submit("job.cancel", {{"job", second}}).result().at("requested") == true);
        CHECK(bench.states(second) == std::vector<std::string>{"accepted", "cancelled"});
        CHECK(bench.end(second).error.code == "command.cancelled");
        // The holder did not run, and it still completes.
        REQUIRE(bench.legs.size() == 1);
        bench.run_leg();
        CHECK(bench.end(first).ok);
        CHECK(bench.legs.empty());
    }
    SUBCASE("while its leg waits for a worker") {
        CHECK(bench.submit("job.cancel", {{"job", first}}).result().at("requested") == true);
        CHECK(bench.states(first) == std::vector<std::string>{"accepted", "cancelled"});
        CHECK(bench.session->store().list().empty());
        // The end of the first job released the writer to the second. The
        // withdrawn leg has no effect when the worker reaches it.
        REQUIRE(bench.legs.size() == 2);
        bench.run_leg();
        const auto followed = bench.session->follow_job(receipt);
        CHECK(followed.error.code == "command.cancelled");
        CHECK(command_result_to_json(followed) == command_result_to_json(bench.end(first)));
        CHECK(bench.states(first) == std::vector<std::string>{"accepted", "cancelled"});
        CHECK(bench.session->store().list().empty());
        bench.run_leg();
        CHECK(bench.end(second).error.code == "loader.not_found");
    }
}

TEST_CASE("an undo of an import is a job that holds the history until its reply") {
    Bench bench("claims-undo");
    const auto import = bench.job("data.import", {{"paths", {"points.csv"}}});
    bench.run_leg();
    REQUIRE(bench.end(import).ok);
    REQUIRE(bench.session->store().list().size() == 1);
    const json before = bench.history();
    REQUIRE(before.at("undo").size() == 1);

    const auto undo = bench.job("history.undo");
    REQUIRE(bench.legs.size() == 1);
    // The window thread has its receipt, and the store is as it was.
    CHECK(bench.session->store().list().size() == 1);
    CHECK(bench.history() == before);
    // An edit during the undo is refused with the job that holds the history.
    const auto edit = bench.submit("blueprint.new");
    CHECK(edit.error.code == "command.busy");
    CHECK(edit.error.job == undo);
    CHECK_FALSE(bench.session->open_blueprint());

    SUBCASE("a cancellation before the commit point leaves the history whole") {
        CHECK(bench.submit("job.cancel", {{"job", undo}}).result().at("requested") == true);
        CHECK(bench.end(undo).error.code == "command.cancelled");
        CHECK(bench.history() == before);
        CHECK(bench.session->store().list().size() == 1);
        // The history is free again.
        CHECK(bench.submit("blueprint.new").ok);
    }
    SUBCASE("the history moves at the reply") {
        bench.run_leg();
        const auto done = bench.end(undo);
        REQUIRE_MESSAGE(done.ok, done.error.message);
        CHECK(done.result().at("steps").size() == 1);
        CHECK(done.result().at("can_redo") == true);
        CHECK(bench.session->store().list().empty());
        CHECK(bench.history().at("undo").empty());
        // The redo is a job for the same reason, and it runs the import again.
        const auto redo = bench.job("history.redo");
        bench.run_leg();
        REQUIRE(bench.end(redo).ok);
        CHECK(bench.session->store().sources().size() == 1);
        CHECK(bench.history().at("undo").size() == 1);
    }
}

TEST_CASE("a failed loader run ends the whole redo in the same worker call") {
    Bench bench("claims-redo-run");
    const auto second = bench.session->workspace() + "/second.csv";
    session_test::write_text(second, "x\n2\n");
    const auto import = [&](const char* file) {
        const auto job = bench.job("data.import", {{"paths", {file}}}, "pair");
        bench.run_leg();
        REQUIRE(bench.end(job).ok);
    };
    import("points.csv");
    REQUIRE(bench.submit("blueprint.new", json::object(), "pair").ok);
    import("second.csv");
    const auto undo = bench.job("history.undo");
    while (!bench.legs.empty()) bench.run_leg();
    REQUIRE(bench.end(undo).ok);
    const auto before = bench.history();
    REQUIRE(session_test::fs::remove(second));

    const auto redo = bench.job("history.redo");
    bench.run_leg();
    // The first run succeeded, but the second can still fail.
    CHECK(bench.session->store().list().empty());
    CHECK(bench.session->store().sources().empty());
    CHECK(bench.session->open_blueprint());
    CHECK(bench.history() == before);
    bench.run_leg();
    CHECK(bench.legs.empty());
    while (!bench.legs.empty()) bench.run_leg();
    CHECK(bench.end(redo).error.code == caliper_codes::kLoaderNoMatch);
    CHECK_FALSE(bench.session->open_blueprint());
    CHECK(bench.history() == before);
}

TEST_CASE("a mixed redo publishes the imported rows and the open blueprint in one history step") {
    Bench bench("claims-redo-mixed");
    auto& session = *bench.session;
    const auto second = session.workspace() + "/second.csv";
    session_test::write_text(second, "x\n2\n");
    const auto import = [&](const json& paths) {
        const auto job = bench.job("data.import", {{"paths", paths}}, "pair");
        bench.run_leg();
        REQUIRE(bench.end(job).ok);
    };
    bool panel = false;
    SUBCASE("the panel reads the first of two imports") {
        import({"points.csv"});
        REQUIRE(bench.submit("blueprint.new", json::object(), "pair").ok);
        REQUIRE(bench.submit("source.add", {{"id", "points"}, {"catalog", "table:points"}}, "pair").ok);
        REQUIRE(bench.submit("panel.create", caliper_test::panel_args("p", "table", {{"rows", "points"}}), "pair").ok);
        import({"second.csv"});
        panel = true;
    }
    SUBCASE("a document record ends the step") {
        import({"points.csv", "second.csv"});
        REQUIRE(bench.submit("blueprint.new", json::object(), "pair").ok);
    }

    const auto check_rows = [&] {
        REQUIRE(session.store().list().size() == 2);
        CHECK(session.store().sample("table:points").value.at("rows") == json::array({json::array({1})}));
        CHECK(session.store().sample("table:second").value.at("rows") == json::array({json::array({2})}));
    };
    check_rows();
    const auto document = session.open_blueprint();
    REQUIRE(document);
    const auto original = bench.history();
    REQUIRE(original.at("undo").size() == 1);
    const auto undo = bench.job("history.undo");
    while (!bench.legs.empty()) bench.run_leg();
    REQUIRE(bench.end(undo).ok);
    REQUIRE_FALSE(session.open_blueprint());
    REQUIRE(session.store().list().empty());
    const auto undone = bench.history();

    if (panel) {
        // A later failure must discard the private edits and reverse blueprint.new.
        REQUIRE(session_test::fs::remove(second));
        const auto failed = bench.job("history.redo");
        bench.run_leg();
        bench.run_leg();
        REQUIRE(bench.end(failed).error.code == caliper_codes::kLoaderNoMatch);
        CHECK_FALSE(session.open_blueprint());
        CHECK(session.store().list().empty());
        CHECK(bench.history() == undone);
        session_test::write_text(second, "x\n2\n");
    }

    const auto redo = bench.job("history.redo");
    bench.run_leg();
    CHECK(session.store().list().empty());
    CHECK(bench.history() == undone);
    if (panel) {
        const auto open = session.open_blueprint();
        REQUIRE(open);
        const auto validation = session_test::ok(session, "blueprint.validate");
        const auto data = session.resolve("p");
        CHECK(validation.at("valid") == true);
        for (const auto& warning : validation.at("warnings"))
            CHECK(warning.at("code") != caliper_codes::kBlueprintUnresolvedSource);
        CHECK(open->blueprint.sources.empty());
        CHECK(open->blueprint.panels.empty());
        CHECK(data.error.code == caliper_codes::kPanelNotFound);
        const auto frame = session.publish_frame();
        REQUIRE(frame->page);
        CHECK(frame->page->shown.empty());
    }

    // The second import or the separate finish publishes the store.
    bench.run_leg();
    REQUIRE(bench.end(redo).ok);
    CHECK(bench.legs.empty());
    check_rows();
    REQUIRE(session.open_blueprint());
    CHECK(session.open_blueprint()->document_id == document->document_id);
    CHECK(session.open_blueprint()->text == document->text);
    CHECK(bench.history() == original);
    if (panel) {
        const auto data = session.resolve("p");
        REQUIRE_MESSAGE(data.error.ok(), data.error.message);
        REQUIRE(data.slots.size() == 1);
        CHECK(data.slots.front().values == json::array({json::array({1})}));
        const auto frame = session.publish_frame();
        REQUIRE(frame->page);
        REQUIRE(frame->page->shown.size() == 1);
        bench.run_leg();
        const auto shown = session.publish_frame()->page->shown.front();
        REQUIRE(shown->phase() == ShownPanel::Phase::settled);
        REQUIRE(shown->data());
        REQUIRE(shown->data()->slots.size() == 1);
        CHECK(shown->data()->slots.front().values == data.slots.front().values);
    }
}

TEST_CASE("the frame and page.snapshot discard a panel read after its input changes") {
    Bench bench("frame-query");
    auto& s = *bench.session;
    using Phase = ShownPanel::Phase;
    session_test::ok(s, "blueprint.new");
    session_test::ok(s, "source.add", {{"id", "points"}, {"sql", "SELECT 1 AS x"}});
    session_test::ok(s, "panel.create", caliper_test::panel_args("p", "table", {{"rows", "points"}}));
    const auto first = s.publish_frame();
    REQUIRE(first->page);
    REQUIRE(first->page->shown.size() == 1);
    CHECK(first->page->shown.front()->phase() == Phase::loading);
    REQUIRE(bench.legs.size() == 1);
    CHECK(bench.submit("catalog.list").ok);
    CHECK(s.publish_frame()->page == first->page);
    auto page = [&] {
        const auto answer = page_snapshot_from_json(session_test::ok(s, "page.snapshot"));
        REQUIRE_MESSAGE(answer.ok(), answer.why);
        REQUIRE(answer.snapshot.frame);
        REQUIRE(answer.snapshot.frame->shown.size() == 1);
        return answer.snapshot.frame->shown.front();
    };
    CHECK(page()->phase() == Phase::loading);
    // Change the input after the query, before the drain can adopt its reply.
    auto stale = std::move(bench.legs.front());
    bench.legs.pop_front();
    CommandInvocation edit;
    edit.name = "source.patch";
    edit.origin = CommandOrigin::ui;
    edit.args = {{"id", "points"}, {"patch", {{"sql", "SELECT 2 AS x"}}}};
    auto edited = s.queue().submit(std::move(edit));
    stale();
    s.queue().drain();
    REQUIRE(edited.get().ok);
    const auto changed = s.publish_frame();
    CHECK(changed->page->shown.front()->phase() == Phase::loading);
    CHECK(page()->phase() == Phase::loading);
    REQUIRE(bench.legs.size() == 1);
    bench.run_leg();
    const auto settled = s.publish_frame();
    const auto& panel = settled->page->shown.front();
    REQUIRE(panel->phase() == Phase::settled);
    REQUIRE(panel->data());
    REQUIRE(panel->data()->slots.size() == 1);
    CHECK(panel->data()->slots.front().values == json::array({json::array({2})}));
    const auto remote = page();
    REQUIRE(remote->data());
    CHECK(remote->data()->generation == panel->data()->generation);
    CHECK(remote->data()->slots.front().values == panel->data()->slots.front().values);
    CHECK(s.frame_snapshot()->page == settled->page);
    CHECK(bench.legs.empty());
    CHECK_FALSE(s.has_command_jobs());

    session_test::ok(s, "source.patch", {{"id", "points"}, {"patch", {{"sql", "SELECT 3 AS x"}}}});
    const auto held = s.publish_frame();
    CHECK(held->page->shown.front()->phase() == Phase::held);
    CHECK(held->page->shown.front()->data() == panel->data());
    CHECK(page()->phase() == Phase::held);
    REQUIRE(bench.legs.size() == 1);
    // Shutdown withdraws an unread input. A late executor has no claim on the session.
    bench.session.reset();
    bench.legs.front()();
    CHECK(panel->data()->slots.front().values == json::array({json::array({2})}));
}

TEST_CASE("the session publishes a frame while a catalog sample waits on the worker") {
    Bench bench("catalog-sample");
    REQUIRE(bench.submit("blueprint.new").ok);
    const auto import = bench.job("data.import", {{"paths", {"points.csv"}}});
    bench.run_leg();
    REQUIRE(bench.end(import).ok);
    const auto sample = bench.job("catalog.sample", {{"id", "table:points"}});
    REQUIRE(bench.legs.size() == 1);
    REQUIRE(bench.session->publish_frame()->page);
    CHECK(bench.submit("catalog.describe", {{"id", "table:points"}}).ok);
    bench.run_leg();
    const auto end = bench.end(sample);
    REQUIRE_MESSAGE(end.ok, end.error.message);
    CHECK(end.result().at("rows") == json::array({json::array({1})}));
}

TEST_CASE("a frame keeps the published catalog until the drain applies a loader deletion") {
    Bench bench("catalog-deletion");
    REQUIRE(bench.submit("blueprint.new").ok);
    const auto import = bench.job("data.import", {{"paths", {"points.csv"}}});
    bench.run_leg();
    REQUIRE(bench.end(import).ok);
    const auto frame = bench.session->publish_frame();
    REQUIRE(frame->page);
    const auto revision = frame->page->catalog_revision;
    const auto removal = bench.job("loader.delete", {{"id", "points"}});
    REQUIRE(bench.legs.size() == 1);
    CHECK(bench.submit("catalog.list").result().at("entries").size() == 1);
    CHECK(bench.session->publish_frame()->page->catalog_revision == revision);
    auto remove = std::move(bench.legs.front());
    bench.legs.pop_front();
    remove();
    // The writer removed the table. Its reply still waits for the drain.
    CHECK(bench.session->store().sources().empty());
    CHECK(bench.session->catalog().describe("table:points").entry.has_value());
    bench.session->queue().drain();
    REQUIRE(bench.end(removal).ok);
    CHECK(bench.submit("loader.list").result().at("loaders").empty());
    CHECK(bench.submit("catalog.list").result().at("entries").empty());
    CHECK(bench.session->publish_frame()->page->catalog_revision != revision);
    CHECK(frame->page->catalog_revision == revision);
}

TEST_CASE("an undo during a loader job gets command.busy and does not wait") {
    Bench bench("claims-undo-busy");
    const auto import = bench.job("data.import", {{"paths", {"points.csv"}}, {"run", false}});
    bench.run_leg();
    REQUIRE(bench.end(import).ok);
    const json before = bench.history();
    // The deletion holds the writer, and its reply files a step.
    const auto removal = bench.job("loader.delete", {{"id", "points"}});
    const auto undo = bench.submit("history.undo");
    CHECK(undo.error.code == "command.busy");
    CHECK(undo.error.job == removal);
    CHECK(bench.history() == before);
    bench.run_leg();
    REQUIRE(bench.end(removal).ok);
    // After the end of the holder the undo moves the step of the deletion.
    const auto again = bench.job("history.undo");
    bench.run_leg();
    REQUIRE(bench.end(again).ok);
    CHECK(bench.session->store().list().size() == 1);
    CHECK(bench.history().at("undo") == before.at("undo"));
}

TEST_CASE("a job command during a history job gets command.busy and does not save an old document") {
    Bench bench("claims-save-busy");
    session_test::ok(*bench.session, "blueprint.new");
    const auto import = bench.job("data.import", {{"paths", {"points.csv"}}});
    bench.run_leg();
    REQUIRE(bench.end(import).ok);
    const auto undo = bench.job("history.undo");
    bench.run_leg();
    REQUIRE(bench.end(undo).ok);

    const auto redo = bench.job("history.redo");
    REQUIRE(bench.legs.size() == 1);
    // A save gathers the document at admission. It must not wait behind the
    // redo and then write the document from before the redo.
    const auto save = bench.submit("instrument.save", {{"id", "draft"}});
    CHECK(save.error.code == "command.busy");
    CHECK(save.error.job == redo);
    // A job that reads claims no history, and it starts beside the redo.
    const auto query = bench.job("data.query", {{"sql", "SELECT 1"}});
    CHECK(bench.legs.size() == 2);
    while (!bench.legs.empty()) bench.run_leg();
    REQUIRE(bench.end(redo).ok);
    CHECK(bench.end(query).ok);
    // After the end of the redo the save runs with the present document.
    const auto saved = bench.job("instrument.save", {{"id", "draft"}});
    bench.run_leg();
    CHECK_MESSAGE(bench.end(saved).ok, bench.end(saved).error.message);
}

TEST_CASE("the close of a session ends a job that waits and completes a job past its commit point on the worker") {
    Bench bench("claims-close");
    const auto import = bench.job("data.import", {{"paths", {"points.csv"}}}, "drop");
    bench.run_leg();
    REQUIRE(bench.end(import).ok);
    REQUIRE(bench.submit("blueprint.new", json::object(), "drop").ok);
    // The drain applied the document record of the undo at its commit point.
    // The loader record waits for the worker.
    const auto undo = bench.job("history.undo");
    CHECK_FALSE(bench.session->open_blueprint());
    const auto query = bench.job("data.query", {{"sql", "SELECT 1"}});
    auto& queue = bench.session->queue();

    REQUIRE(bench.submit("session.close").result().at("closing") == true);
    // The query ended in the turn of the close. The undo is half made, thus
    // it keeps its leg, and the drain returned without running that leg.
    CHECK(bench.end(query).error.code == "command.cancelled");
    CHECK(bench.ring->snapshot({{EventKind::job}, {}, query}).events.back().fields.at("end") == "shutdown");
    CHECK(queue.is_closing());
    CHECK(bench.session->store().list().size() == 1);
    CHECK(bench.submit("history.list").error.code == "command.shutdown");
    // The worker completes the undo. The drain that applies its reply completes the close.
    while (!bench.legs.empty()) bench.run_leg();
    CHECK(queue.is_shut_down());
    REQUIRE_MESSAGE(bench.end(undo).ok, bench.end(undo).error.message);
    CHECK(bench.ring->snapshot({{EventKind::job}, {}, undo}).events.back().fields.at("end") == "normal");
    CHECK(bench.session->store().list().empty());
    const auto all = bench.ring->read(0, {}, 1000);
    CHECK(all.events.back().kind == EventKind::session);
}

TEST_CASE("an undo of a step with a document record and a loader record moves both, in order") {
    Bench bench("claims-undo-mixed");
    const auto import = bench.job("data.import", {{"paths", {"points.csv"}}}, "drop");
    bench.run_leg();
    REQUIRE(bench.end(import).ok);
    REQUIRE(bench.submit("blueprint.new", json::object(), "drop").ok);
    REQUIRE(bench.history().at("undo").size() == 1);
    REQUIRE(bench.session->open_blueprint());

    const auto undo = bench.job("history.undo");
    // The document record is the first of the move, and the drain applied it
    // at the commit point. The loader record waits for the worker.
    CHECK_FALSE(bench.session->open_blueprint());
    CHECK(bench.submit("job.cancel", {{"job", undo}}).result().at("requested") == false);
    CHECK(bench.history().at("undo").size() == 1);
    while (!bench.legs.empty()) bench.run_leg();
    REQUIRE(bench.end(undo).ok);
    CHECK(bench.session->store().list().empty());
    CHECK(bench.history().at("undo").empty());
    CHECK(bench.history().at("redo").front().at("count") == 2);
}

namespace {

// A session in its close with one job end in the ring. An undo past its
// commit point keeps its worker leg, thus the close stays open until the
// test runs that leg.
struct OpenClose : Bench {
    std::uint64_t query = 0;
    std::uint64_t cursor = 0;  // before the first event of the close
    std::vector<std::future<CommandResult>> readers;

    explicit OpenClose(const std::string& name) : Bench(name) {
        const auto import = job("data.import", {{"paths", {"points.csv"}}}, "drop");
        run_leg();
        REQUIRE(end(import).ok);
        REQUIRE(submit("blueprint.new", json::object(), "drop").ok);
        job("history.undo");
        query = job("data.query", {{"sql", "SELECT 1"}});
        cursor = ring->latest();
    }

    // A failed check leaves a leg and readers. Each reader ends with the
    // session, and the session ends after its last leg.
    ~OpenClose() {
        while (!legs.empty()) run_leg();
        session->close();
    }

    void start() {
        REQUIRE(submit("session.close").result().at("closing") == true);
        REQUIRE(session->queue().is_closing());
    }

    void complete() {
        while (!legs.empty()) run_leg();
        REQUIRE(session->queue().is_shut_down());
    }

    void follow(json args) {
        args["follow"] = true;
        readers.push_back(std::async(std::launch::async, [this, args = std::move(args)] { return read(args); }));
    }

    // Waits until the ring holds each reader for one kind and none for the
    // other. A reader that answers before that fails the test.
    void hold_readers(EventKind kind, EventKind other) {
        while (ring->waiting(kind) != readers.size() || ring->waiting(other) != 0)
            for (auto& reader : readers)
                REQUIRE(reader.wait_for(std::chrono::seconds(0)) != std::future_status::ready);
    }

    CommandResult read(json args) {
        CommandInvocation call;
        call.name = "events.wait";
        call.args = std::move(args);
        call.origin = CommandOrigin::ui;
        // The answer as a client reads it. A page with the result of a job exists only as text.
        const auto answer = command_result_text(wait_for_events(session->queue(), *ring, std::move(call)));
        return command_result_from_json(json::parse(answer)).result;
    }
};

}  // namespace

TEST_CASE("a reader gets the job end and the session end of a close in one answer") {
    OpenClose bench("close-reader");
    // The first call waits before the close, and the second call arrives in
    // it. The limit does not cut the answer with the session end.
    bench.follow({{"cursor", bench.cursor}, {"session", bench.ring->session()}, {"limit", 1}});
    bench.session->queue().wait_for_work();
    REQUIRE(bench.session->queue().drain(1) == 1);
    bench.start();
    bench.follow({{"cursor", bench.cursor}, {"session", bench.ring->session()}, {"limit", 1}});
    // The end of the query is in the ring. Both readers wait for the session
    // end alone, and none of them answers before it.
    bench.hold_readers(EventKind::session, EventKind::job);
    bench.complete();
    for (auto& reader : bench.readers) {
        const auto page = reader.get();
        REQUIRE_MESSAGE(page.ok, page.error.message);
        const auto& events = page.result().at("events");
        REQUIRE(events.size() > 1);
        CHECK_FALSE(page.result().at("more").get<bool>());
        CHECK(events.front().at("job") == bench.query);
        CHECK(events.front().at("end") == "shutdown");
        CHECK(events.back().at("kind") == "session");
        CHECK(events.back().at("end") == "normal");
        // The cursor is at the session event, and no event follows it.
        const auto after = bench.read({{"cursor", page.result().at("cursor")},
                                       {"session", page.result().at("session")}, {"follow", true}});
        CHECK(after.error.code == "command.shutdown");
    }
}

TEST_CASE("each form of an event read has an answer from the start of the close") {
    OpenClose bench("close-reads");
    bench.start();
    // A bounded read has the events of this moment, which can be none.
    auto read = bench.read({{"cursor", bench.cursor}, {"session", bench.ring->session()}, {"timeout_s", 0}});
    REQUIRE_MESSAGE(read.ok, read.error.message);
    REQUIRE(read.result().at("events").size() == 1);
    CHECK(read.result().at("events").front().at("job") == bench.query);
    const auto latest = read.result().at("cursor");
    read = bench.read({{"cursor", latest}, {"session", read.result().at("session")}, {"timeout_s", 0}});
    REQUIRE_MESSAGE(read.ok, read.error.message);
    CHECK(read.result().at("events").empty());
    CHECK(read.result().at("cursor") == latest);
    // A reader of one job gets its end while another job is open.
    read = bench.read({{"cursor", bench.cursor}, {"session", bench.ring->session()}, {"job", bench.query}, {"follow", true}});
    REQUIRE_MESSAGE(read.ok, read.error.message);
    CHECK(read.result().at("events").back().at("end") == "shutdown");
    // The arguments have the same check as before the close.
    CHECK(bench.read({{"kinds", {"unknown"}}, {"timeout_s", 0}}).error.code == "command.invalid_args");
    // A filter without the session kind waits until no later event can match.
    bench.follow({{"kinds", {"pick"}}});
    bench.hold_readers(EventKind::pick, EventKind::session);
    bench.complete();
    CHECK(bench.readers.front().get().error.code == "command.shutdown");

    // A snapshot has the last job states, and its cursor leaves the session end to the next read.
    const auto snapshot = bench.read({{"snapshot", true}, {"job", bench.query}});
    REQUIRE_MESSAGE(snapshot.ok, snapshot.error.message);
    REQUIRE(snapshot.result().at("events").size() == 1);
    CHECK(snapshot.result().at("events").front().at("end") == "shutdown");
    read = bench.read({{"cursor", snapshot.result().at("cursor")},
                       {"session", snapshot.result().at("session")}, {"follow", true}});
    REQUIRE_MESSAGE(read.ok, read.error.message);
    REQUIRE(read.result().at("events").size() == 1);
    CHECK(read.result().at("events").front().at("kind") == "session");
    // A call without arguments reads each event, as before the close.
    read = bench.read(json());
    REQUIRE_MESSAGE(read.ok, read.error.message);
    CHECK(read.result().at("events").back().at("kind") == "session");
    // Each other command still gets the refusal.
    CHECK(bench.submit("history.list").error.code == "command.shutdown");
}
