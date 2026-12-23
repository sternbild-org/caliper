// Implements the thread role.
#include "protocol/base/thread_role.h"

#include "protocol/caliper_codes.gen.h"

#include <stdexcept>

namespace caliper_host {

void ThreadRole::check() const {
    const std::thread::id here = std::this_thread::get_id();
    std::thread::id owner;
    // The exchange succeeds only for the first call. Relaxed order is enough, because the role publishes no other value.
    if (!owner_.compare_exchange_strong(owner, here, std::memory_order_relaxed) && owner != here)
        throw std::logic_error(caliper_codes::kThreadNotOwner);
}

}  // namespace caliper_host
