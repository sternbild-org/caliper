// A widget rejects an invalid argument without a source entry.
#include "runtime/interface_engine/ui_vm_args.h"

#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("a widget rejects a nonfinite width without a source entry") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    ui.dummy(0 / 0, 1)
end }
)luau"));
    caliper_ui::test::Backend backend;
    const auto result = vm.frame({}, backend);
    REQUIRE_FALSE(result.ok());
    CHECK(result.nan_sources.empty());
}
