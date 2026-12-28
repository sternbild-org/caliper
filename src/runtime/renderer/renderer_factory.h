// The factory selects a native renderer and explains a refusal to start.
#pragma once

#include "runtime/renderer/host_renderer.h"
#include <caliper/embed.h>

#include <memory>
#include <string>

namespace caliper_host {

// The caller starts the renderer with init() or canvas_init(). If the
// requested backend is unavailable, return null and put the reason in why.
std::unique_ptr<HostRenderer> core_select_renderer(std::string* why,
                                                  CaliperRenderer requested = CALIPER_RENDERER_DEFAULT);

// Format the backend name and start_error() for the host to report.
std::string renderer_start_refusal(const char* name, const std::string& why);

}  // namespace caliper_host
