// A bad-data probe must keep the original tensor available to the live panel.
#include "runtime/blueprint_runtime/blueprint_probe_data.h"

#include <doctest/doctest.h>

#include <cmath>

TEST_CASE("a NaN probe leaves the live tensor unchanged") {
    using namespace caliper_builder;
    PanelData live;
    auto storage = TensorData::allocate(DType::f32, {1});
    REQUIRE_FALSE(storage.error);
    *reinterpret_cast<float*>(storage.tensor.mutable_data()) = 7.0f;
    live.slots.emplace_back().tensor = storage.tensor;

    const auto probe = caliper_host::probe_data(live, "nan");
    REQUIRE_FALSE(probe.error);
    REQUIRE(probe.slots.size() == 1);
    CHECK(std::isnan(probe.slots.front().tensor.element(0)));
    CHECK(live.slots.front().tensor.element(0) == 7.0);
}
