// The test executable redirects the registry call to caliper::device::register_host().
// The CUDA adapter and the host adapter of every other target stay unchanged.
#include "snapshot_device.h"

extern "C" caliper::device::DeviceAdapter& __wrap__ZN7caliper6device13register_hostEv() {
    return live_test::snapshot_host();
}
