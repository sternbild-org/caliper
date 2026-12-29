// The device of the picture comparisons, without a window: Metal on macOS, Vulkan with CUDA on Linux.
// The graphics backend draws on it, and the producer runtime runs derive halves on it.
#pragma once

#include "compute/gfx/gfx.h"
#include "compute/producer/caliper_producer.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace picture_test {

class Device {
    struct Native;
    std::unique_ptr<Native> native_;  // ends after the backend

public:
    Device();
    ~Device();

    std::unique_ptr<caliper_gfx::Backend> backend;  // null without a usable device, and `why` states the reason
    const caliper_gfx::ProgramDesc* programs = nullptr;
    std::string why;
    // The CUDA import refuses a tensor whose bytes do not match its shape. The Metal import binds the bytes that it gets.
    static const bool import_checks_size;

    caliper_producer_status create(caliper_producer** out, caliper_producer_error* error);
    // Imports `bytes` as the tensor. The device keeps the storage, and the caller leaves tensor.buffer empty.
    caliper_producer_status import(caliper_producer* runtime, caliper_producer_tensor tensor,
                                   const std::vector<std::uint8_t>& bytes, std::uint32_t* handle,
                                   caliper_producer_error* error);
    // The valid elements of a published resource. The buffer of `out` is not readable.
    caliper_producer_status read(caliper_producer* runtime, std::uint32_t program, const char* name,
                                 caliper_producer_output* out, std::vector<std::uint8_t>* bytes,
                                 caliper_producer_error* error);
};

}  // namespace picture_test
