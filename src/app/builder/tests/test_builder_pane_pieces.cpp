// A refusal finishes the request without a source or a workspace change.
#include "app/builder/builder_pane_pieces.h"

#include "app/builder/session_builder_port.h"
#include "core/commands/queue.h"
#include "runtime/interface_engine/luau_checks.h"
#include "blueprint_test_workspace.h"

#include <doctest/doctest.h>

TEST_CASE("A refused piece request leaves no result for the dialog" * doctest::test_suite("components")) {
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("piece-reply"));
    REQUIRE(opened.error.ok());
    caliper_host::SessionBuilderPort port(*opened.session);
    caliper_host::BuilderPieceCommands commands;
    caliper_builder::CommandInvocation command;
    command.name = "piece.show";
    command.args = nlohmann::json::object();
    command.origin = caliper_builder::CommandOrigin::builder;
    commands.submit(port, std::move(command));
    CHECK(commands.pending());
    CHECK_FALSE(commands.finish());
    opened.session->queue().drain();
    const auto result = commands.finish();
    REQUIRE(result);
    CHECK_FALSE(result->ok);
    CHECK_FALSE(commands.pending());
    CHECK_FALSE(commands.take_source());
    CHECK_FALSE(commands.changed());
}
