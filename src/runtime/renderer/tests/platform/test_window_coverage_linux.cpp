// GLFW's null platform changes window attributes in memory without a display.
#include "runtime/renderer/platform/window_coverage_linux.h"

#include <doctest/doctest.h>

TEST_CASE("A mapped window leaves coverage unknown until GLFW reports it hidden or iconified") {
    using caliper_host::window_coverage;
    CHECK(window_coverage(nullptr) == -1);
    glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_NULL);
    REQUIRE(glfwInit());
    struct Cleanup {
        ~Cleanup() {
            glfwTerminate();
            glfwInitHint(GLFW_PLATFORM, GLFW_ANY_PLATFORM);
        }
    } cleanup;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
    // A single pixel suffices. No window server receives this window.
    auto* window = glfwCreateWindow(1, 1, "Coverage", nullptr, nullptr);
    REQUIRE(window);
    CHECK(window_coverage(window) == -1);
    glfwIconifyWindow(window);
    CHECK(window_coverage(window) == 1);
    glfwRestoreWindow(window);
    CHECK(window_coverage(window) == -1);
    glfwHideWindow(window);
    CHECK(window_coverage(window) == 1);
}
