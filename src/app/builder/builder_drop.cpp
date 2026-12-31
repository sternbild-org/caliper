// A drop preview uses the same edit simulation as the final gesture.
#include "app/builder/builder_drop.h"
#include "app/builder/builder_pane_edits.h"
#include "core/command_keys.gen.h"

#include "core/session/blueprint_edit.h"
#include "protocol/caliper_codes.gen.h"

#include <algorithm>
#include <utility>

namespace caliper_host {

namespace cmd = caliper_builder::cmd;

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using blueprint::Primitive;
using builder_plan::invocation;
using cb::CommandInvocation;
using cb::Error;
using nlohmann::json;

DropPlanner::Resolved DropPlanner::resolve_row(const std::string& key) const {
    Resolved out;
    const PaneSource* row = sources_.find_source(key);
    if (!row) {
        out.error = Error(caliper_codes::kBuilderNoSource, "Select a source first.", "");
        return out;
    }
    if (!row->blueprint_id.empty()) {
        out.id = row->blueprint_id;
        const auto it = blueprint_shapes_.find(out.id);
        out.shape = row->group == PaneSource::Group::blueprint ? row->shape
                    : it != blueprint_shapes_.end()               ? it->second
                                                              : row->shape;
        if (row->shape.rows) out.shape.rows = row->shape.rows;
        return out;
    }
    // A catalog source that the blueprint does not read yet: added in the same gesture.
    const auto* pending = selection_.proposed_id(key);
    out.id = pending ? *pending : pane_source_id(row->name, open_ ? *open_ : blueprint::Blueprint{});
    out.add = invocation("source.add", {{"id", out.id}, {"catalog", row->catalog}});
    out.shape = row->shape;
    return out;
}

PanePlan DropPlanner::plan_new_panel(const std::string& key, const std::string& column,
                                     std::optional<Primitive> primitive, const DropHit& hit) const {
    if (const PaneSource* row = key.empty() ? nullptr : sources_.find_source(key);
        row && row->group == PaneSource::Group::piece)
        return plan_piece(*row, primitive, hit);
    PanePlan plan;
    if (!open_) {
        plan.refusal = Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", "");
        return plan;
    }
    const blueprint::Blueprint& s = *open_;
    std::vector<CommandInvocation> cmds;
    json create;
    Primitive p = primitive.value_or(Primitive::series);
    std::string hint;   // why the source does not fit, when it binds nothing
    if (key.empty()) {
        // No source: only a text panel stands alone, with its text.
        create = {{"primitive", blueprint::to_string(p)}};
        if (p == Primitive::text) create["options"] = {{"text", kDefaultPanelText}};
    } else {
        Resolved r = resolve_row(key);
        if (r.error) {
            plan.refusal = r.error;
            return plan;
        }
        if (r.add) cmds.push_back(*r.add);
        if (!primitive) p = pane_default_primitive(r.shape, column);
        create = {{"primitive", blueprint::to_string(p)}};
        const auto bind = pane_auto_bind(p, r.id, r.shape, column);
        if (bind) create["bind"] = pane_bind_json(*bind);
        else if (p == Primitive::text) create["options"] = {{"text", kDefaultPanelText}};
        else hint = pane_fit_hint(p, r.id, r.shape);
    }
    // The new panel's id, unique also against what the gesture adds.
    const std::string id = pane_panel_id(p, s);
    create["id"] = id;
    // Where it goes.
    const std::optional<blueprint::LayoutNode> root = cb::effective_layout(s);
    std::optional<blueprint::LayoutNode> after_layout;
    if (hit.zone == DropZone::edge || hit.zone == DropZone::centre) {
        if (hit.where == "left") {
            // layout.place has no left: the panel is made, then placed.
            after_layout = pane_place_next_to(root ? std::optional<blueprint::LayoutNode>(*root) : std::nullopt, id,
                                              hit.panel, "left");
            if (!after_layout) {
                plan.refusal = Error(caliper_codes::kPanelNotFound, "The layout has no panel " + hit.panel + ".", "");
                return plan;
            }
        } else {
            create["place"] = {{"target", hit.panel}, {"where", hit.where}};
        }
    } else if (hit.zone == DropZone::root && hit.where != cmd::LayoutPlaceArgs::kWhereBeside) {
        after_layout = pane_place_at_root(root, id, hit.where);
    } else if (hit.zone == DropZone::none && !selection_.panel().empty() && s.find_panel(selection_.panel())) {
        // An Add without a drop: beside the focused panel.
        create["place"] = {{"target", selection_.panel()}, {"where", cmd::LayoutPlaceArgs::kWhereBeside}};
    }
    cmds.push_back(invocation("panel.create", create));
    plan = simulate(cmds);
    // The validator's words name the slot left empty; the hint says why.
    if (plan.refusal && !hint.empty()) plan.refusal.message += " " + hint;
    // A place that panel.create cannot name: the panel is made, then the
    // layout is set, flattened against the blueprint with the new panel.
    if (after_layout && !plan.refusal && plan.after) {
        cmds.push_back(invocation("layout.set", {{"layout", cb::layout_to_flat(*after_layout, *plan.after)}}));
        plan = simulate(cmds);
    }
    plan.placed = id;
    plan.focus_panel = id;
    return plan;
}

PanePlan DropPlanner::plan_piece(const PaneSource& row, std::optional<Primitive> primitive, const DropHit& hit) const {
    PanePlan plan;
    if (!open_) {
        plan.refusal = Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", "");
        return plan;
    }
    // The pane binds no input: a tensor or a buffer to bind is the person's
    // choice, which the blueprint text or the agent makes.
    if (!row.inputs.empty()) {
        std::string names;
        for (const auto& n : row.inputs) names += (names.empty() ? "" : ", ") + n;
        plan.refusal = Error(caliper_codes::kPieceBadBinding,
                             "The piece " + row.name + " reads the input" + (row.inputs.size() > 1 ? "s " : " ") +
                                 names + ", which its program binds; write that program in the blueprint text.",
                             "bind");
        return plan;
    }
    if (primitive) {
        plan.refusal = Error(caliper_codes::kProgramBadTarget,
                             "A piece makes no panel; drag it onto a scene panel, or focus one and use Add.", "panel");
        return plan;
    }
    const blueprint::Blueprint& s = *open_;
    json create = {{"id", pane_program_id(row.piece.value("name", std::string("program")), s)}, {"piece", row.piece}};
    std::string panel;
    if (row.draws) {
        if (hit.zone == DropZone::centre || hit.zone == DropZone::slot) panel = hit.panel;
        else if (hit.zone == DropZone::none) panel = selection_.panel();
        if (panel.empty()) {
            plan.refusal = Error(caliper_codes::kProgramBadTarget,
                                 hit.zone == DropZone::none
                                     ? "Focus a scene panel first; the piece draws in it."
                                     : "Drop the piece in the middle of a scene panel; it draws there.",
                                 "panel");
            return plan;
        }
        create["panel"] = panel;
    }
    plan = simulate({invocation("program.create", create)});
    plan.placed = panel;
    plan.focus_panel = panel;
    return plan;
}

std::vector<PaneSlot> DropPlanner::drop_slots(const std::string& panel_id) const {
    if (!open_) return {};
    const blueprint::Panel* p = open_->find_panel(panel_id);
    if (!p) return {};
    return pane_slots(p->primitive);
}

PanePlan DropPlanner::plan_drop(const DragPayload& payload, const DropHit& hit) const {
    PanePlan plan;
    if (!open_) {
        plan.refusal = Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", "");
        return plan;
    }
    const blueprint::Blueprint& s = *open_;
    if (hit.zone == DropZone::none) {
        plan.refusal = Error(caliper_codes::kBuilderNoTarget, "Nothing to drop on there.", "");
        return plan;
    }
    switch (payload.kind) {
        case DragPayload::Kind::none:
            plan.refusal = Error(caliper_codes::kBuilderNothing, "Nothing is dragged.", "");
            return plan;
        case DragPayload::Kind::source:
        case DragPayload::Kind::column: {
            if (hit.zone != DropZone::slot || payload.source.rfind("piece:", 0) == 0)
                return plan_new_panel(payload.source, payload.column, std::nullopt, hit);
            const blueprint::Panel* p = s.find_panel(hit.panel);
            const std::vector<PaneSlot> slots = drop_slots(hit.panel);
            if (!p || hit.slot < 0 || hit.slot >= (int)slots.size()) {
                plan.refusal = Error(caliper_codes::kPanelNotFound, "The blueprint has no panel " + hit.panel + ".", "");
                return plan;
            }
            Resolved r = resolve_row(payload.source);
            if (r.error) {
                plan.refusal = r.error;
                return plan;
            }
            const PaneSlot& slot = slots[(size_t)hit.slot];
            const std::string binding = payload.column.empty() ? r.id : r.id + "." + payload.column;
            json value = binding;
            if (slot.list) {
                std::vector<std::string> list;
                const auto it = p->bind.find(slot.name);
                if (it != p->bind.end()) list = it->second.bindings;
                if (std::find(list.begin(), list.end(), binding) == list.end()) list.push_back(binding);
                value = list.size() == 1 && (it == p->bind.end() || !it->second.list) ? json(list.front()) : json(list);
            }
            std::vector<CommandInvocation> cmds;
            if (r.add) cmds.push_back(*r.add);
            cmds.push_back(invocation("panel.patch", {{"id", p->id}, {"patch", {{"bind", {{slot.name, value}}}}}}));
            plan = simulate(cmds);
            plan.placed = p->id;
            plan.focus_panel = p->id;
            return plan;
        }
        case DragPayload::Kind::primitive:
            return plan_new_panel(selection_.row(), selection_.column(), payload.primitive, hit);
        case DragPayload::Kind::panel: {
            const std::string& moved = payload.panel;
            std::vector<CommandInvocation> cmds;
            const std::optional<blueprint::LayoutNode> root = cb::effective_layout(s);
            if ((hit.zone == DropZone::edge || hit.zone == DropZone::centre || hit.zone == DropZone::slot) &&
                hit.panel == moved) {
                plan.refusal = Error(caliper_codes::kLayoutSamePanel, cb::kSamePanelPlacement, "");
                return plan;
            }
            if ((hit.zone == DropZone::edge || hit.zone == DropZone::centre) && hit.where != "left") {
                cmds.push_back(invocation("layout.place", {{cmd::LayoutPlaceArgs::kPanel, moved},
                                                           {cmd::LayoutPlaceArgs::kTarget, hit.panel},
                                                           {cmd::LayoutPlaceArgs::kWhere, hit.where}}));
            } else {
                std::optional<blueprint::LayoutNode> next;
                if (hit.zone == DropZone::root) next = pane_place_at_root(root, moved, hit.where);
                else if (hit.zone == DropZone::edge) next = pane_place_next_to(root, moved, hit.panel, "left");
                if (!next) {
                    plan.refusal = Error(caliper_codes::kLayoutInvalid, "The panel cannot go there.", "");
                    return plan;
                }
                cmds.push_back(invocation("layout.set", {{"layout", cb::layout_to_flat(*next, s)}}));
            }
            plan = simulate(cmds);
            plan.placed = moved;
            plan.focus_panel = moved;
            return plan;
        }
    }
    return plan;
}

PanePlan DropPlanner::simulate(std::vector<CommandInvocation> commands) const {
    return builder_plan::simulate(std::move(commands), open_, port_);
}

PanePlan DropPlanner::add(std::optional<Primitive> primitive) const {
    return plan_new_panel(selection_.row(), selection_.column(), primitive, DropHit{});
}

std::string DropPlanner::add_key(std::optional<Primitive> primitive) const {
    return (primitive ? std::string(blueprint::to_string(*primitive)) : "add") + "|" +
           selection_.row() + "|" + selection_.column() + "|" + selection_.panel();
}

namespace {

std::string plan_key(const DragPayload& d, const DropHit& h) {
    return std::to_string((int)d.kind) + "|" + d.source + "|" + d.column + "|" + blueprint::to_string(d.primitive) + "|" +
           d.panel + "|" + std::to_string((int)h.zone) + "|" + h.panel + "|" + h.where + "|" + std::to_string(h.slot);
}

}  // namespace

void BuilderDrop::refresh(const std::string& text) {
    if (text == plans_text_) return;
    plans_.clear();
    plans_text_ = text;
}

const PanePlan& BuilderDrop::add(const DropPlanner& planner, std::optional<Primitive> primitive) {
    const auto key = planner.add_key(primitive);
    auto it = primitive_plans_.find(key);
    if (it == primitive_plans_.end()) it = primitive_plans_.emplace(key, planner.add(primitive)).first;
    return it->second;
}

const PanePlan& BuilderDrop::preview(const DropPlanner& planner, const DragPayload& payload, const DropHit& hit) {
    const auto key = plan_key(payload, hit);
    auto it = plans_.find(key);
    if (it == plans_.end()) it = plans_.emplace(key, planner.plan_drop(payload, hit)).first;
    return it->second;
}

const PanePlan* BuilderDrop::find(const DragPayload& payload, const DropHit& hit) const {
    const auto it = plans_.find(plan_key(payload, hit));
    return it == plans_.end() ? nullptr : &it->second;
}

}  // namespace caliper_host
