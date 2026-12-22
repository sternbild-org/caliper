#include "audio_shm.h"
#include "compute/device/device_adapter.h"
#include <doctest/doctest.h>

std::shared_ptr<void> audio_reader_device() {
    auto device = caliper::device::require_adapter(caliper::device::Export::NativeBuffer).native_device(nullptr, nullptr).handle;
    REQUIRE(device != nullptr);
    return device;
}
