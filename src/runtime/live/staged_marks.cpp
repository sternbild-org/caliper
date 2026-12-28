// Build point and line batches from script data or source columns.
#include "runtime/live/staged_marks.h"

#include "caliper/live_net.h"
#include "gpu/colormaps/colormap_keys.h"
#include "protocol/net/wire.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/scene_digest.h"
#include "runtime/live/scene_source_columns.h"
#include "runtime/scene/scene_palette.h"
#include "runtime/ui/sternbild_theme.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace caliper_live_views {

namespace {

caliper_net::Json unpack_color_json(std::uint32_t c) {
    caliper_net::Json arr = caliper_net::Json::array();
    arr.push(caliper_net::Json(static_cast<std::int64_t>(c & 0xffu)));
    arr.push(caliper_net::Json(static_cast<std::int64_t>((c >> 8) & 0xffu)));
    arr.push(caliper_net::Json(static_cast<std::int64_t>((c >> 16) & 0xffu)));
    arr.push(caliper_net::Json(static_cast<std::int64_t>((c >> 24) & 0xffu)));
    return arr;
}

std::vector<std::uint8_t> unpack_color_bytes(const std::uint32_t* colors, std::size_t n) {
    std::vector<std::uint8_t> out(n * 4);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t c = colors[i];
        out[i * 4 + 0] = static_cast<std::uint8_t>(c & 0xffu);
        out[i * 4 + 1] = static_cast<std::uint8_t>((c >> 8) & 0xffu);
        out[i * 4 + 2] = static_cast<std::uint8_t>((c >> 16) & 0xffu);
        out[i * 4 + 3] = static_cast<std::uint8_t>((c >> 24) & 0xffu);
    }
    return out;
}

// Hash the source identity and layout once per batch. A camera change does not change the data.
void mix_source(
    std::uint64_t& digest, const StagedMarkPart& part, bool has_color_col, std::size_t color_col) {
    fnv1a_mix_bytes(digest, part.entity.data(), part.entity.size());
    fnv1a_mix(digest, part.source.serial);
    fnv1a_mix(digest, part.source.step);
    const std::uintptr_t bytes_ptr = reinterpret_cast<std::uintptr_t>(part.source.data);
    const std::uintptr_t rows_ptr = reinterpret_cast<std::uintptr_t>(part.source.table_rows);
    fnv1a_mix(digest, bytes_ptr);
    fnv1a_mix(digest, part.source.byte_len);
    fnv1a_mix(digest, rows_ptr);
    const std::uint8_t dt_u8 = static_cast<std::uint8_t>(part.source.dtype);
    fnv1a_mix(digest, dt_u8);
    fnv1a_mix(digest, part.source.row_stride);
    fnv1a_mix(digest, part.count);
    fnv1a_mix(digest, part.ncols);
    fnv1a_mix(digest, part.x_col);
    fnv1a_mix(digest, part.y_col);
    fnv1a_mix(digest, part.has_z);
    fnv1a_mix(digest, part.z_col);
    fnv1a_mix(digest, has_color_col);
    fnv1a_mix(digest, color_col);
}

template <class Mark>
bool mix_colormap(std::uint64_t& digest, int cmap_id, const Mark& mark) {
    fnv1a_mix(digest, cmap_id);
    const bool explicit_cmap = !mark.colormap.empty() || mark.vmin.has_value() || mark.vmax.has_value();
    fnv1a_mix(digest, explicit_cmap);
    const bool has_vmin = mark.vmin.has_value();
    const bool has_vmax = mark.vmax.has_value();
    const double vmin_opt = mark.vmin.value_or(0.0);
    const double vmax_opt = mark.vmax.value_or(0.0);
    fnv1a_mix(digest, has_vmin);
    fnv1a_mix(digest, vmin_opt);
    fnv1a_mix(digest, has_vmax);
    fnv1a_mix(digest, vmax_opt);
    return explicit_cmap;
}

struct SourceBounds {
    explicit SourceBounds(bool spatial) : is_3d(spatial) {}

    void include(float px, float py, float pz) {
        if (std::isfinite(px) && std::isfinite(py) && (!is_3d || std::isfinite(pz))) {
            if (px < min_x) min_x = px;
            if (px > max_x) max_x = px;
            if (py < min_y) min_y = py;
            if (py > max_y) max_y = py;
            if (is_3d) {
                if (pz < min_z) min_z = pz;
                if (pz > max_z) max_z = pz;
            }
        }
    }

    void add_stats(caliper_net::Json& params, float lo_val, float hi_val) const {
        double resolved_lo = std::isfinite(lo_val) ? static_cast<double>(lo_val) : 0.0;
        double resolved_hi = std::isfinite(hi_val) ? static_cast<double>(hi_val) : 1.0;
        if (resolved_lo == resolved_hi) {
            resolved_lo -= 0.5;
            resolved_hi += 0.5;
        }
        if (std::isfinite(min_x) && std::isfinite(max_x) &&
            std::isfinite(min_y) && std::isfinite(max_y) &&
            std::isfinite(min_z) && std::isfinite(max_z)) {
            caliper_net::Json stats = caliper_net::Json::array();
            stats.push(caliper_net::Json(resolved_lo));
            stats.push(caliper_net::Json(resolved_hi));
            stats.push(caliper_net::Json(static_cast<double>(min_x)));
            stats.push(caliper_net::Json(static_cast<double>(max_x)));
            stats.push(caliper_net::Json(static_cast<double>(min_y)));
            stats.push(caliper_net::Json(static_cast<double>(max_y)));
            stats.push(caliper_net::Json(static_cast<double>(min_z)));
            stats.push(caliper_net::Json(static_cast<double>(max_z)));
            params.set("stats", std::move(stats));
        }
    }

private:
    bool is_3d;
    float min_x = std::numeric_limits<float>::infinity();
    float max_x = -std::numeric_limits<float>::infinity();
    float min_y = std::numeric_limits<float>::infinity();
    float max_y = -std::numeric_limits<float>::infinity();
    float min_z = is_3d ? std::numeric_limits<float>::infinity() : 0.0f;
    float max_z = is_3d ? -std::numeric_limits<float>::infinity() : 0.0f;
};

}  // namespace

std::array<double, 3> StagedMarkPart::read_pos(std::size_t idx) const {
    if (!is_source) {
        if (idx >= positions.size())
            return {0.0, 0.0, 0.0};
        return {positions[idx][0], positions[idx][1], positions[idx][2]};
    }
    const double px = read_source_cell(source, idx, x_col, ncols);
    const double py = read_source_cell(source, idx, y_col, ncols);
    const double pz = has_z ? read_source_cell(source, idx, z_col, ncols) : 0.0;
    return {px, py, pz};
}

bool StagedMarkPart::is_segment_keyed() const {
    return is_lines && !strip && !keys.empty() && count >= 2u && keys.size() == (count / 2u);
}

caliper_ui::UiPickKey StagedMarkPart::key_for(std::size_t idx) const {
    if (idx < keys.size())
        return keys[idx];
    if (single_key.has_value())
        return *single_key;
    return caliper_ui::UiPickKey::from_int(static_cast<std::int64_t>(idx));
}

void StagedMarks::reset_paths() {
    part_digests.clear();
    path_to_part.clear();
    path_to_source.clear();
}

void StagedMarks::begin_frame() {
    emitted_this_frame.clear();
}

void StagedMarks::clear_stale(SceneView& view) {
    for (auto it = part_digests.begin(); it != part_digests.end();) {
        if (emitted_this_frame.find(it->first) == emitted_this_frame.end()) {
            caliper_net::wire::SceneClear c;
            c.seq = ++next_seq;
            c.path = it->first.path;
            c.parts = std::vector<std::string>{
                it->first.is_lines ? CALIPER_NET_PART_LINES : CALIPER_NET_PART_POINTS};
            std::string why;
            view.apply(c, &why);
            const std::string cleared_path = it->first.path;
            staged_marks.erase(it->first);
            it = part_digests.erase(it);
            const bool still_used =
                part_digests.find(StagedMarkKey{cleared_path, false}) != part_digests.end() ||
                part_digests.find(StagedMarkKey{cleared_path, true}) != part_digests.end();
            if (!still_used) {
                path_to_part.erase(cleared_path);
                path_to_source.erase(cleared_path);
            }
        } else {
            ++it;
        }
    }
    for (auto mit = staged_marks.begin(); mit != staged_marks.end();) {
        if (emitted_this_frame.find(mit->first) == emitted_this_frame.end())
            mit = staged_marks.erase(mit);
        else
            ++mit;
    }
}

void StagedMarks::release_sources() {
    for (auto& [key, part] : staged_marks)
        part.source = {};
}

void StagedMarks::stage_points(
    SceneView& view, bool is_3d, const caliper_ui::UiLookColors& look,
    std::string_view part_id, const caliper_ui::UiScenePoints& pts) {
    const std::string path = luau_part_entity_path(part_id);
    const StagedMarkKey pkey{path, /*is_lines=*/false};

    if (pts.count == 0 || !pts.xs || !pts.ys) {
        // Omitting from emitted_this_frame causes finish_viewport to clear any previous batch.
        return;
    }

    path_to_part[path] = std::string(part_id);
    path_to_source.erase(path);
    emitted_this_frame.insert(pkey);

    const std::uint32_t default_col =
        look.flat_point ? look.flat_point : sternbild::col::flat_point;
    const std::uint32_t uniform_col = pts.color.value_or(default_col);
    const float size_px = std::clamp(pts.size.value_or(5.0f), 1.0f, 64.0f);

    if (!pts.key_space.empty()) {
        StagedMarkPart& mp = staged_marks[pkey];
        mp.entity = std::string(part_id);
        mp.key_space = pts.key_space;
        mp.single_key = pts.key;
        mp.keys = pts.keys;
        mp.is_lines = false;
        mp.strip = false;
        mp.is_source = false;
        mp.auto_highlight = pts.auto_highlight;
        mp.selectable = pts.selectable;
        mp.size_px = size_px;
        mp.count = pts.count;
        mp.source = caliper_ui::UiRawSource{};
        mp.positions.resize(pts.count);
        for (std::size_t i = 0; i < pts.count; ++i) {
            mp.positions[i] = {pts.xs[i], pts.ys[i], (is_3d && pts.zs) ? pts.zs[i] : 0.0f};
        }
    } else {
        staged_marks.erase(pkey);
    }

    std::uint64_t digest = fnv1a_init();
    const std::uint8_t tag = 1u;
    fnv1a_mix(digest, tag);
    fnv1a_mix(digest, is_3d);
    fnv1a_mix(digest, pts.count);
    fnv1a_mix_bytes(digest, pts.xs, pts.count * sizeof(float));
    fnv1a_mix_bytes(digest, pts.ys, pts.count * sizeof(float));
    const bool has_zs = is_3d && pts.zs != nullptr;
    fnv1a_mix(digest, has_zs);
    if (has_zs)
        fnv1a_mix_bytes(digest, pts.zs, pts.count * sizeof(float));
    const bool has_colors = pts.colors != nullptr;
    fnv1a_mix(digest, has_colors);
    if (has_colors)
        fnv1a_mix_bytes(digest, pts.colors, pts.count * sizeof(std::uint32_t));
    else
        fnv1a_mix(digest, uniform_col);
    const bool has_radii = pts.radii != nullptr;
    fnv1a_mix(digest, has_radii);
    if (has_radii)
        fnv1a_mix_bytes(digest, pts.radii, pts.count * sizeof(float));
    else
        fnv1a_mix(digest, size_px);

    if (const auto it = part_digests.find(pkey); it != part_digests.end() && it->second == digest)
        return;

    const std::size_t comps = is_3d ? 3u : 2u;
    std::vector<float> pos(pts.count * comps);
    for (std::size_t i = 0; i < pts.count; ++i) {
        pos[i * comps + 0] = pts.xs[i];
        pos[i * comps + 1] = pts.ys[i];
        if (is_3d)
            pos[i * comps + 2] = pts.zs ? pts.zs[i] : 0.0f;
    }

    std::vector<std::uint8_t> col_bytes;
    caliper_net::wire::SceneUpdate u;
    u.seq = ++next_seq;
    u.path = path;
    u.part = CALIPER_NET_PART_POINTS;
    u.params = caliper_net::Json::object();
    u.arrays.push_back(caliper_net::wire::Section::make(
        "positions",
        CALIPER_NET_DTYPE_F32,
        {static_cast<std::int64_t>(pts.count), static_cast<std::int64_t>(comps)},
        pos.data(),
        pos.size() * sizeof(float)));

    if (has_colors) {
        col_bytes = unpack_color_bytes(pts.colors, pts.count);
        u.arrays.push_back(caliper_net::wire::Section::make(
            "colors",
            CALIPER_NET_DTYPE_U8,
            {static_cast<std::int64_t>(pts.count), 4},
            col_bytes.data(),
            col_bytes.size()));
    } else {
        u.params.set("color", unpack_color_json(uniform_col));
    }

    if (has_radii) {
        u.arrays.push_back(caliper_net::wire::Section::make(
            "radii",
            CALIPER_NET_DTYPE_F32,
            {static_cast<std::int64_t>(pts.count)},
            pts.radii,
            pts.count * sizeof(float)));
    }

    std::string why;
    if (view.apply(u, &why)) {
        SceneView::BatchStyle st;
        st.size_px = has_radii ? 0.0f : size_px;
        st.point_shape = caliper_scene::PointShape::Disc;
        view.set_style(path, st);
        part_digests[pkey] = digest;
    }
}

void StagedMarks::stage_lines(
    SceneView& view, bool is_3d, const caliper_ui::UiLookColors& look,
    std::string_view part_id, const caliper_ui::UiSceneLines& lines) {
    const std::string path = luau_part_entity_path(part_id);
    const StagedMarkKey pkey{path, /*is_lines=*/true};

    std::size_t n = lines.count;
    if (!lines.strip)
        n = (n / 2) * 2;
    if (n < 2 || !lines.xs || !lines.ys) {
        // Fewer than 2 vertices cannot form a segment or strip; clear any previous batch.
        return;
    }

    path_to_part[path] = std::string(part_id);
    path_to_source.erase(path);
    emitted_this_frame.insert(pkey);

    const std::uint32_t default_col =
        look.line ? look.line : sternbild::col::parchment;
    const std::uint32_t uniform_col = lines.color.value_or(default_col);
    const double width_px = std::clamp(static_cast<double>(lines.width.value_or(2.0f)), 0.5, 128.0);

    if (!lines.key_space.empty()) {
        StagedMarkPart& mp = staged_marks[pkey];
        mp.entity = std::string(part_id);
        mp.key_space = lines.key_space;
        mp.single_key = lines.key;
        if (lines.keys.size() > n)
            mp.keys.assign(lines.keys.begin(), lines.keys.begin() + static_cast<std::ptrdiff_t>(n));
        else
            mp.keys = lines.keys;
        mp.is_lines = true;
        mp.strip = lines.strip;
        mp.is_source = false;
        mp.auto_highlight = lines.auto_highlight;
        mp.selectable = lines.selectable;
        mp.size_px = static_cast<float>(width_px);
        mp.count = n;
        mp.source = caliper_ui::UiRawSource{};
        mp.positions.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            mp.positions[i] = {lines.xs[i], lines.ys[i], (is_3d && lines.zs) ? lines.zs[i] : 0.0f};
        }
    } else {
        staged_marks.erase(pkey);
    }

    std::uint64_t digest = fnv1a_init();
    const std::uint8_t tag = 2u;
    fnv1a_mix(digest, tag);
    fnv1a_mix(digest, is_3d);
    fnv1a_mix(digest, n);
    fnv1a_mix(digest, lines.strip);
    fnv1a_mix(digest, width_px);
    fnv1a_mix_bytes(digest, lines.xs, n * sizeof(float));
    fnv1a_mix_bytes(digest, lines.ys, n * sizeof(float));
    const bool has_zs = is_3d && lines.zs != nullptr;
    fnv1a_mix(digest, has_zs);
    if (has_zs)
        fnv1a_mix_bytes(digest, lines.zs, n * sizeof(float));
    const bool has_colors = lines.colors != nullptr;
    fnv1a_mix(digest, has_colors);
    if (has_colors)
        fnv1a_mix_bytes(digest, lines.colors, n * sizeof(std::uint32_t));
    else
        fnv1a_mix(digest, uniform_col);

    if (const auto it = part_digests.find(pkey); it != part_digests.end() && it->second == digest)
        return;

    const std::size_t comps = is_3d ? 3u : 2u;
    std::vector<float> pos(n * comps);
    for (std::size_t i = 0; i < n; ++i) {
        pos[i * comps + 0] = lines.xs[i];
        pos[i * comps + 1] = lines.ys[i];
        if (is_3d)
            pos[i * comps + 2] = lines.zs ? lines.zs[i] : 0.0f;
    }

    std::vector<std::uint8_t> col_bytes;
    const std::int32_t strip_len = static_cast<std::int32_t>(n);

    caliper_net::wire::SceneUpdate u;
    u.seq = ++next_seq;
    u.path = path;
    u.part = CALIPER_NET_PART_LINES;
    u.params = caliper_net::Json::object();
    u.params.set("mode", caliper_net::Json(lines.strip ? CALIPER_NET_LINES_STRIPS : CALIPER_NET_LINES_SEGMENTS));
    u.params.set("width", caliper_net::Json(width_px));

    u.arrays.push_back(caliper_net::wire::Section::make(
        "positions",
        CALIPER_NET_DTYPE_F32,
        {static_cast<std::int64_t>(n), static_cast<std::int64_t>(comps)},
        pos.data(),
        pos.size() * sizeof(float)));

    if (lines.strip) {
        u.arrays.push_back(caliper_net::wire::Section::make(
            "strip_lengths",
            CALIPER_NET_DTYPE_I32,
            {1},
            &strip_len,
            sizeof(strip_len)));
    }

    if (has_colors) {
        col_bytes = unpack_color_bytes(lines.colors, n);
        u.arrays.push_back(caliper_net::wire::Section::make(
            "colors",
            CALIPER_NET_DTYPE_U8,
            {static_cast<std::int64_t>(n), 4},
            col_bytes.data(),
            col_bytes.size()));
    } else {
        u.params.set("color", unpack_color_json(uniform_col));
    }

    std::string why;
    if (view.apply(u, &why))
        part_digests[pkey] = digest;
}

void StagedMarks::stage_points_source(
    SceneView& view, bool is_3d, const caliper_ui::UiLookColors& look,
    std::string_view part_id, const caliper_ui::UiSceneSourcePoints& pts) {
    const std::string path = luau_part_entity_path(part_id);
    const StagedMarkKey pkey{path, /*is_lines=*/false};

    std::size_t nrows = 0;
    std::size_t ncols = 0;
    if (!source_table_dims(pts.source, &nrows, &ncols))
        return;
    const std::size_t n = std::min<std::size_t>(nrows, caliper_ui::limits::kSourceScenePointsMax);
    if (n == 0)
        return;

    std::size_t x_col = 0;
    std::size_t y_col = 0;
    if (!resolve_default_axis_column(pts.source, pts.x, ncols, "x", 0, &x_col) ||
        !resolve_default_axis_column(pts.source, pts.y, ncols, "y", 1, &y_col)) {
        return;
    }

    bool has_z = false;
    std::size_t z_col = 0;
    if (is_3d) {
        if (pts.z.present()) {
            if (!resolve_source_column(pts.source, pts.z, ncols, &z_col))
                return;
            has_z = true;
        } else {
            for (std::size_t i = 0; i < pts.source.column_names.size() && i < ncols; ++i) {
                if (pts.source.column_names[i] == "z") {
                    z_col = i;
                    has_z = true;
                    break;
                }
            }
            if (!has_z && ncols >= 3 && x_col == 0 && y_col == 1 && pts.source.column_names.empty()) {
                z_col = 2;
                has_z = true;
            }
        }
    }

    bool has_color_col = false;
    std::size_t color_col = 0;
    if (pts.color_col.present()) {
        if (!resolve_source_column(pts.source, pts.color_col, ncols, &color_col))
            return;
        has_color_col = true;
    }

    bool has_size_col = false;
    std::size_t size_col = 0;
    if (pts.size_col.present()) {
        if (!resolve_source_column(pts.source, pts.size_col, ncols, &size_col))
            return;
        has_size_col = true;
    }

    const std::string resolved_source =
        pts.source.source_id.empty() ? std::string(part_id) : pts.source.source_id;
    const std::string resolved_key_space =
        pts.key_space.empty() ? resolved_source : pts.key_space;
    path_to_part[path] = std::string(part_id);
    path_to_source[path] = resolved_key_space;
    emitted_this_frame.insert(pkey);

    const std::uint32_t default_col =
        look.flat_point ? look.flat_point : sternbild::col::flat_point;
    const std::uint32_t uniform_col = pts.color.value_or(default_col);
    const float size_px = std::clamp(pts.size.value_or(5.0f), 1.0f, 64.0f);

    StagedMarkPart& mp = staged_marks[pkey];
    mp.entity = resolved_source;
    mp.key_space = resolved_key_space;
    mp.single_key = pts.key;
    mp.keys.clear();
    mp.is_lines = false;
    mp.strip = false;
    mp.is_source = true;
    mp.auto_highlight = pts.auto_highlight;
    mp.selectable = pts.selectable;
    mp.size_px = size_px;
    mp.count = n;
    mp.positions.clear();
    mp.source = pts.source;
    mp.ncols = ncols;
    mp.x_col = x_col;
    mp.y_col = y_col;
    mp.has_z = has_z;
    mp.z_col = z_col;
    const int cmap_raw = pts.colormap.empty() ? 0 : caliper_ui::lookup_ui_colormap_id(pts.colormap);
    const int cmap_id = cmap_raw >= 0 ? cmap_raw : 0;

    std::uint64_t digest = fnv1a_init();
    const std::uint8_t tag = 3u;
    fnv1a_mix(digest, tag);
    fnv1a_mix(digest, is_3d);
    mix_source(digest, mp, has_color_col, color_col);
    fnv1a_mix(digest, has_size_col);
    fnv1a_mix(digest, size_col);
    fnv1a_mix(digest, uniform_col);
    fnv1a_mix(digest, size_px);
    const bool explicit_cmap = mix_colormap(digest, cmap_id, pts);

    if (const auto it = part_digests.find(pkey); it != part_digests.end() && it->second == digest)
        return;

    const std::size_t comps = is_3d ? 3u : 2u;
    std::vector<float> pos;
    const float* pos_ptr = nullptr;
    std::size_t pos_bytes = 0;

    enum class ColorMode { Flat, Values, PackedRgba, ClassIds };
    ColorMode color_mode = ColorMode::Flat;
    if (has_color_col) {
        const caliper_ui::UiRawDType cdt = source_column_dtype(pts.source, color_col);
        if (explicit_cmap || caliper_ui::ui_raw_dtype_is_float(cdt) || pts.source.table_rows != nullptr) {
            color_mode = ColorMode::Values;
        } else if (cdt == caliper_ui::UiRawDType::u32) {
            color_mode = ColorMode::PackedRgba;
        } else {
            color_mode = ColorMode::ClassIds;
        }
    }

    std::vector<float> vals;
    std::vector<std::uint8_t> col_bytes;
    std::vector<std::int32_t> class_ids;
    std::vector<float> radii;

    if (color_mode == ColorMode::Values)
        vals.resize(n);
    else if (color_mode == ColorMode::PackedRgba)
        col_bytes.resize(n * 4u);
    else if (color_mode == ColorMode::ClassIds)
        class_ids.resize(n);
    if (has_size_col)
        radii.resize(n);

    SourceBounds bounds(is_3d);
    float lo_val = std::numeric_limits<float>::infinity();
    float hi_val = -std::numeric_limits<float>::infinity();

    const bool dense_f32 =
        pts.source.data != nullptr &&
        pts.source.table_rows == nullptr &&
        pts.source.row_stride == 0 &&
        pts.source.field_offsets.empty() &&
        pts.source.dtype == caliper_ui::UiRawDType::f32;

    const bool direct_pos =
        dense_f32 &&
        ((!is_3d && ncols == 2 && x_col == 0 && y_col == 1) ||
         (is_3d && has_z && ncols == 3 && x_col == 0 && y_col == 1 && z_col == 2));

    if (dense_f32) {
        const float* base = reinterpret_cast<const float*>(pts.source.data);
        if (direct_pos) {
            pos_ptr = base;
            pos_bytes = n * comps * sizeof(float);
            for (std::size_t i = 0; i < n; ++i) {
                const float* row = base + i * ncols;
                const float px = row[0];
                const float py = row[1];
                const float pz = is_3d ? row[2] : 0.0f;
                bounds.include(px, py, pz);
                if (color_mode == ColorMode::Values) {
                    const float cv = row[color_col];
                    vals[i] = cv;
                    if (std::isfinite(cv)) {
                        if (cv < lo_val) lo_val = cv;
                        if (cv > hi_val) hi_val = cv;
                    }
                }
                if (has_size_col)
                    radii[i] = std::max(0.0f, row[size_col]);
            }
        } else {
            pos.resize(n * comps);
            pos_ptr = pos.data();
            pos_bytes = pos.size() * sizeof(float);
            float* out_p = pos.data();
            for (std::size_t i = 0; i < n; ++i) {
                const float* row = base + i * ncols;
                const float px = row[x_col];
                const float py = row[y_col];
                const float pz = (is_3d && has_z) ? row[z_col] : 0.0f;
                out_p[i * comps + 0] = px;
                out_p[i * comps + 1] = py;
                if (is_3d)
                    out_p[i * comps + 2] = pz;
                bounds.include(px, py, pz);
                if (color_mode == ColorMode::Values) {
                    const float cv = row[color_col];
                    vals[i] = cv;
                    if (std::isfinite(cv)) {
                        if (cv < lo_val) lo_val = cv;
                        if (cv > hi_val) hi_val = cv;
                    }
                }
                if (has_size_col)
                    radii[i] = std::max(0.0f, row[size_col]);
            }
        }
    } else {
        pos.resize(n * comps);
        pos_ptr = pos.data();
        pos_bytes = pos.size() * sizeof(float);
        bool classes_valid = (color_mode == ColorMode::ClassIds);
        bool seen_class[256] = {};
        int distinct_classes = 0;

        for (std::size_t i = 0; i < n; ++i) {
            const float px = static_cast<float>(read_source_cell(pts.source, i, x_col, ncols));
            const float py = static_cast<float>(read_source_cell(pts.source, i, y_col, ncols));
            const float pz = (is_3d && has_z) ? static_cast<float>(read_source_cell(pts.source, i, z_col, ncols)) : 0.0f;
            pos[i * comps + 0] = px;
            pos[i * comps + 1] = py;
            if (is_3d)
                pos[i * comps + 2] = pz;
            bounds.include(px, py, pz);
            if (color_mode == ColorMode::Values) {
                const float cv = static_cast<float>(read_source_cell(pts.source, i, color_col, ncols));
                vals[i] = cv;
                if (std::isfinite(cv)) {
                    if (cv < lo_val) lo_val = cv;
                    if (cv > hi_val) hi_val = cv;
                }
            } else if (color_mode == ColorMode::PackedRgba) {
                const std::uint32_t c = read_source_u32(pts.source, i, color_col, ncols);
                col_bytes[i * 4 + 0] = static_cast<std::uint8_t>(c & 0xffu);
                col_bytes[i * 4 + 1] = static_cast<std::uint8_t>((c >> 8) & 0xffu);
                col_bytes[i * 4 + 2] = static_cast<std::uint8_t>((c >> 16) & 0xffu);
                col_bytes[i * 4 + 3] = static_cast<std::uint8_t>((c >> 24) & 0xffu);
            } else if (color_mode == ColorMode::ClassIds) {
                const double dv = read_source_cell(pts.source, i, color_col, ncols);
                const std::int32_t iv = std::isfinite(dv) ? static_cast<std::int32_t>(std::llround(dv)) : 0;
                class_ids[i] = iv;
                if (classes_valid) {
                    if (iv < 0 || iv > 255) {
                        classes_valid = false;
                    } else if (!seen_class[iv]) {
                        seen_class[iv] = true;
                        if (++distinct_classes > 16)
                            classes_valid = false;
                    }
                }
            }
            if (has_size_col) {
                const float sv = static_cast<float>(read_source_cell(pts.source, i, size_col, ncols));
                radii[i] = (std::isfinite(sv) && sv > 0.0f) ? sv : 0.0f;
            }
        }

        if (color_mode == ColorMode::ClassIds && !classes_valid) {
            color_mode = ColorMode::Values;
            vals.resize(n);
            for (std::size_t i = 0; i < n; ++i) {
                const float cv = static_cast<float>(class_ids[i]);
                vals[i] = cv;
                if (cv < lo_val) lo_val = cv;
                if (cv > hi_val) hi_val = cv;
            }
            class_ids.clear();
        }
    }

    caliper_net::wire::SceneUpdate u;
    u.seq = ++next_seq;
    u.path = path;
    u.part = CALIPER_NET_PART_POINTS;
    u.params = caliper_net::Json::object();

    u.arrays.push_back(caliper_net::wire::Section::make(
        "positions",
        CALIPER_NET_DTYPE_F32,
        {static_cast<std::int64_t>(n), static_cast<std::int64_t>(comps)},
        pos_ptr,
        pos_bytes));

    if (color_mode == ColorMode::Values) {
        const double auto_lo = std::isfinite(lo_val) ? static_cast<double>(lo_val)
                                                     : std::numeric_limits<double>::quiet_NaN();
        const double auto_hi = std::isfinite(hi_val) ? static_cast<double>(hi_val)
                                                     : std::numeric_limits<double>::quiet_NaN();
        double eff_vmin = pts.vmin.has_value() ? static_cast<double>(*pts.vmin) : auto_lo;
        double eff_vmax = pts.vmax.has_value() ? static_cast<double>(*pts.vmax) : auto_hi;
        if (!pts.vmin.has_value() || !pts.vmax.has_value()) {
            if (!std::isfinite(eff_vmin) || !std::isfinite(eff_vmax)) {
                eff_vmin = 0.0;
                eff_vmax = 1.0;
            } else if (eff_vmin == eff_vmax) {
                eff_vmin -= 0.5;
                eff_vmax += 0.5;
            }
        }
        u.params.set("colormap", caliper_net::Json(static_cast<std::int64_t>(cmap_id)));
        u.params.set("vmin", caliper_net::Json(eff_vmin));
        u.params.set("vmax", caliper_net::Json(eff_vmax));
        u.arrays.push_back(caliper_net::wire::Section::make(
            "values",
            CALIPER_NET_DTYPE_F32,
            {static_cast<std::int64_t>(n)},
            vals.data(),
            vals.size() * sizeof(float)));
    } else if (color_mode == ColorMode::PackedRgba) {
        u.arrays.push_back(caliper_net::wire::Section::make(
            "colors",
            CALIPER_NET_DTYPE_U8,
            {static_cast<std::int64_t>(n), 4},
            col_bytes.data(),
            col_bytes.size()));
    } else if (color_mode == ColorMode::ClassIds) {
        u.arrays.push_back(caliper_net::wire::Section::make(
            "class_ids",
            CALIPER_NET_DTYPE_I32,
            {static_cast<std::int64_t>(n)},
            class_ids.data(),
            class_ids.size() * sizeof(std::int32_t)));
    } else {
        u.params.set("color", unpack_color_json(uniform_col));
    }

    if (has_size_col) {
        u.arrays.push_back(caliper_net::wire::Section::make(
            "radii",
            CALIPER_NET_DTYPE_F32,
            {static_cast<std::int64_t>(n)},
            radii.data(),
            radii.size() * sizeof(float)));
    }

    bounds.add_stats(u.params, lo_val, hi_val);

    std::string why;
    if (view.apply(u, &why)) {
        SceneView::BatchStyle st;
        st.size_px = has_size_col ? 0.0f : size_px;
        st.point_shape = caliper_scene::PointShape::Disc;
        view.set_style(path, st);
        part_digests[pkey] = digest;
    }
}

void StagedMarks::stage_lines_source(
    SceneView& view, bool is_3d, const caliper_ui::UiLookColors& look,
    std::string_view part_id, const caliper_ui::UiSceneSourceLines& lines) {
    const std::string path = luau_part_entity_path(part_id);
    const StagedMarkKey pkey{path, /*is_lines=*/true};

    std::size_t nrows = 0;
    std::size_t ncols = 0;
    if (!source_table_dims(lines.source, &nrows, &ncols))
        return;
    std::size_t n = std::min<std::size_t>(nrows, caliper_ui::limits::kSourceScenePointsMax);
    if (!lines.strip)
        n = (n / 2u) * 2u;
    if (n < 2)
        return;

    std::size_t x_col = 0;
    std::size_t y_col = 0;
    if (!resolve_default_axis_column(lines.source, lines.x, ncols, "x", 0, &x_col) ||
        !resolve_default_axis_column(lines.source, lines.y, ncols, "y", 1, &y_col)) {
        return;
    }

    bool has_z = false;
    std::size_t z_col = 0;
    if (is_3d) {
        if (lines.z.present()) {
            if (!resolve_source_column(lines.source, lines.z, ncols, &z_col))
                return;
            has_z = true;
        } else {
            for (std::size_t i = 0; i < lines.source.column_names.size() && i < ncols; ++i) {
                if (lines.source.column_names[i] == "z") {
                    z_col = i;
                    has_z = true;
                    break;
                }
            }
            if (!has_z && ncols >= 3 && x_col == 0 && y_col == 1 && lines.source.column_names.empty()) {
                z_col = 2;
                has_z = true;
            }
        }
    }

    bool has_color_col = false;
    std::size_t color_col = 0;
    if (lines.color_col.present()) {
        if (!resolve_source_column(lines.source, lines.color_col, ncols, &color_col))
            return;
        has_color_col = true;
    }

    const std::string resolved_source =
        lines.source.source_id.empty() ? std::string(part_id) : lines.source.source_id;
    const std::string resolved_key_space =
        lines.key_space.empty() ? resolved_source : lines.key_space;
    path_to_part[path] = std::string(part_id);
    path_to_source[path] = resolved_key_space;
    emitted_this_frame.insert(pkey);

    const std::uint32_t default_col =
        look.line ? look.line : sternbild::col::parchment;
    const std::uint32_t uniform_col = lines.color.value_or(default_col);
    const double width_px = std::clamp(static_cast<double>(lines.width.value_or(2.0f)), 0.5, 128.0);

    StagedMarkPart& mp = staged_marks[pkey];
    mp.entity = resolved_source;
    mp.key_space = resolved_key_space;
    mp.single_key = lines.key;
    mp.keys.clear();
    mp.is_lines = true;
    mp.strip = lines.strip;
    mp.is_source = true;
    mp.auto_highlight = lines.auto_highlight;
    mp.selectable = lines.selectable;
    mp.size_px = static_cast<float>(width_px);
    mp.count = n;
    mp.positions.clear();
    mp.source = lines.source;
    mp.ncols = ncols;
    mp.x_col = x_col;
    mp.y_col = y_col;
    mp.has_z = has_z;
    mp.z_col = z_col;
    const int cmap_raw = lines.colormap.empty() ? 0 : caliper_ui::lookup_ui_colormap_id(lines.colormap);
    const int cmap_id = cmap_raw >= 0 ? cmap_raw : 0;

    std::uint64_t digest = fnv1a_init();
    const std::uint8_t tag = 4u;
    fnv1a_mix(digest, tag);
    fnv1a_mix(digest, is_3d);
    fnv1a_mix(digest, lines.strip);
    fnv1a_mix(digest, width_px);
    mix_source(digest, mp, has_color_col, color_col);
    fnv1a_mix(digest, uniform_col);
    const bool explicit_cmap = mix_colormap(digest, cmap_id, lines);

    if (const auto it = part_digests.find(pkey); it != part_digests.end() && it->second == digest)
        return;

    const std::size_t comps = is_3d ? 3u : 2u;
    std::vector<float> pos;
    const float* pos_ptr = nullptr;
    std::size_t pos_bytes = 0;

    enum class LineColorMode { Flat, Values, PackedRgba };
    LineColorMode color_mode = LineColorMode::Flat;
    if (has_color_col) {
        const caliper_ui::UiRawDType cdt = source_column_dtype(lines.source, color_col);
        if (!explicit_cmap && cdt == caliper_ui::UiRawDType::u32 && lines.source.table_rows == nullptr)
            color_mode = LineColorMode::PackedRgba;
        else
            color_mode = LineColorMode::Values;
    }

    std::vector<float> vals;
    std::vector<std::uint8_t> col_bytes;
    if (color_mode == LineColorMode::Values)
        vals.resize(n);
    else if (color_mode == LineColorMode::PackedRgba)
        col_bytes.resize(n * 4u);

    SourceBounds bounds(is_3d);
    float lo_val = std::numeric_limits<float>::infinity();
    float hi_val = -std::numeric_limits<float>::infinity();

    const bool dense_f32 =
        lines.source.data != nullptr &&
        lines.source.table_rows == nullptr &&
        lines.source.row_stride == 0 &&
        lines.source.field_offsets.empty() &&
        lines.source.dtype == caliper_ui::UiRawDType::f32;
    const bool direct_pos =
        dense_f32 &&
        ((!is_3d && ncols == 2 && x_col == 0 && y_col == 1) ||
         (is_3d && has_z && ncols == 3 && x_col == 0 && y_col == 1 && z_col == 2));

    if (dense_f32) {
        const float* base = reinterpret_cast<const float*>(lines.source.data);
        if (direct_pos) {
            pos_ptr = base;
            pos_bytes = n * comps * sizeof(float);
            for (std::size_t i = 0; i < n; ++i) {
                const float* row = base + i * ncols;
                const float px = row[0];
                const float py = row[1];
                const float pz = is_3d ? row[2] : 0.0f;
                bounds.include(px, py, pz);
                if (color_mode == LineColorMode::Values) {
                    const float cv = row[color_col];
                    vals[i] = cv;
                    if (std::isfinite(cv)) {
                        if (cv < lo_val) lo_val = cv;
                        if (cv > hi_val) hi_val = cv;
                    }
                }
            }
        } else {
            pos.resize(n * comps);
            pos_ptr = pos.data();
            pos_bytes = pos.size() * sizeof(float);
            for (std::size_t i = 0; i < n; ++i) {
                const float* row = base + i * ncols;
                const float px = row[x_col];
                const float py = row[y_col];
                const float pz = (is_3d && has_z) ? row[z_col] : 0.0f;
                pos[i * comps + 0] = px;
                pos[i * comps + 1] = py;
                if (is_3d)
                    pos[i * comps + 2] = pz;
                bounds.include(px, py, pz);
                if (color_mode == LineColorMode::Values) {
                    const float cv = row[color_col];
                    vals[i] = cv;
                    if (std::isfinite(cv)) {
                        if (cv < lo_val) lo_val = cv;
                        if (cv > hi_val) hi_val = cv;
                    }
                }
            }
        }
    } else {
        pos.resize(n * comps);
        pos_ptr = pos.data();
        pos_bytes = pos.size() * sizeof(float);
        for (std::size_t i = 0; i < n; ++i) {
            const float px = static_cast<float>(read_source_cell(lines.source, i, x_col, ncols));
            const float py = static_cast<float>(read_source_cell(lines.source, i, y_col, ncols));
            const float pz = (is_3d && has_z) ? static_cast<float>(read_source_cell(lines.source, i, z_col, ncols)) : 0.0f;
            pos[i * comps + 0] = px;
            pos[i * comps + 1] = py;
            if (is_3d)
                pos[i * comps + 2] = pz;
            bounds.include(px, py, pz);
            if (color_mode == LineColorMode::Values) {
                const float cv = static_cast<float>(read_source_cell(lines.source, i, color_col, ncols));
                vals[i] = cv;
                if (std::isfinite(cv)) {
                    if (cv < lo_val) lo_val = cv;
                    if (cv > hi_val) hi_val = cv;
                }
            } else if (color_mode == LineColorMode::PackedRgba) {
                const std::uint32_t c = read_source_u32(lines.source, i, color_col, ncols);
                col_bytes[i * 4 + 0] = static_cast<std::uint8_t>(c & 0xffu);
                col_bytes[i * 4 + 1] = static_cast<std::uint8_t>((c >> 8) & 0xffu);
                col_bytes[i * 4 + 2] = static_cast<std::uint8_t>((c >> 16) & 0xffu);
                col_bytes[i * 4 + 3] = static_cast<std::uint8_t>((c >> 24) & 0xffu);
            }
        }
    }

    const std::int32_t strip_len = static_cast<std::int32_t>(n);
    caliper_net::wire::SceneUpdate u;
    u.seq = ++next_seq;
    u.path = path;
    u.part = CALIPER_NET_PART_LINES;
    u.params = caliper_net::Json::object();
    u.params.set("mode", caliper_net::Json(lines.strip ? CALIPER_NET_LINES_STRIPS : CALIPER_NET_LINES_SEGMENTS));
    u.params.set("width", caliper_net::Json(width_px));

    u.arrays.push_back(caliper_net::wire::Section::make(
        "positions",
        CALIPER_NET_DTYPE_F32,
        {static_cast<std::int64_t>(n), static_cast<std::int64_t>(comps)},
        pos_ptr,
        pos_bytes));

    if (lines.strip) {
        u.arrays.push_back(caliper_net::wire::Section::make(
            "strip_lengths",
            CALIPER_NET_DTYPE_I32,
            {1},
            &strip_len,
            sizeof(strip_len)));
    }

    if (color_mode == LineColorMode::Values) {
        const double auto_lo = std::isfinite(lo_val) ? static_cast<double>(lo_val)
                                                     : std::numeric_limits<double>::quiet_NaN();
        const double auto_hi = std::isfinite(hi_val) ? static_cast<double>(hi_val)
                                                     : std::numeric_limits<double>::quiet_NaN();
        double eff_vmin = lines.vmin.has_value() ? static_cast<double>(*lines.vmin) : auto_lo;
        double eff_vmax = lines.vmax.has_value() ? static_cast<double>(*lines.vmax) : auto_hi;
        if (!lines.vmin.has_value() || !lines.vmax.has_value()) {
            if (!std::isfinite(eff_vmin) || !std::isfinite(eff_vmax)) {
                eff_vmin = 0.0;
                eff_vmax = 1.0;
            } else if (eff_vmin == eff_vmax) {
                eff_vmin -= 0.5;
                eff_vmax += 0.5;
            }
        }
        // SceneView::apply decodes wire params colormap/vmin/vmax into Batch, and
        // ScenePieces::sync forwards range = 0 with Batch::vmin/vmax to lines@1.
        u.params.set("colormap", caliper_net::Json(static_cast<std::int64_t>(cmap_id)));
        u.params.set("vmin", caliper_net::Json(eff_vmin));
        u.params.set("vmax", caliper_net::Json(eff_vmax));
        u.arrays.push_back(caliper_net::wire::Section::make(
            "values",
            CALIPER_NET_DTYPE_F32,
            {static_cast<std::int64_t>(n)},
            vals.data(),
            vals.size() * sizeof(float)));
    } else if (color_mode == LineColorMode::PackedRgba) {
        u.arrays.push_back(caliper_net::wire::Section::make(
            "colors",
            CALIPER_NET_DTYPE_U8,
            {static_cast<std::int64_t>(n), 4},
            col_bytes.data(),
            col_bytes.size()));
    } else {
        u.params.set("color", unpack_color_json(uniform_col));
    }

    bounds.add_stats(u.params, lo_val, hi_val);

    std::string why;
    if (view.apply(u, &why))
        part_digests[pkey] = digest;
}

}  // namespace caliper_live_views
