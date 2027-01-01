#pragma once
// frame_textures.h: texture lifetimes of one Dear ImGui context. Frame thread only, on the
// current context. FrameTextures keeps the images of a frame alive until the next frame.
// list_owned_textures() gives a renderer backend that shuts down only textures that exist and
// that its context owns.

#include <imgui_internal.h>

#include <map>
#include <memory>

namespace caliper_ui {

// A raw ImTextureID does not own its image. Each context keeps its scene
// targets until submission. Metal retains encoded textures through GPU completion.
using FrameTextures = std::map<ImTextureID, std::shared_ptr<const void>>;

inline void release_frame_textures(ImGuiContext*, ImGuiContextHook* hook) {
    auto* textures = static_cast<FrameTextures*>(hook->UserData);
    if (hook->Type == ImGuiContextHookType_Shutdown) delete textures;
    else textures->clear();
}

inline FrameTextures* find_frame_textures(const ImGuiContext& context) {
    for (const auto& hook : context.Hooks)
        if (hook.Callback == release_frame_textures)
            return static_cast<FrameTextures*>(hook.UserData);
    return nullptr;
}

inline FrameTextures& frame_textures() {
    ImGuiContext* context = ImGui::GetCurrentContext();
    if (auto* textures = find_frame_textures(*context)) return *textures;

    auto* textures = new FrameTextures;
    ImGuiContextHook hook;
    hook.Callback = release_frame_textures;
    hook.UserData = textures;
    hook.Type = ImGuiContextHookType_NewFramePre;
    ImGui::AddContextHook(context, &hook);
    hook.Type = ImGuiContextHookType_Shutdown;
    ImGui::AddContextHook(context, &hook);
    return *textures;
}

// A renderer calls this just before it shuts down its ImGui backend, which destroys each
// texture of the context's platform list. Dear ImGui builds that list at the end of a frame
// (UpdateTexturesEndFrame in imgui.cpp). A context that shares a font atlas can end long after
// its last frame, and the atlas owner's frames free the pages that the atlas replaces. Thus the
// list is built again here: the pages of each atlas that this context owns, then its user
// textures. The pages of a shared atlas stay with their owner, which ends them, because a
// Vulkan descriptor set belongs to the pool of the backend that allocated it.
inline void list_owned_textures() {
    ImGuiContext& context = *ImGui::GetCurrentContext();
    auto& list = context.PlatformIO.Textures;
    list.clear();
    for (ImFontAtlas* atlas : context.FontAtlases)
        if (atlas->OwnerContext == &context)
            for (ImTextureData* tex : atlas->TexList) list.push_back(tex);
    for (ImTextureData* tex : context.UserTextures) list.push_back(tex);
}

}  // namespace caliper_ui
