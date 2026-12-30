// Describes a platform with no native renderer factory.
#include "runtime/renderer/platform/backend.h"

namespace caliper_host {
const RendererBackend renderer_backend{
    CALIPER_RENDERER_DEFAULT, nullptr};
}
