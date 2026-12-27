// A refused edit leaves the original document intact.
#include "app/builder/builder_plan.h"

#include "app/builder/session_builder_port.h"
#include "blueprint_test_workspace.h"
#include "runtime/interface_engine/luau_checks.h"

#include <doctest/doctest.h>

TEST_CASE("A refusal discards earlier simulated changes" * doctest::test_suite("components")) {
    using namespace caliper_host;
    auto session = caliper_builder::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("plan"));
    REQUIRE(session.error.ok());
    SessionBuilderPort port(*session.session);
    auto create = builder_plan::invocation("blueprint.new", {{"title", "Original"}});
    REQUIRE(session.session->invoke(std::move(create)).ok);
    const auto published = port.open_blueprint();
    REQUIRE(published);
    const auto& document = published->blueprint;
    auto edited = document;
    edited.instrument.title = "New title";
    const auto first = builder_plan::set_text(edited);
    REQUIRE(builder_plan::simulate({first}, &document, port).fits());
    auto plan = builder_plan::simulate({first, builder_plan::invocation("panel.remove", {{"id", "absent"}})},
                                       &document, port);
    CHECK_FALSE(plan.fits());
    CHECK_FALSE(plan.refusal.ok());
    CHECK_FALSE(plan.after);
    CHECK(document.instrument.title != edited.instrument.title);
}
