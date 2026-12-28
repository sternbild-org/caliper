// The VM keeps pick and hover writes for one draw, including each change to a key space.
// The piece thread supplies the input and backend for each call. The script library checks the arguments.
#pragma once

#include "runtime/interface_engine/ui_frame.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_ui {

class UiBackend;
struct UiSourceMarkPick;

// Each VM keeps one set of writes across all slices of a draw.
class UiPickWrites {
public:
    void reset();
    void clear_pending();
    void begin_frame(const UiFrameInput& input);
    void finish_frame(UiFrameResult& out);
    void notify_scene(UiBackend& backend, const std::vector<UiStateWrite>& states,
                      const std::vector<UiCursorWrite>& cursors);
    static std::string resolve_key_space(const UiFrameInput* input, std::string_view raw, std::string_view fallback);
    void apply_pick(const UiFrameInput* input, UiBackend* backend, UiPickWrite write);
    void apply_hover(const UiFrameInput* input, UiBackend* backend, UiHoverWrite write);
    void ingest_mark_pick(const UiFrameInput* input, UiBackend* backend, const UiSourceMarkPick& mark, bool selectable);

    // The backend borrows the key spaces until the draw ends. It sees each write in the same draw.
    const std::map<std::string, UiKeySpaceSnapshot>& key_spaces() const { return working_key_spaces; }
    const nlohmann::json& panel_selections() const { return working_panel_selections; }
    const nlohmann::json& legacy_hovered() const { return working_legacy_hovered; }
    bool all_selections_cleared() const { return cleared_all_selections; }
    bool all_hovers_cleared() const { return cleared_all_hovers; }
    bool selection_cleared(const std::string& space) const { return cleared_selection_spaces.count(space) != 0; }
    bool hover_cleared(const std::string& space) const { return cleared_hover_spaces.count(space) != 0; }
    std::uint64_t version() const { return working_picks_global_version; }

private:
    struct ImplicitHoverRun {
        std::size_t write_index = 0;
        std::optional<UiPickData> base_hovered;
        std::uint64_t base_version = 0;
        std::uint64_t base_hover_seq = 0;
        bool bumped = false;
    };

    nlohmann::json working_panel_selections = nlohmann::json::object();
    nlohmann::json working_legacy_hovered = nullptr;
    std::map<std::string, UiKeySpaceSnapshot> working_key_spaces;
    std::map<std::string, UiPickData> working_prior_implicit_hovers;
    std::map<std::string, ImplicitHoverRun> active_implicit_hover_runs;
    std::set<std::string> cleared_selection_spaces;
    std::set<std::string> cleared_hover_spaces;
    bool cleared_all_selections = false;
    bool cleared_all_hovers = false;
    std::uint64_t working_picks_global_version = 0;
    std::uint64_t working_picks_next_seq = 0;
    std::optional<UiPickWrite> pending_pick_write;
    std::vector<UiPickWrite> pending_pick_writes;
    std::optional<UiPickData> pending_hover_pick;
    std::vector<UiHoverWrite> pending_hover_writes;
};

}  // namespace caliper_ui
