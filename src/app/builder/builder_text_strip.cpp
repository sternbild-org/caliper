// The draft and the read-only text share the same gutter and header.
#include "app/builder/builder_text_strip.h"

#include "app/builder/builder_controls.h"
#include "runtime/ui/control_press.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <utility>
#include <vector>

namespace caliper_host {

namespace blueprint = caliper_builder::blueprint;
using builder_controls::button_at;
using builder_controls::button_width;
using builder_controls::extent;
using builder_controls::header_strip;
using builder_controls::put;
using builder_controls::sr;
using builder_controls::v2;

// ---- the blueprint text --------------------------------------------------------------------------

void BuilderTextStrip::draw(const BlueprintRect& rect, const Actions& actions) const {
    const BlueprintLook& L = look;
    const auto item = [&](const std::string& key, const ImRect& bounds) -> const std::string& {
        return items.put(key, sr(bounds));
    };
    const float s = L.text_scale;
    ImGui::SetCursorScreenPos(v2(rect.x, rect.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, v2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, v2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, L.deep);
    if (ImGui::BeginChild("##builder.text", v2(rect.w, rect.h), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImRect head(v2(rect.x, rect.y), v2(rect.right(), rect.y + metrics.header));
        std::string sub;
        if (open) sub = open->path.value_or("unsaved");
        if (draft.editing() && !draft.diagnostics().empty())
            sub = std::to_string(draft.diagnostics().size()) + (draft.diagnostics().size() == 1 ? " error" : " errors");
        header_strip(L, dl, head, "Blueprint text", sub);
        {
            const std::string label = draft.editing() ? "Done" : "Edit";
            const float w = button_width(L, label), h = std::round(metrics.header - 6.0f * s);
            const ImRect b(v2(head.Max.x - std::round(6.0f * s) - w, head.Min.y + std::round(3.0f * s)),
                           v2(head.Max.x - std::round(6.0f * s), head.Min.y + std::round(3.0f * s) + h));
            if (caliper_ui::pressed(item("text:edit", b),
                    button_at(L, "##text.edit", b, label, open.has_value(), draft.editing(), draft.editing() ? "Esc" : nullptr), open.has_value())) actions.set_editing(!draft.editing());
        }
        const float gutter = std::round(extent(L.mono, L.mono_size, "000").x + 18.0f * s);
        const ImRect body(v2(rect.x, head.Max.y), v2(rect.right(), rect.bottom()));
        const float line_h = std::round(extent(L.mono, L.mono_size, "Ag").y + 2.0f * s);
        item("text:body", body);
        float scroll_y = 0.0f;
        const float top_pad = std::round(4.0f * s);
        if (draft.editing()) {
            // The draft in an editor; the gutter's numbers follow its scroll.
            const ImRect ed(v2(body.Min.x + gutter, body.Min.y + top_pad), v2(body.Max.x - std::round(4.0f * s), body.Max.y));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, v2(0.0f, 0.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, v2(0.0f, 2.0f * s));
            const Field f = fields.text_field(L, "text:body", "##text.draft", ed, draft.text(), "", true, true);
            ImGui::PopStyleVar(2);
            if (f.activated) actions.begin_edit();
            if (f.changed) actions.set_draft(f.value);
            if (f.deactivated) actions.end_edit();
            // The editor's own window, for its scroll.
            const ImGuiID id = ImGui::GetID("##text.draft");
            char name[512];
            std::snprintf(name, sizeof name, "%s/%s_%08X", ImGui::GetCurrentWindow()->Name, "##text.draft", id);
            if (ImGuiWindow* w = ImGui::FindWindowByName(name)) scroll_y = w->Scroll.y;
            const float eh = ImGui::GetFontSize();
            (void)eh;
            const float lh = extent(L.mono, L.mono_size, "Ag").y + 2.0f * s;
            ImGui::PushClipRect(body.Min, body.Max, true);
            int lines = 1;
            for (char c : draft.text())
                if (c == '\n') ++lines;
            // set_draft replaces the diagnostics. Only borrow the first error
            // on each numbered line after the field processes the edit.
            std::map<int, const blueprint::Diagnostic*> marks;
            for (const auto& diagnostic : draft.diagnostics())
                if (diagnostic.line > 0) marks.try_emplace(diagnostic.line, &diagnostic);
            for (int i = 0; i < lines; ++i) {
                const float y = ed.Min.y + (float)i * lh - scroll_y;
                if (y + lh < body.Min.y || y > body.Max.y) continue;
                const auto mk = marks.find(i + 1);
                char num[16];
                std::snprintf(num, sizeof num, "%d", i + 1);
                const float nw = extent(L.mono, L.mono_size, num).x;
                if (mk != marks.end()) {
                    dl->AddRectFilled(v2(body.Min.x, y), v2(body.Min.x + gutter - std::round(6.0f * s), y + lh), L.plate_hover);
                    dl->AddRectFilled(v2(body.Min.x, y), v2(body.Min.x + 2.0f, y + lh), L.text);
                    if (ImGui::IsMouseHoveringRect(v2(body.Min.x, y), v2(body.Max.x, y + lh)))
                        ImGui::SetTooltip("%s  %s", mk->second->code.c_str(), mk->second->message.c_str());
                    // The code at the line's right end.
                    const ImVec2 cs = extent(L.mono, L.mono_size, mk->second->code);
                    put(dl, L.mono, L.mono_size, v2(body.Max.x - std::round(12.0f * s) - cs.x, y), L.secondary, mk->second->code);
                }
                put(dl, L.mono, L.mono_size, v2(body.Min.x + gutter - std::round(12.0f * s) - nw, y),
                     mk != marks.end() ? L.text : L.faint, num);
            }
            ImGui::PopClipRect();
        } else {
            // The open blueprint's canonical text, read-only, scrolling.
            ImGui::SetCursorScreenPos(body.Min);
            if (ImGui::BeginChild("##text.view", body.GetSize(), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground)) {
                ImDrawList* vdl = ImGui::GetWindowDrawList();
                const std::string& t = actions.text();
                std::vector<std::pair<size_t, size_t>> lines;
                size_t at = 0;
                while (at <= t.size()) {
                    size_t end = t.find('\n', at);
                    if (end == std::string::npos) end = t.size();
                    if (at == t.size() && end == t.size() && !lines.empty()) break;
                    lines.emplace_back(at, end);
                    at = end + 1;
                }
                ImGui::Dummy(v2(1.0f, top_pad));
                ImGuiListClipper clip;
                clip.Begin((int)lines.size(), line_h);
                while (clip.Step()) {
                    for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                        const ImVec2 p = ImGui::GetCursorScreenPos();
                        char num[16];
                        std::snprintf(num, sizeof num, "%d", i + 1);
                        const float nw = extent(L.mono, L.mono_size, num).x;
                        put(vdl, L.mono, L.mono_size, v2(p.x + gutter - std::round(12.0f * s) - nw, p.y), L.faint, num);
                        const std::string line = t.substr(lines[(size_t)i].first, lines[(size_t)i].second - lines[(size_t)i].first);
                        // Keys in secondary, values in parchment, table heads in parchment.
                        const size_t eq = line.find(" = ");
                        const float x = p.x + gutter;
                        if (!line.empty() && line.find_first_not_of(' ') != std::string::npos &&
                            line[line.find_first_not_of(' ')] == '[') {
                            put(vdl, L.mono, L.mono_size, v2(x, p.y), L.text, line);
                        } else if (eq != std::string::npos) {
                            const std::string k = line.substr(0, eq + 3);
                            put(vdl, L.mono, L.mono_size, v2(x, p.y), L.secondary, k);
                            put(vdl, L.mono, L.mono_size, v2(x + extent(L.mono, L.mono_size, k).x, p.y), L.text, line.substr(eq + 3));
                        } else {
                            put(vdl, L.mono, L.mono_size, v2(x, p.y), L.text, line);
                        }
                        ImGui::Dummy(v2(std::max(1.0f, gutter + extent(L.mono, L.mono_size, line).x), line_h));
                    }
                }
                // The last change comes into view: a line below the view ends
                // it with two lines after, one above starts it.
                if (draft.follow_line() >= 0) {
                    const float y = top_pad + (float)draft.follow_line() * line_h;
                    const float top = ImGui::GetScrollY(), view = ImGui::GetWindowHeight();
                    if (y < top) ImGui::SetScrollY(std::max(0.0f, y - line_h));
                    else if (y + line_h > top + view) ImGui::SetScrollY(y + 3.0f * line_h - view);
                    actions.finish_scroll();
                }
            }
            ImGui::EndChild();
        }
        dl->AddRectFilled(v2(body.Min.x + gutter - std::round(6.0f * s), body.Min.y), v2(body.Min.x + gutter - std::round(5.0f * s), body.Max.y),
                          L.rule_faint);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

}  // namespace caliper_host
