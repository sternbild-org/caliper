#include "runtime/draw/platform/region_program.h"
#include "gpu/shaders/generated/programs_vulkan.h"
#include <cstring>

namespace caliper_draw {
const caliper_gfx::ProgramDesc* region_program(const caliper_gfx::Backend& backend) {
    // Naga 30 cannot emit checked indexed atomics in SPIR-V. Vulkan
    // computes checked keys first. A built-in pass sets the selection bits.
    if (std::strcmp(backend.caps().backend, "vulkan") != 0) return nullptr;
    using namespace caliper_gfx::shaders;
    return &kVulkanPrograms[std::size_t(ProgramId::region_mask)];
}
}
