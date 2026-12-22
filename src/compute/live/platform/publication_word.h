// A session has one reader. Arm its word before the frame reads the slots.
// A publication during the frame clears the word, so the kernel cannot miss
// the event between the last read and the wait. More updates coalesce.
#pragma once

#include <chrono>
#include <cstdint>
#include <poll.h>

namespace caliper_live {

// The address wait of the OS, on a word that two processes share.
void wake_publication(uint32_t* word);
// Returns false at once when the OS has no address wait.
bool wait_armed(uint32_t* word, std::chrono::nanoseconds remaining);

inline void arm_publication(uint32_t* word) {
    if (word) __atomic_exchange_n(word, 1u, __ATOMIC_ACQ_REL);
}

inline void notify_publication(uint32_t* word) {
    if (__atomic_exchange_n(word, 0u, __ATOMIC_RELEASE)) wake_publication(word);
}

inline void wait_publication(uint32_t* word, std::chrono::steady_clock::time_point deadline) {
    using namespace std::chrono;
    const auto remaining = deadline - steady_clock::now();
    if (remaining <= steady_clock::duration::zero()) return;
    if (word && wait_armed(word, duration_cast<nanoseconds>(remaining))) return;
    // A pending session has no mapping. Older macOS lacks address waits.
    // Service the next deadline or a stop signal in either case.
    poll(nullptr, 0, static_cast<int>(ceil<milliseconds>(remaining).count()));
}

}  // namespace caliper_live
