// Offscreen frame records follow the draws that consumed the texture updates.
#include "interface/embed_fixture.h"
#include "protocol/env_gen.h"
#include "runtime/embed/render_stats.h"
#include "support/gpu_skip.h"
#include "support/scoped_env.h"

#include <caliper/embed.h>
#include <caliper/live_views.h>
#include <doctest/doctest.h>

#include <map>
#include <memory>
#include <string>

TEST_CASE("Each completed canvas frame reports only its own updates after a reset") {
    const caliper_test::ScopedEnv enabled(caliper_env::kMetalStats, nullptr);
    const caliper_test::ScopedEnv vulkan(caliper_env::kVulkanStats, nullptr);
    const auto desc = base_desc();
    const auto canvas = offscreen_desc(1, 1);  // One texel suffices for a raw view.
    using Core = std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)>;
    caliper_host::HostRenderer::FrameStats fs;
    {
        Core off(caliper_core_create(&desc), caliper_core_shutdown);
        REQUIRE(off != nullptr);
        if (caliper_test::force_no_gpu() || !caliper_core_attach_canvas(off.get(), nullptr, &canvas))
            CALIPER_SKIP_NO_GPU(caliper_core_last_error(off.get()));
        CHECK_FALSE(caliper_stats::frame_stats(off.get(), &fs, false));
    }
    enabled.set("1");
    Core core(caliper_core_create(&desc), caliper_core_shutdown);
    REQUIRE(core != nullptr);
    REQUIRE(caliper_core_attach_canvas(core.get(), nullptr, &canvas));
    REQUIRE(caliper_stats::frame_stats(core.get(), &fs, true));
    CHECK(fs.frames == 0);
    CHECK(fs.frame_gpu_n == 0);

    float value = 0;
    const auto tensor = make_tensor(&value, CALIPER_DT_F32, {1, 1}, CALIPER_DEV_CPU);
    CaliperLiveSnapshot view{};
    view.struct_size = sizeof view;
    view.name = "cell";
    view.kind = CALIPER_LIVE_KIND_HEATMAP;
    view.flags = CALIPER_LIVE_APPLY_RAW;
    view.data = &tensor;
    view.vmax = 1;
    REQUIRE_MESSAGE(caliper_core_live_apply(core.get(), &view), caliper_core_last_error(core.get()));

    using Counts = std::map<std::string, uint64_t>;
    Counts paths;
    auto record = [&] {
        caliper_core_frame(core.get());
        CaliperFrameStats s{};
        s.struct_size = sizeof s;
        paths.clear();
        REQUIRE(caliper_core_frame_stats(core.get(), &s, true, [](void* p, const char* name, uint64_t n) {
            static_cast<Counts*>(p)->emplace(name, n);
        }, &paths));
        REQUIRE(s.recorded);
        CHECK(s.window_frames == 1);
        CHECK(s.frame_gpu_n <= 1);
        if (s.frame_gpu_n) CHECK(s.frame_gpu_ms_p50 > 0);
        return s.frames;
    };
    const auto first = record();
    CHECK(paths["cpu-staged"] == 1);
    CHECK(record() == first + 1);
    CHECK(paths.empty());
}
