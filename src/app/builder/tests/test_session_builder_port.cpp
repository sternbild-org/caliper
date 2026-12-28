// The port reads the document that the session publishes after a command.
#include "app/builder/session_builder_port.h"

#include "core/commands/queue.h"
#include "runtime/interface_engine/luau_checks.h"
#include "blueprint_test_workspace.h"

#include <doctest/doctest.h>

TEST_CASE("The session port reads the document after the queue applies its command" * doctest::test_suite("components")) {
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("session-port"));
    REQUIRE(opened.error.ok());
    caliper_host::SessionBuilderPort port(*opened.session);
    caliper_builder::CommandInvocation create;
    create.name = "blueprint.new";
    create.args = {{"title", "Probe"}};
    create.origin = caliper_builder::CommandOrigin::builder;
    auto reply = port.submit(std::move(create));
    opened.session->queue().drain();
    REQUIRE(reply.get().ok);
    const auto document = port.open_blueprint();
    REQUIRE(document);
    CHECK(document->blueprint.instrument.title == "Probe");
}
