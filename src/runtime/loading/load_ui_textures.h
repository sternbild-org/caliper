// The draw function measures the time for Dear ImGui texture uploads.
// Dear ImGui lets the renderer service its texture list before a draw.
#pragma once

#include "protocol/base/load_log.h"

#include <imgui.h>

namespace caliper_host {

// Gives each open request to `update`, in the order of the backends of Dear ImGui with their
// retirements. Only writes get a time span.
template <typename Update>
void update_textures(const ImVector<ImTextureData*>& textures, Update update) {
    for (auto* texture : textures) {
        if (texture->Status == ImTextureStatus_OK) continue;
        if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates) {
            caliper_load::Span upload{"gpu.upload", "ImGui texture"};
            update(texture);
        } else {
            update(texture);
        }
    }
}

template <typename Draw>
void draw_with_texture_timings(ImDrawData* data, void (*update)(ImTextureData*), Draw draw) {
    if (!caliper_load::file || !data->Textures || data->CmdLists.Size == 0 ||
        static_cast<int>(data->DisplaySize.x * data->FramebufferScale.x) <= 0 ||
        static_cast<int>(data->DisplaySize.y * data->FramebufferScale.y) <= 0) {
        draw();
        return;
    }

    auto* textures = data->Textures;
    update_textures(*textures, update);
    data->Textures = nullptr;  // The backend already received each request for this draw.
    draw();
    data->Textures = textures;
}

}  // namespace caliper_host
