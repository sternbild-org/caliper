// Properties for the stock controls in the built-in piece library.
// The control scripts also work alone. Their pins include the exact source.
#pragma once

#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <optional>
#include <string>

namespace caliper_ui {
struct UiCommandCall;
}

namespace caliper_builder {
struct CursorState;
namespace blueprint {
struct Control;
struct ControlTarget;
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

// The scripts declare the command records. The blueprint selects the target.
// A script can give the value of an edit but cannot change that target.
struct SliderEdit {
    double value;
    bool changed;
    bool committed;
};
std::optional<SliderEdit> slider_edit(const caliper_ui::UiCommandCall& call, bool parameter);
nlohmann::json button_args(const caliper_ui::UiCommandCall& call,
                           const caliper_builder::blueprint::ControlTarget& target, bool pause);

// The Home key alone goes to the first step.
enum class TransportAction { back, play_hold, forward, first, live };
std::optional<TransportAction> transport_action(const caliper_ui::UiCommandCall& call);
std::optional<double> transport_speed(const caliper_ui::UiCommandCall& call);

}  // namespace caliper_host::stock
