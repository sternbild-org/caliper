// Defines the renderer factory and recovery text for a native package.
#pragma once

#include "runtime/renderer/host_renderer.h"
#include <caliper/embed.h>

#include <memory>

namespace caliper_host {

// A native package links at most one window backend. Keep its factory and
// the recovery text together because the available alternatives differ.
struct RendererBackend {
    CaliperRenderer kind;
    std::unique_ptr<HostRenderer> (*create)();
    const char* gl_recovery = "unset it, and Caliper draws with Metal on macOS and Vulkan on Windows";
    const char* start_suffix = "), and there is no fallback renderer until the WebGPU fallback through Dawn lands";
};

extern const RendererBackend renderer_backend;
}
