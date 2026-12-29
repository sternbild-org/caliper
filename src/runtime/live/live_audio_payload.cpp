// Validate the shape, kind and host pointer of an audio snapshot.
// The payload copies frames-first f32 PCM from a validated snapshot.
// The copy owns its samples, and the snapshot lends its bytes for the call.
#include "runtime/live/live_audio_payload.h"

#include "caliper/live.h"
#include "caliper/live_net.h"
#include "compute/live/live_source.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace caliper_live_views {

bool AudioPayload::validate(const caliper_live::Snapshot& snap, std::string* why) {
    auto afail = [&](const std::string& w) {
        if (why) *why = w;
        return false;
    };
    if (snap.kind != CALIPER_LIVE_KIND_AUDIO) return afail("audio_apply: snapshot kind must be audio");
    if (snap.dtype != CALIPER_DT_F32 || snap.ndim != 2)
        return afail("audio_apply: audio payload must be 2-D f32 (F, C)");
    const int64_t frames = snap.shape[0];
    const int64_t channels = snap.shape[1];
    if (frames < 1 || frames > (int64_t)CALIPER_NET_AUDIO_MAX_FRAMES ||
        channels < 1 || channels > (int64_t)CALIPER_NET_AUDIO_MAX_CHANNELS)
        return afail("audio_apply: invalid frames or channels");
    if ((uint64_t)frames > CALIPER_NET_RESOURCE_MAX_BYTES / ((uint64_t)channels * sizeof(float)))
        return afail("audio_apply: payload exceeds maximum byte limit");
    if (snap.sample_rate < CALIPER_NET_AUDIO_MIN_RATE_HZ || snap.sample_rate > CALIPER_NET_AUDIO_MAX_RATE_HZ)
        return afail("audio_apply: sample_rate must be in 8000..192000");
    if (!snap.host_base) return afail("audio_apply: host_base is null");
    return true;
}

void AudioPayload::assign(const caliper_live::Snapshot& snap) {
    const int64_t frames = snap.shape[0];
    const int64_t channels = snap.shape[1];
    const size_t total_floats = static_cast<size_t>(frames) * static_cast<size_t>(channels);
    const uint8_t* src = static_cast<const uint8_t*>(snap.host_base) + snap.byte_offset;
    audio_samples.resize(total_floats);
    std::memcpy(audio_samples.data(), src, total_floats * sizeof(float));
    audio_sample_rate = snap.sample_rate;
    audio_frames = frames;
    audio_channels = static_cast<int32_t>(channels);
}

}  // namespace caliper_live_views
