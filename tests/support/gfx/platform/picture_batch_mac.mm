#include "support/gfx/picture_batch.h"

#include <sys/resource.h>

namespace picture_test {

void with_pool(const std::function<void()>& batch) {
    @autoreleasepool {
        batch();
    }
}

double peak_mb() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return double(usage.ru_maxrss) / (1024.0 * 1024.0);  // macOS reports bytes.
}

}  // namespace picture_test
