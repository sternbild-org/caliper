// Implements the thread role.
#include "protocol/base/thread_role.h"

#include "protocol/caliper_codes.gen.h"

#include <stdexcept>

namespace caliper_host {

void ThreadRole::check() const {
    const std::thread::id here = std::this_thread::get_id();
    // Each call after the first one only reads. Relaxed order is enough, because the role publishes no other value.
    std::thread::id owner = owner_.load(std::memory_order_relaxed);
    if (owner == here) return;
    // Two first calls can meet here. The exchange binds the role to one of them, and the other one gets the refusal.
    if (owner != std::thread::id{} || !owner_.compare_exchange_strong(owner, here, std::memory_order_relaxed))
        throw std::logic_error(caliper_codes::kThreadNotOwner);
}

}  // namespace caliper_host
