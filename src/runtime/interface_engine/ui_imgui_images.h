// Draw image widgets and canvas images on the piece thread.
// The backend owns textures and picks. A missing texture leaves the button active.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_pick_value.h"

#include <imgui.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace caliper_ui {

class ImGuiUiBackend;
class UiImageTexturePool;
struct UiKeySpaceSnapshot;

namespace images {

UiCanvasInput rgba(
    ImGuiUiBackend& ui, ImVec2 panel_min, ImVec2 panel_max, std::string_view panel_id,
    std::string_view id, int img_w, int img_h, const std::uint32_t* pixels,
    float disp_w, float disp_h, const UiImageOptions& opts);
UiCanvasInput source(
    ImGuiUiBackend& ui, ImVec2 panel_min, ImVec2 panel_max, std::string_view id,
    const UiSourceImageRequest& req, float disp_w, float disp_h);

void draw_rgba_image(
    UiImageTexturePool* pool, ImU32 rule,
    ImDrawList* dl,
    ImVec2 clip_min,
    ImVec2 clip_max,
    ImVec2 rmin,
    ImVec2 rmax,
    int img_w,
    int img_h,
    const std::uint32_t* rgba_pixels,
    bool border);
void draw_image_rect_highlights(
    const ImGuiUiBackend& ui,
    const std::map<std::string, UiKeySpaceSnapshot>* key_spaces,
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
    const std::optional<UiPickData>& just_clicked);
void draw_image_quad_highlights(
    const ImGuiUiBackend& ui,
    const std::map<std::string, UiKeySpaceSnapshot>* key_spaces,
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
    const std::optional<UiPickData>& just_clicked);
void draw_source_texture_rect(
    ImU32 rule,
    ImDrawList* dl,
    ImVec2 clip_min,
    ImVec2 clip_max,
    ImVec2 rmin,
    ImVec2 rmax,
    ImTextureRef tex_ref,
    int img_w,
    int img_h,
    bool border);
void draw_source_texture_quad(
    ImU32 rule,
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
    bool border);

}  // namespace images
}  // namespace caliper_ui
