// CPU reference for the generated colormaps. The immutable tables live
// for the process. Callers own the output bytes and can convert on any
// thread. An unknown colormap has no table.
#include "gpu/colormaps/colormap_ref.h"
#include "gpu/colormaps/colormap_coeffs.h"
#include "gpu/colormaps/colormap_tables.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace caliper_host {

// ---------------------------------------------------------------------------
// Colormap LUTs — generated once, shared by the CPU staging path AND the gfx
// tests' expected values (single source of truth for §16 pixel-exactness).
// ---------------------------------------------------------------------------
namespace {

inline uint32_t pack_rgba(float r, float g, float b) {
    auto q = [](float x) -> uint32_t {
        if (x < 0.0f) x = 0.0f;
        if (x > 1.0f) x = 1.0f;
        return (uint32_t)(x * 255.0f + 0.5f);
    };
    return q(r) | (q(g) << 8) | (q(b) << 16) | (0xffu << 24);
}

// viridis / magma: matplotlib-derived degree-6 polynomial fits (Matt Zucker,
// https://www.shadertoy.com/view/WlfXRN) — accurate to <2/255 vs matplotlib.
// c[k] holds the RGB coefficient of t^k for k = 0..6.
void gen_poly(uint32_t* lut, const float c[7][3]) {
    for (int i = 0; i < 256; ++i) {
        float t = i / 255.0f;
        float r = c[0][0], g = c[0][1], b = c[0][2], tp = 1.0f;
        for (int k = 1; k < 7; ++k) {
            tp *= t;
            r += c[k][0] * tp;
            g += c[k][1] * tp;
            b += c[k][2] * tp;
        }
        lut[i] = pack_rgba(r, g, b);
    }
}

// RdBu: ColorBrewer 11-class diverging anchors (from colormap_coeffs.h),
// piecewise-linear over t in [0,1].
void gen_rdbu(uint32_t* lut) {
    const auto& a = caliper_gfx::cmap::kRdbuAnchors;
    for (int i = 0; i < 256; ++i) {
        float p = (i / 255.0f) * 10.0f;    // 0..10 spans the 11 anchors
        int lo = (int)p; if (lo > 9) lo = 9;
        float f = p - (float)lo;
        float r = a[lo][0] + (a[lo + 1][0] - a[lo][0]) * f;
        float g = a[lo][1] + (a[lo + 1][1] - a[lo][1]) * f;
        float b = a[lo][2] + (a[lo + 1][2] - a[lo][2]) * f;
        lut[i] = pack_rgba(r / 255.0f, g / 255.0f, b / 255.0f);
    }
}

struct Luts {
    uint32_t viridis[256];
    uint32_t magma[256];
    uint32_t rdbu[256];
    Luts() {
        gen_poly(viridis, caliper_gfx::cmap::kViridisPoly);
        gen_poly(magma, caliper_gfx::cmap::kMagmaPoly);
        gen_rdbu(rdbu);
    }
};

const Luts& luts() { static const Luts L; return L; }

}  // namespace

const uint32_t* colormap_lut(int32_t cm) {
    switch (cm) {
        case CALIPER_CMAP_VIRIDIS: return luts().viridis;
        case CALIPER_CMAP_MAGMA:   return luts().magma;
        case CALIPER_CMAP_RDBU:    return luts().rdbu;
        default:
            return (cm >= 3 && cm < caliper_gfx::cmap::kBuiltinColormaps)
                ? caliper_gfx::cmap::builtin_lut(cm)
                : nullptr;
    }
}

void map_f32_to_rgba8(const float* src, int w, int h, const uint32_t* lut,
                      float vmin, float vmax, uint8_t* dst) {
    const float denom = vmax - vmin;
    const int n = w * h;
    for (int i = 0; i < n; ++i) {
        const float v = src[i];
        int idx;
        if (std::isnan(v)) {
            idx = 0;   // NaN -> index 0, never a misinterpreted texel
        } else {
            float t = (denom != 0.0f) ? (v - vmin) / denom : 0.0f;
            // A NaN t (an infinite end or span: inf / inf, or inf - inf) is index 0 too;
            // converting it to int below would be undefined.
            if (!(t >= 0.0f)) t = 0.0f;
            else if (t > 1.0f) t = 1.0f;
            idx = (int)(t * 255.0f + 0.5f);
            if (idx < 0) idx = 0;
            else if (idx > 255) idx = 255;
        }
        const uint32_t p = lut[idx];
        dst[i * 4 + 0] = (uint8_t)(p & 0xff);
        dst[i * 4 + 1] = (uint8_t)((p >> 8) & 0xff);
        dst[i * 4 + 2] = (uint8_t)((p >> 16) & 0xff);
        dst[i * 4 + 3] = (uint8_t)((p >> 24) & 0xff);
    }
}

namespace {

// Floats in their numeric order as unsigned keys (-inf lowest, +inf highest).
uint32_t float_key(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return (u & 0x80000000u) ? ~u : (u | 0x80000000u);
}
float key_float(uint32_t k) {
    const uint32_t u = (k & 0x80000000u) ? (k & 0x7fffffffu) : ~k;
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

// The reference's index of v, from the reference itself (an identity LUT).
int reference_index(float v, float vmin, float vmax) {
    static uint32_t ident[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) ident[i] = i;
        init = true;
    }
    uint8_t out[4];
    caliper_host::map_f32_to_rgba8(&v, 1, 1, ident, vmin, vmax, out);
    return out[0];
}

}  // namespace

uint32_t colormap_thresholds(float vmin, float vmax, float* T) {
    const float denom = vmax - vmin;
    // A zero width maps every value to index 0 (t = 0); so does an infinite or
    // NaN one (t is 0, or NaN, which the reference takes as index 0), which is
    // not monotone in v and so has no thresholds.
    if (!(denom != 0.0f) || !std::isfinite(denom)) return 0u;
    const bool inc = denom > 0.0f;
    const uint32_t lo_key = float_key(-INFINITY), hi_key = float_key(INFINITY);
    T[0] = 0.0f;
    for (int k = 1; k < 256; ++k) {
        uint32_t lo = lo_key, hi = hi_key;
        if (inc) {   // the first v with index >= k (+inf has 255)
            while (lo < hi) {
                const uint32_t mid = lo + (hi - lo) / 2;
                if (reference_index(key_float(mid), vmin, vmax) >= k) hi = mid; else lo = mid + 1;
            }
        } else {     // the last v with index >= k (-inf has 255)
            while (lo < hi) {
                const uint32_t mid = lo + (hi - lo + 1) / 2;
                if (reference_index(key_float(mid), vmin, vmax) >= k) lo = mid; else hi = mid - 1;
            }
        }
        T[k] = key_float(lo);
    }
    return inc ? 1u : 2u;
}

void expand_u8_to_rgba8(const uint8_t* src, int w, int h, int c, uint8_t* dst) {
    const int n = w * h;
    for (int i = 0; i < n; ++i) {
        const uint8_t* s = src + (size_t)i * c;
        uint8_t* d = dst + (size_t)i * 4;
        if (c == 1) {
            d[0] = d[1] = d[2] = s[0]; d[3] = 255;
        } else if (c == 3) {
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255;
        } else {  // c == 4
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
        }
    }
}

}  // namespace caliper_host
