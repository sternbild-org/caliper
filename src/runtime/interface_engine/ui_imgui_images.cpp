// Draw images and resolve input in the displayed rectangle.
#include "runtime/interface_engine/ui_imgui_images.h"

#include "runtime/interface_engine/ui_image_texture_pool.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_imgui_pointer.h"
#include "runtime/interface_engine/ui_raw_source.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace caliper_ui::images {
namespace {

constexpr std::size_t kMaxImageVertices = 65535u;

UiCanvasInput image_button(ImGuiUiBackend& ui, const std::string& id, float width, float height, ImRect& bounds) {
    ImGui::InvisibleButton(
        id.c_str(),
        ImVec2(std::max(1.0f, width), std::max(1.0f, height)),
        ImGuiButtonFlags_MouseButtonLeft |
            ImGuiButtonFlags_MouseButtonRight |
            ImGuiButtonFlags_MouseButtonMiddle);
    bounds = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    ui.record_rect_item("image", id, bounds.Min, bounds.Max);
    return capture_last_item_canvas_input(bounds.Min, bounds.Max);
}

int texel(float position, float extent, int count) {
    const float fraction = position / std::max(1.0f, extent);
    return std::clamp(static_cast<int>(std::floor(fraction * static_cast<float>(count))), 0, count - 1);
}

std::map<std::int64_t, std::pair<bool, bool>> highlighted_texels(
    const std::map<std::string, UiKeySpaceSnapshot>* key_spaces, std::string_view space,
    int img_w, int img_h, const std::optional<UiPickData>& just_hovered,
    const std::optional<UiPickData>& just_clicked) {
    const std::int64_t total_texels = static_cast<std::int64_t>(img_w) * static_cast<std::int64_t>(img_h);
    std::map<std::int64_t, std::pair<bool, bool>> active_texels;
    auto mark_pk = [&](const std::optional<UiPickData>& pk, bool is_sel) {
        if (!pk.has_value())
            return;
        auto add_k = [&](const UiPickKey& k) {
            if (auto iv = k.as_int(); iv.has_value() && *iv >= 0 && *iv < total_texels) {
                auto& flags = active_texels[*iv];
                if (is_sel)
                    flags.second = true;
                else
                    flags.first = true;
            }
        };
        if (!pk->keys.empty()) {
            for (const UiPickKey& k : pk->keys)
                add_k(k);
        } else if (pk->key.has_value()) {
            add_k(*pk->key);
        } else if (pk->index.has_value()) {
            add_k(UiPickKey::from_int(*pk->index));
        }
    };
    if (key_spaces) {
        if (const auto it = key_spaces->find(std::string(space)); it != key_spaces->end()) {
            mark_pk(it->second.hovered, false);
            mark_pk(it->second.selection, true);
        }
    }
    mark_pk(just_hovered, false);
    mark_pk(just_clicked, true);
    return active_texels;
}

}  // namespace

UiCanvasInput rgba(
    ImGuiUiBackend& ui, ImVec2 panel_min, ImVec2 panel_max, std::string_view panel_id,
    std::string_view id, int img_w, int img_h, const std::uint32_t* rgba_pixels,
    float disp_w, float disp_h, const UiImageOptions& opts) {
    const std::string id_str = id.empty() ? std::string("##image") : std::string(id);
    ImRect bounds;
    UiCanvasInput inp = image_button(ui, id_str, disp_w, disp_h, bounds);
    if (inp.hovered && img_w > 0 && img_h > 0) {
        inp.tex_x = texel(inp.x, bounds.GetWidth(), img_w);
        inp.tex_y = texel(inp.y, bounds.GetHeight(), img_h);
    }

    const std::string space = opts.key.has_value()
        ? (opts.key_space.empty() ? std::string("default") : opts.key_space)
        : std::string();
    if (opts.key.has_value()) {
        inp.space = space;
        if (inp.hovered || inp.clicked.left) {
            UiPickData pk;
            pk.key = *opts.key;
            pk.space = space;
            pk.panel = panel_id;
            pk.entity = id_str;
            if (auto iv = opts.key->as_int()) {
                pk.index = *iv;
                pk.row = *iv;
            }
            pk.x = static_cast<double>(inp.x);
            pk.y = static_cast<double>(inp.y);
            if (inp.hovered)
                inp.hover_pick = pk;
            if (inp.clicked.left && opts.selectable)
                inp.pick = std::move(pk);
        }
    }

    if (ImDrawList* dl = ImGui::GetWindowDrawList()) {
        ui.draw_rgba_image(dl, panel_min, panel_max, bounds.Min, bounds.Max, img_w, img_h, rgba_pixels, opts.border);
        if (opts.key.has_value()) {
            ui.draw_image_rect_highlights(
                dl, panel_min, panel_max, bounds.Min, bounds.Max,
                space, opts.key, img_w, img_h, opts.auto_highlight,
                inp.hover_pick, inp.pick);
        }
    }

    return inp;
}

UiCanvasInput source(
    ImGuiUiBackend& ui, ImVec2 panel_min, ImVec2 panel_max, std::string_view id,
    const UiSourceImageRequest& req, float disp_w, float disp_h) {
    const std::string id_str = id.empty() ? std::string("##image") : std::string(id);
    const std::string widget_key = "img:" + id_str;

    ImTextureRef tex_ref;
    int img_w = 0;
    int img_h = 0;
    int channels = 0;
    bool chw = false;
    const bool dims_ok = parse_ui_source_image_dims(req.source, /*scalar_only=*/false, &img_w, &img_h, &channels, &chw);
    const bool has_tex = dims_ok && ui.resolve_source_texture_ref(widget_key, req, &tex_ref, &img_w, &img_h);

    const float width = disp_w > 0.0f ? disp_w : static_cast<float>(img_w);
    const float height = disp_h > 0.0f ? disp_h : static_cast<float>(img_h);
    ImRect bounds;
    UiCanvasInput inp = image_button(ui, id_str, width, height, bounds);
    const std::string& resolved_space = req.key_space.empty() ? req.source.source_id : req.key_space;
    if (!resolved_space.empty())
        inp.space = resolved_space;

    if (img_w > 0 && img_h > 0 && (inp.hovered || inp.clicked.left)) {
        const int tx = texel(inp.x, bounds.GetWidth(), img_w);
        const int ty = texel(inp.y, bounds.GetHeight(), img_h);
        inp.tex_x = tx;
        inp.tex_y = ty;
        inp.texel_index = static_cast<std::int64_t>(ty) * img_w + tx;

        UiPickData pk = ui.build_source_texel_pick(req, id_str, img_w, img_h, channels, tx, ty);
        if (inp.hovered)
            inp.hover_pick = pk;
        if (inp.clicked.left && req.selectable)
            inp.pick = std::move(pk);
    }

    if (has_tex) {
        if (ImDrawList* dl = ImGui::GetWindowDrawList()) {
            ui.draw_source_texture_rect(dl, panel_min, panel_max, bounds.Min, bounds.Max, tex_ref, img_w, img_h, req.border);
            ui.draw_image_rect_highlights(
                dl, panel_min, panel_max, bounds.Min, bounds.Max,
                resolved_space, req.key, img_w, img_h, req.auto_highlight,
                inp.hover_pick, inp.pick);
        }
    }

    return inp;
}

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
    bool border) {
    if (!dl || !rgba_pixels || img_w <= 0 || img_h <= 0)
        return;
    if (clip_max.x <= clip_min.x || clip_max.y <= clip_min.y)
        return;
    const float disp_w = rmax.x - rmin.x;
    const float disp_h = rmax.y - rmin.y;
    if (disp_w <= 0.0f || disp_h <= 0.0f)
        return;

    const std::size_t total_pixels =
        static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h);
    dl->PushClipRect(clip_min, clip_max, true);
    if (total_pixels > kTextureUploadMinPixels && pool != nullptr) {
        if (ImTextureData* tex = pool->acquire(img_w, img_h, rgba_pixels)) {
            dl->AddImage(tex->GetTexRef(), rmin, rmax);
            if (border) {
                const ImU32 rule_col = rule ? rule : sternbild::col::rule;
                dl->AddRect(rmin, rmax, rule_col, 0.0f, 1.0f);
            }
            dl->PopClipRect();
            return;
        }
    }

    const float cw = disp_w / static_cast<float>(img_w);
    const float ch = disp_h / static_cast<float>(img_h);
    const bool allow_vtx_offset = (dl->Flags & ImDrawListFlags_AllowVtxOffset) != 0;

    for (int r = 0; r < img_h; ++r) {
        const float y0 = std::round(rmin.y + static_cast<float>(r) * ch);
        const float y1 = std::round(rmin.y + static_cast<float>(r + 1) * ch);
        if (y1 <= y0)
            continue;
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
                        static_cast<std::size_t>(dl->_VtxCurrentIdx) + 4u > kMaxImageVertices) {
                        c = img_w;
                        r = img_h;
                        break;
                    }
                }
                const float x0 = std::round(rmin.x + static_cast<float>(c) * cw);
                const float x1 = std::round(rmin.x + static_cast<float>(c_end) * cw);
                if (x1 > x0)
                    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), static_cast<ImU32>(col));
            }
            c = c_end;
        }
    }
    if (border) {
        const ImU32 rule_col = rule ? rule : sternbild::col::rule;
        dl->AddRect(rmin, rmax, rule_col, 0.0f, 1.0f);
    }
    dl->PopClipRect();
}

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
    const std::optional<UiPickData>& just_clicked) {
    if (!dl || !auto_highlight || space.empty())
        return;
    if (clip_max.x <= clip_min.x || clip_max.y <= clip_min.y)
        return;
    const float disp_w = rmax.x - rmin.x;
    const float disp_h = rmax.y - rmin.y;
    if (disp_w <= 0.0f || disp_h <= 0.0f)
        return;

    auto draw_box = [&](ImVec2 bmin, ImVec2 bmax, bool hov, bool sel) {
        ImU32 ring = 0;
        ImU32 halo = 0;
        ui.mark_highlight_colors(hov, sel, &ring, &halo);
        const float halo_pad = sel ? 2.5f : 1.5f;
        const float halo_w = sel ? 6.0f : 4.0f;
        const float ring_w = sel ? 2.6f : 1.8f;
        dl->AddRect(
            ImVec2(bmin.x - halo_pad, bmin.y - halo_pad),
            ImVec2(bmax.x + halo_pad, bmax.y + halo_pad),
            halo,
            0.0f,
            ImDrawFlags_None,
            halo_w);
        dl->AddRect(bmin, bmax, ring, 0.0f, ImDrawFlags_None, ring_w);
        if (sel) {
            dl->AddRect(
                ImVec2(bmin.x - 3.5f, bmin.y - 3.5f),
                ImVec2(bmax.x + 3.5f, bmax.y + 3.5f),
                sternbild::with_alpha(sternbild::col::parchment, 210),
                0.0f,
                ImDrawFlags_None,
                1.2f);
        }
    };

    if (single_key.has_value()) {
        const bool jh = just_hovered.has_value() && just_hovered->key == *single_key;
        const bool jc = just_clicked.has_value() && just_clicked->key == *single_key;
        dl->PushClipRect(clip_min, clip_max, true);
        ui.draw_key_highlight(dl, space, *single_key, jh, jc,
            [&](bool hovered, bool selected) { draw_box(rmin, rmax, hovered, selected); });
        dl->PopClipRect();
        return;
    }

    if (img_w <= 0 || img_h <= 0)
        return;
    const auto active_texels = highlighted_texels(key_spaces, space, img_w, img_h, just_hovered, just_clicked);
    if (active_texels.empty())
        return;

    const float cw = disp_w / static_cast<float>(img_w);
    const float ch = disp_h / static_cast<float>(img_h);
    dl->PushClipRect(clip_min, clip_max, true);
    for (const auto& [idx, flags] : active_texels) {
        const int tx = static_cast<int>(idx % img_w);
        const int ty = static_cast<int>(idx / img_w);
        const ImVec2 bmin(rmin.x + static_cast<float>(tx) * cw, rmin.y + static_cast<float>(ty) * ch);
        const ImVec2 bmax(rmin.x + static_cast<float>(tx + 1) * cw, rmin.y + static_cast<float>(ty + 1) * ch);
        draw_box(bmin, bmax, flags.first, flags.second);
    }
    dl->PopClipRect();
}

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
    const std::optional<UiPickData>& just_clicked) {
    if (!dl || !auto_highlight || space.empty())
        return;
    if (clip_max.x <= clip_min.x || clip_max.y <= clip_min.y)
        return;

    auto bilerp = [&](float u, float v) -> ImVec2 {
        const float top_x = p0.x + (p1.x - p0.x) * u;
        const float top_y = p0.y + (p1.y - p0.y) * u;
        const float bot_x = p3.x + (p2.x - p3.x) * u;
        const float bot_y = p3.y + (p2.y - p3.y) * u;
        return ImVec2(top_x + (bot_x - top_x) * v, top_y + (bot_y - top_y) * v);
    };
    auto draw_quad_hl = [&](ImVec2 q0, ImVec2 q1, ImVec2 q2, ImVec2 q3, bool hov, bool sel) {
        ImU32 ring = 0;
        ImU32 halo = 0;
        ui.mark_highlight_colors(hov, sel, &ring, &halo);
        dl->AddQuad(q0, q1, q2, q3, halo, sel ? 7.0f : 4.5f);
        dl->AddQuad(q0, q1, q2, q3, ring, sel ? 2.6f : 1.8f);
        if (sel) {
            dl->AddQuad(q0, q1, q2, q3, sternbild::with_alpha(sternbild::col::parchment, 200), 1.0f);
        }
    };

    if (single_key.has_value()) {
        const bool jh = just_hovered.has_value() && just_hovered->key == *single_key;
        const bool jc = just_clicked.has_value() && just_clicked->key == *single_key;
        bool is_hov = false;
        bool is_sel = false;
        ui.query_key_highlight(space, *single_key, jh, jc, &is_hov, &is_sel);
        if (is_hov || is_sel) {
            dl->PushClipRect(clip_min, clip_max, true);
            draw_quad_hl(p0, p1, p2, p3, is_hov, is_sel);
            dl->PopClipRect();
        }
        return;
    }

    if (img_w <= 0 || img_h <= 0)
        return;
    const auto active_texels = highlighted_texels(key_spaces, space, img_w, img_h, just_hovered, just_clicked);
    if (active_texels.empty())
        return;

    dl->PushClipRect(clip_min, clip_max, true);
    for (const auto& [idx, flags] : active_texels) {
        const int tx = static_cast<int>(idx % img_w);
        const int ty = static_cast<int>(idx / img_w);
        const float u0 = static_cast<float>(tx) / static_cast<float>(img_w);
        const float u1 = static_cast<float>(tx + 1) / static_cast<float>(img_w);
        const float v0 = static_cast<float>(ty) / static_cast<float>(img_h);
        const float v1 = static_cast<float>(ty + 1) / static_cast<float>(img_h);
        draw_quad_hl(bilerp(u0, v0), bilerp(u1, v0), bilerp(u1, v1), bilerp(u0, v1), flags.first, flags.second);
    }
    dl->PopClipRect();
}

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
    bool border) {
    if (!dl || img_w <= 0 || img_h <= 0)
        return;
    if (clip_max.x <= clip_min.x || clip_max.y <= clip_min.y)
        return;
    const float disp_w = rmax.x - rmin.x;
    const float disp_h = rmax.y - rmin.y;
    if (disp_w <= 0.0f || disp_h <= 0.0f)
        return;

    const float fb_scale =
        ImGui::GetIO().DisplayFramebufferScale.x > 0.0f ? ImGui::GetIO().DisplayFramebufferScale.x : 1.0f;
    const bool magnify =
        std::min(disp_w / static_cast<float>(img_w), disp_h / static_cast<float>(img_h)) * fb_scale >= 1.0f;
    const ImGuiPlatformIO& pio = ImGui::GetPlatformIO();

    dl->PushClipRect(clip_min, clip_max, true);
    if (magnify && pio.DrawCallback_SetSamplerNearest)
        dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    dl->AddImage(tex_ref, rmin, rmax);
    if (magnify && pio.DrawCallback_SetSamplerLinear)
        dl->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);
    if (border) {
        const ImU32 rule_col = rule ? rule : sternbild::col::rule;
        dl->AddRect(rmin, rmax, rule_col, 0.0f, 1.0f, ImDrawFlags_None);
    }
    dl->PopClipRect();
}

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
    bool border) {
    if (!dl || img_w <= 0 || img_h <= 0)
        return;
    if (clip_max.x <= clip_min.x || clip_max.y <= clip_min.y)
        return;
    const float edge_w = std::hypot(p1.x - p0.x, p1.y - p0.y);
    const float edge_h = std::hypot(p3.x - p0.x, p3.y - p0.y);
    const float fb_scale =
        ImGui::GetIO().DisplayFramebufferScale.x > 0.0f ? ImGui::GetIO().DisplayFramebufferScale.x : 1.0f;
    const bool magnify =
        std::min(edge_w / static_cast<float>(img_w), edge_h / static_cast<float>(img_h)) * fb_scale >= 1.0f;
    const ImGuiPlatformIO& pio = ImGui::GetPlatformIO();

    dl->PushClipRect(clip_min, clip_max, true);
    if (magnify && pio.DrawCallback_SetSamplerNearest)
        dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    dl->AddImageQuad(
        tex_ref,
        p0, p1, p2, p3,
        ImVec2(0.0f, 0.0f), ImVec2(1.0f, 0.0f), ImVec2(1.0f, 1.0f), ImVec2(0.0f, 1.0f));
    if (magnify && pio.DrawCallback_SetSamplerLinear)
        dl->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);
    if (border) {
        const ImU32 rule_col = rule ? rule : sternbild::col::rule;
        dl->AddQuad(p0, p1, p2, p3, rule_col, 1.0f);
    }
    dl->PopClipRect();
}

}  // namespace caliper_ui::images
