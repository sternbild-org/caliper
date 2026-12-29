// BuilderFields keeps the text of each field while it has focus on the frame thread.
// The caller supplies the current value and decides when to submit a change.
#pragma once

#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <map>
#include <string>

namespace caliper_host {

struct Field {
    bool changed = false, activated = false, deactivated = false, entered = false, active = false;
    std::string value;
};

class BuilderFields {
public:
    Field text_field(const BlueprintLook& look, const std::string& name, const std::string& id, const ImRect& rect,
                     const std::string& current, const std::string& hint, bool mono, bool multiline = false,
                     ImGuiInputTextFlags extra = 0);

private:
    std::map<std::string, std::string> buffers_;
};

}  // namespace caliper_host
