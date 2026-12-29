// Viewport key masks keep scene highlights in sync with the selections of a piece.
// The host refreshes its views and supplies the backend. A failed frame restores the prior highlights.
#pragma once

#include "compute/gfx/gfx.h"
#include "runtime/draw/key_mask.h"
#include "runtime/interface_engine/pick_mask.h"
#include "runtime/interface_engine/ui_pick_value.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_live_views {

// The frame thread owns the key masks and highlight callbacks of one scene host.
class ViewportKeyMasks {
public:
    using Spaces = std::map<std::string, caliper_ui::UiKeySpaceSnapshot>;
    using Refresh = std::function<void()>;

    void set_key_spaces(const Spaces* spaces, const Refresh& refresh);
    const caliper_ui::UiKeySpaceSnapshot* find(const std::string& space) const;
    void retire_piece();
    void release();
    void track_key_highlight(std::string_view space, const caliper_ui::UiPickKey& key,
                             std::function<void(bool, bool)> update);
    caliper_draw::KeyMasks* get() const { return masks.get(); }
    void open(caliper_gfx::Backend& gfx, const caliper_gfx::ProgramDesc* programs);
    bool begin_key_mask_frame();
    void finish_key_mask_frame(bool commit, const Refresh& refresh);
    void skip_key_mask_merge(const std::set<std::string>& spaces);
    std::set<std::string> mutated_key_mask_spaces() const;
    std::shared_ptr<const void> capture_key_mask_selection(const std::string& space);
    void apply_captured_key_mask(const std::string& space, const std::shared_ptr<const void>& capture,
                                 const Refresh& refresh);
    std::uint64_t key_mask_readback_bytes() const;
    std::uint64_t key_mask_memory() const;
    void poll();
    void flush(const Refresh& refresh);
    std::shared_ptr<const caliper_pick::MaskSnapshot> key_mask_snapshot(std::string_view space);
    void merge_key_masks(Spaces* spaces);

private:
    void sync_cpu_masks();
    void refresh_cpu_highlights();
    void readback();

    // The VM lends these spaces until it clears them at frame exit.
    const Spaces* key_spaces = nullptr;
    bool mask_frame_active = false;
    std::size_t saved_highlight_count = 0;
    std::set<std::string> skipped_merge_spaces;
    bool skip_all_mask_merges = false;
    std::unique_ptr<caliper_draw::KeyMasks> masks;

    struct CpuHighlight {
        std::string space;
        std::uint32_t key;
        std::function<void(bool, bool)> update;
    };
    std::vector<CpuHighlight> cpu_highlights;
    int highlight_frame = -1;
};

}  // namespace caliper_live_views
