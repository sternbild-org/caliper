#include "compute/device/host/host.h"

namespace caliper::device::host {

bool shared_segments() { return false; }

std::shared_ptr<void> map(const SegmentSpec&, bool, std::string& error) {
    error = "A browser receives views over Caliper Net and cannot map another process.";
    return {};
}

}  // namespace caliper::device::host
