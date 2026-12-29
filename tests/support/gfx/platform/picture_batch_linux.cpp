#include "support/gfx/picture_batch.h"

#include <sys/resource.h>

namespace picture_test {

void with_pool(const std::function<void()>& batch) {
    batch();  // Vulkan has no autorelease pool.
}

double peak_mb() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return double(usage.ru_maxrss) / 1024.0;  // Linux reports KiB.
}

}  // namespace picture_test
