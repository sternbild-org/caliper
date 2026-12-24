#pragma once

#include "runtime/embed/core_lifecycle.h"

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
