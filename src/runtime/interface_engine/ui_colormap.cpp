// The lookup tables use the same coefficients and palette as the renderer.
#include "runtime/interface_engine/ui_colormap.h"

#include "gpu/colormaps/colormap_coeffs.h"
#include "gpu/colormaps/colormap_tables.h"
#include "runtime/scene/scene_palette.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace caliper_ui {
namespace {

constexpr std::string_view kUiColormapNames[] = {
    "viridis", "magma", "rdbu", "greys",
    "cividis", "inferno", "plasma", "turbo",
    "twilight", "coolwarm", "batlow", "vik",
    "roma", "oslo", "lajolla", "berlin",
};

std::uint32_t pack_rgba(float r, float g, float b) {
    auto q = [](float x) -> std::uint32_t {
        if (x < 0.0f) x = 0.0f;
        if (x > 1.0f) x = 1.0f;
        return static_cast<std::uint32_t>(x * 255.0f + 0.5f);
    };
    return q(r) | (q(g) << 8) | (q(b) << 16) | (0xffu << 24);
}

void gen_poly(std::uint32_t* lut, const float c[7][3]) {
    for (int i = 0; i < 256; ++i) {
        const float t = i / 255.0f;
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

void gen_rdbu(std::uint32_t* lut) {
    const auto& a = caliper_gfx::cmap::kRdbuAnchors;
    for (int i = 0; i < 256; ++i) {
        const float p = (i / 255.0f) * 10.0f;
        int lo = static_cast<int>(p);
        if (lo > 9) lo = 9;
        const float f = p - static_cast<float>(lo);
        const float r = a[lo][0] + (a[lo + 1][0] - a[lo][0]) * f;
        const float g = a[lo][1] + (a[lo + 1][1] - a[lo][1]) * f;
        const float b = a[lo][2] + (a[lo + 1][2] - a[lo][2]) * f;
        lut[i] = pack_rgba(r / 255.0f, g / 255.0f, b / 255.0f);
    }
}

struct BuiltinUiColormaps {
    std::uint32_t viridis[256];
    std::uint32_t magma[256];
    std::uint32_t rdbu[256];
    std::uint32_t greys[256];

    BuiltinUiColormaps() {
        gen_poly(viridis, caliper_gfx::cmap::kViridisPoly);
        gen_poly(magma, caliper_gfx::cmap::kMagmaPoly);
        gen_rdbu(rdbu);
        for (std::uint32_t i = 0; i < 256; ++i)
            greys[i] = 0xff000000u | (i << 16) | (i << 8) | i;
    }
};

}  // namespace

std::uint32_t evaluate_ui_series_color(std::size_t index_1based) {
    // Matches Sternbild data pigments (smalt, verdigris, olive_ochre, madder, slate)
    // followed by the 16-color categorical palette (BlueprintColorKey / blueprint_palette_color).
    static constexpr std::uint32_t kHouse[5] = {
        0xffad7746u,  // smalt
        0xff9ca93cu,  // verdigris
        0xff247486u,  // olive_ochre
        0xff745aa3u,  // madder
        0xff4c5255u,  // slate
    };
    static constexpr std::uint32_t kPalette[16] = CALIPER_SCENE_PALETTE_INIT;
    const std::size_t idx = index_1based > 0 ? (index_1based - 1) : 0;
    return idx < 5 ? kHouse[idx] : kPalette[(idx - 5) % 16];
}

const std::uint32_t* lookup_ui_colormap_lut(std::string_view name) {
    static const BuiltinUiColormaps s_cmaps;
    if (name == "viridis") return s_cmaps.viridis;
    if (name == "magma") return s_cmaps.magma;
    if (name == "rdbu") return s_cmaps.rdbu;
    if (name == "greys") return s_cmaps.greys;
    if (name == "cividis") return caliper_gfx::cmap::k_cividis;
    if (name == "inferno") return caliper_gfx::cmap::k_inferno;
    if (name == "plasma") return caliper_gfx::cmap::k_plasma;
    if (name == "turbo") return caliper_gfx::cmap::k_turbo;
    if (name == "twilight") return caliper_gfx::cmap::k_twilight;
    if (name == "coolwarm") return caliper_gfx::cmap::k_coolwarm;
    if (name == "batlow") return caliper_gfx::cmap::k_batlow;
    if (name == "vik") return caliper_gfx::cmap::k_vik;
    if (name == "roma") return caliper_gfx::cmap::k_roma;
    if (name == "oslo") return caliper_gfx::cmap::k_oslo;
    if (name == "lajolla") return caliper_gfx::cmap::k_lajolla;
    if (name == "berlin") return caliper_gfx::cmap::k_berlin;
    return nullptr;
}

int lookup_ui_colormap_id(std::string_view name) {
    for (std::size_t i = 0; i < std::size(kUiColormapNames); ++i) {
        if (kUiColormapNames[i] == name)
            return static_cast<int>(i);
    }
    return -1;
}

const char* ui_colormap_names_text() {
    static const std::string names = [] {
        std::string text;
        for (const auto name : kUiColormapNames) {
            if (!text.empty()) text += ", ";
            text += name;
        }
        return text;
    }();
    return names.c_str();
}

bool evaluate_ui_colormap(std::string_view name, double t, std::uint32_t* out_rgba) {
    const std::uint32_t* lut = lookup_ui_colormap_lut(name);
    if (!lut || !out_rgba)
        return false;
    int idx = 0;
    if (!std::isnan(t)) {
        const double clamped = std::max(0.0, std::min(1.0, t));
        idx = static_cast<int>(clamped * 255.0 + 0.5);
        idx = std::max(0, std::min(255, idx));
    }
    *out_rgba = lut[idx];
    return true;
}

}  // namespace caliper_ui
