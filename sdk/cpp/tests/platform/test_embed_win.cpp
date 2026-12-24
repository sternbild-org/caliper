#include "embed_support.h"

namespace embed_test {
// The Vulkan embed renderer does not expose a point target.
bool has_points() { return false; }
void set_unsupported_renderer(caliper::embed::CoreOptions& options) { options.renderer = CALIPER_RENDERER_METAL; }
void verify_points(caliper::embed::Core&, int) {}
}
