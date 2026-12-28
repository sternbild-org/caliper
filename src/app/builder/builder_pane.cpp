// The frame thread applies pane gestures and sends each command reply to its owner.
#include "app/builder/builder_pane.h"

#include "app/builder/builder_controls.h"
#include "app/builder/builder_fields.h"
#include "app/builder/builder_graph.h"
#include "app/builder/builder_graph_live.h"
#include "app/builder/builder_graph_view.h"
#include "app/builder/builder_items.h"
#include "app/builder/builder_page_bar.h"
#include "app/builder/builder_palette.h"
#include "app/builder/builder_pane_internal.h"
#include "app/builder/builder_piece_dialog_draw.h"
#include "app/builder/builder_text_strip.h"
#include "app/builder/node_editor_edit.h"
#include "app/pages/page_capture.h"
#include "core/blueprint/format.h"
#include "core/catalog/catalog_entry.h"
#include "core/session/blueprint_edit.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/env_gen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/interface_engine/luau_checks.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <utility>

namespace caliper_host {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using cb::CommandInvocation;
using cb::CommandOrigin;
using cb::Error;
using nlohmann::json;
using blueprint::Primitive;
using builder_plan::invocation;
using builder_controls::extent;
using builder_controls::put;
using builder_controls::rr;
using builder_controls::sr;
using builder_controls::v2;

// ---- the pane ---------------------------------------------------------------------------

struct BuilderPane::Draw {
    BuilderPaneView::Frame frame;
    BuilderItems items;
    BuilderFields fields;
    BuilderGraphView graph;

    const std::string& item(const std::string& name, const ImRect& r) {
        return items.put(name, sr(r));
    }
};

BuilderPane::BuilderPane(std::unique_ptr<BuilderPort> port, Options options)
    : port_(std::move(port)), options_(std::move(options)), gesture_(options_.group_prefix),
      import_(std::make_unique<BuilderImport>()) {
    update();
}

BuilderPane::~BuilderPane() = default;

const std::string& BuilderPane::selected_graph_node() const {
    static const std::string kEmpty;
    return draw_ ? draw_->graph.selection().node() : kEmpty;
}

void BuilderPane::set_graph_mode(bool on) {
    if (!on) {
        graph_mode_ = false;
        if (draw_) draw_->graph.leave();
        return;
    }
    if (!node_editor_enabled()) return;
    graph_mode_ = true;
    canvas_input_.enter_graph();
    end_gesture();
}

void BuilderPane::piece_item(const std::string& name) {
    draw_->item(name, ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()));
}

void BuilderPane::clear_item_rects() {
    if (draw_) draw_->items.clear();
}

bool BuilderPane::item_rect(const std::string& name, BlueprintRect* out) const {
    const auto* rect = draw_ ? draw_->items.find(name) : nullptr;
    if (!rect) return false;
    if (out) *out = *rect;
    return true;
}

std::vector<std::string> BuilderPane::item_names() const {
    return draw_ ? draw_->items.names() : std::vector<std::string>{};
}

void BuilderPane::set_build_mode(bool on) {
    build_ = on;
    if (!on) {
        canvas_input_.clear_drag();
        end_gesture();
    }
}

bool BuilderPane::node_editor_enabled() const {
    if (options_.node_editor.has_value()) return *options_.node_editor;
    if (const char* v = std::getenv(caliper_env::kNodeEditor); v && *v) {
        return std::strcmp(v, "1") == 0 || std::strcmp(v, "true") == 0 || std::strcmp(v, "TRUE") == 0 ||
               std::strcmp(v, "yes") == 0 || std::strcmp(v, "on") == 0;
    }
    return true;
}

bool BuilderPane::graph_mode() const { return node_editor_enabled() && graph_mode_; }

std::string BuilderPane::next_group() { return gesture_.next_group(); }

void BuilderPane::begin_gesture(const std::string& what) { gesture_.begin(what); }

void BuilderPane::end_gesture() { gesture_.end(); }

void BuilderPane::invalidate_caches() {
    drop_.clear_primitives();
    bindings_.clear();
    transforms_.reset_shapes();
}

void BuilderPane::update() {
    if (!port_->ready()) return;
    finish_inputs();
    if (const auto result = save_.finish()) {
        if (!result->ok) inputs_.set_error(result->error);
        else { inputs_.set_error({}); reread(); }
    }
    if (auto reply = import_->finish()) {
        inputs_.set_error(std::move(reply->error));
        if (reply->ok && !fresh().empty()) select(fresh().front());
    }
    finish_piece_command();
    if (auto catalog = port_->catalog(); catalog != catalog_) {
        catalog_ = std::move(catalog);
        invalidate_caches();
        if (open_) blueprint_shapes_ = pane_source_shapes(open_->blueprint, port_->resolver());
        rebuild_rows();
        if (!fresh().empty() && selection_.row().empty()) select(fresh().front());
    }
    const uint64_t v = port_->version();
    if (v != seen_version_) {
        seen_version_ = v;
        reread();
    }
    const uint64_t files = options_.piece_files_revision ? options_.piece_files_revision() : v;
    const auto revision = piece_list_.revision();
    if (auto error = piece_list_.update(*port_, files)) inputs_.set_error(std::move(*error));
    if (revision != piece_list_.revision()) {
        rebuild_rows();
        invalidate_caches();
    }
}

void BuilderImport::start(std::future<caliper_builder::CommandResult> reply) {
    request_ = std::move(reply);
}

std::optional<BuilderImport::Reply> BuilderImport::finish() {
    if (!request_ || request_->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
    auto result = request_->get();
    request_.reset();
    if (!result.ok) return Reply{false, std::move(result.error)};

    fresh_.clear();
    loaders_.clear();
    for (const auto& loader : result.result().value("loaders", nlohmann::json::array())) {
        for (const auto& output : loader.value("outputs", nlohmann::json::array())) {
            if (!output.is_string()) continue;
            fresh_.push_back(output.get<std::string>());
            loaders_[fresh_.back()] = loader.value("id", std::string());
        }
    }
    refused_.clear();
    for (const auto& file : result.result().value("refused", nlohmann::json::array()))
        refused_.push_back({file.value("path", ""), file.value("code", caliper_codes::kLoaderRefused),
                            file.value("message", "")});
    if (refused_.empty()) return Reply{true, {}};
    const auto& first = refused_.front();
    return Reply{true, caliper_builder::Error(first.code, first.message, first.path)};
}

std::string BuilderImport::loader(const std::string& catalog) const {
    const auto it = loaders_.find(catalog);
    return it == loaders_.end() ? std::string() : it->second;
}

std::vector<std::string> BuilderImport::catalog(const std::string& loader) const {
    std::vector<std::string> ids;
    for (const auto& [id, name] : loaders_)
        if (name == loader) ids.push_back(id);
    return ids;
}

bool BuilderPane::importing() const {
    return import_->pending();
}

const std::vector<BuilderPane::Refused>& BuilderPane::refused() const {
    return import_->refused();
}

const std::vector<std::string>& BuilderPane::fresh() const {
    return import_->fresh();
}

std::string BuilderPane::fresh_loader(const std::string& catalog) const {
    return import_->loader(catalog);
}

bool BuilderPane::open_file_prompt() {
    if (!inspector_.hooks().open_file || !selection_.column().empty()) return false;
    const std::string loader = fresh_loader(selection_.row());
    if (loader.empty()) return false;
    inspector_.hooks().open_file(loader, import_->catalog(loader), "source:" + selection_.row());
    return true;
}

void BuilderPane::reread() {
    std::optional<cb::OpenBlueprint> next = port_->open_blueprint();
    const bool changed = !next != !open_ || (next && open_ && next->text != open_->text);
    if (changed && (!next || !open_ || next->blueprint.pieces != open_->blueprint.pieces ||
                    next->blueprint.programs != open_->blueprint.programs))
        piece_list_.invalidate();
    const std::string before = open_ ? open_->text : std::string();
    const std::optional<std::string> id_before = open_ ? open_->id : std::nullopt;
    open_ = std::move(next);
    if (!changed) return;
    // The strip follows a change of the same blueprint to its last changed line.
    draft_.follow(open_ && !before.empty() && open_->id == id_before
                      ? pane_text_follow_line(before, open_->text)
                      : -1);
    invalidate_caches();
    blueprint_shapes_ = open_ ? pane_source_shapes(open_->blueprint, port_->resolver()) : std::map<std::string, PaneShape>{};
    rebuild_rows();
    // The focus follows what is still there.
    if (!selection_.panel().empty() && (!open_ || !open_->blueprint.find_panel(selection_.panel()))) selection_.focus_panel({});
    if (selection_.source().rfind("blueprint:", 0) == 0 && (!open_ || !open_->blueprint.find_source(selection_.source().substr(sizeof "blueprint:" - 1))))
        selection_.focus_source({});
    if (selection_.row().rfind("blueprint:", 0) == 0 && !find_source(selection_.row())) selection_.select({}, {});
    // An applied draft follows the open blueprint; a pending one is kept.
    if (editing() && !draft_pending()) draft_.refresh(open_ ? open_->text : std::string());
}

void BuilderPane::rebuild_rows() {
    sources_.rebuild(open_ ? &open_->blueprint : nullptr, blueprint_shapes_, catalog_.get(), piece_list_.pieces());
}

void BuilderPane::select(const std::string& key, const std::string& column) {
    if (key != selection_.row() || column != selection_.column()) drop_.clear_primitives();
    selection_.select(key, column);
    if (!key.empty() && key.rfind("piece:", 0) != 0) focus_source(key);
}

void BuilderPane::focus_panel(const std::string& id) {
    if (id != selection_.panel()) bindings_.clear();
    selection_.focus_panel(id);
    transforms_.reset_shapes();
}

void BuilderPane::focus_source(const std::string& key) {
    if (key != selection_.source()) transforms_.clear_note();
    selection_.focus_source(key);
    transforms_.reset_shapes();
}

void BuilderPane::clear_focus() {
    selection_.clear_focus();
    transforms_.reset_shapes();
}

const blueprint::Panel* BuilderPane::panel() const {
    if (!open_ || selection_.panel().empty()) return nullptr;
    return open_->blueprint.find_panel(selection_.panel());
}

const blueprint::Source* BuilderPane::blueprint_source() const {
    if (!open_ || selection_.source().empty()) return nullptr;
    if (selection_.source().rfind("blueprint:", 0) == 0) return open_->blueprint.find_source(selection_.source().substr(sizeof "blueprint:" - 1));
    const PaneSource* r = find_source(selection_.source());
    if (r && !r->blueprint_id.empty()) return open_->blueprint.find_source(r->blueprint_id);
    return nullptr;
}

// ---- sending ----------------------------------------------------------------------------

bool BuilderPane::refuse(Error e) {
    inputs_.set_error(std::move(e));
    return false;
}

// True, with error(), when no gesture may run now.
bool BuilderPane::blocked() {
    if (!port_->ready()) {
        refuse(Error(caliper_codes::kBuilderBusy, "A loader is running; the change waits until it is done.", ""));
        return true;
    }
    if (!open_) {
        update();
        if (!open_) {
            refuse(Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
            return true;
        }
    }
    if (draft_pending()) {
        refuse(Error(caliper_codes::kBuilderDraft, "The blueprint text has an unapplied edit.", "text"));
        return true;
    }
    return false;
}

PanePlan BuilderPane::simulate(std::vector<CommandInvocation> commands) const {
    return builder_plan::simulate(std::move(commands), open_ ? &open_->blueprint : nullptr, *port_);
}

bool BuilderPane::run_plan(PanePlan plan, const std::string& merge) {
    if (blocked()) return false;
    if (plan.refusal) return refuse(plan.refusal);
    if (plan.commands.empty()) return refuse(Error(caliper_codes::kBuilderNothing, "The gesture changes nothing.", ""));
    if (plan.after && open_ && *plan.after == open_->blueprint && !in_gesture()) {
        inputs_.set_error({});
        return true;   // nothing to change
    }
    const std::string group = gesture_.group();
    const std::string key = gesture_.merge_key(merge);
    if (inputs_.document_pending())
        return refuse(Error(caliper_codes::kCommandBusy, "The previous edit still awaits a reply."));
    for (auto& edit : plan.commands) {
        edit.origin = inputs_.origin();
        edit.group = group;
        if (plan.commands.size() == 1) edit.merge_key = key;
        inputs_.record_sent(edit);
    }
    plan.after.reset();
    auto reply = port_->submit_edits(plan.commands);
    inputs_.track(std::move(reply), true, std::move(plan));
    return finish_inputs();
}

void BuilderPane::finish_plan(const PanePlan& plan) {
    // A catalog row that the gesture added to the blueprint is selected as the
    // blueprint's source from now on.
    for (const auto& c : plan.commands) {
        if (c.name != "source.add" || !c.args.contains("catalog")) continue;
        const std::string catalog = c.args["catalog"].get<std::string>(), id = c.args["id"].get<std::string>();
        selection_.added(catalog, id);
    }
    if (!plan.focus_panel.empty()) focus_panel(plan.focus_panel);
    if (!plan.focus_source.empty()) focus_source(plan.focus_source);
}

// ---- making panels ----------------------------------------------------------------------

DropPlanner BuilderPane::drop_planner() const {
    return {open_ ? &open_->blueprint : nullptr, *port_, sources_, selection_, blueprint_shapes_};
}

const PanePlan& BuilderPane::primitive_plan(Primitive p) {
    return drop_.add(drop_planner(), p);
}

bool BuilderPane::add_primitive(Primitive p) {
    if (blocked()) return false;
    return run_plan(drop_planner().add(p));
}

bool BuilderPane::add_selected() {
    if (blocked()) return false;
    if (selection_.row().empty()) return refuse(Error(caliper_codes::kBuilderNoSource, "Select a source first.", ""));
    return run_plan(drop_planner().add(std::nullopt));
}

std::vector<PaneSlot> BuilderPane::drop_slots(const std::string& panel_id) const {
    return drop_planner().drop_slots(panel_id);
}

PanePlan BuilderPane::plan_drop(const DragPayload& payload, const DropHit& hit) {
    return drop_planner().plan_drop(payload, hit);
}

bool BuilderPane::drop(const DragPayload& payload, const DropHit& hit) {
    if (blocked()) return false;
    PanePlan plan = plan_drop(payload, hit);
    if (payload.kind == DragPayload::Kind::panel && plan.after && open_ && *plan.after == open_->blueprint) {
        inputs_.set_error({});
        return true;   // dropped where it was
    }
    return run_plan(std::move(plan));
}

// ---- the focused panel ------------------------------------------------------------------

BuilderProperties BuilderPane::properties() const { return {open_->blueprint, *port_}; }

bool BuilderPane::set_panel_id(const std::string& id) {
    if (blocked()) return false;
    const blueprint::Panel* p = panel();
    if (!p) return refuse(Error(caliper_codes::kPanelNotFound, "No panel is focused.", ""));
    if (id == p->id) return true;
    return run_plan(properties().rename_panel(p->id, id));
}

bool BuilderPane::set_title(const std::string& title) {
    if (blocked()) return false;
    const blueprint::Panel* p = panel();
    if (!p) return refuse(Error(caliper_codes::kPanelNotFound, "No panel is focused.", ""));
    const json value = title.empty() ? json(nullptr) : json(title);
    return run_plan(properties().panel_patch(p->id, {{"title", value}}), "title");
}

bool BuilderPane::set_closable(bool closable) {
    if (blocked()) return false;
    const blueprint::Panel* p = panel();
    if (!p) return refuse(Error(caliper_codes::kPanelNotFound, "No panel is focused.", ""));
    if (p->closable.value_or(true) == closable) return true;
    const json value = closable ? json(nullptr) : json(false);
    return run_plan(properties().panel_patch(p->id, {{"closable", value}}));
}

bool BuilderPane::layout_locked() const {
    return open_ && open_->blueprint.instrument.layout_locked.value_or(false);
}

bool BuilderPane::set_layout_locked(bool locked) {
    update();   // outside build mode the pane is not drawn, so read the open blueprint now
    if (blocked()) return false;
    if (locked == layout_locked()) return true;
    if (!build_) end_gesture();
    const cb::CommandOrigin before = inputs_.origin();
    inputs_.set_origin(build_ ? CommandOrigin::builder : CommandOrigin::ui);
    const bool ok = run_plan(properties().lock(locked));
    inputs_.set_origin(before);
    return ok;
}

bool BuilderPane::set_primitive(Primitive prim) {
    if (blocked()) return false;
    const blueprint::Panel* p = panel();
    if (!p) return refuse(Error(caliper_codes::kPanelNotFound, "No panel is focused.", ""));
    if (p->primitive == prim) return true;
    return run_plan(properties().primitive(*p, prim, blueprint_shapes_));
}

std::vector<PaneBindingRow> BuilderPane::binding_rows() const {
    return BuilderBindings::rows(panel());
}

const std::vector<PaneBindingChoice>& BuilderPane::binding_choices(const std::string& slot, size_t index) {
    return bindings_.choices(selection_.panel(), slot, index, panel(), open_ ? &open_->blueprint : nullptr,
                             blueprint_shapes_, *port_);
}

bool BuilderPane::set_binding(const std::string& slot, size_t index, const std::string& binding) {
    if (blocked()) return false;
    const blueprint::Panel* p = panel();
    if (!p) return refuse(Error(caliper_codes::kPanelNotFound, "No panel is focused.", ""));
    for (const auto& c : binding_choices(slot, index)) {
        if (c.binding != binding) continue;
        if (!c.fits) return refuse(Error(caliper_codes::kBlueprintSlotMismatch, c.message, "bind." + slot));
        break;
    }
    const auto value = BuilderBindings::value(*p, slot, index, binding);
    return run_plan(properties().panel_patch(p->id, {{"bind", {{slot, value}}}}));
}

bool BuilderPane::remove_binding(const std::string& slot, size_t index) { return set_binding(slot, index, ""); }

bool BuilderPane::set_option(const std::string& name, const json& value) {
    if (blocked()) return false;
    const blueprint::Panel* p = panel();
    if (!p) return refuse(Error(caliper_codes::kPanelNotFound, "No panel is focused.", ""));
    return run_plan(properties().panel_patch(p->id, {{"options", {{name, value}}}}), "option." + name);
}

// ---- the focused source -----------------------------------------------------------------

std::string BuilderPane::source_id() const {
    if (const blueprint::Source* s = blueprint_source()) return s->id;
    const PaneSource* r = find_source(selection_.source());
    if (!r) return {};
    if (const auto* pending = selection_.proposed_id(r->key)) return *pending;
    return pane_source_id(r->name, open_ ? open_->blueprint : blueprint::Blueprint{});
}

bool BuilderPane::set_source_id(const std::string& id) {
    if (const blueprint::Source* s = blueprint_source()) {
        if (blocked()) return false;
        if (s->id == id) return true;
        PanePlan plan = properties().rename_source(s->id, id);
        const std::string old = "blueprint:" + s->id;
        const bool ok = run_plan(std::move(plan));
        if (ok) selection_.renamed(old, id);
        return ok;
    }
    const PaneSource* r = find_source(selection_.source());
    if (!r) return refuse(Error(caliper_codes::kSourceNotFound, "No source is focused.", ""));
    if (!pane_valid_id(id)) {
        blueprint::Blueprint trial = open_ ? open_->blueprint : blueprint::Blueprint{};
        blueprint::Source probe;
        probe.id = id;
        probe.catalog = r->catalog;
        trial.sources.push_back(probe);
        const blueprint::ValidationReport rep = blueprint::validate(caliper_ui::luau_checks(), trial);
        for (const auto& d : rep.diagnostics)
            if (d.code == caliper_codes::kBlueprintBadId) return refuse(d.to_error());
        return refuse(Error(caliper_codes::kBlueprintBadId, "The id " + id + " is not an id.", ""));
    }
    if (open_ && open_->blueprint.find_source(id))
        return refuse(Error(caliper_codes::kSourceExists, "The blueprint already has a source " + id + "; choose another id.", ""));
    selection_.propose(r->key, id);
    drop_.clear_primitives();
    inputs_.set_error({});
    return true;
}

std::vector<PaneShape> BuilderPane::transform_shapes() {
    const auto* source = blueprint_source();
    return transforms_.shapes(open_ ? &open_->blueprint : nullptr, source,
                              source ? nullptr : find_source(selection_.source()), *port_);
}

bool BuilderPane::add_transform(blueprint::TransformOp op) {
    if (blocked()) return false;
    json t;
    switch (op) {
        case blueprint::TransformOp::slice: t = {{"op", "slice"}, {"axis", 0}, {"index", 0}}; break;
        case blueprint::TransformOp::reduce: t = {{"op", "reduce"}, {"axis", 0}, {"fn", "mean"}}; break;
        case blueprint::TransformOp::normalise: t = {{"op", "normalise"}, {"mode", "minmax"}}; break;
        // Properties shows these steps read-only; they come from source.add or source.patch.
        case blueprint::TransformOp::window:
        case blueprint::TransformOp::surface:
        case blueprint::TransformOp::path:
            return refuse(Error(caliper_codes::kBlueprintBadTransform,
                                std::string("The builder pane adds slice, reduce and normalise steps; a ") +
                                    blueprint::to_string(op) + " step comes from source.add or source.patch.",
                                ""));
    }
    if (const blueprint::Source* s = blueprint_source()) {
        const auto all = BuilderTransforms::append(*s, t);
        PanePlan plan = simulate({invocation("source.patch", {{"id", s->id}, {"patch", {{"transform", all}}}})});
        plan.focus_source = "blueprint:" + s->id;
        return run_plan(std::move(plan));
    }
    // A catalog source not in the blueprint: its first transform adds it.
    const PaneSource* r = find_source(selection_.source());
    if (!r || r->catalog.empty()) return refuse(Error(caliper_codes::kSourceNotFound, "No source is focused.", ""));
    const std::string id = source_id();
    PanePlan plan = simulate({invocation("source.add", {{"id", id}, {"catalog", r->catalog}, {"transform", json::array({t})}})});
    plan.focus_source = "blueprint:" + id;
    const std::string was = r->key;
    const bool ok = run_plan(std::move(plan));
    if (ok) selection_.replaced(was, id);
    return ok;
}

bool BuilderPane::set_transform(size_t index, const json& transform) {
    if (blocked()) return false;
    const blueprint::Source* s = blueprint_source();
    if (!s || index >= s->transforms.size()) return refuse(Error(caliper_codes::kSourceNotFound, "No transform there.", ""));
    const auto all = BuilderTransforms::replace(*s, index, transform);
    PanePlan plan = simulate({invocation("source.patch", {{"id", s->id}, {"patch", {{"transform", all}}}})});
    plan.focus_source = "blueprint:" + s->id;
    transforms_.clear_note();
    return run_plan(std::move(plan), "transform." + std::to_string(index));
}

std::vector<std::string> BuilderPane::transform_axes(size_t index) {
    return BuilderTransforms::axes(transform_shapes(), index);
}

std::vector<int64_t> BuilderPane::transform_axes_chosen(size_t index) {
    std::vector<int64_t> out;
    const blueprint::Source* s = blueprint_source();
    if (!s || index >= s->transforms.size() || s->transforms[index].axis.empty()) return out;
    return BuilderTransforms::chosen(s->transforms[index], (int64_t)transform_axes(index).size());
}

std::string BuilderPane::transform_index_range(size_t index) {
    const blueprint::Source* s = blueprint_source();
    if (!s || index >= s->transforms.size() || s->transforms[index].op != blueprint::TransformOp::slice ||
        s->transforms[index].axis.empty())
        return {};
    return BuilderTransforms::range(transform_shapes(), index, s->transforms[index].axis.front());
}

bool BuilderPane::set_slice_index(size_t index, int64_t value) {
    if (blocked()) return false;
    const blueprint::Source* s = blueprint_source();
    if (!s || index >= s->transforms.size() || s->transforms[index].op != blueprint::TransformOp::slice)
        return refuse(Error(caliper_codes::kSourceNotFound, "No slice there.", ""));
    return transforms_.set_index(s->transforms[index], transform_shapes(), index, value,
                                 [&](const json& edit) { return set_transform(index, edit); });
}

bool BuilderPane::set_transform_axis(size_t index, int64_t axis) {
    if (blocked()) return false;
    const blueprint::Source* s = blueprint_source();
    if (!s || index >= s->transforms.size()) return refuse(Error(caliper_codes::kSourceNotFound, "No transform there.", ""));
    return transforms_.set_axis(s->transforms[index], transform_shapes(), index, axis,
                                 [&](const json& edit) { return set_transform(index, edit); });
}

std::string BuilderPane::canvas_hint() const {
    if (!build_ || !open_ || !open_->blueprint.panels.empty()) return {};
    return "Drop a data file, or pick a source in Sources";
}

bool BuilderPane::remove_transform(size_t index) {
    if (blocked()) return false;
    const blueprint::Source* s = blueprint_source();
    if (!s || index >= s->transforms.size()) return refuse(Error(caliper_codes::kSourceNotFound, "No transform there.", ""));
    const auto all = BuilderTransforms::remove(*s, index);
    PanePlan plan = simulate({invocation("source.patch", {{"id", s->id}, {"patch", {{"transform", all.empty() ? json(nullptr) : all}}}})});
    plan.focus_source = "blueprint:" + s->id;
    return run_plan(std::move(plan));
}

bool BuilderPane::set_blueprint_title(const std::string& title) {
    if (blocked()) return false;
    return run_plan(properties().title(title), "blueprint.title");
}

bool BuilderPane::set_blueprint_description(const std::string& description) {
    if (blocked()) return false;
    return run_plan(properties().description(description), "blueprint.description");
}

bool BuilderPane::remove_panel(const std::string& id) {
    update();   // outside build mode the pane is not drawn, so read the open blueprint now
    if (blocked()) return false;
    if (!open_->blueprint.find_panel(id))
        return refuse(Error(caliper_codes::kBlueprintUnknownPanel, "The open blueprint has no panel " + id + ".", "id"));
    if (!build_) end_gesture();
    const cb::CommandOrigin before = inputs_.origin();
    inputs_.set_origin(build_ ? CommandOrigin::builder : CommandOrigin::ui);
    const bool ok = run_plan(properties().remove_panel(id));
    inputs_.set_origin(before);
    if (ok && selection_.panel() == id) selection_.focus_panel({});
    return ok;
}

bool BuilderPane::remove_focused() {
    if (blocked()) return false;
    if (const blueprint::Panel* p = panel()) return run_plan(properties().remove_panel(p->id));
    if (const blueprint::Source* s = blueprint_source()) {
        PanePlan plan = properties().remove_source(*s);
        if (plan.refusal) return refuse(plan.refusal);
        const bool ok = run_plan(std::move(plan));
        if (ok) clear_focus();
        return ok;
    }
    return refuse(Error(caliper_codes::kBuilderNothing, "Nothing is focused.", ""));
}

bool BuilderPane::set_ratio(const std::string& path, double ratio) {
    if (blocked()) return false;
    auto plan = properties().ratio(path, ratio);
    if (!plan) return true;
    if (plan->refusal) return refuse(plan->refusal);
    return run_plan(std::move(*plan), "ratio." + path);
}

// ---- the blueprint text ----------------------------------------------------------------------

void BuilderPane::set_editing(bool on) {
    if (on == editing()) return;
    draft_.start(on, open_ ? open_->text : std::string());
    end_gesture();
}

const std::string& BuilderPane::text() const {
    static const std::string none;
    if (editing()) return draft_.text();
    return open_ ? open_->text : none;
}

bool BuilderPane::set_draft(std::string text) {
    if (!editing()) set_editing(true);
    draft_.set_text(std::move(text));
    if (!port_->ready()) {
        draft_.defer();
        return refuse(Error(caliper_codes::kBuilderBusy, "A loader is running; the change waits until it is done.", ""));
    }
    const auto check = draft_.validate(port_->resolver());
    if (check.error) {
        inputs_.set_error(check.error);
        return false;
    }
    if (open_ && check.blueprint == open_->blueprint) {
        inputs_.set_error({});
        return true;   // the same blueprint, written another way
    }
    const bool own = in_gesture();
    if (!own) begin_gesture("text");
    PanePlan plan = simulate({invocation("blueprint.set_text", {{"text", draft_.text()}})});
    // A reply for an earlier edit must not replace a draft that the pane
    // could not submit.
    const std::string typed = draft_.text();
    const bool ok = run_plan(std::move(plan), "text");
    if (!own) end_gesture();
    draft_.set_text(typed);
    if (!ok) draft_.defer();
    return ok;
}

// ---- history and saving -----------------------------------------------------------------

bool BuilderPane::undo() { return move_history("history.undo"); }
bool BuilderPane::redo() { return move_history("history.redo"); }

bool BuilderPane::move_history(const char* name) {
    if (!port_->ready()) return refuse(Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    // The submitted future carries the end, and the session owns the claim in the meantime.
    if (port_->history_job_open()) return refuse(Error(caliper_codes::kBuilderBusy, "An undo or a redo is running.", ""));
    end_gesture();
    if (draft_pending()) set_editing(false);
    auto inv = invocation(name, json::object());
    inv.origin = inputs_.origin();
    return submit_input(std::move(inv), true);
}

bool BuilderPane::submit_input(CommandInvocation inv, bool changes_document) {
    // A reply can arrive during draw. Keep each click and key press behind that reply.
    inputs_.record_sent(inv);
    inputs_.track(port_->submit(std::move(inv)), changes_document);
    return finish_inputs();
}

bool BuilderPane::finish_inputs() {
    bool ok = true;
    while (auto reply = inputs_.take()) {
        const auto& result = reply->result;
        const bool changed = reply->changes_document;
        if (!result.ok) {
            if (changed) reread();
            ok = refuse(result.error);
            continue;
        }
        inputs_.set_error({});
        // Live values come from the run. Only a document edit replaces the editor text.
        if (!changed) continue;
        reread();
        if (reply->plan) finish_plan(*reply->plan);
        if (editing() && !draft_pending()) draft_.set_text(open_ ? open_->text : std::string());
    }
    return ok;
}

bool BuilderPane::can_undo() const { return port_->ready() && port_->can_undo(); }

bool BuilderPane::can_redo() const { return port_->ready() && port_->can_redo(); }

bool BuilderPane::save() {
    if (blocked()) return false;
    // A bundled original offers Save as Copy, and an instrument that was never
    // saved asks for its name (the seam gets "" for it); else the save is direct.
    const std::string id = open_->id.value_or("");
    const auto document_id = open_->document_id;
    if (save_.offer_copy(id, [this, document_id] {
            if (!blocked() && open_->document_id == document_id) save_current();
        })) return true;
    return save_current();
}

bool BuilderPane::save_current() {
    if (save_.pending()) return refuse(Error(caliper_codes::kBuilderBusy, "A save is running.", ""));
    json args = json::object();
    // The open blueprint's own instrument is saved over; a new one is written new.
    if (open_->path) args["overwrite"] = true;
    args["document_id"] = open_->document_id;
    auto inv = invocation("instrument.save", args);
    inputs_.record_sent(inv);
    save_.start(port_->submit(std::move(inv)));
    inputs_.set_error({});
    return true;
}

// ---- files ------------------------------------------------------------------------------

bool BuilderPane::drop_files(const std::vector<std::string>& paths) {
    if (paths.empty()) return refuse(Error(caliper_codes::kBuilderNothing, "No files.", ""));
    if (importing()) return refuse(Error(caliper_codes::kBuilderBusy, "An import is running.", ""));
    CommandInvocation inv = invocation("data.import", {{"paths", paths}, {"run", true}});
    inv.origin = CommandOrigin::ui;  // The person chose the files in the window.
    inv.group = next_group();
    import_->clear_refusals();
    inputs_.record_sent(inv);
    import_->start(port_->submit(std::move(inv)));
    inputs_.set_error({});
    return true;
}

// Graph Edits

BuilderGraph BuilderPane::graph_edits() const {
    return {open_->blueprint, piece_list_.pieces(), *port_, sources(), selection_.panel()};
}

bool BuilderPane::run_graph_plan(GraphEdit edit, const std::string& merge) {
    if (blocked()) return false;
    auto& plan = edit.plan;
    if (plan.refusal) return refuse(plan.refusal);
    PanePlan pp = simulate(std::move(plan.commands));
    pp.focus_panel = std::move(plan.focus_panel);
    pp.focus_source = std::move(plan.focus_source);
    const bool ok = run_plan(std::move(pp), merge);
    if (auto* graph = graph_view(); ok && graph) {
        if (!plan.select_node.empty()) graph->request_node(plan.select_node);
        if (edit.view == GraphEdit::View::clear_selection) graph->request_clear();
        if (edit.view == GraphEdit::View::reset) graph->reset_view();
    }
    return ok;
}

bool BuilderPane::graph_connect(const std::string& from_node, const std::string& from_port, const std::string& to_node,
                                const std::string& to_port) {
    if (blocked()) return false;
    return run_graph_plan(graph_edits().connect(from_node, from_port, to_node, to_port));
}

bool BuilderPane::graph_disconnect(const GraphEdge& edge) {
    if (blocked()) return false;
    return run_graph_plan(graph_edits().disconnect(edge));
}

bool BuilderPane::graph_disconnect(const std::string& from_node, const std::string& from_port,
                                   const std::string& to_node, const std::string& to_port) {
    if (blocked()) return false;
    auto edit = graph_edits().disconnect(from_node, from_port, to_node, to_port);
    if (edit) return run_graph_plan(std::move(*edit));
    return refuse(cb::Error(caliper_codes::kBuilderNoTarget, "No matching wire found to disconnect.", ""));
}

bool BuilderPane::graph_add_node(const NodeAddRequest& req) {
    if (blocked()) return false;
    return run_graph_plan(graph_edits().add_node(req));
}

bool BuilderPane::graph_delete_nodes(const std::vector<std::string>& node_keys) {
    if (blocked()) return false;
    return run_graph_plan(graph_edits().delete_nodes(node_keys));
}

bool BuilderPane::graph_delete_selection() {
    if (blocked()) return false;
    auto* graph = graph_view();
    if (!graph) return false;
    auto edit = graph_edits().delete_selection(graph->selection());
    return edit && run_graph_plan(std::move(*edit));
}

bool BuilderPane::graph_commit_positions(const std::map<std::string, std::pair<double, double>>& positions) {
    if (blocked()) return false;
    NodeEditPlan plan = plan_commit_node_positions(open_->blueprint, positions);
    if (plan.refusal) {
        if (plan.refusal.code == caliper_codes::kBuilderNothing) {
            inputs_.set_error({});
            return true;
        }
        return refuse(plan.refusal);
    }
    const bool own = !in_gesture();
    if (own) begin_gesture("graph.move");
    const bool ok = run_graph_plan({std::move(plan)}, "pos");
    if (own) end_gesture();
    return ok;
}

bool BuilderPane::graph_auto_layout() {
    if (blocked()) return false;
    return run_graph_plan({plan_auto_layout(open_->blueprint), GraphEdit::View::reset});
}

bool BuilderPane::graph_set_live_state(const std::string& state_id, const nlohmann::json& value) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    return submit_input(GraphLiveCommand::state(state_id, value).command);
}

bool BuilderPane::graph_set_live_control(const std::string& control_id, const nlohmann::json& value) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    return submit_input(GraphLiveCommand::control(control_id, value).command);
}

bool BuilderPane::graph_trigger_live_control(const std::string& control_id) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    auto request = GraphLiveCommand::trigger(open_->blueprint, control_id, *port_);
    if (request.refusal) return refuse(std::move(request.refusal));
    return submit_input(std::move(request.command));
}

// Piece Commands

bool BuilderPane::run_piece_command(const char* name, json args) {
    if (blocked() || piece_commands_.pending()) return false;
    caliper_builder::CommandInvocation command;
    command.name = name;
    command.args = std::move(args);
    command.origin = inputs_.origin();
    if (command.name == "piece.remove") command.group = next_group();
    inputs_.record_sent(command);
    inputs_.set_error({});
    piece_commands_.submit(*port_, std::move(command));
    if (!finish_piece_command()) return piece_commands_.pending();
    update();
    return true;
}

bool BuilderPane::show_piece_source(const json& pin) {
    return run_piece_command("piece.show", pin);
}

bool BuilderPane::fork_piece(json pin, const std::string& name) {
    pin["as"] = name;
    return run_piece_command("piece.copy", std::move(pin));
}

bool BuilderPane::new_piece_version(const json& pin, json piece) {
    piece["name"] = pin.at("name");
    piece.erase("hash");
    piece.erase("version");
    return run_piece_command("piece.update", {{"piece", std::move(piece)}, {"base_version", pin.at("version")}});
}

bool BuilderPane::remove_piece(const json& pin) {
    return run_piece_command("piece.remove", pin);
}

bool BuilderPane::finish_piece_command() {
    auto reply = piece_commands_.finish();
    if (!reply) return false;
    if (!reply->ok) return refuse(std::move(reply->error));
    if (piece_commands_.reading()) piece_dialog_.set_source(std::move(reply->result().at("piece")));
    else piece_list_.invalidate();
    return true;
}

void BuilderPane::draw_piece_actions() {
    const auto item = [this](const std::string& name) { piece_item(name); };
    const auto action = piece_dialog_draw::menu(piece_dialog_, item);
    bool chosen = action.has_value();
    if (action) {
        piece_dialog_.choose(*action);
        piece_commands_.clear_change();
        if (piece_dialog_.action() == PieceAction::source || piece_dialog_.action() == PieceAction::version) {
            show_piece_source(piece_dialog_.pin());
            chosen = false;
        } else if (piece_dialog_.action() == PieceAction::fork) {
            piece_dialog_.propose_fork();
        }
    }
    if (piece_commands_.take_source()) {
        piece_dialog_.prepare_manifest();
        chosen = true;
    }
    if (chosen) inputs_.set_error({});
    const auto confirm = [this] {
        const auto& pin = piece_dialog_.pin();
        switch (piece_dialog_.action()) {
            case PieceAction::fork: fork_piece(pin, piece_dialog_.fork_name().data()); break;
            case PieceAction::remove: remove_piece(pin); break;
            case PieceAction::version: new_piece_version(pin, piece_dialog_.source()); break;
            case PieceAction::source: break;
        }
    };
    if (piece_dialog_draw::draw(piece_dialog_, chosen, piece_commands_.pending(), item, confirm))
        piece_dialog_draw::finish(piece_dialog_.action(), error(), piece_commands_.changed(), item);
}

// Pane Layout and Input

BuilderPaneLayout BuilderPane::layout(const ImRect& area, float text_scale) const {
    return view_.layout({sr(area), build_, text_open_}, text_scale);
}

void BuilderPane::set_chat(bool open, std::function<void(const BlueprintRect&)> draw) {
    view_.set_chat(open, std::move(draw));
}

// ---- the page bar and the keys ------------------------------------------------------------

float BuilderPane::compact_bar_width() {
    return builder_page_bar::compact_width();
}

void BuilderPane::clear_page_bar_items() {
    if (draw_) draw_->items.clear_bar();
}

void BuilderPane::page_bar(float max_width, bool in_popup) {
    if (!draw_) draw_ = std::make_unique<Draw>();
    update();
    clear_page_bar_items();
    const builder_page_bar::Input input{build_, layout_locked(), open_.has_value(), text_open_,
                                        build_ && can_undo(), build_ && can_redo()};
    builder_page_bar::draw(input, max_width, in_popup, draw_->items, [this](const std::string& name) {
        if (name == "bar:build") set_build_mode(!build_);
        else if (name == "bar:lock") set_layout_locked(!layout_locked());
        else if (name == "bar:text") set_text_open(!text_open_);
        else if (name == "bar:undo") undo();
        else if (name == "bar:redo") redo();
        else if (name == "bar:save") save();
    });
}

std::optional<caliper_ui::StatusItem> BuilderPane::error_status_item() const {
    return builder_page_bar::status(build_, error());
}

bool BuilderPane::keys(bool escape) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool typing = io.WantTextInput;
    if (!build_) {
        // The dashboard page: undo and redo, so a panel removed there comes back.
        if (!typing && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) redo();
        else if (!typing && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) undo();
        return false;
    }
    if (!typing && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) redo();
    else if (!typing && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) undo();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) save();
    if (!typing && !graph_mode() && !selection_.panel().empty() &&
        (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
        remove_focused();
    if (!typing && graph_mode() &&
        (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
        graph_delete_selection();
    if (!escape) return false;
    if (canvas_input_.cancel()) return true;
    if (editing()) {
        set_editing(false);
        return true;
    }
    if (!selection_.source().empty()) {
        selection_.focus_source({});
        return true;
    }
    return false;   // the page gives up a panel's focus, then goes Home
}

// ---- the canvas -----------------------------------------------------------------------------

namespace {

// The rectangle where a plan's panel lands: the layout of the blueprint it
// makes, laid out on the canvas.
bool landing_rect(const PanePlan& plan, const BlueprintRect& canvas, const BuilderPaneMetrics&, float scale, BlueprintRect* out) {
    if (!plan.after || plan.placed.empty()) return false;
    const auto root = cb::effective_layout(*plan.after);
    if (!root) return false;
    const BlueprintLayout l = compute_blueprint_layout(*root, *plan.after, canvas, BlueprintLayoutMetrics::for_text_scale(scale));
    const BlueprintLayoutPanel* p = l.find(plan.placed);
    if (!p) return false;
    *out = p->rect;
    return true;
}

std::string payload_label(const BuilderPane& pane, const DragPayload& d) {
    switch (d.kind) {
        case DragPayload::Kind::source: {
            const PaneSource* r = pane.find_source(d.source);
            return r ? r->name : d.source;
        }
        case DragPayload::Kind::column: {
            const PaneSource* r = pane.find_source(d.source);
            return (r ? r->name : d.source) + "." + d.column;
        }
        case DragPayload::Kind::primitive: return pane_primitive_noun(d.primitive);
        case DragPayload::Kind::panel: return d.panel;
        case DragPayload::Kind::none: break;
    }
    return {};
}

}  // namespace

void BuilderPane::draw(const ImRect& area, BlueprintRuntime& runtime, const BlueprintLook& look, std::string* focus,
                       PageCapture* capture) {
    if (focus && *focus != selection_.page_focus()) focus_panel(*focus);   // the page changed it
    draw_body(area, runtime, look, capture);
    if (focus) *focus = selection_.sync_page();
}

void BuilderPane::draw_body(const ImRect& area, BlueprintRuntime& runtime, const BlueprintLook& look,
                            PageCapture* capture) {
    if (!draw_) draw_ = std::make_unique<Draw>();
    Draw& d = *draw_;
    d.frame.begin(look);
    d.items.clear_body();
    update();
    if (open_) drop_.refresh(open_->text);
    if (open_) runtime.set_blueprint(open_->blueprint);
    // An empty canvas says how to start in build mode (canvas_hint()).
    runtime.set_empty_hint(canvas_hint());
    if (!build_) {
        PageCapture::Scope content(capture);
        runtime.draw(area, look);
        return;
    }
    const BuilderPaneLayout L = layout(area, look.text_scale);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (const auto& r : L.rules) dl->AddRectFilled(v2(r.x, r.y), v2(r.right(), r.bottom()), look.rule);
    BlueprintRect canvas = L.canvas;
    const bool graph_enabled = node_editor_enabled();
    if (graph_enabled) {
        const auto bar = d.graph.bar(L.canvas, look, graph_mode(), open_ ? &*open_ : nullptr,
                                     piece_list_.pieces(), piece_list_.revision(), *port_, d.items);
        if (bar.set_graph_mode) set_graph_mode(bar.next_graph_mode);
        if (bar.reset_view) d.graph.reset_view();
        if (bar.open_add_menu) d.graph.open_add(d.items);
        if (bar.auto_layout) graph_auto_layout();
        canvas = bar.body;
    }
    const float strip = blueprint_panel_strip_height(look, true, 1000.0f);
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    if (graph_mode()) {
        canvas_input_.clear_claims();
        d.item("canvas", rr(canvas));
        PageCapture::Scope content(capture);
        draw_graph(canvas);
    } else {
    // ---- the canvas: the runtime's own drawing; the page's controls over
    // its panels claim their rectangles while it draws (claim_canvas()).
    canvas_input_.clear_claims();
    {
        PageCapture::Scope content(capture);
        runtime.draw(rr(canvas), look);
    }
    const BlueprintLayout& lay = runtime.layout();
    for (const auto& p : lay.panels) {
        if (caliper_ui::ControlPress::take(d.item("panel:" + p.id, rr(p.rect)))) focus_panel(p.id);
        if (!p.tab) d.item("header:" + p.id, ImRect(v2(p.rect.x, p.rect.y), v2(p.rect.right(), p.rect.y + strip)));
    }
    for (const auto& s : lay.splits)
        if (s.children == 2) d.item("divider:" + s.path, rr(s.divider));
    d.item("canvas", rr(canvas));
    // Focus follows a panel that went away.
    if (!selection_.panel().empty() && !lay.find(selection_.panel())) {
        if (!open_ || !open_->blueprint.find_panel(selection_.panel())) selection_.focus_panel({});
    }

    // ---- the canvas's input: focus, a strip's drag, a divider's drag.
    const auto [grip, header] = canvas_input_.update(
        lay, canvas, d.frame.metrics(), mouse.x, mouse.y, strip, look.text_scale, layout_locked(),
        {[this](const std::string& id) { focus_panel(id); },
         [this](const std::string& key) { begin_gesture(key); },
         [this] { end_gesture(); },
         [this](const std::string& path, double ratio) { set_ratio(path, ratio); },
         [this](const std::string& id) { return (int)drop_slots(id).size(); },
         [this](const DragPayload& payload, const DropHit& hit) { drop(payload, hit); }});

    // ---- the canvas's overlays, above the panels: the strip under the
    // pointer, the divider, where a drop lands.
    ImGui::SetCursorScreenPos(v2(canvas.x, canvas.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, v2(0, 0));
    if (ImGui::BeginChild("##builder.overlay", v2(std::max(1.0f, canvas.w), std::max(1.0f, canvas.h)), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                              ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings)) {
        ImDrawList* ol = ImGui::GetWindowDrawList();
        const float s = look.text_scale;
        // The focused panel's frame.
        if (const BlueprintLayoutPanel* fp = selection_.panel().empty() ? nullptr : lay.find(selection_.panel()))
            ol->AddRect(v2(fp->rect.x, fp->rect.y), v2(fp->rect.right(), fp->rect.bottom()), look.accent, 0.0f, 0, 1.0f);
        // A strip that can be dragged, under the pointer.
        if (!header.empty() && dragging().kind == DragPayload::Kind::none && !canvas_input_.dividing()) {
            if (const BlueprintLayoutPanel* hp = lay.find(header))
                ol->AddRectFilled(v2(hp->rect.x, hp->rect.y + strip - 1.0f), v2(hp->rect.right(), hp->rect.y + strip),
                                  look.secondary);
        }
        // The divider under the pointer or being dragged, with its ratio.
        const BlueprintLayoutSplit* shown = grip;
        if (canvas_input_.dividing())
            for (const auto& x : lay.splits)
                if (x.path == canvas_input_.divider()) shown = &x;
        if (shown) {
            // The divider, three pixels wide while it is held or under the
            // pointer, and the ratio beside the pointer on the first child's
            // side, clear of the strips.
            const BlueprintRect g = shown->divider;
            const float grow = 1.0f;
            ol->AddRectFilled(v2(g.x - (shown->horizontal ? grow : 0.0f), g.y - (shown->horizontal ? 0.0f : grow)),
                              v2(g.right() + (shown->horizontal ? grow : 0.0f), g.bottom() + (shown->horizontal ? 0.0f : grow)),
                              look.accent);
            if (canvas_input_.dividing()) {
                char buf[16];
                std::snprintf(buf, sizeof buf, "%.2f", canvas_input_.ratio());
                const ImVec2 ts = extent(look.mono, look.mono_size, buf);
                const float pad = std::round(5.0f * s);
                const ImVec2 p = shown->horizontal ? v2(g.x - pad * 3.0f - ts.x, std::round(mouse.y - ts.y * 0.5f))
                                                   : v2(std::round(mouse.x + pad * 3.0f), g.y - pad * 3.0f - ts.y);
                const ImRect box(v2(p.x - pad, p.y - pad * 0.5f), v2(p.x + ts.x + pad, p.y + ts.y + pad * 0.5f));
                ol->AddRectFilled(box.Min, box.Max, look.deep);
                ol->AddRect(box.Min, box.Max, look.accent, 0.0f, 0, 1.0f);
                put(ol, look.mono, look.mono_size, p, look.text, buf);
                d.item("ratio", box);
            }
        }
        // Where a drop lands.
        if (dragging().kind != DragPayload::Kind::none && drop_hit().zone != DropZone::none) {
            const bool source = dragging().kind == DragPayload::Kind::source || dragging().kind == DragPayload::Kind::column;
            const PanePlan& plan = drop_.preview(drop_planner(), dragging(), drop_hit());
            // A source over a panel: its slots as rows, the ones it fits in
            // parchment, the hovered one outlined.
            if (source && !drop_hit().panel.empty() && (drop_hit().zone == DropZone::slot || drop_hit().zone == DropZone::centre ||
                                                   drop_hit().zone == DropZone::edge)) {
                const BlueprintLayoutPanel* hp = lay.find(drop_hit().panel);
                const std::vector<PaneSlot> slots = drop_slots(drop_hit().panel);
                if (hp) {
                    const std::vector<BlueprintRect> rows = drop_slot_rows(hp->rect, hp->tab ? 0.0f : strip, (int)slots.size(), d.frame.metrics());
                    for (size_t i = 0; i < rows.size(); ++i) {
                        DropHit sh = drop_hit();
                        sh.zone = DropZone::slot;
                        sh.slot = (int)i;
                        const bool fits = !drop_.preview(drop_planner(), dragging(), sh).refusal;
                        const bool on = drop_hit().zone == DropZone::slot && drop_hit().slot == (int)i;
                        const ImRect r = rr(rows[i]);
                        d.item("slot:" + std::string(slots[i].name), r);
                        ol->AddRectFilled(r.Min, r.Max, on && fits ? look.plate_hover : look.deep);
                        ol->AddRect(r.Min, r.Max, on ? (fits ? look.accent : look.secondary) : look.rule, 0.0f, 0, 1.0f);
                        const float pad = std::round(10.0f * s);
                        const float ty = r.Min.y + (r.GetHeight() - d.frame.mono_h()) * 0.5f;
                        put(ol, look.mono, look.mono_size, v2(r.Min.x + pad, ty), fits ? look.text : look.faint, slots[i].name);
                        if (slots[i].required) {
                            const float w = extent(look.mono, look.mono_size, slots[i].name).x;
                            put(ol, look.mono, look.mono_size, v2(r.Min.x + pad + w + 2.0f, ty), look.faint, "*");
                        }
                    }
                }
            }
            BlueprintRect land;
            if (drop_hit().zone == DropZone::slot) {
                // The slot row is the target; nothing moves.
            } else if (landing_rect(plan, canvas, d.frame.metrics(), look.text_scale, &land)) {
                const ImRect r = rr(land);
                if (!plan.refusal) ol->AddRectFilled(r.Min, r.Max, sternbild::with_alpha(look.accent, 34));
                ol->AddRect(v2(r.Min.x + 1.0f, r.Min.y + 1.0f), v2(r.Max.x - 1.0f, r.Max.y - 1.0f),
                            plan.refusal ? look.secondary : look.accent, 0.0f, 0, 2.0f);
                d.item("landing", r);
            } else if (drop_hit().zone == DropZone::empty) {
                const ImRect r = rr(canvas);
                ol->AddRect(v2(r.Min.x + 1.0f, r.Min.y + 1.0f), v2(r.Max.x - 1.0f, r.Max.y - 1.0f),
                            plan.refusal ? look.secondary : look.accent, 0.0f, 0, 2.0f);
                d.item("landing", r);
            }
            if (plan.refusal && !plan.refusal.message.empty() && drop_hit().zone != DropZone::slot)
                ImGui::SetTooltip("%s", plan.refusal.message.c_str());
            if (drop_hit().zone == DropZone::slot) {
                const auto* slot = drop_.find(dragging(), drop_hit());
                if (slot && slot->refusal) ImGui::SetTooltip("%s", slot->refusal.message.c_str());
            }
        }
        // An empty canvas shows the runtime's own state, "No panels", with
        // how to start under it (canvas_hint()).
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    }

    // ---- the columns and the strip.
    if (L.left) {
        const BuilderPalette::Actions actions{
            [this](std::optional<Primitive> p) -> const PanePlan& { return drop_.add(drop_planner(), p); },
            [this](std::optional<Primitive> p) { if (p) add_primitive(*p); else add_selected(); },
            [this](const std::string& key, const std::string& column) { select(key, column); },
            [this](DragPayload payload, float x, float y) { canvas_input_.press(std::move(payload), x, y); },
            [this](const std::string& text) { set_filter(text); },
            [this](const std::string& key) { toggle_expanded(key); },
            [this](bool all) { set_show_all_runs(all); },
            [this](const json& pin) { piece_dialog_.select(pin); },
            [this] { draw_piece_actions(); },
            [this] { open_file_prompt(); },
            [this](const std::string& key, float x, float w) { inspector_.widget_under(key, x, w); }};
        const BuilderPalette palette{*this, inspector_.hooks(), piece_list_.pieces(), piece_commands_, canvas_input_,
                                     d.frame.look(), d.frame.metrics(), d.items, d.fields, actions};
        palette.draw_sources(L.sources, piece_list_.pending());
        palette.draw_primitives(L.primitives);
    }
    if (L.right)
        inspector_.draw(L.properties, *this, runtime, d.frame.look(), d.frame.metrics(), d.items, d.fields, blueprint_shapes_);
    if (L.chat && view_.has_chat_draw()) {
        d.item("chat", rr(L.chat_rect));
        view_.draw_chat(L.chat_rect);
    }
    if (L.strip) {
        const BuilderTextStrip strip_view{draft_, open_, d.frame.look(), d.frame.metrics(), d.items, d.fields};
        strip_view.draw(L.strip_rect, {
            [this](bool on) { set_editing(on); },
            [this] { begin_gesture("text"); },
            [this](const std::string& value) { set_draft(value); },
            [this] { end_gesture(); },
            [this]() -> const std::string& { return text(); },
            [this] { draft_.follow(-1); }});
    }

    // ---- what is dragged, by the pointer.
    if (dragging().kind != DragPayload::Kind::none) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const std::string label = payload_label(*this, dragging());
        const float s = look.text_scale, pad = std::round(6.0f * s);
        const ImVec2 ts = extent(look.mono, look.mono_size, label);
        const ImVec2 p(std::round(mouse.x + 14.0f * s), std::round(mouse.y + 10.0f * s));
        fg->AddRectFilled(p, v2(p.x + ts.x + 2.0f * pad, p.y + ts.y + pad), look.plate);
        fg->AddRect(p, v2(p.x + ts.x + 2.0f * pad, p.y + ts.y + pad), look.accent, 0.0f, 0, 1.0f);
        put(fg, look.mono, look.mono_size, v2(p.x + pad, p.y + pad * 0.5f), look.text, label);
    }
}

void BuilderPane::draw_graph(const BlueprintRect& rect) {
    Draw& d = *draw_;
    NodeEditorCallbacks cb;
    cb.focus_panel = [this](const std::string& id) { focus_panel(id); };
    cb.focus_source = [this](const std::string& key) { select(key); };
    cb.clear_focus = [this]() { clear_focus(); };
    cb.connect_pins = [this](const std::string& fn, const std::string& fp, const std::string& tn,
                             const std::string& tp) { return graph_connect(fn, fp, tn, tp); };
    cb.disconnect_edge = [this](const GraphEdge& edge) { return graph_disconnect(edge); };
    cb.delete_nodes = [this](const std::vector<std::string>& keys) { return graph_delete_nodes(keys); };
    cb.commit_positions = [this](const std::map<std::string, std::pair<double, double>>& pos) {
        return graph_commit_positions(pos);
    };
    cb.add_node = [this](const NodeAddRequest& req) { return graph_add_node(req); };
    cb.set_live_state = [this](const std::string& state_id, const nlohmann::json& value) {
        return graph_set_live_state(state_id, value);
    };
    cb.set_live_control = [this](const std::string& control_id, const nlohmann::json& value) {
        return graph_set_live_control(control_id, value);
    };
    cb.trigger_live_control = [this](const std::string& control_id) {
        return graph_trigger_live_control(control_id);
    };
    for (const auto& r : sources()) {
        if (r.group != PaneSource::Group::blueprint && r.group != PaneSource::Group::piece && !r.catalog.empty()) {
            cb.catalog_ids.push_back(r.catalog);
        }
    }
    d.graph.draw(rect, d.frame.look(), open_ ? &*open_ : nullptr, piece_list_.pieces(), piece_list_.revision(), selection_, cb, d.items);
}

BuilderGraphView* BuilderPane::graph_view() {
    return draw_ ? &draw_->graph : nullptr;
}

}  // namespace caliper_host
