// The frame thread must keep the samples and format after the producer reuses its slot.
#include "runtime/live/live_audio_payload.h"
#include "compute/live/live_source.h"

#include <doctest/doctest.h>

TEST_CASE("live audio preserves interleaved channels after the source changes") {
    float pcm[] = {0.0f, 1.0f, -1.0f, 0.5f, -0.5f};
    caliper_live::Snapshot s;
    s.kind = CALIPER_LIVE_KIND_AUDIO;
    s.ndim = 2;
    s.dtype = CALIPER_DT_F32;
    s.shape[0] = 2;
    s.shape[1] = 2;
    s.host_base = pcm;
    s.byte_offset = sizeof(float);
    s.sample_rate = 48000;
    caliper_live_views::AudioPayload audio;
    std::string why;
    REQUIRE(audio.validate(s, &why));
    audio.assign(s);
    pcm[1] = 0.0f;
    CHECK(audio.samples() == std::vector<float>{1.0f, -1.0f, 0.5f, -0.5f});
    CHECK(audio.frames() == 2);
    CHECK(audio.channels() == 2);
    CHECK(audio.rate() == 48000);
}
