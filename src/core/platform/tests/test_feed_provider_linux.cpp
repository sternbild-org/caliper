// A Linux host with procfs supplies real percentages on each run. Stop the
// sampler before the local store dies, including on a failed assertion.
#include "core/platform/feed_provider.h"
#include "core/stores/feed_store.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <future>
#include <string_view>
#include <vector>

namespace {
using namespace caliper_host;

struct Run {
    std::promise<void> first_read;
    explicit Run(FeedStore& store) {
        feed_provider_start(store, [this, first = true](const char*, uint64_t) mutable {
            if (first) first_read.set_value();
            first = false;
        });
    }
    ~Run() { feed_provider_stop(); }
};

int64_t now_ns() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

TEST_CASE("Linux feed retains aligned CPU and memory samples across a restart") {
    FeedStore store;
    CHECK(store.channel_count() == 0u);
    CHECK(store.caps() == 0u);

    uint64_t cpu_seq = 0;
    uint64_t memory_seq = 0;
    auto sample = [&] {
        const int64_t start = now_ns();
        uint32_t capacity = 0;
        uint64_t newest = 0;
        {
            Run run(store);
            feed_provider_start(store);  // A second start must keep the first sampler.
            REQUIRE(store.caps() == CALIPER_FEED_CAP_LIVE);
            REQUIRE(store.ring_state("sys.mem.used", &capacity, &newest));
            CHECK(newest >= memory_seq);
            REQUIRE(store.ring_state("sys.cpu.util", &capacity, &newest));
            CHECK(newest >= cpu_seq);
            // Stop joins the thread after it finishes the entire tick.
            run.first_read.get_future().wait();
        }
        CaliperFeedSample cpu{};
        uint64_t tail = 0;
        REQUIRE(store.read("sys.cpu.util", &cpu, 1, &tail) == 1);
        REQUIRE(cpu.seq > cpu_seq);
        cpu_seq = cpu.seq;
        CHECK(cpu.t_ns >= start);
        CHECK(cpu.t_ns <= now_ns());
        // Both percentages span the fraction from zero to the whole machine.
        CHECK(cpu.value >= 0);
        CHECK(cpu.value <= 100);

        std::vector<CaliperFeedSample> memory(capacity);
        memory.resize(store.read("sys.mem.used", memory.data(), capacity, &memory_seq));
        auto same_tick = std::find_if(memory.begin(), memory.end(), [&](const auto& entry) {
            return entry.t_ns == cpu.t_ns;
        });
        REQUIRE(same_tick != memory.end());
        CHECK(same_tick->value >= 0);
        CHECK(same_tick->value <= 100);
    };

    sample();
    const auto channels = store.channel_count();
    for (uint32_t i = 0; i < channels; ++i) {
        CaliperFeedChannelInfo info{};
        info.struct_size = sizeof(info);
        REQUIRE(store.channel_info(i, &info));
        if (std::string_view(info.id) == "sys.cpu.util" || std::string_view(info.id) == "sys.mem.used") {
            CHECK(std::string_view(info.units) == "%");
            CHECK(info.nominal_hz == 10); // telemetry_feed_period_ms in registry/limits.toml
        }
    }
    sample();
    CHECK(store.channel_count() == channels);
    feed_provider_stop();
}
} // namespace
