// Drop previews last until the document text changes.
#include "app/builder/builder_drop.h"

#include "app/builder/session_builder_port.h"
#include "runtime/interface_engine/luau_checks.h"
#include "blueprint_test_workspace.h"

#include <doctest/doctest.h>

TEST_CASE("A new document text clears the slot preview" * doctest::test_suite("components")) {
    using namespace caliper_host;
    auto session = caliper_builder::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("drop-preview"));
    REQUIRE(session.error.ok());
    SessionBuilderPort port(*session.session);
    BuilderSources sources;
    BuilderSelection selection;
    const std::map<std::string, PaneShape> shapes;
    const caliper_builder::blueprint::Blueprint blueprint;
    const DropPlanner planner(&blueprint, port, sources, selection, shapes);
    BuilderDrop cache;
    DragPayload payload;
    payload.kind = DragPayload::Kind::source;
    payload.source = "table";
    DropHit hit;
    hit.zone = DropZone::slot;
    hit.panel = "missing";
    cache.refresh("first");
    const auto& plan = cache.preview(planner, payload, hit);
    CHECK(plan.refusal);
    cache.refresh("first");
    CHECK(cache.find(payload, hit) == &plan);
    cache.refresh("second");
    CHECK_FALSE(cache.find(payload, hit));
}
