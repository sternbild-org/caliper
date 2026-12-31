// Keep image textures alive for the displayed and pending frames of a piece.
// The draw thread owns the pool. The destination renderer retires the textures.
// An invalid image or a renderer without texture support gives a null result.
#pragma once

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_ui {

struct UiSourceImageRequest;

// Images up to 16,384 px (e.g. 128x128 feature maps and 28x28 digits) draw via
// crisp pixel-exact merged rects; larger images (such as 256x256 maps) upload
// through ImTextureData so draw lists stay compact.
inline constexpr std::size_t kTextureUploadMinPixels = 16384;
struct UiTextureRetirement;

// Makes a user texture of RGBA8 pixels in the current context. The end of the last lease retires it there,
// thus a retained frame can draw it after its first owner released it.
std::shared_ptr<ImTextureData> lease_texture(int w, int h, const void* rgba_pixels);

class UiImageTexturePool {
public:
    UiImageTexturePool() = default;
    virtual ~UiImageTexturePool();
    UiImageTexturePool(const UiImageTexturePool&) = delete;
    UiImageTexturePool& operator=(const UiImageTexturePool&) = delete;

    void prepare(ImGuiContext* destination);
    void begin_frame();
    virtual ImTextureData* acquire(int w, int h, const std::uint32_t* rgba_pixels);
    virtual ImTextureData* resolve(std::string_view widget_key, const UiSourceImageRequest& req, int* out_w, int* out_h);
    void end_frame(bool keep_existing_pins = false, bool pin_used = false);
    void unpin_all();
    void promote_pending();
    void discard_pending();
    bool uploads_ready() const;
    // Bytes of the pixel data of the textures that the current frame uses. Every place that marks a
    // texture as used in the frame adds to it, and begin_frame resets it.
    virtual std::size_t frame_bytes() const { return frame_bytes_; }
    virtual unsigned int source_texture_bank() const { return source_texture_bank_; }
    void retain_source_texture(std::shared_ptr<const void> lease);
    void clear();

private:
    struct Entry {
        ImTextureData* tex = nullptr;
        int w = 0;
        int h = 0;
        bool used_this_frame = false;
        bool pinned_by_cache = false;
        bool pinned_by_pending = false;
        int idle_frames = 0;
        std::string source_key;
        std::uint64_t source_digest = 0;
    };
    unsigned int source_texture_bank_ = 0;
    std::vector<std::shared_ptr<const void>> used_source_textures_;
    std::vector<std::shared_ptr<const void>> pinned_source_textures_;
    std::vector<std::shared_ptr<const void>> pending_source_textures_;
    void mark_used(Entry& e);
    std::vector<Entry> live_;
    std::vector<ImTextureData*> dying_;
    std::size_t frame_bytes_ = 0;
    // The pool and the destination hook share the queue. Either can outlive the other.
    std::shared_ptr<UiTextureRetirement> retirement_;
};

}  // namespace caliper_ui
