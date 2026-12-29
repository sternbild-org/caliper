#pragma once
// The text that a frame drew inside a rectangle. It comes from the draw data: each textured quad gives the glyph of the font
// atlas that it shows. No GPU device and no image take part.
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace blueprint_test {

namespace detail {

inline void append_utf8_cp(std::string& out, unsigned int cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

}  // namespace detail

// The lines of text in `region`, from top to bottom. A gap of a space between two glyphs gives a space.
inline std::string extract_text_in_rect(const ImDrawData* dd, const ImRect& region, const caliper_host::BlueprintLook& look) {
    if (!dd) return {};
    ImFont* fallback_font = ImGui::GetFont() ? ImGui::GetFont() : ImGui::GetDefaultFont();
    ImFont* ui_font = look.ui ? look.ui : fallback_font;
    ImFont* mono_font = look.mono ? look.mono : ui_font;
    std::vector<std::pair<ImFontBaked*, float>> bakes;
    auto add_bake = [&](ImFont* font, float size) {
        if (!font || size <= 0.0f) return;
        ImFontBaked* baked = font->GetFontBaked(size);
        if (!baked) return;
        for (const auto& entry : bakes)
            if (entry.first == baked) return;
        bakes.emplace_back(baked, size);
    };
    add_bake(ui_font, look.ui_size);
    add_bake(ui_font, look.small_size);
    add_bake(mono_font, look.mono_size);
    add_bake(mono_font, std::max(10.0f, look.mono_size - 1.0f));
    if (ImGui::GetFontSize() > 0.0f) add_bake(fallback_font, ImGui::GetFontSize());

    struct RenderedGlyph {
        unsigned int codepoint = 0;
        float y_origin = 0.0f;
        float pen_x_start = 0.0f;
        float pen_x_end = 0.0f;
        float space_advance = 0.0f;
    };
    std::vector<RenderedGlyph> glyphs;
    for (const ImDrawList* list : dd->CmdLists) {
        if (!list) continue;
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            if (cmd.UserCallback != nullptr || cmd.ElemCount < 6) continue;
            const ImDrawVert* vtx = list->VtxBuffer.Data + cmd.VtxOffset;
            const unsigned int max_vtx =
                static_cast<unsigned int>(list->VtxBuffer.Size) > cmd.VtxOffset
                    ? static_cast<unsigned int>(list->VtxBuffer.Size) - cmd.VtxOffset
                    : 0u;
            const unsigned int end = cmd.IdxOffset + cmd.ElemCount;
            for (unsigned int i = cmd.IdxOffset; i + 5 < end;) {
                const ImDrawIdx* idx = list->IdxBuffer.Data + i;
                if (idx[0] != idx[3] || idx[2] != idx[4]) {
                    i += 3;
                    continue;
                }
                i += 6;
                if (idx[0] >= max_vtx || idx[1] >= max_vtx || idx[2] >= max_vtx || idx[5] >= max_vtx)
                    continue;
                const ImDrawVert& v0 = vtx[idx[0]];
                const ImDrawVert& v1 = vtx[idx[1]];
                const ImDrawVert& v2 = vtx[idx[2]];
                const ImDrawVert& v3 = vtx[idx[5]];
                const float u0 = v0.uv.x;
                const float v0_uv = v0.uv.y;
                const float u1 = v2.uv.x;
                const float v1_uv = v2.uv.y;
                if (!(u1 > u0) || !(v1_uv > v0_uv)) continue;
                if ((u1 - u0) > 0.9f && (v1_uv - v0_uv) > 0.9f) continue;
                if (std::fabs(v0.uv.x - v3.uv.x) > 1e-5f || std::fabs(v1.uv.x - v2.uv.x) > 1e-5f ||
                    std::fabs(v0.uv.y - v1.uv.y) > 1e-5f || std::fabs(v2.uv.y - v3.uv.y) > 1e-5f)
                    continue;
                const float cx = 0.5f * (v0.pos.x + v2.pos.x);
                const float cy = 0.5f * (v0.pos.y + v2.pos.y);
                if (!region.Contains(ImVec2(cx, cy))) continue;
                if (cx < cmd.ClipRect.x || cx > cmd.ClipRect.z || cy < cmd.ClipRect.y || cy > cmd.ClipRect.w)
                    continue;
                bool matched = false;
                for (const auto& entry : bakes) {
                    ImFontBaked* baked = entry.first;
                    const float bake_size = entry.second;
                    for (int gi = 0; gi < baked->Glyphs.Size; ++gi) {
                        const ImFontGlyph& g = baked->Glyphs[gi];
                        if (!g.Visible || !(g.U1 > g.U0) || !(g.V1 > g.V0)) continue;
                        if (u0 >= g.U0 - 1e-5f && u1 <= g.U1 + 1e-5f &&
                            v0_uv >= g.V0 - 1e-5f && v1_uv <= g.V1 + 1e-5f) {
                            const float scale = bake_size / baked->Size;
                            const float dx_clip = ((u0 - g.U0) / (g.U1 - g.U0)) * (g.X1 - g.X0) * scale;
                            const float dy_clip = ((v0_uv - g.V0) / (g.V1 - g.V0)) * (g.Y1 - g.Y0) * scale;
                            const float pen_x = (v0.pos.x - dx_clip) - g.X0 * scale;
                            glyphs.push_back(RenderedGlyph{
                                g.Codepoint,
                                (v0.pos.y - dy_clip) - g.Y0 * scale,
                                pen_x,
                                pen_x + g.AdvanceX * scale,
                                baked->GetCharAdvance(' ') * scale,
                            });
                            matched = true;
                            break;
                        }
                    }
                    if (matched) break;
                }
            }
        }
    }
    if (glyphs.empty()) return {};
    std::sort(glyphs.begin(), glyphs.end(), [](const RenderedGlyph& a, const RenderedGlyph& b) {
        if (std::fabs(a.y_origin - b.y_origin) > 2.0f) return a.y_origin < b.y_origin;
        return a.pen_x_start < b.pen_x_start;
    });
    struct Bucket {
        float y_origin = 0.0f;
        std::vector<RenderedGlyph> items;
    };
    std::vector<Bucket> buckets;
    for (const RenderedGlyph& g : glyphs) {
        if (buckets.empty() || std::fabs(g.y_origin - buckets.back().y_origin) > 2.0f) {
            buckets.push_back(Bucket{g.y_origin, {g}});
        } else {
            buckets.back().items.push_back(g);
        }
    }
    std::string out;
    for (Bucket& b : buckets) {
        std::sort(b.items.begin(), b.items.end(),
                  [](const RenderedGlyph& a, const RenderedGlyph& c) { return a.pen_x_start < c.pen_x_start; });
        if (!out.empty()) out.push_back('\n');
        const RenderedGlyph* prev = nullptr;
        for (const RenderedGlyph& cur : b.items) {
            if (prev && cur.codepoint == prev->codepoint && std::fabs(cur.pen_x_start - prev->pen_x_start) < 1.0f)
                continue;
            if (prev && cur.space_advance > 0.0f && (cur.pen_x_start - prev->pen_x_end) >= 0.4f * cur.space_advance)
                out.push_back(' ');
            detail::append_utf8_cp(out, cur.codepoint);
            prev = &cur;
        }
    }
    return out;
}

}  // namespace blueprint_test
