#pragma once
// The provider registers readable sensors before it starts the sampler.
// The store owns the channels and keeps their history on duplicate registration.
#include "core/stores/feed_store.h"

#include <cstdint>
#include <initializer_list>
#include <utility>

namespace caliper_host::system_feed {

struct Channel {
    const char* id;
    const char* name;
    const char* units;
};

inline constexpr Channel cpu{"sys.cpu.util", "CPU Utilization", "%"};
inline constexpr Channel memory{"sys.mem.used", "Memory Used", "%"};
inline constexpr Channel thermal{"sys.thermal.state", "Thermal State", ""};
inline constexpr Channel gpu{"sys.gpu.util", "GPU Utilization", "%"};
inline constexpr Channel gpu_temperature{"sys.gpu.temp", "GPU Temperature", "degC"};
inline constexpr Channel gpu_power{"sys.gpu.power", "GPU Power", "W"};
inline constexpr Channel fan{"sys.fan.rpm", "Fan Speed", "rpm"};
inline constexpr Channel temperature{"sys.temp.battery", "Battery Temperature", "degC"};
inline constexpr Channel power{"sys.power.battery", "Battery Power", "W"};

inline void register_channels(FeedStore& store, uint32_t capacity, int period_ms,
                              std::initializer_list<std::pair<Channel, bool>> probes) {
    for (const auto& [channel, readable] : probes) {
        if (readable)
            store.add_channel(channel.id, channel.name, channel.units, 1000.0f / period_ms, capacity);
    }
}

} // namespace caliper_host::system_feed
