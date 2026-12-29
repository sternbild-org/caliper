// Translate GLFW keys and modifiers for the main thread input callbacks.
// Text arrives separately. Unknown keys have no ImGui key.
#pragma once

namespace caliper_py {

int glfw_to_imgui_key(int key);
int glfw_mods_to_caliper(int mods);

}  // namespace caliper_py
