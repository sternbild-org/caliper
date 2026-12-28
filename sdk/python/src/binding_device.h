#pragma once

#include "compute/device/device_adapter.h"
#include <nanobind/nanobind.h>

namespace caliper_py {

// Local sessions and network senders run independently. Neither transport
// should require an import of the other to query the registry.
inline void bind_devices(nanobind::module_& m) {
    namespace nb = nanobind;
    m.def("_device_capabilities", [](int kind, int index) {
        auto* adapter = caliper::device::find(static_cast<CaliperDeviceKind>(kind));
        if (!adapter) return nb::dict{};
        const auto caps = adapter->capabilities(index);
        nb::dict result;
        result["shared_segments"] = caps.shared_segments;
        result["wraps_in_place"] = caps.wraps_in_place;
        result["stream_ordered"] = caps.stream_ordered;
        result["object_buffer"] = caliper::device::description(adapter->kind())->supports(caliper::device::Export::NativeBuffer);
        result["registered_storage"] = caps.registered_storage;
        return result;
    });
    // Only a memory budget needs enumeration. Publication can query capabilities alone.
    m.def("_device_memory", [](int kind, int index) {
        auto* adapter = caliper::device::find(static_cast<CaliperDeviceKind>(kind));
        if (adapter)
            for (const auto& info : adapter->probe())
                if (info.index == index)
                    return nb::make_tuple(info.total_bytes, info.max_buffer_bytes, info.unified_memory);
        return nb::make_tuple(0, 0, false);  // no reported capacity
    });
    m.def("_device_permit_captures", [](int kind) {
        if (auto* adapter = caliper::device::find(static_cast<CaliperDeviceKind>(kind))) adapter->permit_captures();
    });
}

// A shared buffer can also supply a host alias. Native callers may request
// the buffer by its adapter name or by its framework name.
inline bool buffer_output(const std::string& name) {
    using namespace caliper::device;
    if (name == description(host_kind)->torch) return false;
    const auto* row = description(require_adapter(Export::NativeBuffer).kind());
    if (name == row->torch || name == row->adapter) return true;
    throw std::invalid_argument("The device cannot address this buffer");
}

}  // namespace caliper_py
