// The simulation uses the session edit rules and stops at the first refusal.
#include "app/builder/builder_plan.h"

#include "app/builder/builder_port.h"
#include "core/blueprint/format.h"
#include "core/session/blueprint_edit.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/luau_checks.h"

#include <utility>

namespace caliper_host::builder_plan {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using cb::CommandInvocation;
using cb::CommandOrigin;
using cb::Error;
using nlohmann::json;

CommandInvocation invocation(const std::string& name, json args) {
    CommandInvocation inv;
    inv.name = name;
    inv.args = std::move(args);
    inv.origin = CommandOrigin::builder;
    return inv;
}

CommandInvocation set_text(const blueprint::Blueprint& s) {
    return invocation("blueprint.set_text", {{"text", blueprint::to_toml(s)}});
}

PanePlan simulate(std::vector<CommandInvocation> commands, const blueprint::Blueprint* open, const BuilderPort& port) {
    PanePlan plan;
    plan.commands = std::move(commands);
    if (!open) {
        plan.refusal = Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", "");
        return plan;
    }
    blueprint::Blueprint s = *open;
    const blueprint::SourceResolver resolver = port.resolver();
    for (const auto& c : plan.commands) {
        if (!cb::is_blueprint_edit_command(c.name)) continue;
        cb::BlueprintEdit e = cb::apply_blueprint_edit(caliper_ui::luau_checks(), s, c.name, c.args, resolver);
        if (e.error) {
            plan.refusal = e.error;
            return plan;
        }
        s = std::move(e.blueprint);
    }
    plan.after = std::move(s);
    return plan;
}

}  // namespace caliper_host::builder_plan
