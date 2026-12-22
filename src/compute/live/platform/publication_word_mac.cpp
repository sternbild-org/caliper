#include "compute/live/platform/publication_word.h"

// The macOS 14.4 SDK added this header.
#if __has_include(<os/os_sync_wait_on_address.h>)
#include <os/os_sync_wait_on_address.h>

namespace caliper_live {

void wake_publication(uint32_t* word) {
    if (__builtin_available(macOS 14.4, *))
        os_sync_wake_by_address_any(word, sizeof *word, OS_SYNC_WAKE_BY_ADDRESS_SHARED);
}

bool wait_armed(uint32_t* word, std::chrono::nanoseconds remaining) {
    if (__builtin_available(macOS 14.4, *)) {
        os_sync_wait_on_address_with_timeout(word, 1, sizeof *word, OS_SYNC_WAIT_ON_ADDRESS_SHARED,
                                             OS_CLOCK_MACH_ABSOLUTE_TIME, remaining.count());
        return true;
    }
    return false;
}

}  // namespace caliper_live
#else
namespace caliper_live {

void wake_publication(uint32_t*) {}
bool wait_armed(uint32_t*, std::chrono::nanoseconds) { return false; }

}  // namespace caliper_live
#endif
