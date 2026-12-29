// Match the recorded vertex spans against the final draw commands.
#include "runtime/interface_engine/ui_piece_body.h"

#include <algorithm>
#include <utility>

namespace caliper_ui {
namespace {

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

}  // namespace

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

}  // namespace caliper_ui
