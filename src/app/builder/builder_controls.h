// Pane controls draw labeled controls and return their input on the frame thread.
// The pane supplies the look and handles the actions. Disabled buttons return false.
#pragma once

#include "runtime/blueprint_runtime/blueprint_layout.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <string>

namespace caliper_host::builder_controls {

inline constexpr const char* kCommandLabel = "Command";

ImVec2 v2(float x, float y);
ImRect rr(const BlueprintRect& r);
BlueprintRect sr(const ImRect& r);
ImVec2 extent(ImFont* f, float size, const std::string& s);
std::string fit(ImFont* f, float size, const std::string& s, float w);
void put(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 c, const std::string& s);
void header_strip(const BlueprintLook& look, ImDrawList* dl, const ImRect& r, const std::string& title,
                  const std::string& subtitle);
void caps(const BlueprintLook& look, ImDrawList* dl, ImVec2 p, ImU32 c, const std::string& s);
bool button_at(const BlueprintLook& look, const char* id, const ImRect& r, const std::string& label,
               bool enabled, bool on, const char* shortcut = nullptr, const char* detail = nullptr);
float button_width(const BlueprintLook& look, const std::string& label);
bool flag_box(const BlueprintLook& look, const char* id, const ImRect& r, bool on);

}  // namespace caliper_host::builder_controls
