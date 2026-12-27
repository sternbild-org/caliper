// Tests for the platform telemetry providers behind caliper.feed.v1 (feed spec
// §4 / T2 on macOS; §6.2 on Windows). The sampling thread is
// real-sensor-dependent, so the deterministic cases here cover only the
// LIFECYCLE (start/stop clean, and re-startable across the embed
// create/shutdown/create cycling that runs services twice) and a live smoke
// (the first read of each guaranteed channel that the provider registers gives
// a sample). Each wait ends at a read result of the sampler, and never at a
// time. REQUIRE/CHECK operands are pulled into locals first (MSVC-safe).
#include <doctest/doctest.h>

#include "core/stores/feed_store.h"

#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

using caliper_host::FeedStore;

#include "feed_channels.h"

namespace {

// The read results of one provider start, in the order of the ticks. A test
// stops the provider before this object goes away.
class ReadResults {
public:
    caliper_host::FeedReadResult sink() {
        return [this](const char* channel, uint64_t seq) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                results_[channel].push_back(seq);
            }
            changed_.notify_all();
        };
    }

    // Waits for tick `tick` (from 1) to read the channel. Returns the seq of
    // the sample, or 0 when the sensor gave no value.
    uint64_t wait(const std::string& channel, size_t tick) {
        std::unique_lock<std::mutex> lock(mutex_);
        const std::vector<uint64_t>& results = results_[channel];
        changed_.wait(lock, [&] { return results.size() >= tick; });
        return results[tick - 1];
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::map<std::string, std::vector<uint64_t>> results_;
};

std::set<std::string> channel_ids(FeedStore& s) {
    std::set<std::string> ids;
    uint32_t n = s.channel_count();
    for (uint32_t i = 0; i < n; ++i) {
        CaliperFeedChannelInfo info;
        info.struct_size = sizeof(CaliperFeedChannelInfo);
        if (s.channel_info(i, &info)) ids.insert(info.id);
    }
    return ids;
}

// A channel that is not registered gets no read result, thus a wait for it has no end.
void require_always_ticks(FeedStore& s) {
    if (channel_ids(s).count(kAlwaysTicks) != 0) return;
    caliper_host::feed_provider_stop();   // before a failure ends the test
    FAIL(std::string(kAlwaysTicks) << " is not registered");
}

}  // namespace

TEST_CASE("feed provider: start registers the guaranteed tier, caps LIVE") {
    FeedStore store;
    caliper_host::feed_provider_start(store);

    uint32_t caps = store.caps();
    uint32_t count = store.channel_count();
    CHECK(caps == CALIPER_FEED_CAP_LIVE);   // >=1 channel => LIVE

    // A Mac without GPU performance counters (a hosted CI runner is a VM) has
    // no sys.gpu.util: a missing device, not a provider bug. It is required
    // only where a GPU must be present (CALIPER_REQUIRE_GPU=1, as in ../../../../tests/support/gpu_skip.h).
    const char* rg = std::getenv("CALIPER_REQUIRE_GPU");
    const bool require_gpu = rg && std::strcmp(rg, "1") == 0;
    std::set<std::string> ids = channel_ids(store);
    uint32_t required = 0;
    for (const char* id : kGuaranteed) {
        bool present = ids.count(id) != 0;
        if (!present && std::strcmp(id, "sys.gpu.util") == 0 && !require_gpu) {
            MESSAGE("no GPU utilisation counters here; sys.gpu.util not required");
            continue;
        }
        ++required;
        CHECK(present);
    }
    CHECK(count >= required);

    caliper_host::feed_provider_stop();   // BEFORE `store` dies (it writes into it)
}

TEST_CASE("feed provider: start/stop cycles cleanly (embed double-cycle), "
          "channels stable, seq monotonic across cycles") {
    FeedStore store;
    ReadResults cycle1, cycle2;

    caliper_host::feed_provider_start(store, cycle1.sink());
    uint32_t count1 = store.channel_count();
    require_always_ticks(store);
    // Two samples, so that a reset to seq 1 is visible in the second cycle.
    cycle1.wait(kAlwaysTicks, 2);
    caliper_host::feed_provider_stop();
    // The sampler is joined, so this is the last seq of cycle 1.
    uint32_t capacity = 0;
    uint64_t last_seq_cycle1 = 0;
    store.ring_state(kAlwaysTicks, &capacity, &last_seq_cycle1);

    // Second cycle on the SAME persistent store (mirrors services_init running a
    // second time in the embed battery): channels must NOT duplicate, and the
    // per-channel seq must keep climbing — never reset.
    caliper_host::feed_provider_start(store, cycle2.sink());
    uint32_t count2 = store.channel_count();
    // A reset shows as 1, also when later ticks have passed the last seq of cycle 1.
    const uint64_t first_seq_cycle2 = cycle2.wait(kAlwaysTicks, 1);
    caliper_host::feed_provider_stop();

    CHECK(count2 == count1);                     // no duplicate registration
    CHECK(last_seq_cycle1 >= 2u);                // cycle 1 produced samples
    CHECK(first_seq_cycle2 > last_seq_cycle1);   // seq advanced, no reset

    // A third stop with nothing running must be a safe no-op.
    caliper_host::feed_provider_stop();
}

TEST_CASE("feed provider: live smoke — each guaranteed channel yields a sample") {
    FeedStore store;
    ReadResults reads;
    caliper_host::feed_provider_start(store, reads.sink());

    if (store.caps() != CALIPER_FEED_CAP_LIVE) {
        caliper_host::feed_provider_stop();
        MESSAGE("provider vended no channels on this host — smoke skipped");
        return;
    }

    const std::set<std::string> ids = channel_ids(store);
    require_always_ticks(store);
    for (const char* id : kGuaranteed) {
        // A missing device has no channel. The first case above decides which
        // channels a host must have.
        if (ids.count(id) == 0) continue;
        const uint64_t first = reads.wait(id, 1);
        CHECK_MESSAGE(first != 0, std::string(id) << " is registered, but its first read gave no value");
        if (first == 0) continue;
        uint64_t cur = 0;
        CaliperFeedSample buf[16];
        uint32_t n = store.read(id, buf, 16, &cur);
        float value = buf[n - 1].value;
        // Plausibility (utils are %, thermal is 0..3).
        if (std::string(id) == "sys.thermal.state") {
            CHECK(value >= 0.0f);
            CHECK(value <= 3.0f);
        } else {
            CHECK(value >= 0.0f);
            CHECK(value <= 100.0f);
        }
    }

    caliper_host::feed_provider_stop();
}
