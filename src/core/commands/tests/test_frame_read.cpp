// A suspended display read preserves its command identity and queue position for shutdown.
#include <core/commands/queue.h>

#include <doctest/doctest.h>

namespace cb = caliper_builder;

TEST_CASE("A frame read resumes only on its event and answers once") {
    cb::CommandRegistry registry;
    cb::CommandDescriptor descriptor;
    descriptor.name = "blueprint.check";
    descriptor.effect = cb::CommandEffect::read;
    descriptor.brief = descriptor.summary = "Check the display.";
    descriptor.args = descriptor.result = {{"type", "object"}};
    auto pending = std::make_shared<cb::CommandOutput::Read>();
    unsigned calls = 0, resumes = 0;
    pending->resume = [&]() -> std::optional<cb::CommandOutput> {
        if (++resumes == 1) return {};
        return cb::CommandOutput::ok({{"picture", true}});
    };
    REQUIRE(registry.add(descriptor, [&](const cb::CommandContext&) {
        ++calls;
        cb::CommandOutput out;
        out.read = pending;
        return out;
    }).ok());
    cb::CommandQueue queue(registry);
    queue.bind_to_current_thread([](auto) { return true; });
    cb::CommandInvocation request;
    request.id = "picture";
    request.name = descriptor.name;
    auto answer = queue.submit(request);
    REQUIRE(queue.drain() == 1);
    REQUIRE(calls == 1);
    REQUIRE(queue.drain() == 0);
    cb::CommandInvocation next;
    next.name = "history.list";
    auto other = queue.submit(next);
    REQUIRE(queue.drain() == 1);
    CHECK(other.get().ok);
    CHECK(resumes == 0);
    SUBCASE("complete") {
        pending->ready->store(true);
        REQUIRE(queue.drain() == 1);
        CHECK(resumes == 1);
        CHECK(queue.drain() == 0);
        pending->ready->store(true);
        REQUIRE(queue.drain() == 1);
        REQUIRE(resumes == 2);
        const auto result = answer.get();
        CHECK(result.id == request.id);
        CHECK(result.ok);
        CHECK(result.result().at("picture") == true);
        CHECK(calls == 1);
    }
    SUBCASE("close before the result") {
        queue.shutdown(cb::End(cb::EndReason::shutdown, "The test closed the queue."));
        pending->ready->store(true);
        const auto result = answer.get();
        CHECK(result.id == request.id);
        CHECK_FALSE(result.ok);
        CHECK(resumes == 0);
    }
}
