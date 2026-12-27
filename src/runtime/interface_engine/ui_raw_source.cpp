// Raw reads use byte copies because the provider can supply unaligned storage.
#include "runtime/interface_engine/ui_raw_source.h"

#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_limits.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace caliper_ui {

bool resolve_ui_raw_source(const UiFrameInput& input, std::string_view slot, UiRawSource* out) {
    if (!out || slot.empty())
        return false;
    if (input.source_read) input.source_read(slot);
    if (input.source_resolver && input.source_resolver(slot, out))
        return true;
    const auto it = input.raw_sources.find(std::string(slot));
    if (it != input.raw_sources.end()) {
        *out = it->second;
        return true;
    }
    return false;
}

std::size_t ui_raw_dtype_size(UiRawDType dtype) {
    switch (dtype) {
        case UiRawDType::u8:
        case UiRawDType::i8:
        case UiRawDType::boolean: return 1;
        case UiRawDType::u16:
        case UiRawDType::i16:
        case UiRawDType::f16: return 2;
        case UiRawDType::u32:
        case UiRawDType::i32:
        case UiRawDType::f32: return 4;
        case UiRawDType::u64:
        case UiRawDType::i64:
        case UiRawDType::f64: return 8;
    }
    return 4;
}

bool ui_raw_dtype_is_float(UiRawDType dtype) {
    return dtype == UiRawDType::f16 || dtype == UiRawDType::f32 || dtype == UiRawDType::f64;
}

double ui_raw_read_scalar(const std::uint8_t* ptr, UiRawDType dtype) {
    switch (dtype) {
        case UiRawDType::u8: return static_cast<double>(ptr[0]);
        case UiRawDType::i8: return static_cast<double>(static_cast<std::int8_t>(ptr[0]));
        case UiRawDType::boolean: return ptr[0] != 0 ? 1.0 : 0.0;
        case UiRawDType::u16: {
            std::uint16_t v = 0;
            std::memcpy(&v, ptr, 2);
            return static_cast<double>(v);
        }
        case UiRawDType::i16: {
            std::int16_t v = 0;
            std::memcpy(&v, ptr, 2);
            return static_cast<double>(v);
        }
        case UiRawDType::f16: {
            std::uint16_t h = 0;
            std::memcpy(&h, ptr, 2);
            const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000u) << 16;
            const std::uint32_t exp = (h >> 10) & 0x1fu;
            const std::uint32_t mant = h & 0x03ffu;
            std::uint32_t bits = 0;
            if (exp == 0) {
                if (mant == 0) {
                    bits = sign;
                } else {
                    std::uint32_t m = mant;
                    std::uint32_t e = 127 - 14;
                    while ((m & 0x0400u) == 0) {
                        m <<= 1;
                        --e;
                    }
                    m &= 0x03ffu;
                    bits = sign | (e << 23) | (m << 13);
                }
            } else if (exp == 31) {
                bits = sign | 0x7f800000u | (mant << 13);
            } else {
                bits = sign | ((exp + (127 - 15)) << 23) | (mant << 13);
            }
            float f = 0.0f;
            std::memcpy(&f, &bits, 4);
            return static_cast<double>(f);
        }
        case UiRawDType::u32: {
            std::uint32_t v = 0;
            std::memcpy(&v, ptr, 4);
            return static_cast<double>(v);
        }
        case UiRawDType::i32: {
            std::int32_t v = 0;
            std::memcpy(&v, ptr, 4);
            return static_cast<double>(v);
        }
        case UiRawDType::f32: {
            float v = 0.0f;
            std::memcpy(&v, ptr, 4);
            return static_cast<double>(v);
        }
        case UiRawDType::u64: {
            std::uint64_t v = 0;
            std::memcpy(&v, ptr, 8);
            return static_cast<double>(v);
        }
        case UiRawDType::i64: {
            std::int64_t v = 0;
            std::memcpy(&v, ptr, 8);
            return static_cast<double>(v);
        }
        case UiRawDType::f64: {
            double v = 0.0;
            std::memcpy(&v, ptr, 8);
            return v;
        }
    }
    return 0.0;
}

bool parse_ui_source_image_dims(
    const UiRawSource& src,
    bool scalar_only,
    int* out_w,
    int* out_h,
    int* out_channels,
    bool* out_chw,
    std::string* out_err,
    std::uint64_t* out_side,
    std::uint64_t* out_texels) {
    auto fail = [&](std::string msg) -> bool {
        if (out_err)
            *out_err = std::move(msg);
        return false;
    };
    const std::size_t ndim = src.shape.size();
    if (ndim != 2 && ndim != 3)
        return fail("source tensor shape must be 2-D or 3-D");
    for (std::size_t i = 0; i < ndim; ++i) {
        if (src.shape[i] <= 0)
            return fail("source tensor shape dimensions must be positive");
    }

    std::int64_t h = 0;
    std::int64_t w = 0;
    int channels = 1;
    bool chw = false;

    if (ndim == 2) {
        h = src.shape[0];
        w = src.shape[1];
        channels = 1;
        chw = false;
    } else {
        const std::int64_t d0 = src.shape[0];
        const std::int64_t d1 = src.shape[1];
        const std::int64_t d2 = src.shape[2];
        if (d2 == 1) {
            h = d0;
            w = d1;
            channels = 1;
            chw = false;
        } else if (d0 == 1) {
            h = d1;
            w = d2;
            channels = 1;
            chw = false;
        } else if (!scalar_only && (d2 == 3 || d2 == 4)) {
            h = d0;
            w = d1;
            channels = static_cast<int>(d2);
            chw = false;
        } else if (!scalar_only && (d0 == 3 || d0 == 4)) {
            channels = static_cast<int>(d0);
            h = d1;
            w = d2;
            chw = true;
        } else {
            return fail(
                scalar_only
                    ? "source tensor 3-D shape must be {1, rows, cols} or {rows, cols, 1}"
                    : "source tensor 3-D shape must be {H,W,1}, {1,H,W}, {H,W,3|4}, or {3|4,H,W}");
        }
    }

    if (out_side) *out_side = static_cast<std::uint64_t>(std::max(w, h));
    // Saturate before multiplication for malformed dimensions on both builds.
    const std::uint64_t uw = static_cast<std::uint64_t>(w);
    const std::uint64_t uh = static_cast<std::uint64_t>(h);
    const std::uint64_t size = uw > UINT64_MAX / uh ? UINT64_MAX : uw * uh;
    if (out_texels) *out_texels = size;
    if (w > static_cast<std::int64_t>(limits::kSourceTextureSideMax) ||
        h > static_cast<std::int64_t>(limits::kSourceTextureSideMax)) {
        return fail(
            "source texture dimensions (" + std::to_string(w) + "x" + std::to_string(h) +
            ") exceed maximum side " + std::to_string(limits::kSourceTextureSideMax));
    }
    const std::uint64_t texels = static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h);
    if (texels > limits::kSourceTextureTexelsMax) {
        return fail(
            "source texture texels (" + std::to_string(texels) + ") exceed maximum " +
            std::to_string(limits::kSourceTextureTexelsMax));
    }
    const std::size_t elem_bytes = ui_raw_dtype_size(src.dtype);
    const std::uint64_t need_bytes = texels * static_cast<std::uint64_t>(channels) * elem_bytes;
    if (!src.data || src.byte_len < need_bytes) {
        return fail("source tensor byte buffer is shorter than its declared shape");
    }

    if (out_w) *out_w = static_cast<int>(w);
    if (out_h) *out_h = static_cast<int>(h);
    if (out_channels) *out_channels = channels;
    if (out_chw) *out_chw = chw;
    return true;
}

}  // namespace caliper_ui
