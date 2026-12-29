// Map scalar samples through a colormap or pack the color channels of each pixel.
#include "runtime/interface_engine/ui_source_image_rgba.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_colormap.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace caliper_ui {
namespace {

std::uint8_t to_u8_channel(double v, bool is_float_dtype) {
    if (!std::isfinite(v))
        return 0u;
    const double scaled = is_float_dtype ? (v * 255.0) : v;
    return static_cast<std::uint8_t>(std::clamp(std::lround(scaled), 0l, 255l));
}

}  // namespace

bool render_source_image_cpu_rgba(
    const UiSourceImageRequest& req,
    int* out_w,
    int* out_h,
    std::vector<std::uint8_t>* out_rgba) {
    int width = 0;
    int height = 0;
    int channels = 0;
    bool chw = false;
    if (!parse_ui_source_image_dims(req.source, /*scalar_only=*/false, &width, &height, &channels, &chw))
        return false;
    const std::size_t npix = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t esz = ui_raw_dtype_size(req.source.dtype);
    if (npix == 0 || esz == 0 || !req.source.data || npix > limits::kSourceTextureTexelsMax)
        return false;
    out_rgba->assign(npix * 4u, 255u);
    std::uint8_t* dst = out_rgba->data();

    if (channels == 1) {
        double lo = req.min_val.value_or(std::numeric_limits<double>::infinity());
        double hi = req.max_val.value_or(-std::numeric_limits<double>::infinity());
        if (!req.min_val.has_value() || !req.max_val.has_value()) {
            double auto_lo = std::numeric_limits<double>::infinity();
            double auto_hi = -std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < npix; ++i) {
                const double v = ui_raw_read_scalar(req.source.data + i * esz, req.source.dtype);
                if (std::isfinite(v)) {
                    auto_lo = std::min(auto_lo, v);
                    auto_hi = std::max(auto_hi, v);
                }
            }
            if (!req.min_val.has_value())
                lo = auto_lo;
            if (!req.max_val.has_value())
                hi = auto_hi;
        }
        if (!std::isfinite(lo) || !std::isfinite(hi)) {
            lo = 0.0;
            hi = 1.0;
        } else if (lo == hi) {
            lo -= 0.5;
            hi += 0.5;
        }
        const double inv_span = 1.0 / (hi - lo);
        const std::uint32_t* lut = lookup_ui_colormap_lut(req.colormap.empty() ? "viridis" : req.colormap);
        if (!lut)
            lut = lookup_ui_colormap_lut("viridis");
        for (int r = 0; r < height; ++r) {
            for (int c = 0; c < width; ++c) {
                const std::size_t src_idx = req.col_major
                    ? (static_cast<std::size_t>(c) * static_cast<std::size_t>(height) + static_cast<std::size_t>(r))
                    : (static_cast<std::size_t>(r) * static_cast<std::size_t>(width) + static_cast<std::size_t>(c));
                const double v = ui_raw_read_scalar(req.source.data + src_idx * esz, req.source.dtype);
                std::uint32_t px = lut ? lut[0] : 0xff000000u;
                if (std::isfinite(v) && lut) {
                    const double t = std::clamp((v - lo) * inv_span, 0.0, 1.0);
                    const int idx = std::clamp(static_cast<int>(t * 255.0 + 0.5), 0, 255);
                    px = lut[idx];
                }
                const std::size_t dst_off =
                    (static_cast<std::size_t>(r) * static_cast<std::size_t>(width) + static_cast<std::size_t>(c)) * 4u;
                std::memcpy(dst + dst_off, &px, 4u);
            }
        }
    } else {
        const bool is_float = ui_raw_dtype_is_float(req.source.dtype);
        const std::size_t plane = npix;
        for (std::size_t p = 0; p < npix; ++p) {
            std::uint8_t rgba[4] = {0u, 0u, 0u, 255u};
            for (int ch = 0; ch < channels; ++ch) {
                const std::size_t elem_idx = chw
                    ? (static_cast<std::size_t>(ch) * plane + p)
                    : (p * static_cast<std::size_t>(channels) + static_cast<std::size_t>(ch));
                rgba[ch] = to_u8_channel(
                    ui_raw_read_scalar(req.source.data + elem_idx * esz, req.source.dtype),
                    is_float);
            }
            std::memcpy(dst + p * 4u, rgba, 4u);
        }
    }

    *out_w = width;
    *out_h = height;
    return true;
}

}  // namespace caliper_ui
