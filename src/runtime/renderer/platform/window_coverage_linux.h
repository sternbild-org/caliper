// GLFW reports a hidden window on both Linux backends and iconification on X11.
// A mapped window can still be fully covered. GLFW exposes no event for that state.
#pragma once

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace caliper_host {

inline int window_coverage(GLFWwindow* window) {
    if (!window) return -1;
    return !glfwGetWindowAttrib(window, GLFW_VISIBLE) || glfwGetWindowAttrib(window, GLFW_ICONIFIED) ? 1 : -1;
}

}  // namespace caliper_host
