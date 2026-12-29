// Resolve key highlights and keep deferred mask changes with their frame.
#include "runtime/interface_engine/ui_imgui_key_marks.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_render_owner.h"
#include "runtime/interface_engine/ui_replay.h"

#include <utility>
#include <vector>

namespace caliper_ui {

ImGuiKeyMarks::ImGuiKeyMarks(UiSceneProvider* provider) : scene_provider_(provider) {}

void ImGuiKeyMarks::hover(const UiPickData& pick) {
    last_mark_pick_.hover_pick = pick;
}

void ImGuiKeyMarks::click(UiPickData pick) {
    last_mark_pick_.click_pick = std::move(pick);
}

void ImGuiKeyMarks::defer_commit() {
    defer_key_mask_commit = true;
}

void ImGuiKeyMarks::set_key_space_view(const std::map<std::string, UiKeySpaceSnapshot>* spaces) {
    key_spaces_ = spaces;
    if (scene_provider_)
        scene_provider_->set_key_spaces(spaces);
}

bool ImGuiKeyMarks::begin_key_mask_frame() {
    key_mask_frame_active_ = !scene_provider_ || scene_provider_->begin_key_mask_frame();
    return key_mask_frame_active_;
}

void ImGuiKeyMarks::finish_key_mask_frame(bool commit) {
    if (!key_mask_frame_active_ || (commit && defer_key_mask_commit)) return;
    if (scene_provider_) scene_provider_->finish_key_mask_frame(commit);
    key_mask_frame_active_ = false;
}

void ImGuiKeyMarks::commit_key_mask_frame() {
    defer_key_mask_commit = false;
    finish_key_mask_frame(true);
}

bool ImGuiKeyMarks::release_key_mask_frame() {
    defer_key_mask_commit = false;
    return std::exchange(key_mask_frame_active_, false);
}

std::uint64_t ImGuiKeyMarks::key_mask_readback_bytes() const {
    return scene_provider_ ? scene_provider_->key_mask_readback_bytes() : 0;
}

UiSourceMarkPick ImGuiKeyMarks::consume_last_mark_pick() {
    UiSourceMarkPick out = std::move(last_mark_pick_);
    last_mark_pick_ = UiSourceMarkPick{};
    return out;
}

std::shared_ptr<const caliper_pick::MaskSnapshot> ImGuiKeyMarks::key_mask_snapshot(std::string_view space) {
    return scene_provider_ ? scene_provider_->key_mask_snapshot(space) : nullptr;
}

void ImGuiKeyMarks::draw_key_highlight(
    ImDrawList* dl, std::string_view space, const UiPickKey& key, bool just_hovered, bool just_clicked,
    const std::function<void(bool, bool)>& emit) const {
    bool hovered = false, selected = false;
    query_key_highlight(space, key, just_hovered, just_clicked, &hovered, &selected);
    const auto number = key.as_int();
    if (!scene_provider_ || !dl || !number || *number < 0 || *number >= caliper_pick::kMaskKeysMax) {
        if (hovered || selected) emit(hovered, selected);
        return;
    }
    // Keep both outlines in the draw list. A later GPU gesture can change their colors
    // before ImGui submits the frame, without another script evaluation.
    const int first = dl->VtxBuffer.Size;
    emit(false, true);
    const int middle = dl->VtxBuffer.Size;
    emit(true, false);
    const int last = dl->VtxBuffer.Size;
    std::vector<ImU32> colors;
    colors.reserve(last - first);
    for (int i = first; i < last; ++i) colors.push_back(dl->VtxBuffer[i].col);
    const bool private_frame = UiPieceRenderOwner::context() != ImGui::GetCurrentContext();
    const auto live_vertices = private_frame
        ? UiPieceReplay::track_color_updates(dl) : std::weak_ptr<const void>{};
    auto update = [dl, first, middle, last, private_frame, live_vertices,
                   colors = std::move(colors)](bool hov, bool sel) {
        if ((private_frame && live_vertices.expired()) || dl->VtxBuffer.Size < last) return;
        for (int i = first; i < last; ++i) {
            const bool visible = i < middle ? sel : hov && !sel;
            dl->VtxBuffer[i].col = visible ? colors[i - first] : colors[i - first] & ~IM_COL32_A_MASK;
        }
    };
    update(hovered, selected);
    scene_provider_->track_key_highlight(space, key, std::move(update));
}

void ImGuiKeyMarks::query_key_highlight(
    std::string_view space,
    const UiPickKey& key,
    bool just_hovered,
    bool just_clicked,
    bool* hovered_out,
    bool* selected_out) const {
    bool is_hov = just_hovered;
    bool is_sel = just_clicked;
    if (key_spaces_ && !space.empty() && !key.empty()) {
        const auto it = key_spaces_->find(std::string(space));
        if (it != key_spaces_->end()) {
            if (it->second.is_key_hovered(key))
                is_hov = true;
            if (it->second.is_key_selected(key))
                is_sel = true;
        }
    }
    if (scene_provider_) {
        if (const auto mask = scene_provider_->key_mask_snapshot(space); mask && mask->version) {
            if (const auto value = key.as_int(); value && *value >= 0 && *value < caliper_pick::kMaskKeysMax) {
                is_hov = just_hovered || mask->hovered == std::uint32_t(*value);
                is_sel = just_clicked || mask->selected(std::uint32_t(*value));
            }
        }
    }
    if (hovered_out) *hovered_out = is_hov;
    if (selected_out) *selected_out = is_sel;
}

}  // namespace caliper_ui
