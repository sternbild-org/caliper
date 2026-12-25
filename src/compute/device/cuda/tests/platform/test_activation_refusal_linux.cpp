// A driver stand-in replaces platform/driver_linux.cpp in this program. It refuses
// the primary context, as the driver does when the machine has no memory for one.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "compute/device/cuda/cuda_driver.h"
#include "compute/device/cuda/platform/driver.h"
#include "compute/device/device_adapter.h"

#include <cstring>

namespace caliper_host::cudadrv {
namespace {
constexpr CUresult out_of_memory = 2;  // CUDA_ERROR_OUT_OF_MEMORY in cuda.h

CUresult init(unsigned int) { return CUDA_SUCCESS; }
CUresult device_get(CUdevice* device, int ordinal) { *device = ordinal; return CUDA_SUCCESS; }
CUresult device_uuid(CUuuid* uuid, CUdevice) { *uuid = {}; return CUDA_SUCCESS; }
CUresult refuse_context(CUcontext*, CUdevice) { return out_of_memory; }
CUresult error_name(CUresult result, const char** name) {
    *name = result == out_of_memory ? "CUDA_ERROR_OUT_OF_MEMORY" : nullptr;
    return CUDA_SUCCESS;
}
CUresult not_part_of_the_case() { return out_of_memory; }

template <class Call>
void* address(Call* call) { return reinterpret_cast<void*>(call); }
}  // namespace

void* lib_open() {
    static int driver;
    return &driver;
}

void* lib_sym(void*, const char* name) {
    if (!std::strcmp(name, "cuInit")) return address(&init);
    if (!std::strcmp(name, "cuDeviceGet")) return address(&device_get);
    if (!std::strcmp(name, "cuDeviceGetUuid_v2")) return address(&device_uuid);
    if (!std::strcmp(name, "cuDevicePrimaryCtxRetain")) return address(&refuse_context);
    if (!std::strcmp(name, "cuGetErrorName")) return address(&error_name);
    return address(&not_part_of_the_case);
}

void* open_compiler(const char*) { return nullptr; }
}  // namespace caliper_host::cudadrv

TEST_CASE("CUDA: the refusal of a primary context names the driver call and its result") {
    auto* adapter = caliper::device::find(CALIPER_DEV_CUDA);
    REQUIRE(adapter);
    std::string error;
    CHECK_FALSE(adapter->activate(0, error));
    CAPTURE(error);
    CHECK(error.find("cuDevicePrimaryCtxRetain") != std::string::npos);
    CHECK(error.find("CUDA_ERROR_OUT_OF_MEMORY") != std::string::npos);
}
