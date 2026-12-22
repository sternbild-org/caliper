#include "bindings.h"
#include "compute/device/device_adapter.h"

namespace nb = nanobind;
void caliper_python::bind_device_probe(nb::module_& m) {
    m.def("_cuda_device_capabilities", [](int ordinal) {
        auto* adapter = &caliper::device::require_adapter(caliper::device::Export::Stream);
        if (adapter)
            for (const auto& device : adapter->probe())
                if (device.index == ordinal)
                    return nb::make_tuple(adapter->capabilities(ordinal).shared_segments, device.unified_memory);
        return nb::make_tuple(false, false);  // no device can own these pages
    }, nb::arg("ordinal"));
}
