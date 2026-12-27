// Panel option functions translate between blueprint values and text or column choices.
// Each caller owns its values. An empty result refuses an edit and JSON null clears the option.
#pragma once

#include "app/builder/builder_pane_edits.h"
#include "core/blueprint/blueprint.h"
#include "runtime/blueprint_runtime/blueprint_prepare.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace caliper_host::builder_option {

struct Range {
    double low, high;
    bool known, set;
    double minimum, maximum;
};

struct Columns {
    std::vector<std::string> all, shown;
    bool visible(const std::string& name) const;
    std::optional<nlohmann::json> toggle(const std::string& name, bool on) const;
};

std::string fmt_number(double value);
bool parse_int(const std::string& text, int64_t* out);
nlohmann::json value(const caliper_builder::blueprint::Panel& panel, const std::string& name);
Range range(const caliper_builder::blueprint::Panel& panel, const std::string& name,
            const PreparedPanel* prepared, const nlohmann::json& current);
std::optional<nlohmann::json> minimum(const std::string& text, bool set, double high);
std::optional<nlohmann::json> maximum(const std::string& text, bool set, double low);
std::optional<nlohmann::json> bins(const std::string& text);
Columns columns(const caliper_builder::blueprint::Panel& panel, const std::map<std::string, PaneShape>& shapes,
                const nlohmann::json& current);

}  // namespace caliper_host::builder_option
