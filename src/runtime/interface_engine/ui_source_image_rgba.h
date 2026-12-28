// Convert a tensor image to RGBA bytes for a CPU upload.
// Any thread can call this function. The caller owns the source and all outputs.
// Invalid dimensions or storage return false. The texture pool handles the upload.
#pragma once

#include <cstdint>
#include <vector>

namespace caliper_ui {

struct UiSourceImageRequest;

bool render_source_image_cpu_rgba(
    const UiSourceImageRequest& req,
    int* out_w,
    int* out_h,
    std::vector<std::uint8_t>* out_rgba);

}  // namespace caliper_ui
