// Private Linux producer interface. Public producer ABI 6 keeps its Metal handle contract.
#pragma once

#include "compute/device/device_adapter.h"
#include "compute/device/storage.h"
#include "compute/producer/caliper_producer.h"

#include <memory>
#include <string>
#include <vector>

namespace caliper_producer_linux {

// CUDA refuses each later call of a process after a device fault.
inline constexpr const char* kAfterLoss = "Every program stopped. Start the script again to run them.";

struct Output {
    std::shared_ptr<caliper::device::Allocation> owner;
    caliper_producer_output metadata{};
    uint64_t device_address = 0;
};

struct Resource {
    caliper_producer_output metadata{};
    std::vector<uint8_t> bytes;
};

// The storage holds each output, and a capsule of an output keeps its pages
// alive. One thread at a time calls the runtime and its storage.
caliper_producer_status create(std::shared_ptr<caliper::device::Storage> storage,
                               std::shared_ptr<caliper::device::Kernels> kernels,
                               caliper_producer** out, caliper_producer_error* error);
// Translates and compiles a program on any thread. A later compile of the same
// source on the thread of the runtime then only loads the code.
caliper_producer_status prepare(std::shared_ptr<caliper::device::Kernels> kernels, const std::string& wgsl,
                                const char* entry, caliper_producer_error* error);
caliper_producer_status import_tensor(caliper_producer* runtime, const char* name,
                                      const caliper::device::TensorView& view, std::shared_ptr<void> capsule,
                                      uint32_t* handle, caliper_producer_error* error);
caliper_producer_status read_output(caliper_producer* runtime, uint32_t program, const char* name,
                                    Output* output, caliper_producer_error* error);
caliper_producer_status read_resource(caliper_producer* runtime, uint32_t program, const char* name,
                                      Resource* resource, caliper_producer_error* error);

}  // namespace caliper_producer_linux
