// The writer of deferred command results (src/app/api/snapshot_encoder.h): one thread writes them, each
// result answers only its own request, a request that goes away is not written, a shutdown in the middle
// of a write releases everything, and a result that is not deferred is answered without the thread.
#include "app/api/snapshot_encoder.h"

#include "../../../../tests/support/test_temp.h"
#include "app/api/api_server.h"
#include "app/api/session_gateway.h"
#include "runtime/interface_engine/luau_checks.h"

#include <core/session/session.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <condition_variable>
#include <filesystem>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using caliper_api::PendingCommand;
using caliper_api::SnapshotEncoder;
using caliper_builder::CommandResult;
using caliper_builder::DeferredResult;
using nlohmann::json;

namespace {

// Holds every write until it opens, and counts the writes that started.
struct Gate {
    std::mutex m;
    std::condition_variable cv;
    bool open = false;
    int started = 0;
    void wait_started(int n) {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return started >= n; });
    }
    void release() {
        std::lock_guard<std::mutex> lock(m);
        open = true;
        cv.notify_all();
    }
};

class HeldResult final : public DeferredResult {
public:
    HeldResult(Gate& gate, int n) : gate_(gate), n_(n) {}
    json write(caliper_builder::Error&) const override {
        std::unique_lock<std::mutex> lock(gate_.m);
        ++gate_.started;
        gate_.cv.notify_all();
        gate_.cv.wait(lock, [&] { return gate_.open; });
        return {{"n", n_}};
    }

private:
    Gate& gate_;
    const int n_;
};

// A request whose command answered with a deferred result `n`, handed to the encoder at once.
std::unique_ptr<PendingCommand> request(SnapshotEncoder& encoder, const std::string& id,
                                        std::shared_ptr<const DeferredResult> deferred) {
    std::promise<CommandResult> answered;
    CommandResult r = CommandResult::success(id, json::object());
    r.deferred = std::move(deferred);
    answered.set_value(std::move(r));
    std::unique_ptr<PendingCommand> p = encoder.pending(answered.get_future());
    p->ready();   // the first look hands the result to the writer
    return p;
}

// The envelope once the request is ready; the loop ends when the writer answers.
json answer(PendingCommand& p) {
    while (!p.ready()) std::this_thread::yield();
    return json::parse(p.envelope());
}

}  // namespace

TEST_CASE("page snapshots of two instruments in one browser session each answer their own request") {
    const std::string root = caliper_test::unique_temp_path("caliper-snapshot-encoder");
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), root + "/workspace");
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    caliper_builder::Session& session = *opened.session;
    const auto finish_reads = [&] {
        while (session.has_command_jobs()) {
            session.queue().wait_for_work();
            session.queue().drain();
        }
    };
    for (const char* title : {"Dash", "Other"}) {
        for (auto [name, args] : {std::pair<const char*, json>{"blueprint.new", {{"title", title}}}, {"instrument.save", json::object()}}) {
            caliper_builder::CommandInvocation edit;
            edit.name = name;
            edit.args = args;
            edit.origin = caliper_builder::CommandOrigin::ui;
            const auto r = session.follow_job(session.invoke(std::move(edit)));
            REQUIRE_MESSAGE(r.ok, r.error.message);
        }
    }
    Gate gate;
    SnapshotEncoder encoder;
    auto held = request(encoder, "api-1", std::make_shared<HeldResult>(gate, 1));
    gate.wait_started(1);
    const auto page = [&](const std::string& id, const std::string& instrument) {
        caliper_builder::CommandInvocation read;
        read.id = id;
        read.name = "page.snapshot";
        read.args = {{"instrument", instrument}};
        read.origin = caliper_builder::CommandOrigin::ui;
        read.client = "browser";
        read.connection = "page";
        auto p = caliper_api::session_command(session, std::move(read), encoder);
        session.queue().drain();
        finish_reads();
        CHECK_FALSE(p->ready());   // the writer has the result, and it waits for the write that runs
        return p;
    };
    auto dash = page("api-2", "dash");
    auto other = page("api-3", "other");
    gate.release();
    const json dash_answer = answer(*dash), other_answer = answer(*other);
    CHECK(dash_answer["id"] == "api-2");
    CHECK(dash_answer["result"]["instrument"] == "dash");
    CHECK(other_answer["id"] == "api-3");
    CHECK(other_answer["result"]["instrument"] == "other");
    encoder.shutdown();
    session.close();
    opened.session.reset();
    std::filesystem::remove_all(root);
}

TEST_CASE("snapshot encoder: a request that goes away leaves the line, and before its turn it is not written") {
    Gate gate;
    SnapshotEncoder encoder;
    CHECK_FALSE(encoder.running());
    auto a = request(encoder, "api-1", std::make_shared<HeldResult>(gate, 1));
    gate.wait_started(1);   // a is written now, and holds the thread
    CHECK(encoder.running());
    auto b = request(encoder, "api-2", std::make_shared<HeldResult>(gate, 2));
    auto c = request(encoder, "api-3", std::make_shared<HeldResult>(gate, 3));
    CHECK_FALSE(b->ready());
    CHECK(encoder.waiting() == 2);
    a.reset();   // a browser went away during its write
    CHECK(encoder.waiting() == 2);
    b.reset();   // and one before its write
    CHECK(encoder.waiting() == 1);
    gate.release();
    CHECK(answer(*c) == json{{"id", "api-3"}, {"ok", true}, {"result", {{"n", 3}}}});
    CHECK(encoder.writes() == 2);   // a and c
    CHECK(encoder.waiting() == 0);
}

TEST_CASE("snapshot encoder: as many requests as the server holds each have one place and their own answer") {
    const int held = static_cast<int>(caliper_api::Options{}.max_commands);
    Gate gate;
    SnapshotEncoder encoder;
    std::vector<std::unique_ptr<PendingCommand>> requests;
    for (int n = 0; n < held; ++n) {
        requests.push_back(request(encoder, "api-" + std::to_string(n), std::make_shared<HeldResult>(gate, n)));
        gate.wait_started(1);   // the first one is written now, and the others wait
        CHECK(encoder.waiting() == static_cast<std::size_t>(n));
    }
    for (int n = 1; n < held; n += 2) requests[n].reset();
    CHECK(encoder.waiting() == static_cast<std::size_t>(held / 2 - 1));
    gate.release();
    for (int n = 0; n < held; n += 2) CHECK(answer(*requests[n])["result"]["n"] == n);
    CHECK(encoder.waiting() == 0);
    CHECK(encoder.writes() == static_cast<std::uint64_t>(held / 2));
}

TEST_CASE("snapshot encoder: shutdown during a write ends it, and what waits answers command.shutdown") {
    Gate gate;
    SnapshotEncoder encoder;
    auto a = request(encoder, "api-1", std::make_shared<HeldResult>(gate, 1));
    gate.wait_started(1);
    auto b = request(encoder, "api-2", std::make_shared<HeldResult>(gate, 2));
    // Shutdown takes the thread before it joins. Keep the first write blocked until
    // then, or the writer can finish both jobs before shutdown starts.
    std::future<void> stopped = std::async(std::launch::async, [&] { encoder.shutdown(); });
    while (encoder.running()) std::this_thread::yield();
    gate.release();
    stopped.get();
    CHECK_FALSE(encoder.running());
    CHECK(answer(*a)["result"]["n"] == 1);
    const json jb = answer(*b);
    REQUIRE(jb.at("ok") == false);
    CHECK(jb.at("error").at("code") == "command.shutdown");
    // After the shutdown, a new request is answered at once without a thread.
    auto c = request(encoder, "api-3", std::make_shared<HeldResult>(gate, 3));
    CHECK(answer(*c)["error"]["code"] == "command.shutdown");
    CHECK_FALSE(encoder.running());
}

TEST_CASE("snapshot encoder: a result that is not deferred is answered without the writer's thread") {
    SnapshotEncoder encoder;
    std::promise<CommandResult> answered;
    answered.set_value(CommandResult::success("api-1", json{{"plain", true}}));
    auto p = encoder.pending(answered.get_future());
    CHECK(answer(*p) == json{{"id", "api-1"}, {"ok", true}, {"result", {{"plain", true}}}});
    std::promise<CommandResult> refused;
    refused.set_value(CommandResult::failure("api-2", caliper_builder::Error("panel.not_found", "No panel.", "args.panel")));
    auto q = encoder.pending(refused.get_future());
    CHECK(answer(*q)["error"]["code"] == "panel.not_found");
    CHECK_FALSE(encoder.running());
    CHECK(encoder.writes() == 0);
}
