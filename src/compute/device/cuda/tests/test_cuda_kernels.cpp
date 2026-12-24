// The kernels part of the CUDA adapter. The device cases compile with NVRTC and run on the GPU.
#include "compute/device/cuda/tests/cuda_device.h"

#include "compute/device/cuda/cuda_context.h"
#include "compute/device/cuda/cuda_kernels.h"

#include <ostream>
#include <string>
#include <vector>

using namespace caliper::device;
namespace cu = caliper_host::cudadrv;

TEST_CASE("an absent CUDA compiler gives the package to install") {
    auto* adapter = find(CALIPER_DEV_CUDA);
    REQUIRE(adapter);
    std::string error;
    // No such version exists, thus neither the file nor the library of the system can load.
    const auto kernels = adapter->open_kernels(0, {"/absent/libnvrtc.so.999", 999}, error);
    REQUIRE(kernels);
    CHECK(kernels->compile("", error) == KernelStatus::Unavailable);
    CHECK(error == "The CUDA run-time compiler is not installed. Install the package `nvidia-cuda-nvrtc` in the "
                   "environment of the script.");
    CHECK_FALSE(kernels->load("", error));
    // The package of CUDA 12 has another name.
    adapter->open_kernels(0, {"/absent/libnvrtc.so.11", 11}, error)->compile("", error);
    CHECK(error.find("`nvidia-cuda-nvrtc-cu11`") != std::string::npos);
}

#if defined(CALIPER_TEST_CUDA_DEVICE)
namespace {

const char* kDouble = R"(struct View { unsigned long long data, bytes; };
extern "C" __global__ void caliper_main(View in, View out) {
    const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (4ull * i < out.bytes) ((float*)out.data)[i] = 2 * ((const float*)in.data)[i];
}
)";

struct Device {
    const cu::HostApi& driver = cu::host_api();
    cu::CUcontext context = nullptr;
    cu::CUdeviceptr data = 0;
    std::vector<float> values{1, 2, 3, 4, 0, 0, 0, 0};

    Device() {
        REQUIRE(driver.ok);
        REQUIRE(driver.cuDevicePrimaryCtxRetain(&context, 0) == cu::CUDA_SUCCESS);
        cu::CurrentContext current(driver, context, nullptr);
        REQUIRE(driver.cuMemAlloc(&data, 32) == cu::CUDA_SUCCESS);
        REQUIRE(driver.cuMemcpyHtoD(data, values.data(), 32) == cu::CUDA_SUCCESS);
    }
    ~Device() {
        {
            cu::CurrentContext current(driver, context, nullptr);
            driver.cuMemFree(data);
        }
        driver.cuDevicePrimaryCtxRelease(0);
    }
    std::vector<KernelBuffer> buffers() const { return {{data, 16}, {data + 16, 16}}; }
    std::vector<float> read() {
        cu::CurrentContext current(driver, context, nullptr);
        CHECK(driver.cuMemcpyDtoH(values.data(), data, 32) == cu::CUDA_SUCCESS);
        return values;
    }
};

}  // namespace

TEST_CASE("a CUDA kernel reads and writes device addresses and restores the context of the thread") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Device device;
    CudaKernels kernels(0, {"", 0});
    std::string error;
    REQUIRE_MESSAGE(kernels.compile(kDouble, error) == KernelStatus::Done, error);
    const auto kernel = kernels.load(kDouble, error);
    REQUIRE_MESSAGE(kernel, error);
    REQUIRE_MESSAGE(kernels.launch(kernel.get(), {2, 1, 1}, 2, device.buffers(), error) == KernelStatus::Done, error);
    double milliseconds = -1;
    REQUIRE_MESSAGE(kernels.wait(&milliseconds, error) == KernelStatus::Done, error);
    CHECK(milliseconds >= 0);
    CHECK(device.read() == std::vector<float>{1, 2, 3, 4, 2, 4, 6, 8});
    cu::CUcontext current = &device;
    CHECK(device.driver.cuCtxGetCurrent(&current) == cu::CUDA_SUCCESS);
    CHECK(current == nullptr);
}

TEST_CASE("a text that NVRTC refuses gives its error and no kernel") {
    CALIPER_NEEDS_CUDA_DEVICE();
    CudaKernels kernels(0, {"", 0});
    std::string error;
    CHECK(kernels.compile("\n__device__ void f() { absent_name(); }\n", error) == KernelStatus::Refused);
    CHECK_MESSAGE(error.find("caliper_main.cu(2): error") != std::string::npos, error);
    CHECK_MESSAGE(error.find("absent_name") != std::string::npos, error);
    CHECK_FALSE(kernels.load("\n__device__ void f() { absent_name(); }\n", error));
}

TEST_CASE("an NVRTC of another CUDA version than the framework is refused") {
    CALIPER_NEEDS_CUDA_DEVICE();
    std::string error;
    CudaKernels kernels(0, {"libnvrtc.so", 1});
    CHECK(kernels.compile(kDouble, error) == KernelStatus::Unavailable);
    CHECK_MESSAGE(error.find("and the framework uses CUDA 1.") != std::string::npos, error);
}

TEST_CASE("a device that NVRTC does not know runs the code of an earlier architecture") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Device device;
    CudaKernels kernels(0, {"", 0});
    kernels.driver.cuDeviceGetAttribute = [](int* value, int attribute, cu::CUdevice index) {
        const auto result = cu::host_api().cuDeviceGetAttribute(value, attribute, index);
        if (attribute == 76) *value = 9;  // the minor number, above each one that exists
        return result;
    };
    std::string error;
    const auto kernel = kernels.load(kDouble, error);
    REQUIRE_MESSAGE(kernel, error);
    CHECK(kernels.launch(kernel.get(), {2, 1, 1}, 2, device.buffers(), error) == KernelStatus::Done);
    CHECK(kernels.wait(nullptr, error) == KernelStatus::Done);
    CHECK(device.read() == std::vector<float>{1, 2, 3, 4, 2, 4, 6, 8});
}

TEST_CASE("a launch without resources runs nothing and the next launch succeeds") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Device device;
    CudaKernels kernels(0, {"", 0});
    std::string error;
    const auto kernel = kernels.load(kDouble, error);
    REQUIRE_MESSAGE(kernel, error);
    const auto launch = kernels.driver.cuLaunchKernel;
    kernels.driver.cuLaunchKernel = [](cu::CUfunction, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                                       unsigned, cu::CUstream, void**, void**) {
        return 701;  // CUDA_ERROR_LAUNCH_OUT_OF_RESOURCES
    };
    CHECK(kernels.launch(kernel.get(), {2, 1, 1}, 2, device.buffers(), error) == KernelStatus::Refused);
    CHECK_MESSAGE(error == "cuLaunchKernel failed with CUDA_ERROR_LAUNCH_OUT_OF_RESOURCES.", error);
    kernels.driver.cuLaunchKernel = launch;
    CHECK(kernels.wait(nullptr, error) == KernelStatus::Done);
    CHECK(device.read() == std::vector<float>{1, 2, 3, 4, 0, 0, 0, 0});
    CHECK(kernels.launch(kernel.get(), {2, 1, 1}, 2, device.buffers(), error) == KernelStatus::Done);
    CHECK(kernels.wait(nullptr, error) == KernelStatus::Done);
    CHECK(device.read() == std::vector<float>{1, 2, 3, 4, 2, 4, 6, 8});
}

TEST_CASE("a device fault at the wait or at a launch is a lost device") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Device device;
    CudaKernels kernels(0, {"", 0});
    std::string error;
    const auto kernel = kernels.load(kDouble, error);
    REQUIRE_MESSAGE(kernel, error);
    const auto synchronize = kernels.driver.cuStreamSynchronize;
    CHECK(kernels.launch(kernel.get(), {2, 1, 1}, 2, device.buffers(), error) == KernelStatus::Done);
    kernels.driver.cuStreamSynchronize = [](cu::CUstream stream) {
        cu::host_api().cuStreamSynchronize(stream);  // the real work ends before the test frees its memory
        return 700;                                  // CUDA_ERROR_ILLEGAL_ADDRESS
    };
    CHECK(kernels.wait(nullptr, error) == KernelStatus::Lost);
    CHECK_MESSAGE(error == "cuStreamSynchronize failed with CUDA_ERROR_ILLEGAL_ADDRESS.", error);
    kernels.driver.cuLaunchKernel = [](cu::CUfunction, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                                       unsigned, cu::CUstream, void**, void**) { return 700; };
    CHECK(kernels.launch(kernel.get(), {2, 1, 1}, 2, device.buffers(), error) == KernelStatus::Lost);
    kernels.driver.cuStreamSynchronize = synchronize;
}
#endif
