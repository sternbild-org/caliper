#pragma once
// The scene panel of the entity tests: a surface with a hole, a loss line on the back wall of its data box, and points. The
// arrays are synthetic. The source and the event sink serve each runtime that draws the panel.
#include "protocol/env_gen.h"
#include "core/stores/export_service.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"

#include <core/session/event.h>
#include <core/session/resolve.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace blueprint_test {

inline constexpr int kRows = 128, kCols = 16;

inline const char* const kBlueprint = R"(caliper_blueprint = 4
[[source]]
id = "act"
catalog = "live:act"
[[source]]
id = "loss"
catalog = "metrics"
[[source]]
id = "marks"
catalog = "live:marks"
[[panel]]
id = "world"
primitive = "scene"
title = "Activation Terrain"
options = { up = "+z" }
[[panel.entity]]
path = "terrain"
draw = "surface"
bind = "act"
options = { colormap = "viridis" }
[[panel.entity]]
path = "loss"
draw = "lines"
bind = { x = "loss.step", z = "loss.value" }
options = { mode = "strip", y = "max", own = ["z"], width_px = 2.0 }
[[panel.entity]]
path = "marks"
draw = "points"
bind = "marks"
options = { colormap = "magma", size_px = 6.0 }
)";

inline double height_at(int r, int c) {
    if (r >= 84 && r < 96 && c >= 1 && c < 6) return NAN;   // the hole, on the slope that faces the camera
    return 1.2 + 0.8 * std::sin(r / 14.0) * std::cos(c / 3.0) + r / 160.0;
}

// The resolved arrays of the three entities, as the resolver gives them for a panel with entities.
inline PanelData world_data(int rows = kRows) {
    PanelData d;
    d.panel = "world";
    d.primitive = blueprint::Primitive::scene;
    std::vector<float> h(static_cast<size_t>(rows) * kCols);
    std::vector<float> x(static_cast<size_t>(rows));
    for (int r = 0; r < rows; ++r) {
        x[size_t(r)] = float(r * 16);
        for (int c = 0; c < kCols; ++c) h[size_t(r) * kCols + size_t(c)] = float(height_at(r, c));
    }
    caliper_builder::EntityData terrain;
    terrain.path = "terrain";
    terrain.generation = 1;
    terrain.slots = {f32("height", "act", {rows, kCols}, h), f32("x", "act", {rows}, x)};
    // The rows come from a window: their steps travel with the height.
    terrain.slots[0].steps = f32("steps", "act", {rows}, x).tensor;
    std::vector<double> step, loss;
    for (int r = 0; r < rows; ++r) {
        step.push_back(r * 16.0);
        loss.push_back(2.0 * std::exp(-r / 40.0) + 0.2);
    }
    caliper_builder::EntityData line;
    line.path = "loss";
    line.generation = 1;
    line.slots = {column("x", "loss.step", step), column("z", "loss.value", loss)};
    std::vector<float> pos, val;
    for (int k = 0; k < 24; ++k) {
        const int r = (k * 37) % rows, c = (k * 5) % kCols;
        const double hh = std::isfinite(height_at(r, c)) ? height_at(r, c) : 1.0;
        pos.insert(pos.end(), {float(r * 16), float(c), float(hh + 0.15)});
        val.push_back(float(k));
    }
    caliper_builder::EntityData marks;
    marks.path = "marks";
    marks.generation = 1;
    marks.slots = {f32("positions", "marks", {24, 3}, pos), f32("values", "marks", {24}, val)};
    d.entities = {terrain, line, marks};
    d.generation = 1;
    return d;
}

struct Source : caliper_host::BlueprintPanelSource {
    int rows = kRows;
    uint64_t rev = 1;
    PanelData resolve(const blueprint::Blueprint&, std::string_view) override { return world_data(rows); }
    uint64_t revision() const override { return rev; }
    uint64_t generation(const blueprint::Blueprint&, std::string_view) override { return 1; }
};

struct Events : caliper_builder::EventSink {
    std::vector<caliper_builder::Event> got;
    std::uint64_t push(caliper_builder::Event e) override {
        got.push_back(std::move(e));
        return got.size();
    }
};

inline void dump(const Image& img, const char* name) {
    if (const char* dir = std::getenv(caliper_env::kBlueprintTestDump); dir && *dir && !img.px.empty())
        caliper_host::export_write_png_atomic(std::string(dir) + "/" + name, img.px.data(), uint32_t(img.w),
                                              uint32_t(img.h));
}

}  // namespace blueprint_test
