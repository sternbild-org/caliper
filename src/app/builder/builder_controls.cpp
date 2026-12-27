// The controls use the fonts and colors of the blueprint on the current ImGui draw list.
#include "app/builder/builder_controls.h"

#include "runtime/ui/sternbild_theme.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace caliper_host::builder_controls {

namespace {

std::string upper(std::string s) {
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    return s;
}

}  // namespace

ImVec2 v2(float x, float y) { return ImVec2(x, y); }
ImRect rr(const BlueprintRect& r) { return ImRect(v2(r.x, r.y), v2(r.right(), r.bottom())); }
BlueprintRect sr(const ImRect& r) { return {r.Min.x, r.Min.y, r.GetWidth(), r.GetHeight()}; }

ImVec2 extent(ImFont* f, float size, const std::string& s) {
    if (!f) f = ImGui::GetFont();
    return f->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str(), s.c_str() + s.size());
}

std::string fit(ImFont* f, float size, const std::string& s, float w) {
    if (extent(f, size, s).x <= w) return s;
    const std::string dots = "\xE2\x80\xA6";
    if (extent(f, size, dots).x > w) return {};
    std::string t = s;
    while (!t.empty()) {
        t.pop_back();
        while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80) t.pop_back();
        if (extent(f, size, t + dots).x <= w) return t + dots;
    }
    return dots;
}

void put(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 c, const std::string& s) {
    if (s.empty()) return;
    dl->AddText(f ? f : ImGui::GetFont(), size, v2(std::round(p.x), std::round(p.y)), c, s.c_str(), s.c_str() + s.size());
}

// A section's header strip: the title in tracked capitals on the plate, a
// subtitle in secondary, closed by a rule.
void header_strip(const BlueprintLook& L, ImDrawList* dl, const ImRect& r, const std::string& title,
                  const std::string& subtitle) {
    dl->AddRectFilled(r.Min, r.Max, L.plate);
    dl->AddRectFilled(v2(r.Min.x, r.Max.y - 1.0f), r.Max, L.rule);
    const float tracking = std::round(L.small_size * 0.08f);
    const float th = extent(L.ui, L.small_size, "Ag").y;
    const float pad = std::round(8.0f * L.text_scale);
    const std::string t = upper(title);
    sternbild::text_tracked(dl, L.ui, L.small_size, v2(r.Min.x + pad, std::round(r.Min.y + (r.GetHeight() - th) * 0.5f)),
                            L.text, t.c_str(), tracking);
    if (!subtitle.empty()) {
        const float x = r.Min.x + pad + sternbild::text_tracked_width(L.ui, L.small_size, t.c_str(), tracking) +
                        std::round(10.0f * L.text_scale);
        put(dl, L.ui, L.small_size, v2(x, r.Min.y + (r.GetHeight() - th) * 0.5f), L.secondary,
             fit(L.ui, L.small_size, subtitle, r.Max.x - x - pad));
    }
}

// A label in tracked capitals, for the groups of a list and the sections
// of Properties.
void caps(const BlueprintLook& L, ImDrawList* dl, ImVec2 p, ImU32 c, const std::string& s) {
    const std::string t = upper(s);
    sternbild::text_tracked(dl, L.ui, L.small_size, v2(std::round(p.x), std::round(p.y)), c, t.c_str(),
                            std::round(L.small_size * 0.08f));
}

// An outlined button at a fixed rectangle. The on state uses a bronze outline.
bool button_at(const BlueprintLook& L, const char* id, const ImRect& r, const std::string& label,
               bool enabled, bool on, const char* shortcut, const char* detail) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(r.Min);
    const bool clicked = ImGui::InvisibleButton(id, v2(std::max(1.0f, r.GetWidth()), std::max(1.0f, r.GetHeight())));
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImU32 outline = on ? L.accent : enabled ? L.rule : L.rule_faint, fill = 0;
    ImU32 ink = enabled ? L.text : L.faint;
    if (enabled && held && hovered) {
        fill = L.text;
        ink = L.deep;
    } else if (enabled && hovered) {
        fill = L.plate_hover;
    }
    if (fill) dl->AddRectFilled(r.Min, r.Max, fill);
    dl->AddRect(r.Min, r.Max, outline, 0.0f, 0, 1.0f);
    const float h = extent(L.ui, L.ui_size, "Ag").y;
    put(dl, L.ui, L.ui_size, v2(r.Min.x + std::round(7.0f * L.text_scale), r.Min.y + (r.GetHeight() - h) * 0.5f),
        ink, label);
    sternbild::item_help(enabled ? shortcut : nullptr, detail);
    return clicked && enabled;
}

float button_width(const BlueprintLook& L, const std::string& label) {
    return std::round(2.0f * std::round(7.0f * L.text_scale) + extent(L.ui, L.ui_size, label).x);
}

// A flag: a square of the text's height, filled while on.
bool flag_box(const BlueprintLook& L, const char* id, const ImRect& r, bool on) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float side = std::round(11.0f * L.text_scale);
    const ImVec2 a(std::round(r.Min.x), std::round(r.Min.y + (r.GetHeight() - side) * 0.5f));
    const ImRect box(a, v2(a.x + side, a.y + side));
    ImGui::SetCursorScreenPos(v2(r.Min.x, r.Min.y));
    const bool clicked = ImGui::InvisibleButton(id, v2(std::max(1.0f, side + std::round(6.0f * L.text_scale)), r.GetHeight()));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) dl->AddRectFilled(box.Min, box.Max, L.plate_hover);
    dl->AddRect(box.Min, box.Max, hovered ? L.text : L.secondary, 0.0f, 0, 1.0f);
    if (on) {
        const float in = std::round(3.0f * L.text_scale);
        dl->AddRectFilled(v2(box.Min.x + in, box.Min.y + in), v2(box.Max.x - in, box.Max.y - in), L.text);
    }
    return clicked;
}

}  // namespace caliper_host::builder_controls
