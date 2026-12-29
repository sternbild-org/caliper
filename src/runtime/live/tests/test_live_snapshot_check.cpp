// A series uses a contiguous vector of floats.
#include "runtime/live/live_snapshot_check.h"

#include "runtime/embed/embed_core.h"
#include "runtime/renderer/renderer_factory.h"

#include <doctest/doctest.h>

namespace caliper_live_views {

TEST_CASE("a series snapshot needs a unit stride") {
    CaliperCore core;
    // The check reads the renderer device even for a CPU tensor.
    core.renderer = caliper_host::core_select_renderer(nullptr);
    REQUIRE(core.renderer);
    float values[] = {2.0f, 3.0f, 5.0f};
    CaliperTensor data{};
    data.device = CALIPER_DEV_CPU;
    data.dtype = CALIPER_DT_F32;
    data.data = values;
    data.ndim = 1;
    data.shape[0] = 2;
    data.strides[0] = 1;
    CaliperLiveSnapshot snapshot{};
    snapshot.kind = CALIPER_LIVE_KIND_SERIES;
    snapshot.data = &data;
    std::string why;
    CHECK(validate(&core, snapshot, &why));
    data.strides[0] = 2;
    CHECK_FALSE(validate(&core, snapshot, &why));
    CHECK(why.find("row-major contiguous") != std::string::npos);
}

}  // namespace caliper_live_views
