#include "runtime/renderer/platform/backend.h"

namespace caliper_host {
const RendererBackend renderer_backend{
    CALIPER_RENDERER_VULKAN, make_vulkan_renderer, "unset it to use Vulkan on Linux", ")"};
}
