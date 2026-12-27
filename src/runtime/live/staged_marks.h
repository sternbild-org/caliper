// Staged marks belong to one viewport on the frame thread.
// The viewport lends raw source data until it closes. Picks and highlights read the parts.
// An absent mark clears the old batch. Only a successful update records a digest.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_live_views {

class SceneView;

struct StagedMarkKey {
    std::string path;
    bool is_lines = false;
    bool operator<(const StagedMarkKey& o) const {
        if (path != o.path) return path < o.path;
        return is_lines < o.is_lines;
    }
};

struct StagedMarkPart {
    std::string entity;
    std::string key_space;
    std::optional<caliper_ui::UiPickKey> single_key;
    std::vector<caliper_ui::UiPickKey> keys;
    bool is_lines = false;
    bool strip = false;
    bool is_source = false;
    bool auto_highlight = true;
    bool selectable = true;
    float size_px = 5.0f;
    std::size_t count = 0;

    // Script-drawn geometry (when !is_source).
    std::vector<std::array<float, 3>> positions;

    // The frame lends this source until the viewport closes.
    caliper_ui::UiRawSource source;
    std::size_t ncols = 0;
    std::size_t x_col = 0;
    std::size_t y_col = 1;
    bool has_z = false;
    std::size_t z_col = 2;

    std::array<double, 3> read_pos(std::size_t idx) const;
    bool is_segment_keyed() const;
    caliper_ui::UiPickKey key_for(std::size_t idx) const;
};

class StagedMarks {
public:
    void reset_paths();
    void begin_frame();
    void clear_stale(SceneView& view);
    void release_sources();

    void stage_points(
        SceneView& view, bool is_3d, const caliper_ui::UiLookColors& look,
        std::string_view part_id, const caliper_ui::UiScenePoints& pts);
    void stage_lines(
        SceneView& view, bool is_3d, const caliper_ui::UiLookColors& look,
        std::string_view part_id, const caliper_ui::UiSceneLines& lines);
    void stage_points_source(
        SceneView& view, bool is_3d, const caliper_ui::UiLookColors& look,
        std::string_view part_id, const caliper_ui::UiSceneSourcePoints& pts);
    void stage_lines_source(
        SceneView& view, bool is_3d, const caliper_ui::UiLookColors& look,
        std::string_view part_id, const caliper_ui::UiSceneSourceLines& lines);

    const auto& parts() const { return staged_marks; }
    const auto& part_paths() const { return path_to_part; }
    const auto& source_paths() const { return path_to_source; }

private:
    std::uint64_t next_seq = 0;
    std::map<StagedMarkKey, std::uint64_t> part_digests;
    std::map<StagedMarkKey, StagedMarkPart> staged_marks;
    std::map<std::string, std::string> path_to_part;
    std::map<std::string, std::string> path_to_source;
    std::set<StagedMarkKey> emitted_this_frame;
};

}  // namespace caliper_live_views
