#pragma once
// The values that one ring of the step history keeps, by step, oldest first
// (history.h). A Value has nbytes().
//
// Three readers follow a ring from frame to frame: the list of the kept steps
// (kept_steps.h), the rows of a window (window_rows.h) and the evaluations of a
// source (retained_evaluation.h). Each keeps the mark of its last read, and
// changed_from() gives the step from which it reads again. A new newest step
// and an oldest step that leaves change nothing before them, thus a reader of a
// long ring goes over the new steps only.
//
// The step history calls each function under its lock.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>

namespace caliper_builder {

// What a reader has of a ring.
struct RingMark {
    std::uint64_t ring = 0;               // the ring, 0 for none
    std::uint64_t change = 0;             // its changes until then
    std::optional<std::int64_t> newest;   // the newest step that the reader has
};

template <class Value>
class KeptValues {
public:
    using Items = std::deque<std::pair<std::int64_t, Value>>;
    using const_iterator = typename Items::const_iterator;

    KeptValues() = default;
    // The copy is another ring, because the two change apart from each other.
    KeptValues(const KeptValues& other) : items_(other.items_), bytes_(other.bytes_), last_(other.last_) {}
    KeptValues(KeptValues&& other) : KeptValues() { swap(other); }
    KeptValues& operator=(KeptValues other) {
        swap(other);
        return *this;
    }

    // Only a copy that replaces the sole writer continues the same ring. Readers
    // of the frozen copy can keep their marks across the next change.
    void inherit_marks(const KeptValues& frozen) {
        ring_ = frozen.ring_;
        revision_ = frozen.revision_;
        change_ = frozen.change_;
        changes_ = frozen.changes_;
    }

    const_iterator begin() const { return items_.begin(); }
    const_iterator end() const { return items_.end(); }
    auto rbegin() const { return items_.rbegin(); }
    bool empty() const { return items_.empty(); }
    std::size_t size() const { return items_.size(); }
    std::uint64_t bytes() const { return bytes_; }
    // The generation of a retained root also changes at a replacement at the same step.
    std::uint64_t revision() const { return revision_; }
    const_iterator lower_bound(std::int64_t step) const {
        return std::lower_bound(begin(), end(), step, [](const auto& item, std::int64_t s) { return item.first < s; });
    }
    const_iterator upper_bound(std::int64_t step) const {
        return std::upper_bound(begin(), end(), step, [](std::int64_t s, const auto& item) { return s < item.first; });
    }
    const_iterator find(std::int64_t step) const {
        const auto at = lower_bound(step);
        return at != end() && at->first == step ? at : end();
    }
    bool contains(std::int64_t step) const { return find(step) != end(); }

    // Keeps a value at its step, in the place of the one that the ring has there.
    void set(std::int64_t step, Value value) {
        note(step);
        bytes_ += value.nbytes();
        const auto at = lower_bound(step);
        if (at == end() || at->first != step) {
            items_.emplace(at, step, std::move(value));
            return;
        }
        bytes_ -= at->second.nbytes();
        items_[static_cast<std::size_t>(at - begin())].second = std::move(value);
    }
    // Keeps many values, given by ascending step, in one pass over the part of the ring that they reach.
    void set_all(Items values) {
        if (values.empty()) return;
        const auto from = lower_bound(values.front().first) - begin();
        note(values.front().first);
        last_ = std::max(*last_, values.back().first);   // note() made one
        Items mine(std::make_move_iterator(items_.begin() + from), std::make_move_iterator(items_.end()));
        items_.erase(items_.begin() + from, items_.end());
        auto old = mine.begin();
        for (auto& item : values) {
            for (; old != mine.end() && old->first < item.first; ++old) items_.push_back(std::move(*old));
            if (old != mine.end() && old->first == item.first) bytes_ -= (old++)->second.nbytes();
            bytes_ += item.second.nbytes();
            items_.push_back(std::move(item));
        }
        std::move(old, mine.end(), std::back_inserter(items_));
    }
    void erase(const_iterator at) {
        if (at != begin()) note(at->first);
        else revision_ = next_ring();
        bytes_ -= at->second.nbytes();
        items_.erase(at);
    }
    // Drops each value for which `leaves` is true. `leaves` gets each value once, oldest first.
    template <class Leaves>
    void erase_if(Leaves leaves) {
        auto keep = items_.begin();
        for (auto at = items_.begin(); at != items_.end(); ++at) {
            if (leaves(*at)) {
                if (keep == at) note(at->first);   // the first one that leaves
                bytes_ -= at->second.nbytes();
            } else if (keep++ != at) {
                *std::prev(keep) = std::move(*at);
            }
        }
        items_.erase(keep, items_.end());
    }
    // An empty ring is another ring for its readers.
    void clear() { *this = KeptValues(); }

    RingMark mark() const {
        return {ring_, change_, empty() ? std::nullopt : std::optional<std::int64_t>(items_.back().first)};
    }
    // The step from which a reader with `mark` reads this ring again, or nothing when it has all of it. What the
    // reader has before that step is what the ring has there, without the oldest steps that left.
    std::optional<std::int64_t> changed_from(const RingMark& mark) const {
        constexpr std::int64_t all = std::numeric_limits<std::int64_t>::min();
        if (mark.ring != ring_) return all;
        std::optional<std::int64_t> from;
        if (const auto added = mark.newest ? upper_bound(*mark.newest) : begin(); added != end()) from = added->first;
        const auto change = std::upper_bound(changes_.begin(), changes_.end(), mark.change,
                                             [](std::uint64_t seen, const Change& c) { return seen < c.number; });
        if (change != changes_.end()) from = from ? std::min(*from, change->step) : change->step;
        return from;
    }

private:
    // From `step` on, the ring differs from what a reader saw before the change `number`.
    struct Change {
        std::uint64_t number;
        std::int64_t step;
    };

    static std::uint64_t next_ring() {
        static std::atomic<std::uint64_t> last{0};
        return ++last;
    }

    // Comes before each change. A step after all steps that the ring ever had is no change for a reader.
    void note(std::int64_t step) {
        revision_ = next_ring();
        if (!last_ || step > *last_) {
            last_ = step;
            return;
        }
        ++change_;
        // A reader needs the lowest step of the changes that it did not see. Thus a change replaces each earlier one
        // at its step or later, and the steps go up with the numbers. Two changes with no value between them are one,
        // and so are the changes before the oldest value, thus there is at most one more change than values.
        while (!changes_.empty() && changes_.back().step >= step) changes_.pop_back();
        while (changes_.size() > 1 && !empty() && changes_[1].step <= items_.front().first) changes_.pop_front();
        if (!changes_.empty() && lower_bound(changes_.back().step) == lower_bound(step)) changes_.back().number = change_;
        else changes_.push_back({change_, step});
    }

    void swap(KeptValues& other) {
        items_.swap(other.items_);
        changes_.swap(other.changes_);
        std::swap(bytes_, other.bytes_);
        std::swap(ring_, other.ring_);
        std::swap(revision_, other.revision_);
        std::swap(change_, other.change_);
        std::swap(last_, other.last_);
    }

    Items items_;
    std::uint64_t bytes_ = 0;
    std::uint64_t ring_ = next_ring();
    std::uint64_t revision_ = ring_;
    std::uint64_t change_ = 0;
    std::optional<std::int64_t> last_;   // the newest step that the ring ever had
    std::deque<Change> changes_;
};

}  // namespace caliper_builder
