// Reuse the Vulkan device of the graphics suite.
#include "support/gfx/backend.h"

caliper_host::HostRenderer* scene_renderer() {
    return caliper_test::vulkan_available() ? caliper_test::vk_backend().renderer : nullptr;
}
