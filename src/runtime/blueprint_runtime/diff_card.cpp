// diff_card.cpp: the compact diff of a change to a blueprint and its drawing
// (diff_card.h), shared by the inline surface and the approval cards.
#include "runtime/blueprint_runtime/diff_card.h"

#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/ui/sternbild_theme.h"

#include <core/blueprint/format.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace caliper_host {

// ---- text -------------------------------------------------------------------------------

ImVec2 card_text_extent(ImFont* f, float size, const std::string& s) {
    if (!f) f = ImGui::GetFont();
    return f->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str(), s.c_str() + s.size());
}

std::string card_fit_text(ImFont* f, float size, const std::string& s, float w) {
    if (card_text_extent(f, size, s).x <= w) return s;
    static const std::string kDots = "\xE2\x80\xA6";
    if (card_text_extent(f, size, kDots).x > w) return {};
    size_t n = s.size();
    while (n > 0) {
        --n;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
        const std::string t = s.substr(0, n) + kDots;
        if (card_text_extent(f, size, t).x <= w) return t;
    }
    return kDots;
}

void card_draw_text(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 c, const std::string& s) {
    dl->AddText(f ? f : ImGui::GetFont(), size, ImVec2(std::round(p.x), std::round(p.y)), c, s.c_str(),
                s.c_str() + s.size());
}

// ---- drawing ----------------------------------------------------------------------------

void draw_compact_diff(ImDrawList* dl, const BlueprintLook& L, const ImRect& d, const std::vector<WidgetDiffLine>& lines,
                       int shown, bool folded) {
    const float s = L.text_scale;
    const int rows = shown + (folded ? 1 : 0);
    if (rows <= 0 || d.GetWidth() <= 0.0f || d.GetHeight() <= 0.0f) return;
    const float lh = d.GetHeight() / (float)rows;
    const float mono_h = card_text_extent(L.mono, L.mono_size, "Ag").y;
    // The key, the old value struck through in faint, the arrow, the new
    // value in parchment.
    float key_w = 0.0f;
    for (int i = 0; i < shown && i < (int)lines.size(); ++i)
        key_w = std::max(key_w, card_text_extent(L.mono, L.mono_size, lines[(size_t)i].key).x);
    key_w = std::min(key_w, d.GetWidth() * 0.4f) + std::round(16.0f * s);
    for (int i = 0; i < shown && i < (int)lines.size(); ++i) {
        const WidgetDiffLine& line = lines[(size_t)i];
        const float y = d.Min.y + lh * (float)i, ty = y + (lh - mono_h) * 0.5f;
        float x = d.Min.x;
        card_draw_text(dl, L.mono, L.mono_size, ImVec2(x, ty), L.secondary,
                       card_fit_text(L.mono, L.mono_size, line.key, key_w - 8.0f * s));
        x += key_w;
        const std::string arrow = "\xE2\x86\x92";   // →
        // A whole panel or source added or removed ("panel rows"), or the
        // layout changed: a word for what happened, no values.
        auto ends_with_id = [&](const std::string& id) {
            return !id.empty() && line.key.size() > id.size() + 1 &&
                   line.key.compare(line.key.size() - id.size() - 1, std::string::npos, " " + id) == 0;
        };
        if ((line.kind == WidgetDiffLine::Kind::added && ends_with_id(line.after)) ||
            (line.kind == WidgetDiffLine::Kind::removed && ends_with_id(line.before)) ||
            (line.kind == WidgetDiffLine::Kind::changed && line.before.empty() && line.after.empty())) {
            const char* word = line.kind == WidgetDiffLine::Kind::added   ? "added"
                               : line.kind == WidgetDiffLine::Kind::removed ? "removed"
                                                                            : "changed";
            card_draw_text(dl, L.mono, L.mono_size, ImVec2(x, ty),
                           line.kind == WidgetDiffLine::Kind::added ? L.text : L.faint, word);
            continue;
        }
        if (line.kind != WidgetDiffLine::Kind::added && !line.before.empty()) {
            const std::string b = card_fit_text(L.mono, L.mono_size, line.before, (d.Max.x - x) * 0.45f);
            const float bw = card_text_extent(L.mono, L.mono_size, b).x;
            card_draw_text(dl, L.mono, L.mono_size, ImVec2(x, ty), L.faint, b);
            dl->AddRectFilled(ImVec2(x, std::round(ty + mono_h * 0.55f)),
                              ImVec2(x + bw, std::round(ty + mono_h * 0.55f) + 1.0f), L.faint);
            x += bw + std::round(10.0f * s);
        }
        if (line.kind == WidgetDiffLine::Kind::changed && line.before.empty() && line.after.empty()) continue;
        card_draw_text(dl, L.mono, L.mono_size, ImVec2(x, ty), L.faint, arrow);
        x += card_text_extent(L.mono, L.mono_size, arrow).x + std::round(10.0f * s);
        if (line.kind == WidgetDiffLine::Kind::removed)
            card_draw_text(dl, L.mono, L.mono_size, ImVec2(x, ty), L.faint, "unset");
        else
            card_draw_text(dl, L.mono, L.mono_size, ImVec2(x, ty), L.text,
                           card_fit_text(L.mono, L.mono_size, line.after, d.Max.x - x));
    }
    if (folded) {
        const int rest = (int)lines.size() - shown;
        const float y = d.Min.y + lh * (float)shown;
        card_draw_text(dl, L.mono, L.mono_size, ImVec2(d.Min.x, y + (lh - mono_h) * 0.5f), L.faint,
                       "+" + std::to_string(rest));
    }
}

void draw_unified_diff(const BlueprintLook& L, const std::string& diff, float lh) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float mono_h = card_text_extent(L.mono, L.mono_size, "Ag").y;
    const float x = ImGui::GetCursorScreenPos().x;
    size_t start = 0;
    while (start < diff.size()) {
        const size_t end = diff.find('\n', start);
        const std::string line = diff.substr(start, end == std::string::npos ? std::string::npos : end - start);
        start = end == std::string::npos ? diff.size() : end + 1;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool added = !line.empty() && line[0] == '+' && line.rfind("+++", 0) != 0;
        const bool removed = !line.empty() && line[0] == '-' && line.rfind("---", 0) != 0;
        const ImU32 c = added ? L.text : removed ? L.faint : sternbild::with_alpha(L.faint, 150);
        card_draw_text(dl, L.mono, L.mono_size, ImVec2(x, p.y + (lh - mono_h) * 0.5f), c, line);
        if (removed) {
            const float lw = card_text_extent(L.mono, L.mono_size, line).x;
            dl->AddRectFilled(ImVec2(x + card_text_extent(L.mono, L.mono_size, "-").x, std::round(p.y + lh * 0.5f)),
                              ImVec2(x + lw, std::round(p.y + lh * 0.5f) + 1.0f), L.faint);
        }
        ImGui::Dummy(ImVec2(1.0f, lh));
    }
}

}  // namespace caliper_host
