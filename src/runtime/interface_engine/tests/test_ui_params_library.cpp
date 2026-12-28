// A piece can depend on a key before the host supplies its first value.
#include "runtime/interface_engine/ui_params_library.h"

#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("params.get records both present and absent frame parameters") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    if params.get("gain") ~= 2.5 or params.get("other") ~= nil then
        error("unexpected parameter value")
    end
end }
)luau"));
    caliper_ui::UiFrameInput input;
    input.params["gain"] = 2.5;
    caliper_ui::test::Backend backend;
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    CHECK(result.param_reads.count("gain") == 1);
    CHECK(result.param_reads.count("other") == 1);
}
