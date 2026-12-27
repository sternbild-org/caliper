// The pane can take a completed save only once.
#include "app/builder/builder_save.h"

#include <doctest/doctest.h>

TEST_CASE("A copy offer can defer the save until a decision" * doctest::test_suite("components")) {
    caliper_host::BuilderSave save;
    std::function<void()> accept;
    save.set_offer([&](const std::string& id, std::function<void()> callback) {
        accept = std::move(callback);
        return id == "example";
    });
    std::promise<caliper_builder::CommandResult> reply;
    REQUIRE(save.offer_copy("example", [&] { save.start(reply.get_future()); }));
    CHECK_FALSE(save.pending());
    accept();
    CHECK(save.pending());
    CHECK_FALSE(save.finish());
    reply.set_value(caliper_builder::CommandResult{});
    CHECK(save.finish());
    CHECK_FALSE(save.pending());
    CHECK_FALSE(save.finish());
}
