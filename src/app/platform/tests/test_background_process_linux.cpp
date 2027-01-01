// Check startup before GLFW opens a connection. The single-threaded test
// restores the process environment and reads the diagnostic on refusal.
#include "app/platform/background_process.h"
#include "support/scoped_env.h"

#include <GLFW/glfw3.h>
#include <doctest/doctest.h>

TEST_CASE("Linux startup needs a display candidate for a compiled GLFW platform") {
    using caliper_host::has_window_server;
    using caliper_test::ScopedEnv;
    ScopedEnv session("XDG_SESSION_TYPE", "wayland");
    ScopedEnv display("DISPLAY", nullptr);
    ScopedEnv wayland("WAYLAND_DISPLAY", nullptr);
    ScopedEnv socket("WAYLAND_SOCKET", nullptr);
    ScopedEnv runtime("XDG_RUNTIME_DIR", nullptr);

    const char* error = nullptr;
    CHECK_FALSE(has_window_server(&error));
    REQUIRE(error != nullptr);
    CHECK(*error != '\0');
    CHECK_FALSE(has_window_server());

    // A session type without its display variable still permits the other platform.
    const bool has_x11 = glfwPlatformSupported(GLFW_PLATFORM_X11);
    const bool has_wayland = glfwPlatformSupported(GLFW_PLATFORM_WAYLAND);
    display.set(":0");
    CHECK(has_window_server() == has_x11);
    display.set(nullptr);
    session.set("x11");
    wayland.set("/display");
    CHECK(has_window_server() == has_wayland);

    // GLFW checks presence for the session preference, even for an empty name.
    display.set("");
    CHECK(has_window_server() == (has_wayland && !has_x11));
    wayland.set("");
    CHECK_FALSE(has_window_server());
}
