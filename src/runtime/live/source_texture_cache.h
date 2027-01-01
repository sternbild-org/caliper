// The frame thread manages the source textures of one scene host.
// The host supplies the backend and frame number. A failed request returns an empty texture.
// Draw lists share a lease with the cache because they can outlive a texture replacement.
#pragma once

#include "compute/gfx/gfx.h"
#if defined(CALIPER_SCENE_COMPILER)
#include "runtime/draw/scene_compiler.h"
#endif
#include "gpu/colormaps/colormap_keys.h"
#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_live_views {

class SourceTextureCache {
public:
    using ResolvedTexture = caliper_ui::UiSceneProvider::ResolvedTexture;
    struct Result {
        ResolvedTexture texture;
        bool gpu_work = false;
    };

    SourceTextureCache();
    SourceTextureCache(const SourceTextureCache&) = delete;
    SourceTextureCache& operator=(const SourceTextureCache&) = delete;

    void begin_frame();
    void set_budget(std::size_t bytes);
    bool guard_exceeded() const { return source_texture_guard; }
    std::size_t memory(std::string_view panel) const;

    // A scalar image needs the colormap program. Color images use the backend directly.
    // Only a valid image advances the frame counter of a host without an ImGui context.
    Result resolve(caliper_gfx::Backend* gfx, const caliper_gfx::ProgramDesc* programs,
                   std::string_view panel_id, std::string_view widget_id,
                   const caliper_ui::UiSourceImageRequest& req, const std::function<int()>& frame);
    void collect(caliper_gfx::Backend* gfx, int cur_frame);
    // The host releases all resources before it replaces or destroys the backend.
    void release(caliper_gfx::Backend* gfx);

private:
    struct SourceTextureKey {
        std::string panel_id;
        std::string widget_id;
        std::uint64_t version = 0;
        bool operator<(const SourceTextureKey& o) const;
    };

    struct SourceTextureEntry {
        std::shared_ptr<const void> cache_lease = std::make_shared<int>(0);
        std::uint64_t data_digest = 0;
        std::uint64_t render_digest = 0;
        int width = 0;
        int height = 0;
        int channels = 0;
        float auto_vmin = 0.0f;
        float auto_vmax = 1.0f;
        caliper_gfx::Buffer values_buf;
        std::size_t values_buf_bytes = 0;
        caliper_gfx::Texture rgba_tex;
        caliper_gfx::BindGroup group0;
        int last_used_frame = 0;
        std::uint64_t last_used_seq = 0;
        std::weak_ptr<const void> source_owner;
        bool retained = false;
        std::string panel;
        std::size_t bytes() const;
    };

    struct DyingSourceTexture {
        std::string panel;
        std::size_t bytes = 0;
        std::shared_ptr<const void> cache_lease;
        int retired_frame = 0;
        caliper_gfx::BindGroup group0;
        caliper_gfx::Texture rgba_tex;
        caliper_gfx::Buffer values_buf;
    };

    void release_source_texture_entry(caliper_gfx::Backend* gfx, SourceTextureEntry& e);
    void retire_source_texture_resources(
        int cur_frame, caliper_gfx::BindGroup& group0, caliper_gfx::Texture& rgba_tex,
        caliper_gfx::Buffer& values_buf, std::shared_ptr<const void> cache_lease,
        std::string panel, std::size_t bytes);
    void retire_source_texture_entry(int cur_frame, SourceTextureEntry& e);
    void evict_stale_source_textures(caliper_gfx::Backend* gfx, int cur_frame, const SourceTextureKey& keep_key);
    bool ensure_colormap_pipeline(caliper_gfx::Backend* gfx, const caliper_gfx::ProgramDesc* programs);

    std::size_t source_texture_budget;
    bool source_texture_guard = false;
    std::map<SourceTextureKey, SourceTextureEntry> source_textures;
    std::vector<DyingSourceTexture> dying_source_textures;
#if defined(CALIPER_SCENE_COMPILER)
    caliper_draw::SceneCompute cmap_compile;
#endif
    caliper_gfx::Program cmap_program;
    caliper_gfx::Pipeline cmap_pipeline;
    caliper_gfx::BindGroup cmap_group1;
    caliper_gfx::cmap::KeyBlockCache cmap_keys{64};
    std::uint64_t use_seq = 0;
};

}  // namespace caliper_live_views
