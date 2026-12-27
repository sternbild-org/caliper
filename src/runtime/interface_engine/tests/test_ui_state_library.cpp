// A draw can read its own changes before the host receives the writes.
#include "runtime/interface_engine/ui_state_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("state.get sees the new array before the frame returns its writes") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    state.set("items", {state.get("items")[1] + 1, "next", true})
    state.set("copy", state.get("items"))
end }
)luau"));
    caliper_ui::UiFrameInput input;
    input.states["items"] = {2};
    caliper_ui::test::Backend backend;
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    CHECK(result.state_reads.count("items") == 1);
    REQUIRE(result.state_writes.size() == 2);
    CHECK(result.state_writes[0].id == "items");
    CHECK(result.state_writes[1].id == "copy");
    const auto expected = nlohmann::json::array({3, "next", true});
    CHECK(result.state_writes[0].value == expected);
    CHECK(result.state_writes[1].value == expected);
}
