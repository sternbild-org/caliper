// BuilderTextStrip draws blueprint text and reports edit and scroll requests to the pane.
// The frame thread supplies the current draft and fields for one draw pass.
#pragma once

#include "app/builder/builder_draft.h"
#include "app/builder/builder_fields.h"
#include "app/builder/builder_items.h"
#include "app/builder/builder_port.h"

#include <functional>
#include <optional>
#include <string>

namespace caliper_host {

struct BuilderTextStrip {
    struct Actions {
        std::function<void(bool)> set_editing;
        std::function<void()> begin_edit;
        std::function<void(const std::string&)> set_draft;
        std::function<void()> end_edit;
        std::function<const std::string&()> text;
        std::function<void()> finish_scroll;
    };

    const BuilderDraft& draft;
    const std::optional<caliper_builder::OpenBlueprint>& open;
    const BlueprintLook& look;
    const BuilderPaneMetrics& metrics;
    BuilderItems& items;
    BuilderFields& fields;

    void draw(const BlueprintRect& rect, const Actions& actions) const;
};

}  // namespace caliper_host
