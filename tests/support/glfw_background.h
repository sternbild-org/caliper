#pragma once
// glfwInit() for the test binaries that open hidden windows.
//
// On macOS the default is the null platform of GLFW. Its windows are plain memory, thus the
// process makes no window in the window server, has no Dock icon and runs without a login at the
// screen. The Metal renderer draws the frames of a hidden window in its own texture
// (src/runtime/renderer/metal_renderer.mm).
//
// TestWindow::Native is for a test of native input, which needs an AppKit window. GLFW's Cocoa
// init (third_party/glfw/src/cocoa_init.m) builds a menu bar and gives the process a Dock icon
// unless the init hint GLFW_COCOA_MENUBAR is false. With the hint false it does neither, and the
// policy is set to Prohibited before glfwInit() and again after it
// (src/app/platform/background_process.h). The windows are created with GLFW_VISIBLE false and are
// never shown or focused, so GLFW never orders them front or activates the process.
#include <GLFW/glfw3.h>

#include "app/platform/background_process.h"

#include <cstdio>

namespace caliper_test {

enum class TestWindow { Memory, Native };

inline bool glfw_init_in_background(TestWindow kind = TestWindow::Memory) {
    // Only Cocoa has a renderer that needs no native window. The Vulkan renderer needs a surface.
    if (kind == TestWindow::Memory && glfwPlatformSupported(GLFW_PLATFORM_COCOA)) {
        glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_NULL);
        return glfwInit() == GLFW_TRUE;
    }
    if (!caliper_host::has_window_server()) {
        std::fprintf(stderr, "this process has no macOS desktop session, which a native window needs\n");
        return false;
    }
    caliper_host::use_background_activation_policy();
    glfwInitHint(GLFW_COCOA_MENUBAR, GLFW_FALSE);
    const bool ok = glfwInit() == GLFW_TRUE;
    caliper_host::use_background_activation_policy();
    return ok;
}

} // namespace caliper_test
