// A replacement counts against the byte budget while a draw list still holds its predecessor.
#include "runtime/live/source_texture_cache.h"

#include "gpu/shaders/generated/programs.h"
#include "gpu/shaders/generated/uniforms.h"
#include "protocol/base/load_log.h"
#include "runtime/interface_engine/ui_colormap.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_raw_source.h"
#include "runtime/live/scene_digest.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace caliper_live_views {
namespace {

constexpr int kSourceTextureIdleEvictFrames = 120;
// Preserve the original widget cache bound for source bytes without history ownership.
constexpr std::size_t kMaxTransientSourceTextures = 32;
// The existing 32 widget slots each retain the default 64 source-history steps.
constexpr std::size_t kMaxCachedSourceTextures = 2048;
// Source texture residency uses the existing 64 MiB UI memory guard.
constexpr std::size_t kSourceTextureCacheBytes = 67108864;

std::uint8_t to_u8_channel(double v, bool is_float_dtype) {
    if (!std::isfinite(v))
        return 0u;
    const double scaled = is_float_dtype ? (v * 255.0) : v;
    return static_cast<std::uint8_t>(std::clamp(std::lround(scaled), 0l, 255l));
}

}  // namespace

SourceTextureCache::SourceTextureCache() : source_texture_budget(kSourceTextureCacheBytes) {}

void SourceTextureCache::begin_frame() {
    source_texture_guard = false;
}

void SourceTextureCache::set_budget(std::size_t bytes) {
    source_texture_budget = bytes;
}

std::size_t SourceTextureCache::memory(std::string_view panel) const {
    std::size_t bytes = 0;
    for (const auto& [key, entry] : source_textures)
        if (key.panel_id == panel) bytes += entry.bytes();
    for (const auto& entry : dying_source_textures)
        if (entry.panel == panel) bytes += entry.bytes;
    return bytes;
}

SourceTextureCache::Result SourceTextureCache::resolve(
    caliper_gfx::Backend* gfx,
    const caliper_gfx::ProgramDesc* programs,
    std::string_view panel_id,
    std::string_view widget_id,
    const caliper_ui::UiSourceImageRequest& req,
    const std::function<int()>& frame) {
    int width = 0;
    int height = 0;
    int channels = 0;
    bool chw = false;
    if (!caliper_ui::parse_ui_source_image_dims(
            req.source, /*scalar_only=*/false, &width, &height, &channels, &chw)) {
        return {};
    }
    const std::size_t npix = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t esz = caliper_ui::ui_raw_dtype_size(req.source.dtype);
    if (npix == 0 || esz == 0 || !req.source.data ||
        static_cast<std::size_t>(width) > caliper_ui::limits::kSourceTextureSideMax ||
        static_cast<std::size_t>(height) > caliper_ui::limits::kSourceTextureSideMax ||
        npix > caliper_ui::limits::kSourceTextureTexelsMax) {
        return {};
    }

    const int cur_frame = frame();
    std::uint64_t data_digest = fnv1a_init();
    fnv1a_mix_bytes(data_digest, req.source.source_id.data(), req.source.source_id.size());
    // Preparation can assign a new serial to the same immutable history bytes.
    // Owned versions use their storage identity and step instead.
    if (!req.source.owner) fnv1a_mix(data_digest, req.source.serial);
    fnv1a_mix(data_digest, req.source.step);
    const std::uintptr_t bytes_ptr = reinterpret_cast<std::uintptr_t>(req.source.data);
    fnv1a_mix(data_digest, bytes_ptr);
    fnv1a_mix(data_digest, req.source.byte_len);
    const std::uint8_t dt_u8 = static_cast<std::uint8_t>(req.source.dtype);
    fnv1a_mix(data_digest, dt_u8);
    fnv1a_mix(data_digest, width);
    fnv1a_mix(data_digest, height);
    fnv1a_mix(data_digest, channels);
    fnv1a_mix(data_digest, chw);
    fnv1a_mix(data_digest, req.col_major);

    std::uint64_t version = data_digest;
    fnv1a_mix_bytes(version, req.colormap.data(), req.colormap.size());
    fnv1a_mix(version, req.min_val.has_value());
    fnv1a_mix(version, req.min_val.value_or(0));
    fnv1a_mix(version, req.max_val.has_value());
    fnv1a_mix(version, req.max_val.value_or(0));
    const SourceTextureKey key{std::string(panel_id), std::string(widget_id), req.source.owner ? version : 0};
    evict_stale_source_textures(gfx, cur_frame, key);
    auto found = source_textures.find(key);
    if (found == source_textures.end() && req.source.owner) {
        // Range and colormap edits reuse an unleased rendering of the same source.
        // Only history versions need persistent allocations, not every intermediate style.
        const auto reusable = std::find_if(source_textures.begin(), source_textures.end(),
            [&](const auto& item) {
                const auto& e = item.second;
                return item.first.panel_id == key.panel_id && item.first.widget_id == key.widget_id &&
                    e.retained && !e.source_owner.expired() && e.data_digest == data_digest &&
                    e.cache_lease.use_count() == 1 && e.last_used_frame != cur_frame;
            });
        if (reusable != source_textures.end()) {
            auto node = source_textures.extract(reusable);
            node.key() = key;
            found = source_textures.insert(std::move(node)).position;
        }
    }
    if (found != source_textures.end() && found->second.retained && found->second.source_owner.expired()) {
        retire_source_texture_entry(cur_frame, found->second);
        source_textures.erase(found);
        found = source_textures.end();
    }
    // Replaced allocations stay alive until their draw lists release them.
    // Count the allocation peak, including those retired textures and buffers.
    const auto* previous = found == source_textures.end() ? nullptr : &found->second;
    std::size_t wanted = (!previous || !previous->rgba_tex || previous->width != width || previous->height != height)
        ? npix * 4u : 0;
    if (channels == 1 && (!previous || !previous->values_buf || previous->values_buf_bytes != npix * sizeof(float)))
        wanted += npix * sizeof(float);
    std::size_t resident_bytes = 0;
    for (const auto& [unused, cached] : source_textures) resident_bytes += cached.bytes();
    for (const auto& cached : dying_source_textures) resident_bytes += cached.bytes;
    const auto panel_bytes = memory(panel_id);
    if ((!previous && source_textures.size() >= kMaxCachedSourceTextures) ||
        wanted > kSourceTextureCacheBytes || resident_bytes > kSourceTextureCacheBytes - wanted ||
        wanted > source_texture_budget || panel_bytes > source_texture_budget - wanted) {
        source_texture_guard = true;
        return {};
    }
    SourceTextureEntry& e = source_textures[key];
    e.panel = panel_id;
    e.source_owner = req.source.owner;
    e.retained = bool(req.source.owner);
    e.last_used_frame = cur_frame;
    e.last_used_seq = ++use_seq;
    evict_stale_source_textures(gfx, cur_frame, key);

    const bool tex_size_changed = (!e.rgba_tex || e.width != width || e.height != height);
    const auto previous_render_digest = e.render_digest;
    if (tex_size_changed) {
        caliper_gfx::Buffer keep_buf;
        const auto bytes = e.rgba_tex ? std::size_t(e.width) * e.height * 4 : 0;
        retire_source_texture_resources(cur_frame, e.group0, e.rgba_tex, keep_buf, std::move(e.cache_lease), e.panel, bytes);
        e.cache_lease = std::make_shared<int>(0);
        e.rgba_tex = gfx->create_texture({
            static_cast<std::uint32_t>(width),
            static_cast<std::uint32_t>(height),
            caliper_gfx::Format::RGBA8Unorm,
            caliper_gfx::kSampled | caliper_gfx::kStorageTex | caliper_gfx::kCopyDstTex,
            "ui_source_tex",
        });
        if (!e.rgba_tex)
            return {};
        e.width = width;
        e.height = height;
        e.render_digest = 0;
    }

    if (channels == 1) {
        if (!ensure_colormap_pipeline(gfx, programs))
            return {};

        const std::size_t need_bytes = npix * sizeof(float);
        bool buf_recreated = false;
        if (!e.values_buf || e.values_buf_bytes != need_bytes) {
            caliper_gfx::Texture keep_tex;
            retire_source_texture_resources(cur_frame, e.group0, keep_tex, e.values_buf, {}, e.panel, e.values_buf_bytes);
            e.values_buf = gfx->create_buffer({
                need_bytes,
                caliper_gfx::kStorage | caliper_gfx::kCopyDst,
                false,
                "ui_source_values",
            });
            if (!e.values_buf)
                return {};
            e.values_buf_bytes = need_bytes;
            e.data_digest = 0;
            buf_recreated = true;
        }

        if (e.data_digest != data_digest || e.channels != 1 || buf_recreated) {
            caliper_load::Span upload{"gpu.upload", req.source.source_id};
            float auto_lo = std::numeric_limits<float>::infinity();
            float auto_hi = -std::numeric_limits<float>::infinity();

            if (req.source.dtype == caliper_ui::UiRawDType::f32 && !req.col_major) {
                const float* src_f32 = reinterpret_cast<const float*>(req.source.data);
                for (std::size_t i = 0; i < npix; ++i) {
                    const float v = src_f32[i];
                    if (std::isfinite(v)) {
                        if (v < auto_lo) auto_lo = v;
                        if (v > auto_hi) auto_hi = v;
                    }
                }
                if (!gfx->write_buffer(e.values_buf, 0, src_f32, need_bytes))
                    return {};
            } else {
                std::vector<float> tmp(npix);
                for (int r = 0; r < height; ++r) {
                    for (int c = 0; c < width; ++c) {
                        const std::size_t src_idx = req.col_major
                            ? (static_cast<std::size_t>(c) * static_cast<std::size_t>(height) + static_cast<std::size_t>(r))
                            : (static_cast<std::size_t>(r) * static_cast<std::size_t>(width) + static_cast<std::size_t>(c));
                        const float v = static_cast<float>(
                            caliper_ui::ui_raw_read_scalar(req.source.data + src_idx * esz, req.source.dtype));
                        const std::size_t dst_idx =
                            static_cast<std::size_t>(r) * static_cast<std::size_t>(width) + static_cast<std::size_t>(c);
                        tmp[dst_idx] = v;
                        if (std::isfinite(v)) {
                            if (v < auto_lo) auto_lo = v;
                            if (v > auto_hi) auto_hi = v;
                        }
                    }
                }
                if (!gfx->write_buffer(e.values_buf, 0, tmp.data(), need_bytes))
                    return {};
            }

            if (!std::isfinite(auto_lo) || !std::isfinite(auto_hi)) {
                auto_lo = 0.0f;
                auto_hi = 1.0f;
            } else if (auto_lo == auto_hi) {
                auto_lo -= 0.5f;
                auto_hi += 0.5f;
            }
            e.auto_vmin = auto_lo;
            e.auto_vmax = auto_hi;
            e.data_digest = data_digest;
            e.channels = 1;
            e.render_digest = 0;
        }

        if (!e.group0) {
            caliper_gfx::BindGroupDesc g0;
            g0.program = cmap_program;
            g0.group = 0;
            g0.entry_count = 3;
            g0.entries[0].binding = 0;
            g0.entries[0].buffer = caliper_gfx::kArena;
            g0.entries[1].binding = 1;
            g0.entries[1].buffer = e.values_buf;
            g0.entries[2].binding = 2;
            g0.entries[2].texture = e.rgba_tex;
            e.group0 = gfx->create_bind_group(g0);
            if (!e.group0)
                return {};
        }

        const int32_t cmap_raw = req.colormap.empty() ? 0 : caliper_ui::lookup_ui_colormap_id(req.colormap);
        const int32_t cmap_id = cmap_raw >= 0 ? cmap_raw : 0;
        float eff_vmin = req.min_val.has_value() ? static_cast<float>(*req.min_val) : e.auto_vmin;
        float eff_vmax = req.max_val.has_value() ? static_cast<float>(*req.max_val) : e.auto_vmax;
        if (!std::isfinite(eff_vmin) || !std::isfinite(eff_vmax)) {
            eff_vmin = 0.0f;
            eff_vmax = 1.0f;
        } else if (eff_vmin == eff_vmax) {
            eff_vmin -= 0.5f;
            eff_vmax += 0.5f;
        }

        std::uint64_t render_digest = data_digest;
        fnv1a_mix(render_digest, cmap_id);
        const std::uint32_t lo_bits = float_bits(eff_vmin);
        const std::uint32_t hi_bits = float_bits(eff_vmax);
        fnv1a_mix(render_digest, lo_bits);
        fnv1a_mix(render_digest, hi_bits);

        if (e.render_digest != render_digest) {
            const caliper_gfx::shaders::Cmap* block = cmap_keys.block(cmap_id, eff_vmin, eff_vmax);
            if (!block)
                block = cmap_keys.block(0, eff_vmin, eff_vmax);
            if (!block)
                return {};
            caliper_gfx::Frame f;
            const caliper_gfx::shaders::TexParams tp{
                static_cast<std::uint32_t>(width),
                static_cast<std::uint32_t>(height),
                0u,
                static_cast<std::uint32_t>(width),
            };
            const std::uint32_t offsets[2] = {
                f.uniform(&tp, sizeof(tp)),
                f.uniform(block, sizeof(*block)),
            };
            const caliper_gfx::BindGroup groups[2] = {e.group0, cmap_group1};
            const std::uint32_t prog_idx =
                static_cast<std::uint32_t>(caliper_gfx::shaders::ProgramId::colormap_texture);
            const std::uint16_t* wg =
                caliper_gfx::shaders::kProgramDescriptions[prog_idx].entries[0].workgroup_size;
            f.dispatch(
                cmap_pipeline,
                groups,
                offsets,
                (static_cast<std::uint32_t>(width) + wg[0] - 1u) / wg[0],
                (static_cast<std::uint32_t>(height) + wg[1] - 1u) / wg[1],
                1u);
            if (gfx->submit(std::move(f)) == 0)
                return {};
            e.render_digest = render_digest;
        }
    } else {
        if (e.data_digest != data_digest || e.channels != channels || e.render_digest != data_digest) {
            caliper_load::Span upload{"gpu.upload", req.source.source_id};
            const std::uint32_t row_bytes = static_cast<std::uint32_t>(width) * 4u;
            if (!chw && channels == 4 && req.source.dtype == caliper_ui::UiRawDType::u8) {
                if (!gfx->write_texture(e.rgba_tex, req.source.data, row_bytes))
                    return {};
            } else {
                std::vector<std::uint8_t> rgba(npix * 4u, 255u);
                const bool is_float = caliper_ui::ui_raw_dtype_is_float(req.source.dtype);
                for (std::size_t p = 0; p < npix; ++p) {
                    std::uint8_t px[4] = {0u, 0u, 0u, 255u};
                    for (int ch = 0; ch < channels; ++ch) {
                        const std::size_t elem_idx = chw
                            ? (static_cast<std::size_t>(ch) * npix + p)
                            : (p * static_cast<std::size_t>(channels) + static_cast<std::size_t>(ch));
                        px[ch] = to_u8_channel(
                            caliper_ui::ui_raw_read_scalar(req.source.data + elem_idx * esz, req.source.dtype),
                            is_float);
                    }
                    std::memcpy(rgba.data() + p * 4u, px, 4u);
                }
                if (!gfx->write_texture(e.rgba_tex, rgba.data(), row_bytes))
                    return {};
            }
            e.data_digest = data_digest;
            e.render_digest = data_digest;
            e.channels = channels;
        }
    }

    const std::uint64_t tid = gfx->imgui_texture_id(e.rgba_tex);
    Result result;
    result.gpu_work = tex_size_changed || e.render_digest != previous_render_digest;
    if (tid != 0)
        result.texture = ResolvedTexture{static_cast<ImTextureID>(tid), width, height, e.cache_lease};
    return result;
}

void SourceTextureCache::collect(caliper_gfx::Backend* gfx, int cur_frame) {
    if (dying_source_textures.empty())
        return;
    std::vector<DyingSourceTexture> to_release;
    std::size_t write = 0;
    for (std::size_t i = 0; i < dying_source_textures.size(); ++i) {
        DyingSourceTexture& d = dying_source_textures[i];
        if (d.retired_frame == cur_frame || d.cache_lease.use_count() > 1) {
            if (write != i)
                dying_source_textures[write] = d;
            ++write;
        } else {
            to_release.push_back(d);
        }
    }
    dying_source_textures.resize(write);
    if (gfx && !to_release.empty()) {
        for (DyingSourceTexture& d : to_release) {
            if (d.group0) gfx->release(d.group0);
        }
        for (DyingSourceTexture& d : to_release) {
            if (d.rgba_tex) gfx->release(d.rgba_tex);
            if (d.values_buf) gfx->release(d.values_buf);
        }
    }
}

void SourceTextureCache::release(caliper_gfx::Backend* gfx) {
    if (gfx) {
        for (DyingSourceTexture& d : dying_source_textures) {
            if (d.group0) gfx->release(d.group0);
        }
        for (DyingSourceTexture& d : dying_source_textures) {
            if (d.rgba_tex) gfx->release(d.rgba_tex);
            if (d.values_buf) gfx->release(d.values_buf);
        }
    }
    dying_source_textures.clear();
    for (auto& [k, e] : source_textures) {
        (void)k;
        release_source_texture_entry(gfx, e);
    }
    source_textures.clear();
    if (gfx) {
        if (cmap_group1) gfx->release(cmap_group1);
        if (cmap_pipeline) gfx->release(cmap_pipeline);
        if (cmap_program) gfx->release(cmap_program);
    }
    cmap_group1 = {};
    cmap_pipeline = {};
#if defined(CALIPER_SCENE_COMPILER)
    cmap_compile = {};
#endif
    cmap_program = {};
}

bool SourceTextureCache::SourceTextureKey::operator<(const SourceTextureKey& o) const {
    if (panel_id != o.panel_id) return panel_id < o.panel_id;
    if (widget_id != o.widget_id) return widget_id < o.widget_id;
    return version < o.version;
}

std::size_t SourceTextureCache::SourceTextureEntry::bytes() const {
    return (rgba_tex ? std::size_t(width) * height * 4 : 0) + values_buf_bytes;
}

void SourceTextureCache::release_source_texture_entry(caliper_gfx::Backend* gfx, SourceTextureEntry& e) {
    if (gfx) {
        if (e.group0) gfx->release(e.group0);
        if (e.rgba_tex) gfx->release(e.rgba_tex);
        if (e.values_buf) gfx->release(e.values_buf);
    }
    e.group0 = {};
    e.rgba_tex = {};
    e.values_buf = {};
    e.values_buf_bytes = 0;
    e.data_digest = 0;
    e.render_digest = 0;
    e.width = 0;
    e.height = 0;
    e.channels = 0;
}

void SourceTextureCache::retire_source_texture_resources(
    int cur_frame,
    caliper_gfx::BindGroup& group0,
    caliper_gfx::Texture& rgba_tex,
    caliper_gfx::Buffer& values_buf,
    std::shared_ptr<const void> cache_lease,
    std::string panel, std::size_t bytes) {
    if (!group0 && !rgba_tex && !values_buf)
        return;
    dying_source_textures.push_back(DyingSourceTexture{
        std::move(panel), bytes, std::move(cache_lease), cur_frame, group0, rgba_tex, values_buf});
    group0 = {};
    rgba_tex = {};
    values_buf = {};
}

void SourceTextureCache::retire_source_texture_entry(int cur_frame, SourceTextureEntry& e) {
    const auto bytes = e.bytes();
    retire_source_texture_resources(cur_frame, e.group0, e.rgba_tex, e.values_buf, std::move(e.cache_lease), e.panel, bytes);
    e.values_buf_bytes = 0;
    e.data_digest = 0;
    e.render_digest = 0;
    e.width = 0;
    e.height = 0;
    e.channels = 0;
}

void SourceTextureCache::evict_stale_source_textures(caliper_gfx::Backend* gfx, int cur_frame, const SourceTextureKey& keep_key) {
    collect(gfx, cur_frame);
    for (auto it = source_textures.begin(); it != source_textures.end();) {
        const bool is_keep = !(it->first < keep_key) && !(keep_key < it->first);
        if (!is_keep && it->second.cache_lease.use_count() == 1 &&
            it->second.last_used_frame != cur_frame) {
            const int last = it->second.last_used_frame;
            if ((it->second.retained && it->second.source_owner.expired()) ||
                (!it->second.retained && (cur_frame < last || (cur_frame - last) > kSourceTextureIdleEvictFrames))) {
                retire_source_texture_entry(cur_frame, it->second);
                it = source_textures.erase(it);
                continue;
            }
        }
        ++it;
    }
    auto transient_count = [&]() -> std::size_t {
        return static_cast<std::size_t>(std::count_if(source_textures.begin(), source_textures.end(),
            [](const auto& item) { return !item.second.retained; }));
    };
    while (source_textures.size() > kMaxCachedSourceTextures || transient_count() > kMaxTransientSourceTextures) {
        const bool transient_over = transient_count() > kMaxTransientSourceTextures;
        auto victim = source_textures.end();
        for (auto it = source_textures.begin(); it != source_textures.end(); ++it) {
            if (transient_over && it->second.retained) continue;
            const bool is_keep = !(it->first < keep_key) && !(keep_key < it->first);
            if (is_keep || it->second.cache_lease.use_count() > 1 ||
                it->second.last_used_frame == cur_frame)
                continue;
            if (victim == source_textures.end() ||
                it->second.last_used_seq < victim->second.last_used_seq) {
                victim = it;
            }
        }
        if (victim == source_textures.end())
            break;
        retire_source_texture_entry(cur_frame, victim->second);
        source_textures.erase(victim);
    }
}

bool SourceTextureCache::ensure_colormap_pipeline(caliper_gfx::Backend* gfx, const caliper_gfx::ProgramDesc* programs) {
    if (cmap_program && cmap_pipeline && cmap_group1)
        return true;
    const std::uint32_t prog_idx = static_cast<std::uint32_t>(caliper_gfx::shaders::ProgramId::colormap_texture);
#if defined(CALIPER_SCENE_COMPILER)
    if (gfx->compile_device() &&
        !cmap_compile.prepare(*gfx, programs[prog_idx], cmap_program, cmap_pipeline)) return false;
#endif
    if (!cmap_program) {
        cmap_program = gfx->create_program(programs[prog_idx]);
        if (!cmap_program)
            return false;
    }
    if (!cmap_pipeline) {
        caliper_gfx::ComputePipelineDesc cd;
        cd.program = cmap_program;
        cd.entry = "cs_colormap_texture";
        cmap_pipeline = gfx->create_compute_pipeline(cd);
        if (!cmap_pipeline)
            return false;
    }
    if (!cmap_group1) {
        caliper_gfx::BindGroupDesc g1;
        g1.program = cmap_program;
        g1.group = 1;
        g1.entry_count = 1;
        g1.entries[0].binding = 1;
        g1.entries[0].buffer = caliper_gfx::kArena;
        cmap_group1 = gfx->create_bind_group(g1);
        if (!cmap_group1)
            return false;
    }
    return true;
}

}  // namespace caliper_live_views
