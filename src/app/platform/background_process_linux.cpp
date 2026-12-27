// Linux startup checks for a display before GLFW connects. The check reads
// the process environment on the main thread and returns a static error.
#include "app/platform/background_process.h"

#include <GLFW/glfw3.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace caliper_host {

// Only AppKit needs an activation policy to keep a hidden process out of the Dock.
void use_background_activation_policy() {}
void disable_background_menu() {}
bool background_activation_policy_active() { return true; }

// GLFW calls wl_display_connect(NULL) (third_party/glfw/src/wl_init.c).
// An inherited socket takes precedence. Without a display name, the Wayland
// client tries wayland-0 even in a process that has no WAYLAND_DISPLAY.
static bool has_wayland_address(const char* display) {
    if (const char* socket = std::getenv("WAYLAND_SOCKET")) return *socket != '\0';
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (display) return *display == '/' || (*display && runtime && *runtime);
    if (!runtime || !*runtime) return false;
    std::error_code ec;
    return std::filesystem::is_socket(std::filesystem::path(runtime) / "wayland-0", ec);
}

bool has_window_server(const char** error) {
    bool x11 = glfwPlatformSupported(GLFW_PLATFORM_X11);
    bool wayland = glfwPlatformSupported(GLFW_PLATFORM_WAYLAND);
    const char* display = std::getenv("DISPLAY");
    const char* wl_display = std::getenv("WAYLAND_DISPLAY");
    // _glfwSelectPlatform (third_party/glfw/src/platform.c) restricts the
    // choice only when both backends exist and the matching variable is set.
    const char* session = std::getenv("XDG_SESSION_TYPE");
    if (x11 && wayland && session) {
        if (display && std::strcmp(session, "x11") == 0) wayland = false;
        if (wl_display && std::strcmp(session, "wayland") == 0) x11 = false;
    }
    if ((x11 && display && *display) || (wayland && has_wayland_address(wl_display))) return true;

    if (error)
        *error = "caliper: no display is configured for a supported Linux window system. "
                 "Start Caliper from a desktop session.";
    return false;
}

} // namespace caliper_host
