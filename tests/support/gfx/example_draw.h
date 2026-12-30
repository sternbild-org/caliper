// Helpers of the draw tests over the pieces of example_pieces.h.
#pragma once

#include "runtime/draw/draw_runtime.h"

#include "example_pieces.h"

#include <algorithm>

namespace caliper_test_pieces {

// Native backends complete submissions in serial order. The later texture
// use covers both copies, including the depth read when the target has one.
inline bool wait_for_pick_readbacks(caliper_gfx::Backend& gfx, caliper_gfx::Texture ids, caliper_gfx::Texture depth) {
    return gfx.wait(std::max(gfx.last_use(ids), gfx.last_use(depth)));
}

// Packs params in the manifest's order, as the host packs Params.
inline std::vector<std::uint8_t> pack(const std::vector<double>& values, const cs::Piece& piece) {
    std::vector<std::uint8_t> out(piece.params.size() * 4, 0);
    for (std::size_t i = 0; i < piece.params.size() && i < values.size(); ++i) {
        std::uint32_t bits = 0;
        if (piece.params[i].type == cs::ParamType::f32) {
            const float f = float(values[i]);
            std::memcpy(&bits, &f, 4);
        } else {
            bits = std::uint32_t(std::int32_t(values[i]));
        }
        std::memcpy(out.data() + 4 * i, &bits, 4);
    }
    return out;
}

}  // namespace caliper_test_pieces
