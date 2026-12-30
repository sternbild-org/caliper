// Reuse the Metal device of the graphics suite.
#include "runtime/renderer/host_renderer.h"

caliper_host::HostRenderer* gfx_metal_renderer();

caliper_host::HostRenderer* scene_renderer() {
    return gfx_metal_renderer();
}
