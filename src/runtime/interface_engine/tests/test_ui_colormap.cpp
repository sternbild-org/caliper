// A script and a source image must resolve the same sample in a named table.
#include "runtime/interface_engine/ui_colormap.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>

TEST_CASE("a greys sample selects the nearest entry and clamps to the table") {
    const auto* table = caliper_ui::lookup_ui_colormap_lut("greys");
    REQUIRE(table != nullptr);
    std::uint32_t sample = 0;
    REQUIRE(caliper_ui::evaluate_ui_colormap("greys", 0.5, &sample));
    CHECK(sample == table[128]);  // Half of 255 rounds up to 128.
    REQUIRE(caliper_ui::evaluate_ui_colormap("greys", 2.0, &sample));
    CHECK(sample == table[255]);
    REQUIRE(caliper_ui::evaluate_ui_colormap("greys", std::numeric_limits<double>::quiet_NaN(), &sample));
    CHECK(sample == table[0]);
}
