#pragma once
// Elements in one block that grows at its end while readers keep parts of it.
//
// One owner writes. A reader keeps block() with the address and the count of
// its part, and reads that part from each thread without a lock, because an
// element that a reader can have never changes: new elements go into the free
// space after all of them. Another element in the middle puts the elements
// into a block of their own, and so does a full block, which gets a successor
// of twice the size.
#include <algorithm>
#include <cstddef>
#include <memory>
#include <utility>

namespace caliper_builder {

template <class T>
class AppendOnly {
public:
    AppendOnly() = default;
    AppendOnly(AppendOnly&&) = default;
    AppendOnly& operator=(AppendOnly&&) = default;   // no copy, because two owners cannot add to one block

    const T* data() const { return block_.get() + first_; }
    std::size_t size() const { return count_; }
    std::shared_ptr<const void> block() const { return block_; }

    void drop_front(std::size_t count) {
        first_ += count;
        count_ -= count;
    }
    // The elements from the index `at` on are the `count` elements of `tail`. Returns whether that changed them.
    bool replace_from(std::size_t at, std::unique_ptr<T[]> tail, std::size_t count) {
        const std::size_t most = std::min(count_ - at, count);
        std::size_t same = 0;
        while (same < most && data()[at + same] == tail[same]) ++same;
        if (same == count) {
            const bool shorter = at + count < count_;
            count_ = at + count;
            return shorter;
        }
        const std::size_t had = at + same, size = at + count;
        if (first_ + had == written_ && first_ + size <= capacity_) {
            std::copy(tail.get() + same, tail.get() + count, block_.get() + written_);
        } else if (at == 0) {
            block_ = std::move(tail);
            capacity_ = count;
            first_ = 0;
        } else {
            std::shared_ptr<T[]> next(new T[2 * size]);
            std::copy(data(), data() + at, next.get());
            std::copy(tail.get(), tail.get() + count, next.get() + at);
            block_ = std::move(next);
            capacity_ = 2 * size;
            first_ = 0;
        }
        count_ = size;
        written_ = first_ + size;
        return true;
    }

private:
    std::shared_ptr<T[]> block_;
    std::size_t capacity_ = 0, first_ = 0, count_ = 0;
    std::size_t written_ = 0;   // the end of the elements that a reader can have
};

}  // namespace caliper_builder
