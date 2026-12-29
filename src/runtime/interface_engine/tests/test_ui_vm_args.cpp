// A widget reports the source of an invalid argument.
#include "runtime/interface_engine/ui_vm_args.h"

#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("a widget reports the source of a nonfinite width") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    ui.dummy(0 / 0, 1)
end }
)luau"));
    caliper_ui::test::Backend backend;
    const auto result = vm.frame({}, backend);
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.nan_sources.size() == 1);
    CHECK(result.nan_sources.front() == "dummy width");
}
