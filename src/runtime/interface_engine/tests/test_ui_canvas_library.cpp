// A temporary coordinate space belongs to the callback that selects it.
#include "runtime/interface_engine/ui_canvas_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("canvas.with_space restores the scene coordinate space after a nested callback") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    if not scene.begin("trace", 200, 160) then
        error("scene did not open")
    end
    canvas.set_space("world")
    canvas.with_space("pixels", function(): ()
        if canvas.get_space() ~= "pixels" then error("wrong callback space") end
    end)
    if canvas.get_space() ~= "world" then error("wrong scene space") end
    scene.finish()
end }
)luau"));
    caliper_ui::test::Backend backend;
    CHECK(vm.frame({}, backend).ok());
}
