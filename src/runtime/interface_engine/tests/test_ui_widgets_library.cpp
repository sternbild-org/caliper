// Only a partial scan requests another frame.
#include "runtime/interface_engine/ui_widgets_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("ui.scan_progress returns a request only for the unfinished frame") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
local done = 0
return { draw = function(_ctx: UiContext): ()
    done += 1
    ui.scan_progress(done, 2)
end }
)luau"));
    caliper_ui::test::Backend backend;
    const auto first = vm.frame({}, backend);
    REQUIRE(first.ok());
    REQUIRE(first.scan);
    REQUIRE(first.scan->units);
    CHECK(first.scan->units->done == 1);
    CHECK(first.scan->units->total == 2);

    const auto last = vm.frame({}, backend);
    REQUIRE(last.ok());
    CHECK_FALSE(last.scan);
}
