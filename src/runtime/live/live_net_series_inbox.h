// Queue series deltas for the frame thread and apply them to the value and step rings.
// The source assigns the publication sequence. An allocation failure gives no snapshot.
#pragma once

#include "compute/live/live_source.h"
#include "protocol/net/wire.h"
#include "runtime/live/live_net_buffer.h"
#include "runtime/live/live_net_source.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace caliper_live {

struct SeriesDelta {
    uint64_t start = 0;
    std::vector<float> values;
    std::vector<int64_t> steps;   // empty when unstamped, else values.size() entries
    // Only a complete step update supplies the first step to replace. Stamps alone are incidental.
    std::optional<int64_t> replace_from = std::nullopt;
};

// The network thread queues deltas under the source lock. The frame thread
// detaches them under that lock and owns both rings after the handoff.
class NetSeriesInbox {
public:
    static SeriesDelta decode(const caliper_net::wire::Series& s, bool timelines_listed);
    void push(SeriesDelta delta, uint64_t stamp);
    void drain(std::deque<SeriesDelta>& deltas, uint64_t& stamp);
    bool apply(const NetDevice& device, const std::deque<SeriesDelta>& deltas, uint64_t seq, uint64_t stamp,
               Snapshot* out);
    bool steps(uint64_t first, size_t count, std::vector<int64_t>* out) const;

private:
    static constexpr uint64_t kSeriesRing = NetSource::kSeriesRing;

    std::deque<SeriesDelta> pending;
    uint64_t pending_end = 0;   // the largest end among the queued deltas
    uint64_t series_stamp = 0;  // stamp_ns of the newest SERIES message

    NetBuffer ring;
    uint64_t ring_total = 0;
    std::vector<int64_t> step_ring;
    bool has_series_steps = false;
    bool by_step = false;
};

}  // namespace caliper_live
