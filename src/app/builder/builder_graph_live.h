// GraphLiveCommand builds one state or control command from a frame snapshot on the frame thread.
// The pane checks availability and submits the command or reports the refusal.
#pragma once

#include "app/builder/builder_port.h"
#include "core/commands/command.h"

#include <string>

namespace caliper_host {

struct GraphLiveCommand {
    caliper_builder::CommandInvocation command;
    caliper_builder::Error refusal;

    static GraphLiveCommand state(const std::string& id, const nlohmann::json& value);
    static GraphLiveCommand control(const std::string& id, const nlohmann::json& value);
    static GraphLiveCommand trigger(const caliper_builder::blueprint::Blueprint& open,
                                    const std::string& control_id, const BuilderPort& port);
};

}  // namespace caliper_host
