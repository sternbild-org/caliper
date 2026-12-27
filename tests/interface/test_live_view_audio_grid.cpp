// One frame thread owns the hosted core and the catalog. Check the grid and
// the samples without a draw or a device. A failed apply stops the case.
#include "runtime/catalog_providers/live_catalog.h"
#include "runtime/embed/core_lifecycle.h"
#include "runtime/live/live_views_state.h"

#include <caliper/live_net.h>
#include <doctest/doctest.h>

#include <array>
#include <memory>

TEST_SUITE("audio") {
TEST_CASE("Live audio stays in the catalog without a grid cell") {
    // The hosted core borrows the renderer. CPU snapshots need no device initialization.
    auto renderer = caliper_host::core_select_renderer(nullptr);
    std::unique_ptr<CaliperCore, decltype(&caliper_core_destroy_hosted)> core(
        caliper_core_create_hosted(renderer.get()), caliper_core_destroy_hosted);
    REQUIRE(core);
    // The smaller reference canvas from UI Principles, Layout Checks.
    core->canvas_w = 1440;
    core->canvas_h = 900;

    float samples[] = {0.5f, -0.5f};
    CaliperTensor data{sizeof data, samples, CALIPER_DT_F32, 1, {2}, {1}, CALIPER_DEV_CPU};
    CaliperLiveSnapshot series{sizeof series, "signal", CALIPER_LIVE_KIND_SERIES, &data};
    series.series_total = data.shape[0];
    const auto series_cell = [&] {
        REQUIRE(caliper_core_live_apply(core.get(), &series));
        caliper_live_views::layout_views(core.get());
        const auto* plot = caliper_live_views::find(core.get(), series.name);
        REQUIRE(plot);
        REQUIRE(plot->cell_gen != 0);
        return std::array{plot->cell[0], plot->cell[1], plot->cell[2], plot->cell[3]};
    };
    const auto single_cell = series_cell();

    // Replace the first plot with audio. The next plot is still the only window.
    caliper_live::Snapshot audio;
    audio.kind = CALIPER_LIVE_KIND_AUDIO;
    audio.dtype = CALIPER_DT_F32;
    audio.ndim = 2;
    audio.shape[0] = data.shape[0];
    audio.shape[1] = 1;  // Mono.
    audio.sample_rate = CALIPER_NET_AUDIO_MIN_RATE_HZ;
    audio.borrow_host(samples, sizeof samples);
    REQUIRE(caliper_live_views::audio_apply(core.get(), "signal", audio, nullptr));
    series.name = "loss";
    const auto mixed_cell = series_cell();
    CHECK(mixed_cell == single_cell);
    const auto* signal = caliper_live_views::find(core.get(), "signal");
    REQUIRE(signal);
    CHECK(signal->cell_gen == 0);
    const auto generation = core->live_views->grid_gen;
    caliper_live_views::layout_views(core.get());
    CHECK(core->live_views->grid_gen == generation);

    caliper_host::LiveCatalog catalog;
    catalog.update(core.get(), "session");
    const auto served = catalog.read("live:signal", {});
    REQUIRE(served.error.ok());
    CHECK(served.tensor.sample_rate_hz() == audio.sample_rate);
    REQUIRE(served.tensor.numel() == series.series_total);
    CHECK(served.tensor.element(0) == samples[0]);
    CHECK(served.tensor.element(1) == samples[1]);
}
}  // TEST_SUITE("audio")
