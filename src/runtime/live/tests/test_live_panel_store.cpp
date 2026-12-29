// A core owns one panel per name. Exercise replacement and pause on the
// frame thread with CPU audio, without a window or renderer.
#include "runtime/live/live_panel_store.h"

#include <doctest/doctest.h>

TEST_CASE("live panel replacement commits the new kind in place after pause") {
    using namespace caliper_live_views;
    CaliperCore core;
    CaliperLiveViewsState store;
    core.live_views = &store;
    auto& first = store_panel(&core, std::make_unique<View>("wave", CALIPER_LIVE_KIND_SERIES));
    first.placed = true;
    first.pos_x = 18.0f;
    first.size_y = 240.0f;
    first.count_update(2);
    auto& other = store_panel(&core, std::make_unique<View>("loss", CALIPER_LIVE_KIND_SERIES));

    float pcm[] = {0.25f};
    caliper_live::Snapshot s;
    s.kind = CALIPER_LIVE_KIND_AUDIO;
    s.dtype = CALIPER_DT_F32;
    s.ndim = 2;
    s.shape[0] = s.shape[1] = 1;
    s.sample_rate = 48000;
    s.host_base = pcm;
    s.seq = 3;
    std::string why;
    caliper_core_live_set_paused(&core, 1);
    REQUIRE(audio_apply(&core, "wave", s, &why));
    REQUIRE(find(&core, "wave") == &first);
    CHECK(first.dropped == 1);
    CHECK(first.seq == 2);

    caliper_core_live_set_paused(&core, 0);
    REQUIRE(audio_apply(&core, "wave", s, &why));
    REQUIRE(store.views.size() == 2);
    CHECK(store.views[1].get() == &other);
    const auto& wave = *store.views[0];
    CHECK(wave.kind == kKindAudio);
    CHECK(wave.placed);
    CHECK(wave.pos_x == 18.0f);
    CHECK(wave.size_y == 240.0f);
    CHECK(wave.seq == 3);
    CHECK(wave.updates == 1);
    CHECK(wave.creates == 1);
    CHECK(wave.dropped == 0);
}
