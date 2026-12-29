// A SERIES update may span frames. Only a complete suffix reaches a reader.
#pragma once

#include "protocol/net/wire.h"
#include "runtime/live/live_series_ring.h"

#include <cstring>
#include <optional>
#include <utility>

namespace caliper_live {

struct SeriesDelta {
    uint64_t start = 0;
    std::vector<float> values;
    std::vector<int64_t> steps;   // Timeline stamps on an index series, coordinates on a step series.
    std::optional<int64_t> replace_from = std::nullopt;
};

class SeriesParts {
public:
    // The codec checks each section. Check continuity between sections of the same update here.
    std::optional<SeriesDelta> receive(const caliper_net::wire::Series& s) {
        if (!s.steps || !s.replace_from) {
            reset();
            return std::nullopt;
        }
        const size_t n = s.values.size / sizeof(float);
        if (!n || s.steps->size != n * sizeof(int64_t) || s.start > s.total || n > s.total - s.start)
            return std::nullopt;
        if (part.replace_from && (sub != s.sub || total != s.total || part.replace_from != s.replace_from ||
                                  s.start != part.start + part.values.size())) {
            reset();
            return std::nullopt;
        }
        if (!part.replace_from) {
            total = s.total;
            sub = s.sub;
            part.start = s.start;
            part.replace_from = s.replace_from;
        }
        const size_t offset = part.values.size();
        part.values.resize(offset + n);
        part.steps.resize(offset + n);
        std::memcpy(part.values.data() + offset, s.values.data, s.values.size);
        std::memcpy(part.steps.data() + offset, s.steps->data, s.steps->size);
        if (offset && part.steps[offset] <= part.steps[offset - 1]) {
            reset();
            return std::nullopt;
        }
        // Both senders retain this many samples. Bound a partial line by the same ring.
        if (part.values.size() > CALIPER_NET_SERIES_RETAIN_MIN) {
            const auto drop = part.values.size() - CALIPER_NET_SERIES_RETAIN_MIN;
            part.start += drop;
            part.values.erase(part.values.begin(), part.values.begin() + drop);
            part.steps.erase(part.steps.begin(), part.steps.begin() + drop);
        }
        if (s.start + n != total) return std::nullopt;
        return std::exchange(part, SeriesDelta{});
    }

    void reset() { part = {}; }

private:
    SeriesDelta part;
    uint64_t total = 0;
    uint32_t sub = 0;
};

}  // namespace caliper_live
