// SlotImage gives a view access to the texture and pixels of an image slot.
// The image retains the slot through hover and the last UI submission that samples it.
#pragma once

#include <caliper/services/device_v1.h>

#include <cstdint>
#include <functional>
#include <string>

namespace caliper_live {

struct SlotImage {
    CaliperDeviceKind device;
    const char* path;
    const void* payload;
    std::function<uint64_t()> sample;
    std::function<const uint8_t*(std::string&)> pixels;
};

}  // namespace caliper_live
