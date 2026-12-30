// module_gpu.h: the WebGPU device of the running module, for code that is linked with the module's
// objects (tests/interface/browser_module).
#pragma once

#include "compute/gfx/webgpu_backend.h"

#include <webgpu/webgpu.h>

namespace caliper_web {

struct ModuleGpu {
    caliper_gfx::WebGpuBackend* backend = nullptr;   // null before the renderer is up and after the module's end
    WGPUDevice device = nullptr;
};
ModuleGpu module_gpu();

}  // namespace caliper_web
