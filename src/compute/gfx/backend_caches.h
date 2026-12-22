// Only the Metal backend caches compiled libraries across graphics instances.
// Headless tools and other renderers have no process cache to trim.
#pragma once

#if defined(CALIPER_HAVE_METAL)
#include "compute/gfx/metal_backend.h"
#endif

namespace caliper_gfx {
inline void shrink_backend_caches() {
#if defined(CALIPER_HAVE_METAL)
    metal_shrink_caches();
#endif
}
}  // namespace caliper_gfx
