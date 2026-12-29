// The frame thread validates a source before it commits a panel. The panel
// keeps a copy of the PCM samples and can release the source after the call.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace caliper_live { struct Snapshot; }

namespace caliper_live_views {

class AudioPayload {
public:
    static bool validate(const caliper_live::Snapshot& snap, std::string* why);
    void assign(const caliper_live::Snapshot& snap);

    const std::vector<float>& samples() const { return audio_samples; }
    uint32_t rate() const { return audio_sample_rate; }
    int64_t frames() const { return audio_frames; }
    int32_t channels() const { return audio_channels; }

private:
    uint32_t audio_sample_rate = 0;
    int64_t audio_frames = 0;
    int32_t audio_channels = 0;
    std::vector<float> audio_samples;
};

}  // namespace caliper_live_views
