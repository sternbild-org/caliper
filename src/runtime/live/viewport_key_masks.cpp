// Keep borrowed selections until their final writes reach the masks.
#include "runtime/live/viewport_key_masks.h"

#include "runtime/interface_engine/ui_render_owner.h"

#include <algorithm>
#include <utility>

namespace caliper_live_views {

void ViewportKeyMasks::set_key_spaces(const Spaces* spaces, const Refresh& refresh) {
    if (!spaces && !caliper_draw::KeyMasks::flush_on_release(key_spaces != nullptr)) return;
    if (!spaces) {
        try {
            flush(refresh);
        } catch (...) {
            key_spaces = nullptr;
            throw;
        }
    }
    key_spaces = spaces;
    sync_cpu_masks();
}

const caliper_ui::UiKeySpaceSnapshot* ViewportKeyMasks::find(const std::string& space) const {
    if (!key_spaces) return nullptr;
    const auto it = key_spaces->find(space);
    return it == key_spaces->end() ? nullptr : &it->second;
}

void ViewportKeyMasks::retire_piece() {
    cpu_highlights.clear();
    key_spaces = nullptr;
    mask_frame_active = false;
    skipped_merge_spaces.clear();
    skip_all_mask_merges = false;
}

void ViewportKeyMasks::release() {
    masks.reset();
}

void ViewportKeyMasks::track_key_highlight(std::string_view space, const caliper_ui::UiPickKey& key,
                                           std::function<void(bool, bool)> update) {
    const auto value = key.as_int();
    if (!value || *value < 0 || *value >= caliper_pick::kMaskKeysMax) return;
    if (highlight_frame != caliper_ui::UiPieceRenderOwner::frame()) {
        cpu_highlights.clear();
        highlight_frame = caliper_ui::UiPieceRenderOwner::frame();
    }
    cpu_highlights.push_back({std::string(space), std::uint32_t(*value), std::move(update)});
}

void ViewportKeyMasks::open(caliper_gfx::Backend& gfx, const caliper_gfx::ProgramDesc* programs) {
    masks = std::make_unique<caliper_draw::KeyMasks>(gfx, programs);
    if (mask_frame_active) masks->begin_frame();
}

bool ViewportKeyMasks::begin_key_mask_frame() {
    if (mask_frame_active) return false;
    saved_highlight_count = highlight_frame == caliper_ui::UiPieceRenderOwner::frame()
        ? cpu_highlights.size() : 0;
    if (masks && !masks->begin_frame()) return false;
    mask_frame_active = true;
    return true;
}

void ViewportKeyMasks::finish_key_mask_frame(bool commit, const Refresh& refresh) {
    mask_frame_active = false;
    if (masks) masks->finish_frame(commit);
    if (!commit) {
        cpu_highlights.resize(std::min(saved_highlight_count, cpu_highlights.size()));
        refresh();
        refresh_cpu_highlights();
    }
}

void ViewportKeyMasks::skip_key_mask_merge(const std::set<std::string>& spaces) {
    for (const auto& space : spaces) {
        if (space.empty()) skip_all_mask_merges = true;
        else skipped_merge_spaces.insert(space);
    }
}

std::set<std::string> ViewportKeyMasks::mutated_key_mask_spaces() const {
    if (masks) return masks->mutated_selection_spaces();
    return {};
}

std::shared_ptr<const void> ViewportKeyMasks::capture_key_mask_selection(const std::string& space) {
    return masks ? masks->capture_selection(space) : nullptr;
}

void ViewportKeyMasks::apply_captured_key_mask(const std::string& space,
                                               const std::shared_ptr<const void>& capture,
                                               const Refresh& refresh) {
    if (!masks || !capture || !masks->has_capture(capture)) return;
    if (!masks->ensure(space, 0)) return;
    sync_cpu_masks();
    if (!masks->apply_captured_selection(space, capture)) return;
    refresh();
    readback();
}

std::uint64_t ViewportKeyMasks::key_mask_readback_bytes() const {
    if (masks) return masks->readback_bytes();
    return 0;
}

std::uint64_t ViewportKeyMasks::key_mask_memory() const {
    if (masks) return masks->memory_bytes();
    return 0;
}

void ViewportKeyMasks::poll() {
    sync_cpu_masks();
    masks->poll(caliper_ui::UiPieceRenderOwner::frame());
}

void ViewportKeyMasks::flush(const Refresh& refresh) {
    if (!masks) return;
    sync_cpu_masks();
    refresh();
    readback();
}

std::shared_ptr<const caliper_pick::MaskSnapshot> ViewportKeyMasks::key_mask_snapshot(std::string_view space) {
    if (!masks) return {};
    sync_cpu_masks();
    readback();
    return masks->snapshot(std::string(space));
}

void ViewportKeyMasks::merge_key_masks(Spaces* spaces) {
    if (mask_frame_active) return;
    if (masks && spaces) {
        readback();
        if (!skip_all_mask_merges) {
            for (const auto& [name, space] : masks->spaces()) {
                if (skipped_merge_spaces.count(name) > 0) continue;
                (*spaces)[name].mask = space.snapshot;
            }
        }
    }
    skipped_merge_spaces.clear();
    skip_all_mask_merges = false;
}

void ViewportKeyMasks::sync_cpu_masks() {
    if (!masks || !key_spaces) return;
    for (const auto& [name, snapshot] : *key_spaces) {
        const auto found = masks->spaces().find(name);
        // A stored CPU selection alone does not allocate a GPU consumer.
        if (found == masks->spaces().end()) continue;
        if (found->second.cpu_hover_seq == snapshot.hover_seq * 4 + snapshot.hovered.has_value() * 2 + snapshot.hover_gpu &&
            found->second.cpu_selection_seq == snapshot.selection_seq * 4 + snapshot.selection.has_value() * 2 + snapshot.selection_gpu) continue;
        caliper_pick::MaskSnapshot copy;
        const auto add = [&](const caliper_ui::UiPickKey& key) {
            const auto value = key.as_int();
            if (!value || *value < 0 || *value >= caliper_pick::kMaskKeysMax) return;
            const auto k = std::uint32_t(*value);
            copy.capacity = std::max(copy.capacity, k + 1);
            if (copy.bits.size() <= (k >> 5u)) copy.bits.resize(1 + (k >> 5u));
            const auto bit = 1u << (k & 31u);
            if (!(copy.bits[k >> 5u] & bit)) { copy.bits[k >> 5u] |= bit; ++copy.count; }
        };
        if (snapshot.selection) {
            if (snapshot.selection->key) add(*snapshot.selection->key);
            for (const auto& key : snapshot.selection->keys) add(key);
            if (snapshot.selection->index && !snapshot.selection->key && snapshot.selection->keys.empty())
                add(caliper_ui::UiPickKey::from_int(*snapshot.selection->index));
        }
        if (snapshot.hovered) {
            const auto value = snapshot.hovered->key ? snapshot.hovered->key->as_int() : snapshot.hovered->index;
            if (value && *value >= 0 && *value < caliper_pick::kMaskKeysMax) {
                copy.hovered = std::uint32_t(*value);
                copy.capacity = std::max(copy.capacity, copy.hovered + 1);
            }
        }
        masks->mirror(name, copy, snapshot.hover_seq * 4 + snapshot.hovered.has_value() * 2 + snapshot.hover_gpu,
                      snapshot.selection_seq * 4 + snapshot.selection.has_value() * 2 + snapshot.selection_gpu,
                      !snapshot.hover_gpu, !snapshot.selection_gpu);
    }
}

void ViewportKeyMasks::refresh_cpu_highlights() {
    if (!masks || highlight_frame != caliper_ui::UiPieceRenderOwner::frame()) return;
    for (const auto& mark : cpu_highlights)
        if (const auto mask = masks->snapshot(mark.space); mask && mask->version)
            mark.update(mask->hovered == mark.key, mask->selected(mark.key));
}

void ViewportKeyMasks::readback() {
    masks->readback(caliper_ui::UiPieceRenderOwner::frame());
    refresh_cpu_highlights();
}

}  // namespace caliper_live_views
