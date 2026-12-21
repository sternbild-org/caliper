// Private Linux producer interface. Public producer ABI 6 keeps its Metal handle contract.
#pragma once

#include "compute/producer/caliper_producer.h"
#include "compute/device/storage.h"

#include <memory>
#include <vector>

namespace caliper_gfx { struct VulkanDevice; }

namespace caliper_producer_linux {

struct Output {
    std::shared_ptr<caliper::device::Allocation> owner;
    caliper_producer_output metadata{};
    uint64_t device_address = 0;
};

struct Resource {
    caliper_producer_output metadata{};
    std::vector<uint8_t> bytes;
};

// Pair the backend's export with the registered allocation on this device.
std::shared_ptr<caliper::device::Allocation> allocate_pool(
    caliper::device::Storage& storage, const std::shared_ptr<caliper_gfx::VulkanDevice>& device,
    uint64_t bytes, std::string* error);

// The adapter retains storage through all output capsules and drains retired allocations.
caliper_producer_status create(std::shared_ptr<caliper::device::Storage> storage,
                               std::shared_ptr<caliper_gfx::VulkanDevice> device,
                               caliper_producer** out, caliper_producer_error* error);
caliper_producer_status import_tensor(caliper_producer* runtime, const char* name,
                                      const caliper::device::PoolView& view, std::shared_ptr<void> capsule,
                                      uint32_t* handle, caliper_producer_error* error);
caliper_producer_status read_output(caliper_producer* runtime, uint32_t program, const char* name,
                                    Output* output, caliper_producer_error* error);
caliper_producer_status read_resource(caliper_producer* runtime, uint32_t program, const char* name,
                                      Resource* resource, caliper_producer_error* error);

}  // namespace caliper_producer_linux
