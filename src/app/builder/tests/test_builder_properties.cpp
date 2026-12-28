// The property plan keeps its focus request separate from the original document.
#include "app/builder/builder_properties.h"

#include "app/builder/session_builder_port.h"
#include "core/blueprint/format.h"
#include "runtime/interface_engine/luau_checks.h"
#include "blueprint_test_workspace.h"

#include <doctest/doctest.h>

TEST_CASE("A panel rename requests focus on the new ID" * doctest::test_suite("components")) {
    using namespace caliper_host;
    namespace bp = caliper_builder::blueprint;
    auto session = caliper_builder::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("properties"));
    REQUIRE(session.error.ok());
    SessionBuilderPort port(*session.session);
    bp::Blueprint document;
    document.panels.push_back({"before", bp::Primitive::text});
    document.panels.back().options.text = "Hello";
    const auto parsed = bp::parse_toml(bp::to_toml(document));
    REQUIRE(parsed.ok());
    BuilderProperties properties(parsed.blueprint, port);
    const auto edit = properties.rename_panel("before", "after");
    REQUIRE(edit.fits());
    CHECK(edit.focus_panel == "after");
    REQUIRE(edit.after);
    CHECK(edit.after->find_panel("after"));
    CHECK(parsed.blueprint.find_panel("before"));
}
