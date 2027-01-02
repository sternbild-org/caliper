// The sampler owns the result counts until stop joins it. Each result must
// describe the ring at the time of the callback, even when a read fails.
#include "core/platform/feed_provider.h"
#include "core/stores/feed_store.h"

#include <doctest/doctest.h>

#include <future>
#include <map>
#include <string>

TEST_CASE("Linux feed reports each channel's stored sequence or zero on every tick") {
    caliper_host::FeedStore store;
    std::map<std::string, uint64_t> last;
    auto run = [&] {
        std::promise<void> tick;
        auto ready = tick.get_future();
        std::map<std::string, size_t> reads;
        size_t results = 0;
        bool consistent = true;
        caliper_host::feed_provider_start(store, [&](const char* id, uint64_t seq) {
            uint64_t newest = 0;
            auto& previous = last[id];
            if (!store.ring_state(id, nullptr, &newest) ||
                (seq ? seq != previous + 1 || seq != newest : newest != previous))
                consistent = false;
            previous = newest;
            ++reads[id];
            if (++results == store.channel_count()) tick.set_value();
        });
        if (store.channel_count()) ready.wait();
        caliper_host::feed_provider_stop();

        CHECK(consistent);
        CHECK(reads.size() == store.channel_count());
        CHECK(reads["sys.cpu.util"] > 0);
        CHECK(reads["sys.cpu.util"] == reads["sys.mem.used"]);
    };
    run();
    run();  // The next callback must see the sequences of the same store.
}
