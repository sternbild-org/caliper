// The replay matches changes in linked inputs to the panels and areas that read them.
#include "runtime/blueprint_runtime/blueprint_link_deps.h"

#include "core/blueprint/control.h"
#include "core/session/piece_commands.h"
#include "runtime/blueprint_runtime/blueprint_prepare.h"
#include "runtime/blueprint_runtime/blueprint_source_diagnosis.h"

#include <nlohmann/json.hpp>

#include <variant>

namespace caliper_host {
namespace blueprint = caliper_builder::blueprint;

namespace {

bool same_cursor_state(const caliper_builder::CursorState& a, const caliper_builder::CursorState& b) {
    return a.step == b.step && a.first == b.first && a.latest == b.latest && a.live == b.live &&
           a.playing == b.playing && a.speed == b.speed;
}

void add_ref_dep(PanelLinkDeps& deps, const blueprint::Reference& ref, const blueprint::Blueprint& bp) {
    using K = caliper_builder::InputKey::Kind;
    switch (ref.kind) {
        case blueprint::Reference::Kind::state:
            if (ref.target == blueprint::kCursorState) {
                deps.reads_cursor = true;
                deps.inputs.insert({K::cursor, ""});
            } else {
                deps.inputs.insert({K::state, ref.target});
            }
            break;
        case blueprint::Reference::Kind::control:
            deps.inputs.insert({K::control, ref.target});
            if (const blueprint::Control* c = bp.find_control(ref.target)) {
                if (const auto target = blueprint::parse_control_target(c->bind);
                    target && target->kind == blueprint::ControlTarget::Kind::state) {
                    deps.inputs.insert({K::state, target->name});
                }
            }
            break;
        case blueprint::Reference::Kind::selection:
            deps.inputs.insert({K::selection, ref.target});
            break;
    }
}

void add_source_deps(PanelLinkDeps& deps, const blueprint::Blueprint& bp, const std::string& source_id) {
    using K = caliper_builder::InputKey::Kind;
    std::string cur = source_id;
    const std::size_t max_hops = bp.sources.size() + 1;
    for (std::size_t hop = 0; hop < max_hops; ++hop) {
        const blueprint::Source* src = bp.find_source(cur);
        if (!src) return;
        if (src->history && *src->history > 0) {
            deps.reads_cursor = true;
            deps.inputs.insert({K::cursor, ""});
        }
        for (const blueprint::Transform& t : src->transforms) {
            if (t.op == blueprint::TransformOp::window) {
                deps.reads_cursor = true;
                deps.inputs.insert({K::cursor, ""});
            }
            for (const auto& [k, ref] : t.references) add_ref_dep(deps, ref, bp);
        }
        if (!src->from) return;
        cur = *src->from;
    }
}

void add_bound_text_deps(PanelLinkDeps& deps, const blueprint::BoundText& bt, const blueprint::Blueprint& bp) {
    for (const auto& [fname, spec] : bt.fields) {
        if (const auto* r = std::get_if<blueprint::Reference>(&spec)) {
            add_ref_dep(deps, *r, bp);
        } else if (const auto* s = std::get_if<std::string>(&spec)) {
            add_source_deps(deps, bp, binding_root_source(*s));
        }
    }
}

void walk_json_refs(PanelLinkDeps& deps, const nlohmann::json& j, const blueprint::Blueprint& bp, int depth = 0) {
    if (depth > 16 || j.is_null()) return;
    if (j.is_object()) {
        if (const auto r = blueprint::parse_reference(j)) {
            add_ref_dep(deps, *r, bp);
            return;
        }
        for (auto it = j.begin(); it != j.end(); ++it) {
            walk_json_refs(deps, it.value(), bp, depth + 1);
        }
    } else if (j.is_array()) {
        for (const auto& el : j) walk_json_refs(deps, el, bp, depth + 1);
    }
}

}  // namespace

std::set<caliper_builder::InputKey> diff_mutated_inputs(
    const std::map<caliper_builder::InputKey, std::uint64_t>& before_ver,
    const std::map<caliper_builder::InputKey, std::uint64_t>& after_ver,
    const caliper_builder::CursorState& before_cur,
    const caliper_builder::CursorState& after_cur) {
    std::set<caliper_builder::InputKey> out;
    for (const auto& [k, v] : after_ver) {
        const auto it = before_ver.find(k);
        if (it == before_ver.end() || it->second != v) out.insert(k);
    }
    if (!same_cursor_state(before_cur, after_cur)) {
        out.insert(caliper_builder::InputKey{caliper_builder::InputKey::Kind::cursor, ""});
    }
    return out;
}

std::string format_mutated_keys(const std::set<caliper_builder::InputKey>& keys,
                                const std::set<std::string>& spaces) {
    std::string out;
    for (const caliper_builder::InputKey& k : keys) {
        if (!out.empty()) out += ", ";
        switch (k.kind) {
            case caliper_builder::InputKey::Kind::state: out += "state." + k.id; break;
            case caliper_builder::InputKey::Kind::control: out += "control." + k.id; break;
            case caliper_builder::InputKey::Kind::selection: out += "selection." + k.id; break;
            case caliper_builder::InputKey::Kind::cursor: out += "cursor"; break;
            case caliper_builder::InputKey::Kind::source: out += "source." + k.id; break;
        }
    }
    for (const std::string& sp : spaces) {
        if (!out.empty()) out += ", ";
        out += "key_space." + sp;
    }
    return out;
}

std::map<std::string, PanelLinkDeps> collect_panel_link_deps(const blueprint::Blueprint& bp,
                                                             const std::string& workspace,
                                                             std::map<std::string, std::map<std::string, caliper_ui::UiLinkReads>>& area_reads) {
    using K = caliper_builder::InputKey::Kind;
    std::map<std::string, PanelLinkDeps> out;
    for (const blueprint::Panel& panel : bp.panels) {
        PanelLinkDeps& deps = out[panel.id];
        for (const auto& [slot, sv] : panel.bind) {
            if (sv.reference) add_ref_dep(deps, *sv.reference, bp);
            for (const std::string& b : sv.bindings) {
                add_source_deps(deps, bp, binding_root_source(b));
            }
        }
        for (const auto& [k, ref] : panel.options.references) add_ref_dep(deps, ref, bp);
        if (panel.options.bound_text) add_bound_text_deps(deps, *panel.options.bound_text, bp);
        for (const blueprint::Entity& ent : panel.entities) {
            if (ent.source) {
                add_source_deps(deps, bp, *ent.source);
                const std::string rsrc = blueprint_root_source_id(bp, *ent.source);
                deps.hover_key_spaces.insert(rsrc);
                deps.selection_key_spaces.insert(rsrc);
            }
            for (const auto& [slot, val] : ent.slots) {
                if (const auto* r = std::get_if<blueprint::Reference>(&val)) {
                    add_ref_dep(deps, *r, bp);
                } else if (const auto* b = std::get_if<std::string>(&val)) {
                    const std::string root_src = binding_root_source(*b);
                    add_source_deps(deps, bp, root_src);
                    if (!root_src.empty()) {
                        const std::string rsrc = blueprint_root_source_id(bp, root_src);
                        deps.hover_key_spaces.insert(rsrc);
                        deps.selection_key_spaces.insert(rsrc);
                    }
                }
            }
            walk_json_refs(deps, ent.options, bp);
        }
        for (const blueprint::Annotation& ann : panel.annotations) {
            walk_json_refs(deps, ann.value, bp);
            walk_json_refs(deps, ann.range, bp);
            walk_json_refs(deps, ann.at, bp);
            if (ann.text) add_bound_text_deps(deps, *ann.text, bp);
        }
    }
    for (const blueprint::Program& prog : bp.programs) {
        std::string target_panel;
        if (prog.panel && !prog.panel->empty()) {
            target_panel = *prog.panel;
        } else if (prog.output.kind == blueprint::OutputKind::geometry && !prog.output.panel.empty()) {
            target_panel = prog.output.panel;
        }
        if (target_panel.empty()) continue;
        PanelLinkDeps& deps = out[target_panel];
        for (const auto& [pname, val] : prog.params) {
            if (const auto* r = std::get_if<blueprint::Reference>(&val)) {
                add_ref_dep(deps, *r, bp);
            }
        }
        if (prog.piece) {
            const caliper_builder::FoundPiece fp =
                caliper_builder::resolve_pin(caliper_builder::PieceLibrary::builtin(), workspace, bp, *prog.piece);
            if (!fp.error && fp.piece.ui) {
                const auto ui_it = fp.piece.files.find("ui.luau");
                if (ui_it != fp.piece.files.end() && !ui_it->second.empty()) {
                    const blueprint::Panel* panel_ptr = bp.find_panel(target_panel);
                    auto resolve_ui_space = [&](const std::string& raw) -> std::string {
                        if (raw.empty()) return {};
                        if (panel_ptr) {
                            if (const auto pit = panel_ptr->bind.find(raw);
                                pit != panel_ptr->bind.end() && !pit->second.bindings.empty()) {
                                return blueprint_root_source_id(bp, binding_root_source(pit->second.bindings.front()));
                            }
                        }
                        if (const auto bit = prog.bind.find(raw); bit != prog.bind.end()) {
                            if (bit->second.rfind("program:", 0) == 0)
                                return bit->second.substr(8);
                            return blueprint_root_source_id(bp, binding_root_source(bit->second));
                        }
                        return blueprint_root_source_id(bp, raw);
                    };
                    const caliper_ui::UiPieceAnalysis an = caliper_ui::analyze_ui_piece(ui_it->second);
                    area_reads[target_panel] = an.area_reads;
                    for (const std::string& st : an.state_keys_read) deps.inputs.insert({K::state, st});
                    for (const std::string& slot : an.sources_read) {
                        if (panel_ptr) {
                            if (const auto pit = panel_ptr->bind.find(slot);
                                pit != panel_ptr->bind.end() && !pit->second.bindings.empty()) {
                                add_source_deps(deps, bp, binding_root_source(pit->second.bindings.front()));
                                continue;
                            }
                        }
                        if (const auto bit = prog.bind.find(slot); bit != prog.bind.end()) {
                            add_source_deps(deps, bp, binding_root_source(bit->second));
                        } else if (bp.find_source(slot) != nullptr) {
                            add_source_deps(deps, bp, slot);
                        }
                    }
                    for (const std::string& ks : an.highlight_key_spaces) {
                        const std::string resolved = resolve_ui_space(ks);
                        if (!resolved.empty()) {
                            deps.hover_key_spaces.insert(resolved);
                            deps.selection_key_spaces.insert(resolved);
                        }
                    }
                    for (const std::string& hs : an.hover_spaces_read) {
                        if (bp.find_panel(hs) != nullptr) {
                            deps.hover_panels.insert(hs);
                        }
                        const std::string resolved = resolve_ui_space(hs);
                        if (!resolved.empty()) deps.hover_key_spaces.insert(resolved);
                    }
                    for (const std::string& ss : an.selection_spaces_read) {
                        if (bp.find_panel(ss) != nullptr) {
                            deps.inputs.insert({K::selection, ss});
                        }
                        const std::string resolved = resolve_ui_space(ss);
                        if (!resolved.empty()) deps.selection_key_spaces.insert(resolved);
                    }
                    if (an.reads_cursor) {
                        deps.reads_cursor = true;
                        deps.inputs.insert({K::cursor, ""});
                    }
                    if (an.reads_any_hover) deps.reads_any_hover = true;
                    if (an.reads_any_selection) deps.reads_any_selection = true;
                }
            }
        }
    }
    return out;
}

PanelLinkDeps area_link_deps(const blueprint::Blueprint& bp, const std::string& panel_id,
                             const caliper_ui::UiLinkReads& reads) {
    PanelLinkDeps deps;
    using R = caliper_ui::UiLinkReadKind;
    using K = caliper_builder::InputKey::Kind;
    auto resolve_space = [&](const std::string& raw) {
        if (const auto* panel = bp.find_panel(panel_id))
            if (const auto slot = panel->bind.find(raw); slot != panel->bind.end() && !slot->second.bindings.empty())
                return blueprint_root_source_id(bp, binding_root_source(slot->second.bindings.front()));
        for (const auto& program : bp.programs) {
            if (!program.panel || *program.panel != panel_id) continue;
            if (const auto slot = program.bind.find(raw); slot != program.bind.end()) {
                if (slot->second.rfind("program:", 0) == 0) return slot->second.substr(8);
                return blueprint_root_source_id(bp, binding_root_source(slot->second));
            }
        }
        return blueprint_root_source_id(bp, raw);
    };
    for (const auto& [kind, id] : reads) {
        if (kind == R::state) deps.inputs.insert({K::state, id});
        if (kind == R::cursor) deps.reads_cursor = true;
        if (kind == R::hover) {
            if (id.empty()) deps.reads_any_hover = true;
            else {
                deps.hover_key_spaces.insert(resolve_space(id));
                if (bp.find_panel(id)) deps.hover_panels.insert(id);
            }
        }
        if (kind == R::selection) {
            if (id.empty()) deps.reads_any_selection = true;
            else {
                deps.selection_key_spaces.insert(resolve_space(id));
                if (bp.find_panel(id)) deps.inputs.insert({K::selection, id});
            }
        }
        if (kind == R::source) {
            if (const auto* panel = bp.find_panel(panel_id)) {
                if (const auto slot = panel->bind.find(id); slot != panel->bind.end()) {
                    if (slot->second.reference) add_ref_dep(deps, *slot->second.reference, bp);
                    for (const auto& binding : slot->second.bindings)
                        add_source_deps(deps, bp, binding_root_source(binding));
                }
            }
            add_source_deps(deps, bp, id);
        }
        if (kind == R::source || kind == R::param) {
            for (const auto& program : bp.programs) {
                if (!program.panel || *program.panel != panel_id) continue;
                if (kind == R::source) {
                    if (const auto slot = program.bind.find(id); slot != program.bind.end())
                        add_source_deps(deps, bp, binding_root_source(slot->second));
                } else if (const auto param = program.params.find(id); param != program.params.end()) {
                    if (const auto* ref = std::get_if<blueprint::Reference>(&param->second)) add_ref_dep(deps, *ref, bp);
                }
            }
        }
    }
    return deps;
}

bool panel_depends_on_mutated(const PanelLinkDeps& deps,
                              const std::set<caliper_builder::InputKey>& mutated,
                              const std::set<std::string>& mutated_hover_spaces,
                              const std::set<std::string>& mutated_selection_spaces,
                              const std::set<std::string>& frame_writers) {
    using K = caliper_builder::InputKey::Kind;
    for (const caliper_builder::InputKey& k : mutated) {
        if (deps.inputs.count(k)) return true;
        if (deps.reads_cursor && k.kind == K::cursor) return true;
        if (deps.reads_any_selection && k.kind == K::selection) return true;
    }
    if (!mutated_selection_spaces.empty()) {
        if (deps.reads_any_selection) return true;
        for (const std::string& sp : mutated_selection_spaces) {
            if (deps.selection_key_spaces.count(sp)) return true;
        }
    }
    if (!mutated_hover_spaces.empty()) {
        if (deps.reads_any_hover) return true;
        for (const std::string& sp : mutated_hover_spaces) {
            if (deps.hover_key_spaces.count(sp)) return true;
        }
        for (const std::string& w : frame_writers) {
            if (deps.hover_panels.count(w)) return true;
        }
    }
    return false;
}

}  // namespace caliper_host
