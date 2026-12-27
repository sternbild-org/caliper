// A new draw after a guard failure must not publish work from the failed draw.
#include "runtime/interface_engine/ui_vm.h"

#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("the VM discards reads and commands after a frame exceeds its budget") {
    caliper_ui::UiVm vm;
    caliper_ui::UiFrameLimits limits;
    limits.max_commands = 1;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    if params.get("extra") ~= nil then
        params.get("old")
        picks.version("old")
        sources.series("old")
        cmd.run("run.stop")
    end
    cmd.run("run.pause")
end }
)luau", limits));
    caliper_ui::test::Backend backend;
    caliper_ui::UiFrameInput input;
    input.params["extra"] = 1;
    REQUIRE_FALSE(vm.frame(input, backend).ok());
    REQUIRE(vm.collect_garbage_and_recover());

    input.params.clear();
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    CHECK(result.param_reads.count("extra") == 1);
    CHECK(result.param_reads.count("old") == 0);
    CHECK(result.key_space_reads.empty());
    CHECK(result.missing_sources.empty());
    REQUIRE(result.commands.size() == 1);
    CHECK(result.commands.front().name == "run.pause");
}
