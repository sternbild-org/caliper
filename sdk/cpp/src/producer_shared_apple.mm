// The C++ loader borrows output storage while the producer holds it.
// These frame-thread queries return null or zero for an invalid buffer.
#include "compute/device/device_adapter.h"

namespace {
std::unique_ptr<caliper::device::Segment> output(void* buffer) {
    std::string error;
    auto* adapter = caliper::device::select(caliper::device::Export::NativeBuffer, error);
    if (!adapter) return {};
    // A one-byte view at the base identifies the entire external allocation.
    return adapter->wrap_tensor({caliper::device::dlpack_type(adapter->kind()), 0,
                                buffer, 0, sizeof(uint8_t), {}}, error);
}
}

extern "C" void* caliper_producer_buffer_contents(void* buffer) {
    auto view = output(buffer);
    return view ? view->host_pointer : nullptr;
}

extern "C" uint64_t caliper_producer_buffer_length(void* buffer) {
    auto view = output(buffer);
    return view ? view->memory.size : 0;
}
