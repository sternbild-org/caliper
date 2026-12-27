// Packed colors cross the Luau boundary as unsigned RGBA bytes.
#include "runtime/interface_engine/ui_theme_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("theme.with_alpha replaces only the high byte of a packed color") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    local packed = theme.rgba(1, 2, 3, 4)
    if theme.with_alpha(packed, 255) ~= 0xff030201 then
        error("packed color changed")
    end
end }
)luau"));
    caliper_ui::test::Backend backend;
    CHECK(vm.frame({}, backend).ok());
}
