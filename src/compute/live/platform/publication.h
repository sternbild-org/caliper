// A session has one reader. Arm its word before the frame reads the slots.
// A publication during the frame clears the word, so the kernel cannot miss
// the event between the last read and the wait. More updates coalesce.
#pragma once

#include <chrono>
#include <cstdint>
#include <poll.h>
#ifdef __linux__
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif __has_include(<os/os_sync_wait_on_address.h>)
#include <os/os_sync_wait_on_address.h>
#endif

namespace caliper_live {

inline void arm_publication(uint32_t* word) {
    if (word) __atomic_exchange_n(word, 1u, __ATOMIC_ACQ_REL);
}

inline void notify_publication(uint32_t* word) {
    if (!__atomic_exchange_n(word, 0u, __ATOMIC_RELEASE)) return;
#ifdef __linux__
    syscall(SYS_futex, word, FUTEX_WAKE, 1, nullptr, nullptr, 0);
#elif __has_include(<os/os_sync_wait_on_address.h>)
    if (__builtin_available(macOS 14.4, *))
        os_sync_wake_by_address_any(word, sizeof *word, OS_SYNC_WAKE_BY_ADDRESS_SHARED);
#endif
}

inline void wait_publication(uint32_t* word, std::chrono::steady_clock::time_point deadline) {
    using namespace std::chrono;
    const auto remaining = deadline - steady_clock::now();
    if (remaining <= steady_clock::duration::zero()) return;
    if (word) {
#ifdef __linux__
        const auto seconds_left = duration_cast<seconds>(remaining);
        const timespec timeout{seconds_left.count(), duration_cast<nanoseconds>(remaining - seconds_left).count()};
        syscall(SYS_futex, word, FUTEX_WAIT, 1, &timeout, nullptr, 0);
        return;
#elif __has_include(<os/os_sync_wait_on_address.h>)
        if (__builtin_available(macOS 14.4, *)) {
            os_sync_wait_on_address_with_timeout(word, 1, sizeof *word, OS_SYNC_WAIT_ON_ADDRESS_SHARED,
                                                 OS_CLOCK_MACH_ABSOLUTE_TIME, duration_cast<nanoseconds>(remaining).count());
            return;
        }
#endif
    }
    // A pending session has no mapping. Older macOS lacks address waits.
    // Service the next deadline or a stop signal in either case.
    poll(nullptr, 0, static_cast<int>(ceil<milliseconds>(remaining).count()));
}

}  // namespace caliper_live
