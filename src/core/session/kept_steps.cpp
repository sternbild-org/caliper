// The list of the kept steps (core/session/kept_steps.h).
#include <core/session/kept_steps.h>

#include <atomic>

namespace caliper_builder {

namespace {

std::uint64_t next_version() {
    static std::atomic<std::uint64_t> last{0};
    return ++last;
}

}  // namespace

KeptSteps::KeptSteps(std::vector<std::int64_t> steps) : count_(steps.size()), version_(next_version()) {
    const auto block = std::make_shared<const std::vector<std::int64_t>>(std::move(steps));
    first_ = block->data();
    block_ = block;
}

bool KeptStepList::put(std::int64_t lo, std::optional<std::int64_t> hi, std::vector<std::int64_t> steps,
                       std::uint64_t& visits) {
    const std::size_t at = index_of(lo);
    if (hi) {
        const std::int64_t* const rest = steps_.data() + index_of(*hi);
        if (std::equal(steps.begin(), steps.end(), steps_.data() + at, rest)) return false;
        const std::int64_t* const end = steps_.data() + steps_.size();
        visits += static_cast<std::uint64_t>(end - rest);
        steps.insert(steps.end(), rest, end);
    }
    auto tail = std::make_unique<std::int64_t[]>(steps.size());
    std::copy(steps.begin(), steps.end(), tail.get());
    return steps_.replace_from(at, std::move(tail), steps.size());
}

KeptSteps KeptStepList::view(bool changed) {
    if (changed) version_ = next_version();
    KeptSteps out;
    out.block_ = steps_.block();
    out.first_ = steps_.data();
    out.count_ = steps_.size();
    out.version_ = version_;
    return out;
}

}  // namespace caliper_builder
