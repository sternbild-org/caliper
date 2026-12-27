// Range edits distinguish a reset from an invalid value.
#include "app/builder/builder_option_value.h"

#include <doctest/doctest.h>

TEST_CASE("A range edit preserves the other end or clears both" * doctest::test_suite("components")) {
    using namespace caliper_host::builder_option;
    CHECK_FALSE(minimum("nan", true, 2));
    CHECK_FALSE(maximum("1", true, 2));
    CHECK_FALSE(minimum("", false, 2));
    const auto clear = maximum("", true, 2);
    REQUIRE(clear);
    CHECK(clear->is_null());
    const auto edit = minimum("-1", true, 2);
    REQUIRE(edit);
    CHECK(*edit == nlohmann::json::array({-1, 2}));
}
