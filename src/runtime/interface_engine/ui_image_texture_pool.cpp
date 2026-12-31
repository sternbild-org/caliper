// Reuse unpinned image storage and retire it on the destination context.
#include "runtime/interface_engine/ui_image_texture_pool.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_render_owner.h"
#include "runtime/interface_engine/ui_source_image_rgba.h"

#include <imgui_internal.h>

#include <cstring>
#include <utility>

namespace caliper_ui {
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

}  // namespace

// The context keeps retired user textures registered until the renderer destroys them.
struct UiTextureRetirement {
    explicit UiTextureRetirement(ImGuiContext* destination) : context(destination) {}
    ImGuiContext* destination() const { return context; }

    void retire(ImTextureData* texture) {
        texture->WantDestroyNextFrame = true;
        textures.push_back(texture);
    }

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
        if (shutdown) context = nullptr;
    }

private:
    ImGuiContext* context;
    std::vector<ImTextureData*> textures;
};

namespace {
using RetirementOwner = std::shared_ptr<UiTextureRetirement>;
void collect_retired_textures(ImGuiContext*, ImGuiContextHook* hook) {
    auto* owner = static_cast<RetirementOwner*>(hook->UserData);
    const bool shutdown = hook->Type == ImGuiContextHookType_Shutdown;
    (*owner)->collect(shutdown);
    if (shutdown) delete owner;
}

RetirementOwner texture_retirement() {
    ImGuiContext* context = ImGui::GetCurrentContext();
    for (const auto& hook : context->Hooks)
        if (hook.Type == ImGuiContextHookType_NewFramePre && hook.Callback == collect_retired_textures)
            return *static_cast<RetirementOwner*>(hook.UserData);
    auto state = std::make_shared<UiTextureRetirement>(context);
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

ImTextureData* create_texture(int w, int h, const void* rgba_pixels) {
    ImTextureData* texture = IM_NEW(ImTextureData)();
    texture->Create(ImTextureFormat_RGBA32, w, h);
    std::memcpy(texture->GetPixels(), rgba_pixels,
                static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * sizeof(std::uint32_t));
    texture->UseColors = true;
    ImGui::RegisterUserTexture(texture);
    return texture;
}

void retire_texture(const RetirementOwner& retirement, ImTextureData* texture) {
    if (retirement && retirement->destination()) {
        retirement->retire(texture);
    } else {
        // Context teardown follows renderer shutdown, which releases GPU objects.
        IM_DELETE(texture);
    }
}
}  // namespace

std::shared_ptr<ImTextureData> lease_texture(int w, int h, const void* rgba_pixels) {
    auto retire = [retirement = texture_retirement()](ImTextureData* texture) { retire_texture(retirement, texture); };
    return {create_texture(w, h, rgba_pixels), std::move(retire)};
}

UiImageTexturePool::~UiImageTexturePool() {
    clear();
}

void UiImageTexturePool::clear() {
    used_source_textures_.clear();
    frame_bytes_ = 0;
    pinned_source_textures_.clear();
    discard_pending();
    auto retire = [&](ImTextureData* texture) {
        if (texture) retire_texture(retirement_, texture);
    };
    for (Entry& entry : live_) retire(entry.tex);
    for (ImTextureData* texture : dying_) retire(texture);
    live_.clear();
    dying_.clear();
    retirement_.reset();
}

void UiImageTexturePool::prepare(ImGuiContext* destination) {
    if (retirement_ && retirement_->destination() != destination)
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

    ImGui::SetCurrentContext(owner);
    ImTextureData* t = create_texture(w, h, rgba_pixels);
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

}  // namespace caliper_ui
