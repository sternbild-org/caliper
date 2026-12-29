// The Linux core accepts Vulkan and must refuse a request for Metal.
#include "embed_support.h"

namespace embed_test {

void set_unsupported_renderer(caliper::embed::CoreOptions& options) { options.renderer = CALIPER_RENDERER_METAL; }

}  // namespace embed_test
