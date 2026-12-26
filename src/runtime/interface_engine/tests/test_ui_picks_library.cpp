// A slot and the source behind it can each cause a new draw.
#include "runtime/interface_engine/ui_picks_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("picks.version falls back to the slot and records both key spaces") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    if picks.version("points") ~= 7 then error("unexpected version") end
end }
)luau"));
    caliper_ui::UiFrameInput input;
    input.slot_to_source["points"] = "mesh";
    input.key_spaces["points"].version = 7;
    caliper_ui::test::Backend backend;
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    CHECK(result.key_space_reads.count("points") == 1);
    CHECK(result.key_space_reads.count("mesh") == 1);
}
