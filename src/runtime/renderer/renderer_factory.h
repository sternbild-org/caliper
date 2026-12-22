// The choice of the platform's renderer. Each embedder of libcaliper uses it.
#pragma once

#include "runtime/renderer/host_renderer.h"
#include <caliper/embed.h>

#include <memory>
#include <string>

namespace caliper_host {

// The platform's HostRenderer, not yet started: Metal on Apple, Vulkan on
// Win32. There is no fallback renderer until the WebGPU fallback through Dawn
// lands, so this returns nullptr with *why set to the refusal where there is
// none: CALIPER_RENDERER=gl, which asks for the removed OpenGL renderer, or a
// platform with neither Metal nor Vulkan. Any other value of CALIPER_RENDERER
// leaves the platform's renderer. The caller starts it (init() after creating
// the window, or canvas_init()) and refuses with renderer_start_refusal() if
// that fails.
std::unique_ptr<HostRenderer> core_select_renderer(std::string* why,
                                                    CaliperRenderer requested = CALIPER_RENDERER_DEFAULT);

// The refusal when the renderer `name` could not start for the reason `why`
// (HostRenderer::start_error()): it names the renderer and the reason, and
// says that there is no fallback yet. The app prints it after "caliper: ",
// caliper shot after "caliper: shot cannot draw offscreen: ", and the
// embedding core sets it as the last error after "attach_canvas: ".
std::string renderer_start_refusal(const char* name, const std::string& why);

}  // namespace caliper_host
