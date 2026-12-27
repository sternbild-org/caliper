// The rasterizer decodes image options and converts Luau pixel arrays to RGBA.
// The piece thread owns the result. Invalid arguments raise a Luau error. The backend draws the image.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_vm.h"

#include "lua.h"

#include <cstdint>
#include <vector>

namespace caliper_ui {

struct DecodedUiImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint32_t> rgba;
    UiImageOptions opts;
};

UiImageOptions parse_ui_image_opts(
    lua_State* state,
    int opts_idx,
    const char* fn_name,
    const char* default_colormap = "greys");
DecodedUiImage parse_and_rasterize_ui_image(
    lua_State* state,
    UiVm::Impl* self,
    int first_arg,
    const char* fn_name);

}  // namespace caliper_ui
