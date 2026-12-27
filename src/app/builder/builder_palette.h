// BuilderPalette draws source and primitive choices on the frame thread and reports input to the pane.
// All references belong to the current draw pass. The pane owns the selection and the pointer gesture.
#pragma once

#include "app/builder/builder_fields.h"
#include "app/builder/builder_items.h"
#include "app/builder/builder_pane.h"

#include <functional>
#include <optional>

namespace caliper_host {

struct BuilderPalette {
    using Primitive = caliper_builder::blueprint::Primitive;

    struct Actions {
        std::function<const PanePlan&(std::optional<Primitive>)> plan;
        std::function<void(std::optional<Primitive>)> add;
        std::function<void(const std::string&, const std::string&)> select;
        std::function<void(DragPayload, float, float)> press;
        std::function<void(const std::string&)> set_filter;
        std::function<void(const std::string&)> toggle_expanded;
        std::function<void(bool)> set_show_all_runs;
        std::function<void(const nlohmann::json&)> select_piece;
        std::function<void()> draw_piece_actions;
        std::function<void()> open_file_prompt;
        std::function<void(const std::string&, float, float)> widget_under;
    };

    const BuilderPane& pane;
    const BuilderPane::WidgetHooks& widget;
    const nlohmann::json& pieces;
    const BuilderPieceCommands& commands;
    const BuilderCanvasInput& input;
    const BlueprintLook& look;
    const BuilderPaneMetrics& m;
    BuilderItems& items;
    BuilderFields& fields;
    const Actions& actions;

    void draw_sources(const BlueprintRect& rect, bool scanning) const;
    void draw_primitives(const BlueprintRect& rect) const;
};

}  // namespace caliper_host
