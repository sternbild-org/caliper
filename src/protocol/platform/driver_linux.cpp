// Load the Linux driver at run time. A missing driver gives an empty probe.
// Function-local statics keep the query table alive across concurrent calls.
#include "protocol/platform/driver.h"
#include "protocol/base/cuda_driver.h"
#include <dlfcn.h>

namespace caliper_host::cudadrv {
// Renderer calls need a fully resolved table. A device query alone can use
// a driver without renderer support and resolves only the functions it uses.
void* lib_open() { return dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL); }
void* lib_sym(void* lib, const char* name) { return dlsym(lib, name); }

DeviceProbe query_device(int ordinal) {
    static const DeviceQueryApi cu = [] {
        void* driver = dlopen("libcuda.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!driver) return DeviceQueryApi{};
        using InitFn = CUresult (*)(unsigned int);
        const auto init = reinterpret_cast<InitFn>(dlsym(driver, "cuInit"));
        const auto get = reinterpret_cast<decltype(DeviceQueryApi::get)>(dlsym(driver, "cuDeviceGet"));
        if (!init || !get || init(0) != CUDA_SUCCESS) {
            dlclose(driver);
            return DeviceQueryApi{};
        }
        return DeviceQueryApi{
            get,
            reinterpret_cast<decltype(DeviceQueryApi::attribute)>(dlsym(driver, "cuDeviceGetAttribute")),
            reinterpret_cast<decltype(DeviceQueryApi::total)>(dlsym(driver, "cuDeviceTotalMem_v2")),
            reinterpret_cast<decltype(DeviceQueryApi::name)>(dlsym(driver, "cuDeviceGetName")),
        };
    }();
    return query_device(ordinal, cu);
}

const DeviceProbe& default_device_probe() {
    static const DeviceProbe probe = query_device(0);
    return probe;
}
}  // namespace caliper_host::cudadrv
