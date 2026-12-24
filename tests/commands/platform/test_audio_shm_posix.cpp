#include "audio_shm.h"
#include "../audio_wire_fixture.h"
#include "../../support/scoped_env.h"
#include "../../support/test_wait.h"
#include "caliper/live.h"
#include "compute/live/live_source.h"
#include <unistd.h>

TEST_SUITE("gpu") {
TEST_CASE("audio shm: ShmSource skips CALIPER_LIVE_KIND_AUDIO when CALIPER_AUDIO is off") {
    std::shared_ptr<void> dev;
    if (!audio_reader_device(dev)) CALIPER_SKIP_NO_GPU("no Metal device");
    void* dev_ptr = dev.get();
    caliper_test::ScopedEnv env(caliper_env::kAudio);
    const std::string session = "aud-" + std::to_string(getpid());

    CaliperLiveClientDesc cdesc{};
    cdesc.struct_size = sizeof(cdesc);
    cdesc.session = session.c_str();
    cdesc.script = "test_audio_shm_gate";
    cdesc.flags = CALIPER_LIVE_CLIENT_NO_SESSION_FILE;
    std::unique_ptr<CaliperLiveClient, decltype(&caliper_live_client_close)> client(
        caliper_live_client_open(&cdesc), caliper_live_client_close);
    REQUIRE_MESSAGE(client != nullptr, caliper_live_last_error());

    CaliperLiveViewDesc sdesc{};
    sdesc.struct_size = sizeof(sdesc);
    sdesc.name = "loss";
    sdesc.kind = CALIPER_LIVE_KIND_SERIES;
    sdesc.dtype = CALIPER_DT_F32;
    sdesc.ndim = 1;
    sdesc.shape[0] = 64;
    CaliperLiveSegment* series_seg = caliper_live_client_add_view(client.get(), &sdesc);
    REQUIRE_MESSAGE(series_seg != nullptr, caliper_live_last_error());
    {
        CaliperLiveSegmentInfo sinfo{};
        sinfo.struct_size = sizeof(sinfo);
        REQUIRE(caliper_live_segment_info(series_seg, &sinfo) == 1);
        const int slot = caliper_live_segment_acquire(series_seg, nullptr);
        REQUIRE(slot == 0);
        auto* dst = reinterpret_cast<float*>(static_cast<uint8_t*>(sinfo.host_ptr) + sinfo.slot_offset[slot]);
        dst[0] = 0.5f;
        CaliperLivePublish pub{};
        pub.struct_size = sizeof(pub);
        pub.stamp_ns = caliper_live_now_ns();
        pub.series_total = 1;
        pub.stats_count = 2;
        REQUIRE(caliper_live_segment_publish(series_seg, slot, &pub) == 1);
    }

    const std::vector<float> pcm = {-0.5f, 0.5f, -0.25f, 0.25f, 0.125f, -0.125f, 0.75f, -0.75f};
    CaliperLiveViewDesc adesc{};
    adesc.struct_size = sizeof(adesc);
    adesc.name = "speech";
    adesc.kind = CALIPER_LIVE_KIND_AUDIO;
    adesc.dtype = CALIPER_DT_F32;
    adesc.ndim = 2;
    adesc.shape[0] = 4;
    adesc.shape[1] = 2;
    CaliperLiveSegment* audio_seg = caliper_live_client_add_view(client.get(), &adesc);
    REQUIRE_MESSAGE(audio_seg != nullptr, caliper_live_last_error());
    {
        CaliperLiveSegmentInfo ainfo{};
        ainfo.struct_size = sizeof(ainfo);
        REQUIRE(caliper_live_segment_info(audio_seg, &ainfo) == 1);
        const int slot = caliper_live_segment_acquire(audio_seg, nullptr);
        REQUIRE(slot >= 0);
        auto* dst = static_cast<uint8_t*>(ainfo.host_ptr) + ainfo.slot_offset[slot];
        std::memcpy(dst, pcm.data(), pcm.size() * sizeof(float));
        auto* stats = reinterpret_cast<float*>(static_cast<uint8_t*>(ainfo.host_ptr) + ainfo.stats_offset[slot]);
        stats[0] = -0.75f;
        stats[1] = 0.75f;
        stats[2] = 0.5f;
        REQUIRE(caliper_live_segment_set_audio_rate(audio_seg, slot, 48000u) == 1);
        CaliperLivePublish pub{};
        pub.struct_size = sizeof(pub);
        pub.stamp_ns = caliper_live_now_ns();
        pub.stats_count = 3;
        REQUIRE(caliper_live_segment_publish(audio_seg, slot, &pub) == 1);
    }

    env.set(nullptr);
    CHECK_FALSE(caliper_audio::enabled());
    {
        std::string err;
        auto src = caliper_live::open_shm_source(session, dev_ptr, &err, nullptr);
        REQUIRE_MESSAGE(src != nullptr, err);
        std::vector<caliper_live::SourceView> views;
        REQUIRE(src->sync(&views));
        REQUIRE(views.size() == 1);
        CHECK(views[0].name == "loss");
        CHECK(views[0].kind == CALIPER_LIVE_KIND_SERIES);
    }

    env.set("0");
    CHECK_FALSE(caliper_audio::enabled());
    {
        std::string err;
        auto src = caliper_live::open_shm_source(session, dev_ptr, &err, nullptr);
        REQUIRE_MESSAGE(src != nullptr, err);
        std::vector<caliper_live::SourceView> views;
        REQUIRE(src->sync(&views));
        REQUIRE(views.size() == 1);
        CHECK(views[0].name == "loss");
        CHECK(views[0].kind == CALIPER_LIVE_KIND_SERIES);
    }

    env.set("1");
    CHECK(caliper_audio::enabled());
    {
        std::string err;
        auto src = caliper_live::open_shm_source(session, dev_ptr, &err, nullptr);
        REQUIRE_MESSAGE(src != nullptr, err);
        std::vector<caliper_live::SourceView> views;
        REQUIRE(src->sync(&views));
        REQUIRE(views.size() == 2);
        uint64_t audio_key = 0;
        for (const auto& v : views) {
            if (v.name == "speech") {
                CHECK(v.kind == CALIPER_LIVE_KIND_AUDIO);
                audio_key = v.key;
            }
        }
        REQUIRE(audio_key != 0);
        caliper_live::Snapshot snap{};
        REQUIRE(src->take(audio_key, 0, &snap));
        CHECK(snap.kind == CALIPER_LIVE_KIND_AUDIO);
        CHECK(snap.sample_rate == 48000u);
        CHECK(snap.shape[0] == 4);
        CHECK(snap.shape[1] == 2);
        const auto* got = static_cast<const uint8_t*>(snap.host_base) + snap.byte_offset;
        CHECK(std::memcmp(got, pcm.data(), pcm.size() * sizeof(float)) == 0);
    }
}
}  // TEST_SUITE("gpu")
