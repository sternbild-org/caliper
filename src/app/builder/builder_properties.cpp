// Each edit uses the current blueprint to check the change before submission.
#include "app/builder/builder_properties.h"

#include "core/blueprint/format.h"
#include "core/session/blueprint_edit.h"
#include "protocol/caliper_codes.gen.h"

#include <set>
#include <utility>

namespace caliper_host {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using blueprint::Primitive;
using builder_plan::invocation;
using cb::CommandInvocation;
using cb::Error;
using nlohmann::json;

PanePlan BuilderProperties::simulate(std::vector<CommandInvocation> commands) const {
    return builder_plan::simulate(std::move(commands), &open_, port_);
}

PanePlan BuilderProperties::plan_blueprint_text(const blueprint::Blueprint& s) const {
    return simulate({builder_plan::set_text(s)});
}

PanePlan BuilderProperties::rename_panel(const std::string& before, const std::string& id) const {
    PanePlan plan = plan_blueprint_text(pane_rename_panel(open_, before, id));
    plan.focus_panel = id;
    return plan;
}

PanePlan BuilderProperties::rename_source(const std::string& before, const std::string& id) const {
    PanePlan plan = plan_blueprint_text(pane_rename_source(open_, before, id));
    plan.focus_source = "blueprint:" + id;
    return plan;
}

PanePlan BuilderProperties::panel_patch(const std::string& id, json patch) const {
    return simulate({invocation("panel.patch", {{"id", id}, {"patch", std::move(patch)}})});
}

PanePlan BuilderProperties::primitive(const blueprint::Panel& panel, Primitive prim,
                                      const std::map<std::string, PaneShape>& shapes) const {
    json patch = {{"primitive", blueprint::to_string(prim)}};
    // The slots and options the new primitive does not take are dropped;
    // with its required slots unbound, the panel's first source is bound by
    // the pane's rules.
    json bind = json::object();
    std::set<std::string> keep;
    for (const auto& s : pane_slots(prim)) keep.insert(s.name);
    std::string first_source;
    for (const auto& [slot, v] : panel.bind) {
        if (first_source.empty() && !v.bindings.empty()) {
            const std::string& b = v.bindings.front();
            first_source = b.substr(0, b.find('.'));
        }
        if (!keep.count(slot)) bind[slot] = nullptr;
    }
    {
        PanePlan trial = simulate({invocation("panel.patch", {{"id", panel.id}, {"patch", {{"primitive", blueprint::to_string(prim)},
                                                                                    {"bind", bind}}}})});
        if (trial.refusal && !first_source.empty()) {
            const auto it = shapes.find(first_source);
            if (it != shapes.end()) {
                const auto auto_bind = pane_auto_bind(prim, first_source, it->second);
                if (auto_bind)
                    for (const auto& [slot, v] : *auto_bind) bind[slot] = v.list || v.bindings.size() != 1
                                                                        ? json(v.bindings)
                                                                        : json(v.bindings.front());
            }
        }
    }
    json options = json::object();
    std::set<std::string> takes;
    for (const auto& o : pane_options(prim)) takes.insert(o.name);
    for (const auto& name : panel.options.set_names())
        if (!takes.count(name)) options[name] = nullptr;
    if (!bind.empty()) patch["bind"] = bind;
    if (!options.empty()) patch["options"] = options;
    return panel_patch(panel.id, std::move(patch));
}

PanePlan BuilderProperties::title(const std::string& title) const {
    blueprint::Blueprint s = open_;
    if (title.empty()) s.instrument.title.reset();
    else s.instrument.title = title;
    return plan_blueprint_text(s);
}

PanePlan BuilderProperties::description(const std::string& description) const {
    blueprint::Blueprint s = open_;
    if (description.empty()) s.instrument.description.reset();
    else s.instrument.description = description;
    return plan_blueprint_text(s);
}

PanePlan BuilderProperties::remove_panel(const std::string& id) const {
    return simulate({invocation("panel.remove", {{"id", id}})});
}

PanePlan BuilderProperties::remove_source(const blueprint::Source& source) const {
    for (const auto& pp : open_.panels)
        for (const auto& [slot, v] : pp.bind)
            for (const auto& b : v.bindings)
                if (b.substr(0, b.find('.')) == source.id) {
                    PanePlan plan;
                    plan.refusal = Error(caliper_codes::kSourceInUse,
                                         "The panel " + pp.id + " binds the source " + source.id +
                                             "; change or remove that panel first.",
                                         "bind." + slot);
                    return plan;
                }
    return simulate({invocation("source.remove", {{"id", source.id}})});
}

PanePlan BuilderProperties::lock(bool locked) const {
    return simulate({invocation("layout.lock", {{"locked", locked}})});
}

std::optional<PanePlan> BuilderProperties::ratio(const std::string& path, double ratio) const {
    const auto root = cb::effective_layout(open_);
    const auto* node = root ? pane_layout_node(*root, path) : nullptr;
    if (!node || node->kind != blueprint::LayoutNode::Kind::split || node->children.size() != 2) {
        PanePlan plan;
        plan.refusal = root ? Error(caliper_codes::kLayoutInvalid, "No split of two panels there.", path)
                            : Error(caliper_codes::kLayoutInvalid, "The blueprint has no layout.", "");
        return plan;
    }
    const auto next = pane_with_ratio(*root, path, pane_snap_ratio(ratio));
    if (open_.layout && next == *open_.layout) return std::nullopt;
    return simulate({invocation("layout.set", {{"layout", cb::layout_to_flat(next, open_)}})});
}

}  // namespace caliper_host
