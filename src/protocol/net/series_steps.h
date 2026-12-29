#pragma once

#include "protocol/net/wire.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace caliper_net {

// A replacement can discard calls that an index-only peer still needs as appends.
struct StepHistory {
    struct Sample {
        int64_t step;
        float value;
    };
    std::deque<Sample> line, calls;
    std::optional<int64_t> first_cut;

    void append(int64_t cut, Sample sample, size_t capacity) {
        if (!first_cut || cut < *first_cut) first_cut = cut;
        while (!line.empty() && line.back().step >= cut) line.pop_back();
        line.push_back(sample);
        calls.push_back(sample);
        while (line.size() > capacity) line.pop_front();
        while (calls.size() > capacity) calls.pop_front();
    }

    size_t bytes() const { return (line.size() + calls.size()) * sizeof(Sample); }
};

// Keep one immutable suffix across parts, including while a socket has no room.
// The append count advances even when the replacement leaves the line length unchanged.
struct StepCursor {
    std::optional<int64_t> cut;
    bool backfilling = false;
    void replace(int64_t step) {
        if (!cut || step < *cut) cut = step;
    }

    void backfill(const StepHistory& h, uint64_t count) {
        if (!count || h.line.empty()) return;
        backfilling = true;
        if (count >= h.line.size()) replace(*h.first_cut);
        else replace(h.line[h.line.size() - count].step);
    }

    struct Update {
        std::vector<float> values;
        std::vector<int64_t> steps, stamps;
        std::optional<int64_t> from;
        uint64_t total, stamp_ns;
        size_t sent = 0;
    };
    std::optional<Update> update;

    void prepare(const StepHistory& h, uint64_t next, uint64_t total, uint64_t stamp_ns,
                 bool by_step, bool timelines, bool upstream = false) {
        if (update) return;
        auto& u = update.emplace();
        u.total = total;
        u.stamp_ns = stamp_ns;
        // A hub can have index-only viewers. Forward each live call to it,
        // with a new update at each rewind. After a gap, restore the retained line.
        const bool relay = by_step && upstream && !backfilling && total - next <= h.calls.size();
        backfilling = false;
        const auto& samples = by_step && !relay ? h.line : h.calls;
        const auto end = samples.end();
        auto begin = end - std::min<uint64_t>(total - next, samples.size());
        if (by_step) {
            if (relay) {
                u.from = begin->step;
            } else {
                if (cut) {
                    begin = std::lower_bound(samples.begin(), end, *cut,
                        [](const auto& row, int64_t key) { return row.step < key; });
                }
                u.from = cut ? cut : (begin == samples.begin() ? h.first_cut : std::optional<int64_t>(begin->step));
            }
        }
        cut.reset();
        for (auto row = begin; row != end; ++row) {
            if (relay && !u.steps.empty() && row->step <= u.steps.back()) {
                u.total -= end - row;
                for (; row != end; ++row) replace(row->step);
                break;
            }
            u.values.push_back(row->value);
            if (by_step) u.steps.push_back(row->step);
            else if (timelines) {
                u.stamps.push_back(row->step);
                u.stamps.push_back(CALIPER_NET_STAMP_ABSENT);
            }
        }
    }

    void part(wire::Series& m, size_t limit) const {
        const auto& u = *update;
        const size_t n = std::min(limit, u.values.size() - u.sent);
        m.start = u.total - (u.values.size() - u.sent);
        m.total = u.total;
        m.stamp_ns = u.stamp_ns;
        m.values = wire::Section::make("values", CALIPER_NET_DTYPE_F32, {(int64_t)n},
                                       u.values.data() + u.sent, n * sizeof(float));
        if (u.from) {
            m.replace_from = u.from;
            m.steps = wire::Section::make("steps", CALIPER_NET_DTYPE_I64, {(int64_t)n},
                                          u.steps.data() + u.sent, n * sizeof(int64_t));
        } else if (!u.stamps.empty()) {
            m.stamps = wire::Section::make("stamps", CALIPER_NET_DTYPE_I64, {(int64_t)n, 2},
                                           u.stamps.data() + 2 * u.sent, 2 * n * sizeof(int64_t));
        }
    }

    void sent(const wire::Series& m, uint64_t& next) {
        update->sent += m.values.shape[0];
        if (update->sent == update->values.size()) {
            next = m.total;
            update.reset();
        }
    }
};

}  // namespace caliper_net
