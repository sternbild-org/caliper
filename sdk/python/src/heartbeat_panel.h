// The render thread publishes a moving strip to show frame progress.
// HeartbeatPanel owns the pixels, and the caller owns the core and
// handles a failed update.
#pragma once

#include <caliper/embed.h>

#include <cstdint>
#include <vector>

namespace caliper_py {

inline constexpr const char* kHeartbeatView = "caliper.render";

class HeartbeatPanel {
public:
    bool update(CaliperCore* core, uint64_t frames_seen);

private:
    std::vector<float> pixels_;
};

}  // namespace caliper_py
