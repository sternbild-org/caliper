// Track key highlights and mark picks for one piece on its draw thread.
// The frame supplies the provider. Without a provider the draw uses local picks.
#pragma once

#include "runtime/interface_engine/pick_mask.h"
#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_pick_value.h"

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace caliper_ui {

class UiSceneProvider;

// The piece thread owns each mask transaction and the picks of the last mark.
// The scene provider and key spaces belong to the frame and outlive the draw.
class ImGuiKeyMarks {
public:
    explicit ImGuiKeyMarks(UiSceneProvider* provider);
    void hover(const UiPickData& pick);
    void click(UiPickData pick);
    const std::map<std::string, UiKeySpaceSnapshot>* spaces() const { return key_spaces_; }
    void set_key_space_view(const std::map<std::string, UiKeySpaceSnapshot>* spaces);
    std::shared_ptr<const caliper_pick::MaskSnapshot> key_mask_snapshot(std::string_view space);
    bool begin_key_mask_frame();
    void defer_commit();
    void commit_key_mask_frame();
    bool release_key_mask_frame();
    void finish_key_mask_frame(bool commit);
    std::uint64_t key_mask_readback_bytes() const;
    UiSourceMarkPick consume_last_mark_pick();
    void draw_key_highlight(ImDrawList* dl, std::string_view space, const UiPickKey& key,
                            bool just_hovered, bool just_clicked,
                            const std::function<void(bool, bool)>& emit) const;
    void query_key_highlight(
        std::string_view space,
        const UiPickKey& key,
        bool just_hovered,
        bool just_clicked,
        bool* hovered_out,
        bool* selected_out) const;

private:
    UiSceneProvider* scene_provider_;
    const std::map<std::string, UiKeySpaceSnapshot>* key_spaces_ = nullptr;
    UiSourceMarkPick last_mark_pick_;
    bool key_mask_frame_active_ = false;
    bool defer_key_mask_commit = false;
};

}  // namespace caliper_ui
