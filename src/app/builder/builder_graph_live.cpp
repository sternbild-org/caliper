// A trigger carries the attachment of the published run.
#include "app/builder/builder_graph_live.h"

#include "protocol/caliper_codes.gen.h"

namespace caliper_host {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;

GraphLiveCommand GraphLiveCommand::state(const std::string& id, const nlohmann::json& value) {
    GraphLiveCommand result;
    result.command.name = "state.set";
    result.command.args = {{"id", id}, {"value", value}};
    result.command.origin = cb::CommandOrigin::ui;
    return result;
}

GraphLiveCommand GraphLiveCommand::control(const std::string& id, const nlohmann::json& value) {
    GraphLiveCommand result;
    result.command.name = "control.set";
    result.command.args = {{"id", id}, {"value", value}};
    result.command.origin = cb::CommandOrigin::ui;
    return result;
}

GraphLiveCommand GraphLiveCommand::trigger(const blueprint::Blueprint& open, const std::string& control_id,
                                           const BuilderPort& port) {
    GraphLiveCommand result;
    const auto* ctl = open.find_control(control_id);
    if (!ctl) {
        result.refusal = cb::Error(caliper_codes::kControlNotFound,
                                   "The open blueprint has no control " + control_id + ".", "id");
        return result;
    }
    auto& inv = result.command;
    inv.origin = cb::CommandOrigin::ui;
    const auto live = port.live_snapshot();
    inv.source_panel = control_id;
    inv.control_attachment = live.attachment;
    if (ctl->bind == "run:pause") {
        const auto& state = live.run.state;
        inv.name = "run.pause";
        inv.args = {{"op", state == "paused" || state == "pausing" ? "resume" : "pause"}};
    } else if (ctl->bind.rfind("action:", 0) == 0) {
        inv.name = "run.action";
        inv.args = {{"name", ctl->bind.substr(7)}};
    } else {
        result.refusal = cb::Error(caliper_codes::kControlNotSettable,
                                   "The control " + control_id + " cannot be triggered directly.", "id");
    }
    return result;
}

}  // namespace caliper_host
