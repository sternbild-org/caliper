// Verify input codes without a GLFW window or a system event.
#include "glfw_input.h"
#include <caliper/embed.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <doctest/doctest.h>
#include <imgui.h>

TEST_CASE("A shortcut keeps the keypad key and only the supported modifiers") {
    CHECK(caliper_py::glfw_to_imgui_key(GLFW_KEY_KP_ENTER) == ImGuiKey_KeypadEnter);
    CHECK(caliper_py::glfw_to_imgui_key(GLFW_KEY_ENTER) == ImGuiKey_Enter);
    CHECK(caliper_py::glfw_to_imgui_key(GLFW_KEY_UNKNOWN) == ImGuiKey_None);
    CHECK(caliper_py::glfw_mods_to_caliper(GLFW_MOD_SHIFT | GLFW_MOD_SUPER | GLFW_MOD_CAPS_LOCK)
          == (CALIPER_MOD_SHIFT | CALIPER_MOD_SUPER));
}
