// The frame thread owns the core and writes the ramp to the requested path.
// Return 2 if the canvas cannot attach and 1 for other errors.
// --8<-- [start:example]
#include <caliper/embed.hpp>
#include <vector>

int main(int argc, char** argv) {
    caliper::embed::Core core;
    if (!core.attach_offscreen(640, 400)) {
        return 2;
    }

    std::vector<float> grid(64 * 64);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            grid[y * 64 + x] = static_cast<float>(x + y) / 126.0f;
        }
    }
    auto tv = caliper::TensorView::from_vector(grid, {64, 64});

    caliper::embed::EmbedViewOptions vopts;
    vopts.cmap = "viridis";
    vopts.vmin = 0.0f;
    vopts.vmax = 1.0f;
    vopts.raw = true;

    if (!core.view_tensor("ramp", tv, vopts)) return 1;
    return core.render_png(argc > 1 ? argv[1] : "ramp.png") ? 0 : 1;
}
// --8<-- [end:example]
