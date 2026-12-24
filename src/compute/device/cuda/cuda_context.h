// Error text and the context scope that the storage and the kernels share. The
// script owns the context stack of its thread, thus each scope restores it.
#pragma once

#include "compute/device/cuda/cuda_driver.h"

#include <string>

namespace caliper_host::cudadrv {

// False with the driver's name of the error in *error, which can be null.
inline bool cuda_ok(const HostApi& driver, CUresult result, const char* operation, std::string* error) {
    if (result == CUDA_SUCCESS) return true;
    if (!error) return false;
    const char* name = nullptr;
    driver.cuGetErrorName(result, &name);
    *error = std::string(operation) + " failed with " + (name ? name : std::to_string(result)) + ".";
    return false;
}

class CurrentContext {
public:
    CurrentContext(const HostApi& driver, CUcontext context, std::string* error) : driver_(driver) {
        active_ = cuda_ok(driver_, driver_.cuCtxPushCurrent(context), "cuCtxPushCurrent", error);
    }
    ~CurrentContext() {
        if (active_) {
            CUcontext previous = nullptr;
            driver_.cuCtxPopCurrent(&previous);
        }
    }
    CurrentContext(const CurrentContext&) = delete;
    CurrentContext& operator=(const CurrentContext&) = delete;
    explicit operator bool() const { return active_; }

private:
    const HostApi& driver_;
    bool active_ = false;
};

}  // namespace caliper_host::cudadrv
