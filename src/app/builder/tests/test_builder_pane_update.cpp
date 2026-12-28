// The pane reads a new document version only when its port is ready.
#include "app/builder/builder_pane.h"

#include "app/builder/session_builder_port.h"
#include "core/commands/queue.h"
#include "runtime/interface_engine/luau_checks.h"
#include "blueprint_test_workspace.h"

#include <doctest/doctest.h>

TEST_CASE("A busy port defers a new document until the next pane update" * doctest::test_suite("components")) {
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("pane-update"));
    REQUIRE(opened.error.ok());
    // The headless owner must read version zero before the first publication.
    opened.session->queue().bind_to_current_thread();
    bool busy = false;
    std::uint64_t version = 0;
    caliper_host::BuilderPane pane(std::make_unique<caliper_host::SessionBuilderPort>(
        *opened.session, [&] { return busy; }, [&] { return version; }));
    REQUIRE(pane.port().ready());
    REQUIRE_FALSE(pane.open_blueprint());

    caliper_builder::CommandInvocation create;
    create.name = "blueprint.new";
    create.args = {{"title", "External edit"}};
    create.origin = caliper_builder::CommandOrigin::builder;
    auto reply = pane.port().submit(std::move(create));
    opened.session->queue().drain();
    REQUIRE(reply.get().ok);
    pane.update();
    CHECK_FALSE(pane.open_blueprint());

    ++version;
    busy = true;
    pane.update();
    CHECK_FALSE(pane.open_blueprint());
    busy = false;
    pane.update();
    REQUIRE(pane.open_blueprint());
    CHECK(pane.open_blueprint()->blueprint.instrument.title == "External edit");
    CHECK(pane.sent().empty());
}
