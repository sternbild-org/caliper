#include "compute/live/platform/publication_word.h"

#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace caliper_live {

void wake_publication(uint32_t* word) {
    syscall(SYS_futex, word, FUTEX_WAKE, 1, nullptr, nullptr, 0);
}

bool wait_armed(uint32_t* word, std::chrono::nanoseconds remaining) {
    using namespace std::chrono;
    const auto whole = duration_cast<seconds>(remaining);
    const timespec timeout{whole.count(), (remaining - whole).count()};
    syscall(SYS_futex, word, FUTEX_WAIT, 1, &timeout, nullptr, 0);
    return true;
}

}  // namespace caliper_live
