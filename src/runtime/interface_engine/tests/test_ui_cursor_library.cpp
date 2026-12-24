// A backend can run another VM before the first piece finishes its draw.
#include "runtime/interface_engine/ui_cursor_library.h"

#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string_view>

namespace {

struct NestedDraw : caliper_ui::test::Backend {
    caliper_ui::UiVm inner;
    caliper_ui::UiFrameResult result;

    void text(std::string_view, bool, bool) override {
        caliper_ui::UiFrameInput input;
        input.cursor.has_history = true;
        input.cursor.steps = {40, 50};
        caliper_ui::test::Backend backend;
        result = inner.frame(input, backend);
    }
};

}  // namespace

TEST_CASE("two VMs on one thread keep separate cursor writes during a nested draw") {
    NestedDraw nested;
    REQUIRE(nested.inner.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    cursor.set(50)
end }
)luau"));
    caliper_ui::UiVm outer;
    REQUIRE(outer.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    cursor.set(10)
    ui.text("draw the inner piece")
    if cursor.get().step ~= 10 then error("outer cursor changed") end
    cursor.step(1)
end }
)luau"));

    caliper_ui::UiFrameInput input;
    input.cursor.has_history = true;
    input.cursor.steps = {10, 20};
    const auto result = outer.frame(input, nested);
    REQUIRE(result.ok());
    REQUIRE(nested.result.ok());
    REQUIRE(nested.result.cursor_writes.size() == 1);
    CHECK(nested.result.cursor_writes.front().step == 50);
    REQUIRE(result.cursor_writes.size() == 1);
    CHECK(result.cursor_writes.front().step == 20);
}
