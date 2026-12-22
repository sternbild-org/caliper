#include "runtime/renderer/platform/backend.h"

namespace caliper_host {
const RendererBackend renderer_backend{
    CALIPER_RENDERER_METAL, make_metal_renderer};
}
