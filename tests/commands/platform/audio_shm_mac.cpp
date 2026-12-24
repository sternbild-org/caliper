#include "audio_shm.h"
#include "compute/device/device_adapter.h"
#include "../../support/gpu_skip.h"

bool audio_reader_device(std::shared_ptr<void>& device) {
    if (caliper_test::force_no_gpu()) return false;
    device = caliper::device::require_adapter(caliper::device::Export::NativeBuffer).native_device(nullptr, nullptr).handle;
    return device != nullptr;
}
