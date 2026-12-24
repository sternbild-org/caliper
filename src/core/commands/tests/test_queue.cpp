// Tests of CommandQueue: submit from many threads and drain on one, the
// bounds, immediate approval IDs, and shutdown,
// which never leaves a future without a value.
#include <core/commands/queue.h>

#include <doctest/doctest.h>

#include <atomic>
#include <thread>
#include <vector>

using caliper_builder::CommandContext;
using caliper_builder::CommandDescriptor;
using caliper_builder::CommandInvocation;
using caliper_builder::CommandOrigin;
using caliper_builder::CommandOutput;
using caliper_builder::CommandQueue;
using caliper_builder::CommandRegistry;
using caliper_builder::CommandResult;
using nlohmann::json;
using namespace std::chrono_literals;
namespace cb = caliper_builder;

namespace {

CommandDescriptor descriptor(const std::string& name, bool destructive = false) {
    CommandDescriptor d;
    d.name = name;
    d.brief = "Runs a test command.";
    d.summary = "A test command.";
    d.args = json::parse(R"({"type": "object", "properties": {"n": {"type": "integer"}}})");
    d.result = json::parse(R"({"type": "object"})");
    d.mutates = true;
    d.destructive = destructive;
    return d;
}

CommandInvocation inv(const std::string& name, int n = 0, CommandOrigin origin = CommandOrigin::ui) {
    CommandInvocation i;
    i.name = name;
    i.args = {{"n", n}};
    i.origin = origin;
    return i;
}

bool ready(const std::future<CommandResult>& f) { return f.wait_for(0s) == std::future_status::ready; }

}  // namespace

TEST_CASE("invocations submitted from several threads run in order on the draining thread") {
    CommandRegistry registry;
    std::vector<int> ran;
    std::thread::id drain_thread;
    REQUIRE(registry.add(descriptor("toy.append"), [&](const CommandContext& c) {
                         CHECK(std::this_thread::get_id() == drain_thread);
                         ran.push_back(c.invocation.args["n"].get<int>());
                         return CommandOutput::ok({{"n", c.invocation.args["n"]}});
                     }).ok());
    CommandQueue queue(registry);
    drain_thread = std::this_thread::get_id();
    registry.set_frame_thread(drain_thread);

    constexpr int kThreads = 4;
    constexpr int kEach = 50;
    std::vector<std::vector<std::future<CommandResult>>> futures(kThreads);
    std::atomic<int> submitted{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t)
        threads.emplace_back([&, t] {
            for (int i = 0; i < kEach; ++i) {
                futures[t].push_back(queue.submit(inv("toy.append", t * 1000 + i)));
                ++submitted;
            }
        });
    // Drain on this thread while the others submit.
    std::size_t total = 0;
    while (total < kThreads * kEach) {
        total += queue.drain();
        std::this_thread::yield();
    }
    for (auto& th : threads) th.join();
    CHECK(queue.drain() == 0);
    CHECK(ran.size() == kThreads * kEach);
    for (int t = 0; t < kThreads; ++t) {
        int last = -1;
        for (int i = 0; i < kEach; ++i) {
            const CommandResult r = futures[t][i].get();
            REQUIRE(r.ok);
            CHECK(r.result()["n"] == t * 1000 + i);
        }
        // Each thread's invocations ran in the order it submitted them.
        for (const int n : ran)
            if (n / 1000 == t) {
                CHECK(n > last);
                last = n;
            }
    }
}

TEST_CASE("drain runs at most the given number, and the queue has a bound") {
    CommandRegistry registry;
    REQUIRE(registry.add(descriptor("toy.noop"), [](const CommandContext&) { return CommandOutput::ok({}); }).ok());
    CommandQueue::Options options;
    options.max_waiting = 3;
    CommandQueue queue(registry, options);
    auto a = queue.submit(inv("toy.noop"));
    auto b = queue.submit(inv("toy.noop"));
    auto c = queue.submit(inv("toy.noop"));
    auto d = queue.submit(inv("toy.noop"));
    REQUIRE(ready(d));
    CHECK(d.get().error.code == "command.queue_full");
    CHECK(queue.waiting() == 3);
    CHECK(queue.drain(2) == 2);
    CHECK(ready(a));
    CHECK(ready(b));
    CHECK_FALSE(ready(c));
    CHECK(queue.drain() == 1);
    CHECK(c.get().ok);
}

TEST_CASE("an approval request returns its ID before a decision from another thread") {
    CommandRegistry registry;
    int deletes = 0;
    REQUIRE(registry.add(descriptor("toy.delete", true), [&](const CommandContext&) {
        ++deletes;
        return CommandOutput::ok({{"deleted", true}});
    }).ok());
    CommandQueue queue(registry);
    auto call = queue.submit(inv("toy.delete", 1, CommandOrigin::mcp));
    queue.drain();
    const auto asked = call.get();
    REQUIRE(asked.error.code == "command.needs_approval");
    REQUIRE_FALSE(asked.approval.empty());
    CHECK_FALSE(queue.approval_outcome(asked.approval));
    std::future<CommandResult> answer;
    std::thread ui([&] { answer = queue.approve(asked.approval); });
    ui.join();
    CHECK(deletes == 0);
    queue.drain();
    CHECK(answer.get().result().at("deleted") == true);
    CHECK(deletes == 1);
    CHECK(queue.approval_outcome(asked.approval)->ok);
    auto late = queue.deny(asked.approval);
    queue.drain();
    CHECK(late.get().error.code == "command.unknown_approval");
    CHECK(queue.approval_outcome(asked.approval)->ok);
}

TEST_CASE("a second thread cannot drain or run past the owner") {
    CommandRegistry registry;
    REQUIRE(registry.add(descriptor("toy.noop"), [](const CommandContext&) { return CommandOutput::ok({}); }).ok());
    CommandQueue queue(registry);
    queue.bind_to_current_thread();
    auto waiting = queue.submit(inv("toy.noop"));
    std::thread second([&] {
        CHECK_THROWS_WITH_AS(queue.drain(), "command.wrong_thread", std::logic_error);
        CHECK(queue.invoke(inv("toy.noop")).error.code == "command.wrong_thread");
    });
    second.join();
    CHECK(queue.waiting() == 1);
    REQUIRE(queue.invoke(inv("toy.noop")).ok);
    REQUIRE(ready(waiting));
    CHECK(waiting.get().ok);
}

TEST_CASE("shutdown completes every future, and later submits complete at once") {
    CommandRegistry registry;
    REQUIRE(registry.add(descriptor("toy.noop"), [](const CommandContext&) { return CommandOutput::ok({}); }).ok());
    REQUIRE(registry.add(descriptor("toy.delete", true), [](const CommandContext&) { return CommandOutput::ok({}); }).ok());
    CommandQueue queue(registry);
    auto parked = queue.submit(inv("toy.delete", 1, CommandOrigin::mcp));
    queue.drain();
    auto queued = queue.submit(inv("toy.noop"));
    CHECK(registry.pending_approvals().size() == 1);

    queue.shutdown(cb::End(cb::EndReason::shutdown, "The test closed the queue."));
    CHECK(queue.is_shut_down());
    CHECK(queue.approval_outcome(parked.get().approval)->error.code == "command.shutdown");
    CHECK(queued.get().error.code == "command.shutdown");
    CHECK(registry.pending_approvals().empty());
    auto after = queue.submit(inv("toy.noop"));
    REQUIRE(ready(after));
    CHECK(after.get().error.code == "command.shutdown");
    CHECK(queue.drain() == 0);
    queue.shutdown(cb::End(cb::EndReason::shutdown, "The test closed the queue."));  // twice is fine
}

TEST_CASE("each reply of a worker reaches the drain while another thread waits for the close") {
    CommandRegistry registry;
    CommandQueue queue(registry);
    // The queue has no event for a drain that sleeps. Each leg is one more reply that can come
    // after the drain sleeps. One lost wakeup leaves the job open, and the close never ends.
    int legs = 100;  // Only the drain changes it.
    std::vector<std::thread> workers;
    cb::CloseSteps job;
    job.open = [&] { return legs > 0; };
    job.join = [&] { for (auto& worker : workers) worker.join(); };
    queue.on_close(std::move(job));
    queue.start_headless([&] { workers.emplace_back([&] { queue.post_reply([&] { --legs; }); }); });

    queue.shutdown(cb::End(cb::EndReason::shutdown, "The test closed the queue."));
    CHECK(legs == 0);
}

TEST_CASE("the queue numbers each completed command except a read") {
    CommandRegistry registry;
    CommandQueue* drain = nullptr;
    std::uint64_t seen = 0;
    const auto look = [&](const CommandContext&) {
        seen = drain->completed();
        return CommandOutput::ok(json::object());
    };
    REQUIRE(registry.add(descriptor("toy.noop"), look).ok());
    CommandQueue queue(registry);
    drain = &queue;
    auto first = queue.submit(inv("toy.noop"));
    auto refused = queue.submit(inv("toy.missing"));
    // events.wait has the effect `read` in the command table, also when this registry refuses it.
    auto read = queue.submit(inv("events.wait"));
    auto last = queue.submit(inv("toy.noop"));
    CHECK(queue.completed() == 0);
    queue.drain(1);
    CHECK(seen == 0);   // The number grows at the end of the command.
    CHECK(queue.completed() == 1);
    queue.drain();
    CHECK(first.get().completed == 1);
    const auto failure = refused.get();
    CHECK_FALSE(failure.ok);
    CHECK(failure.completed == 2);
    CHECK(read.get().completed == 0);
    CHECK(last.get().completed == 3);
    CHECK(seen == 2);
    CHECK(queue.completed() == 3);
}

TEST_CASE("peek tells what drain runs next without running it") {
    CommandRegistry registry;
    int runs = 0;
    REQUIRE(registry.add(descriptor("toy.noop"), [&](const CommandContext&) {
                         ++runs;
                         return CommandOutput::ok({});
                     }).ok());
    REQUIRE(registry.add(descriptor("toy.delete", true), [](const CommandContext&) { return CommandOutput::ok({}); }).ok());
    CommandQueue queue(registry);
    CHECK_FALSE(queue.peek().has_value());

    auto a = queue.submit(inv("toy.noop", 7, CommandOrigin::mcp));
    auto b = queue.submit(inv("toy.delete", 1, CommandOrigin::mcp));
    auto next = queue.peek();
    REQUIRE(next.has_value());
    CHECK(next->kind == cb::QueuedItem::Kind::invoke);
    CHECK(next->invocation.name == "toy.noop");
    CHECK(next->invocation.args == json{{"n", 7}});
    CHECK(next->invocation.origin == CommandOrigin::mcp);
    CHECK(queue.peek()->invocation.name == "toy.noop");  // peeking twice changes nothing
    CHECK(runs == 0);
    CHECK(queue.waiting() == 2);

    CHECK(queue.drain(1) == 1);
    CHECK(a.get().ok);
    CHECK(queue.peek()->invocation.name == "toy.delete");
    CHECK(queue.drain(1) == 1);  // parked for approval
    REQUIRE(registry.pending_approvals().size() == 1);
    const std::string id = registry.pending_approvals()[0].approval;
    CHECK_FALSE(queue.peek().has_value());

    auto decided = queue.approve(id);
    next = queue.peek();
    REQUIRE(next.has_value());
    CHECK(next->kind == cb::QueuedItem::Kind::approve);
    CHECK(next->approval == id);
    CHECK(next->invocation.name.empty());
    CHECK(queue.drain(1) == 1);
    CHECK(decided.get().ok);
    CHECK(b.get().approval == id);

    queue.submit(inv("toy.noop"));
    queue.shutdown(cb::End(cb::EndReason::shutdown, "The test closed the queue."));
    CHECK_FALSE(queue.peek().has_value());
}

TEST_CASE("the destructor shuts the queue down") {
    CommandRegistry registry;
    REQUIRE(registry.add(descriptor("toy.noop"), [](const CommandContext&) { return CommandOutput::ok({}); }).ok());
    std::future<CommandResult> f;
    {
        CommandQueue queue(registry);
        f = queue.submit(inv("toy.noop"));
    }
    CHECK(f.get().error.code == "command.shutdown");
}
