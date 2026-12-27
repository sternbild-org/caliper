// The default theme passes the index and the sample to the built-in tables.
#include "runtime/interface_engine/ui_backend.h"

#include "../../../../tests/support/interface_engine/test_backend.h"
#include "runtime/interface_engine/ui_colormap.h"

#include <doctest/doctest.h>

#include <cstdint>

TEST_CASE("the default backend resolves a series index and rejects an unknown colormap") {
    const caliper_ui::test::Backend backend;
    CHECK(backend.theme_series_color(6) == caliper_ui::evaluate_ui_series_color(6));
    std::uint32_t sample = 0;
    CHECK_FALSE(backend.theme_colormap("unknown", 0.5, &sample));
}
