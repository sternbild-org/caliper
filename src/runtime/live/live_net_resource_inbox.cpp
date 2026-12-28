// Assemble a version before it enters the queue for the frame thread.
#include "runtime/live/live_net_resource_inbox.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace caliper_live {

namespace wire = caliper_net::wire;

bool NetResourceInbox::Parts::complete(const wire::Resource& part, wire::WholeResource* whole) {
    std::string err;
    const wire::SplitResources::Result got = resource_parts_.add(part, whole, &err);
    if (got != wire::SplitResources::Result::Whole) {
        if (got == wire::SplitResources::Result::Dropped || got == wire::SplitResources::Result::Refused)
            resource_parts_refused_.fetch_add(1);
        return false;
    }
    return true;
}

void NetResourceInbox::Parts::reset() {
    resource_parts_ = wire::SplitResources();   // a new connection holds no part of a version
}

ReceivedResource NetResourceInbox::receive(const wire::WholeResource& whole) {
    const wire::Resource& r = whole.resource;
    ReceivedResource out;
    out.program = r.program;
    out.resource = r.resource;
    out.step = (int64_t)r.step;   // at most 2^53 - 1 on the wire
    out.count = r.count;
    out.stride = r.stride;
    out.width = r.width.value_or(0);
    out.height = r.height.value_or(0);
    out.format = r.format.value_or(std::string());
    out.elements = r.elements;
    out.bytes = whole.keep ? whole.keep
                           : std::make_shared<const std::vector<uint8_t>>(r.data.data, r.data.data + r.data.size);
    return out;
}

void NetResourceInbox::publish(const std::string& key, ReceivedResource&& out) {
    auto it = resources_.find(key);
    if (it != resources_.end()) {
        it->second.second = std::move(out);
    } else if (resources_.size() < kMaxWaitingResources) {
        resources_.emplace(key, std::make_pair(++resource_order_, std::move(out)));
    }
}

std::vector<ReceivedResource> NetResourceInbox::take() {
    std::vector<std::pair<uint64_t, ReceivedResource>> waiting;
    waiting.reserve(resources_.size());
    for (auto& kv : resources_) waiting.push_back(std::move(kv.second));
    resources_.clear();
    std::sort(waiting.begin(), waiting.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<ReceivedResource> out;
    out.reserve(waiting.size());
    for (auto& w : waiting) out.push_back(std::move(w.second));
    return out;
}

}  // namespace caliper_live
