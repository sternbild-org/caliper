// Each field uses its ImGui ID to retain the draft across frames.
#include "app/builder/builder_fields.h"

#include "app/builder/builder_controls.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"

#include <algorithm>
#include <cmath>

namespace caliper_host {

using builder_controls::extent;
using builder_controls::v2;

namespace {

int grow(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* s = static_cast<std::string*>(data->UserData);
        s->resize((size_t)data->BufTextLen);
        data->Buf = s->data();
    }
    return 0;
}

}  // namespace

// A ruled text field: no box, a 1 px rule under the text, parchment while
// it is edited. Its buffer follows `current` while it is not edited.
Field BuilderFields::text_field(const BlueprintLook& L, const std::string& name, const std::string& id, const ImRect& r,
                                const std::string& current, const std::string& hint, bool mono, bool multiline,
                                ImGuiInputTextFlags extra) {
    Field out;
    ImFont* font = mono ? L.mono : L.ui;
    const float size = mono ? L.mono_size : L.ui_size;
    const ImGuiID gid = ImGui::GetID(id.c_str());
    std::string& buf = buffers_[id];
    const bool was_active = ImGui::GetActiveID() == gid;
    if (!was_active) buf = current;
    if (buf.capacity() < 32) buf.reserve(32);
    const float th = extent(font, size, "Ag").y;
    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, 0);
    ImGui::PushStyleColor(ImGuiCol_Text, L.text);
    // A placeholder (an unset value, or the data's extent for an unset
    // range) is dimmer than any value, so it never reads as one.
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, sternbild::with_alpha(L.faint, 110));
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, sternbild::with_alpha(L.accent, 90));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, v2(0.0f, 1.0f));
    ImGui::PushFont(font, size);
    bool changed = false;
    if (multiline) {
        ImGui::SetCursorScreenPos(r.Min);
        changed = caliper_ui::ControlPress::item(name, id.c_str(), [&](auto label) {
            return ImGui::InputTextMultiline(label, buf.data(), buf.capacity() + 1, r.GetSize(),
                                              ImGuiInputTextFlags_CallbackResize | extra, grow, &buf);
        });
    } else {
        ImGui::SetCursorScreenPos(v2(r.Min.x, std::round(r.Min.y + (r.GetHeight() - th) * 0.5f) - 1.0f));
        ImGui::PushItemWidth(std::max(1.0f, r.GetWidth()));
        changed = caliper_ui::ControlPress::item(name, id.c_str(), [&](auto label) {
            return ImGui::InputTextWithHint(label, hint.c_str(), buf.data(), buf.capacity() + 1,
                                            ImGuiInputTextFlags_CallbackResize | extra, grow, &buf);
        });
        ImGui::PopItemWidth();
    }
    out.activated = ImGui::IsItemActivated();
    out.deactivated = ImGui::IsItemDeactivated();
    out.active = ImGui::IsItemActive();
    out.entered = out.deactivated && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(6);
    if (!multiline) {
        const float y = std::floor(r.Max.y) - 1.0f;
        sternbild::rule_h(ImGui::GetWindowDrawList(), std::floor(r.Min.x), std::floor(r.Max.x), y,
                          out.active ? L.text : L.rule);
    }
    out.changed = changed;
    out.value = buf;
    return out;
}

}  // namespace caliper_host
