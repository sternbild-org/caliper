#pragma once
// The list of the steps that the history keeps, as its readers get it, and
// the owner that makes it (history.h).
//
// The step history has one KeptStepList for each shown instrument. The list
// is the union of the steps of several rings. A read adds the new steps to it
// and drops the oldest ones, and it goes over no other step. An older step
// that comes or goes makes the list again from there on.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <core/session/append_only.h>
#include <core/session/kept_values.h>

namespace caliper_builder {

// Steps in ascending order that never change. A copy shares them.
class KeptSteps {
public:
    KeptSteps() = default;
    // The list of a host that keeps its steps elsewhere.
    KeptSteps(std::vector<std::int64_t> steps);
    KeptSteps(std::initializer_list<std::int64_t> steps) : KeptSteps(std::vector<std::int64_t>(steps)) {}

    const std::int64_t* begin() const { return first_; }
    const std::int64_t* end() const { return first_ + count_; }
    std::size_t size() const { return count_; }
    bool empty() const { return count_ == 0; }
    std::int64_t front() const { return *first_; }
    std::int64_t back() const { return first_[count_ - 1]; }
    std::int64_t operator[](std::size_t i) const { return first_[i]; }
    // Two lists of one version have the same steps. An empty list can have the version 0.
    std::uint64_t version() const { return version_; }
    friend bool operator==(const KeptSteps& a, const KeptSteps& b) {
        return a.count_ == b.count_ && (a.first_ == b.first_ || std::equal(a.begin(), a.end(), b.begin()));
    }
    friend bool operator!=(const KeptSteps& a, const KeptSteps& b) { return !(a == b); }

private:
    friend class KeptStepList;
    std::shared_ptr<const void> block_;
    const std::int64_t* first_ = nullptr;
    std::size_t count_ = 0;
    std::uint64_t version_ = 0;
};

class KeptStepList {
public:
    KeptStepList() = default;
    KeptStepList(KeptStepList&&) = default;
    KeptStepList& operator=(KeptStepList&&) = default;
    // A copy makes a list of its own from the rings that it reads.
    KeptStepList(const KeptStepList&) {}
    KeptStepList& operator=(const KeptStepList&) { return *this = KeptStepList(); }

    // The union of the steps of `rings`, which calls its argument with each ring (KeptValues) and the first value
    // that the list shows of it. `visits` grows by the steps that the read went over.
    template <class Rings>
    KeptSteps read(const Rings& rings, std::uint64_t& visits);

private:
    struct Seen {
        RingMark mark;
        std::optional<std::int64_t> first;
    };
    // The list has `steps` from the step `lo` to before `hi`, or to its end. Returns whether that changed it.
    bool put(std::int64_t lo, std::optional<std::int64_t> hi, std::vector<std::int64_t> steps, std::uint64_t& visits);
    KeptSteps view(bool changed);
    std::size_t index_of(std::int64_t step) const {
        return static_cast<std::size_t>(std::lower_bound(steps_.data(), steps_.data() + steps_.size(), step) - steps_.data());
    }

    AppendOnly<std::int64_t> steps_;
    std::vector<Seen> seen_;
    std::uint64_t version_ = 0;
};

template <class Rings>
KeptSteps KeptStepList::read(const Rings& rings, std::uint64_t& visits) {
    // The steps of the rings from `lo` to before `hi`. A ring has its steps in order, thus one pass merges them.
    const auto merged = [&](std::int64_t lo, std::optional<std::int64_t> hi) {
        std::vector<std::int64_t> all;
        rings([&](const auto& ring, auto shown) {
            const auto middle = static_cast<std::ptrdiff_t>(all.size());
            const auto end = hi ? ring.lower_bound(*hi) : ring.end();
            for (auto at = std::max(shown, ring.lower_bound(lo)); at < end; ++at) all.push_back(at->first);
            visits += all.size() - static_cast<std::size_t>(middle);
            std::inplace_merge(all.begin(), all.begin() + middle, all.end());
            all.erase(std::unique(all.begin(), all.end()), all.end());
        });
        return all;
    };
    const auto earlier = [](std::optional<std::int64_t> a, std::optional<std::int64_t> b) {
        return a && b ? std::min(*a, *b) : a ? a : b;
    };
    std::vector<Seen> now;
    std::optional<std::int64_t> first, from;   // the first step of the list, and the step from which it can differ
    rings([&](const auto& ring, auto shown) {
        now.push_back({ring.mark(), shown == ring.end() ? std::nullopt : std::optional<std::int64_t>(shown->first)});
        const auto& step = now.back().first;
        first = earlier(first, step);
        const Seen before = now.size() <= seen_.size() ? seen_[now.size() - 1] : Seen{};
        from = earlier(from, ring.changed_from(before.mark));
        if (step && (!before.first || *step < *before.first)) from = earlier(from, step);
    });
    if (now.size() < seen_.size() || !first) from = std::numeric_limits<std::int64_t>::min();
    bool changed = false;
    if (first) {
        // The oldest steps that left the list. A step that left one ring stays when another ring has it.
        if (const auto gone = index_of(*first)) {
            steps_.drop_front(gone);
            changed = true;
        }
        for (std::size_t i = 0; i < now.size() && i < seen_.size(); ++i) {
            if (!seen_[i].first || (now[i].first && *now[i].first <= *seen_[i].first)) continue;
            const auto lo = std::max(*first, *seen_[i].first);
            const auto hi = earlier(now[i].first, from);
            if (!hi || lo < *hi) changed |= put(lo, hi, merged(lo, hi), visits);
        }
    }
    if (from) changed |= put(*from, std::nullopt, merged(*from, std::nullopt), visits);
    seen_ = std::move(now);
    return view(changed);
}

}  // namespace caliper_builder
