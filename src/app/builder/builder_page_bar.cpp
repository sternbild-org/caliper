// The compact bar puts the controls after Build in the More menu.
#include "app/builder/builder_page_bar.h"

#include "app/builder/builder_controls.h"
#include "app/builder/builder_items.h"
#include "app/platform/shortcuts.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <vector>

namespace caliper_host {

namespace builder_page_bar {

namespace {

using shortcuts::chord;

// Keep the same button gap in the width calculation and the draw.
constexpr float kBarGap = 6.0f;

}  // namespace

float compact_width() {
    return sternbild::key_button_width("Build") + kBarGap + sternbild::key_button_width("More");
}

void draw(const Input& input, float max_width, bool in_popup, BuilderItems& places,
          const std::function<void(const std::string&)>& action) {
    using caliper_ui::BarAction;
    std::vector<BarAction> items = {{"bar:build", "Build"},
                                    caliper_ui::lock_layout_action(input.locked, input.open)};
    items.front().on = input.build;
    if (input.build) {
        items.push_back({"bar:text", "Text"});
        items.back().on = input.text;
        items.push_back({"bar:undo", "Undo", chord("Z"), "", input.undo});
        items.push_back({"bar:redo", "Redo", chord("Z", true), "", input.redo});
        items.push_back({"bar:save", "Save", chord("S"), "", input.open});
    }
    float width = kBarGap * static_cast<float>(items.size() - 1);
    for (const auto& item : items) width += caliper_ui::bar_action_width(item);
    const bool compact = width > max_width;
    const auto draw_item = [&](const BarAction& it, bool in_popup) {
        const std::string& name = it.name;
        ImRect place;
        const bool clicked = caliper_ui::draw_bar_action(it, place);
        places.put(name, builder_controls::sr(place));
        if (!clicked) return;
        if (in_popup) ImGui::CloseCurrentPopup();
        action(name);
    };
    if (in_popup) {
        for (const auto& item : items) draw_item(item, true);
        return;
    }
    draw_item(items.front(), false);
    if (compact) {
        ImGui::SameLine(0.0f, kBarGap);
        if (caliper_ui::pressed("bar:more", sternbild::key_button("", "More"))) ImGui::OpenPopup("Builder actions");
        places.put("bar:more", builder_controls::sr(ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax())));
        if (ImGui::BeginPopup("Builder actions")) {
            for (size_t i = 1; i < items.size(); ++i) draw_item(items[i], true);
            ImGui::EndPopup();
        }
    } else {
        for (size_t i = 1; i < items.size(); ++i) {
            ImGui::SameLine(0.0f, kBarGap);
            draw_item(items[i], false);
        }
    }
}

std::optional<caliper_ui::StatusItem> status(bool build, const caliper_builder::Error& error) {
    if (!build || !error || error.code == caliper_codes::kBuilderNothing) return std::nullopt;
    return caliper_ui::StatusItem{caliper_ui::StatusFact::refusal, error.code, error.message, "status:builder-error"};
}

}  // namespace builder_page_bar

}  // namespace caliper_host
