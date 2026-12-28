// Submit a piece to ImGui and collect its input and draw results.
#include "runtime/interface_engine/ui_imgui_internal.h"

#include "core/command_keys.gen.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_affine.h"
#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_clock.h"
#include "runtime/interface_engine/ui_context.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_controls.h"
#include "runtime/interface_engine/ui_imgui_images.h"
#include "runtime/interface_engine/ui_imgui_sliders.h"
#include "runtime/interface_engine/ui_input.h"
#include "runtime/interface_engine/ui_live.h"
#include "runtime/interface_engine/ui_point_source.h"
#include "runtime/interface_engine/ui_render_owner.h"
#include "runtime/interface_engine/ui_replay.h"
#include "runtime/interface_engine/ui_snapshot_filter.h"
#include "runtime/interface_engine/ui_theme_values.h"
#include "runtime/interface_engine/ui_vector_path.h"
#include "runtime/loading/load_frame.h"
#include "runtime/loading/loading_run.h"
#include "runtime/loading/view_loading.h"
#include "runtime/scene/label_layout.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/frame_textures.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/ui_recovery.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot3d_internal.h>
#include <implot_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace caliper_ui {

namespace cmd = caliper_builder::cmd;
namespace {

std::uint64_t fnv1a_init() {
    return 14695981039346656037ull;
}

void fnv1a_mix_bytes(std::uint64_t& h, const void* data, std::size_t n) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < n; ++i) {
        h ^= static_cast<std::uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
}

template <class T>
void fnv1a_mix(std::uint64_t& h, const T& v) {
    fnv1a_mix_bytes(h, &v, sizeof(T));
}

std::uint64_t source_image_request_digest(const UiSourceImageRequest& req) {
    std::uint64_t h = fnv1a_init();
    fnv1a_mix_bytes(h, req.source.source_id.data(), req.source.source_id.size());
    fnv1a_mix(h, req.source.serial);
    fnv1a_mix(h, req.source.step);
    const std::uintptr_t ptr_val = reinterpret_cast<std::uintptr_t>(req.source.data);
    fnv1a_mix(h, ptr_val);
    fnv1a_mix(h, req.source.byte_len);
    const std::uint8_t dt = static_cast<std::uint8_t>(req.source.dtype);
    fnv1a_mix(h, dt);
    const std::size_t rank = req.source.shape.size();
    fnv1a_mix(h, rank);
    for (std::int64_t d : req.source.shape)
        fnv1a_mix(h, d);
    fnv1a_mix_bytes(h, req.colormap.data(), req.colormap.size());
    const bool has_min = req.min_val.has_value();
    const bool has_max = req.max_val.has_value();
    const double vmin = req.min_val.value_or(0.0);
    const double vmax = req.max_val.value_or(0.0);
    fnv1a_mix(h, has_min);
    fnv1a_mix(h, vmin);
    fnv1a_mix(h, has_max);
    fnv1a_mix(h, vmax);
    fnv1a_mix(h, req.col_major);
    return h;
}

std::uint8_t to_u8_channel(double v, bool is_float_dtype) {
    if (!std::isfinite(v))
        return 0u;
    const double scaled = is_float_dtype ? (v * 255.0) : v;
    return static_cast<std::uint8_t>(std::clamp(std::lround(scaled), 0l, 255l));
}

bool render_source_image_cpu_rgba(
    const UiSourceImageRequest& req,
    int* out_w,
    int* out_h,
    std::vector<std::uint8_t>* out_rgba) {
    int width = 0;
    int height = 0;
    int channels = 0;
    bool chw = false;
    if (!parse_ui_source_image_dims(req.source, /*scalar_only=*/false, &width, &height, &channels, &chw))
        return false;
    const std::size_t npix = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t esz = ui_raw_dtype_size(req.source.dtype);
    if (npix == 0 || esz == 0 || !req.source.data || npix > limits::kSourceTextureTexelsMax)
        return false;
    out_rgba->assign(npix * 4u, 255u);
    std::uint8_t* dst = out_rgba->data();

    if (channels == 1) {
        double lo = req.min_val.value_or(std::numeric_limits<double>::infinity());
        double hi = req.max_val.value_or(-std::numeric_limits<double>::infinity());
        if (!req.min_val.has_value() || !req.max_val.has_value()) {
            double auto_lo = std::numeric_limits<double>::infinity();
            double auto_hi = -std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < npix; ++i) {
                const double v = ui_raw_read_scalar(req.source.data + i * esz, req.source.dtype);
                if (std::isfinite(v)) {
                    auto_lo = std::min(auto_lo, v);
                    auto_hi = std::max(auto_hi, v);
                }
            }
            if (!req.min_val.has_value())
                lo = auto_lo;
            if (!req.max_val.has_value())
                hi = auto_hi;
        }
        if (!std::isfinite(lo) || !std::isfinite(hi)) {
            lo = 0.0;
            hi = 1.0;
        } else if (lo == hi) {
            lo -= 0.5;
            hi += 0.5;
        }
        const double inv_span = 1.0 / (hi - lo);
        const std::uint32_t* lut = lookup_ui_colormap_lut(req.colormap.empty() ? "viridis" : req.colormap);
        if (!lut)
            lut = lookup_ui_colormap_lut("viridis");
        for (int r = 0; r < height; ++r) {
            for (int c = 0; c < width; ++c) {
                const std::size_t src_idx = req.col_major
                    ? (static_cast<std::size_t>(c) * static_cast<std::size_t>(height) + static_cast<std::size_t>(r))
                    : (static_cast<std::size_t>(r) * static_cast<std::size_t>(width) + static_cast<std::size_t>(c));
                const double v = ui_raw_read_scalar(req.source.data + src_idx * esz, req.source.dtype);
                std::uint32_t px = lut ? lut[0] : 0xff000000u;
                if (std::isfinite(v) && lut) {
                    const double t = std::clamp((v - lo) * inv_span, 0.0, 1.0);
                    const int idx = std::clamp(static_cast<int>(t * 255.0 + 0.5), 0, 255);
                    px = lut[idx];
                }
                const std::size_t dst_off =
                    (static_cast<std::size_t>(r) * static_cast<std::size_t>(width) + static_cast<std::size_t>(c)) * 4u;
                std::memcpy(dst + dst_off, &px, 4u);
            }
        }
    } else {
        const bool is_float = ui_raw_dtype_is_float(req.source.dtype);
        const std::size_t plane = npix;
        for (std::size_t p = 0; p < npix; ++p) {
            std::uint8_t rgba[4] = {0u, 0u, 0u, 255u};
            for (int ch = 0; ch < channels; ++ch) {
                const std::size_t elem_idx = chw
                    ? (static_cast<std::size_t>(ch) * plane + p)
                    : (p * static_cast<std::size_t>(channels) + static_cast<std::size_t>(ch));
                rgba[ch] = to_u8_channel(
                    ui_raw_read_scalar(req.source.data + elem_idx * esz, req.source.dtype),
                    is_float);
            }
            std::memcpy(dst + p * 4u, rgba, 4u);
        }
    }

    *out_w = width;
    *out_h = height;
    return true;
}

ImFont* font_or_current(ImFont* font) {
    return font ? font : ImGui::GetFont();
}

// Draw data of one window.
std::size_t window_draw_bytes(const ImGuiWindow* window) {
    if (!window || !window->DrawList)
        return 0;
    const ImDrawList* dl = window->DrawList;
    return static_cast<std::size_t>(dl->VtxBuffer.Size) * sizeof(ImDrawVert) +
           static_cast<std::size_t>(dl->IdxBuffer.Size) * sizeof(ImDrawIdx) +
           static_cast<std::size_t>(dl->CmdBuffer.Size) * sizeof(ImDrawCmd);
}

bool window_in_piece(const ImGuiWindow* window, const ImGuiWindow* body, bool include_overlays) {
    for (const ImGuiWindow* w = window; w; w = w->ParentWindow) {
        if (w == body || (include_overlays && (w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip))))
            return true;
    }
    return false;
}

bool triangle_overlaps(const ImRect& clip, ImVec2 a, ImVec2 b, ImVec2 c) {
    ImRect bounds(a, a);
    bounds.Add(b);
    bounds.Add(c);
    if (!clip.Overlaps(bounds) || ImTriangleArea(a, b, c) == 0.0f)
        return false;

    // The rectangle axes passed. For each triangle edge, the innermost
    // corner of the clip must be strictly on the interior side.
    if (!ImTriangleIsClockwise(a, b, c))
        std::swap(b, c);
    const auto reaches_inside = [&](ImVec2 p, ImVec2 q) {
        const ImVec2 normal(p.y - q.y, q.x - p.x);
        const ImVec2 corner(normal.x > 0 ? clip.Max.x : clip.Min.x,
                            normal.y > 0 ? clip.Max.y : clip.Min.y);
        return ImDot(normal, ImVec2(corner.x - p.x, corner.y - p.y)) > 0;
    };
    return reaches_inside(a, b) && reaches_inside(b, c) && reaches_inside(c, a);
}

bool limits_equal(const UiFrameLimits& a, const UiFrameLimits& b) {
    return a.max_source_bytes == b.max_source_bytes &&
           a.max_memory_bytes == b.max_memory_bytes &&
           a.max_frame_host_bytes == b.max_frame_host_bytes &&
           a.quality_frame_ms == b.quality_frame_ms &&
           a.max_commands == b.max_commands &&
           a.max_cmd_array_values == b.max_cmd_array_values &&
           a.max_cmd_buffer_bytes == b.max_cmd_buffer_bytes &&
           a.max_tensor_values == b.max_tensor_values &&
           a.max_table_rows == b.max_table_rows &&
           a.max_resource_elements == b.max_resource_elements &&
           a.max_scene_views == b.max_scene_views &&
           a.max_anim_channels == b.max_anim_channels &&
           a.max_area_depth == b.max_area_depth &&
           a.max_source_texture_side == b.max_source_texture_side &&
           a.max_source_texture_texels == b.max_source_texture_texels &&
           a.max_source_scene_points == b.max_source_scene_points;
}

}  // namespace

// The context keeps retired user textures registered until the renderer destroys them.
struct UiTextureRetirement {
    ImGuiContext* context = nullptr;
    std::vector<ImTextureData*> textures;

    void collect(bool shutdown) {
        for (auto it = textures.begin(); it != textures.end();) {
            ImTextureData* texture = *it;
            if (shutdown || texture->Status == ImTextureStatus_Destroyed) {
                ImGui::UnregisterUserTexture(texture);
                context->PlatformIO.Textures.find_erase(texture);
                IM_DELETE(texture);
                it = textures.erase(it);
            } else ++it;
        }
    }
};

namespace {
using RetirementOwner = std::shared_ptr<UiTextureRetirement>;
void collect_retired_textures(ImGuiContext*, ImGuiContextHook* hook) {
    auto* owner = static_cast<RetirementOwner*>(hook->UserData);
    const bool shutdown = hook->Type == ImGuiContextHookType_Shutdown;
    (*owner)->collect(shutdown);
    if (shutdown) {
        (*owner)->context = nullptr;
        delete owner;
    }
}

RetirementOwner texture_retirement() {
    ImGuiContext* context = ImGui::GetCurrentContext();
    for (const auto& hook : context->Hooks)
        if (hook.Type == ImGuiContextHookType_NewFramePre && hook.Callback == collect_retired_textures)
            return *static_cast<RetirementOwner*>(hook.UserData);
    auto state = std::make_shared<UiTextureRetirement>();
    state->context = context;
    auto* owner = new RetirementOwner(state);
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_NewFramePre;
    hook.Callback = collect_retired_textures;
    hook.UserData = owner;
    ImGui::AddContextHook(context, &hook);
    hook.Type = ImGuiContextHookType_Shutdown;
    ImGui::AddContextHook(context, &hook);
    return state;
}
}  // namespace

UiImageTexturePool::~UiImageTexturePool() {
    clear();
}

void UiImageTexturePool::clear() {
    used_source_textures_.clear();
    frame_bytes_ = 0;
    pinned_source_textures_.clear();
    discard_pending();
    auto retire = [&](ImTextureData* texture) {
        if (!texture) return;
        if (retirement_ && retirement_->context) {
            texture->WantDestroyNextFrame = true;
            retirement_->textures.push_back(texture);
        } else {
            // Context teardown follows renderer shutdown, which releases GPU objects.
            IM_DELETE(texture);
        }
    };
    for (Entry& entry : live_) retire(entry.tex);
    for (ImTextureData* texture : dying_) retire(texture);
    live_.clear();
    dying_.clear();
    retirement_.reset();
}

void UiImageTexturePool::prepare(ImGuiContext* destination) {
    if (retirement_ && retirement_->context != destination)
        clear();
}

void UiImageTexturePool::unpin_all() {
    pinned_source_textures_.clear();
    discard_pending();
    for (Entry& e : live_)
        e.pinned_by_cache = false;
}

void UiImageTexturePool::promote_pending() {
    pinned_source_textures_ = std::move(pending_source_textures_);
    for (auto& entry : live_) {
        entry.pinned_by_cache = entry.pinned_by_pending;
        entry.pinned_by_pending = false;
    }
}

void UiImageTexturePool::discard_pending() {
    pending_source_textures_.clear();
    for (auto& entry : live_) entry.pinned_by_pending = false;
}

void UiImageTexturePool::begin_frame() {
    used_source_textures_.clear();
    for (Entry& e : live_)
        e.used_this_frame = false;
    frame_bytes_ = 0;
}

void UiImageTexturePool::mark_used(Entry& e) {
    if (e.used_this_frame)
        return;
    e.used_this_frame = true;
    frame_bytes_ += static_cast<std::size_t>(e.w) * static_cast<std::size_t>(e.h) * sizeof(std::uint32_t);
}

ImTextureData* UiImageTexturePool::acquire(int w, int h, const std::uint32_t* rgba_pixels) {
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || !rgba_pixels)
        return nullptr;
    ImGuiContext* owner = UiPieceRenderOwner::context();
    if (!owner || !(owner->IO.BackendFlags & ImGuiBackendFlags_RendererHasTextures))
        return nullptr;

    // The renderer checks and retires image uploads on its own context.
    ImGuiContext* piece = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(owner);
    if (!retirement_) retirement_ = texture_retirement();
    ImGui::SetCurrentContext(piece);

    const std::size_t byte_count =
        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * sizeof(std::uint32_t);
    // 1. Prefer an exact pixel match (including textures pinned by last_good_frame)
    //    because read-only reuse neither mutates cached pixels nor allocates.
    for (Entry& e : live_) {
        if (!e.used_this_frame && e.w == w && e.h == h && e.tex != nullptr &&
            std::memcmp(e.tex->GetPixels(), rgba_pixels, byte_count) == 0) {
            mark_used(e);
            e.idle_frames = 0;
            return e.tex;
        }
    }

    // 2. Overwrite only an unpinned texture of matching dimensions so tentative
    //    attempts never mutate textures referenced by last_good_frame.
    for (Entry& e : live_) {
        if (!e.used_this_frame && !e.pinned_by_cache && !e.pinned_by_pending && e.w == w && e.h == h && e.tex != nullptr) {
            mark_used(e);
            e.idle_frames = 0;
            e.source_key.clear();
            e.source_digest = 0;
            std::memcpy(e.tex->GetPixels(), rgba_pixels, byte_count);
            if (e.tex->Status != ImTextureStatus_WantCreate) {
                const ImTextureRect full{
                    0,
                    0,
                    static_cast<unsigned short>(w),
                    static_cast<unsigned short>(h),
                };
                e.tex->UpdateRect = full;
                e.tex->Updates.clear();
                e.tex->Updates.push_back(full);
                e.tex->SetStatus(ImTextureStatus_WantUpdates);
            }
            return e.tex;
        }
    }

    ImTextureData* t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, w, h);
    std::memcpy(t->GetPixels(), rgba_pixels, byte_count);
    t->UseColors = true;
    ImGui::SetCurrentContext(owner);
    ImGui::RegisterUserTexture(t);
    ImGui::SetCurrentContext(piece);
    live_.push_back(Entry{t, w, h, false, false, false, 0});
    mark_used(live_.back());
    return t;
}

void UiImageTexturePool::retain_source_texture(std::shared_ptr<const void> lease) {
    if (lease)
        used_source_textures_.push_back(std::move(lease));
}

bool UiImageTexturePool::uploads_ready() const {
    for (const auto& e : live_)
        if ((e.pinned_by_cache || e.pinned_by_pending || e.used_this_frame) && e.tex && e.tex->Status != ImTextureStatus_OK) return false;
    return true;
}

void UiImageTexturePool::end_frame(bool keep_existing_pins, bool pin_used) {
    if (keep_existing_pins && pin_used)
        pending_source_textures_ = std::move(used_source_textures_);
    if (!keep_existing_pins)
        pinned_source_textures_ = pin_used ? std::move(used_source_textures_)
                                          : std::vector<std::shared_ptr<const void>>{};
    used_source_textures_.clear();
    if (pin_used)
        source_texture_bank_ ^= 1u;
    const int max_idle = (keep_existing_pins || pin_used) ? 1 : 0;
    for (std::size_t i = 0; i < live_.size();) {
        Entry& e = live_[i];
        bool keep = false;
        if (keep_existing_pins) {
            if (pin_used && e.used_this_frame) e.pinned_by_pending = true;
            if (e.pinned_by_cache || e.pinned_by_pending) {
                e.idle_frames = 0;
                keep = true;
            } else {
                ++e.idle_frames;
                keep = (e.idle_frames <= max_idle);
            }
        } else if (e.used_this_frame) {
            e.pinned_by_cache = pin_used;
            e.idle_frames = 0;
            keep = true;
        } else {
            e.pinned_by_cache = false;
            ++e.idle_frames;
            keep = (e.idle_frames <= max_idle);
        }

        if (!keep) {
            ImTextureData* t = e.tex;
            live_.erase(live_.begin() + static_cast<std::ptrdiff_t>(i));
            if (t) {
                t->WantDestroyNextFrame = true;
                dying_.push_back(t);
            }
        } else {
            ++i;
        }
    }
    const bool has_ctx = ImGui::GetCurrentContext() != nullptr;
    for (std::size_t i = 0; i < dying_.size();) {
        ImTextureData* t = dying_[i];
        const bool gone =
            !t ||
            t->Status == ImTextureStatus_Destroyed ||
            (t->TexID == ImTextureID_Invalid && t->Status != ImTextureStatus_OK);
        if (gone) {
            if (t) {
                if (has_ctx)
                    ImGui::UnregisterUserTexture(t);
                IM_DELETE(t);
            }
            dying_.erase(dying_.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

bool imgui_mouse_dragged_before_release(const ImGuiIO& io, int button) {
    if (button < 0 || button >= IM_ARRAYSIZE(io.MouseDragMaxDistanceSqr))
        return false;
    const float thresh = io.MouseDragThreshold;
    const float thresh_sq = thresh * thresh;
    if (io.MouseDragMaxDistanceSqr[button] >= thresh_sq)
        return true;
    if (ImGui::IsMousePosValid(&io.MousePos) && ImGui::IsMousePosValid(&io.MouseClickedPos[button])) {
        const float dx = io.MousePos.x - io.MouseClickedPos[button].x;
        const float dy = io.MousePos.y - io.MouseClickedPos[button].y;
        if (dx * dx + dy * dy >= thresh_sq)
            return true;
    }
    return false;
}

ImTextureData* UiImageTexturePool::resolve(
    std::string_view widget_key,
    const UiSourceImageRequest& req,
    int* out_w,
    int* out_h) {
    const std::uint64_t digest = source_image_request_digest(req);
    for (Entry& e : live_) {
        if (e.tex && e.source_key == widget_key && e.source_digest == digest) {
            e.idle_frames = 0;
            mark_used(e);
            if (out_w) *out_w = e.w;
            if (out_h) *out_h = e.h;
            return e.tex;
        }
    }
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> rgba;
    if (!render_source_image_cpu_rgba(req, &w, &h, &rgba))
        return nullptr;
    ImTextureData* tex = acquire(w, h, reinterpret_cast<const std::uint32_t*>(rgba.data()));
    if (!tex)
        return nullptr;
    for (Entry& e : live_) {
        if (e.tex == tex) {
            e.source_key = widget_key;
            e.source_digest = digest;
            break;
        }
    }
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return tex;
}

void UiPieceBody::start(ImGuiWindow& root) {
    // The private body has no background or border. Only its first BeginChild
    // can supply a scrollbar before the script starts.
    if ((!root.DrawList->VtxBuffer.empty() || !root.DrawList->IdxBuffer.empty()) &&
        (root.BeginCount != 1 || !(root.ScrollbarX || root.ScrollbarY)))
        return;
    root_ = &root;
    resume();
}

void UiPieceBody::resume() {
    if (root_)
        first_ = ImGui::GetCurrentWindowRead()->DrawList->VtxBuffer.Size;
}

void UiPieceBody::pause() {
    if (!root_) return;
    auto* window = ImGui::GetCurrentWindowRead();
    const auto* list = window->DrawList;
    const unsigned end = list->VtxBuffer.Size;
    if (end <= first_ || !ImGui::IsWindowChildOf(window, root_, false, false)) return;
    spans_[list].push_back({first_, end});
    bytes_ += sizeof(Span);
}

bool UiPieceBody::visible(const ImDrawData& data) const {
    for (const ImDrawList* list : data.CmdLists) {
        const auto found = spans_.find(list);
        if (found == spans_.end()) continue;
        const auto& spans = found->second;
        const unsigned index_count = list->IdxBuffer.Size;
        const unsigned vertex_count = list->VtxBuffer.Size;
        for (const auto& cmd : list->CmdBuffer) {
            if (cmd.UserCallback || !cmd.ElemCount) continue;
            if (cmd.IdxOffset > index_count || cmd.ElemCount > index_count - cmd.IdxOffset ||
                cmd.VtxOffset >= vertex_count) continue;
            ImRect clip(cmd.ClipRect);
            clip.ClipWith(root_->OuterRectClipped);
            if (clip.GetWidth() <= 0 || clip.GetHeight() <= 0) continue;
            const auto* indices = list->IdxBuffer.Data + cmd.IdxOffset;
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                const unsigned a = cmd.VtxOffset + indices[i];
                const unsigned b = cmd.VtxOffset + indices[i + 1];
                const unsigned c = cmd.VtxOffset + indices[i + 2];
                const unsigned first = std::min({a, b, c});
                const auto span = std::upper_bound(spans.begin(), spans.end(), first,
                    [](unsigned index, const Span& s) { return index < s.end; });
                if (span == spans.end() || first < span->first ||
                    std::max({a, b, c}) >= std::min(span->end, vertex_count))
                    continue;
                const auto& v = list->VtxBuffer;
                if (((v[a].col | v[b].col | v[c].col) & IM_COL32_A_MASK) &&
                    triangle_overlaps(clip, v[a].pos, v[b].pos, v[c].pos))
                    return true;
            }
        }
    }
    return false;
}

ImGuiUiBackend::ImGuiUiBackend(
    const UiLookColors& look,
    ImVec2 panel_min,
    ImVec2 panel_max,
    std::vector<UiWidgetRect>& widgets,
    std::string panel_id,
    UiSceneProvider* scene_provider,
    UiImageTexturePool* image_pool,
    bool include_overlays)
    : look_(look),
      panel_min_(panel_min),
      panel_max_(panel_max),
      widgets_(widgets),
      include_overlays_(include_overlays),
      panel_id_(std::move(panel_id)),
      scene_provider_(scene_provider),
      image_pool_(image_pool) {
    root_window_ = ImGui::GetCurrentContext() ? ImGui::GetCurrentWindow() : nullptr;
    root_base_bytes_ = window_draw_bytes(root_window_);
}

std::size_t ImGuiUiBackend::frame_host_bytes(bool exact) const {
    if (exact) {
        std::size_t draw = 0;
        if (root_window_) {
            // Popup and tooltip windows can be outside the panel's child tree.
            for (const ImGuiWindow* window : root_window_->Ctx->Windows) {
                if (window->Active && window_in_piece(window, root_window_, include_overlays_))
                    draw += window_draw_bytes(window);
            }
        }
        draw_bytes_ = draw > root_base_bytes_ ? draw - root_base_bytes_ : 0;
    } else if (ImGuiWindow* current = ImGui::GetCurrentContext() ? ImGui::GetCurrentWindow() : nullptr;
               root_window_ && window_in_piece(current, root_window_, include_overlays_)) {
        const std::size_t base = current == root_window_ ? root_base_bytes_ : 0;
        const std::size_t now = std::max(window_draw_bytes(current), base) - base;
        auto [it, inserted] = seen_draw_bytes_.try_emplace(current, 0);
        draw_bytes_ = draw_bytes_ - it->second + now;
        it->second = now;
    }
    std::size_t bytes = draw_bytes_ + widget_bytes_ + scene_.staged_bytes() + body_capture.bytes();
    bytes += vector_surface_.frame_bytes();
    if (image_pool_)
        bytes += image_pool_->frame_bytes();
    return bytes;
}

std::size_t ImGuiUiBackend::quad_bytes() const {
    return 4 * sizeof(ImDrawVert) + 6 * sizeof(ImDrawIdx);
}

std::size_t ImGuiUiBackend::text_bytes(std::string_view content, bool mono) {
    const std::size_t quad = quad_bytes();
    const auto quads = [quad](std::size_t bytes) {
        return bytes > static_cast<std::size_t>(-1) / quad ? static_cast<std::size_t>(-1) : bytes * quad;
    };
    // The same choice as text() below. Dear ImGui's TextEx draws a wrapped text, or one of at most
    // 2,000 bytes, with one RenderText call, which reserves one quad for each byte from the first
    // visible line to the end of the text (third_party/imgui/imgui_widgets.cpp, imgui_draw.cpp).
    // When the top line is visible, that is every byte. A wrap position that a container pushed
    // wraps the text too.
    const bool wrap = flow_.wraps_text(mono);
    ImGuiWindow* window = ImGui::GetCurrentWindowRead();
    if (wrap || content.size() <= 2000 || window == nullptr || window->DC.TextWrapPos >= 0.0f)
        return quads(content.size());
    // A longer text without wrapping draws only the lines that meet the clip rectangle, one RenderText
    // call for each line. The count takes those lines and two more on each side, because before_item()
    // can move the cursor by up to one row before the text draws.
    ImFont* font = mono ? look_.mono_font : look_.ui_font;
    const float size = mono ? (look_.mono_size > 0.0f ? look_.mono_size : 13.0f)
                            : (look_.ui_size > 0.0f ? look_.ui_size : 15.0f);
    if (font)
        ImGui::PushFont(font, size);
    const float line_height = ImGui::GetTextLineHeight();
    if (font)
        ImGui::PopFont();
    if (!(line_height > 0.0f))
        return quads(content.size());
    const double top = window->DC.CursorPos.y;
    const double first = std::floor((window->ClipRect.Min.y - top) / line_height) - 2.0;
    const double last = std::ceil((window->ClipRect.Max.y - top) / line_height) + 2.0;
    std::size_t bytes = 0;
    double line = 0.0;
    for (std::size_t pos = 0; pos <= content.size() && line <= last; line += 1.0) {
        std::size_t end = content.find('\n', pos);
        if (end == std::string_view::npos)
            end = content.size();
        if (line >= first)
            bytes += end - pos;
        pos = end + 1;
    }
    return quads(bytes);
}

ImGuiUiBackend::~ImGuiUiBackend() {
    if (key_mask_frame_active_) finish_key_mask_frame(false);
    scene_abort();
    canvas_unwind();
    if (plot_.active() && ImGui::GetCurrentContext() && ImGui::GetCurrentContext()->WithinFrameScope)
        plot_finish();
    plot_.restore_input_map();
}

void ImGuiUiBackend::before_item() {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    flow_.before_item();
}

void ImGuiUiBackend::record_last_item(const char* kind, const std::string& label) {
    const ImVec2 rmin = ImGui::GetItemRectMin();
    const ImVec2 rmax = ImGui::GetItemRectMax();
    record_rect_item(kind, label, rmin, rmax);
}

void ImGuiUiBackend::record_rect_item(const char* kind, const std::string& label, ImVec2 rmin, ImVec2 rmax) {
    widgets_.push_back(UiWidgetRect{
        kind,
        label,
        {rmin.x, rmin.y, rmax.x - rmin.x, rmax.y - rmin.y},
    });
    // Each record keeps a full copy of its label, also for an item out of view that draws nothing.
    const UiWidgetRect& w = widgets_.back();
    widget_bytes_ += sizeof(UiWidgetRect) + w.kind.capacity() + w.label.capacity();
}

namespace {

bool is_all_whitespace(std::string_view s) {
    for (unsigned char c : s) {
        if (!std::isspace(c))
            return false;
    }
    return true;
}

std::string sanitize_text_label(std::string_view s) {
    std::string out;
    out.reserve(std::min<std::size_t>(s.size(), 52));
    bool prev_space = true;
    for (unsigned char c : s) {
        if (std::isspace(c)) {
            if (!prev_space && out.size() < 48) {
                out.push_back(' ');
                prev_space = true;
            }
            continue;
        }
        if (out.size() >= 48) {
            out += "...";
            return out;
        }
        out.push_back(static_cast<char>(c));
        prev_space = false;
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

void push_unique_capped(std::vector<std::string>& dst, std::string msg, std::size_t cap = 64) {
    if (msg.empty() || dst.size() >= cap)
        return;
    if (std::find(dst.begin(), dst.end(), msg) == dst.end())
        dst.push_back(std::move(msg));
}

}  // namespace

void ImGuiUiBackend::record_text_item(
    std::string_view text,
    float x0,
    float y0,
    float x1,
    float y1,
    ImVec2 clip_min,
    ImVec2 clip_max,
    int region_id,
    bool check_vertical_clip,
    bool allow_outside_viewport) {
    if (text.empty() || is_all_whitespace(text))
        return;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1))
        return;
    if (x1 < x0)
        std::swap(x0, x1);
    if (y1 < y0)
        std::swap(y0, y1);
    if ((x1 - x0) <= 1.0f || (y1 - y0) <= 1.0f)
        return;
    if (text_items_.size() >= 2048)
        return;
    UiTextItem item;
    item.text = sanitize_text_label(text);
    if (item.text.empty())
        return;
    item.x0 = x0;
    item.y0 = y0;
    item.x1 = x1;
    item.y1 = y1;
    item.clip_x0 = clip_min.x;
    item.clip_y0 = clip_min.y;
    item.clip_x1 = clip_max.x;
    item.clip_y1 = clip_max.y;
    item.region_id = region_id;
    item.check_vertical_clip = check_vertical_clip;
    item.allow_outside_viewport = allow_outside_viewport;
    text_items_.push_back(std::move(item));
}

void ImGuiUiBackend::analyze_text_layout(
    std::vector<std::string>& clipped_out,
    std::vector<std::string>& overlap_out) const {
    const float clip_tol = static_cast<float>(limits::kLintTextClipTolerancePx);
    const float overlap_min = static_cast<float>(limits::kLintTextOverlapRatioMin);
    constexpr float kOverlapInsetPx = 1.5f;

    auto is_outside_viewport = [](const UiTextItem& item) -> bool {
        if (!item.allow_outside_viewport)
            return false;
        if (item.clip_x1 <= item.clip_x0 || item.clip_y1 <= item.clip_y0)
            return true;
        return item.x1 <= item.clip_x0 || item.x0 >= item.clip_x1 ||
               item.y1 <= item.clip_y0 || item.y0 >= item.clip_y1;
    };

    // 1. Clipped text check.
    for (const UiTextItem& item : text_items_) {
        if ((item.x1 - item.x0) <= 1.0f || (item.y1 - item.y0) <= 1.0f)
            continue;
        if (item.clip_x1 <= item.clip_x0 || item.clip_y1 <= item.clip_y0)
            continue;
        if (is_outside_viewport(item))
            continue;
        const float left_over = item.clip_x0 - item.x0;
        const float right_over = item.x1 - item.clip_x1;
        const float top_over = item.check_vertical_clip ? (item.clip_y0 - item.y0) : 0.0f;
        const float bottom_over = item.check_vertical_clip ? (item.y1 - item.clip_y1) : 0.0f;

        float best = left_over;
        const char* edge = "left";
        if (right_over > best) {
            best = right_over;
            edge = "right";
        }
        if (top_over > best) {
            best = top_over;
            edge = "top";
        }
        if (bottom_over > best) {
            best = bottom_over;
            edge = "bottom";
        }
        if (best > clip_tol) {
            char buf[256];
            std::snprintf(buf, sizeof buf, "\"%s\" extends %.1f px past %s edge", item.text.c_str(), best, edge);
            push_unique_capped(clipped_out, buf);
        }
    }

    // 2. Overlapping text check within the same region.
    const std::size_t n = text_items_.size();
    for (std::size_t i = 0; i < n; ++i) {
        const UiTextItem& a = text_items_[i];
        if (is_outside_viewport(a))
            continue;
        const float ax0 = a.x0 + kOverlapInsetPx;
        const float ay0 = a.y0 + kOverlapInsetPx;
        const float ax1 = a.x1 - kOverlapInsetPx;
        const float ay1 = a.y1 - kOverlapInsetPx;
        const float aw = ax1 - ax0;
        const float ah = ay1 - ay0;
        if (aw <= 1.0f || ah <= 1.0f)
            continue;
        const float area_a = aw * ah;

        for (std::size_t j = i + 1; j < n; ++j) {
            const UiTextItem& b = text_items_[j];
            if (is_outside_viewport(b))
                continue;
            if (a.region_id != b.region_id)
                continue;
            // Skip drop-shadow / faux-outline duplicate draws of identical text within 2 px.
            if (a.text == b.text &&
                std::fabs(a.x0 - b.x0) <= 2.0f &&
                std::fabs(a.y0 - b.y0) <= 2.0f) {
                continue;
            }
            const float bx0 = b.x0 + kOverlapInsetPx;
            const float by0 = b.y0 + kOverlapInsetPx;
            const float bx1 = b.x1 - kOverlapInsetPx;
            const float by1 = b.y1 - kOverlapInsetPx;
            const float bw = bx1 - bx0;
            const float bh = by1 - by0;
            if (bw <= 1.0f || bh <= 1.0f)
                continue;

            const float ix0 = std::max(ax0, bx0);
            const float iy0 = std::max(ay0, by0);
            const float ix1 = std::min(ax1, bx1);
            const float iy1 = std::min(ay1, by1);
            if (ix1 <= ix0 || iy1 <= iy0)
                continue;

            const float inter_area = (ix1 - ix0) * (iy1 - iy0);
            const float min_area = std::min(area_a, bw * bh);
            if (min_area > 0.0f && (inter_area / min_area) >= overlap_min) {
                push_unique_capped(overlap_out, "\"" + a.text + "\" overlaps \"" + b.text + "\"");
            }
        }
    }
}

UiCanvasInput ImGuiUiBackend::capture_canvas_input_from_flags(
    ImVec2 rmin,
    ImVec2 /*rmax*/,
    bool hovered,
    bool active,
    bool activated,
    bool deactivated,
    bool owns_wheel_y,
    bool owns_wheel_x) const {
    const ImGuiIO& io = ImGui::GetIO();
    const bool valid_mouse = ImGui::IsMousePosValid(&io.MousePos);

    UiCanvasInput inp;
    inp.hovered = hovered;
    inp.active = active;
    inp.x = valid_mouse ? (io.MousePos.x - rmin.x) : 0.0f;
    inp.y = valid_mouse ? (io.MousePos.y - rmin.y) : 0.0f;
    inp.dx = (hovered || active || deactivated) ? io.MouseDelta.x : 0.0f;
    inp.dy = (hovered || active || deactivated) ? io.MouseDelta.y : 0.0f;

    if (active || deactivated) {
        ImGuiMouseButton btn = ImGuiMouseButton_Left;
        if (active) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
                btn = ImGuiMouseButton_Left;
            else if (ImGui::IsMouseDown(ImGuiMouseButton_Right))
                btn = ImGuiMouseButton_Right;
            else if (ImGui::IsMouseDown(ImGuiMouseButton_Middle))
                btn = ImGuiMouseButton_Middle;
        } else {
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                btn = ImGuiMouseButton_Left;
            else if (ImGui::IsMouseReleased(ImGuiMouseButton_Right))
                btn = ImGuiMouseButton_Right;
            else if (ImGui::IsMouseReleased(ImGuiMouseButton_Middle))
                btn = ImGuiMouseButton_Middle;
        }
        if (ImGui::IsMousePosValid(&io.MouseClickedPos[btn])) {
            inp.origin_x = io.MouseClickedPos[btn].x - rmin.x;
            inp.origin_y = io.MouseClickedPos[btn].y - rmin.y;
            if (valid_mouse) {
                inp.drag_x = io.MousePos.x - io.MouseClickedPos[btn].x;
                inp.drag_y = io.MousePos.y - io.MouseClickedPos[btn].y;
            }
        } else {
            inp.origin_x = inp.x;
            inp.origin_y = inp.y;
        }
    } else {
        inp.origin_x = inp.x;
        inp.origin_y = inp.y;
    }

    inp.wheel = (owns_wheel_y && (hovered || active)) ? io.MouseWheel : 0.0f;
    inp.wheel_x = (owns_wheel_x && (hovered || active)) ? io.MouseWheelH : 0.0f;

    inp.down.left = (hovered || active) && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    inp.down.right = (hovered || active) && ImGui::IsMouseDown(ImGuiMouseButton_Right);
    inp.down.middle = (hovered || active) && ImGui::IsMouseDown(ImGuiMouseButton_Middle);

    const bool press_focus = hovered || active || activated;
    inp.pressed.left = press_focus && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    inp.pressed.right = press_focus && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    inp.pressed.middle = press_focus && ImGui::IsMouseClicked(ImGuiMouseButton_Middle);

    inp.dragging = inp.down.left &&
        (inp.active || (inp.drag_x * inp.drag_x + inp.drag_y * inp.drag_y) > 0.0f);

    auto is_clicked = [&](ImGuiMouseButton btn) -> bool {
        return deactivated && hovered && ImGui::IsMouseReleased(btn) &&
               !imgui_mouse_dragged_before_release(io, btn);
    };
    inp.clicked.left = is_clicked(ImGuiMouseButton_Left);
    inp.clicked.right = is_clicked(ImGuiMouseButton_Right);
    inp.clicked.middle = is_clicked(ImGuiMouseButton_Middle);

    inp.double_clicked.left = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    inp.double_clicked.right = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Right);
    inp.double_clicked.middle = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Middle);

    inp.released.left = (deactivated || hovered) && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    inp.released.right = (deactivated || hovered) && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    inp.released.middle = (deactivated || hovered) && ImGui::IsMouseReleased(ImGuiMouseButton_Middle);

    inp.mods.ctrl = (io.KeyMods & ImGuiMod_Ctrl) != 0;
    inp.mods.shift = (io.KeyMods & ImGuiMod_Shift) != 0;
    inp.mods.alt = (io.KeyMods & ImGuiMod_Alt) != 0;
    inp.mods.super = (io.KeyMods & ImGuiMod_Super) != 0;
    return inp;
}

UiCanvasInput ImGuiUiBackend::capture_last_item_canvas_input(ImVec2 rmin, ImVec2 rmax) const {
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool activated = ImGui::IsItemActivated();
    const bool deactivated = ImGui::IsItemDeactivated();
    const bool owns_wheel_y = ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const bool owns_wheel_x = ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    return capture_canvas_input_from_flags(
        rmin, rmax, hovered, active, activated, deactivated, owns_wheel_y, owns_wheel_x);
}

void ImGuiUiBackend::draw_rgba_image(
    ImDrawList* dl,
    ImVec2 clip_min,
    ImVec2 clip_max,
    ImVec2 rmin,
    ImVec2 rmax,
    int img_w,
    int img_h,
    const std::uint32_t* rgba_pixels,
    bool border) const {
    images::draw_rgba_image(
        image_pool_, look_.rule, dl, clip_min, clip_max, rmin, rmax, img_w, img_h, rgba_pixels, border);
}

bool ImGuiUiBackend::resolve_source_texture_ref(
    std::string_view widget_key,
    const UiSourceImageRequest& req,
    ImTextureRef* out_ref,
    int* out_w,
    int* out_h) const {
    if (!out_ref || !out_w || !out_h)
        return false;
    if (req.source.external_texture && req.source.shape.size() >= 2) {
        const int ew = static_cast<int>(req.source.shape[1]);
        const int eh = static_cast<int>(req.source.shape[0]);
        if (ew > 0 && eh > 0) {
            *out_ref = static_cast<ImTextureData*>(req.source.external_texture)->GetTexRef();
            *out_w = ew;
            *out_h = eh;
            return true;
        }
    }
    if (scene_provider_) {
        // A tentative frame uses the other GPU cache bank until its draw succeeds.
        // Thus a source update cannot alter textures in the last good frame.
        const std::string gpu_key = image_pool_ && !req.source.owner
            ? std::string(widget_key) + ":bank:" + std::to_string(image_pool_->source_texture_bank())
            : std::string(widget_key);
        const UiSceneProvider::ResolvedTexture gpu =
            scene_provider_->resolve_source_texture(panel_id_, gpu_key, req);
        if (gpu.ok()) {
            if (image_pool_)
                image_pool_->retain_source_texture(gpu.cache_lease);
            *out_ref = ImTextureRef(gpu.tex_id);
            *out_w = gpu.width;
            *out_h = gpu.height;
            return true;
        }
        if (scene_provider_->source_texture_guard_exceeded()) return false;
    }
    if (image_pool_) {
        int w = 0;
        int h = 0;
        if (ImTextureData* tex = image_pool_->resolve(widget_key, req, &w, &h)) {
            *out_ref = ImTextureRef(tex);
            *out_w = w;
            *out_h = h;
            return true;
        }
    }
    return false;
}

UiPickData ImGuiUiBackend::build_source_texel_pick(
    const UiSourceImageRequest& req,
    std::string_view fallback_entity,
    int img_w,
    int img_h,
    int channels,
    int tx,
    int ty) const {
    const int cx = std::clamp(tx, 0, std::max(0, img_w - 1));
    const int cy = std::clamp(ty, 0, std::max(0, img_h - 1));
    const std::int64_t texel_index =
        static_cast<std::int64_t>(cy) * static_cast<std::int64_t>(img_w) + static_cast<std::int64_t>(cx);

    const std::string resolved_space = !req.key_space.empty() ? req.key_space : req.source.source_id;
    UiPickData pk;
    pk.key = req.key.has_value() ? *req.key : UiPickKey::from_int(texel_index);
    pk.panel = panel_id_;
    pk.entity = req.source.source_id.empty() ? std::string(fallback_entity) : req.source.source_id;
    pk.space = resolved_space.empty() ? std::string("default") : resolved_space;
    pk.index = texel_index;
    pk.row = static_cast<std::int64_t>(cy);
    pk.column = static_cast<std::int64_t>(cx);
    pk.x = static_cast<double>(cx);
    pk.y = static_cast<double>(cy);
    pk.step = req.source.step;
    const std::size_t esz = ui_raw_dtype_size(req.source.dtype);
    if (channels == 1 && req.source.data && esz > 0) {
        const std::size_t src_idx = req.col_major
            ? (static_cast<std::size_t>(cx) * static_cast<std::size_t>(img_h) + static_cast<std::size_t>(cy))
            : static_cast<std::size_t>(texel_index);
        if ((src_idx + 1u) * esz <= req.source.byte_len) {
            const double val = ui_raw_read_scalar(req.source.data + src_idx * esz, req.source.dtype);
            if (std::isfinite(val))
                pk.value = val;
        }
    }
    return pk;
}

void ImGuiUiBackend::set_key_space_view(const std::map<std::string, UiKeySpaceSnapshot>* spaces) {
    key_spaces_ = spaces;
    if (scene_provider_)
        scene_provider_->set_key_spaces(spaces);
}

bool ImGuiUiBackend::begin_key_mask_frame() {
    key_mask_frame_active_ = !scene_provider_ || scene_provider_->begin_key_mask_frame();
    return key_mask_frame_active_;
}

void ImGuiUiBackend::finish_key_mask_frame(bool commit) {
    if (!key_mask_frame_active_ || (commit && defer_key_mask_commit)) return;
    if (scene_provider_) scene_provider_->finish_key_mask_frame(commit);
    key_mask_frame_active_ = false;
}

void ImGuiUiBackend::commit_key_mask_frame() {
    defer_key_mask_commit = false;
    finish_key_mask_frame(true);
}

bool ImGuiUiBackend::release_key_mask_frame() {
    defer_key_mask_commit = false;
    return std::exchange(key_mask_frame_active_, false);
}

std::uint64_t ImGuiUiBackend::key_mask_readback_bytes() const {
    return scene_provider_ ? scene_provider_->key_mask_readback_bytes() : 0;
}

UiSourceMarkPick ImGuiUiBackend::consume_last_mark_pick() {
    UiSourceMarkPick out = std::move(last_mark_pick_);
    last_mark_pick_ = UiSourceMarkPick{};
    return out;
}

void ImGuiUiBackend::mark_highlight_colors(
    bool hovered,
    bool selected,
    ImU32* ring_out,
    ImU32* halo_out) const {
    const ImU32 accent = look_.accent ? look_.accent : sternbild::col::bronze;
    const ImU32 focus = sternbild::col::focus;
    if (selected && hovered) {
        if (ring_out) *ring_out = accent;
        if (halo_out) *halo_out = sternbild::with_alpha(accent, 150);
    } else if (selected) {
        if (ring_out) *ring_out = accent;
        if (halo_out) *halo_out = sternbild::with_alpha(accent, 130);
    } else {
        if (ring_out) *ring_out = focus;
        if (halo_out) *halo_out = sternbild::with_alpha(focus, 72);
    }
}

std::shared_ptr<const caliper_pick::MaskSnapshot> ImGuiUiBackend::key_mask_snapshot(std::string_view space) {
    return scene_provider_ ? scene_provider_->key_mask_snapshot(space) : nullptr;
}

void ImGuiUiBackend::draw_key_highlight(
    ImDrawList* dl, std::string_view space, const UiPickKey& key, bool just_hovered, bool just_clicked,
    const std::function<void(bool, bool)>& emit) const {
    bool hovered = false, selected = false;
    query_key_highlight(space, key, just_hovered, just_clicked, &hovered, &selected);
    const auto number = key.as_int();
    if (!scene_provider_ || !dl || !number || *number < 0 || *number >= caliper_pick::kMaskKeysMax) {
        if (hovered || selected) emit(hovered, selected);
        return;
    }
    // Keep both outlines in the draw list. A later GPU gesture can change their colors
    // before ImGui submits the frame, without another script evaluation.
    const int first = dl->VtxBuffer.Size;
    emit(false, true);
    const int middle = dl->VtxBuffer.Size;
    emit(true, false);
    const int last = dl->VtxBuffer.Size;
    std::vector<ImU32> colors;
    colors.reserve(last - first);
    for (int i = first; i < last; ++i) colors.push_back(dl->VtxBuffer[i].col);
    const bool private_frame = UiPieceRenderOwner::context() != ImGui::GetCurrentContext();
    const auto live_vertices = private_frame
        ? UiPieceReplay::track_color_updates(dl) : std::weak_ptr<const void>{};
    auto update = [dl, first, middle, last, private_frame, live_vertices,
                   colors = std::move(colors)](bool hov, bool sel) {
        if ((private_frame && live_vertices.expired()) || dl->VtxBuffer.Size < last) return;
        for (int i = first; i < last; ++i) {
            const bool visible = i < middle ? sel : hov && !sel;
            dl->VtxBuffer[i].col = visible ? colors[i - first] : colors[i - first] & ~IM_COL32_A_MASK;
        }
    };
    update(hovered, selected);
    scene_provider_->track_key_highlight(space, key, std::move(update));
}

void ImGuiUiBackend::query_key_highlight(
    std::string_view space,
    const UiPickKey& key,
    bool just_hovered,
    bool just_clicked,
    bool* hovered_out,
    bool* selected_out) const {
    bool is_hov = just_hovered;
    bool is_sel = just_clicked;
    if (key_spaces_ && !space.empty() && !key.empty()) {
        const auto it = key_spaces_->find(std::string(space));
        if (it != key_spaces_->end()) {
            if (it->second.is_key_hovered(key))
                is_hov = true;
            if (it->second.is_key_selected(key))
                is_sel = true;
        }
    }
    if (scene_provider_) {
        if (const auto mask = scene_provider_->key_mask_snapshot(space); mask && mask->version) {
            if (const auto value = key.as_int(); value && *value >= 0 && *value < caliper_pick::kMaskKeysMax) {
                is_hov = just_hovered || mask->hovered == std::uint32_t(*value);
                is_sel = just_clicked || mask->selected(std::uint32_t(*value));
            }
        }
    }
    if (hovered_out) *hovered_out = is_hov;
    if (selected_out) *selected_out = is_sel;
}

void ImGuiUiBackend::draw_image_rect_highlights(
    ImDrawList* dl,
    ImVec2 clip_min,
    ImVec2 clip_max,
    ImVec2 rmin,
    ImVec2 rmax,
    std::string_view space,
    const std::optional<UiPickKey>& single_key,
    int img_w,
    int img_h,
    bool auto_highlight,
    const std::optional<UiPickData>& just_hovered,
    const std::optional<UiPickData>& just_clicked) const {
    images::draw_image_rect_highlights(
        *this, key_spaces_, dl, clip_min, clip_max, rmin, rmax,
        space, single_key, img_w, img_h, auto_highlight, just_hovered, just_clicked);
}

void ImGuiUiBackend::draw_image_quad_highlights(
    ImDrawList* dl,
    ImVec2 clip_min,
    ImVec2 clip_max,
    ImVec2 p0,
    ImVec2 p1,
    ImVec2 p2,
    ImVec2 p3,
    std::string_view space,
    const std::optional<UiPickKey>& single_key,
    int img_w,
    int img_h,
    bool auto_highlight,
    const std::optional<UiPickData>& just_hovered,
    const std::optional<UiPickData>& just_clicked) const {
    images::draw_image_quad_highlights(
        *this, key_spaces_, dl, clip_min, clip_max, p0, p1, p2, p3,
        space, single_key, img_w, img_h, auto_highlight, just_hovered, just_clicked);
}

void ImGuiUiBackend::draw_source_texture_rect(
    ImDrawList* dl,
    ImVec2 clip_min,
    ImVec2 clip_max,
    ImVec2 rmin,
    ImVec2 rmax,
    ImTextureRef tex_ref,
    int img_w,
    int img_h,
    bool border) const {
    images::draw_source_texture_rect(
        look_.rule, dl, clip_min, clip_max, rmin, rmax, tex_ref, img_w, img_h, border);
}

void ImGuiUiBackend::draw_source_texture_quad(
    ImDrawList* dl,
    ImVec2 clip_min,
    ImVec2 clip_max,
    ImVec2 p0,
    ImVec2 p1,
    ImVec2 p2,
    ImVec2 p3,
    ImTextureRef tex_ref,
    int img_w,
    int img_h,
    bool border) const {
    images::draw_source_texture_quad(
        look_.rule, dl, clip_min, clip_max, p0, p1, p2, p3, tex_ref, img_w, img_h, border);
}

namespace {

ImU32 look_color(ImU32 v, ImU32 fallback) {
    return v != 0 ? v : fallback;
}

}  // namespace

// ---- Layout helpers ---------------------------------------------------------

void ImGuiUiBackend::row_begin() {
    before_item();
    flow_.begin_group(true);
}

void ImGuiUiBackend::row_end() {
    group_end();
}

void ImGuiUiBackend::same_line(float offset, float spacing) {
    flow_.same_line(offset, spacing);
}

void ImGuiUiBackend::column_begin() {
    group_begin();
}

void ImGuiUiBackend::column_end() {
    group_end();
}

void ImGuiUiBackend::group_begin() {
    before_item();
    flow_.begin_group(false);
}

void ImGuiUiBackend::group_end() {
    clear_last_field_item();
    flow_.end_group();
}

void ImGuiUiBackend::field_row_begin(std::string_view label, std::optional<std::string_view> value_text) {
    before_item();
    fields_.begin(*this, look_, flow_, label, value_text);
}

void ImGuiUiBackend::field_row_end() {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    fields_.end(*this, look_, flow_);
}

void ImGuiUiBackend::separator() {
    before_item();
    ImGui::Separator();
}

void ImGuiUiBackend::spacing() {
    clear_last_field_item();
    ImGui::Spacing();
}

void ImGuiUiBackend::dummy(float w, float h) {
    before_item();
    ImGui::Dummy(ImVec2(std::max(0.0f, w), std::max(0.0f, h)));
}

void ImGuiUiBackend::indent_begin(float w) {
    if (w > 0.0f)
        ImGui::Indent(w);
}

void ImGuiUiBackend::indent_end(float w) {
    if (w > 0.0f)
        ImGui::Unindent(w);
}

void ImGuiUiBackend::disabled_begin(bool disabled) {
    finish_open_canvas_for_imgui();
    const bool tokens = disabled && control_chrome_;
    disabled_tokens_.push_back(tokens);
    if (tokens) {
        // The alpha must be 1 before BeginDisabled reads it, so that the tokens are not dimmed twice.
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, look_.faint ? look_.faint : sternbild::col::faint);
        ImGui::PushStyleColor(ImGuiCol_Border, look_.rule_faint ? look_.rule_faint : sternbild::col::rule_faint);
        ImGui::PushStyleColor(ImGuiCol_Button, 0);   // the chrome's disabled plate has no fill
        // A disabled slider or field has no fill either, and its grab is faint ink and not the accent.
        ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, 0);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, 0);
        ImGui::PushStyleColor(ImGuiCol_SliderGrab, look_.faint ? look_.faint : sternbild::col::faint);
        ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, look_.faint ? look_.faint : sternbild::col::faint);
    }
    ImGui::BeginDisabled(disabled);
}

void ImGuiUiBackend::disabled_end() {
    finish_open_canvas_for_imgui();
    ImGui::EndDisabled();
    if (!disabled_tokens_.empty()) {
        if (disabled_tokens_.back()) {
            ImGui::PopStyleColor(8);
            ImGui::PopStyleVar();
        }
        disabled_tokens_.pop_back();
    }
}

void ImGuiUiBackend::set_cursor_pos(float x, float y) {
    finish_open_canvas_for_imgui();
    ImGui::SetCursorScreenPos(ImVec2(panel_min_.x + x, panel_min_.y + y));
}

std::pair<float, float> ImGuiUiBackend::cursor_pos() {
    finish_open_canvas_for_imgui();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    return {pos.x - panel_min_.x, pos.y - panel_min_.y};
}

void ImGuiUiBackend::set_next_width(float w) {
    finish_open_canvas_for_imgui();
    ImGui::SetNextItemWidth(w);
}

float ImGuiUiBackend::text_width(std::string_view text, bool mono) const {
    if (text.empty())
        return 0.0f;
    ImFont* font = mono ? look_.mono_font : look_.ui_font;
    const float size = mono
        ? (look_.mono_size > 0.0f ? look_.mono_size : ImGui::GetFontSize())
        : (look_.ui_size > 0.0f ? look_.ui_size : ImGui::GetFontSize());
    if (font)
        return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.data(), text.data() + text.size()).x;
    return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
}

float ImGuiUiBackend::frame_height() const {
    return ImGui::GetFrameHeight();
}

float ImGuiUiBackend::text_line_height() const {
    return ImGui::GetTextLineHeight();
}

bool ImGuiUiBackend::item_hovered(bool allow_disabled) const {
    return fields_.hovered(allow_disabled);
}

bool ImGuiUiBackend::item_deactivated_after_edit() const {
    return fields_.deactivated_after_edit();
}

bool ImGuiUiBackend::scroll_begin(std::string_view id, float w, float h) {
    before_item();
    const std::string id_str = id.empty() ? std::string("##scroll") : std::string(id);
    body_capture.pause();
    const bool vis = ImGui::BeginChild(
        id_str.c_str(),
        ImVec2(w, h),
        ImGuiChildFlags_Borders,
        ImGuiWindowFlags_NoBackground);
    body_capture.resume();
    flow_.enter_column();
    text_regions_.enter_window(true);
    return vis;
}

void ImGuiUiBackend::scroll_end() {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    flow_.leave_scope();
    text_regions_.leave_window(true);
    body_capture.pause();
    ImGui::EndChild();
    body_capture.resume();
}

bool ImGuiUiBackend::area_begin(
    std::string_view id, float x, float y, float w, float h, const UiAreaOptions& opts) {
    finish_open_canvas_for_imgui();
    const auto [bounds, visible] = areas_.begin(
        id, x, y, w, h, opts, ImRect(panel_min_, panel_max_), flow_, body_capture, text_regions_);
    panel_min_ = bounds.Min;
    panel_max_ = bounds.Max;
    record_rect_item("area", id.empty() ? "##area" : std::string(id), panel_min_, panel_max_);
    return visible;
}

void ImGuiUiBackend::area_link_write() {
    areas_.link_write();
}

void ImGuiUiBackend::area_link_read(UiLinkReadKind kind, std::string_view id) {
    areas_.link_read(kind, id);
}

void ImGuiUiBackend::area_end() {
    finish_open_canvas_for_imgui();
    if (const auto parent = areas_.end(look_, flow_, body_capture, text_regions_)) {
        panel_min_ = parent->Min;
        panel_max_ = parent->Max;
    }
}

std::vector<UiAreaLinkRegion> ImGuiUiBackend::finalize_areas() {
    return areas_.finish();
}

bool ImGuiUiBackend::begin_table(std::string_view id, int cols, const UiTableOptions& opts) {
    before_item();
    return tables_.begin(id, cols, opts, look_, flow_, body_capture, text_regions_);
}

void ImGuiUiBackend::table_setup_column(std::string_view label, float width) {
    tables_.setup_column(label, width);
}

void ImGuiUiBackend::table_headers_row() {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    tables_.headers_row(table_font_);
}

void ImGuiUiBackend::table_headers_row_swatches(const std::vector<UiTableHeaderSwatch>& swatches) {
    table_headers_row();
    tables_.swatches(swatches, look_, table_font_);
}

void ImGuiUiBackend::table_source_rows(const UiTableSourceRows& rows) {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    tables_.source_rows(rows, look_);
}

void ImGuiUiBackend::table_next_row() {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    tables_.next_row();
}

bool ImGuiUiBackend::table_next_column() {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    return tables_.next_column();
}

void ImGuiUiBackend::end_table() {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    tables_.end(flow_, body_capture, text_regions_);
}

std::pair<int, bool> ImGuiUiBackend::tabs(
    std::string_view id,
    const std::vector<std::string>& items,
    std::optional<int> current) {
    before_item();
    const std::string id_str = id.empty() ? std::string("##tabs") : std::string(id);
    const bool in_row = flow_.in_row();
    const auto result = controls::tabs(look_, id_str, items, current, in_row);
    if (result.bounds)
        record_rect_item("tabs", id_str, result.bounds->Min, result.bounds->Max);
    return {result.active, result.changed};
}

bool ImGuiUiBackend::begin_tab_bar(std::string_view id) {
    before_item();
    const std::string id_str = id.empty() ? std::string("##tab_bar") : std::string(id);
    const bool open = ImGui::BeginTabBar(id_str.c_str());
    if (open)
        flow_.enter_column();
    return open;
}

bool ImGuiUiBackend::begin_tab_item(std::string_view label) {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    const std::string label_str = label.empty() ? std::string("##tab_item") : std::string(label);
    return ImGui::BeginTabItem(label_str.c_str());
}

void ImGuiUiBackend::end_tab_item() {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    ImGui::EndTabItem();
}

void ImGuiUiBackend::end_tab_bar() {
    clear_last_field_item();
    finish_open_canvas_for_imgui();
    flow_.leave_scope();
    ImGui::EndTabBar();
}

bool ImGuiUiBackend::collapsing_header(std::string_view label, bool default_open) {
    before_item();
    const std::string label_str(label);
    const ImGuiTreeNodeFlags flags =
        default_open ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
    const bool open = ImGui::CollapsingHeader(label_str.c_str(), flags);
    record_last_item("collapsing_header", label_str);
    return open;
}

std::pair<float, float> ImGuiUiBackend::avail_size() {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float w = fields_.control_width(std::max(0.0f, avail.x));
    return {std::max(0.0f, w), std::max(0.0f, avail.y)};
}

// ---- Widgets & controls -----------------------------------------------------

// The size of a text without wrapping at the height `y`. As in Dear ImGui, a text of more than 2,000 bytes takes its
// width from the lines between `top` and `bottom` alone, because the measure of each line in each frame costs too much.
ImVec2 text_block_size(std::string_view content, float y, float top, float bottom) {
    if (content.size() <= 2000) return ImGui::CalcTextSize(content.data(), content.data() + content.size());
    const float line_h = ImGui::GetFontSize();
    ImVec2 size(0, 0);
    for (std::size_t from = 0; from < content.size(); size.y += line_h) {
        const std::size_t to = std::min(content.find('\n', from), content.size());
        if (y + size.y + line_h > top && y + size.y < bottom)
            size.x = std::max(size.x, ImGui::CalcTextSize(content.data() + from, content.data() + to).x);
        from = to + 1;
    }
    return size;
}

void ImGuiUiBackend::draw_text_item(std::string_view content, bool muted, bool mono, std::optional<float> width) {
    const bool wrap = !width && flow_.wraps_text(mono);
    before_item();
    ImFont* font = mono ? look_.mono_font : look_.ui_font;
    const float size = mono
        ? (look_.mono_size > 0.0f ? look_.mono_size : 13.0f)
        : (look_.ui_size > 0.0f ? look_.ui_size : 15.0f);
    const ImU32 color = muted
        ? look_color(look_.secondary, sternbild::col::secondary)
        : look_color(look_.text, sternbild::col::parchment);

    const bool pushed_font = (font != nullptr);
    if (pushed_font)
        ImGui::PushFont(font, size);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    if (wrap)
        ImGui::PushTextWrapPos(0.0f);
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const bool one_line = !wrap && !win->SkipItems;
    const ImVec2 at(win->DC.CursorPos.x, win->DC.CursorPos.y + win->DC.CurrLineTextBaseOffset);
    const float top = win->DrawList->GetClipRectMin().y, bottom = win->DrawList->GetClipRectMax().y;
    const ImVec2 full = one_line ? text_block_size(content, at.y, top, bottom) : ImVec2();
    const float edge = win->DrawList->GetClipRectMax().x - win->DC.CursorPos.x;
    // ui.text_width() gives the same measure, thus a text fits in its own width.
    const bool narrow = one_line && width && text_width(content, mono) > *width;
    // The line is cut at the width of the piece, or when the text check reports it at the visible edge.
    const bool cut = narrow || (one_line && full.x > edge + static_cast<float>(limits::kLintTextClipTolerancePx));
    std::string_view under_mouse;   // The complete line there, when it is cut.
    if (cut) {
        // The item keeps the size of the full line or the width of the piece, thus the layout does not follow the edge.
        const ImVec2 item(narrow ? std::max(0.0f, *width) : full.x, full.y);
        const float room = std::min(item.x, edge);
        ImGui::ItemSize(item, 0.0f);
        if (ImGui::ItemAdd(ImRect(at, ImVec2(at.x + item.x, at.y + item.y)), 0)) {
            // Only the lines in the visible area draw, as Dear ImGui does for a long text. text_bytes() counts these.
            const float line_h = ImGui::GetFontSize(), mouse = ImGui::GetMousePos().y;
            float y = at.y;
            for (std::size_t from = 0; from <= content.size() && y < bottom; y += line_h) {
                const std::size_t to = std::min(content.find('\n', from), content.size());
                const std::string_view line = content.substr(from, to - from);
                from = to + 1;
                if (y + line_h <= top) continue;
                const std::string shown = caliper_host::fit_with_ellipsis(
                    line, room, [&](std::string_view part) { return text_width(part, mono); });
                ImGui::RenderText(ImVec2(at.x, y), shown.data(), shown.data() + shown.size(), false);
                if (shown != line && mouse >= y && mouse < y + line_h) under_mouse = line;
            }
        }
    } else {
        ImGui::TextUnformatted(content.data(), content.data() + content.size());
    }
    if (!win->SkipItems) {
        if (ImDrawList* dl = ImGui::GetWindowDrawList()) {
            const ImVec2 rmin = ImGui::GetItemRectMin();
            const ImVec2 rmax = ImGui::GetItemRectMax();
            const ImVec2 cmin = dl->GetClipRectMin();
            const ImVec2 cmax = dl->GetClipRectMax();
            const auto [region_id, check_vert] = text_regions_.window();
            record_text_item(content, rmin.x, rmin.y, rmax.x, rmax.y, cmin, cmax, region_id, check_vert, false);
        }
    }
    if (wrap)
        ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    if (pushed_font)
        ImGui::PopFont();
    if (!under_mouse.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%.*s", static_cast<int>(under_mouse.size()), under_mouse.data());
}

bool ImGuiUiBackend::button(std::string_view label, float width, float height) {
    before_item();
    const std::string label_str(label);
    const auto result = controls::button(panel_id_, label_str, width, height);
    record_last_item("button", label_str);
    return result;
}

bool ImGuiUiBackend::small_button(std::string_view label) {
    before_item();
    const std::string label_str(label);
    const auto result = controls::small_button(panel_id_, label_str);
    record_last_item("small_button", label_str);
    return result;
}

std::pair<bool, bool> ImGuiUiBackend::checkbox(std::string_view label, bool value) {
    before_item();
    const std::string label_str(label);
    const auto result = controls::checkbox(panel_id_, label_str, value);
    record_last_item("checkbox", label_str);
    return result;
}

std::pair<bool, bool> ImGuiUiBackend::toggle(std::string_view label, bool value) {
    before_item();
    const std::string label_str(label);
    const auto result = controls::toggle(panel_id_, label_str, value, look_);
    record_last_item("toggle", label_str);
    return result;
}

std::pair<double, bool> ImGuiUiBackend::slider(
    std::string_view label,
    double value,
    double min_v,
    double max_v) {
    return slider_ex(label, value, min_v, max_v, UiSliderOptions{});
}

std::pair<double, bool> ImGuiUiBackend::slider_ex(
    std::string_view label,
    double value,
    double min_v,
    double max_v,
    const UiSliderOptions& opts) {
    before_item();
    return sliders::draw(*this, fields_, slider_edits, look_, label, value, min_v, max_v, opts);
}

std::pair<int, bool> ImGuiUiBackend::slider_int(
    std::string_view label,
    int value,
    int min_v,
    int max_v) {
    return slider_int_ex(label, value, min_v, max_v, UiSliderOptions{});
}

std::pair<int, bool> ImGuiUiBackend::slider_int_ex(
    std::string_view label,
    int value,
    int min_v,
    int max_v,
    const UiSliderOptions& opts) {
    before_item();
    return sliders::draw(*this, fields_, slider_edits, look_, label, value, min_v, max_v, opts);
}

std::tuple<double, double, bool> ImGuiUiBackend::range(
    std::string_view label,
    double lo,
    double hi,
    double min_v,
    double max_v,
    const UiSliderOptions& opts) {
    before_item();
    return sliders::range(*this, fields_, look_, label, lo, hi, min_v, max_v, opts);
}

std::pair<std::string, bool> ImGuiUiBackend::input_text(
    std::string_view label,
    std::string_view value,
    const UiInputTextOptions& opts) {
    before_item();
    const std::string label_str(label);
    auto result = controls::input_text(panel_id_, label_str, value, opts);
    record_last_item("input_text", label_str);
    return result;
}

std::pair<int, bool> ImGuiUiBackend::combo(
    std::string_view label,
    int current,
    const std::vector<std::string>& items) {
    before_item();
    const std::string label_str(label);
    const auto result = controls::combo(panel_id_, label_str, current, items);
    if (!items.empty())
        record_last_item("combo", label_str);
    return result;
}

std::pair<int, bool> ImGuiUiBackend::segmented(
    std::string_view label,
    int current,
    const std::vector<std::string>& items) {
    before_item();
    const std::string label_str(label);
    const auto result = controls::segmented(look_, label_str, items, current);
    if (result.bounds)
        record_rect_item("segmented", label_str, result.bounds->Min, result.bounds->Max);
    return {result.active, result.changed};
}

bool ImGuiUiBackend::selectable(std::string_view label, bool selected) {
    before_item();
    const std::string label_str(label);
    const auto result = controls::selectable(panel_id_, label_str, selected, tables_.open());
    record_last_item("selectable", label_str);
    return result;
}

void ImGuiUiBackend::progress_bar(float fraction, std::optional<std::string_view> label) {
    before_item();
    const float width = fields_.control_width(-FLT_MIN);
    const std::string label_str = label.has_value() ? std::string(*label) : std::string();
    controls::progress_bar(fraction, width, label ? label_str.c_str() : nullptr);
    record_last_item("progress_bar", label_str);
}

void ImGuiUiBackend::tooltip(std::string_view text) {
    if (item_hovered(/*allow_disabled=*/true)) {
        const std::string text_str(text);
        ImGui::SetTooltip("%s", text_str.c_str());
    }
}

UiCanvasInput ImGuiUiBackend::image(
    std::string_view id,
    int img_w,
    int img_h,
    const std::uint32_t* rgba_pixels,
    float disp_w,
    float disp_h,
    bool border) {
    UiImageOptions opts;
    opts.border = border;
    return image_ex(id, img_w, img_h, rgba_pixels, disp_w, disp_h, opts);
}

UiCanvasInput ImGuiUiBackend::image_ex(
    std::string_view id,
    int img_w,
    int img_h,
    const std::uint32_t* rgba_pixels,
    float disp_w,
    float disp_h,
    const UiImageOptions& opts) {
    before_item();
    return images::rgba(*this, panel_min_, panel_max_, panel_id_, id, img_w, img_h, rgba_pixels, disp_w, disp_h, opts);
}

UiCanvasInput ImGuiUiBackend::image_source(
    std::string_view id,
    const UiSourceImageRequest& req,
    float disp_w,
    float disp_h) {
    before_item();
    return images::source(*this, panel_min_, panel_max_, id, req, disp_w, disp_h);
}

namespace {

UiPickKey plot_key(const UiPlotSpec& style, std::size_t idx) {
    if (idx < style.keys.size())
        return style.keys[idx];
    if (style.key.has_value())
        return *style.key;
    return UiPickKey::from_int(static_cast<std::int64_t>(idx));
}

ImPlotMarker marker_from_name(std::string_view name) {
    if (name == "none") return ImPlotMarker_None;
    if (name == "circle") return ImPlotMarker_Circle;
    if (name == "square") return ImPlotMarker_Square;
    if (name == "diamond") return ImPlotMarker_Diamond;
    if (name == "up") return ImPlotMarker_Up;
    if (name == "down") return ImPlotMarker_Down;
    if (name == "left") return ImPlotMarker_Left;
    if (name == "right") return ImPlotMarker_Right;
    if (name == "cross") return ImPlotMarker_Cross;
    if (name == "plus") return ImPlotMarker_Plus;
    if (name == "asterisk") return ImPlotMarker_Asterisk;
    return ImPlotMarker_None;
}

// Vertices and indices that ImPlot emits for one marker (RenderMarkers in third_party/implot/implot_items.cpp):
// a fill of n points costs n vertices and (n - 2) * 3 indices, and an outline of m points costs m / 2 * 4
// vertices and m / 2 * 6 indices.
std::size_t implot_marker_bytes(ImPlotMarker marker, bool fill, bool line) {
    int fill_points = 10;  // ImPlotMarker_Auto cycles markers; the circle is the largest.
    int line_points = 20;
    switch (marker) {
        case ImPlotMarker_Square:
        case ImPlotMarker_Diamond: fill_points = 4; line_points = 8; break;
        case ImPlotMarker_Up:
        case ImPlotMarker_Down:
        case ImPlotMarker_Left:
        case ImPlotMarker_Right: fill_points = 3; line_points = 6; break;
        case ImPlotMarker_Asterisk: fill_points = 0; line_points = 6; break;
        case ImPlotMarker_Plus:
        case ImPlotMarker_Cross: fill_points = 0; line_points = 4; break;
        default: break;
    }
    std::size_t vtx = 0;
    std::size_t idx = 0;
    if (fill && fill_points >= 3) {
        vtx += static_cast<std::size_t>(fill_points);
        idx += static_cast<std::size_t>(fill_points - 2) * 3;
    }
    if (line) {
        vtx += static_cast<std::size_t>(line_points / 2) * 4;
        idx += static_cast<std::size_t>(line_points / 2) * 6;
    }
    return vtx * sizeof(ImDrawVert) + idx * sizeof(ImDrawIdx);
}

// The cheapest marker: one filled square with no outline, which ImPlot draws as one quad.
void apply_compact_markers(ImPlotSpec& im) {
    im.Marker = ImPlotMarker_Square;
    im.MarkerLineColor = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
}

ImPlotSpec make_implot_style(const UiPlotSpec& s) {
    ImPlotSpec im;
    if (s.color.has_value())
        im.LineColor = ImGui::ColorConvertU32ToFloat4(static_cast<ImU32>(*s.color));
    if (s.line_weight.has_value())
        im.LineWeight = *s.line_weight;
    if (s.fill_color.has_value())
        im.FillColor = ImGui::ColorConvertU32ToFloat4(static_cast<ImU32>(*s.fill_color));
    if (s.fill_alpha.has_value())
        im.FillAlpha = *s.fill_alpha;
    if (!s.marker.empty())
        im.Marker = marker_from_name(s.marker);
    if (s.marker_size.has_value())
        im.MarkerSize = *s.marker_size;
    if (s.compact_markers && im.Marker != ImPlotMarker_None)
        apply_compact_markers(im);
    return im;
}

}  // namespace

// ---- ImPlot series & queries -----------------------------------------------

void ImGuiUiBackend::report_plot_pick(
    const UiPlotSpec& style, const std::string& label_str, std::size_t bi,
    double x, double y, std::optional<std::size_t>& just_hovered_idx,
    std::optional<std::size_t>& just_clicked_idx) {
    const ImGuiIO& io = ImGui::GetIO();
    UiPickData pk;
    pk.key = plot_key(style, bi);
    pk.space = style.key_space;
    pk.panel = panel_id_;
    pk.entity = label_str;
    pk.index = static_cast<std::int64_t>(bi);
    pk.row = static_cast<std::int64_t>(bi);
    pk.x = x;
    pk.y = y;
    last_mark_pick_.hover_pick = pk;
    just_hovered_idx = bi;

    const bool clicked = style.selectable &&
        ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
        !ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
        !imgui_mouse_dragged_before_release(io, ImGuiMouseButton_Left);
    if (clicked) {
        last_mark_pick_.click_pick = std::move(pk);
        just_clicked_idx = bi;
    }
}

bool ImGuiUiBackend::plot_begin(std::string_view title, const UiPlotOptions& opts) {
    before_item();

    if (!plot_.begin(title, opts, look_, ImRect(panel_min_, panel_max_),
                     plot_appearance_history_, plot_body_id_, text_regions_))
        return false;
    const ImRect bounds = plot_.bounds();
    const ImVec2 rmin = bounds.Min;
    const ImVec2 rmax = bounds.Max;
    const ImRect clip = plot_.clip();
    vector_surface_.prepare(capture_plot_canvas_input(rmin, rmax), false);

    ImDrawList* raw_dl = ImPlot::GetPlotDrawList();
    ImDrawList* vec_dl =
        (raw_dl && clip.Max.x > clip.Min.x && clip.Max.y > clip.Min.y)
            ? raw_dl
            : nullptr;
    const VectorPointerScreen ptr = vector_surface_.pointer(rmin);
    vector_surface_.open(ActiveSurfaceKind::Plot, vec_dl, clip.Min, clip.Max, rmin, ptr);
    return true;
}

void ImGuiUiBackend::plot_line(
    std::string_view label,
    const double* xs,
    const double* ys,
    std::size_t count) {
    if (!plot_.active() || count == 0 || !xs || !ys)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    const std::string label_str(label);
    ImPlot::PlotLine(label_str.c_str(), xs, ys, static_cast<int>(count));
}

std::size_t ImGuiUiBackend::marker_bytes(const UiPlotSpec& style, bool scatter) const {
    ImPlotMarker marker = style.marker.empty() ? (scatter ? ImPlotMarker_Circle : ImPlotMarker_None)
                                               : marker_from_name(style.marker);
    if (marker == ImPlotMarker_None)
        return 0;
    if (style.compact_markers)
        return implot_marker_bytes(ImPlotMarker_Square, /*fill=*/true, /*line=*/false);
    // An upper bound: ImPlot draws the fill and the outline unless a color or weight hides one.
    return implot_marker_bytes(marker, /*fill=*/true, /*line=*/true);
}

void ImGuiUiBackend::plot_line_ex(
    std::string_view label,
    const double* xs,
    const double* ys,
    std::size_t count,
    const UiPlotSpec& style) {
    if (!plot_.active() || count == 0 || !xs || !ys)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    const std::string label_str(label);
    const ImPlotSpec im = make_implot_style(style);
    ImPlot::PlotLine(label_str.c_str(), xs, ys, static_cast<int>(count), im);
}

bool ImGuiUiBackend::plot_is_hovered_zero_lag() const {
    if (!plot_.active())
        return false;
    const ImPlotContext* gp = ImPlot::GetCurrentContext();
    const ImPlotPlot* cur_plot = gp ? gp->CurrentPlot : nullptr;
    const ImGuiID plot_id = cur_plot ? cur_plot->ID : 0;
    const ImGuiContext* g = ImGui::GetCurrentContext();
    const bool hovered = ImPlot::IsPlotHovered() || (plot_id != 0 && g && g->HoveredId == plot_id);
    if (!hovered)
        return false;
    const ImGuiIO& io = ImGui::GetIO();
    return ImGui::IsMousePosValid(&io.MousePos) &&
           io.MousePos.x >= plot_.clip().Min.x && io.MousePos.x <= plot_.clip().Max.x &&
           io.MousePos.y >= plot_.clip().Min.y && io.MousePos.y <= plot_.clip().Max.y;
}

void ImGuiUiBackend::plot_scatter(
    std::string_view label,
    const double* xs,
    const double* ys,
    std::size_t count,
    const UiPlotSpec& style) {
    if (!plot_.active() || count == 0 || !xs || !ys)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    const std::string label_str(label);
    ImPlotSpec im = make_implot_style(style);
    if (style.marker.empty())
        im.Marker = ImPlotMarker_Circle;
    if (style.fill_color.has_value())
        im.MarkerFillColor = ImGui::ColorConvertU32ToFloat4(static_cast<ImU32>(*style.fill_color));
    if (style.compact_markers)
        apply_compact_markers(im);
    ImPlot::PlotScatter(label_str.c_str(), xs, ys, static_cast<int>(count), im);

    if (style.key_space.empty())
        return;

    const float marker_r = style.marker_size.value_or(4.0f);
    const float hit_r = std::max(8.0f, marker_r + 5.0f);
    const float hit_r2 = hit_r * hit_r;

    std::optional<std::size_t> just_hovered_idx;
    std::optional<std::size_t> just_clicked_idx;
    if (plot_is_hovered_zero_lag() && !plot_.tool_active()) {
        const ImGuiIO& io = ImGui::GetIO();
        float best_d2 = hit_r2;
        std::optional<std::size_t> best_i;
        for (std::size_t i = 0; i < count; ++i) {
            if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]))
                continue;
            const ImVec2 px = ImPlot::PlotToPixels(xs[i], ys[i]);
            if (!std::isfinite(px.x) || !std::isfinite(px.y))
                continue;
            const float dx = px.x - io.MousePos.x;
            const float dy = px.y - io.MousePos.y;
            const float d2 = dx * dx + dy * dy;
            if (d2 <= best_d2) {
                best_d2 = d2;
                best_i = i;
            }
        }
        if (best_i.has_value()) {
            const std::size_t bi = *best_i;
            report_plot_pick(style, label_str, bi, xs[bi], ys[bi], just_hovered_idx, just_clicked_idx);
        }
    }

    if (!style.auto_highlight)
        return;

    ImDrawList* pdl = ImPlot::GetPlotDrawList();
    if (!pdl)
        return;

    ImPlot::PushPlotClipRect();
    for (std::size_t idx = 0; idx < count; ++idx) {
        if (!std::isfinite(xs[idx]) || !std::isfinite(ys[idx]))
            continue;
        const ImVec2 px = ImPlot::PlotToPixels(xs[idx], ys[idx]);
        if (!std::isfinite(px.x) || !std::isfinite(px.y))
            continue;
        draw_key_highlight(pdl, style.key_space, plot_key(style, idx),
            just_hovered_idx.has_value() && *just_hovered_idx == idx,
            just_clicked_idx.has_value() && *just_clicked_idx == idx,
            [&](bool is_hov, bool is_sel) {
                ImU32 ring = 0;
                ImU32 halo = 0;
                mark_highlight_colors(is_hov, is_sel, &ring, &halo);
                if (is_sel) {
                    pdl->AddCircleFilled(px, marker_r + 7.5f, halo, 24);
                    pdl->AddCircle(px, marker_r + 5.0f, ring, 24, 2.6f);
                    pdl->AddCircle(px, marker_r + 7.5f, sternbild::with_alpha(sternbild::col::parchment, 215), 24, 1.2f);
                } else {
                    pdl->AddCircleFilled(px, marker_r + 5.0f, halo, 24);
                    pdl->AddCircle(px, marker_r + 3.0f, ring, 24, 1.8f);
                }
            });
    }
    ImPlot::PopPlotClipRect();
}

void ImGuiUiBackend::plot_scatter_source(std::string_view label, const UiPlotSourcePoints& pts) {
    if (!plot_.active()) return;
    const float base = pts.size.value_or(5.0f);
    const ImU32 color = pts.color.value_or(look_.flat_point ? look_.flat_point : sternbild::col::flat_point);
    ImPlot::PushPlotClipRect();
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    source_points(pts, false, color, [&](double x, double y, double, ImU32 col, float scale) {
        const ImVec2 q = ImPlot::PlotToPixels(x, y);
        const float h = 0.5f * base * scale;
        dl->AddRectFilled(ImVec2(q.x - h, q.y - h), ImVec2(q.x + h, q.y + h), col);
    });
    ImPlot::PopPlotClipRect();
    ImPlotSpec none;
    none.Flags = ImPlotItemFlags_NoLegend | ImPlotItemFlags_NoFit;
    const std::string label_str = label.empty() ? std::string("##points") : std::string(label);
    ImPlot::PlotDummy(label_str.c_str(), none);
}

void ImGuiUiBackend::plot_scatter3d_source(
    std::string_view label, const UiPlotSourcePoints& pts, const UiPlot3DOptions& opts) {
    if (!plot3d_store) return;
    before_item();
    const ImVec2 size(opts.width > 0 ? opts.width : ImGui::GetContentRegionAvail().x, opts.height);
    if (size.x <= 0 || size.y <= 0) return;
    if (auto view = plot3d_store->draw(label, pts, opts, look_, size))
        plots3d.push_back(std::move(*view));
    record_last_item("plot3d", std::string(label));
}

void ImGuiUiBackend::plot_bars(
    std::string_view label,
    const double* xs,
    const double* ys,
    std::size_t count,
    const UiPlotSpec& style) {
    if (!plot_.active() || count == 0 || !xs || !ys)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    const std::string label_str(label);
    ImPlotSpec im = make_implot_style(style);
    if (!style.fill_color.has_value() && style.color.has_value())
        im.FillColor = ImGui::ColorConvertU32ToFloat4(static_cast<ImU32>(*style.color));
    if (style.horizontal)
        im.Flags |= ImPlotBarsFlags_Horizontal;
    ImPlot::PlotBars(label_str.c_str(), xs, ys, static_cast<int>(count), style.bar_size, im);

    if (style.key_space.empty())
        return;

    const double half_w = 0.5 * style.bar_size;
    auto bar_screen_rect = [&](std::size_t i, ImVec2* rmin, ImVec2* rmax) -> bool {
        if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]))
            return false;
        double x0 = 0.0;
        double x1 = 0.0;
        double y0 = 0.0;
        double y1 = 0.0;
        if (style.horizontal) {
            x0 = std::min(0.0, xs[i]);
            x1 = std::max(0.0, xs[i]);
            y0 = ys[i] - half_w;
            y1 = ys[i] + half_w;
        } else {
            x0 = xs[i] - half_w;
            x1 = xs[i] + half_w;
            y0 = std::min(0.0, ys[i]);
            y1 = std::max(0.0, ys[i]);
        }
        const ImVec2 p0 = ImPlot::PlotToPixels(x0, y0);
        const ImVec2 p1 = ImPlot::PlotToPixels(x1, y1);
        if (!std::isfinite(p0.x) || !std::isfinite(p0.y) || !std::isfinite(p1.x) || !std::isfinite(p1.y))
            return false;
        *rmin = ImVec2(std::min(p0.x, p1.x), std::min(p0.y, p1.y));
        *rmax = ImVec2(std::max(p0.x, p1.x), std::max(p0.y, p1.y));
        return true;
    };

    std::optional<std::size_t> just_hovered_idx;
    std::optional<std::size_t> just_clicked_idx;
    if (plot_is_hovered_zero_lag() && !plot_.tool_active()) {
        const ImGuiIO& io = ImGui::GetIO();
        std::optional<std::size_t> hit_i;
        for (std::size_t i = 0; i < count; ++i) {
            ImVec2 rmin;
            ImVec2 rmax;
            if (!bar_screen_rect(i, &rmin, &rmax))
                continue;
            if (io.MousePos.x >= rmin.x - 1.0f && io.MousePos.x <= rmax.x + 1.0f &&
                io.MousePos.y >= rmin.y - 1.0f && io.MousePos.y <= rmax.y + 1.0f) {
                hit_i = i;
            }
        }
        if (hit_i.has_value()) {
            const std::size_t bi = *hit_i;
            report_plot_pick(style, label_str, bi, xs[bi], ys[bi], just_hovered_idx, just_clicked_idx);
        }
    }

    if (!style.auto_highlight)
        return;

    ImDrawList* pdl = ImPlot::GetPlotDrawList();
    if (!pdl)
        return;

    ImPlot::PushPlotClipRect();
    for (std::size_t idx = 0; idx < count; ++idx) {
        ImVec2 rmin;
        ImVec2 rmax;
        if (!bar_screen_rect(idx, &rmin, &rmax))
            continue;
        draw_key_highlight(pdl, style.key_space, plot_key(style, idx),
            just_hovered_idx.has_value() && *just_hovered_idx == idx,
            just_clicked_idx.has_value() && *just_clicked_idx == idx,
            [&](bool is_hov, bool is_sel) {
                ImU32 ring = 0;
                ImU32 halo = 0;
                mark_highlight_colors(is_hov, is_sel, &ring, &halo);
                const float pad = is_sel ? 2.5f : 1.5f;
                pdl->AddRect(
                    ImVec2(rmin.x - pad, rmin.y - pad),
                    ImVec2(rmax.x + pad, rmax.y + pad),
                    halo,
                    0.0f,
                    ImDrawFlags_None,
                    is_sel ? 6.0f : 4.0f);
                pdl->AddRect(rmin, rmax, ring, 0.0f, ImDrawFlags_None, is_sel ? 2.6f : 1.8f);
                if (is_sel) {
                    pdl->AddRect(
                        ImVec2(rmin.x - 3.5f, rmin.y - 3.5f),
                        ImVec2(rmax.x + 3.5f, rmax.y + 3.5f),
                        sternbild::with_alpha(sternbild::col::parchment, 210),
                        0.0f,
                        ImDrawFlags_None,
                        1.2f);
                }
            });
    }
    ImPlot::PopPlotClipRect();
}

void ImGuiUiBackend::plot_shaded(
    std::string_view label,
    const double* xs,
    const double* ys1,
    const double* ys2,
    double yref,
    std::size_t count,
    const UiPlotSpec& style) {
    if (!plot_.active() || count == 0 || !xs || !ys1)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    const std::string label_str(label);
    ImPlotSpec im = make_implot_style(style);
    if (!style.fill_color.has_value() && style.color.has_value())
        im.FillColor = ImGui::ColorConvertU32ToFloat4(static_cast<ImU32>(*style.color));
    if (!style.fill_alpha.has_value())
        im.FillAlpha = 0.25f;
    if (ys2 != nullptr) {
        ImPlot::PlotShaded(label_str.c_str(), xs, ys1, ys2, static_cast<int>(count), im);
    } else {
        ImPlot::PlotShaded(label_str.c_str(), xs, ys1, static_cast<int>(count), yref, im);
    }
}

void ImGuiUiBackend::plot_inf_lines(
    std::string_view label,
    const double* coords,
    std::size_t count,
    bool horizontal,
    const UiPlotSpec& style) {
    if (!plot_.active() || count == 0 || !coords)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    const std::string label_str(label);
    ImPlotSpec im = make_implot_style(style);
    if (horizontal)
        im.Flags |= ImPlotInfLinesFlags_Horizontal;
    ImPlot::PlotInfLines(label_str.c_str(), coords, static_cast<int>(count), im);
}

namespace {

ImPlotDragToolFlags make_drag_tool_flags(const UiPlotDragOptions& opts) {
    ImPlotDragToolFlags flags = ImPlotDragToolFlags_None;
    if (opts.no_fit)
        flags |= ImPlotDragToolFlags_NoFit;
    if (opts.no_inputs)
        flags |= ImPlotDragToolFlags_NoInputs;
    if (opts.delayed)
        flags |= ImPlotDragToolFlags_Delayed;
    return flags;
}

ImVec4 resolve_drag_tool_color(const UiLookColors& look, const UiPlotDragOptions& opts) {
    const ImU32 col = opts.color.has_value()
        ? static_cast<ImU32>(*opts.color)
        : (look.accent ? look.accent : sternbild::col::bronze);
    return ImGui::ColorConvertU32ToFloat4(col);
}

}  // namespace

void ImGuiUiBackend::plot_heatmap(
    std::string_view label,
    const double* values,
    int rows,
    int cols,
    const UiHeatmapOptions& opts) {
    if (!plot_.active() || !values || rows <= 0 || cols <= 0)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();

    const std::string cmap_name = opts.colormap.empty() ? std::string("viridis") : opts.colormap;
    const std::uint32_t* lut = lookup_ui_colormap_lut(cmap_name);
    if (!lut)
        lut = lookup_ui_colormap_lut("viridis");

    ImPlotColormap cmap_idx = -1;
    if (lut) {
        const std::string reg_name = "__caliper_" + cmap_name;
        cmap_idx = ImPlot::GetColormapIndex(reg_name.c_str());
        if (cmap_idx == -1) {
            cmap_idx = ImPlot::AddColormap(
                reg_name.c_str(),
                reinterpret_cast<const ImU32*>(lut),
                256,
                /*qual=*/true);
        }
    }

    const bool pushed_cmap = (cmap_idx != -1);
    if (pushed_cmap)
        ImPlot::PushColormap(cmap_idx);

    const std::string label_str(label);
    const char* fmt_ptr = opts.label_format.empty() ? nullptr : opts.label_format.c_str();
    const double xmin = opts.x_min.value_or(0.0);
    const double xmax = opts.x_max.value_or(static_cast<double>(cols));
    const double ymin = opts.y_min.value_or(0.0);
    const double ymax = opts.y_max.value_or(static_cast<double>(rows));

    ImPlotSpec spec;
    if (opts.col_major)
        spec.Flags |= ImPlotHeatmapFlags_ColMajor;

    ImPlot::PlotHeatmap(
        label_str.c_str(),
        values,
        rows,
        cols,
        opts.scale_min,
        opts.scale_max,
        fmt_ptr,
        ImPlotPoint(xmin, ymin),
        ImPlotPoint(xmax, ymax),
        spec);

    if (pushed_cmap)
        ImPlot::PopColormap();
}

UiSourceMarkPick ImGuiUiBackend::plot_heatmap_source(
    std::string_view label,
    const UiSourceImageRequest& req,
    const UiHeatmapOptions& opts) {
    UiSourceMarkPick pick;
    if (!plot_.active())
        return pick;

    const std::string label_str(label);
    const std::string widget_key = "hm:" + plot_.title() + ":" + label_str;

    ImTextureRef tex_ref;
    int img_w = 0;
    int img_h = 0;
    if (!resolve_source_texture_ref(widget_key, req, &tex_ref, &img_w, &img_h))
        return pick;

    const double xmin = opts.x_min.value_or(0.0);
    const double xmax = opts.x_max.value_or(static_cast<double>(img_w));
    const double ymin = opts.y_min.value_or(0.0);
    const double ymax = opts.y_max.value_or(static_cast<double>(img_h));

    const ImVec2 plot_sz = ImPlot::GetPlotSize();
    const ImPlotRect lim = ImPlot::GetPlotLimits();
    const double full_x = std::max(1e-9, std::fabs(xmax - xmin));
    const double full_y = std::max(1e-9, std::fabs(ymax - ymin));
    const double lim_x = std::fabs(lim.X.Max - lim.X.Min);
    const double lim_y = std::fabs(lim.Y.Max - lim.Y.Min);
    const double vis_x = (std::isfinite(lim_x) && lim_x > 1e-9)
        ? lim_x
        : std::max(1e-9, plot_.x_span().value_or(full_x));
    const double vis_y = (std::isfinite(lim_y) && lim_y > 1e-9)
        ? lim_y
        : std::max(1e-9, plot_.y_span().value_or(full_y));
    const double vis_tex_x = static_cast<double>(img_w) * (vis_x / full_x);
    const double vis_tex_y = static_cast<double>(img_h) * (vis_y / full_y);
    const float fb_scale =
        ImGui::GetIO().DisplayFramebufferScale.x > 0.0f ? ImGui::GetIO().DisplayFramebufferScale.x : 1.0f;
    const bool magnify =
        plot_sz.x > 0.0f && plot_sz.y > 0.0f &&
        std::min(static_cast<double>(plot_sz.x) / std::max(1e-6, vis_tex_x),
                 static_cast<double>(plot_sz.y) / std::max(1e-6, vis_tex_y)) *
                static_cast<double>(fb_scale) >=
            1.0;

    ImDrawList* pdl = ImPlot::GetPlotDrawList();
    const ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    if (magnify && pdl && pio.DrawCallback_SetSamplerNearest)
        pdl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    ImPlot::PlotImage(
        label_str.c_str(),
        tex_ref,
        ImPlotPoint(xmin, ymin),
        ImPlotPoint(xmax, ymax));
    if (magnify && pdl && pio.DrawCallback_SetSamplerLinear)
        pdl->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);

    if (img_w > 0 && img_h > 0 && plot_is_hovered_zero_lag()) {
        const double dx = xmax - xmin;
        const double dy = ymax - ymin;
        if (std::fabs(dx) > 1e-12 && std::fabs(dy) > 1e-12) {
            const ImPlotPoint mp = ImPlot::GetPlotMousePos();
            // ImPlot::PlotImage maps (xmin, ymax) -> uv(0, 0) and (xmax, ymin) -> uv(1, 1).
            const double u = (mp.x - xmin) / dx;
            const double v = (ymax - mp.y) / dy;
            if (std::isfinite(u) && std::isfinite(v) &&
                u >= 0.0 && u <= 1.0 && v >= 0.0 && v <= 1.0) {
                const int tx = std::clamp(static_cast<int>(std::floor(u * static_cast<double>(img_w))), 0, img_w - 1);
                const int ty = std::clamp(static_cast<int>(std::floor(v * static_cast<double>(img_h))), 0, img_h - 1);
                UiPickData pk = build_source_texel_pick(req, label_str, img_w, img_h, /*channels=*/1, tx, ty);
                pick.hover_pick = pk;

                const ImGuiIO& io = ImGui::GetIO();
                const bool clicked = req.selectable && !plot_.tool_active() &&
                    ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                    !ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
                    !imgui_mouse_dragged_before_release(io, ImGuiMouseButton_Left);
                if (clicked)
                    pick.click_pick = std::move(pk);
            }
        }
    }

    const std::string resolved_space = !req.key_space.empty() ? req.key_space : req.source.source_id;
    if (req.auto_highlight && !resolved_space.empty() && img_w > 0 && img_h > 0 && pdl) {
        const ImVec2 p0 = ImPlot::PlotToPixels(xmin, ymax);
        const ImVec2 p1 = ImPlot::PlotToPixels(xmax, ymin);
        const ImVec2 rmin(std::min(p0.x, p1.x), std::min(p0.y, p1.y));
        const ImVec2 rmax(std::max(p0.x, p1.x), std::max(p0.y, p1.y));
        draw_image_rect_highlights(
            pdl, plot_.clip().Min, plot_.clip().Max, rmin, rmax,
            resolved_space, req.key, img_w, img_h, true,
            pick.hover_pick, pick.click_pick);
    }
    return pick;
}

bool ImGuiUiBackend::plot_hovered() {
    if (!plot_.active()) return false;
    if (!plot_.no_inputs()) return ImPlot::IsPlotHovered();
    // ImPlot skips its hover update when its normal input is disabled for a custom gesture.
    const ImVec2 pos = ImPlot::GetPlotPos(), size = ImPlot::GetPlotSize();
    return ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(pos, ImVec2(pos.x + size.x, pos.y + size.y));
}

std::pair<double, double> ImGuiUiBackend::plot_mouse_pos() {
    if (!plot_.active())
        return {0.0, 0.0};
    const ImPlotPoint p = ImPlot::GetPlotMousePos();
    return {p.x, p.y};
}

std::tuple<bool, double, double> ImGuiUiBackend::plot_clicked(int mouse_button) {
    if (!plot_.active() || !ImPlot::IsPlotHovered() || plot_.tool_active())
        return {false, 0.0, 0.0};
    const ImGuiIO& io = ImGui::GetIO();
    if (!ImGui::IsMouseReleased(mouse_button) ||
        ImGui::IsMouseDragging(mouse_button) ||
        imgui_mouse_dragged_before_release(io, mouse_button)) {
        return {false, 0.0, 0.0};
    }
    const ImPlotPoint p = ImPlot::GetPlotMousePos();
    return {true, p.x, p.y};
}

std::tuple<bool, double, double> ImGuiUiBackend::plot_double_clicked(int mouse_button) {
    if (!plot_.active() || !ImPlot::IsPlotHovered() || plot_.tool_active())
        return {false, 0.0, 0.0};
    if (!ImGui::IsMouseDoubleClicked(mouse_button))
        return {false, 0.0, 0.0};
    const ImPlotPoint p = ImPlot::GetPlotMousePos();
    return {true, p.x, p.y};
}

std::pair<double, bool> ImGuiUiBackend::plot_drag_line_x(
    int id,
    double x,
    const UiPlotDragOptions& opts) {
    if (!plot_.active())
        return {x, false};
    if (vector_surface_.active())
        vector_surface_.flush();
    double val = x;
    bool clicked = false;
    bool hovered = false;
    bool held = false;
    const bool changed = ImPlot::DragLineX(
        id,
        &val,
        resolve_drag_tool_color(look_, opts),
        opts.thickness,
        make_drag_tool_flags(opts),
        &clicked,
        &hovered,
        &held);
    if (changed || clicked || hovered || held)
        plot_.activate_tool();
    return {val, changed};
}

std::pair<double, bool> ImGuiUiBackend::plot_drag_line_y(
    int id,
    double y,
    const UiPlotDragOptions& opts) {
    if (!plot_.active())
        return {y, false};
    if (vector_surface_.active())
        vector_surface_.flush();
    double val = y;
    bool clicked = false;
    bool hovered = false;
    bool held = false;
    const bool changed = ImPlot::DragLineY(
        id,
        &val,
        resolve_drag_tool_color(look_, opts),
        opts.thickness,
        make_drag_tool_flags(opts),
        &clicked,
        &hovered,
        &held);
    if (changed || clicked || hovered || held)
        plot_.activate_tool();
    return {val, changed};
}

std::tuple<double, double, bool> ImGuiUiBackend::plot_drag_point(
    int id,
    double x,
    double y,
    const UiPlotDragOptions& opts) {
    if (!plot_.active())
        return {x, y, false};
    if (vector_surface_.active())
        vector_surface_.flush();
    double vx = x;
    double vy = y;
    bool clicked = false;
    bool hovered = false;
    bool held = false;
    const bool changed = ImPlot::DragPoint(
        id,
        &vx,
        &vy,
        resolve_drag_tool_color(look_, opts),
        opts.size,
        make_drag_tool_flags(opts),
        &clicked,
        &hovered,
        &held);
    if (changed || clicked || hovered || held)
        plot_.activate_tool();
    return {vx, vy, changed};
}

std::tuple<double, double, double, double, bool> ImGuiUiBackend::plot_drag_rect(
    int id,
    double x1,
    double y1,
    double x2,
    double y2,
    const UiPlotDragOptions& opts) {
    if (!plot_.active())
        return {x1, y1, x2, y2, false};
    if (vector_surface_.active())
        vector_surface_.flush();
    double rx1 = x1;
    double ry1 = y1;
    double rx2 = x2;
    double ry2 = y2;
    bool clicked = false;
    bool hovered = false;
    bool held = false;
    const bool changed = ImPlot::DragRect(
        id,
        &rx1,
        &ry1,
        &rx2,
        &ry2,
        resolve_drag_tool_color(look_, opts),
        make_drag_tool_flags(opts),
        &clicked,
        &hovered,
        &held);
    if (changed || clicked || hovered || held)
        plot_.activate_tool();
    return {rx1, ry1, rx2, ry2, changed};
}

std::pair<float, float> ImGuiUiBackend::plot_to_pixels(double x, double y) {
    if (!plot_.active())
        return {0.0f, 0.0f};
    const ImVec2 px = ImPlot::PlotToPixels(x, y);
    return {px.x, px.y};
}

std::pair<float, float> ImGuiUiBackend::plot_to_local_pixels(double x, double y) {
    if (!plot_.active())
        return {0.0f, 0.0f};
    const ImVec2 px = ImPlot::PlotToPixels(x, y);
    return {px.x - plot_.bounds().Min.x, px.y - plot_.bounds().Min.y};
}

std::pair<double, double> ImGuiUiBackend::pixels_to_plot(float px, float py) {
    if (!plot_.active())
        return {0.0, 0.0};
    const ImPlotPoint pt = ImPlot::PixelsToPlot(px, py);
    return {pt.x, pt.y};
}

std::pair<double, double> ImGuiUiBackend::local_pixels_to_plot(float lx, float ly) {
    if (!plot_.active())
        return {0.0, 0.0};
    const ImPlotPoint pt = ImPlot::PixelsToPlot(plot_.bounds().Min.x + lx, plot_.bounds().Min.y + ly);
    return {pt.x, pt.y};
}

void ImGuiUiBackend::set_next_plot_suppress_pan(bool suppress) {
    plot_.suppress_next_pan(suppress);
}

void ImGuiUiBackend::set_next_plot_capture_active(bool active) {
    plot_.capture_next_input(active);
}

UiPlotLimits ImGuiUiBackend::plot_limits() {
    if (!plot_.active())
        return UiPlotLimits{};
    const ImPlotRect r = ImPlot::GetPlotLimits();
    return UiPlotLimits{r.X.Min, r.X.Max, r.Y.Min, r.Y.Max};
}

void ImGuiUiBackend::plot_draw_line(
    float x1,
    float y1,
    float x2,
    float y2,
    std::uint32_t color,
    float thickness) {
    if (!plot_.active() || thickness <= 0.0f)
        return;
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    ImPlot::PushPlotClipRect();
    dl->AddLine(ImVec2(x1, y1), ImVec2(x2, y2), static_cast<ImU32>(color), thickness);
    ImPlot::PopPlotClipRect();
}

void ImGuiUiBackend::plot_draw_rect(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t color,
    float thickness) {
    if (!plot_.active() || thickness <= 0.0f)
        return;
    const ImVec2 p_min(std::min(x, x + w), std::min(y, y + h));
    const ImVec2 p_max(std::max(x, x + w), std::max(y, y + h));
    if (p_max.x <= p_min.x || p_max.y <= p_min.y)
        return;
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    ImPlot::PushPlotClipRect();
    dl->AddRect(p_min, p_max, static_cast<ImU32>(color), 0.0f, thickness, ImDrawFlags_None);
    ImPlot::PopPlotClipRect();
}

void ImGuiUiBackend::plot_draw_rect_filled(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t color) {
    if (!plot_.active())
        return;
    const ImVec2 p_min(std::min(x, x + w), std::min(y, y + h));
    const ImVec2 p_max(std::max(x, x + w), std::max(y, y + h));
    if (p_max.x <= p_min.x || p_max.y <= p_min.y)
        return;
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    ImPlot::PushPlotClipRect();
    dl->AddRectFilled(p_min, p_max, static_cast<ImU32>(color), 0.0f, ImDrawFlags_None);
    ImPlot::PopPlotClipRect();
}

void ImGuiUiBackend::plot_draw_circle(
    float cx,
    float cy,
    float r,
    std::uint32_t color,
    float thickness) {
    if (!plot_.active() || r <= 0.0f || thickness <= 0.0f)
        return;
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    ImPlot::PushPlotClipRect();
    dl->AddCircle(ImVec2(cx, cy), r, static_cast<ImU32>(color), 0, thickness);
    ImPlot::PopPlotClipRect();
}

void ImGuiUiBackend::plot_draw_circle_filled(
    float cx,
    float cy,
    float r,
    std::uint32_t color) {
    if (!plot_.active() || r <= 0.0f)
        return;
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    ImPlot::PushPlotClipRect();
    dl->AddCircleFilled(ImVec2(cx, cy), r, static_cast<ImU32>(color), 0);
    ImPlot::PopPlotClipRect();
}

void ImGuiUiBackend::plot_draw_text(
    float x,
    float y,
    std::string_view text,
    std::uint32_t color,
    bool mono) {
    if (!plot_.active() || text.empty())
        return;
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    ImFont* raw_font = mono ? look_.mono_font : look_.ui_font;
    ImFont* font = raw_font ? raw_font : ImGui::GetFont();
    const float raw_size = mono ? look_.mono_size : look_.ui_size;
    const float font_size = raw_size > 0.0f ? raw_size : ImGui::GetFontSize();

    ImPlot::PushPlotClipRect();
    const ImVec2 cmin = dl->GetClipRectMin();
    const ImVec2 cmax = dl->GetClipRectMax();
    dl->AddText(
        font,
        font_size,
        ImVec2(x, y),
        static_cast<ImU32>(color),
        text.data(),
        text.data() + text.size());
    if ((color >> 24) != 0u && font) {
        const ImVec2 sz = font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, text.data(), text.data() + text.size());
        record_text_item(text, x, y, x + sz.x, y + sz.y, cmin, cmax, text_regions_.plot(), true, true);
    }
    ImPlot::PopPlotClipRect();
}

void ImGuiUiBackend::plot_finish() {
    if (!plot_.active())
        return;
    vector_surface_.finish_overlay(ActiveSurfaceKind::Plot);
    if (ImPlotContext* gp = ImPlot::GetCurrentContext(); gp && gp->CurrentPlot) {
        if (plot_overlay_hook_ && *plot_overlay_hook_)
            (*plot_overlay_hook_)();
        const ImVec2 plot_pos = ImPlot::GetPlotPos();
        const ImVec2 plot_size = ImPlot::GetPlotSize();
        plot_.end_plot(*gp, plot_appearance_history_, plot_body_id_);

        const ImVec2 rmin = ImGui::GetItemRectMin();
        const ImVec2 rmax = ImGui::GetItemRectMax();
        if (rmax.x > rmin.x && rmax.y > rmin.y) {
            record_rect_item("plot", plot_.title(), rmin, rmax);
        } else {
            record_rect_item(
                "plot",
                plot_.title(),
                plot_pos,
                ImVec2(plot_pos.x + plot_size.x, plot_pos.y + plot_size.y));
        }
    }

    plot_.close();
}

// ---- Clipped 2-D canvas & 2-D vector surface -------------------------------

namespace {

FillOptions to_vector_fill_opts(const UiCanvasFillOptions& opts) {
    FillOptions out;
    out.rule = (opts.rule == UiCanvasFillRule::EvenOdd) ? FillRule::EvenOdd : FillRule::NonZero;
    out.id = opts.id;
    out.hit_padding = opts.hit_padding;
    out.test_hit = opts.key.has_value();
    return out;
}

StrokeOptions to_vector_stroke_opts(const UiCanvasStrokeOptions& opts) {
    StrokeOptions out;
    switch (opts.join) {
        case UiCanvasLineJoin::Round: out.join = LineJoin::Round; break;
        case UiCanvasLineJoin::Bevel: out.join = LineJoin::Bevel; break;
        case UiCanvasLineJoin::Miter:
        default: out.join = LineJoin::Miter; break;
    }
    switch (opts.cap) {
        case UiCanvasLineCap::Round: out.cap = LineCap::Round; break;
        case UiCanvasLineCap::Square: out.cap = LineCap::Square; break;
        case UiCanvasLineCap::Butt:
        default: out.cap = LineCap::Butt; break;
    }
    out.miter_limit = opts.miter_limit;
    out.screen_space_width = opts.screen_space;
    out.id = opts.id;
    out.hit_padding = opts.hit_padding;
    out.test_hit = opts.key.has_value();
    return out;
}

}  // namespace

UiCanvasInput ImGuiUiBackend::capture_plot_canvas_input(ImVec2 rmin, ImVec2 rmax) const {
    const ImPlotContext* gp = ImPlot::GetCurrentContext();
    const ImPlotPlot* cur_plot = gp ? gp->CurrentPlot : nullptr;
    const ImGuiID plot_id = cur_plot ? cur_plot->ID : 0;
    const ImGuiContext* g = ImGui::GetCurrentContext();
    // ImPlot submits its plot rect with ImGuiButtonFlags_AllowOverlap, which defers
    // plot.Hovered by one frame on pointer entry even after ItemHoverable passes all
    // window/rect/occlusion checks and sets g->HoveredId = plot_id. Accepting
    // g->HoveredId == plot_id gives canvas.* inside plot.begin zero-frame hover latency
    // matching canvas.begin and scene.begin.
    const bool hovered = ImPlot::IsPlotHovered() || (plot_id != 0 && g && g->HoveredId == plot_id);
    const bool active = (plot_id != 0 && g && g->ActiveId == plot_id) || (cur_plot && cur_plot->Held);
    const bool activated =
        (plot_id != 0 && g && g->ActiveId == plot_id && g->ActiveIdPreviousFrame != plot_id);
    const bool deactivated =
        (plot_id != 0 && g && g->ActiveId != plot_id && g->ActiveIdPreviousFrame == plot_id);
    const bool owns_wheel = hovered || active;
    return capture_canvas_input_from_flags(
        rmin, rmax, hovered, active, activated, deactivated, owns_wheel, owns_wheel);
}

ImDrawList* ImGuiUiBackend::active_surface_draw_list() const {
    switch (vector_surface_.kind()) {
        case ActiveSurfaceKind::Canvas:
            return canvas_.draw_list();
        case ActiveSurfaceKind::Plot:
            if (!plot_.active() || plot_.clip().Max.x <= plot_.clip().Min.x ||
                plot_.clip().Max.y <= plot_.clip().Min.y) {
                return nullptr;
            }
            return ImPlot::GetPlotDrawList();
        case ActiveSurfaceKind::Scene:
            if (!scene_.open() || !scene_.draw_list() ||
                scene_.clip().Max.x <= scene_.clip().Min.x || scene_.clip().Max.y <= scene_.clip().Min.y) {
                return nullptr;
            }
            return scene_.draw_list();
        case ActiveSurfaceKind::None:
        default:
            return nullptr;
    }
}

ImVec2 ImGuiUiBackend::active_surface_clip_min() const {
    switch (vector_surface_.kind()) {
        case ActiveSurfaceKind::Plot: return plot_.clip().Min;
        case ActiveSurfaceKind::Scene: return scene_.clip().Min;
        case ActiveSurfaceKind::Canvas:
        case ActiveSurfaceKind::None:
        default:
            return canvas_.clip().Min;
    }
}

ImVec2 ImGuiUiBackend::active_surface_clip_max() const {
    switch (vector_surface_.kind()) {
        case ActiveSurfaceKind::Plot: return plot_.clip().Max;
        case ActiveSurfaceKind::Scene: return scene_.clip().Max;
        case ActiveSurfaceKind::Canvas:
        case ActiveSurfaceKind::None:
        default:
            return canvas_.clip().Max;
    }
}

int ImGuiUiBackend::active_surface_region_id() const {
    switch (vector_surface_.kind()) {
        case ActiveSurfaceKind::Plot: return text_regions_.plot();
        case ActiveSurfaceKind::Scene: return text_regions_.scene();
        case ActiveSurfaceKind::Canvas:
        case ActiveSurfaceKind::None:
        default:
            return text_regions_.canvas();
    }
}

void ImGuiUiBackend::finish_open_canvas_for_imgui() {
    vector_surface_.finish_open_canvas_for_imgui();
}

TextOptions ImGuiUiBackend::resolve_vector_text_options(const UiCanvasTextOptions& opts) const {
    TextOptions out;
    ImFont* raw_font = opts.mono ? look_.mono_font : look_.ui_font;
    out.font = raw_font ? raw_font : (ImGui::GetCurrentContext() ? ImGui::GetFont() : nullptr);
    if (opts.size > 0.0f && std::isfinite(opts.size)) {
        out.font_size = opts.size;
    } else {
        const float raw_size = opts.mono ? look_.mono_size : look_.ui_size;
        out.font_size = raw_size > 0.0f
            ? raw_size
            : (ImGui::GetCurrentContext() ? ImGui::GetFontSize() : 13.0f);
    }
    out.align_x = opts.align_x;
    out.align_y = opts.align_y;
    out.id = opts.id;
    out.test_hit = opts.key.has_value();
    return out;
}

void ImGuiUiBackend::record_canvas_mark_hit_and_highlight(
    const std::optional<UiPickKey>& key,
    std::string_view key_space,
    bool auto_highlight,
    bool selectable,
    bool hit) {
    if (!key.has_value())
        return;
    const std::string sp = key_space.empty() ? std::string("default") : std::string(key_space);
    const UiCanvasInput input = vector_surface_.input();
    const bool just_hovered = hit && (input.hovered || input.active);
    const bool just_clicked = hit && input.clicked.left && selectable;
    if (just_hovered || just_clicked) {
        UiPickData pk;
        pk.key = *key;
        pk.space = sp;
        pk.panel = panel_id_;
        if (auto iv = key->as_int()) {
            pk.index = *iv;
            pk.row = *iv;
        }
        pk.x = static_cast<double>(input.x);
        pk.y = static_cast<double>(input.y);
        if (just_hovered)
            last_mark_pick_.hover_pick = pk;
        if (just_clicked)
            last_mark_pick_.click_pick = std::move(pk);
    }
    if (auto_highlight) {
        vector_surface_.flush();
        draw_key_highlight(vector_surface_.draw_list(), sp, *key, just_hovered, just_clicked,
            [&](bool is_hov, bool is_sel) {
                ImU32 ring = 0, halo = 0;
                mark_highlight_colors(is_hov, is_sel, &ring, &halo);
                vector_surface_.emit_highlight_last(ring, halo, is_sel ? 2.8f : 1.8f, is_sel ? 7.5f : 4.8f);
                if (is_sel) vector_surface_.emit_highlight_last(
                    sternbild::with_alpha(sternbild::col::parchment, 210), 0u, 1.0f, 0.0f);
            });
    }
}

UiCanvasRect ImGuiUiBackend::open_canvas(std::string_view id, float w, float h, bool legacy) {
    before_item();
    const std::string id_str = id.empty() ? std::string("##canvas") : std::string(id);
    const ImRect rect = canvas_.open(id_str.c_str(), w, h, ImRect(panel_min_, panel_max_));
    vector_surface_.prepare(capture_last_item_canvas_input(rect.Min, rect.Max), legacy);
    text_regions_.begin_canvas();

    const ImRect clip = canvas_.clip();
    const VectorPointerScreen ptr = vector_surface_.pointer(rect.Min);
    const ImVec2 origin = legacy ? ImVec2(0.0f, 0.0f) : rect.Min;
    vector_surface_.open(ActiveSurfaceKind::Canvas, canvas_.draw_list(), clip.Min, clip.Max, origin, ptr);

    record_rect_item("canvas", id_str, rect.Min, rect.Max);
    return UiCanvasRect{rect.Min.x, rect.Min.y, rect.GetWidth(), rect.GetHeight()};
}

UiCanvasInput ImGuiUiBackend::canvas_begin(std::string_view id, float w, float h) {
    open_canvas(id, w, h, false);
    return vector_surface_.input();
}

std::string ImGuiUiBackend::canvas_finish() {
    return vector_surface_.canvas_finish(canvas_);
}

void ImGuiUiBackend::canvas_unwind() {
    vector_surface_.canvas_unwind(canvas_);
}

std::string ImGuiUiBackend::canvas_hit() const {
    return vector_surface_.canvas_hit();
}

UiCanvasRect ImGuiUiBackend::canvas_reserve(std::string_view id, float w, float h) {
    return open_canvas(id, w, h, true);
}

UiCanvasInput ImGuiUiBackend::canvas_input() const {
    return vector_surface_.input();
}

UiCanvasLocalPointer ImGuiUiBackend::canvas_local_pointer() const {
    if (vector_surface_.active()) {
        const VectorLocalPointer vlp = vector_surface_.local_pointer();
        UiCanvasLocalPointer out;
        out.hovered = vlp.hovered;
        out.active = vlp.active;
        out.x = vlp.x;
        out.y = vlp.y;
        out.dx = vlp.dx;
        out.dy = vlp.dy;
        out.origin_x = vlp.origin_x;
        out.origin_y = vlp.origin_y;
        out.drag_x = vlp.drag_x;
        out.drag_y = vlp.drag_y;
        out.down = vlp.down;
        out.pressed = vlp.pressed;
        out.dragging = vlp.dragging;
        out.released = vlp.released;
        out.clicked = vlp.clicked;
        out.double_clicked = vlp.double_clicked;
        return out;
    }
    return UiBackend::canvas_local_pointer();
}

bool ImGuiUiBackend::canvas_push_transform(std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    if (!vector_surface_.push_transform()) {
        if (error_out)
            *error_out = vector_surface_.last_error();
        vector_surface_.clear_error();
        return false;
    }
    return true;
}

bool ImGuiUiBackend::canvas_pop_transform(std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    if (!vector_surface_.pop_transform()) {
        if (error_out)
            *error_out = vector_surface_.last_error();
        vector_surface_.clear_error();
        return false;
    }
    return true;
}

void ImGuiUiBackend::canvas_reset_transform() {
    if (vector_surface_.active())
        vector_surface_.reset_transform();
}

bool ImGuiUiBackend::canvas_translate(float dx, float dy, std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    vector_surface_.translate(dx, dy);
    return vector_surface_.consume_vector_error(error_out);
}

bool ImGuiUiBackend::canvas_rotate(float radians, std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    vector_surface_.rotate(radians);
    return vector_surface_.consume_vector_error(error_out);
}

bool ImGuiUiBackend::canvas_scale(float sx, float sy, std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    vector_surface_.scale(sx, sy);
    return vector_surface_.consume_vector_error(error_out);
}

std::pair<float, float> ImGuiUiBackend::canvas_to_local(float sx, float sy) const {
    if (vector_surface_.active()) {
        const ImVec2 lp = vector_surface_.to_local(sx, sy);
        return {lp.x, lp.y};
    }
    return {sx, sy};
}

std::pair<float, float> ImGuiUiBackend::canvas_to_screen(float lx, float ly) const {
    if (vector_surface_.active()) {
        const ImVec2 sp = vector_surface_.to_screen(lx, ly);
        return {sp.x, sp.y};
    }
    return {lx, ly};
}

std::pair<float, float> ImGuiUiBackend::canvas_to_surface_pixels(float lx, float ly) const {
    ImVec2 sp(lx, ly);
    if (vector_surface_.active())
        sp = vector_surface_.to_screen(lx, ly);
    ImVec2 origin(0.0f, 0.0f);
    if (vector_surface_.kind() == ActiveSurfaceKind::Plot)
        origin = plot_.bounds().Min;
    else if (vector_surface_.kind() == ActiveSurfaceKind::Scene)
        origin = scene_.origin();
    else if (!vector_surface_.legacy())
        origin = canvas_.bounds().Min;
    return {sp.x - origin.x, sp.y - origin.y};
}

bool ImGuiUiBackend::escape_pressed() const {
    return ImGui::GetCurrentContext() != nullptr && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
}

UiGesturePointer ImGuiUiBackend::gesture_pointer() const {
    UiGesturePointer ptr;
    if (!ImGui::GetCurrentContext())
        return ptr;
    const ImGuiIO& io = ImGui::GetIO();
    const bool valid_mouse = ImGui::IsMousePosValid(&io.MousePos);
    ptr.valid = valid_mouse;
    const UiCanvasInput input = vector_surface_.input();
    ptr.hovered = input.hovered;
    ptr.surface_active = input.active;

    ImVec2 origin(0.0f, 0.0f);
    ImVec2 rmin(0.0f, 0.0f);
    ImVec2 rmax(0.0f, 0.0f);
    if (vector_surface_.kind() == ActiveSurfaceKind::Plot) {
        origin = plot_.bounds().Min;
        rmin = plot_.bounds().Min;
        rmax = plot_.bounds().Max;
    } else if (vector_surface_.kind() == ActiveSurfaceKind::Scene) {
        origin = scene_.origin();
        rmin = scene_.origin();
        rmax = ImVec2(scene_.rect().x + scene_.rect().w, scene_.rect().y + scene_.rect().h);
    } else {
        const ImRect bounds = canvas_.bounds();
        rmin = bounds.Min;
        rmax = bounds.Max;
        origin = vector_surface_.legacy() ? ImVec2(0.0f, 0.0f) : bounds.Min;
    }

    if (valid_mouse) {
        ptr.screen_x = io.MousePos.x;
        ptr.screen_y = io.MousePos.y;
        ptr.local_x = io.MousePos.x - origin.x;
        ptr.local_y = io.MousePos.y - origin.y;
    }
    if (vector_surface_.kind() != ActiveSurfaceKind::Canvas || !vector_surface_.legacy()) {
        ptr.surface_w = std::max(0.0f, rmax.x - rmin.x);
        ptr.surface_h = std::max(0.0f, rmax.y - rmin.y);
    }
    ptr.left_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    ptr.left_pressed = input.pressed.left;
    ptr.left_released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    ptr.right_down = ImGui::IsMouseDown(ImGuiMouseButton_Right);
    ptr.right_pressed = input.pressed.right;
    ptr.right_released = ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    ptr.escape_pressed = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    return ptr;
}

void ImGuiUiBackend::suppress_surface_navigation() {
    if (vector_surface_.kind() == ActiveSurfaceKind::Plot && plot_.active()) {
        plot_.suppress_navigation();
    } else if (vector_surface_.kind() == ActiveSurfaceKind::Scene && scene_.open() && scene_provider_) {
        scene_provider_->suppress_left_drag_camera();
    }
}

void ImGuiUiBackend::stage_scene_region_gesture(const UiRegionGesture& gesture) {
    if (vector_surface_.kind() == ActiveSurfaceKind::Scene && scene_.open() && scene_provider_)
        scene_provider_->stage_region_gesture(gesture);
}

void ImGuiUiBackend::set_next_scene_suppress_left_drag(bool suppress) {
    scene_.suppress_next_drag(suppress);
}

void ImGuiUiBackend::canvas_begin_path() {
    if (vector_surface_.active())
        vector_surface_.begin_path();
}

bool ImGuiUiBackend::canvas_move_to(float x, float y, std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    if (!vector_surface_.move_to(x, y))
        return vector_surface_.consume_vector_error(error_out);
    return true;
}

bool ImGuiUiBackend::canvas_line_to(float x, float y, std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    if (!vector_surface_.line_to(x, y))
        return vector_surface_.consume_vector_error(error_out);
    return true;
}

bool ImGuiUiBackend::canvas_quad_to(float cx, float cy, float x, float y, std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    if (!vector_surface_.quad_to(cx, cy, x, y))
        return vector_surface_.consume_vector_error(error_out);
    return true;
}

bool ImGuiUiBackend::canvas_cubic_to(
    float c1x,
    float c1y,
    float c2x,
    float c2y,
    float x,
    float y,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    if (!vector_surface_.cubic_to(c1x, c1y, c2x, c2y, x, y))
        return vector_surface_.consume_vector_error(error_out);
    return true;
}

bool ImGuiUiBackend::canvas_arc(
    float cx,
    float cy,
    float r,
    float a0,
    float a1,
    bool ccw,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    if (!vector_surface_.arc_to(cx, cy, r, a0, a1, ccw))
        return vector_surface_.consume_vector_error(error_out);
    return true;
}

void ImGuiUiBackend::canvas_close_path() {
    if (vector_surface_.active())
        (void)vector_surface_.close_path();
}

bool ImGuiUiBackend::canvas_fill(
    std::uint32_t color,
    const UiCanvasFillOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.fill(color, to_vector_fill_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_stroke(
    std::uint32_t color,
    float thickness,
    const UiCanvasStrokeOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.stroke(color, thickness, to_vector_stroke_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

void ImGuiUiBackend::canvas_line(
    float x1,
    float y1,
    float x2,
    float y2,
    std::uint32_t color,
    float thickness) {
    if (thickness <= 0.0f)
        return;
    ImDrawList* dl = canvas_.draw_list();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    canvas_.push_clip(*dl);
    dl->AddLine(ImVec2(x1, y1), ImVec2(x2, y2), static_cast<ImU32>(color), thickness);
    dl->PopClipRect();
}

void ImGuiUiBackend::canvas_rect(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t color,
    float thickness) {
    if (thickness <= 0.0f)
        return;
    const ImVec2 p_min(std::min(x, x + w), std::min(y, y + h));
    const ImVec2 p_max(std::max(x, x + w), std::max(y, y + h));
    if (p_max.x <= p_min.x || p_max.y <= p_min.y)
        return;
    ImDrawList* dl = canvas_.draw_list();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    canvas_.push_clip(*dl);
    dl->AddRect(p_min, p_max, static_cast<ImU32>(color), 0.0f, thickness, ImDrawFlags_None);
    dl->PopClipRect();
}

void ImGuiUiBackend::canvas_rect_filled(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t color) {
    const ImVec2 p_min(std::min(x, x + w), std::min(y, y + h));
    const ImVec2 p_max(std::max(x, x + w), std::max(y, y + h));
    if (p_max.x <= p_min.x || p_max.y <= p_min.y)
        return;
    ImDrawList* dl = canvas_.draw_list();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    canvas_.push_clip(*dl);
    dl->AddRectFilled(p_min, p_max, static_cast<ImU32>(color), 0.0f, ImDrawFlags_None);
    dl->PopClipRect();
}

void ImGuiUiBackend::canvas_circle(
    float cx,
    float cy,
    float r,
    std::uint32_t color,
    float thickness) {
    if (r <= 0.0f || thickness <= 0.0f)
        return;
    ImDrawList* dl = canvas_.draw_list();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    canvas_.push_clip(*dl);
    dl->AddCircle(ImVec2(cx, cy), r, static_cast<ImU32>(color), 0, thickness);
    dl->PopClipRect();
}

void ImGuiUiBackend::canvas_circle_filled(
    float cx,
    float cy,
    float r,
    std::uint32_t color) {
    if (r <= 0.0f)
        return;
    ImDrawList* dl = canvas_.draw_list();
    if (!dl)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    canvas_.push_clip(*dl);
    dl->AddCircleFilled(ImVec2(cx, cy), r, static_cast<ImU32>(color), 0);
    dl->PopClipRect();
}

void ImGuiUiBackend::canvas_polyline(
    const std::pair<float, float>* pts,
    std::size_t count,
    std::uint32_t color,
    bool closed,
    float thickness) {
    if (!pts || count < 2 || thickness <= 0.0f)
        return;
    ImDrawList* dl = canvas_.draw_list();
    if (!dl)
        return;

    std::vector<ImVec2> vertices;
    vertices.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        vertices.emplace_back(pts[i].first, pts[i].second);

    if (vector_surface_.active())
        vector_surface_.flush();
    const ImDrawFlags flags = closed ? ImDrawFlags_Closed : ImDrawFlags_None;
    canvas_.push_clip(*dl);
    dl->AddPolyline(
        vertices.data(),
        static_cast<int>(vertices.size()),
        static_cast<ImU32>(color),
        thickness,
        flags);
    dl->PopClipRect();
}

namespace {

// Each line of `text` cut to `width`.
std::string fit_lines(std::string_view text, float width, const std::function<float(std::string_view)>& width_of) {
    std::string out;
    for (std::size_t from = 0; from <= text.size();) {
        const std::size_t to = std::min(text.find('\n', from), text.size());
        if (from > 0) out.push_back('\n');
        out += caliper_host::fit_with_ellipsis(text.substr(from, to - from), width, width_of);
        from = to + 1;
    }
    return out;
}

// A text that an edge of its canvas cuts: the part that shows, and the place of its anchor from the one of the full text.
struct CutText {
    std::string shown;
    float at = 0.0f;
};

// Fits a text to the part of its box that is between the two edges, whatever its anchor is. No value when the text fits
// or when no part of it shows. `left` and `right` are the distances from the anchor to the two edges, and `align` is the
// part of the width on the left of the anchor.
std::optional<CutText> cut_at_canvas_edge(std::string_view text, float width, float left, float right, float align,
                                          float tolerance, const std::function<float(std::string_view)>& width_of) {
    const float start = -width * align, end = start + width;
    if (start >= -left - tolerance && end <= right + tolerance) return {};
    const float from = std::max(start, -left), to = std::min(end, right);
    if (from >= to) return {};
    return CutText{fit_lines(text, to - from, width_of), from + (to - from) * align};
}

// Moves the left and the right edge of a canvas to the part that shows. The window around the canvas can end before
// the canvas does, for example at its scroll bar or at the end of a table column.
void clip_to_window(ImVec2& clip_min, ImVec2& clip_max) {
    const ImRect& window = ImGui::GetCurrentWindowRead()->ClipRect;
    clip_min.x = std::max(clip_min.x, window.Min.x);
    clip_max.x = std::min(clip_max.x, window.Max.x);
}

}  // namespace

void ImGuiUiBackend::canvas_text(
    float x,
    float y,
    std::string_view text,
    std::uint32_t color,
    bool mono) {
    if (text.empty())
        return;
    ImDrawList* dl = canvas_.draw_list();
    if (!dl)
        return;

    ImFont* raw_font = mono ? look_.mono_font : look_.ui_font;
    ImFont* font = raw_font ? raw_font : ImGui::GetFont();
    const float raw_size = mono ? look_.mono_size : look_.ui_size;
    const float font_size = raw_size > 0.0f ? raw_size : ImGui::GetFontSize();

    const auto size_of = [&](std::string_view part) {
        return font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, part.data(), part.data() + part.size());
    };
    const ImVec2 sz = size_of(text);
    const ImRect clip = canvas_.clip();
    ImVec2 clip_min = clip.Min, clip_max = clip.Max;
    clip_to_window(clip_min, clip_max);
    const auto cut = cut_at_canvas_edge(
        text, sz.x, x - clip_min.x, clip_max.x - x, 0.0f,
        static_cast<float>(limits::kLintTextClipTolerancePx), [&](std::string_view part) { return size_of(part).x; });
    const std::string_view shown = cut ? std::string_view(cut->shown) : text;
    if (vector_surface_.active())
        vector_surface_.flush();
    canvas_.push_clip(*dl);
    dl->AddText(
        font,
        font_size,
        ImVec2(cut ? x + cut->at : x, y),
        static_cast<ImU32>(color),
        shown.data(),
        shown.data() + shown.size());
    dl->PopClipRect();
    if ((color >> 24) != 0u) {
        record_text_item(text, x, y, x + sz.x, y + sz.y, clip_min, clip_max, text_regions_.canvas(), true, false);
    }
}

bool ImGuiUiBackend::canvas_polygon(
    const std::pair<float, float>* pts,
    std::size_t count,
    std::uint32_t color,
    const UiCanvasFillOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    if (!pts || count == 0)
        return true;
    std::vector<ImVec2> vertices;
    vertices.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        vertices.emplace_back(pts[i].first, pts[i].second);
    vector_surface_.clear_error();
    const bool hit = vector_surface_.polygon_filled(vertices, color, to_vector_fill_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_polyline_ex(
    const std::pair<float, float>* pts,
    std::size_t count,
    std::uint32_t color,
    bool closed,
    float thickness,
    const UiCanvasStrokeOptions& opts,
    bool has_opts,
    std::string* error_out) {
    if (vector_surface_.use_legacy_canvas_path(has_opts)) {
        if (vector_surface_.active())
            vector_surface_.flush();
        canvas_polyline(pts, count, color, closed, thickness);
        return true;
    }
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    if (!pts || count == 0)
        return true;
    std::vector<ImVec2> vertices;
    vertices.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        vertices.emplace_back(pts[i].first, pts[i].second);
    vector_surface_.clear_error();
    const bool hit = vector_surface_.polyline_stroked(vertices, closed, color, thickness, to_vector_stroke_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_line_ex(
    float x1,
    float y1,
    float x2,
    float y2,
    std::uint32_t color,
    float thickness,
    const UiCanvasStrokeOptions& opts,
    bool has_opts,
    std::string* error_out) {
    if (vector_surface_.use_legacy_canvas_path(has_opts)) {
        if (vector_surface_.active())
            vector_surface_.flush();
        canvas_line(x1, y1, x2, y2, color, thickness);
        return true;
    }
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.line(x1, y1, x2, y2, color, thickness, to_vector_stroke_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_bezier_cubic(
    float x0,
    float y0,
    float c1x,
    float c1y,
    float c2x,
    float c2y,
    float x3,
    float y3,
    std::uint32_t color,
    float thickness,
    const UiCanvasStrokeOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.bezier_cubic(
        x0, y0, c1x, c1y, c2x, c2y, x3, y3, color, thickness, to_vector_stroke_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_bezier_quad(
    float x0,
    float y0,
    float cx,
    float cy,
    float x2,
    float y2,
    std::uint32_t color,
    float thickness,
    const UiCanvasStrokeOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.bezier_quad(
        x0, y0, cx, cy, x2, y2, color, thickness, to_vector_stroke_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_rect_ex(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t color,
    float thickness,
    const UiCanvasStrokeOptions& opts,
    bool has_opts,
    std::string* error_out) {
    if (vector_surface_.use_legacy_canvas_path(has_opts)) {
        if (vector_surface_.active())
            vector_surface_.flush();
        canvas_rect(x, y, w, h, color, thickness);
        return true;
    }
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.rect_stroked(x, y, w, h, color, thickness, to_vector_stroke_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_rect_filled_ex(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t color,
    const UiCanvasFillOptions& opts,
    bool has_opts,
    std::string* error_out) {
    if (vector_surface_.use_legacy_canvas_path(has_opts)) {
        if (vector_surface_.active())
            vector_surface_.flush();
        canvas_rect_filled(x, y, w, h, color);
        return true;
    }
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.rect_filled(x, y, w, h, color, to_vector_fill_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_rounded_rect(
    float x,
    float y,
    float w,
    float h,
    float r,
    std::uint32_t color,
    float thickness,
    const UiCanvasStrokeOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.rounded_rect_stroked(
        x, y, w, h, r, color, thickness, to_vector_stroke_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_rounded_rect_filled(
    float x,
    float y,
    float w,
    float h,
    float r,
    std::uint32_t color,
    const UiCanvasFillOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.rounded_rect_filled(x, y, w, h, r, color, to_vector_fill_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_circle_ex(
    float cx,
    float cy,
    float r,
    std::uint32_t color,
    float thickness,
    const UiCanvasStrokeOptions& opts,
    bool has_opts,
    std::string* error_out) {
    if (vector_surface_.use_legacy_canvas_path(has_opts)) {
        if (vector_surface_.active())
            vector_surface_.flush();
        canvas_circle(cx, cy, r, color, thickness);
        return true;
    }
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.circle_stroked(cx, cy, r, color, thickness, to_vector_stroke_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_circle_filled_ex(
    float cx,
    float cy,
    float r,
    std::uint32_t color,
    const UiCanvasFillOptions& opts,
    bool has_opts,
    std::string* error_out) {
    if (vector_surface_.use_legacy_canvas_path(has_opts)) {
        if (vector_surface_.active())
            vector_surface_.flush();
        canvas_circle_filled(cx, cy, r, color);
        return true;
    }
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.circle_filled(cx, cy, r, color, to_vector_fill_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_ellipse(
    float cx,
    float cy,
    float rx,
    float ry,
    std::uint32_t color,
    float thickness,
    const UiCanvasStrokeOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.ellipse_stroked(cx, cy, rx, ry, color, thickness, to_vector_stroke_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_ellipse_filled(
    float cx,
    float cy,
    float rx,
    float ry,
    std::uint32_t color,
    const UiCanvasFillOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const bool hit = vector_surface_.ellipse_filled(cx, cy, rx, ry, color, to_vector_fill_opts(opts));
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

bool ImGuiUiBackend::canvas_text_ex(
    float x,
    float y,
    std::string_view text,
    std::uint32_t color,
    const UiCanvasTextOptions& opts,
    bool has_table_opts,
    std::string* error_out) {
    if (vector_surface_.use_legacy_canvas_path(has_table_opts)) {
        if (vector_surface_.active())
            vector_surface_.flush();
        canvas_text(x, y, text, color, opts.mono);
        return true;
    }
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    const TextOptions topts = resolve_vector_text_options(opts);
    const ImVec2 sz = vector_surface_.measure_text(text, topts);
    const float ax = std::isfinite(topts.align_x) ? topts.align_x : 0.0f;
    const float ay = std::isfinite(topts.align_y) ? topts.align_y : 0.0f;
    std::optional<CutText> cut;
    ImVec2 clip_min = active_surface_clip_min(), clip_max = active_surface_clip_max();
    if (vector_surface_.kind() == ActiveSurfaceKind::Canvas) clip_to_window(clip_min, clip_max);
    // The edge of the canvas gives a width only to a text that stands level. A plot and a scene cut the texts at their
    // edge, because their texts move with the data.
    if (const Affine2D& m = vector_surface_.current_transform();
        vector_surface_.kind() == ActiveSurfaceKind::Canvas && m.b == 0.0f && m.c == 0.0f && m.a > 0.0f) {
        const float at = vector_surface_.to_screen(x, y).x;
        cut = cut_at_canvas_edge(
            text, sz.x, (at - clip_min.x) / m.a, (clip_max.x - at) / m.a, ax,
            static_cast<float>(limits::kLintTextClipTolerancePx) / m.a,
            [&](std::string_view part) { return vector_surface_.measure_text(part, topts).x; });
    }
    const bool hit = vector_surface_.draw_text(cut ? x + cut->at : x, y, cut ? std::string_view(cut->shown) : text, color, topts);
    if (!vector_surface_.has_error() && !text.empty() && (color >> 24) != 0u) {
        const float lx0 = x - sz.x * ax;
        const float ly0 = y - sz.y * ay;
        const float lx1 = lx0 + sz.x;
        const float ly1 = ly0 + sz.y;
        const ImVec2 p0 = vector_surface_.to_screen(lx0, ly0);
        const ImVec2 p1 = vector_surface_.to_screen(lx1, ly0);
        const ImVec2 p2 = vector_surface_.to_screen(lx1, ly1);
        const ImVec2 p3 = vector_surface_.to_screen(lx0, ly1);
        const float sx0 = std::min({p0.x, p1.x, p2.x, p3.x});
        const float sy0 = std::min({p0.y, p1.y, p2.y, p3.y});
        const float sx1 = std::max({p0.x, p1.x, p2.x, p3.x});
        const float sy1 = std::max({p0.y, p1.y, p2.y, p3.y});
        const bool allow_outside = (vector_surface_.kind() != ActiveSurfaceKind::Canvas);
        record_text_item(
            text,
            sx0,
            sy0,
            sx1,
            sy1,
            clip_min,
            clip_max,
            active_surface_region_id(),
            true,
            allow_outside);
    }
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return true;
}

std::pair<float, float> ImGuiUiBackend::canvas_text_size(
    std::string_view text,
    const UiCanvasTextOptions& opts) const {
    const ImVec2 sz = vector_surface_.measure_text(text, resolve_vector_text_options(opts));
    return {sz.x, sz.y};
}

void ImGuiUiBackend::canvas_image(
    float x,
    float y,
    float w,
    float h,
    int img_w,
    int img_h,
    const std::uint32_t* rgba_pixels,
    bool border) {
    if (!rgba_pixels || img_w <= 0 || img_h <= 0)
        return;
    ImDrawList* dl = active_surface_draw_list();
    if (!dl)
        return;
    const ImVec2 clip_min = active_surface_clip_min();
    const ImVec2 clip_max = active_surface_clip_max();

    if (vector_surface_.use_legacy_canvas_path(false)) {
        const ImVec2 p_min(std::min(x, x + w), std::min(y, y + h));
        const ImVec2 p_max(std::max(x, x + w), std::max(y, y + h));
        if (p_max.x <= p_min.x || p_max.y <= p_min.y)
            return;
        if (vector_surface_.active())
            vector_surface_.flush();
        draw_rgba_image(dl, clip_min, clip_max, p_min, p_max, img_w, img_h, rgba_pixels, border);
        return;
    }
    if (!vector_surface_.active())
        return;

    const float x0 = std::min(x, x + w);
    const float x1 = std::max(x, x + w);
    const float y0 = std::min(y, y + h);
    const float y1 = std::max(y, y + h);
    if (x1 <= x0 || y1 <= y0)
        return;

    vector_surface_.flush();

    const Affine2D& m = vector_surface_.current_transform();
    const bool axis_aligned_pos =
        std::fabs(m.b) < 1e-5f && std::fabs(m.c) < 1e-5f &&
        m.a > 0.0f && m.d > 0.0f;
    if (axis_aligned_pos) {
        const ImVec2 s0 = vector_surface_.to_screen(x0, y0);
        const ImVec2 s1 = vector_surface_.to_screen(x1, y1);
        if (s1.x <= s0.x || s1.y <= s0.y)
            return;
        draw_rgba_image(dl, clip_min, clip_max, s0, s1, img_w, img_h, rgba_pixels, border);
        return;
    }

    const bool flip_winding = (m.a * m.d - m.b * m.c) < 0.0f;
    const std::size_t total_pixels =
        static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h);
    dl->PushClipRect(clip_min, clip_max, true);
    if (total_pixels > kTextureUploadMinPixels && image_pool_ != nullptr) {
        if (ImTextureData* tex = image_pool_->acquire(img_w, img_h, rgba_pixels)) {
            const ImVec2 c0 = vector_surface_.to_screen(x0, y0);
            const ImVec2 c1 = vector_surface_.to_screen(x1, y0);
            const ImVec2 c2 = vector_surface_.to_screen(x1, y1);
            const ImVec2 c3 = vector_surface_.to_screen(x0, y1);
            if (flip_winding) {
                dl->AddImageQuad(
                    tex->GetTexRef(),
                    c0, c3, c2, c1,
                    ImVec2(0.0f, 0.0f), ImVec2(0.0f, 1.0f), ImVec2(1.0f, 1.0f), ImVec2(1.0f, 0.0f));
            } else {
                dl->AddImageQuad(
                    tex->GetTexRef(),
                    c0, c1, c2, c3,
                    ImVec2(0.0f, 0.0f), ImVec2(1.0f, 0.0f), ImVec2(1.0f, 1.0f), ImVec2(0.0f, 1.0f));
            }
            if (border) {
                const ImU32 rule_col = look_.rule ? look_.rule : sternbild::col::rule;
                if (flip_winding)
                    dl->AddQuad(c0, c3, c2, c1, rule_col, 1.0f);
                else
                    dl->AddQuad(c0, c1, c2, c3, rule_col, 1.0f);
            }
            dl->PopClipRect();
            return;
        }
    }

    const float disp_w = x1 - x0;
    const float disp_h = y1 - y0;
    const float cw = disp_w / static_cast<float>(img_w);
    const float ch = disp_h / static_cast<float>(img_h);
    const bool allow_vtx_offset = (dl->Flags & ImDrawListFlags_AllowVtxOffset) != 0;

    for (int r = 0; r < img_h; ++r) {
        const float ly0 = y0 + static_cast<float>(r) * ch;
        const float ly1 = y0 + static_cast<float>(r + 1) * ch;
        const std::uint32_t* row =
            rgba_pixels + static_cast<std::size_t>(r) * static_cast<std::size_t>(img_w);
        int c = 0;
        while (c < img_w) {
            const std::uint32_t col = row[c];
            int c_end = c + 1;
            while (c_end < img_w && row[c_end] == col)
                ++c_end;
            if ((col & 0xff000000u) != 0u) {
                if constexpr (sizeof(ImDrawIdx) == 2) {
                    if (!allow_vtx_offset &&
                        static_cast<std::size_t>(dl->_VtxCurrentIdx) + 4u > 65535u) {
                        c = img_w;
                        r = img_h;
                        break;
                    }
                }
                const float lx0 = x0 + static_cast<float>(c) * cw;
                const float lx1 = x0 + static_cast<float>(c_end) * cw;
                const ImVec2 q0 = vector_surface_.to_screen(lx0, ly0);
                const ImVec2 q1 = vector_surface_.to_screen(lx1, ly0);
                const ImVec2 q2 = vector_surface_.to_screen(lx1, ly1);
                const ImVec2 q3 = vector_surface_.to_screen(lx0, ly1);
                if (flip_winding)
                    dl->AddQuadFilled(q0, q3, q2, q1, static_cast<ImU32>(col));
                else
                    dl->AddQuadFilled(q0, q1, q2, q3, static_cast<ImU32>(col));
            }
            c = c_end;
        }
    }
    if (border) {
        const ImU32 rule_col = look_.rule ? look_.rule : sternbild::col::rule;
        const ImVec2 c0 = vector_surface_.to_screen(x0, y0);
        const ImVec2 c1 = vector_surface_.to_screen(x1, y0);
        const ImVec2 c2 = vector_surface_.to_screen(x1, y1);
        const ImVec2 c3 = vector_surface_.to_screen(x0, y1);
        if (flip_winding)
            dl->AddQuad(c0, c3, c2, c1, rule_col, 1.0f);
        else
            dl->AddQuad(c0, c1, c2, c3, rule_col, 1.0f);
    }
    dl->PopClipRect();
}

void ImGuiUiBackend::canvas_image_ex(
    float x,
    float y,
    float w,
    float h,
    int img_w,
    int img_h,
    const std::uint32_t* rgba_pixels,
    const UiImageOptions& opts) {
    canvas_image(x, y, w, h, img_w, img_h, rgba_pixels, opts.border);
    if (!opts.key.has_value())
        return;
    ImDrawList* dl = active_surface_draw_list();
    if (!dl)
        return;
    const ImVec2 clip_min = active_surface_clip_min();
    const ImVec2 clip_max = active_surface_clip_max();
    const float x0 = std::min(x, x + w);
    const float x1 = std::max(x, x + w);
    const float y0 = std::min(y, y + h);
    const float y1 = std::max(y, y + h);
    if (x1 <= x0 || y1 <= y0)
        return;

    const std::string space = opts.key_space.empty() ? std::string("default") : opts.key_space;
    const ImGuiIO& io = ImGui::GetIO();
    const UiCanvasInput input = vector_surface_.input();
    const bool pointer_in_canvas =
        (input.hovered || input.clicked.left) &&
        ImGui::IsMousePosValid(&io.MousePos) &&
        io.MousePos.x >= clip_min.x && io.MousePos.x <= clip_max.x &&
        io.MousePos.y >= clip_min.y && io.MousePos.y <= clip_max.y;

    bool hit = false;
    if (vector_surface_.use_legacy_canvas_path(false)) {
        if (pointer_in_canvas &&
            io.MousePos.x >= x0 && io.MousePos.x <= x1 &&
            io.MousePos.y >= y0 && io.MousePos.y <= y1) {
            hit = true;
        }
    } else if (vector_surface_.active()) {
        const Affine2D& m = vector_surface_.current_transform();
        const float det = m.a * m.d - m.b * m.c;
        if (pointer_in_canvas && std::fabs(det) > 1e-8f) {
            const ImVec2 lp = vector_surface_.to_local(io.MousePos.x, io.MousePos.y);
            if (lp.x >= x0 && lp.x <= x1 && lp.y >= y0 && lp.y <= y1)
                hit = true;
        }
    }

    std::optional<UiPickData> jh;
    std::optional<UiPickData> jc;
    if (hit) {
        UiPickData pk;
        pk.key = *opts.key;
        pk.space = space;
        pk.panel = panel_id_;
        if (auto iv = opts.key->as_int()) {
            pk.index = *iv;
            pk.row = *iv;
        }
        pk.x = static_cast<double>(input.x);
        pk.y = static_cast<double>(input.y);
        if (input.hovered) {
            last_mark_pick_.hover_pick = pk;
            jh = pk;
        }
        if (input.clicked.left && opts.selectable) {
            last_mark_pick_.click_pick = pk;
            jc = std::move(pk);
        }
    }

    if (vector_surface_.use_legacy_canvas_path(false)) {
        draw_image_rect_highlights(
            dl, clip_min, clip_max, ImVec2(x0, y0), ImVec2(x1, y1),
            space, opts.key, img_w, img_h, opts.auto_highlight, jh, jc);
    } else if (vector_surface_.active()) {
        const Affine2D& m = vector_surface_.current_transform();
        const bool axis_aligned_pos =
            std::fabs(m.b) < 1e-5f && std::fabs(m.c) < 1e-5f && m.a > 0.0f && m.d > 0.0f;
        if (axis_aligned_pos) {
            draw_image_rect_highlights(
                dl, clip_min, clip_max,
                vector_surface_.to_screen(x0, y0), vector_surface_.to_screen(x1, y1),
                space, opts.key, img_w, img_h, opts.auto_highlight, jh, jc);
        } else {
            draw_image_quad_highlights(
                dl, clip_min, clip_max,
                vector_surface_.to_screen(x0, y0),
                vector_surface_.to_screen(x1, y0),
                vector_surface_.to_screen(x1, y1),
                vector_surface_.to_screen(x0, y1),
                space, opts.key, img_w, img_h, opts.auto_highlight, jh, jc);
        }
    }
}

UiSourceMarkPick ImGuiUiBackend::canvas_image_source(
    float x,
    float y,
    float w,
    float h,
    const UiSourceImageRequest& req) {
    UiSourceMarkPick pick;
    ImDrawList* dl = active_surface_draw_list();
    if (!dl)
        return pick;
    const ImVec2 clip_min = active_surface_clip_min();
    const ImVec2 clip_max = active_surface_clip_max();

    const std::string widget_key =
        "cimg:" + std::to_string(active_surface_region_id()) + ":" + std::to_string(canvas_.next_image()) +
        ":" + req.source.source_id;
    int parsed_w = 0;
    int parsed_h = 0;
    int channels = 1;
    bool chw = false;
    (void)parse_ui_source_image_dims(req.source, /*scalar_only=*/false, &parsed_w, &parsed_h, &channels, &chw);

    ImTextureRef tex_ref;
    int img_w = 0;
    int img_h = 0;
    if (!resolve_source_texture_ref(widget_key, req, &tex_ref, &img_w, &img_h))
        return pick;

    const UiCanvasInput input = vector_surface_.input();
    auto emit_pick_uv = [&](float u, float v) {
        if (img_w <= 0 || img_h <= 0 || !std::isfinite(u) || !std::isfinite(v))
            return;
        if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
            return;
        const int tx = std::clamp(static_cast<int>(std::floor(u * static_cast<float>(img_w))), 0, img_w - 1);
        const int ty = std::clamp(static_cast<int>(std::floor(v * static_cast<float>(img_h))), 0, img_h - 1);
        UiPickData pk = build_source_texel_pick(req, widget_key, img_w, img_h, channels, tx, ty);
        if (input.hovered)
            pick.hover_pick = pk;
        if (input.clicked.left && req.selectable)
            pick.click_pick = std::move(pk);
    };

    const std::string resolved_space = !req.key_space.empty() ? req.key_space : req.source.source_id;
    const ImGuiIO& io = ImGui::GetIO();
    const bool pointer_in_canvas =
        (input.hovered || input.clicked.left) &&
        ImGui::IsMousePosValid(&io.MousePos) &&
        io.MousePos.x >= clip_min.x && io.MousePos.x <= clip_max.x &&
        io.MousePos.y >= clip_min.y && io.MousePos.y <= clip_max.y;

    if (vector_surface_.use_legacy_canvas_path(false)) {
        const ImVec2 p_min(std::min(x, x + w), std::min(y, y + h));
        const ImVec2 p_max(std::max(x, x + w), std::max(y, y + h));
        if (p_max.x <= p_min.x || p_max.y <= p_min.y)
            return pick;
        if (vector_surface_.active())
            vector_surface_.flush();
        draw_source_texture_rect(dl, clip_min, clip_max, p_min, p_max, tex_ref, img_w, img_h, req.border);
        if (pointer_in_canvas &&
            io.MousePos.x >= p_min.x && io.MousePos.x < p_max.x &&
            io.MousePos.y >= p_min.y && io.MousePos.y < p_max.y) {
            emit_pick_uv(
                (io.MousePos.x - p_min.x) / (p_max.x - p_min.x),
                (io.MousePos.y - p_min.y) / (p_max.y - p_min.y));
        }
        draw_image_rect_highlights(
            dl, clip_min, clip_max, p_min, p_max,
            resolved_space, req.key, img_w, img_h, req.auto_highlight,
            pick.hover_pick, pick.click_pick);
        return pick;
    }
    if (!vector_surface_.active())
        return pick;

    const float x0 = std::min(x, x + w);
    const float x1 = std::max(x, x + w);
    const float y0 = std::min(y, y + h);
    const float y1 = std::max(y, y + h);
    if (x1 <= x0 || y1 <= y0)
        return pick;

    vector_surface_.flush();

    const Affine2D& m = vector_surface_.current_transform();
    const bool axis_aligned_pos =
        std::fabs(m.b) < 1e-5f && std::fabs(m.c) < 1e-5f &&
        m.a > 0.0f && m.d > 0.0f;
    ImVec2 s0(0.0f, 0.0f);
    ImVec2 s1(0.0f, 0.0f);
    ImVec2 q0(0.0f, 0.0f);
    ImVec2 q1(0.0f, 0.0f);
    ImVec2 q2(0.0f, 0.0f);
    ImVec2 q3(0.0f, 0.0f);
    if (axis_aligned_pos) {
        s0 = vector_surface_.to_screen(x0, y0);
        s1 = vector_surface_.to_screen(x1, y1);
        if (s1.x <= s0.x || s1.y <= s0.y)
            return pick;
        draw_source_texture_rect(dl, clip_min, clip_max, s0, s1, tex_ref, img_w, img_h, req.border);
    } else {
        q0 = vector_surface_.to_screen(x0, y0);
        q1 = vector_surface_.to_screen(x1, y0);
        q2 = vector_surface_.to_screen(x1, y1);
        q3 = vector_surface_.to_screen(x0, y1);
        draw_source_texture_quad(dl, clip_min, clip_max, q0, q1, q2, q3, tex_ref, img_w, img_h, req.border);
    }

    const float det = m.a * m.d - m.b * m.c;
    if (pointer_in_canvas && std::fabs(det) > 1e-8f) {
        const ImVec2 lp = vector_surface_.to_local(io.MousePos.x, io.MousePos.y);
        if (lp.x >= x0 && lp.x < x1 && lp.y >= y0 && lp.y < y1) {
            emit_pick_uv((lp.x - x0) / (x1 - x0), (lp.y - y0) / (y1 - y0));
        }
    }

    if (axis_aligned_pos) {
        draw_image_rect_highlights(
            dl, clip_min, clip_max, s0, s1,
            resolved_space, req.key, img_w, img_h, req.auto_highlight,
            pick.hover_pick, pick.click_pick);
    } else {
        draw_image_quad_highlights(
            dl, clip_min, clip_max, q0, q1, q2, q3,
            resolved_space, req.key, img_w, img_h, req.auto_highlight,
            pick.hover_pick, pick.click_pick);
    }
    return pick;
}

bool ImGuiUiBackend::canvas_mark(
    float x,
    float y,
    float w,
    float h,
    const UiCanvasMarkOptions& opts,
    std::string* error_out) {
    if (!vector_surface_.require_active_vector_surface(error_out))
        return false;
    vector_surface_.clear_error();
    FillOptions fopts;
    fopts.id = opts.id;
    fopts.hit_padding = opts.hit_padding;
    fopts.test_hit = true;
    const bool hit = vector_surface_.rect_filled(x, y, w, h, 0u, fopts);
    if (!vector_surface_.consume_vector_error(error_out))
        return false;
    record_canvas_mark_hit_and_highlight(opts.key, opts.key_space, opts.auto_highlight, opts.selectable, hit);
    return hit;
}

// ---- Embedded GPU scene viewports ------------------------------------------

void ImGuiUiBackend::abort_from_checkpoint(void* user) {
    if (user)
        static_cast<ImGuiUiBackend*>(user)->scene_abort();
}

bool ImGuiUiBackend::scene_begin(
    std::string_view id,
    float w,
    float h,
    const UiSceneOpts& opts) {
    before_item();

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float eff_w = std::max(1.0f, w <= 0.0f ? avail.x : w);
    const float eff_h = std::max(1.0f, h <= 0.0f ? avail.y : h);
    const std::string id_str = id.empty() ? std::string("##scene") : std::string(id);

    if (opts.delegate) {
        if (!scene_delegate_hook_ || !*scene_delegate_hook_)
            return false;
        const ImVec2 rmin = ImGui::GetCursorScreenPos();
        const ImVec2 rmax(rmin.x + eff_w, rmin.y + eff_h);
        if (!(*scene_delegate_hook_)(rmin.x, rmin.y, rmax.x, rmax.y))
            return false;
        record_rect_item("scene", id_str, rmin, rmax);
        scene_.delegate({rmin, rmax}, {eff_w, eff_h}, {panel_min_, panel_max_});
        return true;
    }

    const std::string btn_id = "##scene_vp_" + id_str;

    ImGui::InvisibleButton(
        btn_id.c_str(),
        ImVec2(eff_w, eff_h),
        ImGuiButtonFlags_MouseButtonLeft |
            ImGuiButtonFlags_MouseButtonRight |
            ImGuiButtonFlags_MouseButtonMiddle);
    const ImVec2 rmin = ImGui::GetItemRectMin();
    const ImVec2 rmax = ImGui::GetItemRectMax();

    const UiCanvasInput canvas_inp = capture_last_item_canvas_input(rmin, rmax);
    record_rect_item("scene", id_str, rmin, rmax);

    if (!scene_.begin({rmin, rmax}, {panel_min_, panel_max_}, opts, canvas_inp,
                      scene_provider_, panel_id_, id_str, look_))
        return false;
    ImDrawList* dl = scene_.draw_list();
    text_regions_.begin_scene();

    // Bind VectorSurface to the scene overlay channel (channel 1) in viewport-local pixels.
    vector_surface_.prepare(scene_.canvas_input(), false);
    ImDrawList* vec_dl =
        (dl && scene_.clip().Max.x > scene_.clip().Min.x && scene_.clip().Max.y > scene_.clip().Min.y)
            ? dl
            : nullptr;
    const VectorPointerScreen ptr = vector_surface_.pointer(rmin);
    vector_surface_.open(ActiveSurfaceKind::Scene, vec_dl, scene_.clip().Min, scene_.clip().Max, rmin, ptr);

    caliper_host::UiCheckpoint::set_active_scene(true, &ImGuiUiBackend::abort_from_checkpoint, this);
    return true;
}

void ImGuiUiBackend::scene_points(std::string_view id, const UiScenePoints& pts) {
    scene_.stage_points(scene_provider_, id, pts);
}

void ImGuiUiBackend::scene_lines(std::string_view id, const UiSceneLines& lines) {
    scene_.stage_lines(scene_provider_, id, lines);
}

void ImGuiUiBackend::scene_points_source(std::string_view id, const UiSceneSourcePoints& pts) {
    if (!scene_.open() || !scene_provider_)
        return;
    scene_provider_->stage_points_source(id, pts);
}

void ImGuiUiBackend::scene_lines_source(std::string_view id, const UiSceneSourceLines& lines) {
    if (!scene_.open() || !scene_provider_)
        return;
    scene_provider_->stage_lines_source(id, lines);
}

UiCanvasRect ImGuiUiBackend::scene_rect() const {
    return scene_.rect();
}

UiSceneInput ImGuiUiBackend::scene_input() const {
    return scene_.input();
}

std::pair<float, float> ImGuiUiBackend::scene_world_to_pixels(double x, double y, double z) const {
    if (scene_provider_)
        return scene_provider_->world_to_pixels(x, y, z);
    return scene_.world_to_pixels(x, y);
}

std::tuple<double, double, double> ImGuiUiBackend::scene_pixels_to_world(float px, float py, double z) const {
    if (scene_provider_)
        return scene_provider_->pixels_to_world(px, py, z);
    return scene_.pixels_to_world(px, py, z);
}

void ImGuiUiBackend::scene_draw_line(
    float x1,
    float y1,
    float x2,
    float y2,
    std::uint32_t color,
    float thickness) {
    if (!scene_.open() || !scene_.draw_list() || thickness <= 0.0f)
        return;
    if (scene_.clip().Max.x <= scene_.clip().Min.x || scene_.clip().Max.y <= scene_.clip().Min.y)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    scene_.draw_list()->AddLine(
        ImVec2(scene_.origin().x + x1, scene_.origin().y + y1),
        ImVec2(scene_.origin().x + x2, scene_.origin().y + y2),
        static_cast<ImU32>(color),
        thickness);
}

void ImGuiUiBackend::scene_draw_rect(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t color,
    float thickness) {
    if (!scene_.open() || !scene_.draw_list() || thickness <= 0.0f)
        return;
    if (scene_.clip().Max.x <= scene_.clip().Min.x || scene_.clip().Max.y <= scene_.clip().Min.y)
        return;
    const ImVec2 p_min(scene_.origin().x + std::min(x, x + w), scene_.origin().y + std::min(y, y + h));
    const ImVec2 p_max(scene_.origin().x + std::max(x, x + w), scene_.origin().y + std::max(y, y + h));
    if (p_max.x <= p_min.x || p_max.y <= p_min.y)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    // Dear ImGui 1.92.8+ AddRect signature: (p_min, p_max, col, rounding, thickness, flags).
    scene_.draw_list()->AddRect(p_min, p_max, static_cast<ImU32>(color), 0.0f, thickness, ImDrawFlags_None);
}

void ImGuiUiBackend::scene_draw_rect_filled(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t color) {
    if (!scene_.open() || !scene_.draw_list())
        return;
    if (scene_.clip().Max.x <= scene_.clip().Min.x || scene_.clip().Max.y <= scene_.clip().Min.y)
        return;
    const ImVec2 p_min(scene_.origin().x + std::min(x, x + w), scene_.origin().y + std::min(y, y + h));
    const ImVec2 p_max(scene_.origin().x + std::max(x, x + w), scene_.origin().y + std::max(y, y + h));
    if (p_max.x <= p_min.x || p_max.y <= p_min.y)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    scene_.draw_list()->AddRectFilled(p_min, p_max, static_cast<ImU32>(color), 0.0f, ImDrawFlags_None);
}

void ImGuiUiBackend::scene_draw_circle(
    float cx,
    float cy,
    float r,
    std::uint32_t color,
    float thickness) {
    if (!scene_.open() || !scene_.draw_list() || r <= 0.0f || thickness <= 0.0f)
        return;
    if (scene_.clip().Max.x <= scene_.clip().Min.x || scene_.clip().Max.y <= scene_.clip().Min.y)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    scene_.draw_list()->AddCircle(
        ImVec2(scene_.origin().x + cx, scene_.origin().y + cy),
        r,
        static_cast<ImU32>(color),
        0,
        thickness);
}

void ImGuiUiBackend::scene_draw_circle_filled(
    float cx,
    float cy,
    float r,
    std::uint32_t color) {
    if (!scene_.open() || !scene_.draw_list() || r <= 0.0f)
        return;
    if (scene_.clip().Max.x <= scene_.clip().Min.x || scene_.clip().Max.y <= scene_.clip().Min.y)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    scene_.draw_list()->AddCircleFilled(
        ImVec2(scene_.origin().x + cx, scene_.origin().y + cy),
        r,
        static_cast<ImU32>(color),
        0);
}

void ImGuiUiBackend::scene_draw_text(
    float x,
    float y,
    std::string_view text,
    std::uint32_t color,
    bool mono) {
    if (!scene_.open() || !scene_.draw_list() || text.empty())
        return;
    if (scene_.clip().Max.x <= scene_.clip().Min.x || scene_.clip().Max.y <= scene_.clip().Min.y)
        return;
    if (vector_surface_.active())
        vector_surface_.flush();
    ImFont* raw_font = mono ? look_.mono_font : look_.ui_font;
    ImFont* font = raw_font ? raw_font : ImGui::GetFont();
    const float raw_size = mono ? look_.mono_size : look_.ui_size;
    const float font_size = raw_size > 0.0f ? raw_size : ImGui::GetFontSize();
    const ImVec2 pos(scene_.origin().x + x, scene_.origin().y + y);
    scene_.draw_list()->AddText(
        font,
        font_size,
        pos,
        static_cast<ImU32>(color),
        text.data(),
        text.data() + text.size());
    if ((color >> 24) != 0u && font) {
        const ImVec2 sz = font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, text.data(), text.data() + text.size());
        record_text_item(
            text, pos.x, pos.y, pos.x + sz.x, pos.y + sz.y, scene_.clip().Min, scene_.clip().Max, text_regions_.scene(), true, true);
    }
}

void ImGuiUiBackend::scene_pre_render(
    const std::vector<UiStateWrite>& state_writes,
    const std::optional<UiPickWrite>& pick_write,
    const std::vector<UiCursorWrite>& cursor_writes) {
    if (!scene_.open() || !scene_provider_)
        return;
    scene_provider_->pre_render_writes(panel_id_, state_writes, pick_write, cursor_writes);
}

void ImGuiUiBackend::scene_pre_render_ex(
    const std::vector<UiStateWrite>& state_writes,
    const std::vector<UiPickWrite>& pick_writes,
    const std::vector<UiHoverWrite>& hover_writes,
    const std::vector<UiCursorWrite>& cursor_writes) {
    if (!scene_.open() || !scene_provider_)
        return;
    scene_provider_->pre_render_writes_ex(panel_id_, state_writes, pick_writes, hover_writes, cursor_writes);
}

UiSceneInput ImGuiUiBackend::scene_finish() {
    if (!scene_.open())
        return scene_.input();
    vector_surface_.finish_overlay(ActiveSurfaceKind::Scene);
    if (scene_.finish(scene_provider_, look_) && scene_provider_ && image_pool_)
        image_pool_->retain_source_texture(scene_provider_->take_viewport_texture_lease());
    return scene_.input();
}

void ImGuiUiBackend::scene_abort() {
    if (!scene_.open())
        return;
    vector_surface_.abort_scene();
    scene_.abort(scene_provider_);
}

UiThemeTokens ImGuiUiBackend::theme_tokens() const {
    return caliper_ui::theme_tokens(look_);
}

std::uint32_t ImGuiUiBackend::theme_series_color(std::size_t index_1based) const {
    return caliper_ui::theme_series_color(index_1based);
}

UiLookColors sternbild_ui_look() {
    UiLookColors l;
    l.ui_font = sternbild::fonts().ui;
    l.mono_font = sternbild::fonts().mono;
    l.ui_size = sternbild::font_size::ui;
    l.small_size = sternbild::font_size::ui_small;
    l.mono_size = sternbild::font_size::ui_small;
    l.text_scale = 1.0f;
    l.ground = sternbild::col::ground;
    l.deep = sternbild::col::deep;
    l.plate = sternbild::col::plate;
    l.plate_hover = sternbild::col::plate_hover;
    l.rule = sternbild::col::rule;
    l.rule_faint = sternbild::col::rule_faint;
    l.text = sternbild::col::parchment;
    l.secondary = sternbild::col::secondary;
    l.faint = sternbild::col::faint;
    l.accent = sternbild::col::bronze;
    l.line = sternbild::col::parchment;
    l.flat_point = sternbild::col::flat_point;
    return l;
}

void draw_ui_loading_state(ImVec2 rect_min, ImVec2 rect_max,
                           const caliper::SourceGate& gate, const UiLookColors& look,
                           const caliper::LoadStage* work, bool held) {
    const auto* run_stage = caliper_host::ViewLoading::panel_run_stage();
    const bool prefer_run_stage = run_stage != nullptr && (!work || work->id == caliper::LoadStageId::frame);
    const caliper::RunPhase phase = gate.unavailable ? caliper_host::LoadingRun::phase() : caliper::RunPhase::none;
    const bool active_launch =
        gate.unavailable && !gate.fault && phase != caliper::RunPhase::ended && prefer_run_stage && run_stage->active_run;
    if (work) caliper_host::ViewLoading::observe(*work, held);
    if (prefer_run_stage && (!gate.unavailable || active_launch))
        caliper_host::ViewLoading::observe(run_stage->stage, held);
    caliper_host::ViewLoading::observe(gate, held);
    if (held && !gate.unavailable) return;
    if (const caliper_host::LoadSurface* instead = caliper_host::LoadingRun::instead()) {
        draw_load_surface(rect_min, rect_max, *instead, look);
        return;
    }
    if (!gate.unavailable && caliper_host::ViewLoading::project()) {
        caliper_host::ViewLoading::note_panel_loading_surface();
        return;
    }
    // A run that starts can compile the panel's programs, and the panel then shows that work.
    const auto text = caliper::panel_wait_text(gate, caliper_host::LoadingRun::attached(), caliper_host::LoadingRun::state());
    if (text && (text->run || !active_launch)) {
        draw_load_surface(rect_min, rect_max, {text->title, text->detail, 0, 0, false, true}, look);
        return;
    }
    if (gate.unavailable && caliper_host::ViewLoading::project()) {
        caliper_host::ViewLoading::note_panel_loading_surface();
        return;
    }
    // Standalone gates (including WebAssembly mounts) live in their panel's ImGui window.
    ImGuiStorage* store = ImGui::GetStateStorage();
    const auto frame_id = ImGui::GetID("##loading-frame");
    const auto stage_id = ImGui::GetID("##loading-stage");
    const auto since_id = ImGui::GetID("##loading-since");
    const auto fill_id = ImGui::GetID("##loading-fill");
    const int frame = ImGui::GetFrameCount();
    const auto stage = prefer_run_stage ? run_stage->stage : (work ? *work : caliper::source_load_stage(gate));
    const int previous = store->GetInt(frame_id, -1);
    const bool fresh = previous < frame - 1;
    if (fresh || store->GetInt(stage_id, -1) != static_cast<int>(stage.id))
        store->SetFloat(since_id, static_cast<float>(ImGui::GetTime()));
    store->SetInt(frame_id, frame);
    store->SetInt(stage_id, static_cast<int>(stage.id));
    auto fraction = stage.fraction();
    if (!fraction && prefer_run_stage && !gate.unavailable && gate.total > 0 && gate.ready > 0)
        fraction = caliper::source_load_stage(gate).fraction();
    const float clamped_fraction = fraction ? std::clamp(static_cast<float>(*fraction), 0.0f, 1.0f) : 0.0f;
    const float fill = fraction
        ? std::max(fresh ? 0.0f : store->GetFloat(fill_id), clamped_fraction)
        : 0.0f;
    store->SetFloat(fill_id, fill);
    const char* title = gate.unavailable ? "View Loading" : caliper::source_gate_title(gate);
    const std::string detail = prefer_run_stage ? caliper_host::format_panel_run_reason(*run_stage) : stage.description();
    const bool show_elapsed =
        !(prefer_run_stage && std::isfinite(run_stage->elapsed_s) && run_stage->elapsed_s >= 0.0);
    draw_load_surface(rect_min, rect_max,
                      {title, detail, fill, ImGui::GetTime() - store->GetFloat(since_id),
                       !fraction || *fraction == 0, false, false, show_elapsed},
                      look);
}

void draw_load_surface(ImVec2 rect_min, ImVec2 rect_max,
                       const caliper_host::LoadSurface& surface, const UiLookColors& look) {
    caliper_host::ViewLoading::note_panel_loading_surface();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = std::max(1.0f, std::min(360.0f, rect_max.x - rect_min.x - 32.0f));
    const float x = rect_min.x + (rect_max.x - rect_min.x - width) * 0.5f;
    const float y = rect_min.y + (rect_max.y - rect_min.y) * 0.5f - 36.0f;
    ImFont* font = font_or_current(look.ui_font);
    const float size = look.ui_size;
    const ImU32 ground = look.ground ? look.ground : sternbild::col::ground;
    const ImU32 text = look.text ? look.text : sternbild::col::parchment;
    const ImU32 secondary = look.secondary ? look.secondary : sternbild::col::secondary;
    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(rect_min, rect_max, ground);
    dl->AddText(font, size, ImVec2(x, y), text, surface.title.c_str());
    std::string detail = surface.detail;
    if (!surface.stopped) {
        const ImVec2 start{x, y + 30}, end{x + width, y + 36};
        const ImU32 accent = look.accent ? look.accent : sternbild::col::bronze;
        dl->AddRectFilled(start, end, look.rule ? look.rule : sternbild::col::rule);
        const float clamped_fill = std::clamp(static_cast<float>(surface.fill), 0.0f, 1.0f);
        const float filled = x + width * clamped_fill;
        if (filled > x) dl->AddRectFilled(start, ImVec2(filled, end.y), accent);
        if (surface.activity) {
            // Keep the measured fill visible while the activity mark travels on its own track.
            const float offset = filled > x ? end.y - start.y : 0.0f;
            sternbild::activity_mark(dl, ImVec2(x, start.y + offset), ImVec2(end.x, end.y + offset),
                               accent, look.text_scale);
            if (surface.show_elapsed) {
                char elapsed[48];
                std::snprintf(elapsed, sizeof elapsed, "  (%.1f s)", surface.elapsed);
                detail += elapsed;
            }
        }
    }
    dl->AddText(font, look.small_size, ImVec2(x, y + 48), secondary, detail.c_str(), nullptr, width);
    dl->PopClipRect();
}

void draw_ui_held_mark(ImVec2 rect_min, ImVec2 rect_max, std::int64_t shown_step,
                       const caliper::LoadStage& stage, const UiLookColors& look, ImDrawList* dl) {
    if (!dl) dl = ImGui::GetWindowDrawList();
    if (!dl || rect_max.x - rect_min.x < 24.0f || rect_max.y - rect_min.y < 16.0f) return;
    ImFont* font = font_or_current(look.ui_font);
    const float size = look.small_size;
    const float s = look.text_scale;
    const std::string text = "Step " + std::to_string(shown_step) + "  \xC2\xB7  " + stage.description();
    const float pad_x = std::round(8.0f * s), pad_y = std::round(4.0f * s), dot = std::round(3.0f * s);
    const float inset = std::round(6.0f * s);
    const float max_text = std::max(0.0f, rect_max.x - rect_min.x - 2.0f * inset - 3.0f * pad_x - 2.0f * dot);
    const ImVec2 ts = font->CalcTextSizeA(size, max_text, 0.0f, text.c_str());
    const float w = std::min(ts.x, max_text) + 3.0f * pad_x + 2.0f * dot;
    const float h = ts.y + 2.0f * pad_y;
    const ImVec2 a(std::round(rect_max.x - inset - w), std::round(rect_max.y - inset - h));
    const ImVec2 b(std::round(rect_max.x - inset), std::round(rect_max.y - inset));
    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(a, b, look.plate ? look.plate : sternbild::col::plate);
    dl->AddRect(a, b, look.rule ? look.rule : sternbild::col::rule);
    dl->AddCircleFilled(ImVec2(a.x + pad_x + dot, (a.y + b.y) * 0.5f), dot, sternbild::col::status_wait);
    const ImVec4 clip(a.x, a.y, b.x - pad_x, b.y);
    dl->AddText(font, size, ImVec2(a.x + 2.0f * pad_x + 2.0f * dot, a.y + pad_y),
                look.secondary ? look.secondary : sternbild::col::secondary, text.c_str(), nullptr, 0.0f, &clip);
    dl->PopClipRect();
}

void mark_ui_other_step(UiPanelDrawOutput& out, const UiFrameInput& input, const caliper::SourceGate& gate,
                        std::optional<std::int64_t> drawn_step, const ImRect& content, const ImRect& clip,
                        const UiLookColors& look, ImDrawList* dl) {
    if (!out.shown_step) return;
    if (!input.page_cursor) {
        const auto step = ui_cursor_step(input);
        // A frame that was drawn for this cursor can have older data, when its sources have no newer step.
        if (!step || step == out.shown_step ||
            (step == drawn_step && gate.complete() && gate.step == out.shown_step)) return;
    }
    out.held_mark = out.marked_other_step = true;
    // Complete sources of an earlier snapshot still wait for the snapshot of the cursor.
    out.held_stage = input.page_cursor && gate.complete()
        ? caliper::LoadStage{caliper::LoadStageId::sources, "Receiving sources"}
        : caliper::source_load_stage(gate);
    if (input.held_mark_in_chrome) return;
    dl->PushClipRect(clip.Min, clip.Max, false);
    draw_ui_held_mark(content.Min, content.Max, *out.shown_step, out.held_stage, look, dl);
    dl->PopClipRect();
}

void draw_ui_recompute_bar(ImVec2 rect_min, ImVec2 rect_max,
                           const caliper::LoadStage& stage, const UiLookColors& look,
                           ImDrawList* dl = nullptr) {
    if (!dl) dl = ImGui::GetWindowDrawList();
    if (!dl || rect_max.x - rect_min.x < 8.0f || rect_max.y - rect_min.y < 8.0f) return;
    caliper_host::ViewLoading::note_panel_loading_surface();
    const float s = look.text_scale > 0.0f ? look.text_scale : 1.0f;
    const float h = std::max(2.0f, std::round(3.0f * s));
    const ImVec2 start = rect_min;
    const ImVec2 end(rect_max.x, std::min(rect_max.y, rect_min.y + h));
    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(start, end, look.plate ? look.plate : sternbild::col::plate);
    const auto frac = stage.fraction();
    if (frac && *frac > 0.0) {
        const float filled = start.x + (end.x - start.x) * static_cast<float>(std::clamp(*frac, 0.0, 1.0));
        if (filled > start.x) dl->AddRectFilled(start, ImVec2(filled, end.y), sternbild::col::status_wait);
    } else {
        sternbild::activity_mark(dl, start, end, sternbild::col::status_wait, s);
    }
    dl->PopClipRect();
}

void draw_ui_error_card(
    ImVec2 rect_min,
    ImVec2 rect_max,
    const UiDiagnostic& diag,
    const UiLookColors& look,
    std::string_view heading) {
    if (caliper_load::file) caliper_host::load_frame().error_card();
    const float w = rect_max.x - rect_min.x;
    const float h = rect_max.y - rect_min.y;
    if (w <= 1.0f || h <= 1.0f)
        return;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (!dl)
        return;
    caliper_host::ViewLoading::note_panel_loading_surface();

    const ImU32 ground = look.ground ? look.ground : sternbild::col::ground;
    const ImU32 plate = look.plate ? look.plate : sternbild::col::plate;
    const ImU32 secondary = look.secondary ? look.secondary : sternbild::col::secondary;

    ImFont* ui_font = font_or_current(look.ui_font);
    ImFont* mono_font = font_or_current(look.mono_font);
    const float ui_size = look.ui_size > 0.0f ? look.ui_size : 15.0f;
    const float small_size = look.small_size > 0.0f ? look.small_size : 13.0f;
    const float mono_size = look.mono_size > 0.0f ? look.mono_size : 13.0f;

    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(rect_min, rect_max, ground);

    const std::string heading_str = heading.empty() ? std::string("UI piece error") : std::string(heading);
    std::string meta_str = diag.code.empty() ? std::string(caliper_codes::kProgramUiError) : diag.code;
    if (diag.line > 0) {
        meta_str += "  line " + std::to_string(diag.line);
        if (diag.column > 0)
            meta_str += ":" + std::to_string(diag.column);
    }

    const float outer_inset = std::min(16.0f, std::min(w, h) * 0.1f);
    const float max_card_w = std::max(32.0f, std::min(w - 2.0f * outer_inset, 480.0f));
    const float pad_x = 14.0f;
    const float pad_y = 12.0f;
    const float accent_h = 4.0f;
    const float inner_w = std::max(16.0f, max_card_w - 2.0f * pad_x);

    const ImVec2 head_sz = ui_font->CalcTextSizeA(ui_size, FLT_MAX, inner_w, heading_str.c_str());
    const ImVec2 meta_sz = mono_font->CalcTextSizeA(mono_size, FLT_MAX, inner_w, meta_str.c_str());
    const ImVec2 msg_sz = diag.message.empty()
        ? ImVec2(0.0f, 0.0f)
        : ui_font->CalcTextSizeA(small_size, FLT_MAX, inner_w, diag.message.c_str());

    const float gap1 = 6.0f;
    const float gap2 = diag.message.empty() ? 0.0f : 8.0f;
    const float card_w = std::min(
        w - 2.0f * outer_inset,
        std::ceil(std::max({head_sz.x, meta_sz.x, std::min(msg_sz.x, inner_w), 180.0f})) + 2.0f * pad_x + 2.0f);
    const float wrap_w_est = std::max(16.0f, std::round(card_w) - 2.0f * pad_x);
    const ImVec2 msg_sz_final = diag.message.empty()
        ? ImVec2(0.0f, 0.0f)
        : ui_font->CalcTextSizeA(small_size, FLT_MAX, wrap_w_est, diag.message.c_str());
    const float content_h = head_sz.y + gap1 + meta_sz.y + gap2 + std::min(msg_sz_final.y, small_size * 8.0f);
    const float card_h = std::min(
        h - 2.0f * outer_inset,
        std::ceil(accent_h + 2.0f * pad_y + content_h));

    const float card_x = std::round(rect_min.x + std::max(outer_inset, (w - card_w) * 0.5f));
    const float card_y = std::round(rect_min.y + std::max(outer_inset, (h - card_h) * 0.5f));
    const ImVec2 card_min(card_x, card_y);
    const ImVec2 card_max(std::min(rect_max.x - 1.0f, card_x + std::round(card_w)),
                          std::min(rect_max.y - 1.0f, card_y + std::round(card_h)));

    dl->AddRectFilled(card_min, card_max, plate);
    dl->AddRectFilled(
        card_min,
        ImVec2(card_max.x, std::min(card_max.y, card_min.y + accent_h)),
        sternbild::col::status_error);
    dl->AddRect(card_min, card_max, sternbild::col::status_error, 0.0f, 1.0f);

    const float text_x = card_min.x + pad_x;
    const float wrap_w = std::max(16.0f, (card_max.x - card_min.x) - 2.0f * pad_x);
    float y = card_min.y + accent_h + pad_y;

    dl->AddText(ui_font, ui_size, ImVec2(text_x, y), sternbild::col::error_text,
                heading_str.c_str(), heading_str.c_str() + heading_str.size(), wrap_w);
    y += head_sz.y + gap1;

    dl->AddText(mono_font, mono_size, ImVec2(text_x, y), sternbild::col::error_text,
                meta_str.c_str(), meta_str.c_str() + meta_str.size(), wrap_w);
    y += meta_sz.y + gap2;

    if (!diag.message.empty() && y < card_max.y - 4.0f) {
        dl->PushClipRect(ImVec2(text_x, y), ImVec2(card_max.x - pad_x, card_max.y - 4.0f), true);
        dl->AddText(ui_font, small_size, ImVec2(text_x, y), secondary,
                    diag.message.c_str(), diag.message.c_str() + diag.message.size(), wrap_w);
        dl->PopClipRect();
    }

    dl->PopClipRect();
}

void draw_ui_slow_frame_mark(
    ImVec2 rect_min,
    ImVec2 rect_max,
    double frame_ms,
    const UiLookColors& look,
    ImDrawList* draw_list) {
    const float w = rect_max.x - rect_min.x;
    const float h = rect_max.y - rect_min.y;
    if (w <= 24.0f || h <= 16.0f)
        return;

    ImDrawList* dl = draw_list ? draw_list : ImGui::GetWindowDrawList();
    if (!dl)
        return;

    char label[48];
    const long long rounded_ms = std::max<long long>(1, static_cast<long long>(std::llround(frame_ms)));
    std::snprintf(label, sizeof label, "Slow %lld ms", rounded_ms);

    ImFont* mono_font = font_or_current(look.mono_font);
    const float mono_size = look.mono_size > 0.0f ? look.mono_size : 13.0f;
    const ImVec2 text_sz = mono_font->CalcTextSizeA(mono_size, FLT_MAX, 0.0f, label);

    const float pad_x = 7.0f;
    const float pad_y = 3.0f;
    const float inset = 6.0f;
    const float pill_w = std::ceil(text_sz.x + 2.0f * pad_x);
    const float pill_h = std::ceil(text_sz.y + 2.0f * pad_y);
    const float x1 = std::floor(rect_max.x - inset);
    const float y0 = std::floor(rect_min.y + inset);
    const float x0 = std::max(rect_min.x + 2.0f, x1 - pill_w);
    const float y1 = std::min(rect_max.y - 2.0f, y0 + pill_h);
    if (x1 <= x0 + 4.0f || y1 <= y0 + 4.0f)
        return;

    const ImU32 plate = look.plate ? look.plate : sternbild::col::plate;
    const ImU32 warn = sternbild::col::warning;

    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), plate);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), warn, 0.0f, 1.0f);
    dl->AddText(mono_font, mono_size, ImVec2(x0 + pad_x, y0 + pad_y), warn, label);
    dl->PopClipRect();
}

bool draw_ui_foreign_review_card(
    ImVec2 rect_min,
    ImVec2 rect_max,
    const UiForeignReviewInfo& info,
    const UiLookColors& look,
    std::vector<UiWidgetRect>* widgets_out,
    const std::string& panel_id) {
    if (caliper_load::file) caliper_host::load_frame().error_card();
    const float w = rect_max.x - rect_min.x;
    const float h = rect_max.y - rect_min.y;
    if (w <= 1.0f || h <= 1.0f)
        return false;
    caliper_host::ViewLoading::note_panel_loading_surface();

    const ImU32 ground = look.ground ? look.ground : sternbild::col::ground;
    const ImU32 deep = look.deep ? look.deep : sternbild::col::deep;
    const ImU32 plate = look.plate ? look.plate : sternbild::col::plate;
    const ImU32 plate_hover = look.plate_hover ? look.plate_hover : sternbild::col::plate_hover;
    const ImU32 rule_faint = look.rule_faint ? look.rule_faint : sternbild::col::rule_faint;
    const ImU32 text_col = look.text ? look.text : sternbild::col::parchment;
    const ImU32 secondary = look.secondary ? look.secondary : sternbild::col::secondary;
    const ImU32 faint = look.faint ? look.faint : sternbild::col::faint;
    const ImU32 accent = look.accent ? look.accent : sternbild::col::bronze;

    const float ui_size = look.ui_size > 0.0f ? look.ui_size : 15.0f;
    const float small_size = look.small_size > 0.0f ? look.small_size : 13.0f;
    const float mono_size = look.mono_size > 0.0f ? look.mono_size : 13.0f;

    const float outer_inset = std::min(12.0f, std::min(w, h) * 0.06f);
    const float avail_w = std::max(16.0f, w - 2.0f * outer_inset);
    const float avail_h = std::max(16.0f, h - 2.0f * outer_inset);
    const float card_w = std::floor(std::min(avail_w, 680.0f));
    const float card_h = std::floor(info.source_preview.empty() ? std::min(avail_h, 240.0f) : avail_h);
    const float card_x = std::floor(rect_min.x + std::max(outer_inset, (w - card_w) * 0.5f));
    const float card_y = std::floor(rect_min.y + std::max(outer_inset, (h - card_h) * 0.5f));
    const ImVec2 card_min(card_x, card_y);
    const ImVec2 card_max(
        std::min(rect_max.x - 1.0f, card_x + card_w),
        std::min(rect_max.y - 1.0f, card_y + card_h));
    const float accent_h = 3.0f;

    bool approved = false;

    ImGui::PushID(info.program_id.empty() ? "##foreign_review" : info.program_id.c_str());
    ImGui::SetCursorScreenPos(rect_min);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ground);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);

    if (ImGui::BeginChild(
            "##foreign_review_bg",
            ImVec2(w, h),
            ImGuiChildFlags_None,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        if (ImDrawList* bg_dl = ImGui::GetWindowDrawList()) {
            bg_dl->AddRectFilled(card_min, card_max, plate);
            bg_dl->AddRectFilled(
                card_min,
                ImVec2(card_max.x, std::min(card_max.y, card_min.y + accent_h)),
                accent);
            bg_dl->AddRect(card_min, card_max, accent, 0.0f, 1.0f);
        }

        const ImVec2 body_pos(card_min.x, std::min(card_max.y, card_min.y + accent_h));
        const ImVec2 body_size(
            std::max(1.0f, card_max.x - card_min.x),
            std::max(1.0f, card_max.y - body_pos.y));
        ImGui::SetCursorScreenPos(body_pos);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 5.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);

        if (ImGui::BeginChild(
                "##foreign_review_body",
                body_size,
                ImGuiChildFlags_AlwaysUseWindowPadding,
                ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                    ImGuiWindowFlags_NoScrollWithMouse)) {
            if (look.ui_font)
                ImGui::PushFont(look.ui_font, ui_size);
            ImGui::PushStyleColor(ImGuiCol_Text, accent);
            ImGui::TextUnformatted("Foreign piece requires review");
            ImGui::PopStyleColor();

            std::string title_line = info.program_id;
            if (!info.piece_pin.empty()) {
                if (!title_line.empty())
                    title_line += "  \xC2\xB7  ";
                title_line += info.piece_pin;
            }
            if (!info.piece_from.empty())
                title_line += " (" + info.piece_from + ")";
            if (!title_line.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, text_col);
                ImGui::TextUnformatted(title_line.data(), title_line.data() + title_line.size());
                ImGui::PopStyleColor();
            }
            if (look.ui_font)
                ImGui::PopFont();

            if (look.mono_font)
                ImGui::PushFont(look.mono_font, mono_size);
            ImGui::PushStyleColor(ImGuiCol_Text, secondary);

            const std::string origin_line =
                "from: " + (info.origin.empty() ? std::string("foreign blueprint") : info.origin);
            ImGui::TextUnformatted(origin_line.data(), origin_line.data() + origin_line.size());

            if (!info.piece_hash.empty()) {
                ImGui::TextUnformatted(
                    info.piece_hash.data(),
                    info.piece_hash.data() + info.piece_hash.size());
            }

            std::string limits_line = info.limits_summary;
            if (limits_line.empty()) {
                char lbuf[160];
                std::snprintf(
                    lbuf,
                    sizeof lbuf,
                    "frame_ms <= %.1f ms, memory <= %zu MiB",
                    info.frame_ms,
                    limits::kMemoryBytesMax >> 20);
                limits_line = lbuf;
            }
            ImGui::TextUnformatted(limits_line.data(), limits_line.data() + limits_line.size());

            ImGui::PopStyleColor();
            if (look.mono_font)
                ImGui::PopFont();

            ImGui::Spacing();

            const float footer_h = info.allow_approve
                ? (std::max(ui_size + 10.0f, ImGui::GetFrameHeight()) + 10.0f)
                : (small_size + 14.0f);

            if (!info.source_preview.empty()) {
                const float src_h = ImGui::GetContentRegionAvail().y - footer_h;
                if (src_h >= mono_size * 2.5f) {
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, deep);
                    ImGui::PushStyleColor(ImGuiCol_Border, rule_faint);
                    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
                    if (ImGui::BeginChild(
                            "##foreign_piece_src",
                            ImVec2(-1.0f, src_h),
                            ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                            ImGuiWindowFlags_HorizontalScrollbar)) {
                        if (look.mono_font)
                            ImGui::PushFont(look.mono_font, mono_size);
                        ImGui::PushStyleColor(ImGuiCol_Text, secondary);
                        ImGui::TextUnformatted(
                            info.source_preview.data(),
                            info.source_preview.data() + info.source_preview.size());
                        ImGui::PopStyleColor();
                        if (look.mono_font)
                            ImGui::PopFont();
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleVar(3);
                    ImGui::PopStyleColor(2);
                    ImGui::Spacing();
                }
            }

            if (info.allow_approve) {
                ImGui::PushStyleColor(ImGuiCol_Button, plate);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, plate_hover);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, accent);
                ImGui::PushStyleColor(ImGuiCol_Border, accent);
                ImGui::PushStyleColor(ImGuiCol_Text, text_col);
                if (look.ui_font)
                    ImGui::PushFont(look.ui_font, ui_size);
                if (pressed("foreign_approve:" + panel_id, ImGui::Button("Approve piece")) ||
                    pressed("foreign_approve:" + info.program_id, false) ||
                    pressed("ui:" + panel_id + ":Approve_piece", false))
                    approved = true;
                if (widgets_out) {
                    const ImVec2 bmin = ImGui::GetItemRectMin();
                    const ImVec2 bmax = ImGui::GetItemRectMax();
                    widgets_out->push_back(UiWidgetRect{
                        "button",
                        "Approve piece",
                        {bmin.x, bmin.y, bmax.x - bmin.x, bmax.y - bmin.y},
                    });
                }
                if (look.ui_font)
                    ImGui::PopFont();
                ImGui::PopStyleColor(5);
            } else {
                if (look.ui_font)
                    ImGui::PushFont(look.ui_font, small_size);
                ImGui::PushStyleColor(ImGuiCol_Text, faint);
                ImGui::TextWrapped("Approve this piece in Caliper App to run it.");
                ImGui::PopStyleColor();
                if (look.ui_font)
                    ImGui::PopFont();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(4);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(1);
    ImGui::PopID();

    return approved;
}

namespace {

struct DrawListMark {
    ImDrawList* dl = nullptr;
    int cmd_size = 0;
    int idx_size = 0;
    int vtx_size = 0;
    unsigned int vtx_current_idx = 0;
    unsigned int last_cmd_elem_count = 0;
    int clip_stack_size = 0;
    int tex_stack_size = 0;
    int path_size = 0;
    int cb_data_size = 0;
    ImDrawCmdHeader cmd_header{};
};

DrawListMark mark_draw_list(ImDrawList* dl) {
    DrawListMark m;
    m.dl = dl;
    if (!dl)
        return m;
    m.cmd_size = dl->CmdBuffer.Size;
    m.idx_size = dl->IdxBuffer.Size;
    m.vtx_size = dl->VtxBuffer.Size;
    m.vtx_current_idx = dl->_VtxCurrentIdx;
    m.last_cmd_elem_count = (dl->CmdBuffer.Size > 0) ? dl->CmdBuffer.back().ElemCount : 0u;
    m.clip_stack_size = dl->_ClipRectStack.Size;
    m.tex_stack_size = dl->_TextureStack.Size;
    m.path_size = dl->_Path.Size;
    m.cb_data_size = dl->_CallbacksDataBuf.Size;
    m.cmd_header = dl->_CmdHeader;
    return m;
}

void restore_draw_list(const DrawListMark& m) {
    ImDrawList* dl = m.dl;
    if (!dl)
        return;
    if (dl->_Splitter._Count > 1)
        dl->_Splitter.Merge(dl);
    if (m.cmd_size <= dl->CmdBuffer.Size)
        dl->CmdBuffer.Size = m.cmd_size;
    if (dl->CmdBuffer.Size > 0 && dl->CmdBuffer.Size == m.cmd_size)
        dl->CmdBuffer.back().ElemCount = m.last_cmd_elem_count;
    if (m.idx_size <= dl->IdxBuffer.Size)
        dl->IdxBuffer.Size = m.idx_size;
    if (m.vtx_size <= dl->VtxBuffer.Size)
        dl->VtxBuffer.Size = m.vtx_size;
    dl->_VtxCurrentIdx = m.vtx_current_idx;
    dl->_VtxWritePtr = dl->VtxBuffer.Data + dl->VtxBuffer.Size;
    dl->_IdxWritePtr = dl->IdxBuffer.Data + dl->IdxBuffer.Size;
    if (m.clip_stack_size <= dl->_ClipRectStack.Size)
        dl->_ClipRectStack.Size = m.clip_stack_size;
    if (m.tex_stack_size <= dl->_TextureStack.Size)
        dl->_TextureStack.Size = m.tex_stack_size;
    if (m.path_size <= dl->_Path.Size)
        dl->_Path.Size = m.path_size;
    if (m.cb_data_size <= dl->_CallbacksDataBuf.Size)
        dl->_CallbacksDataBuf.Size = m.cb_data_size;
    dl->_CmdHeader = m.cmd_header;
}

void clear_draw_list_output(ImDrawList* dl) {
    if (!dl)
        return;
    if (dl->_Splitter._Count > 1)
        dl->_Splitter.Merge(dl);
    dl->IdxBuffer.Size = 0;
    dl->VtxBuffer.Size = 0;
    dl->_VtxCurrentIdx = 0;
    dl->_VtxWritePtr = dl->VtxBuffer.Data;
    dl->_IdxWritePtr = dl->IdxBuffer.Data;
    dl->_Path.Size = 0;
    dl->_CallbacksDataBuf.Size = 0;
    if (dl->CmdBuffer.Size > 0) {
        dl->CmdBuffer.Size = 1;
        dl->CmdBuffer[0].ElemCount = 0;
        dl->CmdBuffer[0].IdxOffset = 0;
        dl->CmdBuffer[0].VtxOffset = 0;
        dl->CmdBuffer[0].UserCallback = nullptr;
        dl->CmdBuffer[0].UserCallbackData = nullptr;
        dl->CmdBuffer[0].UserCallbackDataSize = 0;
        dl->CmdBuffer[0].UserCallbackDataOffset = -1;
        dl->_CmdHeader.VtxOffset = 0;
    }
}

void unwind_sub_children(ImGuiWindow* win, int prev_count) {
    if (!win)
        return;
    for (int i = prev_count; i < win->DC.ChildWindows.Size; ++i) {
        if (ImGuiWindow* sub = win->DC.ChildWindows[i]) {
            unwind_sub_children(sub, 0);
            clear_draw_list_output(sub->DrawList);
            sub->Active = false;
            sub->WriteAccessed = false;
            sub->LastFrameActive = -1;
            sub->BeginCount = 0;
        }
    }
    if (prev_count >= 0 && prev_count <= win->DC.ChildWindows.Size)
        win->DC.ChildWindows.Size = prev_count;
}

struct SavedWindowLayout {
    ImVec2 cursor_pos{};
    ImVec2 cursor_pos_prev_line{};
    ImVec2 cursor_max_pos{};
    ImVec2 ideal_max_pos{};
    ImVec2 curr_line_size{};
    ImVec2 prev_line_size{};
    float curr_line_text_base_offset = 0.0f;
    float prev_line_text_base_offset = 0.0f;
    ImVec1 indent{};
    ImVec1 group_offset{};
    bool is_same_line = false;
    bool is_set_pos = false;
    int child_windows_size = 0;
};

SavedWindowLayout save_window_layout(const ImGuiWindow* win) {
    SavedWindowLayout s;
    if (!win)
        return s;
    s.cursor_pos = win->DC.CursorPos;
    s.cursor_pos_prev_line = win->DC.CursorPosPrevLine;
    s.cursor_max_pos = win->DC.CursorMaxPos;
    s.ideal_max_pos = win->DC.IdealMaxPos;
    s.curr_line_size = win->DC.CurrLineSize;
    s.prev_line_size = win->DC.PrevLineSize;
    s.curr_line_text_base_offset = win->DC.CurrLineTextBaseOffset;
    s.prev_line_text_base_offset = win->DC.PrevLineTextBaseOffset;
    s.indent = win->DC.Indent;
    s.group_offset = win->DC.GroupOffset;
    s.is_same_line = win->DC.IsSameLine;
    s.is_set_pos = win->DC.IsSetPos;
    s.child_windows_size = win->DC.ChildWindows.Size;
    return s;
}

void restore_window_layout(ImGuiWindow* win, const SavedWindowLayout& s) {
    if (!win)
        return;
    unwind_sub_children(win, s.child_windows_size);
    win->DC.CursorPos = s.cursor_pos;
    win->DC.CursorPosPrevLine = s.cursor_pos_prev_line;
    win->DC.CursorMaxPos = s.cursor_max_pos;
    win->DC.IdealMaxPos = s.ideal_max_pos;
    win->DC.CurrLineSize = s.curr_line_size;
    win->DC.PrevLineSize = s.prev_line_size;
    win->DC.CurrLineTextBaseOffset = s.curr_line_text_base_offset;
    win->DC.PrevLineTextBaseOffset = s.prev_line_text_base_offset;
    win->DC.Indent = s.indent;
    win->DC.GroupOffset = s.group_offset;
    win->DC.IsSameLine = s.is_same_line;
    win->DC.IsSetPos = s.is_set_pos;
}

using PlotHistoryOwner = std::shared_ptr<UiPlotAppearanceHistory>;

void release_plot_history(ImGuiContext*, ImGuiContextHook* hook) {
    delete static_cast<PlotHistoryOwner*>(hook->UserData);
}

PlotHistoryOwner destination_plot_history(ImGuiContext& destination) {
    for (const ImGuiContextHook& hook : destination.Hooks)
        if (hook.Callback == release_plot_history)
            return *static_cast<PlotHistoryOwner*>(hook.UserData);

    auto* owner = new PlotHistoryOwner(std::make_shared<UiPlotAppearanceHistory>());
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_Shutdown;
    hook.Callback = release_plot_history;
    hook.UserData = owner;
    ImGui::AddContextHook(&destination, &hook);
    return *owner;
}

bool audio_actions_match_clips(const UiAudioInfo& before,
                               const UiAudioInfo& now,
                               const std::vector<UiAudioAction>& actions) {
    if (actions.empty()) return true;
    if (!before.enabled || !now.enabled) return false;

    // A play action selects the clip for any pause or seek that follows.
    std::string_view active = now.active_source;
    for (const auto& action : actions) {
        if (action.kind == UiAudioAction::Kind::play) {
            active = action.source;
        } else if (active != action.source) {
            return false;
        }

        if (action.source.empty()) continue;
        const auto previous = before.clips.find(action.source);
        const auto current = now.clips.find(action.source);
        if (previous == before.clips.end() || current == now.clips.end()) return false;
        const auto& a = previous->second;
        const auto& b = current->second;
        if (a.key != b.key || a.sample_rate != b.sample_rate ||
            a.channels != b.channels || a.frames != b.frames) return false;
    }
    return true;
}

} // namespace

struct UiPanelHost::Impl {
    struct PanelFrame;
    std::optional<PieceContext> context{std::in_place};
    UiPieceInput input;
    std::unique_ptr<UiVm> vm;
    std::unique_ptr<UiLivePanel> live;
    struct Browser {
        bool load = false;
        bool stopped = false;
        std::unique_ptr<PanelFrame> paused;
        UiAudioInfo pending_audio;
        double started_ms = 0;
        double previous_tick = -1;
        double cadence_ms = caliper_ui::limits::kQualityFrameMs;
        ImRect button;
        int control_frame = -1;

        double deadline();
        bool pressed() const;
        void control(ImVec2 min, ImVec2 max, const UiLookColors& look, UiPanelDrawOutput& out);
    };
    std::unique_ptr<Browser> browser;
    void discard_browser_work();
    UiImageTexturePool image_pool;
    UiPieceReplay last_good_frame;
    UiPieceReplay pending_frame;
    std::shared_ptr<UiFrameInput> shown_input;
    std::shared_ptr<UiFrameInput> pending_input;
    std::shared_ptr<const UiSceneProvider::SourceSnapshot> shown_scene_sources;
    std::shared_ptr<const UiSceneProvider::SourceSnapshot> pending_scene_sources;
    UiPanelDrawOutput pending_output;
    // Display snapshot at the script frame of a pending upload, its read
    // dependencies, and any staged scan state.
    nlohmann::json pending_states;
    std::map<std::string, double> pending_params;
    std::map<std::string, UiKeySpaceSnapshot> pending_key_spaces;
    nlohmann::json pending_selections;
    std::string pending_run;
    std::optional<std::int64_t> pending_cursor_step;
    std::set<std::string> pending_state_reads;
    std::set<std::string> pending_param_reads;
    std::set<std::string> pending_key_space_reads;
    std::set<std::string> pending_mutated_mask_spaces;
    std::map<std::string, std::shared_ptr<const void>> pending_mask_captures;
    UiStagedScan pending_staged_scan;
    UiStagedScan active_scan;

    void clear_pending_upload() {
        if (browser) browser->pending_audio = {};
        pending_states = nullptr;
        pending_params.clear();
        pending_key_spaces.clear();
        pending_selections = nullptr;
        pending_run.clear();
        pending_cursor_step.reset();
        pending_state_reads.clear();
        pending_param_reads.clear();
        pending_key_space_reads.clear();
        pending_mutated_mask_spaces.clear();
        pending_mask_captures.clear();
        pending_staged_scan.clear();
    }
    std::int64_t upload_start = 0;
    std::function<bool()> uploads_done;
    std::optional<std::int64_t> shown_step;
    std::uint64_t shown_revision = 0;
    std::uint64_t pending_revision = 0;
    bool holding_last_good_frame = false;
    nlohmann::json scan_writes = nlohmann::json::object();
    std::string program_id;
    std::string piece_hash;
    std::string source;
    UiFrameLimits limits;
    UiSceneProvider* scene_provider = nullptr;
    bool has_piece = false;
    bool refused = false;
    UiDiagnostic refusal;
    std::optional<UiForeignReviewInfo> foreign_review;
    std::uint64_t frames = 0;
};

// The backend borrows the look, widgets and input for the entire private
// frame. Keep the recovery marks with their windows until Render or rollback.
struct UiPanelHost::Impl::PanelFrame {
    std::optional<UiFrameInput> input;
    std::function<void(std::string_view)> source_read;
    std::vector<caliper::BoundSource> bound_sources;
    // The step of the snapshot at the start of this frame, or none for a live run.
    std::optional<std::int64_t> source_step;
    std::optional<caliper::SourceGate> waiting_gate;
    bool has_external_sources = false;
    bool retainable = true;
    std::map<std::string, UiRawSource> retained_sources;
    UiLookColors piece_look;
    ImFont* table_font = nullptr;
    PlotHistoryOwner plot_history;
    ImGuiID body_id = 0;
    ImVec2 content_min, content_max;
    int control_colors_pushed = 0;
    int control_vars_pushed = 0;
    bool control_font_pushed = false;
    ImGuiWindow* child_win = nullptr;
    DrawListMark child_dl_mark;
    SavedWindowLayout saved_layout;
    caliper_host::UiCheckpoint inner_cp;
    ImVector<ImGuiPopupData> open_popups;
    int tooltip_count = 0;
    ImGuiWindow* previous_tooltip = nullptr;
    ImGuiWindow* nav_window = nullptr;
    static constexpr ImGuiWindowFlags overlay_flags = ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip;
    struct OverlayState {
        ImGuiWindow* window;
        int last_frame_active;
        ImS8 hidden_skip;
        ImS8 hidden_measure;
        ImS8 hidden_render;
        bool hidden;
    };
    ImVector<OverlayState> overlays;
    std::vector<UiWidgetRect> widgets;
    std::map<std::string, UiGuardEntry> attempt_usage;
    std::unique_ptr<ImGuiUiBackend> backend;
    int render_frame = UiPieceRenderOwner::frame();
    double active_ms = 0;
    bool scene_open = false;
    bool retried = false;
    std::uint64_t dismissal = 0;
    nlohmann::json display_states;

    void retain_raw_sources() {
        auto resolve = [&](const std::string& slot) {
            UiRawSource raw;
            if (!input->raw_sources.count(slot) && input->source_resolver(slot, &raw))
                input->raw_sources.emplace(slot, std::move(raw));
        };
        if (input->source_resolver) {
            for (const auto& source : bound_sources) resolve(source.slot);
            for (const auto& entry : input->slot_to_source) resolve(entry.first);
            for (const auto& entry : input->resources) resolve(entry.first);
            input->source_resolver = {};
        }
        source_read = {};
        for (auto& [slot, raw] : input->raw_sources) {
            if (raw.owner) continue;
            if (raw.table_rows) {
                auto rows = std::make_shared<nlohmann::json>(*raw.table_rows);
                raw.table_rows = rows.get();
                raw.owner = std::move(rows);
            } else if (raw.data) {
                auto bytes = std::make_shared<std::vector<std::uint8_t>>(raw.data, raw.data + raw.byte_len);
                raw.data = bytes->data();
                raw.owner = std::move(bytes);
            }
        }
    }

    void select(PieceContext& context) {
        context.select();
        if (scene_open)
            caliper_host::UiCheckpoint::set_active_scene(true, &ImGuiUiBackend::abort_from_checkpoint, backend.get());
    }

    void begin(Impl& host, const UiPieceContextScope& parent, const ImGuiViewport& viewport,
               const ImRect& body_clip, const UiLookColors& look, ImVec2 size, bool stock_plot_selection) {
        auto& context = *host.context;
        auto& router = host.input;
        host.image_pool.begin_frame();
        if (host.scene_provider) {
            host.scene_provider->begin_panel_frame();
            if (waiting_gate) host.scene_provider->use_source_snapshot(host.shown_scene_sources);
        }
        piece_look = look;
        piece_look.ui_font = context.fonts.remap(look.ui_font);
        piece_look.mono_font = context.fonts.remap(look.mono_font);
        table_font = context.fonts.remap(sternbild::fonts().ui);
        router.begin(*parent.imgui, *context.imgui);
        if (stock_plot_selection) {
            // The router has observed the current clipped body and collected this frame's input.
            auto& display = *parent.imgui;
            const auto& io = display.IO;
            const bool popup_press = UiPieceInput::popup_owns_pointer(display);
            const bool owns_left = !popup_press && router.owns_body_button(display, ImGuiMouseButton_Left);
            const bool hovered = !popup_press && router.body_hovered(display);
            const bool clicked = owns_left && io.MouseClicked[ImGuiMouseButton_Left];
            // Stock selection disables ImPlot input and owns its left drag explicitly.
            if (io.KeyShift && hovered && clicked)
                router.capture_body_button(display, ImGuiMouseButton_Left);
            auto& props = input->props;
            props["shift_down"] = io.KeyShift;
            props["hover_content"] = hovered;
            props["mouse_left_clicked"] = clicked;
            props["mouse_left_down"] = owns_left && io.MouseDown[ImGuiMouseButton_Left];
        }
        context.imgui->IO.DisplaySize = viewport.Size;
        if (viewport.FramebufferScale.x > 0.0f && viewport.FramebufferScale.y > 0.0f)
            context.imgui->IO.DisplayFramebufferScale = viewport.FramebufferScale;
        plot_history = destination_plot_history(*parent.imgui);
        context.select();
        context.bind_plot_history(plot_history, body_id);
        ImGui::NewFrame();

        ImGui::SetNextWindowPos(viewport.Pos);
        ImGui::SetNextWindowSize(viewport.Size);
        ImGui::Begin("##ui_piece_surface", nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollWithMouse |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMouseInputs);
        ImGui::PushClipRect(body_clip.Min, body_clip.Max, true);
        ImGui::SetCursorScreenPos(content_min);
        if (input->control_chrome) {
            if (piece_look.ui_font) {
                const float sz = piece_look.ui_size > 0.0f ? piece_look.ui_size : ImGui::GetFontSize();
                ImGui::PushFont(piece_look.ui_font, sz);
                control_font_pushed = true;
            }
            auto push_col = [&](ImGuiCol idx, ImU32 fallback, ImU32 custom) {
                ImGui::PushStyleColor(idx, custom ? custom : fallback);
                ++control_colors_pushed;
            };
            push_col(ImGuiCol_Text, sternbild::col::parchment, piece_look.text);
            push_col(ImGuiCol_TextDisabled, sternbild::col::faint, piece_look.faint);
            push_col(ImGuiCol_FrameBg, sternbild::col::plate, piece_look.plate);
            push_col(ImGuiCol_FrameBgHovered, sternbild::col::plate_hover, piece_look.plate_hover);
            push_col(ImGuiCol_FrameBgActive, sternbild::col::plate_hover, piece_look.plate_hover);
            push_col(ImGuiCol_SliderGrab, sternbild::col::bronze, piece_look.accent);
            push_col(ImGuiCol_SliderGrabActive, sternbild::col::parchment, piece_look.line);
            push_col(ImGuiCol_Button, sternbild::col::plate, piece_look.plate);
            push_col(ImGuiCol_ButtonHovered, sternbild::col::plate_hover, piece_look.plate_hover);
            push_col(ImGuiCol_ButtonActive, sternbild::col::rule, piece_look.rule);
            push_col(ImGuiCol_Border, sternbild::col::rule_faint, piece_look.rule_faint);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ++control_vars_pushed;
        }

        ImGui::PushID(host.program_id.c_str());
        begin_piece_body(size, input->flush_padding, false);
        child_win = ImGui::GetCurrentWindow();
        router.prepare_body(*context.imgui, *child_win);
        child_dl_mark = mark_draw_list(child_win->DrawList);
        saved_layout = save_window_layout(child_win);
        inner_cp = caliper_host::UiCheckpoint::store();
        auto& piece_context = *context.imgui;
        open_popups = piece_context.OpenPopupStack;
        tooltip_count = piece_context.TooltipOverrideCount;
        previous_tooltip = piece_context.TooltipPreviousWindow;
        nav_window = piece_context.NavWindow;
        for (auto* window : piece_context.Windows) {
            if (window->Flags & overlay_flags) {
                overlays.push_back({window, window->LastFrameActive, window->HiddenFramesCanSkipItems,
                                    window->HiddenFramesCannotSkipItems, window->HiddenFramesForRenderOnly,
                                    window->Hidden});
            }
        }
    }

    void make_backend(Impl& host) {
        backend = std::make_unique<ImGuiUiBackend>(
            piece_look,
            content_min,
            content_max,
            widgets,
            input->panel_id,
            host.scene_provider,
            &host.image_pool,
            /*include_overlays=*/true);
        backend->defer_key_mask_commit = true;
        backend->set_control_chrome(input->control_chrome);
        backend->set_plot_appearance_history(*plot_history, body_id);
        if (input->plot_overlay_hook)
            backend->set_plot_overlay_hook(&input->plot_overlay_hook);
        if (input->scene_delegate_hook)
            backend->set_scene_delegate_hook(&input->scene_delegate_hook);
        backend->plot3d_store = &host.context->plots3d;
        backend->slider_edits = &host.context->slider_edits;
        host.context->slider_edits.next_frame(input->page_cursor ? ui_page_step(*input) : std::nullopt);
        backend->set_table_font(table_font ? table_font : ImGui::GetFont());
        if (host.scene_provider) {
            const auto heap = host.vm->current_memory_bytes() + host.scene_provider->key_mask_memory();
            const auto limit = host.limits.max_memory_bytes;
            host.scene_provider->set_source_texture_budget(limit - std::min<std::uint64_t>(heap, limit));
        }
        // A retry gets a new backend. A resumed draw keeps its original vertex spans.
        backend->body_capture.start(*child_win);
    }

    void unwind(bool keep_popup_dismissal = false) {
        auto& piece_context = *child_win->Ctx;
        const auto& current_popups = piece_context.OpenPopupStack;
        const bool popup_closed = keep_popup_dismissal && !open_popups.empty() &&
            (current_popups.empty() || current_popups.front().PopupId != open_popups.front().PopupId ||
             current_popups.front().OpenFrameCount != open_popups.front().OpenFrameCount);
        backend->scene_abort();
        backend->canvas_unwind();
        backend->plot_finish();
        inner_cp.recover();
        restore_draw_list(child_dl_mark);
        // The private frame starts with no active overlay windows. Tooltips
        // are independent windows and do not appear in OpenPopupStack.
        for (auto* window : piece_context.Windows) {
            if (!window->Active || !(window->Flags & overlay_flags))
                continue;
            unwind_sub_children(window, 0);
            clear_draw_list_output(window->DrawList);
            window->Active = false;
            window->WriteAccessed = false;
            window->LastFrameActive = -1;
            window->BeginCount = 0;
        }
        restore_window_layout(child_win, saved_layout);
        for (const auto& overlay : overlays) {
            auto& window = *overlay.window;
            window.LastFrameActive = overlay.last_frame_active;
            window.HiddenFramesCanSkipItems = overlay.hidden_skip;
            window.HiddenFramesCannotSkipItems = overlay.hidden_measure;
            window.HiddenFramesForRenderOnly = overlay.hidden_render;
            window.Hidden = overlay.hidden;
        }
        piece_context.OpenPopupStack = open_popups;
        piece_context.TooltipOverrideCount = tooltip_count;
        piece_context.TooltipPreviousWindow = previous_tooltip;
        if (piece_context.NavWindow && !piece_context.NavWindow->Active && piece_context.NavWindow != nav_window)
            ImGui::FocusWindow(nav_window);
        if (popup_closed)
            UiPieceInput::close_popups(piece_context);
        widgets.clear();
    }

    bool finish(ImGuiContext* destination, UiPieceReplay* frame = nullptr) {
        UiPieceBody content;
        if (frame) {
            backend->body_capture.pause();
            content = std::move(backend->body_capture);
            backend.reset();
        }
        if (child_win->DC.IsSetPos) {
            ImGui::SetCursorScreenPos(content_min);
            ImGui::Dummy(ImVec2(0.0f, 0.0f));
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopID();
        if (control_vars_pushed > 0)
            ImGui::PopStyleVar(control_vars_pushed);
        if (control_colors_pushed > 0)
            ImGui::PopStyleColor(control_colors_pushed);
        if (control_font_pushed)
            ImGui::PopFont();
        ImGui::PopClipRect();
        ImGui::End();
        if (frame) {
            ImGui::Render();
            frame->capture(child_win, content_min, destination);
            return frame->cacheable() && content.visible(*ImGui::GetDrawData());
        }
        ImGui::EndFrame();
        return false;
    }
};

double UiPanelHost::Impl::Browser::deadline() {
    const double tick = frame_tick_ms();
    // A missed refresh must not inflate the next slice, especially on return
    // from a hidden tab. Start with the existing frame reference.
    if (previous_tick >= 0 && tick > previous_tick)
        cadence_ms = std::min(cadence_ms, tick - previous_tick);
    previous_tick = tick;
    return tick + cadence_ms;
}

bool UiPanelHost::Impl::Browser::pressed() const {
    const auto& io = ImGui::GetIO();
    if (control_frame < 0 || ImGui::GetFrameCount() != control_frame + 1 ||
        !io.MouseClicked[ImGuiMouseButton_Left] || !button.Contains(io.MousePos)) return false;
    const auto* hovered = ImGui::GetCurrentContext()->HoveredWindow;
    if (hovered && (hovered->RootWindow->Flags & ImGuiWindowFlags_Popup)) return false;
    UiPieceInput::claim_control(*ImGui::GetCurrentContext());
    return true;
}

void UiPanelHost::Impl::Browser::control(ImVec2 min, ImVec2 max, const UiLookColors& look, UiPanelDrawOutput& out) {
    out.running = out.held_mark = !stopped;
    out.stopped = stopped;
    if (!stopped) out.elapsed_ms = caliper_ui::elapsed_ms() - started_ms;
    auto* list = UiPieceReplay::control_draw_list();
    const char* action = stopped ? "Restart" : "Stop";
    char status[80];
    if (stopped) std::snprintf(status, sizeof(status), "Stopped");
    else std::snprintf(status, sizeof(status), "Held  %.0f ms", out.elapsed_ms);
    const auto& style = ImGui::GetStyle();
    const float pad = style.FramePadding.x;
    const float height = ImGui::GetFrameHeight();
    const float width = ImGui::CalcTextSize(action).x + 2 * pad;
    const float left = std::max(min.x, max.x - width - pad);
    const float top = min.y + std::max(0.f, (std::min(max.y - min.y, height + 2 * pad) - height) / 2);
    button = ImRect(left, top, std::min(max.x, left + width), top + height);
    control_frame = ImGui::GetFrameCount();
    const float label = left - 2 * pad - ImGui::CalcTextSize(status).x;
    list->AddRectFilled({std::max(min.x, label - pad), top}, button.Max, look.plate | IM_COL32_A_MASK);
    if (label >= min.x) list->AddText({label, top + style.FramePadding.y}, look.text, status);
    list->AddRectFilled(button.Min, button.Max, look.accent, style.FrameRounding);
    list->AddText({left + pad, top + style.FramePadding.y}, look.deep, action);
    out.widgets.push_back({"button", action, {left, top, button.GetWidth(), height}});
}

void UiPanelHost::Impl::discard_browser_work() {
    if (!browser) return;
    input.reset();
    if (auto frame = std::move(browser->paused)) {
        UiPieceContextScope parent;
        UiPieceRenderOwner owner(parent.imgui, frame->render_frame);
        caliper_host::UiCheckpoint::SceneScope scene;
        frame->select(*context);
        frame->backend->set_key_space_view(nullptr);
        frame->backend->finish_key_mask_frame(false);
        frame->unwind();
        frame->backend.reset();
        frame->finish(parent.imgui);
        parent.restore();
        image_pool.end_frame(true, false);
    }
    vm.reset();
    context.emplace();
    last_good_frame.dismiss_overlays();
    shown_input.reset();
    shown_scene_sources.reset();
    pending_frame.clear();
    clear_pending_upload();
    image_pool.discard_pending();
    pending_input.reset();
    pending_scene_sources.reset();
    pending_output = {};
    uploads_done = {};
    scan_writes = nlohmann::json::object();
    active_scan.clear();
    holding_last_good_frame = false;
    if (scene_provider) scene_provider->retire_piece();
    browser->control_frame = -1;
    browser->load = false;
    browser->stopped = false;
}

void UiPieceContextScope::select(const UiPanelHost& host) const {
    host.impl_->context->select();
}

void UiPieceContextScope::restore() const {
    ImGui::SetCurrentContext(imgui);
    ImPlot::SetCurrentContext(implot);
    ImPlot3D::SetCurrentContext(implot3d);
}

UiPanelHost::UiPanelHost(Mode mode) : impl_(std::make_unique<Impl>()) {
    if (mode == Mode::Live) {
        impl_->live = make_live_worker(impl_->input);
        if (impl_->live) return;
        impl_->browser = std::make_unique<Impl::Browser>();
    }
    impl_->vm = std::make_unique<UiVm>();
}
UiPanelHost::~UiPanelHost() {
    impl_->discard_browser_work();
}

void UiPanelHost::set_scene_provider(UiSceneProvider* provider) {
    if (impl_->scene_provider != provider) {
        if (impl_->live) {
            const bool replace = impl_->scene_provider && impl_->has_piece && !impl_->live->stopped;
            impl_->live->set_provider(provider);
            if (replace) impl_->live->load(impl_->program_id, impl_->source, impl_->limits);
        } else
        {
            impl_->pending_frame.clear();
            impl_->clear_pending_upload();
            impl_->image_pool.discard_pending();
            impl_->pending_input.reset();
            impl_->pending_scene_sources.reset();
            impl_->pending_output = {};
            impl_->uploads_done = {};
        }
    }
    impl_->scene_provider = provider;
}

void UiPanelHost::set_piece(
    std::string program_id,
    std::string piece_hash,
    std::string source,
    const UiFrameLimits& lim) {
    if (impl_->has_piece && !impl_->refused && !impl_->foreign_review.has_value() &&
        impl_->program_id == program_id &&
        impl_->piece_hash == piece_hash &&
        impl_->source == source &&
        limits_equal(impl_->limits, lim)) {
        return;
    }

    if (impl_->browser) {
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
        impl_->browser->load = true;
    }
    impl_->program_id = std::move(program_id);
    impl_->piece_hash = std::move(piece_hash);
    impl_->source = std::move(source);
    impl_->limits = lim;
    impl_->has_piece = true;
    impl_->refused = false;
    impl_->refusal = UiDiagnostic{};
    impl_->foreign_review.reset();
    impl_->frames = 0;
    impl_->input.reset();
    impl_->last_good_frame.clear();
    impl_->pending_frame.clear();
    impl_->clear_pending_upload();
    impl_->active_scan.clear();
    impl_->shown_input.reset();
    impl_->shown_scene_sources.reset();
    impl_->pending_input.reset();
    impl_->pending_scene_sources.reset();
    impl_->uploads_done = {};
    impl_->shown_step.reset();
    impl_->image_pool.unpin_all();
    impl_->holding_last_good_frame = false;
    impl_->scan_writes.clear();
    if (impl_->live) {
        impl_->live->load(impl_->program_id, impl_->source, impl_->limits);
        return;
    }
    if (impl_->browser) return;
    impl_->vm->load(impl_->source, impl_->limits, impl_->program_id);
}

void UiPanelHost::set_refused(std::string program_id, UiDiagnostic refusal) {
    if (impl_->live) impl_->live->clear();
    if (impl_->browser) {
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
    }
    impl_->program_id = std::move(program_id);
    impl_->has_piece = false;
    impl_->refused = true;
    impl_->foreign_review.reset();
    impl_->input.reset();
    impl_->last_good_frame.clear();
    impl_->pending_frame.clear();
    impl_->clear_pending_upload();
    impl_->active_scan.clear();
    impl_->shown_input.reset();
    impl_->shown_scene_sources.reset();
    impl_->pending_input.reset();
    impl_->pending_scene_sources.reset();
    impl_->uploads_done = {};
    impl_->shown_step.reset();
    impl_->image_pool.unpin_all();
    impl_->holding_last_good_frame = false;
    impl_->scan_writes.clear();
    impl_->refusal = std::move(refusal);
    if (impl_->refusal.code.empty())
        impl_->refusal.code = caliper_codes::kProgramUiError;
}

void UiPanelHost::set_foreign_review(UiForeignReviewInfo info) {
    if (impl_->live) impl_->live->clear();
    if (impl_->browser) {
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
    }
    impl_->program_id = info.program_id;
    impl_->has_piece = false;
    impl_->refused = true;
    impl_->input.reset();
    impl_->last_good_frame.clear();
    impl_->pending_frame.clear();
    impl_->clear_pending_upload();
    impl_->active_scan.clear();
    impl_->shown_input.reset();
    impl_->shown_scene_sources.reset();
    impl_->pending_input.reset();
    impl_->pending_scene_sources.reset();
    impl_->uploads_done = {};
    impl_->shown_step.reset();
    impl_->image_pool.unpin_all();
    impl_->holding_last_good_frame = false;
    impl_->scan_writes.clear();
    impl_->refusal = UiDiagnostic{};
    impl_->refusal.code = caliper_codes::kProgramNeedsReview;
    impl_->refusal.message = info.piece_pin.empty()
        ? std::string("Foreign UI piece requires review before execution.")
        : ("Foreign piece " + info.piece_pin + " requires review before execution.");
    impl_->foreign_review = std::move(info);
}

bool UiPanelHost::has_ready_live_frame() const {
    return impl_->live && impl_->has_piece && !impl_->refused && !impl_->foreign_review.has_value() &&
        impl_->live->ready_to_publish();
}

bool UiPanelHost::kick_live(
    ImVec2 content_min,
    ImVec2 content_max,
    const UiFrameInput& input,
    const UiLookColors& look) {
    if (!impl_->live || !impl_->has_piece || impl_->refused || impl_->foreign_review.has_value())
        return false;
    return impl_->live->kick(content_min, content_max, input, look);
}

UiPanelDrawOutput UiPanelHost::draw(
    ImVec2 content_min,
    ImVec2 content_max,
    const UiFrameInput& input,
    const UiLookColors& look,
    bool stock_plot_selection,
    UiLiveFrameBudget* display_budget) {
    (void)display_budget;
    UiPanelDrawOutput out;
    out.frames = impl_->frames;

    auto* browser = impl_->browser.get();
    const bool viewer = browser && input.viewer_only;
    if (browser && (content_max.x <= content_min.x || content_max.y <= content_min.y)) {
        // A hidden canvas has no display frame. Keep the private frame open,
        // but retire its input and prevent a late popup from reopening.
        impl_->input.release();
        impl_->last_good_frame.dismiss_overlays();
        impl_->pending_frame.dismiss_overlays();
        browser->control_frame = -1;
        return out;
    }
    if (impl_->foreign_review.has_value()) {
        const bool clicked = draw_ui_foreign_review_card(
            content_min, content_max, *impl_->foreign_review, look, &out.widgets, input.panel_id);
        out.error = impl_->refusal;
        out.error_card = true;
        out.foreign_approved = clicked;
        return out;
    }

    if (impl_->refused) {
        draw_ui_error_card(content_min, content_max, impl_->refusal, look);
        out.error = impl_->refusal;
        out.error_card = true;
        return out;
    }

    if (impl_->live) {
        control_press();
        out = impl_->live->draw(content_min, content_max, input, look, display_budget);
        impl_->frames = out.frames;
        control_press(input.panel_id);
        return out;
    }
    if (browser && impl_->has_piece) {
        control_press();
        const double deadline = browser->deadline();
        const double late_slice = input.browser_panels > 0 ? browser->cadence_ms / double(input.browser_panels) : 0;
        impl_->vm->slice_until(deadline, late_slice);
        if (!impl_->vm->suspended()) browser->started_ms = caliper_ui::elapsed_ms();
        if (browser->load) {
            browser->load = false;
            impl_->vm->load(impl_->source, impl_->limits, impl_->program_id);
        } else if (!impl_->vm->ready() && impl_->vm->suspended()) {
            impl_->vm->resume_module();
        }
    }
    const bool ready = impl_->vm->ready();
    const bool waiting = browser && (browser->stopped || (!ready && impl_->vm->suspended()));
    if (!ready && !waiting) {
        UiDiagnostic diag = impl_->vm->diagnostic();
        if (diag.ok()) {
            diag.code = caliper_codes::kProgramUiError;
            diag.message = "UI piece is not loaded.";
        }
        draw_ui_error_card(content_min, content_max, diag, look);
        out.error = std::move(diag);
        out.error_card = true;
        out.memory_bytes = impl_->vm->current_memory_bytes();
        return out;
    }

    const ImVec2 size(
        std::max(1.0f, content_max.x - content_min.x),
        std::max(1.0f, content_max.y - content_min.y));

    const auto draw_t0 = caliper_ui::UiClock::now();
    ImGui::SetCursorScreenPos(content_min);

    UiPieceContextScope parent;
    UiPieceRenderOwner render_owner(parent.imgui, browser && browser->paused ? browser->paused->render_frame : -1);
    impl_->image_pool.prepare(parent.imgui);
    if (impl_->last_good_frame.valid() && !impl_->last_good_frame.belongs_to(parent.imgui)) {
        impl_->last_good_frame.clear();
        impl_->image_pool.unpin_all();
        impl_->shown_input.reset();
        impl_->shown_scene_sources.reset();
        impl_->shown_step.reset();
        impl_->holding_last_good_frame = false;
    }
    const ImGuiViewport& viewport = *ImGui::GetWindowViewport();
    const ImRect surface_clip(viewport.Pos, ImVec2(viewport.Pos.x + viewport.Size.x,
                                                  viewport.Pos.y + viewport.Size.y));
    ImGui::PushID(impl_->program_id.c_str());
    begin_piece_body(size, input.flush_padding, true);
    ImGuiWindow* const host_child = ImGui::GetCurrentWindow();
    ImDrawList* const host_dl = host_child->DrawList;
    const ImRect body_clip = host_child->OuterRectClipped;
    if (!browser || !browser->stopped)
        impl_->input.observe(*parent.imgui, *host_child, content_min);

    auto finish_child_scope = [&] {
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopID();
    };
    auto project_popup = [&](UiPieceReplay& frame, std::vector<UiPieceInput::HitRect>& popup_rects) {
        if (!frame.belongs_to(parent.imgui))
            return UiPiecePopup::None;
        std::vector<UiPieceOverlay> overlays;
        UiPiecePopup popup;
        if (browser && (impl_->vm->suspended() || !impl_->context->imgui)) {
            popup = frame.recorded_popup(content_min, surface_clip, overlays);
        } else
        {
            auto& piece = *impl_->context->imgui;
            popup = frame.project_popup(piece, content_min, surface_clip, overlays);
            if (popup == UiPiecePopup::Clipped) {
                UiPieceInput::close_popups(piece);
                frame.dismiss_popups();
            }
        }
        for (const auto& overlay : overlays)
            popup_rects.push_back({overlay.rect.Min, overlay.rect.Max});
        return popup;
    };
    auto present = [&](UiPieceReplay& frame, bool publish_input = false) {
        std::vector<UiPieceInput::HitRect> popup_rects;
        const auto popup = project_popup(frame, popup_rects);
        if (!frame.replay(host_child, content_min, body_clip, surface_clip)) {
            impl_->input.release();
            return false;
        }
        impl_->input.accept_hits(popup_rects, popup);
        if (publish_input)
            impl_->input.finish(*parent.imgui, *impl_->context->imgui);
        return true;
    };

    if (browser && !browser->stopped) {
        std::vector<UiPieceInput::HitRect> hits;
        const auto popup = project_popup(impl_->last_good_frame, hits);
        impl_->input.update_popup_hits(hits, popup);
        const auto before = impl_->input.dismissal();
        const bool hidden = host_child->Hidden || body_clip.GetWidth() <= 0 || body_clip.GetHeight() <= 0;
        impl_->input.collect_live(*parent.imgui, hidden || popup == UiPiecePopup::Clipped);
        if (before != impl_->input.dismissal()) {
            impl_->last_good_frame.dismiss_overlays();
            impl_->pending_frame.dismiss_overlays();
        }
    }
    auto present_browser_hold = [&] {
        out.shown_step = impl_->shown_step;
        if (impl_->last_good_frame.valid()) {
            out.kept_last_good_frame = browser->stopped
                ? impl_->last_good_frame.replay(host_child, content_min, body_clip, surface_clip)
                : present(impl_->last_good_frame);
        }
        finish_child_scope();
        if (!input.held_mark_in_chrome) {
            browser->control(content_min, content_max, look, out);
            control_press(input.panel_id);
            return;
        }
        auto bounds = body_clip;
        const auto& panel = *ImGui::GetCurrentWindow();
        if (content_min.y - panel.Pos.y >= ImGui::GetFrameHeight()) {
            ImRect strip(panel.Pos, ImVec2(panel.Pos.x + panel.Size.x, content_min.y));
            strip.ClipWith(panel.OuterRectClipped);
            if (strip.GetHeight() >= ImGui::GetFrameHeight()) bounds = strip;
        }
        if (!host_child->Hidden && bounds.GetWidth() > 0.0f && bounds.GetHeight() > 0.0f)
            browser->control(bounds.Min, bounds.Max, look, out);
        else {
            browser->control_frame = -1;
            out.running = out.held_mark = !browser->stopped;
            out.stopped = browser->stopped;
        }
        control_press(input.panel_id);
    };
    if (waiting) {
        present_browser_hold();
        return out;
    }
    const bool resuming = browser && browser->paused;
    // A suspended frame moves between ticks. Synchronous calls own their frame on the stack.
    std::optional<Impl::PanelFrame> local;
    auto work = resuming ? std::move(browser->paused) :
                browser ? std::make_unique<Impl::PanelFrame>() : nullptr;
    auto& frame = work ? *work : local.emplace();
    const auto current_snapshot = make_dispatch_snapshot(input);
    const auto source_step = ui_cursor_step(input);
    if (!resuming) frame.source_step = source_step;
    auto& bound_sources = frame.bound_sources;
    if (!resuming) bound_sources = input.bound_sources;
    auto& has_external_sources = frame.has_external_sources;
    if (!resuming && impl_->scene_provider) {
        auto sources = impl_->scene_provider->panel_sources(input.panel_id);
        if (impl_->shown_scene_sources) {
            const auto borrowed = impl_->scene_provider->current_sources(impl_->shown_scene_sources);
            sources.insert(sources.end(), borrowed.begin(), borrowed.end());
        }
        has_external_sources = !sources.empty();
        bound_sources.insert(bound_sources.end(), sources.begin(), sources.end());
    }
    auto check_sources = [&] {
        caliper_load::Span span{"gate.decision", input.panel_id};
        // A displayed snapshot is complete at its own step, also when the cursor is now before it.
        return caliper::source_gate(bound_sources, frame.waiting_gate ? std::nullopt : frame.source_step);
    };
    out.source_gate = check_sources();
    out.shown_step = impl_->shown_step;
    auto mark_other_step = [&](const caliper::SourceGate& gate, std::optional<std::int64_t> drawn_step) {
        mark_ui_other_step(out, input, gate, drawn_step, {content_min, content_max}, body_clip, look, host_dl);
    };
    auto shown_cursor_step = [&] {
        return impl_->shown_input ? ui_cursor_step(*impl_->shown_input) : std::nullopt;
    };
    auto hold_frame = [&](const caliper::LoadStage* scan = nullptr) {
        out.kept_last_good_frame = !out.source_gate.unavailable &&
            present(impl_->last_good_frame);
        out.loading = !out.source_gate.unavailable;
        out.empty_state = out.source_gate.unavailable;
        if (out.source_gate.unavailable) {
            impl_->scan_writes.clear();
            impl_->active_scan.clear();
            impl_->last_good_frame.clear();
            impl_->shown_input.reset();
            impl_->shown_scene_sources.reset();
            impl_->shown_step.reset();
            out.shown_step.reset();
            impl_->input.release();
        }
        out.widgets.clear();
        out.state_writes.clear();
        out.pick_write.reset();
        out.pick_writes.clear();
        out.hover_pick.reset();
        out.hover_writes.clear();
        out.cursor_writes.clear();
        out.audio_actions.clear();
        out.commands.clear();
        out.commands_queued = 0;
        if (out.kept_last_good_frame) {
            if (scan) {
                out.held_mark = true;
                out.held_stage = *scan;
                host_dl->PushClipRect(body_clip.Min, body_clip.Max, false);
                draw_ui_recompute_bar(content_min, content_max, *scan, look, host_dl);
                if (!input.held_mark_in_chrome && impl_->shown_step)
                    draw_ui_held_mark(content_min, content_max, *impl_->shown_step, out.held_stage, look, host_dl);
                host_dl->PopClipRect();
            } else {
                mark_other_step(out.source_gate, shown_cursor_step());
            }
        }
        finish_child_scope();
        if (scan || !out.kept_last_good_frame)
            draw_ui_loading_state(content_min, content_max, out.source_gate, look, scan, out.kept_last_good_frame);
        else
            caliper_host::ViewLoading::observe(out.source_gate, true);
    };
    // A candidate owns its textures until the uploads complete. No script runs while it waits. A newer snapshot
    // waits too: each complete snapshot is shown in its order, and the input that the candidate read takes effect.
    const bool pending_run_changed = current_snapshot.run != impl_->pending_run;
    if (impl_->pending_frame.valid() && (!impl_->pending_frame.belongs_to(parent.imgui) ||
        out.source_gate.unavailable || pending_run_changed)) {
        // A destination change or a run switch invalidates an outstanding upload.
        impl_->pending_frame.clear();
        impl_->clear_pending_upload();
        impl_->image_pool.discard_pending();
        impl_->pending_input.reset();
        impl_->pending_scene_sources.reset();
        impl_->pending_output = {};
        impl_->uploads_done = {};
        if (pending_run_changed) {
            impl_->scan_writes.clear();
            impl_->active_scan.clear();
        }
    }
    const bool upload_pending = impl_->pending_frame.valid();
    const bool source_wait = !out.source_gate.complete() &&
        (out.source_gate.unavailable || !impl_->last_good_frame.valid() || !impl_->shown_input ||
         (has_external_sources && !impl_->shown_scene_sources));
    if (!resuming && (upload_pending || source_wait)) {
        // Route dismissal against the visible frame before replay or promotion.
        if (impl_->context->imgui) {
            std::vector<UiPieceInput::HitRect> popup_rects;
            const auto popup = out.source_gate.unavailable || host_child->Hidden
                ? UiPiecePopup::None : project_popup(impl_->last_good_frame, popup_rects);
            impl_->input.update_popup_hits(popup_rects, popup);
            impl_->input.dismiss_popups(*parent.imgui, *impl_->context->imgui);
        }
        else if (browser) {
            impl_->input.release();
        }
        if (upload_pending && (!impl_->uploads_done || impl_->uploads_done()) &&
            impl_->image_pool.uploads_ready() &&
            impl_->pending_frame.uploads_ready()) {
            if (caliper_load::file) caliper_load::record("gpu.upload_wait", impl_->program_id, impl_->upload_start, caliper_load::now());
            impl_->image_pool.promote_pending();
            impl_->last_good_frame = std::move(impl_->pending_frame);
            impl_->pending_frame.clear();
            impl_->shown_input = std::move(impl_->pending_input);
            impl_->shown_scene_sources = std::move(impl_->pending_scene_sources);
            const auto current_gate = out.source_gate;
            out = std::move(impl_->pending_output);
            // Keep display edits made while the frame waited. Compare against
            // pre-overlay display states and keep staged scan writes separate.
            const UiDispatchSnapshot pending_snapshot{
                impl_->pending_states,
                impl_->pending_params,
                impl_->pending_key_spaces,
                impl_->pending_selections,
                impl_->pending_run,
                impl_->pending_cursor_step,
            };
            const auto filter = filter_published_outputs(
                pending_snapshot,
                make_dispatch_snapshot(input),
                impl_->pending_state_reads,
                impl_->pending_param_reads,
                impl_->pending_key_space_reads,
                impl_->pending_staged_scan.active() ? &impl_->pending_staged_scan : nullptr,
                out.state_writes,
                out.pick_writes,
                out.pick_write,
                out.cursor_writes,
                out.commands,
                out.commands_queued,
                impl_->pending_mutated_mask_spaces,
                viewer && !out.hover_pick && out.hover_writes.empty() && out.audio_actions.empty());
            if (browser && (filter.dropped_effects ||
                            !audio_actions_match_clips(browser->pending_audio, input.audio, out.audio_actions))) {
                out.audio_actions.clear();
            }
            const bool commit_masks = !filter.dropped_effects && !filter.dropped_picks && !filter.key_space_conflict;
            if (commit_masks && impl_->scene_provider && !impl_->pending_mask_captures.empty()) {
                impl_->scene_provider->set_key_spaces(&input.key_spaces);
                for (const auto& [space, cap] : impl_->pending_mask_captures) {
                    if (cap) impl_->scene_provider->apply_captured_key_mask(space, cap);
                }
                impl_->pending_mask_captures.clear();
                impl_->scene_provider->set_key_spaces(nullptr);
            }
            if (!out.cursor_writes.empty()) impl_->context->slider_edits.publish();
            impl_->clear_pending_upload();
            impl_->shown_step = out.source_gate.step;
            impl_->shown_revision = impl_->pending_revision;
            out.shown_step = impl_->shown_step;
            present(impl_->last_good_frame, true);
            if (!impl_->last_good_frame.cacheable()) impl_->last_good_frame.clear();
            // The cursor or its snapshot can move on while the frame waits.
            mark_other_step(current_gate, shown_cursor_step());
            finish_child_scope();
            out.frames = ++impl_->frames;
            out.published = browser != nullptr;
            if (browser && impl_->scene_provider) {
                if (!commit_masks) impl_->scene_provider->skip_key_mask_merge({""});
                impl_->scene_provider->skip_key_mask_merge(filter.skipped_mask_spaces);
            }
            if (browser && filter.dropped_effects) {
                out.hover_pick.reset();
                out.hover_writes.clear();
            }
        } else {
            hold_frame();
        }
        return out;
    }
    auto& waiting_gate = frame.waiting_gate;
    auto& retained_sources = frame.retained_sources;
    auto& retainable = frame.retainable;
    caliper_host::UiCheckpoint::SceneScope scene_scope;
    if (resuming) {
        frame.select(*impl_->context);
    } else
    {
        auto& adjusted_input = frame.input;
        adjusted_input = input;
        if (browser) frame.display_states = input.states;
        if (adjusted_input->width <= 0.0f) adjusted_input->width = size.x;
        if (adjusted_input->height <= 0.0f) adjusted_input->height = size.y;
        const UiFrameInput* source_input = &input;
        if (!out.source_gate.complete()) {
            waiting_gate = out.source_gate;
            source_input = impl_->shown_input.get();
            keep_shown_sources(*adjusted_input, *source_input);
            bound_sources = adjusted_input->bound_sources;
            out.source_gate = check_sources();
        }
        if (impl_->active_scan.active() && (!impl_->active_scan.reads(ui_cursor_step(*adjusted_input)) ||
            staged_scan_stale(impl_->active_scan, make_dispatch_snapshot(input)))) {
            impl_->scan_writes.clear();
            impl_->active_scan.clear();
        }
        if (!impl_->scan_writes.empty()) {
            for (const auto& [id, value] : impl_->scan_writes.items())
                adjusted_input->states[id] = value;
        }
        if (out.source_gate.step) adjusted_input->step = out.source_gate.step;
        frame.source_read = source_input->source_read;
        const auto* sources = &*adjusted_input;
        adjusted_input->source_read = [sources, &frame,
                                        &retained_sources, &retainable, &bound_sources](std::string_view slot) {
            if (frame.source_read) frame.source_read(slot);
            const std::string key(slot);
            UiRawSource raw;
            bool has_raw = sources->source_resolver && sources->source_resolver(slot, &raw);
            if (!has_raw) {
                if (const auto it = sources->raw_sources.find(key); it != sources->raw_sources.end()) {
                    raw = it->second;
                    has_raw = true;
                }
            }
            if (has_raw) {
                retainable &= bool(raw.owner);
                if (raw.owner) retained_sources[key] = raw;
            }
            for (const auto& source : bound_sources) if (source.slot == slot) return;
            caliper::BoundSource source{key, key, caliper::SourceState::ready, {}};
            if (const auto it = sources->resources.find(key); it != sources->resources.end()) {
                source.step = it->second.step;
            } else if (has_raw) source.step = raw.step;
            bound_sources.push_back(std::move(source));
        };
        impl_->context->create();
        impl_->context->prepare(parent);
        if (!impl_->context->fonts.prepare(*parent.imgui, *impl_->context->imgui)) {
            impl_->input.release();
            impl_->last_good_frame.clear();
            impl_->shown_input.reset();
            impl_->shown_scene_sources.reset();
            finish_child_scope();
            out.error.code = caliper_codes::kProgramUiError;
            out.error.message = "The piece could not load the panel fonts.";
            out.error_card = true;
            draw_ui_error_card(content_min, content_max, out.error, look);
            return out;
        }
        frame.content_min = content_min;
        frame.content_max = content_max;
        frame.body_id = host_child->ID;
        frame.begin(*impl_, parent, viewport, body_clip, look, size, stock_plot_selection);
        frame.dismissal = impl_->input.dismissal();
    }
    const auto* active_input = &*frame.input;
    auto& backend = frame.backend;
    auto unwind_attempt = [&](bool keep_popup_dismissal = false) {
        frame.unwind(keep_popup_dismissal);
        impl_->image_pool.begin_frame();
        backend.reset();
    };
    // A newly built caller input can change while the private frame is held.
    const auto dispatch_snapshot = make_dispatch_snapshot(*active_input,
        browser ? frame.display_states :
        input.states);
    auto finish_piece_frame = [&](UiPieceReplay* replay = nullptr) {
        const bool visible = frame.finish(parent.imgui, replay);
        parent.restore();
        impl_->input.finish(*parent.imgui, *impl_->context->imgui, false);
        return visible;
    };
    auto run_attempt = [&](UiFrameResult& res_out) {
        if (!backend)
            frame.make_backend(*impl_);
        ControlPress::Context context(parent.imgui);
        res_out = impl_->vm->frame(*active_input, *backend);
        if (impl_->vm->suspended()) return;
        if (impl_->scene_provider) {
            const auto total_bytes = res_out.memory_bytes +
                impl_->scene_provider->source_texture_memory(active_input->panel_id) +
                impl_->scene_provider->key_mask_memory();
            auto& memory_usage = res_out.guard_usage[cmd::GuardUsage::kMemoryBytes];
            memory_usage.used = std::max<std::uint64_t>(memory_usage.used, total_bytes);
            memory_usage.limit = impl_->limits.max_memory_bytes;
            memory_usage.ratio = memory_usage.limit ? double(memory_usage.used) / double(memory_usage.limit) : 0.0;
            if (res_out.ok() && (total_bytes > impl_->limits.max_memory_bytes ||
                impl_->scene_provider->source_texture_guard_exceeded())) {
                res_out.error.code = caliper_codes::kProgramUiOverMemory;
                res_out.error.message = "Source textures and GPU masks exceed the cache or UI memory guard.";
            }
        }
        for (const auto& [key, value] : res_out.guard_usage) {
            auto& peak = frame.attempt_usage[key];
            if (value.used >= peak.used)
                peak = value;
        }
        res_out.guard_usage = frame.attempt_usage;
    };

    UiFrameResult res;
    out.retried_after_gc = impl_->holding_last_good_frame;
    if (resuming) out.retried_after_gc = frame.retried;
    run_attempt(res);
    out.recovered_after_gc = out.retried_after_gc && res.ok();

    if (!res.ok()) {
        const bool is_guard = is_ui_runaway_guard_code(res.error.code);
        unwind_attempt();

        // With a cached frame, the single post-GC retry runs on the next frame.
        const bool allow_same_frame_retry =
            is_guard && !impl_->last_good_frame.valid() && !out.retried_after_gc;

        if (allow_same_frame_retry && impl_->vm->collect_garbage_and_recover()) {
            out.retried_after_gc = true;
            run_attempt(res);
            if (res.ok()) {
                out.recovered_after_gc = true;
            } else {
                unwind_attempt();
            }
        }
    }

    double elapsed_ms = std::chrono::duration<double, std::milli>(UiClock::now() - draw_t0).count();
    elapsed_ms += frame.active_ms;
    if (browser && impl_->vm->suspended()) {
        frame.active_ms = elapsed_ms;
        frame.retried = out.retried_after_gc;
        frame.scene_open = caliper_host::UiCheckpoint::in_scene();
        browser->paused = std::move(work);
        parent.restore();
        if (!resuming) frame.retain_raw_sources();
        present_browser_hold();
        return out;
    }

    // A slice of another run stays private. A slice of an earlier step is shown in its order, before the next one starts.
    if (resuming && dispatch_snapshot.run != current_snapshot.run) {
        impl_->scan_writes.clear();
        impl_->active_scan.clear();
        if (backend) {
            backend->finish_key_mask_frame(false);
            unwind_attempt(true);
        }
        finish_piece_frame();
        impl_->image_pool.end_frame(true, false);
        out.source_gate = caliper::source_gate(input.bound_sources, source_step);
        hold_frame();
        return out;
    }

    out.memory_bytes = res.memory_bytes;
    out.peak_memory_bytes = std::max(res.peak_memory_bytes, impl_->vm->peak_memory_bytes());
    out.widgets_drawn = res.widgets_drawn;
    out.plot_points_drawn = res.plot_points_drawn;
    out.canvas_primitives_drawn = res.canvas_primitives_drawn;
    out.scene_views_drawn = res.scene_views_drawn;
    out.frame_ms = elapsed_ms;
    out.anim_settled = res.anim_settled;
    out.slow_frame =
        res.slow_frame ||
        (impl_->limits.quality_frame_ms > 0.0 && elapsed_ms > impl_->limits.quality_frame_ms);
    out.guard_usage = std::move(res.guard_usage);
    out.missing_sources = std::move(res.missing_sources);
    out.empty_sources = std::move(res.empty_sources);
    out.nan_sources = std::move(res.nan_sources);

    if (!res.ok()) {
        const bool can_hold_last_good =
            is_ui_runaway_guard_code(res.error.code) &&
            impl_->last_good_frame.valid() &&
            !impl_->holding_last_good_frame;
        finish_piece_frame();
        if (can_hold_last_good && present(impl_->last_good_frame)) {
            finish_child_scope();
            // Keep pooled textures pinned for the replayed frame and allow the
            // next frame to retry after a full collection.
            impl_->image_pool.end_frame(/*keep_existing_pins=*/true, /*pin_used=*/false);
            impl_->holding_last_good_frame = true;
            impl_->vm->collect_garbage_and_recover();
            out.kept_last_good_frame = true;
            out.error = std::move(res.error);
            out.error_card = false;
            return out;
        }

        finish_child_scope();
        impl_->last_good_frame.clear();
        impl_->input.release();
        impl_->shown_input.reset();
        impl_->shown_scene_sources.reset();
        impl_->image_pool.end_frame(/*keep_existing_pins=*/false, /*pin_used=*/false);
        impl_->holding_last_good_frame = false;
        out.error = std::move(res.error);
        out.error_card = true;
        draw_ui_error_card(content_min, content_max, out.error, look);
        return out;
    }

    if (impl_->scene_provider) {
        auto sources = impl_->scene_provider->frame_sources();
        bound_sources.insert(bound_sources.end(), sources.begin(), sources.end());
    }
    out.source_gate = check_sources();
    if (!out.source_gate.complete()) {
        backend->finish_key_mask_frame(false);
        unwind_attempt(true);
        finish_piece_frame();
        impl_->image_pool.end_frame(true, false);
        hold_frame();
        return out;
    }
    // A source chosen by the script is discovered before any candidate pixels escape.
    if (!out.missing_sources.empty()) {
        out.source_gate.total += out.missing_sources.size();
        out.source_gate.missing = out.missing_sources.front();
        out.source_gate.unavailable = true;
        out.source_gate.fault = true;
        backend->finish_key_mask_frame(false);
        unwind_attempt(true);
        finish_piece_frame();
        impl_->image_pool.end_frame(true, false);
        hold_frame();
        return out;
    }

    if (res.scan) {
        const bool stale = resuming && scan_stage_stale(dispatch_snapshot, current_snapshot,
                impl_->active_scan.active() ? &impl_->active_scan : nullptr,
                res.state_reads, res.param_reads, res.key_space_reads, res.state_writes);
        if (stale) {
            impl_->scan_writes.clear();
            impl_->active_scan.clear();
        } else {
            impl_->active_scan.record_stage(dispatch_snapshot,
                                            res.state_reads, res.param_reads,
                                            res.key_space_reads, res.state_writes);
            for (const auto& write : res.state_writes) impl_->scan_writes[write.id] = write.value;
        }
        backend->finish_key_mask_frame(false);
        unwind_attempt(true);
        finish_piece_frame();
        impl_->image_pool.end_frame(true, false);
        hold_frame(stale ? nullptr : &*res.scan);
        // Evaluations supply the next batch. Hold all other output until the scan is complete.
        if (!stale) {
            for (auto& command : res.commands)
                if (command.name == "run.eval") out.commands.push_back(std::move(command));
        }
        out.commands_queued = out.commands.size();
        return out;
    }
    out.plots3d = std::move(backend->plots3d);
    struct PendingMaskGuard {
        UiSceneProvider* provider = nullptr;
        bool active = false;
        void finish(bool commit) {
            if (std::exchange(active, false) && provider) provider->finish_key_mask_frame(commit);
        }
        ~PendingMaskGuard() { finish(false); }
    } key_mask_guard{impl_->scene_provider, impl_->scene_provider && backend->release_key_mask_frame()};
    out.area_links = backend->finalize_areas();
    backend->analyze_text_layout(out.clipped_text, out.overlapping_text);
    const auto scene_snapshot = impl_->scene_provider
        ? impl_->scene_provider->snapshot_sources(input.panel_id) : nullptr;
    retainable &= !has_external_sources || bool(scene_snapshot);
    auto retain_input = [&]() -> std::shared_ptr<UiFrameInput> {
        if (!retainable || bound_sources.empty()) return {};
        auto retained = std::make_shared<UiFrameInput>(*active_input);
        retained->bound_sources = bound_sources;
        retained->raw_sources = std::move(retained_sources);
        retained->source_resolver = {};
        retained->source_read = {};
        return retained;
    };
    auto flush_scan_writes = [&]() {
        for (const auto& [id, value] : impl_->scan_writes.items()) {
            const std::string write_id = id;
            auto current = std::find_if(out.state_writes.begin(), out.state_writes.end(),
                                        [&](const auto& write) { return write.id == write_id; });
            if (current == out.state_writes.end()) out.state_writes.push_back({write_id, value});
        }
        impl_->scan_writes.clear();
        impl_->active_scan.clear();
    };
    // GPU queue order is the barrier for source textures and scene buffers.
    // The destination acknowledges registered image uploads.
    const bool new_source = out.source_gate.total > 0 &&
        (!impl_->last_good_frame.valid() || impl_->shown_revision != active_input->source_revision ||
         impl_->shown_step != out.source_gate.step);
    auto done = new_source && impl_->scene_provider
        ? impl_->scene_provider->end_panel_frame() : std::function<bool()>{};
    const bool wait_for_sources = new_source &&
        ((done && !done()) || !impl_->image_pool.uploads_ready());
    UiPieceReplay candidate;
    const bool cacheable = finish_piece_frame(&candidate);
    out.widgets = std::move(frame.widgets);
    const bool publish_input = !browser || frame.dismissal == impl_->input.dismissal();
    if (!publish_input) {
        candidate.dismiss_overlays();
        UiPieceInput::close_popups(*impl_->context->imgui);
    }

    if (!candidate.valid() || (new_source && !cacheable)) {
        impl_->image_pool.end_frame(true, false);
        out.partial_frame = true;
        out.source_gate.unavailable = true;
        out.source_gate.fault = true;
        out.source_gate.missing = "View Frame Cache Unavailable";
        hold_frame();
        return out;
    }

    if (wait_for_sources) {
        impl_->pending_frame = std::move(candidate);
        impl_->image_pool.end_frame(true, true);
        impl_->pending_revision = active_input->source_revision;
        impl_->pending_input = retain_input();
        impl_->pending_scene_sources = scene_snapshot;
        if (caliper_load::file) impl_->upload_start = caliper_load::now();
        impl_->uploads_done = std::move(done);
        out.state_writes = std::move(res.state_writes);
        impl_->pending_states = dispatch_snapshot.states;
        impl_->pending_params = dispatch_snapshot.params;
        impl_->pending_key_spaces = dispatch_snapshot.key_spaces;
        impl_->pending_selections = dispatch_snapshot.selections;
        impl_->pending_run = dispatch_snapshot.run;
        impl_->pending_cursor_step = dispatch_snapshot.cursor_step;
        impl_->pending_state_reads = std::move(res.state_reads);
        impl_->pending_param_reads = std::move(res.param_reads);
        impl_->pending_key_space_reads = std::move(res.key_space_reads);
        impl_->pending_mutated_mask_spaces = impl_->scene_provider
            ? impl_->scene_provider->mutated_key_mask_spaces() : std::set<std::string>{};
        impl_->pending_mask_captures.clear();
        if (impl_->scene_provider) {
            for (const auto& space : impl_->pending_mutated_mask_spaces) {
                if (auto cap = impl_->scene_provider->capture_key_mask_selection(space))
                    impl_->pending_mask_captures.emplace(space, std::move(cap));
            }
        }
        key_mask_guard.finish(false);
        impl_->pending_staged_scan = std::move(impl_->active_scan);
        impl_->active_scan.clear();
        impl_->scan_writes.clear();
        out.pick_write = std::move(res.pick_write);
        out.pick_writes = std::move(res.pick_writes);
        out.hover_pick = std::move(res.hover_pick);
        out.hover_writes = std::move(res.hover_writes);
        out.cursor_writes = std::move(res.cursor_writes);
        out.audio_actions = std::move(res.audio_actions);
        if (browser && !out.audio_actions.empty()) browser->pending_audio = active_input->audio;
        out.commands = std::move(res.commands);
        out.commands_queued = res.commands_queued;
        impl_->pending_output = out;
        hold_frame();
        return out;
    }

    bool commit_masks = true;
    if (resuming) {
        const auto filter = filter_published_outputs(
            dispatch_snapshot, current_snapshot, res.state_reads, res.param_reads, res.key_space_reads,
            impl_->active_scan.active() ? &impl_->active_scan : nullptr, res.state_writes, res.pick_writes,
            res.pick_write, res.cursor_writes, res.commands, res.commands_queued,
            impl_->scene_provider ? impl_->scene_provider->mutated_key_mask_spaces() : std::set<std::string>{},
            viewer && !res.hover_pick && res.hover_writes.empty() && res.audio_actions.empty());
        if (filter.dropped_effects ||
            !audio_actions_match_clips(active_input->audio, input.audio, res.audio_actions)) {
            res.audio_actions.clear();
        }
        commit_masks = !filter.dropped_effects && !filter.dropped_picks && !filter.key_space_conflict;
        if (impl_->scene_provider) {
            if (!commit_masks) impl_->scene_provider->skip_key_mask_merge({""});
            impl_->scene_provider->skip_key_mask_merge(filter.skipped_mask_spaces);
        }
        if (filter.dropped_effects) {
            res.hover_pick.reset();
            res.hover_writes.clear();
        }
        impl_->scan_writes.clear();
        impl_->active_scan.clear();
    }
    key_mask_guard.finish(commit_masks);
    impl_->shown_step = out.source_gate.step;
    impl_->shown_revision = active_input->source_revision;
    impl_->shown_input = retain_input();
    impl_->shown_scene_sources = scene_snapshot;
    out.shown_step = impl_->shown_step;
    impl_->holding_last_good_frame = false;
    present(candidate, publish_input);
    if (cacheable)
        impl_->last_good_frame = std::move(candidate);
    else
        impl_->last_good_frame.clear();

    if (out.slow_frame) {
        host_dl->PushClipRect(body_clip.Min, body_clip.Max, false);
        draw_ui_slow_frame_mark(content_min, content_max, out.frame_ms, look, host_dl);
        host_dl->PopClipRect();
    }

    mark_other_step(waiting_gate ? *waiting_gate : out.source_gate, frame.source_step);

    finish_child_scope();
    impl_->image_pool.end_frame(/*keep_existing_pins=*/false, /*pin_used=*/cacheable);

    ++impl_->frames;
    out.frames = impl_->frames;
    out.published = browser != nullptr;
    out.state_writes = std::move(res.state_writes);
    flush_scan_writes();
    out.pick_write = std::move(res.pick_write);
    out.pick_writes = std::move(res.pick_writes);
    out.hover_pick = std::move(res.hover_pick);
    out.hover_writes = std::move(res.hover_writes);
    if (!res.cursor_writes.empty()) impl_->context->slider_edits.publish();
    out.cursor_writes = std::move(res.cursor_writes);
    out.audio_actions = std::move(res.audio_actions);
    out.commands = std::move(res.commands);
    out.commands_queued = res.commands_queued;
    if (waiting_gate) {
        out.source_gate = *waiting_gate;
        out.loading = true;
        out.kept_last_good_frame = true;
        caliper_host::ViewLoading::observe(out.source_gate, true);
    }
    return out;
}

void UiLivePanel::cancel_actions(UiPanelHost& host) {
    host.impl_->input.cancel_actions();
    if (host.impl_->live) host.impl_->live->cancel_action();
}

const UiFrameInput* UiLivePanel::linked_frame(const UiPanelHost& host, int frame) {
    const auto& panel = host.impl_->live;
    return panel ? panel->displayed_frame(frame) : nullptr;
}

UiPanelDrawOutput UiLivePanel::draw_linked(UiPanelHost& host, ImVec2 min, ImVec2 max, const UiFrameInput& input,
                                          const UiLookColors& look, Placement& placement,
                                          UiLiveFrameBudget* display_budget) {
    auto& impl = *host.impl_;
    if (!impl.live || impl.refused || impl.foreign_review)
        return host.draw(min, max, input, look, false, display_budget);
    host.control_press();
    placement.frame_count = &impl.frames;
    auto out = impl.live->draw(min, max, input, look, display_budget, &placement);
    impl.frames = out.frames;
    host.control_press(input.panel_id);
    return out;
}

void UiPanelHost::stop() {
    if (impl_->live && impl_->has_piece) impl_->live->stop();
}

void UiPanelHost::restart() {
    if (impl_->live && impl_->has_piece)
        impl_->live->load(impl_->program_id, impl_->source, impl_->limits, true);
}

bool UiPanelHost::busy() const { return impl_->live && impl_->live->busy(); }
bool UiPanelHost::frame_suspended() const { return impl_->browser && impl_->browser->paused; }

bool UiPanelHost::stopped() const {
    return impl_->browser ? impl_->browser->stopped : impl_->live && impl_->live->stopped;
}

std::optional<bool> UiPanelHost::compiled() const {
    if (!impl_->has_piece || stopped()) return std::nullopt;
    if (impl_->live) return impl_->live->compiled();
    if (impl_->browser &&
        (impl_->browser->load || (!impl_->vm->ready() && impl_->vm->suspended()))) return false;
    if (impl_->vm->ready()) return true;
    return std::nullopt;
}

bool UiPanelHost::control_press() { return control_press({}); }

bool UiPanelHost::control_press(const std::string& panel_id) {
    // The pointer targets the last display. A name targets the button that
    // the panel just drew, including a Stop above a loading surface.
    const auto pressed = [&](auto& control, bool visible) {
        if (panel_id.empty()) return control.pressed();
        return visible && ControlPress::take("ui:" + panel_id + (stopped() ? ":Restart" : ":Stop"));
    };
    if (!impl_->has_piece) return false;
    if (auto* browser = impl_->browser.get()) {
        if (!pressed(*browser, browser->control_frame == ImGui::GetFrameCount())) return false;
        const bool restart = browser->stopped;
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
        browser->stopped = !restart;
        browser->load = restart;
    } else {
        if (!impl_->live || !pressed(*impl_->live, impl_->live->control_visible())) return false;
        if (stopped()) restart();
        else stop();
    }
    return true;
}

void UiPanelHost::reset_frames() {
    if (impl_->browser) {
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
        impl_->browser->load = impl_->has_piece;
        impl_->frames = 0;
    }
    if (impl_->live && impl_->has_piece) {
        impl_->live->load(impl_->program_id, impl_->source, impl_->limits);
        return;
    }
    impl_->input.reset();
    impl_->last_good_frame.clear();
    impl_->pending_frame.clear();
    impl_->clear_pending_upload();
    impl_->active_scan.clear();
    impl_->image_pool.discard_pending();
    impl_->shown_input.reset();
    impl_->pending_input.reset();
    impl_->shown_scene_sources.reset();
    impl_->pending_scene_sources.reset();
    impl_->pending_output = {};
    impl_->uploads_done = {};
    impl_->shown_step.reset();
    impl_->holding_last_good_frame = false;
    impl_->scan_writes = nlohmann::json::object();
}

const UiDiagnostic& UiPanelHost::diagnostic() const {
    if (impl_->live && !impl_->refused) return impl_->live->diagnostic;
    return impl_->refused ? impl_->refusal : impl_->vm->diagnostic();
}

std::uint64_t UiPanelHost::frames_drawn() const {
    return impl_->frames;
}

std::size_t UiPanelHost::collect_garbage() {
    return impl_->vm ? impl_->vm->collect_garbage() : current_memory_bytes();
}

std::size_t UiPanelHost::current_memory_bytes() const {
    if (impl_->live) return impl_->live->current_memory_bytes;
    return impl_->vm->current_memory_bytes();
}

std::size_t UiPanelHost::peak_memory_bytes() const {
    if (impl_->live) return impl_->live->peak_memory_bytes;
    return impl_->vm->peak_memory_bytes();
}

const UiPieceInput& UiPanelHost::piece_input() const {
    return impl_->input;
}

}  // namespace caliper_ui
