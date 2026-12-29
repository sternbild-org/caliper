// A native package links one window renderer. Explicit requests for another
// backend fail before the embedder creates the canvas.
#include "runtime/renderer/renderer_factory.h"

#include "protocol/env_gen.h"
#include "runtime/renderer/platform/backend.h"

#include <cstdlib>
#include <cstring>

namespace caliper_host {

namespace {

// What a refusal calls each renderer.
const char* display_name(const char* name) {
    if (std::strcmp(name, "metal") == 0) return "Metal";
    if (std::strcmp(name, "vulkan") == 0) return "Vulkan";
    return name;
}

}  // namespace

std::unique_ptr<HostRenderer> core_select_renderer(std::string* why, CaliperRenderer requested) {
    const auto& backend = renderer_backend;
    if (requested != CALIPER_RENDERER_DEFAULT) {
        if (requested == backend.kind) return backend.create();
        if (why) *why = "requested renderer not available on this platform";
        return {};
    }
    // Renderer seam (docs/instruments/rendering.md): backend hints run before
    // the window exists; init() runs after. Metal on Apple and Vulkan on
    // Windows and supported Linux builds.
    const char* want = std::getenv(caliper_env::kRenderer);
    if (want && std::strcmp(want, "gl") == 0) {
        if (why)
            *why = std::string(caliper_env::kRenderer) +
                   "=gl asks for the OpenGL renderer, which was removed; " +
                   backend.gl_recovery;
        return nullptr;
    }
    if (backend.create) return backend.create();
    if (why)
        *why = "this platform has no renderer: Caliper draws with Metal on macOS and "
               "Vulkan on Windows";
    return nullptr;
}

std::string renderer_start_refusal(const char* name, const std::string& why) {
    return std::string("the ") + display_name(name) + " renderer could not start (" +
           (why.empty() ? std::string("no reason given") : why) +
           renderer_backend.start_suffix;
}

}  // namespace caliper_host
