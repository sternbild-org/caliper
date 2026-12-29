// Edit simulation applies the commands of one gesture to a copy of the open blueprint.
// The caller owns the result and receives the first refusal. Only the pane submits commands.
#pragma once

#include "core/blueprint/blueprint.h"
#include "core/commands/command.h"
#include "core/error.h"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace caliper_host {

class BuilderPort;

enum class GraphViewRequest { keep, clear_selection, reset, positions };

struct PanePlan {
    std::vector<caliper_builder::CommandInvocation> commands;   // origin, group and merge key are set when sent
    caliper_builder::Error refusal;                              // empty when it fits
    std::optional<caliper_builder::blueprint::Blueprint> after;           // the open blueprint it would make
    std::string placed;                                          // the panel it makes or moves
    std::string focus_panel;                                     // the focus after it
    std::string focus_source;
    std::string select_node;
    GraphViewRequest graph_view = GraphViewRequest::keep;
    bool fits() const { return !refusal && !commands.empty(); }
};

namespace builder_plan {

caliper_builder::CommandInvocation invocation(const std::string& name, nlohmann::json args);
caliper_builder::CommandInvocation set_text(const caliper_builder::blueprint::Blueprint& blueprint);
PanePlan simulate(std::vector<caliper_builder::CommandInvocation> commands,
                  const caliper_builder::blueprint::Blueprint* open, const BuilderPort& port);

}  // namespace builder_plan
}  // namespace caliper_host
