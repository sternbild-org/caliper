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

TEST_CASE("a legend fits both directions to the canvas and counts the rest") {
    struct Labels : caliper_ui::test::Backend {
        int names = 0;
        int counts = 0;
        void canvas_text(float, float y, std::string_view text, std::uint32_t, bool) override {
            CHECK(y < 400);
            if (text == "Class") ++names;
            if (!text.empty() && text.front() == '+') ++counts;
        }
    } labels;
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    canvas.begin("legend", 800, 400)
    local names = table.create(13, { label = "Class" })
    legend.draw(0, 0, 200, names, { orientation = "vertical" })
    legend.draw(200, 0, 300, names)
    legend.draw(500, 0, 300, names, { max_items = 4 })
    legend.draw(500, 375, 300, table.create(10000, { label = "Other" }), { max_height = 25 })
    canvas.finish()
end }
)luau"), vm.diagnostic().message);
    const auto result = vm.frame({}, labels);
    REQUIRE_MESSAGE(result.ok(), result.error.message);
    CHECK(labels.names == 13 + 13 + 4);
    CHECK(labels.counts == 2);
}
