#pragma once
// Each readable GPU counter retains the driver library until the sampler stops.
#include <functional>
#include <optional>

namespace caliper_host {

struct GpuFeeds {
    using Read = std::function<std::optional<float>()>;
    Read utilization;
    Read temperature;
    Read power;
};

GpuFeeds open_gpu_feeds();

} // namespace caliper_host
