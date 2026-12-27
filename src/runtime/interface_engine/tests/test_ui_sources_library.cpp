// A packed field with no values must not shift the fields that follow it.
#include "runtime/interface_engine/ui_sources_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>

TEST_CASE("sources.resource preserves field offsets after an absent field") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    local resource = sources.resource("points")
    if not resource then error("missing resource") end
    local row = resource.values[1]
    if row.missing ~= nil or row.xy[1] ~= row[1] or row.xy[2] ~= row[2] or row.id ~= 7 then
        error("unexpected packed row")
    end
end }
)luau"));
    caliper_ui::UiFrameInput input;
    auto& data = input.resources["points"];
    data.count = 1;
    data.fields = {"xy", "missing", "id"};
    data.field_components = {2, 0, 1};
    data.values.push_back({3, 5, 7});
    std::string read;
    input.source_read = [&](std::string_view name) { read = name; };
    caliper_ui::test::Backend backend;
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    CHECK(read == "points");
    CHECK(result.resource_elements_max_used == 1);
}
