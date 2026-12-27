// Viewer mode counts both calls against the budget but forwards only the page command.
#include "runtime/interface_engine/ui_cmd_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("the viewer queues only the page command and charges both calls") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    cmd.run("run.stop")
    cmd.run("page.select", {index = 3})
end }
)luau"));
    caliper_ui::UiFrameInput input;
    input.viewer_only = true;
    input.page_command = "page.select";
    caliper_ui::test::Backend backend;
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    REQUIRE(result.commands.size() == 1);
    CHECK(result.commands.front().name == input.page_command);
    CHECK(result.commands.front().args.at("index") == 3);
    CHECK(result.commands_queued == 1);
    CHECK(result.guard_usage.at("commands").used == 2);
}
