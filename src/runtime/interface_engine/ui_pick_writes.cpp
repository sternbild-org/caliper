// A run of implicit hover writes keeps the last mark and its change from the start of the run.
#include "runtime/interface_engine/ui_pick_writes.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_pick_value.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include <utility>

namespace caliper_ui {
namespace {

bool same_pick_key_set(const UiPickData& a, const UiPickData& b) {
    if (a.key != b.key)
        return false;
    if (a.keys != b.keys)
        return false;
    if (a.index != b.index)
        return false;
    return true;
}

}  // namespace

void UiPickWrites::clear_pending() {
    pending_pick_write.reset();
    pending_pick_writes.clear();
    pending_hover_pick.reset();
    pending_hover_writes.clear();
}

void UiPickWrites::reset() {
    clear_pending();
    working_panel_selections = nlohmann::json::object();
    working_legacy_hovered = nullptr;
    working_key_spaces.clear();
    working_prior_implicit_hovers.clear();
    active_implicit_hover_runs.clear();
    cleared_selection_spaces.clear();
    cleared_hover_spaces.clear();
    cleared_all_selections = false;
    cleared_all_hovers = false;
    working_picks_global_version = 0;
    working_picks_next_seq = 0;
}

void UiPickWrites::begin_frame(const UiFrameInput& input) {
    working_panel_selections =
        input.selections.is_object() ? input.selections : nlohmann::json::object();
    working_legacy_hovered = input.hovered;
    working_key_spaces = input.key_spaces;
    working_prior_implicit_hovers = input.prior_implicit_hovers;
    active_implicit_hover_runs.clear();
    cleared_selection_spaces.clear();
    cleared_hover_spaces.clear();
    cleared_all_selections = false;
    cleared_all_hovers = false;
    working_picks_global_version = input.picks_global_version;
    working_picks_next_seq = input.picks_next_seq;
}

void UiPickWrites::finish_frame(UiFrameResult& out) {
    out.pick_write = std::move(pending_pick_write);
    out.pick_writes = std::move(pending_pick_writes);
    out.hover_pick = std::move(pending_hover_pick);
    out.hover_writes = std::move(pending_hover_writes);
}

void UiPickWrites::notify_scene(
    UiBackend& backend, const std::vector<UiStateWrite>& states, const std::vector<UiCursorWrite>& cursors) {
    backend.scene_pre_render_ex(states, pending_pick_writes, pending_hover_writes, cursors);
    active_implicit_hover_runs.clear();
}

std::string UiPickWrites::resolve_key_space(
    const UiFrameInput* active_input, std::string_view raw, std::string_view fallback) {
    if (raw.empty())
        return std::string(fallback);
    if (active_input) {
        const std::string key(raw);
        if (const auto it = active_input->slot_to_source.find(key);
            it != active_input->slot_to_source.end() && !it->second.empty()) {
            return it->second;
        }
        UiRawSource tmp;
        if (resolve_ui_raw_source(*active_input, raw, &tmp) && !tmp.source_id.empty())
            return tmp.source_id;
    }
    return std::string(raw);
}

void UiPickWrites::apply_pick(const UiFrameInput* active_input, UiBackend* active_backend, UiPickWrite w) {
    const auto before_version = working_picks_global_version;
    const auto record_changed_area = [&] {
        if (active_backend && before_version != working_picks_global_version) active_backend->area_link_write();
    };
    const std::string resolved_space = w.space.empty() ? std::string() : resolve_key_space(active_input, w.space, w.space);
    w.space = resolved_space;
    if (w.clear) {
        if (resolved_space.empty()) {
            bool any_cleared = false;
            for (auto& [sp, snap] : working_key_spaces) {
                (void)sp;
                if (snap.selection.has_value() || snap.mask) {
                    snap.selection.reset();
                    snap.selection_gpu = false;
                    snap.selection_seq = ++working_picks_next_seq;
                    ++snap.version;
                    any_cleared = true;
                }
            }
            if (working_panel_selections.is_object() && !working_panel_selections.empty()) {
                working_panel_selections = nlohmann::json::object();
                any_cleared = true;
            }
            cleared_all_selections = true;
            if (any_cleared)
                ++working_picks_global_version;
        } else {
            cleared_selection_spaces.insert(resolved_space);
            bool cleared = false;
            if (const auto it = working_key_spaces.find(resolved_space); it != working_key_spaces.end()) {
                if (it->second.selection.has_value() || it->second.mask) {
                    if (it->second.selection && it->second.selection->panel.has_value() && working_panel_selections.is_object())
                        working_panel_selections.erase(*it->second.selection->panel);
                    it->second.selection.reset();
                    it->second.selection_gpu = false;
                    it->second.selection_seq = ++working_picks_next_seq;
                    ++it->second.version;
                    ++working_picks_global_version;
                    cleared = true;
                }
            }
            if (working_panel_selections.is_object()) {
                std::vector<std::string> to_erase;
                for (const auto& [pid, val] : working_panel_selections.items()) {
                    if (!val.is_object())
                        continue;
                    const UiPickData lpk = ui_pick_data_from_json(val);
                    const std::string lsp = (lpk.space.has_value() && !lpk.space->empty())
                        ? resolve_key_space(active_input, *lpk.space, *lpk.space)
                        : std::string("default");
                    if (lsp == resolved_space || lpk.space == resolved_space)
                        to_erase.push_back(pid);
                }
                for (const std::string& pid : to_erase) {
                    working_panel_selections.erase(pid);
                    if (!cleared) {
                        ++working_picks_global_version;
                        cleared = true;
                    }
                }
            }
        }
    } else {
        const std::string eff_space = resolved_space.empty() ? std::string("default") : resolved_space;
        w.space = eff_space;
        cleared_selection_spaces.erase(eff_space);
        UiPickData pk = ui_pick_data_from_json(w.fields);
        pk.space = eff_space;
        if (active_input && !pk.panel.has_value())
            pk.panel = active_input->panel_id;
        normalize_ui_pick_data(pk, eff_space);
        if (pk.key.has_value() && pk.keys.empty())
            pk.keys.push_back(*pk.key);
        UiKeySpaceSnapshot& snap = working_key_spaces[eff_space];
        const bool changed = !snap.selection.has_value() || !same_pick_key_set(*snap.selection, pk) || snap.mask_selection_differs(pk);
        if (changed) {
            ++snap.version;
            ++working_picks_global_version;
            snap.selection_seq = ++working_picks_next_seq;
        }
        pk.version = snap.version;
        snap.selection = pk;
        snap.selection_gpu = w.gpu_origin;
        w.fields = ui_pick_data_to_json(pk);
        if (active_input && working_panel_selections.is_object())
            working_panel_selections[active_input->panel_id] = w.fields;
    }
    pending_pick_write = w;
    pending_pick_writes.push_back(std::move(w));
    record_changed_area();
}

void UiPickWrites::apply_hover(const UiFrameInput* active_input, UiBackend* active_backend, UiHoverWrite w) {
    const auto before_version = working_picks_global_version;
    const auto record_changed_area = [&] {
        if (active_backend && before_version != working_picks_global_version) active_backend->area_link_write();
    };
    const std::string resolved_space = w.space.empty() ? std::string() : resolve_key_space(active_input, w.space, w.space);
    w.space = resolved_space;
    if (w.clear || !w.pick.has_value()) {
        w.clear = true;
        w.pick.reset();
        active_implicit_hover_runs.clear();
        if (resolved_space.empty()) {
            bool any_cleared = false;
            for (auto& [sp, snap] : working_key_spaces) {
                const bool had_prior = working_prior_implicit_hovers.erase(sp) > 0;
                if (snap.hovered.has_value() || had_prior ||
                    (w.explicit_write && snap.mask)) {
                    snap.hovered.reset();
                    snap.hover_seq = ++working_picks_next_seq;
                    if (w.explicit_write) snap.hover_gpu = false;
                    ++snap.version;
                    any_cleared = true;
                }
            }
            for (const auto& [sp, prior_pk] : working_prior_implicit_hovers) {
                (void)prior_pk;
                ++working_key_spaces[sp].version;
                any_cleared = true;
            }
            working_prior_implicit_hovers.clear();
            if (working_legacy_hovered.is_object()) {
                working_legacy_hovered = nullptr;
                any_cleared = true;
            }
            cleared_all_hovers = true;
            if (any_cleared)
                ++working_picks_global_version;
            pending_hover_pick.reset();
        } else {
            cleared_hover_spaces.insert(resolved_space);
            const bool had_prior = working_prior_implicit_hovers.erase(resolved_space) > 0;
            bool cleared = false;
            if (const auto it = working_key_spaces.find(resolved_space); it != working_key_spaces.end()) {
                if (it->second.hovered.has_value() || had_prior ||
                    (w.explicit_write && it->second.mask)) {
                    it->second.hovered.reset();
                    it->second.hover_seq = ++working_picks_next_seq;
                    if (w.explicit_write) it->second.hover_gpu = false;
                    ++it->second.version;
                    ++working_picks_global_version;
                    cleared = true;
                }
            } else if (had_prior) {
                ++working_key_spaces[resolved_space].version;
                ++working_picks_global_version;
                cleared = true;
            }
            if (working_legacy_hovered.is_object()) {
                const UiPickData lpk = ui_pick_data_from_json(working_legacy_hovered);
                const std::string lsp = (lpk.space.has_value() && !lpk.space->empty())
                    ? resolve_key_space(active_input, *lpk.space, *lpk.space)
                    : std::string("default");
                if (lsp == resolved_space || lpk.space == resolved_space) {
                    working_legacy_hovered = nullptr;
                    if (!cleared)
                        ++working_picks_global_version;
                }
            }
            if (pending_hover_pick.has_value()) {
                const std::string psp = pending_hover_pick->space.value_or("default");
                if (psp == resolved_space)
                    pending_hover_pick.reset();
            }
        }
        pending_hover_writes.push_back(std::move(w));
        record_changed_area();
        return;
    }

    const std::string eff_space = resolved_space.empty() ? std::string("default") : resolved_space;
    w.space = eff_space;
    UiPickData pk = *w.pick;
    pk.space = eff_space;
    if (active_input && !pk.panel.has_value())
        pk.panel = active_input->panel_id;
    normalize_ui_pick_data(pk, eff_space);
    cleared_hover_spaces.erase(eff_space);

    UiKeySpaceSnapshot& snap = working_key_spaces[eff_space];
    snap.hover_gpu = pk.gpu_origin;

    if (!w.explicit_write) {
        auto run_it = active_implicit_hover_runs.find(eff_space);
        if (run_it != active_implicit_hover_runs.end() && run_it->second.write_index < pending_hover_writes.size()) {
            ImplicitHoverRun& run = run_it->second;
            const bool differs_from_base =
                !run.base_hovered.has_value() || !same_pick_key_set(*run.base_hovered, pk);
            if (differs_from_base && !run.bumped) {
                snap.version = run.base_version + 1;
                ++working_picks_global_version;
                snap.hover_seq = ++working_picks_next_seq;
                run.bumped = true;
            } else if (!differs_from_base && run.bumped) {
                snap.version = run.base_version;
                if (working_picks_global_version > 0)
                    --working_picks_global_version;
                snap.hover_seq = run.base_hover_seq;
                run.bumped = false;
            }
            pk.version = snap.version;
            snap.hovered = pk;
            w.pick = pk;
            pending_hover_pick = pk;
            pending_hover_writes[run.write_index] = std::move(w);
            record_changed_area();
            return;
        }

        ImplicitHoverRun run;
        run.write_index = pending_hover_writes.size();
        run.base_version = snap.version;
        run.base_hover_seq = snap.hover_seq;
        if (snap.hovered.has_value()) {
            run.base_hovered = snap.hovered;
        } else if (const auto pit = working_prior_implicit_hovers.find(eff_space);
                   pit != working_prior_implicit_hovers.end()) {
            run.base_hovered = pit->second;
            working_prior_implicit_hovers.erase(pit);
        }
        const bool differs = !run.base_hovered.has_value() || !same_pick_key_set(*run.base_hovered, pk);
        if (differs) {
            ++snap.version;
            ++working_picks_global_version;
            snap.hover_seq = ++working_picks_next_seq;
            run.bumped = true;
        }
        pk.version = snap.version;
        snap.hovered = pk;
        w.pick = pk;
        pending_hover_pick = pk;
        pending_hover_writes.push_back(std::move(w));
        active_implicit_hover_runs[eff_space] = std::move(run);
        record_changed_area();
        return;
    }

    active_implicit_hover_runs.clear();
    std::optional<UiPickData> base_hovered = snap.hovered;
    if (!base_hovered.has_value()) {
        if (const auto pit = working_prior_implicit_hovers.find(eff_space);
            pit != working_prior_implicit_hovers.end()) {
            base_hovered = pit->second;
            working_prior_implicit_hovers.erase(pit);
        }
    }
    const bool changed = !base_hovered.has_value() || !same_pick_key_set(*base_hovered, pk) || snap.mask_hover_differs(pk);
    if (changed) {
        ++snap.version;
        ++working_picks_global_version;
        snap.hover_seq = ++working_picks_next_seq;
    }
    pk.version = snap.version;
    snap.hovered = pk;
    w.pick = pk;
    pending_hover_pick = pk;
    pending_hover_writes.push_back(std::move(w));
    record_changed_area();
}

void UiPickWrites::ingest_mark_pick(
    const UiFrameInput* active_input, UiBackend* active_backend, const UiSourceMarkPick& mp, bool selectable) {
    if (mp.hover_pick.has_value()) {
        UiPickData hp = *mp.hover_pick;
        const std::string sp = resolve_key_space(active_input, hp.space.value_or(""), "default");
        hp.space = sp;
        if (active_input && !hp.panel.has_value())
            hp.panel = active_input->panel_id;
        normalize_ui_pick_data(hp, sp);
        apply_hover(active_input, active_backend, UiHoverWrite{false, sp, std::move(hp), /*explicit_write=*/false});
    }
    if (mp.click_pick.has_value() && selectable) {
        UiPickData cp = *mp.click_pick;
        const std::string sp = resolve_key_space(active_input, cp.space.value_or(""), "default");
        cp.space = sp;
        if (active_input && !cp.panel.has_value())
            cp.panel = active_input->panel_id;
        normalize_ui_pick_data(cp, sp);
        if (cp.key.has_value() && cp.keys.empty())
            cp.keys.push_back(*cp.key);
        apply_pick(active_input, active_backend, UiPickWrite{false, ui_pick_data_to_json(cp), sp, cp.gpu_origin});
    }
}

}  // namespace caliper_ui
