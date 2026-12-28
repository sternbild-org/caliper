// An edit keeps its plan until the pane can take its reply.
#include "app/builder/builder_inputs.h"

#include <doctest/doctest.h>

#include <future>
#include <utility>

TEST_CASE("A live reply cannot pass an earlier document edit" * doctest::test_suite("components")) {
    using caliper_builder::CommandResult;
    caliper_host::BuilderInputs inputs;
    caliper_host::PanePlan plan;
    plan.focus_panel = "loss";
    std::promise<CommandResult> edit, live;
    inputs.track(edit.get_future(), true, std::move(plan));
    inputs.track(live.get_future(), false);
    live.set_value(CommandResult::success("live", {}));
    CHECK_FALSE(inputs.take());
    CHECK(inputs.document_pending());

    edit.set_value(CommandResult::success("edit", {}));
    const auto first = inputs.take();
    REQUIRE(first);
    CHECK(first->result.id == "edit");
    REQUIRE(first->plan);
    CHECK(first->plan->focus_panel == "loss");
    CHECK_FALSE(inputs.document_pending());
    const auto next = inputs.take();
    REQUIRE(next);
    CHECK(next->result.id == "live");
    CHECK_FALSE(next->changes_document);
    CHECK_FALSE(inputs.take());
}
