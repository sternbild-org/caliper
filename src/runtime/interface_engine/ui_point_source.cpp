// Decode a dense tensor or a table with a byte offset and a type for each field.
#include "runtime/interface_engine/ui_point_source.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_limits.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace caliper_ui {

void source_points(const UiPlotSourcePoints& pts, bool three_d, std::uint32_t uniform_col, const EmitPoint& emit) {
    if (!pts.source.data || pts.source.byte_len == 0) return;
    const UiRawSource& src = pts.source;
    std::size_t nrows = 0;
    std::size_t ncols = 0;
    if (src.row_stride > 0 && !src.field_offsets.empty()) {
        const std::size_t max_rows = src.byte_len / src.row_stride;
        nrows = (!src.shape.empty() && src.shape[0] > 0)
            ? std::min(static_cast<std::size_t>(src.shape[0]), max_rows)
            : max_rows;
        ncols = src.field_offsets.size();
    } else if (src.shape.size() == 2 && src.shape[0] > 0 && src.shape[1] >= 2) {
        const std::size_t esz = ui_raw_dtype_size(src.dtype);
        if (esz == 0)
            return;
        ncols = static_cast<std::size_t>(src.shape[1]);
        const std::size_t stride = src.row_stride > 0 ? static_cast<std::size_t>(src.row_stride) : ncols * esz;
        nrows = std::min(static_cast<std::size_t>(src.shape[0]), src.byte_len / stride);
    }
    if (nrows == 0 || ncols < 2)
        return;

    auto resolve_col = [&](const UiColumnRef& ref, std::size_t fallback, bool required, std::size_t* out) -> bool {
        if (ref.index_1based.has_value()) {
            const int idx = *ref.index_1based;
            if (idx >= 1 && static_cast<std::size_t>(idx) <= ncols) {
                *out = static_cast<std::size_t>(idx - 1);
                return true;
            }
            return false;
        }
        if (!ref.name.empty()) {
            for (std::size_t i = 0; i < src.column_names.size() && i < ncols; ++i) {
                if (src.column_names[i] == ref.name) {
                    *out = i;
                    return true;
                }
            }
            return false;
        }
        if (required && fallback < ncols) {
            *out = fallback;
            return true;
        }
        return false;
    };

    std::size_t x_col = 0;
    std::size_t y_col = 1;
    if (!resolve_col(pts.x, 0, true, &x_col) || !resolve_col(pts.y, 1, true, &y_col))
        return;
    std::size_t z_col = 2;
    if (three_d && !resolve_col(pts.z, 2, true, &z_col)) return;
    std::size_t color_col = 0;
    const bool has_color_col = pts.color_col.present() && resolve_col(pts.color_col, 0, false, &color_col);
    std::size_t size_col = 0;
    const bool has_size_col = pts.size_col.present() && resolve_col(pts.size_col, 0, false, &size_col);

    auto read_f = [&](std::size_t row, std::size_t col) -> double {
        if (src.row_stride > 0 && col < src.field_offsets.size()) {
            const UiRawDType dt = col < src.field_dtypes.size() ? src.field_dtypes[col] : src.dtype;
            const std::size_t off = row * static_cast<std::size_t>(src.row_stride) + src.field_offsets[col];
            return off + ui_raw_dtype_size(dt) <= src.byte_len ? ui_raw_read_scalar(src.data + off, dt) : 0.0;
        }
        const std::size_t esz = ui_raw_dtype_size(src.dtype);
        const std::size_t stride = src.row_stride > 0 ? static_cast<std::size_t>(src.row_stride) : ncols * esz;
        const std::size_t off = row * stride + col * esz;
        return off + esz <= src.byte_len ? ui_raw_read_scalar(src.data + off, src.dtype) : 0.0;
    };
    auto read_u32 = [&](std::size_t row, std::size_t col) -> std::uint32_t {
        std::size_t off = 0;
        if (src.row_stride > 0 && col < src.field_offsets.size())
            off = row * static_cast<std::size_t>(src.row_stride) + src.field_offsets[col];
        else if (src.row_stride > 0)
            off = row * static_cast<std::size_t>(src.row_stride) + col * 4u;
        else
            off = (row * ncols + col) * 4u;
        if (off + 4u > src.byte_len)
            return 0u;
        std::uint32_t v = 0;
        std::memcpy(&v, src.data + off, 4u);
        return v;
    };

    const std::size_t cap = std::min<std::size_t>(nrows, limits::kSourceScenePointsMax);
    for (std::size_t i = 0; i < cap; ++i) {
        const double x = read_f(i, x_col), y = read_f(i, y_col);
        const double z = three_d ? read_f(i, z_col) : 0.0;
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
        const float sc = has_size_col ? static_cast<float>(read_f(i, size_col)) : 1.0f;
        emit(x, y, z, has_color_col ? read_u32(i, color_col) : uniform_col,
             std::isfinite(sc) && sc > 0.0f ? sc : 1.0f);
    }
}

}  // namespace caliper_ui
