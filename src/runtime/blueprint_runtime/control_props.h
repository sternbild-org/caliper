// Properties for the stock controls in the built-in piece library.
// The control scripts also work alone. Their pins include the exact source.
#pragma once

#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <string>

namespace caliper_builder {
struct CursorState;
namespace blueprint {
struct Control;
}
}

namespace caliper_host::stock {

// An unbound slider uses the unit interval. A supplied minimum must leave
// at least one unit of travel when the upper bound is absent.
struct SliderValues {
    double min = 0.0;
    double max = std::max(min + 1.0, 1.0);
    double value = min;
    bool log = false;
};

nlohmann::json slider_props(const caliper_builder::blueprint::Control& control, const std::string& title,
                            const std::string& kind, const std::string& name, SliderValues values,
                            bool integer, const std::string& disabled_reason);
nlohmann::json button_props(const caliper_builder::blueprint::Control& control, const std::string& label,
                            const std::string& kind, const std::string& name, const std::string& script,
                            const std::string& disabled_reason);
nlohmann::json transport_props(const caliper_builder::blueprint::Control& control, bool show_title,
                               const caliper_builder::CursorState& cursor, bool has_history, bool has_kept,
                               bool run_paused);

}  // namespace caliper_host::stock
