// The Mac core accepts Metal and must refuse a request for Vulkan.
#include "embed_support.h"

namespace embed_test {

void set_unsupported_renderer(caliper::embed::CoreOptions& options) { options.renderer = CALIPER_RENDERER_VULKAN; }

}  // namespace embed_test
