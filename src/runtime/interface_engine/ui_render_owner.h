// Binds a piece draw to its destination render context and frame.
// Each thread owns its current render context and frame bindings.
#pragma once

#include <imgui_internal.h>

#include <memory>
#include <tuple>
#include <utility>

namespace caliper_ui {

// Only immutable camera math crosses back to the piece. A provider that
// depends on a live view keeps coordinate reads on the render owner.
struct UiPieceProjection {
    virtual ~UiPieceProjection() = default;
    virtual std::pair<float, float> world_to_pixels(double x, double y, double z) const = 0;
    virtual std::tuple<double, double, double> pixels_to_world(float px, float py, double z) const = 0;
};

struct UiPieceProjectionSource {
    virtual ~UiPieceProjectionSource() = default;
    virtual std::unique_ptr<const UiPieceProjection> piece_projection() const = 0;
};

// The destination owns the textures. A suspended draw keeps the frame
// number that identifies its scene resources and highlight callbacks.
class UiPieceRenderOwner {
public:
    explicit UiPieceRenderOwner(ImGuiContext* context)
        : previous_(current_) {
        current_ = context;
    }
    UiPieceRenderOwner(ImGuiContext* context, int frame) : UiPieceRenderOwner(context) {
        frame_ = frame;
    }
    ~UiPieceRenderOwner() {
        current_ = previous_;
        frame_ = previous_frame_;
    }

    UiPieceRenderOwner(const UiPieceRenderOwner&) = delete;
    UiPieceRenderOwner& operator=(const UiPieceRenderOwner&) = delete;

    static ImGuiContext* context() {
        return current_ ? current_ : ImGui::GetCurrentContext();
    }

    static int frame() {
        if (frame_ >= 0) return frame_;
        return context()->FrameCount;
    }

private:
    inline static thread_local ImGuiContext* current_ = nullptr;
    ImGuiContext* previous_;
    inline static thread_local int frame_ = -1;
    int previous_frame_ = std::exchange(frame_, -1);
};

} // namespace caliper_ui
