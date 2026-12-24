// CUDA kernels of the GPU programs, in the primary context of the script. NVRTC
// compiles each text once for the life of the process. Every call restores the
// caller's context, and no call changes a limit or a stream of the framework.
#pragma once

#include "compute/device/cuda/cuda_driver.h"
#include "compute/device/device_adapter.h"

namespace caliper::device {

class CudaKernels final : public Kernels {
public:
    CudaKernels(int index, KernelCompiler compiler);
    ~CudaKernels() override;

    KernelStatus compile(const std::string& text, std::string& error) override;
    std::shared_ptr<void> load(const std::string& text, std::string& error) override;
    KernelStatus launch(void* kernel, const std::array<uint32_t, 3>& workgroups, uint32_t invocations,
                        const std::vector<KernelBuffer>& buffers, std::string& error) override;
    KernelStatus wait(double* milliseconds, std::string& error) override;

    // The table of this object, thus a test can return a driver error without a device fault.
    caliper_host::cudadrv::HostApi driver;

private:
    struct Queue;
    bool open(std::string& error);

    int index_;
    KernelCompiler compiler_;
    std::shared_ptr<Queue> queue_;  // each loaded kernel keeps the context until its own unload
    bool started_ = false;          // the start event of the next wait is on the stream
};

}  // namespace caliper::device
